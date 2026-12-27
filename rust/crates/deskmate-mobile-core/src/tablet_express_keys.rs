//! Tablet ExpressKeys schema, 3 built-in multi-host presets, key picker catalog,
//! profile CRUD/rename/reset operations, and strict JSON serialization/repair.
//!
//! Strictly mirrors Android `TabletExpressKeys.java` validation semantics:
//! - Reserves all 3 built-in profile slots (`MAX_CUSTOM_PROFILES = MAX_PROFILES - 3 = 9`)
//! - Strict integer validation via `mini_json::JsonValue::as_strict_i32` (rejects `1.5`, overflow)
//! - Strict `use_primary_mod` repair on action type normalization and parsing
//! - Strict depth (32) and length (256 KiB) protection via [`crate::mini_json`]

use std::collections::BTreeSet;
use std::sync::atomic::{AtomicU64, Ordering};

use crate::mini_json::{self, JsonValue};

pub const STORAGE_KEY_CONFIG: &str = "deskMateTabletExpressKeysConfig";
pub const STORAGE_KEY_PROPORTIONS: &str = "deskMateTabletForceProportions";
pub const STORAGE_KEY_ON_RIGHT: &str = "deskMateTabletExpressKeysOnRight";
pub const STORAGE_KEY_COLLAPSED: &str = "deskMateTabletExpressKeysCollapsed";

pub const SCHEMA_VERSION: i32 = 1;
pub const MIN_SLOTS: usize = 1;
pub const MAX_SLOTS: usize = 10;
pub const MAX_PROFILES: usize = 12;
pub const BUILT_IN_IDS: [&str; 3] = ["general_drawing", "notes_annotation", "design_general"];
pub const MAX_CUSTOM_PROFILES: usize = MAX_PROFILES - BUILT_IN_IDS.len();
pub const MAX_LABEL_LEN: usize = 6;
pub const MAX_PROFILE_NAME_LEN: usize = 14;

pub const REPEAT_INITIAL_DELAY_MS: i64 = 320;
pub const REPEAT_INTERVAL_MS: i64 = 85;

pub const KEY_KIND: i32 = 6;
pub const HID_FLAG_KEY_DOWN: i32 = 0x0001;
pub const HID_FLAG_RELEASE_ALL: i32 = 0x0008;
pub const HID_MOD_SHIFT: i32 = 0x0010;
pub const HID_MOD_CTRL: i32 = 0x0020;
pub const HID_MOD_ALT: i32 = 0x0040;
pub const HID_MOD_META: i32 = 0x0080;
pub const ALL_MOD_MASK: i32 = HID_MOD_SHIFT | HID_MOD_CTRL | HID_MOD_ALT | HID_MOD_META;

pub const HID_KEY_LCTRL: i32 = 0xE0;
pub const HID_KEY_LSHIFT: i32 = 0xE1;
pub const HID_KEY_LALT: i32 = 0xE2;
pub const HID_KEY_LMETA: i32 = 0xE3;

pub const HID_KEY_A: i32 = 0x04;
pub const HID_KEY_C: i32 = 0x06;
pub const HID_KEY_E: i32 = 0x08;
pub const HID_KEY_V: i32 = 0x19;
pub const HID_KEY_Y: i32 = 0x1C;
pub const HID_KEY_Z: i32 = 0x1D;
pub const HID_KEY_SPACE: i32 = 0x2C;
pub const HID_KEY_MINUS: i32 = 0x2D;
pub const HID_KEY_EQUAL: i32 = 0x2E;
pub const HID_KEY_LBRACKET: i32 = 0x2F;
pub const HID_KEY_RBRACKET: i32 = 0x30;

pub const ACTION_KEY_TAP: &str = "key_tap";
pub const ACTION_KEY_HOLD: &str = "key_hold";
pub const ACTION_ERASER_TOGGLE: &str = "eraser_toggle";
pub const ACTION_PEN_SECONDARY_HOLD: &str = "pen_secondary_hold";

static ID_SEQ: AtomicU64 = AtomicU64::new(1);

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct WinOverride {
    pub use_primary_mod: bool,
    pub mod_mask: i32,
    pub hid_usage: i32,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct KeySlot {
    pub id: String,
    pub label: String,
    pub action_type: String,
    pub use_primary_mod: bool,
    pub mod_mask: i32,
    pub hid_usage: i32,
    pub repeat_on_hold: bool,
    pub win_override: Option<WinOverride>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Profile {
    pub id: String,
    pub name: String,
    pub is_built_in: bool,
    pub keys: Vec<KeySlot>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Config {
    pub schema_version: i32,
    pub active_profile_id: String,
    pub profiles: Vec<Profile>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct KeyChoice {
    pub usage: i32,
    pub label: &'static str,
    pub mac_label: Option<&'static str>,
    pub win_label: Option<&'static str>,
    pub use_primary_mod: bool,
    pub is_modifier: bool,
}

impl KeyChoice {
    pub const fn simple(usage: i32, label: &'static str) -> Self {
        Self {
            usage,
            label,
            mac_label: None,
            win_label: None,
            use_primary_mod: false,
            is_modifier: false,
        }
    }

    pub const fn display_label(self, is_mac: bool) -> &'static str {
        if is_mac {
            if let Some(m) = self.mac_label {
                return m;
            }
        } else if let Some(w) = self.win_label {
            return w;
        }
        self.label
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct KeyChoiceGroup {
    pub id: &'static str,
    pub title: &'static str,
    pub choices: &'static [KeyChoice],
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ResolvedTapCombo {
    pub mod_mask: i32,
    pub hid_usage: i32,
}

pub const HOLD_MOD_GROUP: KeyChoiceGroup = KeyChoiceGroup {
    id: "modifiers",
    title: "修饰键",
    choices: &[
        KeyChoice {
            usage: 0,
            label: "主修饰键",
            mac_label: Some("⌘ (自动)"),
            win_label: Some("Ctrl (自动)"),
            use_primary_mod: true,
            is_modifier: true,
        },
        KeyChoice {
            usage: HID_KEY_LSHIFT,
            label: "Shift",
            mac_label: Some("⇧ Shift"),
            win_label: Some("Shift"),
            use_primary_mod: false,
            is_modifier: true,
        },
        KeyChoice {
            usage: HID_KEY_LALT,
            label: "Alt/Opt",
            mac_label: Some("⌥ Opt"),
            win_label: Some("Alt"),
            use_primary_mod: false,
            is_modifier: true,
        },
        KeyChoice {
            usage: HID_KEY_LCTRL,
            label: "Ctrl",
            mac_label: Some("⌃ Ctrl"),
            win_label: Some("Ctrl"),
            use_primary_mod: false,
            is_modifier: true,
        },
        KeyChoice {
            usage: HID_KEY_LMETA,
            label: "Cmd/Win",
            mac_label: Some("⌘ Cmd"),
            win_label: Some("⊞ Win"),
            use_primary_mod: false,
            is_modifier: true,
        },
    ],
};

pub const PICKER_GROUPS: [KeyChoiceGroup; 5] = [
    KeyChoiceGroup {
        id: "common",
        title: "常用与导航",
        choices: &[
            KeyChoice::simple(HID_KEY_SPACE, "Space"),
            KeyChoice::simple(0x29, "Esc"),
            KeyChoice::simple(0x2B, "Tab"),
            KeyChoice {
                usage: 0x28,
                label: "Enter",
                mac_label: Some("Return"),
                win_label: Some("Enter"),
                use_primary_mod: false,
                is_modifier: false,
            },
            KeyChoice {
                usage: 0x2A,
                label: "⌫ 退格",
                mac_label: Some("⌫ Delete"),
                win_label: Some("⌫ Backspace"),
                use_primary_mod: false,
                is_modifier: false,
            },
            KeyChoice::simple(0x4C, "Del"),
            KeyChoice::simple(0x52, "↑ 上"),
            KeyChoice::simple(0x51, "↓ 下"),
            KeyChoice::simple(0x50, "← 左"),
            KeyChoice::simple(0x4F, "→ 右"),
            KeyChoice::simple(0x4A, "Home"),
            KeyChoice::simple(0x4D, "End"),
            KeyChoice::simple(0x4B, "PgUp"),
            KeyChoice::simple(0x4E, "PgDn"),
        ],
    },
    KeyChoiceGroup {
        id: "symbols",
        title: "常用符号",
        choices: &[
            KeyChoice::simple(HID_KEY_LBRACKET, "["),
            KeyChoice::simple(HID_KEY_RBRACKET, "]"),
            KeyChoice::simple(HID_KEY_MINUS, "-"),
            KeyChoice::simple(HID_KEY_EQUAL, "="),
            KeyChoice::simple(0x38, "/"),
            KeyChoice::simple(0x31, "\\"),
            KeyChoice::simple(0x33, ";"),
            KeyChoice::simple(0x34, "'"),
            KeyChoice::simple(0x36, ","),
            KeyChoice::simple(0x37, "."),
            KeyChoice::simple(0x35, "`"),
        ],
    },
    KeyChoiceGroup {
        id: "letters",
        title: "字母 A–Z",
        choices: &[
            KeyChoice::simple(0x04, "A"),
            KeyChoice::simple(0x05, "B"),
            KeyChoice::simple(0x06, "C"),
            KeyChoice::simple(0x07, "D"),
            KeyChoice::simple(0x08, "E"),
            KeyChoice::simple(0x09, "F"),
            KeyChoice::simple(0x0A, "G"),
            KeyChoice::simple(0x0B, "H"),
            KeyChoice::simple(0x0C, "I"),
            KeyChoice::simple(0x0D, "J"),
            KeyChoice::simple(0x0E, "K"),
            KeyChoice::simple(0x0F, "L"),
            KeyChoice::simple(0x10, "M"),
            KeyChoice::simple(0x11, "N"),
            KeyChoice::simple(0x12, "O"),
            KeyChoice::simple(0x13, "P"),
            KeyChoice::simple(0x14, "Q"),
            KeyChoice::simple(0x15, "R"),
            KeyChoice::simple(0x16, "S"),
            KeyChoice::simple(0x17, "T"),
            KeyChoice::simple(0x18, "U"),
            KeyChoice::simple(0x19, "V"),
            KeyChoice::simple(0x1A, "W"),
            KeyChoice::simple(0x1B, "X"),
            KeyChoice::simple(0x1C, "Y"),
            KeyChoice::simple(0x1D, "Z"),
        ],
    },
    KeyChoiceGroup {
        id: "digits",
        title: "数字 0–9",
        choices: &[
            KeyChoice::simple(0x1E, "1"),
            KeyChoice::simple(0x1F, "2"),
            KeyChoice::simple(0x20, "3"),
            KeyChoice::simple(0x21, "4"),
            KeyChoice::simple(0x22, "5"),
            KeyChoice::simple(0x23, "6"),
            KeyChoice::simple(0x24, "7"),
            KeyChoice::simple(0x25, "8"),
            KeyChoice::simple(0x26, "9"),
            KeyChoice::simple(0x27, "0"),
        ],
    },
    KeyChoiceGroup {
        id: "function",
        title: "功能键 F1–F12",
        choices: &[
            KeyChoice::simple(0x3A, "F1"),
            KeyChoice::simple(0x3B, "F2"),
            KeyChoice::simple(0x3C, "F3"),
            KeyChoice::simple(0x3D, "F4"),
            KeyChoice::simple(0x3E, "F5"),
            KeyChoice::simple(0x3F, "F6"),
            KeyChoice::simple(0x40, "F7"),
            KeyChoice::simple(0x41, "F8"),
            KeyChoice::simple(0x42, "F9"),
            KeyChoice::simple(0x43, "F10"),
            KeyChoice::simple(0x44, "F11"),
            KeyChoice::simple(0x45, "F12"),
        ],
    },
];

pub fn picker_groups_for_slot(slot: Option<&KeySlot>) -> Vec<KeyChoiceGroup> {
    if slot.is_some_and(|s| s.action_type == ACTION_KEY_HOLD) {
        let mut out = Vec::with_capacity(PICKER_GROUPS.len() + 1);
        out.push(HOLD_MOD_GROUP);
        out.extend_from_slice(&PICKER_GROUPS);
        return out;
    }
    PICKER_GROUPS.to_vec()
}

fn find_key_choice_by_usage(usage: i32, include_modifiers: bool) -> Option<&'static KeyChoice> {
    if include_modifiers {
        for ch in HOLD_MOD_GROUP.choices {
            if !ch.use_primary_mod && ch.usage == usage {
                return Some(ch);
            }
        }
    }
    for group in &PICKER_GROUPS {
        for ch in group.choices {
            if ch.usage == usage {
                return Some(ch);
            }
        }
    }
    None
}

pub fn is_supported_usage(usage: i32, action_type: &str, use_primary_mod: bool) -> bool {
    if action_type == ACTION_ERASER_TOGGLE || action_type == ACTION_PEN_SECONDARY_HOLD {
        return true;
    }
    if action_type == ACTION_KEY_HOLD && use_primary_mod && usage == 0 {
        return true;
    }
    find_key_choice_by_usage(usage, action_type == ACTION_KEY_HOLD).is_some()
}

pub fn mod_bit_for_usage(usage: i32) -> i32 {
    match usage {
        HID_KEY_LSHIFT | 0xE5 => HID_MOD_SHIFT,
        HID_KEY_LCTRL | 0xE4 => HID_MOD_CTRL,
        HID_KEY_LALT | 0xE6 => HID_MOD_ALT,
        HID_KEY_LMETA | 0xE7 => HID_MOD_META,
        _ => 0,
    }
}

pub fn sanitize_key_label(raw: Option<&str>, fallback: &str) -> String {
    let trimmed = raw.unwrap_or("").trim();
    if trimmed.is_empty() {
        return if fallback.is_empty() {
            "按键".to_owned()
        } else {
            fallback.to_owned()
        };
    }
    trimmed.chars().take(MAX_LABEL_LEN).collect()
}

pub fn sanitize_profile_name(raw: Option<&str>, fallback: &str) -> String {
    let trimmed = raw.unwrap_or("").trim();
    if trimmed.is_empty() {
        return if fallback.is_empty() {
            "自定义方案".to_owned()
        } else {
            fallback.to_owned()
        };
    }
    trimmed.chars().take(MAX_PROFILE_NAME_LEN).collect()
}

pub fn key_short_label(usage: i32, is_mac: bool, use_primary_mod: bool) -> &'static str {
    if use_primary_mod && usage == 0 {
        return if is_mac { "⌘" } else { "Ctrl" };
    }
    match usage {
        HID_KEY_LSHIFT => "Shift",
        HID_KEY_LALT => {
            if is_mac {
                "Opt"
            } else {
                "Alt"
            }
        }
        HID_KEY_LCTRL => {
            if is_mac {
                "⌃"
            } else {
                "Ctrl"
            }
        }
        HID_KEY_LMETA => {
            if is_mac {
                "⌘"
            } else {
                "Win"
            }
        }
        0x28 => {
            if is_mac {
                "Return"
            } else {
                "Enter"
            }
        }
        0x2A => {
            if is_mac {
                "⌫"
            } else {
                "Bksp"
            }
        }
        0x52 => "↑",
        0x51 => "↓",
        0x50 => "←",
        0x4F => "→",
        _ => find_key_choice_by_usage(usage, true).map_or("Key", |ch| ch.label),
    }
}

pub fn effective_tap_use_primary_mod(slot: &KeySlot, is_mac: bool) -> bool {
    if !is_mac {
        if let Some(win) = slot.win_override {
            return win.use_primary_mod;
        }
    }
    slot.use_primary_mod
}

pub fn effective_tap_mod_mask(slot: &KeySlot, is_mac: bool) -> i32 {
    let raw = if !is_mac {
        slot.win_override.map_or(slot.mod_mask, |w| w.mod_mask)
    } else {
        slot.mod_mask
    };
    raw & ALL_MOD_MASK
}

pub fn effective_tap_hid_usage(slot: &KeySlot, is_mac: bool) -> i32 {
    if !is_mac {
        if let Some(win) = slot.win_override {
            return win.hid_usage;
        }
    }
    slot.hid_usage
}

pub fn resolve_effective_tap(slot: &KeySlot, is_mac: bool) -> ResolvedTapCombo {
    let use_primary = effective_tap_use_primary_mod(slot, is_mac);
    let mut mask = effective_tap_mod_mask(slot, is_mac);
    let usage = effective_tap_hid_usage(slot, is_mac);
    if use_primary {
        mask |= if is_mac { HID_MOD_META } else { HID_MOD_CTRL };
    }
    ResolvedTapCombo {
        mod_mask: mask,
        hid_usage: usage,
    }
}

pub fn materialize_win_override_if_needed(slot: &mut KeySlot, is_mac: bool) {
    if is_mac {
        return;
    }
    if let Some(win) = slot.win_override.take() {
        slot.use_primary_mod = win.use_primary_mod;
        slot.mod_mask = win.mod_mask & ALL_MOD_MASK;
        slot.hid_usage = win.hid_usage;
    }
}

pub fn apply_action_type_change(slot: &mut KeySlot, action_type: &str) {
    let Some(normalized) = normalize_action_type(Some(action_type)) else {
        return;
    };
    slot.action_type = normalized.to_owned();
    slot.win_override = None;
    if normalized == ACTION_ERASER_TOGGLE || normalized == ACTION_PEN_SECONDARY_HOLD {
        slot.use_primary_mod = false;
        slot.mod_mask = 0;
        slot.hid_usage = 0;
        slot.repeat_on_hold = false;
    } else if normalized == ACTION_KEY_HOLD {
        slot.mod_mask = 0;
        slot.repeat_on_hold = false;
        if is_supported_usage(slot.hid_usage, ACTION_KEY_HOLD, false) {
            slot.use_primary_mod = false;
        } else if slot.use_primary_mod {
            slot.hid_usage = 0;
        } else {
            slot.use_primary_mod = false;
            slot.hid_usage = HID_KEY_SPACE;
        }
    } else if !is_supported_usage(slot.hid_usage, ACTION_KEY_TAP, false) {
        slot.hid_usage = HID_KEY_Z;
    }
}

pub fn resolve_hold_usage(slot: &KeySlot, is_mac: bool) -> i32 {
    if slot.use_primary_mod && slot.hid_usage == 0 {
        return if is_mac { HID_KEY_LMETA } else { HID_KEY_LCTRL };
    }
    slot.hid_usage
}

pub fn format_shortcut(slot: &KeySlot, is_mac: bool) -> String {
    if slot.action_type == ACTION_ERASER_TOGGLE {
        return "切换".to_owned();
    }
    if slot.action_type == ACTION_PEN_SECONDARY_HOLD {
        return "笔右键".to_owned();
    }
    if slot.action_type == ACTION_KEY_HOLD {
        return key_short_label(slot.hid_usage, is_mac, slot.use_primary_mod).to_owned();
    }
    let resolved = resolve_effective_tap(slot, is_mac);
    let key_text = key_short_label(resolved.hid_usage, is_mac, false);
    if is_mac {
        let mut prefix = String::new();
        if (resolved.mod_mask & HID_MOD_CTRL) != 0 {
            prefix.push('⌃');
        }
        if (resolved.mod_mask & HID_MOD_ALT) != 0 {
            prefix.push('⌥');
        }
        if (resolved.mod_mask & HID_MOD_SHIFT) != 0 {
            prefix.push('⇧');
        }
        if (resolved.mod_mask & HID_MOD_META) != 0 {
            prefix.push('⌘');
        }
        prefix.push_str(key_text);
        return prefix;
    }
    let mut parts: Vec<&str> = Vec::with_capacity(5);
    if (resolved.mod_mask & HID_MOD_CTRL) != 0 {
        parts.push("Ctrl");
    }
    if (resolved.mod_mask & HID_MOD_ALT) != 0 {
        parts.push("Alt");
    }
    if (resolved.mod_mask & HID_MOD_SHIFT) != 0 {
        parts.push("Shift");
    }
    if (resolved.mod_mask & HID_MOD_META) != 0 {
        parts.push("Win");
    }
    parts.push(key_text);
    parts.join("+")
}

pub fn format_sidebar_sub_label(
    slot: &KeySlot,
    is_mac: bool,
    software_eraser: bool,
    is_held: bool,
) -> String {
    if slot.action_type == ACTION_ERASER_TOGGLE {
        return if software_eraser {
            "已开启".to_owned()
        } else {
            "切换".to_owned()
        };
    }
    if slot.action_type == ACTION_PEN_SECONDARY_HOLD {
        return if is_held {
            "按住中".to_owned()
        } else {
            "笔右键".to_owned()
        };
    }
    format_shortcut(slot, is_mac)
}

pub fn action_type_display_name(action_type: &str) -> &'static str {
    match action_type {
        ACTION_KEY_TAP => "组合键",
        ACTION_KEY_HOLD => "按住",
        ACTION_ERASER_TOGGLE => "软橡皮",
        _ => "笔右键",
    }
}

fn make_undo_slot(id: &str) -> KeySlot {
    KeySlot {
        id: id.to_owned(),
        label: "撤销".to_owned(),
        action_type: ACTION_KEY_TAP.to_owned(),
        use_primary_mod: true,
        mod_mask: 0,
        hid_usage: HID_KEY_Z,
        repeat_on_hold: false,
        win_override: None,
    }
}

fn make_redo_slot(id: &str) -> KeySlot {
    KeySlot {
        id: id.to_owned(),
        label: "重做".to_owned(),
        action_type: ACTION_KEY_TAP.to_owned(),
        use_primary_mod: true,
        mod_mask: HID_MOD_SHIFT,
        hid_usage: HID_KEY_Z,
        repeat_on_hold: false,
        win_override: Some(WinOverride {
            use_primary_mod: false,
            mod_mask: HID_MOD_CTRL,
            hid_usage: HID_KEY_Y,
        }),
    }
}

pub fn create_built_in_profile_by_id(profile_id: &str) -> Option<Profile> {
    match profile_id {
        "general_drawing" => Some(Profile {
            id: "general_drawing".to_owned(),
            name: "通用绘画".to_owned(),
            is_built_in: true,
            keys: vec![
                make_undo_slot("undo"),
                make_redo_slot("redo"),
                KeySlot {
                    id: "space".to_owned(),
                    label: "抓手".to_owned(),
                    action_type: ACTION_KEY_HOLD.to_owned(),
                    use_primary_mod: false,
                    mod_mask: 0,
                    hid_usage: HID_KEY_SPACE,
                    repeat_on_hold: false,
                    win_override: None,
                },
                KeySlot {
                    id: "brush_dec".to_owned(),
                    label: "缩笔".to_owned(),
                    action_type: ACTION_KEY_TAP.to_owned(),
                    use_primary_mod: false,
                    mod_mask: 0,
                    hid_usage: HID_KEY_LBRACKET,
                    repeat_on_hold: true,
                    win_override: None,
                },
                KeySlot {
                    id: "brush_inc".to_owned(),
                    label: "扩笔".to_owned(),
                    action_type: ACTION_KEY_TAP.to_owned(),
                    use_primary_mod: false,
                    mod_mask: 0,
                    hid_usage: HID_KEY_RBRACKET,
                    repeat_on_hold: true,
                    win_override: None,
                },
                KeySlot {
                    id: "eraser".to_owned(),
                    label: "橡皮".to_owned(),
                    action_type: ACTION_ERASER_TOGGLE.to_owned(),
                    use_primary_mod: false,
                    mod_mask: 0,
                    hid_usage: 0,
                    repeat_on_hold: false,
                    win_override: None,
                },
                KeySlot {
                    id: "shift".to_owned(),
                    label: "Shift".to_owned(),
                    action_type: ACTION_KEY_HOLD.to_owned(),
                    use_primary_mod: false,
                    mod_mask: 0,
                    hid_usage: HID_KEY_LSHIFT,
                    repeat_on_hold: false,
                    win_override: None,
                },
                KeySlot {
                    id: "alt".to_owned(),
                    label: "吸色".to_owned(),
                    action_type: ACTION_KEY_HOLD.to_owned(),
                    use_primary_mod: false,
                    mod_mask: 0,
                    hid_usage: HID_KEY_LALT,
                    repeat_on_hold: false,
                    win_override: None,
                },
                KeySlot {
                    id: "pen_secondary".to_owned(),
                    label: "笔右键".to_owned(),
                    action_type: ACTION_PEN_SECONDARY_HOLD.to_owned(),
                    use_primary_mod: false,
                    mod_mask: 0,
                    hid_usage: 0,
                    repeat_on_hold: false,
                    win_override: None,
                },
            ],
        }),
        "notes_annotation" => Some(Profile {
            id: "notes_annotation".to_owned(),
            name: "笔记批注".to_owned(),
            is_built_in: true,
            keys: vec![
                make_undo_slot("undo"),
                make_redo_slot("redo"),
                KeySlot {
                    id: "eraser".to_owned(),
                    label: "橡皮".to_owned(),
                    action_type: ACTION_ERASER_TOGGLE.to_owned(),
                    use_primary_mod: false,
                    mod_mask: 0,
                    hid_usage: 0,
                    repeat_on_hold: false,
                    win_override: None,
                },
                KeySlot {
                    id: "pen_secondary".to_owned(),
                    label: "笔右键".to_owned(),
                    action_type: ACTION_PEN_SECONDARY_HOLD.to_owned(),
                    use_primary_mod: false,
                    mod_mask: 0,
                    hid_usage: 0,
                    repeat_on_hold: false,
                    win_override: None,
                },
                KeySlot {
                    id: "zoom_out".to_owned(),
                    label: "缩小".to_owned(),
                    action_type: ACTION_KEY_TAP.to_owned(),
                    use_primary_mod: true,
                    mod_mask: 0,
                    hid_usage: HID_KEY_MINUS,
                    repeat_on_hold: false,
                    win_override: None,
                },
                KeySlot {
                    id: "zoom_in".to_owned(),
                    label: "放大".to_owned(),
                    action_type: ACTION_KEY_TAP.to_owned(),
                    use_primary_mod: true,
                    mod_mask: 0,
                    hid_usage: HID_KEY_EQUAL,
                    repeat_on_hold: false,
                    win_override: None,
                },
                KeySlot {
                    id: "space".to_owned(),
                    label: "抓手".to_owned(),
                    action_type: ACTION_KEY_HOLD.to_owned(),
                    use_primary_mod: false,
                    mod_mask: 0,
                    hid_usage: HID_KEY_SPACE,
                    repeat_on_hold: false,
                    win_override: None,
                },
            ],
        }),
        "design_general" => Some(Profile {
            id: "design_general".to_owned(),
            name: "设计 / 通用".to_owned(),
            is_built_in: true,
            keys: vec![
                make_undo_slot("undo"),
                make_redo_slot("redo"),
                KeySlot {
                    id: "copy".to_owned(),
                    label: "复制".to_owned(),
                    action_type: ACTION_KEY_TAP.to_owned(),
                    use_primary_mod: true,
                    mod_mask: 0,
                    hid_usage: HID_KEY_C,
                    repeat_on_hold: false,
                    win_override: None,
                },
                KeySlot {
                    id: "paste".to_owned(),
                    label: "粘贴".to_owned(),
                    action_type: ACTION_KEY_TAP.to_owned(),
                    use_primary_mod: true,
                    mod_mask: 0,
                    hid_usage: HID_KEY_V,
                    repeat_on_hold: false,
                    win_override: None,
                },
                KeySlot {
                    id: "space".to_owned(),
                    label: "抓手".to_owned(),
                    action_type: ACTION_KEY_HOLD.to_owned(),
                    use_primary_mod: false,
                    mod_mask: 0,
                    hid_usage: HID_KEY_SPACE,
                    repeat_on_hold: false,
                    win_override: None,
                },
                KeySlot {
                    id: "shift".to_owned(),
                    label: "Shift".to_owned(),
                    action_type: ACTION_KEY_HOLD.to_owned(),
                    use_primary_mod: false,
                    mod_mask: 0,
                    hid_usage: HID_KEY_LSHIFT,
                    repeat_on_hold: false,
                    win_override: None,
                },
                KeySlot {
                    id: "alt".to_owned(),
                    label: "Alt".to_owned(),
                    action_type: ACTION_KEY_HOLD.to_owned(),
                    use_primary_mod: false,
                    mod_mask: 0,
                    hid_usage: HID_KEY_LALT,
                    repeat_on_hold: false,
                    win_override: None,
                },
                KeySlot {
                    id: "primary".to_owned(),
                    label: "主修饰".to_owned(),
                    action_type: ACTION_KEY_HOLD.to_owned(),
                    use_primary_mod: true,
                    mod_mask: 0,
                    hid_usage: 0,
                    repeat_on_hold: false,
                    win_override: None,
                },
            ],
        }),
        _ => None,
    }
}

pub fn create_default_config() -> Config {
    let p1 = create_built_in_profile_by_id("general_drawing").expect("built-in general_drawing");
    let p2 = create_built_in_profile_by_id("notes_annotation").expect("built-in notes_annotation");
    let p3 = create_built_in_profile_by_id("design_general").expect("built-in design_general");
    let active_id = p1.id.clone();
    Config {
        schema_version: SCHEMA_VERSION,
        active_profile_id: active_id,
        profiles: vec![p1, p2, p3],
    }
}

pub fn find_profile_index_by_id(config: &Config, profile_id: &str) -> Option<usize> {
    config.profiles.iter().position(|p| p.id == profile_id)
}

pub fn get_active_profile(config: &Config) -> &Profile {
    find_profile_index_by_id(config, &config.active_profile_id)
        .map_or(&config.profiles[0], |idx| &config.profiles[idx])
}

pub fn create_new_slot(existing_slots: &[KeySlot]) -> KeySlot {
    let used: BTreeSet<&str> = existing_slots.iter().map(|s| s.id.as_str()).collect();
    let mut seq = ID_SEQ.fetch_add(1, Ordering::Relaxed);
    let mut candidate = format!("key_{seq}");
    while used.contains(candidate.as_str()) {
        seq = ID_SEQ.fetch_add(1, Ordering::Relaxed);
        candidate = format!("key_{seq}");
    }
    KeySlot {
        id: candidate,
        label: "新按键".to_owned(),
        action_type: ACTION_KEY_TAP.to_owned(),
        use_primary_mod: false,
        mod_mask: 0,
        hid_usage: HID_KEY_E,
        repeat_on_hold: false,
        win_override: None,
    }
}

fn allocate_unique_custom_profile_id(config: &Config) -> String {
    let mut seq = ID_SEQ.fetch_add(1, Ordering::Relaxed);
    let mut new_id = format!("custom_{seq}");
    while find_profile_index_by_id(config, &new_id).is_some() {
        seq = ID_SEQ.fetch_add(1, Ordering::Relaxed);
        new_id = format!("custom_{seq}");
    }
    new_id
}

pub fn generate_unique_profile_name(config: &Config, base_name: &str) -> String {
    let clean_base = sanitize_profile_name(Some(base_name), "新场景");
    let has_name = |cand: &str| config.profiles.iter().any(|p| p.name == cand);
    if !has_name(&clean_base) {
        return clean_base;
    }
    for i in 2..=(MAX_PROFILES + 2) {
        let suffix = format!(" {i}");
        let max_base_len = MAX_PROFILE_NAME_LEN
            .saturating_sub(suffix.chars().count())
            .max(1);
        let trimmed_base: String = clean_base.chars().take(max_base_len).collect();
        let candidate = sanitize_profile_name(
            Some(&format!("{}{}", trimmed_base.trim(), suffix)),
            &clean_base,
        );
        if !has_name(&candidate) {
            return candidate;
        }
    }
    clean_base
}

pub fn create_blank_profile_in_config(config: &Config, custom_name: Option<&str>) -> Config {
    if config.profiles.len() >= MAX_PROFILES {
        return config.clone();
    }
    let new_id = allocate_unique_custom_profile_id(config);
    let name = match custom_name {
        Some(n) if !n.trim().is_empty() => sanitize_profile_name(Some(n), "新场景"),
        _ => generate_unique_profile_name(config, "新场景"),
    };
    let mut next = config.clone();
    next.active_profile_id = new_id.clone();
    next.profiles.push(Profile {
        id: new_id,
        name,
        is_built_in: false,
        keys: vec![make_undo_slot("undo")],
    });
    next
}

pub fn duplicate_profile_in_config(
    config: &Config,
    source_profile_id: &str,
    custom_name: Option<&str>,
) -> Config {
    if config.profiles.len() >= MAX_PROFILES {
        return config.clone();
    }
    let src_idx = find_profile_index_by_id(config, source_profile_id).unwrap_or(0);
    let mut copied = config.profiles[src_idx].clone();
    let new_id = allocate_unique_custom_profile_id(config);
    copied.id = new_id.clone();
    copied.is_built_in = false;
    copied.name = match custom_name {
        Some(n) if !n.trim().is_empty() => sanitize_profile_name(Some(n), "自定义方案"),
        _ => {
            generate_unique_profile_name(config, &format!("{} 副本", config.profiles[src_idx].name))
        }
    };
    let mut next = config.clone();
    next.active_profile_id = new_id;
    next.profiles.push(copied);
    next
}

pub fn rename_profile_in_config(config: &Config, profile_id: &str, next_name: &str) -> Config {
    let Some(idx) = find_profile_index_by_id(config, profile_id) else {
        return config.clone();
    };
    let mut next = config.clone();
    let fallback = next.profiles[idx].name.clone();
    next.profiles[idx].name = sanitize_profile_name(Some(next_name), &fallback);
    next
}

pub fn delete_custom_profile_in_config(config: &Config, profile_id: &str) -> Config {
    let Some(idx) = find_profile_index_by_id(config, profile_id) else {
        return config.clone();
    };
    if config.profiles.len() <= 1 || config.profiles[idx].is_built_in {
        return config.clone();
    }
    let mut next = config.clone();
    next.profiles.remove(idx);
    if next.active_profile_id == profile_id {
        let fallback_idx = idx.saturating_sub(1);
        next.active_profile_id = next.profiles[fallback_idx].id.clone();
    }
    next
}

pub fn restore_single_built_in_profile(config: &Config, profile_id: &str) -> Config {
    let Some(factory) = create_built_in_profile_by_id(profile_id) else {
        return config.clone();
    };
    let mut next = config.clone();
    if let Some(idx) = find_profile_index_by_id(&next, profile_id) {
        next.profiles[idx] = factory;
    } else {
        while next.profiles.len() >= MAX_PROFILES {
            if let Some(rm_idx) = next.profiles.iter().rposition(|p| !p.is_built_in) {
                next.profiles.remove(rm_idx);
            } else {
                break;
            }
        }
        if next.profiles.len() < MAX_PROFILES {
            next.profiles.push(factory);
        }
    }
    next
}

pub fn restore_all_built_in_profiles(config: &Config) -> Config {
    let mut restored = Vec::new();
    for bid in BUILT_IN_IDS {
        if let Some(factory) = create_built_in_profile_by_id(bid) {
            restored.push(factory);
        }
    }
    for profile in &config.profiles {
        if restored.len() >= MAX_PROFILES {
            break;
        }
        if !profile.is_built_in && !BUILT_IN_IDS.contains(&profile.id.as_str()) {
            restored.push(profile.clone());
        }
    }
    let active_id = if restored.iter().any(|p| p.id == config.active_profile_id) {
        config.active_profile_id.clone()
    } else {
        restored[0].id.clone()
    };
    Config {
        schema_version: SCHEMA_VERSION,
        active_profile_id: active_id,
        profiles: restored,
    }
}

// =========================================================================
// Strict JSON Serialization & Parsing
// =========================================================================

pub fn serialize_config(config: &Config) -> String {
    let mut out = String::with_capacity(1024);
    out.push_str("{\"schemaVersion\":");
    out.push_str(&config.schema_version.to_string());
    out.push_str(",\"activeProfileId\":");
    mini_json::push_json_string(&mut out, &config.active_profile_id);
    out.push_str(",\"profiles\":[");
    for (i, p) in config.profiles.iter().enumerate() {
        if i > 0 {
            out.push(',');
        }
        out.push_str("{\"id\":");
        mini_json::push_json_string(&mut out, &p.id);
        out.push_str(",\"name\":");
        mini_json::push_json_string(&mut out, &p.name);
        out.push_str(",\"isBuiltIn\":");
        out.push_str(if p.is_built_in { "true" } else { "false" });
        out.push_str(",\"keys\":[");
        for (k, s) in p.keys.iter().enumerate() {
            if k > 0 {
                out.push(',');
            }
            out.push_str("{\"id\":");
            mini_json::push_json_string(&mut out, &s.id);
            out.push_str(",\"label\":");
            mini_json::push_json_string(&mut out, &s.label);
            out.push_str(",\"actionType\":");
            mini_json::push_json_string(&mut out, &s.action_type);
            out.push_str(",\"usePrimaryMod\":");
            out.push_str(if s.use_primary_mod { "true" } else { "false" });
            out.push_str(",\"modMask\":");
            out.push_str(&s.mod_mask.to_string());
            out.push_str(",\"hidUsage\":");
            out.push_str(&s.hid_usage.to_string());
            out.push_str(",\"repeatOnHold\":");
            out.push_str(if s.repeat_on_hold { "true" } else { "false" });
            if let Some(win) = s.win_override {
                out.push_str(",\"winOverride\":{\"usePrimaryMod\":");
                out.push_str(if win.use_primary_mod { "true" } else { "false" });
                out.push_str(",\"modMask\":");
                out.push_str(&win.mod_mask.to_string());
                out.push_str(",\"hidUsage\":");
                out.push_str(&win.hid_usage.to_string());
                out.push('}');
            }
            out.push('}');
        }
        out.push_str("]}");
    }
    out.push_str("]}");
    out
}

fn normalize_action_type(raw: Option<&str>) -> Option<&'static str> {
    match raw {
        Some(ACTION_KEY_TAP) => Some(ACTION_KEY_TAP),
        Some(ACTION_KEY_HOLD) => Some(ACTION_KEY_HOLD),
        Some(ACTION_ERASER_TOGGLE) => Some(ACTION_ERASER_TOGGLE),
        Some(ACTION_PEN_SECONDARY_HOLD) => Some(ACTION_PEN_SECONDARY_HOLD),
        _ => None,
    }
}

fn parse_win_override(raw: Option<&JsonValue>) -> Option<WinOverride> {
    let map = raw?.as_object()?;
    let usage = map.get("hidUsage").and_then(JsonValue::as_strict_i32)?;
    if !is_supported_usage(usage, ACTION_KEY_TAP, false) {
        return None;
    }
    let mask = map
        .get("modMask")
        .and_then(JsonValue::as_strict_i32)
        .map_or(0, |m| m & ALL_MOD_MASK);
    let use_primary_mod = mini_json::opt_bool(map, "usePrimaryMod", false);
    Some(WinOverride {
        use_primary_mod,
        mod_mask: mask,
        hid_usage: usage,
    })
}

fn parse_key_slot(
    raw: Option<&JsonValue>,
    seen_ids: &mut BTreeSet<String>,
    fallback_index: usize,
) -> Option<KeySlot> {
    let map = raw?.as_object()?;
    let action_type = normalize_action_type(map.get("actionType").and_then(JsonValue::as_str))?;
    let mut use_primary_mod = mini_json::opt_bool(map, "usePrimaryMod", false);
    let mut hid_usage = map
        .get("hidUsage")
        .and_then(JsonValue::as_strict_i32)
        .unwrap_or(0);

    if action_type == ACTION_ERASER_TOGGLE || action_type == ACTION_PEN_SECONDARY_HOLD {
        use_primary_mod = false;
        hid_usage = 0;
    } else if !is_supported_usage(hid_usage, action_type, use_primary_mod) {
        hid_usage = if action_type == ACTION_KEY_HOLD {
            use_primary_mod = false;
            HID_KEY_SPACE
        } else {
            HID_KEY_Z
        };
    } else if action_type == ACTION_KEY_HOLD && hid_usage != 0 {
        use_primary_mod = false;
    }

    let mod_mask = if action_type == ACTION_KEY_TAP {
        map.get("modMask")
            .and_then(JsonValue::as_strict_i32)
            .map_or(0, |m| m & ALL_MOD_MASK)
    } else {
        0
    };
    let repeat_on_hold =
        action_type == ACTION_KEY_TAP && mini_json::opt_bool(map, "repeatOnHold", false);

    let raw_id = map
        .get("id")
        .and_then(JsonValue::as_str)
        .unwrap_or("")
        .trim();
    let slot_id = if raw_id.is_empty() || seen_ids.contains(raw_id) {
        let mut seq = seen_ids.len();
        let mut cand = format!("slot_{fallback_index}_{seq}");
        while seen_ids.contains(&cand) {
            seq += 1;
            cand = format!("slot_{fallback_index}_{seq}");
        }
        cand
    } else {
        raw_id.to_owned()
    };
    seen_ids.insert(slot_id.clone());

    let fallback_label = if action_type == ACTION_ERASER_TOGGLE {
        "橡皮"
    } else if action_type == ACTION_PEN_SECONDARY_HOLD {
        "笔右键"
    } else {
        key_short_label(hid_usage, true, use_primary_mod)
    };
    let label = sanitize_key_label(map.get("label").and_then(JsonValue::as_str), fallback_label);
    let win_override = if action_type == ACTION_KEY_TAP {
        parse_win_override(map.get("winOverride"))
    } else {
        None
    };

    Some(KeySlot {
        id: slot_id,
        label,
        action_type: action_type.to_owned(),
        use_primary_mod,
        mod_mask,
        hid_usage,
        repeat_on_hold,
        win_override,
    })
}

pub fn parse_config_json(raw: &str) -> Config {
    if raw.trim().is_empty() {
        return create_default_config();
    }
    let Ok(parsed) = mini_json::parse(raw) else {
        return create_default_config();
    };
    let Some(root) = parsed.as_object() else {
        return create_default_config();
    };
    let Some(schema_ver) = root.get("schemaVersion").and_then(JsonValue::as_strict_i32) else {
        return create_default_config();
    };
    let Some(raw_profiles) = root.get("profiles").and_then(JsonValue::as_array) else {
        return create_default_config();
    };
    if schema_ver != SCHEMA_VERSION {
        return create_default_config();
    }

    let mut profiles: Vec<Profile> = Vec::new();
    let mut seen_profile_ids: BTreeSet<String> = BTreeSet::new();
    let mut custom_count: usize = 0;

    for rp_val in raw_profiles {
        if profiles.len() >= MAX_PROFILES {
            break;
        }
        let Some(rp) = rp_val.as_object() else {
            continue;
        };
        let pid = rp
            .get("id")
            .and_then(JsonValue::as_str)
            .unwrap_or("")
            .trim();
        if pid.is_empty() || seen_profile_ids.contains(pid) {
            continue;
        }
        let is_built_in = BUILT_IN_IDS.contains(&pid);
        if !is_built_in && custom_count >= MAX_CUSTOM_PROFILES {
            continue;
        }
        let factory_profile = create_built_in_profile_by_id(pid);
        let default_name = factory_profile
            .as_ref()
            .map_or("自定义方案", |p| p.name.as_str());
        let name = sanitize_profile_name(rp.get("name").and_then(JsonValue::as_str), default_name);

        let mut slots: Vec<KeySlot> = Vec::new();
        let mut seen_slot_ids: BTreeSet<String> = BTreeSet::new();
        if let Some(raw_keys) = rp.get("keys").and_then(JsonValue::as_array) {
            for (k, rk_val) in raw_keys.iter().enumerate() {
                if slots.len() >= MAX_SLOTS {
                    break;
                }
                if let Some(parsed_slot) = parse_key_slot(Some(rk_val), &mut seen_slot_ids, k + 1) {
                    slots.push(parsed_slot);
                }
            }
        }
        if slots.len() < MIN_SLOTS {
            if let Some(factory) = factory_profile {
                slots = factory.keys;
            } else {
                slots.push(make_undo_slot("undo"));
            }
        }
        seen_profile_ids.insert(pid.to_owned());
        if !is_built_in {
            custom_count += 1;
        }
        profiles.push(Profile {
            id: pid.to_owned(),
            name,
            is_built_in,
            keys: slots,
        });
    }

    // Ensure all 3 built-in profiles exist even if partially missing in stored payload.
    for (b_idx, &bid) in BUILT_IN_IDS.iter().enumerate() {
        if !seen_profile_ids.contains(bid) {
            if let Some(factory) = create_built_in_profile_by_id(bid) {
                if profiles.len() < MAX_PROFILES {
                    let insert_at = b_idx.min(profiles.len());
                    profiles.insert(insert_at, factory);
                    seen_profile_ids.insert(bid.to_owned());
                }
            }
        }
    }

    if profiles.is_empty() {
        return create_default_config();
    }

    let active_candidate = root
        .get("activeProfileId")
        .and_then(JsonValue::as_str)
        .unwrap_or("")
        .trim();
    let resolved_active = if profiles.iter().any(|p| p.id == active_candidate) {
        active_candidate.to_owned()
    } else {
        profiles[0].id.clone()
    };

    Config {
        schema_version: SCHEMA_VERSION,
        active_profile_id: resolved_active,
        profiles,
    }
}
