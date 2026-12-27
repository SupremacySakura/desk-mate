//! Unified mobile workspace model shared by Android and HarmonyOS clients:
//! - T21: Canonical 5 work mode dictionary, forbidden short labels & legacy search aliases
//! - T31: Vibe Coding quick entry (layout inside `keyboard_trackpad`, NOT a 6th mode)
//! - T17: Phone vs tablet default order, custom reorder/reset, unified JSON persistence
//!   with backward-compatible Android `v1|custom=...|grid=...|...` migration
//! - T16: Merged home computer card state machine, multi-host switch guard &
//!   settings return tracker with `session_generation` protection
//! - T22: 6 canonical settings groups & weighted item-level search with legacy ID mapping
//! - T30: Streamlined full-screen HUD action bar (max 5, no `DISCONNECT` in primary bar;
//!   `STOP_CONTROL` safety badge pinned first)
//! - T33/T34: Reduced motion gating & Unicode scalar-safe display title clamping

use std::collections::{BTreeMap, BTreeSet};

use crate::mini_json::{self, JsonValue};

// ---- T21 Work Mode IDs ----
pub const MODE_EXTEND_DISPLAY: &str = "extend_display";
pub const MODE_MIRROR_DISPLAY: &str = "mirror_display";
pub const MODE_INPUT_SHARE: &str = "input_share";
pub const MODE_DRAWING_TABLET: &str = "drawing_tablet";
pub const MODE_KEYBOARD_TRACKPAD: &str = "keyboard_trackpad";

// ---- T31 Quick Entry ID (NOT a 6th work mode) ----
pub const ENTRY_VIBE_CODING: &str = "vibe_coding";
pub const VIBE_CODING_TITLE: &str = "Vibe Coding";
pub const VIBE_CODING_VOICE_UNAVAILABLE_NOTICE: &str =
    "麦克风不可用，语音对讲暂不可用；热键与指令仍可正常使用";
pub const VIBE_CODING_RESTART_NOTICE: &str =
    "已恢复 Vibe Coding 布局，不会自动恢复录音、锁定对讲或发送消息";

pub const MODE_ORDER_SCHEMA_VERSION: i32 = 1;
pub const MAX_HUD_PRIMARY_ACTIONS: usize = 5;

const LEGACY_ORDER_PREFIX: &str = "v1|";

// =========================================================================
// T21: Unified 5 Work Mode Dictionary
// =========================================================================

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct WorkModeSpec {
    pub id: &'static str,
    pub title: &'static str,
    pub direction_subtitle: &'static str,
    pub direction_hint: &'static str,
    pub host_resource: &'static str,
    pub wire_mode: i32,
    pub carries_video: bool,
    pub hidden_on_phone: bool,
    pub requires_independent_consent: bool,
    pub is_sixth_work_mode: bool,
    pub legacy_aliases: &'static [&'static str],
}

pub const CANONICAL_WORK_MODES: [WorkModeSpec; 5] = [
    WorkModeSpec {
        id: MODE_EXTEND_DISPLAY,
        title: "扩展副屏",
        direction_subtitle: "把平板变成电脑的第二块屏幕",
        direction_hint: "电脑画面输出至本机",
        host_resource: "独立虚拟显示目标与视频",
        wire_mode: 1,
        carries_video: true,
        hidden_on_phone: false,
        requires_independent_consent: false,
        is_sixth_work_mode: false,
        legacy_aliases: &[
            "扩展副屏",
            "扩展",
            "副屏",
            "扩展模式",
            "第二屏",
            "extend",
            "extended_display",
        ],
    },
    WorkModeSpec {
        id: MODE_MIRROR_DISPLAY,
        title: "镜像主屏",
        direction_subtitle: "同步显示电脑屏幕",
        direction_hint: "电脑屏幕同步至本机",
        host_resource: "选定的物理源与视频",
        wire_mode: 3,
        carries_video: true,
        hidden_on_phone: false,
        requires_independent_consent: false,
        is_sixth_work_mode: false,
        legacy_aliases: &[
            "镜像主屏",
            "镜像",
            "镜像模式",
            "复制屏幕",
            "投屏",
            "演示",
            "mirror",
            "mirror_display",
        ],
    },
    WorkModeSpec {
        id: MODE_INPUT_SHARE,
        title: "键鼠共享",
        direction_subtitle: "用电脑键鼠操控平板",
        direction_hint: "电脑操控本机",
        host_resource: "独立授权的键鼠转发与取回",
        wire_mode: 5,
        carries_video: false,
        hidden_on_phone: false,
        requires_independent_consent: true,
        is_sixth_work_mode: false,
        legacy_aliases: &[
            "键鼠共享",
            "共享键鼠",
            "电脑控平板",
            "反向控制",
            "电脑控制平板",
            "aoa hid",
            "hid",
            "input_share",
        ],
    },
    WorkModeSpec {
        id: MODE_DRAWING_TABLET,
        title: "数位板",
        direction_subtitle: "在平板上用笔，在电脑上看画面",
        direction_hint: "本机压感笔操控电脑",
        host_resource: "映射目标与笔输入，无视频",
        wire_mode: 4,
        carries_video: false,
        hidden_on_phone: true,
        requires_independent_consent: false,
        is_sixth_work_mode: false,
        legacy_aliases: &[
            "数位板",
            "数位屏画板",
            "绘板",
            "画板",
            "手写板",
            "压感",
            "手写笔",
            "drawing_tablet",
            "stylus",
        ],
    },
    WorkModeSpec {
        id: MODE_KEYBOARD_TRACKPAD,
        title: "键盘与触控板",
        direction_subtitle: "用手机或平板操控电脑",
        direction_hint: "本机操控电脑",
        host_resource: "电脑输入接收，通常无视频",
        wire_mode: 2,
        carries_video: false,
        hidden_on_phone: false,
        requires_independent_consent: false,
        is_sixth_work_mode: false,
        legacy_aliases: &[
            "键盘与触控板",
            "无线触控板",
            "触控板",
            "键盘",
            "键盘模式",
            "trackpad",
            "keyboard_trackpad",
        ],
    },
];

pub const FORBIDDEN_SHORT_MODE_LABELS: [&str; 3] = ["键鼠", "无线触控板", "数位屏画板"];

pub fn work_modes() -> &'static [WorkModeSpec; 5] {
    &CANONICAL_WORK_MODES
}

pub fn visible_work_modes(is_phone: bool) -> Vec<WorkModeSpec> {
    CANONICAL_WORK_MODES
        .iter()
        .copied()
        .filter(|spec| !(is_phone && spec.hidden_on_phone))
        .collect()
}

pub fn find_work_mode(mode_id: &str) -> Option<&'static WorkModeSpec> {
    let needle = mode_id.trim();
    CANONICAL_WORK_MODES.iter().find(|s| s.id == needle)
}

pub fn is_forbidden_short_label(label: &str) -> bool {
    let trimmed = label.trim();
    FORBIDDEN_SHORT_MODE_LABELS.contains(&trimmed)
}

pub fn is_mode_entry_known(id: &str) -> bool {
    let trimmed = id.trim();
    trimmed == ENTRY_VIBE_CODING || find_work_mode(trimmed).is_some()
}

pub fn is_mode_visible_for_form_factor(id: &str, is_phone: bool) -> bool {
    let trimmed = id.trim();
    if trimmed == ENTRY_VIBE_CODING {
        return true;
    }
    match find_work_mode(trimmed) {
        Some(spec) => !(is_phone && spec.hidden_on_phone),
        None => false,
    }
}

/// Resolves an ID, canonical title, or legacy alias to its canonical work mode.
/// Rejects the ambiguous short label `"键鼠"`.
pub fn resolve_work_mode_by_name_or_alias(raw: &str) -> Option<&'static WorkModeSpec> {
    let needle = raw.trim();
    if needle.is_empty() || needle == "键鼠" {
        return None;
    }
    if let Some(spec) = find_work_mode(needle) {
        return Some(spec);
    }
    let lower = needle.to_lowercase();
    for spec in &CANONICAL_WORK_MODES {
        if spec.title.to_lowercase() == lower {
            return Some(spec);
        }
        for alias in spec.legacy_aliases {
            if alias.to_lowercase() == lower {
                return Some(spec);
            }
        }
    }
    None
}

pub fn search_work_modes(query: &str, is_phone: bool) -> Vec<&'static WorkModeSpec> {
    let needle = query.trim().to_lowercase();
    if needle.is_empty() {
        return Vec::new();
    }
    let mut out = Vec::new();
    for spec in &CANONICAL_WORK_MODES {
        if is_phone && spec.hidden_on_phone {
            continue;
        }
        let matched = spec.title.to_lowercase().contains(&needle)
            || spec.direction_subtitle.to_lowercase().contains(&needle)
            || spec.id.to_lowercase().contains(&needle)
            || spec
                .legacy_aliases
                .iter()
                .any(|alias| alias.to_lowercase().contains(&needle));
        if matched {
            out.push(spec);
        }
    }
    out
}

pub fn work_mode_title(mode_id: &str) -> &'static str {
    let trimmed = mode_id.trim();
    if trimmed == ENTRY_VIBE_CODING {
        return VIBE_CODING_TITLE;
    }
    find_work_mode(trimmed).map_or("", |s| s.title)
}

pub fn work_mode_direction_subtitle(mode_id: &str) -> &'static str {
    find_work_mode(mode_id).map_or("", |s| s.direction_subtitle)
}

// =========================================================================
// T31: Vibe Coding Quick Entry (inside keyboard_trackpad, NOT a 6th mode)
// =========================================================================

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum VibePttState {
    #[default]
    Idle,
    Holding,
    Locked,
    Cancelled,
    Completed,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct VibeLaunchState {
    pub entry_id: &'static str,
    pub title: &'static str,
    pub target_work_mode_id: &'static str,
    pub layout_id: &'static str,
    pub is_sixth_work_mode: bool,
    pub orientation_layout: &'static str,
    pub voice_available: bool,
    pub voice_notice: &'static str,
    pub hotkeys_usable: bool,
    pub macros_usable: bool,
    pub auto_started_recording: bool,
    pub auto_sent_message: bool,
}

impl VibeLaunchState {
    pub fn new(is_phone: bool, mic_available: bool) -> Self {
        Self {
            entry_id: ENTRY_VIBE_CODING,
            title: VIBE_CODING_TITLE,
            target_work_mode_id: MODE_KEYBOARD_TRACKPAD,
            layout_id: ENTRY_VIBE_CODING,
            is_sixth_work_mode: false,
            orientation_layout: if is_phone {
                "portrait_single_hand"
            } else {
                "landscape_dual_pane"
            },
            voice_available: mic_available,
            voice_notice: if mic_available {
                ""
            } else {
                VIBE_CODING_VOICE_UNAVAILABLE_NOTICE
            },
            hotkeys_usable: true,
            macros_usable: true,
            auto_started_recording: false,
            auto_sent_message: false,
        }
    }
}

#[derive(Debug, Clone)]
pub struct VibeCodingSession {
    ptt_state: VibePttState,
    mic_available: bool,
    active_mic_uplink: bool,
    mic_route_restored: bool,
    pending_send: bool,
}

impl VibeCodingSession {
    pub fn new(mic_available: bool) -> Self {
        Self {
            ptt_state: VibePttState::Idle,
            mic_available,
            active_mic_uplink: false,
            mic_route_restored: true,
            pending_send: false,
        }
    }

    pub fn open_entry(&mut self, is_phone: bool) -> VibeLaunchState {
        self.ptt_state = VibePttState::Idle;
        self.active_mic_uplink = false;
        self.pending_send = false;
        VibeLaunchState::new(is_phone, self.mic_available)
    }

    pub fn set_mic_available(&mut self, available: bool) {
        self.mic_available = available;
        if !available && matches!(self.ptt_state, VibePttState::Holding | VibePttState::Locked) {
            self.ptt_state = VibePttState::Cancelled;
            self.active_mic_uplink = false;
            self.pending_send = false;
            self.mic_route_restored = true;
        }
    }

    pub fn start_hold(&mut self) -> bool {
        if !self.mic_available {
            return false;
        }
        self.ptt_state = VibePttState::Holding;
        self.active_mic_uplink = true;
        self.mic_route_restored = false;
        self.pending_send = false;
        true
    }

    pub fn lock_recording(&mut self) -> bool {
        if self.ptt_state != VibePttState::Holding {
            return false;
        }
        self.ptt_state = VibePttState::Locked;
        self.active_mic_uplink = true;
        self.mic_route_restored = false;
        true
    }

    pub fn cancel_hold(&mut self) {
        self.ptt_state = VibePttState::Cancelled;
        self.active_mic_uplink = false;
        self.pending_send = false;
        self.mic_route_restored = true;
    }

    pub fn complete_recording(&mut self, send_immediately: bool) {
        if !matches!(self.ptt_state, VibePttState::Holding | VibePttState::Locked) {
            return;
        }
        self.ptt_state = VibePttState::Completed;
        self.active_mic_uplink = false;
        self.pending_send = send_immediately;
        self.mic_route_restored = true;
    }

    pub fn on_disconnect(&mut self) {
        self.ptt_state = VibePttState::Idle;
        self.active_mic_uplink = false;
        self.pending_send = false;
        self.mic_route_restored = true;
    }

    pub fn restore_layout_after_restart(&mut self, is_phone: bool) -> VibeLaunchState {
        self.ptt_state = VibePttState::Idle;
        self.active_mic_uplink = false;
        self.pending_send = false;
        self.mic_route_restored = true;
        VibeLaunchState::new(is_phone, self.mic_available)
    }

    #[inline]
    pub fn ptt_state(&self) -> VibePttState {
        self.ptt_state
    }

    #[inline]
    pub fn is_active_mic_uplink(&self) -> bool {
        self.active_mic_uplink
    }

    #[inline]
    pub fn is_mic_route_restored(&self) -> bool {
        self.mic_route_restored
    }

    #[inline]
    pub fn is_pending_send(&self) -> bool {
        self.pending_send
    }
}

// =========================================================================
// T17: Phone vs Tablet Default Order, Custom Reorder, JSON & v1| Migration
// =========================================================================

pub const TABLET_DEFAULT_ORDER: [&str; 5] = [
    MODE_EXTEND_DISPLAY,
    MODE_MIRROR_DISPLAY,
    MODE_INPUT_SHARE,
    MODE_DRAWING_TABLET,
    MODE_KEYBOARD_TRACKPAD,
];

pub const PHONE_DEFAULT_ORDER: [&str; 5] = [
    MODE_KEYBOARD_TRACKPAD,
    ENTRY_VIBE_CODING,
    MODE_MIRROR_DISPLAY,
    MODE_EXTEND_DISPLAY,
    MODE_INPUT_SHARE,
];

pub fn default_mode_order(is_phone: bool) -> &'static [&'static str; 5] {
    if is_phone {
        &PHONE_DEFAULT_ORDER
    } else {
        &TABLET_DEFAULT_ORDER
    }
}

pub fn recommended_first_launch_mode(is_phone: bool) -> &'static str {
    if is_phone {
        ""
    } else {
        MODE_EXTEND_DISPLAY
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ModeOrderEntry {
    pub id: String,
    pub title: &'static str,
    pub available: bool,
    pub quick_entry: bool,
}

#[derive(Debug, Clone)]
pub struct ModeOrderController {
    is_phone: bool,
    user_customized: bool,
    grid_layout: bool,
    order: Vec<String>,
    usage_counts: BTreeMap<String, u32>,
}

impl ModeOrderController {
    pub fn new(is_phone: bool) -> Self {
        let mut ctrl = Self {
            is_phone,
            user_customized: false,
            grid_layout: true,
            order: Vec::new(),
            usage_counts: BTreeMap::new(),
        };
        ctrl.reset_to_default(is_phone);
        ctrl
    }

    pub fn reset_to_default(&mut self, is_phone: bool) {
        self.is_phone = is_phone;
        self.user_customized = false;
        self.order = default_mode_order(is_phone)
            .iter()
            .map(|&s| s.to_owned())
            .collect();
    }

    pub fn reorder(&mut self, from_index: usize, to_index: usize) -> bool {
        if from_index >= self.order.len() || to_index >= self.order.len() || from_index == to_index
        {
            return false;
        }
        let moved = self.order.remove(from_index);
        self.order.insert(to_index, moved);
        self.user_customized = true;
        true
    }

    /// Tracks usage count without ever reordering items (PRD 6.3).
    pub fn record_usage(&mut self, id: &str) {
        if self.order.iter().any(|item| item == id) {
            *self.usage_counts.entry(id.to_owned()).or_insert(0) += 1;
        }
    }

    pub fn usage_count(&self, id: &str) -> u32 {
        self.usage_counts.get(id).copied().unwrap_or(0)
    }

    pub fn set_grid_layout(&mut self, grid_layout: bool) {
        self.grid_layout = grid_layout;
    }

    #[inline]
    pub fn is_grid_layout(&self) -> bool {
        self.grid_layout
    }

    #[inline]
    pub fn is_user_customized(&self) -> bool {
        self.user_customized
    }

    #[inline]
    pub fn is_phone(&self) -> bool {
        self.is_phone
    }

    pub fn ordered_ids(&self) -> &[String] {
        &self.order
    }

    pub fn entries(&self, available_ids: Option<&[&str]>) -> Vec<ModeOrderEntry> {
        self.order
            .iter()
            .map(|id| {
                let quick_entry = id == ENTRY_VIBE_CODING;
                let title = if quick_entry {
                    VIBE_CODING_TITLE
                } else {
                    work_mode_title(id)
                };
                let available = available_ids.is_none_or(|list| list.contains(&id.as_str()));
                ModeOrderEntry {
                    id: id.clone(),
                    title,
                    available,
                    quick_entry,
                }
            })
            .collect()
    }

    /// Serializes to the unified JSON schema.
    pub fn serialize(&self) -> String {
        let mut out = String::with_capacity(160);
        out.push_str("{\"version\":");
        out.push_str(&MODE_ORDER_SCHEMA_VERSION.to_string());
        out.push_str(",\"isPhone\":");
        out.push_str(if self.is_phone { "true" } else { "false" });
        out.push_str(",\"customLocked\":");
        out.push_str(if self.user_customized {
            "true"
        } else {
            "false"
        });
        out.push_str(",\"gridLayout\":");
        out.push_str(if self.grid_layout { "true" } else { "false" });
        out.push_str(",\"order\":[");
        for (i, id) in self.order.iter().enumerate() {
            if i > 0 {
                out.push(',');
            }
            mini_json::push_json_string(&mut out, id);
        }
        out.push_str("]}");
        out
    }

    /// Restores from either unified JSON or legacy Android `v1|custom=...|grid=...|...`.
    pub fn restore(&mut self, serialized: &str, fallback_is_phone: bool) {
        self.is_phone = fallback_is_phone;
        let trimmed = serialized.trim();
        if trimmed.is_empty() {
            self.reset_to_default(fallback_is_phone);
            return;
        }
        if trimmed.starts_with('{') {
            self.restore_json(trimmed, fallback_is_phone);
            return;
        }
        self.restore_legacy(trimmed, fallback_is_phone);
    }

    fn restore_json(&mut self, json: &str, fallback_is_phone: bool) {
        let Ok(value) = mini_json::parse(json) else {
            self.reset_to_default(fallback_is_phone);
            return;
        };
        let Some(root) = value.as_object() else {
            self.reset_to_default(fallback_is_phone);
            return;
        };
        if let Some(is_phone) = root.get("isPhone").and_then(JsonValue::as_bool) {
            if is_phone != fallback_is_phone {
                self.reset_to_default(fallback_is_phone);
                return;
            }
        }
        let custom = mini_json::opt_bool(root, "customLocked", false);
        let grid = mini_json::opt_bool(root, "gridLayout", self.grid_layout);
        let raw_order: Vec<&str> = root
            .get("order")
            .and_then(JsonValue::as_array)
            .map(|arr| arr.iter().filter_map(JsonValue::as_str).collect())
            .unwrap_or_default();
        if raw_order.is_empty() {
            self.reset_to_default(fallback_is_phone);
            return;
        }
        let normalized = normalize_order_list(&raw_order, fallback_is_phone);
        self.order = normalized;
        self.user_customized = custom;
        self.grid_layout = grid;
    }

    fn restore_legacy(&mut self, trimmed: &str, fallback_is_phone: bool) {
        let mut custom = false;
        let mut grid = self.grid_layout;
        let mut csv = "";
        if let Some(body) = trimmed.strip_prefix(LEGACY_ORDER_PREFIX) {
            for part in body.split('|') {
                if let Some(val) = part.strip_prefix("custom=") {
                    custom = val == "1";
                } else if let Some(val) = part.strip_prefix("grid=") {
                    grid = val != "0";
                } else {
                    csv = part;
                }
            }
        } else {
            csv = trimmed;
            custom = true;
        }

        let tokens: Vec<&str> = if csv.is_empty() {
            Vec::new()
        } else {
            csv.split(',').map(str::trim).collect()
        };
        self.order = normalize_order_list(&tokens, fallback_is_phone);
        self.user_customized = custom && !csv.is_empty();
        self.grid_layout = grid;
    }
}

fn normalize_order_list(raw_order: &[&str], is_phone: bool) -> Vec<String> {
    let defaults = default_mode_order(is_phone);
    let allowed: BTreeSet<&str> = defaults.iter().copied().collect();
    let mut seen: BTreeSet<&str> = BTreeSet::new();
    let mut out = Vec::with_capacity(defaults.len());
    for &candidate in raw_order {
        let id = candidate.trim();
        if allowed.contains(id) && seen.insert(id) {
            out.push(id.to_owned());
        }
    }
    for &def_id in defaults {
        if seen.insert(def_id) {
            out.push(def_id.to_owned());
        }
    }
    out
}

#[derive(Debug, Clone, Default)]
pub struct LastSuccessfulModeTracker {
    last_success_by_host_id: BTreeMap<String, String>,
}

impl LastSuccessfulModeTracker {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn record_attempt_result(&mut self, host_id: &str, mode_id: &str, succeeded: bool) {
        if !succeeded {
            return;
        }
        let host = host_id.trim();
        let mode = mode_id.trim();
        if host.is_empty() || mode.is_empty() {
            return;
        }
        self.last_success_by_host_id
            .insert(host.to_owned(), mode.to_owned());
    }

    pub fn get_last_success(&self, host_id: &str) -> &str {
        self.last_success_by_host_id
            .get(host_id.trim())
            .map_or("", String::as_str)
    }
}

// =========================================================================
// T16: Merged Home Computer Card State Machine & Settings Return Tracker
// =========================================================================

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum HomeDisplayState {
    NoHostFound,
    DiscoveredUnpaired,
    SinglePairedHost,
    MultiPairedHosts,
    OfflineHistoryOnly,
    InSettingsFromMode,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct HostRecord {
    pub id: String,
    pub name: String,
    pub os: String,
    pub transport: String,
    pub online: bool,
    pub paired: bool,
    pub active_session: bool,
    pub last_connected_at_ms: i64,
}

impl HostRecord {
    #[allow(clippy::too_many_arguments)]
    pub fn new(
        id: &str,
        name: &str,
        os: &str,
        transport: &str,
        online: bool,
        paired: bool,
        active_session: bool,
        last_connected_at_ms: i64,
    ) -> Self {
        let os_clean = os.trim();
        let transport_clean = transport.trim();
        Self {
            id: id.trim().to_owned(),
            name: name.trim().to_owned(),
            os: if os_clean.is_empty() {
                "desktop".to_owned()
            } else {
                os_clean.to_owned()
            },
            transport: if transport_clean.is_empty() {
                "none".to_owned()
            } else {
                transport_clean.to_owned()
            },
            online,
            paired,
            active_session,
            last_connected_at_ms: last_connected_at_ms.max(0),
        }
    }

    #[inline]
    pub fn is_controllable(&self) -> bool {
        self.online && self.paired
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct HostSwitchPrompt {
    pub allowed: bool,
    pub requires_confirmation: bool,
    pub from_host_id: String,
    pub target_host_id: String,
    pub impact_message: String,
    pub cancel_keeps_current_state: bool,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct HomeSnapshot {
    pub display_state: HomeDisplayState,
    pub pinned_host: Option<HostRecord>,
    pub other_hosts: Vec<HostRecord>,
    pub offline_history: Vec<HostRecord>,
    pub selected_target_id: String,
    pub continue_action_label: String,
    pub show_install_entry: bool,
    pub show_usb_hint: bool,
    pub show_qr_scan: bool,
    pub show_manual_add: bool,
    pub switcher_expanded: bool,
    pub taps_to_enter_mode_when_active: usize,
}

#[derive(Debug, Clone)]
pub struct HomeStateController {
    hosts: Vec<HostRecord>,
    active_host_id: String,
    selected_target_id: String,
    preferred_mode_id: String,
    switcher_expanded: bool,
    in_settings_from_mode: bool,
    pending_switch: Option<HostSwitchPrompt>,
}

impl Default for HomeStateController {
    fn default() -> Self {
        Self::new()
    }
}

impl HomeStateController {
    pub fn new() -> Self {
        Self {
            hosts: Vec::new(),
            active_host_id: String::new(),
            selected_target_id: String::new(),
            preferred_mode_id: MODE_EXTEND_DISPLAY.to_owned(),
            switcher_expanded: false,
            in_settings_from_mode: false,
            pending_switch: None,
        }
    }

    pub fn set_selected_target_id(&mut self, target_id: &str) {
        self.selected_target_id = target_id.trim().to_owned();
    }

    pub fn set_preferred_mode_id(&mut self, mode_id: &str) {
        let trimmed = mode_id.trim();
        if !trimmed.is_empty() {
            self.preferred_mode_id = trimmed.to_owned();
        }
    }

    pub fn set_switcher_expanded(&mut self, expanded: bool) {
        self.switcher_expanded = expanded;
    }

    pub fn set_in_settings_from_mode(&mut self, in_settings: bool) {
        self.in_settings_from_mode = in_settings;
    }

    pub fn update_hosts(&mut self, next_hosts: Vec<HostRecord>, active_host_id: &str) {
        self.hosts = next_hosts
            .into_iter()
            .filter(|h| !h.id.is_empty())
            .collect();
        self.active_host_id = active_host_id.trim().to_owned();
        if self.selected_target_id.is_empty() && !self.active_host_id.is_empty() {
            self.selected_target_id = self.active_host_id.clone();
        }
    }

    pub fn find_host_by_id(&self, host_id: &str) -> Option<&HostRecord> {
        let needle = host_id.trim();
        if needle.is_empty() {
            return None;
        }
        self.hosts.iter().find(|h| h.id == needle)
    }

    /// Resolves by exact name ONLY when unambiguous; never guesses among duplicate names.
    pub fn find_host_by_unique_name(&self, name: &str) -> Option<&HostRecord> {
        let needle = name.trim().to_lowercase();
        if needle.is_empty() {
            return None;
        }
        let mut matched: Option<&HostRecord> = None;
        for host in &self.hosts {
            if host.name.to_lowercase() == needle {
                if matched.is_some() {
                    return None;
                }
                matched = Some(host);
            }
        }
        matched
    }

    pub fn can_control_host(&self, host_id: &str) -> bool {
        self.find_host_by_id(host_id)
            .is_some_and(HostRecord::is_controllable)
    }

    pub fn launch_mode_in_one_tap(&self, host_id: &str, mode_id: &str) -> bool {
        self.can_control_host(host_id) && is_mode_entry_known(mode_id)
    }

    pub fn request_switch_host(&mut self, target_host_id: &str) -> HostSwitchPrompt {
        let Some(target) = self.find_host_by_id(target_host_id).cloned() else {
            self.pending_switch = None;
            return HostSwitchPrompt {
                allowed: false,
                requires_confirmation: false,
                from_host_id: self.active_host_id.clone(),
                target_host_id: String::new(),
                impact_message: "目标电脑当前不可控，无法切换".to_owned(),
                cancel_keeps_current_state: true,
            };
        };
        if !target.is_controllable() {
            self.pending_switch = None;
            return HostSwitchPrompt {
                allowed: false,
                requires_confirmation: false,
                from_host_id: self.active_host_id.clone(),
                target_host_id: String::new(),
                impact_message: format!("「{}」当前不可控，无法切换", target.name),
                cancel_keeps_current_state: true,
            };
        }
        let current = self.find_host_by_id(&self.active_host_id).cloned();
        if let Some(ref cur) = current {
            if cur.active_session && cur.id != target.id {
                let prompt = HostSwitchPrompt {
                    allowed: true,
                    requires_confirmation: true,
                    from_host_id: cur.id.clone(),
                    target_host_id: target.id.clone(),
                    impact_message: format!(
                        "切换至「{}」将结束当前与「{}」的会话",
                        target.name, cur.name
                    ),
                    cancel_keeps_current_state: true,
                };
                self.pending_switch = Some(prompt.clone());
                return prompt;
            }
        }
        self.active_host_id = target.id.clone();
        self.selected_target_id = target.id.clone();
        self.pending_switch = None;
        HostSwitchPrompt {
            allowed: true,
            requires_confirmation: false,
            from_host_id: current.map_or_else(String::new, |c| c.id),
            target_host_id: target.id,
            impact_message: String::new(),
            cancel_keeps_current_state: true,
        }
    }

    pub fn confirm_pending_switch(&mut self) -> bool {
        let Some(pending) = self.pending_switch.take() else {
            return false;
        };
        if pending.target_host_id.is_empty() {
            return false;
        }
        if !self.can_control_host(&pending.target_host_id) {
            return false;
        }
        self.active_host_id = pending.target_host_id.clone();
        self.selected_target_id = pending.target_host_id;
        true
    }

    pub fn cancel_pending_switch(&mut self) {
        self.pending_switch = None;
    }

    #[inline]
    pub fn active_host_id(&self) -> &str {
        &self.active_host_id
    }

    #[inline]
    pub fn selected_target_id(&self) -> &str {
        &self.selected_target_id
    }

    pub fn snapshot(&self) -> HomeSnapshot {
        let offline_history: Vec<HostRecord> =
            self.hosts.iter().filter(|h| !h.online).cloned().collect();

        if self.in_settings_from_mode {
            let pinned = self.find_host_by_id(&self.active_host_id).cloned();
            let taps = usize::from(pinned.as_ref().is_some_and(HostRecord::is_controllable));
            return HomeSnapshot {
                display_state: HomeDisplayState::InSettingsFromMode,
                pinned_host: pinned,
                other_hosts: Vec::new(),
                offline_history,
                selected_target_id: self.selected_target_id.clone(),
                continue_action_label: self.continue_label(),
                show_install_entry: false,
                show_usb_hint: false,
                show_qr_scan: false,
                show_manual_add: false,
                switcher_expanded: self.switcher_expanded,
                taps_to_enter_mode_when_active: taps,
            };
        }

        let online_paired: Vec<HostRecord> = self
            .hosts
            .iter()
            .filter(|h| h.online && h.paired)
            .cloned()
            .collect();
        let online_unpaired: Vec<HostRecord> = self
            .hosts
            .iter()
            .filter(|h| h.online && !h.paired)
            .cloned()
            .collect();

        if online_paired.len() >= 2 {
            let pinned = online_paired
                .iter()
                .find(|h| h.id == self.active_host_id && h.is_controllable())
                .cloned()
                .unwrap_or_else(|| online_paired[0].clone());
            let other_hosts = online_paired
                .into_iter()
                .filter(|h| h.id != pinned.id)
                .collect();
            return HomeSnapshot {
                display_state: HomeDisplayState::MultiPairedHosts,
                pinned_host: Some(pinned),
                other_hosts,
                offline_history,
                selected_target_id: self.selected_target_id.clone(),
                continue_action_label: self.continue_label(),
                show_install_entry: false,
                show_usb_hint: false,
                show_qr_scan: true,
                show_manual_add: true,
                switcher_expanded: self.switcher_expanded,
                taps_to_enter_mode_when_active: 1,
            };
        }

        if online_paired.len() == 1 {
            return HomeSnapshot {
                display_state: HomeDisplayState::SinglePairedHost,
                pinned_host: Some(online_paired[0].clone()),
                other_hosts: Vec::new(),
                offline_history,
                selected_target_id: self.selected_target_id.clone(),
                continue_action_label: self.continue_label(),
                show_install_entry: false,
                show_usb_hint: false,
                show_qr_scan: true,
                show_manual_add: true,
                switcher_expanded: false,
                taps_to_enter_mode_when_active: 1,
            };
        }

        if !online_unpaired.is_empty() {
            let target = if !self.selected_target_id.is_empty() {
                online_unpaired
                    .iter()
                    .find(|h| h.id == self.selected_target_id)
                    .cloned()
                    .unwrap_or_else(|| online_unpaired[0].clone())
            } else {
                online_unpaired[0].clone()
            };
            let others = online_unpaired
                .into_iter()
                .filter(|h| h.id != target.id)
                .collect();
            return HomeSnapshot {
                display_state: HomeDisplayState::DiscoveredUnpaired,
                pinned_host: Some(target),
                other_hosts: others,
                offline_history,
                selected_target_id: self.selected_target_id.clone(),
                continue_action_label: "配对连接".to_owned(),
                show_install_entry: false,
                show_usb_hint: false,
                show_qr_scan: true,
                show_manual_add: true,
                switcher_expanded: false,
                taps_to_enter_mode_when_active: 0,
            };
        }

        if !offline_history.is_empty() {
            return HomeSnapshot {
                display_state: HomeDisplayState::OfflineHistoryOnly,
                pinned_host: None,
                other_hosts: Vec::new(),
                offline_history,
                selected_target_id: self.selected_target_id.clone(),
                continue_action_label: "重新连接或添加".to_owned(),
                show_install_entry: false,
                show_usb_hint: true,
                show_qr_scan: true,
                show_manual_add: true,
                switcher_expanded: false,
                taps_to_enter_mode_when_active: 0,
            };
        }

        HomeSnapshot {
            display_state: HomeDisplayState::NoHostFound,
            pinned_host: None,
            other_hosts: Vec::new(),
            offline_history: Vec::new(),
            selected_target_id: self.selected_target_id.clone(),
            continue_action_label: String::new(),
            show_install_entry: true,
            show_usb_hint: true,
            show_qr_scan: true,
            show_manual_add: true,
            switcher_expanded: false,
            taps_to_enter_mode_when_active: 0,
        }
    }

    fn continue_label(&self) -> String {
        let title = work_mode_title(&self.preferred_mode_id);
        if !title.is_empty() {
            if self.preferred_mode_id == ENTRY_VIBE_CODING {
                return format!("继续 {title}");
            }
            return format!("继续{title}");
        }
        "选择工作模式".to_owned()
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SettingsOrigin {
    pub origin_page: String,
    pub host_id: String,
    pub anchor_id: String,
    pub mode_id: String,
    pub entered_from_mode: bool,
    pub session_generation: u64,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SettingsReturnDecision {
    pub target_page: String,
    pub target_host_id: String,
    pub target_anchor_id: String,
    pub target_mode_id: String,
    pub returned_to_origin: bool,
    pub fell_back_to_home_card: bool,
    pub explanation: String,
}

#[derive(Debug, Clone, Default)]
pub struct SettingsReturnTracker {
    origin: Option<SettingsOrigin>,
}

impl SettingsReturnTracker {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn record_entry(&mut self, origin: SettingsOrigin) {
        let page = origin.origin_page.trim();
        self.origin = Some(SettingsOrigin {
            origin_page: if page.is_empty() {
                "HOME".to_owned()
            } else {
                page.to_owned()
            },
            host_id: origin.host_id.trim().to_owned(),
            anchor_id: origin.anchor_id.trim().to_owned(),
            mode_id: origin.mode_id.trim().to_owned(),
            entered_from_mode: origin.entered_from_mode,
            session_generation: origin.session_generation,
        });
    }

    #[inline]
    pub fn is_active(&self) -> bool {
        self.origin.is_some()
    }

    pub fn peek(&self) -> Option<&SettingsOrigin> {
        self.origin.as_ref()
    }

    pub fn clear(&mut self) {
        self.origin = None;
    }

    pub fn resolve_return(
        &mut self,
        active_host_id: &str,
        host_still_present: bool,
        session_alive: bool,
        current_generation: u64,
        ended_reason: &str,
    ) -> SettingsReturnDecision {
        let Some(saved) = self.origin.take() else {
            return SettingsReturnDecision {
                target_page: "HOME".to_owned(),
                target_host_id: String::new(),
                target_anchor_id: String::new(),
                target_mode_id: String::new(),
                returned_to_origin: false,
                fell_back_to_home_card: false,
                explanation: String::new(),
            };
        };

        if saved.entered_from_mode {
            let same_host = saved.host_id.is_empty()
                || active_host_id.is_empty()
                || saved.host_id == active_host_id.trim();
            let same_gen =
                saved.session_generation == 0 || saved.session_generation == current_generation;
            if !session_alive || !same_host || !same_gen {
                let reason = if !ended_reason.trim().is_empty() {
                    ended_reason.trim().to_owned()
                } else {
                    "原会话已结束或已切换，已返回对应电脑卡片".to_owned()
                };
                return SettingsReturnDecision {
                    target_page: "HOME".to_owned(),
                    target_host_id: if host_still_present {
                        saved.host_id
                    } else {
                        String::new()
                    },
                    target_anchor_id: saved.anchor_id,
                    target_mode_id: String::new(),
                    returned_to_origin: false,
                    fell_back_to_home_card: true,
                    explanation: reason,
                };
            }
        }

        SettingsReturnDecision {
            target_page: saved.origin_page,
            target_host_id: saved.host_id,
            target_anchor_id: saved.anchor_id,
            target_mode_id: saved.mode_id,
            returned_to_origin: true,
            fell_back_to_home_card: false,
            explanation: String::new(),
        }
    }
}

// =========================================================================
// T22: 6 Canonical Settings Groups & Weighted Item-Level Search
// =========================================================================

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum SettingsGroup {
    General,
    Connection,
    Display,
    Input,
    AudioCollab,
    SystemDiagnostics,
}

impl SettingsGroup {
    pub const ALL: [Self; 6] = [
        Self::General,
        Self::Connection,
        Self::Display,
        Self::Input,
        Self::AudioCollab,
        Self::SystemDiagnostics,
    ];

    pub const fn id(self) -> &'static str {
        match self {
            Self::General => "general",
            Self::Connection => "connection",
            Self::Display => "display",
            Self::Input => "input",
            Self::AudioCollab => "audio_collab",
            Self::SystemDiagnostics => "system_diagnostics",
        }
    }

    pub const fn title(self) -> &'static str {
        match self {
            Self::General => "通用",
            Self::Connection => "连接",
            Self::Display => "显示",
            Self::Input => "输入",
            Self::AudioCollab => "音频与协同",
            Self::SystemDiagnostics => "系统与诊断",
        }
    }

    /// Parses canonical or legacy group ID (e.g. HarmonyOS `"system_diag"`).
    pub fn from_id(raw: &str) -> Option<Self> {
        match raw.trim().to_lowercase().as_str() {
            "general" => Some(Self::General),
            "connection" => Some(Self::Connection),
            "display" => Some(Self::Display),
            "input" => Some(Self::Input),
            "audio_collab" => Some(Self::AudioCollab),
            "system_diagnostics" | "system_diag" => Some(Self::SystemDiagnostics),
            _ => None,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SettingsSearchItem {
    pub item_id: &'static str,
    pub group: SettingsGroup,
    pub title: &'static str,
    pub path_label: &'static str,
    pub scope_label: &'static str,
    pub apply_timing: &'static str,
    pub permission_note: &'static str,
    pub advanced: bool,
    pub legacy_entry_id: &'static str,
    pub keywords: &'static [&'static str],
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SettingsSearchHit {
    pub item: &'static SettingsSearchItem,
    pub score: i32,
    pub expand_advanced: bool,
    pub focus_target_id: &'static str,
}

pub const SETTINGS_CATALOG: [SettingsSearchItem; 23] = [
    // 1. 通用
    SettingsSearchItem {
        item_id: "appearance_mode",
        group: SettingsGroup::General,
        title: "外观风格",
        path_label: "通用 → 外观风格",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_note: "",
        advanced: false,
        legacy_entry_id: "appearance",
        keywords: &[
            "深色",
            "浅色",
            "暖灰深色",
            "跟随系统",
            "主题",
            "外观",
            "界面",
        ],
    },
    SettingsSearchItem {
        item_id: "accent_color",
        group: SettingsGroup::General,
        title: "全局主题色",
        path_label: "通用 → 主题色",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_note: "",
        advanced: false,
        legacy_entry_id: "ui",
        keywords: &["颜色", "主题色", "强调色"],
    },
    SettingsSearchItem {
        item_id: "default_work_mode",
        group: SettingsGroup::General,
        title: "默认工作模式",
        path_label: "通用 → 默认工作模式",
        scope_label: "每台电脑",
        apply_timing: "下次连接生效",
        permission_note: "",
        advanced: false,
        legacy_entry_id: "default_connect_mode",
        keywords: &["恢复上次", "自动连接", "默认进入", "开机", "启动"],
    },
    SettingsSearchItem {
        item_id: "reduce_motion",
        group: SettingsGroup::General,
        title: "减弱界面动效",
        path_label: "通用 → 减弱界面动效",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_note: "",
        advanced: false,
        legacy_entry_id: "",
        keywords: &["动效", "动画", "减弱动态", "减少动态"],
    },
    SettingsSearchItem {
        item_id: "update",
        group: SettingsGroup::General,
        title: "检查更新",
        path_label: "通用 → 更新",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_note: "需安装未知应用权限（仅更新时申请）",
        advanced: false,
        legacy_entry_id: "about_update",
        keywords: &["版本", "升级", "更新", "关于", "开机", "下载指引", "update"],
    },
    // 2. 连接
    SettingsSearchItem {
        item_id: "usb_direct",
        group: SettingsGroup::Connection,
        title: "USB 有线直连",
        path_label: "连接 → USB 直连",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_note: "需 USB 配件确认弹窗",
        advanced: false,
        legacy_entry_id: "link",
        keywords: &["USB", "有线", "AOA", "插线自动唤起", "数据线", "链路偏好"],
    },
    SettingsSearchItem {
        item_id: "usb_rndis",
        group: SettingsGroup::Connection,
        title: "高速有线（RNDIS）",
        path_label: "连接 → 高速有线",
        scope_label: "全局默认",
        apply_timing: "下次连接生效",
        permission_note: "需在系统设置开启 USB 网络共享",
        advanced: true,
        legacy_entry_id: "link_rndis",
        keywords: &["RNDIS", "IP-over-USB", "高速有线", "USB网络共享", "有线"],
    },
    SettingsSearchItem {
        item_id: "lan_direct",
        group: SettingsGroup::Connection,
        title: "局域网直连与扫码",
        path_label: "连接 → 局域网与扫码",
        scope_label: "每台电脑",
        apply_timing: "立即生效",
        permission_note: "扫码时按需申请摄像头权限",
        advanced: false,
        legacy_entry_id: "link_lan",
        keywords: &[
            "无线",
            "Wi-Fi",
            "局域网",
            "LAN",
            "扫码",
            "配对电脑",
            "配对码",
            "FEC",
        ],
    },
    SettingsSearchItem {
        item_id: "auto_reconnect",
        group: SettingsGroup::Connection,
        title: "断线自动重连",
        path_label: "连接 → 自动重连",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_note: "",
        advanced: false,
        legacy_entry_id: "link_reconnect",
        keywords: &["重连", "链路偏好", "仅手动连接", "有线优先", "自动重连"],
    },
    // 3. 显示
    SettingsSearchItem {
        item_id: "resolution",
        group: SettingsGroup::Display,
        title: "输出分辨率与缩放",
        path_label: "显示 → 分辨率",
        scope_label: "每台电脑",
        apply_timing: "下次连接生效",
        permission_note: "",
        advanced: false,
        legacy_entry_id: "video",
        keywords: &[
            "分辨率",
            "缩放",
            "字太小",
            "太小",
            "看不清",
            "模糊",
            "布局",
            "视频",
        ],
    },
    SettingsSearchItem {
        item_id: "refresh_rate",
        group: SettingsGroup::Display,
        title: "目标刷新率",
        path_label: "显示 → 刷新率",
        scope_label: "每台电脑",
        apply_timing: "下次连接生效",
        permission_note: "",
        advanced: false,
        legacy_entry_id: "video_refresh",
        keywords: &["刷新率", "Hz", "帧率", "补帧", "60", "90", "120", "144"],
    },
    SettingsSearchItem {
        item_id: "stream_quality",
        group: SettingsGroup::Display,
        title: "画质与性能偏好",
        path_label: "显示 → 画质偏好",
        scope_label: "每台电脑",
        apply_timing: "立即生效",
        permission_note: "",
        advanced: false,
        legacy_entry_id: "video_quality",
        keywords: &[
            "清晰",
            "文字清晰",
            "码率",
            "画质",
            "性能偏好",
            "卡顿",
            "HEVC",
            "H264",
        ],
    },
    SettingsSearchItem {
        item_id: "hdr_color",
        group: SettingsGroup::Display,
        title: "色彩空间与 HDR",
        path_label: "显示 → 色彩与 HDR",
        scope_label: "每台电脑",
        apply_timing: "下次连接生效",
        permission_note: "需电脑端与本机屏幕同时支持",
        advanced: true,
        legacy_entry_id: "video_hdr",
        keywords: &["HDR", "10-bit", "色彩", "sRGB", "P3", "HEVC", "HDR10"],
    },
    SettingsSearchItem {
        item_id: "orientation_safe_area",
        group: SettingsGroup::Display,
        title: "副屏方向与安全区",
        path_label: "显示 → 画面方向",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_note: "",
        advanced: false,
        legacy_entry_id: "",
        keywords: &["横屏", "竖屏", "安全区", "画面", "黑边"],
    },
    // 4. 输入
    SettingsSearchItem {
        item_id: "trackpad_speed",
        group: SettingsGroup::Input,
        title: "触控板指针与滚轮速度",
        path_label: "输入 → 键盘与触控板",
        scope_label: "每台电脑",
        apply_timing: "立即生效",
        permission_note: "",
        advanced: false,
        legacy_entry_id: "touch",
        keywords: &["鼠标", "触控", "无线触控板", "键盘与触控板", "指针", "滚轮"],
    },
    SettingsSearchItem {
        item_id: "gestures",
        group: SettingsGroup::Input,
        title: "多指手势",
        path_label: "输入 → 手势",
        scope_label: "每台电脑",
        apply_timing: "立即生效",
        permission_note: "",
        advanced: false,
        legacy_entry_id: "",
        keywords: &["手势", "三指", "四指", "触控"],
    },
    SettingsSearchItem {
        item_id: "stylus_pressure",
        group: SettingsGroup::Input,
        title: "数位板压感与防误触",
        path_label: "输入 → 数位板",
        scope_label: "每台电脑",
        apply_timing: "立即生效",
        permission_note: "",
        advanced: false,
        legacy_entry_id: "stylus",
        keywords: &["压感", "手写笔", "数位屏画板", "数位板", "防误触", "仅笔"],
    },
    SettingsSearchItem {
        item_id: "input_share_consent",
        group: SettingsGroup::Input,
        title: "键鼠共享与授权",
        path_label: "输入 → 键鼠共享",
        scope_label: "独立授权",
        apply_timing: "立即生效",
        permission_note: "需独立授权键鼠共享",
        advanced: true,
        legacy_entry_id: "input_share",
        keywords: &["键鼠共享", "授权", "撤销", "电脑控平板", "AOA HID"],
    },
    // 5. 音频与协同
    SettingsSearchItem {
        item_id: "audio_output",
        group: SettingsGroup::AudioCollab,
        title: "电脑音频输出",
        path_label: "音频与协同 → 音频输出",
        scope_label: "每台电脑",
        apply_timing: "立即生效",
        permission_note: "",
        advanced: false,
        legacy_entry_id: "audio",
        keywords: &["没声音", "声音", "音频", "无声", "默认输入", "扬声器"],
    },
    SettingsSearchItem {
        item_id: "mic_uplink",
        group: SettingsGroup::AudioCollab,
        title: "前台麦克风与降噪",
        path_label: "音频与协同 → 虚拟麦克风",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_note: "需前台麦克风权限（零后台录音）",
        advanced: false,
        legacy_entry_id: "audio_mic",
        keywords: &[
            "收音",
            "麦克风",
            "虚拟麦克风",
            "降噪",
            "没声音",
            "PTT",
            "Vibe",
        ],
    },
    SettingsSearchItem {
        item_id: "clipboard_sync",
        group: SettingsGroup::AudioCollab,
        title: "跨端剪贴板同步",
        path_label: "音频与协同 → 剪贴板",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_note: "",
        advanced: false,
        legacy_entry_id: "clipboard",
        keywords: &["复制", "粘贴", "剪贴板", "同步"],
    },
    // 6. 系统与诊断
    SettingsSearchItem {
        item_id: "connection_health",
        group: SettingsGroup::SystemDiagnostics,
        title: "连接健康与黑屏排查",
        path_label: "系统与诊断 → 连接健康",
        scope_label: "本次运行",
        apply_timing: "立即生效",
        permission_note: "",
        advanced: false,
        legacy_entry_id: "diagnostics",
        keywords: &[
            "黑屏",
            "断连",
            "连接健康",
            "排查",
            "防火墙",
            "卡顿",
            "延迟",
            "掉帧",
            "丢包",
            "性能监测",
        ],
    },
    SettingsSearchItem {
        item_id: "drivers_logs",
        group: SettingsGroup::SystemDiagnostics,
        title: "驱动权限与问题报告",
        path_label: "系统与诊断 → 诊断报告",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_note: "按需读取本机真实权限状态",
        advanced: true,
        legacy_entry_id: "diag_report",
        keywords: &["驱动", "日志", "报告", "权限", "本机权限", "脱敏", "WinUSB"],
    },
];

pub fn settings_catalog() -> &'static [SettingsSearchItem] {
    &SETTINGS_CATALOG
}

pub fn search_settings(query: &str) -> Vec<SettingsSearchHit> {
    let needle = query.trim().to_lowercase();
    if needle.is_empty() {
        return Vec::new();
    }
    let mut scored: Vec<(i32, usize, &'static SettingsSearchItem)> = Vec::new();
    for (idx, item) in SETTINGS_CATALOG.iter().enumerate() {
        let score = score_settings_hit(item, &needle);
        if score > 0 {
            scored.push((score, idx, item));
        }
    }
    scored.sort_by(|a, b| b.0.cmp(&a.0).then_with(|| a.1.cmp(&b.1)));
    scored
        .into_iter()
        .map(|(score, _, item)| SettingsSearchHit {
            item,
            score,
            expand_advanced: item.advanced,
            focus_target_id: item.item_id,
        })
        .collect()
}

fn score_settings_hit(item: &SettingsSearchItem, needle: &str) -> i32 {
    let title_lower = item.title.to_lowercase();
    let path_lower = item.path_label.to_lowercase();
    let id_lower = item.item_id.to_lowercase();
    let mut best = 0;
    if title_lower == needle || id_lower == needle {
        best = 100;
    } else if title_lower.contains(needle) {
        best = best.max(70);
    } else if path_lower.contains(needle) || id_lower.contains(needle) {
        best = best.max(60);
    }
    for kw in item.keywords {
        let kw_lower = kw.to_lowercase();
        if kw_lower == needle {
            best = best.max(90);
        } else if kw_lower.contains(needle) {
            best = best.max(50);
        } else if kw_lower.chars().count() >= 2 && needle.contains(&kw_lower) {
            best = best.max(20);
        }
    }
    best
}

pub fn resolve_legacy_settings_redirect(legacy_entry_key: &str) -> Option<SettingsSearchHit> {
    let key = legacy_entry_key.trim().to_lowercase();
    let target_id = match key.as_str() {
        "update_notice" | "about" | "about_update" | "download_guide" => "update",
        "appearance" | "ui" => "appearance_mode",
        "default_connect_mode" => "default_work_mode",
        "link" => "usb_direct",
        "link_rndis" => "usb_rndis",
        "link_lan" => "lan_direct",
        "link_reconnect" => "auto_reconnect",
        "video" | "screen_resolution" => "resolution",
        "video_refresh" => "refresh_rate",
        "video_quality" => "stream_quality",
        "video_hdr" => "hdr_color",
        "touch" => "trackpad_speed",
        "stylus" => "stylus_pressure",
        "input_share" => "input_share_consent",
        "audio" => "audio_output",
        "audio_mic" => "mic_uplink",
        "clipboard" => "clipboard_sync",
        "diagnostics" | "diag" | "system_diag" => "connection_health",
        "diag_report" | "permissions" => "drivers_logs",
        _ => return None,
    };
    SETTINGS_CATALOG
        .iter()
        .find(|item| item.item_id == target_id)
        .map(|item| SettingsSearchHit {
            item,
            score: 100,
            expand_advanced: item.advanced,
            focus_target_id: item.item_id,
        })
}

// =========================================================================
// T30: Streamlined Full-Screen HUD Action Model
// =========================================================================

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum HudActionId {
    ReturnHome,
    WorkMode,
    Rotate,
    FloatingKeyboard,
    More,
    Disconnect,
}

impl HudActionId {
    pub const fn id(self) -> &'static str {
        match self {
            Self::ReturnHome => "return_home",
            Self::WorkMode => "work_mode",
            Self::Rotate => "rotate",
            Self::FloatingKeyboard => "floating_keyboard",
            Self::More => "more",
            Self::Disconnect => "disconnect",
        }
    }

    pub const fn title(self) -> &'static str {
        match self {
            Self::ReturnHome => "返回",
            Self::WorkMode => "工作模式",
            Self::Rotate => "旋转",
            Self::FloatingKeyboard => "悬浮键盘",
            Self::More => "更多",
            Self::Disconnect => "断开连接",
        }
    }

    pub const fn preserves_video(self) -> bool {
        !matches!(self, Self::WorkMode | Self::Disconnect)
    }

    pub const fn switches_work_mode(self) -> bool {
        matches!(self, Self::WorkMode)
    }

    pub const fn disconnects_session(self) -> bool {
        matches!(self, Self::Disconnect)
    }
}

pub const DEFAULT_HUD_PRIMARY: [HudActionId; 5] = [
    HudActionId::ReturnHome,
    HudActionId::WorkMode,
    HudActionId::Rotate,
    HudActionId::FloatingKeyboard,
    HudActionId::More,
];

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum HudSafetyBadge {
    StopControl,
    MicStatusAndMute,
    PenPalmRejection,
    DirectRetry,
}

impl HudSafetyBadge {
    pub const fn label(self) -> &'static str {
        match self {
            Self::StopControl => "停止控制",
            Self::MicStatusAndMute => "麦克风状态与静音",
            Self::PenPalmRejection => "仅笔防误触",
            Self::DirectRetry => "立即重试",
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct HudSafetyState {
    pub mic_active: bool,
    pub mic_muted: bool,
    pub input_share_active: bool,
    pub pen_active: bool,
    pub fault_present: bool,
    pub fault_message: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct HudMoreItem {
    pub id: &'static str,
    pub title: &'static str,
    pub executable: bool,
    pub unlock_hint: String,
}

impl HudMoreItem {
    pub fn should_display(&self) -> bool {
        self.executable || !self.unlock_hint.is_empty()
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct HudCapabilities {
    pub can_change_resolution: bool,
    pub can_change_refresh_rate: bool,
    pub can_change_quality: bool,
    pub can_change_touch_mode: bool,
    pub can_toggle_pen_only: bool,
    pub can_toggle_audio: bool,
    pub can_toggle_mic: bool,
    pub mic_unlock_hint: String,
    pub can_sync_clipboard: bool,
    pub clipboard_unlock_hint: String,
    pub can_toggle_perf_overlay: bool,
    pub can_open_diagnostics: bool,
    pub can_reconnect: bool,
    pub can_disconnect: bool,
}

#[derive(Debug, Clone)]
pub struct HudBarModel {
    primary_actions: Vec<HudActionId>,
}

impl Default for HudBarModel {
    fn default() -> Self {
        Self::new()
    }
}

impl HudBarModel {
    pub fn new() -> Self {
        Self {
            primary_actions: DEFAULT_HUD_PRIMARY.to_vec(),
        }
    }

    pub fn reset_defaults(&mut self) {
        self.primary_actions = DEFAULT_HUD_PRIMARY.to_vec();
    }

    pub fn primary_actions(&self) -> &[HudActionId] {
        &self.primary_actions
    }

    /// Customizes the primary HUD bar:
    /// - Rejects `Disconnect` from entering the primary bar
    /// - Deduplicates and caps at [`MAX_HUD_PRIMARY_ACTIONS`] (5)
    /// - Always preserves `More` so capabilities and reset remain reachable
    pub fn customize_primary_bar(&mut self, desired: &[HudActionId]) {
        let mut next: Vec<HudActionId> = Vec::with_capacity(MAX_HUD_PRIMARY_ACTIONS);
        for &action in desired {
            if action == HudActionId::Disconnect || next.contains(&action) {
                continue;
            }
            if next.len() >= MAX_HUD_PRIMARY_ACTIONS {
                break;
            }
            next.push(action);
        }
        if next.is_empty() {
            self.reset_defaults();
            return;
        }
        if !next.contains(&HudActionId::More) {
            if next.len() >= MAX_HUD_PRIMARY_ACTIONS {
                next[MAX_HUD_PRIMARY_ACTIONS - 1] = HudActionId::More;
            } else {
                next.push(HudActionId::More);
            }
        }
        self.primary_actions = next;
    }

    pub fn is_safety_badge_hideable(&self, _badge: HudSafetyBadge) -> bool {
        false
    }

    /// Returns mandatory visible safety badges with `StopControl` pinned FIRST.
    pub fn visible_safety_badges(&self, state: &HudSafetyState) -> Vec<HudSafetyBadge> {
        let mut badges = Vec::new();
        if state.input_share_active {
            badges.push(HudSafetyBadge::StopControl);
        }
        if state.mic_active {
            badges.push(HudSafetyBadge::MicStatusAndMute);
        }
        if state.pen_active {
            badges.push(HudSafetyBadge::PenPalmRejection);
        }
        if state.fault_present {
            badges.push(HudSafetyBadge::DirectRetry);
        }
        badges
    }

    pub fn build_more_drawer(&self, caps: &HudCapabilities) -> Vec<HudMoreItem> {
        let candidates = [
            HudMoreItem {
                id: "resolution",
                title: "分辨率",
                executable: caps.can_change_resolution,
                unlock_hint: String::new(),
            },
            HudMoreItem {
                id: "refresh_rate",
                title: "刷新率",
                executable: caps.can_change_refresh_rate,
                unlock_hint: String::new(),
            },
            HudMoreItem {
                id: "quality",
                title: "画质",
                executable: caps.can_change_quality,
                unlock_hint: String::new(),
            },
            HudMoreItem {
                id: "touch_mode",
                title: "触控方式",
                executable: caps.can_change_touch_mode,
                unlock_hint: String::new(),
            },
            HudMoreItem {
                id: "pen_only_palm_rejection",
                title: "仅笔防误触",
                executable: caps.can_toggle_pen_only,
                unlock_hint: String::new(),
            },
            HudMoreItem {
                id: "audio",
                title: "音频",
                executable: caps.can_toggle_audio,
                unlock_hint: String::new(),
            },
            HudMoreItem {
                id: "mic",
                title: "麦克风",
                executable: caps.can_toggle_mic,
                unlock_hint: caps.mic_unlock_hint.clone(),
            },
            HudMoreItem {
                id: "clipboard",
                title: "剪贴板",
                executable: caps.can_sync_clipboard,
                unlock_hint: caps.clipboard_unlock_hint.clone(),
            },
            HudMoreItem {
                id: "perf_overlay",
                title: "性能显示",
                executable: caps.can_toggle_perf_overlay,
                unlock_hint: String::new(),
            },
            HudMoreItem {
                id: "connection_diagnostics",
                title: "连接诊断",
                executable: caps.can_open_diagnostics,
                unlock_hint: String::new(),
            },
            HudMoreItem {
                id: "reconnect",
                title: "重连",
                executable: caps.can_reconnect,
                unlock_hint: String::new(),
            },
            HudMoreItem {
                id: "disconnect",
                title: "断开连接",
                executable: caps.can_disconnect,
                unlock_hint: String::new(),
            },
        ];
        candidates
            .into_iter()
            .filter(HudMoreItem::should_display)
            .collect()
    }

    pub fn is_floating_keyboard_distinct_from_keyboard_trackpad() -> bool {
        find_work_mode(MODE_KEYBOARD_TRACKPAD).is_some_and(|kb_mode| {
            HudActionId::FloatingKeyboard.preserves_video()
                && !HudActionId::FloatingKeyboard.switches_work_mode()
                && !kb_mode.carries_video
        })
    }

    pub fn is_return_home_distinct_from_disconnect() -> bool {
        HudActionId::ReturnHome != HudActionId::Disconnect
            && !HudActionId::ReturnHome.disconnects_session()
            && HudActionId::Disconnect.disconnects_session()
    }
}

// =========================================================================
// T33 / T34: Reduced Motion & Unicode-Safe Display Title Clamping
// =========================================================================

/// Clamps a display title to at most `max_chars` Unicode scalar values without
/// ever splitting multi-byte UTF-8 characters. Returns `""` for empty/blank
/// input or `max_chars == 0`.
pub fn clamp_display_title(raw: &str, max_chars: usize) -> String {
    if max_chars == 0 {
        return String::new();
    }
    let trimmed = raw.trim();
    if trimmed.is_empty() {
        return String::new();
    }
    let count = trimmed.chars().count();
    if count <= max_chars {
        return trimmed.to_owned();
    }
    if max_chars == 1 {
        return "…".to_owned();
    }
    let mut out: String = trimmed.chars().take(max_chars - 1).collect();
    out.push('…');
    out
}

/// Variant of [`clamp_display_title`] returning `fallback` when trimmed input is empty.
pub fn clamp_display_title_or_fallback(raw: &str, max_chars: usize, fallback: &str) -> String {
    if max_chars == 0 {
        return String::new();
    }
    let clamped = clamp_display_title(raw, max_chars);
    if clamped.is_empty() {
        fallback.to_owned()
    } else {
        clamped
    }
}

#[inline]
pub fn should_animate(reduced_motion: bool, is_high_frequency_or_emergency: bool) -> bool {
    !reduced_motion && !is_high_frequency_or_emergency
}

pub fn resolve_animation_duration_ms(
    reduced_motion: bool,
    is_high_frequency_or_emergency: bool,
    normal_duration_ms: f64,
) -> i64 {
    if !should_animate(reduced_motion, is_high_frequency_or_emergency)
        || !normal_duration_ms.is_finite()
        || normal_duration_ms <= 0.0
    {
        return 0;
    }
    normal_duration_ms.round() as i64
}

#[inline]
pub fn has_readable_icon_label(label: &str) -> bool {
    !label.trim().is_empty()
}
