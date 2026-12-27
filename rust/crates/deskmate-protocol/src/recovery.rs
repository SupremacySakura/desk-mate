//! Recovery IDR gating and retry scheduling.
//!
//! Byte-for-byte equivalent to `core/src/recovery.cpp`.

use crate::io::MonotonicClock;
use crate::protocol::{ErrorAction, ErrorCode, ProtocolError, ProtocolResult, K_FLAG_KEY_FRAME};

pub const K_RECOVERY_RETRY_NS: u64 = 150_000_000;
const K_LOCAL_RECOVERY_ID_BIT: u32 = 0x8000_0000;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DeviceRecoveryConfig {
    pub retry_ns: u64,
}

impl Default for DeviceRecoveryConfig {
    fn default() -> Self {
        Self {
            retry_ns: K_RECOVERY_RETRY_NS,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum RecoveryFrameAction {
    Deliver,
    Drop,
}

/// Drops non-matching video frames while awaiting a recovery IDR and drives
/// periodic `RequestIdr` retries (default 150 ms).
#[derive(Debug)]
pub struct DeviceRecoveryGate<C: MonotonicClock> {
    clock: C,
    config: DeviceRecoveryConfig,
    gated: bool,
    recovery_id: Option<u32>,
    last_recovery_id: u32,
    next_retry_ns: Option<u64>,
}

impl<C: MonotonicClock> DeviceRecoveryGate<C> {
    #[must_use]
    pub const fn new(clock: C, config: DeviceRecoveryConfig) -> Self {
        Self {
            clock,
            config,
            gated: false,
            recovery_id: None,
            last_recovery_id: 0,
            next_retry_ns: None,
        }
    }

    pub fn begin_recovery(&mut self) -> bool {
        if self.gated {
            return false;
        }
        self.gated = true;
        self.last_recovery_id = self.last_recovery_id.wrapping_add(1);
        if self.last_recovery_id == 0 {
            self.last_recovery_id = self.last_recovery_id.wrapping_add(1);
        }
        self.recovery_id = Some(self.last_recovery_id);
        self.next_retry_ns = Some(self.clock.now_ns().saturating_add(self.config.retry_ns));
        true
    }

    pub fn observe_frame(&mut self, flags: u16, recovery_id: Option<u32>) -> RecoveryFrameAction {
        if !self.gated {
            return RecoveryFrameAction::Deliver;
        }
        if (flags & K_FLAG_KEY_FRAME) == 0 || recovery_id.is_none() || self.recovery_id.is_none() {
            return RecoveryFrameAction::Drop;
        }
        if recovery_id != self.recovery_id {
            return RecoveryFrameAction::Drop;
        }
        self.gated = false;
        self.next_retry_ns = None;
        RecoveryFrameAction::Deliver
    }

    pub fn retry_if_due(&mut self) -> Option<u32> {
        let rid = self.recovery_id?;
        let next = self.next_retry_ns?;
        if !self.gated || self.clock.now_ns() < next {
            return None;
        }
        self.next_retry_ns = Some(self.clock.now_ns().saturating_add(self.config.retry_ns));
        Some(rid)
    }

    pub fn accept_unsolicited_recovery(&mut self, recovery_id: u32) {
        self.gated = false;
        // High bit (0x8000_0000) isolates locally synthesized recovery IDs from
        // advancing the peer-visible counter.
        if (recovery_id & K_LOCAL_RECOVERY_ID_BIT) == 0 {
            self.last_recovery_id = self.last_recovery_id.max(recovery_id);
        }
        self.recovery_id = None;
        self.next_retry_ns = None;
    }

    /// Clears the recovery gate when an authenticated out-of-band (e.g. LAN UDP)
    /// recovery IDR has already been delivered, stopping `RequestIdr` retries.
    pub fn acknowledge_external_recovery(&mut self) -> bool {
        if !self.gated {
            return false;
        }
        self.gated = false;
        self.next_retry_ns = None;
        true
    }

    pub fn reset(&mut self) {
        self.gated = false;
        self.recovery_id = None;
        self.next_retry_ns = None;
    }

    #[must_use]
    pub const fn gated(&self) -> bool {
        self.gated
    }

    #[must_use]
    pub const fn recovery_id(&self) -> Option<u32> {
        self.recovery_id
    }
}

#[must_use]
pub fn encode_recovery_id(recovery_id: u32) -> [u8; 4] {
    recovery_id.to_le_bytes()
}

pub fn decode_recovery_id(bytes: &[u8]) -> ProtocolResult<u32> {
    if bytes.len() != 4 {
        return Err(ProtocolError {
            code: ErrorCode::InvalidControlPayload,
            action: ErrorAction::DiscardMessage,
            detail: "recovery ID body must be exactly four bytes",
        });
    }
    let recovery_id = u32::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]);
    if recovery_id == 0 {
        return Err(ProtocolError {
            code: ErrorCode::InvalidControlPayload,
            action: ErrorAction::DiscardMessage,
            detail: "recovery ID must be non-zero",
        });
    }
    Ok(recovery_id)
}
