//! Stateful host engine for Mode 5 ("键鼠共享" / InputShare).
//!
//! Equivalent to `apps/common/include/deskmate/platform/input_share.hpp` and
//! `apps/common/src/input_share.cpp`:
//! - Strict entry gates (`combination_verified` defaults to `false`)
//! - Independent consent & strong identity check for `GrantAlways`
//! - Control-channel lease watchdog & local-first emergency reclaim
//! - Pre-entry held key suppression, local reserved shortcut blocking, and
//!   macOS 6-shortcut edit translation (`C/V/X/A/Z/F`)
//! - Privacy-safe `DiagnosticSnapshot` (zero keycodes/modifiers/characters)

use std::sync::Mutex;

use crate::aoa::is_aoa_hid_protocol_supported;
use crate::aoa_hid::{AoaHidController, AoaHidError, KeyboardHidReport, MouseHidReport};

// Standard USB HID Boot Keyboard modifier bitmask constants.
pub const HID_MOD_LEFT_CTRL: u8 = 0x01;
pub const HID_MOD_LEFT_SHIFT: u8 = 0x02;
pub const HID_MOD_LEFT_ALT: u8 = 0x04;
pub const HID_MOD_LEFT_GUI: u8 = 0x08;
pub const HID_MOD_RIGHT_CTRL: u8 = 0x10;
pub const HID_MOD_RIGHT_SHIFT: u8 = 0x20;
pub const HID_MOD_RIGHT_ALT: u8 = 0x40;
pub const HID_MOD_RIGHT_GUI: u8 = 0x80;

pub const HID_MOD_CTRL_MASK: u8 = HID_MOD_LEFT_CTRL | HID_MOD_RIGHT_CTRL;
pub const HID_MOD_SHIFT_MASK: u8 = HID_MOD_LEFT_SHIFT | HID_MOD_RIGHT_SHIFT;
pub const HID_MOD_ALT_MASK: u8 = HID_MOD_LEFT_ALT | HID_MOD_RIGHT_ALT;
pub const HID_MOD_GUI_MASK: u8 = HID_MOD_LEFT_GUI | HID_MOD_RIGHT_GUI;

// Common USB HID Keyboard/Keypad (Page 0x07) usage codes.
pub const HID_KEY_A: u8 = 0x04;
pub const HID_KEY_C: u8 = 0x06;
pub const HID_KEY_F: u8 = 0x09;
pub const HID_KEY_L: u8 = 0x0F;
pub const HID_KEY_Q: u8 = 0x14;
pub const HID_KEY_V: u8 = 0x19;
pub const HID_KEY_X: u8 = 0x1B;
pub const HID_KEY_Z: u8 = 0x1D;
pub const HID_KEY_ESCAPE: u8 = 0x29;
pub const HID_KEY_DELETE_FORWARD: u8 = 0x4C;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
#[repr(u8)]
pub enum InputShareHostOs {
    #[default]
    MacOS = 0,
    Windows,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
#[repr(u8)]
pub enum InputShareShortcutMode {
    #[default]
    StandardEditTranslation = 0,
    RawKeyPassThrough,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
#[repr(u8)]
pub enum InputShareState {
    #[default]
    Idle = 0,
    AwaitingConsent,
    ReadyStandby,
    Controlling,
    RevokedOrStopped,
    ErrorRollback,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
#[repr(u8)]
pub enum InputShareGateReason {
    #[default]
    Ok = 0,
    UnverifiedPlatformCombination,
    ProtocolUnsupported,
    NotUsbAoaTransport,
    HotkeyReclaimUnavailable,
    ConsentRequired,
    ConsentDeniedOrTimedOut,
    WeakIdentityForAlways,
    ControlLeaseExpired,
    TransportDisconnected,
    HidRegisterFailed,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
#[repr(u8)]
pub enum ConsentChoice {
    #[default]
    Denied = 0,
    GrantOnce,
    GrantAlways,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum InputShareForwardStatus {
    Forwarded = 0,
    SuppressedPreexisting,
    SuppressedDuplicate,
    BlockedReservedShortcut,
    RejectedNotControlling,
    RejectedStaleGeneration,
    RejectedLeaseExpired,
    RejectedTransportDisconnected,
    SendFailed,
}

#[must_use]
pub const fn input_share_state_name(state: InputShareState) -> &'static str {
    match state {
        InputShareState::Idle => "idle",
        InputShareState::AwaitingConsent => "awaiting_consent",
        InputShareState::ReadyStandby => "ready_standby",
        InputShareState::Controlling => "controlling",
        InputShareState::RevokedOrStopped => "revoked_or_stopped",
        InputShareState::ErrorRollback => "error_rollback",
    }
}

#[must_use]
pub const fn input_share_gate_reason_name(reason: InputShareGateReason) -> &'static str {
    match reason {
        InputShareGateReason::Ok => "ok",
        InputShareGateReason::UnverifiedPlatformCombination => "unverified_platform_combination",
        InputShareGateReason::ProtocolUnsupported => "protocol_unsupported",
        InputShareGateReason::NotUsbAoaTransport => "not_usb_aoa_transport",
        InputShareGateReason::HotkeyReclaimUnavailable => "hotkey_reclaim_unavailable",
        InputShareGateReason::ConsentRequired => "consent_required",
        InputShareGateReason::ConsentDeniedOrTimedOut => "consent_denied_or_timed_out",
        InputShareGateReason::WeakIdentityForAlways => "weak_identity_for_always",
        InputShareGateReason::ControlLeaseExpired => "control_lease_expired",
        InputShareGateReason::TransportDisconnected => "transport_disconnected",
        InputShareGateReason::HidRegisterFailed => "hid_register_failed",
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct InputShareHotkey {
    pub modifiers: u8,
    pub key: u8,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct InputShareEntryConfig {
    pub host_os: InputShareHostOs,
    /// Hardware verification gate (PRD Section 5.1 H0-H4). MUST default to `false`
    /// so unverified host/client combinations can never enter InputShare mode.
    pub combination_verified: bool,
    pub aoa_protocol_version: u16,
    pub is_usb_aoa_transport: bool,
    pub hotkey_reclaim_available: bool,
    pub identity_verified_stable: bool,
    pub lease_ttl_ms: u64,
    pub consent_timeout_ms: u64,
    pub shortcut_mode: InputShareShortcutMode,
    pub reclaim_hotkey: InputShareHotkey,
}

impl Default for InputShareEntryConfig {
    fn default() -> Self {
        Self {
            host_os: InputShareHostOs::MacOS,
            combination_verified: false,
            aoa_protocol_version: 0,
            is_usb_aoa_transport: false,
            hotkey_reclaim_available: false,
            identity_verified_stable: false,
            lease_ttl_ms: 3000,
            consent_timeout_ms: 30000,
            shortcut_mode: InputShareShortcutMode::StandardEditTranslation,
            reclaim_hotkey: InputShareHotkey {
                modifiers: HID_MOD_LEFT_CTRL | HID_MOD_LEFT_ALT | HID_MOD_LEFT_SHIFT,
                key: HID_KEY_ESCAPE,
            },
        }
    }
}

/// Resource policy directive emitted on standby/controlling or rollback.
/// Clipboard and microphone are intentionally never enabled by entering
/// InputShare mode (PRD Section 5.2 step 4).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct ResourceDirective {
    pub stop_video_pipeline: bool,
    pub release_virtual_display: bool,
    pub keep_control_heartbeat: bool,
    pub preserve_independent_capabilities: bool,
    pub restore_prior_mode_on_rollback: bool,
    pub enable_clipboard: bool,
    pub enable_microphone: bool,
}

/// Privacy-safe diagnostic snapshot: exposes ONLY aggregate state and counts.
/// Contains ZERO keycodes, modifier bitmasks, or typed characters.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct DiagnosticSnapshot {
    pub state: InputShareState,
    pub gate_reason: InputShareGateReason,
    pub auth_generation: u64,
    pub forwarded_key_events_count: u64,
    pub forwarded_mouse_events_count: u64,
    pub reclaim_count: u64,
}

fn report_contains_key(report: &KeyboardHidReport, key: u8) -> bool {
    key != 0 && report.keys.contains(&key)
}

fn modifiers_match_groups(actual: u8, required: u8) -> bool {
    if (required & HID_MOD_CTRL_MASK) != 0 && (actual & HID_MOD_CTRL_MASK) == 0 {
        return false;
    }
    if (required & HID_MOD_SHIFT_MASK) != 0 && (actual & HID_MOD_SHIFT_MASK) == 0 {
        return false;
    }
    if (required & HID_MOD_ALT_MASK) != 0 && (actual & HID_MOD_ALT_MASK) == 0 {
        return false;
    }
    if (required & HID_MOD_GUI_MASK) != 0 && (actual & HID_MOD_GUI_MASK) == 0 {
        return false;
    }
    true
}

fn has_any_nonzero_key(report: &KeyboardHidReport) -> bool {
    report.keys.iter().any(|&k| k != 0)
}

/// Non-mutating gate evaluation matching DeskMate v2.5.0 PRD Sections 5.1-5.2.
#[must_use]
pub const fn evaluate_input_share_entry_gates(
    config: &InputShareEntryConfig,
) -> InputShareGateReason {
    if !config.combination_verified {
        return InputShareGateReason::UnverifiedPlatformCombination;
    }
    if !config.is_usb_aoa_transport {
        return InputShareGateReason::NotUsbAoaTransport;
    }
    if !is_aoa_hid_protocol_supported(config.aoa_protocol_version) {
        return InputShareGateReason::ProtocolUnsupported;
    }
    if !config.hotkey_reclaim_available {
        return InputShareGateReason::HotkeyReclaimUnavailable;
    }
    InputShareGateReason::Ok
}

/// Returns `true` for macOS 6 edit shortcuts: `C`, `V`, `X`, `A`, `Z`, `F`.
#[must_use]
pub const fn is_macos_edit_shortcut_key(key: u8) -> bool {
    matches!(
        key,
        HID_KEY_A | HID_KEY_C | HID_KEY_F | HID_KEY_V | HID_KEY_X | HID_KEY_Z
    )
}

/// Returns `true` if `report` matches a local reserved security shortcut or the
/// configured emergency reclaim shortcut.
#[must_use]
pub fn is_local_reserved_shortcut(
    host_os: InputShareHostOs,
    reclaim_hotkey: &InputShareHotkey,
    report: &KeyboardHidReport,
) -> bool {
    let mods = report.modifiers;
    let has_ctrl = (mods & HID_MOD_CTRL_MASK) != 0;
    let has_alt = (mods & HID_MOD_ALT_MASK) != 0;
    let has_gui = (mods & HID_MOD_GUI_MASK) != 0;

    if host_os == InputShareHostOs::MacOS {
        // macOS Lock Screen: Cmd+Ctrl+Q
        if has_gui && has_ctrl && report_contains_key(report, HID_KEY_Q) {
            return true;
        }
        // macOS Force Quit: Cmd+Option+Esc
        if has_gui && has_alt && report_contains_key(report, HID_KEY_ESCAPE) {
            return true;
        }
    } else {
        // Windows Lock: Win+L
        if has_gui && report_contains_key(report, HID_KEY_L) {
            return true;
        }
        // Windows Security Attention: Ctrl+Alt+Del
        if has_ctrl && has_alt && report_contains_key(report, HID_KEY_DELETE_FORWARD) {
            return true;
        }
    }

    // Configured emergency reclaim shortcut is always reserved locally.
    if reclaim_hotkey.modifiers != 0 || reclaim_hotkey.key != 0 {
        let mods_ok =
            reclaim_hotkey.modifiers == 0 || modifiers_match_groups(mods, reclaim_hotkey.modifiers);
        let key_ok = reclaim_hotkey.key == 0 || report_contains_key(report, reclaim_hotkey.key);
        if mods_ok && key_ok {
            return true;
        }
    }

    false
}

#[derive(Debug, Default, Clone, Copy)]
struct PendingTeardown {
    release_all: bool,
    unregister_all: bool,
    mark_disconnected: bool,
}

struct EngineState {
    config: InputShareEntryConfig,
    state: InputShareState,
    gate_reason: InputShareGateReason,
    directive: ResourceDirective,
    auth_generation: u64,
    request_started_ms: u64,
    last_heartbeat_ms: u64,
    consent_granted: bool,
    granted_choice: ConsentChoice,

    forwarded_key_events_count: u64,
    forwarded_mouse_events_count: u64,
    reclaim_count: u64,

    // Ephemeral in-memory suppression/translation tracking (never logged).
    preexisting_modifiers: u8,
    preexisting_keys: [u8; 6],
    last_forwarded_kb: KeyboardHidReport,
    translated_edit_active: bool,
}

impl EngineState {
    fn new() -> Self {
        Self {
            config: InputShareEntryConfig::default(),
            state: InputShareState::Idle,
            gate_reason: InputShareGateReason::Ok,
            directive: ResourceDirective::default(),
            auth_generation: 0,
            request_started_ms: 0,
            last_heartbeat_ms: 0,
            consent_granted: false,
            granted_choice: ConsentChoice::Denied,
            forwarded_key_events_count: 0,
            forwarded_mouse_events_count: 0,
            reclaim_count: 0,
            preexisting_modifiers: 0,
            preexisting_keys: [0; 6],
            last_forwarded_kb: KeyboardHidReport::default(),
            translated_edit_active: false,
        }
    }

    fn clear_active_input_tracking(&mut self, clear_preexisting: bool) {
        self.last_forwarded_kb = KeyboardHidReport::default();
        self.translated_edit_active = false;
        if clear_preexisting {
            self.preexisting_modifiers = 0;
            self.preexisting_keys = [0; 6];
        }
    }

    const fn is_lease_expired(&self, now_ms: u64) -> bool {
        if self.config.lease_ttl_ms == 0 {
            return true;
        }
        now_ms >= self.last_heartbeat_ms
            && (now_ms - self.last_heartbeat_ms) >= self.config.lease_ttl_ms
    }

    const fn is_consent_timed_out(&self, now_ms: u64) -> bool {
        if self.config.consent_timeout_ms == 0 {
            return false;
        }
        now_ms >= self.request_started_ms
            && (now_ms - self.request_started_ms) >= self.config.consent_timeout_ms
    }

    const fn standby_directive() -> ResourceDirective {
        ResourceDirective {
            stop_video_pipeline: true,
            release_virtual_display: true,
            keep_control_heartbeat: true,
            preserve_independent_capabilities: true,
            restore_prior_mode_on_rollback: false,
            enable_clipboard: false,
            enable_microphone: false,
        }
    }

    const fn rollback_directive() -> ResourceDirective {
        ResourceDirective {
            stop_video_pipeline: false,
            release_virtual_display: false,
            keep_control_heartbeat: false,
            preserve_independent_capabilities: true,
            restore_prior_mode_on_rollback: true,
            enable_clipboard: false,
            enable_microphone: false,
        }
    }

    fn transition_to_revoked(
        &mut self,
        reason: InputShareGateReason,
        clear_grant: bool,
        disconnected: bool,
    ) -> PendingTeardown {
        let was_controlling = self.state == InputShareState::Controlling;
        let had_active_session = matches!(
            self.state,
            InputShareState::ReadyStandby | InputShareState::Controlling
        );

        if was_controlling {
            self.reclaim_count += 1;
        }
        if self.consent_granted
            || had_active_session
            || self.state == InputShareState::AwaitingConsent
        {
            self.auth_generation += 1;
        }
        if clear_grant {
            self.consent_granted = false;
            self.granted_choice = ConsentChoice::Denied;
        }

        self.state = InputShareState::RevokedOrStopped;
        self.gate_reason = reason;
        self.directive = ResourceDirective::default();
        self.clear_active_input_tracking(true);

        if disconnected {
            PendingTeardown {
                mark_disconnected: true,
                ..PendingTeardown::default()
            }
        } else {
            PendingTeardown {
                release_all: had_active_session,
                unregister_all: true,
                mark_disconnected: false,
            }
        }
    }

    fn prune_and_suppress_preexisting(
        &mut self,
        input: &KeyboardHidReport,
    ) -> (KeyboardHidReport, bool) {
        let mut suppressed_any = false;
        let mut output = KeyboardHidReport::default();

        for bit in 0..8 {
            let mask = 1u8 << bit;
            let in_input = (input.modifiers & mask) != 0;
            let was_preexisting = (self.preexisting_modifiers & mask) != 0;
            if was_preexisting {
                if in_input {
                    suppressed_any = true;
                } else {
                    self.preexisting_modifiers &= !mask;
                    suppressed_any = true;
                }
            } else if in_input {
                output.modifiers |= mask;
            }
        }

        for pk in &mut self.preexisting_keys {
            if *pk != 0 && !report_contains_key(input, *pk) {
                *pk = 0;
                suppressed_any = true;
            }
        }

        let mut out_idx = 0usize;
        for &key in &input.keys {
            if key == 0 {
                continue;
            }
            if self.preexisting_keys.contains(&key) {
                suppressed_any = true;
                continue;
            }
            if out_idx < output.keys.len() {
                output.keys[out_idx] = key;
                out_idx += 1;
            }
        }

        (output, suppressed_any)
    }

    fn apply_shortcut_translation(&mut self, report: &mut KeyboardHidReport) -> bool {
        if self.config.host_os != InputShareHostOs::MacOS
            || self.config.shortcut_mode != InputShareShortcutMode::StandardEditTranslation
        {
            return false;
        }

        let has_gui = (report.modifiers & HID_MOD_GUI_MASK) != 0;
        let has_ctrl = (report.modifiers & HID_MOD_CTRL_MASK) != 0;
        let has_alt = (report.modifiers & HID_MOD_ALT_MASK) != 0;

        if !has_gui || has_ctrl || has_alt {
            self.translated_edit_active = false;
            return false;
        }

        let mut has_edit_key = false;
        let mut has_non_edit_key = false;
        for &key in &report.keys {
            if key == 0 {
                continue;
            }
            if is_macos_edit_shortcut_key(key) {
                has_edit_key = true;
            } else {
                has_non_edit_key = true;
            }
        }

        if has_non_edit_key {
            self.translated_edit_active = false;
            return false;
        }

        if has_edit_key || (self.translated_edit_active && !has_any_nonzero_key(report)) {
            report.modifiers = (report.modifiers & !HID_MOD_GUI_MASK) | HID_MOD_LEFT_CTRL;
            self.translated_edit_active = true;
            return true;
        }

        false
    }
}

/// Thread-safe host engine for InputShare mode borrowing an [`AoaHidController`].
pub struct InputShareEngine<'a> {
    hid: &'a AoaHidController,
    inner: Mutex<EngineState>,
}

impl<'a> InputShareEngine<'a> {
    #[must_use]
    pub fn new(hid: &'a AoaHidController) -> Self {
        Self {
            hid,
            inner: Mutex::new(EngineState::new()),
        }
    }

    fn lock(&self) -> std::sync::MutexGuard<'_, EngineState> {
        self.inner.lock().unwrap_or_else(|e| e.into_inner())
    }

    fn execute_teardown(&self, plan: PendingTeardown) {
        if plan.mark_disconnected {
            self.hid.on_transport_disconnected();
            return;
        }
        if plan.release_all && self.hid.is_registered() {
            let rel_err = self.hid.release_all();
            if rel_err == AoaHidError::DeviceDisconnected {
                self.hid.on_transport_disconnected();
                return;
            }
        }
        if plan.unregister_all {
            let _ = self.hid.unregister_all();
        }
    }

    /// Step 1: Validates all entry gates BEFORE altering display or HID state.
    pub fn begin_request(
        &self,
        config: &InputShareEntryConfig,
        now_ms: u64,
    ) -> InputShareGateReason {
        let gate = evaluate_input_share_entry_gates(config);

        let mut st = self.lock();
        if gate != InputShareGateReason::Ok {
            st.gate_reason = gate;
            return gate;
        }
        if st.state != InputShareState::Idle {
            return InputShareGateReason::ConsentRequired;
        }

        st.config = *config;
        st.request_started_ms = now_ms;
        st.last_heartbeat_ms = now_ms;
        st.consent_granted = false;
        st.granted_choice = ConsentChoice::Denied;
        st.state = InputShareState::AwaitingConsent;
        st.gate_reason = InputShareGateReason::ConsentRequired;
        st.directive = ResourceDirective::default();
        st.clear_active_input_tracking(false);
        InputShareGateReason::Ok
    }

    /// Step 2: Resolves user consent decision and registers HID devices outside
    /// the internal mutex.
    pub fn apply_consent_decision(
        &self,
        choice: ConsentChoice,
        now_ms: u64,
    ) -> InputShareGateReason {
        let protocol_version = {
            let mut st = self.lock();
            if st.state != InputShareState::AwaitingConsent {
                return if st.gate_reason != InputShareGateReason::Ok {
                    st.gate_reason
                } else {
                    InputShareGateReason::ConsentRequired
                };
            }
            if st.is_consent_timed_out(now_ms) || choice == ConsentChoice::Denied {
                let _ = st.transition_to_revoked(
                    InputShareGateReason::ConsentDeniedOrTimedOut,
                    true,
                    false,
                );
                return InputShareGateReason::ConsentDeniedOrTimedOut;
            }
            if choice == ConsentChoice::GrantAlways && !st.config.identity_verified_stable {
                st.gate_reason = InputShareGateReason::WeakIdentityForAlways;
                return InputShareGateReason::WeakIdentityForAlways;
            }
            st.consent_granted = true;
            st.granted_choice = choice;
            st.gate_reason = InputShareGateReason::Ok;
            st.config.aoa_protocol_version
        };

        let reg_err = self.hid.register_devices(protocol_version);
        if reg_err != AoaHidError::Ok {
            let disconnected = reg_err == AoaHidError::DeviceDisconnected;
            let reason = if disconnected {
                InputShareGateReason::TransportDisconnected
            } else {
                InputShareGateReason::HidRegisterFailed
            };
            {
                let mut st = self.lock();
                st.consent_granted = false;
                st.granted_choice = ConsentChoice::Denied;
                st.state = InputShareState::ErrorRollback;
                st.gate_reason = reason;
                st.directive = EngineState::rollback_directive();
                st.clear_active_input_tracking(true);
            }
            if disconnected {
                self.hid.on_transport_disconnected();
            } else {
                let _ = self.hid.unregister_all();
            }
            return reason;
        }

        let (race_revoked, result) = {
            let mut st = self.lock();
            if st.state != InputShareState::AwaitingConsent || !st.consent_granted {
                let reason = if st.gate_reason != InputShareGateReason::Ok {
                    st.gate_reason
                } else {
                    InputShareGateReason::ConsentDeniedOrTimedOut
                };
                (true, reason)
            } else {
                st.auth_generation += 1;
                st.last_heartbeat_ms = now_ms;
                st.state = InputShareState::ReadyStandby;
                st.gate_reason = InputShareGateReason::Ok;
                st.directive = EngineState::standby_directive();
                st.clear_active_input_tracking(false);
                (false, InputShareGateReason::Ok)
            }
        };
        if race_revoked {
            let _ = self.hid.unregister_all();
        }
        result
    }

    pub fn cancel_request(&self) {
        let plan = {
            let mut st = self.lock();
            if matches!(
                st.state,
                InputShareState::Idle
                    | InputShareState::RevokedOrStopped
                    | InputShareState::ErrorRollback
            ) {
                return;
            }
            st.transition_to_revoked(InputShareGateReason::ConsentDeniedOrTimedOut, true, false)
        };
        self.execute_teardown(plan);
    }

    pub fn commit_standby(&self, now_ms: u64) -> InputShareGateReason {
        let (plan, fail_reason) = {
            let mut st = self.lock();
            if !st.consent_granted {
                return if matches!(
                    st.state,
                    InputShareState::Idle | InputShareState::AwaitingConsent
                ) {
                    InputShareGateReason::ConsentRequired
                } else {
                    st.gate_reason
                };
            }
            if !matches!(
                st.state,
                InputShareState::ReadyStandby | InputShareState::Controlling
            ) {
                return if st.gate_reason != InputShareGateReason::Ok {
                    st.gate_reason
                } else {
                    InputShareGateReason::ConsentRequired
                };
            }
            if st.is_lease_expired(now_ms) {
                (
                    st.transition_to_revoked(
                        InputShareGateReason::ControlLeaseExpired,
                        true,
                        false,
                    ),
                    InputShareGateReason::ControlLeaseExpired,
                )
            } else if self.hid.is_disconnected() || !self.hid.is_registered() {
                (
                    st.transition_to_revoked(
                        InputShareGateReason::TransportDisconnected,
                        true,
                        true,
                    ),
                    InputShareGateReason::TransportDisconnected,
                )
            } else {
                st.state = InputShareState::ReadyStandby;
                st.gate_reason = InputShareGateReason::Ok;
                st.directive = EngineState::standby_directive();
                st.clear_active_input_tracking(false);
                return InputShareGateReason::Ok;
            }
        };
        self.execute_teardown(plan);
        fail_reason
    }

    pub fn enter_controlling(
        &self,
        now_ms: u64,
        expected_auth_generation: Option<u64>,
    ) -> InputShareGateReason {
        let (plan, fail_reason) = {
            let mut st = self.lock();
            if !matches!(
                st.state,
                InputShareState::ReadyStandby | InputShareState::Controlling
            ) {
                return if st.gate_reason != InputShareGateReason::Ok {
                    st.gate_reason
                } else {
                    InputShareGateReason::ConsentRequired
                };
            }
            if let Some(expected) = expected_auth_generation {
                if expected != st.auth_generation {
                    return InputShareGateReason::ConsentRequired;
                }
            }
            if !st.config.hotkey_reclaim_available {
                return InputShareGateReason::HotkeyReclaimUnavailable;
            }
            if st.is_lease_expired(now_ms) {
                (
                    st.transition_to_revoked(
                        InputShareGateReason::ControlLeaseExpired,
                        true,
                        false,
                    ),
                    InputShareGateReason::ControlLeaseExpired,
                )
            } else if self.hid.is_disconnected() || !self.hid.is_registered() {
                (
                    st.transition_to_revoked(
                        InputShareGateReason::TransportDisconnected,
                        true,
                        true,
                    ),
                    InputShareGateReason::TransportDisconnected,
                )
            } else {
                if st.state != InputShareState::Controlling {
                    st.clear_active_input_tracking(false);
                }
                st.state = InputShareState::Controlling;
                st.gate_reason = InputShareGateReason::Ok;
                st.directive = EngineState::standby_directive();
                return InputShareGateReason::Ok;
            }
        };
        self.execute_teardown(plan);
        fail_reason
    }

    pub fn on_control_heartbeat(&self, now_ms: u64, expected_auth_generation: Option<u64>) -> bool {
        let plan = {
            let mut st = self.lock();
            if !st.consent_granted
                || !matches!(
                    st.state,
                    InputShareState::ReadyStandby | InputShareState::Controlling
                )
            {
                return false;
            }
            if let Some(expected) = expected_auth_generation {
                if expected != st.auth_generation {
                    return false;
                }
            }
            if st.is_lease_expired(now_ms) {
                st.transition_to_revoked(InputShareGateReason::ControlLeaseExpired, true, false)
            } else {
                if now_ms > st.last_heartbeat_ms {
                    st.last_heartbeat_ms = now_ms;
                }
                return true;
            }
        };
        self.execute_teardown(plan);
        false
    }

    pub fn tick(&self, now_ms: u64) -> InputShareState {
        let (plan, result) = {
            let mut st = self.lock();
            let mut plan = PendingTeardown::default();
            if st.state == InputShareState::AwaitingConsent {
                if st.is_consent_timed_out(now_ms) {
                    plan = st.transition_to_revoked(
                        InputShareGateReason::ConsentDeniedOrTimedOut,
                        true,
                        false,
                    );
                }
            } else if matches!(
                st.state,
                InputShareState::ReadyStandby | InputShareState::Controlling
            ) && st.is_lease_expired(now_ms)
            {
                plan = st.transition_to_revoked(
                    InputShareGateReason::ControlLeaseExpired,
                    true,
                    false,
                );
            }
            (plan, st.state)
        };
        self.execute_teardown(plan);
        result
    }

    pub fn emergency_reclaim_local(&self, reason: InputShareGateReason) -> InputShareState {
        let (plan, mut new_state) = {
            let mut st = self.lock();
            let keep_standby = reason == InputShareGateReason::Ok
                && st.consent_granted
                && matches!(
                    st.state,
                    InputShareState::Controlling | InputShareState::ReadyStandby
                )
                && self.hid.is_registered()
                && !self.hid.is_disconnected();

            if keep_standby {
                st.reclaim_count += 1;
                st.state = InputShareState::ReadyStandby;
                st.gate_reason = InputShareGateReason::Ok;
                st.directive = EngineState::standby_directive();
                st.clear_active_input_tracking(false);
                (
                    PendingTeardown {
                        release_all: true,
                        unregister_all: false,
                        mark_disconnected: false,
                    },
                    InputShareState::ReadyStandby,
                )
            } else {
                let already_revoked = st.state == InputShareState::RevokedOrStopped;
                let disconnected = reason == InputShareGateReason::TransportDisconnected
                    || self.hid.is_disconnected();
                if !already_revoked && st.state != InputShareState::Controlling {
                    st.reclaim_count += 1;
                }
                let plan = st.transition_to_revoked(reason, true, disconnected);
                (plan, InputShareState::RevokedOrStopped)
            }
        };

        if plan.mark_disconnected {
            self.hid.on_transport_disconnected();
        } else {
            if plan.release_all && self.hid.is_registered() {
                let rel_err = self.hid.release_all();
                if rel_err == AoaHidError::DeviceDisconnected {
                    {
                        let mut st = self.lock();
                        let _ = st.transition_to_revoked(
                            InputShareGateReason::TransportDisconnected,
                            true,
                            true,
                        );
                        new_state = InputShareState::RevokedOrStopped;
                    }
                    self.hid.on_transport_disconnected();
                    return new_state;
                }
            }
            if plan.unregister_all {
                let _ = self.hid.unregister_all();
            }
        }
        new_state
    }

    pub fn on_remote_stop_or_revoke(&self) {
        let plan = self.lock().transition_to_revoked(
            InputShareGateReason::ConsentDeniedOrTimedOut,
            true,
            false,
        );
        self.execute_teardown(plan);
    }

    pub fn on_host_lock_or_sleep(&self) {
        let plan = self.lock().transition_to_revoked(
            InputShareGateReason::ConsentDeniedOrTimedOut,
            true,
            false,
        );
        self.execute_teardown(plan);
    }

    pub fn on_transport_disconnected(&self) {
        let plan = self.lock().transition_to_revoked(
            InputShareGateReason::TransportDisconnected,
            true,
            true,
        );
        self.execute_teardown(plan);
    }

    pub fn seed_preexisting_host_keys(&self, modifiers: u8, keys: &[u8]) {
        let mut st = self.lock();
        st.preexisting_modifiers = modifiers;
        st.preexisting_keys = [0; 6];
        let mut idx = 0usize;
        for &key in keys {
            if key == 0 || st.preexisting_keys[..idx].contains(&key) {
                continue;
            }
            if idx < st.preexisting_keys.len() {
                st.preexisting_keys[idx] = key;
                idx += 1;
            }
        }
    }

    pub fn forward_keyboard_event(
        &self,
        report: &KeyboardHidReport,
        auth_generation: u64,
        now_ms: u64,
    ) -> InputShareForwardStatus {
        let mut plan = PendingTeardown::default();
        let mut to_send = KeyboardHidReport::default();
        let mut should_teardown = false;
        let mut prev_translated_active = false;
        let mut reject_status = InputShareForwardStatus::Forwarded;

        {
            let mut st = self.lock();
            if matches!(
                st.state,
                InputShareState::ReadyStandby | InputShareState::Controlling
            ) && st.is_lease_expired(now_ms)
            {
                plan = st.transition_to_revoked(
                    InputShareGateReason::ControlLeaseExpired,
                    true,
                    false,
                );
                should_teardown = true;
                reject_status = InputShareForwardStatus::RejectedLeaseExpired;
            }
            if !should_teardown {
                if st.state != InputShareState::Controlling {
                    return InputShareForwardStatus::RejectedNotControlling;
                }
                if auth_generation != st.auth_generation {
                    return InputShareForwardStatus::RejectedStaleGeneration;
                }
                if self.hid.is_disconnected() || !self.hid.is_registered() {
                    plan = st.transition_to_revoked(
                        InputShareGateReason::TransportDisconnected,
                        true,
                        true,
                    );
                    should_teardown = true;
                    reject_status = InputShareForwardStatus::RejectedTransportDisconnected;
                } else {
                    if is_local_reserved_shortcut(
                        st.config.host_os,
                        &st.config.reclaim_hotkey,
                        report,
                    ) {
                        return InputShareForwardStatus::BlockedReservedShortcut;
                    }

                    let (pruned, suppressed_preexisting) =
                        st.prune_and_suppress_preexisting(report);
                    to_send = pruned;

                    if is_local_reserved_shortcut(
                        st.config.host_os,
                        &st.config.reclaim_hotkey,
                        &to_send,
                    ) {
                        return InputShareForwardStatus::BlockedReservedShortcut;
                    }

                    if suppressed_preexisting && to_send == st.last_forwarded_kb {
                        return InputShareForwardStatus::SuppressedPreexisting;
                    }

                    prev_translated_active = st.translated_edit_active;
                    let translated_event = st.apply_shortcut_translation(&mut to_send);

                    if translated_event && to_send == st.last_forwarded_kb {
                        return InputShareForwardStatus::SuppressedDuplicate;
                    }
                    if suppressed_preexisting && to_send == st.last_forwarded_kb {
                        st.translated_edit_active = prev_translated_active;
                        return InputShareForwardStatus::SuppressedPreexisting;
                    }
                }
            }
        }

        if should_teardown {
            self.execute_teardown(plan);
            return reject_status;
        }

        let err = self.hid.send_keyboard_report(&to_send);
        if err == AoaHidError::DeviceDisconnected {
            let dc_plan = self.lock().transition_to_revoked(
                InputShareGateReason::TransportDisconnected,
                true,
                true,
            );
            self.execute_teardown(dc_plan);
            return InputShareForwardStatus::RejectedTransportDisconnected;
        }
        if err != AoaHidError::Ok {
            let mut st = self.lock();
            if st.state == InputShareState::Controlling && st.auth_generation == auth_generation {
                st.translated_edit_active = prev_translated_active;
            }
            return InputShareForwardStatus::SendFailed;
        }

        let mut st = self.lock();
        if st.state == InputShareState::Controlling && st.auth_generation == auth_generation {
            st.last_forwarded_kb = to_send;
            st.forwarded_key_events_count += 1;
        }
        InputShareForwardStatus::Forwarded
    }

    pub fn forward_mouse_event(
        &self,
        report: &MouseHidReport,
        auth_generation: u64,
        now_ms: u64,
    ) -> InputShareForwardStatus {
        let mut plan = PendingTeardown::default();
        let mut should_teardown = false;
        let mut reject_status = InputShareForwardStatus::Forwarded;

        {
            let mut st = self.lock();
            if matches!(
                st.state,
                InputShareState::ReadyStandby | InputShareState::Controlling
            ) && st.is_lease_expired(now_ms)
            {
                plan = st.transition_to_revoked(
                    InputShareGateReason::ControlLeaseExpired,
                    true,
                    false,
                );
                should_teardown = true;
                reject_status = InputShareForwardStatus::RejectedLeaseExpired;
            }
            if !should_teardown {
                if st.state != InputShareState::Controlling {
                    return InputShareForwardStatus::RejectedNotControlling;
                }
                if auth_generation != st.auth_generation {
                    return InputShareForwardStatus::RejectedStaleGeneration;
                }
                if self.hid.is_disconnected() || !self.hid.is_registered() {
                    plan = st.transition_to_revoked(
                        InputShareGateReason::TransportDisconnected,
                        true,
                        true,
                    );
                    should_teardown = true;
                    reject_status = InputShareForwardStatus::RejectedTransportDisconnected;
                }
            }
        }

        if should_teardown {
            self.execute_teardown(plan);
            return reject_status;
        }

        let err = self.hid.send_mouse_report(report);
        if err == AoaHidError::DeviceDisconnected {
            let dc_plan = self.lock().transition_to_revoked(
                InputShareGateReason::TransportDisconnected,
                true,
                true,
            );
            self.execute_teardown(dc_plan);
            return InputShareForwardStatus::RejectedTransportDisconnected;
        }
        if err != AoaHidError::Ok {
            return InputShareForwardStatus::SendFailed;
        }

        let mut st = self.lock();
        if st.state == InputShareState::Controlling && st.auth_generation == auth_generation {
            st.forwarded_mouse_events_count += 1;
        }
        InputShareForwardStatus::Forwarded
    }

    #[must_use]
    pub fn state(&self) -> InputShareState {
        self.lock().state
    }

    #[must_use]
    pub fn gate_reason(&self) -> InputShareGateReason {
        self.lock().gate_reason
    }

    #[must_use]
    pub fn auth_generation(&self) -> u64 {
        self.lock().auth_generation
    }

    #[must_use]
    pub fn resource_directive(&self) -> ResourceDirective {
        self.lock().directive
    }

    #[must_use]
    pub fn diagnostic_snapshot(&self) -> DiagnosticSnapshot {
        let st = self.lock();
        DiagnosticSnapshot {
            state: st.state,
            gate_reason: st.gate_reason,
            auth_generation: st.auth_generation,
            forwarded_key_events_count: st.forwarded_key_events_count,
            forwarded_mouse_events_count: st.forwarded_mouse_events_count,
            reclaim_count: st.reclaim_count,
        }
    }

    #[must_use]
    pub fn is_forwarding_allowed(&self) -> bool {
        let st = self.lock();
        st.state == InputShareState::Controlling && st.consent_granted
    }

    #[must_use]
    pub fn has_permanent_grant(&self) -> bool {
        let st = self.lock();
        st.consent_granted && st.granted_choice == ConsentChoice::GrantAlways
    }
}
