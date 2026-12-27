package dev.deskmate.client;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Pure-Java Vibe Coding mode model: dictation hotkey presets, editable AI
 * action profiles (3 built-in x 8 slots), foreground app auto-switching with
 * 350 ms debounce, and self-contained JSON serialization/parsing.
 *
 * Zero android.* or org.json dependencies so host JVM tests run cleanly.
 */
final class VibeCodingModel {
    static final int SLOTS_PER_PROFILE = 8;
    static final long AUTO_SWITCH_DEBOUNCE_MS = 350L;
    static final int DEFAULT_AUTO_SEND_DELAY_MS = 350;
    static final int MIN_AUTO_SEND_DELAY_MS = 150;
    static final int MAX_AUTO_SEND_DELAY_MS = 1000;
    public static final int MAX_PROMPT_UTF8_BYTES = 4000;

    @FunctionalInterface
    interface RustJsonInvoker {
        String invoke(String op, String reqJson);
    }

    private static volatile RustJsonInvoker rustJsonInvoker;

    static void setRustJsonInvoker(RustJsonInvoker invoker) {
        rustJsonInvoker = invoker;
    }

    enum PromptValidationResult {
        VALID,
        EMPTY,
        TOO_LONG
    }

    // DeskMate wire key flags & modifier bitmask (rust/crates/deskmate-protocol/src/protocol.rs).
    static final int HID_FLAG_KEY_DOWN = 0x0001;
    static final int HID_FLAG_RELEASE_ALL = 0x0008;
    static final int MOD_SHIFT = 0x0010;
    static final int MOD_CTRL = 0x0020;
    static final int MOD_ALT = 0x0040;
    static final int MOD_META = 0x0080;
    static final int MOD_ALL = MOD_SHIFT | MOD_CTRL | MOD_ALT | MOD_META;

    // USB HID Keyboard usage codes used by Vibe Coding mode.
    static final int HID_H = 0x0B;
    static final int HID_I = 0x0C;
    static final int HID_K = 0x0E;
    static final int HID_L = 0x0F;
    static final int HID_P = 0x13;
    static final int HID_T = 0x17;
    static final int HID_Z = 0x1D;
    static final int HID_C = 0x06;
    static final int HID_D = 0x07;
    static final int HID_ENTER = 0x28;
    static final int HID_ESC = 0x29;
    static final int HID_TAB = 0x2B;
    static final int HID_SPACE = 0x2C;
    static final int HID_GRAVE = 0x35;
    static final int HID_UP = 0x52;
    static final int HID_DOWN = 0x51;
    static final int HID_F13 = 0x68;
    static final int HID_F20 = 0x6F;
    static final int HID_LCTRL = 0xE0;
    static final int HID_LSHIFT = 0xE1;
    static final int HID_LALT = 0xE2;
    static final int HID_LMETA = 0xE3;
    static final int HID_RCTRL = 0xE4;
    static final int HID_RSHIFT = 0xE5;
    static final int HID_RALT = 0xE6;
    static final int HID_RMETA = 0xE7;
    static final int HID_FN = 0xFF;

    static final String PRESET_DOUBAO = "doubao";
    static final String PRESET_TYPELESS = "typeless";
    static final String PRESET_MACOS_DICTATION = "macos_dictation";
    static final String PRESET_WIN_VOICE = "win_voice";
    static final String PRESET_CLAUDE_VOICE = "claude_voice";
    static final String PRESET_CUSTOM = "custom";

    static final String PROFILE_CLI = "cli_agent";
    static final String PROFILE_IDE = "ide_agent";
    static final String PROFILE_SHELL = "general_shell";

    enum DictationTriggerMode {
        HOLD("长按说话"),
        TAP_TOGGLE("单击开关"),
        DOUBLE_TAP_TOGGLE("双击开关");

        final String label;

        DictationTriggerMode(String label) {
            this.label = label;
        }

        static DictationTriggerMode fromName(String name) {
            if (TAP_TOGGLE.name().equalsIgnoreCase(name)) {
                return TAP_TOGGLE;
            }
            if (DOUBLE_TAP_TOGGLE.name().equalsIgnoreCase(name)) {
                return DOUBLE_TAP_TOGGLE;
            }
            return HOLD;
        }
    }

    enum ActionType {
        HID_COMBO,
        PROMPT_MACRO;

        static ActionType fromName(String name) {
            return PROMPT_MACRO.name().equalsIgnoreCase(name) ? PROMPT_MACRO : HID_COMBO;
        }
    }

    static final class KeyOption {
        final int hidUsage;
        final String label;

        KeyOption(int hidUsage, String label) {
            this.hidUsage = hidUsage;
            this.label = label;
        }
    }

    static final KeyOption[] CUSTOM_KEY_OPTIONS = new KeyOption[] {
        new KeyOption(HID_FN, "Fn"),
        new KeyOption(HID_RALT, "右 Option / Alt"),
        new KeyOption(HID_RCTRL, "右 Ctrl"),
        new KeyOption(HID_RMETA, "右 Cmd / Win"),
        new KeyOption(HID_SPACE, "Space"),
        new KeyOption(HID_H, "H"),
        new KeyOption(HID_F13, "F13"),
        new KeyOption(0x69, "F14"),
        new KeyOption(0x6A, "F15"),
        new KeyOption(0x6B, "F16"),
        new KeyOption(0x6C, "F17"),
        new KeyOption(0x6D, "F18"),
        new KeyOption(0x6E, "F19"),
        new KeyOption(HID_F20, "F20"),
    };

    static final class HotkeyConfig {
        int hidUsage;
        int modifiers;
        DictationTriggerMode triggerMode;

        HotkeyConfig(int hidUsage, int modifiers, DictationTriggerMode triggerMode) {
            this.hidUsage = hidUsage;
            this.modifiers = modifiers & MOD_ALL;
            this.triggerMode = triggerMode != null ? triggerMode : DictationTriggerMode.HOLD;
        }

        HotkeyConfig copy() {
            return new HotkeyConfig(hidUsage, modifiers, triggerMode);
        }

        String displayLabel(boolean isWindows) {
            final StringBuilder sb = new StringBuilder();
            if ((modifiers & MOD_CTRL) != 0) sb.append(isWindows ? "Ctrl+" : "⌃");
            if ((modifiers & MOD_ALT) != 0) sb.append(isWindows ? "Alt+" : "⌥");
            if ((modifiers & MOD_SHIFT) != 0) sb.append(isWindows ? "Shift+" : "⇧");
            if ((modifiers & MOD_META) != 0) sb.append(isWindows ? "Win+" : "⌘");
            sb.append(keyName(hidUsage, isWindows));
            return sb.toString();
        }
    }

    static final class PresetInfo {
        final String id;
        final String label;
        final String subtitle;

        PresetInfo(String id, String label, String subtitle) {
            this.id = id;
            this.label = label;
            this.subtitle = subtitle;
        }
    }

    static final PresetInfo[] DICTATION_PRESETS = new PresetInfo[] {
        new PresetInfo(PRESET_DOUBAO, "豆包输入法", "右 Option / 右 Alt 长按"),
        new PresetInfo(PRESET_TYPELESS, "Typeless / VoiceInk", "Fn / 右 Alt 长按"),
        new PresetInfo(PRESET_MACOS_DICTATION, "macOS 听写", "双击 Fn 开关"),
        new PresetInfo(PRESET_WIN_VOICE, "Windows Win+H", "单击 Win+H 开关"),
        new PresetInfo(PRESET_CLAUDE_VOICE, "Claude /voice", "长按 Space"),
        new PresetInfo(PRESET_CUSTOM, "自定义", "自由按键与触发模式"),
    };

    static final class ActionSlot {
        String label;
        ActionType type;
        int hidUsage;
        int modifiers;
        boolean adaptPrimaryMod;
        String promptText;
        boolean autoEnter;

        ActionSlot(String label, ActionType type, int hidUsage, int modifiers,
                   boolean adaptPrimaryMod, String promptText, boolean autoEnter) {
            this.label = label != null ? label : "";
            this.type = type != null ? type : ActionType.HID_COMBO;
            this.hidUsage = hidUsage;
            this.modifiers = modifiers & MOD_ALL;
            this.adaptPrimaryMod = adaptPrimaryMod;
            this.promptText = promptText != null ? promptText : "";
            this.autoEnter = autoEnter;
        }

        static ActionSlot shortcut(String label, int hidUsage, int modifiers, boolean adaptPrimaryMod) {
            return new ActionSlot(label, ActionType.HID_COMBO, hidUsage, modifiers, adaptPrimaryMod, "", false);
        }

        static ActionSlot prompt(String label, String text, boolean autoEnter) {
            return new ActionSlot(label, ActionType.PROMPT_MACRO, 0, 0, false, text, autoEnter);
        }

        ActionSlot copy() {
            return new ActionSlot(label, type, hidUsage, modifiers, adaptPrimaryMod, promptText, autoEnter);
        }

        int resolveModifiers(boolean isWindows) {
            int mods = modifiers & MOD_ALL;
            if (adaptPrimaryMod && isWindows && (mods & MOD_META) != 0) {
                mods = (mods & ~MOD_META) | MOD_CTRL;
            }
            return mods;
        }

        String hintLabel(boolean isWindows) {
            if (type == ActionType.PROMPT_MACRO) {
                return autoEnter ? "文本 + ↵" : "文本";
            }
            final int mods = resolveModifiers(isWindows);
            final StringBuilder sb = new StringBuilder();
            if ((mods & MOD_CTRL) != 0) sb.append(isWindows ? "Ctrl+" : "⌃");
            if ((mods & MOD_ALT) != 0) sb.append(isWindows ? "Alt+" : "⌥");
            if ((mods & MOD_SHIFT) != 0) sb.append(isWindows ? "Shift+" : "⇧");
            if ((mods & MOD_META) != 0) sb.append(isWindows ? "Win+" : "⌘");
            sb.append(keyName(hidUsage, isWindows));
            return sb.toString();
        }
    }

    static final class ActionProfile {
        final String id;
        String name;
        final List<ActionSlot> slots;

        ActionProfile(String id, String name, List<ActionSlot> slots) {
            this.id = id;
            this.name = name;
            this.slots = new ArrayList<>(SLOTS_PER_PROFILE);
            if (slots != null) {
                for (int i = 0; i < Math.min(SLOTS_PER_PROFILE, slots.size()); i++) {
                    this.slots.add(slots.get(i).copy());
                }
            }
            while (this.slots.size() < SLOTS_PER_PROFILE) {
                this.slots.add(ActionSlot.shortcut("动作 " + (this.slots.size() + 1), HID_ESC, 0, false));
            }
        }

        ActionProfile copy() {
            final List<ActionSlot> cloned = new ArrayList<>(slots.size());
            for (final ActionSlot s : slots) {
                cloned.add(s.copy());
            }
            return new ActionProfile(id, name, cloned);
        }
    }

    static final class Settings {
        boolean phoneMicEnabled = true;
        String activePresetId = PRESET_DOUBAO;
        HotkeyConfig customHotkey = new HotkeyConfig(HID_RALT, 0, DictationTriggerMode.HOLD);
        String activeProfileId = PROFILE_CLI;
        boolean profileLocked = false;
        boolean autoSwitchProfile = true;
        int autoSendDelayMs = DEFAULT_AUTO_SEND_DELAY_MS;
        boolean cancelSendsEsc = true;
        final List<ActionProfile> profiles = new ArrayList<>();

        Settings() {
            profiles.addAll(createDefaultProfiles());
        }

        static Settings defaults() {
            return new Settings();
        }

        ActionProfile findProfile(String profileId) {
            for (final ActionProfile p : profiles) {
                if (p.id.equals(profileId)) {
                    return p;
                }
            }
            return profiles.isEmpty() ? null : profiles.get(0);
        }

        ActionProfile activeProfile() {
            return findProfile(activeProfileId);
        }

        void resetProfileToDefault(String profileId) {
            final List<ActionProfile> defaults = createDefaultProfiles();
            for (final ActionProfile d : defaults) {
                if (d.id.equals(profileId)) {
                    for (int i = 0; i < profiles.size(); i++) {
                        if (profiles.get(i).id.equals(profileId)) {
                            profiles.set(i, d);
                            return;
                        }
                    }
                    profiles.add(d);
                    return;
                }
            }
        }

        HotkeyConfig resolveEffectiveHotkey(boolean isWindowsHost) {
            return VibeCodingModel.resolveEffectiveHotkey(activePresetId, customHotkey, isWindowsHost);
        }

        void normalize() {
            activePresetId = normalizePresetId(activePresetId);
            if (customHotkey == null) {
                customHotkey = new HotkeyConfig(HID_RALT, 0, DictationTriggerMode.HOLD);
            }
            autoSendDelayMs = clampAutoSendDelay(autoSendDelayMs);
            if (profiles.isEmpty()) {
                profiles.addAll(createDefaultProfiles());
            } else {
                final List<ActionProfile> defaults = createDefaultProfiles();
                for (final ActionProfile d : defaults) {
                    boolean found = false;
                    for (final ActionProfile p : profiles) {
                        if (p.id.equals(d.id)) {
                            found = true;
                            break;
                        }
                    }
                    if (!found) {
                        profiles.add(d);
                    }
                }
            }
            if (findProfile(activeProfileId) == null) {
                activeProfileId = PROFILE_CLI;
            }
        }
    }

    /**
     * 350 ms debounced foreground-app profile switcher honoring manual lock.
     */
    static final class ProfileAutoSwitcher {
        private String pendingProfileId;
        private long pendingSinceMs = -1L;

        void reset() {
            pendingProfileId = null;
            pendingSinceMs = -1L;
        }

        /**
         * Returns the target profile id when a debounced auto-switch fires, or
         * null if no switch should occur yet.
         */
        String update(String foregroundAppId, Settings settings, long nowMs) {
            if (settings == null || !settings.autoSwitchProfile || settings.profileLocked) {
                reset();
                return null;
            }
            final String mapped = mapForegroundAppToProfileId(foregroundAppId);
            if (mapped == null || mapped.equals(settings.activeProfileId)) {
                reset();
                return null;
            }
            if (!mapped.equals(pendingProfileId)) {
                pendingProfileId = mapped;
                pendingSinceMs = nowMs;
                return null;
            }
            if (nowMs - pendingSinceMs >= AUTO_SWITCH_DEBOUNCE_MS) {
                pendingProfileId = null;
                pendingSinceMs = -1L;
                return mapped;
            }
            return null;
        }
    }

    static int modifierBitForHid(int hidUsage) {
        switch (hidUsage) {
            case HID_LCTRL:
            case HID_RCTRL:
                return MOD_CTRL;
            case HID_LSHIFT:
            case HID_RSHIFT:
                return MOD_SHIFT;
            case HID_LALT:
            case HID_RALT:
                return MOD_ALT;
            case HID_LMETA:
            case HID_RMETA:
                return MOD_META;
            default:
                return 0;
        }
    }

    /**
     * Emits explicit HID modifier key press/release events around primary keys
     * so desktop hosts (Windows TrackpadEngine & macOS TrackpadKeyboardInjector)
     * see active modifier state rather than dropping modifier bits.
     */
    static final class KeyComboEmitter {
        interface KeySink {
            void sendKey(int hidUsage, int flags);
        }

        private static final int[] MOD_ORDER_BITS = new int[] {
            MOD_CTRL, MOD_ALT, MOD_SHIFT, MOD_META
        };
        private static final int[] MOD_ORDER_USAGES = new int[] {
            HID_LCTRL, HID_LALT, HID_LSHIFT, HID_LMETA
        };

        private final KeySink sink;
        private final int[] heldModUsages = new int[4];
        private final int[] heldModBits = new int[4];
        private int heldModCount;
        private int heldPrimaryModMask;

        KeyComboEmitter(KeySink sink) {
            this.sink = sink;
        }

        int getActiveModifierMask() {
            int mask = heldPrimaryModMask;
            for (int i = 0; i < heldModCount; i++) {
                mask |= heldModBits[i];
            }
            return mask & MOD_ALL;
        }

        void emitTap(int hidUsage, int modifiers, int alreadyHeldModMask) {
            if (sink == null || hidUsage == 0) {
                return;
            }
            final int baseHeld = (alreadyHeldModMask | getActiveModifierMask()) & MOD_ALL;
            final int primaryModBit = modifierBitForHid(hidUsage);
            final int needed = modifiers & MOD_ALL;

            final int[] toPressUsages = new int[4];
            final int[] toPressBits = new int[4];
            int count = 0;
            for (int i = 0; i < MOD_ORDER_BITS.length; i++) {
                final int bit = MOD_ORDER_BITS[i];
                if ((needed & bit) != 0 && (baseHeld & bit) == 0 && bit != primaryModBit) {
                    toPressUsages[count] = MOD_ORDER_USAGES[i];
                    toPressBits[count] = bit;
                    count++;
                }
            }

            int runningMask = baseHeld;
            for (int i = 0; i < count; i++) {
                runningMask |= toPressBits[i];
                sink.sendKey(toPressUsages[i], runningMask | HID_FLAG_KEY_DOWN);
            }
            sink.sendKey(hidUsage, runningMask | HID_FLAG_KEY_DOWN);
            sink.sendKey(hidUsage, runningMask);
            for (int i = count - 1; i >= 0; i--) {
                runningMask &= ~toPressBits[i];
                sink.sendKey(toPressUsages[i], runningMask);
            }
        }

        void emitKeyDown(int hidUsage, int modifiers, int alreadyHeldModMask) {
            if (sink == null || hidUsage == 0) {
                return;
            }
            final int baseHeld = (alreadyHeldModMask | getActiveModifierMask()) & MOD_ALL;
            final int primaryModBit = modifierBitForHid(hidUsage);
            final int needed = modifiers & MOD_ALL;

            int runningMask = baseHeld;
            for (int i = 0; i < MOD_ORDER_BITS.length; i++) {
                final int bit = MOD_ORDER_BITS[i];
                if ((needed & bit) != 0 && (baseHeld & bit) == 0 && bit != primaryModBit) {
                    runningMask |= bit;
                    if (heldModCount < heldModUsages.length) {
                        heldModUsages[heldModCount] = MOD_ORDER_USAGES[i];
                        heldModBits[heldModCount] = bit;
                        heldModCount++;
                    }
                    sink.sendKey(MOD_ORDER_USAGES[i], runningMask | HID_FLAG_KEY_DOWN);
                }
            }
            sink.sendKey(hidUsage, runningMask | HID_FLAG_KEY_DOWN);
            if (primaryModBit != 0) {
                heldPrimaryModMask |= primaryModBit;
            }
        }

        void emitKeyUp(int hidUsage, int modifiers, int alreadyHeldModMask) {
            if (sink == null || hidUsage == 0) {
                return;
            }
            final int primaryModBit = modifierBitForHid(hidUsage);
            if (primaryModBit != 0) {
                heldPrimaryModMask &= ~primaryModBit;
            }
            int runningMask = (alreadyHeldModMask | getActiveModifierMask()) & MOD_ALL;
            sink.sendKey(hidUsage, runningMask);
            for (int i = heldModCount - 1; i >= 0; i--) {
                runningMask &= ~heldModBits[i];
                sink.sendKey(heldModUsages[i], runningMask);
                heldModUsages[i] = 0;
                heldModBits[i] = 0;
            }
            heldModCount = 0;
        }

        void emitReleaseAll() {
            heldModCount = 0;
            heldPrimaryModMask = 0;
            for (int i = 0; i < heldModUsages.length; i++) {
                heldModUsages[i] = 0;
                heldModBits[i] = 0;
            }
            if (sink != null) {
                sink.sendKey(0, HID_FLAG_RELEASE_ALL);
            }
        }
    }

    /**
     * Pure-Java vertical scroll rail tracker that avoids emitting 2-finger
     * Down on ACTION_DOWN (preventing short-tap right-clicks) and emits
     * CANCEL rather than UP on ACTION_CANCEL.
     */
    static final class ScrollRailTracker {
        static final int TP_KIND_DOWN = 1;
        static final int TP_KIND_MOVE = 2;
        static final int TP_KIND_UP = 3;
        static final int TP_KIND_CANCEL = 4;
        static final int TP_FLAG_MULTI_TOUCH = 0x0002;
        static final int TP_FLAG_FRAME_COMMIT = 0x0004;
        static final int TP_FLAG_SURFACE = 0x0008;
        static final int TP_FLAG_COUNT_SHIFT = 8;
        static final int POINTER_A = 90;
        static final int POINTER_B = 91;

        interface Sink {
            void sendTrackpad(int kind, int pointerId, int flags, float x, float y, int scrollWire);
        }

        private final float engageThresholdPx;
        private final float spanPx;
        private final Sink sink;
        private boolean tracking;
        private boolean engaged;
        private float startY;
        private float lastY;
        private float virtualY = 0.5f;

        ScrollRailTracker(float engageThresholdPx, float spanPx, Sink sink) {
            this.engageThresholdPx = Math.max(1f, engageThresholdPx);
            this.spanPx = Math.max(1f, spanPx);
            this.sink = sink;
        }

        boolean isEngaged() {
            return engaged;
        }

        void onDown(float y) {
            tracking = true;
            engaged = false;
            startY = y;
            lastY = y;
            virtualY = 0.5f;
        }

        void onMove(float y, int scrollWire) {
            if (!tracking) {
                return;
            }
            if (!engaged) {
                if (Math.abs(y - startY) < engageThresholdPx) {
                    return;
                }
                engaged = true;
                lastY = y;
                emitTwoFinger(TP_KIND_DOWN, 2, 0.5f, scrollWire);
                virtualY = clampVirtualY(0.5f + (y - startY) / spanPx * 0.45f);
                emitTwoFinger(TP_KIND_MOVE, 2, virtualY, scrollWire);
                return;
            }
            final float dy = y - lastY;
            lastY = y;
            virtualY += dy / spanPx * 0.45f;
            if (virtualY < 0.08f || virtualY > 0.92f) {
                final float clamped = clampVirtualY(virtualY);
                emitTwoFingerLift(TP_KIND_UP, clamped, scrollWire);
                virtualY = 0.5f;
                emitTwoFinger(TP_KIND_DOWN, 2, virtualY, scrollWire);
            } else {
                emitTwoFinger(TP_KIND_MOVE, 2, virtualY, scrollWire);
            }
        }

        void onUp(int scrollWire) {
            if (!tracking) {
                return;
            }
            final boolean wasEngaged = engaged;
            tracking = false;
            engaged = false;
            if (wasEngaged) {
                emitTwoFingerLift(TP_KIND_UP, clampVirtualY(virtualY), scrollWire);
            }
        }

        void onCancel(int scrollWire) {
            if (!tracking) {
                return;
            }
            final boolean wasEngaged = engaged;
            tracking = false;
            engaged = false;
            if (wasEngaged) {
                emitTwoFingerLift(TP_KIND_CANCEL, clampVirtualY(virtualY), scrollWire);
            }
        }

        private void emitTwoFinger(int kind, int count, float y, int scrollWire) {
            if (sink == null) return;
            final int base = TP_FLAG_SURFACE | TP_FLAG_MULTI_TOUCH | (count << TP_FLAG_COUNT_SHIFT);
            sink.sendTrackpad(kind, POINTER_A, base, 0.45f, y, scrollWire);
            sink.sendTrackpad(kind, POINTER_B, base | TP_FLAG_FRAME_COMMIT, 0.55f, y, scrollWire);
        }

        private void emitTwoFingerLift(int kind, float y, int scrollWire) {
            if (sink == null) return;
            final int base = TP_FLAG_SURFACE | TP_FLAG_MULTI_TOUCH;
            sink.sendTrackpad(kind, POINTER_A, base | (1 << TP_FLAG_COUNT_SHIFT), 0.45f, y, scrollWire);
            sink.sendTrackpad(kind, POINTER_B, base | TP_FLAG_FRAME_COMMIT, 0.55f, y, scrollWire);
        }

        private static float clampVirtualY(float y) {
            return Math.max(0.05f, Math.min(0.95f, y));
        }
    }

    /**
     * Pure-Java bounded audio read loop used by {@link MicCapturer} so negative
     * AudioRecord error codes exit immediately and repeated zero-byte reads
     * back off and terminate instead of spinning forever.
     */
    static final class MicReadLoopRunner {
        static final int MAX_CONSECUTIVE_ZERO_READS = 50;
        static final long ZERO_READ_BACKOFF_MS = 5L;

        enum ExitReason {
            STOPPED,
            READ_ERROR,
            ZERO_READ_TIMEOUT
        }

        static final class Result {
            final ExitReason reason;
            final int errorCode;

            Result(ExitReason reason, int errorCode) {
                this.reason = reason;
                this.errorCode = errorCode;
            }
        }

        interface ActiveCheck {
            boolean isActive();
        }

        interface ReadSource {
            int read(byte[] buf, int offset, int length);
        }

        interface ChunkConsumer {
            void onChunk(byte[] buf, int length);
        }

        interface Sleeper {
            boolean sleepMs(long ms);
        }

        private MicReadLoopRunner() {}

        static Result run(int chunkBytes,
                          ActiveCheck active,
                          ReadSource source,
                          ChunkConsumer consumer,
                          Sleeper sleeper) {
            final byte[] buf = new byte[chunkBytes];
            int consecutiveZeros = 0;
            while (active.isActive()) {
                int offset = 0;
                while (active.isActive() && offset < chunkBytes) {
                    final int n = source.read(buf, offset, chunkBytes - offset);
                    if (n < 0) {
                        return new Result(ExitReason.READ_ERROR, n);
                    }
                    if (n == 0) {
                        consecutiveZeros++;
                        if (consecutiveZeros >= MAX_CONSECUTIVE_ZERO_READS) {
                            return new Result(ExitReason.ZERO_READ_TIMEOUT, 0);
                        }
                        if (sleeper != null && !sleeper.sleepMs(ZERO_READ_BACKOFF_MS)) {
                            return new Result(ExitReason.STOPPED, 0);
                        }
                        continue;
                    }
                    consecutiveZeros = 0;
                    offset += n;
                }
                if (!active.isActive()) {
                    return new Result(ExitReason.STOPPED, 0);
                }
                if (offset > 0 && consumer != null) {
                    consumer.onChunk(buf, offset);
                }
            }
            return new Result(ExitReason.STOPPED, 0);
        }
    }

    static boolean shouldLockVibeTrackpad(VibePttController.State state) {
        return state == VibePttController.State.HOLDING;
    }

    /**
     * Pure-Java drawer state for the phone portrait Vibe action matrix:
     * defaults collapsed (showing the horizontal strip + persistent trackpad),
     * toggles manually via the expand button, auto-collapses after any action
     * click in the expanded matrix, and resets on disconnect or exit.
     */
    static final class PhoneActionDrawerState {
        private boolean expanded;

        boolean isExpanded() {
            return expanded;
        }

        boolean toggle() {
            expanded = !expanded;
            return expanded;
        }

        boolean setExpanded(boolean next) {
            expanded = next;
            return expanded;
        }

        boolean onActionTriggered() {
            if (!expanded) {
                return false;
            }
            expanded = false;
            return true;
        }

        boolean reset() {
            if (!expanded) {
                return false;
            }
            expanded = false;
            return true;
        }
    }

    private VibeCodingModel() {}

    static boolean isWindowsHost(String hostOs) {
        if (hostOs == null) return false;
        final String lower = hostOs.trim().toLowerCase(Locale.US);
        return lower.startsWith("win");
    }

    static int utf8ByteLength(String text) {
        if (text == null || text.isEmpty()) {
            return 0;
        }
        return text.getBytes(StandardCharsets.UTF_8).length;
    }

    static PromptValidationResult validatePromptText(String text) {
        final RustJsonInvoker invoker = rustJsonInvoker;
        if (invoker != null) {
            final StringBuilder req = new StringBuilder(64);
            req.append("{\"text\":");
            appendJsonString(req, text != null ? text : "");
            req.append('}');
            final String resp = invoker.invoke("vibe_coding.validate_prompt", req.toString());
            final PromptValidationResult rustResult = parseValidatePromptResponse(resp);
            if (rustResult != null) {
                return rustResult;
            }
        }
        if (text == null || text.trim().isEmpty()) {
            return PromptValidationResult.EMPTY;
        }
        if (utf8ByteLength(text) > MAX_PROMPT_UTF8_BYTES) {
            return PromptValidationResult.TOO_LONG;
        }
        return PromptValidationResult.VALID;
    }

    private static PromptValidationResult parseValidatePromptResponse(String resp) {
        if (resp == null || resp.isEmpty()) {
            return null;
        }
        try {
            final Object rootObj = new JsonParser(resp).parse();
            if (!(rootObj instanceof Map<?, ?> root)) {
                return null;
            }
            if (!Boolean.TRUE.equals(root.get("ok"))) {
                return null;
            }
            final Object dataObj = root.get("data");
            if (!(dataObj instanceof Map<?, ?> data)) {
                return null;
            }
            final Object resultObj = data.get("result");
            if (!(resultObj instanceof String result)) {
                return null;
            }
            if ("valid".equals(result)) {
                return PromptValidationResult.VALID;
            }
            if ("empty".equals(result)) {
                return PromptValidationResult.EMPTY;
            }
            if ("too_long".equals(result)) {
                return PromptValidationResult.TOO_LONG;
            }
            return null;
        } catch (RuntimeException ignored) {
            return null;
        }
    }

    static String promptValidationError(String text) {
        final PromptValidationResult res = validatePromptText(text);
        if (res == PromptValidationResult.EMPTY) {
            return "请输入要发送的 Prompt 文本";
        }
        if (res == PromptValidationResult.TOO_LONG) {
            return "UTF-8 字节数超过上限 " + MAX_PROMPT_UTF8_BYTES + " 字节（当前 "
                + utf8ByteLength(text) + " 字节）";
        }
        return null;
    }

    static boolean shouldUsePhoneMic(boolean phoneMicEnabled,
                                     boolean micPermissionGranted,
                                     boolean micDriverUnavailable,
                                     boolean micStandbyActive) {
        return phoneMicEnabled
            && micPermissionGranted
            && !micDriverUnavailable
            && micStandbyActive;
    }

    static boolean shouldRestoreVibeMicStandby(boolean activityResumed,
                                               boolean onKeyboardPage,
                                               boolean vibeActive,
                                               boolean phoneMicEnabled,
                                               boolean transportConnected,
                                               boolean sessionStreaming,
                                               boolean micDriverUnavailable,
                                               boolean micStandbyActive,
                                               boolean micStartFailed) {
        return activityResumed
            && onKeyboardPage
            && vibeActive
            && phoneMicEnabled
            && transportConnected
            && sessionStreaming
            && !micDriverUnavailable
            && !micStandbyActive
            && !micStartFailed;
    }

    static int clampAutoSendDelay(int delayMs) {
        if (delayMs < MIN_AUTO_SEND_DELAY_MS) return MIN_AUTO_SEND_DELAY_MS;
        if (delayMs > MAX_AUTO_SEND_DELAY_MS) return MAX_AUTO_SEND_DELAY_MS;
        return delayMs;
    }

    static String normalizePresetId(String presetId) {
        if (presetId == null) return PRESET_DOUBAO;
        for (final PresetInfo info : DICTATION_PRESETS) {
            if (info.id.equals(presetId)) {
                return info.id;
            }
        }
        return PRESET_DOUBAO;
    }

    static PresetInfo presetInfo(String presetId) {
        final String norm = normalizePresetId(presetId);
        for (final PresetInfo info : DICTATION_PRESETS) {
            if (info.id.equals(norm)) return info;
        }
        return DICTATION_PRESETS[0];
    }

    static HotkeyConfig resolveEffectiveHotkey(String presetId, HotkeyConfig customHotkey,
                                                 boolean isWindowsHost) {
        final String norm = normalizePresetId(presetId);
        if (PRESET_DOUBAO.equals(norm)) {
            return new HotkeyConfig(HID_RALT, 0, DictationTriggerMode.HOLD);
        }
        if (PRESET_TYPELESS.equals(norm)) {
            return new HotkeyConfig(isWindowsHost ? HID_RALT : HID_FN, 0, DictationTriggerMode.HOLD);
        }
        if (PRESET_MACOS_DICTATION.equals(norm)) {
            return new HotkeyConfig(HID_FN, 0, DictationTriggerMode.DOUBLE_TAP_TOGGLE);
        }
        if (PRESET_WIN_VOICE.equals(norm)) {
            return new HotkeyConfig(HID_H, MOD_META, DictationTriggerMode.TAP_TOGGLE);
        }
        if (PRESET_CLAUDE_VOICE.equals(norm)) {
            return new HotkeyConfig(HID_SPACE, 0, DictationTriggerMode.HOLD);
        }
        return customHotkey != null
            ? customHotkey.copy()
            : new HotkeyConfig(HID_RALT, 0, DictationTriggerMode.HOLD);
    }

    static String keyName(int hidUsage, boolean isWindows) {
        switch (hidUsage) {
            case HID_FN: return "Fn";
            case HID_RALT: return isWindows ? "右 Alt" : "右 ⌥";
            case HID_RCTRL: return "右 Ctrl";
            case HID_RMETA: return isWindows ? "右 Win" : "右 ⌘";
            case HID_SPACE: return "Space";
            case HID_H: return "H";
            case HID_I: return "I";
            case HID_K: return "K";
            case HID_L: return "L";
            case HID_P: return "P";
            case HID_T: return "T";
            case HID_Z: return "Z";
            case HID_C: return "C";
            case HID_D: return "D";
            case HID_ENTER: return "↵";
            case HID_ESC: return "Esc";
            case HID_TAB: return "Tab";
            case HID_GRAVE: return "`";
            case HID_UP: return "↑";
            case HID_DOWN: return "↓";
            default:
                if (hidUsage >= HID_F13 && hidUsage <= HID_F20) {
                    return "F" + (13 + (hidUsage - HID_F13));
                }
                if (hidUsage >= 0x3A && hidUsage <= 0x45) {
                    return "F" + (1 + (hidUsage - 0x3A));
                }
                if (hidUsage >= 0x04 && hidUsage <= 0x1D) {
                    return String.valueOf((char) ('A' + (hidUsage - 0x04)));
                }
                return String.format(Locale.US, "0x%02X", hidUsage);
        }
    }

    static String mapForegroundAppToProfileId(String foregroundAppId) {
        if (foregroundAppId == null) return null;
        final String lower = foregroundAppId.trim().toLowerCase(Locale.US);
        if (lower.isEmpty()) return null;

        // CLI / Terminal hosts -> cli_agent
        if (lower.contains("terminal") || lower.contains("iterm")
                || lower.contains("warp") || lower.contains("ghostty")
                || lower.contains("wezterm") || lower.contains("alacritty")
                || lower.contains("kitty") || lower.contains("powershell")
                || lower.contains("pwsh") || lower.equals("cmd")
                || lower.equals("cmd.exe") || lower.contains("conemu")
                || lower.contains("wt.exe") || lower.contains("hyper")
                || lower.contains("tabby") || lower.contains("tmux")) {
            return PROFILE_CLI;
        }

        // IDE / Editor hosts -> ide_agent
        if (lower.contains("cursor") || lower.contains("vscode")
                || lower.contains("visual studio code") || lower.equals("code")
                || lower.endsWith(".code") || lower.endsWith(".code.exe")
                || lower.contains("code.exe") || lower.contains("windsurf")
                || lower.contains("zed") || lower.contains("xcode")
                || lower.contains("jetbrains") || lower.contains("intellij")
                || lower.contains("webstorm") || lower.contains("pycharm")
                || lower.contains("goland") || lower.contains("clion")
                || lower.contains("rider") || lower.contains("android studio")
                || lower.contains("androidstudio") || lower.contains("trae")
                || lower.contains("antigravity")) {
            return PROFILE_IDE;
        }

        return null;
    }

    static List<ActionProfile> createDefaultProfiles() {
        final List<ActionProfile> out = new ArrayList<>(3);

        final List<ActionSlot> cli = new ArrayList<>(8);
        cli.add(ActionSlot.shortcut("切换模式", HID_TAB, MOD_SHIFT, false));
        cli.add(ActionSlot.prompt("继续执行", "继续", true));
        cli.add(ActionSlot.prompt("清空会话", "/clear", true));
        cli.add(ActionSlot.prompt("压缩上下文", "/compact", true));
        cli.add(ActionSlot.shortcut("停止", HID_C, MOD_CTRL, false));
        cli.add(ActionSlot.prompt("查看差异", "git diff", true));
        cli.add(ActionSlot.prompt("跑测试", "运行测试并汇报失败原因", true));
        cli.add(ActionSlot.shortcut("撤销", HID_ESC, 0, false));
        out.add(new ActionProfile(PROFILE_CLI, "CLI Agent", cli));

        final List<ActionSlot> ide = new ArrayList<>(8);
        ide.add(ActionSlot.shortcut("内联编辑", HID_K, MOD_META, true));
        ide.add(ActionSlot.shortcut("对话面板", HID_L, MOD_META, true));
        ide.add(ActionSlot.shortcut("Agent", HID_I, MOD_META, true));
        ide.add(ActionSlot.shortcut("接受", HID_ENTER, MOD_META, true));
        ide.add(ActionSlot.shortcut("撤销", HID_Z, MOD_META, true));
        ide.add(ActionSlot.shortcut("命令面板", HID_P, MOD_META | MOD_SHIFT, true));
        ide.add(ActionSlot.shortcut("终端", HID_GRAVE, MOD_CTRL, false));
        ide.add(ActionSlot.prompt("审查改动", "审查当前未提交改动并指出风险", true));
        out.add(new ActionProfile(PROFILE_IDE, "IDE Agent", ide));

        final List<ActionSlot> shell = new ArrayList<>(8);
        shell.add(ActionSlot.shortcut("中断", HID_C, MOD_CTRL, false));
        shell.add(ActionSlot.shortcut("清屏", HID_L, MOD_CTRL, false));
        shell.add(ActionSlot.shortcut("上条", HID_UP, 0, false));
        shell.add(ActionSlot.shortcut("补全", HID_TAB, 0, false));
        shell.add(ActionSlot.prompt("git status", "git status", true));
        shell.add(ActionSlot.prompt("git diff", "git diff", true));
        shell.add(ActionSlot.shortcut("退出", HID_D, MOD_CTRL, false));
        shell.add(ActionSlot.shortcut("新标签", HID_T, MOD_META, true));
        out.add(new ActionProfile(PROFILE_SHELL, "通用终端", shell));

        return out;
    }

    static String serializeSettings(Settings settings) {
        final Settings s = settings != null ? settings : Settings.defaults();
        s.normalize();
        final StringBuilder sb = new StringBuilder(1024);
        sb.append('{');
        appendBool(sb, "phoneMicEnabled", s.phoneMicEnabled, true);
        appendStr(sb, "activePresetId", s.activePresetId, false);
        sb.append(",\"customHotkey\":{");
        appendInt(sb, "hidUsage", s.customHotkey.hidUsage, true);
        appendInt(sb, "modifiers", s.customHotkey.modifiers, false);
        appendStr(sb, "triggerMode", s.customHotkey.triggerMode.name(), false);
        sb.append('}');
        appendStr(sb, "activeProfileId", s.activeProfileId, false);
        appendBool(sb, "profileLocked", s.profileLocked, false);
        appendBool(sb, "autoSwitchProfile", s.autoSwitchProfile, false);
        appendInt(sb, "autoSendDelayMs", s.autoSendDelayMs, false);
        appendBool(sb, "cancelSendsEsc", s.cancelSendsEsc, false);
        sb.append(",\"profiles\":[");
        for (int i = 0; i < s.profiles.size(); i++) {
            if (i > 0) sb.append(',');
            final ActionProfile p = s.profiles.get(i);
            sb.append('{');
            appendStr(sb, "id", p.id, true);
            appendStr(sb, "name", p.name, false);
            sb.append(",\"slots\":[");
            for (int j = 0; j < p.slots.size(); j++) {
                if (j > 0) sb.append(',');
                final ActionSlot slot = p.slots.get(j);
                sb.append('{');
                appendStr(sb, "label", slot.label, true);
                appendStr(sb, "type", slot.type.name(), false);
                appendInt(sb, "hidUsage", slot.hidUsage, false);
                appendInt(sb, "modifiers", slot.modifiers, false);
                appendBool(sb, "adaptPrimaryMod", slot.adaptPrimaryMod, false);
                appendStr(sb, "promptText", slot.promptText, false);
                appendBool(sb, "autoEnter", slot.autoEnter, false);
                sb.append('}');
            }
            sb.append("]}");
        }
        sb.append("]}");
        return sb.toString();
    }

    @SuppressWarnings("unchecked")
    static Settings parseSettings(String json) {
        final Settings out = Settings.defaults();
        if (json == null || json.trim().isEmpty()) {
            return out;
        }
        final Object parsed;
        try {
            parsed = new JsonParser(json).parse();
        } catch (RuntimeException ignored) {
            return out;
        }
        if (!(parsed instanceof Map)) {
            return out;
        }
        final Map<String, Object> root = (Map<String, Object>) parsed;
        out.phoneMicEnabled = getBool(root, "phoneMicEnabled", out.phoneMicEnabled);
        out.activePresetId = getString(root, "activePresetId", out.activePresetId);
        out.activeProfileId = getString(root, "activeProfileId", out.activeProfileId);
        out.profileLocked = getBool(root, "profileLocked", out.profileLocked);
        out.autoSwitchProfile = getBool(root, "autoSwitchProfile", out.autoSwitchProfile);
        out.autoSendDelayMs = getInt(root, "autoSendDelayMs", out.autoSendDelayMs);
        out.cancelSendsEsc = getBool(root, "cancelSendsEsc", out.cancelSendsEsc);

        final Object customObj = root.get("customHotkey");
        if (customObj instanceof Map) {
            final Map<String, Object> cm = (Map<String, Object>) customObj;
            out.customHotkey = new HotkeyConfig(
                getInt(cm, "hidUsage", HID_RALT),
                getInt(cm, "modifiers", 0),
                DictationTriggerMode.fromName(getString(cm, "triggerMode", "HOLD")));
        }

        final Object profilesObj = root.get("profiles");
        if (profilesObj instanceof List) {
            final List<Object> plist = (List<Object>) profilesObj;
            if (!plist.isEmpty()) {
                final List<ActionProfile> loaded = new ArrayList<>();
                for (final Object item : plist) {
                    if (!(item instanceof Map)) continue;
                    final Map<String, Object> pm = (Map<String, Object>) item;
                    final String id = getString(pm, "id", "");
                    final String name = getString(pm, "name", id);
                    if (id.isEmpty()) continue;
                    final List<ActionSlot> slots = new ArrayList<>();
                    final Object slotsObj = pm.get("slots");
                    if (slotsObj instanceof List) {
                        for (final Object so : (List<Object>) slotsObj) {
                            if (!(so instanceof Map)) continue;
                            final Map<String, Object> sm = (Map<String, Object>) so;
                            slots.add(new ActionSlot(
                                getString(sm, "label", ""),
                                ActionType.fromName(getString(sm, "type", "HID_COMBO")),
                                getInt(sm, "hidUsage", 0),
                                getInt(sm, "modifiers", 0),
                                getBool(sm, "adaptPrimaryMod", false),
                                getString(sm, "promptText", ""),
                                getBool(sm, "autoEnter", false)));
                        }
                    }
                    loaded.add(new ActionProfile(id, name, slots));
                }
                if (!loaded.isEmpty()) {
                    out.profiles.clear();
                    out.profiles.addAll(loaded);
                }
            }
        }
        out.normalize();
        return out;
    }

    private static void appendStr(StringBuilder sb, String key, String value, boolean first) {
        if (!first) sb.append(',');
        sb.append('"').append(key).append("\":");
        appendJsonString(sb, value != null ? value : "");
    }

    private static void appendInt(StringBuilder sb, String key, int value, boolean first) {
        if (!first) sb.append(',');
        sb.append('"').append(key).append("\":").append(value);
    }

    private static void appendBool(StringBuilder sb, String key, boolean value, boolean first) {
        if (!first) sb.append(',');
        sb.append('"').append(key).append("\":").append(value ? "true" : "false");
    }

    private static void appendJsonString(StringBuilder sb, String value) {
        sb.append('"');
        for (int i = 0; i < value.length(); i++) {
            final char c = value.charAt(i);
            switch (c) {
                case '"': sb.append("\\\""); break;
                case '\\': sb.append("\\\\"); break;
                case '\b': sb.append("\\b"); break;
                case '\f': sb.append("\\f"); break;
                case '\n': sb.append("\\n"); break;
                case '\r': sb.append("\\r"); break;
                case '\t': sb.append("\\t"); break;
                default:
                    if (c < 0x20) {
                        sb.append(String.format(Locale.US, "\\u%04x", (int) c));
                    } else {
                        sb.append(c);
                    }
                    break;
            }
        }
        sb.append('"');
    }

    private static String getString(Map<String, Object> m, String key, String fallback) {
        final Object v = m.get(key);
        return v instanceof String ? (String) v : fallback;
    }

    private static boolean getBool(Map<String, Object> m, String key, boolean fallback) {
        final Object v = m.get(key);
        return v instanceof Boolean ? (Boolean) v : fallback;
    }

    private static int getInt(Map<String, Object> m, String key, int fallback) {
        final Object v = m.get(key);
        return v instanceof Number ? ((Number) v).intValue() : fallback;
    }

    private static final class JsonParser {
        private final String s;
        private int pos;

        JsonParser(String s) {
            this.s = s;
        }

        Object parse() {
            skipWs();
            final Object v = parseValue();
            skipWs();
            if (pos != s.length()) {
                throw new IllegalArgumentException("trailing data at " + pos);
            }
            return v;
        }

        private Object parseValue() {
            skipWs();
            if (pos >= s.length()) {
                throw new IllegalArgumentException("unexpected EOF");
            }
            final char c = s.charAt(pos);
            if (c == '{') return parseObject();
            if (c == '[') return parseArray();
            if (c == '"') return parseString();
            if (c == 't' && s.startsWith("true", pos)) { pos += 4; return Boolean.TRUE; }
            if (c == 'f' && s.startsWith("false", pos)) { pos += 5; return Boolean.FALSE; }
            if (c == 'n' && s.startsWith("null", pos)) { pos += 4; return null; }
            if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
            throw new IllegalArgumentException("unexpected char '" + c + "' at " + pos);
        }

        private Map<String, Object> parseObject() {
            expect('{');
            final Map<String, Object> map = new LinkedHashMap<>();
            skipWs();
            if (peek('}')) { pos++; return map; }
            while (true) {
                skipWs();
                final String key = parseString();
                skipWs();
                expect(':');
                final Object val = parseValue();
                map.put(key, val);
                skipWs();
                if (peek('}')) { pos++; return map; }
                expect(',');
            }
        }

        private List<Object> parseArray() {
            expect('[');
            final List<Object> list = new ArrayList<>();
            skipWs();
            if (peek(']')) { pos++; return list; }
            while (true) {
                list.add(parseValue());
                skipWs();
                if (peek(']')) { pos++; return list; }
                expect(',');
            }
        }

        private String parseString() {
            expect('"');
            final StringBuilder sb = new StringBuilder();
            while (pos < s.length()) {
                final char c = s.charAt(pos++);
                if (c == '"') return sb.toString();
                if (c == '\\') {
                    if (pos >= s.length()) throw new IllegalArgumentException("unterminated escape");
                    final char e = s.charAt(pos++);
                    switch (e) {
                        case '"': sb.append('"'); break;
                        case '\\': sb.append('\\'); break;
                        case '/': sb.append('/'); break;
                        case 'b': sb.append('\b'); break;
                        case 'f': sb.append('\f'); break;
                        case 'n': sb.append('\n'); break;
                        case 'r': sb.append('\r'); break;
                        case 't': sb.append('\t'); break;
                        case 'u':
                            if (pos + 4 > s.length()) throw new IllegalArgumentException("bad unicode escape");
                            final int code = Integer.parseInt(s.substring(pos, pos + 4), 16);
                            sb.append((char) code);
                            pos += 4;
                            break;
                        default:
                            throw new IllegalArgumentException("unknown escape: \\" + e);
                    }
                } else {
                    sb.append(c);
                }
            }
            throw new IllegalArgumentException("unterminated string");
        }

        private Number parseNumber() {
            final int start = pos;
            if (peek('-')) pos++;
            while (pos < s.length() && Character.isDigit(s.charAt(pos))) pos++;
            boolean isFloat = false;
            if (peek('.')) {
                isFloat = true;
                pos++;
                while (pos < s.length() && Character.isDigit(s.charAt(pos))) pos++;
            }
            if (peek('e') || peek('E')) {
                isFloat = true;
                pos++;
                if (peek('+') || peek('-')) pos++;
                while (pos < s.length() && Character.isDigit(s.charAt(pos))) pos++;
            }
            final String raw = s.substring(start, pos);
            return isFloat ? (Number) Double.parseDouble(raw) : (Number) Long.parseLong(raw);
        }

        private void skipWs() {
            while (pos < s.length()) {
                final char c = s.charAt(pos);
                if (c == ' ' || c == '\t' || c == '\n' || c == '\r') pos++;
                else break;
            }
        }

        private boolean peek(char c) {
            return pos < s.length() && s.charAt(pos) == c;
        }

        private void expect(char c) {
            if (!peek(c)) {
                throw new IllegalArgumentException("expected '" + c + "' at " + pos);
            }
            pos++;
        }
    }
}
