use std::ffi::c_void;

use crate::{AudioOutputBackend, AudioRingDiagnostics};

#[repr(C)]
#[derive(Default)]
pub struct AudioState {
    pub sample_rate_hz: u32,
    pub channels: u8,
    pub open: bool,
    pub needs_restart: bool,
}

#[repr(C)]
pub struct AudioSnapshot {
    pub ring: AudioRingDiagnostics,
    pub open: bool,
    pub exclusive: bool,
    pub fast: bool,
    pub callback_frames: i32,
    pub buffer_frames: i32,
    pub capacity_frames: i32,
    pub mode: [u8; 64],
}

impl AudioSnapshot {
    #[must_use]
    pub fn with_mode(mode: &str) -> Self {
        let mut snapshot = Self {
            ring: AudioRingDiagnostics::default(),
            open: false,
            exclusive: false,
            fast: false,
            callback_frames: 0,
            buffer_frames: 0,
            capacity_frames: 0,
            mode: [0; 64],
        };
        let len = mode.floor_char_boundary(snapshot.mode.len() - 1);
        snapshot.mode[..len].copy_from_slice(&mode.as_bytes()[..len]);
        snapshot
    }
}

pub trait NativeAudioOutput: AudioOutputBackend + Default {
    fn set_transport(&mut self, is_lan: bool);
    fn state(&self) -> AudioState;
    fn snapshot(&self) -> AudioSnapshot;
}

/// A platform publishes one versioned table. The caller owns the handle and
/// serializes operations on it. Native render callbacks remain backend-owned.
#[repr(C)]
pub struct AudioApi {
    pub create: extern "C" fn() -> *mut c_void,
    pub destroy: unsafe extern "C" fn(*mut c_void),
    pub open: unsafe extern "C" fn(*mut c_void, u32, u8) -> bool,
    pub set_transport: unsafe extern "C" fn(*mut c_void, bool),
    pub push: unsafe extern "C" fn(*mut c_void, *const u8, usize),
    pub reset: unsafe extern "C" fn(*mut c_void),
    pub close: unsafe extern "C" fn(*mut c_void),
    pub state: unsafe extern "C" fn(*const c_void) -> AudioState,
    pub snapshot: unsafe extern "C" fn(*const c_void, *mut AudioSnapshot),
}

impl AudioApi {
    #[must_use]
    pub const fn for_backend<T: NativeAudioOutput>() -> Self {
        Self {
            create: create::<T>,
            destroy: destroy::<T>,
            open: open::<T>,
            set_transport: set_transport::<T>,
            push: push::<T>,
            reset: reset::<T>,
            close: close::<T>,
            state: state::<T>,
            snapshot: snapshot::<T>,
        }
    }
}

extern "C" fn create<T: NativeAudioOutput>() -> *mut c_void {
    Box::into_raw(Box::<T>::default()).cast()
}

unsafe extern "C" fn destroy<T: NativeAudioOutput>(handle: *mut c_void) {
    if !handle.is_null() {
        drop(unsafe { Box::from_raw(handle.cast::<T>()) });
    }
}

unsafe extern "C" fn open<T: NativeAudioOutput>(
    handle: *mut c_void,
    rate: u32,
    channels: u8,
) -> bool {
    unsafe { handle.cast::<T>().as_mut() }.is_some_and(|backend| backend.open(rate, channels))
}

unsafe extern "C" fn set_transport<T: NativeAudioOutput>(handle: *mut c_void, is_lan: bool) {
    if let Some(backend) = unsafe { handle.cast::<T>().as_mut() } {
        backend.set_transport(is_lan);
    }
}

unsafe extern "C" fn push<T: NativeAudioOutput>(handle: *mut c_void, pcm: *const u8, len: usize) {
    if pcm.is_null() || len == 0 || len > isize::MAX as usize {
        return;
    }
    if let Some(backend) = unsafe { handle.cast::<T>().as_mut() } {
        backend.push(unsafe { std::slice::from_raw_parts(pcm, len) });
    }
}

unsafe extern "C" fn reset<T: NativeAudioOutput>(handle: *mut c_void) {
    if let Some(backend) = unsafe { handle.cast::<T>().as_mut() } {
        backend.reset_buffer();
    }
}

unsafe extern "C" fn close<T: NativeAudioOutput>(handle: *mut c_void) {
    if let Some(backend) = unsafe { handle.cast::<T>().as_mut() } {
        backend.close();
    }
}

unsafe extern "C" fn state<T: NativeAudioOutput>(handle: *const c_void) -> AudioState {
    unsafe { handle.cast::<T>().as_ref() }
        .map_or_else(AudioState::default, NativeAudioOutput::state)
}

unsafe extern "C" fn snapshot<T: NativeAudioOutput>(
    handle: *const c_void,
    out: *mut AudioSnapshot,
) {
    if !out.is_null() {
        let snapshot = unsafe { handle.cast::<T>().as_ref() }.map_or_else(
            || AudioSnapshot::with_mode("未启用"),
            NativeAudioOutput::snapshot,
        );
        unsafe { out.write(snapshot) };
    }
}
