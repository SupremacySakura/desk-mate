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

use crate::ffi_util::{borrow_bytes, is_valid_slice_len, slice_ptr, DmOwnedBytes, DmSlice};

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

use crate::ffi_util::dm_free_fn;

use crate::ffi_util::{dm_from_fields, dm_handle_const, dm_handle_mut};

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
        cb(ctx, slice_ptr(&views), views.len());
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
        cb(ctx, slice_ptr(&views), views.len());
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
    // `TcpByteIo` implements `ByteIo`, whose `read`/`write` take `&mut self`
    // (tracking `cancelled` state alongside the non-blocking `TcpStream`).
    // Callers therefore serialize `read`/`write`/`close` on `inner`, while
    // cross-thread wakeup goes through the decoupled `interrupt_stream`.
    inner: Mutex<Option<TcpByteIo>>,
    interrupt_stream: Mutex<Option<Arc<TcpStream>>>,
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
        let interrupt_stream = tcp.try_clone_stream().ok().map(Arc::new);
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

dm_free_fn! {
    dm_lan_tcp_free(DmTcpByteIo),
}

dm_handle_mut! {
    dm_lan_tcp_read(
        io: DmTcpByteIo,
        dst: *mut u8,
        len: usize,
    ) -> DmIoResult = DmIoResult {
        status: io_status_to_u8(deskmate_protocol::io::IoStatus::Closed),
        bytes: 0,
    } => |io| {
        if io.cancelled.load(Ordering::Acquire) {
            return DmIoResult {
                status: io_status_to_u8(deskmate_protocol::io::IoStatus::Closed),
                bytes: 0,
            };
        }
        let mut guard = io.inner.lock().unwrap_or_else(|e| e.into_inner());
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
        io.rx_bytes.store(tcp.bytes_read(), Ordering::Relaxed);
        DmIoResult {
            status: io_status_to_u8(res.status),
            bytes: res.bytes,
        }
    }

    dm_lan_tcp_write(
        io: DmTcpByteIo,
        src: DmSlice,
    ) -> DmIoResult = DmIoResult {
        status: io_status_to_u8(deskmate_protocol::io::IoStatus::Closed),
        bytes: 0,
    } => |io| {
        if io.cancelled.load(Ordering::Acquire) {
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
        let mut guard = io.inner.lock().unwrap_or_else(|e| e.into_inner());
        let Some(tcp) = guard.as_mut() else {
            return DmIoResult {
                status: io_status_to_u8(deskmate_protocol::io::IoStatus::Closed),
                bytes: 0,
            };
        };
        let res = tcp.write(bytes);
        io.tx_bytes.store(tcp.bytes_written(), Ordering::Relaxed);
        DmIoResult {
            status: io_status_to_u8(res.status),
            bytes: res.bytes,
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_cancel(io: *mut DmTcpByteIo) {
    if io.is_null() {
        return;
    }
    let obj = unsafe { &*io };
    obj.cancelled.store(true, Ordering::Release);
    let stream = obj
        .interrupt_stream
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .clone();
    if let Some(stream) = stream {
        let _ = stream.shutdown(Shutdown::Both);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_shutdown_for_interrupt(io: *const DmTcpByteIo) {
    if io.is_null() {
        return;
    }
    let obj = unsafe { &*io };
    let stream = obj
        .interrupt_stream
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .clone();
    if let Some(stream) = stream {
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
    *obj.interrupt_stream
        .lock()
        .unwrap_or_else(|e| e.into_inner()) = None;
    let mut guard = obj.inner.lock().unwrap_or_else(|e| e.into_inner());
    obj.raw_handle
        .store(invalid_raw_handle_i64(), Ordering::Release);
    *guard = None;
}

dm_handle_const! {
    dm_lan_tcp_is_open(io: DmTcpByteIo) -> bool = false => |io| {
        io.raw_handle.load(Ordering::Acquire) != invalid_raw_handle_i64()
    }

    dm_lan_tcp_native_handle(io: DmTcpByteIo) -> i64 = invalid_raw_handle_i64() => |io| {
        io.raw_handle.load(Ordering::Acquire)
    }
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

dm_handle_const! {
    dm_lan_tcp_peer_port(io: DmTcpByteIo) -> u16 = 0 => |io| { io.peer_port }

    dm_lan_tcp_rx_bytes(io: DmTcpByteIo) -> u64 = 0 => |io| { io.rx_bytes.load(Ordering::Relaxed) }

    dm_lan_tcp_tx_bytes(io: DmTcpByteIo) -> u64 = 0 => |io| { io.tx_bytes.load(Ordering::Relaxed) }
}

// ---------------------------------------------------------------------------
// TcpListener
// ---------------------------------------------------------------------------

pub struct DmTcpListener {
    inner: Mutex<Option<Arc<TcpListener>>>,
    local_port: AtomicU16,
}

#[no_mangle]
pub extern "C" fn dm_lan_tcp_listener_new() -> *mut DmTcpListener {
    Box::into_raw(Box::new(DmTcpListener {
        inner: Mutex::new(None),
        local_port: AtomicU16::new(0),
    }))
}

dm_free_fn! {
    dm_lan_tcp_listener_free(DmTcpListener),
}

dm_handle_mut! {
    dm_lan_tcp_listener_listen(
        listener: DmTcpListener,
        port: u16,
        bind_ip: DmSlice,
        allow_loopback: bool,
    ) -> bool = false => |listener| {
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
                let mut guard = listener.inner.lock().unwrap_or_else(|e| e.into_inner());
                listener.local_port.store(local_port, Ordering::Release);
                *guard = Some(Arc::new(l));
                true
            }
            Err(_) => false,
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_listener_close(listener: *mut DmTcpListener) {
    if listener.is_null() {
        return;
    }
    let obj = unsafe { &*listener };
    let mut guard = obj.inner.lock().unwrap_or_else(|e| e.into_inner());
    obj.local_port.store(0, Ordering::Release);
    *guard = None;
}

dm_handle_const! {
    dm_lan_tcp_listener_is_open(listener: DmTcpListener) -> bool = false => |listener| {
        listener.inner.lock().unwrap_or_else(|e| e.into_inner()).is_some()
    }

    dm_lan_tcp_listener_local_port(listener: DmTcpListener) -> u16 = 0 => |listener| {
        listener.local_port.load(Ordering::Acquire)
    }
}

dm_handle_mut! {
    dm_lan_tcp_listener_accept(
        listener: DmTcpListener,
    ) -> *mut DmTcpByteIo = ptr::null_mut() => |listener| {
        let Some(l) = listener
            .inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone()
        else {
            return ptr::null_mut();
        };
        match l.accept() {
            Ok(Some(tcp)) => Box::into_raw(Box::new(DmTcpByteIo::from_tcp(tcp))),
            _ => ptr::null_mut(),
        }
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

dm_free_fn! {
    dm_lan_udp_socket_free(DmUdpSocket),
}

dm_handle_mut! {
    dm_lan_udp_socket_bind(
        sock: DmUdpSocket,
        port: u16,
        allow_broadcast: bool,
        bind_ip: DmSlice,
        enlarge_buffers: bool,
        allow_loopback: bool,
    ) -> bool = false => |sock| {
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
                *sock.interrupt_sock.lock().unwrap_or_else(|e| e.into_inner()) = Some(Arc::clone(&arc));
                let mut guard = sock.inner.lock().unwrap_or_else(|e| e.into_inner());
                sock.raw_handle.store(raw, Ordering::Release);
                sock.local_port.store(local_port, Ordering::Release);
                *guard = Some(arc);
                true
            }
            Err(_) => false,
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_socket_close(sock: *mut DmUdpSocket) {
    if sock.is_null() {
        return;
    }
    let obj = unsafe { &*sock };
    *obj.interrupt_sock.lock().unwrap_or_else(|e| e.into_inner()) = None;
    let mut guard = obj.inner.lock().unwrap_or_else(|e| e.into_inner());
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
    let sock_arc = obj
        .interrupt_sock
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .clone();
    if let Some(s) = sock_arc {
        s.shutdown_for_interrupt();
    }
}

dm_handle_const! {
    dm_lan_udp_socket_is_open(sock: DmUdpSocket) -> bool = false => |sock| {
        sock.raw_handle.load(Ordering::Acquire) != invalid_raw_handle_i64()
    }

    dm_lan_udp_socket_native_handle(sock: DmUdpSocket) -> i64 = invalid_raw_handle_i64() => |sock| {
        sock.raw_handle.load(Ordering::Acquire)
    }

    dm_lan_udp_socket_local_port(sock: DmUdpSocket) -> u16 = 0 => |sock| {
        sock.local_port.load(Ordering::Acquire)
    }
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
    let Some(s) = (unsafe {
        (*sock)
            .inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone()
    }) else {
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
    let Some(s) = (unsafe {
        (*sock)
            .inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone()
    }) else {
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
    let Some(s) = (unsafe {
        (*sock)
            .inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone()
    }) else {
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

dm_free_fn! {
    dm_lan_identity_store_free(DmLanIdentityStore),
}

dm_handle_mut! {
    dm_lan_identity_store_load_or_create(
        store: DmLanIdentityStore,
        path: DmSlice,
    ) -> bool = false => |store| {
        let Ok(p) = (unsafe { path.as_str() }) else {
            return false;
        };
        let mut guard = store.inner.lock().unwrap_or_else(|e| e.into_inner());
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
}

dm_handle_const! {
    dm_lan_identity_store_save(store: DmLanIdentityStore) -> bool = false => |store| {
        let mut guard = store.inner.lock().unwrap_or_else(|e| e.into_inner());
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

    dm_lan_identity_store_is_loaded(store: DmLanIdentityStore) -> bool = false => |store| {
        store.inner.lock().unwrap_or_else(|e| e.into_inner()).store.is_loaded()
    }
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
            .unwrap_or_else(|e| e.into_inner())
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
    let s = unsafe {
        (*store)
            .inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .last_error
            .clone()
    };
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
    let seed = unsafe {
        (*store)
            .inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .store
            .host_seed()
    };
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
    let pubk = unsafe {
        (*store)
            .inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .store
            .host_public_key()
    };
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
            .unwrap_or_else(|e| e.into_inner())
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
    unsafe {
        (*store)
            .inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .store
            .is_trusted(key)
    }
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
        cb(ctx, slice_ptr(&views), views.len());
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
        let guard = unsafe { (*store).inner.lock().unwrap_or_else(|e| e.into_inner()) };
        guard.store.trusted_devices().to_vec()
    };
    emit_trusted_devices(&devices, ctx, cb);
}

dm_handle_const! {
    dm_lan_identity_store_trusted_count(store: DmLanIdentityStore) -> usize = 0 => |store| {
        store.inner.lock().unwrap_or_else(|e| e.into_inner()).store.trusted_count()
    }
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
    let mut guard = unsafe { (*store).inner.lock().unwrap_or_else(|e| e.into_inner()) };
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

dm_handle_mut! {
    dm_lan_identity_store_revoke_device(
        store: DmLanIdentityStore,
        fingerprint: DmSlice,
    ) -> bool = false => |store| {
        let Ok(fp) = (unsafe { fingerprint.as_str() }) else {
            return false;
        };
        let mut guard = store.inner.lock().unwrap_or_else(|e| e.into_inner());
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

    dm_lan_identity_store_clear_trusted_devices(
        store: DmLanIdentityStore,
    ) -> bool = false => |store| {
        let mut guard = store.inner.lock().unwrap_or_else(|e| e.into_inner());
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

dm_free_fn! {
    dm_lan_pairing_manager_free(DmLanPairingSessionManager),
}

dm_handle_mut! {
    dm_lan_pairing_manager_refresh_pairing(
        mgr: DmLanPairingSessionManager,
    ) -> bool = false => |mgr| {
        let now_ns = mgr.clock.now_ns();
        mgr.inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .refresh_pairing_random(now_ns)
            .is_ok()
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_current_pin(
    mgr: *const DmLanPairingSessionManager,
    out: *mut DmOwnedBytes,
) -> bool {
    if mgr.is_null() || out.is_null() {
        return false;
    }
    let pin = unsafe {
        (*mgr)
            .inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .current_pin()
            .to_string()
    };
    unsafe { *out = DmOwnedBytes::from_string(pin) };
    true
}

dm_handle_const! {
    dm_lan_pairing_manager_current_pin_if_valid(
        mgr: DmLanPairingSessionManager,
        out_pin: *mut DmOwnedBytes,
        out_generation: *mut u64,
    ) -> bool = false => |mgr| {
        let Some((pin, generation)) = mgr.inner.lock().unwrap_or_else(|e| e.into_inner()).current_pin_if_valid()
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

    dm_lan_pairing_manager_pairing_generation(mgr: DmLanPairingSessionManager) -> u64 = 0 => |mgr| {
        mgr.inner.lock().unwrap_or_else(|e| e.into_inner()).pairing_generation()
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_current_qr_token(
    mgr: *const DmLanPairingSessionManager,
    out_token: *mut u8,
) -> bool {
    if mgr.is_null() || out_token.is_null() {
        return false;
    }
    let tok = unsafe {
        (*mgr)
            .inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .current_qr_token()
    };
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
    let hex = unsafe {
        (*mgr)
            .inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .current_qr_token_hex()
    };
    unsafe { *out = DmOwnedBytes::from_string(hex) };
    true
}

dm_handle_const! {
    dm_lan_pairing_manager_is_pin_valid(mgr: DmLanPairingSessionManager) -> bool = false => |mgr| {
        mgr.inner.lock().unwrap_or_else(|e| e.into_inner()).is_pin_valid()
    }

    dm_lan_pairing_manager_is_pin_locked_out(
        mgr: DmLanPairingSessionManager,
    ) -> bool = false => |mgr| { mgr.inner.lock().unwrap_or_else(|e| e.into_inner()).is_pin_locked_out() }

    dm_lan_pairing_manager_pin_cooldown_remaining_ns(
        mgr: DmLanPairingSessionManager,
    ) -> u64 = 0 => |mgr| { mgr.inner.lock().unwrap_or_else(|e| e.into_inner()).pin_cooldown_remaining_ns() }

    dm_lan_pairing_manager_is_qr_token_valid(
        mgr: DmLanPairingSessionManager,
    ) -> bool = false => |mgr| {
        let now_ns = mgr.clock.now_ns();
        mgr.inner.lock().unwrap_or_else(|e| e.into_inner()).is_qr_token_valid(now_ns)
    }

    dm_lan_pairing_manager_qr_remaining_seconds(
        mgr: DmLanPairingSessionManager,
    ) -> u64 = 0 => |mgr| {
        let now_ns = mgr.clock.now_ns();
        mgr.inner.lock().unwrap_or_else(|e| e.into_inner()).qr_remaining_seconds(now_ns)
    }
}

dm_handle_mut! {
    dm_lan_pairing_manager_try_acquire_qr_token(
        mgr: DmLanPairingSessionManager,
        out_token: *mut u8,
        out_generation: *mut u64,
    ) -> bool = false => |mgr| {
        let now_ns = mgr.clock.now_ns();
        let Some((tok, generation)) = mgr.inner.lock().unwrap_or_else(|e| e.into_inner()).try_acquire_qr_token(now_ns) else {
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
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_release_qr_token(
    mgr: *mut DmLanPairingSessionManager,
    generation: u64,
) {
    if mgr.is_null() {
        return;
    }
    let mut guard = unsafe { (*mgr).inner.lock().unwrap_or_else(|e| e.into_inner()) };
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
    let mut guard = unsafe { (*mgr).inner.lock().unwrap_or_else(|e| e.into_inner()) };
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
            .unwrap_or_else(|e| e.into_inner())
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

dm_free_fn! {
    dm_lan_discovery_responder_free(DmLanDiscoveryResponder),
}

dm_handle_mut! {
    dm_lan_discovery_responder_start(
        r: DmLanDiscoveryResponder,
        udp_port: u16,
        host_name: DmSlice,
        fingerprint: DmSlice,
        os_tag: DmSlice,
        tcp_port: u16,
        allow_loopback: bool,
        bind_ip: DmSlice,
    ) -> bool = false => |r| {
        let (Ok(name), Ok(fp), Ok(os), Ok(bind)) = (
            unsafe { host_name.as_str() },
            unsafe { fingerprint.as_str() },
            unsafe { os_tag.as_str() },
            unsafe { bind_ip.as_str() },
        ) else {
            return false;
        };
        r.inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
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
    unsafe { (*r).inner.lock().unwrap_or_else(|e| e.into_inner()).stop() };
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
            .unwrap_or_else(|e| e.into_inner())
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
    unsafe {
        (*r).inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .set_usb_ips(list)
    };
}

dm_handle_mut! {
    dm_lan_discovery_responder_pump(r: DmLanDiscoveryResponder) -> usize = 0 => |r| {
        r.inner.lock().unwrap_or_else(|e| e.into_inner()).pump()
    }
}

dm_handle_const! {
    dm_lan_discovery_responder_is_running(r: DmLanDiscoveryResponder) -> bool = false => |r| {
        r.inner.lock().unwrap_or_else(|e| e.into_inner()).is_running()
    }

    dm_lan_discovery_responder_local_port(r: DmLanDiscoveryResponder) -> u16 = 0 => |r| {
        r.inner.lock().unwrap_or_else(|e| e.into_inner()).local_port()
    }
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

dm_from_fields! {
    PrevStreamLanSummary => DmPrevStreamLanSummary |m| {
        valid,
        stream_id,
        udp_sent_frames,
        udp_bytes,
        fallback_tcp_queued,
        fallback_frame_too_large,
        fallback_no_bind,
        fallback_session_gate,
        fallback_session_pending_tcp_bytes,
        cfg_rx,
        bind_ok,
        first_cfg_ms,
        bind_ms,
    },
    DmPrevStreamLanSummary => PrevStreamLanSummary |m| {
        valid,
        stream_id,
        udp_sent_frames,
        udp_bytes,
        fallback_tcp_queued,
        fallback_frame_too_large,
        fallback_no_bind,
        fallback_session_gate,
        fallback_session_pending_tcp_bytes,
        cfg_rx,
        bind_ok,
        first_cfg_ms,
        bind_ms,
    },
    &LanLinkMetrics => DmLanLinkMetrics |m| {
        rtt_us,
        jitter_us,
        loss_ppm,
        fec_recovered_frames,
        unrecoverable_frames,
        rx_bitrate_kbps,
        target_bitrate_kbps,
        udp_bound,
        fallback_tcp,
        udp_frames_sent,
        tcp_fallback_frames,
        udp_bytes_sent,
        udp_data_bytes_sent,
        udp_fec_bytes_sent,
        udp_datagrams_sent,
        udp_frames_failed,
        udp_partial_bytes_sent,
        fallback_no_bind_frames,
        fallback_config_frames,
        fallback_frame_too_large_frames,
        fallback_session_gate_frames,
        fallback_session_not_streaming,
        fallback_session_pending_idr,
        fallback_session_pending_tcp_bytes,
        fallback_stream_mismatch_frames,
        fallback_send_error_frames,
        fallback_attempts,
        fallback_tcp_queued_frames,
        fallback_tcp_rejected_frames,
        fallback_tcp_sent_frames,
        fallback_resolved_attempts,
        udp_open,
        udp_state => m.udp_state as u8,
        first_fallback_reason => m.first_fallback_reason as u8,
        active_fallback_reason => m.active_fallback_reason as u8,
        latest_fallback_reason => m.latest_fallback_reason as u8,
        host_bind_timeout_path => m.host_bind_timeout_path as u8,
        udp_open_failed_events,
        client_fallback_flag_events,
        client_fallback_flag_after_fallback_events,
        host_bind_timeout_events,
        late_bind_events,
        config_received_events,
        config_ack_events,
        config_ack_send_failed_events,
        bind_verified_events,
        fallback_udp_open_failed_frames,
        fallback_client_flag_frames,
        fallback_host_bind_timeout_frames,
        has_diag_origin_ns,
        diag_origin_ns,
        has_first_config_received_ns,
        first_config_received_ns,
        has_config_received_ns,
        last_config_received_ns,
        has_first_config_ack_generated_ns,
        first_config_ack_generated_ns,
        has_config_ack_ns,
        last_config_ack_ns,
        has_bind_verified_ns,
        bind_verified_ns,
        has_late_bind_ns,
        late_bind_ns,
        has_first_udp_sent_ns,
        first_udp_sent_ns,
        has_first_fallback_ns,
        first_fallback_ns,
        has_latest_fallback_ns,
        latest_fallback_ns,
        has_host_bind_timeout_ns,
        host_bind_timeout_ns,
        diag_video_stream_id,
        diag_key_epoch,
        prev_stream => m.prev_stream.into(),
        udp_audio_active,
        udp_audio_sent,
    },
    &DmLanLinkMetrics => LanLinkMetrics |m| {
        rtt_us,
        jitter_us,
        loss_ppm,
        fec_recovered_frames,
        unrecoverable_frames,
        rx_bitrate_kbps,
        target_bitrate_kbps,
        udp_bound,
        fallback_tcp,
        udp_frames_sent,
        tcp_fallback_frames,
        udp_bytes_sent,
        udp_data_bytes_sent,
        udp_fec_bytes_sent,
        udp_datagrams_sent,
        udp_frames_failed,
        udp_partial_bytes_sent,
        fallback_no_bind_frames,
        fallback_config_frames,
        fallback_frame_too_large_frames,
        fallback_session_gate_frames,
        fallback_session_not_streaming,
        fallback_session_pending_idr,
        fallback_session_pending_tcp_bytes,
        fallback_stream_mismatch_frames,
        fallback_send_error_frames,
        fallback_attempts,
        fallback_tcp_queued_frames,
        fallback_tcp_rejected_frames,
        fallback_tcp_sent_frames,
        fallback_resolved_attempts,
        udp_open,
        udp_state => udp_state_from_u8(m.udp_state),
        first_fallback_reason => fallback_reason_from_u8(m.first_fallback_reason),
        active_fallback_reason => fallback_reason_from_u8(m.active_fallback_reason),
        latest_fallback_reason => fallback_reason_from_u8(m.latest_fallback_reason),
        host_bind_timeout_path => bind_timeout_path_from_u8(m.host_bind_timeout_path),
        udp_open_failed_events,
        client_fallback_flag_events,
        client_fallback_flag_after_fallback_events,
        host_bind_timeout_events,
        late_bind_events,
        config_received_events,
        config_ack_events,
        config_ack_send_failed_events,
        bind_verified_events,
        fallback_udp_open_failed_frames,
        fallback_client_flag_frames,
        fallback_host_bind_timeout_frames,
        has_diag_origin_ns,
        diag_origin_ns,
        has_first_config_received_ns,
        first_config_received_ns,
        has_config_received_ns,
        last_config_received_ns,
        has_first_config_ack_generated_ns,
        first_config_ack_generated_ns,
        has_config_ack_ns,
        last_config_ack_ns,
        has_bind_verified_ns,
        bind_verified_ns,
        has_late_bind_ns,
        late_bind_ns,
        has_first_udp_sent_ns,
        first_udp_sent_ns,
        has_first_fallback_ns,
        first_fallback_ns,
        has_latest_fallback_ns,
        latest_fallback_ns,
        has_host_bind_timeout_ns,
        host_bind_timeout_ns,
        diag_video_stream_id,
        diag_key_epoch,
        prev_stream => m.prev_stream.into(),
        udp_audio_active,
        udp_audio_sent,
    },
}

fn metrics_to_c(m: &LanLinkMetrics) -> DmLanLinkMetrics {
    m.into()
}

fn metrics_from_c(m: &DmLanLinkMetrics) -> LanLinkMetrics {
    m.into()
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

dm_handle_mut! {
    dm_lan_udp_record_shard_result(
        acc: DmLanUdpFrameSendAccounting,
        shard_index: usize,
        data_shards: usize,
        datagram: DmSlice,
        result: DmIoResult,
    ) -> bool = false => |acc| {
        let Ok(bytes) = (unsafe { datagram.as_bytes() }) else {
            return false;
        };
        let mut r_acc = LanUdpFrameSendAccounting {
            sent_bytes: acc.sent_bytes,
            sent_data_bytes: acc.sent_data_bytes,
            sent_fec_bytes: acc.sent_fec_bytes,
            sent_datagrams: acc.sent_datagrams,
            partial_bytes: acc.partial_bytes,
            failed_shard_index: acc.failed_shard_index,
            failed: acc.failed,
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
        acc.sent_bytes = r_acc.sent_bytes;
        acc.sent_data_bytes = r_acc.sent_data_bytes;
        acc.sent_fec_bytes = r_acc.sent_fec_bytes;
        acc.sent_datagrams = r_acc.sent_datagrams;
        acc.partial_bytes = r_acc.partial_bytes;
        acc.failed_shard_index = r_acc.failed_shard_index;
        acc.failed = r_acc.failed;
        if !ok {
            if let Some(p) = lan_udp_datagram_is_parity(bytes) {
                acc.has_failed_is_parity = true;
                acc.failed_is_parity = p;
            }
        }
        ok
    }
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

dm_free_fn! {
    dm_lan_udp_sender_free(DmLanUdpVideoSender),
}

dm_handle_mut! {
    dm_lan_udp_sender_start(
        sender: DmLanUdpVideoSender,
        preferred_udp_port: u16,
        allow_loopback: bool,
        bind_ip: DmSlice,
    ) -> bool = false => |sender| {
        let Ok(ip) = (unsafe { bind_ip.as_str() }) else {
            return false;
        };
        sender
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

dm_handle_const! {
    dm_lan_udp_sender_is_open(sender: DmLanUdpVideoSender) -> bool = false => |sender| {
        sender.inner.is_open()
    }

    dm_lan_udp_sender_local_port(sender: DmLanUdpVideoSender) -> u16 = 0 => |sender| {
        sender.inner.local_port()
    }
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

dm_handle_mut! {
    dm_lan_udp_sender_pump_bind_packets(
        sender: DmLanUdpVideoSender,
        now_ns: u64,
    ) -> bool = false => |sender| { sender.inner.pump_bind_packets(now_ns) }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_take_pending_fallback_config(
    sender: *const DmLanUdpVideoSender,
    out_ack: *mut DmLanVideoConfigMessage,
) -> bool {
    if sender.is_null() || out_ack.is_null() {
        return false;
    }
    let Some(ack) = (unsafe { &*sender }).inner.take_pending_fallback_config() else {
        return false;
    };
    unsafe { *out_ack = DmLanVideoConfigMessage::from(ack) };
    true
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

dm_handle_mut! {
    dm_lan_udp_sender_send_video_frame(
        sender: DmLanUdpVideoSender,
        annex_b_frame: DmSlice,
        timestamp_us: u64,
        is_keyframe: bool,
        is_recovery_idr: bool,
        now_ns: u64,
    ) -> u8 = LanVideoSendOutcome::Error as u8 => |sender| {
        let Ok(bytes) = (unsafe { annex_b_frame.as_bytes() }) else {
            return LanVideoSendOutcome::Error as u8;
        };
        sender
            .inner
            .send_video_frame(bytes, timestamp_us, is_keyframe, is_recovery_idr, now_ns)
            as u8
    }
}

dm_handle_const! {
    dm_lan_udp_sender_udp_audio_active(sender: DmLanUdpVideoSender) -> bool = false => |sender| {
        sender.inner.udp_audio_active()
    }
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

dm_handle_const! {
    dm_lan_udp_sender_is_udp_bound(sender: DmLanUdpVideoSender) -> bool = false => |sender| {
        sender.inner.is_udp_bound()
    }

    dm_lan_udp_sender_is_fallback_tcp(sender: DmLanUdpVideoSender) -> bool = false => |sender| {
        sender.inner.is_fallback_tcp()
    }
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

dm_free_fn! {
    dm_lan_host_server_free(DmLanHostServer),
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
    unsafe {
        (*server)
            .inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .start(cfg)
            .is_ok()
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_server_stop(server: *mut DmLanHostServer) {
    if !server.is_null() {
        unsafe {
            (*server)
                .inner
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .stop()
        };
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
                .unwrap_or_else(|e| e.into_inner())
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
    let mut srv = obj.inner.lock().unwrap_or_else(|e| e.into_inner());
    let mut id_guard = obj.identity_store.lock().unwrap_or_else(|e| e.into_inner());
    let mut pm_guard = obj
        .pairing_manager
        .lock()
        .unwrap_or_else(|e| e.into_inner());
    srv.pump(&mut id_guard.store, &mut pm_guard, now_ns);
}

dm_handle_const! {
    dm_lan_host_server_is_running(server: DmLanHostServer) -> bool = false => |server| {
        server.inner.lock().unwrap_or_else(|e| e.into_inner()).is_running()
    }

    dm_lan_host_server_local_tcp_port(server: DmLanHostServer) -> u16 = 0 => |server| {
        server.inner.lock().unwrap_or_else(|e| e.into_inner()).local_tcp_port()
    }

    dm_lan_host_server_pending_handshake_count(server: DmLanHostServer) -> usize = 0 => |server| {
        server.inner.lock().unwrap_or_else(|e| e.into_inner()).pending_handshake_count()
    }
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
    let peers = unsafe {
        (*server)
            .inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .take_accepted_peers()
    };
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

dm_free_fn! {
    dm_lan_host_service_free(DmLanHostService),
}

dm_handle_mut! {
    dm_lan_host_service_start(svc: DmLanHostService) -> bool = false => |svc| {
        match svc.inner.lock().unwrap_or_else(|e| e.into_inner()).start() {
            Ok(()) => {
                svc.last_error.lock().unwrap_or_else(|e| e.into_inner()).clear();
                true
            }
            Err(e) => {
                *svc.last_error.lock().unwrap_or_else(|e| e.into_inner()) = e;
                false
            }
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_stop(svc: *mut DmLanHostService) {
    if !svc.is_null() {
        unsafe {
            (*svc)
                .inner
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .stop()
        };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_pump(svc: *mut DmLanHostService) {
    if !svc.is_null() {
        unsafe {
            (*svc)
                .inner
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .pump()
        };
    }
}

dm_handle_const! {
    dm_lan_host_service_is_running(svc: DmLanHostService) -> bool = false => |svc| {
        svc.inner.lock().unwrap_or_else(|e| e.into_inner()).is_running()
    }

    dm_lan_host_service_tcp_port(svc: DmLanHostService) -> u16 = 0 => |svc| {
        svc.inner.lock().unwrap_or_else(|e| e.into_inner()).tcp_port()
    }

    dm_lan_host_service_udp_port(svc: DmLanHostService) -> u16 = 0 => |svc| {
        svc.inner.lock().unwrap_or_else(|e| e.into_inner()).udp_port()
    }

    dm_lan_host_service_discovery_port(svc: DmLanHostService) -> u16 = 0 => |svc| {
        svc.inner.lock().unwrap_or_else(|e| e.into_inner()).discovery_port()
    }
}

dm_handle_mut! {
    dm_lan_host_service_refresh_pairing(svc: DmLanHostService) -> bool = false => |svc| {
        match svc.inner.lock().unwrap_or_else(|e| e.into_inner()).refresh_pairing() {
            Ok(()) => true,
            Err(e) => {
                *svc.last_error.lock().unwrap_or_else(|e| e.into_inner()) = e;
                false
            }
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
            (*svc)
                .inner
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .set_host_name(name.to_string());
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
    unsafe {
        (*svc)
            .inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .set_usb_ips(list)
    };
}

dm_handle_mut! {
    dm_lan_host_service_revoke_device(
        svc: DmLanHostService,
        fingerprint: DmSlice,
    ) -> bool = false => |svc| {
        let Ok(fp) = (unsafe { fingerprint.as_str() }) else {
            return false;
        };
        svc.inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .revoke_device(fp)
            .unwrap_or(false)
    }

    dm_lan_host_service_clear_trusted_devices(svc: DmLanHostService) -> bool = false => |svc| {
        svc.inner.lock().unwrap_or_else(|e| e.into_inner()).clear_trusted_devices().is_ok()
    }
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
        let guard = unsafe { (*svc).inner.lock().unwrap_or_else(|e| e.into_inner()) };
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
    let peers = unsafe {
        (*svc)
            .inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .take_accepted_peers()
    };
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
    let st = unsafe {
        (*svc)
            .inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .status()
    };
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
    let s = unsafe {
        (*svc)
            .last_error
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone()
    };
    unsafe { *out = DmOwnedBytes::from_string(s) };
    true
}

// Unused import sanity check (keep borrow_bytes re-exported only if needed).
#[allow(dead_code)]
fn _keep_borrow_bytes() {
    let _ = borrow_bytes;
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::{Read, Write};
    use std::net::TcpStream as StdTcpStream;
    use std::panic::{catch_unwind, AssertUnwindSafe};

    #[test]
    fn udp_socket_ffi_lifecycle_and_null_handles() {
        let ok = io_status_to_u8(deskmate_protocol::io::IoStatus::Ok);
        let would_block = io_status_to_u8(deskmate_protocol::io::IoStatus::WouldBlock);
        let closed = io_status_to_u8(deskmate_protocol::io::IoStatus::Closed);
        let err = io_status_to_u8(deskmate_protocol::io::IoStatus::Error);

        // Null-handle guards must never crash or claim success.
        unsafe {
            assert!(!dm_lan_udp_socket_is_open(ptr::null()));
            assert_eq!(dm_lan_udp_socket_local_port(ptr::null()), 0);
            assert_eq!(
                dm_lan_udp_socket_native_handle(ptr::null()),
                invalid_raw_handle_i64()
            );
            assert!(!dm_lan_udp_socket_bind(
                ptr::null_mut(),
                0,
                false,
                DmSlice::from_str("127.0.0.1"),
                false,
                true,
            ));
            let res = dm_lan_udp_socket_send_to(
                ptr::null(),
                DmSlice::from_bytes(b"hi"),
                DmSlice::from_str("127.0.0.1"),
                12345,
                true,
            );
            assert_eq!(res.status, err);
            let mut buf = [0u8; 16];
            let res = dm_lan_udp_socket_recv_from(
                ptr::null(),
                buf.as_mut_ptr(),
                buf.len(),
                ptr::null_mut(),
                ptr::null_mut(),
                true,
            );
            assert_eq!(res.status, err);
            dm_lan_udp_socket_shutdown_for_interrupt(ptr::null());
            dm_lan_udp_socket_close(ptr::null_mut());
            dm_lan_udp_socket_free(ptr::null_mut());
        }

        let s1 = dm_lan_udp_socket_new();
        let s2 = dm_lan_udp_socket_new();
        assert!(!s1.is_null() && !s2.is_null());

        unsafe {
            assert!(!dm_lan_udp_socket_is_open(s1));
            assert!(dm_lan_udp_socket_bind(
                s1,
                0,
                false,
                DmSlice::from_str("127.0.0.1"),
                false,
                true,
            ));
            assert!(dm_lan_udp_socket_bind(
                s2,
                0,
                false,
                DmSlice::from_str("127.0.0.1"),
                false,
                true,
            ));
            assert!(dm_lan_udp_socket_is_open(s1));
            assert_ne!(
                dm_lan_udp_socket_native_handle(s1),
                invalid_raw_handle_i64()
            );
            let port1 = dm_lan_udp_socket_local_port(s1);
            let port2 = dm_lan_udp_socket_local_port(s2);
            assert!(port1 > 0 && port2 > 0);

            // Empty recv returns WouldBlock.
            let mut buf = [0u8; 64];
            let r_empty = dm_lan_udp_socket_recv_from(
                s2,
                buf.as_mut_ptr(),
                buf.len(),
                ptr::null_mut(),
                ptr::null_mut(),
                true,
            );
            assert_eq!(r_empty.status, would_block);

            // Roundtrip send_to -> recv_from.
            let payload = b"deskmate-udp-test";
            let sent = dm_lan_udp_socket_send_to(
                s1,
                DmSlice::from_bytes(payload),
                DmSlice::from_str("127.0.0.1"),
                port2,
                true,
            );
            assert_eq!(sent.status, ok);
            assert_eq!(sent.bytes, payload.len());

            let mut peer_ip = DmOwnedBytes::EMPTY;
            let mut peer_port: u16 = 0;
            let mut recvd = DmIoResult {
                status: would_block,
                bytes: 0,
            };
            for _ in 0..50 {
                recvd = dm_lan_udp_socket_recv_from(
                    s2,
                    buf.as_mut_ptr(),
                    buf.len(),
                    &mut peer_ip,
                    &mut peer_port,
                    true,
                );
                if recvd.status == ok {
                    break;
                }
                std::thread::sleep(Duration::from_millis(2));
            }
            assert_eq!(recvd.status, ok);
            assert_eq!(&buf[..recvd.bytes], payload);
            assert_eq!(peer_port, port1);
            let ip_bytes = std::slice::from_raw_parts(peer_ip.ptr, peer_ip.len);
            assert_eq!(ip_bytes, b"127.0.0.1");
            crate::ffi_util::dm_cabi_bytes_free(peer_ip);

            // Poisoning inner mutex must not abort subsequent FFI operations.
            let _ = catch_unwind(AssertUnwindSafe(|| {
                let _g = (*s1).inner.lock().unwrap();
                panic!("poison inner udp mutex");
            }));
            assert!((*s1).inner.is_poisoned());
            let after_poison = dm_lan_udp_socket_send_to(
                s1,
                DmSlice::from_bytes(b"still-works"),
                DmSlice::from_str("127.0.0.1"),
                port2,
                true,
            );
            assert_eq!(after_poison.status, ok);

            // Interrupt & close semantics.
            dm_lan_udp_socket_shutdown_for_interrupt(s1);
            dm_lan_udp_socket_close(s1);
            assert!(!dm_lan_udp_socket_is_open(s1));
            assert_eq!(dm_lan_udp_socket_local_port(s1), 0);
            let after_close_send = dm_lan_udp_socket_send_to(
                s1,
                DmSlice::from_bytes(b"x"),
                DmSlice::from_str("127.0.0.1"),
                port2,
                true,
            );
            assert_eq!(after_close_send.status, closed);
            let after_close_recv = dm_lan_udp_socket_recv_from(
                s1,
                buf.as_mut_ptr(),
                buf.len(),
                ptr::null_mut(),
                ptr::null_mut(),
                true,
            );
            assert_eq!(after_close_recv.status, closed);

            dm_lan_udp_socket_close(s2);
            dm_lan_udp_socket_free(s1);
            dm_lan_udp_socket_free(s2);
        }
    }

    #[test]
    fn tcp_listener_and_io_ffi_lifecycle() {
        let ok = io_status_to_u8(deskmate_protocol::io::IoStatus::Ok);
        let closed = io_status_to_u8(deskmate_protocol::io::IoStatus::Closed);

        // Null-handle guards.
        unsafe {
            assert!(!dm_lan_tcp_listener_is_open(ptr::null()));
            assert_eq!(dm_lan_tcp_listener_local_port(ptr::null()), 0);
            assert!(!dm_lan_tcp_listener_listen(
                ptr::null_mut(),
                0,
                DmSlice::from_str("127.0.0.1"),
                true,
            ));
            assert!(dm_lan_tcp_listener_accept(ptr::null_mut()).is_null());
            dm_lan_tcp_listener_close(ptr::null_mut());
            dm_lan_tcp_listener_free(ptr::null_mut());
        }

        let listener = dm_lan_tcp_listener_new();
        assert!(!listener.is_null());
        unsafe {
            assert!(!dm_lan_tcp_listener_is_open(listener));
            assert!(dm_lan_tcp_listener_listen(
                listener,
                0,
                DmSlice::from_str("127.0.0.1"),
                true,
            ));
            assert!(dm_lan_tcp_listener_is_open(listener));
            let port = dm_lan_tcp_listener_local_port(listener);
            assert!(port > 0);

            // Non-blocking accept returns null when idle.
            assert!(dm_lan_tcp_listener_accept(listener).is_null());

            // Connect from a client socket and accept via FFI.
            let mut client = StdTcpStream::connect(("127.0.0.1", port)).expect("connect loopback");
            client
                .set_read_timeout(Some(Duration::from_secs(2)))
                .unwrap();

            let mut server_io: *mut DmTcpByteIo = ptr::null_mut();
            for _ in 0..100 {
                server_io = dm_lan_tcp_listener_accept(listener);
                if !server_io.is_null() {
                    break;
                }
                std::thread::sleep(Duration::from_millis(2));
            }
            assert!(!server_io.is_null());
            assert!(dm_lan_tcp_is_open(server_io));

            // Write from client -> read via DmTcpByteIo.
            client.write_all(b"ping").unwrap();
            let mut buf = [0u8; 16];
            let mut r = DmIoResult {
                status: closed,
                bytes: 0,
            };
            for _ in 0..100 {
                r = dm_lan_tcp_read(server_io, buf.as_mut_ptr(), buf.len());
                if r.status == ok && r.bytes > 0 {
                    break;
                }
                std::thread::sleep(Duration::from_millis(2));
            }
            assert_eq!(r.status, ok);
            assert_eq!(&buf[..r.bytes], b"ping");

            // Write via DmTcpByteIo -> read on client.
            let w = dm_lan_tcp_write(server_io, DmSlice::from_bytes(b"pong"));
            assert_eq!(w.status, ok);
            assert_eq!(w.bytes, 4);
            let mut reply = [0u8; 4];
            client.read_exact(&mut reply).unwrap();
            assert_eq!(&reply, b"pong");

            // Cancel + close semantics.
            dm_lan_tcp_cancel(server_io);
            let after_cancel = dm_lan_tcp_read(server_io, buf.as_mut_ptr(), buf.len());
            assert_eq!(after_cancel.status, closed);
            dm_lan_tcp_close(server_io);
            assert!(!dm_lan_tcp_is_open(server_io));
            dm_lan_tcp_free(server_io);

            dm_lan_tcp_listener_close(listener);
            assert!(!dm_lan_tcp_listener_is_open(listener));
            assert_eq!(dm_lan_tcp_listener_local_port(listener), 0);
            assert!(dm_lan_tcp_listener_accept(listener).is_null());
            dm_lan_tcp_listener_free(listener);
        }
    }
}
