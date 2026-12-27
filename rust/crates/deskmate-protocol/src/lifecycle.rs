//! Clock synchronization, surface reference leasing, and borrowed accessory fd.
//!
//! Byte-for-byte equivalent to `core/include/deskmate/session_clock.hpp`,
//! `core/include/deskmate/session_surface.hpp`, and `core/src/lifecycle.cpp`.

use std::sync::{Arc, Mutex};

use crate::protocol::{ErrorAction, ErrorCode, ProtocolError, ProtocolResult};

const K_CLOCK_ENCODING_VERSION: u8 = 1;
const K_CLOCK_PAYLOAD_SIZE: usize = 28;

fn clock_error(detail: &'static str) -> ProtocolError {
    ProtocolError {
        code: ErrorCode::InvalidControlPayload,
        action: ErrorAction::DiscardMessage,
        detail,
    }
}

#[inline]
fn clamp_i64(value: i128) -> i64 {
    value.clamp(i128::from(i64::MIN), i128::from(i64::MAX)) as i64
}

// --- Clock sync message & estimator ---

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum ClockMessageKind {
    #[default]
    Request = 1,
    Response = 2,
}

impl ClockMessageKind {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            1 => Some(Self::Request),
            2 => Some(Self::Response),
            _ => None,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct ClockMessage {
    pub kind: ClockMessageKind,
    pub t0_ns: u64,
    pub t1_ns: u64,
    pub t2_ns: u64,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct ClockSample {
    pub t0_host_ns: u64,
    pub t1_device_ns: u64,
    pub t2_device_ns: u64,
    pub t3_host_ns: u64,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct ClockEstimate {
    pub offset_ns: i64,
    pub rtt_ns: u64,
    pub drift_ppb: i64,
    pub error_bound_ns: u64,
    pub sample_count: usize,
}

/// Estimates clock offset, RTT, and drift (in parts per billion) using native
/// `i128` arithmetic to avoid overflow and clamp cleanly to `i64::MIN..=i64::MAX`.
#[derive(Debug, Default, Clone)]
pub struct ClockSyncEstimator {
    estimate: Option<ClockEstimate>,
    first_host_midpoint_ns: Option<u64>,
    first_offset_ns: Option<i64>,
    sample_count: usize,
}

impl ClockSyncEstimator {
    #[must_use]
    pub fn new() -> Self {
        Self::default()
    }

    pub fn observe(&mut self, sample: &ClockSample) -> bool {
        if sample.t3_host_ns < sample.t0_host_ns || sample.t2_device_ns < sample.t1_device_ns {
            return false;
        }
        let host_elapsed = sample.t3_host_ns - sample.t0_host_ns;
        let device_elapsed = sample.t2_device_ns - sample.t1_device_ns;
        if device_elapsed > host_elapsed {
            return false;
        }
        let rtt_ns = host_elapsed - device_elapsed;

        let forward = i128::from(sample.t1_device_ns) - i128::from(sample.t0_host_ns);
        let reverse = i128::from(sample.t2_device_ns) - i128::from(sample.t3_host_ns);
        let offset_ns = clamp_i64((forward + reverse) / 2);
        let host_midpoint_ns = sample.t0_host_ns + host_elapsed / 2;

        let mut drift_ppb = 0i64;
        if let (Some(first_mid), Some(first_off)) =
            (self.first_host_midpoint_ns, self.first_offset_ns)
        {
            if host_midpoint_ns > first_mid {
                let elapsed_host = i128::from(host_midpoint_ns - first_mid);
                let offset_delta = i128::from(offset_ns) - i128::from(first_off);
                drift_ppb = clamp_i64((offset_delta * 1_000_000_000i128) / elapsed_host);
            }
        } else {
            self.first_host_midpoint_ns = Some(host_midpoint_ns);
            self.first_offset_ns = Some(offset_ns);
        }

        self.sample_count += 1;
        self.estimate = Some(ClockEstimate {
            offset_ns,
            rtt_ns,
            drift_ppb,
            error_bound_ns: rtt_ns / 2,
            sample_count: self.sample_count,
        });
        true
    }

    #[must_use]
    pub const fn estimate(&self) -> Option<&ClockEstimate> {
        self.estimate.as_ref()
    }
}

pub fn encode_clock_message(message: &ClockMessage) -> ProtocolResult<[u8; K_CLOCK_PAYLOAD_SIZE]> {
    let kind = message.kind as u8;
    if ClockMessageKind::from_u8(kind).is_none() {
        return Err(clock_error("clock message has an unknown kind"));
    }
    if matches!(message.kind, ClockMessageKind::Request)
        && (message.t1_ns != 0 || message.t2_ns != 0)
    {
        return Err(clock_error(
            "clock requests must not contain device timestamps",
        ));
    }
    let mut bytes = [0u8; K_CLOCK_PAYLOAD_SIZE];
    bytes[0] = K_CLOCK_ENCODING_VERSION;
    bytes[1] = kind;
    bytes[2] = 0;
    bytes[3] = 0;
    bytes[4..12].copy_from_slice(&message.t0_ns.to_le_bytes());
    bytes[12..20].copy_from_slice(&message.t1_ns.to_le_bytes());
    bytes[20..28].copy_from_slice(&message.t2_ns.to_le_bytes());
    Ok(bytes)
}

pub fn decode_clock_message(bytes: &[u8]) -> ProtocolResult<ClockMessage> {
    if bytes.len() != K_CLOCK_PAYLOAD_SIZE {
        return Err(clock_error("clock payload must be exactly 28 bytes"));
    }
    if bytes[0] != K_CLOCK_ENCODING_VERSION || bytes[2] != 0 || bytes[3] != 0 {
        return Err(clock_error("clock payload has an unsupported encoding"));
    }
    let Some(kind) = ClockMessageKind::from_u8(bytes[1]) else {
        return Err(clock_error("clock payload has an unknown kind"));
    };
    let t0_ns = u64::from_le_bytes(bytes[4..12].try_into().unwrap_or([0; 8]));
    let t1_ns = u64::from_le_bytes(bytes[12..20].try_into().unwrap_or([0; 8]));
    let t2_ns = u64::from_le_bytes(bytes[20..28].try_into().unwrap_or([0; 8]));
    if matches!(kind, ClockMessageKind::Request) && (t1_ns != 0 || t2_ns != 0) {
        return Err(clock_error("clock request contains device timestamps"));
    }
    Ok(ClockMessage {
        kind,
        t0_ns,
        t1_ns,
        t2_ns,
    })
}

// --- Surface reference counting & generation leasing ---

/// Reference-count callback hook for native render surfaces.
pub trait SurfaceReferenceOps: Send + Sync {
    fn add_reference(&self);
    fn remove_reference(&self);
}

struct SurfaceState {
    reference_ops: Option<Arc<dyn SurfaceReferenceOps>>,
    generation: u64,
    available: bool,
    reference_count: usize,
}

/// RAII lease granting generation-checked rendering access to a surface.
pub struct SurfaceLease {
    state: Option<Arc<Mutex<SurfaceState>>>,
    generation: u64,
    released: bool,
}

impl Default for SurfaceLease {
    fn default() -> Self {
        Self {
            state: None,
            generation: 0,
            released: true,
        }
    }
}

impl Drop for SurfaceLease {
    fn drop(&mut self) {
        self.release();
    }
}

impl SurfaceLease {
    fn new(state: Arc<Mutex<SurfaceState>>, generation: u64) -> Self {
        Self {
            state: Some(state),
            generation,
            released: false,
        }
    }

    pub fn release(&mut self) {
        if self.released {
            return;
        }
        let Some(state) = self.state.take() else {
            self.released = true;
            return;
        };
        if let Ok(mut guard) = state.lock() {
            if guard.reference_count != 0 {
                guard.reference_count -= 1;
            }
            if let Some(ref ops) = guard.reference_ops {
                ops.remove_reference();
            }
        }
        self.released = true;
    }

    #[must_use]
    pub fn holds_reference(&self) -> bool {
        if self.released {
            return false;
        }
        let Some(ref state) = self.state else {
            return false;
        };
        state
            .lock()
            .map(|guard| guard.reference_count != 0)
            .unwrap_or(false)
    }

    #[must_use]
    pub fn can_render(&self) -> bool {
        if self.released {
            return false;
        }
        let Some(ref state) = self.state else {
            return false;
        };
        state
            .lock()
            .map(|guard| guard.available && guard.generation == self.generation)
            .unwrap_or(false)
    }

    #[must_use]
    pub const fn generation(&self) -> u64 {
        self.generation
    }
}

/// Owner of a native surface generation and reference count.
pub struct SurfaceOwner {
    state: Arc<Mutex<SurfaceState>>,
}

impl Default for SurfaceOwner {
    fn default() -> Self {
        Self::new(None)
    }
}

impl SurfaceOwner {
    #[must_use]
    pub fn new(reference_ops: Option<Arc<dyn SurfaceReferenceOps>>) -> Self {
        Self {
            state: Arc::new(Mutex::new(SurfaceState {
                reference_ops,
                generation: 0,
                available: false,
                reference_count: 0,
            })),
        }
    }

    pub fn attach(&self) -> u64 {
        let mut guard = self.state.lock().unwrap_or_else(|e| e.into_inner());
        guard.generation = guard.generation.wrapping_add(1);
        if guard.generation == 0 {
            guard.generation = guard.generation.wrapping_add(1);
        }
        guard.available = true;
        guard.generation
    }

    pub fn invalidate(&self) {
        let mut guard = self.state.lock().unwrap_or_else(|e| e.into_inner());
        guard.available = false;
    }

    #[must_use]
    pub fn available(&self) -> bool {
        self.state
            .lock()
            .map(|guard| guard.available)
            .unwrap_or(false)
    }

    #[must_use]
    pub fn generation(&self) -> u64 {
        self.state.lock().map(|guard| guard.generation).unwrap_or(0)
    }

    #[must_use]
    pub fn reference_count(&self) -> usize {
        self.state
            .lock()
            .map(|guard| guard.reference_count)
            .unwrap_or(0)
    }

    #[must_use]
    pub fn acquire(&self) -> Option<SurfaceLease> {
        let mut guard = self.state.lock().unwrap_or_else(|e| e.into_inner());
        if !guard.available {
            return None;
        }
        if let Some(ref ops) = guard.reference_ops {
            ops.add_reference();
        }
        guard.reference_count += 1;
        let gen = guard.generation;
        drop(guard);
        Some(SurfaceLease::new(Arc::clone(&self.state), gen))
    }

    #[must_use]
    pub fn can_render(&self, generation: u64) -> bool {
        self.state
            .lock()
            .map(|guard| guard.available && guard.generation == generation)
            .unwrap_or(false)
    }
}

impl Drop for SurfaceOwner {
    fn drop(&mut self) {
        if let Ok(mut guard) = self.state.lock() {
            guard.available = false;
        }
    }
}

// --- BorrowedAccessoryFd (ADR 0004: never closes the descriptor) ---

/// Non-owning borrow of a platform USB accessory file descriptor.
///
/// The host runtime (e.g. ArkTS / Android `UsbManager`) owns the descriptor;
/// this wrapper intentionally has no close path and only supports invalidation.
#[derive(Debug)]
pub struct BorrowedAccessoryFd {
    descriptor: i32,
}

impl BorrowedAccessoryFd {
    #[must_use]
    pub const fn new(descriptor: i32) -> Self {
        Self { descriptor }
    }

    /// Stops lending the descriptor without closing it; the owner is untouched.
    pub fn invalidate(&mut self) {
        self.descriptor = -1;
    }

    /// Transfers the borrowed fd out, leaving `self` invalidated without closing.
    #[must_use]
    pub fn take(&mut self) -> Self {
        let descriptor = self.descriptor;
        self.descriptor = -1;
        Self { descriptor }
    }

    #[must_use]
    pub const fn borrow_fd(&self) -> i32 {
        self.descriptor
    }

    #[must_use]
    pub const fn valid(&self) -> bool {
        self.descriptor >= 0
    }
}
