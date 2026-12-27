use std::ffi::c_void;

use crate::PcmCallback;

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct MicState {
    pub sample_rate_hz: u32,
    pub channels: u8,
    pub open: bool,
    pub aec_ns_enabled: bool,
    pub muted: bool,
    pub needs_reopen: bool,
    pub rms_level: f32,
}

pub type MicPcmCallbackFn = unsafe extern "C" fn(
    user_data: *mut c_void,
    pcm: *const u8,
    byte_count: usize,
    sample_rate_hz: u32,
    channels: u8,
);

pub trait NativeMicCapturer: Default {
    fn open_mic(
        &mut self,
        sample_rate_hz: u32,
        channels: u8,
        aec_ns_enabled: bool,
        callback: PcmCallback,
    ) -> bool;
    fn close_mic(&mut self);
    fn set_muted(&self, muted: bool);
    fn state(&self) -> MicState;
}

/// Platform-published versioned C-ABI table for native low-latency microphone capture.
/// The caller owns the opaque handle and serializes lifecycle calls (`open`/`close`/`destroy`).
/// `callback` is invoked on the real-time audio thread with zero heap allocations and no locks.
#[repr(C)]
pub struct MicApi {
    pub create: extern "C" fn() -> *mut c_void,
    pub destroy: unsafe extern "C" fn(*mut c_void),
    pub open: unsafe extern "C" fn(
        *mut c_void,
        u32,
        u8,
        bool,
        Option<MicPcmCallbackFn>,
        *mut c_void,
    ) -> bool,
    pub close: unsafe extern "C" fn(*mut c_void),
    pub set_muted: unsafe extern "C" fn(*const c_void, bool),
    pub state: unsafe extern "C" fn(*const c_void) -> MicState,
}

impl MicApi {
    #[must_use]
    pub const fn for_backend<T: NativeMicCapturer>() -> Self {
        Self {
            create: create::<T>,
            destroy: destroy::<T>,
            open: open::<T>,
            close: close::<T>,
            set_muted: set_muted::<T>,
            state: state::<T>,
        }
    }
}

extern "C" fn create<T: NativeMicCapturer>() -> *mut c_void {
    Box::into_raw(Box::<T>::default()).cast()
}

unsafe extern "C" fn destroy<T: NativeMicCapturer>(handle: *mut c_void) {
    if !handle.is_null() {
        drop(unsafe { Box::from_raw(handle.cast::<T>()) });
    }
}

unsafe extern "C" fn open<T: NativeMicCapturer>(
    handle: *mut c_void,
    sample_rate_hz: u32,
    channels: u8,
    aec_ns_enabled: bool,
    callback: Option<MicPcmCallbackFn>,
    user_data: *mut c_void,
) -> bool {
    let Some(cb_fn) = callback else {
        return false;
    };
    let user_addr = user_data as usize;
    let wrapped: PcmCallback = std::sync::Arc::new(move |pcm: &[u8], rate: u32, ch: u8| {
        // SAFETY: caller guarantees `user_data` remains valid until `close()`/`destroy()` returns.
        unsafe {
            cb_fn(user_addr as *mut c_void, pcm.as_ptr(), pcm.len(), rate, ch);
        }
    });
    unsafe { handle.cast::<T>().as_mut() }
        .is_some_and(|backend| backend.open_mic(sample_rate_hz, channels, aec_ns_enabled, wrapped))
}

unsafe extern "C" fn close<T: NativeMicCapturer>(handle: *mut c_void) {
    if let Some(backend) = unsafe { handle.cast::<T>().as_mut() } {
        backend.close_mic();
    }
}

unsafe extern "C" fn set_muted<T: NativeMicCapturer>(handle: *const c_void, muted: bool) {
    if let Some(backend) = unsafe { handle.cast::<T>().as_ref() } {
        backend.set_muted(muted);
    }
}

unsafe extern "C" fn state<T: NativeMicCapturer>(handle: *const c_void) -> MicState {
    unsafe { handle.cast::<T>().as_ref() }.map_or_else(MicState::default, NativeMicCapturer::state)
}
