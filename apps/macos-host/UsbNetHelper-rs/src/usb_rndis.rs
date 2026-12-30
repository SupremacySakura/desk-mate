//! USB RNDIS discovery, initialization, async bulk transfer pool, TetherKit
//! coexistence avoidance, and live routing-mode switching.

use crate::dhcp::{
    build_arp_request_frame, build_gratuitous_arp_frame, handle_arp_request_for_ip,
    is_dhcp_ethernet_frame, DhcpAction, DhcpClient, RoutingMode,
};
use crate::feth_bpf::{BpfFrameWriter, FethBpfBridge};
use crate::ipc::{
    load_helper_config, save_helper_config, ActiveInterfaceStatus, HelperConfig, HelperIpcHandlers,
    HelperStatusSnapshot,
};
use crate::libusb_ffi::{
    self, fill_bulk_transfer, libusb_alloc_transfer, libusb_cancel_transfer,
    libusb_claim_interface, libusb_close, libusb_control_transfer, libusb_exit,
    libusb_free_config_descriptor, libusb_free_device_list, libusb_free_transfer,
    libusb_get_active_config_descriptor, libusb_get_bus_number, libusb_get_config_descriptor,
    libusb_get_device_address, libusb_get_device_descriptor, libusb_get_device_list,
    libusb_get_string_descriptor_ascii, libusb_handle_events_timeout_completed, libusb_init,
    libusb_open, libusb_release_interface, libusb_set_auto_detach_kernel_driver,
    libusb_submit_transfer, LibusbConfigDescriptor, LibusbContext, LibusbDevice,
    LibusbDeviceDescriptor, LibusbDeviceHandle, LibusbInterfaceDescriptor, LibusbTransfer,
    LIBUSB_ENDPOINT_DIR_MASK, LIBUSB_ENDPOINT_IN, LIBUSB_ENDPOINT_OUT, LIBUSB_ERROR_ACCESS,
    LIBUSB_ERROR_BUSY, LIBUSB_ERROR_NO_DEVICE, LIBUSB_RECIPIENT_INTERFACE,
    LIBUSB_REQUEST_TYPE_CLASS, LIBUSB_SUCCESS, LIBUSB_TRANSFER_COMPLETED,
    LIBUSB_TRANSFER_NO_DEVICE, LIBUSB_TRANSFER_TYPE_BULK, LIBUSB_TRANSFER_TYPE_MASK,
};
use crate::rndis::{
    decode_rndis_initialize_cmplt, decode_rndis_keepalive_cmplt, decode_rndis_packet_msgs,
    decode_rndis_query_cmplt, decode_rndis_set_cmplt, encode_rndis_aggregated_packets,
    encode_rndis_halt, encode_rndis_initialize, encode_rndis_keepalive, encode_rndis_query,
    encode_rndis_set_u32, format_mac_address, is_rndis_control_response_pending,
    parse_rndis_mac_address, parse_rndis_u32, sanitize_host_mac, RndisDecodeStatus,
    DEFAULT_MAX_TRANSFER_SIZE, DEFAULT_PACKET_FILTER, MAX_ETHERNET_FRAME_SIZE,
    MIN_ETHERNET_FRAME_SIZE, OID_802_3_CURRENT_ADDRESS, OID_GEN_CURRENT_PACKET_FILTER,
    OID_GEN_MAXIMUM_FRAME_SIZE, OID_GEN_MEDIA_CONNECT_STATUS, RNDIS_STATUS_SUCCESS,
};
use crate::sys::{self, Timeval};
use std::collections::{HashMap, VecDeque};
use std::ffi::c_void;
use std::sync::atomic::{AtomicBool, AtomicI32, AtomicU32, AtomicU64, Ordering};
use std::sync::{Arc, Mutex, OnceLock};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

const USB_REQ_SEND_ENCAPSULATED: u8 = 0x00;
const USB_REQ_GET_ENCAPSULATED: u8 = 0x01;
const USB_DESC_IAD: u8 = 0x0B;
const BM_REQ_CLASS_IFACE_OUT: u8 =
    LIBUSB_REQUEST_TYPE_CLASS | LIBUSB_RECIPIENT_INTERFACE | LIBUSB_ENDPOINT_OUT;
const BM_REQ_CLASS_IFACE_IN: u8 =
    LIBUSB_REQUEST_TYPE_CLASS | LIBUSB_RECIPIENT_INTERFACE | LIBUSB_ENDPOINT_IN;
const CONTROL_TIMEOUT_MS: u32 = 2000;
const CONTROL_SLEEP_SLICE_MS: u64 = 5;
const BULK_IN_POOL_SIZE: usize = 16;
const BULK_OUT_POOL_SIZE: usize = 8;
const MAX_TX_QUEUE_FRAMES: usize = 512;
const MAX_PENDING_DHCP_RX_FRAMES: usize = 16;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct RndisControlPolicy {
    send_timeout_ms: u32,
    recv_timeout_ms: u32,
    max_attempts: usize,
    retry_delay_ms: u64,
    total_budget_ms: u64,
}

const RNDIS_INIT_CONTROL_POLICY: RndisControlPolicy = RndisControlPolicy {
    send_timeout_ms: CONTROL_TIMEOUT_MS,
    recv_timeout_ms: 500,
    max_attempts: 25,
    retry_delay_ms: 20,
    total_budget_ms: 6_000,
};

const RNDIS_KEEPALIVE_CONTROL_POLICY: RndisControlPolicy = RndisControlPolicy {
    send_timeout_ms: 500,
    recv_timeout_ms: 400,
    max_attempts: 5,
    retry_delay_ms: 20,
    total_budget_ms: 2_500,
};

fn sleep_interruptible(total_ms: u64, stop_requested: &AtomicBool) -> bool {
    let mut remaining = total_ms;
    while remaining > 0 {
        if stop_requested.load(Ordering::Acquire) {
            return false;
        }
        let step = remaining.min(CONTROL_SLEEP_SLICE_MS);
        thread::sleep(Duration::from_millis(step));
        remaining -= step;
    }
    !stop_requested.load(Ordering::Acquire)
}

fn run_rndis_control_poll_loop<FRecv, FSleep>(
    policy: RndisControlPolicy,
    stop_requested: &AtomicBool,
    mut recv_once: FRecv,
    mut sleep_fn: FSleep,
) -> Result<Vec<u8>, String>
where
    FRecv: FnMut(u32, &mut [u8]) -> i32,
    FSleep: FnMut(u64, &AtomicBool) -> bool,
{
    let started = Instant::now();
    let mut buf = [0u8; 1024];
    for attempt in 0..policy.max_attempts {
        if stop_requested.load(Ordering::Acquire) {
            return Err("RNDIS control transfer cancelled".to_string());
        }
        if attempt > 0 && started.elapsed().as_millis() as u64 >= policy.total_budget_ms {
            return Err("GET_ENCAPSULATED_RESPONSE timed out".to_string());
        }
        let recv_rc = recv_once(policy.recv_timeout_ms, &mut buf);
        if recv_rc >= 0 {
            let candidate = &buf[..recv_rc as usize];
            if !is_rndis_control_response_pending(candidate) {
                return Ok(candidate.to_vec());
            }
        } else if recv_rc == LIBUSB_ERROR_NO_DEVICE {
            return Err("device disconnected during RNDIS control transfer".to_string());
        }
        if attempt + 1 < policy.max_attempts {
            if started.elapsed().as_millis() as u64 >= policy.total_budget_ms {
                return Err("GET_ENCAPSULATED_RESPONSE timed out".to_string());
            }
            if !sleep_fn(policy.retry_delay_ms, stop_requested) {
                return Err("RNDIS control transfer cancelled".to_string());
            }
        }
    }
    Err("GET_ENCAPSULATED_RESPONSE timed out".to_string())
}

static MONOTONIC_ORIGIN: OnceLock<Instant> = OnceLock::new();
static RNG_COUNTER: AtomicU64 = AtomicU64::new(1);

fn steady_now_ms() -> u64 {
    let origin = MONOTONIC_ORIGIN.get_or_init(Instant::now);
    origin.elapsed().as_millis() as u64
}

fn wall_now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

fn random_u32() -> u32 {
    let seq = RNG_COUNTER.fetch_add(1, Ordering::Relaxed);
    let mut x = wall_now_ms()
        ^ ((sys::current_pid() as u64) << 32)
        ^ seq.wrapping_mul(0x9E37_79B9_7F4A_7C15);
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    (x.wrapping_mul(0x2545_F491_4F6C_DD1D) >> 32) as u32
}

/// Wrapper for raw libusb pointers shared across the USB event thread and
/// manager threads under explicit synchronization.
struct SendPtr<T>(*mut T);
impl<T> Clone for SendPtr<T> {
    fn clone(&self) -> Self {
        *self
    }
}
impl<T> Copy for SendPtr<T> {}
unsafe impl<T> Send for SendPtr<T> {}
unsafe impl<T> Sync for SendPtr<T> {}

impl<T> SendPtr<T> {
    fn null() -> Self {
        Self(std::ptr::null_mut())
    }
    fn is_null(self) -> bool {
        self.0.is_null()
    }
    fn get(self) -> *mut T {
        self.0
    }
}

#[derive(Clone, Copy, Debug, Default)]
pub struct DiscoveredRndisInterface {
    pub control_interface: u8,
    pub data_interface: u8,
    pub bulk_in_ep: u8,
    pub bulk_out_ep: u8,
    pub separate_data_interface: bool,
}

/// Matches RNDIS interface class/subclass/protocol signatures.
pub fn is_rndis_control_class(cls: u8, sub_cls: u8, proto: u8) -> bool {
    (cls == 0x02 && sub_cls == 0x02 && proto == 0xFF)
        || (cls == 0xE0 && sub_cls == 0x01 && proto == 0x03)
        || (cls == 0xEF && sub_cls == 0x04 && proto == 0x01)
        || (cls == 0xFF && (sub_cls == 0x01 || sub_cls == 0x02) && proto == 0x03)
}

/// Returns non-empty process name if TetherKit daemon/CLI is running.
pub fn detect_tether_kit_process() -> Option<String> {
    for raw in sys::list_other_process_names() {
        let lower = raw.to_ascii_lowercase();
        if lower == "tetherkit" || lower == "tetherkit-helper" || lower == "tetherkit-cli" {
            return Some(raw);
        }
    }
    None
}

fn read_ascii_string(handle: *mut LibusbDeviceHandle, index: u8) -> String {
    if handle.is_null() || index == 0 {
        return String::new();
    }
    let mut buf = [0u8; 128];
    let rc = unsafe {
        libusb_get_string_descriptor_ascii(
            handle,
            index,
            buf.as_mut_ptr(),
            (buf.len() - 1) as i32,
        )
    };
    if rc <= 0 {
        return String::new();
    }
    let len = (rc as usize).min(buf.len() - 1);
    String::from_utf8_lossy(&buf[..len]).trim_end().to_string()
}

fn make_device_key(dev: *mut LibusbDevice, desc: &LibusbDeviceDescriptor) -> String {
    let bus = unsafe { libusb_get_bus_number(dev) };
    let addr = unsafe { libusb_get_device_address(dev) };
    format!(
        "bus{}-addr{}-{:04x}:{:04x}",
        bus, addr, desc.id_vendor, desc.id_product
    )
}

fn find_bulk_endpoints(alt: &LibusbInterfaceDescriptor) -> Option<(u8, u8)> {
    if alt.endpoint.is_null() || alt.b_num_endpoints == 0 {
        return None;
    }
    let endpoints = unsafe { std::slice::from_raw_parts(alt.endpoint, alt.b_num_endpoints as usize) };
    let mut in_ep = 0u8;
    let mut out_ep = 0u8;
    for ep in endpoints {
        if (ep.bm_attributes & LIBUSB_TRANSFER_TYPE_MASK) != LIBUSB_TRANSFER_TYPE_BULK {
            continue;
        }
        if (ep.b_endpoint_address & LIBUSB_ENDPOINT_DIR_MASK) == LIBUSB_ENDPOINT_IN {
            if in_ep == 0 {
                in_ep = ep.b_endpoint_address;
            }
        } else if out_ep == 0 {
            out_ep = ep.b_endpoint_address;
        }
    }
    if in_ep != 0 && out_ep != 0 {
        Some((in_ep, out_ep))
    } else {
        None
    }
}

fn find_iad_group_for_interface(extra: &[u8], ctrl_if: u8) -> Option<(u8, u8)> {
    let mut off = 0usize;
    while off.saturating_add(2) <= extra.len() {
        let dlen = extra[off] as usize;
        let dtype = extra[off + 1];
        if dlen < 2 || off.saturating_add(dlen) > extra.len() {
            break;
        }
        if dtype == USB_DESC_IAD && dlen >= 8 {
            let first = extra[off + 2];
            let count = extra[off + 3];
            let ctrl_u = ctrl_if as u32;
            if ctrl_u >= first as u32 && ctrl_u < (first as u32) + (count as u32) {
                return Some((first, count));
            }
        }
        off += dlen;
    }
    None
}

unsafe fn extra_slice(ptr: *const u8, len: i32) -> &'static [u8] {
    if ptr.is_null() || len <= 0 {
        &[]
    } else {
        std::slice::from_raw_parts(ptr, len as usize)
    }
}

fn discover_rndis_interface(device: *mut LibusbDevice) -> Option<DiscoveredRndisInterface> {
    let mut cfg: *mut LibusbConfigDescriptor = std::ptr::null_mut();
    let rc = unsafe { libusb_get_active_config_descriptor(device, &mut cfg) };
    if rc != LIBUSB_SUCCESS || cfg.is_null() {
        let rc0 = unsafe { libusb_get_config_descriptor(device, 0, &mut cfg) };
        if rc0 != LIBUSB_SUCCESS || cfg.is_null() {
            return None;
        }
    }

    struct CfgGuard(*mut LibusbConfigDescriptor);
    impl Drop for CfgGuard {
        fn drop(&mut self) {
            unsafe { libusb_free_config_descriptor(self.0) };
        }
    }
    let _guard = CfgGuard(cfg);

    let cfg_ref = unsafe { &*cfg };
    if cfg_ref.interface.is_null() || cfg_ref.b_num_interfaces == 0 {
        return None;
    }
    let interfaces =
        unsafe { std::slice::from_raw_parts(cfg_ref.interface, cfg_ref.b_num_interfaces as usize) };
    let cfg_extra = unsafe { extra_slice(cfg_ref.extra, cfg_ref.extra_length) };

    for (i, iface) in interfaces.iter().enumerate() {
        if iface.altsetting.is_null() || iface.num_altsetting <= 0 {
            continue;
        }
        let alts =
            unsafe { std::slice::from_raw_parts(iface.altsetting, iface.num_altsetting as usize) };
        for alt in alts {
            if !is_rndis_control_class(
                alt.b_interface_class,
                alt.b_interface_sub_class,
                alt.b_interface_protocol,
            ) {
                continue;
            }

            // Case 1: single composite interface carrying Bulk IN/OUT directly.
            if let Some((in_ep, out_ep)) = find_bulk_endpoints(alt) {
                return Some(DiscoveredRndisInterface {
                    control_interface: alt.b_interface_number,
                    data_interface: alt.b_interface_number,
                    bulk_in_ep: in_ep,
                    bulk_out_ep: out_ep,
                    separate_data_interface: false,
                });
            }

            // Case 2: IAD-grouped CDC Data (0x0A) interface.
            let alt_extra = unsafe { extra_slice(alt.extra, alt.extra_length) };
            let iad_group = find_iad_group_for_interface(cfg_extra, alt.b_interface_number)
                .or_else(|| find_iad_group_for_interface(alt_extra, alt.b_interface_number));

            let try_data_iface = |j: usize, enforce_iad: bool| -> Option<DiscoveredRndisInterface> {
                if j == i || j >= interfaces.len() {
                    return None;
                }
                let d_iface = &interfaces[j];
                if d_iface.altsetting.is_null() || d_iface.num_altsetting <= 0 {
                    return None;
                }
                let d_alts = unsafe {
                    std::slice::from_raw_parts(d_iface.altsetting, d_iface.num_altsetting as usize)
                };
                for d_alt in d_alts {
                    if d_alt.b_interface_class != 0x0A {
                        continue;
                    }
                    if enforce_iad {
                        if let Some((first, count)) = iad_group {
                            let num = d_alt.b_interface_number as u32;
                            if num < first as u32 || num >= (first as u32) + (count as u32) {
                                continue;
                            }
                        }
                    }
                    if let Some((in_ep, out_ep)) = find_bulk_endpoints(d_alt) {
                        return Some(DiscoveredRndisInterface {
                            control_interface: alt.b_interface_number,
                            data_interface: d_alt.b_interface_number,
                            bulk_in_ep: in_ep,
                            bulk_out_ep: out_ep,
                            separate_data_interface: true,
                        });
                    }
                }
                None
            };

            if let Some(found) = try_data_iface(i + 1, true) {
                return Some(found);
            }
            for j in 0..interfaces.len() {
                if let Some(found) = try_data_iface(j, true) {
                    return Some(found);
                }
            }
            // Fallback: ignore IAD bounds if a gadget omitted proper IAD.
            if iad_group.is_some() {
                for j in 0..interfaces.len() {
                    if let Some(found) = try_data_iface(j, false) {
                        return Some(found);
                    }
                }
            }
        }
    }
    None
}

struct ModeState {
    routing_mode: RoutingMode,
    mode_change_pending: bool,
}

struct DhcpStateBox {
    client: DhcpClient,
    pending_rx_frames: VecDeque<Vec<u8>>,
}

#[derive(Default)]
struct SessionStatus {
    cached_interface_name: String,
    cached_peer_name: String,
    ip: String,
    netmask: String,
    gateway: String,
    state: String,
    last_error: String,
}

#[derive(Default)]
struct TxState {
    transfers_stopping: bool,
    tx_queue: VecDeque<Vec<u8>>,
    out_slot_busy: Vec<bool>,
    out_buffers: Vec<Vec<u8>>,
    out_transfers: Vec<SendPtr<LibusbTransfer>>,
    in_slot_busy: Vec<bool>,
    in_buffers: Vec<Vec<u8>>,
    in_transfers: Vec<SendPtr<LibusbTransfer>>,
}

struct InCtx {
    owner: Arc<Session>,
    slot: usize,
}

struct OutCtx {
    owner: Arc<Session>,
    slot: usize,
}

struct UsbParams {
    handle: SendPtr<LibusbDeviceHandle>,
    ifaces: DiscoveredRndisInterface,
    device_label: String,
    ctrl_claimed: bool,
    data_claimed: bool,
    max_transfer_size: u32,
    max_packets_per_transfer: u32,
    alignment_factor: u32,
    host_mac: [u8; 6],
}

struct Session {
    usb: Mutex<UsbParams>,
    request_id: AtomicU32,

    bridge: Mutex<FethBpfBridge>,
    bpf_writer: BpfFrameWriter,
    dhcp: Mutex<DhcpStateBox>,
    mode: Mutex<ModeState>,
    status: Mutex<SessionStatus>,
    tx: Mutex<TxState>,

    stop_requested: AtomicBool,
    finished: AtomicBool,
    fatal_usb_error: AtomicBool,
    active_in_transfers: AtomicI32,
    active_out_transfers: AtomicI32,
    rx_bytes: AtomicU64,
    tx_bytes: AtomicU64,

    io_thread: Mutex<Option<JoinHandle<()>>>,
}

impl Session {
    #[allow(clippy::too_many_arguments)]
    fn new(
        handle: *mut LibusbDeviceHandle,
        ifaces: DiscoveredRndisInterface,
        device_label: String,
        managed_path: String,
        mode: RoutingMode,
        seed: u32,
    ) -> Arc<Self> {
        let initial_mac = [0x02, 0x44, 0x4D, 0x00, 0x00, 0x01];
        let bridge = FethBpfBridge::new(managed_path);
        let bpf_writer = bridge.writer();
        Arc::new(Self {
            usb: Mutex::new(UsbParams {
                handle: SendPtr(handle),
                ifaces,
                device_label,
                ctrl_claimed: false,
                data_claimed: false,
                max_transfer_size: 16_384,
                max_packets_per_transfer: 1,
                alignment_factor: 0,
                host_mac: initial_mac,
            }),
            request_id: AtomicU32::new(1),
            bridge: Mutex::new(bridge),
            bpf_writer,
            dhcp: Mutex::new(DhcpStateBox {
                client: DhcpClient::new(initial_mac, seed),
                pending_rx_frames: VecDeque::new(),
            }),
            mode: Mutex::new(ModeState {
                routing_mode: mode,
                mode_change_pending: false,
            }),
            status: Mutex::new(SessionStatus {
                state: "initializing".to_string(),
                ..Default::default()
            }),
            tx: Mutex::new(TxState::default()),
            stop_requested: AtomicBool::new(false),
            finished: AtomicBool::new(false),
            fatal_usb_error: AtomicBool::new(false),
            active_in_transfers: AtomicI32::new(0),
            active_out_transfers: AtomicI32::new(0),
            rx_bytes: AtomicU64::new(0),
            tx_bytes: AtomicU64::new(0),
            io_thread: Mutex::new(None),
        })
    }

    fn next_request_id(&self) -> u32 {
        self.request_id.fetch_add(1, Ordering::Relaxed)
    }

    fn cache_bridge_names(&self) {
        let (iface, peer) = {
            let b = self.bridge.lock().unwrap_or_else(|e| e.into_inner());
            (b.interface_name().to_string(), b.peer_name().to_string())
        };
        let mut s = self.status.lock().unwrap_or_else(|e| e.into_inner());
        s.cached_interface_name = iface;
        s.cached_peer_name = peer;
    }

    fn clear_cached_bridge_names(&self) {
        let mut s = self.status.lock().unwrap_or_else(|e| e.into_inner());
        s.cached_interface_name.clear();
        s.cached_peer_name.clear();
    }

    fn set_status_state(&self, new_state: &str, err: &str) {
        let mut s = self.status.lock().unwrap_or_else(|e| e.into_inner());
        s.state = new_state.to_string();
        if !err.is_empty() {
            s.last_error = err.to_string();
        }
    }

    fn apply_routing_mode_request(&self, next: RoutingMode) {
        let mut m = self.mode.lock().unwrap_or_else(|e| e.into_inner());
        if m.routing_mode != next {
            m.routing_mode = next;
            m.mode_change_pending = true;
        }
    }

    fn snapshot(&self) -> ActiveInterfaceStatus {
        let (mac, device_label) = {
            let u = self.usb.lock().unwrap_or_else(|e| e.into_inner());
            (format_mac_address(&u.host_mac), u.device_label.clone())
        };
        let routing_mode = self
            .mode
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .routing_mode;
        let s = self.status.lock().unwrap_or_else(|e| e.into_inner());
        ActiveInterfaceStatus {
            interface_name: s.cached_interface_name.clone(),
            peer_name: s.cached_peer_name.clone(),
            ip: s.ip.clone(),
            netmask: s.netmask.clone(),
            gateway: s.gateway.clone(),
            mac,
            device_label,
            state: s.state.clone(),
            routing_mode,
            rx_bytes: self.rx_bytes.load(Ordering::Relaxed),
            tx_bytes: self.tx_bytes.load(Ordering::Relaxed),
        }
    }

    fn enqueue_tx_frame(self: &Arc<Self>, frame: Vec<u8>) {
        if self.stop_requested.load(Ordering::Acquire)
            || !(MIN_ETHERNET_FRAME_SIZE..=MAX_ETHERNET_FRAME_SIZE).contains(&frame.len())
        {
            return;
        }
        let mut tx = self.tx.lock().unwrap_or_else(|e| e.into_inner());
        if tx.transfers_stopping || self.stop_requested.load(Ordering::Acquire) {
            return;
        }
        if tx.tx_queue.len() >= MAX_TX_QUEUE_FRAMES {
            tx.tx_queue.pop_front();
        }
        tx.tx_queue.push_back(frame);
        self.pump_tx_locked(&mut tx);
    }

    fn pump_tx_locked(self: &Arc<Self>, tx: &mut TxState) {
        if tx.transfers_stopping || self.stop_requested.load(Ordering::Acquire) {
            return;
        }
        let (handle, bulk_out_ep, max_xfer_size, max_pkts, align_factor) = {
            let u = self.usb.lock().unwrap_or_else(|e| e.into_inner());
            (
                u.handle,
                u.ifaces.bulk_out_ep,
                u.max_transfer_size as usize,
                u.max_packets_per_transfer,
                u.alignment_factor,
            )
        };
        if handle.is_null() {
            return;
        }

        let max_batch = (max_pkts.max(1) as usize).min(16);
        for slot in 0..tx.out_transfers.len() {
            if tx.tx_queue.is_empty() {
                break;
            }
            if tx.out_slot_busy[slot] || tx.out_transfers[slot].is_null() {
                continue;
            }
            let mut batch = Vec::with_capacity(max_batch);
            while batch.len() < max_batch {
                if let Some(f) = tx.tx_queue.pop_front() {
                    batch.push(f);
                } else {
                    break;
                }
            }
            let (mut bulk, encoded) =
                encode_rndis_aggregated_packets(&batch, max_xfer_size, max_pkts, align_factor);
            // Put back any frames that did not fit this transfer.
            for frame in batch.into_iter().skip(encoded).rev() {
                tx.tx_queue.push_front(frame);
            }
            if bulk.is_empty() {
                continue;
            }
            // Per MS-RNDIS (and Linux f_rndis / rndis_host), pad exact 512B
            // multiples with a 1-byte zero so the gadget commits immediately.
            if (bulk.len() % 512) == 0 {
                bulk.push(0);
            }

            tx.out_buffers[slot] = bulk;
            let buf_ptr = tx.out_buffers[slot].as_mut_ptr();
            let buf_len = tx.out_buffers[slot].len() as i32;
            let xfer = tx.out_transfers[slot].get();
            let ctx = Box::into_raw(Box::new(OutCtx {
                owner: Arc::clone(self),
                slot,
            }));
            unsafe {
                fill_bulk_transfer(
                    xfer,
                    handle.get(),
                    bulk_out_ep,
                    buf_ptr,
                    buf_len,
                    Some(Self::on_bulk_out),
                    ctx as *mut c_void,
                    2000,
                );
            }
            tx.out_slot_busy[slot] = true;
            self.active_out_transfers.fetch_add(1, Ordering::AcqRel);
            let rc = unsafe { libusb_submit_transfer(xfer) };
            if rc != LIBUSB_SUCCESS {
                tx.out_slot_busy[slot] = false;
                unsafe {
                    (*xfer).user_data = std::ptr::null_mut();
                    drop(Box::from_raw(ctx));
                }
                self.active_out_transfers.fetch_sub(1, Ordering::AcqRel);
                if rc == LIBUSB_ERROR_NO_DEVICE {
                    self.fatal_usb_error.store(true, Ordering::Release);
                    self.stop_requested.store(true, Ordering::Release);
                    tx.transfers_stopping = true;
                }
                break;
            }
        }
    }

    extern "C" fn on_bulk_in(xfer: *mut LibusbTransfer) {
        if xfer.is_null() {
            return;
        }
        let ctx = unsafe {
            let raw = (*xfer).user_data as *mut InCtx;
            if raw.is_null() {
                return;
            }
            Box::from_raw(raw)
        };
        let self_arc = Arc::clone(&ctx.owner);
        let slot = ctx.slot;

        let (status, actual_len, buf_ptr) =
            unsafe { ((*xfer).status, (*xfer).actual_length, (*xfer).buffer) };
        if status == LIBUSB_TRANSFER_COMPLETED && actual_len > 0 && !buf_ptr.is_null() {
            let bulk = unsafe { std::slice::from_raw_parts(buf_ptr, actual_len as usize) };
            let decoded = decode_rndis_packet_msgs(bulk);
            if decoded.status == RndisDecodeStatus::Ok || !decoded.frames.is_empty() {
                for frame in decoded.frames {
                    self_arc
                        .rx_bytes
                        .fetch_add(frame.len() as u64, Ordering::Relaxed);
                    self_arc.handle_rx_ethernet_frame(frame);
                }
            }
        } else if status == LIBUSB_TRANSFER_NO_DEVICE {
            self_arc.fatal_usb_error.store(true, Ordering::Release);
            self_arc.stop_requested.store(true, Ordering::Release);
        }

        let handle_ok = !self_arc
            .usb
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .handle
            .is_null();

        let resubmitted = {
            let mut tx = self_arc.tx.lock().unwrap_or_else(|e| e.into_inner());
            if !tx.transfers_stopping && !self_arc.stop_requested.load(Ordering::Acquire) && handle_ok
            {
                let rc = unsafe { libusb_submit_transfer(xfer) };
                if rc == LIBUSB_SUCCESS {
                    // Keep ownership of `ctx` with the in-flight transfer.
                    let _ = Box::into_raw(ctx);
                    return;
                }
                if rc == LIBUSB_ERROR_NO_DEVICE {
                    self_arc.fatal_usb_error.store(true, Ordering::Release);
                    self_arc.stop_requested.store(true, Ordering::Release);
                    tx.transfers_stopping = true;
                }
            }
            if slot < tx.in_slot_busy.len() {
                tx.in_slot_busy[slot] = false;
            }
            unsafe {
                (*xfer).user_data = std::ptr::null_mut();
            }
            false
        };

        if !resubmitted {
            self_arc
                .active_in_transfers
                .fetch_sub(1, Ordering::AcqRel);
            drop(ctx);
        }
    }

    extern "C" fn on_bulk_out(xfer: *mut LibusbTransfer) {
        if xfer.is_null() {
            return;
        }
        let ctx = unsafe {
            let raw = (*xfer).user_data as *mut OutCtx;
            if raw.is_null() {
                return;
            }
            Box::from_raw(raw)
        };
        let self_arc = Arc::clone(&ctx.owner);
        let slot = ctx.slot;

        let (status, actual_len) = unsafe { ((*xfer).status, (*xfer).actual_length) };
        if status == LIBUSB_TRANSFER_COMPLETED && actual_len > 0 {
            self_arc
                .tx_bytes
                .fetch_add(actual_len as u64, Ordering::Relaxed);
        } else if status == LIBUSB_TRANSFER_NO_DEVICE {
            self_arc.fatal_usb_error.store(true, Ordering::Release);
            self_arc.stop_requested.store(true, Ordering::Release);
        }

        {
            let mut tx = self_arc.tx.lock().unwrap_or_else(|e| e.into_inner());
            unsafe {
                (*xfer).user_data = std::ptr::null_mut();
            }
            if slot < tx.out_slot_busy.len() {
                tx.out_slot_busy[slot] = false;
            }
            self_arc.pump_tx_locked(&mut tx);
        }
        // Decrement strictly after releasing `tx` mutex and finishing pump.
        self_arc
            .active_out_transfers
            .fetch_sub(1, Ordering::AcqRel);
        drop(ctx);
    }

    fn handle_rx_ethernet_frame(self: &Arc<Self>, frame: &[u8]) {
        let mode = self
            .mode
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .routing_mode;
        if mode == RoutingMode::DirectOnly {
            if is_dhcp_ethernet_frame(frame) {
                let mut d = self.dhcp.lock().unwrap_or_else(|e| e.into_inner());
                if d.pending_rx_frames.len() >= MAX_PENDING_DHCP_RX_FRAMES {
                    d.pending_rx_frames.pop_front();
                }
                d.pending_rx_frames.push_back(frame.to_vec());
                return;
            }
            let leased_ip = {
                let d = self.dhcp.lock().unwrap_or_else(|e| e.into_inner());
                if d.client.lease().valid {
                    d.client.lease().ip_be
                } else {
                    0
                }
            };
            if leased_ip != 0 {
                let host_mac = self
                    .usb
                    .lock()
                    .unwrap_or_else(|e| e.into_inner())
                    .host_mac;
                if let Some(arp_reply) = handle_arp_request_for_ip(frame, host_mac, leased_ip) {
                    self.enqueue_tx_frame(arp_reply);
                }
            }
        }
        // Write via the lock-free-from-`bridge` writer handle so RX frames on
        // the shared usb_event_thread never stall behind `read_frames(20, ...)`
        // or `ifconfig`/`ipconfig` subprocesses.
        let _ = self.bpf_writer.write_frame(frame);
    }

    fn apply_dhcp_action(self: &Arc<Self>, action: DhcpAction) {
        if !action.tx_ethernet_frame.is_empty() {
            self.enqueue_tx_frame(action.tx_ethernet_frame);
        }
        if action.lease_lost {
            let prev_ip = {
                let mut s = self.status.lock().unwrap_or_else(|e| e.into_inner());
                let prev = std::mem::take(&mut s.ip);
                s.netmask.clear();
                s.gateway.clear();
                s.state = "dhcp_renewing".to_string();
                prev
            };
            let mut b = self.bridge.lock().unwrap_or_else(|e| e.into_inner());
            b.clear_ip_config(&prev_ip);
        }
        if action.lease_acquired {
            let ip_s = action.lease.ip_string();
            let mask_s = action.lease.netmask_string();
            let gw_s = action.lease.gateway_string();
            let cfg_res = {
                let mut b = self.bridge.lock().unwrap_or_else(|e| e.into_inner());
                b.configure_direct_ipv4(&ip_s, &mask_s)
            };
            match cfg_res {
                Ok(()) => {
                    let mut s = self.status.lock().unwrap_or_else(|e| e.into_inner());
                    s.ip = ip_s;
                    s.netmask = mask_s;
                    s.gateway = gw_s;
                    s.state = "connected".to_string();
                    s.last_error.clear();
                }
                Err(err) => self.set_status_state("ip_config_error", &err),
            }
            if !action.arp_frame.is_empty() {
                self.enqueue_tx_frame(action.arp_frame);
            }
            let host_mac = self
                .usb
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .host_mac;
            self.enqueue_tx_frame(build_gratuitous_arp_frame(host_mac, action.lease.ip_be));
        }
    }

    fn start_usb_transfers(self: &Arc<Self>) -> bool {
        let (handle, bulk_in_ep, max_xfer_size) = {
            let u = self.usb.lock().unwrap_or_else(|e| e.into_inner());
            (u.handle, u.ifaces.bulk_in_ep, u.max_transfer_size as usize)
        };
        if handle.is_null() {
            return false;
        }
        let mut tx = self.tx.lock().unwrap_or_else(|e| e.into_inner());
        if tx.transfers_stopping || self.stop_requested.load(Ordering::Acquire) {
            return false;
        }

        let in_buf_size = max_xfer_size.clamp(16_384, 32_768);
        tx.in_buffers = (0..BULK_IN_POOL_SIZE)
            .map(|_| vec![0u8; in_buf_size])
            .collect();
        tx.in_slot_busy = vec![false; BULK_IN_POOL_SIZE];
        tx.in_transfers = vec![SendPtr::null(); BULK_IN_POOL_SIZE];

        tx.out_buffers = vec![Vec::new(); BULK_OUT_POOL_SIZE];
        tx.out_slot_busy = vec![false; BULK_OUT_POOL_SIZE];
        tx.out_transfers = vec![SendPtr::null(); BULK_OUT_POOL_SIZE];

        for slot in &mut tx.out_transfers {
            let xfer = unsafe { libusb_alloc_transfer(0) };
            if xfer.is_null() {
                return false;
            }
            *slot = SendPtr(xfer);
        }

        let mut submitted = 0usize;
        for i in 0..BULK_IN_POOL_SIZE {
            let xfer = unsafe { libusb_alloc_transfer(0) };
            if xfer.is_null() {
                break;
            }
            let buf_ptr = tx.in_buffers[i].as_mut_ptr();
            let buf_len = tx.in_buffers[i].len() as i32;
            let ctx = Box::into_raw(Box::new(InCtx {
                owner: Arc::clone(self),
                slot: i,
            }));
            unsafe {
                fill_bulk_transfer(
                    xfer,
                    handle.get(),
                    bulk_in_ep,
                    buf_ptr,
                    buf_len,
                    Some(Self::on_bulk_in),
                    ctx as *mut c_void,
                    0,
                );
            }
            tx.in_transfers[i] = SendPtr(xfer);
            tx.in_slot_busy[i] = true;
            self.active_in_transfers.fetch_add(1, Ordering::AcqRel);
            let rc = unsafe { libusb_submit_transfer(xfer) };
            if rc == LIBUSB_SUCCESS {
                submitted += 1;
            } else {
                tx.in_slot_busy[i] = false;
                unsafe {
                    (*xfer).user_data = std::ptr::null_mut();
                    drop(Box::from_raw(ctx));
                    libusb_free_transfer(xfer);
                }
                tx.in_transfers[i] = SendPtr::null();
                self.active_in_transfers.fetch_sub(1, Ordering::AcqRel);
            }
        }
        submitted > 0
    }

    fn cancel_and_free_transfers(&self) -> bool {
        self.stop_requested.store(true, Ordering::Release);
        let issue_cancels = || {
            let mut tx = self.tx.lock().unwrap_or_else(|e| e.into_inner());
            tx.transfers_stopping = true;
            for i in 0..tx.in_transfers.len() {
                if !tx.in_transfers[i].is_null() && tx.in_slot_busy.get(i) == Some(&true) {
                    unsafe {
                        libusb_cancel_transfer(tx.in_transfers[i].get());
                    }
                }
            }
            for i in 0..tx.out_transfers.len() {
                if !tx.out_transfers[i].is_null() && tx.out_slot_busy.get(i) == Some(&true) {
                    unsafe {
                        libusb_cancel_transfer(tx.out_transfers[i].get());
                    }
                }
            }
        };
        issue_cancels();

        let deadline = Instant::now() + Duration::from_millis(1500);
        let mut next_recancel = Instant::now() + Duration::from_millis(100);
        while (self.active_in_transfers.load(Ordering::Acquire) > 0
            || self.active_out_transfers.load(Ordering::Acquire) > 0)
            && Instant::now() < deadline
        {
            thread::sleep(Duration::from_millis(5));
            let now = Instant::now();
            if now >= next_recancel {
                issue_cancels();
                next_recancel = now + Duration::from_millis(100);
            }
        }

        let mut any_stuck = false;
        let mut tx = self.tx.lock().unwrap_or_else(|e| e.into_inner());
        for i in 0..tx.in_transfers.len() {
            let xfer = tx.in_transfers[i];
            if !xfer.is_null() {
                let busy = tx.in_slot_busy.get(i) == Some(&true);
                if !busy {
                    unsafe { libusb_free_transfer(xfer.get()) };
                } else {
                    any_stuck = true;
                }
                tx.in_transfers[i] = SendPtr::null();
            }
        }
        for i in 0..tx.out_transfers.len() {
            let xfer = tx.out_transfers[i];
            if !xfer.is_null() {
                let busy = tx.out_slot_busy.get(i) == Some(&true);
                if !busy {
                    unsafe { libusb_free_transfer(xfer.get()) };
                } else {
                    any_stuck = true;
                }
                tx.out_transfers[i] = SendPtr::null();
            }
        }
        if self.active_in_transfers.load(Ordering::Acquire) > 0
            || self.active_out_transfers.load(Ordering::Acquire) > 0
        {
            any_stuck = true;
        }
        !any_stuck
    }

    fn send_rndis_control_with_policy(
        &self,
        msg: &[u8],
        policy: RndisControlPolicy,
    ) -> Result<Vec<u8>, String> {
        if self.stop_requested.load(Ordering::Acquire) {
            return Err("RNDIS control transfer cancelled".to_string());
        }
        let (handle, ctrl_if) = {
            let u = self.usb.lock().unwrap_or_else(|e| e.into_inner());
            (u.handle, u.ifaces.control_interface)
        };
        if handle.is_null() {
            return Err("USB device handle is closed".to_string());
        }
        let mut req_copy = msg.to_vec();
        let send_rc = unsafe {
            libusb_control_transfer(
                handle.get(),
                BM_REQ_CLASS_IFACE_OUT,
                USB_REQ_SEND_ENCAPSULATED,
                0,
                ctrl_if as u16,
                req_copy.as_mut_ptr(),
                req_copy.len() as u16,
                policy.send_timeout_ms,
            )
        };
        if send_rc < 0 {
            return Err(format!(
                "SEND_ENCAPSULATED_COMMAND failed: {}",
                libusb_ffi::error_name(send_rc)
            ));
        }

        run_rndis_control_poll_loop(
            policy,
            &self.stop_requested,
            |timeout_ms, buf| unsafe {
                libusb_control_transfer(
                    handle.get(),
                    BM_REQ_CLASS_IFACE_IN,
                    USB_REQ_GET_ENCAPSULATED,
                    0,
                    ctrl_if as u16,
                    buf.as_mut_ptr(),
                    buf.len() as u16,
                    timeout_ms,
                )
            },
            sleep_interruptible,
        )
    }

    fn drain_pending_dhcp_rx(self: &Arc<Self>, now_ms: u64) {
        let batch: VecDeque<Vec<u8>> = {
            let mut d = self.dhcp.lock().unwrap_or_else(|e| e.into_inner());
            if d.pending_rx_frames.is_empty() {
                return;
            }
            std::mem::take(&mut d.pending_rx_frames)
        };
        for frame in batch {
            let action = {
                let mut d = self.dhcp.lock().unwrap_or_else(|e| e.into_inner());
                d.client.on_ethernet_frame(&frame, now_ms)
            };
            self.apply_dhcp_action(action);
        }
    }

    fn run_io_loop(self: Arc<Self>) {
        let mut active_mode = self
            .mode
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .routing_mode;
        let host_mac = self
            .usb
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .host_mac;

        if active_mode == RoutingMode::DirectOnly {
            self.set_status_state("dhcp_discovering", "");
            let action = {
                let mut d = self.dhcp.lock().unwrap_or_else(|e| e.into_inner());
                d.client = DhcpClient::new(host_mac, random_u32());
                let now = steady_now_ms();
                d.client.reset(now);
                d.client.tick(now)
            };
            self.apply_dhcp_action(action);
        } else {
            let res = self
                .bridge
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .configure_share_internet_dhcp();
            match res {
                Ok(()) => self.set_status_state("system_dhcp", ""),
                Err(err) => self.set_status_state("ip_config_error", &err),
            }
        }

        let mut last_ip_poll_ms = 0u64;
        let mut last_keepalive_ms = steady_now_ms();
        let mut last_arp_ping_ms = steady_now_ms();
        let mut consecutive_keepalive_failures = 0u32;
        let mut bpf_frames = Vec::new();

        while !self.stop_requested.load(Ordering::Acquire) {
            let mode_switch = {
                let mut m = self.mode.lock().unwrap_or_else(|e| e.into_inner());
                if m.mode_change_pending {
                    m.mode_change_pending = false;
                    Some(m.routing_mode)
                } else {
                    None
                }
            };
            if let Some(next_mode) = mode_switch {
                let prev_ip = {
                    let mut s = self.status.lock().unwrap_or_else(|e| e.into_inner());
                    let prev = std::mem::take(&mut s.ip);
                    s.netmask.clear();
                    s.gateway.clear();
                    prev
                };
                self.bridge
                    .lock()
                    .unwrap_or_else(|e| e.into_inner())
                    .clear_ip_config(&prev_ip);
                active_mode = next_mode;
                if active_mode == RoutingMode::DirectOnly {
                    self.set_status_state("dhcp_discovering", "");
                    let action = {
                        let mut d = self.dhcp.lock().unwrap_or_else(|e| e.into_inner());
                        d.pending_rx_frames.clear();
                        d.client = DhcpClient::new(host_mac, random_u32());
                        let now = steady_now_ms();
                        d.client.reset(now);
                        d.client.tick(now)
                    };
                    self.apply_dhcp_action(action);
                } else {
                    self.dhcp
                        .lock()
                        .unwrap_or_else(|e| e.into_inner())
                        .pending_rx_frames
                        .clear();
                    let res = self
                        .bridge
                        .lock()
                        .unwrap_or_else(|e| e.into_inner())
                        .configure_share_internet_dhcp();
                    match res {
                        Ok(()) => self.set_status_state("system_dhcp", ""),
                        Err(err) => self.set_status_state("ip_config_error", &err),
                    }
                }
            }

            if active_mode == RoutingMode::DirectOnly {
                self.drain_pending_dhcp_rx(steady_now_ms());
            }

            let read_res = self
                .bridge
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .read_frames(20, &mut bpf_frames);
            if read_res.is_err() {
                self.fatal_usb_error.store(true, Ordering::Release);
                break;
            }
            for frame in bpf_frames.drain(..) {
                self.enqueue_tx_frame(frame);
            }

            let now_ms = steady_now_ms();
            if active_mode == RoutingMode::DirectOnly {
                self.drain_pending_dhcp_rx(now_ms);
                let (action, lease_ip, lease_gw) = {
                    let mut d = self.dhcp.lock().unwrap_or_else(|e| e.into_inner());
                    let a = d.client.tick(now_ms);
                    let (ip, gw) = if d.client.lease().valid {
                        (d.client.lease().ip_be, d.client.lease().router_be)
                    } else {
                        (0, 0)
                    };
                    (a, ip, gw)
                };
                self.apply_dhcp_action(action);
                if lease_ip != 0 && now_ms.saturating_sub(last_arp_ping_ms) >= 30_000 {
                    last_arp_ping_ms = now_ms;
                    if lease_gw != 0 {
                        self.enqueue_tx_frame(build_arp_request_frame(
                            host_mac, lease_ip, lease_gw,
                        ));
                    }
                }
            } else if now_ms.saturating_sub(last_ip_poll_ms) >= 1000 {
                last_ip_poll_ms = now_ms;
                let assigned = self
                    .bridge
                    .lock()
                    .unwrap_or_else(|e| e.into_inner())
                    .query_assigned_ipv4();
                if let Some((cur_ip, cur_mask)) = assigned {
                    let mut s = self.status.lock().unwrap_or_else(|e| e.into_inner());
                    s.ip = cur_ip;
                    s.netmask = cur_mask;
                    s.state = "connected".to_string();
                }
            }

            if now_ms.saturating_sub(last_keepalive_ms) >= 5000 {
                last_keepalive_ms = now_ms;
                let msg = encode_rndis_keepalive(self.next_request_id());
                let ok = self
                    .send_rndis_control_with_policy(&msg, RNDIS_KEEPALIVE_CONTROL_POLICY)
                    .ok()
                    .and_then(|resp| decode_rndis_keepalive_cmplt(&resp))
                    .is_some();
                if self.stop_requested.load(Ordering::Acquire) {
                    break;
                }
                if ok {
                    consecutive_keepalive_failures = 0;
                } else {
                    consecutive_keepalive_failures += 1;
                    if consecutive_keepalive_failures >= 3 {
                        self.set_status_state("disconnected", "RNDIS keepalive failed");
                        self.fatal_usb_error.store(true, Ordering::Release);
                        break;
                    }
                }
            }
        }

        self.stop_requested.store(true, Ordering::Release);
        self.finished.store(true, Ordering::Release);
    }

    fn shutdown(&self) -> bool {
        self.stop_requested.store(true, Ordering::Release);
        let handle_join = self
            .io_thread
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .take();
        if let Some(j) = handle_join {
            let _ = j.join();
        }

        let all_drained = self.cancel_and_free_transfers();
        if all_drained {
            let mut u = self.usb.lock().unwrap_or_else(|e| e.into_inner());
            if !u.handle.is_null() {
                // Best-effort RNDIS HALT before releasing interfaces.
                // NEVER call libusb_reset_device()!
                let mut halt_msg = encode_rndis_halt(self.next_request_id());
                unsafe {
                    let _ = libusb_control_transfer(
                        u.handle.get(),
                        BM_REQ_CLASS_IFACE_OUT,
                        USB_REQ_SEND_ENCAPSULATED,
                        0,
                        u.ifaces.control_interface as u16,
                        halt_msg.as_mut_ptr(),
                        halt_msg.len() as u16,
                        300,
                    );
                    if u.data_claimed && u.ifaces.separate_data_interface {
                        let _ =
                            libusb_release_interface(u.handle.get(), u.ifaces.data_interface as i32);
                        u.data_claimed = false;
                    }
                    if u.ctrl_claimed {
                        let _ = libusb_release_interface(
                            u.handle.get(),
                            u.ifaces.control_interface as i32,
                        );
                        u.ctrl_claimed = false;
                    }
                    libusb_close(u.handle.get());
                }
                u.handle = SendPtr::null();
            }
        } else {
            let stuck_in = self.active_in_transfers.load(Ordering::Acquire);
            let stuck_out = self.active_out_transfers.load(Ordering::Acquire);
            eprintln!(
                "DeskMateUsbNetHelper: WARNING: {} IN / {} OUT USB transfer(s) remained undrained after 1500ms; skipping libusb_release_interface/libusb_close",
                stuck_in, stuck_out
            );
        }

        self.clear_cached_bridge_names();
        self.bridge.lock().unwrap_or_else(|e| e.into_inner()).close();
        self.finished.store(true, Ordering::Release);
        all_drained
    }
}

const CONFIG_PERSIST_ERROR_PREFIX: &str =
    "配置已在当前会话生效，但写入磁盘失败（重启后台服务后将恢复旧配置）：";

struct ManagerState {
    config: HelperConfig,
    config_persisted: bool,
    config_persist_error: String,
    tether_kit_conflict: bool,
    conflict_process: String,
    status_message: String,
    last_error: String,
    cumulative_rx_bytes: u64,
    cumulative_tx_bytes: u64,
    sessions: HashMap<String, Arc<Session>>,
}

impl ManagerState {
    fn clear_transient_error(&mut self) {
        if self.config_persisted {
            self.last_error.clear();
        } else if !self.config_persist_error.is_empty() {
            self.last_error = format!(
                "{}{}",
                CONFIG_PERSIST_ERROR_PREFIX, self.config_persist_error
            );
        }
    }

    fn refresh_status_summary(&mut self, running: bool) {
        if !running {
            self.status_message = "未启动".to_string();
            return;
        }
        if self.tether_kit_conflict {
            self.status_message = format!("检测到第三方 {}，已避让", self.conflict_process);
        } else if !self.config.enabled {
            self.status_message = "已暂停".to_string();
        } else if self.sessions.is_empty() {
            self.status_message = if self.last_error.is_empty() {
                "等待 RNDIS 设备接入".to_string()
            } else {
                self.last_error.clone()
            };
        } else {
            let mode_label = match self.config.routing_mode {
                RoutingMode::ShareInternet => "共享手机上网",
                RoutingMode::DirectOnly => "仅副屏直连",
            };
            self.status_message = format!("已桥接 {} 台设备（{}）", self.sessions.len(), mode_label);
        }
        if !self.config_persisted
            && !self.status_message.contains("未写入磁盘")
            && !self.status_message.contains("写入磁盘失败")
        {
            self.status_message
                .push_str("（配置未写入磁盘，重启后将恢复，请重试）");
        }
    }
}

struct Inner {
    config_path: String,
    managed_interfaces_path: String,
    skip_usb: bool,
    usb_ctx: Mutex<SendPtr<LibusbContext>>,
    stop_requested: AtomicBool,
    reconnect_requested: AtomicBool,
    had_undrained_transfers: AtomicBool,
    running: AtomicBool,
    state: Mutex<ManagerState>,
}

fn should_exit_libusb(had_undrained_transfers: bool, ctx_is_null: bool) -> bool {
    !ctx_is_null && !had_undrained_transfers
}

impl Inner {
    fn record_shutdown_result(&self, all_drained: bool) {
        if !all_drained {
            let was_set = self.had_undrained_transfers.swap(true, Ordering::AcqRel);
            if !was_set {
                eprintln!(
                    "DeskMateUsbNetHelper: undrained USB transfers detected; libusb_exit will be skipped and daemon restart requested"
                );
            }
            self.set_last_error(
                "USB 传输未能在超时内排空，正在重启网络共享守护进程以释放接口".to_string(),
            );
            self.stop_requested.store(true, Ordering::Release);
        }
    }

    fn teardown_all_sessions(&self) {
        let to_close: Vec<Arc<Session>> = {
            let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
            let drained: Vec<Arc<Session>> = st.sessions.drain().map(|(_, s)| s).collect();
            for session in &drained {
                st.cumulative_rx_bytes = st
                    .cumulative_rx_bytes
                    .saturating_add(session.rx_bytes.load(Ordering::Relaxed));
                st.cumulative_tx_bytes = st
                    .cumulative_tx_bytes
                    .saturating_add(session.tx_bytes.load(Ordering::Relaxed));
            }
            st.refresh_status_summary(self.running.load(Ordering::Acquire));
            drained
        };
        let mut any_undrained = false;
        for session in to_close {
            if !session.shutdown() {
                any_undrained = true;
            }
        }
        if any_undrained {
            self.record_shutdown_result(false);
        }
    }

    fn reap_stopped_sessions(&self) {
        let to_close: Vec<Arc<Session>> = {
            let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
            let dead_keys: Vec<String> = st
                .sessions
                .iter()
                .filter(|(_, s)| {
                    s.finished.load(Ordering::Acquire) || s.fatal_usb_error.load(Ordering::Acquire)
                })
                .map(|(k, _)| k.clone())
                .collect();
            let mut list = Vec::with_capacity(dead_keys.len());
            for k in dead_keys {
                if let Some(s) = st.sessions.remove(&k) {
                    st.cumulative_rx_bytes = st
                        .cumulative_rx_bytes
                        .saturating_add(s.rx_bytes.load(Ordering::Relaxed));
                    st.cumulative_tx_bytes = st
                        .cumulative_tx_bytes
                        .saturating_add(s.tx_bytes.load(Ordering::Relaxed));
                    list.push(s);
                }
            }
            list
        };
        let mut any_undrained = false;
        for s in to_close {
            if !s.shutdown() {
                any_undrained = true;
            }
        }
        if any_undrained {
            self.record_shutdown_result(false);
        }
    }

    fn initialize_rndis_device(&self, session: &Arc<Session>) -> Result<(), String> {
        // 1. INITIALIZE
        let init_msg = encode_rndis_initialize(session.next_request_id(), DEFAULT_MAX_TRANSFER_SIZE);
        let init_resp = session.send_rndis_control_with_policy(&init_msg, RNDIS_INIT_CONTROL_POLICY)?;
        let init_cmplt = decode_rndis_initialize_cmplt(&init_resp)
            .filter(|c| c.status == RNDIS_STATUS_SUCCESS)
            .ok_or_else(|| "RNDIS INITIALIZE rejected".to_string())?;

        {
            let mut u = session.usb.lock().unwrap_or_else(|e| e.into_inner());
            u.max_transfer_size = init_cmplt.max_transfer_size.clamp(2048, 65_536);
            u.max_packets_per_transfer = init_cmplt.max_packets_per_transfer.max(1);
            u.alignment_factor = init_cmplt.packet_alignment_factor;
        }

        // 2. QUERY OID_802_3_CURRENT_ADDRESS
        let mut dev_mac = [0u8; 6];
        let mac_query = encode_rndis_query(session.next_request_id(), OID_802_3_CURRENT_ADDRESS, &[]);
        if let Ok(resp) = session.send_rndis_control_with_policy(&mac_query, RNDIS_INIT_CONTROL_POLICY) {
            if let Some(qc) =
                decode_rndis_query_cmplt(&resp).filter(|c| c.status == RNDIS_STATUS_SUCCESS)
            {
                if let Some(mac) = parse_rndis_mac_address(&qc.info_buffer) {
                    dev_mac = mac;
                }
            }
        }
        let host_mac = sanitize_host_mac(dev_mac, random_u32());
        session
            .usb
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .host_mac = host_mac;

        // 3. QUERY OID_GEN_MAXIMUM_FRAME_SIZE (best-effort)
        let mtu_query = encode_rndis_query(session.next_request_id(), OID_GEN_MAXIMUM_FRAME_SIZE, &[]);
        if let Ok(resp) = session.send_rndis_control_with_policy(&mtu_query, RNDIS_INIT_CONTROL_POLICY) {
            if let Some(qc) =
                decode_rndis_query_cmplt(&resp).filter(|c| c.status == RNDIS_STATUS_SUCCESS)
            {
                let _ = parse_rndis_u32(&qc.info_buffer);
            }
        }

        // 4. QUERY OID_GEN_MEDIA_CONNECT_STATUS (best-effort)
        let media_query =
            encode_rndis_query(session.next_request_id(), OID_GEN_MEDIA_CONNECT_STATUS, &[]);
        if let Ok(resp) = session.send_rndis_control_with_policy(&media_query, RNDIS_INIT_CONTROL_POLICY) {
            if let Some(qc) =
                decode_rndis_query_cmplt(&resp).filter(|c| c.status == RNDIS_STATUS_SUCCESS)
            {
                let _ = parse_rndis_u32(&qc.info_buffer);
            }
        }

        // 5. SET OID_GEN_CURRENT_PACKET_FILTER
        let filter_msg = encode_rndis_set_u32(
            session.next_request_id(),
            OID_GEN_CURRENT_PACKET_FILTER,
            DEFAULT_PACKET_FILTER,
        );
        let filter_resp = session.send_rndis_control_with_policy(&filter_msg, RNDIS_INIT_CONTROL_POLICY)?;
        decode_rndis_set_cmplt(&filter_resp)
            .filter(|c| c.status == RNDIS_STATUS_SUCCESS)
            .ok_or_else(|| "RNDIS SET packet filter failed".to_string())?;

        Ok(())
    }

    fn set_last_error(&self, err: String) {
        let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
        st.last_error = err;
        st.refresh_status_summary(self.running.load(Ordering::Acquire));
    }

    fn scan_and_attach(&self) {
        let ctx = *self.usb_ctx.lock().unwrap_or_else(|e| e.into_inner());
        if ctx.is_null() {
            return;
        }
        let mut list: *mut *mut LibusbDevice = std::ptr::null_mut();
        let count = unsafe { libusb_get_device_list(ctx.get(), &mut list) };
        if count < 0 || list.is_null() {
            return;
        }
        struct ListGuard(*mut *mut LibusbDevice);
        impl Drop for ListGuard {
            fn drop(&mut self) {
                unsafe { libusb_free_device_list(self.0, 1) };
            }
        }
        let _guard = ListGuard(list);

        let devices = unsafe { std::slice::from_raw_parts(list, count as usize) };
        let mode = self
            .state
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .config
            .routing_mode;

        for &dev in devices {
            if self.stop_requested.load(Ordering::Acquire) {
                break;
            }
            if dev.is_null() {
                continue;
            }
            let mut desc = LibusbDeviceDescriptor::default();
            if unsafe { libusb_get_device_descriptor(dev, &mut desc) } != LIBUSB_SUCCESS {
                continue;
            }
            let Some(discovered) = discover_rndis_interface(dev) else {
                continue;
            };
            let key = make_device_key(dev, &desc);
            if self
                .state
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .sessions
                .contains_key(&key)
            {
                continue;
            }

            let mut handle: *mut LibusbDeviceHandle = std::ptr::null_mut();
            let open_rc = unsafe { libusb_open(dev, &mut handle) };
            if open_rc != LIBUSB_SUCCESS || handle.is_null() {
                if open_rc == LIBUSB_ERROR_BUSY || open_rc == LIBUSB_ERROR_ACCESS {
                    self.set_last_error(format!(
                        "USB RNDIS 接口被占用 ({})",
                        libusb_ffi::error_name(open_rc)
                    ));
                }
                continue;
            }

            unsafe {
                let _ = libusb_set_auto_detach_kernel_driver(handle, 1);
            }
            let mfg = read_ascii_string(handle, desc.i_manufacturer);
            let prod = read_ascii_string(handle, desc.i_product);
            let device_label = if !prod.is_empty() {
                prod
            } else if !mfg.is_empty() {
                mfg
            } else {
                "RNDIS 设备".to_string()
            };

            let session = Session::new(
                handle,
                discovered,
                device_label,
                self.managed_interfaces_path.clone(),
                mode,
                random_u32(),
            );

            let ctrl_rc = unsafe {
                libusb_claim_interface(handle, discovered.control_interface as i32)
            };
            if ctrl_rc != LIBUSB_SUCCESS {
                let drained = session.shutdown();
                if !drained {
                    self.record_shutdown_result(false);
                    break;
                }
                if ctrl_rc == LIBUSB_ERROR_BUSY || ctrl_rc == LIBUSB_ERROR_ACCESS {
                    self.set_last_error(format!(
                        "USB RNDIS 控制接口被占用 ({})，可能与第三方驱动冲突",
                        libusb_ffi::error_name(ctrl_rc)
                    ));
                } else {
                    self.set_last_error(format!(
                        "claim control failed: {}",
                        libusb_ffi::error_name(ctrl_rc)
                    ));
                }
                continue;
            }
            session
                .usb
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .ctrl_claimed = true;

            if discovered.separate_data_interface {
                let data_rc = unsafe {
                    libusb_claim_interface(handle, discovered.data_interface as i32)
                };
                if data_rc != LIBUSB_SUCCESS {
                    let drained = session.shutdown();
                    if !drained {
                        self.record_shutdown_result(false);
                        break;
                    }
                    if data_rc == LIBUSB_ERROR_BUSY || data_rc == LIBUSB_ERROR_ACCESS {
                        self.set_last_error(format!(
                            "USB RNDIS 数据接口被占用 ({})",
                            libusb_ffi::error_name(data_rc)
                        ));
                    } else {
                        self.set_last_error(format!(
                            "claim data failed: {}",
                            libusb_ffi::error_name(data_rc)
                        ));
                    }
                    continue;
                }
                session
                    .usb
                    .lock()
                    .unwrap_or_else(|e| e.into_inner())
                    .data_claimed = true;
            }

            if let Err(err) = self.initialize_rndis_device(&session) {
                let drained = session.shutdown();
                if !drained {
                    self.record_shutdown_result(false);
                    break;
                }
                self.set_last_error(err);
                continue;
            }

            let host_mac = session
                .usb
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .host_mac;
            let open_res = session
                .bridge
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .open(host_mac);
            if let Err(err) = open_res {
                let drained = session.shutdown();
                if !drained {
                    self.record_shutdown_result(false);
                    break;
                }
                self.set_last_error(err);
                continue;
            }
            session.cache_bridge_names();

            // Read back the actual kernel link-layer MAC of fethN.
            if let Some(kernel_mac) = session
                .bridge
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .query_link_mac()
            {
                session
                    .usb
                    .lock()
                    .unwrap_or_else(|e| e.into_inner())
                    .host_mac = kernel_mac;
            }

            if !session.start_usb_transfers() {
                let drained = session.shutdown();
                if !drained {
                    self.record_shutdown_result(false);
                    break;
                }
                self.set_last_error("failed to submit USB bulk IN transfers".to_string());
                continue;
            }

            let io_session = Arc::clone(&session);
            let io_handle = thread::spawn(move || io_session.run_io_loop());
            *session.io_thread.lock().unwrap_or_else(|e| e.into_inner()) = Some(io_handle);

            let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
            st.sessions.insert(key, session);
            st.clear_transient_error();
            st.refresh_status_summary(self.running.load(Ordering::Acquire));
        }
    }

    fn usb_event_loop(&self) {
        while !self.stop_requested.load(Ordering::Acquire) {
            let ctx = *self.usb_ctx.lock().unwrap_or_else(|e| e.into_inner());
            if ctx.is_null() {
                break;
            }
            let mut tv = Timeval {
                tv_sec: 0,
                tv_usec: 100_000,
            };
            unsafe {
                let _ = libusb_handle_events_timeout_completed(
                    ctx.get(),
                    &mut tv,
                    std::ptr::null_mut(),
                );
            }
        }
    }

    fn supervisor_loop(&self) {
        let mut last_wall_ms = wall_now_ms();
        let mut last_steady_ms = steady_now_ms();

        while !self.stop_requested.load(Ordering::Acquire) {
            let now_wall = wall_now_ms();
            let now_steady = steady_now_ms();
            let wall_delta = (now_wall as i64).wrapping_sub(last_wall_ms as i64);
            let steady_delta = (now_steady as i64).wrapping_sub(last_steady_ms as i64);
            last_wall_ms = now_wall;
            last_steady_ms = now_steady;

            if wall_delta.saturating_sub(steady_delta) > 5000
                || self.reconnect_requested.swap(false, Ordering::AcqRel)
            {
                self.teardown_all_sessions();
            }

            self.reap_stopped_sessions();

            if let Some(conflict) = detect_tether_kit_process() {
                {
                    let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
                    st.tether_kit_conflict = true;
                    st.last_error = format!(
                        "检测到第三方 {} 正在运行，已自动避让避免 USB 冲突。",
                        conflict
                    );
                    st.conflict_process = conflict;
                    st.refresh_status_summary(self.running.load(Ordering::Acquire));
                }
                self.teardown_all_sessions();
                thread::sleep(Duration::from_millis(1500));
                continue;
            }

            let enabled = {
                let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
                if st.tether_kit_conflict {
                    st.tether_kit_conflict = false;
                    st.conflict_process.clear();
                    st.clear_transient_error();
                }
                let en = st.config.enabled;
                st.refresh_status_summary(self.running.load(Ordering::Acquire));
                en
            };

            if !enabled {
                self.teardown_all_sessions();
                thread::sleep(Duration::from_millis(500));
                continue;
            }

            if !self.skip_usb {
                self.scan_and_attach();
            }

            let active_count = {
                let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
                st.refresh_status_summary(self.running.load(Ordering::Acquire));
                st.sessions.len()
            };

            let ticks = if active_count > 0 { 15 } else { 10 };
            for _ in 0..ticks {
                if self.stop_requested.load(Ordering::Acquire)
                    || self.reconnect_requested.load(Ordering::Acquire)
                {
                    break;
                }
                thread::sleep(Duration::from_millis(100));
            }
        }
    }
}

pub struct UsbRndisManager {
    inner: Arc<Inner>,
    supervisor_thread: Option<JoinHandle<()>>,
    usb_event_thread: Option<JoinHandle<()>>,
}

impl Drop for UsbRndisManager {
    fn drop(&mut self) {
        self.stop();
    }
}

impl UsbRndisManager {
    pub fn new(config_path: String, managed_interfaces_path: String, skip_usb: bool) -> Self {
        let config = load_helper_config(&config_path);
        let inner = Arc::new(Inner {
            config_path,
            managed_interfaces_path,
            skip_usb,
            usb_ctx: Mutex::new(SendPtr::null()),
            stop_requested: AtomicBool::new(false),
            reconnect_requested: AtomicBool::new(false),
            had_undrained_transfers: AtomicBool::new(false),
            running: AtomicBool::new(false),
            state: Mutex::new(ManagerState {
                config,
                config_persisted: true,
                config_persist_error: String::new(),
                tether_kit_conflict: false,
                conflict_process: String::new(),
                status_message: "未启动".to_string(),
                last_error: String::new(),
                cumulative_rx_bytes: 0,
                cumulative_tx_bytes: 0,
                sessions: HashMap::new(),
            }),
        });
        Self {
            inner,
            supervisor_thread: None,
            usb_event_thread: None,
        }
    }

    pub fn handlers(&self) -> Arc<dyn HelperIpcHandlers> {
        Arc::new(ManagerHandlers {
            inner: Arc::clone(&self.inner),
        })
    }

    pub fn start(&mut self) -> Result<(), String> {
        if self.inner.running.load(Ordering::Acquire) {
            return Ok(());
        }

        FethBpfBridge::cleanup_orphaned_interfaces(&self.inner.managed_interfaces_path);

        let mut ctx: *mut LibusbContext = std::ptr::null_mut();
        let rc = unsafe { libusb_init(&mut ctx) };
        if rc != LIBUSB_SUCCESS || ctx.is_null() {
            return Err("libusb_init failed".to_string());
        }
        *self.inner.usb_ctx.lock().unwrap_or_else(|e| e.into_inner()) = SendPtr(ctx);
        self.inner.stop_requested.store(false, Ordering::Release);
        self.inner.running.store(true, Ordering::Release);
        {
            let mut st = self.inner.state.lock().unwrap_or_else(|e| e.into_inner());
            st.refresh_status_summary(true);
        }

        let ev_inner = Arc::clone(&self.inner);
        self.usb_event_thread = Some(thread::spawn(move || ev_inner.usb_event_loop()));

        let sup_inner = Arc::clone(&self.inner);
        self.supervisor_thread = Some(thread::spawn(move || sup_inner.supervisor_loop()));
        Ok(())
    }

    pub fn had_undrained_transfers(&self) -> bool {
        self.inner.had_undrained_transfers.load(Ordering::Acquire)
    }

    pub fn stop(&mut self) {
        let was_running = self.inner.running.swap(false, Ordering::AcqRel);
        let has_ctx = !self
            .inner
            .usb_ctx
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .is_null();
        if !was_running && !has_ctx {
            return;
        }
        self.inner.stop_requested.store(true, Ordering::Release);

        if let Some(j) = self.supervisor_thread.take() {
            let _ = j.join();
        }
        self.inner.teardown_all_sessions();
        if let Some(j) = self.usb_event_thread.take() {
            let _ = j.join();
        }

        let ctx = {
            let mut guard = self.inner.usb_ctx.lock().unwrap_or_else(|e| e.into_inner());
            let old = *guard;
            *guard = SendPtr::null();
            old
        };
        let had_undrained = self.inner.had_undrained_transfers.load(Ordering::Acquire);
        if should_exit_libusb(had_undrained, ctx.is_null()) {
            unsafe { libusb_exit(ctx.get()) };
        } else if !ctx.is_null() && had_undrained {
            eprintln!(
                "DeskMateUsbNetHelper: skipping libusb_exit because USB transfers remained undrained"
            );
        }
        FethBpfBridge::cleanup_orphaned_interfaces(&self.inner.managed_interfaces_path);
    }
}

struct ManagerHandlers {
    inner: Arc<Inner>,
}

impl HelperIpcHandlers for ManagerHandlers {
    fn get_status(&self) -> HelperStatusSnapshot {
        let (mut snap, current): (HelperStatusSnapshot, Vec<Arc<Session>>) = {
            let st = self.inner.state.lock().unwrap_or_else(|e| e.into_inner());
            let snap = HelperStatusSnapshot {
                running: self.inner.running.load(Ordering::Acquire),
                enabled: st.config.enabled,
                routing_mode: st.config.routing_mode,
                config_persisted: st.config_persisted,
                config_persist_error: st.config_persist_error.clone(),
                tether_kit_conflict: st.tether_kit_conflict,
                conflict_process: st.conflict_process.clone(),
                status_message: st.status_message.clone(),
                last_error: st.last_error.clone(),
                rx_bytes: st.cumulative_rx_bytes,
                tx_bytes: st.cumulative_tx_bytes,
                active_interfaces: Vec::new(),
            };
            let current: Vec<Arc<Session>> = st.sessions.values().cloned().collect();
            (snap, current)
        };
        for session in current {
            let s = session.snapshot();
            snap.rx_bytes = snap.rx_bytes.saturating_add(s.rx_bytes);
            snap.tx_bytes = snap.tx_bytes.saturating_add(s.tx_bytes);
            snap.active_interfaces.push(s);
        }
        snap
    }

    fn set_config(&self, next_config: HelperConfig) -> HelperStatusSnapshot {
        let current: Vec<Arc<Session>> = {
            let mut st = self.inner.state.lock().unwrap_or_else(|e| e.into_inner());
            st.config = next_config;
            match save_helper_config(&self.inner.config_path, next_config) {
                Ok(()) => {
                    st.config_persisted = true;
                    st.config_persist_error.clear();
                    if st.last_error.starts_with(CONFIG_PERSIST_ERROR_PREFIX) {
                        st.last_error.clear();
                    }
                }
                Err(err) => {
                    st.config_persisted = false;
                    st.last_error = format!("{}{}", CONFIG_PERSIST_ERROR_PREFIX, err);
                    st.config_persist_error = err;
                }
            }
            let list: Vec<Arc<Session>> = st.sessions.values().cloned().collect();
            st.refresh_status_summary(self.inner.running.load(Ordering::Acquire));
            list
        };
        if next_config.enabled {
            for session in current {
                session.apply_routing_mode_request(next_config.routing_mode);
            }
        } else {
            self.inner.reconnect_requested.store(true, Ordering::Release);
        }
        self.get_status()
    }

    fn reconnect(&self) -> HelperStatusSnapshot {
        self.inner.reconnect_requested.store(true, Ordering::Release);
        self.get_status()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rndis_control_class_matching() {
        assert!(is_rndis_control_class(0x02, 0x02, 0xFF)); // CDC ACM RNDIS
        assert!(is_rndis_control_class(0xE0, 0x01, 0x03)); // Wireless RNDIS
        assert!(is_rndis_control_class(0xEF, 0x04, 0x01)); // Misc RNDIS
        assert!(is_rndis_control_class(0xFF, 0x01, 0x03)); // Vendor RNDIS
        assert!(is_rndis_control_class(0xFF, 0x02, 0x03));
        assert!(!is_rndis_control_class(0x08, 0x06, 0x50)); // Mass storage
        assert!(!is_rndis_control_class(0x0A, 0x00, 0x00)); // CDC Data
    }

    #[test]
    fn iad_group_matching() {
        // IAD descriptor: len=8, type=0x0B, first=2, count=2, class/sub/proto/str
        let extra = [8, 0x0B, 2, 2, 0xE0, 0x01, 0x03, 0];
        assert_eq!(find_iad_group_for_interface(&extra, 2), Some((2, 2)));
        assert_eq!(find_iad_group_for_interface(&extra, 3), Some((2, 2)));
        assert_eq!(find_iad_group_for_interface(&extra, 4), None);
    }

    #[test]
    fn undrained_transfer_policy_skips_libusb_exit() {
        assert!(should_exit_libusb(false, false));
        assert!(!should_exit_libusb(true, false));
        assert!(!should_exit_libusb(false, true));
        assert!(!should_exit_libusb(true, true));
    }

    #[test]
    fn undrained_transfer_state_transition_requests_restart() {
        let dir = format!(
            "/tmp/deskmate-usbnet-undrained-test-{}",
            crate::sys::current_pid()
        );
        let cfg_path = format!("{}/config.json", dir);
        let managed_path = format!("{}/managed_interfaces.txt", dir);
        let mut manager = UsbRndisManager::new(cfg_path, managed_path, true);

        assert!(!manager.had_undrained_transfers());
        assert!(!manager.inner.stop_requested.load(Ordering::Acquire));

        // Clean shutdown keeps healthy state.
        manager.inner.record_shutdown_result(true);
        assert!(!manager.had_undrained_transfers());
        assert!(!manager.inner.stop_requested.load(Ordering::Acquire));

        // Undrained shutdown latches flag, sets stop_requested, and records error.
        manager.inner.record_shutdown_result(false);
        assert!(manager.had_undrained_transfers());
        assert!(manager.inner.stop_requested.load(Ordering::Acquire));
        {
            let st = manager.inner.state.lock().unwrap_or_else(|e| e.into_inner());
            assert!(!st.last_error.is_empty());
        }

        // Subsequent clean shutdown must not clear the sticky undrained flag.
        manager.inner.record_shutdown_result(true);
        assert!(manager.had_undrained_transfers());

        // stop() must return cleanly without invoking libusb_exit.
        manager.stop();
        assert!(manager.had_undrained_transfers());
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn rndis_control_policy_bounds() {
        const {
            assert!(RNDIS_KEEPALIVE_CONTROL_POLICY.max_attempts <= 6);
            assert!(RNDIS_KEEPALIVE_CONTROL_POLICY.total_budget_ms <= 3_000);
            assert!(RNDIS_KEEPALIVE_CONTROL_POLICY.send_timeout_ms <= 500);
            assert!(RNDIS_KEEPALIVE_CONTROL_POLICY.recv_timeout_ms <= 500);
            assert!(RNDIS_INIT_CONTROL_POLICY.max_attempts <= 25);
            assert!(RNDIS_INIT_CONTROL_POLICY.total_budget_ms <= 6_000);
        }
    }

    #[test]
    fn rndis_control_aborts_immediately_when_stop_requested() {
        let stop = AtomicBool::new(true);
        let mut recv_calls = 0usize;
        let mut sleep_calls = 0usize;
        let res = run_rndis_control_poll_loop(
            RNDIS_KEEPALIVE_CONTROL_POLICY,
            &stop,
            |_, _| {
                recv_calls += 1;
                0
            },
            |_, _| {
                sleep_calls += 1;
                true
            },
        );
        assert!(res.is_err());
        assert_eq!(recv_calls, 0);
        assert_eq!(sleep_calls, 0);
    }

    #[test]
    fn rndis_control_stops_when_cancelled_mid_poll() {
        let stop = AtomicBool::new(false);
        let mut recv_calls = 0usize;
        let mut sleep_calls = 0usize;
        let res = run_rndis_control_poll_loop(
            RNDIS_KEEPALIVE_CONTROL_POLICY,
            &stop,
            |_, _| {
                recv_calls += 1;
                stop.store(true, Ordering::Release);
                0 // pending empty response
            },
            |_, _| {
                sleep_calls += 1;
                false
            },
        );
        assert!(res.is_err());
        assert_eq!(recv_calls, 1);
        assert_eq!(sleep_calls, 1);
    }

    #[test]
    fn rndis_control_respects_keepalive_retry_bound() {
        let stop = AtomicBool::new(false);
        let mut recv_calls = 0usize;
        let mut sleep_calls = 0usize;
        let res = run_rndis_control_poll_loop(
            RNDIS_KEEPALIVE_CONTROL_POLICY,
            &stop,
            |_, _| {
                recv_calls += 1;
                -7 // timeout
            },
            |_, _| {
                sleep_calls += 1;
                true
            },
        );
        assert!(res.is_err());
        assert_eq!(recv_calls, RNDIS_KEEPALIVE_CONTROL_POLICY.max_attempts);
        assert_eq!(
            sleep_calls,
            RNDIS_KEEPALIVE_CONTROL_POLICY.max_attempts - 1
        );
    }

    #[test]
    fn rndis_control_returns_ok_after_pending_and_stops_on_no_device() {
        let stop = AtomicBool::new(false);
        let mut attempt = 0usize;
        let res = run_rndis_control_poll_loop(
            RNDIS_KEEPALIVE_CONTROL_POLICY,
            &stop,
            |_, buf| {
                attempt += 1;
                if attempt == 1 {
                    0 // pending
                } else {
                    let payload = [0x01u8, 0x00, 0x00, 0x80, 0x10, 0x00, 0x00, 0x00];
                    buf[..payload.len()].copy_from_slice(&payload);
                    payload.len() as i32
                }
            },
            |_, _| true,
        );
        assert_eq!(
            res.unwrap(),
            vec![0x01u8, 0x00, 0x00, 0x80, 0x10, 0x00, 0x00, 0x00]
        );
        assert_eq!(attempt, 2);

        let mut no_dev_calls = 0usize;
        let res2 = run_rndis_control_poll_loop(
            RNDIS_INIT_CONTROL_POLICY,
            &stop,
            |_, _| {
                no_dev_calls += 1;
                LIBUSB_ERROR_NO_DEVICE
            },
            |_, _| true,
        );
        assert!(res2.is_err());
        assert_eq!(no_dev_calls, 1);
    }

    #[test]
    fn set_config_tracks_persistence_failure_and_recovers_on_same_config_retry() {
        let dir = format!(
            "/tmp/deskmate-usbnet-manager-persist-test-{}",
            crate::sys::current_pid()
        );
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let cfg_path = format!("{}/config.json", dir);
        let tmp_path = format!("{}.tmp", cfg_path);
        let managed_path = format!("{}/managed_interfaces.txt", dir);

        // Replace config path with a directory so rename fails even as root.
        std::fs::create_dir_all(&cfg_path).unwrap();

        let manager = UsbRndisManager::new(cfg_path.clone(), managed_path, true);
        manager.inner.running.store(true, Ordering::Release);
        let handlers = manager.handlers();

        let initial = handlers.get_status();
        assert!(initial.config_persisted);
        assert!(initial.config_persist_error.is_empty());

        let desired = HelperConfig {
            enabled: false,
            routing_mode: RoutingMode::ShareInternet,
        };
        let failed = handlers.set_config(desired);
        // Applied in memory for current session, but persistence failure is surfaced.
        assert!(!failed.enabled);
        assert_eq!(failed.routing_mode, RoutingMode::ShareInternet);
        assert!(!failed.config_persisted);
        assert!(!failed.config_persist_error.is_empty());
        assert!(failed.last_error.contains("写入磁盘失败"));
        assert!(failed.status_message.contains("未写入磁盘"));
        assert!(std::fs::symlink_metadata(&tmp_path).is_err());

        // IPC dispatch reports ok=false with snapshot fields intact for set_config,
        // and ok=true with configPersisted=false for status.
        let status_json = crate::ipc::dispatch_command("{\"cmd\":\"status\"}\n", handlers.as_ref());
        assert!(status_json.contains("\"ok\":true"));
        assert!(status_json.contains("\"configPersisted\":false"));
        let retry_fail_json = crate::ipc::dispatch_command(
            "{\"cmd\":\"set_config\",\"enabled\":false,\"routingMode\":\"share_internet\"}\n",
            handlers.as_ref(),
        );
        assert!(retry_fail_json.contains("\"ok\":false"));
        assert!(retry_fail_json.contains("\"configPersisted\":false"));
        assert!(retry_fail_json.contains("\"enabled\":false"));
        assert!(retry_fail_json.contains("\"routingMode\":\"share_internet\""));

        // Transient error cleanup must not hide an active persistence failure.
        {
            let mut st = manager.inner.state.lock().unwrap_or_else(|e| e.into_inner());
            st.clear_transient_error();
            assert!(st.last_error.contains("写入磁盘失败"));
        }

        // Restore writability and retry set_config with the exact same config.
        std::fs::remove_dir_all(&cfg_path).unwrap();
        let retry_ok_json = crate::ipc::dispatch_command(
            "{\"cmd\":\"set_config\",\"enabled\":false,\"routingMode\":\"share_internet\"}\n",
            handlers.as_ref(),
        );
        assert!(retry_ok_json.contains("\"ok\":true"));
        assert!(retry_ok_json.contains("\"configPersisted\":true"));
        assert!(retry_ok_json.contains("\"configPersistError\":\"\""));

        let recovered = handlers.get_status();
        assert!(recovered.config_persisted);
        assert!(recovered.config_persist_error.is_empty());
        assert!(recovered.last_error.is_empty());
        assert!(!recovered.status_message.contains("未写入磁盘"));
        assert_eq!(load_helper_config(&cfg_path), desired);

        let _ = std::fs::remove_dir_all(&dir);
    }
}
