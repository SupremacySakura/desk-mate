//! Policy and one-shot per-session state machine for user-selectable default
//! mode after connecting to a DeskMate host.
//!
//! Aligned with Android `DefaultConnectModePolicy.java` and ArkTS
//! `DefaultConnectModePolicy.ets`, including ArkTS's `'last_used' -> restore_last`
//! normalization alias.

use std::collections::BTreeMap;

pub const MODE_STAY_HOME: &str = "stay_home";
pub const MODE_EXTEND_DISPLAY: &str = "extend_display";
pub const MODE_MIRROR_DISPLAY: &str = "mirror_display";
pub const MODE_KEYBOARD_TRACKPAD: &str = "keyboard_trackpad";
pub const MODE_DRAWING_TABLET: &str = "drawing_tablet";
pub const MODE_INPUT_SHARE: &str = "input_share";
/// Layout alias inside Keyboard & Trackpad (NOT a 6th work mode).
pub const MODE_VIBE_CODING: &str = "vibe_coding";
pub const MODE_RESTORE_LAST: &str = "restore_last";

pub const NOTICE_MIRROR_UNSUPPORTED: &str = "当前电脑端不支持镜像主屏，已停留在首页";
pub const NOTICE_DRAWING_TABLET_PHONE_UNSUPPORTED: &str =
    "当前设备为手机形态，不支持数位板模式，已停留在首页";
pub const NOTICE_DRAWING_TABLET_HOST_UNSUPPORTED: &str = "当前电脑端不支持数位板模式，已停留在首页";
pub const NOTICE_INPUT_SHARE_REQUIRES_CONSENT: &str =
    "键鼠共享需要独立授权与验证后才能进入，已停留在首页";
pub const NOTICE_INPUT_SHARE_RESTART_REVIEW: &str =
    "应用重启后不会自动恢复键鼠共享，请确认后重新授权进入";
pub const NOTICE_VIBE_RESTART_REVIEW: &str =
    "应用重启后不会自动恢复录音或锁定对讲，请确认后继续进入 Vibe 布局";
pub const NOTICE_RESTART_PENDING_REVIEW: &str = "应用重启后已保留待继续任务，请确认后再进入";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct OptionMeta {
    pub value: &'static str,
    pub title: &'static str,
    pub subtitle: &'static str,
}

pub const OPTIONS: [OptionMeta; 6] = [
    OptionMeta {
        value: MODE_STAY_HOME,
        title: "停留在首页",
        subtitle: "连接后停留在首页，手动选择模式",
    },
    OptionMeta {
        value: MODE_EXTEND_DISPLAY,
        title: "扩展副屏",
        subtitle: "连接后自动进入扩展副屏",
    },
    OptionMeta {
        value: MODE_MIRROR_DISPLAY,
        title: "镜像主屏",
        subtitle: "连接后自动进入镜像主屏",
    },
    OptionMeta {
        value: MODE_KEYBOARD_TRACKPAD,
        title: "键盘与触控板",
        subtitle: "连接后自动进入键盘与触控板",
    },
    OptionMeta {
        value: MODE_DRAWING_TABLET,
        title: "数位板",
        subtitle: "连接后自动进入数位板",
    },
    OptionMeta {
        value: MODE_RESTORE_LAST,
        title: "恢复上次模式",
        subtitle: "自动进入上一次实际进入过的工作模式；若尚无有效记录则停留在首页",
    },
];

const INPUT_SHARE_OPTION: OptionMeta = OptionMeta {
    value: MODE_INPUT_SHARE,
    title: "键鼠共享",
    subtitle: "用电脑键鼠操控本设备原生应用（需独立授权与验证）",
};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Action {
    None,
    EnterMode,
    StayHomeWithNotice,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Decision {
    pub action: Action,
    pub target_work_mode: &'static str,
    pub notice_message: &'static str,
    pub open_vibe_layout: bool,
    pub resume_recording: bool,
    pub resume_ptt_lock: bool,
    pub resume_pending_send: bool,
    pub requires_review: bool,
}

impl Decision {
    pub const fn none() -> Self {
        Self {
            action: Action::None,
            target_work_mode: "",
            notice_message: "",
            open_vibe_layout: false,
            resume_recording: false,
            resume_ptt_lock: false,
            resume_pending_send: false,
            requires_review: false,
        }
    }

    pub const fn enter_mode(target_work_mode: &'static str) -> Self {
        Self {
            action: Action::EnterMode,
            target_work_mode,
            notice_message: "",
            open_vibe_layout: false,
            resume_recording: false,
            resume_ptt_lock: false,
            resume_pending_send: false,
            requires_review: false,
        }
    }

    pub const fn enter_vibe_coding() -> Self {
        Self {
            action: Action::EnterMode,
            target_work_mode: MODE_KEYBOARD_TRACKPAD,
            notice_message: "",
            open_vibe_layout: true,
            resume_recording: false,
            resume_ptt_lock: false,
            resume_pending_send: false,
            requires_review: false,
        }
    }

    pub const fn stay_home_with_notice(notice_message: &'static str) -> Self {
        Self {
            action: Action::StayHomeWithNotice,
            target_work_mode: "",
            notice_message,
            open_vibe_layout: false,
            resume_recording: false,
            resume_ptt_lock: false,
            resume_pending_send: false,
            requires_review: false,
        }
    }

    pub const fn stay_home_for_review(
        target_work_mode: &'static str,
        notice_message: &'static str,
        open_vibe_layout: bool,
    ) -> Self {
        Self {
            action: Action::StayHomeWithNotice,
            target_work_mode,
            notice_message,
            open_vibe_layout,
            resume_recording: false,
            resume_ptt_lock: false,
            resume_pending_send: false,
            requires_review: true,
        }
    }
}

pub fn options() -> &'static [OptionMeta; 6] {
    &OPTIONS
}

#[inline]
pub fn normalize_host_id(raw_host_id: &str) -> &str {
    raw_host_id.trim()
}

#[inline]
pub fn is_vibe_coding_alias(raw: &str) -> bool {
    raw.trim() == MODE_VIBE_CODING
}

#[inline]
pub fn is_work_mode(raw: &str) -> bool {
    matches!(
        raw.trim(),
        MODE_EXTEND_DISPLAY
            | MODE_MIRROR_DISPLAY
            | MODE_KEYBOARD_TRACKPAD
            | MODE_DRAWING_TABLET
            | MODE_INPUT_SHARE
    )
}

/// Normalizes a user preference string. Maps ArkTS legacy `"last_used"` to
/// [`MODE_RESTORE_LAST`].
pub fn normalize_preference(raw: &str) -> &'static str {
    let trimmed = raw.trim();
    if trimmed == "last_used" {
        return MODE_RESTORE_LAST;
    }
    if trimmed == MODE_INPUT_SHARE {
        return MODE_INPUT_SHARE;
    }
    for opt in OPTIONS {
        if opt.value == trimmed {
            return opt.value;
        }
    }
    MODE_STAY_HOME
}

pub fn normalize_last_work_mode(raw: &str) -> &'static str {
    let trimmed = raw.trim();
    match trimmed {
        MODE_VIBE_CODING | MODE_KEYBOARD_TRACKPAD => MODE_KEYBOARD_TRACKPAD,
        MODE_EXTEND_DISPLAY => MODE_EXTEND_DISPLAY,
        MODE_MIRROR_DISPLAY => MODE_MIRROR_DISPLAY,
        MODE_DRAWING_TABLET => MODE_DRAWING_TABLET,
        MODE_INPUT_SHARE => MODE_INPUT_SHARE,
        _ => "",
    }
}

pub fn find_option(raw: &str) -> OptionMeta {
    let normalized = normalize_preference(raw);
    if normalized == MODE_INPUT_SHARE {
        return INPUT_SHARE_OPTION;
    }
    for opt in OPTIONS {
        if opt.value == normalized {
            return opt;
        }
    }
    OPTIONS[0]
}

pub fn preference_title(raw: &str) -> &'static str {
    find_option(raw).title
}

pub fn work_mode_title(raw_work_mode: &str) -> &'static str {
    let normalized = normalize_last_work_mode(raw_work_mode);
    if normalized.is_empty() {
        ""
    } else {
        find_option(normalized).title
    }
}

pub fn recommended_quick_action(is_phone: bool, raw_last_successful_mode: &str) -> &'static str {
    if is_phone {
        return "";
    }
    let last = normalize_last_work_mode(raw_last_successful_mode);
    if last.is_empty() {
        MODE_EXTEND_DISPLAY
    } else {
        last
    }
}

pub fn recommended_quick_action_title(
    is_phone: bool,
    raw_last_successful_mode: &str,
) -> &'static str {
    work_mode_title(recommended_quick_action(is_phone, raw_last_successful_mode))
}

pub fn summary_text(raw_preference: &str, raw_last_work_mode: &str) -> String {
    let opt = find_option(raw_preference);
    if opt.value == MODE_RESTORE_LAST {
        let last_title = work_mode_title(raw_last_work_mode);
        if !last_title.is_empty() {
            return format!("恢复上次模式 · 当前记忆：{last_title}");
        }
        return "恢复上次模式 · 暂无记录，将停留在首页".to_owned();
    }
    opt.subtitle.to_owned()
}

pub fn diagnostic_preference_label(raw_preference: &str) -> String {
    let opt = find_option(raw_preference);
    format!("{} ({})", opt.title, opt.value)
}

pub fn diagnostic_last_work_mode_label(raw_last_work_mode: &str) -> String {
    let normalized = normalize_last_work_mode(raw_last_work_mode);
    if normalized.is_empty() {
        "暂无记录".to_owned()
    } else {
        format!("{} ({})", work_mode_title(normalized), normalized)
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PendingTaskIntent {
    pub host_id: String,
    pub target_mode: String,
    pub transport_preference: String,
    pub explicit_user_click: bool,
    pub created_before_restart: bool,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct RestartRecoveryState {
    pub pending_intent: PendingTaskIntent,
    pub review_required: bool,
    pub auto_enter_allowed: bool,
    pub open_vibe_layout: bool,
    pub resume_recording: bool,
    pub resume_ptt_lock: bool,
    pub resume_pending_send: bool,
    pub notice_message: &'static str,
}

impl PendingTaskIntent {
    pub fn new(
        host_id: &str,
        target_mode: &str,
        transport_preference: &str,
        explicit_user_click: bool,
        created_before_restart: bool,
    ) -> Self {
        Self {
            host_id: normalize_host_id(host_id).to_owned(),
            target_mode: target_mode.trim().to_owned(),
            transport_preference: transport_preference.trim().to_owned(),
            explicit_user_click,
            created_before_restart,
        }
    }

    pub fn mark_created_before_restart(&self) -> Self {
        Self {
            host_id: self.host_id.clone(),
            target_mode: self.target_mode.clone(),
            transport_preference: self.transport_preference.clone(),
            explicit_user_click: self.explicit_user_click,
            created_before_restart: true,
        }
    }

    pub fn is_vibe_coding_layout(&self) -> bool {
        is_vibe_coding_alias(&self.target_mode)
    }

    pub fn resolved_work_mode(&self) -> &'static str {
        normalize_last_work_mode(&self.target_mode)
    }

    pub fn is_sensitive_input(&self) -> bool {
        self.resolved_work_mode() == MODE_INPUT_SHARE
    }

    pub fn matches_host(&self, current_host_id: &str) -> bool {
        let normalized_current = normalize_host_id(current_host_id);
        !self.host_id.is_empty() && self.host_id == normalized_current
    }

    pub fn consume_after_restart(&self) -> RestartRecoveryState {
        let resolved = self.resolved_work_mode();
        let vibe = self.is_vibe_coding_layout();
        if self.created_before_restart {
            let notice = if self.is_sensitive_input() {
                NOTICE_INPUT_SHARE_RESTART_REVIEW
            } else if vibe {
                NOTICE_VIBE_RESTART_REVIEW
            } else {
                NOTICE_RESTART_PENDING_REVIEW
            };
            let review_mode = if resolved.is_empty() {
                self.target_mode.clone()
            } else if vibe {
                MODE_VIBE_CODING.to_owned()
            } else {
                resolved.to_owned()
            };
            return RestartRecoveryState {
                pending_intent: PendingTaskIntent::new(
                    &self.host_id,
                    &review_mode,
                    &self.transport_preference,
                    false,
                    true,
                ),
                review_required: true,
                auto_enter_allowed: false,
                open_vibe_layout: vibe,
                resume_recording: false,
                resume_ptt_lock: false,
                resume_pending_send: false,
                notice_message: notice,
            };
        }
        RestartRecoveryState {
            pending_intent: self.clone(),
            review_required: false,
            auto_enter_allowed: !resolved.is_empty(),
            open_vibe_layout: vibe,
            resume_recording: false,
            resume_ptt_lock: false,
            resume_pending_send: false,
            notice_message: "",
        }
    }
}

#[derive(Debug, Clone, Default)]
struct HostModeEntry {
    default_preference: &'static str,
    last_successful_work_mode: &'static str,
    last_was_vibe_layout: bool,
}

/// Per-computer mode memory keyed strictly by stable `host_id` (never display name alone).
#[derive(Debug, Clone, Default)]
pub struct PerHostModeMemory {
    entries: BTreeMap<String, HostModeEntry>,
}

impl PerHostModeMemory {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn set_host_default_preference(&mut self, host_id: &str, raw_pref: &str) {
        let id = normalize_host_id(host_id);
        if id.is_empty() {
            return;
        }
        let entry = self.entries.entry(id.to_owned()).or_default();
        entry.default_preference = normalize_preference(raw_pref);
    }

    pub fn get_host_default_preference(
        &self,
        host_id: &str,
        fallback_global_pref: &str,
    ) -> &'static str {
        let fallback = normalize_preference(fallback_global_pref);
        let id = normalize_host_id(host_id);
        if id.is_empty() {
            return fallback;
        }
        match self.entries.get(id) {
            Some(entry) if !entry.default_preference.is_empty() => entry.default_preference,
            _ => fallback,
        }
    }

    pub fn record_mode_outcome(
        &mut self,
        host_id: &str,
        raw_work_mode: &str,
        succeeded: bool,
    ) -> bool {
        if !succeeded {
            return false;
        }
        let id = normalize_host_id(host_id);
        if id.is_empty() {
            return false;
        }
        let is_vibe = is_vibe_coding_alias(raw_work_mode);
        let normalized = normalize_last_work_mode(raw_work_mode);
        if normalized.is_empty() {
            return false;
        }
        let entry = self.entries.entry(id.to_owned()).or_default();
        entry.last_successful_work_mode = normalized;
        entry.last_was_vibe_layout = is_vibe;
        true
    }

    pub fn get_last_successful_work_mode(&self, host_id: &str) -> &'static str {
        let id = normalize_host_id(host_id);
        if id.is_empty() {
            return "";
        }
        self.entries
            .get(id)
            .map_or("", |e| e.last_successful_work_mode)
    }

    pub fn was_last_mode_vibe_layout(&self, host_id: &str) -> bool {
        let id = normalize_host_id(host_id);
        if id.is_empty() {
            return false;
        }
        self.entries.get(id).is_some_and(|e| e.last_was_vibe_layout)
    }

    pub fn remove_host(&mut self, host_id: &str) -> bool {
        let id = normalize_host_id(host_id);
        if id.is_empty() {
            return false;
        }
        self.entries.remove(id).is_some()
    }

    pub fn len(&self) -> usize {
        self.entries.len()
    }

    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }
}

#[derive(Debug, Clone, Copy)]
pub struct EvaluateInput<'a> {
    pub connected: bool,
    pub session_ready: bool,
    pub frame_ready: bool,
    pub is_on_home_page: bool,
    pub raw_preference: &'a str,
    pub raw_last_work_mode: &'a str,
    pub host_supports_mirror_display: bool,
    pub host_supports_stylus_pen: bool,
    pub is_phone: bool,
    pub input_share_consent_granted: bool,
    pub input_share_aoa_hid_verified: bool,
    pub last_was_vibe_layout: bool,
    pub pending_intent: Option<&'a PendingTaskIntent>,
    pub current_host_id: &'a str,
}

impl Default for EvaluateInput<'_> {
    fn default() -> Self {
        Self {
            connected: false,
            session_ready: false,
            frame_ready: false,
            is_on_home_page: true,
            raw_preference: MODE_STAY_HOME,
            raw_last_work_mode: "",
            host_supports_mirror_display: true,
            host_supports_stylus_pen: true,
            is_phone: false,
            input_share_consent_granted: false,
            input_share_aoa_hid_verified: false,
            last_was_vibe_layout: false,
            pending_intent: None,
            current_host_id: "",
        }
    }
}

/// Stateful one-shot per-session gate preventing bounce-back when the user
/// returns to HOME within an active session.
#[derive(Debug, Clone, Default)]
pub struct SessionController {
    was_connected: bool,
    auto_enter_consumed_for_session: bool,
}

impl SessionController {
    pub fn new() -> Self {
        Self::default()
    }

    #[inline]
    pub fn was_connected(&self) -> bool {
        self.was_connected
    }

    #[inline]
    pub fn is_auto_enter_consumed_for_session(&self) -> bool {
        self.auto_enter_consumed_for_session
    }

    pub fn reset_session(&mut self) {
        self.was_connected = false;
        self.auto_enter_consumed_for_session = false;
    }

    pub fn mark_active_session_consumed(&mut self) {
        self.was_connected = true;
        self.auto_enter_consumed_for_session = true;
    }

    pub fn mark_consumed_for_current_session(&mut self) {
        self.mark_active_session_consumed();
    }

    pub fn evaluate(&mut self, input: &EvaluateInput<'_>) -> Decision {
        if !input.connected {
            self.was_connected = false;
            self.auto_enter_consumed_for_session = false;
            return Decision::none();
        }

        self.was_connected = true;

        let intent_matches_host = input
            .pending_intent
            .is_some_and(|i| i.host_id.is_empty() || i.matches_host(input.current_host_id));
        let has_explicit_click =
            intent_matches_host && input.pending_intent.is_some_and(|i| i.explicit_user_click);

        if intent_matches_host
            && input
                .pending_intent
                .is_some_and(|i| i.created_before_restart)
        {
            if !input.session_ready {
                return Decision::none();
            }
            let recovery = input.pending_intent.unwrap().consume_after_restart();
            self.auto_enter_consumed_for_session = true;
            return Decision::stay_home_for_review(
                recovery.pending_intent.resolved_work_mode(),
                recovery.notice_message,
                recovery.open_vibe_layout,
            );
        }

        let (target, want_vibe) = if has_explicit_click {
            if !input.session_ready {
                return Decision::none();
            }
            let intent = input.pending_intent.unwrap();
            let resolved = intent.resolved_work_mode();
            if resolved.is_empty() {
                return Decision::none();
            }
            (resolved, intent.is_vibe_coding_layout())
        } else {
            if self.auto_enter_consumed_for_session || !input.session_ready {
                return Decision::none();
            }
            if !input.is_on_home_page {
                self.auto_enter_consumed_for_session = true;
                return Decision::none();
            }
            let pref = normalize_preference(input.raw_preference);
            if pref == MODE_STAY_HOME {
                self.auto_enter_consumed_for_session = true;
                return Decision::none();
            }
            let (t, vibe) = if pref == MODE_RESTORE_LAST {
                let vibe =
                    input.last_was_vibe_layout || is_vibe_coding_alias(input.raw_last_work_mode);
                let normalized_last = normalize_last_work_mode(input.raw_last_work_mode);
                let target = if vibe && normalized_last.is_empty() {
                    MODE_KEYBOARD_TRACKPAD
                } else {
                    normalized_last
                };
                (target, vibe)
            } else {
                (pref, false)
            };
            if t.is_empty() {
                self.auto_enter_consumed_for_session = true;
                return Decision::none();
            }
            (t, vibe)
        };

        if target == MODE_MIRROR_DISPLAY && !input.host_supports_mirror_display {
            self.auto_enter_consumed_for_session = true;
            return Decision::stay_home_with_notice(NOTICE_MIRROR_UNSUPPORTED);
        }

        if target == MODE_DRAWING_TABLET {
            if input.is_phone {
                self.auto_enter_consumed_for_session = true;
                return Decision::stay_home_with_notice(NOTICE_DRAWING_TABLET_PHONE_UNSUPPORTED);
            }
            if !input.host_supports_stylus_pen {
                self.auto_enter_consumed_for_session = true;
                return Decision::stay_home_with_notice(NOTICE_DRAWING_TABLET_HOST_UNSUPPORTED);
            }
        }

        if target == MODE_INPUT_SHARE
            && (!has_explicit_click
                || !input.input_share_consent_granted
                || !input.input_share_aoa_hid_verified)
        {
            self.auto_enter_consumed_for_session = true;
            return Decision::stay_home_with_notice(NOTICE_INPUT_SHARE_REQUIRES_CONSENT);
        }

        if target == MODE_EXTEND_DISPLAY && !input.frame_ready {
            return Decision::none();
        }

        self.auto_enter_consumed_for_session = true;
        if target == MODE_KEYBOARD_TRACKPAD && want_vibe {
            Decision::enter_vibe_coding()
        } else {
            Decision::enter_mode(target)
        }
    }
}
