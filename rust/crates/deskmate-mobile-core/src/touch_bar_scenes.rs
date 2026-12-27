//! Touch Bar custom scenes model, 4 built-in presets, UTF-8 byte-safe truncation,
//! recent-apps LRU cache, strict fault-tolerant JSON serialization/parsing, and
//! 350 ms debounced scene matcher with clock-rollback protection.
//!
//! Aligned with Android `TouchBarCustomScenes.java` and HarmonyOS
//! `TouchBarCustomScenes.ets`.

use std::collections::BTreeSet;
use std::sync::atomic::{AtomicU64, Ordering};

use crate::mini_json::{self, JsonValue};
use crate::tablet_express_keys::{
    self, HID_KEY_LALT, HID_KEY_LCTRL, HID_KEY_LMETA, HID_KEY_LSHIFT, HID_MOD_ALT, HID_MOD_CTRL,
    HID_MOD_META, HID_MOD_SHIFT,
};

pub const STORAGE_KEY_CONFIG: &str = "deskMateTouchBarCustomConfig";
pub const STORAGE_KEY_RECENT_APPS: &str = "deskMateTouchBarRecentApps";

pub const SCHEMA_VERSION: i32 = 1;
pub const MIN_SLOTS: usize = 4;
pub const MAX_SLOTS: usize = 8;
pub const MAX_SCENES: usize = 12;
pub const MAX_RECENT_APPS: usize = 24;
pub const MAX_LABEL_LEN: usize = 8;
pub const MAX_SCENE_NAME_LEN: usize = 16;
pub const MAX_TEXT_SNIPPET_UTF8_BYTES: usize = 256;
pub const AUTO_SWITCH_DEBOUNCE_MS: i64 = 350;
pub const MODIFIER_LOCK_THRESHOLD_MS: i64 = 260;
pub const AUTO_PASTE_DELAY_MS: i64 = 80;

pub const SCENE_ID_GENERAL: &str = "general";
pub const SCENE_ID_IDE: &str = "ide";
pub const SCENE_ID_BROWSER: &str = "browser";
pub const SCENE_ID_MEDIA_EDIT: &str = "media_edit";

pub const ACTION_SHORTCUT: &str = "shortcut";
pub const ACTION_SYSTEM: &str = "system_action";
pub const ACTION_TEXT_SNIPPET: &str = "text_snippet";
pub const ACTION_MODIFIER_HOLD: &str = "modifier_hold";

pub const ACCENT_NEUTRAL: &str = "neutral";
pub const ACCENT_COBALT: &str = "cobalt";
pub const ACCENT_AMBER: &str = "amber";
pub const ACCENT_EMERALD: &str = "emerald";
pub const ACCENT_VIOLET: &str = "violet";
pub const ACCENT_CORAL: &str = "coral";

pub const ACCENT_COLORS: [&str; 6] = [
    ACCENT_NEUTRAL,
    ACCENT_COBALT,
    ACCENT_AMBER,
    ACCENT_EMERALD,
    ACCENT_VIOLET,
    ACCENT_CORAL,
];

pub const ICON_WHITELIST: [&str; 23] = [
    "",
    "copy",
    "edit",
    "refresh",
    "screenshot",
    "play",
    "pause",
    "skip-back",
    "skip-forward",
    "audio",
    "audio-off",
    "music",
    "video",
    "display",
    "settings",
    "performance",
    "power",
    "back",
    "arrow-left",
    "arrow-right",
    "check",
    "touch",
    "info",
];

pub const TB_ACTION_TOGGLE_MUTE: i32 = 3;
pub const TB_ACTION_MEDIA_PLAY_PAUSE: i32 = 4;
pub const TB_ACTION_MEDIA_NEXT: i32 = 5;
pub const TB_ACTION_MEDIA_PREV: i32 = 6;
pub const TB_ACTION_COPY_TEXT: i32 = 8;
pub const TB_ACTION_SWITCH_INPUT_METHOD: i32 = 9;
pub const TB_ACTION_LOCK_SCREEN: i32 = 10;
pub const TB_ACTION_TRIGGER_SCREENSHOT: i32 = 11;

pub const ALLOWED_SYSTEM_ACTIONS: [i32; 7] = [
    TB_ACTION_TRIGGER_SCREENSHOT,
    TB_ACTION_LOCK_SCREEN,
    TB_ACTION_SWITCH_INPUT_METHOD,
    TB_ACTION_TOGGLE_MUTE,
    TB_ACTION_MEDIA_PLAY_PAUSE,
    TB_ACTION_MEDIA_PREV,
    TB_ACTION_MEDIA_NEXT,
];

pub const APP_CATEGORY_MIN: i32 = 0;
pub const APP_CATEGORY_MAX: i32 = 7;

pub const APP_CATEGORY_NAMES: [&str; 8] = [
    "通用",
    "IDE",
    "浏览器",
    "终端",
    "媒体",
    "设计",
    "办公",
    "聊天",
];

pub const HID_MOD_ALL: i32 = HID_MOD_SHIFT | HID_MOD_CTRL | HID_MOD_ALT | HID_MOD_META;

pub const MATCH_SOURCE_PINNED: &str = "pinned";
pub const MATCH_SOURCE_APP_ID: &str = "app_id";
pub const MATCH_SOURCE_CATEGORY: &str = "category";
pub const MATCH_SOURCE_DEFAULT: &str = "default";

static SLOT_SEQ: AtomicU64 = AtomicU64::new(1);

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct WinOverride {
    pub mod_mask: i32,
    pub hid_usage: i32,
}

impl WinOverride {
    pub fn new(mod_mask: i32, hid_usage: i32) -> Self {
        Self {
            mod_mask: mod_mask & HID_MOD_ALL,
            hid_usage: hid_usage.clamp(0, 0xFF),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TouchBarSlot {
    pub id: String,
    pub label: String,
    pub icon: String,
    pub accent_color: String,
    pub action_type: String,
    pub use_primary_mod: bool,
    pub mod_mask: i32,
    pub hid_usage: i32,
    pub win_override: Option<WinOverride>,
    pub system_action_kind: i32,
    pub text_snippet: String,
    pub auto_paste: bool,
    pub modifier_usage: i32,
}

impl TouchBarSlot {
    #[allow(clippy::too_many_arguments)]
    pub fn new(
        id: &str,
        label: &str,
        icon: &str,
        accent_color: &str,
        action_type: &str,
        use_primary_mod: bool,
        mod_mask: i32,
        hid_usage: i32,
        win_override: Option<WinOverride>,
        system_action_kind: i32,
        text_snippet: &str,
        auto_paste: bool,
        modifier_usage: i32,
    ) -> Self {
        Self {
            id: sanitize_id(id, "slot"),
            label: normalize_label(label),
            icon: normalize_icon(icon).to_owned(),
            accent_color: normalize_accent_color(accent_color).to_owned(),
            action_type: normalize_action_type(action_type).to_owned(),
            use_primary_mod,
            mod_mask: mod_mask & HID_MOD_ALL,
            hid_usage: hid_usage.clamp(0, 0xFF),
            win_override: win_override.map(|w| WinOverride::new(w.mod_mask, w.hid_usage)),
            system_action_kind: if is_allowed_system_action_kind(system_action_kind) {
                system_action_kind
            } else {
                TB_ACTION_TRIGGER_SCREENSHOT
            },
            text_snippet: truncate_utf8_bytes(text_snippet, MAX_TEXT_SNIPPET_UTF8_BYTES),
            auto_paste,
            modifier_usage: if is_allowed_modifier_usage(modifier_usage) {
                modifier_usage
            } else {
                HID_KEY_LSHIFT
            },
        }
    }

    #[allow(clippy::too_many_arguments)]
    pub fn shortcut(
        id: &str,
        label: &str,
        icon: &str,
        accent_color: &str,
        use_primary_mod: bool,
        mod_mask: i32,
        hid_usage: i32,
        win_override: Option<WinOverride>,
    ) -> Self {
        Self::new(
            id,
            label,
            icon,
            accent_color,
            ACTION_SHORTCUT,
            use_primary_mod,
            mod_mask,
            hid_usage,
            win_override,
            TB_ACTION_TRIGGER_SCREENSHOT,
            "",
            false,
            HID_KEY_LSHIFT,
        )
    }

    pub fn system_action(
        id: &str,
        label: &str,
        icon: &str,
        accent_color: &str,
        system_action_kind: i32,
    ) -> Self {
        Self::new(
            id,
            label,
            icon,
            accent_color,
            ACTION_SYSTEM,
            false,
            0,
            0,
            None,
            system_action_kind,
            "",
            false,
            HID_KEY_LSHIFT,
        )
    }

    pub fn text_snippet(
        id: &str,
        label: &str,
        icon: &str,
        accent_color: &str,
        text_snippet: &str,
        auto_paste: bool,
    ) -> Self {
        Self::new(
            id,
            label,
            icon,
            accent_color,
            ACTION_TEXT_SNIPPET,
            false,
            0,
            0,
            None,
            TB_ACTION_TRIGGER_SCREENSHOT,
            text_snippet,
            auto_paste,
            HID_KEY_LSHIFT,
        )
    }

    pub fn modifier_hold(
        id: &str,
        label: &str,
        icon: &str,
        accent_color: &str,
        use_primary_mod: bool,
        modifier_usage: i32,
    ) -> Self {
        Self::new(
            id,
            label,
            icon,
            accent_color,
            ACTION_MODIFIER_HOLD,
            use_primary_mod,
            0,
            0,
            None,
            TB_ACTION_TRIGGER_SCREENSHOT,
            "",
            false,
            modifier_usage,
        )
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TouchBarScene {
    pub id: String,
    pub name: String,
    pub is_built_in: bool,
    pub auto_switch_enabled: bool,
    pub auto_match_app_ids: Vec<String>,
    pub auto_match_categories: Vec<i32>,
    pub slots: Vec<TouchBarSlot>,
}

impl TouchBarScene {
    pub fn new(
        id: &str,
        name: &str,
        is_built_in: bool,
        auto_switch_enabled: bool,
        auto_match_app_ids: Vec<String>,
        auto_match_categories: Vec<i32>,
        slots: Vec<TouchBarSlot>,
    ) -> Self {
        let clean_id = sanitize_id(id, "scene");
        let norm_slots = normalize_slots(slots, &clean_id);
        Self {
            id: clean_id,
            name: normalize_scene_name(name),
            is_built_in,
            auto_switch_enabled,
            auto_match_app_ids: normalize_app_id_list(auto_match_app_ids),
            auto_match_categories: normalize_category_list(auto_match_categories),
            slots: norm_slots,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TouchBarConfig {
    pub schema_version: i32,
    pub default_scene_id: String,
    pub pinned_scene_id: String,
    pub prefer_app_scene_over_lyrics: bool,
    pub scenes: Vec<TouchBarScene>,
}

impl TouchBarConfig {
    pub fn new(
        default_scene_id: &str,
        pinned_scene_id: &str,
        prefer_app_scene_over_lyrics: bool,
        raw_scenes: Vec<TouchBarScene>,
    ) -> Self {
        let mut scenes = Vec::new();
        let mut seen_ids = BTreeSet::new();
        for mut scene in raw_scenes {
            if scenes.len() >= MAX_SCENES {
                break;
            }
            scene.id = sanitize_id(&scene.id, "scene");
            if seen_ids.contains(&scene.id) {
                scene.id = make_unique_scene_id(&scene.id, &seen_ids);
            }
            seen_ids.insert(scene.id.clone());
            scene.name = normalize_scene_name(&scene.name);
            scene.auto_match_app_ids = normalize_app_id_list(scene.auto_match_app_ids);
            scene.auto_match_categories = normalize_category_list(scene.auto_match_categories);
            scene.slots = normalize_slots(scene.slots, &scene.id);
            scenes.push(scene);
        }
        if scenes.is_empty() {
            scenes = create_default_built_in_scenes();
        }
        let resolved_default = if find_scene_by_id(&scenes, default_scene_id).is_some() {
            default_scene_id.to_owned()
        } else if find_scene_by_id(&scenes, SCENE_ID_GENERAL).is_some() {
            SCENE_ID_GENERAL.to_owned()
        } else {
            scenes[0].id.clone()
        };
        let resolved_pinned = if !pinned_scene_id.is_empty()
            && find_scene_by_id(&scenes, pinned_scene_id).is_some()
        {
            pinned_scene_id.to_owned()
        } else {
            String::new()
        };
        Self {
            schema_version: SCHEMA_VERSION,
            default_scene_id: resolved_default,
            pinned_scene_id: resolved_pinned,
            prefer_app_scene_over_lyrics,
            scenes,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct RecentAppRecord {
    pub host_os: String,
    pub app_id: String,
    pub app_name: String,
    pub app_category: i32,
    pub last_seen_at: i64,
}

impl RecentAppRecord {
    pub fn new(
        host_os: &str,
        app_id: &str,
        app_name: &str,
        app_category: i32,
        last_seen_at: i64,
    ) -> Self {
        let clean_id = app_id.trim().to_owned();
        let clean_name = app_name.trim();
        Self {
            host_os: normalize_host_os(host_os).to_owned(),
            app_name: if clean_name.is_empty() {
                clean_id.clone()
            } else {
                clean_name.to_owned()
            },
            app_id: clean_id,
            app_category: clamp_category(app_category),
            last_seen_at: last_seen_at.max(0),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct RecentAppUpdateResult {
    pub list: Vec<RecentAppRecord>,
    pub dirty: bool,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ResolvedShortcut {
    pub mod_mask: i32,
    pub hid_usage: i32,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ResolvedModifier {
    pub mod_bit: i32,
    pub hid_usage: i32,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MatchResult {
    pub scene_id: String,
    pub match_source: &'static str,
    pub explicit_app_match: bool,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MatcherStepResult {
    pub active_scene_id: String,
    pub match_source: &'static str,
    pub explicit_app_match: bool,
    pub switched: bool,
    pub should_switch_away_from_lyrics: bool,
}

/// 350 ms debounced scene matcher with clock-rollback protection.
#[derive(Debug, Clone, Default)]
pub struct TouchBarSceneMatcher {
    current_scene_id: String,
    current_explicit_app_match: bool,
    pending_scene_id: String,
    pending_since_ms: i64,
}

impl TouchBarSceneMatcher {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn reset(&mut self) {
        self.current_scene_id.clear();
        self.current_explicit_app_match = false;
        self.pending_scene_id.clear();
        self.pending_since_ms = 0;
    }

    #[inline]
    pub fn current_scene_id(&self) -> &str {
        &self.current_scene_id
    }

    #[inline]
    pub fn is_current_explicit_app_match(&self) -> bool {
        self.current_explicit_app_match
    }

    pub fn force_scene(&mut self, scene_id: &str, explicit_app_match: bool) {
        self.current_scene_id = scene_id.to_owned();
        self.current_explicit_app_match = explicit_app_match;
        self.pending_scene_id.clear();
        self.pending_since_ms = 0;
    }

    pub fn resolve_immediate(
        config: &TouchBarConfig,
        active_app_id: &str,
        active_app_category: i32,
    ) -> MatchResult {
        if !config.pinned_scene_id.is_empty()
            && find_scene_by_id(&config.scenes, &config.pinned_scene_id).is_some()
        {
            return MatchResult {
                scene_id: config.pinned_scene_id.clone(),
                match_source: MATCH_SOURCE_PINNED,
                explicit_app_match: false,
            };
        }
        let needle = active_app_id.trim();
        if !needle.is_empty() {
            let needle_lower = needle.to_lowercase();
            for scene in &config.scenes {
                if !scene.auto_switch_enabled {
                    continue;
                }
                if scene
                    .auto_match_app_ids
                    .iter()
                    .any(|b| !b.is_empty() && b.to_lowercase() == needle_lower)
                {
                    return MatchResult {
                        scene_id: scene.id.clone(),
                        match_source: MATCH_SOURCE_APP_ID,
                        explicit_app_match: true,
                    };
                }
            }
        }
        if (APP_CATEGORY_MIN..=APP_CATEGORY_MAX).contains(&active_app_category) {
            for scene in &config.scenes {
                if !scene.auto_switch_enabled {
                    continue;
                }
                if scene.auto_match_categories.contains(&active_app_category) {
                    return MatchResult {
                        scene_id: scene.id.clone(),
                        match_source: MATCH_SOURCE_CATEGORY,
                        explicit_app_match: false,
                    };
                }
            }
        }
        let fallback_id = find_scene_by_id(&config.scenes, &config.default_scene_id)
            .or_else(|| find_scene_by_id(&config.scenes, SCENE_ID_GENERAL))
            .map_or_else(|| config.scenes[0].id.clone(), |s| s.id.clone());
        MatchResult {
            scene_id: fallback_id,
            match_source: MATCH_SOURCE_DEFAULT,
            explicit_app_match: false,
        }
    }

    pub fn update(
        &mut self,
        config: &TouchBarConfig,
        active_app_id: &str,
        active_app_category: i32,
        now_ms: i64,
    ) -> MatcherStepResult {
        let target = Self::resolve_immediate(config, active_app_id, active_app_category);

        if self.current_scene_id.is_empty()
            || find_scene_by_id(&config.scenes, &self.current_scene_id).is_none()
        {
            let changed = target.scene_id != self.current_scene_id;
            self.current_scene_id = target.scene_id;
            self.current_explicit_app_match = target.explicit_app_match;
            self.pending_scene_id.clear();
            self.pending_since_ms = 0;
            let take_lyrics =
                changed && config.prefer_app_scene_over_lyrics && target.explicit_app_match;
            return MatcherStepResult {
                active_scene_id: self.current_scene_id.clone(),
                match_source: target.match_source,
                explicit_app_match: self.current_explicit_app_match,
                switched: changed,
                should_switch_away_from_lyrics: take_lyrics,
            };
        }

        if target.match_source == MATCH_SOURCE_PINNED {
            let changed = target.scene_id != self.current_scene_id;
            self.current_scene_id = target.scene_id;
            self.current_explicit_app_match = false;
            self.pending_scene_id.clear();
            self.pending_since_ms = 0;
            return MatcherStepResult {
                active_scene_id: self.current_scene_id.clone(),
                match_source: MATCH_SOURCE_PINNED,
                explicit_app_match: false,
                switched: changed,
                should_switch_away_from_lyrics: false,
            };
        }

        if target.scene_id == self.current_scene_id {
            self.current_explicit_app_match = target.explicit_app_match;
            self.pending_scene_id.clear();
            self.pending_since_ms = 0;
            return MatcherStepResult {
                active_scene_id: self.current_scene_id.clone(),
                match_source: target.match_source,
                explicit_app_match: self.current_explicit_app_match,
                switched: false,
                should_switch_away_from_lyrics: false,
            };
        }

        if target.scene_id != self.pending_scene_id {
            self.pending_scene_id = target.scene_id;
            self.pending_since_ms = now_ms;
            return MatcherStepResult {
                active_scene_id: self.current_scene_id.clone(),
                match_source: target.match_source,
                explicit_app_match: self.current_explicit_app_match,
                switched: false,
                should_switch_away_from_lyrics: false,
            };
        }

        // Clock rollback guard.
        if now_ms < self.pending_since_ms {
            self.pending_since_ms = now_ms;
        }
        if now_ms - self.pending_since_ms >= AUTO_SWITCH_DEBOUNCE_MS {
            self.current_scene_id = target.scene_id;
            self.current_explicit_app_match = target.explicit_app_match;
            self.pending_scene_id.clear();
            self.pending_since_ms = 0;
            let take_lyrics = config.prefer_app_scene_over_lyrics && target.explicit_app_match;
            return MatcherStepResult {
                active_scene_id: self.current_scene_id.clone(),
                match_source: target.match_source,
                explicit_app_match: self.current_explicit_app_match,
                switched: true,
                should_switch_away_from_lyrics: take_lyrics,
            };
        }

        MatcherStepResult {
            active_scene_id: self.current_scene_id.clone(),
            match_source: target.match_source,
            explicit_app_match: self.current_explicit_app_match,
            switched: false,
            should_switch_away_from_lyrics: false,
        }
    }
}

// =========================================================================
// Normalization & UTF-8 Safe Truncation Helpers
// =========================================================================

pub fn is_allowed_system_action_kind(kind: i32) -> bool {
    ALLOWED_SYSTEM_ACTIONS.contains(&kind)
}

pub fn is_allowed_modifier_usage(hid_usage: i32) -> bool {
    matches!(
        hid_usage,
        HID_KEY_LCTRL | HID_KEY_LSHIFT | HID_KEY_LALT | HID_KEY_LMETA
    )
}

pub fn modifier_bit_for_usage(hid_usage: i32) -> i32 {
    match hid_usage {
        HID_KEY_LCTRL => HID_MOD_CTRL,
        HID_KEY_LSHIFT => HID_MOD_SHIFT,
        HID_KEY_LALT => HID_MOD_ALT,
        HID_KEY_LMETA => HID_MOD_META,
        _ => HID_MOD_SHIFT,
    }
}

pub fn normalize_action_type(action_type: &str) -> &'static str {
    match action_type {
        ACTION_SYSTEM => ACTION_SYSTEM,
        ACTION_TEXT_SNIPPET => ACTION_TEXT_SNIPPET,
        ACTION_MODIFIER_HOLD => ACTION_MODIFIER_HOLD,
        _ => ACTION_SHORTCUT,
    }
}

pub fn normalize_accent_color(accent_color: &str) -> &'static str {
    for &c in &ACCENT_COLORS {
        if c == accent_color {
            return c;
        }
    }
    ACCENT_NEUTRAL
}

pub fn normalize_icon(icon: &str) -> &'static str {
    for &allowed in &ICON_WHITELIST {
        if allowed == icon {
            return allowed;
        }
    }
    ""
}

pub fn normalize_host_os(host_os: &str) -> &'static str {
    let lower = host_os.trim().to_lowercase();
    if lower.starts_with("mac") || lower == "darwin" {
        "macos"
    } else if lower.starts_with("win") {
        "windows"
    } else {
        "unknown"
    }
}

pub fn clamp_category(cat: i32) -> i32 {
    if (APP_CATEGORY_MIN..=APP_CATEGORY_MAX).contains(&cat) {
        cat
    } else {
        0
    }
}

pub fn app_category_name(cat: i32) -> &'static str {
    APP_CATEGORY_NAMES[clamp_category(cat) as usize]
}

pub fn system_action_label(kind: i32) -> &'static str {
    match kind {
        TB_ACTION_TRIGGER_SCREENSHOT => "截屏",
        TB_ACTION_LOCK_SCREEN => "锁屏",
        TB_ACTION_SWITCH_INPUT_METHOD => "切输入法",
        TB_ACTION_TOGGLE_MUTE => "静音",
        TB_ACTION_MEDIA_PLAY_PAUSE => "播放/暂停",
        TB_ACTION_MEDIA_PREV => "上一首",
        TB_ACTION_MEDIA_NEXT => "下一首",
        _ => "系统动作",
    }
}

pub fn system_action_short_hint(kind: i32) -> &'static str {
    match kind {
        TB_ACTION_TRIGGER_SCREENSHOT => "系统截屏",
        TB_ACTION_LOCK_SCREEN => "锁定屏幕",
        TB_ACTION_SWITCH_INPUT_METHOD => "输入法",
        TB_ACTION_TOGGLE_MUTE => "音量静音",
        TB_ACTION_MEDIA_PLAY_PAUSE => "媒体播停",
        TB_ACTION_MEDIA_PREV => "上一曲",
        TB_ACTION_MEDIA_NEXT => "下一曲",
        _ => "系统",
    }
}

pub fn normalize_label(raw: &str) -> String {
    let trimmed = raw.trim();
    if trimmed.is_empty() {
        return "快捷".to_owned();
    }
    truncate_code_points(trimmed, MAX_LABEL_LEN)
}

pub fn normalize_scene_name(raw: &str) -> String {
    let trimmed = raw.trim();
    if trimmed.is_empty() {
        return "未命名场景".to_owned();
    }
    truncate_code_points(trimmed, MAX_SCENE_NAME_LEN)
}

pub fn truncate_code_points(input: &str, max_code_points: usize) -> String {
    if input.is_empty() || max_code_points == 0 {
        return String::new();
    }
    input.chars().take(max_code_points).collect()
}

/// Truncates `input` to at most `max_bytes` UTF-8 bytes without splitting any
/// multi-byte UTF-8 character.
pub fn truncate_utf8_bytes(input: &str, max_bytes: usize) -> String {
    if input.is_empty() || max_bytes == 0 {
        return String::new();
    }
    if input.len() <= max_bytes {
        return input.to_owned();
    }
    let mut end = 0;
    for (idx, ch) in input.char_indices() {
        let next_end = idx + ch.len_utf8();
        if next_end > max_bytes {
            break;
        }
        end = next_end;
    }
    input[..end].to_owned()
}

#[inline]
pub fn utf8_byte_length(input: &str) -> usize {
    input.len()
}

fn sanitize_id(raw: &str, fallback_prefix: &str) -> String {
    let trimmed = raw.trim();
    let mut out = String::new();
    for ch in trimmed.chars() {
        if out.len() >= 48 {
            break;
        }
        if ch.is_ascii_alphanumeric() || ch == '_' || ch == '-' {
            out.push(ch);
        }
    }
    if out.is_empty() {
        format!("{fallback_prefix}_1")
    } else {
        out
    }
}

fn make_unique_scene_id(base: &str, existing: &BTreeSet<String>) -> String {
    let clean_base = sanitize_id(base, "scene");
    if !existing.contains(&clean_base) {
        return clean_base;
    }
    for i in 2..1000 {
        let candidate = format!("{clean_base}_{i}");
        if !existing.contains(&candidate) {
            return candidate;
        }
    }
    format!("{clean_base}_{}", SLOT_SEQ.fetch_add(1, Ordering::Relaxed))
}

fn normalize_app_id_list(raw: Vec<String>) -> Vec<String> {
    let mut out = Vec::new();
    let mut seen_lower = BTreeSet::new();
    for item in raw {
        let trimmed = item.trim();
        if trimmed.is_empty() {
            continue;
        }
        let lower = trimmed.to_lowercase();
        if seen_lower.insert(lower) {
            out.push(trimmed.to_owned());
            if out.len() >= MAX_RECENT_APPS {
                break;
            }
        }
    }
    out
}

fn normalize_category_list(raw: Vec<i32>) -> Vec<i32> {
    let mut out = Vec::new();
    let mut seen = BTreeSet::new();
    for v in raw {
        if (APP_CATEGORY_MIN..=APP_CATEGORY_MAX).contains(&v) && seen.insert(v) {
            out.push(v);
        }
    }
    out
}

fn default_fallback_slots(scene_id: &str) -> Vec<TouchBarSlot> {
    vec![
        TouchBarSlot::shortcut(
            &format!("{scene_id}_undo"),
            "撤销",
            "back",
            ACCENT_NEUTRAL,
            true,
            0,
            0x1D,
            None,
        ),
        TouchBarSlot::shortcut(
            &format!("{scene_id}_copy"),
            "复制",
            "copy",
            ACCENT_NEUTRAL,
            true,
            0,
            0x06,
            None,
        ),
        TouchBarSlot::shortcut(
            &format!("{scene_id}_paste"),
            "粘贴",
            "edit",
            ACCENT_NEUTRAL,
            true,
            0,
            0x19,
            None,
        ),
        TouchBarSlot::system_action(
            &format!("{scene_id}_shot"),
            "截屏",
            "screenshot",
            ACCENT_COBALT,
            TB_ACTION_TRIGGER_SCREENSHOT,
        ),
    ]
}

fn normalize_slots(raw: Vec<TouchBarSlot>, scene_id: &str) -> Vec<TouchBarSlot> {
    let mut out: Vec<TouchBarSlot> = raw.into_iter().take(MAX_SLOTS).collect();
    if out.len() < MIN_SLOTS {
        let defaults = default_fallback_slots(scene_id);
        let mut pad_idx = 0;
        while out.len() < MIN_SLOTS {
            let mut tpl = defaults[pad_idx % defaults.len()].clone();
            tpl.id = format!("{scene_id}_pad_{}", out.len() + 1);
            out.push(tpl);
            pad_idx += 1;
        }
    }
    out
}

// =========================================================================
// Built-in Presets (4 scenes) & CRUD Operations
// =========================================================================

pub fn create_built_in_scene(scene_id: &str) -> Option<TouchBarScene> {
    match scene_id {
        SCENE_ID_GENERAL => Some(TouchBarScene::new(
            SCENE_ID_GENERAL,
            "通用效率",
            true,
            true,
            Vec::new(),
            vec![0, 6, 7],
            vec![
                TouchBarSlot::shortcut(
                    "gen_undo",
                    "撤销",
                    "back",
                    ACCENT_NEUTRAL,
                    true,
                    0,
                    0x1D,
                    None,
                ),
                TouchBarSlot::shortcut(
                    "gen_all",
                    "全选",
                    "check",
                    ACCENT_NEUTRAL,
                    true,
                    0,
                    0x04,
                    None,
                ),
                TouchBarSlot::shortcut(
                    "gen_copy",
                    "复制",
                    "copy",
                    ACCENT_NEUTRAL,
                    true,
                    0,
                    0x06,
                    None,
                ),
                TouchBarSlot::shortcut(
                    "gen_paste",
                    "粘贴",
                    "edit",
                    ACCENT_NEUTRAL,
                    true,
                    0,
                    0x19,
                    None,
                ),
                TouchBarSlot::system_action(
                    "gen_shot",
                    "截屏",
                    "screenshot",
                    ACCENT_COBALT,
                    TB_ACTION_TRIGGER_SCREENSHOT,
                ),
                TouchBarSlot::system_action(
                    "gen_lock",
                    "锁屏",
                    "power",
                    ACCENT_CORAL,
                    TB_ACTION_LOCK_SCREEN,
                ),
            ],
        )),
        SCENE_ID_IDE => Some(TouchBarScene::new(
            SCENE_ID_IDE,
            "IDE 开发",
            true,
            true,
            Vec::new(),
            vec![1, 3],
            vec![
                TouchBarSlot::shortcut(
                    "ide_cmd",
                    "命令面板",
                    "settings",
                    ACCENT_COBALT,
                    true,
                    HID_MOD_SHIFT,
                    0x13,
                    None,
                ),
                TouchBarSlot::shortcut(
                    "ide_find",
                    "页内搜索",
                    "info",
                    ACCENT_NEUTRAL,
                    true,
                    0,
                    0x09,
                    None,
                ),
                TouchBarSlot::shortcut(
                    "ide_grep",
                    "全局搜索",
                    "display",
                    ACCENT_NEUTRAL,
                    true,
                    HID_MOD_SHIFT,
                    0x09,
                    None,
                ),
                TouchBarSlot::shortcut(
                    "ide_run",
                    "运行",
                    "play",
                    ACCENT_EMERALD,
                    false,
                    0,
                    0x3E,
                    None,
                ),
                TouchBarSlot::shortcut(
                    "ide_term",
                    "终端",
                    "performance",
                    ACCENT_NEUTRAL,
                    false,
                    HID_MOD_CTRL,
                    0x35,
                    None,
                ),
                TouchBarSlot::shortcut(
                    "ide_fmt",
                    "格式化",
                    "edit",
                    ACCENT_NEUTRAL,
                    false,
                    HID_MOD_SHIFT | HID_MOD_ALT,
                    0x09,
                    None,
                ),
                TouchBarSlot::shortcut(
                    "ide_cmt",
                    "注释",
                    "check",
                    ACCENT_NEUTRAL,
                    true,
                    0,
                    0x38,
                    None,
                ),
            ],
        )),
        SCENE_ID_BROWSER => Some(TouchBarScene::new(
            SCENE_ID_BROWSER,
            "浏览器",
            true,
            true,
            Vec::new(),
            vec![2],
            vec![
                TouchBarSlot::shortcut(
                    "br_back",
                    "后退",
                    "arrow-left",
                    ACCENT_NEUTRAL,
                    true,
                    0,
                    0x2F,
                    Some(WinOverride::new(HID_MOD_ALT, 0x50)),
                ),
                TouchBarSlot::shortcut(
                    "br_fwd",
                    "前进",
                    "arrow-right",
                    ACCENT_NEUTRAL,
                    true,
                    0,
                    0x30,
                    Some(WinOverride::new(HID_MOD_ALT, 0x4F)),
                ),
                TouchBarSlot::shortcut(
                    "br_reload",
                    "刷新",
                    "refresh",
                    ACCENT_NEUTRAL,
                    true,
                    0,
                    0x15,
                    None,
                ),
                TouchBarSlot::shortcut(
                    "br_new",
                    "新标签",
                    "display",
                    ACCENT_COBALT,
                    true,
                    0,
                    0x17,
                    None,
                ),
                TouchBarSlot::shortcut(
                    "br_close",
                    "关标签",
                    "power",
                    ACCENT_NEUTRAL,
                    true,
                    0,
                    0x1A,
                    None,
                ),
                TouchBarSlot::shortcut(
                    "br_addr",
                    "地址栏",
                    "edit",
                    ACCENT_NEUTRAL,
                    true,
                    0,
                    0x0F,
                    None,
                ),
            ],
        )),
        SCENE_ID_MEDIA_EDIT => Some(TouchBarScene::new(
            SCENE_ID_MEDIA_EDIT,
            "媒体与剪辑",
            true,
            true,
            Vec::new(),
            vec![4, 5],
            vec![
                TouchBarSlot::system_action(
                    "me_play",
                    "播停",
                    "play",
                    ACCENT_EMERALD,
                    TB_ACTION_MEDIA_PLAY_PAUSE,
                ),
                TouchBarSlot::system_action(
                    "me_mute",
                    "静音",
                    "audio-off",
                    ACCENT_NEUTRAL,
                    TB_ACTION_TOGGLE_MUTE,
                ),
                TouchBarSlot::system_action(
                    "me_prev",
                    "上一首",
                    "skip-back",
                    ACCENT_NEUTRAL,
                    TB_ACTION_MEDIA_PREV,
                ),
                TouchBarSlot::system_action(
                    "me_next",
                    "下一首",
                    "skip-forward",
                    ACCENT_NEUTRAL,
                    TB_ACTION_MEDIA_NEXT,
                ),
                TouchBarSlot::shortcut("me_cut", "剪切", "edit", ACCENT_AMBER, true, 0, 0x1B, None),
                TouchBarSlot::shortcut(
                    "me_undo",
                    "撤销",
                    "back",
                    ACCENT_NEUTRAL,
                    true,
                    0,
                    0x1D,
                    None,
                ),
            ],
        )),
        _ => None,
    }
}

pub fn create_default_built_in_scenes() -> Vec<TouchBarScene> {
    vec![
        create_built_in_scene(SCENE_ID_GENERAL).expect("general preset"),
        create_built_in_scene(SCENE_ID_IDE).expect("ide preset"),
        create_built_in_scene(SCENE_ID_BROWSER).expect("browser preset"),
        create_built_in_scene(SCENE_ID_MEDIA_EDIT).expect("media_edit preset"),
    ]
}

pub fn create_default_config() -> TouchBarConfig {
    TouchBarConfig::new(SCENE_ID_GENERAL, "", true, create_default_built_in_scenes())
}

pub fn find_scene_by_id<'a>(scenes: &'a [TouchBarScene], id: &str) -> Option<&'a TouchBarScene> {
    if id.is_empty() {
        return None;
    }
    scenes.iter().find(|s| s.id == id)
}

pub fn reset_built_in_scene(config: &TouchBarConfig, scene_id: &str) -> TouchBarConfig {
    let mut next = config.clone();
    let Some(fresh) = create_built_in_scene(scene_id) else {
        return next;
    };
    if let Some(slot) = next.scenes.iter_mut().find(|s| s.id == scene_id) {
        *slot = fresh;
        return next;
    }
    if next.scenes.len() < MAX_SCENES {
        next.scenes.push(fresh);
    }
    next
}

pub fn create_custom_scene(config: &TouchBarConfig, name: &str) -> TouchBarConfig {
    let mut next = config.clone();
    if next.scenes.len() >= MAX_SCENES {
        return next;
    }
    let used: BTreeSet<String> = next.scenes.iter().map(|s| s.id.clone()).collect();
    let new_id = make_unique_scene_id("custom", &used);
    let clean_name = if name.trim().is_empty() {
        format!("自定义场景 {}", next.scenes.len() + 1)
    } else {
        normalize_scene_name(name)
    };
    let created = TouchBarScene::new(
        &new_id,
        &clean_name,
        false,
        true,
        Vec::new(),
        Vec::new(),
        default_fallback_slots(&new_id),
    );
    next.scenes.push(created);
    next
}

pub fn duplicate_scene(config: &TouchBarConfig, source_scene_id: &str) -> TouchBarConfig {
    let mut next = config.clone();
    if next.scenes.len() >= MAX_SCENES {
        return next;
    }
    let Some(source) = find_scene_by_id(&next.scenes, source_scene_id).cloned() else {
        return next;
    };
    let used: BTreeSet<String> = next.scenes.iter().map(|s| s.id.clone()).collect();
    let new_id = make_unique_scene_id(&format!("{}_copy", source.id), &used);
    let mut dup = source;
    dup.id = new_id.clone();
    dup.name = normalize_scene_name(&format!("{} 副本", dup.name));
    dup.is_built_in = false;
    dup.auto_match_app_ids.clear();
    dup.auto_match_categories.clear();
    for (i, slot) in dup.slots.iter_mut().enumerate() {
        slot.id = format!("{new_id}_slot_{}", i + 1);
    }
    next.scenes.push(dup);
    next
}

pub fn delete_scene(config: &TouchBarConfig, scene_id: &str) -> TouchBarConfig {
    let mut next = config.clone();
    if next.scenes.len() <= 1 {
        return next;
    }
    if let Some(pos) = next.scenes.iter().position(|s| s.id == scene_id) {
        if next.scenes[pos].is_built_in {
            return next;
        }
        next.scenes.remove(pos);
        if next.pinned_scene_id == scene_id {
            next.pinned_scene_id.clear();
        }
        if next.default_scene_id == scene_id {
            next.default_scene_id = if find_scene_by_id(&next.scenes, SCENE_ID_GENERAL).is_some() {
                SCENE_ID_GENERAL.to_owned()
            } else {
                next.scenes[0].id.clone()
            };
        }
    }
    next
}

pub fn bind_app_id_to_scene(
    config: &TouchBarConfig,
    scene_id: &str,
    app_id: &str,
) -> TouchBarConfig {
    let mut next = config.clone();
    let clean = app_id.trim();
    if clean.is_empty() || find_scene_by_id(&next.scenes, scene_id).is_none() {
        return next;
    }
    let lower = clean.to_lowercase();
    for scene in &mut next.scenes {
        if scene.id != scene_id {
            scene
                .auto_match_app_ids
                .retain(|b| b.to_lowercase() != lower);
        }
    }
    if let Some(target) = next.scenes.iter_mut().find(|s| s.id == scene_id) {
        if !target
            .auto_match_app_ids
            .iter()
            .any(|b| b.to_lowercase() == lower)
            && target.auto_match_app_ids.len() < MAX_RECENT_APPS
        {
            target.auto_match_app_ids.push(clean.to_owned());
        }
    }
    next
}

pub fn unbind_app_id_from_scene(
    config: &TouchBarConfig,
    scene_id: &str,
    app_id: &str,
) -> TouchBarConfig {
    let mut next = config.clone();
    let clean = app_id.trim();
    if clean.is_empty() {
        return next;
    }
    let lower = clean.to_lowercase();
    if let Some(target) = next.scenes.iter_mut().find(|s| s.id == scene_id) {
        target
            .auto_match_app_ids
            .retain(|b| b.to_lowercase() != lower);
    }
    next
}

pub fn add_slot_to_scene(scene: &mut TouchBarScene) -> bool {
    if scene.slots.len() >= MAX_SLOTS {
        return false;
    }
    let idx = scene.slots.len() + 1;
    let seq = SLOT_SEQ.fetch_add(1, Ordering::Relaxed);
    scene.slots.push(TouchBarSlot::shortcut(
        &format!("{}_slot_{idx}_{seq}", scene.id),
        &format!("快捷 {idx}"),
        "",
        ACCENT_NEUTRAL,
        true,
        0,
        0x06,
        None,
    ));
    true
}

pub fn remove_slot_from_scene(scene: &mut TouchBarScene, index: usize) -> bool {
    if scene.slots.len() <= MIN_SLOTS || index >= scene.slots.len() {
        return false;
    }
    scene.slots.remove(index);
    true
}

pub fn move_slot_in_scene(scene: &mut TouchBarScene, from_index: usize, to_index: usize) -> bool {
    if from_index >= scene.slots.len() || to_index >= scene.slots.len() || from_index == to_index {
        return false;
    }
    let item = scene.slots.remove(from_index);
    scene.slots.insert(to_index, item);
    true
}

// =========================================================================
// Recent Apps LRU Cache (max 24, dirty-flagged)
// =========================================================================

pub fn record_recent_app(
    current: &[RecentAppRecord],
    host_os: &str,
    app_id: &str,
    app_name: &str,
    app_category: i32,
    now_ms: i64,
) -> RecentAppUpdateResult {
    let clean_app_id = app_id.trim();
    if clean_app_id.is_empty() {
        return RecentAppUpdateResult {
            list: current.to_vec(),
            dirty: false,
        };
    }
    let norm_os = normalize_host_os(host_os);
    let clean_name = if app_name.trim().is_empty() {
        clean_app_id
    } else {
        app_name.trim()
    };
    let norm_cat = clamp_category(app_category);

    if let Some(head) = current.first() {
        if head.host_os == norm_os
            && head.app_id.eq_ignore_ascii_case(clean_app_id)
            && head.app_name == clean_name
            && head.app_category == norm_cat
        {
            return RecentAppUpdateResult {
                list: current.to_vec(),
                dirty: false,
            };
        }
    }

    let mut next = Vec::with_capacity((current.len() + 1).min(MAX_RECENT_APPS));
    next.push(RecentAppRecord::new(
        norm_os,
        clean_app_id,
        clean_name,
        norm_cat,
        now_ms,
    ));
    let lower = clean_app_id.to_lowercase();
    for rec in current {
        if next.len() >= MAX_RECENT_APPS {
            break;
        }
        if rec.app_id.is_empty() {
            continue;
        }
        if rec.host_os == norm_os && rec.app_id.to_lowercase() == lower {
            continue;
        }
        next.push(rec.clone());
    }
    RecentAppUpdateResult {
        list: next,
        dirty: true,
    }
}

// =========================================================================
// Shortcut / Modifier Resolution & Formatting
// =========================================================================

pub fn resolve_shortcut_for_host(slot: &TouchBarSlot, is_mac_layout: bool) -> ResolvedShortcut {
    if !is_mac_layout {
        if let Some(win) = slot.win_override {
            if win.hid_usage > 0 {
                return ResolvedShortcut {
                    mod_mask: win.mod_mask & HID_MOD_ALL,
                    hid_usage: win.hid_usage.clamp(0, 0xFF),
                };
            }
        }
    }
    let mut mask = slot.mod_mask & HID_MOD_ALL;
    if slot.use_primary_mod {
        mask |= if is_mac_layout {
            HID_MOD_META
        } else {
            HID_MOD_CTRL
        };
    }
    ResolvedShortcut {
        mod_mask: mask,
        hid_usage: slot.hid_usage.clamp(0, 0xFF),
    }
}

pub fn resolve_modifier_for_host(slot: &TouchBarSlot, is_mac_layout: bool) -> ResolvedModifier {
    let usage = if slot.use_primary_mod {
        if is_mac_layout {
            HID_KEY_LMETA
        } else {
            HID_KEY_LCTRL
        }
    } else if is_allowed_modifier_usage(slot.modifier_usage) {
        slot.modifier_usage
    } else {
        HID_KEY_LSHIFT
    };
    ResolvedModifier {
        mod_bit: modifier_bit_for_usage(usage),
        hid_usage: usage,
    }
}

pub fn format_modifier_label(hid_usage: i32, is_mac_layout: bool) -> &'static str {
    match hid_usage {
        HID_KEY_LMETA => {
            if is_mac_layout {
                "⌘"
            } else {
                "Win"
            }
        }
        HID_KEY_LCTRL => {
            if is_mac_layout {
                "⌃"
            } else {
                "Ctrl"
            }
        }
        HID_KEY_LALT => {
            if is_mac_layout {
                "⌥"
            } else {
                "Alt"
            }
        }
        _ => {
            if is_mac_layout {
                "⇧"
            } else {
                "Shift"
            }
        }
    }
}

pub fn format_slot_hint(slot: &TouchBarSlot, is_mac_layout: bool) -> String {
    if slot.action_type == ACTION_SYSTEM {
        return system_action_short_hint(slot.system_action_kind).to_owned();
    }
    if slot.action_type == ACTION_TEXT_SNIPPET {
        return if slot.auto_paste {
            "发送并粘贴".to_owned()
        } else {
            "写入剪贴板".to_owned()
        };
    }
    if slot.action_type == ACTION_MODIFIER_HOLD {
        let mod_info = resolve_modifier_for_host(slot, is_mac_layout);
        return format!(
            "按住 {}",
            format_modifier_label(mod_info.hid_usage, is_mac_layout)
        );
    }
    let sc = resolve_shortcut_for_host(slot, is_mac_layout);
    if sc.hid_usage == 0 {
        return "未绑定".to_owned();
    }
    let key_label = tablet_express_keys::key_short_label(sc.hid_usage, is_mac_layout, false);
    if is_mac_layout {
        let mut out = String::new();
        if (sc.mod_mask & HID_MOD_CTRL) != 0 {
            out.push('⌃');
        }
        if (sc.mod_mask & HID_MOD_ALT) != 0 {
            out.push('⌥');
        }
        if (sc.mod_mask & HID_MOD_SHIFT) != 0 {
            out.push('⇧');
        }
        if (sc.mod_mask & HID_MOD_META) != 0 {
            out.push('⌘');
        }
        out.push_str(key_label);
        return out;
    }
    let mut parts: Vec<&str> = Vec::with_capacity(5);
    if (sc.mod_mask & HID_MOD_CTRL) != 0 {
        parts.push("Ctrl");
    }
    if (sc.mod_mask & HID_MOD_ALT) != 0 {
        parts.push("Alt");
    }
    if (sc.mod_mask & HID_MOD_SHIFT) != 0 {
        parts.push("Shift");
    }
    if (sc.mod_mask & HID_MOD_META) != 0 {
        parts.push("Win");
    }
    parts.push(key_label);
    parts.join("+")
}

// =========================================================================
// Strict Fault-Tolerant JSON Serialization & Parsing
// =========================================================================

pub fn serialize_config(config: &TouchBarConfig) -> String {
    let mut out = String::with_capacity(1024);
    out.push_str("{\"schemaVersion\":");
    out.push_str(&SCHEMA_VERSION.to_string());
    out.push_str(",\"defaultSceneId\":");
    mini_json::push_json_string(&mut out, &config.default_scene_id);
    out.push_str(",\"pinnedSceneId\":");
    mini_json::push_json_string(&mut out, &config.pinned_scene_id);
    out.push_str(",\"preferAppSceneOverLyrics\":");
    out.push_str(if config.prefer_app_scene_over_lyrics {
        "true"
    } else {
        "false"
    });
    out.push_str(",\"scenes\":[");
    for (i, scene) in config.scenes.iter().enumerate() {
        if i > 0 {
            out.push(',');
        }
        out.push_str("{\"id\":");
        mini_json::push_json_string(&mut out, &scene.id);
        out.push_str(",\"name\":");
        mini_json::push_json_string(&mut out, &scene.name);
        out.push_str(",\"isBuiltIn\":");
        out.push_str(if scene.is_built_in { "true" } else { "false" });
        out.push_str(",\"autoSwitchEnabled\":");
        out.push_str(if scene.auto_switch_enabled {
            "true"
        } else {
            "false"
        });
        out.push_str(",\"autoMatchAppIds\":[");
        for (j, app_id) in scene.auto_match_app_ids.iter().enumerate() {
            if j > 0 {
                out.push(',');
            }
            mini_json::push_json_string(&mut out, app_id);
        }
        out.push_str("],\"autoMatchCategories\":[");
        for (j, cat) in scene.auto_match_categories.iter().enumerate() {
            if j > 0 {
                out.push(',');
            }
            out.push_str(&cat.to_string());
        }
        out.push_str("],\"slots\":[");
        for (j, slot) in scene.slots.iter().enumerate() {
            if j > 0 {
                out.push(',');
            }
            out.push_str("{\"id\":");
            mini_json::push_json_string(&mut out, &slot.id);
            out.push_str(",\"label\":");
            mini_json::push_json_string(&mut out, &slot.label);
            out.push_str(",\"icon\":");
            mini_json::push_json_string(&mut out, &slot.icon);
            out.push_str(",\"accentColor\":");
            mini_json::push_json_string(&mut out, &slot.accent_color);
            out.push_str(",\"actionType\":");
            mini_json::push_json_string(&mut out, &slot.action_type);
            out.push_str(",\"usePrimaryMod\":");
            out.push_str(if slot.use_primary_mod {
                "true"
            } else {
                "false"
            });
            out.push_str(",\"modMask\":");
            out.push_str(&slot.mod_mask.to_string());
            out.push_str(",\"hidUsage\":");
            out.push_str(&slot.hid_usage.to_string());
            // Omit winOverride entirely when None.
            if let Some(win) = slot.win_override {
                out.push_str(",\"winOverride\":{\"modMask\":");
                out.push_str(&win.mod_mask.to_string());
                out.push_str(",\"hidUsage\":");
                out.push_str(&win.hid_usage.to_string());
                out.push('}');
            }
            out.push_str(",\"systemActionKind\":");
            out.push_str(&slot.system_action_kind.to_string());
            out.push_str(",\"textSnippet\":");
            mini_json::push_json_string(&mut out, &slot.text_snippet);
            out.push_str(",\"autoPaste\":");
            out.push_str(if slot.auto_paste { "true" } else { "false" });
            out.push_str(",\"modifierUsage\":");
            out.push_str(&slot.modifier_usage.to_string());
            out.push('}');
        }
        out.push_str("]}");
    }
    out.push_str("]}");
    out
}

pub fn serialize_recent_apps(list: &[RecentAppRecord]) -> String {
    let mut out = String::with_capacity(512);
    out.push('[');
    let mut written = 0;
    for rec in list.iter().take(MAX_RECENT_APPS) {
        if rec.app_id.is_empty() {
            continue;
        }
        if written > 0 {
            out.push(',');
        }
        out.push_str("{\"hostOs\":");
        mini_json::push_json_string(&mut out, &rec.host_os);
        out.push_str(",\"appId\":");
        mini_json::push_json_string(&mut out, &rec.app_id);
        out.push_str(",\"appName\":");
        mini_json::push_json_string(&mut out, &rec.app_name);
        out.push_str(",\"appCategory\":");
        out.push_str(&rec.app_category.to_string());
        out.push_str(",\"lastSeenAt\":");
        out.push_str(&rec.last_seen_at.to_string());
        out.push('}');
        written += 1;
    }
    out.push(']');
    out
}

pub fn parse_config_json(json: &str) -> TouchBarConfig {
    if json.is_empty() {
        return create_default_config();
    }
    let Ok(root_val) = mini_json::parse(json) else {
        return create_default_config();
    };
    let Some(root) = root_val.as_object() else {
        return create_default_config();
    };
    let Some(raw_scenes) = root.get("scenes").and_then(JsonValue::as_array) else {
        return create_default_config();
    };
    let default_scene_id = mini_json::opt_str(root, "defaultSceneId", SCENE_ID_GENERAL);
    let pinned_scene_id = mini_json::opt_str(root, "pinnedSceneId", "");
    let prefer_over_lyrics = mini_json::opt_bool(root, "preferAppSceneOverLyrics", true);

    let mut scenes = Vec::new();
    for item in raw_scenes {
        if scenes.len() >= MAX_SCENES {
            break;
        }
        let Some(map) = item.as_object() else {
            continue;
        };
        let fallback_id = format!("scene_{}", scenes.len() + 1);
        let id = sanitize_id(mini_json::opt_str(map, "id", &fallback_id), "scene");
        let fallback_name = format!("场景 {}", scenes.len() + 1);
        let name = mini_json::opt_str(map, "name", &fallback_name);
        let is_built_in = mini_json::opt_bool(map, "isBuiltIn", false);
        let auto_switch = mini_json::opt_bool(map, "autoSwitchEnabled", true);

        let app_ids = map
            .get("autoMatchAppIds")
            .and_then(JsonValue::as_array)
            .map(|arr| {
                arr.iter()
                    .filter_map(JsonValue::as_str)
                    .map(str::to_owned)
                    .collect()
            })
            .unwrap_or_default();

        let cats = map
            .get("autoMatchCategories")
            .and_then(JsonValue::as_array)
            .map(|arr| arr.iter().filter_map(JsonValue::as_lenient_i32).collect())
            .unwrap_or_default();

        let mut slots = Vec::new();
        if let Some(raw_slots) = map.get("slots").and_then(JsonValue::as_array) {
            for s_val in raw_slots {
                if slots.len() >= MAX_SLOTS {
                    break;
                }
                let Some(sm) = s_val.as_object() else {
                    continue;
                };
                let fallback_slot_id = format!("{id}_slot_{}", slots.len() + 1);
                let win_override = sm
                    .get("winOverride")
                    .and_then(JsonValue::as_object)
                    .and_then(|wm| {
                        let w_usage = mini_json::opt_i32(wm, "hidUsage", 0);
                        if w_usage > 0 {
                            Some(WinOverride::new(
                                mini_json::opt_i32(wm, "modMask", 0),
                                w_usage,
                            ))
                        } else {
                            None
                        }
                    });
                slots.push(TouchBarSlot::new(
                    mini_json::opt_str(sm, "id", &fallback_slot_id),
                    mini_json::opt_str(sm, "label", "快捷"),
                    mini_json::opt_str(sm, "icon", ""),
                    mini_json::opt_str(sm, "accentColor", ACCENT_NEUTRAL),
                    mini_json::opt_str(sm, "actionType", ACTION_SHORTCUT),
                    mini_json::opt_bool(sm, "usePrimaryMod", false),
                    mini_json::opt_i32(sm, "modMask", 0),
                    mini_json::opt_i32(sm, "hidUsage", 0),
                    win_override,
                    mini_json::opt_i32(sm, "systemActionKind", TB_ACTION_TRIGGER_SCREENSHOT),
                    mini_json::opt_str(sm, "textSnippet", ""),
                    mini_json::opt_bool(sm, "autoPaste", false),
                    mini_json::opt_i32(sm, "modifierUsage", HID_KEY_LSHIFT),
                ));
            }
        }
        scenes.push(TouchBarScene::new(
            &id,
            name,
            is_built_in,
            auto_switch,
            app_ids,
            cats,
            slots,
        ));
    }

    if scenes.is_empty() {
        return create_default_config();
    }
    TouchBarConfig::new(
        default_scene_id,
        pinned_scene_id,
        prefer_over_lyrics,
        scenes,
    )
}

pub fn parse_recent_apps_json(json: &str) -> Vec<RecentAppRecord> {
    if json.is_empty() {
        return Vec::new();
    }
    let Ok(root_val) = mini_json::parse(json) else {
        return Vec::new();
    };
    let Some(arr) = root_val.as_array() else {
        return Vec::new();
    };
    let mut out = Vec::new();
    let mut seen = BTreeSet::new();
    for item in arr {
        if out.len() >= MAX_RECENT_APPS {
            break;
        }
        let Some(map) = item.as_object() else {
            continue;
        };
        let app_id = mini_json::opt_str(map, "appId", "").trim();
        if app_id.is_empty() {
            continue;
        }
        let host_os = normalize_host_os(mini_json::opt_str(map, "hostOs", "unknown"));
        let key = format!("{host_os}|{}", app_id.to_lowercase());
        if !seen.insert(key) {
            continue;
        }
        out.push(RecentAppRecord::new(
            host_os,
            app_id,
            mini_json::opt_str(map, "appName", app_id),
            mini_json::opt_i32(map, "appCategory", 0),
            mini_json::opt_i64(map, "lastSeenAt", 0),
        ));
    }
    out
}
