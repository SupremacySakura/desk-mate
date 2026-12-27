use std::ffi::{c_int, c_void};

use deskmate_protocol::{IoResult, IoStatus};

use crate::{FdByteIo, FdByteIoStats};

#[repr(C)]
pub struct FdIoResult {
    status: u32,
    bytes: usize,
}

impl From<IoResult> for FdIoResult {
    fn from(result: IoResult) -> Self {
        let status = match result.status {
            IoStatus::Ok => 0,
            IoStatus::WouldBlock => 1,
            IoStatus::Closed => 2,
            IoStatus::Error => 3,
        };
        Self {
            status,
            bytes: result.bytes,
        }
    }
}

/// Synchronous USB accessory I/O, where the platform owns the descriptor.
/// The caller owns the handle and ensures one session worker performs reads,
/// writes, poll and reset. Wake and cancel may run on a separate thread.
#[repr(C)]
pub struct FdApi {
    pub create: extern "C" fn(c_int) -> *mut c_void,
    pub destroy: unsafe extern "C" fn(*mut c_void),
    pub read: unsafe extern "C" fn(*const c_void, *mut u8, usize) -> FdIoResult,
    pub write: unsafe extern "C" fn(*const c_void, *const u8, usize) -> FdIoResult,
    pub cancel: unsafe extern "C" fn(*const c_void),
    pub reset: unsafe extern "C" fn(*const c_void),
    pub wake: unsafe extern "C" fn(*const c_void),
    pub wake_fd: unsafe extern "C" fn(*const c_void) -> c_int,
    pub hung_up: unsafe extern "C" fn(*const c_void) -> bool,
    pub has_queued_read: unsafe extern "C" fn(*const c_void) -> bool,
    pub note_poll: unsafe extern "C" fn(*const c_void, u32),
    pub stats: unsafe extern "C" fn(*const c_void, *mut FdByteIoStats),
}

pub static FD_API: FdApi = FdApi {
    create,
    destroy,
    read,
    write,
    cancel,
    reset,
    wake,
    wake_fd,
    hung_up,
    has_queued_read,
    note_poll,
    stats,
};

extern "C" fn create(fd: c_int) -> *mut c_void {
    Box::into_raw(Box::new(FdByteIo::new(fd))).cast()
}

unsafe extern "C" fn destroy(handle: *mut c_void) {
    drop(unsafe { Box::from_raw(handle.cast::<FdByteIo>()) });
}

unsafe extern "C" fn read(handle: *const c_void, out: *mut u8, len: usize) -> FdIoResult {
    let out = if len == 0 {
        &mut []
    } else if out.is_null() || len > isize::MAX as usize {
        return IoResult::error().into();
    } else {
        unsafe { std::slice::from_raw_parts_mut(out, len) }
    };
    unsafe { &*handle.cast::<FdByteIo>() }
        .read_shared(out)
        .into()
}

unsafe extern "C" fn write(handle: *const c_void, src: *const u8, len: usize) -> FdIoResult {
    let src = if len == 0 {
        &[]
    } else if src.is_null() || len > isize::MAX as usize {
        return IoResult::error().into();
    } else {
        unsafe { std::slice::from_raw_parts(src, len) }
    };
    unsafe { &*handle.cast::<FdByteIo>() }
        .write_shared(src)
        .into()
}

unsafe extern "C" fn cancel(handle: *const c_void) {
    unsafe { &*handle.cast::<FdByteIo>() }.cancel_shared();
}

unsafe extern "C" fn reset(handle: *const c_void) {
    unsafe { &*handle.cast::<FdByteIo>() }.reset_io();
}

unsafe extern "C" fn wake(handle: *const c_void) {
    unsafe { &*handle.cast::<FdByteIo>() }.wake();
}

unsafe extern "C" fn wake_fd(handle: *const c_void) -> c_int {
    unsafe { &*handle.cast::<FdByteIo>() }.wake_fd()
}

unsafe extern "C" fn hung_up(handle: *const c_void) -> bool {
    unsafe { &*handle.cast::<FdByteIo>() }.hung_up()
}

unsafe extern "C" fn has_queued_read(handle: *const c_void) -> bool {
    unsafe { &*handle.cast::<FdByteIo>() }.has_queued_read()
}

unsafe extern "C" fn note_poll(handle: *const c_void, revents: u32) {
    unsafe { &*handle.cast::<FdByteIo>() }.note_poll(revents);
}

unsafe extern "C" fn stats(handle: *const c_void, out: *mut FdByteIoStats) {
    if !out.is_null() {
        unsafe { out.write((&*handle.cast::<FdByteIo>()).stats()) };
    }
}
