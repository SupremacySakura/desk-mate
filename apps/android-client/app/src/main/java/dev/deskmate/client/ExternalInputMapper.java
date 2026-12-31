package dev.deskmate.client;

import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;

/**
 * Pure-Java mapper from Android physical keyboard (KeyEvent.KEYCODE_*) and mouse
 * (MotionEvent.BUTTON_* / coordinates / deltas / scroll axes) events to DeskMate
 * wire protocol input events.
 *
 * ZERO Android SDK imports so it compiles and tests directly on host JDK 17 via
 * apps/android-client/tests/run_java_tests.sh.
 */
final class ExternalInputMapper {
    // Wire protocol constants (must match KeyboardLayout.java and protocol.rs exactly).
    static final int KEY_KIND = 6;
    static final int HID_FLAG_KEY_DOWN = 0x0001;
    static final int HID_FLAG_REPEAT = 0x0002;
    static final int HID_FLAG_CONSUMER_PAGE = 0x0004;
    static final int HID_FLAG_RELEASE_ALL = 0x0008;
    static final int HID_MOD_SHIFT = 0x0010;
    static final int HID_MOD_CTRL = 0x0020;
    static final int HID_MOD_ALT = 0x0040;
    static final int HID_MOD_META = 0x0080;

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

    // Android MotionEvent.BUTTON_* numeric values (kept here to avoid android.* imports).
    static final int ANDROID_BUTTON_PRIMARY = 1;
    static final int ANDROID_BUTTON_SECONDARY = 2;
    static final int ANDROID_BUTTON_TERTIARY = 4;
    static final int ANDROID_BUTTON_BACK = 8;
    static final int ANDROID_BUTTON_FORWARD = 16;

    // USB HID modifier usages.
    static final int HID_USAGE_CTRL_LEFT = 0xE0;
    static final int HID_USAGE_SHIFT_LEFT = 0xE1;
    static final int HID_USAGE_ALT_LEFT = 0xE2;
    static final int HID_USAGE_META_LEFT = 0xE3;
    static final int HID_USAGE_CTRL_RIGHT = 0xE4;
    static final int HID_USAGE_SHIFT_RIGHT = 0xE5;
    static final int HID_USAGE_ALT_RIGHT = 0xE6;
    static final int HID_USAGE_META_RIGHT = 0xE7;

    static final class WireInputEvent {
        final int kind;
        final int action;
        final int flags;
        final float x;
        final float y;
        final float dx;
        final float dy;
        final int keycode;

        WireInputEvent(int kind, int action, int flags,
                       float x, float y, float dx, float dy, int keycode) {
            this.kind = kind;
            this.action = action;
            this.flags = flags;
            this.x = x;
            this.y = y;
            this.dx = dx;
            this.dy = dy;
            this.keycode = keycode;
        }

        @Override
        public boolean equals(Object o) {
            if (this == o) return true;
            if (!(o instanceof WireInputEvent)) return false;
            final WireInputEvent that = (WireInputEvent) o;
            return kind == that.kind
                && action == that.action
                && flags == that.flags
                && Float.compare(that.x, x) == 0
                && Float.compare(that.y, y) == 0
                && Float.compare(that.dx, dx) == 0
                && Float.compare(that.dy, dy) == 0
                && keycode == that.keycode;
        }

        @Override
        public int hashCode() {
            return Objects.hash(kind, action, flags, x, y, dx, dy, keycode);
        }

        @Override
        public String toString() {
            return "WireInputEvent{kind=" + kind
                + ", action=" + action
                + ", flags=0x" + Integer.toHexString(flags)
                + ", x=" + x + ", y=" + y
                + ", dx=" + dx + ", dy=" + dy
                + ", keycode=" + keycode + '}';
        }
    }

    /**
     * Maps held raw HID usage -> actually emitted mapped HID usage so toggling
     * swapCtrlMeta mid-hold still releases the exact usage originally pressed.
     */
    private final Map<Integer, Integer> heldRawToMappedUsage = new HashMap<>();
    private int heldModMask;
    private int heldMouseButtonMask;
    private boolean hasLastPos;
    private float lastRawX;
    private float lastRawY;
    private boolean hasLastNormPos;
    private float lastNormX;
    private float lastNormY;

    static int mapAndroidKeyCodeToHidUsage(int androidKeyCode) {
        // Letters A..Z (29..54 -> 0x04..0x1D)
        if (androidKeyCode >= 29 && androidKeyCode <= 54) {
            return 0x04 + (androidKeyCode - 29);
        }
        // Digits 1..9 (8..16 -> 0x1E..0x26), 0 (7 -> 0x27)
        if (androidKeyCode >= 8 && androidKeyCode <= 16) {
            return 0x1E + (androidKeyCode - 8);
        }
        if (androidKeyCode == 7) {
            return 0x27;
        }
        // Function keys F1..F12 (131..142 -> 0x3A..0x45)
        if (androidKeyCode >= 131 && androidKeyCode <= 142) {
            return 0x3A + (androidKeyCode - 131);
        }
        switch (androidKeyCode) {
            // Navigation & editing
            case 66:  return 0x28; // KEYCODE_ENTER
            case 111: return 0x29; // KEYCODE_ESCAPE
            case 67:  return 0x2A; // KEYCODE_DEL (Backspace)
            case 61:  return 0x2B; // KEYCODE_TAB
            case 62:  return 0x2C; // KEYCODE_SPACE
            case 112: return 0x4C; // KEYCODE_FORWARD_DEL
            case 124: return 0x49; // KEYCODE_INSERT
            case 122: return 0x4A; // KEYCODE_MOVE_HOME
            case 123: return 0x4D; // KEYCODE_MOVE_END
            case 92:  return 0x4B; // KEYCODE_PAGE_UP
            case 93:  return 0x4E; // KEYCODE_PAGE_DOWN
            case 19:  return 0x52; // KEYCODE_DPAD_UP
            case 20:  return 0x51; // KEYCODE_DPAD_DOWN
            case 21:  return 0x50; // KEYCODE_DPAD_LEFT
            case 22:  return 0x4F; // KEYCODE_DPAD_RIGHT
            case 115: return 0x39; // KEYCODE_CAPS_LOCK
            case 120: return 0x46; // KEYCODE_SYSRQ
            case 116: return 0x47; // KEYCODE_SCROLL_LOCK
            case 121: return 0x48; // KEYCODE_BREAK

            // Punctuation
            case 69:  return 0x2D; // KEYCODE_MINUS
            case 70:  return 0x2E; // KEYCODE_EQUALS
            case 71:  return 0x2F; // KEYCODE_LEFT_BRACKET
            case 72:  return 0x30; // KEYCODE_RIGHT_BRACKET
            case 73:  return 0x31; // KEYCODE_BACKSLASH
            case 74:  return 0x33; // KEYCODE_SEMICOLON
            case 75:  return 0x34; // KEYCODE_APOSTROPHE
            case 68:  return 0x35; // KEYCODE_GRAVE
            case 55:  return 0x36; // KEYCODE_COMMA
            case 56:  return 0x37; // KEYCODE_PERIOD
            case 76:  return 0x38; // KEYCODE_SLASH

            // Modifiers
            case 113: return HID_USAGE_CTRL_LEFT;  // KEYCODE_CTRL_LEFT
            case 114: return HID_USAGE_CTRL_RIGHT; // KEYCODE_CTRL_RIGHT
            case 59:  return HID_USAGE_SHIFT_LEFT; // KEYCODE_SHIFT_LEFT
            case 60:  return HID_USAGE_SHIFT_RIGHT;// KEYCODE_SHIFT_RIGHT
            case 57:  return HID_USAGE_ALT_LEFT;   // KEYCODE_ALT_LEFT
            case 58:  return HID_USAGE_ALT_RIGHT;  // KEYCODE_ALT_RIGHT
            case 117: return HID_USAGE_META_LEFT;  // KEYCODE_META_LEFT
            case 118: return HID_USAGE_META_RIGHT; // KEYCODE_META_RIGHT

            // Numpad (143..161)
            case 143: return 0x53; // KEYCODE_NUM_LOCK
            case 144: return 0x62; // KEYCODE_NUMPAD_0
            case 145: return 0x59; // KEYCODE_NUMPAD_1
            case 146: return 0x5A; // KEYCODE_NUMPAD_2
            case 147: return 0x5B; // KEYCODE_NUMPAD_3
            case 148: return 0x5C; // KEYCODE_NUMPAD_4
            case 149: return 0x5D; // KEYCODE_NUMPAD_5
            case 150: return 0x5E; // KEYCODE_NUMPAD_6
            case 151: return 0x5F; // KEYCODE_NUMPAD_7
            case 152: return 0x60; // KEYCODE_NUMPAD_8
            case 153: return 0x61; // KEYCODE_NUMPAD_9
            case 154: return 0x54; // KEYCODE_NUMPAD_DIVIDE
            case 155: return 0x55; // KEYCODE_NUMPAD_MULTIPLY
            case 156: return 0x56; // KEYCODE_NUMPAD_SUBTRACT
            case 157: return 0x57; // KEYCODE_NUMPAD_ADD
            case 158: return 0x63; // KEYCODE_NUMPAD_DOT
            case 159: return 0x85; // KEYCODE_NUMPAD_COMMA
            case 160: return 0x58; // KEYCODE_NUMPAD_ENTER
            case 161: return 0x67; // KEYCODE_NUMPAD_EQUALS

            default:  return 0;
        }
    }

    static int swapCtrlMetaUsage(int usage) {
        switch (usage) {
            case HID_USAGE_CTRL_LEFT:  return HID_USAGE_META_LEFT;
            case HID_USAGE_META_LEFT:  return HID_USAGE_CTRL_LEFT;
            case HID_USAGE_CTRL_RIGHT: return HID_USAGE_META_RIGHT;
            case HID_USAGE_META_RIGHT: return HID_USAGE_CTRL_RIGHT;
            default:                   return usage;
        }
    }

    static int modifierBitForUsage(int usage) {
        switch (usage) {
            case HID_USAGE_SHIFT_LEFT:
            case HID_USAGE_SHIFT_RIGHT:
                return HID_MOD_SHIFT;
            case HID_USAGE_CTRL_LEFT:
            case HID_USAGE_CTRL_RIGHT:
                return HID_MOD_CTRL;
            case HID_USAGE_ALT_LEFT:
            case HID_USAGE_ALT_RIGHT:
                return HID_MOD_ALT;
            case HID_USAGE_META_LEFT:
            case HID_USAGE_META_RIGHT:
                return HID_MOD_META;
            default:
                return 0;
        }
    }

    static int mapAndroidButtonToWireButton(int androidButton) {
        switch (androidButton) {
            case ANDROID_BUTTON_PRIMARY:   return MOUSE_BUTTON_LEFT;
            case ANDROID_BUTTON_SECONDARY: return MOUSE_BUTTON_RIGHT;
            case ANDROID_BUTTON_TERTIARY:  return MOUSE_BUTTON_MIDDLE;
            case ANDROID_BUTTON_BACK:      return MOUSE_BUTTON_BACK;
            case ANDROID_BUTTON_FORWARD:   return MOUSE_BUTTON_FORWARD;
            default:                       return 0; // Ignore stylus & unknown buttons.
        }
    }

    static int androidButtonStateToWireMask(int androidButtonState) {
        int mask = 0;
        if ((androidButtonState & ANDROID_BUTTON_PRIMARY) != 0)   mask |= (1 << (MOUSE_BUTTON_LEFT - 1));
        if ((androidButtonState & ANDROID_BUTTON_SECONDARY) != 0) mask |= (1 << (MOUSE_BUTTON_RIGHT - 1));
        if ((androidButtonState & ANDROID_BUTTON_TERTIARY) != 0)  mask |= (1 << (MOUSE_BUTTON_MIDDLE - 1));
        if ((androidButtonState & ANDROID_BUTTON_BACK) != 0)      mask |= (1 << (MOUSE_BUTTON_BACK - 1));
        if ((androidButtonState & ANDROID_BUTTON_FORWARD) != 0)   mask |= (1 << (MOUSE_BUTTON_FORWARD - 1));
        return mask;
    }

    private static float clamp01(float value) {
        if (!Float.isFinite(value)) return 0f;
        if (value <= 0f) return 0f;
        if (value >= 1f) return 1f;
        return value;
    }

    private static float normalizeCoord(float value, float size) {
        if (!Float.isFinite(value) || !Float.isFinite(size) || size <= 0f) {
            return 0f;
        }
        return clamp01(value / size);
    }

    private void recomputeHeldModMask() {
        int mask = 0;
        for (int mappedUsage : heldRawToMappedUsage.values()) {
            mask |= modifierBitForUsage(mappedUsage);
        }
        heldModMask = mask;
    }

    WireInputEvent handleKeyEvent(int androidKeyCode, boolean isDown,
                                  boolean isRepeat, boolean swapCtrlMeta) {
        final int rawUsage = mapAndroidKeyCodeToHidUsage(androidKeyCode);
        if (rawUsage == 0) {
            return null;
        }
        final int mappedUsage;
        if (isDown) {
            final Integer existing = heldRawToMappedUsage.get(rawUsage);
            if (existing != null) {
                mappedUsage = existing;
            } else {
                mappedUsage = swapCtrlMeta ? swapCtrlMetaUsage(rawUsage) : rawUsage;
                heldRawToMappedUsage.put(rawUsage, mappedUsage);
                recomputeHeldModMask();
            }
            int flags = heldModMask | HID_FLAG_KEY_DOWN;
            if (isRepeat || existing != null) {
                flags |= HID_FLAG_REPEAT;
            }
            return new WireInputEvent(KEY_KIND, 0, flags, 0f, 0f, 0f, 0f, mappedUsage);
        }

        final Integer existing = heldRawToMappedUsage.remove(rawUsage);
        mappedUsage = existing != null
            ? existing
            : (swapCtrlMeta ? swapCtrlMetaUsage(rawUsage) : rawUsage);
        recomputeHeldModMask();
        return new WireInputEvent(KEY_KIND, 0, heldModMask, 0f, 0f, 0f, 0f, mappedUsage);
    }

    WireInputEvent handleMouseRelativeDelta(float dx, float dy) {
        if (!Float.isFinite(dx) || !Float.isFinite(dy)) {
            return null;
        }
        if (dx == 0f && dy == 0f) {
            return null;
        }
        return new WireInputEvent(
            MOUSE_KIND,
            MOUSE_ACTION_MOVE,
            MOUSE_FLAG_RELATIVE,
            0f, 0f, dx, dy,
            heldMouseButtonMask);
    }

    WireInputEvent handleMouseAbsoluteMove(float localX, float localY,
                                           float width, float height,
                                           boolean primaryScreen) {
        if (!Float.isFinite(localX) || !Float.isFinite(localY)) {
            return null;
        }
        final float nx = normalizeCoord(localX, width);
        final float ny = normalizeCoord(localY, height);
        lastRawX = localX;
        lastRawY = localY;
        hasLastPos = true;
        lastNormX = nx;
        lastNormY = ny;
        hasLastNormPos = true;
        final int flags = primaryScreen ? MOUSE_FLAG_PRIMARY_SCREEN : 0;
        return new WireInputEvent(
            MOUSE_KIND,
            MOUSE_ACTION_MOVE,
            flags,
            nx, ny, 0f, 0f,
            heldMouseButtonMask);
    }

    WireInputEvent handleMousePositionOrDelta(float x, float y,
                                              float width, float height,
                                              boolean isDirectDelta,
                                              boolean relativeMode,
                                              boolean primaryScreen) {
        if (isDirectDelta) {
            return handleMouseRelativeDelta(x, y);
        }
        if (relativeMode) {
            if (!Float.isFinite(x) || !Float.isFinite(y)) {
                return null;
            }
            if (!hasLastPos) {
                lastRawX = x;
                lastRawY = y;
                hasLastPos = true;
                return null;
            }
            final float dx = x - lastRawX;
            final float dy = y - lastRawY;
            lastRawX = x;
            lastRawY = y;
            return handleMouseRelativeDelta(dx, dy);
        }
        return handleMouseAbsoluteMove(x, y, width, height, primaryScreen);
    }

    List<WireInputEvent> handleMouseButtonsChanged(int androidButtonState,
                                                   boolean hasPosition,
                                                   float localX, float localY,
                                                   float width, float height,
                                                   boolean relativeMode,
                                                   boolean primaryScreen) {
        final int nextMask = androidButtonStateToWireMask(androidButtonState);
        if (nextMask == heldMouseButtonMask) {
            return Collections.emptyList();
        }
        float nx = lastNormX;
        float ny = lastNormY;
        boolean sendPos = false;
        if (!relativeMode && hasPosition && Float.isFinite(localX) && Float.isFinite(localY)
                && width > 0f && height > 0f) {
            nx = normalizeCoord(localX, width);
            ny = normalizeCoord(localY, height);
            lastNormX = nx;
            lastNormY = ny;
            hasLastNormPos = true;
            lastRawX = localX;
            lastRawY = localY;
            hasLastPos = true;
            sendPos = true;
        } else if (!relativeMode && hasLastNormPos) {
            sendPos = true;
        }

        int flags = 0;
        if (relativeMode) {
            flags = MOUSE_FLAG_RELATIVE;
            nx = 0f;
            ny = 0f;
        } else {
            if (sendPos) {
                flags |= MOUSE_FLAG_HAS_POSITION;
            } else {
                nx = 0f;
                ny = 0f;
            }
            if (primaryScreen) {
                flags |= MOUSE_FLAG_PRIMARY_SCREEN;
            }
        }

        final List<WireInputEvent> out = new ArrayList<>(2);
        for (int btn = MOUSE_BUTTON_LEFT; btn <= MOUSE_BUTTON_FORWARD; btn++) {
            final int bit = 1 << (btn - 1);
            final boolean wasHeld = (heldMouseButtonMask & bit) != 0;
            final boolean nowHeld = (nextMask & bit) != 0;
            if (!wasHeld && nowHeld) {
                out.add(new WireInputEvent(
                    MOUSE_KIND, MOUSE_ACTION_BUTTON_DOWN, flags, nx, ny, 0f, 0f, btn));
            } else if (wasHeld && !nowHeld) {
                out.add(new WireInputEvent(
                    MOUSE_KIND, MOUSE_ACTION_BUTTON_UP, flags, nx, ny, 0f, 0f, btn));
            }
        }
        heldMouseButtonMask = nextMask;
        return out;
    }

    WireInputEvent handleMouseScroll(float hScroll, float vScroll,
                                     boolean hasPosition,
                                     float localX, float localY,
                                     float width, float height,
                                     boolean relativeMode,
                                     boolean smoothScroll,
                                     boolean primaryScreen) {
        if (!Float.isFinite(hScroll) || !Float.isFinite(vScroll)) {
            return null;
        }
        if (hScroll == 0f && vScroll == 0f) {
            return null;
        }
        int flags = smoothScroll ? MOUSE_FLAG_SMOOTH_SCROLL : 0;
        float nx = 0f;
        float ny = 0f;
        if (relativeMode) {
            flags |= MOUSE_FLAG_RELATIVE;
        } else {
            if (hasPosition && Float.isFinite(localX) && Float.isFinite(localY)
                    && width > 0f && height > 0f) {
                nx = normalizeCoord(localX, width);
                ny = normalizeCoord(localY, height);
                flags |= MOUSE_FLAG_HAS_POSITION;
                lastNormX = nx;
                lastNormY = ny;
                hasLastNormPos = true;
            } else if (hasLastNormPos) {
                nx = lastNormX;
                ny = lastNormY;
                flags |= MOUSE_FLAG_HAS_POSITION;
            }
            if (primaryScreen) {
                flags |= MOUSE_FLAG_PRIMARY_SCREEN;
            }
        }
        return new WireInputEvent(
            MOUSE_KIND, MOUSE_ACTION_SCROLL, flags, nx, ny, hScroll, vScroll, 0);
    }

    WireInputEvent releaseAllMouseButtons() {
        hasLastPos = false;
        if (heldMouseButtonMask == 0) {
            return null;
        }
        heldMouseButtonMask = 0;
        return new WireInputEvent(MOUSE_KIND, MOUSE_ACTION_RELEASE_ALL, 0, 0f, 0f, 0f, 0f, 0);
    }

    List<WireInputEvent> buildReleaseAll() {
        final List<WireInputEvent> out = new ArrayList<>(2);
        if (!heldRawToMappedUsage.isEmpty()) {
            heldRawToMappedUsage.clear();
            heldModMask = 0;
            out.add(new WireInputEvent(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0f, 0f, 0f, 0f, 0));
        }
        if (heldMouseButtonMask != 0) {
            heldMouseButtonMask = 0;
            out.add(new WireInputEvent(MOUSE_KIND, MOUSE_ACTION_RELEASE_ALL, 0, 0f, 0f, 0f, 0f, 0));
        }
        hasLastPos = false;
        hasLastNormPos = false;
        return out;
    }

    void resetRelativeOrigin() {
        hasLastPos = false;
    }

    int heldModMask() {
        return heldModMask;
    }

    int heldMouseButtonMask() {
        return heldMouseButtonMask;
    }

    boolean hasHeldKeys() {
        return !heldRawToMappedUsage.isEmpty();
    }

    boolean hasHeldMouseButtons() {
        return heldMouseButtonMask != 0;
    }
}
