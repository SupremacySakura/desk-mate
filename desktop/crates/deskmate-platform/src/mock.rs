use crate::ffi::DM_HOST_FFI_ABI_VERSION;
use crate::traits::{
    DisplayCaptureBackend, DisplayPlacement, DockPolicy, HostBackendEvent, NativeDisplay,
    PlatformBackend, PlatformError, SystemChromeBackend,
};
use crossbeam_channel::{bounded, Receiver, Sender};
use deskmate_app::PerfSample;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::Mutex;

/// Pure-Rust mock implementation of `PlatformBackend` (ABI v2).
pub struct MockHostBackend {
    displays: Vec<NativeDisplay>,
    tx: Sender<HostBackendEvent>,
    rx: Receiver<HostBackendEvent>,
    tick: AtomicU64,
    revision: AtomicU64,
    service_running: AtomicBool,
    recorded_commands: Mutex<Vec<(String, String)>>,
}

impl Default for MockHostBackend {
    fn default() -> Self {
        Self::new()
    }
}

impl MockHostBackend {
    pub fn new() -> Self {
        let (tx, rx) = bounded(128);
        let displays = vec![
            NativeDisplay {
                id: 1,
                name: if cfg!(target_os = "macos") {
                    "内建视网膜显示器".to_string()
                } else {
                    "主显示器 (Mock)".to_string()
                },
                x: 0.0,
                y: 0.0,
                width: 1728.0,
                height: 1117.0,
                scale: 2.0,
                is_primary: true,
                is_virtual: false,
                is_deskmate_virtual: false,
            },
            NativeDisplay {
                id: 1001,
                name: "MatePad Pro (DeskMate)".to_string(),
                x: 1728.0,
                y: 78.0,
                width: 1400.0,
                height: 960.0,
                scale: 2.0,
                is_primary: false,
                is_virtual: true,
                is_deskmate_virtual: true,
            },
            NativeDisplay {
                id: 1002,
                name: "Xiaomi Pad 6S Pro (DeskMate)".to_string(),
                x: -1280.0,
                y: 120.0,
                width: 1280.0,
                height: 800.0,
                scale: 2.0,
                is_primary: false,
                is_virtual: true,
                is_deskmate_virtual: true,
            },
        ];
        Self {
            displays,
            tx,
            rx,
            tick: AtomicU64::new(0),
            revision: AtomicU64::new(1),
            service_running: AtomicBool::new(true),
            recorded_commands: Mutex::new(Vec::new()),
        }
    }

    /// Returns a snapshot of all `(command_id, args_json)` pairs passed to `exec_command`.
    pub fn recorded_commands(&self) -> Vec<(String, String)> {
        self.recorded_commands
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone()
    }

    /// Clears all recorded commands from previous operations.
    pub fn clear_recorded_commands(&self) {
        self.recorded_commands
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clear();
    }
}

impl DisplayCaptureBackend for MockHostBackend {
    fn abi_version(&self) -> u32 {
        DM_HOST_FFI_ABI_VERSION
    }

    fn enumerate_displays(&self) -> Result<Vec<NativeDisplay>, PlatformError> {
        Ok(self.displays.clone())
    }

    fn request_refresh(&self) -> Result<(), PlatformError> {
        let t = self.tick.fetch_add(1, Ordering::Relaxed);
        let rev = self.revision.fetch_add(1, Ordering::Relaxed) + 1;
        let _ = self
            .tx
            .try_send(HostBackendEvent::DisplaysChanged(self.displays.clone()));
        let _ = self
            .tx
            .try_send(HostBackendEvent::PerfSample(Box::new(PerfSample::synthetic(t))));
        let _ = self.tx.try_send(HostBackendEvent::StateDirty {
            revision: rev as u32,
        });
        Ok(())
    }
}

impl SystemChromeBackend for MockHostBackend {
    fn set_dock_policy(&self, policy: DockPolicy) -> Result<(), PlatformError> {
        let _ = self.tx.try_send(HostBackendEvent::LogLine(format!(
            "Dock policy -> {policy:?}"
        )));
        Ok(())
    }

    fn show_notification(&self, title: &str, body: &str) -> Result<(), PlatformError> {
        let _ = self.tx.try_send(HostBackendEvent::LogLine(format!(
            "Notification: {title} - {body}"
        )));
        Ok(())
    }
}

impl PlatformBackend for MockHostBackend {
    fn backend_name(&self) -> &'static str {
        if cfg!(target_os = "macos") {
            "mock-macos-backend"
        } else if cfg!(target_os = "windows") {
            "mock-windows-backend"
        } else {
            "mock-generic-backend"
        }
    }

    fn event_receiver(&self) -> &Receiver<HostBackendEvent> {
        &self.rx
    }

    fn fetch_state_json(&self) -> Result<(u64, String), PlatformError> {
        let rev = self.revision.load(Ordering::Relaxed);
        let running = self.service_running.load(Ordering::Relaxed);
        let json = format!(
            r#"{{"schema_version":2,"revision":{rev},"platform":"mock","host_name":"Mock 主机","status":{{"service_running":{running}}}}}"#
        );
        Ok((rev, json))
    }

    fn exec_command(&self, command_id: &str, args_json: &str) -> Result<(), PlatformError> {
        self.recorded_commands
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .push((command_id.to_string(), args_json.to_string()));
        if command_id == "service.set_running" {
            let enabled = !args_json.contains("false");
            self.service_running.store(enabled, Ordering::Relaxed);
        }
        let rev = self.revision.fetch_add(1, Ordering::Relaxed) + 1;
        let _ = self.tx.try_send(HostBackendEvent::StateDirty {
            revision: rev as u32,
        });
        Ok(())
    }

    fn apply_display_layout(&self, _placements: &[DisplayPlacement]) -> Result<(), PlatformError> {
        let rev = self.revision.fetch_add(1, Ordering::Relaxed) + 1;
        let _ = self.tx.try_send(HostBackendEvent::StateDirty {
            revision: rev as u32,
        });
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn mock_backend_supports_abi_v2_snapshot_and_commands() {
        let backend = MockHostBackend::new();
        assert_eq!(backend.abi_version(), DM_HOST_FFI_ABI_VERSION);
        let (rev1, json) = backend.fetch_state_json().unwrap();
        assert_eq!(rev1, 1);
        assert!(json.contains("\"schema_version\":2"));

        backend
            .exec_command("service.set_running", r#"{"enabled":false}"#)
            .unwrap();
        let (rev2, json2) = backend.fetch_state_json().unwrap();
        assert!(rev2 > rev1);
        assert!(json2.contains("\"service_running\":false"));

        backend
            .apply_display_layout(&[DisplayPlacement {
                display_id: 1,
                origin_x: 0,
                origin_y: 0,
                is_primary: true,
            }])
            .unwrap();
        let ev = backend.event_receiver().try_recv().unwrap();
        assert!(matches!(ev, HostBackendEvent::StateDirty { .. }));
        assert_eq!(
            backend.recorded_commands(),
            vec![(
                "service.set_running".to_string(),
                r#"{"enabled":false}"#.to_string()
            )]
        );
    }

    #[test]
    fn mock_backend_records_diagnostics_refresh_once_per_transition() {
        use deskmate_app::{
            DiagnosticsRefreshTracker, NavMode, SettingsSection, CMD_DIAGNOSTICS_REFRESH,
        };

        let backend = MockHostBackend::new();
        let mut tracker = DiagnosticsRefreshTracker::new();
        let mut step = |nav, sec| {
            if tracker.observe(nav, sec) {
                backend.exec_command(CMD_DIAGNOSTICS_REFRESH, "{}").unwrap();
            }
        };

        step(NavMode::Devices, SettingsSection::General);
        step(NavMode::Settings, SettingsSection::General);
        step(NavMode::Settings, SettingsSection::SystemDiagnostics);
        step(NavMode::Settings, SettingsSection::SystemDiagnostics);
        step(NavMode::Settings, SettingsSection::Input);
        step(NavMode::Settings, SettingsSection::SystemDiagnostics);

        let recorded = backend.recorded_commands();
        assert_eq!(recorded.len(), 2);
        assert!(recorded
            .iter()
            .all(|(cmd, args)| cmd == "diagnostics.refresh" && args == "{}"));

        backend.clear_recorded_commands();
        assert!(backend.recorded_commands().is_empty());
    }
}
