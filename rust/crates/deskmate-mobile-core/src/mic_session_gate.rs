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
    pub local_muted: bool,
    pub effective_muted: bool,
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
    user_local_muted: bool,
    user_local_muted_session_gen: i64,
    user_local_muted_host_request_gen: i64,
    reconfig_paused: bool,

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
            user_local_muted: false,
            user_local_muted_session_gen: 0,
            user_local_muted_host_request_gen: 0,
            reconfig_paused: false,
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
        self.on_host_snapshot_with_connection(
            streaming,
            streaming,
            live_session_gen,
            live_host_request_gen,
            live_host_requested,
            live_remote_muted,
            control_seq,
        )
    }

    #[allow(clippy::too_many_arguments)]
    pub fn on_host_snapshot_with_connection(
        &mut self,
        connected: bool,
        streaming: bool,
        live_session_gen: i64,
        live_host_request_gen: i64,
        live_host_requested: bool,
        live_remote_muted: bool,
        control_seq: i64,
    ) -> HostSyncResult {
        if !connected || !streaming || live_session_gen <= 0 {
            let is_transient_reconfig = connected
                && live_session_gen > 0
                && live_host_requested
                && self.session_gen > 0
                && live_session_gen == self.session_gen
                && live_host_request_gen == self.host_request_gen
                && self.host_requested;
            let should_stop = self.capture_active
                || self.permission_pending
                || (!is_transient_reconfig && self.host_requested);
            self.invalidate_pending_and_bump_local_gen();
            self.session_streaming = false;
            self.capture_active = false;
            self.active_session_gen = 0;
            self.active_host_request_gen = 0;
            if is_transient_reconfig {
                let preserved_user_mute =
                    self.is_user_local_muted_for(self.session_gen, self.host_request_gen);
                let effective_muted = preserved_user_mute || live_remote_muted;
                self.reconfig_paused = true;
                self.host_remote_muted = live_remote_muted;
                self.local_muted = preserved_user_mute;
                self.last_control_seq = control_seq;
                return HostSyncResult {
                    action: if should_stop {
                        HostAction::StopAndClear
                    } else {
                        HostAction::None
                    },
                    session_gen: self.session_gen,
                    host_request_gen: self.host_request_gen,
                    remote_muted: live_remote_muted,
                    local_muted: preserved_user_mute,
                    effective_muted,
                };
            }
            self.reconfig_paused = false;
            self.session_gen = 0;
            self.host_request_gen = 0;
            self.host_requested = false;
            self.host_remote_muted = false;
            self.last_control_seq = control_seq;
            self.clear_user_local_mute();
            return HostSyncResult {
                action: if should_stop {
                    HostAction::StopAndClear
                } else {
                    HostAction::None
                },
                session_gen: 0,
                host_request_gen: 0,
                remote_muted: false,
                local_muted: false,
                effective_muted: false,
            };
        }

        let was_streaming = self.session_streaming;
        let was_reconfig_paused = self.reconfig_paused;
        self.reconfig_paused = false;
        let session_changed = self.session_gen != live_session_gen;
        if session_changed {
            self.invalidate_pending_and_bump_local_gen();
            self.session_gen = live_session_gen;
            self.session_streaming = true;
            self.last_control_seq = 0;
            self.host_request_gen = 0;
            self.host_requested = false;
            self.host_remote_muted = false;
            self.clear_user_local_mute();
            if self.capture_active {
                self.capture_active = false;
                self.active_session_gen = 0;
                self.active_host_request_gen = 0;
                if !live_host_requested {
                    self.last_control_seq = control_seq;
                    self.host_request_gen = live_host_request_gen;
                    return HostSyncResult {
                        action: HostAction::StopAndClear,
                        session_gen: live_session_gen,
                        host_request_gen: live_host_request_gen,
                        remote_muted: false,
                        local_muted: false,
                        effective_muted: false,
                    };
                }
            }
        } else {
            self.session_streaming = true;
        }

        let request_changed = live_host_request_gen != self.host_request_gen;
        let state_changed = session_changed
            || ((!was_streaming || was_reconfig_paused) && live_host_requested)
            || control_seq != self.last_control_seq
            || request_changed
            || live_host_requested != self.host_requested
            || live_remote_muted != self.host_remote_muted;
        if !state_changed {
            let preserved_user_mute =
                self.is_user_local_muted_for(self.session_gen, self.host_request_gen);
            return HostSyncResult {
                action: HostAction::None,
                session_gen: self.session_gen,
                host_request_gen: self.host_request_gen,
                remote_muted: self.host_remote_muted,
                local_muted: preserved_user_mute,
                effective_muted: preserved_user_mute || self.host_remote_muted,
            };
        }

        self.last_control_seq = control_seq;
        self.host_request_gen = live_host_request_gen;
        self.host_requested = live_host_requested;
        self.host_remote_muted = live_remote_muted;

        if request_changed {
            self.clear_user_local_mute();
        }

        if !live_host_requested {
            let should_stop = self.capture_active || self.permission_pending;
            self.invalidate_pending_and_bump_local_gen();
            self.capture_active = false;
            self.active_session_gen = 0;
            self.active_host_request_gen = 0;
            self.clear_user_local_mute();
            return HostSyncResult {
                action: if should_stop {
                    HostAction::StopAndClear
                } else {
                    HostAction::None
                },
                session_gen: self.session_gen,
                host_request_gen: self.host_request_gen,
                remote_muted: false,
                local_muted: false,
                effective_muted: false,
            };
        }

        if !self.in_foreground {
            let should_stop = self.capture_active || self.permission_pending;
            self.invalidate_pending_and_bump_local_gen();
            self.capture_active = false;
            self.active_session_gen = 0;
            self.active_host_request_gen = 0;
            let preserved_user_mute =
                self.is_user_local_muted_for(self.session_gen, self.host_request_gen);
            if !preserved_user_mute {
                self.clear_user_local_mute();
            } else {
                self.local_muted = true;
            }
            return HostSyncResult {
                action: if should_stop {
                    HostAction::StopAndClear
                } else {
                    HostAction::RejectBackgroundStart
                },
                session_gen: self.session_gen,
                host_request_gen: self.host_request_gen,
                remote_muted: live_remote_muted,
                local_muted: preserved_user_mute,
                effective_muted: preserved_user_mute || live_remote_muted,
            };
        }

        let preserved_user_mute =
            self.is_user_local_muted_for(self.session_gen, self.host_request_gen);
        let effective_muted = preserved_user_mute || live_remote_muted;
        if self.capture_active
            && self.active_session_gen == self.session_gen
            && self.active_host_request_gen == self.host_request_gen
        {
            self.local_muted = effective_muted;
            return HostSyncResult {
                action: HostAction::UpdateMute,
                session_gen: self.session_gen,
                host_request_gen: self.host_request_gen,
                remote_muted: live_remote_muted,
                local_muted: preserved_user_mute,
                effective_muted,
            };
        }

        self.invalidate_pending_and_bump_local_gen();
        self.local_muted = preserved_user_mute;
        HostSyncResult {
            action: HostAction::StartOrRequestPermission,
            session_gen: self.session_gen,
            host_request_gen: self.host_request_gen,
            remote_muted: live_remote_muted,
            local_muted: preserved_user_mute,
            effective_muted,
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
            self.reconfig_paused = false;
            self.capture_active = false;
            self.active_session_gen = 0;
            self.active_host_request_gen = 0;
            self.clear_user_local_mute();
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
        self.reconfig_paused = false;
        self.capture_active = true;
        self.active_session_gen = started_session_gen;
        self.active_host_request_gen = started_host_request_gen;
        let preserved_user_mute =
            self.is_user_local_muted_for(started_session_gen, started_host_request_gen);
        if !preserved_user_mute {
            self.clear_user_local_mute();
        }
        self.local_muted = muted || preserved_user_mute;
        self.permission_pending = false;
        self.pending_permission_local_gen = 0;
    }

    pub fn on_capture_stopped(&mut self) {
        self.capture_active = false;
        self.active_session_gen = 0;
        self.active_host_request_gen = 0;
        if !self.has_preserved_user_local_mute() {
            self.clear_user_local_mute();
        }
    }

    pub fn on_true_background(&mut self) -> bool {
        self.in_foreground = false;
        self.reconfig_paused = false;
        let should_stop = self.capture_active || self.permission_pending;
        self.invalidate_pending_and_bump_local_gen();
        self.capture_active = false;
        self.active_session_gen = 0;
        self.active_host_request_gen = 0;
        if !self.has_preserved_user_local_mute() {
            self.clear_user_local_mute();
        }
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
        self.on_foreground_with_connection(
            live_streaming,
            live_streaming,
            live_session_gen,
            live_host_request_gen,
            live_host_requested,
            live_remote_muted,
        )
    }

    pub fn on_foreground_with_connection(
        &mut self,
        connected: bool,
        live_streaming: bool,
        live_session_gen: i64,
        live_host_request_gen: i64,
        live_host_requested: bool,
        live_remote_muted: bool,
    ) -> bool {
        self.in_foreground = true;
        if !connected || !live_streaming || live_session_gen <= 0 {
            let is_transient_reconfig = connected
                && live_session_gen > 0
                && live_host_requested
                && self.session_gen > 0
                && live_session_gen == self.session_gen
                && live_host_request_gen == self.host_request_gen
                && self.host_requested;
            self.session_streaming = false;
            self.invalidate_pending_and_bump_local_gen();
            if is_transient_reconfig {
                self.reconfig_paused = true;
                self.host_remote_muted = live_remote_muted;
                self.local_muted =
                    self.is_user_local_muted_for(self.session_gen, self.host_request_gen);
                return false;
            }
            self.reconfig_paused = false;
            self.session_gen = 0;
            self.host_request_gen = 0;
            self.host_requested = false;
            self.host_remote_muted = false;
            self.clear_user_local_mute();
            return false;
        }
        self.reconfig_paused = false;
        if self.session_gen != live_session_gen
            || self.host_request_gen != live_host_request_gen
            || !live_host_requested
        {
            self.clear_user_local_mute();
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
        self.local_muted = self.is_user_local_muted_for(self.session_gen, self.host_request_gen);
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
        self.reconfig_paused = false;
        self.session_streaming = false;
        self.session_gen = 0;
        self.host_request_gen = 0;
        self.host_requested = false;
        self.host_remote_muted = false;
        self.last_control_seq = 0;
        self.capture_active = false;
        self.active_session_gen = 0;
        self.active_host_request_gen = 0;
        self.clear_user_local_mute();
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

    #[inline]
    pub fn effective_muted(
        &self,
        target_session_gen: i64,
        target_host_request_gen: i64,
        remote_muted: bool,
    ) -> bool {
        remote_muted || self.is_user_local_muted_for(target_session_gen, target_host_request_gen)
    }

    pub fn set_local_muted(&mut self, muted: bool) {
        if self.capture_active {
            self.local_muted = muted;
            if muted {
                self.user_local_muted = true;
                self.user_local_muted_session_gen = self.active_session_gen;
                self.user_local_muted_host_request_gen = self.active_host_request_gen;
            } else {
                self.user_local_muted = false;
                self.user_local_muted_session_gen = 0;
                self.user_local_muted_host_request_gen = 0;
            }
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

    fn is_user_local_muted_for(
        &self,
        target_session_gen: i64,
        target_host_request_gen: i64,
    ) -> bool {
        self.user_local_muted
            && target_session_gen > 0
            && self.user_local_muted_session_gen == target_session_gen
            && self.user_local_muted_host_request_gen == target_host_request_gen
    }

    fn has_preserved_user_local_mute(&self) -> bool {
        self.host_requested && self.is_user_local_muted_for(self.session_gen, self.host_request_gen)
    }

    fn clear_user_local_mute(&mut self) {
        self.local_muted = false;
        self.user_local_muted = false;
        self.user_local_muted_session_gen = 0;
        self.user_local_muted_host_request_gen = 0;
    }

    fn invalidate_pending_and_bump_local_gen(&mut self) {
        self.permission_pending = false;
        self.pending_permission_local_gen = 0;
        self.local_request_gen += 1;
    }
}
