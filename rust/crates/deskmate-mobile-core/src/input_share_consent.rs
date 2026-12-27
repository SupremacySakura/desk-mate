//! State machine and independent trusted-host allow-list for Mode 5
//! (Input Share / 键鼠共享) consent, revocation, background persistent stop
//! banner, and capability gating.

use std::collections::BTreeMap;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Phase {
    #[default]
    Idle,
    UnsupportedCombination,
    PromptingConsent,
    StandbyReady,
    ActivelyControlling,
    RevokedOrStopped,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum ConsentChoice {
    #[default]
    Deny,
    AllowOnce,
    AllowAlways,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum StopReason {
    #[default]
    None,
    UserTappedStop,
    UserRevokedTrust,
    ScreenLocked,
    ModeExited,
    TransportDisconnected,
    ConsentTimedOut,
    ConsentCancelled,
    HostUnverifiedCombination,
}

pub const SCOPE_EXPLANATION: &str = "允许此电脑使用键盘和鼠标操控本设备上的第三方应用";
pub const STOP_EXPLANATION: &str =
    "退到后台仍可通过常驻状态栏或桌伴随时停止，也可在电脑端按紧急快捷键取回";

pub const CHOICE_LABEL_ALLOW_ONCE: &str = "仅本次允许";
pub const CHOICE_LABEL_ALLOW_ALWAYS: &str = "始终允许这台电脑";
pub const CHOICE_LABEL_DENY: &str = "拒绝控制";

pub const STATUS_STANDBY_READY: &str = "已就绪，按快捷键控制此平板";
pub const STATUS_ACTIVELY_CONTROLLING: &str = "正在被电脑控制 · 点击停止";
pub const STOP_BUTTON_LABEL: &str = "停止键鼠共享";

pub const UNSUPPORTED_COMBINATION_EXPLANATION: &str =
    "当前设备与电脑组合尚未验证支持 AOA HID 键鼠共享，已保留扩展副屏、镜像主屏、键盘与触控板、数位板四项原有模式";
pub const WEAK_IDENTITY_EXPLANATION: &str =
    "无法核验稳定可信电脑身份（仅有名称、序列号或临时 USB 标识），仅支持「仅本次允许」";

pub const DEFAULT_PROMPT_CHOICE: ConsentChoice = ConsentChoice::AllowOnce;

#[inline]
pub fn normalize_text(raw: &str) -> &str {
    raw.trim()
}

pub fn choice_label(choice: ConsentChoice) -> &'static str {
    match choice {
        ConsentChoice::AllowOnce => CHOICE_LABEL_ALLOW_ONCE,
        ConsentChoice::AllowAlways => CHOICE_LABEL_ALLOW_ALWAYS,
        ConsentChoice::Deny => CHOICE_LABEL_DENY,
    }
}

/// Independent trusted-host allow-list bound strictly to a verified stable
/// `host_identity_hash`. Two hosts with the same display name but different
/// identity hashes never share trust.
#[derive(Debug, Clone, Default)]
pub struct TrustedHostAllowList {
    trusted_display_names_by_hash: BTreeMap<String, String>,
}

impl TrustedHostAllowList {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn grant_always(
        &mut self,
        host_identity_hash: &str,
        host_display_name: &str,
        verified_stable: bool,
    ) -> bool {
        if !verified_stable {
            return false;
        }
        let hash = normalize_text(host_identity_hash);
        if hash.is_empty() {
            return false;
        }
        self.trusted_display_names_by_hash.insert(
            hash.to_owned(),
            normalize_text(host_display_name).to_owned(),
        );
        true
    }

    pub fn is_trusted(&self, host_identity_hash: &str, verified_stable: bool) -> bool {
        if !verified_stable {
            return false;
        }
        let hash = normalize_text(host_identity_hash);
        if hash.is_empty() {
            return false;
        }
        self.trusted_display_names_by_hash.contains_key(hash)
    }

    pub fn revoke(&mut self, host_identity_hash: &str) -> bool {
        let hash = normalize_text(host_identity_hash);
        if hash.is_empty() {
            return false;
        }
        self.trusted_display_names_by_hash.remove(hash).is_some()
    }

    pub fn host_display_name(&self, host_identity_hash: &str) -> &str {
        let hash = normalize_text(host_identity_hash);
        if hash.is_empty() {
            return "";
        }
        self.trusted_display_names_by_hash
            .get(hash)
            .map_or("", String::as_str)
    }

    pub fn len(&self) -> usize {
        self.trusted_display_names_by_hash.len()
    }

    pub fn is_empty(&self) -> bool {
        self.trusted_display_names_by_hash.is_empty()
    }

    pub fn clear(&mut self) {
        self.trusted_display_names_by_hash.clear();
    }
}

/// Per-client lifecycle controller enforcing explicit consent, independent
/// trust allow-list checks, monotonic `auth_generation` fencing, background
/// persistent stop banner requirement, and immediate revocation/stop.
#[derive(Debug, Clone)]
pub struct InputShareConsentController {
    allow_list: TrustedHostAllowList,
    phase: Phase,
    stop_reason: StopReason,

    host_display_name: String,
    host_identity_hash: String,
    host_identity_verified_stable: bool,
    aoa_hid_verified: bool,
    session_gen: i64,

    next_auth_generation: i64,
    active_auth_generation: i64,

    allow_always_option_enabled: bool,
    default_choice: ConsentChoice,
    last_effective_choice: ConsentChoice,
    persisted_long_term: bool,
    trusted_host_recognized: bool,
    preserves_other_four_modes: bool,
    must_send_stop_control: bool,
    app_in_background: bool,

    last_event_at_ms: i64,
    prompt_opened_at_ms: i64,
    explanation: &'static str,
}

impl Default for InputShareConsentController {
    fn default() -> Self {
        Self::new()
    }
}

impl InputShareConsentController {
    pub fn new() -> Self {
        Self::with_allow_list(TrustedHostAllowList::new())
    }

    pub fn with_allow_list(allow_list: TrustedHostAllowList) -> Self {
        Self {
            allow_list,
            phase: Phase::Idle,
            stop_reason: StopReason::None,
            host_display_name: String::new(),
            host_identity_hash: String::new(),
            host_identity_verified_stable: false,
            aoa_hid_verified: false,
            session_gen: 0,
            next_auth_generation: 0,
            active_auth_generation: 0,
            allow_always_option_enabled: false,
            default_choice: DEFAULT_PROMPT_CHOICE,
            last_effective_choice: ConsentChoice::Deny,
            persisted_long_term: false,
            trusted_host_recognized: false,
            preserves_other_four_modes: true,
            must_send_stop_control: false,
            app_in_background: false,
            last_event_at_ms: 0,
            prompt_opened_at_ms: 0,
            explanation: "",
        }
    }

    pub fn allow_list(&self) -> &TrustedHostAllowList {
        &self.allow_list
    }

    pub fn allow_list_mut(&mut self) -> &mut TrustedHostAllowList {
        &mut self.allow_list
    }

    pub fn phase(&self) -> Phase {
        self.phase
    }

    pub fn stop_reason(&self) -> StopReason {
        self.stop_reason
    }

    pub fn host_display_name(&self) -> &str {
        &self.host_display_name
    }

    pub fn host_identity_hash(&self) -> &str {
        &self.host_identity_hash
    }

    pub fn is_host_identity_verified_stable(&self) -> bool {
        self.host_identity_verified_stable
    }

    pub fn is_aoa_hid_verified(&self) -> bool {
        self.aoa_hid_verified
    }

    pub fn session_gen(&self) -> i64 {
        self.session_gen
    }

    pub fn auth_generation(&self) -> i64 {
        self.active_auth_generation
    }

    pub fn issued_auth_count(&self) -> i64 {
        self.next_auth_generation
    }

    pub fn is_allow_always_option_enabled(&self) -> bool {
        self.allow_always_option_enabled
    }

    pub fn default_choice(&self) -> ConsentChoice {
        self.default_choice
    }

    pub fn last_effective_choice(&self) -> ConsentChoice {
        self.last_effective_choice
    }

    pub fn was_persisted_long_term(&self) -> bool {
        self.persisted_long_term
    }

    pub fn is_trusted_host_recognized(&self) -> bool {
        self.trusted_host_recognized
    }

    pub fn preserves_other_four_modes(&self) -> bool {
        self.preserves_other_four_modes
    }

    pub fn is_must_send_stop_control(&self) -> bool {
        self.must_send_stop_control
    }

    pub fn is_app_in_background(&self) -> bool {
        self.app_in_background
    }

    pub fn last_event_at_ms(&self) -> i64 {
        self.last_event_at_ms
    }

    pub fn prompt_opened_at_ms(&self) -> i64 {
        self.prompt_opened_at_ms
    }

    pub fn explanation(&self) -> &'static str {
        self.explanation
    }

    pub fn is_authorized(&self) -> bool {
        self.active_auth_generation > 0
            && matches!(self.phase, Phase::StandbyReady | Phase::ActivelyControlling)
    }

    pub fn is_actively_controlling(&self) -> bool {
        self.active_auth_generation > 0 && self.phase == Phase::ActivelyControlling
    }

    pub fn is_persistent_stop_banner_required(&self) -> bool {
        matches!(self.phase, Phase::StandbyReady | Phase::ActivelyControlling)
    }

    pub fn status_label(&self) -> &'static str {
        match self.phase {
            Phase::StandbyReady => STATUS_STANDBY_READY,
            Phase::ActivelyControlling => STATUS_ACTIVELY_CONTROLLING,
            Phase::PromptingConsent => SCOPE_EXPLANATION,
            Phase::UnsupportedCombination => UNSUPPORTED_COMBINATION_EXPLANATION,
            Phase::RevokedOrStopped => {
                if self.explanation.is_empty() {
                    STOP_BUTTON_LABEL
                } else {
                    self.explanation
                }
            }
            Phase::Idle => "",
        }
    }

    pub fn request_entry(
        &mut self,
        host_display_name: &str,
        host_identity_hash: &str,
        host_identity_verified_stable: bool,
        aoa_hid_verified: bool,
        session_gen: i64,
        now_ms: i64,
    ) -> Phase {
        self.host_display_name = normalize_text(host_display_name).to_owned();
        self.host_identity_hash = normalize_text(host_identity_hash).to_owned();
        self.host_identity_verified_stable = host_identity_verified_stable;
        self.aoa_hid_verified = aoa_hid_verified;
        self.session_gen = session_gen;
        self.last_event_at_ms = now_ms;

        // Any new entry request invalidates prior auth_generation and never auto-activates.
        self.active_auth_generation = 0;
        self.persisted_long_term = false;
        self.last_effective_choice = ConsentChoice::Deny;
        self.preserves_other_four_modes = true;
        self.must_send_stop_control = false;

        if !aoa_hid_verified {
            self.phase = Phase::UnsupportedCombination;
            self.stop_reason = StopReason::HostUnverifiedCombination;
            self.allow_always_option_enabled = false;
            self.default_choice = DEFAULT_PROMPT_CHOICE;
            self.trusted_host_recognized = false;
            self.explanation = UNSUPPORTED_COMBINATION_EXPLANATION;
            return self.phase;
        }

        let stable_identity = host_identity_verified_stable && !self.host_identity_hash.is_empty();
        self.trusted_host_recognized = self
            .allow_list
            .is_trusted(&self.host_identity_hash, stable_identity);
        self.phase = Phase::PromptingConsent;
        self.stop_reason = StopReason::None;
        self.allow_always_option_enabled = stable_identity;
        self.default_choice = DEFAULT_PROMPT_CHOICE;
        self.prompt_opened_at_ms = now_ms;
        self.explanation = if stable_identity {
            SCOPE_EXPLANATION
        } else {
            WEAK_IDENTITY_EXPLANATION
        };
        self.phase
    }

    pub fn respond_to_prompt(&mut self, choice: ConsentChoice, now_ms: i64) -> Phase {
        if self.phase != Phase::PromptingConsent {
            return self.phase;
        }
        self.last_event_at_ms = now_ms;

        match choice {
            ConsentChoice::Deny => {
                self.active_auth_generation = 0;
                self.persisted_long_term = false;
                self.last_effective_choice = ConsentChoice::Deny;
                self.phase = Phase::RevokedOrStopped;
                self.stop_reason = StopReason::ConsentCancelled;
                self.must_send_stop_control = false;
                self.explanation = "已拒绝控制请求";
            }
            ConsentChoice::AllowOnce => {
                self.next_auth_generation += 1;
                self.active_auth_generation = self.next_auth_generation;
                self.persisted_long_term = false;
                self.last_effective_choice = ConsentChoice::AllowOnce;
                self.phase = Phase::StandbyReady;
                self.stop_reason = StopReason::None;
                self.must_send_stop_control = false;
                self.explanation = STATUS_STANDBY_READY;
            }
            ConsentChoice::AllowAlways => {
                let persisted = self.allow_list.grant_always(
                    &self.host_identity_hash,
                    &self.host_display_name,
                    self.host_identity_verified_stable,
                );
                self.next_auth_generation += 1;
                self.active_auth_generation = self.next_auth_generation;
                self.phase = Phase::StandbyReady;
                self.stop_reason = StopReason::None;
                self.must_send_stop_control = false;
                if persisted {
                    self.persisted_long_term = true;
                    self.trusted_host_recognized = true;
                    self.last_effective_choice = ConsentChoice::AllowAlways;
                    self.explanation = STATUS_STANDBY_READY;
                } else {
                    self.persisted_long_term = false;
                    self.trusted_host_recognized = false;
                    self.last_effective_choice = ConsentChoice::AllowOnce;
                    self.explanation = WEAK_IDENTITY_EXPLANATION;
                }
            }
        }
        self.phase
    }

    pub fn on_prompt_timeout(&mut self, now_ms: i64) -> Phase {
        if self.phase != Phase::PromptingConsent {
            return self.phase;
        }
        self.last_event_at_ms = now_ms;
        self.active_auth_generation = 0;
        self.persisted_long_term = false;
        self.last_effective_choice = ConsentChoice::Deny;
        self.phase = Phase::RevokedOrStopped;
        self.stop_reason = StopReason::ConsentTimedOut;
        self.must_send_stop_control = false;
        self.explanation = "授权请求已超时，未授予控制权";
        self.phase
    }

    pub fn on_prompt_dismissed(&mut self) -> Phase {
        if self.phase != Phase::PromptingConsent {
            return self.phase;
        }
        self.active_auth_generation = 0;
        self.persisted_long_term = false;
        self.last_effective_choice = ConsentChoice::Deny;
        self.phase = Phase::RevokedOrStopped;
        self.stop_reason = StopReason::ConsentCancelled;
        self.must_send_stop_control = false;
        self.explanation = "已取消授权请求，未授予控制权";
        self.phase
    }

    pub fn on_host_focus_entered(&mut self, auth_generation: i64) -> bool {
        if !matches!(self.phase, Phase::StandbyReady | Phase::ActivelyControlling) {
            return false;
        }
        if auth_generation <= 0 || auth_generation != self.active_auth_generation {
            return false;
        }
        self.phase = Phase::ActivelyControlling;
        self.explanation = STATUS_ACTIVELY_CONTROLLING;
        true
    }

    pub fn on_host_focus_left(&mut self, auth_generation: i64) -> bool {
        if !matches!(self.phase, Phase::StandbyReady | Phase::ActivelyControlling) {
            return false;
        }
        if auth_generation <= 0 || auth_generation != self.active_auth_generation {
            return false;
        }
        self.phase = Phase::StandbyReady;
        self.explanation = STATUS_STANDBY_READY;
        true
    }

    pub fn on_user_tap_stop(&mut self) {
        self.invalidate_and_stop(
            StopReason::UserTappedStop,
            "已停止键鼠共享，控制权已归还电脑",
        );
    }

    pub fn on_revoke_host(&mut self, target_host_identity_hash: &str) -> bool {
        let hash = normalize_text(target_host_identity_hash);
        let removed = self.allow_list.revoke(hash);
        let matches_current = !hash.is_empty() && hash == self.host_identity_hash;
        if matches_current {
            self.trusted_host_recognized = false;
            self.invalidate_and_stop(
                StopReason::UserRevokedTrust,
                "已撤销该电脑的长期授权并停止键鼠共享",
            );
        }
        removed || matches_current
    }

    pub fn on_screen_locked(&mut self) {
        self.invalidate_and_stop(StopReason::ScreenLocked, "屏幕已锁定，已立即停止键鼠共享");
    }

    pub fn on_exit_mode(&mut self) {
        self.invalidate_and_stop(StopReason::ModeExited, "已退出键鼠共享模式");
    }

    pub fn on_transport_disconnected(&mut self) {
        self.invalidate_and_stop(
            StopReason::TransportDisconnected,
            "连接已断开，键鼠共享已自动失效",
        );
    }

    pub fn on_app_moved_to_background(&mut self) {
        self.app_in_background = true;
    }

    pub fn on_app_returned_to_foreground(&mut self) {
        self.app_in_background = false;
    }

    pub fn acknowledge_stop_control_sent(&mut self) {
        self.must_send_stop_control = false;
    }

    fn invalidate_and_stop(&mut self, reason: StopReason, reason_text: &'static str) {
        self.active_auth_generation = 0;
        self.persisted_long_term = false;
        self.phase = Phase::RevokedOrStopped;
        self.stop_reason = reason;
        self.must_send_stop_control = true;
        self.explanation = reason_text;
    }
}
