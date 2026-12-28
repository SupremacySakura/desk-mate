//! Borrowed POSIX accessory descriptor [`ByteIo`] implementation.
//!
//! Unifies `apps/android-client/app/src/main/cpp/accessory_io.cpp` and
//! `apps/harmonyos-client/entry/src/main/cpp/fd_byte_io.cpp` without any `libc`
//! crate dependency:
//! - Strictly **borrows** `accessory_fd` and **never calls `close(accessory_fd)`**.
//! - Every `read()` is gated on `poll(POLLIN)` (avoiding kernel drivers that
//!   ignore `O_NONBLOCK` and block inside `read()`).
//! - Wakeup & async-reader stop signals use Linux/Android/OHOS `eventfd`, falling
//!   back to a non-blocking `pipe()` on macOS / other POSIX hosts.
//! - Reports exact bytes accepted by the kernel on short `write()` calls.

use std::collections::VecDeque;
use std::ffi::{c_int, c_short, c_void};
use std::io::Error as IoError;
use std::sync::atomic::{AtomicBool, AtomicI32, AtomicU64, AtomicUsize, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use deskmate_protocol::{ByteIo, IoResult};

pub const MIN_READ_SIZE: usize = 1024;
pub const DEFAULT_READ_SIZE: usize = 16 * 1024;
pub const MAX_RX_BUFFERED_BYTES: usize = 4 * 1024 * 1024;
pub const READER_POLL_TIMEOUT_MS: c_int = 50;
pub const READER_STOP_TIMEOUT: Duration = Duration::from_millis(120);
const READER_FALSE_POLLIN_BACKOFF_MS: c_int = 2;

pub const POLLIN: c_short = 0x0001;
pub const POLLERR: c_short = 0x0008;
pub const POLLHUP: c_short = 0x0010;
pub const POLLNVAL: c_short = 0x0020;

#[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
const F_SETFD: c_int = 2;
const F_GETFL: c_int = 3;
const F_SETFL: c_int = 4;
#[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
const FD_CLOEXEC: c_int = 1;

const EINTR: i32 = 4;
const EIO: i32 = 5;
const EBADF: i32 = 9;
const ENODEV: i32 = 19;
const EINVAL: i32 = 22;
const EPIPE: i32 = 32;

#[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
const HAS_EVENTFD: bool = true;
#[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
const HAS_EVENTFD: bool = false;

#[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
const O_NONBLOCK: c_int = 0o0004000;
#[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
const O_NONBLOCK: c_int = 0x0004;

#[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
const EAGAIN: i32 = 11;
#[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
const EAGAIN: i32 = 35;

#[cfg(all(
    any(target_os = "linux", target_env = "ohos"),
    not(target_os = "android")
))]
type NfdsT = std::ffi::c_ulong;
#[cfg(any(
    target_os = "android",
    not(any(target_os = "linux", target_env = "ohos"))
))]
type NfdsT = std::ffi::c_uint;

#[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
const EFD_NONBLOCK: c_int = 0o0004000;
#[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
const EFD_CLOEXEC: c_int = 0o2000000;

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct PollFd {
    pub fd: c_int,
    pub events: c_short,
    pub revents: c_short,
}

extern "C" {
    fn poll(fds: *mut PollFd, nfds: NfdsT, timeout: c_int) -> c_int;
    fn read(fd: c_int, buf: *mut c_void, count: usize) -> isize;
    fn write(fd: c_int, buf: *const c_void, count: usize) -> isize;
    #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
    fn pipe(fds: *mut c_int) -> c_int;
    fn fcntl(fd: c_int, cmd: c_int, ...) -> c_int;
    fn close(fd: c_int) -> c_int;
    #[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
    fn eventfd(initval: std::ffi::c_uint, flags: c_int) -> c_int;
}

#[inline]
fn last_errno() -> i32 {
    IoError::last_os_error().raw_os_error().unwrap_or(0)
}

#[inline]
fn is_would_block(err: i32) -> bool {
    err == EAGAIN
}

fn close_owned_fd(fd: &mut c_int) {
    if *fd >= 0 {
        // SAFETY: Only called on self-created eventfd/pipe descriptors, never the borrowed accessory_fd.
        unsafe {
            let _ = close(*fd);
        }
        *fd = -1;
    }
}

fn set_nonblock(fd: c_int) -> Result<(), i32> {
    // SAFETY: Standard POSIX fcntl F_GETFL/F_SETFL.
    unsafe {
        let flags = fcntl(fd, F_GETFL, 0 as c_int);
        if flags < 0 {
            return Err(last_errno());
        }
        if fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0 {
            return Err(last_errno());
        }
    }
    Ok(())
}

fn write_signal_fd(fd: c_int) {
    if fd >= 0 {
        let value: u64 = 1;
        let bytes = value.to_ne_bytes();
        // SAFETY: Valid stack buffer of 8 bytes and valid signal fd.
        unsafe {
            let _ = write(fd, bytes.as_ptr().cast::<c_void>(), bytes.len());
        }
    }
}

fn create_signal_pair() -> (c_int, c_int) {
    #[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
    {
        // SAFETY: Standard Linux/Android/OHOS eventfd syscall.
        let fd = unsafe { eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC) };
        (fd, -1)
    }
    #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
    {
        let mut fds = [-1 as c_int; 2];
        // SAFETY: `fds` points to 2 writable `c_int` slots.
        if unsafe { pipe(fds.as_mut_ptr()) } == 0 {
            for &fd in &fds {
                let _ = set_nonblock(fd);
                unsafe {
                    let _ = fcntl(fd, F_SETFD, FD_CLOEXEC);
                }
            }
            (fds[0], fds[1])
        } else {
            (-1, -1)
        }
    }
}

fn drain_signal_fd(fd: c_int) {
    if fd < 0 {
        return;
    }
    if HAS_EVENTFD {
        let mut buf = [0u8; 8];
        // SAFETY: Valid 8-byte buffer and non-blocking eventfd.
        while unsafe { read(fd, buf.as_mut_ptr().cast::<c_void>(), buf.len()) } > 0 {}
    } else {
        let mut scratch = [0u8; 64];
        // SAFETY: Valid 64-byte buffer and non-blocking pipe.
        while unsafe { read(fd, scratch.as_mut_ptr().cast::<c_void>(), scratch.len()) } > 0 {}
    }
}

/// Public wrapper around POSIX `poll(2)` so callers/tests do not need `libc`.
pub fn poll_fds(fds: &mut [PollFd], timeout_ms: c_int) -> c_int {
    // SAFETY: Caller provides a valid mutable slice of `PollFd`.
    unsafe { poll(fds.as_mut_ptr(), fds.len() as NfdsT, timeout_ms) }
}

/// Combined statistics from HarmonyOS `FdByteIo` and Android `AccessoryIo`.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct FdByteIoStats {
    pub reads: u64,
    pub bytes_read: u64,
    pub zero_reads: u64,
    pub read_would_block: u64,
    pub read_errors: u64,
    pub einval_shrinks: u64,
    pub read_gated: u64,
    pub bytes_written: u64,
    pub write_would_block: u64,
    pub write_partials: u64,
    pub write_errors: u64,
    pub poll_hangups: u64,
    pub poll_wakeups: u64,
    pub read_buffer_bytes: usize,
    pub pending_write_bytes: usize,
    pub last_read_errno: i32,
    pub last_write_errno: i32,
    pub last_poll_revents: u32,
}

struct SyncStaging {
    buffer: Vec<u8>,
    offset: usize,
    length: usize,
    pending_write_bytes: usize,
    last_error: String,
    stats: FdByteIoStats,
}

struct RxQueueState {
    queue: VecDeque<Vec<u8>>,
    head_offset: usize,
    buffered_bytes: usize,
    fatal_error: bool,
}

struct SharedState {
    descriptor: c_int,
    wake_fd: c_int,
    wake_write_fd: c_int,
    reader_stop_fd: c_int,
    reader_stop_write_fd: c_int,
    read_size: AtomicUsize,
    read_permits: AtomicI32,
    cancelled: AtomicBool,
    external_cancel: Option<Arc<AtomicBool>>,
    hung_up: AtomicBool,
    async_reader: AtomicBool,
    stop_reader: AtomicBool,
    reader_exited: AtomicBool,
    bytes_read_async: AtomicU64,
    read_would_block_async: AtomicU64,
    read_errors_async: AtomicU64,
    sync: Mutex<SyncStaging>,
    rx_mutex: Mutex<RxQueueState>,
    rx_cv: Condvar,
    reader_done: (Mutex<bool>, Condvar),
    reader_thread: Mutex<Option<JoinHandle<()>>>,
}

struct ReaderDoneGuard(Arc<SharedState>);

impl Drop for ReaderDoneGuard {
    fn drop(&mut self) {
        self.0.reader_exited.store(true, Ordering::Release);
        let (lock, cv) = &self.0.reader_done;
        let mut done = lock.lock().unwrap_or_else(|e| e.into_inner());
        *done = true;
        cv.notify_all();
    }
}

impl Drop for SharedState {
    fn drop(&mut self) {
        // Signal descriptors are closed only once BOTH FdByteIo/SharedFdByteIo
        // AND any detached reader thread have dropped their Arc<SharedState>.
        // The borrowed `self.descriptor` (accessory_fd) is NEVER closed here.
        let mut wake_fd = self.wake_fd;
        let mut wake_write_fd = self.wake_write_fd;
        let mut stop_fd = self.reader_stop_fd;
        let mut stop_write_fd = self.reader_stop_write_fd;
        close_owned_fd(&mut wake_fd);
        close_owned_fd(&mut wake_write_fd);
        close_owned_fd(&mut stop_fd);
        close_owned_fd(&mut stop_write_fd);
    }
}

impl SharedState {
    fn new(descriptor: c_int, external_cancel: Option<Arc<AtomicBool>>) -> Arc<Self> {
        let mut init_error = String::new();
        if descriptor >= 0 {
            if let Err(err) = set_nonblock(descriptor) {
                init_error = format!("F_GETFL/F_SETFL O_NONBLOCK failed: errno={err}");
            }
        }
        let (wake_fd, wake_write_fd) = create_signal_pair();
        let (reader_stop_fd, reader_stop_write_fd) = create_signal_pair();
        let stats = FdByteIoStats {
            read_buffer_bytes: DEFAULT_READ_SIZE,
            ..Default::default()
        };
        Arc::new(Self {
            descriptor,
            wake_fd,
            wake_write_fd,
            reader_stop_fd,
            reader_stop_write_fd,
            read_size: AtomicUsize::new(DEFAULT_READ_SIZE),
            read_permits: AtomicI32::new(0),
            cancelled: AtomicBool::new(false),
            external_cancel,
            hung_up: AtomicBool::new(false),
            async_reader: AtomicBool::new(false),
            stop_reader: AtomicBool::new(false),
            reader_exited: AtomicBool::new(true),
            bytes_read_async: AtomicU64::new(0),
            read_would_block_async: AtomicU64::new(0),
            read_errors_async: AtomicU64::new(0),
            sync: Mutex::new(SyncStaging {
                buffer: vec![0u8; DEFAULT_READ_SIZE],
                offset: 0,
                length: 0,
                pending_write_bytes: 0,
                last_error: init_error,
                stats,
            }),
            rx_mutex: Mutex::new(RxQueueState {
                queue: VecDeque::new(),
                head_offset: 0,
                buffered_bytes: 0,
                fatal_error: false,
            }),
            rx_cv: Condvar::new(),
            reader_done: (Mutex::new(true), Condvar::new()),
            reader_thread: Mutex::new(None),
        })
    }

    #[inline]
    fn is_cancelled(&self) -> bool {
        self.cancelled.load(Ordering::Acquire)
            || self
                .external_cancel
                .as_ref()
                .is_some_and(|c| c.load(Ordering::Acquire))
    }

    fn wake(&self) {
        let target = if HAS_EVENTFD {
            self.wake_fd
        } else {
            self.wake_write_fd
        };
        write_signal_fd(target);
    }

    fn drain_wake(&self) {
        drain_signal_fd(self.wake_fd);
    }

    fn signal_reader_stop(&self) {
        let target = if HAS_EVENTFD {
            self.reader_stop_fd
        } else {
            self.reader_stop_write_fd
        };
        write_signal_fd(target);
    }

    /// Backs off briefly on `reader_stop_fd` to avoid 100% CPU spinning on
    /// drivers that falsely report `POLLIN` before returning `EAGAIN` or `0`.
    /// Returns `true` when the reader should exit.
    fn backoff_on_stop_fd(&self, timeout_ms: c_int) -> bool {
        if self.stop_reader.load(Ordering::Acquire) || self.is_cancelled() {
            return true;
        }
        if self.reader_stop_fd >= 0 {
            let mut stop_pfd = [PollFd {
                fd: self.reader_stop_fd,
                events: POLLIN,
                revents: 0,
            }];
            let pr = poll_fds(&mut stop_pfd, timeout_ms);
            if pr > 0 && (stop_pfd[0].revents & POLLIN) != 0 {
                drain_signal_fd(self.reader_stop_fd);
            }
        } else {
            thread::sleep(Duration::from_millis(timeout_ms.max(1) as u64));
        }
        self.stop_reader.load(Ordering::Acquire) || self.is_cancelled()
    }

    fn join_reader_if_any(&self) {
        if let Some(handle) = self
            .reader_thread
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .take()
        {
            let _ = handle.join();
        }
    }

    fn wait_reader_done(&self, timeout: Duration) -> bool {
        let (lock, cv) = &self.reader_done;
        let deadline = Instant::now() + timeout;
        let mut done = lock.lock().unwrap_or_else(|e| e.into_inner());
        while !*done {
            let now = Instant::now();
            if now >= deadline {
                return false;
            }
            let (next, _) = cv
                .wait_timeout(done, deadline - now)
                .unwrap_or_else(|e| e.into_inner());
            done = next;
        }
        true
    }

    fn start_async_reader(self: &Arc<Self>) {
        if self.descriptor < 0 {
            return;
        }
        let (lock, _) = &self.reader_done;
        let mut done = lock.lock().unwrap_or_else(|e| e.into_inner());
        if self.async_reader.load(Ordering::Acquire) {
            if *done {
                drop(done);
                self.join_reader_if_any();
                done = lock.lock().unwrap_or_else(|e| e.into_inner());
            } else {
                return;
            }
        }
        if !*done {
            // A previous reader is still blocked in kernel read() on this fd;
            // reuse it so we never spawn a duplicate reader that steals bytes.
            drain_signal_fd(self.reader_stop_fd);
            self.stop_reader.store(false, Ordering::Release);
            self.reader_exited.store(false, Ordering::Release);
            self.async_reader.store(true, Ordering::Release);
            return;
        }
        if let Some(handle) = self
            .reader_thread
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .take()
        {
            drop(done);
            let _ = handle.join();
            done = lock.lock().unwrap_or_else(|e| e.into_inner());
            if !*done || self.async_reader.load(Ordering::Acquire) {
                return;
            }
        }
        drain_signal_fd(self.reader_stop_fd);
        self.stop_reader.store(false, Ordering::Release);
        self.reader_exited.store(false, Ordering::Release);
        *done = false;
        self.async_reader.store(true, Ordering::Release);
        let shared = Arc::clone(self);
        match thread::Builder::new()
            .name("dm-fd-reader".to_owned())
            .spawn(move || shared.reader_loop())
        {
            Ok(handle) => {
                *self.reader_thread.lock().unwrap_or_else(|e| e.into_inner()) = Some(handle);
            }
            Err(_) => {
                *done = true;
                self.reader_exited.store(true, Ordering::Release);
                self.async_reader.store(false, Ordering::Release);
            }
        }
    }

    fn pause_or_stop_reader(&self, timeout: Duration) -> bool {
        self.stop_reader.store(true, Ordering::Release);
        self.cancelled.store(true, Ordering::Release);
        self.signal_reader_stop();
        self.rx_cv.notify_all();
        let finished = self.wait_reader_done(timeout);
        if finished {
            self.join_reader_if_any();
            self.async_reader.store(false, Ordering::Release);
            true
        } else {
            false
        }
    }

    fn stop_async_reader(&self) {
        if self.pause_or_stop_reader(READER_STOP_TIMEOUT) {
            return;
        }
        // Reader is still blocked inside a kernel syscall; detach it to a
        // background reaper so stop()/Drop never deadlocks. `SharedState::Drop`
        // keeps the owned wake/stop descriptors valid until it exits.
        self.async_reader.store(false, Ordering::Release);
        if let Some(handle) = self
            .reader_thread
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .take()
        {
            let _ = thread::Builder::new()
                .name("dm-fd-reader-reap".to_owned())
                .spawn(move || {
                    let _ = handle.join();
                });
        }
    }

    fn reader_loop(self: Arc<Self>) {
        let _done_guard = ReaderDoneGuard(Arc::clone(&self));
        let mut buffer = vec![0u8; self.read_size.load(Ordering::Relaxed)];

        while !self.stop_reader.load(Ordering::Acquire) && !self.is_cancelled() {
            {
                let mut rx = self.rx_mutex.lock().unwrap_or_else(|e| e.into_inner());
                while !self.stop_reader.load(Ordering::Acquire)
                    && !self.is_cancelled()
                    && rx.buffered_bytes >= MAX_RX_BUFFERED_BYTES
                {
                    rx = self.rx_cv.wait(rx).unwrap_or_else(|e| e.into_inner());
                }
                if self.stop_reader.load(Ordering::Acquire) || self.is_cancelled() {
                    break;
                }
            }

            let attempt = self.read_size.load(Ordering::Relaxed);
            if buffer.len() != attempt {
                buffer.resize(attempt, 0);
            }

            let mut fds = [
                PollFd {
                    fd: self.descriptor,
                    events: POLLIN,
                    revents: 0,
                },
                PollFd {
                    fd: self.reader_stop_fd,
                    events: POLLIN,
                    revents: 0,
                },
            ];
            let nfds = if self.reader_stop_fd >= 0 { 2 } else { 1 };
            let pr = poll_fds(&mut fds[..nfds], READER_POLL_TIMEOUT_MS);
            if nfds == 2 && (fds[1].revents & POLLIN) != 0 {
                drain_signal_fd(self.reader_stop_fd);
            }
            if self.stop_reader.load(Ordering::Acquire) || self.is_cancelled() {
                break;
            }
            if pr < 0 {
                let err = last_errno();
                if err == EINTR {
                    continue;
                }
                self.read_errors_async.fetch_add(1, Ordering::Relaxed);
                {
                    let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
                    sync.stats.read_errors += 1;
                    sync.stats.last_read_errno = err;
                    sync.last_error = format!("async poll failed errno={err}");
                }
                {
                    let mut rx = self.rx_mutex.lock().unwrap_or_else(|e| e.into_inner());
                    rx.fatal_error = true;
                }
                self.wake();
                break;
            }
            if pr == 0 {
                continue;
            }
            let hup_mask = POLLHUP | POLLERR | POLLNVAL;
            if (fds[0].revents & hup_mask) != 0 && (fds[0].revents & POLLIN) == 0 {
                self.hung_up.store(true, Ordering::Release);
                self.wake();
                break;
            }
            if (fds[0].revents & POLLIN) == 0 {
                continue;
            }
            if self.stop_reader.load(Ordering::Acquire) || self.is_cancelled() {
                break;
            }

            // SAFETY: `buffer` has length `attempt` and `descriptor` is borrowed
            // for the session lifetime. Signal fds remain open via Arc<SharedState>.
            let bytes = unsafe {
                read(
                    self.descriptor,
                    buffer.as_mut_ptr().cast::<c_void>(),
                    attempt,
                )
            };
            if self.stop_reader.load(Ordering::Acquire) || self.is_cancelled() {
                break;
            }
            if bytes > 0 {
                let count = bytes as usize;
                self.bytes_read_async
                    .fetch_add(count as u64, Ordering::Relaxed);
                let chunk = buffer[..count].to_vec();
                {
                    let mut rx = self.rx_mutex.lock().unwrap_or_else(|e| e.into_inner());
                    rx.buffered_bytes += count;
                    rx.queue.push_back(chunk);
                }
                self.wake();
                continue;
            }
            if bytes == 0 {
                if (fds[0].revents & hup_mask) != 0 {
                    self.hung_up.store(true, Ordering::Release);
                    self.wake();
                    break;
                }
                if self.backoff_on_stop_fd(READER_FALSE_POLLIN_BACKOFF_MS) {
                    break;
                }
                continue;
            }

            let err = last_errno();
            if is_would_block(err) {
                self.read_would_block_async.fetch_add(1, Ordering::Relaxed);
                if self.backoff_on_stop_fd(READER_FALSE_POLLIN_BACKOFF_MS) {
                    break;
                }
                continue;
            }
            if err == EINTR {
                if self.stop_reader.load(Ordering::Acquire) || self.is_cancelled() {
                    break;
                }
                continue;
            }
            if err == EINVAL && attempt > MIN_READ_SIZE {
                let next = MIN_READ_SIZE.max(attempt / 2);
                self.read_size.store(next, Ordering::Release);
                let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
                sync.stats.einval_shrinks += 1;
                sync.stats.read_buffer_bytes = next;
                continue;
            }
            if matches!(err, EIO | ENODEV | EPIPE | EBADF) {
                self.hung_up.store(true, Ordering::Release);
            }
            self.read_errors_async.fetch_add(1, Ordering::Relaxed);
            {
                let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
                sync.stats.read_errors += 1;
                sync.stats.last_read_errno = err;
                sync.last_error = format!("async read failed errno={err}");
            }
            {
                let mut rx = self.rx_mutex.lock().unwrap_or_else(|e| e.into_inner());
                rx.fatal_error = true;
            }
            self.wake();
            break;
        }
    }

    fn reset_io(&self) {
        self.cancelled.store(false, Ordering::Release);
        self.read_permits.store(0, Ordering::Release);
        {
            let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
            sync.offset = 0;
            sync.length = 0;
            sync.pending_write_bytes = 0;
            sync.stats.pending_write_bytes = 0;
        }
        {
            let mut rx = self.rx_mutex.lock().unwrap_or_else(|e| e.into_inner());
            rx.queue.clear();
            rx.head_offset = 0;
            rx.buffered_bytes = 0;
            rx.fatal_error = false;
        }
        self.rx_cv.notify_all();
    }

    fn async_reader_active(&self) -> bool {
        self.async_reader.load(Ordering::Acquire)
    }

    fn has_queued_read(&self) -> bool {
        if !self.async_reader.load(Ordering::Acquire) {
            let sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
            return sync.offset < sync.length;
        }
        let rx = self.rx_mutex.lock().unwrap_or_else(|e| e.into_inner());
        !rx.queue.is_empty()
    }

    fn note_poll(&self, revents: u32) {
        let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
        if !self.async_reader.load(Ordering::Acquire)
            && (revents & POLLIN as u32) != 0
            && sync.offset == sync.length
        {
            self.read_permits.store(1, Ordering::Release);
        }
        sync.stats.last_poll_revents = revents;
        let hup_mask = (POLLHUP | POLLERR | POLLNVAL) as u32;
        if (revents & hup_mask) != 0 {
            sync.stats.poll_hangups += 1;
            self.hung_up.store(true, Ordering::Release);
        }
    }

    fn stats(&self) -> FdByteIoStats {
        let sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
        let mut copy = sync.stats;
        copy.bytes_read += self.bytes_read_async.load(Ordering::Relaxed);
        copy.read_would_block += self.read_would_block_async.load(Ordering::Relaxed);
        copy.pending_write_bytes = sync.pending_write_bytes;
        copy.read_buffer_bytes = self.read_size.load(Ordering::Relaxed);
        copy
    }

    fn last_error(&self) -> String {
        let sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
        sync.last_error.clone()
    }

    fn read_shared(&self, destination: &mut [u8]) -> IoResult {
        if self.descriptor < 0 || self.is_cancelled() {
            return IoResult::closed();
        }
        if destination.is_empty() {
            return IoResult::would_block();
        }

        if self.async_reader.load(Ordering::Acquire) {
            let mut copied = 0usize;
            let notify_reader: bool;
            let mut fatal = false;
            let mut hung = false;
            {
                let mut rx = self.rx_mutex.lock().unwrap_or_else(|e| e.into_inner());
                while copied < destination.len() {
                    let (front_len, take) = {
                        let Some(front) = rx.queue.front() else {
                            break;
                        };
                        let avail = front.len() - rx.head_offset;
                        let take = (destination.len() - copied).min(avail);
                        destination[copied..copied + take]
                            .copy_from_slice(&front[rx.head_offset..rx.head_offset + take]);
                        (front.len(), take)
                    };
                    copied += take;
                    rx.head_offset += take;
                    rx.buffered_bytes -= take;
                    if rx.head_offset >= front_len {
                        let _ = rx.queue.pop_front();
                        rx.head_offset = 0;
                    }
                }
                notify_reader = copied > 0 && rx.buffered_bytes < MAX_RX_BUFFERED_BYTES;
                if copied == 0 {
                    fatal = rx.fatal_error;
                    hung = self.hung_up.load(Ordering::Acquire);
                }
            }
            if notify_reader {
                self.rx_cv.notify_one();
            }
            if copied > 0 {
                return IoResult::ok(copied);
            }
            if fatal || hung {
                return if hung {
                    IoResult::closed()
                } else {
                    IoResult::error()
                };
            }
            self.read_would_block_async.fetch_add(1, Ordering::Relaxed);
            return IoResult::would_block();
        }

        if self.is_cancelled() {
            return IoResult::closed();
        }

        // Serve any bytes left over from an earlier full-size kernel read first.
        {
            let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
            if sync.offset < sync.length {
                let avail = sync.length - sync.offset;
                let take = avail.min(destination.len());
                let off = sync.offset;
                destination[..take].copy_from_slice(&sync.buffer[off..off + take]);
                sync.offset += take;
                if sync.offset == sync.length {
                    sync.offset = 0;
                    sync.length = 0;
                }
                return IoResult::ok(take);
            }
        }

        if self.read_permits.load(Ordering::Acquire) <= 0 {
            if self.hung_up.load(Ordering::Acquire) {
                return IoResult::closed();
            }
            let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
            sync.stats.read_gated += 1;
            sync.stats.read_would_block += 1;
            return IoResult::would_block();
        }

        self.read_permits.fetch_sub(1, Ordering::AcqRel);

        loop {
            if self.is_cancelled() {
                return IoResult::closed();
            }
            let attempt = self.read_size.load(Ordering::Relaxed);
            let direct = destination.len() >= attempt;
            let (bytes, staged_take) = if direct {
                // SAFETY: `destination` is valid for `attempt` bytes.
                let n = unsafe {
                    read(
                        self.descriptor,
                        destination.as_mut_ptr().cast::<c_void>(),
                        attempt,
                    )
                };
                (n, None)
            } else {
                // Take the staging buffer out so the `sync` mutex is never held
                // across the `read()` syscall (a kernel driver may ignore O_NONBLOCK).
                let mut local = {
                    let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
                    std::mem::take(&mut sync.buffer)
                };
                if local.len() != attempt {
                    local.resize(attempt, 0);
                }
                // SAFETY: `local` has length `attempt`.
                let n = unsafe {
                    read(
                        self.descriptor,
                        local.as_mut_ptr().cast::<c_void>(),
                        attempt,
                    )
                };
                let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
                let take = if n > 0 {
                    let count = n as usize;
                    sync.length = count;
                    let take = count.min(destination.len());
                    destination[..take].copy_from_slice(&local[..take]);
                    sync.offset = take;
                    if sync.offset == sync.length {
                        sync.offset = 0;
                        sync.length = 0;
                    }
                    sync.stats.reads += 1;
                    sync.stats.bytes_read += count as u64;
                    Some(take)
                } else {
                    sync.offset = 0;
                    sync.length = 0;
                    None
                };
                if sync.buffer.capacity() < local.capacity() {
                    sync.buffer = local;
                }
                (n, take)
            };

            if let Some(take) = staged_take {
                return IoResult::ok(take);
            }

            if bytes > 0 {
                let count = bytes as usize;
                let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
                sync.stats.reads += 1;
                sync.stats.bytes_read += count as u64;
                return IoResult::ok(count);
            }

            if bytes == 0 {
                if self.hung_up.load(Ordering::Acquire) {
                    return IoResult::closed();
                }
                let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
                sync.stats.zero_reads += 1;
                sync.stats.read_would_block += 1;
                return IoResult::would_block();
            }

            let err = last_errno();
            {
                let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
                sync.stats.last_read_errno = err;
            }
            if is_would_block(err) {
                let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
                sync.stats.read_would_block += 1;
                return IoResult::would_block();
            }
            if err == EINTR {
                if self.is_cancelled() {
                    return IoResult::closed();
                }
                continue;
            }
            if err == EINVAL && attempt > MIN_READ_SIZE {
                let next = MIN_READ_SIZE.max(attempt / 2);
                self.read_size.store(next, Ordering::Release);
                let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
                sync.buffer.resize(next, 0);
                sync.stats.einval_shrinks += 1;
                sync.stats.read_buffer_bytes = next;
                continue;
            }
            if matches!(err, EIO | ENODEV | EPIPE | EBADF) {
                self.hung_up.store(true, Ordering::Release);
            }
            let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
            sync.stats.read_errors += 1;
            sync.last_error = format!("read failed errno={err}");
            return IoResult::error();
        }
    }

    fn write_shared(&self, source: &[u8]) -> IoResult {
        if self.descriptor < 0 || self.is_cancelled() {
            return IoResult::closed();
        }
        if source.is_empty() {
            return IoResult::ok(0);
        }

        // SAFETY: `source` is a valid byte slice of length `source.len()`.
        let bytes = unsafe {
            write(
                self.descriptor,
                source.as_ptr().cast::<c_void>(),
                source.len(),
            )
        };
        if bytes > 0 {
            let written = bytes as usize;
            let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
            sync.stats.bytes_written += written as u64;
            if written < source.len() {
                sync.stats.write_partials += 1;
            }
            sync.pending_write_bytes = source.len() - written;
            sync.stats.pending_write_bytes = sync.pending_write_bytes;
            return IoResult::ok(written);
        }
        if bytes < 0 {
            let err = last_errno();
            let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
            sync.stats.last_write_errno = err;
            if is_would_block(err) || err == EINTR {
                sync.stats.write_would_block += 1;
                sync.pending_write_bytes = source.len();
                sync.stats.pending_write_bytes = source.len();
                return IoResult::would_block();
            }
            if matches!(err, EIO | ENODEV | EPIPE | EBADF) {
                self.hung_up.store(true, Ordering::Release);
            }
            sync.stats.write_errors += 1;
            sync.last_error = format!("write failed errno={err}");
            return IoResult::error();
        }
        let mut sync = self.sync.lock().unwrap_or_else(|e| e.into_inner());
        sync.pending_write_bytes = source.len();
        sync.stats.pending_write_bytes = source.len();
        sync.stats.write_would_block += 1;
        IoResult::would_block()
    }

    fn cancel_shared(&self) {
        self.cancelled.store(true, Ordering::Release);
        self.rx_cv.notify_all();
        self.wake();
    }
}

/// Borrowed accessory fd [`ByteIo`] supporting both default synchronous
/// `poll(POLLIN)`-gated reads and optional async reader mode.
///
/// **Never calls `close()` on the borrowed `descriptor`.**
pub struct FdByteIo {
    shared: Arc<SharedState>,
}

impl FdByteIo {
    #[must_use]
    pub fn new(descriptor: c_int) -> Self {
        Self {
            shared: SharedState::new(descriptor, None),
        }
    }

    #[must_use]
    pub fn new_with_cancel(descriptor: c_int, cancel: Arc<AtomicBool>) -> Self {
        Self {
            shared: SharedState::new(descriptor, Some(cancel)),
        }
    }

    pub fn start_async_reader(&mut self) {
        self.shared.start_async_reader();
    }

    pub fn stop_async_reader(&mut self) {
        self.shared.stop_async_reader();
    }

    #[must_use]
    pub fn async_reader_active(&self) -> bool {
        self.shared.async_reader_active()
    }

    #[must_use]
    pub fn has_queued_read(&self) -> bool {
        self.shared.has_queued_read()
    }

    pub fn reset_for_new_session(&mut self) {
        self.reset_io();
        if self.shared.async_reader.load(Ordering::Acquire)
            && self.shared.reader_exited.load(Ordering::Acquire)
            && !self.shared.stop_reader.load(Ordering::Acquire)
            && !self.shared.hung_up.load(Ordering::Acquire)
            && self.shared.descriptor >= 0
        {
            self.shared.start_async_reader();
        }
    }

    pub(crate) fn reset_io(&self) {
        self.shared.reset_io();
    }

    pub fn wake(&self) {
        self.shared.wake();
    }

    pub fn drain_wake(&self) {
        self.shared.drain_wake();
    }

    pub fn note_wakeup(&self) {
        let mut sync = self.shared.sync.lock().unwrap_or_else(|e| e.into_inner());
        sync.stats.poll_wakeups += 1;
    }

    /// Authorizes at most one message read when `POLLIN` is reported and staging is empty.
    pub fn note_poll(&self, revents: u32) {
        self.shared.note_poll(revents);
    }

    /// Alias matching HarmonyOS `FdByteIo::note_poll_revents`.
    pub fn note_poll_revents(&self, revents: u32) {
        self.note_poll(revents);
    }

    #[must_use]
    pub fn valid(&self) -> bool {
        self.shared.descriptor >= 0
    }

    #[must_use]
    pub fn hung_up(&self) -> bool {
        self.shared.hung_up.load(Ordering::Acquire)
    }

    #[must_use]
    pub fn wake_fd(&self) -> c_int {
        self.shared.wake_fd
    }

    #[must_use]
    pub fn descriptor(&self) -> c_int {
        self.shared.descriptor
    }

    #[must_use]
    pub fn stats(&self) -> FdByteIoStats {
        self.shared.stats()
    }

    #[must_use]
    pub fn last_error(&self) -> String {
        self.shared.last_error()
    }
}

impl Drop for FdByteIo {
    fn drop(&mut self) {
        self.stop_async_reader();
    }
}

impl FdByteIo {
    pub(crate) fn read_shared(&self, destination: &mut [u8]) -> IoResult {
        self.shared.read_shared(destination)
    }

    pub(crate) fn write_shared(&self, source: &[u8]) -> IoResult {
        self.shared.write_shared(source)
    }

    pub(crate) fn cancel_shared(&self) {
        self.shared.cancel_shared();
    }
}

impl ByteIo for FdByteIo {
    fn read(&mut self, destination: &mut [u8]) -> IoResult {
        self.read_shared(destination)
    }

    fn write(&mut self, source: &[u8]) -> IoResult {
        self.write_shared(source)
    }

    fn cancel(&mut self) {
        self.cancel_shared();
    }
}

/// Session-reusable handle sharing a single async reader thread across rebuilds
/// and disconnected-hold cycles on the same borrowed descriptor.
///
/// Unlike [`FdByteIo`], dropping a single session's `SharedFdByteIo` handle does
/// **not** tear down the async reader; the owning [`SharedFdSessionGuard`] (or
/// explicit `stop_async_reader()`) performs bounded teardown on worker exit.
#[derive(Clone)]
pub(crate) struct SharedFdByteIo {
    shared: Arc<SharedState>,
}

impl SharedFdByteIo {
    pub(crate) fn new_with_cancel(descriptor: c_int, cancel: Arc<AtomicBool>) -> Self {
        Self {
            shared: SharedState::new(descriptor, Some(cancel)),
        }
    }

    pub(crate) fn start_async_reader(&mut self) {
        self.shared.start_async_reader();
    }

    pub(crate) fn pause_or_stop_reader(&self, timeout: Duration) -> bool {
        self.shared.pause_or_stop_reader(timeout)
    }

    pub(crate) fn stop_async_reader(&self) {
        self.shared.stop_async_reader();
    }

    pub(crate) fn reset_for_new_session(&self) {
        self.shared.reset_io();
        self.shared.drain_wake();
        let (lock, _) = &self.shared.reader_done;
        let done = lock.lock().unwrap_or_else(|e| e.into_inner());
        if *done {
            drop(done);
            self.shared.join_reader_if_any();
            drain_signal_fd(self.shared.reader_stop_fd);
            self.shared.stop_reader.store(false, Ordering::Release);
            self.shared.async_reader.store(false, Ordering::Release);
        } else {
            // Keep the still-blocked reader alive and re-enable delivery for the
            // rebuilt session so it does not drop the host's next PREPARE frame.
            drain_signal_fd(self.shared.reader_stop_fd);
            self.shared.stop_reader.store(false, Ordering::Release);
            self.shared.reader_exited.store(false, Ordering::Release);
            self.shared.async_reader.store(true, Ordering::Release);
        }
    }

    pub(crate) fn async_reader_active(&self) -> bool {
        self.shared.async_reader_active()
    }

    pub(crate) fn has_queued_read(&self) -> bool {
        self.shared.has_queued_read()
    }

    pub(crate) fn drain_wake(&self) {
        self.shared.drain_wake();
    }

    pub(crate) fn wake_fd(&self) -> c_int {
        self.shared.wake_fd
    }

    pub(crate) fn hung_up(&self) -> bool {
        self.shared.hung_up.load(Ordering::Acquire)
    }

    pub(crate) fn note_poll(&self, revents: u32) {
        self.shared.note_poll(revents);
    }

    pub(crate) fn stats(&self) -> FdByteIoStats {
        self.shared.stats()
    }

    pub(crate) fn last_error(&self) -> String {
        self.shared.last_error()
    }

    #[cfg(test)]
    pub(crate) fn set_last_error_for_test(&self, err: String) {
        let mut sync = self.shared.sync.lock().unwrap_or_else(|e| e.into_inner());
        sync.last_error = err;
    }
}

impl ByteIo for SharedFdByteIo {
    fn read(&mut self, destination: &mut [u8]) -> IoResult {
        self.shared.read_shared(destination)
    }

    fn write(&mut self, source: &[u8]) -> IoResult {
        self.shared.write_shared(source)
    }

    fn cancel(&mut self) {
        self.shared.cancel_shared();
    }
}
