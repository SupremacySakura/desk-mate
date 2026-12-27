//! Thread-safe clipboard loop suppression guard and pre-send UTF-8 validator.
//!
//! Equivalent to `apps/common/include/deskmate/platform/clipboard_sync.hpp` and
//! `apps/common/src/clipboard_sync.cpp`.

use std::sync::Mutex;

use deskmate_protocol::protocol::{fnv1a_32, is_valid_utf8, K_CLIPBOARD_MAX_UTF8_BYTES};

/// Default anti-loop suppression window in milliseconds (1500 ms).
pub const K_CLIPBOARD_LOOP_SUPPRESSION_WINDOW_MS: u64 = 1500;

/// Decision returned by [`ClipboardLoopGuard::evaluate_local_change`].
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum ClipboardOutgoingDecision {
    Send = 0,
    IgnoreEmpty = 1,
    SuppressLoop = 2,
    TooLarge = 3,
    InvalidUtf8 = 4,
}

/// Result of validating a local clipboard update for outgoing USB sync.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ClipboardOutgoingCheck {
    pub decision: ClipboardOutgoingDecision,
    pub content_hash32: u32,
    pub utf8_bytes: usize,
}

impl Default for ClipboardOutgoingCheck {
    fn default() -> Self {
        Self {
            decision: ClipboardOutgoingDecision::IgnoreEmpty,
            content_hash32: 0,
            utf8_bytes: 0,
        }
    }
}

#[derive(Debug, Default)]
struct GuardState {
    has_remote_write: bool,
    last_remote_hash32: u32,
    last_remote_write_ms: u64,
}

/// Thread-safe anti-loop guard and pre-send validator shared by desktop Hosts.
///
/// Records the FNV-1a 32-bit hash and monotonic millisecond timestamp of remote
/// clipboard writes so local pasteboard change listeners suppress echoing the
/// same payload back over USB within the suppression window.
#[derive(Debug)]
pub struct ClipboardLoopGuard {
    suppression_window_ms: u64,
    state: Mutex<GuardState>,
}

impl Default for ClipboardLoopGuard {
    fn default() -> Self {
        Self::new(K_CLIPBOARD_LOOP_SUPPRESSION_WINDOW_MS)
    }
}

impl ClipboardLoopGuard {
    #[must_use]
    pub const fn new(suppression_window_ms: u64) -> Self {
        Self {
            suppression_window_ms,
            state: Mutex::new(GuardState {
                has_remote_write: false,
                last_remote_hash32: 0,
                last_remote_write_ms: 0,
            }),
        }
    }

    pub fn reset(&self) {
        let mut state = self.state.lock().unwrap_or_else(|e| e.into_inner());
        state.has_remote_write = false;
        state.last_remote_hash32 = 0;
        state.last_remote_write_ms = 0;
    }

    pub fn record_remote_write(&self, utf8: &[u8], now_ms: u64) {
        if utf8.is_empty() {
            return;
        }
        self.record_remote_write_hash(fnv1a_32(utf8), now_ms);
    }

    pub fn record_remote_write_hash(&self, content_hash32: u32, now_ms: u64) {
        let mut state = self.state.lock().unwrap_or_else(|e| e.into_inner());
        state.has_remote_write = true;
        state.last_remote_hash32 = content_hash32;
        state.last_remote_write_ms = now_ms;
    }

    #[must_use]
    pub fn evaluate_local_change(&self, utf8: &[u8], now_ms: u64) -> ClipboardOutgoingCheck {
        let mut result = ClipboardOutgoingCheck {
            decision: ClipboardOutgoingDecision::IgnoreEmpty,
            content_hash32: 0,
            utf8_bytes: utf8.len(),
        };
        if utf8.is_empty() {
            result.decision = ClipboardOutgoingDecision::IgnoreEmpty;
            return result;
        }
        if utf8.len() > K_CLIPBOARD_MAX_UTF8_BYTES {
            result.decision = ClipboardOutgoingDecision::TooLarge;
            return result;
        }
        if !is_valid_utf8(utf8) {
            result.decision = ClipboardOutgoingDecision::InvalidUtf8;
            return result;
        }

        let hash = fnv1a_32(utf8);
        result.content_hash32 = hash;

        let state = self.state.lock().unwrap_or_else(|e| e.into_inner());
        if state.has_remote_write
            && hash == state.last_remote_hash32
            && now_ms >= state.last_remote_write_ms
            && (now_ms - state.last_remote_write_ms) < self.suppression_window_ms
        {
            result.decision = ClipboardOutgoingDecision::SuppressLoop;
            return result;
        }

        result.decision = ClipboardOutgoingDecision::Send;
        result
    }

    #[must_use]
    pub const fn suppression_window_ms(&self) -> u64 {
        self.suppression_window_ms
    }

    #[must_use]
    pub fn last_remote_hash32(&self) -> u32 {
        self.state
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .last_remote_hash32
    }
}
