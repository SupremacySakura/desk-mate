use crate::capability::TransportKind;
use crate::readiness::WorkMode;

/// User-facing transport label defined in PRD 4.2.
pub const fn transport_label(kind: TransportKind) -> &'static str {
    match kind {
        TransportKind::UsbNet => "高速有线",
        TransportKind::UsbAoa => "USB 直连",
        TransportKind::LanWifi => "无线连接",
        TransportKind::None => "未连接",
    }
}

/// Default transport priority defined in PRD 4.2 (`UsbNet > UsbAoa > LanWifi`).
pub const fn transport_default_priority(kind: TransportKind) -> u8 {
    match kind {
        TransportKind::UsbNet => 1,
        TransportKind::UsbAoa => 2,
        TransportKind::LanWifi => 3,
        TransportKind::None => u8::MAX,
    }
}

/// Runtime candidate transport offered for a device.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct TransportCandidate {
    pub kind: TransportKind,
    pub link_id: String,
    pub available: bool,
    pub trusted: bool,
    pub user_enabled: bool,
    pub is_active_healthy: bool,
    pub is_probing: bool,
    pub supports_aoa_hid_verified: bool,
    pub stable_device_identity: Option<String>,
}

/// Request evaluated by `select_compatible_transport`.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct TransportSelectionRequest {
    pub target_mode: WorkMode,
    pub explicit_user_choice: Option<TransportKind>,
    pub manual_connect_only: bool,
    pub candidates: Vec<TransportCandidate>,
}

/// Explicit reason why a candidate transport was rejected or deferred.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum TransportIncompatibilityReason {
    KindIsNone,
    Unavailable,
    Untrusted,
    DisabledByUser,
    InputShareRequiresUsbAoa,
    AoaHidNotVerified,
    ProbingOnlyCannotPreemptActive,
}

impl TransportIncompatibilityReason {
    pub const fn label(self) -> &'static str {
        match self {
            Self::KindIsNone => "未指定有效链路",
            Self::Unavailable => "链路当前不可用",
            Self::Untrusted => "链路尚未通过信任校验",
            Self::DisabledByUser => "用户已关闭该链路",
            Self::InputShareRequiresUsbAoa => "键鼠共享仅支持 USB 直连（AOA HID）",
            Self::AoaHidNotVerified => "当前 USB 直连尚未通过 AOA HID 能力验证",
            Self::ProbingOnlyCannotPreemptActive => "探测中的链路不能抢占已稳定的活跃会话",
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct RejectedCandidate {
    pub kind: TransportKind,
    pub link_id: String,
    pub reason: TransportIncompatibilityReason,
    pub detail: String,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum TransportSelectionStatus {
    Selected {
        link_id: String,
        kind: TransportKind,
        preserved_active: bool,
        reason: String,
    },
    /// User enabled manual-only connect and has not chosen a transport explicitly.
    AwaitingUserChoice {
        reason: String,
    },
    /// Explicit user choice conflicts with availability, trust, switch, or mode constraints.
    /// User preference is NEVER silently reset.
    ExplicitChoiceConflict {
        requested: TransportKind,
        reason: TransportIncompatibilityReason,
        detail: String,
        preserves_user_preference: bool,
    },
    NoCompatibleTransport {
        reason: String,
    },
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct TransportSelectionResult {
    pub status: TransportSelectionStatus,
    /// Always preserved verbatim from `TransportSelectionRequest::explicit_user_choice`.
    pub preserved_user_choice: Option<TransportKind>,
    pub compatible_candidates: Vec<TransportCandidate>,
    pub rejected: Vec<RejectedCandidate>,
}

fn check_candidate_compatibility(
    candidate: &TransportCandidate,
    target_mode: WorkMode,
) -> Result<(), TransportIncompatibilityReason> {
    if candidate.kind == TransportKind::None {
        return Err(TransportIncompatibilityReason::KindIsNone);
    }
    if !candidate.available {
        return Err(TransportIncompatibilityReason::Unavailable);
    }
    if !candidate.trusted {
        return Err(TransportIncompatibilityReason::Untrusted);
    }
    if !candidate.user_enabled {
        return Err(TransportIncompatibilityReason::DisabledByUser);
    }
    if target_mode == WorkMode::InputShare {
        if candidate.kind != TransportKind::UsbAoa {
            return Err(TransportIncompatibilityReason::InputShareRequiresUsbAoa);
        }
        if !candidate.supports_aoa_hid_verified {
            return Err(TransportIncompatibilityReason::AoaHidNotVerified);
        }
    }
    Ok(())
}

/// Evaluates compatible transports with strict rules (PRD 4.2, T15):
/// 1. Filter by `available && trusted && user_enabled` and mode compatibility.
/// 2. `WorkMode::InputShare` ONLY accepts `UsbAoa` with `supports_aoa_hid_verified == true`.
/// 3. Active, healthy, mode-compatible sessions are NEVER preempted by probing transports.
/// 4. Explicit user choice overrides default priority (`UsbNet > UsbAoa > LanWifi`) when compatible.
/// 5. Conflicts with an explicit choice report exact reasons without resetting user preference.
pub fn select_compatible_transport(req: &TransportSelectionRequest) -> TransportSelectionResult {
    let mut compatible = Vec::new();
    let mut rejected = Vec::new();

    for c in &req.candidates {
        match check_candidate_compatibility(c, req.target_mode) {
            Ok(()) => compatible.push(c.clone()),
            Err(reason) => rejected.push(RejectedCandidate {
                kind: c.kind,
                link_id: c.link_id.clone(),
                reason,
                detail: format!("{}：{}", transport_label(c.kind), reason.label()),
            }),
        }
    }

    compatible.sort_by(|a, b| {
        transport_default_priority(a.kind)
            .cmp(&transport_default_priority(b.kind))
            .then_with(|| b.is_active_healthy.cmp(&a.is_active_healthy))
            .then_with(|| a.is_probing.cmp(&b.is_probing))
            .then_with(|| a.link_id.cmp(&b.link_id))
    });

    let active_healthy = compatible.iter().find(|c| c.is_active_healthy).cloned();

    // Case 1: Explicit user choice overrides default priority when compatible.
    if let Some(requested) = req.explicit_user_choice {
        let matching: Vec<&TransportCandidate> =
            compatible.iter().filter(|c| c.kind == requested).collect();

        if matching.is_empty() {
            let reason =
                if req.target_mode == WorkMode::InputShare && requested != TransportKind::UsbAoa {
                    TransportIncompatibilityReason::InputShareRequiresUsbAoa
                } else {
                    rejected
                        .iter()
                        .find(|r| r.kind == requested)
                        .map(|r| r.reason)
                        .unwrap_or(TransportIncompatibilityReason::Unavailable)
                };
            let detail = format!(
                "已保留你指定的{}偏好，但当前不可用于{}：{}",
                transport_label(requested),
                req.target_mode.label(),
                reason.label()
            );
            return TransportSelectionResult {
                status: TransportSelectionStatus::ExplicitChoiceConflict {
                    requested,
                    reason,
                    detail,
                    preserves_user_preference: true,
                },
                preserved_user_choice: req.explicit_user_choice,
                compatible_candidates: compatible,
                rejected,
            };
        }

        // Prefer an active healthy matching link, then a non-probing ready link.
        if let Some(chosen) = matching.iter().find(|c| c.is_active_healthy) {
            return TransportSelectionResult {
                status: TransportSelectionStatus::Selected {
                    link_id: chosen.link_id.clone(),
                    kind: chosen.kind,
                    preserved_active: true,
                    reason: format!("已保持当前指定的{}活跃连接", transport_label(chosen.kind)),
                },
                preserved_user_choice: req.explicit_user_choice,
                compatible_candidates: compatible,
                rejected,
            };
        }

        if let Some(chosen) = matching.iter().find(|c| !c.is_probing) {
            return TransportSelectionResult {
                status: TransportSelectionStatus::Selected {
                    link_id: chosen.link_id.clone(),
                    kind: chosen.kind,
                    preserved_active: false,
                    reason: format!("已按你的指定优先选择{}", transport_label(chosen.kind)),
                },
                preserved_user_choice: req.explicit_user_choice,
                compatible_candidates: compatible,
                rejected,
            };
        }

        // Only probing candidates match the user choice: never preempt an active healthy session.
        let probing = matching[0];
        if let Some(active) = active_healthy {
            rejected.push(RejectedCandidate {
                kind: probing.kind,
                link_id: probing.link_id.clone(),
                reason: TransportIncompatibilityReason::ProbingOnlyCannotPreemptActive,
                detail: format!(
                    "{}仍在探测中，已保留当前稳定的{}会话",
                    transport_label(probing.kind),
                    transport_label(active.kind)
                ),
            });
            return TransportSelectionResult {
                status: TransportSelectionStatus::Selected {
                    link_id: active.link_id,
                    kind: active.kind,
                    preserved_active: true,
                    reason: format!(
                        "{}仍在探测中，暂不抢占已稳定的{}会话",
                        transport_label(probing.kind),
                        transport_label(active.kind)
                    ),
                },
                preserved_user_choice: req.explicit_user_choice,
                compatible_candidates: compatible,
                rejected,
            };
        }

        return TransportSelectionResult {
            status: TransportSelectionStatus::Selected {
                link_id: probing.link_id.clone(),
                kind: probing.kind,
                preserved_active: false,
                reason: format!("已按指定选择探测中的{}", transport_label(probing.kind)),
            },
            preserved_user_choice: req.explicit_user_choice,
            compatible_candidates: compatible,
            rejected,
        };
    }

    // Case 2: No explicit user choice — preserve already active healthy compatible session.
    if let Some(active) = active_healthy {
        for c in &compatible {
            if c.is_probing && c.link_id != active.link_id {
                rejected.push(RejectedCandidate {
                    kind: c.kind,
                    link_id: c.link_id.clone(),
                    reason: TransportIncompatibilityReason::ProbingOnlyCannotPreemptActive,
                    detail: format!(
                        "{}仍在探测中，不会抢占当前稳定的{}会话",
                        transport_label(c.kind),
                        transport_label(active.kind)
                    ),
                });
            }
        }
        return TransportSelectionResult {
            status: TransportSelectionStatus::Selected {
                link_id: active.link_id,
                kind: active.kind,
                preserved_active: true,
                reason: format!("已保持当前稳定的{}会话", transport_label(active.kind)),
            },
            preserved_user_choice: req.explicit_user_choice,
            compatible_candidates: compatible,
            rejected,
        };
    }

    if compatible.is_empty() {
        return TransportSelectionResult {
            status: TransportSelectionStatus::NoCompatibleTransport {
                reason: format!("当前没有可用于{}的兼容链路", req.target_mode.label()),
            },
            preserved_user_choice: req.explicit_user_choice,
            compatible_candidates: compatible,
            rejected,
        };
    }

    // Respect manual-connect-only preference when there is no active session or explicit choice.
    if req.manual_connect_only {
        return TransportSelectionResult {
            status: TransportSelectionStatus::AwaitingUserChoice {
                reason: "已启用仅手动连接，请主动选择兼容链路后连接".to_string(),
            },
            preserved_user_choice: req.explicit_user_choice,
            compatible_candidates: compatible,
            rejected,
        };
    }

    // Default priority order: non-probing highest-priority candidate first, else highest probing.
    let chosen = compatible
        .iter()
        .find(|c| !c.is_probing)
        .unwrap_or(&compatible[0])
        .clone();

    TransportSelectionResult {
        status: TransportSelectionStatus::Selected {
            link_id: chosen.link_id,
            kind: chosen.kind,
            preserved_active: false,
            reason: format!("已自动选择{}", transport_label(chosen.kind)),
        },
        preserved_user_choice: req.explicit_user_choice,
        compatible_candidates: compatible,
        rejected,
    }
}

/// Returns `true` ONLY when both endpoints carry non-empty, verified, identical stable IDs.
/// Ambiguous or missing identities keep devices separate (PRD 4.2, T15).
pub fn can_merge_same_device(id_a: Option<&str>, id_b: Option<&str>) -> bool {
    match (id_a.map(str::trim), id_b.map(str::trim)) {
        (Some(a), Some(b)) if !a.is_empty() && !b.is_empty() => a == b,
        _ => false,
    }
}

// ---------------------------------------------------------------------------
// Safe Transport Switch Transaction
// ---------------------------------------------------------------------------

/// User-facing impact warnings shown before confirming a transport switch (PRD 4.2).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct TransportSwitchImpact {
    pub disables_usb_tethering: bool,
    pub interrupts_video: bool,
    pub requires_reauth: bool,
    pub summary: String,
}

impl TransportSwitchImpact {
    pub fn compute(
        from: TransportKind,
        to: TransportKind,
        from_mode: WorkMode,
        to_mode: WorkMode,
    ) -> Self {
        let disables_usb_tethering = from == TransportKind::UsbNet && to == TransportKind::UsbAoa;
        let interrupts_video = (from != to && from_mode.is_video_mode())
            || (from_mode.is_video_mode() && !to_mode.is_video_mode());
        let requires_reauth = (from != to && to == TransportKind::UsbAoa)
            || (to_mode == WorkMode::InputShare && from_mode != WorkMode::InputShare);

        let mut parts = Vec::new();
        if disables_usb_tethering {
            parts.push("需要关闭 USB 网络共享并改变 USB 工作模式");
        }
        if interrupts_video {
            parts.push("当前视频画面将短暂中断");
        }
        if requires_reauth {
            parts.push("切换后需要重新完成授权");
        }
        let summary = if parts.is_empty() {
            format!("从{}切换至{}", transport_label(from), transport_label(to))
        } else {
            parts.join("；")
        };

        Self {
            disables_usb_tethering,
            interrupts_video,
            requires_reauth,
            summary,
        }
    }

    pub fn requires_confirmation(&self) -> bool {
        self.disables_usb_tethering || self.interrupts_video || self.requires_reauth
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum SwitchState {
    PendingConfirmation,
    ConfirmedSwitching,
    Cancelled,
    Succeeded {
        active_transport: TransportKind,
        active_link_id: String,
    },
    RolledBack {
        restored_transport: TransportKind,
        restored_link_id: String,
        failure_reason: String,
    },
    FailedUnrecoverable {
        reason: String,
        retry_action_label: &'static str,
    },
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum SwitchOutcome {
    Confirmed {
        target_transport: TransportKind,
        target_link_id: String,
    },
    CancelledKeepPrevious {
        active_transport: TransportKind,
        active_link_id: String,
    },
    Completed {
        active_transport: TransportKind,
        active_link_id: String,
    },
    RollbackToPrevious {
        previous_transport: TransportKind,
        previous_link_id: String,
        failure_reason: String,
    },
    FailedUnrecoverable {
        reason: String,
        retry_action_label: &'static str,
    },
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum SwitchTransactionError {
    InvalidTransition,
}

/// Coordinates a safe, cancellable, rollback-capable transport switch (PRD 4.2, C07).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct TransportSwitchTransaction {
    previous_transport: TransportKind,
    previous_link_id: String,
    target_transport: TransportKind,
    target_link_id: String,
    impact: TransportSwitchImpact,
    state: SwitchState,
}

impl TransportSwitchTransaction {
    pub fn plan(
        previous_transport: TransportKind,
        previous_link_id: impl Into<String>,
        target_transport: TransportKind,
        target_link_id: impl Into<String>,
        from_mode: WorkMode,
        to_mode: WorkMode,
    ) -> Self {
        let impact = TransportSwitchImpact::compute(
            previous_transport,
            target_transport,
            from_mode,
            to_mode,
        );
        Self {
            previous_transport,
            previous_link_id: previous_link_id.into(),
            target_transport,
            target_link_id: target_link_id.into(),
            impact,
            state: SwitchState::PendingConfirmation,
        }
    }

    pub fn impact(&self) -> &TransportSwitchImpact {
        &self.impact
    }

    pub fn state(&self) -> &SwitchState {
        &self.state
    }

    /// Returns the currently active transport without disturbing the previous session
    /// until `complete_success` commits the switch.
    pub fn active_transport(&self) -> TransportKind {
        match &self.state {
            SwitchState::Succeeded {
                active_transport, ..
            } => *active_transport,
            SwitchState::RolledBack {
                restored_transport, ..
            } => *restored_transport,
            SwitchState::FailedUnrecoverable { .. } => TransportKind::None,
            SwitchState::PendingConfirmation
            | SwitchState::ConfirmedSwitching
            | SwitchState::Cancelled => self.previous_transport,
        }
    }

    pub fn active_link_id(&self) -> Option<&str> {
        match &self.state {
            SwitchState::Succeeded { active_link_id, .. } => Some(active_link_id.as_str()),
            SwitchState::RolledBack {
                restored_link_id, ..
            } => Some(restored_link_id.as_str()),
            SwitchState::FailedUnrecoverable { .. } => None,
            SwitchState::PendingConfirmation
            | SwitchState::ConfirmedSwitching
            | SwitchState::Cancelled => {
                if self.previous_transport == TransportKind::None {
                    None
                } else {
                    Some(self.previous_link_id.as_str())
                }
            }
        }
    }

    pub fn confirm(&mut self) -> Result<SwitchOutcome, SwitchTransactionError> {
        if !matches!(self.state, SwitchState::PendingConfirmation) {
            return Err(SwitchTransactionError::InvalidTransition);
        }
        self.state = SwitchState::ConfirmedSwitching;
        Ok(SwitchOutcome::Confirmed {
            target_transport: self.target_transport,
            target_link_id: self.target_link_id.clone(),
        })
    }

    /// Cancels the pending switch, leaving the previous active transport completely untouched.
    pub fn cancel(&mut self) -> Result<SwitchOutcome, SwitchTransactionError> {
        if !matches!(self.state, SwitchState::PendingConfirmation) {
            return Err(SwitchTransactionError::InvalidTransition);
        }
        self.state = SwitchState::Cancelled;
        Ok(SwitchOutcome::CancelledKeepPrevious {
            active_transport: self.previous_transport,
            active_link_id: self.previous_link_id.clone(),
        })
    }

    pub fn complete_success(&mut self) -> Result<SwitchOutcome, SwitchTransactionError> {
        if !matches!(self.state, SwitchState::ConfirmedSwitching) {
            return Err(SwitchTransactionError::InvalidTransition);
        }
        self.state = SwitchState::Succeeded {
            active_transport: self.target_transport,
            active_link_id: self.target_link_id.clone(),
        };
        Ok(SwitchOutcome::Completed {
            active_transport: self.target_transport,
            active_link_id: self.target_link_id.clone(),
        })
    }

    /// Handles switch failure by rolling back to the previous usable transport if possible,
    /// or surfacing an explicit unrecoverable failure with a retry action.
    pub fn complete_failure(
        &mut self,
        reason: impl Into<String>,
        previous_still_restorable: bool,
    ) -> Result<SwitchOutcome, SwitchTransactionError> {
        if !matches!(self.state, SwitchState::ConfirmedSwitching) {
            return Err(SwitchTransactionError::InvalidTransition);
        }
        let failure_reason = reason.into();
        if previous_still_restorable && self.previous_transport != TransportKind::None {
            self.state = SwitchState::RolledBack {
                restored_transport: self.previous_transport,
                restored_link_id: self.previous_link_id.clone(),
                failure_reason: failure_reason.clone(),
            };
            Ok(SwitchOutcome::RollbackToPrevious {
                previous_transport: self.previous_transport,
                previous_link_id: self.previous_link_id.clone(),
                failure_reason,
            })
        } else {
            self.state = SwitchState::FailedUnrecoverable {
                reason: failure_reason.clone(),
                retry_action_label: "重试切换",
            };
            Ok(SwitchOutcome::FailedUnrecoverable {
                reason: failure_reason,
                retry_action_label: "重试切换",
            })
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn candidate(
        kind: TransportKind,
        link_id: &str,
        active_healthy: bool,
        probing: bool,
        aoa_hid_verified: bool,
    ) -> TransportCandidate {
        TransportCandidate {
            kind,
            link_id: link_id.to_string(),
            available: true,
            trusted: true,
            user_enabled: true,
            is_active_healthy: active_healthy,
            is_probing: probing,
            supports_aoa_hid_verified: aoa_hid_verified,
            stable_device_identity: Some("dev-stable-001".to_string()),
        }
    }

    #[test]
    fn transport_labels_and_default_priorities_match_prd() {
        assert_eq!(transport_label(TransportKind::UsbNet), "高速有线");
        assert_eq!(transport_label(TransportKind::UsbAoa), "USB 直连");
        assert_eq!(transport_label(TransportKind::LanWifi), "无线连接");
        assert!(
            transport_default_priority(TransportKind::UsbNet)
                < transport_default_priority(TransportKind::UsbAoa)
        );
        assert!(
            transport_default_priority(TransportKind::UsbAoa)
                < transport_default_priority(TransportKind::LanWifi)
        );
    }

    #[test]
    fn c07_default_priority_prefers_usb_net_then_aoa_then_wifi() {
        let req = TransportSelectionRequest {
            target_mode: WorkMode::ExtendedDisplay,
            explicit_user_choice: None,
            manual_connect_only: false,
            candidates: vec![
                candidate(TransportKind::LanWifi, "wifi-1", false, false, false),
                candidate(TransportKind::UsbAoa, "aoa-1", false, false, true),
                candidate(TransportKind::UsbNet, "rndis-1", false, false, false),
            ],
        };
        let res = select_compatible_transport(&req);
        assert_eq!(
            res.status,
            TransportSelectionStatus::Selected {
                link_id: "rndis-1".to_string(),
                kind: TransportKind::UsbNet,
                preserved_active: false,
                reason: "已自动选择高速有线".to_string(),
            }
        );
        assert_eq!(res.compatible_candidates.len(), 3);
        assert_eq!(res.compatible_candidates[0].kind, TransportKind::UsbNet);
        assert_eq!(res.compatible_candidates[1].kind, TransportKind::UsbAoa);
        assert_eq!(res.compatible_candidates[2].kind, TransportKind::LanWifi);
    }

    #[test]
    fn c07_active_healthy_session_is_never_preempted_by_probing_higher_priority_link() {
        let req = TransportSelectionRequest {
            target_mode: WorkMode::ExtendedDisplay,
            explicit_user_choice: None,
            manual_connect_only: false,
            candidates: vec![
                candidate(TransportKind::UsbNet, "rndis-probe", false, true, false),
                candidate(TransportKind::LanWifi, "wifi-active", true, false, false),
            ],
        };
        let res = select_compatible_transport(&req);
        match res.status {
            TransportSelectionStatus::Selected {
                link_id,
                kind,
                preserved_active,
                ..
            } => {
                assert_eq!(link_id, "wifi-active");
                assert_eq!(kind, TransportKind::LanWifi);
                assert!(preserved_active);
            }
            other => panic!("expected preserved active selection, got {other:?}"),
        }
        assert!(res.rejected.iter().any(|r| {
            r.kind == TransportKind::UsbNet
                && r.reason == TransportIncompatibilityReason::ProbingOnlyCannotPreemptActive
        }));
    }

    #[test]
    fn c07_explicit_user_choice_overrides_default_priority_when_compatible() {
        let req = TransportSelectionRequest {
            target_mode: WorkMode::ExtendedDisplay,
            explicit_user_choice: Some(TransportKind::LanWifi),
            manual_connect_only: true,
            candidates: vec![
                candidate(TransportKind::UsbNet, "rndis-1", false, false, false),
                candidate(TransportKind::LanWifi, "wifi-1", false, false, false),
            ],
        };
        let res = select_compatible_transport(&req);
        assert_eq!(res.preserved_user_choice, Some(TransportKind::LanWifi));
        match res.status {
            TransportSelectionStatus::Selected { link_id, kind, .. } => {
                assert_eq!(link_id, "wifi-1");
                assert_eq!(kind, TransportKind::LanWifi);
            }
            other => panic!("expected explicit LanWifi choice, got {other:?}"),
        }
    }

    #[test]
    fn c02_input_share_requires_verified_usb_aoa_and_preserves_conflicting_preference() {
        let req = TransportSelectionRequest {
            target_mode: WorkMode::InputShare,
            explicit_user_choice: Some(TransportKind::UsbNet),
            manual_connect_only: false,
            candidates: vec![
                candidate(TransportKind::UsbNet, "rndis-1", false, false, false),
                candidate(TransportKind::LanWifi, "wifi-1", false, false, false),
                candidate(TransportKind::UsbAoa, "aoa-unverified", false, false, false),
                candidate(TransportKind::UsbAoa, "aoa-verified", false, false, true),
            ],
        };
        let res = select_compatible_transport(&req);
        // Never silently resets user preference!
        assert_eq!(res.preserved_user_choice, Some(TransportKind::UsbNet));
        match res.status {
            TransportSelectionStatus::ExplicitChoiceConflict {
                requested,
                reason,
                preserves_user_preference,
                ..
            } => {
                assert_eq!(requested, TransportKind::UsbNet);
                assert_eq!(
                    reason,
                    TransportIncompatibilityReason::InputShareRequiresUsbAoa
                );
                assert!(preserves_user_preference);
            }
            other => panic!("expected ExplicitChoiceConflict, got {other:?}"),
        }
        assert_eq!(res.compatible_candidates.len(), 1);
        assert_eq!(res.compatible_candidates[0].link_id, "aoa-verified");
        assert!(res.rejected.iter().any(|r| {
            r.link_id == "aoa-unverified"
                && r.reason == TransportIncompatibilityReason::AoaHidNotVerified
        }));
    }

    #[test]
    fn c02_filters_unavailable_untrusted_and_disabled_candidates() {
        let mut unavail = candidate(TransportKind::UsbNet, "u1", false, false, false);
        unavail.available = false;
        let mut untrusted = candidate(TransportKind::UsbAoa, "u2", false, false, true);
        untrusted.trusted = false;
        let mut disabled = candidate(TransportKind::LanWifi, "u3", false, false, false);
        disabled.user_enabled = false;

        let req = TransportSelectionRequest {
            target_mode: WorkMode::ExtendedDisplay,
            explicit_user_choice: None,
            manual_connect_only: false,
            candidates: vec![unavail, untrusted, disabled],
        };
        let res = select_compatible_transport(&req);
        assert!(matches!(
            res.status,
            TransportSelectionStatus::NoCompatibleTransport { .. }
        ));
        assert!(res.compatible_candidates.is_empty());
        assert_eq!(res.rejected.len(), 3);
    }

    #[test]
    fn manual_connect_only_waits_for_explicit_user_choice() {
        let req = TransportSelectionRequest {
            target_mode: WorkMode::ExtendedDisplay,
            explicit_user_choice: None,
            manual_connect_only: true,
            candidates: vec![candidate(
                TransportKind::UsbNet,
                "rndis-1",
                false,
                false,
                false,
            )],
        };
        let res = select_compatible_transport(&req);
        assert!(matches!(
            res.status,
            TransportSelectionStatus::AwaitingUserChoice { .. }
        ));
        assert_eq!(res.compatible_candidates.len(), 1);
    }

    #[test]
    fn c07_ambiguous_or_missing_device_identities_never_merge() {
        assert!(can_merge_same_device(Some("id-123"), Some("id-123")));
        assert!(can_merge_same_device(Some(" id-123 "), Some("id-123")));
        assert!(!can_merge_same_device(Some("id-123"), Some("id-456")));
        assert!(!can_merge_same_device(None, Some("id-123")));
        assert!(!can_merge_same_device(None, None));
        assert!(!can_merge_same_device(Some(""), Some("")));
        assert!(!can_merge_same_device(Some("   "), Some("   ")));
    }

    #[test]
    fn c07_switch_transaction_cancel_leaves_previous_active_untouched() {
        let mut tx = TransportSwitchTransaction::plan(
            TransportKind::UsbNet,
            "rndis-1",
            TransportKind::UsbAoa,
            "aoa-1",
            WorkMode::ExtendedDisplay,
            WorkMode::InputShare,
        );
        assert!(tx.impact().disables_usb_tethering);
        assert!(tx.impact().interrupts_video);
        assert!(tx.impact().requires_reauth);
        assert!(tx.impact().requires_confirmation());
        assert_eq!(tx.active_transport(), TransportKind::UsbNet);
        assert_eq!(tx.active_link_id(), Some("rndis-1"));

        let outcome = tx.cancel().unwrap();
        assert_eq!(
            outcome,
            SwitchOutcome::CancelledKeepPrevious {
                active_transport: TransportKind::UsbNet,
                active_link_id: "rndis-1".to_string(),
            }
        );
        assert_eq!(tx.active_transport(), TransportKind::UsbNet);
        assert_eq!(tx.active_link_id(), Some("rndis-1"));
        assert_eq!(tx.confirm(), Err(SwitchTransactionError::InvalidTransition));
    }

    #[test]
    fn c07_switch_transaction_failure_rolls_back_or_reports_unrecoverable() {
        // Restorable previous transport -> RollbackToPrevious
        let mut tx1 = TransportSwitchTransaction::plan(
            TransportKind::UsbNet,
            "rndis-1",
            TransportKind::UsbAoa,
            "aoa-1",
            WorkMode::ExtendedDisplay,
            WorkMode::InputShare,
        );
        tx1.confirm().unwrap();
        let rollback = tx1.complete_failure("AOA 授权超时", true).unwrap();
        assert_eq!(
            rollback,
            SwitchOutcome::RollbackToPrevious {
                previous_transport: TransportKind::UsbNet,
                previous_link_id: "rndis-1".to_string(),
                failure_reason: "AOA 授权超时".to_string(),
            }
        );
        assert_eq!(tx1.active_transport(), TransportKind::UsbNet);
        assert_eq!(tx1.active_link_id(), Some("rndis-1"));

        // Non-restorable previous transport -> FailedUnrecoverable with retry action
        let mut tx2 = TransportSwitchTransaction::plan(
            TransportKind::LanWifi,
            "wifi-1",
            TransportKind::UsbAoa,
            "aoa-1",
            WorkMode::ExtendedDisplay,
            WorkMode::InputShare,
        );
        tx2.confirm().unwrap();
        let failed = tx2.complete_failure("线缆已拔出", false).unwrap();
        assert_eq!(
            failed,
            SwitchOutcome::FailedUnrecoverable {
                reason: "线缆已拔出".to_string(),
                retry_action_label: "重试切换",
            }
        );
        assert_eq!(tx2.active_transport(), TransportKind::None);
        assert_eq!(tx2.active_link_id(), None);
    }

    #[test]
    fn c07_switch_transaction_success_commits_new_transport() {
        let mut tx = TransportSwitchTransaction::plan(
            TransportKind::LanWifi,
            "wifi-1",
            TransportKind::UsbNet,
            "rndis-1",
            WorkMode::ExtendedDisplay,
            WorkMode::ExtendedDisplay,
        );
        tx.confirm().unwrap();
        // Before completion, previous remains active.
        assert_eq!(tx.active_transport(), TransportKind::LanWifi);
        let outcome = tx.complete_success().unwrap();
        assert_eq!(
            outcome,
            SwitchOutcome::Completed {
                active_transport: TransportKind::UsbNet,
                active_link_id: "rndis-1".to_string(),
            }
        );
        assert_eq!(tx.active_transport(), TransportKind::UsbNet);
        assert_eq!(tx.active_link_id(), Some("rndis-1"));
    }

    #[test]
    fn r04_probing_explicit_choice_does_not_preempt_active_healthy_session() {
        let req = TransportSelectionRequest {
            target_mode: WorkMode::ExtendedDisplay,
            explicit_user_choice: Some(TransportKind::UsbNet),
            manual_connect_only: false,
            candidates: vec![
                candidate(TransportKind::UsbNet, "rndis-probe", false, true, false),
                candidate(TransportKind::LanWifi, "wifi-active", true, false, false),
            ],
        };
        let res = select_compatible_transport(&req);
        match res.status {
            TransportSelectionStatus::Selected {
                link_id,
                kind,
                preserved_active,
                ..
            } => {
                assert_eq!(link_id, "wifi-active");
                assert_eq!(kind, TransportKind::LanWifi);
                assert!(preserved_active);
            }
            other => panic!("expected active wifi preserved, got {other:?}"),
        }
    }
}
