//! Unified Vibe Coding configuration model (v2 JSON schema) and companion pure
//! logic modules for Android and HarmonyOS clients.
//!
//! - v2 JSON schema: `version: 2`, `tail_hold_ms` (80..=500),
//!   `auto_send_delay_ms` (0..=1000), `repeat_count` (1..=3), `app_patterns`,
//!   `use_primary_mod`, `profile_locked`, Prompt UTF-8 byte limit `4000`.
//! - Backward-compatible parser reading both Android v1 (`activePresetId` /
//!   `slots` / `adaptPrimaryMod`) and HarmonyOS v1 (`dictationPresetId` /
//!   `actions` / `primaryUsage` / `modMask`) payloads.
//! - 6 dictation hotkey presets, 3 built-in editable 8-slot AI profiles.
//! - `ProfileAutoSwitcher` (350 ms debounce + `profile_locked`),
//!   `KeyComboEmitter` (explicit modifier frame ordering),
//!   `ScrollRailTracker`, `MicReadLoopPolicy`, and `PhoneActionDrawerState`.
//!
//! Note on preset resolution: follows Android `VibeCodingModel.java` (`doubao`
//! -> `HID_RALT` hold on macOS/Windows; `typeless` -> `HID_FN` macOS / `HID_RALT`
//! Windows), matching the preset subtitles.

use std::collections::BTreeMap;

use crate::mini_json::{self, JsonValue};
use crate::touch_bar_scenes::truncate_utf8_bytes;
pub use crate::vibe_ptt::{PttState, TriggerMode};

pub const STORAGE_KEY_CONFIG: &str = "deskMateVibeCodingConfigJson";
pub const SCHEMA_VERSION: i32 = 2;
pub const SLOTS_PER_PROFILE: usize = 8;
pub const MAX_PROFILES: usize = 10;
pub const AUTO_SWITCH_DEBOUNCE_MS: i64 = 350;

pub const MIN_TAIL_HOLD_MS: i32 = 80;
pub const MAX_TAIL_HOLD_MS: i32 = 500;
pub const DEFAULT_TAIL_HOLD_MS: i32 = 200;

pub const MIN_AUTO_SEND_DELAY_MS: i32 = 0;
pub const MAX_AUTO_SEND_DELAY_MS: i32 = 1000;
pub const DEFAULT_AUTO_SEND_DELAY_MS: i32 = 350;

pub const MIN_REPEAT_COUNT: i32 = 1;
pub const MAX_REPEAT_COUNT: i32 = 3;

pub const MAX_PROMPT_UTF8_BYTES: usize = 4000;

// Wire key flags & modifier bitmask.
pub const HID_FLAG_KEY_DOWN: i32 = 0x0001;
pub const HID_FLAG_RELEASE_ALL: i32 = 0x0008;
pub const MOD_SHIFT: i32 = 0x0010;
pub const MOD_CTRL: i32 = 0x0020;
pub const MOD_ALT: i32 = 0x0040;
pub const MOD_META: i32 = 0x0080;
pub const MOD_ALL: i32 = MOD_SHIFT | MOD_CTRL | MOD_ALT | MOD_META;

// USB HID Keyboard usage codes.
pub const HID_C: i32 = 0x06;
pub const HID_D: i32 = 0x07;
pub const HID_H: i32 = 0x0B;
pub const HID_I: i32 = 0x0C;
pub const HID_K: i32 = 0x0E;
pub const HID_L: i32 = 0x0F;
pub const HID_P: i32 = 0x13;
pub const HID_T: i32 = 0x17;
pub const HID_V: i32 = 0x19;
pub const HID_Z: i32 = 0x1D;
pub const HID_ENTER: i32 = 0x28;
pub const HID_ESC: i32 = 0x29;
pub const HID_BACKSPACE: i32 = 0x2A;
pub const HID_TAB: i32 = 0x2B;
pub const HID_SPACE: i32 = 0x2C;
pub const HID_GRAVE: i32 = 0x35;
pub const HID_RIGHT: i32 = 0x4F;
pub const HID_LEFT: i32 = 0x50;
pub const HID_DOWN: i32 = 0x51;
pub const HID_UP: i32 = 0x52;
pub const HID_F13: i32 = 0x68;
pub const HID_F20: i32 = 0x6F;
pub const HID_LCTRL: i32 = 0xE0;
pub const HID_LSHIFT: i32 = 0xE1;
pub const HID_LALT: i32 = 0xE2;
pub const HID_LMETA: i32 = 0xE3;
pub const HID_RCTRL: i32 = 0xE4;
pub const HID_RSHIFT: i32 = 0xE5;
pub const HID_RALT: i32 = 0xE6;
pub const HID_RMETA: i32 = 0xE7;
pub const HID_FN: i32 = 0xFF;

pub const PRESET_DOUBAO: &str = "doubao";
pub const PRESET_TYPELESS: &str = "typeless";
pub const PRESET_MACOS_DICTATION: &str = "macos_dictation";
pub const PRESET_WIN_VOICE: &str = "win_voice";
pub const PRESET_CLAUDE_VOICE: &str = "claude_voice";
pub const PRESET_CUSTOM: &str = "custom";

pub const PROFILE_CLI: &str = "cli_agent";
pub const PROFILE_IDE: &str = "ide_agent";
pub const PROFILE_SHELL: &str = "general_shell";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PromptValidationResult {
    Valid,
    Empty,
    TooLong,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum ActionType {
    #[default]
    HidCombo,
    PromptMacro,
}

impl ActionType {
    pub const fn wire_name(self) -> &'static str {
        match self {
            Self::HidCombo => "hid_combo",
            Self::PromptMacro => "prompt_macro",
        }
    }

    pub fn from_any_name(raw: &str) -> Self {
        let lower = raw.trim().to_lowercase();
        if lower == "prompt_macro" {
            Self::PromptMacro
        } else {
            Self::HidCombo
        }
    }
}

pub fn trigger_mode_wire_name(mode: TriggerMode) -> &'static str {
    match mode {
        TriggerMode::Hold => "hold",
        TriggerMode::TapToggle => "tap_toggle",
        TriggerMode::DoubleTapToggle => "double_tap_toggle",
    }
}

pub fn trigger_mode_label(mode: TriggerMode) -> &'static str {
    match mode {
        TriggerMode::Hold => "长按说话",
        TriggerMode::TapToggle => "单击开关",
        TriggerMode::DoubleTapToggle => "双击开关",
    }
}

pub fn parse_trigger_mode(raw: &str) -> TriggerMode {
    match raw.trim().to_lowercase().as_str() {
        "tap_toggle" => TriggerMode::TapToggle,
        "double_tap_toggle" => TriggerMode::DoubleTapToggle,
        _ => TriggerMode::Hold,
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct KeyOption {
    pub hid_usage: i32,
    pub label: &'static str,
}

pub const CUSTOM_KEY_OPTIONS: [KeyOption; 14] = [
    KeyOption {
        hid_usage: HID_FN,
        label: "Fn",
    },
    KeyOption {
        hid_usage: HID_RALT,
        label: "右 Option / Alt",
    },
    KeyOption {
        hid_usage: HID_RCTRL,
        label: "右 Ctrl",
    },
    KeyOption {
        hid_usage: HID_RMETA,
        label: "右 Cmd / Win",
    },
    KeyOption {
        hid_usage: HID_SPACE,
        label: "Space",
    },
    KeyOption {
        hid_usage: HID_H,
        label: "H",
    },
    KeyOption {
        hid_usage: HID_F13,
        label: "F13",
    },
    KeyOption {
        hid_usage: 0x69,
        label: "F14",
    },
    KeyOption {
        hid_usage: 0x6A,
        label: "F15",
    },
    KeyOption {
        hid_usage: 0x6B,
        label: "F16",
    },
    KeyOption {
        hid_usage: 0x6C,
        label: "F17",
    },
    KeyOption {
        hid_usage: 0x6D,
        label: "F18",
    },
    KeyOption {
        hid_usage: 0x6E,
        label: "F19",
    },
    KeyOption {
        hid_usage: HID_F20,
        label: "F20",
    },
];

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PresetInfo {
    pub id: &'static str,
    pub label: &'static str,
    pub subtitle: &'static str,
}

pub const DICTATION_PRESETS: [PresetInfo; 6] = [
    PresetInfo {
        id: PRESET_DOUBAO,
        label: "豆包输入法",
        subtitle: "右 Option / 右 Alt 长按",
    },
    PresetInfo {
        id: PRESET_TYPELESS,
        label: "Typeless / VoiceInk",
        subtitle: "Fn / 右 Alt 长按",
    },
    PresetInfo {
        id: PRESET_MACOS_DICTATION,
        label: "macOS 听写",
        subtitle: "双击 Fn 开关",
    },
    PresetInfo {
        id: PRESET_WIN_VOICE,
        label: "Windows Win+H",
        subtitle: "单击 Win+H 开关",
    },
    PresetInfo {
        id: PRESET_CLAUDE_VOICE,
        label: "Claude /voice",
        subtitle: "长按 Space",
    },
    PresetInfo {
        id: PRESET_CUSTOM,
        label: "自定义",
        subtitle: "自由按键与触发模式",
    },
];

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct HotkeyConfig {
    pub hid_usage: i32,
    pub modifiers: i32,
    pub trigger_mode: TriggerMode,
}

impl HotkeyConfig {
    pub fn new(hid_usage: i32, modifiers: i32, trigger_mode: TriggerMode) -> Self {
        Self {
            hid_usage: hid_usage.clamp(0, 0xFF),
            modifiers: modifiers & MOD_ALL,
            trigger_mode,
        }
    }

    pub fn display_label(&self, is_windows: bool) -> String {
        let mut out = String::new();
        if (self.modifiers & MOD_CTRL) != 0 {
            out.push_str(if is_windows { "Ctrl+" } else { "⌃" });
        }
        if (self.modifiers & MOD_ALT) != 0 {
            out.push_str(if is_windows { "Alt+" } else { "⌥" });
        }
        if (self.modifiers & MOD_SHIFT) != 0 {
            out.push_str(if is_windows { "Shift+" } else { "⇧" });
        }
        if (self.modifiers & MOD_META) != 0 {
            out.push_str(if is_windows { "Win+" } else { "⌘" });
        }
        out.push_str(&key_name(self.hid_usage, is_windows));
        out
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ActionSlot {
    pub id: String,
    pub label: String,
    pub action_type: ActionType,
    pub hid_usage: i32,
    pub modifiers: i32,
    pub use_primary_mod: bool,
    pub repeat_count: i32,
    pub prompt_text: String,
    pub auto_enter: bool,
}

impl ActionSlot {
    #[allow(clippy::too_many_arguments)]
    pub fn new(
        id: &str,
        label: &str,
        action_type: ActionType,
        hid_usage: i32,
        modifiers: i32,
        use_primary_mod: bool,
        repeat_count: i32,
        prompt_text: &str,
        auto_enter: bool,
    ) -> Self {
        Self {
            id: id.trim().to_owned(),
            label: label.to_owned(),
            action_type,
            hid_usage: hid_usage.clamp(0, 0xFF),
            modifiers: modifiers & MOD_ALL,
            use_primary_mod,
            repeat_count: clamp_repeat_count(repeat_count),
            prompt_text: truncate_utf8_bytes(prompt_text, MAX_PROMPT_UTF8_BYTES),
            auto_enter,
        }
    }

    pub fn shortcut(
        id: &str,
        label: &str,
        hid_usage: i32,
        modifiers: i32,
        use_primary_mod: bool,
    ) -> Self {
        Self::new(
            id,
            label,
            ActionType::HidCombo,
            hid_usage,
            modifiers,
            use_primary_mod,
            1,
            "",
            false,
        )
    }

    pub fn prompt(id: &str, label: &str, text: &str, auto_enter: bool) -> Self {
        Self::new(
            id,
            label,
            ActionType::PromptMacro,
            0,
            0,
            false,
            1,
            text,
            auto_enter,
        )
    }

    /// Resolves effective modifier mask for macOS vs Windows hosts.
    ///
    /// Supports both Android-style (`use_primary_mod = true`, `modifiers` carries
    /// `MOD_META` -> remapped to `MOD_CTRL` on Windows) and HarmonyOS-style
    /// (`use_primary_mod = true`, `modifiers = 0` -> adds `MOD_META` on macOS or
    /// `MOD_CTRL` on Windows).
    pub fn resolve_modifiers(&self, is_windows: bool) -> i32 {
        let mut mods = self.modifiers & MOD_ALL;
        if self.use_primary_mod {
            if (mods & (MOD_META | MOD_CTRL)) == 0 {
                mods |= if is_windows { MOD_CTRL } else { MOD_META };
            } else if is_windows && (mods & MOD_META) != 0 {
                mods = (mods & !MOD_META) | MOD_CTRL;
            }
        }
        mods
    }

    pub fn hint_label(&self, is_windows: bool) -> String {
        if self.action_type == ActionType::PromptMacro {
            return if self.auto_enter {
                "文本 + ↵".to_owned()
            } else {
                "文本".to_owned()
            };
        }
        let mods = self.resolve_modifiers(is_windows);
        let mut out = String::new();
        if (mods & MOD_CTRL) != 0 {
            out.push_str(if is_windows { "Ctrl+" } else { "⌃" });
        }
        if (mods & MOD_ALT) != 0 {
            out.push_str(if is_windows { "Alt+" } else { "⌥" });
        }
        if (mods & MOD_SHIFT) != 0 {
            out.push_str(if is_windows { "Shift+" } else { "⇧" });
        }
        if (mods & MOD_META) != 0 {
            out.push_str(if is_windows { "Win+" } else { "⌘" });
        }
        out.push_str(&key_name(self.hid_usage, is_windows));
        if self.repeat_count >= 2 {
            out.push_str(&format!(" ×{}", self.repeat_count));
        }
        out
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ActionProfile {
    pub id: String,
    pub name: String,
    pub short_name: String,
    pub built_in: bool,
    pub app_patterns: Vec<String>,
    pub slots: Vec<ActionSlot>,
}

impl ActionProfile {
    pub fn new(
        id: &str,
        name: &str,
        short_name: &str,
        built_in: bool,
        app_patterns: Vec<String>,
        raw_slots: Vec<ActionSlot>,
    ) -> Self {
        let mut slots: Vec<ActionSlot> = raw_slots.into_iter().take(SLOTS_PER_PROFILE).collect();
        while slots.len() < SLOTS_PER_PROFILE {
            let idx = slots.len() + 1;
            slots.push(ActionSlot::shortcut(
                &format!("{id}_slot_{idx}"),
                &format!("动作 {idx}"),
                HID_ESC,
                0,
                false,
            ));
        }
        let clean_name = name.trim();
        let clean_short = short_name.trim();
        let norm_patterns: Vec<String> = app_patterns
            .into_iter()
            .filter_map(|p| {
                let t = p.trim().to_lowercase();
                if t.is_empty() {
                    None
                } else {
                    Some(t.chars().take(48).collect())
                }
            })
            .collect();
        Self {
            id: id.trim().to_owned(),
            name: if clean_name.is_empty() {
                id.trim().to_owned()
            } else {
                clean_name.to_owned()
            },
            short_name: if clean_short.is_empty() {
                clean_name.chars().take(10).collect()
            } else {
                clean_short.to_owned()
            },
            built_in,
            app_patterns: norm_patterns,
            slots,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct VibeSettings {
    pub version: i32,
    pub phone_mic_enabled: bool,
    pub active_preset_id: String,
    pub custom_hotkey: HotkeyConfig,
    pub active_profile_id: String,
    pub profile_locked: bool,
    pub auto_switch_profile: bool,
    pub tail_hold_ms: i32,
    pub auto_send_delay_ms: i32,
    pub cancel_sends_esc: bool,
    pub profiles: Vec<ActionProfile>,
}

impl Default for VibeSettings {
    fn default() -> Self {
        Self::defaults()
    }
}

impl VibeSettings {
    pub fn defaults() -> Self {
        Self {
            version: SCHEMA_VERSION,
            phone_mic_enabled: true,
            active_preset_id: PRESET_DOUBAO.to_owned(),
            custom_hotkey: HotkeyConfig::new(HID_RALT, 0, TriggerMode::Hold),
            active_profile_id: PROFILE_CLI.to_owned(),
            profile_locked: false,
            auto_switch_profile: true,
            tail_hold_ms: DEFAULT_TAIL_HOLD_MS,
            auto_send_delay_ms: DEFAULT_AUTO_SEND_DELAY_MS,
            cancel_sends_esc: true,
            profiles: create_default_profiles(),
        }
    }

    pub fn find_profile(&self, profile_id: &str) -> Option<&ActionProfile> {
        self.profiles.iter().find(|p| p.id == profile_id)
    }

    pub fn find_profile_mut(&mut self, profile_id: &str) -> Option<&mut ActionProfile> {
        self.profiles.iter_mut().find(|p| p.id == profile_id)
    }

    pub fn active_profile(&self) -> &ActionProfile {
        self.find_profile(&self.active_profile_id)
            .unwrap_or(&self.profiles[0])
    }

    pub fn reset_profile_to_default(&mut self, profile_id: &str) {
        if let Some(fresh) = create_default_profiles()
            .into_iter()
            .find(|p| p.id == profile_id)
        {
            if let Some(existing) = self.profiles.iter_mut().find(|p| p.id == profile_id) {
                *existing = fresh;
            } else {
                self.profiles.push(fresh);
            }
        }
    }

    pub fn resolve_effective_hotkey(&self, is_windows_host: bool) -> HotkeyConfig {
        resolve_effective_hotkey(
            &self.active_preset_id,
            Some(self.custom_hotkey),
            is_windows_host,
        )
    }

    pub fn normalize(&mut self) {
        self.version = SCHEMA_VERSION;
        self.active_preset_id = normalize_preset_id(&self.active_preset_id).to_owned();
        self.tail_hold_ms = clamp_tail_hold_ms(self.tail_hold_ms);
        self.auto_send_delay_ms = clamp_auto_send_delay_ms(self.auto_send_delay_ms);
        self.custom_hotkey = HotkeyConfig::new(
            self.custom_hotkey.hid_usage,
            self.custom_hotkey.modifiers,
            self.custom_hotkey.trigger_mode,
        );
        if self.profiles.is_empty() {
            self.profiles = create_default_profiles();
        } else {
            for def in create_default_profiles() {
                if !self.profiles.iter().any(|p| p.id == def.id) {
                    self.profiles.push(def);
                }
            }
        }
        if self.find_profile(&self.active_profile_id).is_none() {
            self.active_profile_id = PROFILE_CLI.to_owned();
        }
    }
}

// =========================================================================
// Clamping, Validation & Hotkey Helpers
// =========================================================================

#[inline]
pub fn clamp_tail_hold_ms(ms: i32) -> i32 {
    ms.clamp(MIN_TAIL_HOLD_MS, MAX_TAIL_HOLD_MS)
}

#[inline]
pub fn clamp_auto_send_delay_ms(ms: i32) -> i32 {
    ms.clamp(MIN_AUTO_SEND_DELAY_MS, MAX_AUTO_SEND_DELAY_MS)
}

#[inline]
pub fn clamp_repeat_count(count: i32) -> i32 {
    count.clamp(MIN_REPEAT_COUNT, MAX_REPEAT_COUNT)
}

pub fn is_windows_host(host_os: &str) -> bool {
    host_os.trim().to_lowercase().starts_with("win")
}

#[inline]
pub fn utf8_byte_length(text: &str) -> usize {
    text.len()
}

pub fn validate_prompt_text(text: &str) -> PromptValidationResult {
    if text.trim().is_empty() {
        return PromptValidationResult::Empty;
    }
    if text.len() > MAX_PROMPT_UTF8_BYTES {
        return PromptValidationResult::TooLong;
    }
    PromptValidationResult::Valid
}

pub fn prompt_validation_error(text: &str) -> Option<String> {
    match validate_prompt_text(text) {
        PromptValidationResult::Valid => None,
        PromptValidationResult::Empty => Some("请输入要发送的 Prompt 文本".to_owned()),
        PromptValidationResult::TooLong => Some(format!(
            "UTF-8 字节数超过上限 {MAX_PROMPT_UTF8_BYTES} 字节（当前 {} 字节）",
            text.len()
        )),
    }
}

pub fn should_use_phone_mic(
    phone_mic_enabled: bool,
    mic_permission_granted: bool,
    mic_driver_unavailable: bool,
    mic_standby_active: bool,
) -> bool {
    phone_mic_enabled && mic_permission_granted && !mic_driver_unavailable && mic_standby_active
}

#[allow(clippy::too_many_arguments)]
pub fn should_restore_vibe_mic_standby(
    activity_resumed: bool,
    on_keyboard_page: bool,
    vibe_active: bool,
    phone_mic_enabled: bool,
    transport_connected: bool,
    session_streaming: bool,
    mic_driver_unavailable: bool,
    mic_standby_active: bool,
    mic_start_failed: bool,
) -> bool {
    activity_resumed
        && on_keyboard_page
        && vibe_active
        && phone_mic_enabled
        && transport_connected
        && session_streaming
        && !mic_driver_unavailable
        && !mic_standby_active
        && !mic_start_failed
}

#[inline]
pub fn should_lock_vibe_trackpad(state: PttState) -> bool {
    state == PttState::Holding
}

pub fn normalize_preset_id(preset_id: &str) -> &'static str {
    for info in &DICTATION_PRESETS {
        if info.id == preset_id {
            return info.id;
        }
    }
    PRESET_DOUBAO
}

pub fn preset_info(preset_id: &str) -> PresetInfo {
    let norm = normalize_preset_id(preset_id);
    for info in DICTATION_PRESETS {
        if info.id == norm {
            return info;
        }
    }
    DICTATION_PRESETS[0]
}

pub fn resolve_effective_hotkey(
    preset_id: &str,
    custom_hotkey: Option<HotkeyConfig>,
    is_windows_host: bool,
) -> HotkeyConfig {
    match normalize_preset_id(preset_id) {
        PRESET_DOUBAO => HotkeyConfig::new(HID_RALT, 0, TriggerMode::Hold),
        PRESET_TYPELESS => HotkeyConfig::new(
            if is_windows_host { HID_RALT } else { HID_FN },
            0,
            TriggerMode::Hold,
        ),
        PRESET_MACOS_DICTATION => HotkeyConfig::new(HID_FN, 0, TriggerMode::DoubleTapToggle),
        PRESET_WIN_VOICE => HotkeyConfig::new(HID_H, MOD_META, TriggerMode::TapToggle),
        PRESET_CLAUDE_VOICE => HotkeyConfig::new(HID_SPACE, 0, TriggerMode::Hold),
        _ => custom_hotkey.unwrap_or_else(|| HotkeyConfig::new(HID_RALT, 0, TriggerMode::Hold)),
    }
}

pub fn key_name(hid_usage: i32, is_windows: bool) -> String {
    match hid_usage {
        HID_FN => "Fn".to_owned(),
        HID_RALT => {
            if is_windows {
                "右 Alt".to_owned()
            } else {
                "右 ⌥".to_owned()
            }
        }
        HID_RCTRL => "右 Ctrl".to_owned(),
        HID_RMETA => {
            if is_windows {
                "右 Win".to_owned()
            } else {
                "右 ⌘".to_owned()
            }
        }
        HID_SPACE => "Space".to_owned(),
        HID_ENTER => "↵".to_owned(),
        HID_ESC => "Esc".to_owned(),
        HID_BACKSPACE => "⌫".to_owned(),
        HID_TAB => "Tab".to_owned(),
        HID_GRAVE => "`".to_owned(),
        HID_UP => "↑".to_owned(),
        HID_DOWN => "↓".to_owned(),
        HID_LEFT => "←".to_owned(),
        HID_RIGHT => "→".to_owned(),
        HID_F13..=HID_F20 => format!("F{}", 13 + (hid_usage - HID_F13)),
        0x3A..=0x45 => format!("F{}", 1 + (hid_usage - 0x3A)),
        0x04..=0x1D => char::from_u32(('A' as u32) + (hid_usage - 0x04) as u32)
            .map_or_else(|| format!("0x{hid_usage:02X}"), String::from),
        _ => format!("0x{hid_usage:02X}"),
    }
}

pub fn modifier_bit_for_hid(hid_usage: i32) -> i32 {
    match hid_usage {
        HID_LCTRL | HID_RCTRL => MOD_CTRL,
        HID_LSHIFT | HID_RSHIFT => MOD_SHIFT,
        HID_LALT | HID_RALT => MOD_ALT,
        HID_LMETA | HID_RMETA => MOD_META,
        _ => 0,
    }
}

pub fn map_foreground_app_to_profile_id(foreground_app_id: &str) -> Option<&'static str> {
    let lower = foreground_app_id.trim().to_lowercase();
    if lower.is_empty() {
        return None;
    }

    const CLI_TOKENS: &[&str] = &[
        "terminal",
        "iterm",
        "warp",
        "ghostty",
        "wezterm",
        "alacritty",
        "kitty",
        "powershell",
        "pwsh",
        "conemu",
        "wt.exe",
        "hyper",
        "tabby",
        "tmux",
    ];
    if lower == "cmd" || lower == "cmd.exe" || CLI_TOKENS.iter().any(|t| lower.contains(t)) {
        return Some(PROFILE_CLI);
    }

    const IDE_TOKENS: &[&str] = &[
        "cursor",
        "vscode",
        "visual studio code",
        "code.exe",
        "windsurf",
        "zed",
        "xcode",
        "jetbrains",
        "intellij",
        "webstorm",
        "pycharm",
        "goland",
        "clion",
        "rider",
        "android studio",
        "androidstudio",
        "trae",
        "antigravity",
        "deveco",
        "orca",
    ];
    if lower == "code"
        || lower.ends_with(".code")
        || lower.ends_with(".code.exe")
        || IDE_TOKENS.iter().any(|t| lower.contains(t))
    {
        return Some(PROFILE_IDE);
    }

    None
}

pub fn resolve_profile_for_app<'a>(
    settings: &'a VibeSettings,
    foreground_app_id: &str,
    foreground_app_name: &str,
) -> &'a ActionProfile {
    let haystack = format!("{foreground_app_id} {foreground_app_name}")
        .trim()
        .to_lowercase();
    if !haystack.is_empty() {
        for profile in &settings.profiles {
            if profile
                .app_patterns
                .iter()
                .any(|p| !p.is_empty() && haystack.contains(p.as_str()))
            {
                return profile;
            }
        }
    }
    settings
        .find_profile(PROFILE_SHELL)
        .unwrap_or_else(|| settings.active_profile())
}

pub fn create_default_profiles() -> Vec<ActionProfile> {
    let cli_patterns: Vec<String> = [
        "terminal",
        "iterm",
        "warp",
        "ghostty",
        "alacritty",
        "kitty",
        "wezterm",
        "wt",
        "windowsterminal",
        "powershell",
        "cmd",
        "claude",
        "codex",
    ]
    .iter()
    .map(|&s| s.to_owned())
    .collect();

    let ide_patterns: Vec<String> = [
        "cursor",
        "code",
        "vscode",
        "antigravity",
        "orca",
        "zed",
        "windsurf",
        "idea",
        "xcode",
        "deveco",
    ]
    .iter()
    .map(|&s| s.to_owned())
    .collect();

    vec![
        ActionProfile::new(
            PROFILE_CLI,
            "CLI Agent",
            "CLI Agent",
            true,
            cli_patterns,
            vec![
                ActionSlot::shortcut("cli_mode", "切换模式", HID_TAB, MOD_SHIFT, false),
                ActionSlot::prompt("cli_cont", "继续执行", "继续", true),
                ActionSlot::prompt("cli_clear", "清空会话", "/clear", true),
                ActionSlot::prompt("cli_compact", "压缩上下文", "/compact", true),
                ActionSlot::shortcut("cli_stop", "停止", HID_C, MOD_CTRL, false),
                ActionSlot::prompt("cli_diff", "查看差异", "git diff", true),
                ActionSlot::prompt("cli_test", "跑测试", "运行测试并汇报失败原因", true),
                ActionSlot::shortcut("cli_undo", "撤销", HID_ESC, 0, false),
            ],
        ),
        ActionProfile::new(
            PROFILE_IDE,
            "IDE Agent",
            "IDE Agent",
            true,
            ide_patterns,
            vec![
                ActionSlot::shortcut("ide_inline", "内联编辑", HID_K, MOD_META, true),
                ActionSlot::shortcut("ide_chat", "对话面板", HID_L, MOD_META, true),
                ActionSlot::shortcut("ide_agent", "Agent", HID_I, MOD_META, true),
                ActionSlot::shortcut("ide_accept", "接受", HID_ENTER, MOD_META, true),
                ActionSlot::shortcut("ide_undo", "撤销", HID_Z, MOD_META, true),
                ActionSlot::shortcut("ide_cmd", "命令面板", HID_P, MOD_META | MOD_SHIFT, true),
                ActionSlot::shortcut("ide_term", "终端", HID_GRAVE, MOD_CTRL, false),
                ActionSlot::prompt(
                    "ide_review",
                    "审查改动",
                    "审查当前未提交改动并指出风险",
                    true,
                ),
            ],
        ),
        ActionProfile::new(
            PROFILE_SHELL,
            "通用终端",
            "通用终端",
            true,
            Vec::new(),
            vec![
                ActionSlot::shortcut("sh_ctrl_c", "中断", HID_C, MOD_CTRL, false),
                ActionSlot::shortcut("sh_clear", "清屏", HID_L, MOD_CTRL, false),
                ActionSlot::shortcut("sh_up", "上条", HID_UP, 0, false),
                ActionSlot::shortcut("sh_tab", "补全", HID_TAB, 0, false),
                ActionSlot::prompt("sh_status", "git status", "git status", true),
                ActionSlot::prompt("sh_diff", "git diff", "git diff", true),
                ActionSlot::shortcut("sh_exit", "退出", HID_D, MOD_CTRL, false),
                ActionSlot::shortcut("sh_new_tab", "新标签", HID_T, MOD_META, true),
            ],
        ),
    ]
}

// =========================================================================
// 350 ms Debounced Profile Auto-Switcher
// =========================================================================

#[derive(Debug, Clone, Default)]
pub struct ProfileAutoSwitcher {
    pending_profile_id: Option<String>,
    pending_since_ms: Option<i64>,
}

impl ProfileAutoSwitcher {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn reset(&mut self) {
        self.pending_profile_id = None;
        self.pending_since_ms = None;
    }

    pub fn update(
        &mut self,
        foreground_app_id: &str,
        settings: &VibeSettings,
        now_ms: i64,
    ) -> Option<String> {
        if !settings.auto_switch_profile || settings.profile_locked {
            self.reset();
            return None;
        }
        let Some(mapped) = map_foreground_app_to_profile_id(foreground_app_id) else {
            self.reset();
            return None;
        };
        if mapped == settings.active_profile_id {
            self.reset();
            return None;
        }
        if self.pending_profile_id.as_deref() != Some(mapped) {
            self.pending_profile_id = Some(mapped.to_owned());
            self.pending_since_ms = Some(now_ms);
            return None;
        }
        let since = self.pending_since_ms.unwrap_or(now_ms);
        if now_ms < since {
            self.pending_since_ms = Some(now_ms);
            return None;
        }
        if now_ms - since >= AUTO_SWITCH_DEBOUNCE_MS {
            self.reset();
            return Some(mapped.to_owned());
        }
        None
    }
}

// =========================================================================
// Explicit Modifier KeyComboEmitter (Sans-IO)
// =========================================================================

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct KeyEvent {
    pub hid_usage: i32,
    pub flags: i32,
}

const MOD_ORDER: [(i32, i32); 4] = [
    (MOD_CTRL, HID_LCTRL),
    (MOD_ALT, HID_LALT),
    (MOD_SHIFT, HID_LSHIFT),
    (MOD_META, HID_LMETA),
];

#[derive(Debug, Clone, Default)]
pub struct KeyComboEmitter {
    held_mods: Vec<(i32, i32)>, // (usage, bit)
    held_primary_mod_mask: i32,
}

impl KeyComboEmitter {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn active_modifier_mask(&self) -> i32 {
        let mut mask = self.held_primary_mod_mask;
        for &(_, bit) in &self.held_mods {
            mask |= bit;
        }
        mask & MOD_ALL
    }

    pub fn emit_tap(
        &self,
        hid_usage: i32,
        modifiers: i32,
        already_held_mod_mask: i32,
    ) -> Vec<KeyEvent> {
        if hid_usage == 0 {
            return Vec::new();
        }
        let base_held = (already_held_mod_mask | self.active_modifier_mask()) & MOD_ALL;
        let primary_mod_bit = modifier_bit_for_hid(hid_usage);
        let needed = modifiers & MOD_ALL;

        let mut to_press = Vec::with_capacity(4);
        for &(bit, usage) in &MOD_ORDER {
            if (needed & bit) != 0 && (base_held & bit) == 0 && bit != primary_mod_bit {
                to_press.push((usage, bit));
            }
        }

        let mut events = Vec::with_capacity(to_press.len() * 2 + 2);
        let mut running_mask = base_held;
        for &(usage, bit) in &to_press {
            running_mask |= bit;
            events.push(KeyEvent {
                hid_usage: usage,
                flags: running_mask | HID_FLAG_KEY_DOWN,
            });
        }
        events.push(KeyEvent {
            hid_usage,
            flags: running_mask | HID_FLAG_KEY_DOWN,
        });
        events.push(KeyEvent {
            hid_usage,
            flags: running_mask,
        });
        for &(_, bit) in to_press.iter().rev() {
            let usage = MOD_ORDER
                .iter()
                .find(|&&(b, _)| b == bit)
                .map_or(0, |&(_, u)| u);
            running_mask &= !bit;
            events.push(KeyEvent {
                hid_usage: usage,
                flags: running_mask,
            });
        }
        events
    }

    pub fn emit_key_down(
        &mut self,
        hid_usage: i32,
        modifiers: i32,
        already_held_mod_mask: i32,
    ) -> Vec<KeyEvent> {
        if hid_usage == 0 {
            return Vec::new();
        }
        let base_held = (already_held_mod_mask | self.active_modifier_mask()) & MOD_ALL;
        let primary_mod_bit = modifier_bit_for_hid(hid_usage);
        let needed = modifiers & MOD_ALL;

        let mut events = Vec::with_capacity(5);
        let mut running_mask = base_held;
        for &(bit, usage) in &MOD_ORDER {
            if (needed & bit) != 0 && (base_held & bit) == 0 && bit != primary_mod_bit {
                running_mask |= bit;
                if self.held_mods.len() < 4 {
                    self.held_mods.push((usage, bit));
                }
                events.push(KeyEvent {
                    hid_usage: usage,
                    flags: running_mask | HID_FLAG_KEY_DOWN,
                });
            }
        }
        events.push(KeyEvent {
            hid_usage,
            flags: running_mask | HID_FLAG_KEY_DOWN,
        });
        if primary_mod_bit != 0 {
            self.held_primary_mod_mask |= primary_mod_bit;
        }
        events
    }

    pub fn emit_key_up(
        &mut self,
        hid_usage: i32,
        _modifiers: i32,
        already_held_mod_mask: i32,
    ) -> Vec<KeyEvent> {
        if hid_usage == 0 {
            return Vec::new();
        }
        let primary_mod_bit = modifier_bit_for_hid(hid_usage);
        if primary_mod_bit != 0 {
            self.held_primary_mod_mask &= !primary_mod_bit;
        }
        let mut running_mask = (already_held_mod_mask | self.active_modifier_mask()) & MOD_ALL;
        let mut events = Vec::with_capacity(self.held_mods.len() + 1);
        events.push(KeyEvent {
            hid_usage,
            flags: running_mask,
        });
        while let Some((usage, bit)) = self.held_mods.pop() {
            running_mask &= !bit;
            events.push(KeyEvent {
                hid_usage: usage,
                flags: running_mask,
            });
        }
        events
    }

    pub fn emit_release_all(&mut self) -> Vec<KeyEvent> {
        self.held_mods.clear();
        self.held_primary_mod_mask = 0;
        vec![KeyEvent {
            hid_usage: 0,
            flags: HID_FLAG_RELEASE_ALL,
        }]
    }
}

// =========================================================================
// ScrollRailTracker (Sans-IO)
// =========================================================================

pub const TP_KIND_DOWN: i32 = 1;
pub const TP_KIND_MOVE: i32 = 2;
pub const TP_KIND_UP: i32 = 3;
pub const TP_KIND_CANCEL: i32 = 4;
pub const TP_FLAG_MULTI_TOUCH: i32 = 0x0002;
pub const TP_FLAG_FRAME_COMMIT: i32 = 0x0004;
pub const TP_FLAG_SURFACE: i32 = 0x0008;
pub const TP_FLAG_COUNT_SHIFT: i32 = 8;
pub const SCROLL_RAIL_POINTER_A: i32 = 90;
pub const SCROLL_RAIL_POINTER_B: i32 = 91;

#[derive(Debug, Clone, Copy, PartialEq)]
pub struct TrackpadEvent {
    pub kind: i32,
    pub pointer_id: i32,
    pub flags: i32,
    pub x: f32,
    pub y: f32,
    pub scroll_wire: i32,
}

#[derive(Debug, Clone)]
pub struct ScrollRailTracker {
    engage_threshold_px: f32,
    span_px: f32,
    tracking: bool,
    engaged: bool,
    start_y: f32,
    last_y: f32,
    virtual_y: f32,
}

impl ScrollRailTracker {
    pub fn new(engage_threshold_px: f32, span_px: f32) -> Self {
        Self {
            engage_threshold_px: engage_threshold_px.max(1.0),
            span_px: span_px.max(1.0),
            tracking: false,
            engaged: false,
            start_y: 0.0,
            last_y: 0.0,
            virtual_y: 0.5,
        }
    }

    #[inline]
    pub fn is_engaged(&self) -> bool {
        self.engaged
    }

    pub fn on_down(&mut self, y: f32) {
        self.tracking = true;
        self.engaged = false;
        self.start_y = y;
        self.last_y = y;
        self.virtual_y = 0.5;
    }

    pub fn on_move(&mut self, y: f32, scroll_wire: i32) -> Vec<TrackpadEvent> {
        if !self.tracking {
            return Vec::new();
        }
        let mut events = Vec::new();
        if !self.engaged {
            if (y - self.start_y).abs() < self.engage_threshold_px {
                return events;
            }
            self.engaged = true;
            self.last_y = y;
            Self::push_two_finger(&mut events, TP_KIND_DOWN, 2, 0.5, scroll_wire);
            self.virtual_y = (0.5 + (y - self.start_y) / self.span_px * 0.45).clamp(0.05, 0.95);
            Self::push_two_finger(&mut events, TP_KIND_MOVE, 2, self.virtual_y, scroll_wire);
            return events;
        }
        let dy = y - self.last_y;
        self.last_y = y;
        self.virtual_y += dy / self.span_px * 0.45;
        if self.virtual_y < 0.08 || self.virtual_y > 0.92 {
            let clamped = self.virtual_y.clamp(0.05, 0.95);
            Self::push_two_finger_lift(&mut events, TP_KIND_UP, clamped, scroll_wire);
            self.virtual_y = 0.5;
            Self::push_two_finger(&mut events, TP_KIND_DOWN, 2, self.virtual_y, scroll_wire);
        } else {
            Self::push_two_finger(&mut events, TP_KIND_MOVE, 2, self.virtual_y, scroll_wire);
        }
        events
    }

    pub fn on_up(&mut self, scroll_wire: i32) -> Vec<TrackpadEvent> {
        if !self.tracking {
            return Vec::new();
        }
        let was_engaged = self.engaged;
        self.tracking = false;
        self.engaged = false;
        let mut events = Vec::new();
        if was_engaged {
            Self::push_two_finger_lift(
                &mut events,
                TP_KIND_UP,
                self.virtual_y.clamp(0.05, 0.95),
                scroll_wire,
            );
        }
        events
    }

    pub fn on_cancel(&mut self, scroll_wire: i32) -> Vec<TrackpadEvent> {
        if !self.tracking {
            return Vec::new();
        }
        let was_engaged = self.engaged;
        self.tracking = false;
        self.engaged = false;
        let mut events = Vec::new();
        if was_engaged {
            Self::push_two_finger_lift(
                &mut events,
                TP_KIND_CANCEL,
                self.virtual_y.clamp(0.05, 0.95),
                scroll_wire,
            );
        }
        events
    }

    fn push_two_finger(
        out: &mut Vec<TrackpadEvent>,
        kind: i32,
        count: i32,
        y: f32,
        scroll_wire: i32,
    ) {
        let base = TP_FLAG_SURFACE | TP_FLAG_MULTI_TOUCH | (count << TP_FLAG_COUNT_SHIFT);
        out.push(TrackpadEvent {
            kind,
            pointer_id: SCROLL_RAIL_POINTER_A,
            flags: base,
            x: 0.45,
            y,
            scroll_wire,
        });
        out.push(TrackpadEvent {
            kind,
            pointer_id: SCROLL_RAIL_POINTER_B,
            flags: base | TP_FLAG_FRAME_COMMIT,
            x: 0.55,
            y,
            scroll_wire,
        });
    }

    fn push_two_finger_lift(out: &mut Vec<TrackpadEvent>, kind: i32, y: f32, scroll_wire: i32) {
        let base = TP_FLAG_SURFACE | TP_FLAG_MULTI_TOUCH;
        out.push(TrackpadEvent {
            kind,
            pointer_id: SCROLL_RAIL_POINTER_A,
            flags: base | (1 << TP_FLAG_COUNT_SHIFT),
            x: 0.45,
            y,
            scroll_wire,
        });
        out.push(TrackpadEvent {
            kind,
            pointer_id: SCROLL_RAIL_POINTER_B,
            flags: base | TP_FLAG_FRAME_COMMIT,
            x: 0.55,
            y,
            scroll_wire,
        });
    }
}

// =========================================================================
// MicReadLoopPolicy
// =========================================================================

pub const MAX_CONSECUTIVE_ZERO_READS: usize = 50;
pub const ZERO_READ_BACKOFF_MS: i64 = 5;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum MicReadExitReason {
    Stopped,
    ReadError(i32),
    ZeroReadTimeout,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum MicReadDecision {
    Continue,
    Backoff { delay_ms: i64 },
    Exit(MicReadExitReason),
}

#[derive(Debug, Clone, Default)]
pub struct MicReadLoopPolicy {
    consecutive_zeros: usize,
}

impl MicReadLoopPolicy {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn reset(&mut self) {
        self.consecutive_zeros = 0;
    }

    #[inline]
    pub fn consecutive_zeros(&self) -> usize {
        self.consecutive_zeros
    }

    pub fn evaluate_read(&mut self, bytes_read: i32) -> MicReadDecision {
        if bytes_read < 0 {
            return MicReadDecision::Exit(MicReadExitReason::ReadError(bytes_read));
        }
        if bytes_read == 0 {
            self.consecutive_zeros += 1;
            if self.consecutive_zeros >= MAX_CONSECUTIVE_ZERO_READS {
                return MicReadDecision::Exit(MicReadExitReason::ZeroReadTimeout);
            }
            return MicReadDecision::Backoff {
                delay_ms: ZERO_READ_BACKOFF_MS,
            };
        }
        self.consecutive_zeros = 0;
        MicReadDecision::Continue
    }
}

// =========================================================================
// PhoneActionDrawerState
// =========================================================================

#[derive(Debug, Clone, Default)]
pub struct PhoneActionDrawerState {
    expanded: bool,
}

impl PhoneActionDrawerState {
    pub fn new() -> Self {
        Self::default()
    }

    #[inline]
    pub fn is_expanded(&self) -> bool {
        self.expanded
    }

    pub fn toggle(&mut self) -> bool {
        self.expanded = !self.expanded;
        self.expanded
    }

    pub fn set_expanded(&mut self, next: bool) -> bool {
        self.expanded = next;
        self.expanded
    }

    pub fn on_action_triggered(&mut self) -> bool {
        if !self.expanded {
            return false;
        }
        self.expanded = false;
        true
    }

    pub fn reset(&mut self) -> bool {
        if !self.expanded {
            return false;
        }
        self.expanded = false;
        true
    }
}

// =========================================================================
// Unified v2 JSON Serialization & v1 Migration Parser
// =========================================================================

pub fn serialize_settings(settings: &VibeSettings) -> String {
    let mut s = settings.clone();
    s.normalize();
    let mut out = String::with_capacity(1536);
    out.push_str("{\"version\":");
    out.push_str(&SCHEMA_VERSION.to_string());
    out.push_str(",\"phoneMicEnabled\":");
    out.push_str(if s.phone_mic_enabled { "true" } else { "false" });
    out.push_str(",\"activePresetId\":");
    mini_json::push_json_string(&mut out, &s.active_preset_id);
    out.push_str(",\"customHotkey\":{\"hidUsage\":");
    out.push_str(&s.custom_hotkey.hid_usage.to_string());
    out.push_str(",\"modifiers\":");
    out.push_str(&s.custom_hotkey.modifiers.to_string());
    out.push_str(",\"triggerMode\":");
    mini_json::push_json_string(
        &mut out,
        trigger_mode_wire_name(s.custom_hotkey.trigger_mode),
    );
    out.push_str("},\"activeProfileId\":");
    mini_json::push_json_string(&mut out, &s.active_profile_id);
    out.push_str(",\"profileLocked\":");
    out.push_str(if s.profile_locked { "true" } else { "false" });
    out.push_str(",\"autoSwitchProfile\":");
    out.push_str(if s.auto_switch_profile {
        "true"
    } else {
        "false"
    });
    out.push_str(",\"tailHoldMs\":");
    out.push_str(&s.tail_hold_ms.to_string());
    out.push_str(",\"autoSendDelayMs\":");
    out.push_str(&s.auto_send_delay_ms.to_string());
    out.push_str(",\"cancelSendsEsc\":");
    out.push_str(if s.cancel_sends_esc { "true" } else { "false" });
    out.push_str(",\"profiles\":[");
    for (i, p) in s.profiles.iter().enumerate() {
        if i > 0 {
            out.push(',');
        }
        out.push_str("{\"id\":");
        mini_json::push_json_string(&mut out, &p.id);
        out.push_str(",\"name\":");
        mini_json::push_json_string(&mut out, &p.name);
        out.push_str(",\"shortName\":");
        mini_json::push_json_string(&mut out, &p.short_name);
        out.push_str(",\"builtIn\":");
        out.push_str(if p.built_in { "true" } else { "false" });
        out.push_str(",\"appPatterns\":[");
        for (j, pat) in p.app_patterns.iter().enumerate() {
            if j > 0 {
                out.push(',');
            }
            mini_json::push_json_string(&mut out, pat);
        }
        out.push_str("],\"slots\":[");
        for (j, slot) in p.slots.iter().enumerate() {
            if j > 0 {
                out.push(',');
            }
            out.push_str("{\"id\":");
            mini_json::push_json_string(&mut out, &slot.id);
            out.push_str(",\"label\":");
            mini_json::push_json_string(&mut out, &slot.label);
            out.push_str(",\"type\":");
            mini_json::push_json_string(&mut out, slot.action_type.wire_name());
            out.push_str(",\"hidUsage\":");
            out.push_str(&slot.hid_usage.to_string());
            out.push_str(",\"modifiers\":");
            out.push_str(&slot.modifiers.to_string());
            out.push_str(",\"usePrimaryMod\":");
            out.push_str(if slot.use_primary_mod {
                "true"
            } else {
                "false"
            });
            out.push_str(",\"repeatCount\":");
            out.push_str(&slot.repeat_count.to_string());
            out.push_str(",\"promptText\":");
            mini_json::push_json_string(&mut out, &slot.prompt_text);
            out.push_str(",\"autoEnter\":");
            out.push_str(if slot.auto_enter { "true" } else { "false" });
            out.push('}');
        }
        out.push_str("]}");
    }
    out.push_str("]}");
    out
}

/// Parses unified v2 JSON, Android v1 (`activePresetId` / `slots` / `adaptPrimaryMod`),
/// or HarmonyOS v1 (`dictationPresetId` / `actions` / `primaryUsage` / `modMask`).
pub fn parse_settings(json: &str) -> VibeSettings {
    let mut out = VibeSettings::defaults();
    if json.trim().is_empty() {
        return out;
    }
    let Ok(parsed) = mini_json::parse(json) else {
        return out;
    };
    let Some(root) = parsed.as_object() else {
        return out;
    };

    out.phone_mic_enabled = mini_json::opt_bool(root, "phoneMicEnabled", out.phone_mic_enabled);

    // Preset ID: v2 / Android v1 use `activePresetId`; HarmonyOS v1 uses `dictationPresetId`.
    if let Some(p) = root.get("activePresetId").and_then(JsonValue::as_str) {
        out.active_preset_id = p.to_owned();
    } else if let Some(p) = root.get("dictationPresetId").and_then(JsonValue::as_str) {
        out.active_preset_id = p.to_owned();
    }

    out.active_profile_id =
        mini_json::opt_str(root, "activeProfileId", &out.active_profile_id).to_owned();
    out.profile_locked = mini_json::opt_bool(root, "profileLocked", out.profile_locked);
    out.auto_switch_profile =
        mini_json::opt_bool(root, "autoSwitchProfile", out.auto_switch_profile);
    out.tail_hold_ms = mini_json::opt_i32(root, "tailHoldMs", out.tail_hold_ms);
    out.auto_send_delay_ms = mini_json::opt_i32(root, "autoSendDelayMs", out.auto_send_delay_ms);
    out.cancel_sends_esc = mini_json::opt_bool(root, "cancelSendsEsc", out.cancel_sends_esc);

    // Custom hotkey: supports both `hidUsage`/`modifiers` and HarmonyOS `primaryUsage`/`modMask`.
    if let Some(cm) = root.get("customHotkey").and_then(JsonValue::as_object) {
        let usage = cm
            .get("hidUsage")
            .or_else(|| cm.get("primaryUsage"))
            .and_then(JsonValue::as_lenient_i32)
            .unwrap_or(HID_RALT);
        let mods = cm
            .get("modifiers")
            .or_else(|| cm.get("modMask"))
            .and_then(JsonValue::as_lenient_i32)
            .unwrap_or(0);
        let trigger = parse_trigger_mode(mini_json::opt_str(cm, "triggerMode", "hold"));
        out.custom_hotkey = HotkeyConfig::new(usage, mods, trigger);
    }

    if let Some(plist) = root.get("profiles").and_then(JsonValue::as_array) {
        let mut loaded = Vec::new();
        for item in plist {
            if loaded.len() >= MAX_PROFILES {
                break;
            }
            let Some(pm) = item.as_object() else {
                continue;
            };
            let id = mini_json::opt_str(pm, "id", "").trim();
            if id.is_empty() {
                continue;
            }
            let name = mini_json::opt_str(pm, "name", id);
            let short_name = mini_json::opt_str(pm, "shortName", "");
            let built_in = mini_json::opt_bool(
                pm,
                "builtIn",
                matches!(id, PROFILE_CLI | PROFILE_IDE | PROFILE_SHELL),
            );
            let app_patterns = pm
                .get("appPatterns")
                .and_then(JsonValue::as_array)
                .map(|arr| {
                    arr.iter()
                        .filter_map(JsonValue::as_str)
                        .map(str::to_owned)
                        .collect()
                })
                .unwrap_or_default();

            // Support v2 / Android v1 (`slots`) and HarmonyOS v1 (`actions`).
            let raw_slots = pm
                .get("slots")
                .or_else(|| pm.get("actions"))
                .and_then(JsonValue::as_array);
            let mut slots = Vec::new();
            if let Some(arr) = raw_slots {
                for (idx, so) in arr.iter().enumerate() {
                    if slots.len() >= SLOTS_PER_PROFILE {
                        break;
                    }
                    let Some(sm) = so.as_object() else {
                        continue;
                    };
                    let slot_id = mini_json::opt_str(sm, "id", "");
                    let fallback_id = format!("{id}_slot_{}", idx + 1);
                    let resolved_id = if slot_id.is_empty() {
                        fallback_id.as_str()
                    } else {
                        slot_id
                    };
                    let label = mini_json::opt_str(sm, "label", "");
                    let raw_type = sm
                        .get("type")
                        .or_else(|| sm.get("kind"))
                        .and_then(JsonValue::as_str)
                        .unwrap_or("hid_combo");
                    let action_type = ActionType::from_any_name(raw_type);
                    let hid_usage = sm
                        .get("hidUsage")
                        .or_else(|| sm.get("primaryUsage"))
                        .and_then(JsonValue::as_lenient_i32)
                        .unwrap_or(0);
                    let modifiers = sm
                        .get("modifiers")
                        .or_else(|| sm.get("modMask"))
                        .and_then(JsonValue::as_lenient_i32)
                        .unwrap_or(0);
                    let use_primary_mod = sm
                        .get("usePrimaryMod")
                        .or_else(|| sm.get("adaptPrimaryMod"))
                        .and_then(JsonValue::as_bool)
                        .unwrap_or(false);
                    let repeat_count = mini_json::opt_i32(sm, "repeatCount", 1);
                    let prompt_text = mini_json::opt_str(sm, "promptText", "");
                    let auto_enter = mini_json::opt_bool(sm, "autoEnter", false);

                    slots.push(ActionSlot::new(
                        resolved_id,
                        label,
                        action_type,
                        hid_usage,
                        modifiers,
                        use_primary_mod,
                        repeat_count,
                        prompt_text,
                        auto_enter,
                    ));
                }
            }

            loaded.push(ActionProfile::new(
                id,
                name,
                short_name,
                built_in,
                app_patterns,
                slots,
            ));
        }
        if !loaded.is_empty() {
            // Preserve default appPatterns for built-ins migrated from Android v1 without them.
            let default_patterns: BTreeMap<&'static str, Vec<String>> = create_default_profiles()
                .into_iter()
                .map(|p| {
                    let key = match p.id.as_str() {
                        PROFILE_CLI => PROFILE_CLI,
                        PROFILE_IDE => PROFILE_IDE,
                        _ => PROFILE_SHELL,
                    };
                    (key, p.app_patterns)
                })
                .collect();
            for p in &mut loaded {
                if p.app_patterns.is_empty() {
                    if let Some(def_pat) = default_patterns.get(p.id.as_str()) {
                        p.app_patterns = def_pat.clone();
                    }
                }
            }
            out.profiles = loaded;
        }
    }

    out.normalize();
    out
}
