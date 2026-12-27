//! Microphone session gate guarding permission callbacks, host Start/Stop
//! control races, session switches, transient pauses, and true-background stops.
//!
//! Unified source of truth: Android `MicSessionGate.java`.

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum HostAction {
    None,
    StartOrRequestPermission,
    UpdateMute,
    StopAndClear,
    RejectBackgroundStart,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PermissionDecision {
    StartCapture,
    ReportDenied,
    IgnoreStale,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PermissionToken {
    pub local_gen: i64,
    pub session_gen: i64,
    pub host_request_gen: i64,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct HostSyncResult {
    pub action: HostAction,
    pub session_gen: i64,
    pub host_request_gen: i64,
    pub remote_muted: bool,
}

#[derive(Debug, Clone)]
pub struct MicSessionGate {
    in_foreground: bool,
    session_streaming: bool,
    session_gen: i64,
    host_request_gen: i64,
    host_requested: bool,
    host_remote_muted: bool,
    last_control_seq: i64,

    local_request_gen: i64,
    capture_active: bool,
    active_session_gen: i64,
    active_host_request_gen: i64,
    local_muted: bool,

    permission_pending: bool,
    pending_permission_local_gen: i64,
}

impl Default for MicSessionGate {
    fn default() -> Self {
        Self::new()
    }
}

impl MicSessionGate {
    pub fn new() -> Self {
        Self {
            in_foreground: true,
            session_streaming: false,
            session_gen: 0,
            host_request_gen: 0,
            host_requested: false,
            host_remote_muted: false,
            last_control_seq: 0,
            local_request_gen: 0,
            capture_active: false,
            active_session_gen: 0,
            active_host_request_gen: 0,
            local_muted: false,
            permission_pending: false,
            pending_permission_local_gen: 0,
        }
    }

    pub fn on_host_snapshot(
        &mut self,
        streaming: bool,
        live_session_gen: i64,
        live_host_request_gen: i64,
        live_host_requested: bool,
        live_remote_muted: bool,
        control_seq: i64,
    ) -> HostSyncResult {
        if !streaming || live_session_gen <= 0 {
            let should_stop = self.capture_active || self.permission_pending || self.host_requested;
            self.invalidate_pending_and_bump_local_gen();
            self.session_streaming = false;
            self.session_gen = 0;
            self.host_request_gen = 0;
            self.host_requested = false;
            self.host_remote_muted = false;
            self.last_control_seq = control_seq;
            self.capture_active = false;
            self.active_session_gen = 0;
            self.active_host_request_gen = 0;
            self.local_muted = false;
            return HostSyncResult {
                action: if should_stop {
                    HostAction::StopAndClear
                } else {
                    HostAction::None
                },
                session_gen: 0,
                host_request_gen: 0,
                remote_muted: false,
            };
        }

        let session_changed = self.session_gen != live_session_gen;
        if session_changed {
            self.invalidate_pending_and_bump_local_gen();
            self.session_gen = live_session_gen;
            self.session_streaming = true;
            self.last_control_seq = 0;
            self.host_request_gen = 0;
            self.host_requested = false;
            self.host_remote_muted = false;
            if self.capture_active {
                self.capture_active = false;
                self.active_session_gen = 0;
                self.active_host_request_gen = 0;
                self.local_muted = false;
                if !live_host_requested {
                    self.last_control_seq = control_seq;
                    self.host_request_gen = live_host_request_gen;
                    return HostSyncResult {
                        action: HostAction::StopAndClear,
                        session_gen: live_session_gen,
                        host_request_gen: live_host_request_gen,
                        remote_muted: false,
                    };
                }
            }
        } else {
            self.session_streaming = true;
        }

        let state_changed = session_changed
            || control_seq != self.last_control_seq
            || live_host_request_gen != self.host_request_gen
            || live_host_requested != self.host_requested
            || live_remote_muted != self.host_remote_muted;
        if !state_changed {
            return HostSyncResult {
                action: HostAction::None,
                session_gen: self.session_gen,
                host_request_gen: self.host_request_gen,
                remote_muted: self.host_remote_muted,
            };
        }

        self.last_control_seq = control_seq;
        self.host_request_gen = live_host_request_gen;
        self.host_requested = live_host_requested;
        self.host_remote_muted = live_remote_muted;

        if !live_host_requested {
            let should_stop = self.capture_active || self.permission_pending;
            self.invalidate_pending_and_bump_local_gen();
            self.capture_active = false;
            self.active_session_gen = 0;
            self.active_host_request_gen = 0;
            self.local_muted = false;
            return HostSyncResult {
                action: if should_stop {
                    HostAction::StopAndClear
                } else {
                    HostAction::None
                },
                session_gen: self.session_gen,
                host_request_gen: self.host_request_gen,
                remote_muted: false,
            };
        }

        if !self.in_foreground {
            let should_stop = self.capture_active || self.permission_pending;
            self.invalidate_pending_and_bump_local_gen();
            self.capture_active = false;
            self.active_session_gen = 0;
            self.active_host_request_gen = 0;
            self.local_muted = false;
            return HostSyncResult {
                action: if should_stop {
                    HostAction::StopAndClear
                } else {
                    HostAction::RejectBackgroundStart
                },
                session_gen: self.session_gen,
                host_request_gen: self.host_request_gen,
                remote_muted: live_remote_muted,
            };
        }

        if self.capture_active
            && self.active_session_gen == self.session_gen
            && self.active_host_request_gen == self.host_request_gen
        {
            self.local_muted = live_remote_muted;
            return HostSyncResult {
                action: HostAction::UpdateMute,
                session_gen: self.session_gen,
                host_request_gen: self.host_request_gen,
                remote_muted: live_remote_muted,
            };
        }

        self.invalidate_pending_and_bump_local_gen();
        HostSyncResult {
            action: HostAction::StartOrRequestPermission,
            session_gen: self.session_gen,
            host_request_gen: self.host_request_gen,
            remote_muted: live_remote_muted,
        }
    }

    pub fn begin_permission_request(&mut self) -> Option<PermissionToken> {
        if !self.in_foreground
            || !self.session_streaming
            || !self.host_requested
            || self.session_gen <= 0
        {
            return None;
        }
        if self.permission_pending && self.pending_permission_local_gen == self.local_request_gen {
            return None;
        }
        self.permission_pending = true;
        self.pending_permission_local_gen = self.local_request_gen;
        Some(PermissionToken {
            local_gen: self.local_request_gen,
            session_gen: self.session_gen,
            host_request_gen: self.host_request_gen,
        })
    }

    pub fn on_permission_result(
        &mut self,
        token: Option<PermissionToken>,
        granted: bool,
        live_streaming: bool,
        live_session_gen: i64,
        live_host_request_gen: i64,
        live_host_requested: bool,
    ) -> PermissionDecision {
        if let Some(tok) = token {
            if self.permission_pending && tok.local_gen == self.pending_permission_local_gen {
                self.permission_pending = false;
                self.pending_permission_local_gen = 0;
            }
        }
        let Some(tok) = token else {
            return PermissionDecision::IgnoreStale;
        };
        let valid = self.in_foreground
            && self.session_streaming
            && self.host_requested
            && live_streaming
            && live_host_requested
            && tok.local_gen == self.local_request_gen
            && tok.session_gen > 0
            && tok.session_gen == self.session_gen
            && tok.session_gen == live_session_gen
            && tok.host_request_gen == self.host_request_gen
            && tok.host_request_gen == live_host_request_gen;
        if !valid {
            return PermissionDecision::IgnoreStale;
        }
        if !granted {
            self.invalidate_pending_and_bump_local_gen();
            self.capture_active = false;
            self.active_session_gen = 0;
            self.active_host_request_gen = 0;
            self.local_muted = false;
            return PermissionDecision::ReportDenied;
        }
        PermissionDecision::StartCapture
    }

    pub fn can_start_capture_now(
        &self,
        live_streaming: bool,
        expected_session_gen: i64,
        expected_host_request_gen: i64,
        live_host_requested: bool,
    ) -> bool {
        self.in_foreground
            && self.session_streaming
            && self.host_requested
            && live_streaming
            && live_host_requested
            && expected_session_gen > 0
            && expected_session_gen == self.session_gen
            && expected_host_request_gen == self.host_request_gen
    }

    pub fn on_capture_started(
        &mut self,
        started_session_gen: i64,
        started_host_request_gen: i64,
        muted: bool,
    ) {
        self.capture_active = true;
        self.active_session_gen = started_session_gen;
        self.active_host_request_gen = started_host_request_gen;
        self.local_muted = muted;
        self.permission_pending = false;
        self.pending_permission_local_gen = 0;
    }

    pub fn on_capture_stopped(&mut self) {
        self.capture_active = false;
        self.active_session_gen = 0;
        self.active_host_request_gen = 0;
        self.local_muted = false;
    }

    pub fn on_true_background(&mut self) -> bool {
        self.in_foreground = false;
        let should_stop = self.capture_active || self.permission_pending;
        self.invalidate_pending_and_bump_local_gen();
        self.capture_active = false;
        self.active_session_gen = 0;
        self.active_host_request_gen = 0;
        self.local_muted = false;
        should_stop
    }

    pub fn on_foreground(
        &mut self,
        live_streaming: bool,
        live_session_gen: i64,
        live_host_request_gen: i64,
        live_host_requested: bool,
        live_remote_muted: bool,
    ) -> bool {
        self.in_foreground = true;
        if !live_streaming || live_session_gen <= 0 {
            self.session_streaming = false;
            self.session_gen = 0;
            self.host_request_gen = 0;
            self.host_requested = false;
            self.host_remote_muted = false;
            self.invalidate_pending_and_bump_local_gen();
            return false;
        }
        self.session_streaming = true;
        self.session_gen = live_session_gen;
        self.host_request_gen = live_host_request_gen;
        self.host_requested = live_host_requested;
        self.host_remote_muted = live_remote_muted;
        if !live_host_requested {
            self.invalidate_pending_and_bump_local_gen();
            return false;
        }
        if self.capture_active
            && self.active_session_gen == live_session_gen
            && self.active_host_request_gen == live_host_request_gen
        {
            return false;
        }
        self.invalidate_pending_and_bump_local_gen();
        true
    }

    /// Permission dialogs and transient overlays keep foreground status and
    /// pending permission tokens intact.
    pub fn on_transient_pause(&mut self) {}

    /// Switching Extended/Mirror/Keyboard/DrawingTablet must NOT stop mic capture.
    pub fn on_work_mode_changed(&mut self) {}

    pub fn on_disconnect_or_stop_service(&mut self) -> bool {
        let should_stop = self.capture_active || self.permission_pending || self.host_requested;
        self.invalidate_pending_and_bump_local_gen();
        self.session_streaming = false;
        self.session_gen = 0;
        self.host_request_gen = 0;
        self.host_requested = false;
        self.host_remote_muted = false;
        self.last_control_seq = 0;
        self.capture_active = false;
        self.active_session_gen = 0;
        self.active_host_request_gen = 0;
        self.local_muted = false;
        should_stop
    }

    #[inline]
    pub fn is_in_foreground(&self) -> bool {
        self.in_foreground
    }

    #[inline]
    pub fn is_capture_active(&self) -> bool {
        self.capture_active
    }

    #[inline]
    pub fn is_local_muted(&self) -> bool {
        self.local_muted
    }

    pub fn set_local_muted(&mut self, muted: bool) {
        if self.capture_active {
            self.local_muted = muted;
        }
    }

    #[inline]
    pub fn is_permission_pending(&self) -> bool {
        self.permission_pending
    }

    #[inline]
    pub fn session_gen(&self) -> i64 {
        self.session_gen
    }

    #[inline]
    pub fn host_request_gen(&self) -> i64 {
        self.host_request_gen
    }

    #[inline]
    pub fn local_request_gen(&self) -> i64 {
        self.local_request_gen
    }

    fn invalidate_pending_and_bump_local_gen(&mut self) {
        self.permission_pending = false;
        self.pending_permission_local_gen = 0;
        self.local_request_gen += 1;
    }
}
