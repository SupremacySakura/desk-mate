//! I/O and monotonic clock traits shared across protocol and session layers.

use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Arc;
use std::time::Instant;

/// Status returned by non-blocking [`ByteIo`] operations.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum IoStatus {
    #[default]
    Ok,
    WouldBlock,
    Closed,
    Error,
}

/// Result of a single [`ByteIo::read`] or [`ByteIo::write`] call.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct IoResult {
    pub status: IoStatus,
    pub bytes: usize,
}

impl IoResult {
    #[must_use]
    pub const fn ok(bytes: usize) -> Self {
        Self {
            status: IoStatus::Ok,
            bytes,
        }
    }

    #[must_use]
    pub const fn would_block() -> Self {
        Self {
            status: IoStatus::WouldBlock,
            bytes: 0,
        }
    }

    #[must_use]
    pub const fn closed() -> Self {
        Self {
            status: IoStatus::Closed,
            bytes: 0,
        }
    }

    #[must_use]
    pub const fn error() -> Self {
        Self {
            status: IoStatus::Error,
            bytes: 0,
        }
    }
}

/// Observation payload emitted when bytes leave an asynchronous transport.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct WriteCompletion {
    pub status: IoStatus,
    pub requested_bytes: usize,
    pub completed_bytes: usize,
}

/// Non-blocking byte-stream abstraction matching C++ `deskmate::protocol::ByteIo`.
pub trait ByteIo {
    fn read(&mut self, destination: &mut [u8]) -> IoResult;
    fn write(&mut self, source: &[u8]) -> IoResult;

    /// Pure observation hook for asynchronous transports.
    ///
    /// The returned [`IoResult`] keeps the existing `write` contract unchanged;
    /// the callback reports when bytes have actually left the transport (or
    /// failed after being accepted). `WouldBlock` is not a completion and does
    /// not invoke `on_complete`.
    fn write_with_completion(
        &mut self,
        source: &[u8],
        on_complete: &mut dyn FnMut(WriteCompletion),
    ) -> IoResult {
        let result = self.write(source);
        if result.status != IoStatus::WouldBlock {
            let completed = result.bytes;
            let requested = if result.status == IoStatus::Ok {
                result.bytes
            } else {
                source.len()
            };
            on_complete(WriteCompletion {
                status: result.status,
                requested_bytes: requested,
                completed_bytes: completed,
            });
        }
        result
    }

    fn cancel(&mut self) {}
}

/// Monotonic nanosecond clock matching C++ `deskmate::protocol::MonotonicClock`.
pub trait MonotonicClock {
    fn now_ns(&self) -> u64;
}

impl<T: MonotonicClock + ?Sized> MonotonicClock for &T {
    fn now_ns(&self) -> u64 {
        (**self).now_ns()
    }
}

impl<T: MonotonicClock + ?Sized> MonotonicClock for &mut T {
    fn now_ns(&self) -> u64 {
        (**self).now_ns()
    }
}

impl<T: MonotonicClock + ?Sized> MonotonicClock for Arc<T> {
    fn now_ns(&self) -> u64 {
        (**self).now_ns()
    }
}

impl<T: MonotonicClock + ?Sized> MonotonicClock for Box<T> {
    fn now_ns(&self) -> u64 {
        (**self).now_ns()
    }
}

/// Real monotonic clock backed by [`std::time::Instant`].
#[derive(Debug, Clone)]
pub struct SteadyClock {
    epoch: Instant,
}

impl SteadyClock {
    #[must_use]
    pub fn new() -> Self {
        Self {
            epoch: Instant::now(),
        }
    }
}

impl Default for SteadyClock {
    fn default() -> Self {
        Self::new()
    }
}

impl MonotonicClock for SteadyClock {
    fn now_ns(&self) -> u64 {
        let elapsed = self.epoch.elapsed().as_nanos();
        elapsed.min(u128::from(u64::MAX)) as u64
    }
}

/// Deterministic monotonic clock for tests and simulations.
///
/// Uses interior mutability via [`AtomicU64`] so callers can hold a shared
/// reference while advancing time (matching C++ `ManualClock&` semantics).
#[derive(Debug)]
pub struct ManualClock {
    now_ns: AtomicU64,
}

impl ManualClock {
    #[must_use]
    pub const fn new(start_ns: u64) -> Self {
        Self {
            now_ns: AtomicU64::new(start_ns),
        }
    }

    pub fn advance_ns(&self, delta_ns: u64) {
        let mut current = self.now_ns.load(Ordering::Relaxed);
        loop {
            let next = current.saturating_add(delta_ns);
            match self.now_ns.compare_exchange_weak(
                current,
                next,
                Ordering::Relaxed,
                Ordering::Relaxed,
            ) {
                Ok(_) => break,
                Err(actual) => current = actual,
            }
        }
    }
}

impl Default for ManualClock {
    fn default() -> Self {
        Self::new(0)
    }
}

impl MonotonicClock for ManualClock {
    fn now_ns(&self) -> u64 {
        self.now_ns.load(Ordering::Relaxed)
    }
}
