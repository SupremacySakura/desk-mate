//! Strict `#[repr(C)]` FFI mirror of `desktop/ffi/include/deskmate_host_ffi.h` (ABI v2).

use std::ffi::c_char;
use std::os::raw::c_void;

pub const DM_HOST_FFI_ABI_VERSION: u32 = 2;

pub const DM_HOST_DISPLAY_NAME_CAP: usize = 128;
pub const DM_HOST_DEVICE_NAME_CAP: usize = 128;
pub const DM_HOST_MESSAGE_CAP: usize = 256;

pub type DmHostStatus = i32;

pub const DM_HOST_OK: DmHostStatus = 0;
pub const DM_HOST_ERR_INVALID_ARG: DmHostStatus = -1;
pub const DM_HOST_ERR_NOT_SUPPORTED: DmHostStatus = -2;
pub const DM_HOST_ERR_INTERNAL: DmHostStatus = -3;
pub const DM_HOST_ERR_BUFFER_TOO_SMALL: DmHostStatus = -4;
pub const DM_HOST_ERR_CLOSED: DmHostStatus = -5;

pub type DmHostEventKind = u32;

pub const DM_HOST_EVENT_DISPLAYS_CHANGED: DmHostEventKind = 1;
pub const DM_HOST_EVENT_PERF_SAMPLE: DmHostEventKind = 2;
pub const DM_HOST_EVENT_SESSION_STATE_CHANGED: DmHostEventKind = 3;
pub const DM_HOST_EVENT_SYSTEM_APPEARANCE_CHANGED: DmHostEventKind = 4;
pub const DM_HOST_EVENT_POWER_STATE_CHANGED: DmHostEventKind = 5;
pub const DM_HOST_EVENT_LOG_LINE: DmHostEventKind = 6;
pub const DM_HOST_EVENT_STATE_DIRTY: DmHostEventKind = 7;
pub const DM_HOST_EVENT_CLIPBOARD_TOAST: DmHostEventKind = 8;
pub const DM_HOST_EVENT_OPEN_UPDATE: DmHostEventKind = 9;

#[repr(C)]
pub struct DmHostHandle {
    _private: [u8; 0],
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct DmDisplayInfo {
    pub id: u32,
    pub is_primary: u8,
    pub is_virtual: u8,
    pub is_deskmate_virtual: u8,
    pub _reserved: u8,
    pub x: f64,
    pub y: f64,
    pub width: f64,
    pub height: f64,
    pub scale: f64,
    pub name: [c_char; DM_HOST_DISPLAY_NAME_CAP],
}

impl Default for DmDisplayInfo {
    fn default() -> Self {
        Self {
            id: 0,
            is_primary: 0,
            is_virtual: 0,
            is_deskmate_virtual: 0,
            _reserved: 0,
            x: 0.0,
            y: 0.0,
            width: 0.0,
            height: 0.0,
            scale: 1.0,
            name: [0; DM_HOST_DISPLAY_NAME_CAP],
        }
    }
}

impl DmDisplayInfo {
    pub fn name_str(&self) -> String {
        c_char_buf_to_string(&self.name)
    }
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct DmDisplayPlacement {
    pub display_id: u32,
    pub origin_x: i32,
    pub origin_y: i32,
    pub is_primary: u8,
    pub _reserved: [u8; 7],
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct DmPerfSample {
    pub timestamp_ms: u64,
    pub fps: f32,
    pub bitrate_mbps: f32,
    pub encode_ms: f32,
    pub rtt_ms: f32,
    pub loss_pct: f32,
    pub _reserved: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct DmHostEvent {
    pub kind: DmHostEventKind,
    pub code: u32,
    pub timestamp_ms: u64,
    pub perf: DmPerfSample,
    pub message: [c_char; DM_HOST_MESSAGE_CAP],
}

impl Default for DmHostEvent {
    fn default() -> Self {
        Self {
            kind: 0,
            code: 0,
            timestamp_ms: 0,
            perf: DmPerfSample::default(),
            message: [0; DM_HOST_MESSAGE_CAP],
        }
    }
}

impl DmHostEvent {
    pub fn message_str(&self) -> String {
        c_char_buf_to_string(&self.message)
    }
}

pub type DmHostEventCallback =
    Option<unsafe extern "C" fn(event: *const DmHostEvent, user_data: *mut c_void)>;

fn c_char_buf_to_string(buf: &[c_char]) -> String {
    let bytes: Vec<u8> = buf
        .iter()
        .take_while(|&&c| c != 0)
        .map(|&c| c as u8)
        .collect();
    String::from_utf8_lossy(&bytes).into_owned()
}

#[cfg(feature = "native-shim")]
extern "C" {
    pub fn dm_host_abi_version() -> u32;
    pub fn dm_host_create(out_handle: *mut *mut DmHostHandle) -> DmHostStatus;
    pub fn dm_host_destroy(handle: *mut DmHostHandle);
    pub fn dm_host_set_event_callback(
        handle: *mut DmHostHandle,
        callback: DmHostEventCallback,
        user_data: *mut c_void,
    ) -> DmHostStatus;
    pub fn dm_host_request_refresh(handle: *mut DmHostHandle) -> DmHostStatus;
    pub fn dm_host_enumerate_displays(
        handle: *mut DmHostHandle,
        out_items: *mut DmDisplayInfo,
        out_cap: usize,
        out_len: *mut usize,
    ) -> DmHostStatus;
    pub fn dm_host_apply_display_layout(
        handle: *mut DmHostHandle,
        items: *const DmDisplayPlacement,
        count: usize,
    ) -> DmHostStatus;
    pub fn dm_host_get_state_json(
        handle: *mut DmHostHandle,
        out_buf: *mut c_char,
        out_cap: usize,
        out_len: *mut usize,
        out_revision: *mut u64,
    ) -> DmHostStatus;
    pub fn dm_host_exec_command(
        handle: *mut DmHostHandle,
        command_id: *const c_char,
        args_json: *const c_char,
    ) -> DmHostStatus;
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::mem::{align_of, offset_of, size_of};

    #[test]
    fn abi_v2_layout_matches_c99_contract() {
        assert_eq!(DM_HOST_FFI_ABI_VERSION, 2);
        assert_eq!(offset_of!(DmDisplayInfo, x), 8);
        assert_eq!(offset_of!(DmDisplayInfo, name), 48);
        assert_eq!(size_of::<DmDisplayInfo>(), 48 + DM_HOST_DISPLAY_NAME_CAP);
        assert_eq!(align_of::<DmDisplayInfo>(), 8);

        assert_eq!(size_of::<DmDisplayPlacement>(), 20);
        assert_eq!(offset_of!(DmDisplayPlacement, origin_x), 4);
        assert_eq!(offset_of!(DmDisplayPlacement, origin_y), 8);
        assert_eq!(offset_of!(DmDisplayPlacement, is_primary), 12);

        assert_eq!(offset_of!(DmPerfSample, timestamp_ms), 0);
        assert_eq!(offset_of!(DmPerfSample, fps), 8);
        assert_eq!(size_of::<DmPerfSample>(), 32);

        assert_eq!(offset_of!(DmHostEvent, perf), 16);
        assert_eq!(offset_of!(DmHostEvent, message), 48);
        assert_eq!(size_of::<DmHostEvent>(), 48 + DM_HOST_MESSAGE_CAP);
    }

    #[test]
    fn decodes_nul_terminated_utf8_name() {
        let mut info = DmDisplayInfo::default();
        for (dst, src) in info.name.iter_mut().zip("副屏 1".as_bytes()) {
            *dst = *src as c_char;
        }
        assert_eq!(info.name_str(), "副屏 1");
    }
}
