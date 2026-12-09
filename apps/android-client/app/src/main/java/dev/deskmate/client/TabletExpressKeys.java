package dev.deskmate.client;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.atomic.AtomicLong;

/**
 * Pure Java ExpressKeys schema, 3 built-in multi-host presets, key picker catalog,
 * profile CRUD/rename/reset operations, and strict pure-Java JSON serialization/repair
 * mirroring HarmonyOS TabletExpressKeys.ets (1:1 parity, zero android/org.json deps).
 */
final class TabletExpressKeys {
    static final String STORAGE_KEY_CONFIG = "deskMateTabletExpressKeysConfig";
    static final String STORAGE_KEY_PROPORTIONS = "deskMateTabletForceProportions";
    static final String STORAGE_KEY_ON_RIGHT = "deskMateTabletExpressKeysOnRight";
    static final String STORAGE_KEY_COLLAPSED = "deskMateTabletExpressKeysCollapsed";

    static final int SCHEMA_VERSION = 1;
    static final int MIN_SLOTS = 1;
    static final int MAX_SLOTS = 10;
    static final int MAX_PROFILES = 12;
    static final int MAX_LABEL_LEN = 6;
    static final int MAX_PROFILE_NAME_LEN = 14;
    static final int MAX_JSON_LENGTH = 256 * 1024;
    static final int MAX_JSON_DEPTH = 32;

    static final long REPEAT_INITIAL_DELAY_MS = 320L;
    static final long REPEAT_INTERVAL_MS = 85L;

    static final int KEY_KIND = 6;
    static final int HID_FLAG_KEY_DOWN = 0x0001;
    static final int HID_FLAG_RELEASE_ALL = 0x0008;
    static final int HID_MOD_SHIFT = 0x0010;
    static final int HID_MOD_CTRL = 0x0020;
    static final int HID_MOD_ALT = 0x0040;
    static final int HID_MOD_META = 0x0080;
    static final int ALL_MOD_MASK = HID_MOD_SHIFT | HID_MOD_CTRL | HID_MOD_ALT | HID_MOD_META;

    static final int HID_KEY_LCTRL = 0xE0;
    static final int HID_KEY_LSHIFT = 0xE1;
    static final int HID_KEY_LALT = 0xE2;
    static final int HID_KEY_LMETA = 0xE3;

    static final int HID_KEY_A = 0x04;
    static final int HID_KEY_C = 0x06;
    static final int HID_KEY_E = 0x08;
    static final int HID_KEY_V = 0x19;
    static final int HID_KEY_Y = 0x1C;
    static final int HID_KEY_Z = 0x1D;
    static final int HID_KEY_SPACE = 0x2C;
    static final int HID_KEY_MINUS = 0x2D;
    static final int HID_KEY_EQUAL = 0x2E;
    static final int HID_KEY_LBRACKET = 0x2F;
    static final int HID_KEY_RBRACKET = 0x30;

    static final String ACTION_KEY_TAP = "key_tap";
    static final String ACTION_KEY_HOLD = "key_hold";
    static final String ACTION_ERASER_TOGGLE = "eraser_toggle";
    static final String ACTION_PEN_SECONDARY_HOLD = "pen_secondary_hold";

    private static final String[] BUILT_IN_IDS = {
        "general_drawing", "notes_annotation", "design_general"
    };

    private static final AtomicLong ID_SEQ = new AtomicLong(1L);

    static final class WinOverride {
        boolean usePrimaryMod;
        int modMask;
        int hidUsage;

        WinOverride(boolean usePrimaryMod, int modMask, int hidUsage) {
            this.usePrimaryMod = usePrimaryMod;
            this.modMask = modMask;
            this.hidUsage = hidUsage;
        }
    }

    static final class KeySlot {
        String id;
        String label;
        String actionType;
        boolean usePrimaryMod;
        int modMask;
        int hidUsage;
        boolean repeatOnHold;
        WinOverride winOverride;

        KeySlot(String id, String label, String actionType, boolean usePrimaryMod,
                int modMask, int hidUsage, boolean repeatOnHold, WinOverride winOverride) {
            this.id = id;
            this.label = label;
            this.actionType = actionType;
            this.usePrimaryMod = usePrimaryMod;
            this.modMask = modMask;
            this.hidUsage = hidUsage;
            this.repeatOnHold = repeatOnHold;
            this.winOverride = winOverride;
        }
    }

    static final class Profile {
        String id;
        String name;
        boolean isBuiltIn;
        List<KeySlot> keys;

        Profile(String id, String name, boolean isBuiltIn, List<KeySlot> keys) {
            this.id = id;
            this.name = name;
            this.isBuiltIn = isBuiltIn;
            this.keys = keys;
        }
    }

    static final class Config {
        int schemaVersion;
        String activeProfileId;
        List<Profile> profiles;

        Config(int schemaVersion, String activeProfileId, List<Profile> profiles) {
            this.schemaVersion = schemaVersion;
            this.activeProfileId = activeProfileId;
            this.profiles = profiles;
        }
    }

    static final class KeyChoice {
        final int usage;
        final String label;
        final String macLabel;
        final String winLabel;
        final boolean usePrimaryMod;
        final boolean isModifier;

        KeyChoice(int usage, String label) {
            this(usage, label, null, null, false, false);
        }

        KeyChoice(int usage, String label, String macLabel, String winLabel) {
            this(usage, label, macLabel, winLabel, false, false);
        }

        KeyChoice(int usage, String label, String macLabel, String winLabel,
                  boolean usePrimaryMod, boolean isModifier) {
            this.usage = usage;
            this.label = label;
            this.macLabel = macLabel;
            this.winLabel = winLabel;
            this.usePrimaryMod = usePrimaryMod;
            this.isModifier = isModifier;
        }

        String displayLabel(boolean isMac) {
            if (isMac && macLabel != null) {
                return macLabel;
            }
            if (!isMac && winLabel != null) {
                return winLabel;
            }
            return label;
        }
    }

    static final class KeyChoiceGroup {
        final String id;
        final String title;
        final List<KeyChoice> choices;

        KeyChoiceGroup(String id, String title, List<KeyChoice> choices) {
            this.id = id;
            this.title = title;
            this.choices = choices;
        }
    }

    static final class ResolvedTapCombo {
        final int modMask;
        final int hidUsage;

        ResolvedTapCombo(int modMask, int hidUsage) {
            this.modMask = modMask;
            this.hidUsage = hidUsage;
        }
    }

    static final KeyChoiceGroup HOLD_MOD_GROUP = new KeyChoiceGroup(
        "modifiers",
        "修饰键",
        Collections.unmodifiableList(Arrays.asList(
            new KeyChoice(0, "主修饰键", "⌘ (自动)", "Ctrl (自动)", true, true),
            new KeyChoice(HID_KEY_LSHIFT, "Shift", "⇧ Shift", "Shift", false, true),
            new KeyChoice(HID_KEY_LALT, "Alt/Opt", "⌥ Opt", "Alt", false, true),
            new KeyChoice(HID_KEY_LCTRL, "Ctrl", "⌃ Ctrl", "Ctrl", false, true),
            new KeyChoice(HID_KEY_LMETA, "Cmd/Win", "⌘ Cmd", "⊞ Win", false, true)
        ))
    );

    static final List<KeyChoiceGroup> PICKER_GROUPS = Collections.unmodifiableList(Arrays.asList(
        new KeyChoiceGroup(
            "common",
            "常用与导航",
            Collections.unmodifiableList(Arrays.asList(
                new KeyChoice(HID_KEY_SPACE, "Space"),
                new KeyChoice(0x29, "Esc"),
                new KeyChoice(0x2B, "Tab"),
                new KeyChoice(0x28, "Enter", "Return", "Enter"),
                new KeyChoice(0x2A, "⌫ 退格", "⌫ Delete", "⌫ Backspace"),
                new KeyChoice(0x4C, "Del"),
                new KeyChoice(0x52, "↑ 上"),
                new KeyChoice(0x51, "↓ 下"),
                new KeyChoice(0x50, "← 左"),
                new KeyChoice(0x4F, "→ 右"),
                new KeyChoice(0x4A, "Home"),
                new KeyChoice(0x4D, "End"),
                new KeyChoice(0x4B, "PgUp"),
                new KeyChoice(0x4E, "PgDn")
            ))
        ),
        new KeyChoiceGroup(
            "symbols",
            "常用符号",
            Collections.unmodifiableList(Arrays.asList(
                new KeyChoice(HID_KEY_LBRACKET, "["),
                new KeyChoice(HID_KEY_RBRACKET, "]"),
                new KeyChoice(HID_KEY_MINUS, "-"),
                new KeyChoice(HID_KEY_EQUAL, "="),
                new KeyChoice(0x38, "/"),
                new KeyChoice(0x31, "\\"),
                new KeyChoice(0x33, ";"),
                new KeyChoice(0x34, "'"),
                new KeyChoice(0x36, ","),
                new KeyChoice(0x37, "."),
                new KeyChoice(0x35, "`")
            ))
        ),
        new KeyChoiceGroup(
            "letters",
            "字母 A–Z",
            Collections.unmodifiableList(Arrays.asList(
                new KeyChoice(0x04, "A"), new KeyChoice(0x05, "B"), new KeyChoice(0x06, "C"),
                new KeyChoice(0x07, "D"), new KeyChoice(0x08, "E"), new KeyChoice(0x09, "F"),
                new KeyChoice(0x0A, "G"), new KeyChoice(0x0B, "H"), new KeyChoice(0x0C, "I"),
                new KeyChoice(0x0D, "J"), new KeyChoice(0x0E, "K"), new KeyChoice(0x0F, "L"),
                new KeyChoice(0x10, "M"), new KeyChoice(0x11, "N"), new KeyChoice(0x12, "O"),
                new KeyChoice(0x13, "P"), new KeyChoice(0x14, "Q"), new KeyChoice(0x15, "R"),
                new KeyChoice(0x16, "S"), new KeyChoice(0x17, "T"), new KeyChoice(0x18, "U"),
                new KeyChoice(0x19, "V"), new KeyChoice(0x1A, "W"), new KeyChoice(0x1B, "X"),
                new KeyChoice(0x1C, "Y"), new KeyChoice(0x1D, "Z")
            ))
        ),
        new KeyChoiceGroup(
            "digits",
            "数字 0–9",
            Collections.unmodifiableList(Arrays.asList(
                new KeyChoice(0x1E, "1"), new KeyChoice(0x1F, "2"), new KeyChoice(0x20, "3"),
                new KeyChoice(0x21, "4"), new KeyChoice(0x22, "5"), new KeyChoice(0x23, "6"),
                new KeyChoice(0x24, "7"), new KeyChoice(0x25, "8"), new KeyChoice(0x26, "9"),
                new KeyChoice(0x27, "0")
            ))
        ),
        new KeyChoiceGroup(
            "function",
            "功能键 F1–F12",
            Collections.unmodifiableList(Arrays.asList(
                new KeyChoice(0x3A, "F1"), new KeyChoice(0x3B, "F2"), new KeyChoice(0x3C, "F3"),
                new KeyChoice(0x3D, "F4"), new KeyChoice(0x3E, "F5"), new KeyChoice(0x3F, "F6"),
                new KeyChoice(0x40, "F7"), new KeyChoice(0x41, "F8"), new KeyChoice(0x42, "F9"),
                new KeyChoice(0x43, "F10"), new KeyChoice(0x44, "F11"), new KeyChoice(0x45, "F12")
            ))
        )
    ));

    private TabletExpressKeys() {}

    static List<KeyChoiceGroup> pickerGroupsForSlot(KeySlot slot) {
        if (slot != null && ACTION_KEY_HOLD.equals(slot.actionType)) {
            final List<KeyChoiceGroup> out = new ArrayList<>(PICKER_GROUPS.size() + 1);
            out.add(HOLD_MOD_GROUP);
            out.addAll(PICKER_GROUPS);
            return out;
        }
        return PICKER_GROUPS;
    }

    private static KeyChoice findKeyChoiceByUsage(int usage, boolean includeModifiers) {
        if (includeModifiers) {
            for (final KeyChoice ch : HOLD_MOD_GROUP.choices) {
                if (!ch.usePrimaryMod && ch.usage == usage) {
                    return ch;
                }
            }
        }
        for (final KeyChoiceGroup group : PICKER_GROUPS) {
            for (final KeyChoice ch : group.choices) {
                if (ch.usage == usage) {
                    return ch;
                }
            }
        }
        return null;
    }

    static boolean isSupportedUsage(int usage, String actionType, boolean usePrimaryMod) {
        if (ACTION_ERASER_TOGGLE.equals(actionType) || ACTION_PEN_SECONDARY_HOLD.equals(actionType)) {
            return true;
        }
        if (ACTION_KEY_HOLD.equals(actionType) && usePrimaryMod && usage == 0) {
            return true;
        }
        return findKeyChoiceByUsage(usage, ACTION_KEY_HOLD.equals(actionType)) != null;
    }

    static int modBitForUsage(int usage) {
        if (usage == HID_KEY_LSHIFT || usage == 0xE5) {
            return HID_MOD_SHIFT;
        }
        if (usage == HID_KEY_LCTRL || usage == 0xE4) {
            return HID_MOD_CTRL;
        }
        if (usage == HID_KEY_LALT || usage == 0xE6) {
            return HID_MOD_ALT;
        }
        if (usage == HID_KEY_LMETA || usage == 0xE7) {
            return HID_MOD_META;
        }
        return 0;
    }

    static String sanitizeKeyLabel(String raw, String fallback) {
        final String trimmed = raw != null ? raw.trim() : "";
        if (trimmed.isEmpty()) {
            return fallback != null ? fallback : "按键";
        }
        return trimmed.length() > MAX_LABEL_LEN ? trimmed.substring(0, MAX_LABEL_LEN) : trimmed;
    }

    static String sanitizeProfileName(String raw, String fallback) {
        final String trimmed = raw != null ? raw.trim() : "";
        if (trimmed.isEmpty()) {
            return fallback != null ? fallback : "自定义方案";
        }
        return trimmed.length() > MAX_PROFILE_NAME_LEN
            ? trimmed.substring(0, MAX_PROFILE_NAME_LEN)
            : trimmed;
    }

    static String keyShortLabel(int usage, boolean isMac, boolean usePrimaryMod) {
        if (usePrimaryMod && usage == 0) {
            return isMac ? "⌘" : "Ctrl";
        }
        if (usage == HID_KEY_LSHIFT) {
            return "Shift";
        }
        if (usage == HID_KEY_LALT) {
            return isMac ? "Opt" : "Alt";
        }
        if (usage == HID_KEY_LCTRL) {
            return isMac ? "⌃" : "Ctrl";
        }
        if (usage == HID_KEY_LMETA) {
            return isMac ? "⌘" : "Win";
        }
        if (usage == 0x28) {
            return isMac ? "Return" : "Enter";
        }
        if (usage == 0x2A) {
            return isMac ? "⌫" : "Bksp";
        }
        if (usage == 0x52) return "↑";
        if (usage == 0x51) return "↓";
        if (usage == 0x50) return "←";
        if (usage == 0x4F) return "→";
        final KeyChoice found = findKeyChoiceByUsage(usage, true);
        return found != null ? found.label : "Key";
    }

    static ResolvedTapCombo resolveEffectiveTap(KeySlot slot, boolean isMac) {
        boolean usePrimary = effectiveTapUsePrimaryMod(slot, isMac);
        int mask = effectiveTapModMask(slot, isMac);
        int usage = effectiveTapHidUsage(slot, isMac);
        if (usePrimary) {
            mask |= isMac ? HID_MOD_META : HID_MOD_CTRL;
        }
        return new ResolvedTapCombo(mask, usage);
    }

    static boolean effectiveTapUsePrimaryMod(KeySlot slot, boolean isMac) {
        if (!isMac && slot.winOverride != null) {
            return slot.winOverride.usePrimaryMod;
        }
        return slot.usePrimaryMod;
    }

    static int effectiveTapModMask(KeySlot slot, boolean isMac) {
        final int raw = (!isMac && slot.winOverride != null) ? slot.winOverride.modMask : slot.modMask;
        return raw & ALL_MOD_MASK;
    }

    static int effectiveTapHidUsage(KeySlot slot, boolean isMac) {
        if (!isMac && slot.winOverride != null) {
            return slot.winOverride.hidUsage;
        }
        return slot.hidUsage;
    }

    static void materializeWinOverrideIfNeeded(KeySlot slot, boolean isMac) {
        if (slot == null || isMac || slot.winOverride == null) {
            return;
        }
        slot.usePrimaryMod = slot.winOverride.usePrimaryMod;
        slot.modMask = slot.winOverride.modMask & ALL_MOD_MASK;
        slot.hidUsage = slot.winOverride.hidUsage;
        slot.winOverride = null;
    }

    static void applyActionTypeChange(KeySlot slot, String actionType) {
        if (slot == null) {
            return;
        }
        final String normalized = normalizeActionType(actionType);
        if (normalized == null) {
            return;
        }
        slot.actionType = normalized;
        slot.winOverride = null;
        if (ACTION_ERASER_TOGGLE.equals(normalized)
                || ACTION_PEN_SECONDARY_HOLD.equals(normalized)) {
            slot.usePrimaryMod = false;
            slot.modMask = 0;
            slot.hidUsage = 0;
            slot.repeatOnHold = false;
        } else if (ACTION_KEY_HOLD.equals(normalized)) {
            slot.modMask = 0;
            slot.repeatOnHold = false;
            if (isSupportedUsage(slot.hidUsage, ACTION_KEY_HOLD, false)) {
                slot.usePrimaryMod = false;
            } else if (slot.usePrimaryMod) {
                slot.hidUsage = 0;
            } else {
                slot.usePrimaryMod = false;
                slot.hidUsage = HID_KEY_SPACE;
            }
        } else {
            if (!isSupportedUsage(slot.hidUsage, ACTION_KEY_TAP, false)) {
                slot.hidUsage = HID_KEY_Z;
            }
        }
    }

    static int resolveHoldUsage(KeySlot slot, boolean isMac) {
        if (slot.usePrimaryMod && slot.hidUsage == 0) {
            return isMac ? HID_KEY_LMETA : HID_KEY_LCTRL;
        }
        return slot.hidUsage;
    }

    static String formatShortcut(KeySlot slot, boolean isMac) {
        if (ACTION_ERASER_TOGGLE.equals(slot.actionType)) {
            return "切换";
        }
        if (ACTION_PEN_SECONDARY_HOLD.equals(slot.actionType)) {
            return "笔右键";
        }
        if (ACTION_KEY_HOLD.equals(slot.actionType)) {
            return keyShortLabel(slot.hidUsage, isMac, slot.usePrimaryMod);
        }
        final ResolvedTapCombo resolved = resolveEffectiveTap(slot, isMac);
        final String keyText = keyShortLabel(resolved.hidUsage, isMac, false);
        if (isMac) {
            final StringBuilder prefix = new StringBuilder();
            if ((resolved.modMask & HID_MOD_CTRL) != 0) prefix.append("⌃");
            if ((resolved.modMask & HID_MOD_ALT) != 0) prefix.append("⌥");
            if ((resolved.modMask & HID_MOD_SHIFT) != 0) prefix.append("⇧");
            if ((resolved.modMask & HID_MOD_META) != 0) prefix.append("⌘");
            return prefix.append(keyText).toString();
        }
        final List<String> parts = new ArrayList<>();
        if ((resolved.modMask & HID_MOD_CTRL) != 0) parts.add("Ctrl");
        if ((resolved.modMask & HID_MOD_ALT) != 0) parts.add("Alt");
        if ((resolved.modMask & HID_MOD_SHIFT) != 0) parts.add("Shift");
        if ((resolved.modMask & HID_MOD_META) != 0) parts.add("Win");
        parts.add(keyText);
        return String.join("+", parts);
    }

    static String formatSidebarSubLabel(KeySlot slot, boolean isMac,
                                        boolean softwareEraser, boolean isHeld) {
        if (ACTION_ERASER_TOGGLE.equals(slot.actionType)) {
            return softwareEraser ? "已开启" : "切换";
        }
        if (ACTION_PEN_SECONDARY_HOLD.equals(slot.actionType)) {
            return isHeld ? "按住中" : "笔右键";
        }
        return formatShortcut(slot, isMac);
    }

    static String actionTypeDisplayName(String actionType) {
        if (ACTION_KEY_TAP.equals(actionType)) return "组合键";
        if (ACTION_KEY_HOLD.equals(actionType)) return "按住";
        if (ACTION_ERASER_TOGGLE.equals(actionType)) return "软橡皮";
        return "笔右键";
    }

    private static KeySlot makeRedoSlot(String id) {
        return new KeySlot(
            id, "重做", ACTION_KEY_TAP, true, HID_MOD_SHIFT, HID_KEY_Z, false,
            new WinOverride(false, HID_MOD_CTRL, HID_KEY_Y));
    }

    private static KeySlot makeUndoSlot(String id) {
        return new KeySlot(id, "撤销", ACTION_KEY_TAP, true, 0, HID_KEY_Z, false, null);
    }

    static Profile createBuiltInProfileById(String profileId) {
        if ("general_drawing".equals(profileId)) {
            final List<KeySlot> keys = new ArrayList<>(Arrays.asList(
                makeUndoSlot("undo"),
                makeRedoSlot("redo"),
                new KeySlot("space", "抓手", ACTION_KEY_HOLD, false, 0, HID_KEY_SPACE, false, null),
                new KeySlot("brush_dec", "缩笔", ACTION_KEY_TAP, false, 0, HID_KEY_LBRACKET, true, null),
                new KeySlot("brush_inc", "扩笔", ACTION_KEY_TAP, false, 0, HID_KEY_RBRACKET, true, null),
                new KeySlot("eraser", "橡皮", ACTION_ERASER_TOGGLE, false, 0, 0, false, null),
                new KeySlot("shift", "Shift", ACTION_KEY_HOLD, false, 0, HID_KEY_LSHIFT, false, null),
                new KeySlot("alt", "吸色", ACTION_KEY_HOLD, false, 0, HID_KEY_LALT, false, null),
                new KeySlot("pen_secondary", "笔右键", ACTION_PEN_SECONDARY_HOLD, false, 0, 0, false, null)
            ));
            return new Profile("general_drawing", "通用绘画", true, keys);
        }
        if ("notes_annotation".equals(profileId)) {
            final List<KeySlot> keys = new ArrayList<>(Arrays.asList(
                makeUndoSlot("undo"),
                makeRedoSlot("redo"),
                new KeySlot("eraser", "橡皮", ACTION_ERASER_TOGGLE, false, 0, 0, false, null),
                new KeySlot("pen_secondary", "笔右键", ACTION_PEN_SECONDARY_HOLD, false, 0, 0, false, null),
                new KeySlot("zoom_out", "缩小", ACTION_KEY_TAP, true, 0, HID_KEY_MINUS, false, null),
                new KeySlot("zoom_in", "放大", ACTION_KEY_TAP, true, 0, HID_KEY_EQUAL, false, null),
                new KeySlot("space", "抓手", ACTION_KEY_HOLD, false, 0, HID_KEY_SPACE, false, null)
            ));
            return new Profile("notes_annotation", "笔记批注", true, keys);
        }
        if ("design_general".equals(profileId)) {
            final List<KeySlot> keys = new ArrayList<>(Arrays.asList(
                makeUndoSlot("undo"),
                makeRedoSlot("redo"),
                new KeySlot("copy", "复制", ACTION_KEY_TAP, true, 0, HID_KEY_C, false, null),
                new KeySlot("paste", "粘贴", ACTION_KEY_TAP, true, 0, HID_KEY_V, false, null),
                new KeySlot("space", "抓手", ACTION_KEY_HOLD, false, 0, HID_KEY_SPACE, false, null),
                new KeySlot("shift", "Shift", ACTION_KEY_HOLD, false, 0, HID_KEY_LSHIFT, false, null),
                new KeySlot("alt", "Alt", ACTION_KEY_HOLD, false, 0, HID_KEY_LALT, false, null),
                new KeySlot("primary", "主修饰", ACTION_KEY_HOLD, true, 0, 0, false, null)
            ));
            return new Profile("design_general", "设计 / 通用", true, keys);
        }
        return null;
    }

    static Config createDefaultConfig() {
        final Profile p1 = createBuiltInProfileById("general_drawing");
        final Profile p2 = createBuiltInProfileById("notes_annotation");
        final Profile p3 = createBuiltInProfileById("design_general");
        final List<Profile> list = new ArrayList<>(3);
        list.add(p1);
        list.add(p2);
        list.add(p3);
        return new Config(SCHEMA_VERSION, p1.id, list);
    }

    static WinOverride cloneWinOverride(WinOverride src) {
        return src != null ? new WinOverride(src.usePrimaryMod, src.modMask, src.hidUsage) : null;
    }

    static KeySlot cloneSlot(KeySlot slot) {
        return new KeySlot(
            slot.id, slot.label, slot.actionType, slot.usePrimaryMod,
            slot.modMask, slot.hidUsage, slot.repeatOnHold,
            cloneWinOverride(slot.winOverride));
    }

    static Profile cloneProfile(Profile profile) {
        final List<KeySlot> keys = new ArrayList<>(profile.keys.size());
        for (final KeySlot s : profile.keys) {
            keys.add(cloneSlot(s));
        }
        return new Profile(profile.id, profile.name, profile.isBuiltIn, keys);
    }

    static Config cloneConfig(Config config) {
        final List<Profile> profiles = new ArrayList<>(config.profiles.size());
        for (final Profile p : config.profiles) {
            profiles.add(cloneProfile(p));
        }
        return new Config(config.schemaVersion, config.activeProfileId, profiles);
    }

    static int findProfileIndexById(Config config, String profileId) {
        if (config == null || config.profiles == null || profileId == null) {
            return -1;
        }
        for (int i = 0; i < config.profiles.size(); ++i) {
            if (profileId.equals(config.profiles.get(i).id)) {
                return i;
            }
        }
        return -1;
    }

    static Profile getActiveProfile(Config config) {
        final int idx = findProfileIndexById(config, config.activeProfileId);
        if (idx >= 0) {
            return config.profiles.get(idx);
        }
        return config.profiles.get(0);
    }

    static KeySlot createNewSlot(List<KeySlot> existingSlots) {
        final Set<String> usedIds = new HashSet<>();
        if (existingSlots != null) {
            for (final KeySlot s : existingSlots) {
                usedIds.add(s.id);
            }
        }
        long seq = ID_SEQ.getAndIncrement();
        final long baseMs = System.currentTimeMillis();
        String candidate = "key_" + baseMs + "_" + seq;
        while (usedIds.contains(candidate)) {
            seq = ID_SEQ.getAndIncrement();
            candidate = "key_" + baseMs + "_" + seq;
        }
        return new KeySlot(candidate, "新按键", ACTION_KEY_TAP, false, 0, HID_KEY_E, false, null);
    }

    private static String allocateUniqueCustomProfileId(Config config) {
        final long baseMs = System.currentTimeMillis();
        String newId = "custom_" + baseMs + "_" + ID_SEQ.getAndIncrement();
        while (findProfileIndexById(config, newId) >= 0) {
            newId = "custom_" + baseMs + "_" + ID_SEQ.getAndIncrement();
        }
        return newId;
    }

    private static boolean hasProfileName(Config config, String candidate) {
        for (final Profile p : config.profiles) {
            if (candidate.equals(p.name)) {
                return true;
            }
        }
        return false;
    }

    static String generateUniqueProfileName(Config config, String baseName) {
        final String cleanBase = sanitizeProfileName(baseName, "新场景");
        if (!hasProfileName(config, cleanBase)) {
            return cleanBase;
        }
        for (int i = 2; i <= MAX_PROFILES + 2; ++i) {
            final String suffix = " " + i;
            final int maxBaseLen = Math.max(1, MAX_PROFILE_NAME_LEN - suffix.length());
            final String trimmedBase = (cleanBase.length() > maxBaseLen
                ? cleanBase.substring(0, maxBaseLen)
                : cleanBase).trim();
            final String candidate = sanitizeProfileName(trimmedBase + suffix, cleanBase);
            if (!hasProfileName(config, candidate)) {
                return candidate;
            }
        }
        return cleanBase;
    }

    static Config createBlankProfileInConfig(Config config, String customName) {
        if (config.profiles.size() >= MAX_PROFILES) {
            return config;
        }
        final String newId = allocateUniqueCustomProfileId(config);
        final String name = (customName != null && !customName.trim().isEmpty())
            ? sanitizeProfileName(customName, "新场景")
            : generateUniqueProfileName(config, "新场景");
        final List<KeySlot> initialKeys = new ArrayList<>(1);
        initialKeys.add(makeUndoSlot("undo"));
        final Profile created = new Profile(newId, name, false, initialKeys);
        final Config next = cloneConfig(config);
        next.profiles.add(created);
        next.activeProfileId = created.id;
        return next;
    }

    static Config duplicateProfileInConfig(Config config, String sourceProfileId, String customName) {
        if (config.profiles.size() >= MAX_PROFILES) {
            return config;
        }
        final int srcIdx = findProfileIndexById(config, sourceProfileId);
        final Profile src = srcIdx >= 0 ? config.profiles.get(srcIdx) : config.profiles.get(0);
        final String newId = allocateUniqueCustomProfileId(config);
        final Profile copied = cloneProfile(src);
        copied.id = newId;
        copied.isBuiltIn = false;
        copied.name = (customName != null && !customName.trim().isEmpty())
            ? sanitizeProfileName(customName, "自定义方案")
            : generateUniqueProfileName(config, src.name + " 副本");
        final Config next = cloneConfig(config);
        next.profiles.add(copied);
        next.activeProfileId = copied.id;
        return next;
    }

    static Config renameProfileInConfig(Config config, String profileId, String nextName) {
        final int idx = findProfileIndexById(config, profileId);
        if (idx < 0) {
            return config;
        }
        final Config next = cloneConfig(config);
        final Profile p = next.profiles.get(idx);
        p.name = sanitizeProfileName(nextName, p.name);
        return next;
    }

    static Config deleteCustomProfileInConfig(Config config, String profileId) {
        final int idx = findProfileIndexById(config, profileId);
        if (idx < 0 || config.profiles.size() <= 1 || config.profiles.get(idx).isBuiltIn) {
            return config;
        }
        final Config next = cloneConfig(config);
        next.profiles.remove(idx);
        if (profileId.equals(next.activeProfileId)) {
            final int fallbackIdx = Math.max(0, idx - 1);
            next.activeProfileId = next.profiles.get(fallbackIdx).id;
        }
        return next;
    }

    static Config restoreSingleBuiltInProfile(Config config, String profileId) {
        final Profile factory = createBuiltInProfileById(profileId);
        if (factory == null) {
            return config;
        }
        final Config next = cloneConfig(config);
        final int idx = findProfileIndexById(next, profileId);
        if (idx >= 0) {
            next.profiles.set(idx, factory);
        } else {
            while (next.profiles.size() >= MAX_PROFILES) {
                int removeIdx = -1;
                for (int i = next.profiles.size() - 1; i >= 0; --i) {
                    if (!next.profiles.get(i).isBuiltIn) {
                        removeIdx = i;
                        break;
                    }
                }
                if (removeIdx < 0) {
                    break;
                }
                next.profiles.remove(removeIdx);
            }
            if (next.profiles.size() < MAX_PROFILES) {
                next.profiles.add(factory);
            }
        }
        return next;
    }

    static Config restoreAllBuiltInProfiles(Config config) {
        final List<Profile> restored = new ArrayList<>();
        final Set<String> builtInSet = new HashSet<>(Arrays.asList(BUILT_IN_IDS));
        for (final String bid : BUILT_IN_IDS) {
            final Profile factory = createBuiltInProfileById(bid);
            if (factory != null) {
                restored.add(factory);
            }
        }
        for (int i = 0; i < config.profiles.size() && restored.size() < MAX_PROFILES; ++i) {
            final Profile profile = config.profiles.get(i);
            if (!profile.isBuiltIn && !builtInSet.contains(profile.id)) {
                restored.add(cloneProfile(profile));
            }
        }
        String activeId = restored.get(0).id;
        for (final Profile p : restored) {
            if (p.id.equals(config.activeProfileId)) {
                activeId = p.id;
                break;
            }
        }
        return new Config(SCHEMA_VERSION, activeId, restored);
    }

    // ---- Pure Java JSON serialization (zero org.json dependency) ----

    private static void appendJsonString(StringBuilder sb, String value) {
        sb.append('"');
        if (value != null) {
            for (int i = 0; i < value.length(); ++i) {
                final char ch = value.charAt(i);
                switch (ch) {
                    case '"': sb.append("\\\""); break;
                    case '\\': sb.append("\\\\"); break;
                    case '\b': sb.append("\\b"); break;
                    case '\f': sb.append("\\f"); break;
                    case '\n': sb.append("\\n"); break;
                    case '\r': sb.append("\\r"); break;
                    case '\t': sb.append("\\t"); break;
                    default:
                        if (ch < 0x20) {
                            sb.append(String.format("\\u%04x", (int) ch));
                        } else {
                            sb.append(ch);
                        }
                        break;
                }
            }
        }
        sb.append('"');
    }

    static String serializeConfig(Config config) {
        final Config safe = config != null ? config : createDefaultConfig();
        final StringBuilder sb = new StringBuilder(1024);
        sb.append("{\"schemaVersion\":").append(safe.schemaVersion);
        sb.append(",\"activeProfileId\":");
        appendJsonString(sb, safe.activeProfileId);
        sb.append(",\"profiles\":[");
        for (int i = 0; i < safe.profiles.size(); ++i) {
            if (i > 0) sb.append(',');
            final Profile p = safe.profiles.get(i);
            sb.append("{\"id\":");
            appendJsonString(sb, p.id);
            sb.append(",\"name\":");
            appendJsonString(sb, p.name);
            sb.append(",\"isBuiltIn\":").append(p.isBuiltIn ? "true" : "false");
            sb.append(",\"keys\":[");
            for (int k = 0; k < p.keys.size(); ++k) {
                if (k > 0) sb.append(',');
                final KeySlot s = p.keys.get(k);
                sb.append("{\"id\":");
                appendJsonString(sb, s.id);
                sb.append(",\"label\":");
                appendJsonString(sb, s.label);
                sb.append(",\"actionType\":");
                appendJsonString(sb, s.actionType);
                sb.append(",\"usePrimaryMod\":").append(s.usePrimaryMod ? "true" : "false");
                sb.append(",\"modMask\":").append(s.modMask);
                sb.append(",\"hidUsage\":").append(s.hidUsage);
                sb.append(",\"repeatOnHold\":").append(s.repeatOnHold ? "true" : "false");
                if (s.winOverride != null) {
                    sb.append(",\"winOverride\":{\"usePrimaryMod\":")
                        .append(s.winOverride.usePrimaryMod ? "true" : "false")
                        .append(",\"modMask\":").append(s.winOverride.modMask)
                        .append(",\"hidUsage\":").append(s.winOverride.hidUsage)
                        .append('}');
                }
                sb.append('}');
            }
            sb.append("]}");
        }
        sb.append("]}");
        return sb.toString();
    }

    // ---- Pure Java JSON parser & strict repair ----

    private static final class JsonParser {
        private final String src;
        private final int len;
        private int pos;
        private int depth;

        JsonParser(String src) {
            if (src.length() > MAX_JSON_LENGTH) {
                throw new IllegalArgumentException("json exceeds max length");
            }
            this.src = src;
            this.len = src.length();
        }

        Object parse() {
            skipWs();
            final Object val = readValue();
            skipWs();
            if (pos != len) {
                throw new IllegalArgumentException("trailing json tokens");
            }
            return val;
        }

        private void skipWs() {
            while (pos < len) {
                final char c = src.charAt(pos);
                if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                    ++pos;
                } else {
                    break;
                }
            }
        }

        private Object readValue() {
            skipWs();
            if (pos >= len) {
                throw new IllegalArgumentException("unexpected eof");
            }
            final char c = src.charAt(pos);
            if (c == '{') return readObject();
            if (c == '[') return readArray();
            if (c == '"') return readString();
            if (c == 't' && src.startsWith("true", pos)) {
                pos += 4;
                return Boolean.TRUE;
            }
            if (c == 'f' && src.startsWith("false", pos)) {
                pos += 5;
                return Boolean.FALSE;
            }
            if (c == 'n' && src.startsWith("null", pos)) {
                pos += 4;
                return null;
            }
            if (c == '-' || (c >= '0' && c <= '9')) {
                return readNumber();
            }
            throw new IllegalArgumentException("unexpected char at " + pos);
        }

        private Map<String, Object> readObject() {
            if (++depth > MAX_JSON_DEPTH) {
                throw new IllegalArgumentException("json nesting too deep");
            }
            try {
                ++pos; // '{'
                skipWs();
                final Map<String, Object> map = new LinkedHashMap<>();
                if (pos < len && src.charAt(pos) == '}') {
                    ++pos;
                    return map;
                }
                while (pos < len) {
                    skipWs();
                    if (pos >= len || src.charAt(pos) != '"') {
                        throw new IllegalArgumentException("expected object key");
                    }
                    final String key = readString();
                    skipWs();
                    if (pos >= len || src.charAt(pos) != ':') {
                        throw new IllegalArgumentException("expected ':'");
                    }
                    ++pos;
                    map.put(key, readValue());
                    skipWs();
                    if (pos >= len) {
                        throw new IllegalArgumentException("unterminated object");
                    }
                    final char sep = src.charAt(pos++);
                    if (sep == '}') {
                        return map;
                    }
                    if (sep != ',') {
                        throw new IllegalArgumentException("expected ',' or '}'");
                    }
                }
                throw new IllegalArgumentException("unterminated object");
            } finally {
                --depth;
            }
        }

        private List<Object> readArray() {
            if (++depth > MAX_JSON_DEPTH) {
                throw new IllegalArgumentException("json nesting too deep");
            }
            try {
                ++pos; // '['
                skipWs();
                final List<Object> list = new ArrayList<>();
                if (pos < len && src.charAt(pos) == ']') {
                    ++pos;
                    return list;
                }
                while (pos < len) {
                    list.add(readValue());
                    skipWs();
                    if (pos >= len) {
                        throw new IllegalArgumentException("unterminated array");
                    }
                    final char sep = src.charAt(pos++);
                    if (sep == ']') {
                        return list;
                    }
                    if (sep != ',') {
                        throw new IllegalArgumentException("expected ',' or ']'");
                    }
                }
                throw new IllegalArgumentException("unterminated array");
            } finally {
                --depth;
            }
        }

        private String readString() {
            ++pos; // '"'
            final StringBuilder sb = new StringBuilder();
            while (pos < len) {
                final char c = src.charAt(pos++);
                if (c == '"') {
                    return sb.toString();
                }
                if (c == '\\') {
                    if (pos >= len) {
                        throw new IllegalArgumentException("unterminated escape");
                    }
                    final char esc = src.charAt(pos++);
                    switch (esc) {
                        case '"': sb.append('"'); break;
                        case '\\': sb.append('\\'); break;
                        case '/': sb.append('/'); break;
                        case 'b': sb.append('\b'); break;
                        case 'f': sb.append('\f'); break;
                        case 'n': sb.append('\n'); break;
                        case 'r': sb.append('\r'); break;
                        case 't': sb.append('\t'); break;
                        case 'u': {
                            if (pos + 4 > len) {
                                throw new IllegalArgumentException("bad unicode escape");
                            }
                            int codeUnit = 0;
                            for (int j = 0; j < 4; ++j) {
                                final char h = src.charAt(pos + j);
                                final int digit;
                                if (h >= '0' && h <= '9') {
                                    digit = h - '0';
                                } else if (h >= 'a' && h <= 'f') {
                                    digit = 10 + (h - 'a');
                                } else if (h >= 'A' && h <= 'F') {
                                    digit = 10 + (h - 'A');
                                } else {
                                    throw new IllegalArgumentException("bad unicode escape");
                                }
                                codeUnit = (codeUnit << 4) | digit;
                            }
                            sb.append((char) codeUnit);
                            pos += 4;
                            break;
                        }
                        default:
                            throw new IllegalArgumentException("invalid escape: " + esc);
                    }
                } else if (c < 0x20) {
                    throw new IllegalArgumentException("unescaped control char");
                } else {
                    sb.append(c);
                }
            }
            throw new IllegalArgumentException("unterminated string");
        }

        private Number readNumber() {
            final int start = pos;
            while (pos < len) {
                final char c = src.charAt(pos);
                if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E') {
                    ++pos;
                } else {
                    break;
                }
            }
            return Double.valueOf(src.substring(start, pos));
        }
    }

    private static String asString(Object o) {
        return (o instanceof String) ? (String) o : null;
    }

    private static boolean asBoolean(Object o) {
        return (o instanceof Boolean) && ((Boolean) o).booleanValue();
    }

    private static Integer asInt(Object o) {
        if (!(o instanceof Number)) {
            return null;
        }
        final double d = ((Number) o).doubleValue();
        if (!Double.isFinite(d)
                || d != Math.rint(d)
                || d < (double) Integer.MIN_VALUE
                || d > (double) Integer.MAX_VALUE) {
            return null;
        }
        return (int) d;
    }

    @SuppressWarnings("unchecked")
    private static Map<String, Object> asObject(Object o) {
        return (o instanceof Map) ? (Map<String, Object>) o : null;
    }

    @SuppressWarnings("unchecked")
    private static List<Object> asArray(Object o) {
        return (o instanceof List) ? (List<Object>) o : null;
    }

    private static String normalizeActionType(String raw) {
        if (ACTION_KEY_TAP.equals(raw)
                || ACTION_KEY_HOLD.equals(raw)
                || ACTION_ERASER_TOGGLE.equals(raw)
                || ACTION_PEN_SECONDARY_HOLD.equals(raw)) {
            return raw;
        }
        return null;
    }

    private static WinOverride parseWinOverride(Map<String, Object> raw) {
        if (raw == null) {
            return null;
        }
        final Integer usageObj = asInt(raw.get("hidUsage"));
        if (usageObj == null || !isSupportedUsage(usageObj, ACTION_KEY_TAP, false)) {
            return null;
        }
        final Integer maskObj = asInt(raw.get("modMask"));
        final int mask = maskObj != null ? (maskObj & ALL_MOD_MASK) : 0;
        return new WinOverride(asBoolean(raw.get("usePrimaryMod")), mask, usageObj);
    }

    private static KeySlot parseKeySlot(Map<String, Object> raw, Set<String> seenIds, int fallbackIndex) {
        if (raw == null) {
            return null;
        }
        final String actionType = normalizeActionType(asString(raw.get("actionType")));
        if (actionType == null) {
            return null;
        }
        boolean usePrimaryMod = asBoolean(raw.get("usePrimaryMod"));
        final Integer usageObj = asInt(raw.get("hidUsage"));
        int hidUsage = usageObj != null ? usageObj : 0;
        if (ACTION_ERASER_TOGGLE.equals(actionType) || ACTION_PEN_SECONDARY_HOLD.equals(actionType)) {
            usePrimaryMod = false;
            hidUsage = 0;
        } else if (!isSupportedUsage(hidUsage, actionType, usePrimaryMod)) {
            hidUsage = ACTION_KEY_HOLD.equals(actionType) ? HID_KEY_SPACE : HID_KEY_Z;
            if (ACTION_KEY_HOLD.equals(actionType)) {
                usePrimaryMod = false;
            }
        } else if (ACTION_KEY_HOLD.equals(actionType) && hidUsage != 0) {
            usePrimaryMod = false;
        }
        final Integer modMaskObj = asInt(raw.get("modMask"));
        final int modMask = (ACTION_KEY_TAP.equals(actionType) && modMaskObj != null)
            ? (modMaskObj & ALL_MOD_MASK)
            : 0;
        final boolean repeatOnHold = ACTION_KEY_TAP.equals(actionType) && asBoolean(raw.get("repeatOnHold"));

        final String rawId = asString(raw.get("id"));
        String slotId = rawId != null ? rawId.trim() : "";
        if (slotId.isEmpty() || seenIds.contains(slotId)) {
            int seq = seenIds.size();
            slotId = "slot_" + fallbackIndex + "_" + seq;
            while (seenIds.contains(slotId)) {
                ++seq;
                slotId = "slot_" + fallbackIndex + "_" + seq;
            }
        }
        seenIds.add(slotId);

        final String fallbackLabel = ACTION_ERASER_TOGGLE.equals(actionType)
            ? "橡皮"
            : (ACTION_PEN_SECONDARY_HOLD.equals(actionType)
                ? "笔右键"
                : keyShortLabel(hidUsage, true, usePrimaryMod));
        final String label = sanitizeKeyLabel(asString(raw.get("label")), fallbackLabel);
        final WinOverride winOverride = ACTION_KEY_TAP.equals(actionType)
            ? parseWinOverride(asObject(raw.get("winOverride")))
            : null;

        return new KeySlot(
            slotId, label, actionType, usePrimaryMod, modMask, hidUsage, repeatOnHold, winOverride);
    }

    static Config parseConfigJson(String raw) {
        if (raw == null || raw.trim().isEmpty()) {
            return createDefaultConfig();
        }
        try {
            final Map<String, Object> root = asObject(new JsonParser(raw).parse());
            if (root == null) {
                return createDefaultConfig();
            }
            final Integer schemaVer = asInt(root.get("schemaVersion"));
            final List<Object> rawProfiles = asArray(root.get("profiles"));
            if (schemaVer == null || schemaVer != SCHEMA_VERSION || rawProfiles == null) {
                return createDefaultConfig();
            }

            final Set<String> builtInSet = new HashSet<>(Arrays.asList(BUILT_IN_IDS));
            final List<Profile> profiles = new ArrayList<>();
            final Set<String> seenProfileIds = new HashSet<>();
            final int maxCustomProfiles = Math.max(0, MAX_PROFILES - BUILT_IN_IDS.length);
            int customCount = 0;

            for (int i = 0; i < rawProfiles.size() && profiles.size() < MAX_PROFILES; ++i) {
                final Map<String, Object> rp = asObject(rawProfiles.get(i));
                if (rp == null) {
                    continue;
                }
                final String rawPid = asString(rp.get("id"));
                final String pid = rawPid != null ? rawPid.trim() : "";
                if (pid.isEmpty() || seenProfileIds.contains(pid)) {
                    continue;
                }
                final boolean isBuiltIn = builtInSet.contains(pid);
                if (!isBuiltIn && customCount >= maxCustomProfiles) {
                    continue;
                }
                final Profile factoryProfile = createBuiltInProfileById(pid);
                final String defaultName = factoryProfile != null ? factoryProfile.name : "自定义方案";
                final String name = sanitizeProfileName(asString(rp.get("name")), defaultName);

                final List<KeySlot> slots = new ArrayList<>();
                final Set<String> seenSlotIds = new HashSet<>();
                final List<Object> rawKeys = asArray(rp.get("keys"));
                if (rawKeys != null) {
                    for (int k = 0; k < rawKeys.size() && slots.size() < MAX_SLOTS; ++k) {
                        final KeySlot parsed = parseKeySlot(asObject(rawKeys.get(k)), seenSlotIds, k + 1);
                        if (parsed != null) {
                            slots.add(parsed);
                        }
                    }
                }
                if (slots.size() < MIN_SLOTS) {
                    if (factoryProfile != null) {
                        for (final KeySlot fs : factoryProfile.keys) {
                            slots.add(cloneSlot(fs));
                        }
                    } else {
                        slots.add(makeUndoSlot("undo"));
                    }
                }
                seenProfileIds.add(pid);
                if (!isBuiltIn) {
                    ++customCount;
                }
                profiles.add(new Profile(pid, name, isBuiltIn, slots));
            }

            // Ensure all 3 built-in profiles exist even if partially missing in stored payload.
            for (int b = 0; b < BUILT_IN_IDS.length; ++b) {
                final String bid = BUILT_IN_IDS[b];
                if (!seenProfileIds.contains(bid)) {
                    final Profile factory = createBuiltInProfileById(bid);
                    if (factory != null && profiles.size() < MAX_PROFILES) {
                        profiles.add(Math.min(b, profiles.size()), factory);
                        seenProfileIds.add(bid);
                    }
                }
            }

            if (profiles.isEmpty()) {
                return createDefaultConfig();
            }

            final String rawActive = asString(root.get("activeProfileId"));
            final String activeCandidate = rawActive != null ? rawActive.trim() : "";
            String resolvedActive = profiles.get(0).id;
            for (final Profile p : profiles) {
                if (p.id.equals(activeCandidate)) {
                    resolvedActive = activeCandidate;
                    break;
                }
            }
            return new Config(SCHEMA_VERSION, resolvedActive, profiles);
        } catch (Exception ignored) {
            return createDefaultConfig();
        }
    }
}
