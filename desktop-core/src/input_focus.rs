use std::collections::BTreeMap;

/// How control focus entered a remote device (PRD 5.3).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum FocusEntryMode {
    /// Explicit hotkey transfers both pointer and keyboard immediately.
    Hotkey,
    /// Natural edge crossing transfers pointer first; keyboard transfers only on explicit primary click.
    NaturalEdgeCrossing,
}

/// Active remote focus state for a single authorized device.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct RemoteFocusState {
    pub device_id: String,
    pub session_gen: u64,
    pub auth_gen: u64,
    pub pointer_active: bool,
    pub keyboard_active: bool,
    pub entry_mode: FocusEntryMode,
}

/// Single-target focus ownership invariant: either local host or exactly one remote device.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub enum FocusOwner {
    #[default]
    LocalHost,
    Remote(RemoteFocusState),
}

/// Reason why remote focus ended or returned to the local host.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum FocusReleaseReason {
    UserReturned,
    SwitchedDevice,
    SwitchTargetRejected,
    EmergencyReclaim,
    DeviceDisconnected,
    SessionInvalidated,
    AuthRevoked,
    HostLockOrSleep,
    ControlHeartbeatTimeout,
}

impl FocusReleaseReason {
    pub const fn label(self) -> &'static str {
        match self {
            Self::UserReturned => "用户主动返回本机",
            Self::SwitchedDevice => "已切换至另一台设备",
            Self::SwitchTargetRejected => "目标设备切换失败，已安全返回本机",
            Self::EmergencyReclaim => "已紧急取回本机控制",
            Self::DeviceDisconnected => "设备已断开连接",
            Self::SessionInvalidated => "会话已失效",
            Self::AuthRevoked => "授权已撤销",
            Self::HostLockOrSleep => "电脑已锁屏或休眠",
            Self::ControlHeartbeatTimeout => "控制通道心跳超时",
        }
    }
}

/// Reason why entering a remote focus target was rejected.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum FocusRejectReason {
    EmptyDeviceId,
    InvalidGeneration,
    StaleAuthGeneration,
    ConsentInvalid,
    HidNotReady,
    HotkeyReclaimUnavailable,
    ControlChannelDown,
    EdgeCrossingUnverified,
}

/// Side effects emitted by state transitions (caller executes transport I/O outside lock).
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum FocusTransitionEffect {
    SendReleaseAll {
        device_id: String,
        session_gen: u64,
    },
    NotifyFocusLeft {
        device_id: String,
        session_gen: u64,
        reason: FocusReleaseReason,
    },
    NotifyFocusEntered {
        device_id: String,
        session_gen: u64,
        keyboard_active: bool,
    },
    RestoreLocalControl {
        reason: FocusReleaseReason,
    },
    InvalidateAuth {
        device_id: String,
        auth_gen: u64,
    },
}

/// Preconditions checked atomically before granting remote input focus.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct FocusEligibility {
    pub device_id: String,
    pub session_gen: u64,
    pub auth_gen: u64,
    pub consent_valid: bool,
    pub hid_ready: bool,
    pub hotkey_reclaim_available: bool,
    pub control_channel_alive: bool,
    pub edge_crossing_verified: bool,
}

/// Multi-device isolation and single input focus coordinator (T08 / PRD 5.2–5.3).
///
/// Guarantees:
/// - At most ONE remote device owns input focus at any time (ZERO broadcast).
/// - Switching A -> B always emits `SendReleaseAll(A)` + `NotifyFocusLeft(A)` before `NotifyFocusEntered(B)`.
/// - If switching to B is rejected while A is active, A is torn down and focus returns safely to `LocalHost`
///   (teardown effects are queued in `pending_effects` and retrievable via `drain_pending_effects()`).
/// - Emergency reclaim immediately resets `owner = LocalHost` without waiting for remote ACK.
/// - Revoked / invalidated auth generations permanently reject stale events for that `(device_id, auth_gen)`.
#[derive(Clone, Debug, Default)]
pub struct InputFocusCoordinator {
    owner: FocusOwner,
    revoked_auth_gens: BTreeMap<String, u64>,
    pending_effects: Vec<FocusTransitionEffect>,
}

impl InputFocusCoordinator {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn owner(&self) -> &FocusOwner {
        &self.owner
    }

    pub fn is_local(&self) -> bool {
        matches!(self.owner, FocusOwner::LocalHost)
    }

    pub fn active_remote_device(&self) -> Option<&str> {
        match &self.owner {
            FocusOwner::LocalHost => None,
            FocusOwner::Remote(state) => Some(state.device_id.as_str()),
        }
    }

    pub fn is_auth_revoked(&self, device_id: &str, auth_gen: u64) -> bool {
        self.revoked_auth_gens
            .get(device_id)
            .is_some_and(|&revoked| auth_gen <= revoked)
    }

    /// Drains side effects produced when a rejected switch safely returned focus to `LocalHost`.
    pub fn drain_pending_effects(&mut self) -> Vec<FocusTransitionEffect> {
        std::mem::take(&mut self.pending_effects)
    }

    fn validate_eligibility(
        &self,
        eligibility: &FocusEligibility,
        entry_mode: FocusEntryMode,
    ) -> Result<(), FocusRejectReason> {
        if eligibility.device_id.trim().is_empty() {
            return Err(FocusRejectReason::EmptyDeviceId);
        }
        if eligibility.session_gen == 0 || eligibility.auth_gen == 0 {
            return Err(FocusRejectReason::InvalidGeneration);
        }
        if self.is_auth_revoked(&eligibility.device_id, eligibility.auth_gen) {
            return Err(FocusRejectReason::StaleAuthGeneration);
        }
        if !eligibility.consent_valid {
            return Err(FocusRejectReason::ConsentInvalid);
        }
        if !eligibility.hid_ready {
            return Err(FocusRejectReason::HidNotReady);
        }
        if !eligibility.hotkey_reclaim_available {
            return Err(FocusRejectReason::HotkeyReclaimUnavailable);
        }
        if !eligibility.control_channel_alive {
            return Err(FocusRejectReason::ControlChannelDown);
        }
        if entry_mode == FocusEntryMode::NaturalEdgeCrossing && !eligibility.edge_crossing_verified
        {
            return Err(FocusRejectReason::EdgeCrossingUnverified);
        }
        Ok(())
    }

    /// Requests remote focus for `eligibility` using `entry_mode`.
    ///
    /// On error while another device was active, focus is safely returned to `LocalHost`
    /// and the teardown effects are recorded for `drain_pending_effects()`.
    pub fn enter_remote(
        &mut self,
        eligibility: FocusEligibility,
        entry_mode: FocusEntryMode,
    ) -> Result<Vec<FocusTransitionEffect>, FocusRejectReason> {
        if let Err(reason) = self.validate_eligibility(&eligibility, entry_mode) {
            if let FocusOwner::Remote(prev) = std::mem::take(&mut self.owner) {
                self.pending_effects
                    .push(FocusTransitionEffect::SendReleaseAll {
                        device_id: prev.device_id.clone(),
                        session_gen: prev.session_gen,
                    });
                self.pending_effects
                    .push(FocusTransitionEffect::NotifyFocusLeft {
                        device_id: prev.device_id,
                        session_gen: prev.session_gen,
                        reason: FocusReleaseReason::SwitchTargetRejected,
                    });
                self.pending_effects
                    .push(FocusTransitionEffect::RestoreLocalControl {
                        reason: FocusReleaseReason::SwitchTargetRejected,
                    });
            }
            return Err(reason);
        }

        let keyboard_active = entry_mode == FocusEntryMode::Hotkey;
        let mut effects = Vec::new();

        // Check if already focused on the exact same device/session/auth generation.
        if let FocusOwner::Remote(current) = &mut self.owner {
            if current.device_id == eligibility.device_id
                && current.session_gen == eligibility.session_gen
                && current.auth_gen == eligibility.auth_gen
            {
                if keyboard_active && !current.keyboard_active {
                    current.keyboard_active = true;
                    current.entry_mode = entry_mode;
                    effects.push(FocusTransitionEffect::NotifyFocusEntered {
                        device_id: current.device_id.clone(),
                        session_gen: current.session_gen,
                        keyboard_active: true,
                    });
                }
                return Ok(effects);
            }
        }

        // Switching from A -> B: always release and notify A BEFORE entering B.
        if let FocusOwner::Remote(prev) = std::mem::take(&mut self.owner) {
            effects.push(FocusTransitionEffect::SendReleaseAll {
                device_id: prev.device_id.clone(),
                session_gen: prev.session_gen,
            });
            effects.push(FocusTransitionEffect::NotifyFocusLeft {
                device_id: prev.device_id,
                session_gen: prev.session_gen,
                reason: FocusReleaseReason::SwitchedDevice,
            });
        }

        let device_id = eligibility.device_id;
        let session_gen = eligibility.session_gen;
        self.owner = FocusOwner::Remote(RemoteFocusState {
            device_id: device_id.clone(),
            session_gen,
            auth_gen: eligibility.auth_gen,
            pointer_active: true,
            keyboard_active,
            entry_mode,
        });
        effects.push(FocusTransitionEffect::NotifyFocusEntered {
            device_id,
            session_gen,
            keyboard_active,
        });
        Ok(effects)
    }

    /// Explicit primary click promotes keyboard focus in `NaturalEdgeCrossing` mode.
    /// Returns `true` only when `keyboard_active` transitions from `false` to `true`.
    pub fn on_primary_click_in_remote(&mut self, device_id: &str, auth_gen: u64) -> bool {
        if self.is_auth_revoked(device_id, auth_gen) {
            return false;
        }
        if let FocusOwner::Remote(state) = &mut self.owner {
            if state.device_id == device_id
                && state.auth_gen == auth_gen
                && state.pointer_active
                && !state.keyboard_active
            {
                state.keyboard_active = true;
                return true;
            }
        }
        false
    }

    /// Hover and scroll never transfer keyboard focus (PRD 5.3).
    pub fn on_hover_or_scroll_in_remote(&mut self, _device_id: &str, _auth_gen: u64) -> bool {
        false
    }

    /// Immediately restores local control first (zero dependence on remote ACK).
    pub fn reclaim_local_emergency(
        &mut self,
        reason: FocusReleaseReason,
    ) -> Vec<FocusTransitionEffect> {
        let prev = std::mem::take(&mut self.owner);
        let mut effects = Vec::new();
        if let FocusOwner::Remote(remote) = prev {
            effects.push(FocusTransitionEffect::SendReleaseAll {
                device_id: remote.device_id.clone(),
                session_gen: remote.session_gen,
            });
            effects.push(FocusTransitionEffect::NotifyFocusLeft {
                device_id: remote.device_id,
                session_gen: remote.session_gen,
                reason,
            });
        }
        effects.push(FocusTransitionEffect::RestoreLocalControl { reason });
        effects
    }

    fn clear_active_and_invalidate(
        &mut self,
        remote: RemoteFocusState,
        reason: FocusReleaseReason,
    ) -> Vec<FocusTransitionEffect> {
        self.record_revoked_auth(&remote.device_id, remote.auth_gen);
        vec![
            FocusTransitionEffect::SendReleaseAll {
                device_id: remote.device_id.clone(),
                session_gen: remote.session_gen,
            },
            FocusTransitionEffect::NotifyFocusLeft {
                device_id: remote.device_id.clone(),
                session_gen: remote.session_gen,
                reason,
            },
            FocusTransitionEffect::InvalidateAuth {
                device_id: remote.device_id,
                auth_gen: remote.auth_gen,
            },
            FocusTransitionEffect::RestoreLocalControl { reason },
        ]
    }

    fn record_revoked_auth(&mut self, device_id: &str, auth_gen: u64) {
        self.revoked_auth_gens
            .entry(device_id.to_string())
            .and_modify(|existing| {
                if auth_gen > *existing {
                    *existing = auth_gen;
                }
            })
            .or_insert(auth_gen);
    }

    pub fn on_device_disconnected(&mut self, device_id: &str) -> Vec<FocusTransitionEffect> {
        let matches = matches!(
            &self.owner,
            FocusOwner::Remote(state) if state.device_id == device_id
        );
        if matches {
            if let FocusOwner::Remote(remote) = std::mem::take(&mut self.owner) {
                return self
                    .clear_active_and_invalidate(remote, FocusReleaseReason::DeviceDisconnected);
            }
        }
        Vec::new()
    }

    pub fn on_session_invalidated(
        &mut self,
        device_id: &str,
        session_gen: u64,
    ) -> Vec<FocusTransitionEffect> {
        let matches = matches!(
            &self.owner,
            FocusOwner::Remote(state) if state.device_id == device_id && state.session_gen == session_gen
        );
        if matches {
            if let FocusOwner::Remote(remote) = std::mem::take(&mut self.owner) {
                return self
                    .clear_active_and_invalidate(remote, FocusReleaseReason::SessionInvalidated);
            }
        }
        Vec::new()
    }

    pub fn on_auth_revoked(
        &mut self,
        device_id: &str,
        auth_gen: u64,
    ) -> Vec<FocusTransitionEffect> {
        self.record_revoked_auth(device_id, auth_gen);
        let matches = matches!(
            &self.owner,
            FocusOwner::Remote(state) if state.device_id == device_id && state.auth_gen <= auth_gen
        );
        if matches {
            if let FocusOwner::Remote(remote) = std::mem::take(&mut self.owner) {
                let mut effects =
                    self.clear_active_and_invalidate(remote, FocusReleaseReason::AuthRevoked);
                if let Some(last) = effects.iter_mut().find_map(|e| match e {
                    FocusTransitionEffect::InvalidateAuth { auth_gen: g, .. } => Some(g),
                    _ => None,
                }) {
                    *last = auth_gen;
                }
                return effects;
            }
        }
        vec![FocusTransitionEffect::InvalidateAuth {
            device_id: device_id.to_string(),
            auth_gen,
        }]
    }

    pub fn on_host_lock_or_sleep(&mut self) -> Vec<FocusTransitionEffect> {
        if let FocusOwner::Remote(remote) = std::mem::take(&mut self.owner) {
            return self.clear_active_and_invalidate(remote, FocusReleaseReason::HostLockOrSleep);
        }
        Vec::new()
    }

    pub fn on_control_heartbeat_timeout(&mut self, device_id: &str) -> Vec<FocusTransitionEffect> {
        let matches = matches!(
            &self.owner,
            FocusOwner::Remote(state) if state.device_id == device_id
        );
        if matches {
            if let FocusOwner::Remote(remote) = std::mem::take(&mut self.owner) {
                return self.clear_active_and_invalidate(
                    remote,
                    FocusReleaseReason::ControlHeartbeatTimeout,
                );
            }
        }
        Vec::new()
    }

    /// Strict gate checked before forwarding any pointer HID event.
    pub fn should_forward_pointer(&self, device_id: &str, auth_gen: u64) -> bool {
        if self.is_auth_revoked(device_id, auth_gen) {
            return false;
        }
        matches!(
            &self.owner,
            FocusOwner::Remote(state)
                if state.device_id == device_id
                    && state.auth_gen == auth_gen
                    && state.pointer_active
        )
    }

    /// Strict gate checked before forwarding any keyboard HID event.
    pub fn should_forward_keyboard(&self, device_id: &str, auth_gen: u64) -> bool {
        if self.is_auth_revoked(device_id, auth_gen) {
            return false;
        }
        matches!(
            &self.owner,
            FocusOwner::Remote(state)
                if state.device_id == device_id
                    && state.auth_gen == auth_gen
                    && state.keyboard_active
        )
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn eligible(device_id: &str, session_gen: u64, auth_gen: u64) -> FocusEligibility {
        FocusEligibility {
            device_id: device_id.to_string(),
            session_gen,
            auth_gen,
            consent_valid: true,
            hid_ready: true,
            hotkey_reclaim_available: true,
            control_channel_alive: true,
            edge_crossing_verified: true,
        }
    }

    #[test]
    fn hotkey_entry_activates_pointer_and_keyboard_immediately() {
        let mut coord = InputFocusCoordinator::new();
        assert!(coord.is_local());
        assert!(!coord.should_forward_pointer("A", 1));
        assert!(!coord.should_forward_keyboard("A", 1));

        let effects = coord
            .enter_remote(eligible("A", 10, 1), FocusEntryMode::Hotkey)
            .unwrap();
        assert_eq!(
            effects,
            vec![FocusTransitionEffect::NotifyFocusEntered {
                device_id: "A".to_string(),
                session_gen: 10,
                keyboard_active: true,
            }]
        );
        assert!(coord.should_forward_pointer("A", 1));
        assert!(coord.should_forward_keyboard("A", 1));
        // Wrong device or wrong auth_gen is strictly blocked (no broadcast).
        assert!(!coord.should_forward_pointer("B", 1));
        assert!(!coord.should_forward_keyboard("A", 2));
    }

    #[test]
    fn natural_edge_crossing_transfers_keyboard_only_on_primary_click() {
        let mut coord = InputFocusCoordinator::new();
        let effects = coord
            .enter_remote(eligible("A", 10, 1), FocusEntryMode::NaturalEdgeCrossing)
            .unwrap();
        assert_eq!(
            effects,
            vec![FocusTransitionEffect::NotifyFocusEntered {
                device_id: "A".to_string(),
                session_gen: 10,
                keyboard_active: false,
            }]
        );
        assert!(coord.should_forward_pointer("A", 1));
        assert!(!coord.should_forward_keyboard("A", 1));

        // Hover / scroll do NOT transfer keyboard focus.
        assert!(!coord.on_hover_or_scroll_in_remote("A", 1));
        assert!(!coord.should_forward_keyboard("A", 1));

        // Click for wrong device / auth_gen does nothing.
        assert!(!coord.on_primary_click_in_remote("B", 1));
        assert!(!coord.on_primary_click_in_remote("A", 99));
        assert!(!coord.should_forward_keyboard("A", 1));

        // Explicit primary click promotes keyboard focus.
        assert!(coord.on_primary_click_in_remote("A", 1));
        assert!(coord.should_forward_keyboard("A", 1));
        // Second click is idempotent.
        assert!(!coord.on_primary_click_in_remote("A", 1));
    }

    #[test]
    fn switching_device_releases_old_before_entering_new() {
        let mut coord = InputFocusCoordinator::new();
        coord
            .enter_remote(eligible("A", 1, 1), FocusEntryMode::Hotkey)
            .unwrap();

        let effects = coord
            .enter_remote(eligible("B", 2, 1), FocusEntryMode::Hotkey)
            .unwrap();
        assert_eq!(
            effects,
            vec![
                FocusTransitionEffect::SendReleaseAll {
                    device_id: "A".to_string(),
                    session_gen: 1,
                },
                FocusTransitionEffect::NotifyFocusLeft {
                    device_id: "A".to_string(),
                    session_gen: 1,
                    reason: FocusReleaseReason::SwitchedDevice,
                },
                FocusTransitionEffect::NotifyFocusEntered {
                    device_id: "B".to_string(),
                    session_gen: 2,
                    keyboard_active: true,
                },
            ]
        );
        assert!(!coord.should_forward_pointer("A", 1));
        assert!(!coord.should_forward_keyboard("A", 1));
        assert!(coord.should_forward_pointer("B", 1));
        assert!(coord.should_forward_keyboard("B", 1));
    }

    #[test]
    fn rejected_switch_from_a_to_b_returns_safely_to_local() {
        let mut coord = InputFocusCoordinator::new();
        coord
            .enter_remote(eligible("A", 1, 1), FocusEntryMode::Hotkey)
            .unwrap();

        let mut bad_b = eligible("B", 2, 1);
        bad_b.consent_valid = false;
        let err = coord
            .enter_remote(bad_b, FocusEntryMode::Hotkey)
            .unwrap_err();
        assert_eq!(err, FocusRejectReason::ConsentInvalid);
        assert!(coord.is_local());
        assert!(!coord.should_forward_pointer("A", 1));
        assert!(!coord.should_forward_pointer("B", 1));

        let pending = coord.drain_pending_effects();
        assert_eq!(
            pending,
            vec![
                FocusTransitionEffect::SendReleaseAll {
                    device_id: "A".to_string(),
                    session_gen: 1,
                },
                FocusTransitionEffect::NotifyFocusLeft {
                    device_id: "A".to_string(),
                    session_gen: 1,
                    reason: FocusReleaseReason::SwitchTargetRejected,
                },
                FocusTransitionEffect::RestoreLocalControl {
                    reason: FocusReleaseReason::SwitchTargetRejected,
                },
            ]
        );
    }

    #[test]
    fn enter_remote_validates_all_preconditions() {
        let mut coord = InputFocusCoordinator::new();

        let mut e = eligible("", 1, 1);
        assert_eq!(
            coord.enter_remote(e, FocusEntryMode::Hotkey),
            Err(FocusRejectReason::EmptyDeviceId)
        );

        e = eligible("A", 0, 1);
        assert_eq!(
            coord.enter_remote(e, FocusEntryMode::Hotkey),
            Err(FocusRejectReason::InvalidGeneration)
        );

        e = eligible("A", 1, 1);
        e.consent_valid = false;
        assert_eq!(
            coord.enter_remote(e, FocusEntryMode::Hotkey),
            Err(FocusRejectReason::ConsentInvalid)
        );

        e = eligible("A", 1, 1);
        e.hid_ready = false;
        assert_eq!(
            coord.enter_remote(e, FocusEntryMode::Hotkey),
            Err(FocusRejectReason::HidNotReady)
        );

        e = eligible("A", 1, 1);
        e.hotkey_reclaim_available = false;
        assert_eq!(
            coord.enter_remote(e, FocusEntryMode::Hotkey),
            Err(FocusRejectReason::HotkeyReclaimUnavailable)
        );

        e = eligible("A", 1, 1);
        e.control_channel_alive = false;
        assert_eq!(
            coord.enter_remote(e, FocusEntryMode::Hotkey),
            Err(FocusRejectReason::ControlChannelDown)
        );

        e = eligible("A", 1, 1);
        e.edge_crossing_verified = false;
        assert_eq!(
            coord.enter_remote(e.clone(), FocusEntryMode::NaturalEdgeCrossing),
            Err(FocusRejectReason::EdgeCrossingUnverified)
        );
        // Hotkey entry is still allowed when only edge crossing is unverified.
        assert!(coord.enter_remote(e, FocusEntryMode::Hotkey).is_ok());
    }

    #[test]
    fn emergency_reclaim_is_immediate_without_ack() {
        let mut coord = InputFocusCoordinator::new();
        coord
            .enter_remote(eligible("A", 5, 2), FocusEntryMode::Hotkey)
            .unwrap();

        let effects = coord.reclaim_local_emergency(FocusReleaseReason::EmergencyReclaim);
        assert!(coord.is_local());
        assert!(!coord.should_forward_pointer("A", 2));
        assert!(!coord.should_forward_keyboard("A", 2));
        assert_eq!(
            effects,
            vec![
                FocusTransitionEffect::SendReleaseAll {
                    device_id: "A".to_string(),
                    session_gen: 5,
                },
                FocusTransitionEffect::NotifyFocusLeft {
                    device_id: "A".to_string(),
                    session_gen: 5,
                    reason: FocusReleaseReason::EmergencyReclaim,
                },
                FocusTransitionEffect::RestoreLocalControl {
                    reason: FocusReleaseReason::EmergencyReclaim,
                },
            ]
        );
    }

    #[test]
    fn disconnect_revocation_lock_and_heartbeat_isolate_devices_and_invalidate_auth() {
        // Disconnect B must not affect active A.
        let mut coord = InputFocusCoordinator::new();
        coord
            .enter_remote(eligible("A", 1, 10), FocusEntryMode::Hotkey)
            .unwrap();
        assert!(coord.on_device_disconnected("B").is_empty());
        assert_eq!(coord.active_remote_device(), Some("A"));

        // Stale session invalidation for A must not affect session 1.
        assert!(coord.on_session_invalidated("A", 99).is_empty());
        assert_eq!(coord.active_remote_device(), Some("A"));

        // Heartbeat timeout on A clears focus and invalidates auth_gen 10.
        let effects = coord.on_control_heartbeat_timeout("A");
        assert!(coord.is_local());
        assert!(effects.iter().any(|e| matches!(
            e,
            FocusTransitionEffect::InvalidateAuth {
                device_id,
                auth_gen: 10
            } if device_id == "A"
        )));
        assert_eq!(
            coord.enter_remote(eligible("A", 2, 10), FocusEntryMode::Hotkey),
            Err(FocusRejectReason::StaleAuthGeneration)
        );
        // Newer auth_gen 11 works.
        assert!(coord
            .enter_remote(eligible("A", 2, 11), FocusEntryMode::Hotkey)
            .is_ok());

        // Host lock/sleep clears focus and invalidates auth_gen 11.
        let lock_effects = coord.on_host_lock_or_sleep();
        assert!(coord.is_local());
        assert!(lock_effects.iter().any(|e| matches!(
            e,
            FocusTransitionEffect::RestoreLocalControl {
                reason: FocusReleaseReason::HostLockOrSleep
            }
        )));
        assert_eq!(
            coord.enter_remote(eligible("A", 3, 11), FocusEntryMode::Hotkey),
            Err(FocusRejectReason::StaleAuthGeneration)
        );

        // Explicit auth revocation blocks current and older generations.
        coord
            .enter_remote(eligible("A", 3, 12), FocusEntryMode::Hotkey)
            .unwrap();
        let rev_effects = coord.on_auth_revoked("A", 15);
        assert!(coord.is_local());
        assert!(rev_effects.iter().any(|e| matches!(
            e,
            FocusTransitionEffect::InvalidateAuth {
                device_id,
                auth_gen: 15
            } if device_id == "A"
        )));
        assert_eq!(
            coord.enter_remote(eligible("A", 4, 15), FocusEntryMode::Hotkey),
            Err(FocusRejectReason::StaleAuthGeneration)
        );
        assert!(coord
            .enter_remote(eligible("A", 4, 16), FocusEntryMode::Hotkey)
            .is_ok());
    }
}
