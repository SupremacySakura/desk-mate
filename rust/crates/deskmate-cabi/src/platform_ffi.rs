//! C-ABI bindings for `deskmate-transport` modules used by desktop Hosts:
//! `annex_b`, `aoa`, `clipboard_sync`, `connection_diagnostics`,
//! `performance_diagnostics`, `session_profile`, `update_crypto`,
//! `update_manifest`, and `utf8_path`.

use std::ffi::c_void;
use std::ptr;

use deskmate_transport::annex_b::{
    collect_parameter_sets, is_keyframe_nal, is_parameter_set, looks_like_annex_b, split_annex_b,
    to_annex_b,
};
use deskmate_transport::aoa::{
    aoa_device_id, aoa_display_name, aoa_identity_key, encode_aoa_string,
    format_aoa_host_description, format_aoa_host_serial, is_aoa_accessory, is_aoa_hdc_candidate,
    is_aoa_hid_protocol_supported, is_known_mobile_vendor, select_bulk_endpoints, AoaIdentity,
    EndpointDescriptorView,
};
use deskmate_transport::clipboard_sync::ClipboardLoopGuard;
use deskmate_transport::connection_diagnostics::{
    classify_connection_fault, connection_fault_kind_id, format_connection_diagnostic_summary,
    ConnectionDiagnosticSignals, ConnectionFaultAction, ConnectionFaultAttribution,
    ConnectionFaultKind, DiagnosticHostPlatform,
};
use deskmate_transport::performance_diagnostics::{
    compute_loss_pct, compute_window_fps, format_performance_stage,
    make_performance_stage_snapshot, performance_stage_id, recovery_request_source_id,
    staged_presentation_label, CounterWindow, CounterWindowSnapshot, FrameIntervalWindow,
    PerformanceStage, PerformanceStageSnapshot, RecoveryRequestSource, RecoveryRequestTracker,
    StagedPerformanceSnapshot,
};
use deskmate_transport::session_profile::{
    make_device_capabilities, make_device_session_config, make_host_capabilities,
    make_host_session_config,
};
use deskmate_transport::update_crypto::{
    ed25519_verify as update_ed25519_verify, hex_decode as update_hex_decode,
    hex_encode as update_hex_encode, sha256 as update_sha256, sha256_file as update_sha256_file,
    sha512 as update_sha512, Sha256Hasher,
};
use deskmate_transport::update_manifest::{
    apply_mirror_prefix, canonical_update_message, compare_semver, is_newer_version, parse_semver,
    parse_update_manifest, verify_artifact_signature, SemVer, UpdateArtifact,
};
use deskmate_transport::utf8_path::{append_fs_suffix, fs_path_to_utf8, utf8_to_fs_path};

use crate::ffi_util::{is_valid_slice_len, DmOwnedBytes, DmSlice};

const K_MAX_FFI_ENDPOINTS: usize = 1024;
const K_MAX_FFI_OCCUPYING_PROCESSES: usize = 256;
use crate::protocol_ffi::{DmDisplayResolution, DmHostCapabilities};
use crate::session_ffi::{DmSendSchedulerConfig, DmSessionLimits};

// ---------------------------------------------------------------------------
// annex_b
// ---------------------------------------------------------------------------

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmNalUnit {
    pub offset: usize,
    pub size: usize,
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_looks_like_annex_b(bytes: DmSlice) -> bool {
    unsafe { bytes.as_bytes() }.is_ok_and(looks_like_annex_b)
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_split_annex_b(
    bytes: DmSlice,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, DmNalUnit)>,
) {
    let (Ok(b), Some(cb)) = (unsafe { bytes.as_bytes() }, cb) else {
        return;
    };
    for u in split_annex_b(b) {
        unsafe {
            cb(
                ctx,
                DmNalUnit {
                    offset: u.offset,
                    size: u.size,
                },
            )
        };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_collect_parameter_sets(
    annex_b: DmSlice,
    hevc: bool,
    out_bytes: *mut DmOwnedBytes,
) -> bool {
    let (Ok(b), Some(out)) = (unsafe { annex_b.as_bytes() }, unsafe { out_bytes.as_mut() }) else {
        return false;
    };
    *out = DmOwnedBytes::from_vec(collect_parameter_sets(b, hevc));
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_to_annex_b(
    bytes: DmSlice,
    hevc: bool,
    out_bytes: *mut DmOwnedBytes,
) -> bool {
    let (Ok(b), Some(out)) = (unsafe { bytes.as_bytes() }, unsafe { out_bytes.as_mut() }) else {
        return false;
    };
    *out = DmOwnedBytes::from_vec(to_annex_b(b, hevc));
    true
}

#[no_mangle]
pub extern "C" fn dm_platform_is_parameter_set(nal_header: u8, hevc: bool) -> bool {
    is_parameter_set(nal_header, hevc)
}

#[no_mangle]
pub extern "C" fn dm_platform_is_keyframe_nal(nal_header: u8, hevc: bool) -> bool {
    is_keyframe_nal(nal_header, hevc)
}

// ---------------------------------------------------------------------------
// aoa
// ---------------------------------------------------------------------------

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmAoaIdentity {
    pub bus: u8,
    pub address: u8,
    pub port_path: DmSlice,
    pub serial: DmSlice,
    pub manufacturer: DmSlice,
    pub product: DmSlice,
}

impl DmAoaIdentity {
    unsafe fn to_rust(self) -> Result<AoaIdentity, ()> {
        Ok(AoaIdentity {
            bus: self.bus,
            address: self.address,
            port_path: unsafe { self.port_path.as_str()? }.to_string(),
            serial: unsafe { self.serial.as_str()? }.to_string(),
            manufacturer: unsafe { self.manufacturer.as_str()? }.to_string(),
            product: unsafe { self.product.as_str()? }.to_string(),
        })
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmEndpointPair {
    pub interface_number: u8,
    pub endpoint_in: u8,
    pub endpoint_out: u8,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmEndpointDescriptorView {
    pub interface_number: u8,
    pub attributes: u8,
    pub address: u8,
}

#[no_mangle]
pub extern "C" fn dm_platform_is_aoa_hid_protocol_supported(protocol_version: u16) -> bool {
    is_aoa_hid_protocol_supported(protocol_version)
}

#[no_mangle]
pub extern "C" fn dm_platform_is_aoa_accessory(vendor_id: u16, product_id: u16) -> bool {
    is_aoa_accessory(vendor_id, product_id)
}

#[no_mangle]
pub extern "C" fn dm_platform_is_aoa_hdc_candidate(vendor_id: u16, product_id: u16) -> bool {
    is_aoa_hdc_candidate(vendor_id, product_id)
}

#[no_mangle]
pub extern "C" fn dm_platform_is_known_mobile_vendor(vendor_id: u16) -> bool {
    is_known_mobile_vendor(vendor_id)
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_aoa_device_id(
    identity: *const DmAoaIdentity,
    out: *mut DmOwnedBytes,
) -> bool {
    let (Some(id), Some(o)) = (unsafe { identity.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    let Ok(rust_id) = (unsafe { id.to_rust() }) else {
        return false;
    };
    *o = DmOwnedBytes::from_string(aoa_device_id(&rust_id));
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_aoa_display_name(
    identity: *const DmAoaIdentity,
    out: *mut DmOwnedBytes,
) -> bool {
    let (Some(id), Some(o)) = (unsafe { identity.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    let Ok(rust_id) = (unsafe { id.to_rust() }) else {
        return false;
    };
    *o = DmOwnedBytes::from_string(aoa_display_name(&rust_id));
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_aoa_identity_key(
    identity: *const DmAoaIdentity,
    out: *mut DmOwnedBytes,
) -> bool {
    let (Some(id), Some(o)) = (unsafe { identity.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    let Ok(rust_id) = (unsafe { id.to_rust() }) else {
        return false;
    };
    *o = DmOwnedBytes::from_string(aoa_identity_key(&rust_id));
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_select_bulk_endpoints(
    endpoints: *const DmEndpointDescriptorView,
    len: usize,
    out: *mut DmEndpointPair,
) -> bool {
    let Some(o) = (unsafe { out.as_mut() }) else {
        return false;
    };
    if len == 0
        || endpoints.is_null()
        || !is_valid_slice_len::<DmEndpointDescriptorView>(len, K_MAX_FFI_ENDPOINTS)
    {
        return false;
    }
    let raw = unsafe { std::slice::from_raw_parts(endpoints, len) };
    let views: Vec<EndpointDescriptorView> = raw
        .iter()
        .map(|e| EndpointDescriptorView {
            interface_number: e.interface_number,
            attributes: e.attributes,
            address: e.address,
        })
        .collect();
    match select_bulk_endpoints(&views) {
        Some(pair) => {
            *o = DmEndpointPair {
                interface_number: pair.interface_number,
                endpoint_in: pair.endpoint_in,
                endpoint_out: pair.endpoint_out,
            };
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_encode_aoa_string(
    text: DmSlice,
    out: *mut DmOwnedBytes,
) -> bool {
    let (Ok(s), Some(o)) = (unsafe { text.as_str() }, unsafe { out.as_mut() }) else {
        return false;
    };
    *o = DmOwnedBytes::from_vec(encode_aoa_string(s));
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_format_aoa_host_serial(
    os_tag: DmSlice,
    stable_machine_id: DmSlice,
    out: *mut DmOwnedBytes,
) -> bool {
    let (Ok(os), Ok(mid), Some(o)) = (
        unsafe { os_tag.as_str() },
        unsafe { stable_machine_id.as_str() },
        unsafe { out.as_mut() },
    ) else {
        return false;
    };
    *o = DmOwnedBytes::from_string(format_aoa_host_serial(os, mid));
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_format_aoa_host_description(
    host_name: DmSlice,
    out: *mut DmOwnedBytes,
) -> bool {
    let (Ok(name), Some(o)) = (unsafe { host_name.as_str() }, unsafe { out.as_mut() }) else {
        return false;
    };
    *o = DmOwnedBytes::from_string(format_aoa_host_description(name));
    true
}

// ---------------------------------------------------------------------------
// clipboard_sync
// ---------------------------------------------------------------------------

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmClipboardOutgoingCheck {
    pub decision: u8,
    pub content_hash32: u32,
    pub utf8_bytes: usize,
}

pub struct DmClipboardLoopGuard {
    inner: ClipboardLoopGuard,
}

#[no_mangle]
pub extern "C" fn dm_platform_clipboard_guard_new(
    suppression_window_ms: u64,
) -> *mut DmClipboardLoopGuard {
    Box::into_raw(Box::new(DmClipboardLoopGuard {
        inner: ClipboardLoopGuard::new(suppression_window_ms),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_clipboard_guard_free(ptr: *mut DmClipboardLoopGuard) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_clipboard_guard_reset(ptr: *const DmClipboardLoopGuard) {
    if let Some(g) = unsafe { ptr.as_ref() } {
        g.inner.reset();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_clipboard_guard_record_remote_write(
    ptr: *const DmClipboardLoopGuard,
    utf8: DmSlice,
    now_ms: u64,
) {
    if let (Some(g), Ok(s)) = (unsafe { ptr.as_ref() }, unsafe { utf8.as_bytes() }) {
        g.inner.record_remote_write(s, now_ms);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_clipboard_guard_record_remote_write_hash(
    ptr: *const DmClipboardLoopGuard,
    content_hash32: u32,
    now_ms: u64,
) {
    if let Some(g) = unsafe { ptr.as_ref() } {
        g.inner.record_remote_write_hash(content_hash32, now_ms);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_clipboard_guard_evaluate_local_change(
    ptr: *const DmClipboardLoopGuard,
    utf8: DmSlice,
    now_ms: u64,
) -> DmClipboardOutgoingCheck {
    let Some(g) = (unsafe { ptr.as_ref() }) else {
        return DmClipboardOutgoingCheck {
            decision: 4, // InvalidUtf8
            content_hash32: 0,
            utf8_bytes: 0,
        };
    };
    let Ok(bytes) = (unsafe { utf8.as_bytes() }) else {
        return DmClipboardOutgoingCheck {
            decision: 4,
            content_hash32: 0,
            utf8_bytes: 0,
        };
    };
    let res = g.inner.evaluate_local_change(bytes, now_ms);
    DmClipboardOutgoingCheck {
        decision: res.decision as u8,
        content_hash32: res.content_hash32,
        utf8_bytes: res.utf8_bytes,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_clipboard_guard_suppression_window_ms(
    ptr: *const DmClipboardLoopGuard,
) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |g| g.inner.suppression_window_ms())
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_clipboard_guard_last_remote_hash32(
    ptr: *const DmClipboardLoopGuard,
) -> u32 {
    unsafe { ptr.as_ref() }.map_or(0, |g| g.inner.last_remote_hash32())
}

// ---------------------------------------------------------------------------
// connection_diagnostics
// ---------------------------------------------------------------------------

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmConnectionDiagnosticSignals {
    pub platform: u8,
    pub service_running: bool,
    pub dry_run: bool,
    pub system_sleeping: bool,
    pub has_active_streaming_session: bool,
    pub has_healthy_active_session: bool,
    pub has_blocked_device: bool,
    pub has_manually_disconnected_device: bool,
    pub in_awaiting_client_hello: bool,
    pub awaiting_client_hello_ms: i64,
    pub waiting_elapsed_ms: i64,
    pub has_enumerated_mobile_or_accessory: bool,
    pub has_pnp_aoa_node: bool,
    pub windows_missing_winusb: bool,
    pub port_busy_error: bool,
    pub occupying_processes: *const DmSlice,
    pub occupying_processes_len: usize,
    pub consecutive_aoa_protocol_failures: u32,
    pub suspected_device_label: DmSlice,
    pub active_device_label: DmSlice,
    pub last_usb_error: DmSlice,
    pub host_os_version: DmSlice,
    pub app_version: DmSlice,
}

impl DmConnectionDiagnosticSignals {
    unsafe fn to_rust(self) -> Result<ConnectionDiagnosticSignals, ()> {
        if self.occupying_processes_len > 0
            && (self.occupying_processes.is_null()
                || !is_valid_slice_len::<DmSlice>(
                    self.occupying_processes_len,
                    K_MAX_FFI_OCCUPYING_PROCESSES,
                ))
        {
            return Err(());
        }
        let mut occupying_processes = Vec::with_capacity(self.occupying_processes_len);
        if self.occupying_processes_len > 0 {
            let slice = unsafe {
                std::slice::from_raw_parts(self.occupying_processes, self.occupying_processes_len)
            };
            for s in slice {
                occupying_processes.push(unsafe { s.as_str()? }.to_string());
            }
        }
        Ok(ConnectionDiagnosticSignals {
            platform: if self.platform == 1 {
                DiagnosticHostPlatform::Windows
            } else {
                DiagnosticHostPlatform::MacOS
            },
            service_running: self.service_running,
            dry_run: self.dry_run,
            system_sleeping: self.system_sleeping,
            has_active_streaming_session: self.has_active_streaming_session,
            has_healthy_active_session: self.has_healthy_active_session,
            has_blocked_device: self.has_blocked_device,
            has_manually_disconnected_device: self.has_manually_disconnected_device,
            in_awaiting_client_hello: self.in_awaiting_client_hello,
            awaiting_client_hello_ms: self.awaiting_client_hello_ms,
            waiting_elapsed_ms: self.waiting_elapsed_ms,
            has_enumerated_mobile_or_accessory: self.has_enumerated_mobile_or_accessory,
            has_pnp_aoa_node: self.has_pnp_aoa_node,
            windows_missing_winusb: self.windows_missing_winusb,
            port_busy_error: self.port_busy_error,
            occupying_processes,
            consecutive_aoa_protocol_failures: self.consecutive_aoa_protocol_failures,
            suspected_device_label: unsafe { self.suspected_device_label.as_str()? }.to_string(),
            active_device_label: unsafe { self.active_device_label.as_str()? }.to_string(),
            last_usb_error: unsafe { self.last_usb_error.as_str()? }.to_string(),
            host_os_version: unsafe { self.host_os_version.as_str()? }.to_string(),
            app_version: unsafe { self.app_version.as_str()? }.to_string(),
        })
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmConnectionFaultAttribution {
    pub kind: u8,
    pub action: u8,
    pub is_warning: bool,
    pub kind_id: DmSlice,
    pub title: DmSlice,
    pub message: DmSlice,
    pub action_label: DmSlice,
    pub stop_command: DmSlice,
    pub diagnostic_summary: DmSlice,
}

fn fault_kind_from_u8(v: u8) -> ConnectionFaultKind {
    match v {
        1 => ConnectionFaultKind::ChargingOnlyCable,
        2 => ConnectionFaultKind::DeviceAuthPending,
        3 => ConnectionFaultKind::PortOccupied,
        4 => ConnectionFaultKind::WindowsMissingWinUsb,
        5 => ConnectionFaultKind::SuspectedNonAoa,
        _ => ConnectionFaultKind::None,
    }
}

fn fault_action_from_u8(v: u8) -> ConnectionFaultAction {
    match v {
        1 => ConnectionFaultAction::RetryReconnect,
        2 => ConnectionFaultAction::CopyStopCommand,
        3 => ConnectionFaultAction::KillOccupiedProcess,
        4 => ConnectionFaultAction::BindWinUsb,
        5 => ConnectionFaultAction::CopyDiagnostic,
        _ => ConnectionFaultAction::None,
    }
}

#[no_mangle]
pub extern "C" fn dm_platform_connection_fault_kind_id(kind: u8) -> DmSlice {
    DmSlice::from_str(connection_fault_kind_id(fault_kind_from_u8(kind)))
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_format_connection_diagnostic_summary(
    signals: *const DmConnectionDiagnosticSignals,
    attribution: *const DmConnectionFaultAttribution,
    out: *mut DmOwnedBytes,
) -> bool {
    let (Some(sig), Some(attr), Some(o)) = (
        unsafe { signals.as_ref() },
        unsafe { attribution.as_ref() },
        unsafe { out.as_mut() },
    ) else {
        return false;
    };
    let Ok(rust_sig) = (unsafe { sig.to_rust() }) else {
        return false;
    };
    let (Ok(kind_id), Ok(title), Ok(message), Ok(action_label), Ok(stop_command), Ok(diag)) = (
        unsafe { attr.kind_id.as_str() },
        unsafe { attr.title.as_str() },
        unsafe { attr.message.as_str() },
        unsafe { attr.action_label.as_str() },
        unsafe { attr.stop_command.as_str() },
        unsafe { attr.diagnostic_summary.as_str() },
    ) else {
        return false;
    };
    let rust_attr = ConnectionFaultAttribution {
        kind: fault_kind_from_u8(attr.kind),
        action: fault_action_from_u8(attr.action),
        is_warning: attr.is_warning,
        kind_id: kind_id.to_string(),
        title: title.to_string(),
        message: message.to_string(),
        action_label: action_label.to_string(),
        stop_command: stop_command.to_string(),
        diagnostic_summary: diag.to_string(),
    };
    *o = DmOwnedBytes::from_string(format_connection_diagnostic_summary(&rust_sig, &rust_attr));
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_classify_connection_fault(
    signals: *const DmConnectionDiagnosticSignals,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmConnectionFaultAttribution)>,
) -> bool {
    let Some(sig) = (unsafe { signals.as_ref() }) else {
        return false;
    };
    let Ok(rust_sig) = (unsafe { sig.to_rust() }) else {
        return false;
    };
    let attr = classify_connection_fault(&rust_sig);
    if let Some(cb) = cb {
        let view = DmConnectionFaultAttribution {
            kind: attr.kind as u8,
            action: attr.action as u8,
            is_warning: attr.is_warning,
            kind_id: DmSlice::from_str(&attr.kind_id),
            title: DmSlice::from_str(&attr.title),
            message: DmSlice::from_str(&attr.message),
            action_label: DmSlice::from_str(&attr.action_label),
            stop_command: DmSlice::from_str(&attr.stop_command),
            diagnostic_summary: DmSlice::from_str(&attr.diagnostic_summary),
        };
        unsafe { cb(ctx, &view) };
    }
    true
}

// ---------------------------------------------------------------------------
// performance_diagnostics
// ---------------------------------------------------------------------------

fn perf_stage_from_u8(v: u8) -> PerformanceStage {
    match v {
        1 => PerformanceStage::Encode,
        2 => PerformanceStage::HostSend,
        3 => PerformanceStage::LanUdp,
        4 => PerformanceStage::LanTcp,
        5 => PerformanceStage::ClientReceive,
        6 => PerformanceStage::ClientSubmit,
        7 => PerformanceStage::ClientRender,
        _ => PerformanceStage::Capture,
    }
}

fn recovery_source_from_u8(v: u8) -> RecoveryRequestSource {
    match v {
        1 => RecoveryRequestSource::PeerRequest,
        2 => RecoveryRequestSource::Congestion,
        3 => RecoveryRequestSource::FirstFrame,
        4 => RecoveryRequestSource::QueueOverflow,
        5 => RecoveryRequestSource::InputFailure,
        6 => RecoveryRequestSource::RenderStall,
        7 => RecoveryRequestSource::ForegroundResume,
        8 => RecoveryRequestSource::DecoderError,
        9 => RecoveryRequestSource::StreamChange,
        _ => RecoveryRequestSource::Unknown,
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmCounterWindowSnapshot {
    pub cumulative: u64,
    pub window_delta: u64,
    pub last_completed_window_delta: u64,
    pub epoch: u64,
    pub rollback_count: u64,
    pub window_started_ns: u64,
    pub window_elapsed_ns: u64,
    pub last_completed_window_elapsed_ns: u64,
    pub rollback_detected: bool,
}

impl From<CounterWindowSnapshot> for DmCounterWindowSnapshot {
    fn from(s: CounterWindowSnapshot) -> Self {
        Self {
            cumulative: s.cumulative,
            window_delta: s.window_delta,
            last_completed_window_delta: s.last_completed_window_delta,
            epoch: s.epoch,
            rollback_count: s.rollback_count,
            window_started_ns: s.window_started_ns,
            window_elapsed_ns: s.window_elapsed_ns,
            last_completed_window_elapsed_ns: s.last_completed_window_elapsed_ns,
            rollback_detected: s.rollback_detected,
        }
    }
}

impl From<DmCounterWindowSnapshot> for CounterWindowSnapshot {
    fn from(s: DmCounterWindowSnapshot) -> Self {
        Self {
            cumulative: s.cumulative,
            window_delta: s.window_delta,
            last_completed_window_delta: s.last_completed_window_delta,
            epoch: s.epoch,
            rollback_count: s.rollback_count,
            window_started_ns: s.window_started_ns,
            window_elapsed_ns: s.window_elapsed_ns,
            last_completed_window_elapsed_ns: s.last_completed_window_elapsed_ns,
            rollback_detected: s.rollback_detected,
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmPerformanceStageSnapshot {
    pub stage: u8,
    pub stage_id: DmSlice,
    pub frames: u64,
    pub window_frames: u64,
    pub window_elapsed_ns: u64,
    pub window_fps: f64,
    pub epoch: u64,
    pub rollback_count: u64,
    pub rollback_detected: bool,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmRecoveryRequestSnapshot {
    pub requests: u64,
    pub peer_requests: u64,
    pub congestion_requests: u64,
    pub client_requests: u64,
    pub completed: u64,
    pub superseded: u64,
    pub pending: u64,
    pub last_wait_ns: u64,
    pub max_wait_ns: u64,
    pub epoch: u64,
    pub last_source: DmSlice,
}

#[no_mangle]
pub extern "C" fn dm_platform_performance_stage_id(stage: u8) -> DmSlice {
    DmSlice::from_str(performance_stage_id(perf_stage_from_u8(stage)))
}

#[no_mangle]
pub extern "C" fn dm_platform_recovery_request_source_id(source: u8) -> DmSlice {
    DmSlice::from_str(recovery_request_source_id(recovery_source_from_u8(source)))
}

#[no_mangle]
pub extern "C" fn dm_platform_compute_window_fps(frames: u64, elapsed_ns: u64) -> f64 {
    compute_window_fps(frames, elapsed_ns)
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_make_performance_stage_snapshot(
    stage: u8,
    counter: *const DmCounterWindowSnapshot,
    out: *mut DmPerformanceStageSnapshot,
) -> bool {
    let (Some(c), Some(o)) = (unsafe { counter.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    let s = make_performance_stage_snapshot(perf_stage_from_u8(stage), &(*c).into());
    *o = DmPerformanceStageSnapshot {
        stage: s.stage as u8,
        stage_id: DmSlice::from_str(performance_stage_id(s.stage)),
        frames: s.frames,
        window_frames: s.window_frames,
        window_elapsed_ns: s.window_elapsed_ns,
        window_fps: s.window_fps,
        epoch: s.epoch,
        rollback_count: s.rollback_count,
        rollback_detected: s.rollback_detected,
    };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_format_performance_stage(
    stage: *const DmPerformanceStageSnapshot,
    out: *mut DmOwnedBytes,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { stage.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    let Ok(stage_id) = (unsafe { s.stage_id.as_str() }) else {
        return false;
    };
    let rust = PerformanceStageSnapshot {
        stage: perf_stage_from_u8(s.stage),
        stage_id: stage_id.to_string(),
        frames: s.frames,
        window_frames: s.window_frames,
        window_elapsed_ns: s.window_elapsed_ns,
        window_fps: s.window_fps,
        epoch: s.epoch,
        rollback_count: s.rollback_count,
        rollback_detected: s.rollback_detected,
    };
    *o = DmOwnedBytes::from_string(format_performance_stage(&rust));
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_compute_loss_pct(
    lost: u64,
    total: u64,
    out_pct: *mut f64,
) -> bool {
    let Some(o) = (unsafe { out_pct.as_mut() }) else {
        return false;
    };
    match compute_loss_pct(lost, total) {
        Some(v) => {
            *o = v;
            true
        }
        None => false,
    }
}

#[no_mangle]
pub extern "C" fn dm_platform_staged_presentation_label(
    has_system_present_fps: bool,
    has_render_commit_fps: bool,
) -> DmSlice {
    let snap = StagedPerformanceSnapshot {
        system_present_fps: has_system_present_fps.then_some(0.0),
        render_commit_fps: has_render_commit_fps.then_some(0.0),
        ..Default::default()
    };
    DmSlice::from_str(staged_presentation_label(&snap))
}

pub struct DmCounterWindow {
    inner: CounterWindow,
}

#[no_mangle]
pub extern "C" fn dm_platform_counter_window_new(window_ns: u64) -> *mut DmCounterWindow {
    Box::into_raw(Box::new(DmCounterWindow {
        inner: CounterWindow::new(window_ns),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_counter_window_free(ptr: *mut DmCounterWindow) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_counter_window_observe(
    ptr: *mut DmCounterWindow,
    cumulative: u64,
    now_ns: u64,
) -> DmCounterWindowSnapshot {
    unsafe { ptr.as_mut() }.map_or_else(DmCounterWindowSnapshot::default, |w| {
        w.inner.observe(cumulative, now_ns).into()
    })
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_counter_window_sample(
    ptr: *mut DmCounterWindow,
    now_ns: u64,
) -> DmCounterWindowSnapshot {
    unsafe { ptr.as_mut() }.map_or_else(DmCounterWindowSnapshot::default, |w| {
        w.inner.sample(now_ns).into()
    })
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_counter_window_reset(ptr: *mut DmCounterWindow, now_ns: u64) {
    if let Some(w) = unsafe { ptr.as_mut() } {
        w.inner.reset(now_ns);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_counter_window_rebase(
    ptr: *mut DmCounterWindow,
    cumulative: u64,
    now_ns: u64,
) {
    if let Some(w) = unsafe { ptr.as_mut() } {
        w.inner.rebase(cumulative, now_ns);
    }
}

pub struct DmRecoveryRequestTracker {
    inner: RecoveryRequestTracker,
}

#[no_mangle]
pub extern "C" fn dm_platform_recovery_tracker_new() -> *mut DmRecoveryRequestTracker {
    Box::into_raw(Box::new(DmRecoveryRequestTracker {
        inner: RecoveryRequestTracker::new(),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_recovery_tracker_free(ptr: *mut DmRecoveryRequestTracker) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_recovery_tracker_observe_request(
    ptr: *mut DmRecoveryRequestTracker,
    source: u8,
    recovery_id: u32,
    now_ns: u64,
) {
    if let Some(t) = unsafe { ptr.as_mut() } {
        t.inner
            .observe_request(recovery_source_from_u8(source), recovery_id, now_ns);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_recovery_tracker_observe_completion(
    ptr: *mut DmRecoveryRequestTracker,
    recovery_id: u32,
    now_ns: u64,
) {
    if let Some(t) = unsafe { ptr.as_mut() } {
        t.inner.observe_completion(recovery_id, now_ns);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_recovery_tracker_reset(
    ptr: *mut DmRecoveryRequestTracker,
    has_now_ns: bool,
    now_ns: u64,
) {
    if let Some(t) = unsafe { ptr.as_mut() } {
        if has_now_ns {
            t.inner.reset(now_ns);
        } else {
            t.inner.reset(0);
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_recovery_tracker_snapshot(
    ptr: *const DmRecoveryRequestTracker,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmRecoveryRequestSnapshot)>,
) {
    let (Some(t), Some(cb)) = (unsafe { ptr.as_ref() }, cb) else {
        return;
    };
    let s = t.inner.snapshot();
    let view = DmRecoveryRequestSnapshot {
        requests: s.requests,
        peer_requests: s.peer_requests,
        congestion_requests: s.congestion_requests,
        client_requests: s.client_requests,
        completed: s.completed,
        superseded: s.superseded,
        pending: s.pending,
        last_wait_ns: s.last_wait_ns,
        max_wait_ns: s.max_wait_ns,
        epoch: s.epoch,
        last_source: DmSlice::from_str(&s.last_source),
    };
    unsafe { cb(ctx, &view) };
}

pub struct DmFrameIntervalWindow {
    inner: FrameIntervalWindow,
}

#[no_mangle]
pub extern "C" fn dm_platform_frame_interval_window_new(
    capacity: usize,
) -> *mut DmFrameIntervalWindow {
    Box::into_raw(Box::new(DmFrameIntervalWindow {
        inner: FrameIntervalWindow::new(capacity),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_frame_interval_window_free(ptr: *mut DmFrameIntervalWindow) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_frame_interval_window_reset(
    ptr: *mut DmFrameIntervalWindow,
    video_stream_id: u64,
    session_generation: u64,
    device_id: DmSlice,
) {
    if let (Some(w), Ok(id)) = (unsafe { ptr.as_mut() }, unsafe { device_id.as_str() }) {
        w.inner.reset(video_stream_id, session_generation, id);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_frame_interval_window_sync_stream(
    ptr: *mut DmFrameIntervalWindow,
    video_stream_id: u64,
    session_generation: u64,
    device_id: DmSlice,
) -> bool {
    let (Some(w), Ok(id)) = (unsafe { ptr.as_mut() }, unsafe { device_id.as_str() }) else {
        return false;
    };
    w.inner.sync_stream(video_stream_id, session_generation, id)
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_frame_interval_window_record_frame(
    ptr: *mut DmFrameIntervalWindow,
    timestamp_ns: u64,
    is_static_frame: bool,
) {
    if let Some(w) = unsafe { ptr.as_mut() } {
        w.inner.record_frame(timestamp_ns, is_static_frame);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_frame_interval_window_record_interval_ms(
    ptr: *mut DmFrameIntervalWindow,
    interval_ms: f64,
    is_static_frame: bool,
) {
    if let Some(w) = unsafe { ptr.as_mut() } {
        w.inner.record_interval_ms(interval_ms, is_static_frame);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_frame_interval_window_percentiles(
    ptr: *const DmFrameIntervalWindow,
    has_active_p95: *mut bool,
    active_p95: *mut f64,
    has_active_p99: *mut bool,
    active_p99: *mut f64,
    has_static_p95: *mut bool,
    static_p95: *mut f64,
    has_static_p99: *mut bool,
    static_p99: *mut f64,
) {
    let Some(w) = (unsafe { ptr.as_ref() }) else {
        return;
    };
    let set = |opt: Option<f64>, has: *mut bool, val: *mut f64| {
        if !has.is_null() {
            unsafe { *has = opt.is_some() };
        }
        if !val.is_null() {
            unsafe { *val = opt.unwrap_or(0.0) };
        }
    };
    set(w.inner.active_p95_ms(), has_active_p95, active_p95);
    set(w.inner.active_p99_ms(), has_active_p99, active_p99);
    set(w.inner.static_p95_ms(), has_static_p95, static_p95);
    set(w.inner.static_p99_ms(), has_static_p99, static_p99);
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_frame_interval_window_counts(
    ptr: *const DmFrameIntervalWindow,
    out_active: *mut usize,
    out_static: *mut usize,
    out_capacity: *mut usize,
    out_video_stream_id: *mut u64,
    out_session_generation: *mut u64,
    out_device_id: *mut DmOwnedBytes,
) {
    let Some(w) = (unsafe { ptr.as_ref() }) else {
        return;
    };
    if !out_active.is_null() {
        unsafe { *out_active = w.inner.active_sample_count() };
    }
    if !out_static.is_null() {
        unsafe { *out_static = w.inner.static_sample_count() };
    }
    if !out_capacity.is_null() {
        unsafe { *out_capacity = w.inner.capacity() };
    }
    if !out_video_stream_id.is_null() {
        unsafe { *out_video_stream_id = w.inner.video_stream_id() };
    }
    if !out_session_generation.is_null() {
        unsafe { *out_session_generation = w.inner.session_generation() };
    }
    if !out_device_id.is_null() {
        unsafe { *out_device_id = DmOwnedBytes::from_string(w.inner.device_id().to_string()) };
    }
}

// ---------------------------------------------------------------------------
// session_profile
// ---------------------------------------------------------------------------

use crate::protocol_ffi::DmCapabilitySetView;

fn emit_proto_caps(
    caps: &deskmate_protocol::protocol::CapabilitySet,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, DmCapabilitySetView)>,
) {
    let Some(cb) = cb else { return };
    let enc: Vec<u8> = caps.encoders.iter().map(|&e| e as u8).collect();
    let pf: Vec<u8> = caps.pixel_formats.iter().map(|&p| p as u8).collect();
    let res: Vec<DmDisplayResolution> = caps.resolutions.iter().copied().map(Into::into).collect();
    let view = DmCapabilitySetView {
        encoders: if enc.is_empty() {
            ptr::null()
        } else {
            enc.as_ptr()
        },
        encoders_len: enc.len(),
        pixel_formats: if pf.is_empty() {
            ptr::null()
        } else {
            pf.as_ptr()
        },
        pixel_formats_len: pf.len(),
        resolutions: if res.is_empty() {
            ptr::null()
        } else {
            res.as_ptr()
        },
        resolutions_len: res.len(),
    };
    unsafe { cb(ctx, view) };
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_make_host_capabilities(
    width: u16,
    height: u16,
    refresh_hz: u16,
    allow_hevc: bool,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, DmCapabilitySetView)>,
) {
    let caps = make_host_capabilities(width, height, refresh_hz, allow_hevc);
    emit_proto_caps(&caps, ctx, cb);
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_make_device_capabilities(
    width: u16,
    height: u16,
    refresh_hz: u16,
    prefer_hevc: bool,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, DmCapabilitySetView)>,
) {
    let caps = make_device_capabilities(width, height, refresh_hz, prefer_hevc);
    emit_proto_caps(&caps, ctx, cb);
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmHostSessionConfigOut {
    pub video_stream_id: u32,
    pub initial_config_id: u32,
    pub protocol_revision: u32,
    pub limits: DmSessionLimits,
    pub scheduler: DmSendSchedulerConfig,
    pub accept_device_resolution: bool,
    pub host_capabilities: DmHostCapabilities,
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_make_host_session_config(
    video_stream_id: u32,
    config_id: u32,
    width: u16,
    height: u16,
    refresh_hz: u16,
    allow_hevc: bool,
    accept_device_resolution: bool,
    out: *mut DmHostSessionConfigOut,
    ctx: *mut c_void,
    on_caps: Option<unsafe extern "C" fn(*mut c_void, DmCapabilitySetView)>,
) -> bool {
    let Some(o) = (unsafe { out.as_mut() }) else {
        return false;
    };
    let cfg = make_host_session_config(
        video_stream_id,
        config_id,
        width,
        height,
        refresh_hz,
        allow_hevc,
        accept_device_resolution,
    );
    *o = DmHostSessionConfigOut {
        video_stream_id: cfg.video_stream_id,
        initial_config_id: cfg.initial_config_id,
        protocol_revision: cfg.protocol_revision,
        limits: DmSessionLimits {
            stage_timeout_ns: cfg.limits.stage_timeout_ns,
            initial_idr_timeout_ns: cfg.limits.initial_idr_timeout_ns,
            pause_grace_timeout_ns: cfg.limits.pause_grace_timeout_ns,
            video_fragment_payload: cfg.limits.video_fragment_payload,
        },
        scheduler: DmSendSchedulerConfig {
            max_video_urbs: cfg.scheduler.max_video_urbs,
            max_pending_video_bytes: cfg.scheduler.max_pending_video_bytes,
            max_pending_audio_packets: cfg.scheduler.max_pending_audio_packets,
            max_oldest_unsent_frame_age_ns: cfg.scheduler.max_oldest_unsent_frame_age_ns,
            recovery_retry_ns: cfg.scheduler.recovery_retry_ns,
            max_pending_low_priority_packets: cfg.scheduler.max_pending_low_priority_packets,
        },
        accept_device_resolution: cfg.accept_device_resolution,
        host_capabilities: cfg.host_capabilities.into(),
    };
    emit_proto_caps(&cfg.capabilities, ctx, on_caps);
    true
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmDeviceSessionConfigOut {
    pub session_nonce: u32,
    pub protocol_revision: u32,
    pub client_platform: u8,
    pub limits: DmSessionLimits,
    pub recovery_retry_ns: u64,
    pub supports_clipboard_sync: bool,
    pub supports_readiness_feedback: bool,
    pub supports_input_share: bool,
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_make_device_session_config(
    session_nonce: u32,
    width: u16,
    height: u16,
    refresh_hz: u16,
    prefer_hevc: bool,
    client_platform: u8,
    out: *mut DmDeviceSessionConfigOut,
    ctx: *mut c_void,
    on_caps: Option<unsafe extern "C" fn(*mut c_void, DmCapabilitySetView)>,
) -> bool {
    let Some(o) = (unsafe { out.as_mut() }) else {
        return false;
    };
    let plat = crate::session_ffi::client_platform_from_u8(client_platform);
    let cfg =
        make_device_session_config(session_nonce, width, height, refresh_hz, prefer_hevc, plat);
    *o = DmDeviceSessionConfigOut {
        session_nonce: cfg.session_nonce,
        protocol_revision: cfg.protocol_revision,
        client_platform: cfg.client_platform as u8,
        limits: DmSessionLimits {
            stage_timeout_ns: cfg.limits.stage_timeout_ns,
            initial_idr_timeout_ns: cfg.limits.initial_idr_timeout_ns,
            pause_grace_timeout_ns: cfg.limits.pause_grace_timeout_ns,
            video_fragment_payload: cfg.limits.video_fragment_payload,
        },
        recovery_retry_ns: cfg.recovery.retry_ns,
        supports_clipboard_sync: cfg.supports_clipboard_sync,
        supports_readiness_feedback: cfg.supports_readiness_feedback,
        supports_input_share: cfg.supports_input_share,
    };
    emit_proto_caps(&cfg.capabilities, ctx, on_caps);
    true
}

// ---------------------------------------------------------------------------
// update_crypto
// ---------------------------------------------------------------------------

pub struct DmUpdateSha256Hasher {
    inner: Sha256Hasher,
}

#[no_mangle]
pub extern "C" fn dm_platform_sha256_hasher_new() -> *mut DmUpdateSha256Hasher {
    Box::into_raw(Box::new(DmUpdateSha256Hasher {
        inner: Sha256Hasher::new(),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_sha256_hasher_free(ptr: *mut DmUpdateSha256Hasher) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_sha256_hasher_update(
    ptr: *mut DmUpdateSha256Hasher,
    data: DmSlice,
) {
    if let (Some(h), Ok(b)) = (unsafe { ptr.as_mut() }, unsafe { data.as_bytes() }) {
        h.inner.update(b);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_sha256_hasher_finalize(
    ptr: *mut DmUpdateSha256Hasher,
    out_32: *mut u8,
) -> bool {
    let (Some(h), false) = (unsafe { ptr.as_mut() }, out_32.is_null()) else {
        return false;
    };
    let d = std::mem::replace(&mut h.inner, Sha256Hasher::new()).finalize();
    unsafe { ptr::copy_nonoverlapping(d.as_ptr(), out_32, 32) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_sha256(data: DmSlice, out_32: *mut u8) -> bool {
    if out_32.is_null() {
        return false;
    }
    let Ok(b) = (unsafe { data.as_bytes() }) else {
        return false;
    };
    let d = update_sha256(b);
    unsafe { ptr::copy_nonoverlapping(d.as_ptr(), out_32, 32) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_sha256_file(
    path: DmSlice,
    out_32: *mut u8,
    out_size: *mut u64,
) -> bool {
    if out_32.is_null() || out_size.is_null() {
        return false;
    }
    let Ok(p) = (unsafe { path.as_str() }) else {
        return false;
    };
    match update_sha256_file(p) {
        Ok((hash, size)) => {
            unsafe {
                ptr::copy_nonoverlapping(hash.as_ptr(), out_32, 32);
                *out_size = size;
            }
            true
        }
        Err(_) => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_sha512(data: DmSlice, out_64: *mut u8) -> bool {
    if out_64.is_null() {
        return false;
    }
    let Ok(b) = (unsafe { data.as_bytes() }) else {
        return false;
    };
    let d = update_sha512(b);
    unsafe { ptr::copy_nonoverlapping(d.as_ptr(), out_64, 64) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_ed25519_verify(
    pubkey_32: *const u8,
    message: DmSlice,
    signature_64: *const u8,
) -> bool {
    if pubkey_32.is_null() || signature_64.is_null() {
        return false;
    }
    let Ok(msg) = (unsafe { message.as_bytes() }) else {
        return false;
    };
    let pk: &[u8; 32] = unsafe { &*(pubkey_32 as *const [u8; 32]) };
    let sig: &[u8; 64] = unsafe { &*(signature_64 as *const [u8; 64]) };
    update_ed25519_verify(pk, msg, sig)
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_hex_encode(bytes: DmSlice, out: *mut DmOwnedBytes) -> bool {
    let (Ok(b), Some(o)) = (unsafe { bytes.as_bytes() }, unsafe { out.as_mut() }) else {
        return false;
    };
    *o = DmOwnedBytes::from_string(update_hex_encode(b));
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_hex_decode(hex: DmSlice, out: *mut DmOwnedBytes) -> bool {
    let (Ok(s), Some(o)) = (unsafe { hex.as_str() }, unsafe { out.as_mut() }) else {
        return false;
    };
    let mut vec = Vec::new();
    if !update_hex_decode(s, &mut vec) {
        return false;
    }
    *o = DmOwnedBytes::from_vec(vec);
    true
}

// ---------------------------------------------------------------------------
// update_manifest
// ---------------------------------------------------------------------------

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmSemVer {
    pub major: i32,
    pub minor: i32,
    pub patch: i32,
    pub prerelease: DmSlice,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmUpdateArtifact {
    pub url: DmSlice,
    pub sha256: DmSlice,
    pub size: u64,
    pub signature: DmSlice,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmUpdateManifest {
    pub schema: i32,
    pub version: DmSlice,
    pub tag: DmSlice,
    pub published_at: DmSlice,
    pub release_url: DmSlice,
    pub notes: DmSlice,
    pub has_artifact: bool,
    pub artifact: DmUpdateArtifact,
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_parse_semver(
    text: DmSlice,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmSemVer)>,
) -> bool {
    let Ok(s) = (unsafe { text.as_str() }) else {
        return false;
    };
    let Some(sv) = parse_semver(s) else {
        return false;
    };
    if let Some(cb) = cb {
        let view = DmSemVer {
            major: sv.major,
            minor: sv.minor,
            patch: sv.patch,
            prerelease: DmSlice::from_str(&sv.prerelease),
        };
        unsafe { cb(ctx, &view) };
    }
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_compare_semver_struct(
    a: *const DmSemVer,
    b: *const DmSemVer,
) -> i32 {
    let (Some(a), Some(b)) = (unsafe { a.as_ref() }, unsafe { b.as_ref() }) else {
        return 0;
    };
    let (Ok(ap), Ok(bp)) = (unsafe { a.prerelease.as_str() }, unsafe {
        b.prerelease.as_str()
    }) else {
        return 0;
    };
    let sa = SemVer {
        major: a.major,
        minor: a.minor,
        patch: a.patch,
        prerelease: ap.to_string(),
    };
    let sb = SemVer {
        major: b.major,
        minor: b.minor,
        patch: b.patch,
        prerelease: bp.to_string(),
    };
    match compare_semver(&sa, &sb) {
        std::cmp::Ordering::Less => -1,
        std::cmp::Ordering::Equal => 0,
        std::cmp::Ordering::Greater => 1,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_is_newer_version(
    candidate: DmSlice,
    current: DmSlice,
) -> bool {
    let (Ok(cand), Ok(curr)) = (unsafe { candidate.as_str() }, unsafe { current.as_str() }) else {
        return false;
    };
    is_newer_version(cand, curr)
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_canonical_update_message(
    version: DmSlice,
    platform: DmSlice,
    sha256_hex: DmSlice,
    size: u64,
    out: *mut DmOwnedBytes,
) -> bool {
    let (Ok(v), Ok(p), Ok(h), Some(o)) = (
        unsafe { version.as_str() },
        unsafe { platform.as_str() },
        unsafe { sha256_hex.as_str() },
        unsafe { out.as_mut() },
    ) else {
        return false;
    };
    *o = DmOwnedBytes::from_string(canonical_update_message(v, p, h, size));
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_parse_update_manifest(
    json: DmSlice,
    platform_key: DmSlice,
    out_error: *mut DmOwnedBytes,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmUpdateManifest)>,
) -> bool {
    let (Ok(j), Ok(pk)) = (unsafe { json.as_str() }, unsafe { platform_key.as_str() }) else {
        if let Some(err) = unsafe { out_error.as_mut() } {
            *err = DmOwnedBytes::from_string("invalid utf-8".to_string());
        }
        return false;
    };
    match parse_update_manifest(j, pk) {
        Ok(m) => {
            if let Some(cb) = cb {
                let (has_art, art_view) = match m.artifact.as_ref() {
                    Some(a) => (
                        true,
                        DmUpdateArtifact {
                            url: DmSlice::from_str(&a.url),
                            sha256: DmSlice::from_str(&a.sha256),
                            size: a.size,
                            signature: DmSlice::from_str(&a.signature),
                        },
                    ),
                    None => (
                        false,
                        DmUpdateArtifact {
                            url: DmSlice::EMPTY,
                            sha256: DmSlice::EMPTY,
                            size: 0,
                            signature: DmSlice::EMPTY,
                        },
                    ),
                };
                let view = DmUpdateManifest {
                    schema: m.schema,
                    version: DmSlice::from_str(&m.version),
                    tag: DmSlice::from_str(&m.tag),
                    published_at: DmSlice::from_str(&m.published_at),
                    release_url: DmSlice::from_str(&m.release_url),
                    notes: DmSlice::from_str(&m.notes),
                    has_artifact: has_art,
                    artifact: art_view,
                };
                unsafe { cb(ctx, &view) };
            }
            true
        }
        Err(e) => {
            if let Some(err) = unsafe { out_error.as_mut() } {
                *err = DmOwnedBytes::from_string(e);
            }
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_verify_artifact_signature(
    version: DmSlice,
    platform: DmSlice,
    artifact: *const DmUpdateArtifact,
    pubkey_hex: DmSlice,
) -> bool {
    let (Ok(v), Ok(p), Some(a), Ok(pk)) = (
        unsafe { version.as_str() },
        unsafe { platform.as_str() },
        unsafe { artifact.as_ref() },
        unsafe { pubkey_hex.as_str() },
    ) else {
        return false;
    };
    let (Ok(url), Ok(sha), Ok(sig)) = (
        unsafe { a.url.as_str() },
        unsafe { a.sha256.as_str() },
        unsafe { a.signature.as_str() },
    ) else {
        return false;
    };
    let rust_art = UpdateArtifact {
        url: url.to_string(),
        sha256: sha.to_string(),
        size: a.size,
        signature: sig.to_string(),
    };
    verify_artifact_signature(v, p, &rust_art, pk)
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_apply_mirror_prefix(
    url: DmSlice,
    mirror_prefix: DmSlice,
    out: *mut DmOwnedBytes,
) -> bool {
    let (Ok(u), Ok(mp), Some(o)) = (
        unsafe { url.as_str() },
        unsafe { mirror_prefix.as_str() },
        unsafe { out.as_mut() },
    ) else {
        return false;
    };
    *o = DmOwnedBytes::from_string(apply_mirror_prefix(u, mp));
    true
}

// ---------------------------------------------------------------------------
// utf8_path
// ---------------------------------------------------------------------------

#[no_mangle]
pub unsafe extern "C" fn dm_platform_utf8_path_normalize(
    path: DmSlice,
    out: *mut DmOwnedBytes,
) -> bool {
    let (Ok(p), Some(o)) = (unsafe { path.as_str() }, unsafe { out.as_mut() }) else {
        return false;
    };
    let pb = utf8_to_fs_path(p);
    *o = DmOwnedBytes::from_string(fs_path_to_utf8(&pb));
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_platform_utf8_path_append_suffix(
    path: DmSlice,
    suffix: DmSlice,
    out: *mut DmOwnedBytes,
) -> bool {
    let (Ok(p), Ok(s), Some(o)) = (
        unsafe { path.as_str() },
        unsafe { suffix.as_str() },
        unsafe { out.as_mut() },
    ) else {
        return false;
    };
    let pb = append_fs_suffix(&utf8_to_fs_path(p), s);
    *o = DmOwnedBytes::from_string(fs_path_to_utf8(&pb));
    true
}
