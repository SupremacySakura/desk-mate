//! Minimal cross-platform always-on-top window level helper with zero extra heavy crates.

use raw_window_handle::RawWindowHandle;

/// Toggles native floating/topmost z-order for a GPUI window handle.
/// Returns `true` if the platform call succeeded.
pub fn set_native_window_topmost(handle: RawWindowHandle, pinned: bool) -> bool {
    #[cfg(target_os = "macos")]
    {
        macos::set_topmost(handle, pinned)
    }
    #[cfg(target_os = "windows")]
    {
        windows::set_topmost(handle, pinned)
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        let _ = (handle, pinned);
        false
    }
}

/// Reads the native window z-order level (macOS `NSWindow.level`, Windows `3` if `WS_EX_TOPMOST` else `0`).
pub fn get_native_window_level(handle: RawWindowHandle) -> Option<isize> {
    #[cfg(target_os = "macos")]
    {
        macos::get_level(handle)
    }
    #[cfg(target_os = "windows")]
    {
        windows::get_level(handle)
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        let _ = handle;
        None
    }
}

#[cfg(target_os = "macos")]
mod macos {
    use raw_window_handle::RawWindowHandle;
    use std::ffi::{c_char, c_void};

    const NS_NORMAL_WINDOW_LEVEL: isize = 0;
    const NS_FLOATING_WINDOW_LEVEL: isize = 3;
    const NS_COLLECTION_DEFAULT: usize = 0;
    const NS_COLLECTION_CAN_JOIN_ALL_SPACES: usize = 1 << 0;
    const NS_COLLECTION_FULL_SCREEN_AUXILIARY: usize = 1 << 8;

    #[link(name = "objc")]
    extern "C" {
        fn sel_registerName(name: *const c_char) -> *mut c_void;
        fn objc_msgSend();
    }

    unsafe fn resolve_ns_window(handle: RawWindowHandle) -> *mut c_void {
        let RawWindowHandle::AppKit(appkit) = handle else {
            return std::ptr::null_mut();
        };
        let ns_view = appkit.ns_view.as_ptr();
        if ns_view.is_null() {
            return std::ptr::null_mut();
        }
        let msg_send_ret_ptr: extern "C" fn(*mut c_void, *mut c_void) -> *mut c_void =
            std::mem::transmute(objc_msgSend as *const ());
        let sel_window = sel_registerName(c"window".as_ptr());
        msg_send_ret_ptr(ns_view, sel_window)
    }

    pub fn set_topmost(handle: RawWindowHandle, pinned: bool) -> bool {
        unsafe {
            let ns_window = resolve_ns_window(handle);
            if ns_window.is_null() {
                return false;
            }
            let msg_send_set_level: extern "C" fn(*mut c_void, *mut c_void, isize) =
                std::mem::transmute(objc_msgSend as *const ());
            let msg_send_set_behavior: extern "C" fn(*mut c_void, *mut c_void, usize) =
                std::mem::transmute(objc_msgSend as *const ());
            let msg_send_set_bool: extern "C" fn(*mut c_void, *mut c_void, i8) =
                std::mem::transmute(objc_msgSend as *const ());

            let sel_set_level = sel_registerName(c"setLevel:".as_ptr());
            let level = if pinned {
                NS_FLOATING_WINDOW_LEVEL
            } else {
                NS_NORMAL_WINDOW_LEVEL
            };
            msg_send_set_level(ns_window, sel_set_level, level);

            let sel_set_behavior = sel_registerName(c"setCollectionBehavior:".as_ptr());
            let behavior = if pinned {
                NS_COLLECTION_CAN_JOIN_ALL_SPACES | NS_COLLECTION_FULL_SCREEN_AUXILIARY
            } else {
                NS_COLLECTION_DEFAULT
            };
            msg_send_set_behavior(ns_window, sel_set_behavior, behavior);

            let sel_hides = sel_registerName(c"setHidesOnDeactivate:".as_ptr());
            msg_send_set_bool(ns_window, sel_hides, 0);
            true
        }
    }

    pub fn get_level(handle: RawWindowHandle) -> Option<isize> {
        unsafe {
            let ns_window = resolve_ns_window(handle);
            if ns_window.is_null() {
                return None;
            }
            let msg_send_ret_isize: extern "C" fn(*mut c_void, *mut c_void) -> isize =
                std::mem::transmute(objc_msgSend as *const ());
            let sel_level = sel_registerName(c"level".as_ptr());
            Some(msg_send_ret_isize(ns_window, sel_level))
        }
    }
}

#[cfg(target_os = "windows")]
mod windows {
    use raw_window_handle::RawWindowHandle;
    use std::ffi::c_void;

    const HWND_TOPMOST: isize = -1;
    const HWND_NOTOPMOST: isize = -2;
    const SWP_NOSIZE: u32 = 0x0001;
    const SWP_NOMOVE: u32 = 0x0002;
    const SWP_NOACTIVATE: u32 = 0x0010;
    const GWL_EXSTYLE: i32 = -20;
    const WS_EX_TOPMOST: isize = 0x0000_0008;

    #[link(name = "user32")]
    extern "system" {
        fn SetWindowPos(
            hwnd: *mut c_void,
            hwnd_insert_after: isize,
            x: i32,
            y: i32,
            cx: i32,
            cy: i32,
            flags: u32,
        ) -> i32;
        fn GetWindowLongPtrW(hwnd: *mut c_void, index: i32) -> isize;
    }

    pub fn set_topmost(handle: RawWindowHandle, pinned: bool) -> bool {
        let RawWindowHandle::Win32(win32) = handle else {
            return false;
        };
        let hwnd = win32.hwnd.get() as *mut c_void;
        if hwnd.is_null() {
            return false;
        }
        unsafe {
            SetWindowPos(
                hwnd,
                if pinned { HWND_TOPMOST } else { HWND_NOTOPMOST },
                0,
                0,
                0,
                0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE,
            ) != 0
        }
    }

    pub fn get_level(handle: RawWindowHandle) -> Option<isize> {
        let RawWindowHandle::Win32(win32) = handle else {
            return None;
        };
        let hwnd = win32.hwnd.get() as *mut c_void;
        if hwnd.is_null() {
            return None;
        }
        unsafe {
            let ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            Some(if (ex & WS_EX_TOPMOST) != 0 { 3 } else { 0 })
        }
    }
}
