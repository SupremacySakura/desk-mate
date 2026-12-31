package dev.deskmate.client;

import android.content.Context;
import android.os.Build;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;

import java.util.ArrayList;
import java.util.List;

/**
 * USB HID Keyboard & Trackpad wire constants, MacBook Air 14.5u 5/6-row key
 * layout definitions (macOS & Windows), Fn combo mappings, and haptic helpers.
 * Mirrors HarmonyOS KeyboardLayout.ets.
 */
final class KeyboardLayout {
    static final int HID_FLAG_KEY_DOWN = 0x0001;
    static final int HID_FLAG_KEY_REPEAT = 0x0002;
    static final int HID_FLAG_CONSUMER_PAGE = 0x0004;
    static final int HID_FLAG_RELEASE_ALL = 0x0008;
    static final int HID_MOD_SHIFT = 0x0010;
    static final int HID_MOD_CTRL = 0x0020;
    static final int HID_MOD_ALT = 0x0040;
    static final int HID_MOD_META = 0x0080;

    static final int HID_USAGE_FN = 0xFF;

    static final int TP_KIND_DOWN = 1;
    static final int TP_KIND_MOVE = 2;
    static final int TP_KIND_UP = 3;
    static final int TP_KIND_CANCEL = 4;
    static final int KEY_KIND = 6;
    static final int MOUSE_KIND = 8;

    static final int MOUSE_ACTION_MOVE = 1;
    static final int MOUSE_ACTION_BUTTON_DOWN = 2;
    static final int MOUSE_ACTION_BUTTON_UP = 3;
    static final int MOUSE_ACTION_SCROLL = 4;
    static final int MOUSE_ACTION_RELEASE_ALL = 5;

    static final int MOUSE_BUTTON_LEFT = 1;
    static final int MOUSE_BUTTON_RIGHT = 2;
    static final int MOUSE_BUTTON_MIDDLE = 3;
    static final int MOUSE_BUTTON_BACK = 4;
    static final int MOUSE_BUTTON_FORWARD = 5;

    static final int MOUSE_FLAG_RELATIVE = 0x0001;
    static final int MOUSE_FLAG_HAS_POSITION = 0x0002;
    static final int MOUSE_FLAG_SMOOTH_SCROLL = 0x0004;
    static final int MOUSE_FLAG_PRIMARY_SCREEN = 0x0010;

    static final int TP_FLAG_PRIMARY_BUTTON = 0x0001;
    static final int TP_FLAG_MULTI_TOUCH = 0x0002;
    static final int TP_FLAG_FRAME_COMMIT = 0x0004;
    static final int TP_FLAG_SURFACE = 0x0008;
    static final int TP_FLAG_BUTTON_EVENT = 0x0010;
    static final int TP_FLAG_CANVAS_TOUCH = 0x0020;
    static final int TP_FLAG_COUNT_SHIFT = 8;

    static final int TB_FEAT_ALL_DEFAULT = 0x001F;
    static final int TB_SUB_FLAGS_DEFAULT = 0x06;

    static final int TB_ACTION_SET_VOLUME = 1;
    static final int TB_ACTION_SET_BRIGHTNESS = 2;
    static final int TB_ACTION_TOGGLE_MUTE = 3;
    static final int TB_ACTION_MEDIA_PLAY_PAUSE = 4;
    static final int TB_ACTION_MEDIA_NEXT = 5;
    static final int TB_ACTION_MEDIA_PREV = 6;
    static final int TB_ACTION_MEDIA_SEEK_MS = 7;
    static final int TB_ACTION_COPY_TEXT = 8;
    static final int TB_ACTION_SWITCH_IME = 9;
    static final int TB_ACTION_LOCK_SCREEN = 10;
    static final int TB_ACTION_SCREENSHOT = 11;

    static final class KeyDef {
        final String id;
        final String label;
        final String shiftLabel;
        final int hidUsage;
        final float weight;
        final boolean isModifier;
        final int modBit;
        final boolean isFn;
        final boolean isAction;
        final boolean isImeSwitch;
        final String subRole; // "up" | "down" | "left" | "right" | null
        final int glyphRes;
        final KeyDef splitBottomKey;
        int rowIndex;
        int colIndex;
        int rowLength;
        float weightBefore;
        float rowTotalWeight;

        KeyDef(String id, String label, String shiftLabel, int hidUsage, float weight,
               boolean isModifier, int modBit, boolean isAction, boolean isFn,
               String subRole, KeyDef splitBottomKey, boolean isImeSwitch) {
            this.id = id;
            this.label = label;
            this.shiftLabel = shiftLabel;
            this.hidUsage = hidUsage;
            this.weight = weight;
            this.isModifier = isModifier;
            this.modBit = modBit;
            this.isAction = isAction;
            this.isFn = isFn;
            this.subRole = subRole;
            this.glyphRes = arrowGlyphForSubRole(subRole);
            this.splitBottomKey = splitBottomKey;
            this.isImeSwitch = isImeSwitch;
        }
    }

    private static int arrowGlyphForSubRole(String subRole) {
        if ("up".equals(subRole)) {
            return R.drawable.ic_quiet_arrow_up;
        }
        if ("down".equals(subRole)) {
            return R.drawable.ic_quiet_arrow_down;
        }
        if ("left".equals(subRole)) {
            return R.drawable.ic_quiet_arrow_left;
        }
        if ("right".equals(subRole)) {
            return R.drawable.ic_quiet_arrow_right;
        }
        return 0;
    }

    private static KeyDef k(String id, String label, int hidUsage, float weight) {
        return new KeyDef(id, label, "", hidUsage, weight, false, 0, false, false, null, null, false);
    }

    private static KeyDef ks(String id, String label, int hidUsage, float weight, String shiftLabel) {
        return new KeyDef(id, label, shiftLabel, hidUsage, weight, false, 0, false, false, null, null, false);
    }

    private static KeyDef ka(String id, String label, int hidUsage, float weight) {
        return new KeyDef(id, label, "", hidUsage, weight, false, 0, true, false, null, null, false);
    }

    private static KeyDef km(String id, String label, int hidUsage, float weight, int modBit) {
        return new KeyDef(id, label, "", hidUsage, weight, true, modBit, true, false, null, null, false);
    }

    private static List<List<KeyDef>> finalizeRows(List<List<KeyDef>> rows) {
        for (int r = 0; r < rows.size(); r++) {
            final List<KeyDef> row = rows.get(r);
            float totalW = 0f;
            for (final KeyDef def : row) {
                totalW += def.weight;
            }
            float accum = 0f;
            for (int c = 0; c < row.size(); c++) {
                final KeyDef def = row.get(c);
                def.rowIndex = r;
                def.colIndex = c;
                def.rowLength = row.size();
                def.weightBefore = accum;
                def.rowTotalWeight = totalW;
                if (def.splitBottomKey != null) {
                    def.splitBottomKey.rowIndex = r;
                    def.splitBottomKey.colIndex = c;
                    def.splitBottomKey.rowLength = row.size();
                    def.splitBottomKey.weightBefore = accum;
                    def.splitBottomKey.rowTotalWeight = totalW;
                }
                accum += def.weight;
            }
        }
        return rows;
    }

    private static List<List<KeyDef>> createKeyboardRows(boolean isMac, boolean includeFunctionRow) {
        final float fWeight = 13.0f / 12.0f;
        final List<List<KeyDef>> rows = new ArrayList<>(includeFunctionRow ? 6 : 5);
        if (includeFunctionRow) {
            final List<KeyDef> row0 = new ArrayList<>(13);
            row0.add(ka("esc", isMac ? "esc" : "Esc", 0x29, 1.5f));
            for (int i = 0; i < 12; i++) {
                row0.add(ka("f" + (i + 1), "F" + (i + 1), 0x3A + i, fWeight));
            }
            rows.add(row0);
        }

        final List<KeyDef> row1 = new ArrayList<>(14);
        row1.add(ks("grave", "`", 0x35, 1.0f, "~"));
        row1.add(ks("n1", "1", 0x1E, 1.0f, "!"));
        row1.add(ks("n2", "2", 0x1F, 1.0f, "@"));
        row1.add(ks("n3", "3", 0x20, 1.0f, "#"));
        row1.add(ks("n4", "4", 0x21, 1.0f, "$"));
        row1.add(ks("n5", "5", 0x22, 1.0f, "%"));
        row1.add(ks("n6", "6", 0x23, 1.0f, "^"));
        row1.add(ks("n7", "7", 0x24, 1.0f, "&"));
        row1.add(ks("n8", "8", 0x25, 1.0f, "*"));
        row1.add(ks("n9", "9", 0x26, 1.0f, "("));
        row1.add(ks("n0", "0", 0x27, 1.0f, ")"));
        row1.add(ks("minus", "-", 0x2D, 1.0f, "_"));
        row1.add(ks("equal", "=", 0x2E, 1.0f, "+"));
        row1.add(ka("bksp", isMac ? "delete" : "⌫", 0x2A, 1.5f));
        rows.add(row1);

        final List<KeyDef> row2 = new ArrayList<>(14);
        row2.add(ka("tab", isMac ? "tab" : "Tab", 0x2B, 1.5f));
        row2.add(k("q", "Q", 0x14, 1.0f));
        row2.add(k("w", "W", 0x1A, 1.0f));
        row2.add(k("e", "E", 0x08, 1.0f));
        row2.add(k("r", "R", 0x15, 1.0f));
        row2.add(k("t", "T", 0x17, 1.0f));
        row2.add(k("y", "Y", 0x1C, 1.0f));
        row2.add(k("u", "U", 0x18, 1.0f));
        row2.add(k("i", "I", 0x0C, 1.0f));
        row2.add(k("o", "O", 0x12, 1.0f));
        row2.add(k("p", "P", 0x13, 1.0f));
        row2.add(ks("lbr", "[", 0x2F, 1.0f, "{"));
        row2.add(ks("rbr", "]", 0x30, 1.0f, "}"));
        row2.add(ks("bslash", "\\", 0x31, 1.0f, "|"));
        rows.add(row2);

        final List<KeyDef> row3 = new ArrayList<>(13);
        row3.add(new KeyDef("caps", isMac ? "中/英" : "Caps", "", 0x39, 1.75f,
            false, 0, true, false, null, null, isMac));
        row3.add(k("a", "A", 0x04, 1.0f));
        row3.add(k("s", "S", 0x16, 1.0f));
        row3.add(k("d", "D", 0x07, 1.0f));
        row3.add(k("f", "F", 0x09, 1.0f));
        row3.add(k("g", "G", 0x0A, 1.0f));
        row3.add(k("h", "H", 0x0B, 1.0f));
        row3.add(k("j", "J", 0x0D, 1.0f));
        row3.add(k("k", "K", 0x0E, 1.0f));
        row3.add(k("l", "L", 0x0F, 1.0f));
        row3.add(ks("semi", ";", 0x33, 1.0f, ":"));
        row3.add(ks("quote", "'", 0x34, 1.0f, "\""));
        row3.add(ka("enter", isMac ? "return" : "Enter", 0x28, 1.75f));
        rows.add(row3);

        final List<KeyDef> row4 = new ArrayList<>(12);
        row4.add(km("lshift", isMac ? "⇧ shift" : "Shift", 0xE1, 2.25f, HID_MOD_SHIFT));
        row4.add(k("z", "Z", 0x1D, 1.0f));
        row4.add(k("x", "X", 0x1B, 1.0f));
        row4.add(k("c", "C", 0x06, 1.0f));
        row4.add(k("v", "V", 0x19, 1.0f));
        row4.add(k("b", "B", 0x05, 1.0f));
        row4.add(k("n", "N", 0x11, 1.0f));
        row4.add(k("m", "M", 0x10, 1.0f));
        row4.add(ks("comma", ",", 0x36, 1.0f, "<"));
        row4.add(ks("dot", ".", 0x37, 1.0f, ">"));
        row4.add(ks("slash", "/", 0x38, 1.0f, "?"));
        row4.add(km("rshift", isMac ? "shift ⇧" : "Shift", 0xE5, 2.25f, HID_MOD_SHIFT));
        rows.add(row4);

        final KeyDef downArrow = new KeyDef(
            "down", "下", "", 0x51, 1.0f, false, 0, true, false, "down", null, false);
        final KeyDef upDownCluster = new KeyDef(
            "up", "上", "", 0x52, 1.0f, false, 0, true, false, "up", downArrow, false);
        final KeyDef leftArrow = new KeyDef(
            "left", "左", "", 0x50, 1.0f, false, 0, true, false, "left", null, false);
        final KeyDef rightArrow = new KeyDef(
            "right", "右", "", 0x4F, 1.0f, false, 0, true, false, "right", null, false);

        final List<KeyDef> row5 = new ArrayList<>(10);
        if (isMac) {
            row5.add(new KeyDef("fn", "fn", "", HID_USAGE_FN, 1.0f, false, 0, true, true, null, null, false));
            row5.add(km("lctrl", "⌃", 0xE0, 1.0f, HID_MOD_CTRL));
            row5.add(km("lopt", "⌥", 0xE2, 1.0f, HID_MOD_ALT));
            row5.add(km("lcmd", "⌘", 0xE3, 1.25f, HID_MOD_META));
            row5.add(k("space", "", 0x2C, 5.0f));
            row5.add(km("rcmd", "⌘", 0xE7, 1.25f, HID_MOD_META));
            row5.add(km("ropt", "⌥", 0xE6, 1.0f, HID_MOD_ALT));
            row5.add(leftArrow);
            row5.add(upDownCluster);
            row5.add(rightArrow);
        } else {
            row5.add(new KeyDef("fn", "Fn", "", HID_USAGE_FN, 1.0f, false, 0, true, true, null, null, false));
            row5.add(km("lctrl", "Ctrl", 0xE0, 1.0f, HID_MOD_CTRL));
            row5.add(km("lwin", "⊞", 0xE3, 1.0f, HID_MOD_META));
            row5.add(km("lalt", "Alt", 0xE2, 1.25f, HID_MOD_ALT));
            row5.add(k("space", "", 0x2C, 5.0f));
            row5.add(km("ralt", "Alt", 0xE6, 1.25f, HID_MOD_ALT));
            row5.add(km("rctrl", "Ctrl", 0xE4, 1.0f, HID_MOD_CTRL));
            row5.add(leftArrow);
            row5.add(upDownCluster);
            row5.add(rightArrow);
        }
        rows.add(row5);
        return finalizeRows(rows);
    }

    private static final List<List<KeyDef>> MAC_ROWS = createKeyboardRows(true, false);
    private static final List<List<KeyDef>> WIN_ROWS = createKeyboardRows(false, false);
    private static final List<List<KeyDef>> MAC_ROWS_FN = createKeyboardRows(true, true);
    private static final List<List<KeyDef>> WIN_ROWS_FN = createKeyboardRows(false, true);

    private KeyboardLayout() {}

    static List<List<KeyDef>> buildLaptopKeyboardRows(boolean isMac, boolean includeFunctionRow) {
        if (includeFunctionRow) {
            return isMac ? MAC_ROWS_FN : WIN_ROWS_FN;
        }
        return isMac ? MAC_ROWS : WIN_ROWS;
    }

    static int resolveFnComboUsage(int hidUsage) {
        if (hidUsage >= 0x1E && hidUsage <= 0x27) {
            return 0x3A + (hidUsage - 0x1E);
        }
        if (hidUsage == 0x2D) {
            return 0x44;
        }
        if (hidUsage == 0x2E) {
            return 0x45;
        }
        if (hidUsage == 0x2A) {
            return 0x4C;
        }
        if (hidUsage == 0x50) {
            return 0x4A;
        }
        if (hidUsage == 0x4F) {
            return 0x4D;
        }
        if (hidUsage == 0x52) {
            return 0x4B;
        }
        if (hidUsage == 0x51) {
            return 0x4E;
        }
        return -1;
    }

    static String trackpadBackendLabel(String backend) {
        if ("native_virtual_hid".equals(backend)) {
            return "原生妙控板 HID";
        }
        if ("quartz_compatible".equals(backend)) {
            return "Quartz 兼容触控";
        }
        if ("simulated_physics".equals(backend)) {
            return "物理引擎模拟";
        }
        return "触控板已就绪";
    }

    @SuppressWarnings("deprecation")
    static void triggerHaptic(Context context, boolean enabled, boolean strong) {
        if (!enabled || context == null) {
            return;
        }
        try {
            final Vibrator vibrator;
            if (Build.VERSION.SDK_INT >= 31) {
                final VibratorManager vm =
                    (VibratorManager) context.getSystemService(Context.VIBRATOR_MANAGER_SERVICE);
                vibrator = vm != null ? vm.getDefaultVibrator() : null;
            } else {
                vibrator = (Vibrator) context.getSystemService(Context.VIBRATOR_SERVICE);
            }
            if (vibrator == null || !vibrator.hasVibrator()) {
                return;
            }
            if (Build.VERSION.SDK_INT >= 29 && !strong) {
                vibrator.vibrate(VibrationEffect.createPredefined(VibrationEffect.EFFECT_TICK));
            } else {
                vibrator.vibrate(VibrationEffect.createOneShot(
                    strong ? 12L : 7L, strong ? 90 : 48));
            }
        } catch (Throwable ignored) {
            // Ignore devices without vibrator or missing permission.
        }
    }
}
