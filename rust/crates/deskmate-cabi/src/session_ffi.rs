//! C-ABI bindings for `HostSession`, `DeviceSession`, `SurfaceOwner`, and
//! callback vtables bridging C++ `ByteIo`, `MonotonicClock`, `HostBoundary`,
//! `DeviceBoundary`, and `SurfaceReferenceOps` into Rust.

use std::ffi::c_void;
use std::ptr;
use std::sync::Arc;

use deskmate_protocol::io::{ByteIo, IoResult, IoStatus, MonotonicClock};
use deskmate_protocol::lifecycle::{SurfaceLease, SurfaceOwner, SurfaceReferenceOps};
use deskmate_protocol::protocol::{
    encode_video_fragments, ClientPlatform, Header, HostCapabilities, VideoFrameToSend, WorkMode,
    K_FLAG_KEY_FRAME,
};
use deskmate_protocol::recovery::DeviceRecoveryConfig;
use deskmate_protocol::scheduler::{
    HostSendScheduler, IdrRequestReason, ScheduledVideoFrame, SchedulerIdrRequest,
    SchedulerOutputStats, SchedulerQueueStatus, SchedulerRecoveryCompletion,
    SchedulerRecoveryRecord, SchedulerRecoveryStats, SendSchedulerConfig,
};
use deskmate_protocol::session::{
    BoundaryResult, DeviceBoundary, DeviceSessionConfig, HostBoundary, HostEvent, HostInputState,
    HostSessionConfig, HostVideoState, NegotiatedStream, ReconfigurationPhase,
    ReconfigurationStatus, SessionCommandStatus, SessionLimits,
};
use deskmate_protocol::{DeviceSession, HostSession};

use crate::ffi_util::{DmProtoError, DmSlice};
use crate::protocol_ffi::{
    control_opcode_from_u8, emit_capability_set, session_state_to_u8, work_mode_from_u8,
    DmAudioFrame, DmCapabilitySetView, DmClockEstimate, DmColorProfileMessage, DmHostCapabilities,
    DmInputEvent, DmInputShareControlMessage, DmLanTransportFeedbackMessage,
    DmLanVideoConfigMessage, DmMicControlMessage, DmPenInputEvent, DmSessionReadinessMessage,
    DmStreamProfile, DmStreamQualityMessage, DmTabletTargetInfoMessage,
};

use crate::ffi_util::dm_free_fn;

use crate::ffi_util::{dm_from_fields, dm_handle_const, dm_handle_mut};

use crate::ffi_util::dm_opt_out_fn;

// ---------------------------------------------------------------------------
// Callback vtables (C++ -> Rust)
// ---------------------------------------------------------------------------

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmIoResult {
    pub status: u8,
    pub bytes: usize,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmWriteCompletion {
    pub status: u8,
    pub requested_bytes: usize,
    pub completed_bytes: usize,
}

pub(crate) fn io_status_from_u8(v: u8) -> IoStatus {
    match v {
        0 => IoStatus::Ok,
        1 => IoStatus::WouldBlock,
        2 => IoStatus::Closed,
        _ => IoStatus::Error,
    }
}

pub(crate) fn io_status_to_u8(s: IoStatus) -> u8 {
    match s {
        IoStatus::Ok => 0,
        IoStatus::WouldBlock => 1,
        IoStatus::Closed => 2,
        IoStatus::Error => 3,
    }
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct DmByteIoVTable {
    pub ctx: *mut c_void,
    pub read: Option<unsafe extern "C" fn(*mut c_void, *mut u8, usize) -> DmIoResult>,
    pub write: Option<unsafe extern "C" fn(*mut c_void, *const u8, usize) -> DmIoResult>,
    pub cancel: Option<unsafe extern "C" fn(*mut c_void)>,
}

// SAFETY: Host/Device sessions are single-owner handles whose ByteIo calls are
// always executed from the owning session thread.
unsafe impl Send for DmByteIoVTable {}

pub(crate) struct CallbackByteIo {
    pub vtable: DmByteIoVTable,
}

impl ByteIo for CallbackByteIo {
    fn read(&mut self, destination: &mut [u8]) -> IoResult {
        let Some(f) = self.vtable.read else {
            return IoResult::error();
        };
        let res = unsafe { f(self.vtable.ctx, destination.as_mut_ptr(), destination.len()) };
        IoResult {
            status: io_status_from_u8(res.status),
            bytes: res.bytes.min(destination.len()),
        }
    }

    fn write(&mut self, source: &[u8]) -> IoResult {
        let Some(f) = self.vtable.write else {
            return IoResult::error();
        };
        let res = unsafe { f(self.vtable.ctx, source.as_ptr(), source.len()) };
        IoResult {
            status: io_status_from_u8(res.status),
            bytes: res.bytes.min(source.len()),
        }
    }

    fn cancel(&mut self) {
        if let Some(f) = self.vtable.cancel {
            unsafe { f(self.vtable.ctx) };
        }
    }
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct DmClockVTable {
    pub ctx: *mut c_void,
    pub now_ns: Option<unsafe extern "C" fn(*mut c_void) -> u64>,
}

// SAFETY: `MonotonicClock::now_ns()` is documented `const noexcept` and must be
// safe to invoke across threads (e.g. `PinAttemptGuard` guarded by a mutex).
unsafe impl Send for DmClockVTable {}
unsafe impl Sync for DmClockVTable {}

#[derive(Clone, Copy)]
pub(crate) struct CallbackClock {
    pub vtable: DmClockVTable,
}

impl MonotonicClock for CallbackClock {
    fn now_ns(&self) -> u64 {
        match self.vtable.now_ns {
            Some(f) => unsafe { f(self.vtable.ctx) },
            None => 0,
        }
    }
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct DmHostBoundaryVTable {
    pub ctx: *mut c_void,
    pub set_capture_encoding_intent: Option<unsafe extern "C" fn(*mut c_void, bool)>,
    pub set_input_injection_intent: Option<unsafe extern "C" fn(*mut c_void, bool)>,
    pub destroy_extended_display: Option<unsafe extern "C" fn(*mut c_void)>,
    pub drain_callbacks: Option<unsafe extern "C" fn(*mut c_void)>,
}

unsafe impl Send for DmHostBoundaryVTable {}

pub(crate) struct CallbackHostBoundary {
    vtable: DmHostBoundaryVTable,
}

impl HostBoundary for CallbackHostBoundary {
    fn set_capture_encoding_intent(&mut self, enabled: bool) {
        if let Some(f) = self.vtable.set_capture_encoding_intent {
            unsafe { f(self.vtable.ctx, enabled) };
        }
    }

    fn set_input_injection_intent(&mut self, enabled: bool) {
        if let Some(f) = self.vtable.set_input_injection_intent {
            unsafe { f(self.vtable.ctx, enabled) };
        }
    }

    fn destroy_extended_display(&mut self) {
        if let Some(f) = self.vtable.destroy_extended_display {
            unsafe { f(self.vtable.ctx) };
        }
    }

    fn drain_callbacks(&mut self) {
        if let Some(f) = self.vtable.drain_callbacks {
            unsafe { f(self.vtable.ctx) };
        }
    }
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct DmDeviceBoundaryVTable {
    pub ctx: *mut c_void,
    pub prepare_stream:
        Option<unsafe extern "C" fn(*mut c_void, *const DmStreamProfile, u32) -> u8>,
    pub commit_stream:
        Option<unsafe extern "C" fn(*mut c_void, *const DmStreamProfile, u32, u32) -> u8>,
    pub discard_prepared_stream: Option<unsafe extern "C" fn(*mut c_void, u32)>,
    pub rollback_stream: Option<unsafe extern "C" fn(*mut c_void, u32, u32)>,
    pub release_stream: Option<unsafe extern "C" fn(*mut c_void, u32, u32)>,
    pub drain_callbacks: Option<unsafe extern "C" fn(*mut c_void)>,
}

unsafe impl Send for DmDeviceBoundaryVTable {}

struct CallbackDeviceBoundary {
    vtable: DmDeviceBoundaryVTable,
}

fn boundary_result_from_u8(v: u8) -> BoundaryResult {
    match v {
        0 => BoundaryResult::Ok,
        1 => BoundaryResult::DisplayError,
        _ => BoundaryResult::Failed,
    }
}

impl DeviceBoundary for CallbackDeviceBoundary {
    fn prepare_stream(
        &mut self,
        profile: &deskmate_protocol::protocol::StreamProfile,
        config_id: u32,
    ) -> BoundaryResult {
        let Some(f) = self.vtable.prepare_stream else {
            return BoundaryResult::Ok;
        };
        let p = DmStreamProfile::from(*profile);
        boundary_result_from_u8(unsafe { f(self.vtable.ctx, &p, config_id) })
    }

    fn commit_stream(
        &mut self,
        profile: &deskmate_protocol::protocol::StreamProfile,
        config_id: u32,
        video_stream_id: u32,
    ) -> BoundaryResult {
        let Some(f) = self.vtable.commit_stream else {
            return BoundaryResult::Ok;
        };
        let p = DmStreamProfile::from(*profile);
        boundary_result_from_u8(unsafe { f(self.vtable.ctx, &p, config_id, video_stream_id) })
    }

    fn discard_prepared_stream(&mut self, config_id: u32) {
        if let Some(f) = self.vtable.discard_prepared_stream {
            unsafe { f(self.vtable.ctx, config_id) };
        }
    }

    fn rollback_stream(&mut self, config_id: u32, video_stream_id: u32) {
        if let Some(f) = self.vtable.rollback_stream {
            unsafe { f(self.vtable.ctx, config_id, video_stream_id) };
        }
    }

    fn release_stream(&mut self, config_id: u32, video_stream_id: u32) {
        if let Some(f) = self.vtable.release_stream {
            unsafe { f(self.vtable.ctx, config_id, video_stream_id) };
        }
    }

    fn drain_callbacks(&mut self) {
        if let Some(f) = self.vtable.drain_callbacks {
            unsafe { f(self.vtable.ctx) };
        }
    }
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct DmSurfaceRefOpsVTable {
    pub ctx: *mut c_void,
    pub add_reference: Option<unsafe extern "C" fn(*mut c_void)>,
    pub remove_reference: Option<unsafe extern "C" fn(*mut c_void)>,
}

unsafe impl Send for DmSurfaceRefOpsVTable {}
unsafe impl Sync for DmSurfaceRefOpsVTable {}

struct CallbackSurfaceRefOps {
    vtable: DmSurfaceRefOpsVTable,
}

impl SurfaceReferenceOps for CallbackSurfaceRefOps {
    fn add_reference(&self) {
        if let Some(f) = self.vtable.add_reference {
            unsafe { f(self.vtable.ctx) };
        }
    }

    fn remove_reference(&self) {
        if let Some(f) = self.vtable.remove_reference {
            unsafe { f(self.vtable.ctx) };
        }
    }
}

// ---------------------------------------------------------------------------
// SurfaceOwner / SurfaceLease
// ---------------------------------------------------------------------------

pub struct DmSurfaceOwner {
    inner: Arc<SurfaceOwner>,
}

pub struct DmSurfaceLease {
    inner: SurfaceLease,
}

#[no_mangle]
pub extern "C" fn dm_surface_owner_new(ops: DmSurfaceRefOpsVTable) -> *mut DmSurfaceOwner {
    let inner = if ops.add_reference.is_some() || ops.remove_reference.is_some() {
        SurfaceOwner::new(Some(Arc::new(CallbackSurfaceRefOps { vtable: ops })))
    } else {
        SurfaceOwner::new(None)
    };
    Box::into_raw(Box::new(DmSurfaceOwner {
        inner: Arc::new(inner),
    }))
}

dm_free_fn! {
    dm_surface_owner_free(DmSurfaceOwner),
}

dm_handle_const! {
    dm_surface_owner_attach(ptr: DmSurfaceOwner) -> u64 = 0 => |s| { s.inner.attach() }

    dm_surface_owner_invalidate(ptr: DmSurfaceOwner) -> () = () => |s| { s.inner.invalidate(); }

    dm_surface_owner_available(ptr: DmSurfaceOwner) -> bool = false => |s| { s.inner.available() }

    dm_surface_owner_generation(ptr: DmSurfaceOwner) -> u64 = 0 => |s| { s.inner.generation() }

    dm_surface_owner_reference_count(ptr: DmSurfaceOwner) -> usize = 0 => |s| { s.inner.reference_count() }

    dm_surface_owner_can_render(ptr: DmSurfaceOwner, generation: u64) -> bool = false => |s| {
        s.inner.can_render(generation)
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_surface_owner_acquire(
    ptr: *const DmSurfaceOwner,
) -> *mut DmSurfaceLease {
    let Some(s) = (unsafe { ptr.as_ref() }) else {
        return ptr::null_mut();
    };
    match s.inner.acquire() {
        Some(lease) => Box::into_raw(Box::new(DmSurfaceLease { inner: lease })),
        None => ptr::null_mut(),
    }
}

dm_free_fn! {
    dm_surface_lease_free(DmSurfaceLease),
}

dm_handle_mut! {
    dm_surface_lease_release(ptr: DmSurfaceLease) -> () = () => |l| { l.inner.release(); }
}

dm_handle_const! {
    dm_surface_lease_holds_reference(ptr: DmSurfaceLease) -> bool = false => |l| { l.inner.holds_reference() }

    dm_surface_lease_can_render(ptr: DmSurfaceLease) -> bool = false => |l| { l.inner.can_render() }

    dm_surface_lease_generation(ptr: DmSurfaceLease) -> u64 = 0 => |l| { l.inner.generation() }
}

// ---------------------------------------------------------------------------
// Shared session C-ABI structs
// ---------------------------------------------------------------------------

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmNegotiatedStream {
    pub profile: DmStreamProfile,
    pub config_id: u32,
    pub video_stream_id: u32,
}

impl From<&NegotiatedStream> for DmNegotiatedStream {
    fn from(n: &NegotiatedStream) -> Self {
        Self {
            profile: n.profile.into(),
            config_id: n.config_id,
            video_stream_id: n.video_stream_id,
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmSchedulerIdrRequest {
    pub recovery_id: u32,
    pub reason: u8,
    pub requested_at_ns: u64,
}

fn idr_reason_to_u8(r: IdrRequestReason) -> u8 {
    match r {
        IdrRequestReason::Congestion => 0,
        IdrRequestReason::PeerRequest => 1,
        IdrRequestReason::LocalModeRecovery => 2,
    }
}

impl From<SchedulerIdrRequest> for DmSchedulerIdrRequest {
    fn from(r: SchedulerIdrRequest) -> Self {
        Self {
            recovery_id: r.recovery_id,
            reason: idr_reason_to_u8(r.reason),
            requested_at_ns: r.requested_at_ns,
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmSchedulerRecoveryCompletion {
    pub recovery_id: u32,
    pub reason: u8,
    pub requested_at_ns: u64,
    pub first_write_at_ns: u64,
    pub completed_at_ns: u64,
    pub generation: u64,
    pub sequence_id: u64,
    pub has_first_write: bool,
    pub has_completed: bool,
}

impl From<SchedulerRecoveryCompletion> for DmSchedulerRecoveryCompletion {
    fn from(c: SchedulerRecoveryCompletion) -> Self {
        Self {
            recovery_id: c.recovery_id,
            reason: idr_reason_to_u8(c.reason),
            requested_at_ns: c.requested_at_ns,
            first_write_at_ns: c.first_write_at_ns,
            completed_at_ns: c.completed_at_ns,
            generation: c.generation,
            sequence_id: c.sequence_id,
            has_first_write: c.has_first_write,
            has_completed: c.has_completed,
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmSchedulerRecoveryRecord {
    pub recovery_id: u32,
    pub reason: u8,
    pub requested_at_ns: u64,
    pub first_write_at_ns: u64,
    pub in_flight: bool,
    pub generation: u64,
    pub sequence_id: u64,
    pub has_first_write: bool,
}

impl From<SchedulerRecoveryRecord> for DmSchedulerRecoveryRecord {
    fn from(r: SchedulerRecoveryRecord) -> Self {
        Self {
            recovery_id: r.recovery_id,
            reason: idr_reason_to_u8(r.reason),
            requested_at_ns: r.requested_at_ns,
            first_write_at_ns: r.first_write_at_ns,
            in_flight: r.in_flight,
            generation: r.generation,
            sequence_id: r.sequence_id,
            has_first_write: r.has_first_write,
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmSchedulerRecoveryStats {
    pub generation: u64,
    pub requests: u64,
    pub peer_requests: u64,
    pub congestion_requests: u64,
    pub local_mode_requests: u64,
    pub first_writes: u64,
    pub completed: u64,
    pub active_records: u64,
    pub has_last_wait: bool,
    pub last_wait_ns: u64,
    pub max_wait_ns: u64,
    pub last_wait_source: u8,
    pub last_wait_recovery_id: u32,
    pub last_wait_sequence_id: u64,
    pub has_last_completion: bool,
    pub last_completed_wait_ns: u64,
    pub last_completed_at_ns: u64,
    pub last_completed_source: u8,
    pub last_completed_recovery_id: u32,
    pub last_completed_sequence_id: u64,
    pub has_last_request: bool,
    pub last_request_source: u8,
    pub last_request_recovery_id: u32,
    pub last_request_sequence_id: u64,
}

impl From<SchedulerRecoveryStats> for DmSchedulerRecoveryStats {
    fn from(s: SchedulerRecoveryStats) -> Self {
        Self {
            generation: s.generation,
            requests: s.requests,
            peer_requests: s.peer_requests,
            congestion_requests: s.congestion_requests,
            local_mode_requests: s.local_mode_requests,
            first_writes: s.first_writes,
            completed: s.completed,
            active_records: s.active_records,
            has_last_wait: s.has_last_wait,
            last_wait_ns: s.last_wait_ns,
            max_wait_ns: s.max_wait_ns,
            last_wait_source: idr_reason_to_u8(s.last_wait_source),
            last_wait_recovery_id: s.last_wait_recovery_id,
            last_wait_sequence_id: s.last_wait_sequence_id,
            has_last_completion: s.has_last_completion,
            last_completed_wait_ns: s.last_completed_wait_ns,
            last_completed_at_ns: s.last_completed_at_ns,
            last_completed_source: idr_reason_to_u8(s.last_completed_source),
            last_completed_recovery_id: s.last_completed_recovery_id,
            last_completed_sequence_id: s.last_completed_sequence_id,
            has_last_request: s.has_last_request,
            last_request_source: idr_reason_to_u8(s.last_request_source),
            last_request_recovery_id: s.last_request_recovery_id,
            last_request_sequence_id: s.last_request_sequence_id,
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmSchedulerOutputStats {
    pub video_frames_enqueued: u64,
    pub video_frames_submitted: u64,
    pub video_frames_completed: u64,
    pub video_frames_failed: u64,
    pub video_frames_dropped: u64,
    pub video_bytes_enqueued: u64,
    pub video_bytes_submitted: u64,
    pub video_bytes_completed: u64,
    pub video_bytes_partial: u64,
}

dm_from_fields! {
    SchedulerOutputStats => DmSchedulerOutputStats |s| {
        video_frames_enqueued,
        video_frames_submitted,
        video_frames_completed,
        video_frames_failed,
        video_frames_dropped,
        video_bytes_enqueued,
        video_bytes_submitted,
        video_bytes_completed,
        video_bytes_partial,
    },
    DmSessionLimits => SessionLimits |l| {
        stage_timeout_ns,
        initial_idr_timeout_ns,
        pause_grace_timeout_ns,
        video_fragment_payload,
    },
    DmSendSchedulerConfig => SendSchedulerConfig |c| {
        max_video_urbs,
        max_pending_video_bytes,
        max_pending_audio_packets,
        max_oldest_unsent_frame_age_ns,
        recovery_retry_ns,
        max_pending_low_priority_packets,
    },
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmReconfigurationStatus {
    pub config_id: u32,
    pub phase: u8,
    pub has_failure: bool,
    pub failure: u8,
    pub resuming: bool,
}

impl From<&ReconfigurationStatus> for DmReconfigurationStatus {
    fn from(r: &ReconfigurationStatus) -> Self {
        let phase = match r.phase {
            ReconfigurationPhase::Preparing => 0,
            ReconfigurationPhase::AwaitingReady => 1,
            ReconfigurationPhase::AwaitingCommitted => 2,
            ReconfigurationPhase::AwaitingFirstIdr => 3,
            ReconfigurationPhase::Completed => 4,
            ReconfigurationPhase::Failed => 5,
        };
        Self {
            config_id: r.config_id,
            phase,
            has_failure: r.failure.is_some(),
            failure: r.failure.map_or(0, |f| f as u8),
            resuming: r.resuming,
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmSessionLimits {
    pub stage_timeout_ns: u64,
    pub initial_idr_timeout_ns: u64,
    pub pause_grace_timeout_ns: u64,
    pub video_fragment_payload: usize,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmSendSchedulerConfig {
    pub max_video_urbs: usize,
    pub max_pending_video_bytes: usize,
    pub max_pending_audio_packets: usize,
    pub max_oldest_unsent_frame_age_ns: u64,
    pub recovery_retry_ns: u64,
    pub max_pending_low_priority_packets: usize,
}

pub struct DmHostSendScheduler {
    scheduler: HostSendScheduler<CallbackClock>,
    io: CallbackByteIo,
}

#[no_mangle]
pub extern "C" fn dm_host_send_scheduler_new(
    io: DmByteIoVTable,
    clock: DmClockVTable,
    config: DmSendSchedulerConfig,
) -> *mut DmHostSendScheduler {
    Box::into_raw(Box::new(DmHostSendScheduler {
        scheduler: HostSendScheduler::new(CallbackClock { vtable: clock }, config.into()),
        io: CallbackByteIo { vtable: io },
    }))
}

dm_free_fn! {
    dm_host_send_scheduler_free(DmHostSendScheduler),
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_send_scheduler_enqueue_video(
    scheduler: *mut DmHostSendScheduler,
    session_nonce: u32,
    video_stream_id: u32,
    seq: u32,
    timestamp_us: u64,
    flags: u16,
    has_recovery_id: bool,
    recovery_id: u32,
    payload: DmSlice,
    max_fragment_payload: usize,
) -> u8 {
    let (Some(s), Ok(payload)) = (unsafe { scheduler.as_mut() }, unsafe { payload.as_bytes() })
    else {
        return SchedulerQueueStatus::InvalidArgument as u8;
    };
    let frame = VideoFrameToSend {
        session_nonce,
        video_stream_id,
        seq,
        timestamp_us,
        flags,
        recovery_id: has_recovery_id.then_some(recovery_id),
        payload: payload.to_vec(),
    };
    let Ok(fragments) = encode_video_fragments(&frame, max_fragment_payload) else {
        return SchedulerQueueStatus::InvalidArgument as u8;
    };
    s.scheduler.enqueue_video_frame(ScheduledVideoFrame {
        fragments,
        keyframe: (flags & K_FLAG_KEY_FRAME) != 0,
        recovery_id: frame.recovery_id,
        video_stream_id,
    }) as u8
}

dm_handle_mut! {
    dm_host_send_scheduler_pump(scheduler: DmHostSendScheduler) -> () = () => |s| {
        s.scheduler.pump(&mut s.io);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_send_scheduler_idle(
    scheduler: *const DmHostSendScheduler,
) -> bool {
    unsafe { scheduler.as_ref() }.is_none_or(|s| s.scheduler.idle())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_send_scheduler_idr_request(
    scheduler: *const DmHostSendScheduler,
    out: *mut DmSchedulerIdrRequest,
) -> bool {
    let (Some(request), Some(out)) = (
        unsafe { scheduler.as_ref() }.and_then(|s| s.scheduler.idr_request()),
        unsafe { out.as_mut() },
    ) else {
        return false;
    };
    *out = request.into();
    true
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmHostSessionConfig {
    pub capabilities: DmCapabilitySetView,
    pub video_stream_id: u32,
    pub initial_config_id: u32,
    pub protocol_revision: u32,
    pub limits: DmSessionLimits,
    pub scheduler: DmSendSchedulerConfig,
    pub accept_device_resolution: bool,
    pub host_capabilities: DmHostCapabilities,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmDeviceSessionConfig {
    pub session_nonce: u32,
    pub capabilities: DmCapabilitySetView,
    pub protocol_revision: u32,
    pub client_platform: u8,
    pub limits: DmSessionLimits,
    pub recovery_retry_ns: u64,
    pub supports_clipboard_sync: bool,
    pub supports_readiness_feedback: bool,
    pub supports_input_share: bool,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmReceivedVideoFrame {
    pub header: Header,
    pub payload: DmSlice,
    pub surface_generation: u64,
    pub has_recovery_id: bool,
    pub recovery_id: u32,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmReceivedAudioFrame {
    pub header: Header,
    pub frame: DmAudioFrame,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmReceivedTouchBarMessage {
    pub opcode: u8,
    pub body: DmSlice,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmReceivedClipboardText {
    pub transfer_id: u32,
    pub content_hash32: u32,
    pub text: DmSlice,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmOrderedHostInputItem {
    pub seq: u64,
    pub is_text: bool,
    pub input: DmInputEvent,
    pub text: DmSlice,
}

impl From<&deskmate_protocol::session::ReceivedVideoFrame> for DmReceivedVideoFrame {
    fn from(f: &deskmate_protocol::session::ReceivedVideoFrame) -> Self {
        Self {
            header: f.header,
            payload: DmSlice::from_bytes(&f.payload),
            surface_generation: f.surface_generation,
            has_recovery_id: f.recovery_id.is_some(),
            recovery_id: f.recovery_id.unwrap_or(0),
        }
    }
}

impl From<&deskmate_protocol::session::ReceivedAudioFrame> for DmReceivedAudioFrame {
    fn from(item: &deskmate_protocol::session::ReceivedAudioFrame) -> Self {
        Self {
            header: item.header,
            frame: DmAudioFrame {
                codec: item.frame.codec as u8,
                channels: item.frame.channels,
                flags: item.frame.flags,
                sample_rate_hz: item.frame.sample_rate_hz,
                data: DmSlice::from_bytes(&item.frame.data),
            },
        }
    }
}

impl From<&deskmate_protocol::session::ReceivedTouchBarMessage> for DmReceivedTouchBarMessage {
    fn from(m: &deskmate_protocol::session::ReceivedTouchBarMessage) -> Self {
        Self {
            opcode: m.opcode as u8,
            body: DmSlice::from_bytes(&m.body),
        }
    }
}

impl From<&deskmate_protocol::session::ReceivedClipboardText> for DmReceivedClipboardText {
    fn from(t: &deskmate_protocol::session::ReceivedClipboardText) -> Self {
        Self {
            transfer_id: t.transfer_id,
            content_hash32: t.content_hash32,
            text: DmSlice::from_str(&t.text),
        }
    }
}

impl From<&deskmate_protocol::protocol::InputShareControlMessage> for DmInputShareControlMessage {
    fn from(m: &deskmate_protocol::protocol::InputShareControlMessage) -> Self {
        Self {
            version: m.version,
            action: m.action as u8,
            flags: m.flags,
            auth_generation: m.auth_generation,
            lease_ttl_ms: m.lease_ttl_ms,
            reason_code: m.reason_code,
            host_identity_hash: DmSlice::from_str(&m.host_identity_hash),
        }
    }
}

pub(crate) fn client_platform_from_u8(v: u8) -> ClientPlatform {
    match v {
        1 => ClientPlatform::HarmonyOS,
        2 => ClientPlatform::Android,
        3 => ClientPlatform::MacOS,
        4 => ClientPlatform::Windows,
        _ => ClientPlatform::Unknown,
    }
}

fn host_event_from_u8(v: u8) -> Option<HostEvent> {
    match v {
        0 => Some(HostEvent::ScreenLocked),
        1 => Some(HostEvent::ScreenUnlocked),
        2 => Some(HostEvent::WillSleep),
        3 => Some(HostEvent::ScreenRecordingPermissionRevoked),
        4 => Some(HostEvent::AccessibilityPermissionRevoked),
        5 => Some(HostEvent::DisplayError),
        _ => None,
    }
}

fn host_video_state_to_u8(s: HostVideoState) -> u8 {
    match s {
        HostVideoState::Inactive => 0,
        HostVideoState::Active => 1,
        HostVideoState::Paused => 2,
        HostVideoState::ScreenLocked => 3,
        HostVideoState::RecordingPermissionRevoked => 4,
        HostVideoState::DisplayError => 5,
        HostVideoState::AwaitingResume => 6,
        HostVideoState::Sleeping => 7,
        HostVideoState::Stopping => 8,
        HostVideoState::Stopped => 9,
    }
}

fn host_input_state_to_u8(s: HostInputState) -> u8 {
    match s {
        HostInputState::Inactive => 0,
        HostInputState::Active => 1,
        HostInputState::Paused => 2,
        HostInputState::ScreenLocked => 3,
        HostInputState::AccessibilityPermissionRevoked => 4,
        HostInputState::DisplayError => 5,
        HostInputState::AwaitingResume => 6,
        HostInputState::Sleeping => 7,
        HostInputState::Stopping => 8,
        HostInputState::Stopped => 9,
    }
}

fn cmd_status_to_u8(s: SessionCommandStatus) -> u8 {
    match s {
        SessionCommandStatus::Ok => 0,
        SessionCommandStatus::InvalidState => 1,
        SessionCommandStatus::InvalidArgument => 2,
        SessionCommandStatus::Duplicate => 3,
        SessionCommandStatus::DisplayUnavailable => 4,
    }
}

fn video_send_status_to_u8(s: deskmate_protocol::session::VideoSendStatus) -> u8 {
    use deskmate_protocol::session::VideoSendStatus as V;
    match s {
        V::Sent => 0,
        V::NotStreaming => 1,
        V::Paused => 2,
        V::Stopping => 3,
        V::VideoUnavailable => 4,
        V::IdrRequired => 5,
        V::EmptyPayload => 6,
        V::InvalidArgument => 7,
        V::SessionFailed => 8,
    }
}

fn audio_send_status_to_u8(s: deskmate_protocol::session::AudioSendStatus) -> u8 {
    use deskmate_protocol::session::AudioSendStatus as A;
    match s {
        A::Sent => 0,
        A::NotStreaming => 1,
        A::Paused => 2,
        A::Stopping => 3,
        A::EmptyPayload => 4,
        A::InvalidArgument => 5,
        A::SessionFailed => 6,
    }
}

fn clipboard_send_status_to_u8(s: deskmate_protocol::session::ClipboardSendStatus) -> u8 {
    use deskmate_protocol::session::ClipboardSendStatus as C;
    match s {
        C::Sent => 0,
        C::NotNegotiated => 1,
        C::NotStreaming => 2,
        C::EmptyPayload => 3,
        C::TooLarge => 4,
        C::InvalidUtf8 => 5,
        C::SessionFailed => 6,
    }
}

macro_rules! dm_session_take {
    ($($name:ident($s:ident: $hp:ty, $pm:ident, $item:ident) -> $view_ty:ty,
        $items:expr, $view:expr);+ $(;)?) => {
        $(
            #[no_mangle]
            pub unsafe extern "C" fn $name(
                ptr: $hp,
                ctx: *mut c_void,
                cb: Option<unsafe extern "C" fn(*mut c_void, *const $view_ty)>,
            ) {
                let (Some($s), Some(cb)) = (unsafe { ptr.$pm() }, cb) else {
                    return;
                };
                for $item in $items {
                    let view: $view_ty = $view;
                    unsafe { cb(ctx, &view) };
                }
            }
        )+
    };
}

macro_rules! dm_session_send_cmd {
    ($($name:ident($s:ident: $hty:ty, $m:ident: $cty:ty, $p:ident) $conv:expr, $call:expr);+ $(;)?) => {
        $(
            #[no_mangle]
            pub unsafe extern "C" fn $name(ptr: *mut $hty, msg: *const $cty) -> u8 {
                let (Some($s), Some($m)) =
                    (unsafe { ptr.as_mut() }, unsafe { msg.as_ref() }) else
                {
                    return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
                };
                let Some($p) = ($conv) else {
                    return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
                };
                cmd_status_to_u8($call)
            }
        )+
    };
}

dm_session_send_cmd! {
    dm_host_session_send_tablet_target_info(s: DmHostSession, m: DmTabletTargetInfoMessage, proto)
        Some(Into::into(*m)), s.inner.send_tablet_target_info(&proto);
    dm_host_session_send_color_profile(s: DmHostSession, m: DmColorProfileMessage, proto)
        m.to_proto().ok(), s.inner.send_color_profile(&proto);
    dm_host_session_send_mic_control(s: DmHostSession, m: DmMicControlMessage, proto)
        m.to_proto().ok(), s.inner.send_mic_control(&proto);
    dm_host_session_send_lan_video_config(s: DmHostSession, m: DmLanVideoConfigMessage, proto)
        m.to_proto().ok(), s.inner.send_lan_video_config(&proto);
    dm_host_session_send_lan_transport_feedback(s: DmHostSession, m: DmLanTransportFeedbackMessage, proto)
        Some(Into::into(*m)), s.inner.send_lan_transport_feedback(&proto);
    dm_host_session_send_session_readiness(s: DmHostSession, m: DmSessionReadinessMessage, proto)
        m.to_proto().ok(), s.inner.send_session_readiness(&proto);
    dm_host_session_send_input_share_control(s: DmHostSession, m: DmInputShareControlMessage, proto)
        (unsafe { m.to_proto() }).ok(), s.inner.send_input_share_control(&proto);
    dm_device_session_send_input(s: DmDeviceSession, m: DmInputEvent, proto)
        m.to_proto().ok(), s.inner.send_input(&proto);
    dm_device_session_send_pen_input(s: DmDeviceSession, m: DmPenInputEvent, proto)
        m.to_proto().ok(), s.inner.send_pen_input(&proto);
    dm_device_session_request_stream_quality(s: DmDeviceSession, m: DmStreamQualityMessage, proto)
        m.to_proto().ok(), s.inner.request_stream_quality(&proto);
    dm_device_session_send_color_profile(s: DmDeviceSession, m: DmColorProfileMessage, proto)
        m.to_proto().ok(), s.inner.send_color_profile(&proto);
    dm_device_session_send_mic_control(s: DmDeviceSession, m: DmMicControlMessage, proto)
        m.to_proto().ok(), s.inner.send_mic_control(&proto);
    dm_device_session_send_lan_video_config(s: DmDeviceSession, m: DmLanVideoConfigMessage, proto)
        m.to_proto().ok(), s.inner.send_lan_video_config(&proto);
    dm_device_session_send_lan_transport_feedback(s: DmDeviceSession, m: DmLanTransportFeedbackMessage, proto)
        Some(Into::into(*m)), s.inner.send_lan_transport_feedback(&proto);
    dm_device_session_send_session_readiness(s: DmDeviceSession, m: DmSessionReadinessMessage, proto)
        m.to_proto().ok(), s.inner.send_session_readiness(&proto);
    dm_device_session_send_input_share_control(s: DmDeviceSession, m: DmInputShareControlMessage, proto)
        (unsafe { m.to_proto() }).ok(), s.inner.send_input_share_control(&proto);
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_resume(
    ptr: *mut DmHostSession,
    profile: *const DmStreamProfile,
    config_id: u32,
    video_stream_id: u32,
) -> u8 {
    let (Some(s), Some(p)) = (unsafe { ptr.as_mut() }, unsafe { profile.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(proto) = p.to_proto() else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.resume(proto, config_id, video_stream_id))
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_reconfigure(
    ptr: *mut DmHostSession,
    profile: *const DmStreamProfile,
    config_id: u32,
    video_stream_id: u32,
) -> u8 {
    let (Some(s), Some(p)) = (unsafe { ptr.as_mut() }, unsafe { profile.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(proto) = p.to_proto() else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.reconfigure(proto, config_id, video_stream_id))
}

dm_session_take! {
    dm_host_session_recovery_records(s: *const DmHostSession, as_ref, rec) -> DmSchedulerRecoveryRecord,
        s.inner.recovery_records(), DmSchedulerRecoveryRecord::from(rec);
    dm_host_session_take_uplink_audio_frames(s: *mut DmHostSession, as_mut, item) -> DmReceivedAudioFrame,
        s.inner.take_uplink_audio_frames(), DmReceivedAudioFrame::from(&item);
    dm_host_session_take_input_events(s: *mut DmHostSession, as_mut, ev) -> DmInputEvent,
        s.inner.take_input_events(), DmInputEvent::from(ev);
    dm_host_session_take_pen_input_events(s: *mut DmHostSession, as_mut, ev) -> DmPenInputEvent,
        s.inner.take_pen_input_events(), DmPenInputEvent::from(ev);
    dm_host_session_take_ordered_input_and_text(s: *mut DmHostSession, as_mut, item)
        -> DmOrderedHostInputItem,
        s.inner.take_ordered_input_and_text(), DmOrderedHostInputItem {
            seq: item.seq,
            is_text: item.is_text,
            input: DmInputEvent::from(item.input),
            text: DmSlice::from_str(&item.text.text),
        };
    dm_host_session_take_touch_bar_messages(s: *mut DmHostSession, as_mut, m) -> DmReceivedTouchBarMessage,
        s.inner.take_touch_bar_messages(), DmReceivedTouchBarMessage::from(&m);
    dm_host_session_take_clipboard_texts(s: *mut DmHostSession, as_mut, t) -> DmReceivedClipboardText,
        s.inner.take_clipboard_texts(), DmReceivedClipboardText::from(&t);
    dm_host_session_take_color_profile_messages(s: *mut DmHostSession, as_mut, m) -> DmColorProfileMessage,
        s.inner.take_color_profile_messages(), DmColorProfileMessage::from(m);
    dm_host_session_take_mic_control_messages(s: *mut DmHostSession, as_mut, m) -> DmMicControlMessage,
        s.inner.take_mic_control_messages(), DmMicControlMessage::from(m);
    dm_host_session_take_lan_video_config_messages(s: *mut DmHostSession, as_mut, m)
        -> DmLanVideoConfigMessage,
        s.inner.take_lan_video_config_messages(), DmLanVideoConfigMessage::from(m);
    dm_host_session_take_lan_transport_feedback_messages(s: *mut DmHostSession, as_mut, m)
        -> DmLanTransportFeedbackMessage,
        s.inner.take_lan_transport_feedback_messages(), DmLanTransportFeedbackMessage::from(m);
    dm_host_session_take_session_readiness_messages(s: *mut DmHostSession, as_mut, m)
        -> DmSessionReadinessMessage,
        s.inner.take_session_readiness_messages(), DmSessionReadinessMessage::from(m);
    dm_host_session_take_input_share_control_messages(s: *mut DmHostSession, as_mut, m)
        -> DmInputShareControlMessage,
        s.inner.take_input_share_control_messages(), DmInputShareControlMessage::from(&m);
    dm_device_session_take_video_frames(s: *mut DmDeviceSession, as_mut, f) -> DmReceivedVideoFrame,
        s.inner.take_video_frames(), DmReceivedVideoFrame::from(&f);
    dm_device_session_take_audio_frames(s: *mut DmDeviceSession, as_mut, item) -> DmReceivedAudioFrame,
        s.inner.take_audio_frames(), DmReceivedAudioFrame::from(&item);
    dm_device_session_take_touch_bar_messages(s: *mut DmDeviceSession, as_mut, m)
        -> DmReceivedTouchBarMessage,
        s.inner.take_touch_bar_messages(), DmReceivedTouchBarMessage::from(&m);
    dm_device_session_take_clipboard_texts(s: *mut DmDeviceSession, as_mut, t) -> DmReceivedClipboardText,
        s.inner.take_clipboard_texts(), DmReceivedClipboardText::from(&t);
    dm_device_session_take_color_profile_messages(s: *mut DmDeviceSession, as_mut, m)
        -> DmColorProfileMessage,
        s.inner.take_color_profile_messages(), DmColorProfileMessage::from(m);
    dm_device_session_take_mic_control_messages(s: *mut DmDeviceSession, as_mut, m) -> DmMicControlMessage,
        s.inner.take_mic_control_messages(), DmMicControlMessage::from(m);
    dm_device_session_take_lan_video_config_messages(s: *mut DmDeviceSession, as_mut, m)
        -> DmLanVideoConfigMessage,
        s.inner.take_lan_video_config_messages(), DmLanVideoConfigMessage::from(m);
    dm_device_session_take_lan_transport_feedback_messages(s: *mut DmDeviceSession, as_mut, m)
        -> DmLanTransportFeedbackMessage,
        s.inner.take_lan_transport_feedback_messages(), DmLanTransportFeedbackMessage::from(m);
    dm_device_session_take_session_readiness_messages(s: *mut DmDeviceSession, as_mut, m)
        -> DmSessionReadinessMessage,
        s.inner.take_session_readiness_messages(), DmSessionReadinessMessage::from(m);
    dm_device_session_take_input_share_control_messages(s: *mut DmDeviceSession, as_mut, m)
        -> DmInputShareControlMessage,
        s.inner.take_input_share_control_messages(), DmInputShareControlMessage::from(&m);
}

dm_handle_const! {
    dm_host_session_recovery_stats(ptr: DmHostSession) -> DmSchedulerRecoveryStats =
        DmSchedulerRecoveryStats::default() => |s| {
            s.inner.recovery_stats().into()
        }
    dm_host_session_output_stats(ptr: DmHostSession) -> DmSchedulerOutputStats =
        DmSchedulerOutputStats::default() => |s| {
            s.inner.output_stats().into()
        }
    dm_host_session_stream_quality(ptr: DmHostSession) -> DmStreamQualityMessage =
        DmStreamQualityMessage::default() => |s| {
            s.inner.stream_quality().into()
        }
    dm_host_session_color_profile(ptr: DmHostSession) -> DmColorProfileMessage =
        DmColorProfileMessage::default() => |s| {
            s.inner.color_profile().into()
        }
    dm_device_session_stream_quality(ptr: DmDeviceSession) -> DmStreamQualityMessage =
        DmStreamQualityMessage::default() => |s| {
            s.inner.stream_quality().into()
        }
    dm_device_session_color_profile(ptr: DmDeviceSession) -> DmColorProfileMessage =
        DmColorProfileMessage::default() => |s| {
            s.inner.color_profile().into()
        }
    dm_device_session_host_capabilities(ptr: DmDeviceSession) -> DmHostCapabilities =
        DmHostCapabilities::default() => |s| {
            s.inner.host_capabilities().into()
        }
}

dm_handle_mut! {
    dm_host_session_pause(ptr: DmHostSession) -> u8 =
        cmd_status_to_u8(SessionCommandStatus::InvalidState) => |s| {
            cmd_status_to_u8(s.inner.pause())
        }

    dm_host_session_request_clock_sync(ptr: DmHostSession) -> u8 =
        cmd_status_to_u8(SessionCommandStatus::InvalidState) => |s| {
            cmd_status_to_u8(s.inner.request_clock_sync())
        }

    dm_device_session_request_idr(ptr: DmDeviceSession) -> u8 =
        cmd_status_to_u8(SessionCommandStatus::InvalidState) => |s| {
            cmd_status_to_u8(s.inner.request_idr())
        }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_request_clock_sync(ptr: *mut DmDeviceSession) -> u8 {
    let Some(s) = (unsafe { ptr.as_mut() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidState);
    };
    cmd_status_to_u8(s.inner.request_clock_sync())
}

const _: unsafe extern "C" fn(*mut DmHostSession) -> u8 = dm_host_session_request_clock_sync;
const _: unsafe extern "C" fn(*mut DmDeviceSession) -> u8 = dm_device_session_request_clock_sync;

// ---------------------------------------------------------------------------
// HostSession handle & methods
// ---------------------------------------------------------------------------

pub struct DmHostSession {
    inner: HostSession<CallbackByteIo, CallbackClock, CallbackHostBoundary>,
}

impl DmHostSession {
    pub(crate) fn inner(
        &self,
    ) -> &HostSession<CallbackByteIo, CallbackClock, CallbackHostBoundary> {
        &self.inner
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_new(
    io: DmByteIoVTable,
    clock: DmClockVTable,
    config: *const DmHostSessionConfig,
    boundary: DmHostBoundaryVTable,
) -> *mut DmHostSession {
    let Some(cfg) = (unsafe { config.as_ref() }) else {
        return ptr::null_mut();
    };
    let Ok(caps) = (unsafe { cfg.capabilities.to_proto() }) else {
        return ptr::null_mut();
    };
    let rust_cfg = HostSessionConfig {
        capabilities: caps,
        video_stream_id: cfg.video_stream_id,
        initial_config_id: cfg.initial_config_id,
        protocol_revision: cfg.protocol_revision,
        limits: cfg.limits.into(),
        scheduler: cfg.scheduler.into(),
        accept_device_resolution: cfg.accept_device_resolution,
        host_capabilities: HostCapabilities::from(cfg.host_capabilities),
    };
    Box::into_raw(Box::new(DmHostSession {
        inner: HostSession::new(
            CallbackByteIo { vtable: io },
            CallbackClock { vtable: clock },
            rust_cfg,
            CallbackHostBoundary { vtable: boundary },
        ),
    }))
}

dm_free_fn! {
    dm_host_session_free(DmHostSession),
}

dm_handle_mut! {
    dm_host_session_start(ptr: DmHostSession) -> () = () => |s| { s.inner.start(); }

    dm_host_session_pump(ptr: DmHostSession) -> () = () => |s| { s.inner.pump(); }
}

dm_handle_const! {
    dm_host_session_state(ptr: DmHostSession) -> u8 = 0 => |s| { session_state_to_u8(s.inner.state()) }

    dm_host_session_is_terminal(ptr: DmHostSession) -> bool = false => |s| { s.inner.is_terminal() }
}

dm_opt_out_fn! {
    dm_host_session_failure(
        ptr: *const DmHostSession,
        out_failure: *mut u8,
    ) [as_ref] => |s| s.inner.failure(), |f| f as u8;
}

dm_handle_const! {
    dm_host_session_failure_detail(ptr: DmHostSession) -> DmSlice = DmSlice::EMPTY => |s| {
        DmSlice::from_str(s.inner.failure_detail())
    }

    dm_host_session_session_nonce(ptr: DmHostSession) -> u32 = 0 => |s| { s.inner.session_nonce() }
}

dm_opt_out_fn! {
    dm_host_session_negotiated_stream(
        ptr: *const DmHostSession,
        out: *mut DmNegotiatedStream,
    ) [as_ref] => |s| s.inner.negotiated_stream(), |n| n.into();
    dm_host_session_active_video_stream(
        ptr: *const DmHostSession,
        out: *mut DmNegotiatedStream,
    ) [as_ref] => |s| s.inner.active_video_stream(), |n| n.into();
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_peer_capabilities(
    ptr: *const DmHostSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, DmCapabilitySetView)>,
) -> bool {
    let Some(s) = (unsafe { ptr.as_ref() }) else {
        return false;
    };
    match s.inner.peer_capabilities() {
        Some(caps) => {
            unsafe { emit_capability_set(caps, ctx, cb) };
            true
        }
        None => false,
    }
}

dm_handle_const! {
    dm_host_session_peer_platform(ptr: DmHostSession) -> u8 = 0 => |s| { s.inner.peer_platform() as u8 }
}

dm_opt_out_fn! {
    dm_host_session_pending_idr_request(
        ptr: *const DmHostSession,
        out: *mut DmSchedulerIdrRequest,
    ) [as_ref] => |s| s.inner.pending_idr_request(), |r| r.into();
}

dm_handle_mut! {
    dm_host_session_acknowledge_external_recovery_idr(
        ptr: DmHostSession,
        recovery_id: u32,
    ) -> bool = false => |s| { s.inner.acknowledge_external_recovery_idr(recovery_id) }
}

dm_opt_out_fn! {
    dm_host_session_last_recovery_completion(
        ptr: *const DmHostSession,
        out: *mut DmSchedulerRecoveryCompletion,
    ) [as_ref] => |s| s.inner.last_recovery_completion(), |c| c.into();
}

dm_handle_const! {
    dm_host_session_pending_recovery_count(ptr: DmHostSession) -> usize = 0 => |s| {
        s.inner.pending_recovery_count()
    }
}

dm_handle_const! {
    dm_host_session_has_pending_output(ptr: DmHostSession) -> bool = false => |s| {
        s.inner.has_pending_output()
    }

    dm_host_session_pending_video_bytes(ptr: DmHostSession) -> usize = 0 => |s| {
        s.inner.pending_video_bytes()
    }

    dm_host_session_capture_encoding_intent(ptr: DmHostSession) -> bool = false => |s| {
        s.inner.capture_encoding_intent()
    }

    dm_host_session_input_injection_intent(ptr: DmHostSession) -> bool = false => |s| {
        s.inner.input_injection_intent()
    }

    dm_host_session_pause_acknowledged(ptr: DmHostSession) -> bool = false => |s| {
        s.inner.pause_acknowledged()
    }

    dm_host_session_extended_display_present(ptr: DmHostSession) -> bool = false => |s| {
        s.inner.extended_display_present()
    }

    dm_host_session_work_mode(ptr: DmHostSession) -> u8 = WorkMode::ExtendedDisplay as u8 => |s| {
        s.inner.work_mode() as u8
    }
}

dm_handle_mut! {
    dm_host_session_set_mirror_available(ptr: DmHostSession, available: bool) -> () = () => |s| {
        s.inner.set_mirror_available(available);
    }
}

dm_handle_const! {
    dm_host_session_mirror_available(ptr: DmHostSession) -> bool = false => |s| { s.inner.mirror_available() }
}

dm_handle_mut! {
    dm_host_session_set_input_share_available(
        ptr: DmHostSession,
        available: bool,
    ) -> () = () => |s| { s.inner.set_input_share_available(available); }
}

dm_handle_const! {
    dm_host_session_input_share_available(ptr: DmHostSession) -> bool = false => |s| {
        s.inner.input_share_available()
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_set_work_mode(ptr: *mut DmHostSession, mode: u8) -> u8 {
    let (Some(s), Some(m)) = (unsafe { ptr.as_mut() }, work_mode_from_u8(mode)) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.set_work_mode(m))
}

dm_handle_const! {
    dm_host_session_stream_quality_revision(ptr: DmHostSession) -> u64 = 0 => |s| {
        s.inner.stream_quality_revision()
    }
}

dm_handle_mut! {
    dm_host_session_set_host_capabilities(
        ptr: DmHostSession,
        caps: DmHostCapabilities,
    ) -> () = () => |s| { s.inner.set_host_capabilities(HostCapabilities::from(caps)); }
}

dm_handle_const! {
    dm_host_session_video_state(ptr: DmHostSession) -> u8 = 0 => |s| {
        host_video_state_to_u8(s.inner.video_state())
    }

    dm_host_session_input_state(ptr: DmHostSession) -> u8 = 0 => |s| {
        host_input_state_to_u8(s.inner.input_state())
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_handle_host_event(
    ptr: *mut DmHostSession,
    event: u8,
) -> u8 {
    let (Some(s), Some(e)) = (unsafe { ptr.as_mut() }, host_event_from_u8(event)) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.handle_host_event(e))
}

dm_handle_mut! {
    dm_host_session_request_disconnect(ptr: DmHostSession) -> () = () => |s| { s.inner.request_disconnect(); }

    dm_host_session_request_stop(ptr: DmHostSession) -> () = () => |s| { s.inner.request_stop(); }

    dm_host_session_complete_stop(ptr: DmHostSession) -> () = () => |s| { s.inner.complete_stop(); }

    dm_host_session_stop(ptr: DmHostSession) -> () = () => |s| { s.inner.stop(); }
}

dm_handle_mut! {
    dm_host_session_cancel_pending_reconfiguration(ptr: DmHostSession) -> bool = false => |s| {
        s.inner.cancel_pending_reconfiguration()
    }
}

dm_opt_out_fn! {
    dm_host_session_reconfiguration(
        ptr: *const DmHostSession,
        out: *mut DmReconfigurationStatus,
    ) [as_ref] => |s| s.inner.reconfiguration(), |r| r.into();
    dm_host_session_clock_estimate(
        ptr: *const DmHostSession,
        out: *mut DmClockEstimate,
    ) [as_ref] => |s| s.inner.clock_estimate(), |c| (*c).into();
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_send_video_frame(
    ptr: *mut DmHostSession,
    payload: DmSlice,
    timestamp_us: u64,
    keyframe: bool,
) -> u8 {
    let Some(s) = (unsafe { ptr.as_mut() }) else {
        return video_send_status_to_u8(deskmate_protocol::session::VideoSendStatus::SessionFailed);
    };
    let Ok(bytes) = (unsafe { payload.as_bytes() }) else {
        return video_send_status_to_u8(
            deskmate_protocol::session::VideoSendStatus::InvalidArgument,
        );
    };
    video_send_status_to_u8(s.inner.send_video_frame(bytes, timestamp_us, keyframe))
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_send_audio_frame(
    ptr: *mut DmHostSession,
    frame: *const DmAudioFrame,
    timestamp_us: u64,
) -> u8 {
    let (Some(s), Some(f)) = (unsafe { ptr.as_mut() }, unsafe { frame.as_ref() }) else {
        return audio_send_status_to_u8(
            deskmate_protocol::session::AudioSendStatus::InvalidArgument,
        );
    };
    let Ok(proto) = (unsafe { f.to_proto() }) else {
        return audio_send_status_to_u8(
            deskmate_protocol::session::AudioSendStatus::InvalidArgument,
        );
    };
    audio_send_status_to_u8(s.inner.send_audio_frame(&proto, timestamp_us))
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_take_text_input_messages(
    ptr: *mut DmHostSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, DmSlice)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for msg in s.inner.take_text_input_messages() {
        unsafe { cb(ctx, DmSlice::from_str(&msg.text)) };
    }
}

dm_handle_const! {
    dm_host_session_text_input_messages_dropped(ptr: DmHostSession) -> u64 = 0 => |s| {
        s.inner.text_input_messages_dropped()
    }
}

dm_opt_out_fn! {
    dm_host_session_tablet_target_info(
        ptr: *const DmHostSession,
        out: *mut DmTabletTargetInfoMessage,
    ) [as_ref] => |s| s.inner.tablet_target_info(), |i| (*i).into();
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_send_touch_bar_message(
    ptr: *mut DmHostSession,
    opcode: u8,
    body: DmSlice,
) -> u8 {
    let (Some(s), Some(op)) = (unsafe { ptr.as_mut() }, control_opcode_from_u8(opcode)) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(bytes) = (unsafe { body.as_bytes() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_touch_bar_message(op, bytes))
}

dm_handle_const! {
    dm_host_session_peer_supports_clipboard_sync(ptr: DmHostSession) -> bool = false => |s| {
        s.inner.peer_supports_clipboard_sync()
    }

    dm_host_session_clipboard_sync_negotiated(ptr: DmHostSession) -> bool = false => |s| {
        s.inner.clipboard_sync_negotiated()
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_send_clipboard_text(
    ptr: *mut DmHostSession,
    utf8: DmSlice,
) -> u8 {
    let Some(s) = (unsafe { ptr.as_mut() }) else {
        return clipboard_send_status_to_u8(
            deskmate_protocol::session::ClipboardSendStatus::SessionFailed,
        );
    };
    let Ok(text) = (unsafe { utf8.as_str() }) else {
        return clipboard_send_status_to_u8(
            deskmate_protocol::session::ClipboardSendStatus::InvalidUtf8,
        );
    };
    clipboard_send_status_to_u8(s.inner.send_clipboard_text(text))
}

dm_handle_const! {
    dm_host_session_color_profile_revision(ptr: DmHostSession) -> u64 = 0 => |s| {
        s.inner.color_profile_revision()
    }
}

dm_opt_out_fn! {
    dm_host_session_lan_video_config(
        ptr: *const DmHostSession,
        out: *mut DmLanVideoConfigMessage,
    ) [as_ref] => |s| s.inner.lan_video_config(), |c| (*c).into();
}

dm_handle_const! {
    dm_host_session_lan_video_config_revision(ptr: DmHostSession) -> u64 = 0 => |s| {
        s.inner.lan_video_config_revision()
    }
}

dm_opt_out_fn! {
    dm_host_session_last_lan_transport_feedback(
        ptr: *const DmHostSession,
        out: *mut DmLanTransportFeedbackMessage,
    ) [as_ref] => |s| s.inner.last_lan_transport_feedback(), |f| (*f).into();
}

dm_handle_const! {
    dm_host_session_peer_supports_readiness_feedback(ptr: DmHostSession) -> bool = false => |s| {
        s.inner.peer_supports_readiness_feedback()
    }

    dm_host_session_readiness_feedback_negotiated(ptr: DmHostSession) -> bool = false => |s| {
        s.inner.readiness_feedback_negotiated()
    }

    dm_host_session_peer_supports_input_share(ptr: DmHostSession) -> bool = false => |s| {
        s.inner.peer_supports_input_share()
    }

    dm_host_session_input_share_negotiated(ptr: DmHostSession) -> bool = false => |s| {
        s.inner.input_share_negotiated()
    }
}

// ---------------------------------------------------------------------------
// DeviceSession handle & methods
// ---------------------------------------------------------------------------

pub struct DmDeviceSession {
    inner: DeviceSession<CallbackByteIo, CallbackClock, CallbackDeviceBoundary>,
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_new(
    io: DmByteIoVTable,
    clock: DmClockVTable,
    config: *const DmDeviceSessionConfig,
    boundary: DmDeviceBoundaryVTable,
    surface: *const DmSurfaceOwner,
) -> *mut DmDeviceSession {
    let Some(cfg) = (unsafe { config.as_ref() }) else {
        return ptr::null_mut();
    };
    let Ok(caps) = (unsafe { cfg.capabilities.to_proto() }) else {
        return ptr::null_mut();
    };
    let surface_arc = unsafe { surface.as_ref() }.map(|s| Arc::clone(&s.inner));
    let rust_cfg = DeviceSessionConfig {
        session_nonce: cfg.session_nonce,
        capabilities: caps,
        protocol_revision: cfg.protocol_revision,
        client_platform: client_platform_from_u8(cfg.client_platform),
        limits: cfg.limits.into(),
        recovery: DeviceRecoveryConfig {
            retry_ns: cfg.recovery_retry_ns,
        },
        supports_clipboard_sync: cfg.supports_clipboard_sync,
        supports_readiness_feedback: cfg.supports_readiness_feedback,
        supports_input_share: cfg.supports_input_share,
    };
    Box::into_raw(Box::new(DmDeviceSession {
        inner: DeviceSession::new(
            CallbackByteIo { vtable: io },
            CallbackClock { vtable: clock },
            rust_cfg,
            CallbackDeviceBoundary { vtable: boundary },
            surface_arc,
        ),
    }))
}

dm_free_fn! {
    dm_device_session_free(DmDeviceSession),
}

dm_handle_mut! {
    dm_device_session_start(ptr: DmDeviceSession) -> () = () => |s| { s.inner.start(); }

    dm_device_session_pump(ptr: DmDeviceSession) -> () = () => |s| { s.inner.pump(); }
}

dm_handle_const! {
    dm_device_session_state(ptr: DmDeviceSession) -> u8 = 0 => |s| { session_state_to_u8(s.inner.state()) }

    dm_device_session_is_terminal(ptr: DmDeviceSession) -> bool = false => |s| { s.inner.is_terminal() }
}

dm_opt_out_fn! {
    dm_device_session_failure(
        ptr: *const DmDeviceSession,
        out_failure: *mut u8,
    ) [as_ref] => |s| s.inner.failure(), |f| f as u8;
}

dm_handle_const! {
    dm_device_session_failure_detail(ptr: DmDeviceSession) -> DmSlice = DmSlice::EMPTY => |s| {
        DmSlice::from_str(s.inner.failure_detail())
    }

    dm_device_session_session_nonce(ptr: DmDeviceSession) -> u32 = 0 => |s| { s.inner.session_nonce() }

    dm_device_session_video_stream_id(ptr: DmDeviceSession) -> u32 = 0 => |s| { s.inner.video_stream_id() }
}

dm_opt_out_fn! {
    dm_device_session_negotiated_stream(
        ptr: *const DmDeviceSession,
        out: *mut DmNegotiatedStream,
    ) [as_ref] => |s| s.inner.negotiated_stream(), |n| n.into();
    dm_device_session_reconfiguration(
        ptr: *const DmDeviceSession,
        out: *mut DmReconfigurationStatus,
    ) [as_ref] => |s| s.inner.reconfiguration(), |r| r.into();
}

dm_handle_mut! {
    dm_device_session_attach_surface(ptr: DmDeviceSession) -> u64 = 0 => |s| { s.inner.attach_surface() }

    dm_device_session_invalidate_surface(ptr: DmDeviceSession) -> () = () => |s| {
        s.inner.invalidate_surface();
    }
}

dm_handle_const! {
    dm_device_session_surface_available(ptr: DmDeviceSession) -> bool = false => |s| {
        s.inner.surface_available()
    }
}

dm_handle_mut! {
    dm_device_session_request_reconnect(ptr: DmDeviceSession) -> () =
        () => |s| {
            s.inner.request_reconnect();
        }

    dm_device_session_request_stop(ptr: DmDeviceSession) -> () = () => |s| { s.inner.request_stop(); }

    dm_device_session_complete_stop(ptr: DmDeviceSession) -> () = () => |s| { s.inner.complete_stop(); }

    dm_device_session_stop(ptr: DmDeviceSession) -> () = () => |s| { s.inner.stop(); }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_send_uplink_audio_frame(
    ptr: *mut DmDeviceSession,
    frame: *const DmAudioFrame,
    timestamp_us: u64,
) -> u8 {
    let (Some(s), Some(f)) = (unsafe { ptr.as_mut() }, unsafe { frame.as_ref() }) else {
        return audio_send_status_to_u8(
            deskmate_protocol::session::AudioSendStatus::InvalidArgument,
        );
    };
    let Ok(proto) = (unsafe { f.to_proto() }) else {
        return audio_send_status_to_u8(
            deskmate_protocol::session::AudioSendStatus::InvalidArgument,
        );
    };
    audio_send_status_to_u8(s.inner.send_uplink_audio_frame(&proto, timestamp_us))
}

dm_handle_const! {
    dm_device_session_pending_uplink_audio_packets(ptr: DmDeviceSession) -> usize = 0 => |s| {
        s.inner.pending_uplink_audio_packets()
    }
}

dm_handle_const! {
    dm_device_session_peer_supports_text_input(ptr: DmDeviceSession) -> bool = false => |s| {
        s.inner.peer_supports_text_input()
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_send_text_input(
    ptr: *mut DmDeviceSession,
    utf8: DmSlice,
    out_sent: *mut bool,
) -> DmProtoError {
    let Some(s) = (unsafe { ptr.as_mut() }) else {
        return DmProtoError::invalid_local("null device session");
    };
    let Ok(text) = (unsafe { utf8.as_str() }) else {
        return DmProtoError::invalid_local("invalid utf-8");
    };
    match s.inner.send_text_input(text) {
        Ok(sent) => {
            if let Some(o) = unsafe { out_sent.as_mut() } {
                *o = sent;
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_request_work_mode(
    ptr: *mut DmDeviceSession,
    mode: u8,
) -> u8 {
    let (Some(s), Some(m)) = (unsafe { ptr.as_mut() }, work_mode_from_u8(mode)) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.request_work_mode(m))
}

dm_handle_const! {
    dm_device_session_last_work_mode_rejected(ptr: DmDeviceSession) -> bool = false => |s| {
        s.inner.last_work_mode_rejected()
    }

    dm_device_session_work_mode_rejection_count(ptr: DmDeviceSession) -> u64 = 0 => |s| {
        s.inner.work_mode_rejection_count()
    }

    dm_device_session_work_mode_ack_revision(ptr: DmDeviceSession) -> u64 = 0 => |s| {
        s.inner.work_mode_ack_revision()
    }
}

dm_opt_out_fn! {
    dm_device_session_tablet_target_info(
        ptr: *const DmDeviceSession,
        out: *mut DmTabletTargetInfoMessage,
    ) [as_ref] => |s| s.inner.tablet_target_info(), |i| (*i).into();
}

dm_handle_const! {
    dm_device_session_tablet_target_info_revision(ptr: DmDeviceSession) -> u64 = 0 => |s| {
        s.inner.tablet_target_info_revision()
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_send_touch_bar_message(
    ptr: *mut DmDeviceSession,
    opcode: u8,
    body: DmSlice,
) -> u8 {
    let (Some(s), Some(op)) = (unsafe { ptr.as_mut() }, control_opcode_from_u8(opcode)) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(bytes) = (unsafe { body.as_bytes() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_touch_bar_message(op, bytes))
}

dm_handle_const! {
    dm_device_session_peer_supports_clipboard_sync(ptr: DmDeviceSession) -> bool = false => |s| {
        s.inner.peer_supports_clipboard_sync()
    }

    dm_device_session_clipboard_sync_negotiated(ptr: DmDeviceSession) -> bool = false => |s| {
        s.inner.clipboard_sync_negotiated()
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_send_clipboard_text(
    ptr: *mut DmDeviceSession,
    utf8: DmSlice,
) -> u8 {
    let Some(s) = (unsafe { ptr.as_mut() }) else {
        return clipboard_send_status_to_u8(
            deskmate_protocol::session::ClipboardSendStatus::SessionFailed,
        );
    };
    let Ok(text) = (unsafe { utf8.as_str() }) else {
        return clipboard_send_status_to_u8(
            deskmate_protocol::session::ClipboardSendStatus::InvalidUtf8,
        );
    };
    clipboard_send_status_to_u8(s.inner.send_clipboard_text(text))
}

dm_handle_const! {
    dm_device_session_color_profile_revision(ptr: DmDeviceSession) -> u64 = 0 => |s| {
        s.inner.color_profile_revision()
    }
}

dm_opt_out_fn! {
    dm_device_session_lan_video_config(
        ptr: *const DmDeviceSession,
        out: *mut DmLanVideoConfigMessage,
    ) [as_ref] => |s| s.inner.lan_video_config(), |c| (*c).into();
}

dm_handle_const! {
    dm_device_session_lan_video_config_revision(ptr: DmDeviceSession) -> u64 = 0 => |s| {
        s.inner.lan_video_config_revision()
    }
}

dm_opt_out_fn! {
    dm_device_session_last_lan_transport_feedback(
        ptr: *const DmDeviceSession,
        out: *mut DmLanTransportFeedbackMessage,
    ) [as_ref] => |s| s.inner.last_lan_transport_feedback(), |f| (*f).into();
}

dm_handle_const! {
    dm_device_session_peer_supports_readiness_feedback(
        ptr: DmDeviceSession,
    ) -> bool = false => |s| { s.inner.peer_supports_readiness_feedback() }

    dm_device_session_readiness_feedback_negotiated(ptr: DmDeviceSession) -> bool = false => |s| {
        s.inner.readiness_feedback_negotiated()
    }

    dm_device_session_peer_supports_input_share(ptr: DmDeviceSession) -> bool = false => |s| {
        s.inner.peer_supports_input_share()
    }

    dm_device_session_input_share_negotiated(ptr: DmDeviceSession) -> bool = false => |s| {
        s.inner.input_share_negotiated()
    }
}

dm_handle_const! {
    dm_device_session_work_mode(
        ptr: DmDeviceSession,
    ) -> u8 = WorkMode::ExtendedDisplay as u8 => |s| { s.inner.work_mode() as u8 }
}

dm_handle_mut! {
    dm_device_session_acknowledge_external_recovery_idr(
        ptr: DmDeviceSession,
    ) -> bool = false => |s| { s.inner.acknowledge_external_recovery_idr() }
}

dm_opt_out_fn! {
    dm_device_session_clock_estimate(
        ptr: *const DmDeviceSession,
        out: *mut DmClockEstimate,
    ) [as_ref] => |s| s.inner.clock_estimate(), |c| (*c).into();
}

dm_handle_const! {
    dm_device_session_recovery_gated(ptr: DmDeviceSession) -> bool = false => |s| { s.inner.recovery_gated() }
}

dm_opt_out_fn! {
    dm_device_session_recovery_id(
        ptr: *const DmDeviceSession,
        out_id: *mut u32,
    ) [as_ref] => |s| s.inner.recovery_id(), |id| id;
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_last_good_frame(
    ptr: *const DmDeviceSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmReceivedVideoFrame)>,
) -> bool {
    let Some(s) = (unsafe { ptr.as_ref() }) else {
        return false;
    };
    match s.inner.last_good_frame() {
        Some(f) => {
            if let Some(cb) = cb {
                let view = DmReceivedVideoFrame::from(f);
                unsafe { cb(ctx, &view) };
            }
            true
        }
        None => false,
    }
}
