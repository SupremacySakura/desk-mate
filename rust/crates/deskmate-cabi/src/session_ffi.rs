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

#[no_mangle]
pub unsafe extern "C" fn dm_surface_owner_free(ptr: *mut DmSurfaceOwner) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_surface_owner_attach(ptr: *const DmSurfaceOwner) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.attach())
}

#[no_mangle]
pub unsafe extern "C" fn dm_surface_owner_invalidate(ptr: *const DmSurfaceOwner) {
    if let Some(s) = unsafe { ptr.as_ref() } {
        s.inner.invalidate();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_surface_owner_available(ptr: *const DmSurfaceOwner) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.available())
}

#[no_mangle]
pub unsafe extern "C" fn dm_surface_owner_generation(ptr: *const DmSurfaceOwner) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.generation())
}

#[no_mangle]
pub unsafe extern "C" fn dm_surface_owner_reference_count(ptr: *const DmSurfaceOwner) -> usize {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.reference_count())
}

#[no_mangle]
pub unsafe extern "C" fn dm_surface_owner_can_render(
    ptr: *const DmSurfaceOwner,
    generation: u64,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.can_render(generation))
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

#[no_mangle]
pub unsafe extern "C" fn dm_surface_lease_free(ptr: *mut DmSurfaceLease) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_surface_lease_release(ptr: *mut DmSurfaceLease) {
    if let Some(l) = unsafe { ptr.as_mut() } {
        l.inner.release();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_surface_lease_holds_reference(ptr: *const DmSurfaceLease) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|l| l.inner.holds_reference())
}

#[no_mangle]
pub unsafe extern "C" fn dm_surface_lease_can_render(ptr: *const DmSurfaceLease) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|l| l.inner.can_render())
}

#[no_mangle]
pub unsafe extern "C" fn dm_surface_lease_generation(ptr: *const DmSurfaceLease) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |l| l.inner.generation())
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

impl From<SchedulerOutputStats> for DmSchedulerOutputStats {
    fn from(s: SchedulerOutputStats) -> Self {
        Self {
            video_frames_enqueued: s.video_frames_enqueued,
            video_frames_submitted: s.video_frames_submitted,
            video_frames_completed: s.video_frames_completed,
            video_frames_failed: s.video_frames_failed,
            video_frames_dropped: s.video_frames_dropped,
            video_bytes_enqueued: s.video_bytes_enqueued,
            video_bytes_submitted: s.video_bytes_submitted,
            video_bytes_completed: s.video_bytes_completed,
            video_bytes_partial: s.video_bytes_partial,
        }
    }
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

impl From<DmSessionLimits> for SessionLimits {
    fn from(l: DmSessionLimits) -> Self {
        Self {
            stage_timeout_ns: l.stage_timeout_ns,
            initial_idr_timeout_ns: l.initial_idr_timeout_ns,
            pause_grace_timeout_ns: l.pause_grace_timeout_ns,
            video_fragment_payload: l.video_fragment_payload,
        }
    }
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

impl From<DmSendSchedulerConfig> for SendSchedulerConfig {
    fn from(c: DmSendSchedulerConfig) -> Self {
        Self {
            max_video_urbs: c.max_video_urbs,
            max_pending_video_bytes: c.max_pending_video_bytes,
            max_pending_audio_packets: c.max_pending_audio_packets,
            max_oldest_unsent_frame_age_ns: c.max_oldest_unsent_frame_age_ns,
            recovery_retry_ns: c.recovery_retry_ns,
            max_pending_low_priority_packets: c.max_pending_low_priority_packets,
        }
    }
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

#[no_mangle]
pub unsafe extern "C" fn dm_host_send_scheduler_free(scheduler: *mut DmHostSendScheduler) {
    if !scheduler.is_null() {
        drop(unsafe { Box::from_raw(scheduler) });
    }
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

#[no_mangle]
pub unsafe extern "C" fn dm_host_send_scheduler_pump(scheduler: *mut DmHostSendScheduler) {
    if let Some(s) = unsafe { scheduler.as_mut() } {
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

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_free(ptr: *mut DmHostSession) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_start(ptr: *mut DmHostSession) {
    if let Some(s) = unsafe { ptr.as_mut() } {
        s.inner.start();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_pump(ptr: *mut DmHostSession) {
    if let Some(s) = unsafe { ptr.as_mut() } {
        s.inner.pump();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_state(ptr: *const DmHostSession) -> u8 {
    unsafe { ptr.as_ref() }.map_or(0, |s| session_state_to_u8(s.inner.state()))
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_is_terminal(ptr: *const DmHostSession) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.is_terminal())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_failure(
    ptr: *const DmHostSession,
    out_failure: *mut u8,
) -> bool {
    let (Some(s), Some(out)) = (unsafe { ptr.as_ref() }, unsafe { out_failure.as_mut() }) else {
        return false;
    };
    match s.inner.failure() {
        Some(f) => {
            *out = f as u8;
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_failure_detail(ptr: *const DmHostSession) -> DmSlice {
    unsafe { ptr.as_ref() }.map_or(DmSlice::EMPTY, |s| {
        DmSlice::from_str(s.inner.failure_detail())
    })
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_session_nonce(ptr: *const DmHostSession) -> u32 {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.session_nonce())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_negotiated_stream(
    ptr: *const DmHostSession,
    out: *mut DmNegotiatedStream,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { ptr.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match s.inner.negotiated_stream() {
        Some(n) => {
            *o = n.into();
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_active_video_stream(
    ptr: *const DmHostSession,
    out: *mut DmNegotiatedStream,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { ptr.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match s.inner.active_video_stream() {
        Some(n) => {
            *o = n.into();
            true
        }
        None => false,
    }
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

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_peer_platform(ptr: *const DmHostSession) -> u8 {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.peer_platform() as u8)
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_pending_idr_request(
    ptr: *const DmHostSession,
    out: *mut DmSchedulerIdrRequest,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { ptr.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match s.inner.pending_idr_request() {
        Some(r) => {
            *o = r.into();
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_acknowledge_external_recovery_idr(
    ptr: *mut DmHostSession,
    recovery_id: u32,
) -> bool {
    unsafe { ptr.as_mut() }.is_some_and(|s| s.inner.acknowledge_external_recovery_idr(recovery_id))
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_last_recovery_completion(
    ptr: *const DmHostSession,
    out: *mut DmSchedulerRecoveryCompletion,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { ptr.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match s.inner.last_recovery_completion() {
        Some(c) => {
            *o = c.into();
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_recovery_stats(
    ptr: *const DmHostSession,
) -> DmSchedulerRecoveryStats {
    unsafe { ptr.as_ref() }.map_or_else(DmSchedulerRecoveryStats::default, |s| {
        s.inner.recovery_stats().into()
    })
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_output_stats(
    ptr: *const DmHostSession,
) -> DmSchedulerOutputStats {
    unsafe { ptr.as_ref() }.map_or_else(DmSchedulerOutputStats::default, |s| {
        s.inner.output_stats().into()
    })
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_pending_recovery_count(
    ptr: *const DmHostSession,
) -> usize {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.pending_recovery_count())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_recovery_records(
    ptr: *const DmHostSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmSchedulerRecoveryRecord)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_ref() }, cb) else {
        return;
    };
    for rec in s.inner.recovery_records() {
        let view = DmSchedulerRecoveryRecord::from(rec);
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_has_pending_output(ptr: *const DmHostSession) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.has_pending_output())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_pending_video_bytes(ptr: *const DmHostSession) -> usize {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.pending_video_bytes())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_capture_encoding_intent(
    ptr: *const DmHostSession,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.capture_encoding_intent())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_input_injection_intent(ptr: *const DmHostSession) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.input_injection_intent())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_pause_acknowledged(ptr: *const DmHostSession) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.pause_acknowledged())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_extended_display_present(
    ptr: *const DmHostSession,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.extended_display_present())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_work_mode(ptr: *const DmHostSession) -> u8 {
    unsafe { ptr.as_ref() }.map_or(WorkMode::ExtendedDisplay as u8, |s| {
        s.inner.work_mode() as u8
    })
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_set_mirror_available(
    ptr: *mut DmHostSession,
    available: bool,
) {
    if let Some(s) = unsafe { ptr.as_mut() } {
        s.inner.set_mirror_available(available);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_mirror_available(ptr: *const DmHostSession) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.mirror_available())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_set_input_share_available(
    ptr: *mut DmHostSession,
    available: bool,
) {
    if let Some(s) = unsafe { ptr.as_mut() } {
        s.inner.set_input_share_available(available);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_input_share_available(ptr: *const DmHostSession) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.input_share_available())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_set_work_mode(ptr: *mut DmHostSession, mode: u8) -> u8 {
    let (Some(s), Some(m)) = (unsafe { ptr.as_mut() }, work_mode_from_u8(mode)) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.set_work_mode(m))
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_stream_quality(
    ptr: *const DmHostSession,
) -> DmStreamQualityMessage {
    unsafe { ptr.as_ref() }.map_or_else(DmStreamQualityMessage::default, |s| {
        s.inner.stream_quality().into()
    })
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_stream_quality_revision(ptr: *const DmHostSession) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.stream_quality_revision())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_set_host_capabilities(
    ptr: *mut DmHostSession,
    caps: DmHostCapabilities,
) {
    if let Some(s) = unsafe { ptr.as_mut() } {
        s.inner.set_host_capabilities(HostCapabilities::from(caps));
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_video_state(ptr: *const DmHostSession) -> u8 {
    unsafe { ptr.as_ref() }.map_or(0, |s| host_video_state_to_u8(s.inner.video_state()))
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_input_state(ptr: *const DmHostSession) -> u8 {
    unsafe { ptr.as_ref() }.map_or(0, |s| host_input_state_to_u8(s.inner.input_state()))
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

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_request_disconnect(ptr: *mut DmHostSession) {
    if let Some(s) = unsafe { ptr.as_mut() } {
        s.inner.request_disconnect();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_request_stop(ptr: *mut DmHostSession) {
    if let Some(s) = unsafe { ptr.as_mut() } {
        s.inner.request_stop();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_complete_stop(ptr: *mut DmHostSession) {
    if let Some(s) = unsafe { ptr.as_mut() } {
        s.inner.complete_stop();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_stop(ptr: *mut DmHostSession) {
    if let Some(s) = unsafe { ptr.as_mut() } {
        s.inner.stop();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_pause(ptr: *mut DmHostSession) -> u8 {
    let Some(s) = (unsafe { ptr.as_mut() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidState);
    };
    cmd_status_to_u8(s.inner.pause())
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

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_cancel_pending_reconfiguration(
    ptr: *mut DmHostSession,
) -> bool {
    unsafe { ptr.as_mut() }.is_some_and(|s| s.inner.cancel_pending_reconfiguration())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_request_clock_sync(ptr: *mut DmHostSession) -> u8 {
    let Some(s) = (unsafe { ptr.as_mut() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidState);
    };
    cmd_status_to_u8(s.inner.request_clock_sync())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_reconfiguration(
    ptr: *const DmHostSession,
    out: *mut DmReconfigurationStatus,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { ptr.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match s.inner.reconfiguration() {
        Some(r) => {
            *o = r.into();
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_clock_estimate(
    ptr: *const DmHostSession,
    out: *mut DmClockEstimate,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { ptr.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match s.inner.clock_estimate() {
        Some(c) => {
            *o = (*c).into();
            true
        }
        None => false,
    }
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
pub unsafe extern "C" fn dm_host_session_take_uplink_audio_frames(
    ptr: *mut DmHostSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmReceivedAudioFrame)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for item in s.inner.take_uplink_audio_frames() {
        let view = DmReceivedAudioFrame {
            header: item.header,
            frame: DmAudioFrame {
                codec: item.frame.codec as u8,
                channels: item.frame.channels,
                flags: item.frame.flags,
                sample_rate_hz: item.frame.sample_rate_hz,
                data: DmSlice::from_bytes(&item.frame.data),
            },
        };
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_take_input_events(
    ptr: *mut DmHostSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmInputEvent)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for ev in s.inner.take_input_events() {
        let view = DmInputEvent::from(ev);
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_take_pen_input_events(
    ptr: *mut DmHostSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmPenInputEvent)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for ev in s.inner.take_pen_input_events() {
        let view = DmPenInputEvent::from(ev);
        unsafe { cb(ctx, &view) };
    }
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

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_take_ordered_input_and_text(
    ptr: *mut DmHostSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmOrderedHostInputItem)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for item in s.inner.take_ordered_input_and_text() {
        let view = DmOrderedHostInputItem {
            seq: item.seq,
            is_text: item.is_text,
            input: DmInputEvent::from(item.input),
            text: DmSlice::from_str(&item.text.text),
        };
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_text_input_messages_dropped(
    ptr: *const DmHostSession,
) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.text_input_messages_dropped())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_send_tablet_target_info(
    ptr: *mut DmHostSession,
    info: *const DmTabletTargetInfoMessage,
) -> u8 {
    let (Some(s), Some(i)) = (unsafe { ptr.as_mut() }, unsafe { info.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_tablet_target_info(&(*i).into()))
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_tablet_target_info(
    ptr: *const DmHostSession,
    out: *mut DmTabletTargetInfoMessage,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { ptr.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match s.inner.tablet_target_info() {
        Some(i) => {
            *o = (*i).into();
            true
        }
        None => false,
    }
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

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_take_touch_bar_messages(
    ptr: *mut DmHostSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmReceivedTouchBarMessage)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for m in s.inner.take_touch_bar_messages() {
        let view = DmReceivedTouchBarMessage {
            opcode: m.opcode as u8,
            body: DmSlice::from_bytes(&m.body),
        };
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_peer_supports_clipboard_sync(
    ptr: *const DmHostSession,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.peer_supports_clipboard_sync())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_clipboard_sync_negotiated(
    ptr: *const DmHostSession,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.clipboard_sync_negotiated())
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

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_take_clipboard_texts(
    ptr: *mut DmHostSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmReceivedClipboardText)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for t in s.inner.take_clipboard_texts() {
        let view = DmReceivedClipboardText {
            transfer_id: t.transfer_id,
            content_hash32: t.content_hash32,
            text: DmSlice::from_str(&t.text),
        };
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_send_color_profile(
    ptr: *mut DmHostSession,
    msg: *const DmColorProfileMessage,
) -> u8 {
    let (Some(s), Some(m)) = (unsafe { ptr.as_mut() }, unsafe { msg.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(proto) = m.to_proto() else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_color_profile(&proto))
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_take_color_profile_messages(
    ptr: *mut DmHostSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmColorProfileMessage)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for m in s.inner.take_color_profile_messages() {
        let view = DmColorProfileMessage::from(m);
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_color_profile(
    ptr: *const DmHostSession,
) -> DmColorProfileMessage {
    unsafe { ptr.as_ref() }.map_or_else(DmColorProfileMessage::default, |s| {
        s.inner.color_profile().into()
    })
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_color_profile_revision(ptr: *const DmHostSession) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.color_profile_revision())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_send_mic_control(
    ptr: *mut DmHostSession,
    msg: *const DmMicControlMessage,
) -> u8 {
    let (Some(s), Some(m)) = (unsafe { ptr.as_mut() }, unsafe { msg.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(proto) = m.to_proto() else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_mic_control(&proto))
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_take_mic_control_messages(
    ptr: *mut DmHostSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmMicControlMessage)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for m in s.inner.take_mic_control_messages() {
        let view = DmMicControlMessage::from(m);
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_send_lan_video_config(
    ptr: *mut DmHostSession,
    msg: *const DmLanVideoConfigMessage,
) -> u8 {
    let (Some(s), Some(m)) = (unsafe { ptr.as_mut() }, unsafe { msg.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(proto) = m.to_proto() else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_lan_video_config(&proto))
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_take_lan_video_config_messages(
    ptr: *mut DmHostSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmLanVideoConfigMessage)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for m in s.inner.take_lan_video_config_messages() {
        let view = DmLanVideoConfigMessage::from(m);
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_lan_video_config(
    ptr: *const DmHostSession,
    out: *mut DmLanVideoConfigMessage,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { ptr.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match s.inner.lan_video_config() {
        Some(c) => {
            *o = (*c).into();
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_lan_video_config_revision(
    ptr: *const DmHostSession,
) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.lan_video_config_revision())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_send_lan_transport_feedback(
    ptr: *mut DmHostSession,
    msg: *const DmLanTransportFeedbackMessage,
) -> u8 {
    let (Some(s), Some(m)) = (unsafe { ptr.as_mut() }, unsafe { msg.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_lan_transport_feedback(&(*m).into()))
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_take_lan_transport_feedback_messages(
    ptr: *mut DmHostSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmLanTransportFeedbackMessage)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for m in s.inner.take_lan_transport_feedback_messages() {
        let view = DmLanTransportFeedbackMessage::from(m);
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_last_lan_transport_feedback(
    ptr: *const DmHostSession,
    out: *mut DmLanTransportFeedbackMessage,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { ptr.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match s.inner.last_lan_transport_feedback() {
        Some(f) => {
            *o = (*f).into();
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_peer_supports_readiness_feedback(
    ptr: *const DmHostSession,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.peer_supports_readiness_feedback())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_readiness_feedback_negotiated(
    ptr: *const DmHostSession,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.readiness_feedback_negotiated())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_peer_supports_input_share(
    ptr: *const DmHostSession,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.peer_supports_input_share())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_input_share_negotiated(ptr: *const DmHostSession) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.input_share_negotiated())
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_send_session_readiness(
    ptr: *mut DmHostSession,
    msg: *const DmSessionReadinessMessage,
) -> u8 {
    let (Some(s), Some(m)) = (unsafe { ptr.as_mut() }, unsafe { msg.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(proto) = m.to_proto() else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_session_readiness(&proto))
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_take_session_readiness_messages(
    ptr: *mut DmHostSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmSessionReadinessMessage)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for m in s.inner.take_session_readiness_messages() {
        let view = DmSessionReadinessMessage::from(m);
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_send_input_share_control(
    ptr: *mut DmHostSession,
    msg: *const DmInputShareControlMessage,
) -> u8 {
    let (Some(s), Some(m)) = (unsafe { ptr.as_mut() }, unsafe { msg.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(proto) = (unsafe { m.to_proto() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_input_share_control(&proto))
}

#[no_mangle]
pub unsafe extern "C" fn dm_host_session_take_input_share_control_messages(
    ptr: *mut DmHostSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmInputShareControlMessage)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for m in s.inner.take_input_share_control_messages() {
        let view = DmInputShareControlMessage {
            version: m.version,
            action: m.action as u8,
            flags: m.flags,
            auth_generation: m.auth_generation,
            lease_ttl_ms: m.lease_ttl_ms,
            reason_code: m.reason_code,
            host_identity_hash: DmSlice::from_str(&m.host_identity_hash),
        };
        unsafe { cb(ctx, &view) };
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

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_free(ptr: *mut DmDeviceSession) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_start(ptr: *mut DmDeviceSession) {
    if let Some(s) = unsafe { ptr.as_mut() } {
        s.inner.start();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_pump(ptr: *mut DmDeviceSession) {
    if let Some(s) = unsafe { ptr.as_mut() } {
        s.inner.pump();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_state(ptr: *const DmDeviceSession) -> u8 {
    unsafe { ptr.as_ref() }.map_or(0, |s| session_state_to_u8(s.inner.state()))
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_is_terminal(ptr: *const DmDeviceSession) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.is_terminal())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_failure(
    ptr: *const DmDeviceSession,
    out_failure: *mut u8,
) -> bool {
    let (Some(s), Some(out)) = (unsafe { ptr.as_ref() }, unsafe { out_failure.as_mut() }) else {
        return false;
    };
    match s.inner.failure() {
        Some(f) => {
            *out = f as u8;
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_failure_detail(ptr: *const DmDeviceSession) -> DmSlice {
    unsafe { ptr.as_ref() }.map_or(DmSlice::EMPTY, |s| {
        DmSlice::from_str(s.inner.failure_detail())
    })
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_session_nonce(ptr: *const DmDeviceSession) -> u32 {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.session_nonce())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_video_stream_id(ptr: *const DmDeviceSession) -> u32 {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.video_stream_id())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_negotiated_stream(
    ptr: *const DmDeviceSession,
    out: *mut DmNegotiatedStream,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { ptr.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match s.inner.negotiated_stream() {
        Some(n) => {
            *o = n.into();
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_reconfiguration(
    ptr: *const DmDeviceSession,
    out: *mut DmReconfigurationStatus,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { ptr.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match s.inner.reconfiguration() {
        Some(r) => {
            *o = r.into();
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_attach_surface(ptr: *mut DmDeviceSession) -> u64 {
    unsafe { ptr.as_mut() }.map_or(0, |s| s.inner.attach_surface())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_invalidate_surface(ptr: *mut DmDeviceSession) {
    if let Some(s) = unsafe { ptr.as_mut() } {
        s.inner.invalidate_surface();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_surface_available(ptr: *const DmDeviceSession) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.surface_available())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_request_reconnect(ptr: *mut DmDeviceSession) {
    if let Some(s) = unsafe { ptr.as_mut() } {
        s.inner.request_reconnect();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_request_stop(ptr: *mut DmDeviceSession) {
    if let Some(s) = unsafe { ptr.as_mut() } {
        s.inner.request_stop();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_complete_stop(ptr: *mut DmDeviceSession) {
    if let Some(s) = unsafe { ptr.as_mut() } {
        s.inner.complete_stop();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_stop(ptr: *mut DmDeviceSession) {
    if let Some(s) = unsafe { ptr.as_mut() } {
        s.inner.stop();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_take_video_frames(
    ptr: *mut DmDeviceSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmReceivedVideoFrame)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for f in s.inner.take_video_frames() {
        let view = DmReceivedVideoFrame {
            header: f.header,
            payload: DmSlice::from_bytes(&f.payload),
            surface_generation: f.surface_generation,
            has_recovery_id: f.recovery_id.is_some(),
            recovery_id: f.recovery_id.unwrap_or(0),
        };
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_take_audio_frames(
    ptr: *mut DmDeviceSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmReceivedAudioFrame)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for item in s.inner.take_audio_frames() {
        let view = DmReceivedAudioFrame {
            header: item.header,
            frame: DmAudioFrame {
                codec: item.frame.codec as u8,
                channels: item.frame.channels,
                flags: item.frame.flags,
                sample_rate_hz: item.frame.sample_rate_hz,
                data: DmSlice::from_bytes(&item.frame.data),
            },
        };
        unsafe { cb(ctx, &view) };
    }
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

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_pending_uplink_audio_packets(
    ptr: *const DmDeviceSession,
) -> usize {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.pending_uplink_audio_packets())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_send_input(
    ptr: *mut DmDeviceSession,
    event: *const DmInputEvent,
) -> u8 {
    let (Some(s), Some(e)) = (unsafe { ptr.as_mut() }, unsafe { event.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(proto) = e.to_proto() else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_input(&proto))
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_send_pen_input(
    ptr: *mut DmDeviceSession,
    event: *const DmPenInputEvent,
) -> u8 {
    let (Some(s), Some(e)) = (unsafe { ptr.as_mut() }, unsafe { event.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(proto) = e.to_proto() else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_pen_input(&proto))
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_peer_supports_text_input(
    ptr: *const DmDeviceSession,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.peer_supports_text_input())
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

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_last_work_mode_rejected(
    ptr: *const DmDeviceSession,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.last_work_mode_rejected())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_work_mode_rejection_count(
    ptr: *const DmDeviceSession,
) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.work_mode_rejection_count())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_work_mode_ack_revision(
    ptr: *const DmDeviceSession,
) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.work_mode_ack_revision())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_request_stream_quality(
    ptr: *mut DmDeviceSession,
    msg: *const DmStreamQualityMessage,
) -> u8 {
    let (Some(s), Some(m)) = (unsafe { ptr.as_mut() }, unsafe { msg.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(proto) = m.to_proto() else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.request_stream_quality(&proto))
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_stream_quality(
    ptr: *const DmDeviceSession,
) -> DmStreamQualityMessage {
    unsafe { ptr.as_ref() }.map_or_else(DmStreamQualityMessage::default, |s| {
        s.inner.stream_quality().into()
    })
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_tablet_target_info(
    ptr: *const DmDeviceSession,
    out: *mut DmTabletTargetInfoMessage,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { ptr.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match s.inner.tablet_target_info() {
        Some(i) => {
            *o = (*i).into();
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_tablet_target_info_revision(
    ptr: *const DmDeviceSession,
) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.tablet_target_info_revision())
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

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_take_touch_bar_messages(
    ptr: *mut DmDeviceSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmReceivedTouchBarMessage)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for m in s.inner.take_touch_bar_messages() {
        let view = DmReceivedTouchBarMessage {
            opcode: m.opcode as u8,
            body: DmSlice::from_bytes(&m.body),
        };
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_peer_supports_clipboard_sync(
    ptr: *const DmDeviceSession,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.peer_supports_clipboard_sync())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_clipboard_sync_negotiated(
    ptr: *const DmDeviceSession,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.clipboard_sync_negotiated())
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

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_take_clipboard_texts(
    ptr: *mut DmDeviceSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmReceivedClipboardText)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for t in s.inner.take_clipboard_texts() {
        let view = DmReceivedClipboardText {
            transfer_id: t.transfer_id,
            content_hash32: t.content_hash32,
            text: DmSlice::from_str(&t.text),
        };
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_send_color_profile(
    ptr: *mut DmDeviceSession,
    msg: *const DmColorProfileMessage,
) -> u8 {
    let (Some(s), Some(m)) = (unsafe { ptr.as_mut() }, unsafe { msg.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(proto) = m.to_proto() else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_color_profile(&proto))
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_take_color_profile_messages(
    ptr: *mut DmDeviceSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmColorProfileMessage)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for m in s.inner.take_color_profile_messages() {
        let view = DmColorProfileMessage::from(m);
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_color_profile(
    ptr: *const DmDeviceSession,
) -> DmColorProfileMessage {
    unsafe { ptr.as_ref() }.map_or_else(DmColorProfileMessage::default, |s| {
        s.inner.color_profile().into()
    })
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_color_profile_revision(
    ptr: *const DmDeviceSession,
) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.color_profile_revision())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_send_mic_control(
    ptr: *mut DmDeviceSession,
    msg: *const DmMicControlMessage,
) -> u8 {
    let (Some(s), Some(m)) = (unsafe { ptr.as_mut() }, unsafe { msg.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(proto) = m.to_proto() else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_mic_control(&proto))
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_take_mic_control_messages(
    ptr: *mut DmDeviceSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmMicControlMessage)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for m in s.inner.take_mic_control_messages() {
        let view = DmMicControlMessage::from(m);
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_send_lan_video_config(
    ptr: *mut DmDeviceSession,
    msg: *const DmLanVideoConfigMessage,
) -> u8 {
    let (Some(s), Some(m)) = (unsafe { ptr.as_mut() }, unsafe { msg.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(proto) = m.to_proto() else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_lan_video_config(&proto))
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_take_lan_video_config_messages(
    ptr: *mut DmDeviceSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmLanVideoConfigMessage)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for m in s.inner.take_lan_video_config_messages() {
        let view = DmLanVideoConfigMessage::from(m);
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_lan_video_config(
    ptr: *const DmDeviceSession,
    out: *mut DmLanVideoConfigMessage,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { ptr.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match s.inner.lan_video_config() {
        Some(c) => {
            *o = (*c).into();
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_lan_video_config_revision(
    ptr: *const DmDeviceSession,
) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |s| s.inner.lan_video_config_revision())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_send_lan_transport_feedback(
    ptr: *mut DmDeviceSession,
    msg: *const DmLanTransportFeedbackMessage,
) -> u8 {
    let (Some(s), Some(m)) = (unsafe { ptr.as_mut() }, unsafe { msg.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_lan_transport_feedback(&(*m).into()))
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_take_lan_transport_feedback_messages(
    ptr: *mut DmDeviceSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmLanTransportFeedbackMessage)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for m in s.inner.take_lan_transport_feedback_messages() {
        let view = DmLanTransportFeedbackMessage::from(m);
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_last_lan_transport_feedback(
    ptr: *const DmDeviceSession,
    out: *mut DmLanTransportFeedbackMessage,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { ptr.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match s.inner.last_lan_transport_feedback() {
        Some(f) => {
            *o = (*f).into();
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_peer_supports_readiness_feedback(
    ptr: *const DmDeviceSession,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.peer_supports_readiness_feedback())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_readiness_feedback_negotiated(
    ptr: *const DmDeviceSession,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.readiness_feedback_negotiated())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_peer_supports_input_share(
    ptr: *const DmDeviceSession,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.peer_supports_input_share())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_input_share_negotiated(
    ptr: *const DmDeviceSession,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.input_share_negotiated())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_send_session_readiness(
    ptr: *mut DmDeviceSession,
    msg: *const DmSessionReadinessMessage,
) -> u8 {
    let (Some(s), Some(m)) = (unsafe { ptr.as_mut() }, unsafe { msg.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(proto) = m.to_proto() else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_session_readiness(&proto))
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_take_session_readiness_messages(
    ptr: *mut DmDeviceSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmSessionReadinessMessage)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for m in s.inner.take_session_readiness_messages() {
        let view = DmSessionReadinessMessage::from(m);
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_send_input_share_control(
    ptr: *mut DmDeviceSession,
    msg: *const DmInputShareControlMessage,
) -> u8 {
    let (Some(s), Some(m)) = (unsafe { ptr.as_mut() }, unsafe { msg.as_ref() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    let Ok(proto) = (unsafe { m.to_proto() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidArgument);
    };
    cmd_status_to_u8(s.inner.send_input_share_control(&proto))
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_take_input_share_control_messages(
    ptr: *mut DmDeviceSession,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmInputShareControlMessage)>,
) {
    let (Some(s), Some(cb)) = (unsafe { ptr.as_mut() }, cb) else {
        return;
    };
    for m in s.inner.take_input_share_control_messages() {
        let view = DmInputShareControlMessage {
            version: m.version,
            action: m.action as u8,
            flags: m.flags,
            auth_generation: m.auth_generation,
            lease_ttl_ms: m.lease_ttl_ms,
            reason_code: m.reason_code,
            host_identity_hash: DmSlice::from_str(&m.host_identity_hash),
        };
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_work_mode(ptr: *const DmDeviceSession) -> u8 {
    unsafe { ptr.as_ref() }.map_or(WorkMode::ExtendedDisplay as u8, |s| {
        s.inner.work_mode() as u8
    })
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_host_capabilities(
    ptr: *const DmDeviceSession,
) -> DmHostCapabilities {
    unsafe { ptr.as_ref() }.map_or_else(DmHostCapabilities::default, |s| {
        s.inner.host_capabilities().into()
    })
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_request_idr(ptr: *mut DmDeviceSession) -> u8 {
    let Some(s) = (unsafe { ptr.as_mut() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidState);
    };
    cmd_status_to_u8(s.inner.request_idr())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_acknowledge_external_recovery_idr(
    ptr: *mut DmDeviceSession,
) -> bool {
    unsafe { ptr.as_mut() }.is_some_and(|s| s.inner.acknowledge_external_recovery_idr())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_request_clock_sync(ptr: *mut DmDeviceSession) -> u8 {
    let Some(s) = (unsafe { ptr.as_mut() }) else {
        return cmd_status_to_u8(SessionCommandStatus::InvalidState);
    };
    cmd_status_to_u8(s.inner.request_clock_sync())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_clock_estimate(
    ptr: *const DmDeviceSession,
    out: *mut DmClockEstimate,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { ptr.as_ref() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match s.inner.clock_estimate() {
        Some(c) => {
            *o = (*c).into();
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_recovery_gated(ptr: *const DmDeviceSession) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|s| s.inner.recovery_gated())
}

#[no_mangle]
pub unsafe extern "C" fn dm_device_session_recovery_id(
    ptr: *const DmDeviceSession,
    out_id: *mut u32,
) -> bool {
    let (Some(s), Some(o)) = (unsafe { ptr.as_ref() }, unsafe { out_id.as_mut() }) else {
        return false;
    };
    match s.inner.recovery_id() {
        Some(id) => {
            *o = id;
            true
        }
        None => false,
    }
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
                let view = DmReceivedVideoFrame {
                    header: f.header,
                    payload: DmSlice::from_bytes(&f.payload),
                    surface_generation: f.surface_generation,
                    has_recovery_id: f.recovery_id.is_some(),
                    recovery_id: f.recovery_id.unwrap_or(0),
                };
                unsafe { cb(ctx, &view) };
            }
            true
        }
        None => false,
    }
}
