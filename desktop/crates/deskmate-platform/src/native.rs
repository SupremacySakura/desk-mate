//! Safe Rust wrapper around the native Swift (macOS) / C++20 (Windows) shim
//! linked via `desktop/ffi/include/deskmate_host_ffi.h` (ABI v2).

use crate::ffi::{
    dm_host_abi_version, dm_host_apply_display_layout, dm_host_create, dm_host_destroy,
    dm_host_enumerate_displays, dm_host_exec_command, dm_host_get_state_json,
    dm_host_request_refresh, dm_host_set_event_callback, DmDisplayInfo, DmDisplayPlacement,
    DmHostEvent, DmHostHandle, DM_HOST_ERR_BUFFER_TOO_SMALL, DM_HOST_EVENT_CLIPBOARD_TOAST,
    DM_HOST_EVENT_DISPLAYS_CHANGED, DM_HOST_EVENT_OPEN_UPDATE, DM_HOST_EVENT_PERF_SAMPLE,
    DM_HOST_EVENT_STATE_DIRTY, DM_HOST_FFI_ABI_VERSION, DM_HOST_OK,
};
use crate::traits::{
    DisplayCaptureBackend, DisplayPlacement, DockPolicy, HostBackendEvent, NativeDisplay,
    PlatformBackend, PlatformError, SystemChromeBackend,
};
use crossbeam_channel::{bounded, Receiver, Sender};
use deskmate_app::PerfSample;
use std::ffi::{c_char, CString};
use std::os::raw::c_void;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::ptr;

struct CallbackContext {
    tx: Sender<HostBackendEvent>,
}

/// Safe `PlatformBackend` backed by the real native shim static library (ABI v2).
pub struct NativeHostBackend {
    handle: *mut DmHostHandle,
    callback_ctx: *mut CallbackContext,
    tx: Sender<HostBackendEvent>,
    rx: Receiver<HostBackendEvent>,
}

// SAFETY: The native shim serializes handle access and callback registration
// internally (NSLock on macOS; mutex on Windows).
unsafe impl Send for NativeHostBackend {}
unsafe impl Sync for NativeHostBackend {}

unsafe extern "C" fn host_event_trampoline(event: *const DmHostEvent, user_data: *mut c_void) {
    // Never allow a Rust panic to unwind across the `extern "C"` ABI boundary.
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if event.is_null() || user_data.is_null() {
            return;
        }
        let ctx = &*(user_data as *const CallbackContext);
        let ev = &*event;

        match ev.kind {
            DM_HOST_EVENT_PERF_SAMPLE => {
                let sample = PerfSample {
                    timestamp_ms: ev.perf.timestamp_ms,
                    fps: ev.perf.fps,
                    bitrate_mbps: ev.perf.bitrate_mbps,
                    encode_ms: ev.perf.encode_ms,
                    rtt_ms: ev.perf.rtt_ms,
                    loss_pct: ev.perf.loss_pct,
                    ..PerfSample::default()
                };
                let _ = ctx.tx.try_send(HostBackendEvent::PerfSample(Box::new(sample)));
            }
            DM_HOST_EVENT_STATE_DIRTY => {
                let _ = ctx
                    .tx
                    .try_send(HostBackendEvent::StateDirty { revision: ev.code });
            }
            DM_HOST_EVENT_CLIPBOARD_TOAST => {
                let _ = ctx.tx.try_send(HostBackendEvent::ClipboardToast {
                    message: ev.message_str(),
                    is_warning: ev.code != 0,
                });
            }
            DM_HOST_EVENT_OPEN_UPDATE => {
                let _ = ctx.tx.try_send(HostBackendEvent::OpenUpdate);
            }
            DM_HOST_EVENT_DISPLAYS_CHANGED => {
                let msg = ev.message_str();
                let _ = ctx.tx.try_send(HostBackendEvent::LogLine(format!(
                    "Displays changed event: {msg}"
                )));
            }
            other => {
                let msg = ev.message_str();
                let _ = ctx.tx.try_send(HostBackendEvent::LogLine(format!(
                    "Host event kind={other} code={}: {msg}",
                    ev.code
                )));
            }
        }
    }));
}

impl NativeHostBackend {
    pub fn new() -> Result<Self, PlatformError> {
        let compiled_abi = unsafe { dm_host_abi_version() };
        if compiled_abi != DM_HOST_FFI_ABI_VERSION {
            return Err(PlatformError::Internal(format!(
                "native shim ABI mismatch: got {compiled_abi}, expected {DM_HOST_FFI_ABI_VERSION}"
            )));
        }

        let mut handle: *mut DmHostHandle = ptr::null_mut();
        let status = unsafe { dm_host_create(&mut handle) };
        if status != DM_HOST_OK || handle.is_null() {
            return Err(PlatformError::Internal(format!(
                "dm_host_create failed with status {status}"
            )));
        }

        let (tx, rx) = bounded(128);
        let ctx_ptr = Box::into_raw(Box::new(CallbackContext { tx: tx.clone() }));

        let cb_status =
            unsafe { dm_host_set_event_callback(handle, Some(host_event_trampoline), ctx_ptr.cast()) };
        if cb_status != DM_HOST_OK {
            unsafe {
                dm_host_destroy(handle);
                drop(Box::from_raw(ctx_ptr));
            }
            return Err(PlatformError::Internal(format!(
                "dm_host_set_event_callback failed with status {cb_status}"
            )));
        }

        Ok(Self {
            handle,
            callback_ctx: ctx_ptr,
            tx,
            rx,
        })
    }
}

impl Drop for NativeHostBackend {
    fn drop(&mut self) {
        if !self.handle.is_null() {
            // Unregister callback first so no in-flight events reference `callback_ctx`.
            unsafe {
                let _ = dm_host_set_event_callback(self.handle, None, ptr::null_mut());
                dm_host_destroy(self.handle);
            }
            self.handle = ptr::null_mut();
        }
        if !self.callback_ctx.is_null() {
            unsafe {
                drop(Box::from_raw(self.callback_ctx));
            }
            self.callback_ctx = ptr::null_mut();
        }
    }
}

impl DisplayCaptureBackend for NativeHostBackend {
    fn abi_version(&self) -> u32 {
        unsafe { dm_host_abi_version() }
    }

    fn enumerate_displays(&self) -> Result<Vec<NativeDisplay>, PlatformError> {
        let mut total: usize = 0;
        let status =
            unsafe { dm_host_enumerate_displays(self.handle, ptr::null_mut(), 0, &mut total) };
        if status != DM_HOST_OK {
            return Err(PlatformError::Internal(format!(
                "dm_host_enumerate_displays count query failed: {status}"
            )));
        }
        if total == 0 {
            return Ok(Vec::new());
        }

        let mut buf = vec![DmDisplayInfo::default(); total];
        let mut actual: usize = 0;
        let status =
            unsafe { dm_host_enumerate_displays(self.handle, buf.as_mut_ptr(), buf.len(), &mut actual) };
        if status != DM_HOST_OK && status != DM_HOST_ERR_BUFFER_TOO_SMALL {
            return Err(PlatformError::Internal(format!(
                "dm_host_enumerate_displays failed: {status}"
            )));
        }

        let count = actual.min(buf.len());
        Ok(buf
            .into_iter()
            .take(count)
            .map(|d| NativeDisplay {
                id: d.id,
                name: d.name_str(),
                x: d.x,
                y: d.y,
                width: d.width,
                height: d.height,
                scale: d.scale,
                is_primary: d.is_primary != 0,
                is_virtual: d.is_virtual != 0,
                is_deskmate_virtual: d.is_deskmate_virtual != 0,
            })
            .collect())
    }

    fn request_refresh(&self) -> Result<(), PlatformError> {
        let status = unsafe { dm_host_request_refresh(self.handle) };
        if status == DM_HOST_OK {
            Ok(())
        } else {
            Err(PlatformError::Internal(format!(
                "dm_host_request_refresh failed: {status}"
            )))
        }
    }
}

impl SystemChromeBackend for NativeHostBackend {
    fn set_dock_policy(&self, policy: DockPolicy) -> Result<(), PlatformError> {
        let _ = self
            .tx
            .try_send(HostBackendEvent::LogLine(format!("Dock policy -> {policy:?}")));
        Ok(())
    }

    fn show_notification(&self, title: &str, body: &str) -> Result<(), PlatformError> {
        let _ = self.tx.try_send(HostBackendEvent::LogLine(format!(
            "Notification: {title} - {body}"
        )));
        Ok(())
    }
}

impl PlatformBackend for NativeHostBackend {
    #[cfg(target_os = "macos")]
    fn shutdown(&self) -> Result<(), PlatformError> {
        self.exec_command("host.shutdown", "{}")
    }

    fn backend_name(&self) -> &'static str {
        if cfg!(feature = "real-backend") {
            if cfg!(target_os = "macos") {
                "native-macos-real-backend"
            } else if cfg!(target_os = "windows") {
                "native-windows-real-backend"
            } else {
                "native-real-backend"
            }
        } else if cfg!(target_os = "macos") {
            "native-macos-swift-shim"
        } else if cfg!(target_os = "windows") {
            "native-windows-cpp-shim"
        } else {
            "native-shim"
        }
    }

    fn event_receiver(&self) -> &Receiver<HostBackendEvent> {
        &self.rx
    }

    fn fetch_state_json(&self) -> Result<(u64, String), PlatformError> {
        let mut required: usize = 0;
        let mut rev: u64 = 0;
        // Phase 1: probe required size
        let status = unsafe {
            dm_host_get_state_json(self.handle, ptr::null_mut(), 0, &mut required, &mut rev)
        };
        if status != DM_HOST_OK || required == 0 {
            return Err(PlatformError::Internal(format!(
                "dm_host_get_state_json size probe failed: status={status} required={required}"
            )));
        }

        // Phase 2: fetch with retry in case state grew concurrently
        for _ in 0..3 {
            let mut buf = vec![0u8; required];
            let mut written: usize = 0;
            let status = unsafe {
                dm_host_get_state_json(
                    self.handle,
                    buf.as_mut_ptr() as *mut c_char,
                    buf.len(),
                    &mut written,
                    &mut rev,
                )
            };
            if status == DM_HOST_OK {
                let end = buf
                    .iter()
                    .position(|&b| b == 0)
                    .unwrap_or_else(|| written.min(buf.len()));
                let json = String::from_utf8_lossy(&buf[..end]).into_owned();
                return Ok((rev, json));
            }
            if status == DM_HOST_ERR_BUFFER_TOO_SMALL && written > buf.len() {
                required = written;
                continue;
            }
            return Err(PlatformError::Internal(format!(
                "dm_host_get_state_json failed: status={status}"
            )));
        }
        Err(PlatformError::Internal(
            "dm_host_get_state_json repeatedly returned BUFFER_TOO_SMALL".to_string(),
        ))
    }

    fn exec_command(&self, command_id: &str, args_json: &str) -> Result<(), PlatformError> {
        let cmd = CString::new(command_id)
            .map_err(|_| PlatformError::InvalidArg("command_id contains NUL byte".to_string()))?;
        let args = CString::new(args_json)
            .map_err(|_| PlatformError::InvalidArg("args_json contains NUL byte".to_string()))?;
        let status = unsafe { dm_host_exec_command(self.handle, cmd.as_ptr(), args.as_ptr()) };
        if status == DM_HOST_OK {
            Ok(())
        } else {
            Err(PlatformError::Internal(format!(
                "dm_host_exec_command({command_id}) failed: {status}"
            )))
        }
    }

    fn apply_display_layout(&self, placements: &[DisplayPlacement]) -> Result<(), PlatformError> {
        let raw: Vec<DmDisplayPlacement> = placements
            .iter()
            .map(|p| DmDisplayPlacement {
                display_id: p.display_id,
                origin_x: p.origin_x,
                origin_y: p.origin_y,
                is_primary: u8::from(p.is_primary),
                _reserved: [0; 7],
            })
            .collect();
        let status =
            unsafe { dm_host_apply_display_layout(self.handle, raw.as_ptr(), raw.len()) };
        if status == DM_HOST_OK {
            Ok(())
        } else {
            Err(PlatformError::Internal(format!(
                "dm_host_apply_display_layout failed: {status}"
            )))
        }
    }
}

#[cfg(test)]
mod tests {
    #[cfg(not(all(target_os = "macos", feature = "real-backend")))]
    use super::*;

    // Under macOS `real-backend`, `EmbeddedMacBackend` initializes real `AppController`
    // via `DispatchQueue.main.sync`, which requires a live main run loop (verified via
    // `deskmate-desktop --smoke-test` rather than a secondary `cargo test` worker thread).
    #[cfg(not(all(target_os = "macos", feature = "real-backend")))]
    #[test]
    fn native_backend_v2_snapshot_commands_and_layout() {
        let backend = NativeHostBackend::new().expect("NativeHostBackend::new should succeed");
        assert_eq!(backend.abi_version(), DM_HOST_FFI_ABI_VERSION);

        let displays = backend
            .enumerate_displays()
            .expect("enumerate_displays should succeed");
        assert!(!displays.is_empty(), "expected at least one online display");

        let (rev1, json) = backend
            .fetch_state_json()
            .expect("fetch_state_json should succeed");
        assert!(json.contains("\"schema_version\":2"));

        backend
            .exec_command("displays.refresh", "{}")
            .expect("displays.refresh should succeed");
        let (rev2, _) = backend.fetch_state_json().unwrap();
        assert!(rev2 > rev1);

        backend
            .exec_command("service.set_running", r#"{"enabled":false}"#)
            .expect("service.set_running should succeed");
        backend
            .exec_command("lan.refresh_pairing", "{}")
            .expect("lan.refresh_pairing should succeed");
        backend
            .apply_display_layout(&[DisplayPlacement {
                display_id: displays[0].id,
                origin_x: 0,
                origin_y: 0,
                is_primary: true,
            }])
            .expect("apply_display_layout should succeed");

        let mut saw_state_dirty = false;
        while let Ok(ev) = backend.event_receiver().try_recv() {
            if matches!(ev, HostBackendEvent::StateDirty { .. }) {
                saw_state_dirty = true;
            }
        }
        assert!(saw_state_dirty, "expected at least one StateDirty event");
    }
}
