package dev.deskmate.client;

import java.util.List;

/**
 * Pure-Java unit tests for ExternalInputMapper (physical keyboard & mouse mapping).
 */
public final class ExternalInputMapperTest {
    private static int failures = 0;

    private static void check(boolean condition, String message) {
        if (!condition) {
            System.err.println("FAIL: " + message);
            failures++;
        }
    }

    private static void checkEquals(int expected, int actual, String message) {
        if (expected != actual) {
            System.err.println("FAIL: " + message + " (expected=" + expected + ", actual=" + actual + ")");
            failures++;
        }
    }

    private static void checkFloat(float expected, float actual, String message) {
        if (Math.abs(expected - actual) > 1e-5f) {
            System.err.println("FAIL: " + message + " (expected=" + expected + ", actual=" + actual + ")");
            failures++;
        }
    }

    public static void main(String[] args) {
        testWireProtocolConstants();
        testKeyCodeToHidUsageTable();
        testKeyEventsAndModifierBits();
        testSwapCtrlMetaMidHoldSafety();
        testAbsoluteMouseMoveDragAndFiveButtons();
        testRelativeMouseDirectDeltaAndDiffFromLastSample();
        testMouseScrollVerticalAndHorizontal();
        testBuildReleaseAllAndStylusIgnore();
        testSettingsSearchEntry();

        if (failures > 0) {
            System.err.println("ExternalInputMapperTest failed with " + failures + " failure(s).");
            System.exit(1);
        }
        System.out.println("ExternalInputMapperTest passed.");
    }

    private static void testWireProtocolConstants() {
        checkEquals(6, ExternalInputMapper.KEY_KIND, "KEY_KIND");
        checkEquals(0x0001, ExternalInputMapper.HID_FLAG_KEY_DOWN, "HID_FLAG_KEY_DOWN");
        checkEquals(0x0002, ExternalInputMapper.HID_FLAG_REPEAT, "HID_FLAG_REPEAT");
        checkEquals(0x0004, ExternalInputMapper.HID_FLAG_CONSUMER_PAGE, "HID_FLAG_CONSUMER_PAGE");
        checkEquals(0x0008, ExternalInputMapper.HID_FLAG_RELEASE_ALL, "HID_FLAG_RELEASE_ALL");
        checkEquals(0x0010, ExternalInputMapper.HID_MOD_SHIFT, "HID_MOD_SHIFT");
        checkEquals(0x0020, ExternalInputMapper.HID_MOD_CTRL, "HID_MOD_CTRL");
        checkEquals(0x0040, ExternalInputMapper.HID_MOD_ALT, "HID_MOD_ALT");
        checkEquals(0x0080, ExternalInputMapper.HID_MOD_META, "HID_MOD_META");

        checkEquals(8, ExternalInputMapper.MOUSE_KIND, "MOUSE_KIND");
        checkEquals(1, ExternalInputMapper.MOUSE_ACTION_MOVE, "MOUSE_ACTION_MOVE");
        checkEquals(2, ExternalInputMapper.MOUSE_ACTION_BUTTON_DOWN, "MOUSE_ACTION_BUTTON_DOWN");
        checkEquals(3, ExternalInputMapper.MOUSE_ACTION_BUTTON_UP, "MOUSE_ACTION_BUTTON_UP");
        checkEquals(4, ExternalInputMapper.MOUSE_ACTION_SCROLL, "MOUSE_ACTION_SCROLL");
        checkEquals(5, ExternalInputMapper.MOUSE_ACTION_RELEASE_ALL, "MOUSE_ACTION_RELEASE_ALL");

        checkEquals(0x0001, ExternalInputMapper.MOUSE_FLAG_RELATIVE, "MOUSE_FLAG_RELATIVE");
        checkEquals(0x0002, ExternalInputMapper.MOUSE_FLAG_HAS_POSITION, "MOUSE_FLAG_HAS_POSITION");
        checkEquals(0x0004, ExternalInputMapper.MOUSE_FLAG_SMOOTH_SCROLL, "MOUSE_FLAG_SMOOTH_SCROLL");
        checkEquals(0x0010, ExternalInputMapper.MOUSE_FLAG_PRIMARY_SCREEN, "MOUSE_FLAG_PRIMARY_SCREEN");
    }

    private static void testKeyCodeToHidUsageTable() {
        // Letters A..Z (29..54 -> 0x04..0x1D)
        for (int i = 0; i < 26; i++) {
            checkEquals(0x04 + i, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(29 + i),
                "letter index " + i);
        }
        // Digits 0..9
        checkEquals(0x27, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(7), "digit 0");
        for (int d = 1; d <= 9; d++) {
            checkEquals(0x1E + (d - 1), ExternalInputMapper.mapAndroidKeyCodeToHidUsage(7 + d),
                "digit " + d);
        }
        // Function keys F1..F12 (131..142 -> 0x3A..0x45)
        for (int f = 0; f < 12; f++) {
            checkEquals(0x3A + f, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(131 + f),
                "F" + (f + 1));
        }
        // Navigation & editing
        checkEquals(0x28, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(66), "ENTER");
        checkEquals(0x29, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(111), "ESCAPE");
        checkEquals(0x2A, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(67), "DEL/Backspace");
        checkEquals(0x2B, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(61), "TAB");
        checkEquals(0x2C, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(62), "SPACE");
        checkEquals(0x4C, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(112), "FORWARD_DEL");
        checkEquals(0x49, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(124), "INSERT");
        checkEquals(0x4A, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(122), "MOVE_HOME");
        checkEquals(0x4D, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(123), "MOVE_END");
        checkEquals(0x4B, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(92), "PAGE_UP");
        checkEquals(0x4E, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(93), "PAGE_DOWN");
        checkEquals(0x52, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(19), "DPAD_UP");
        checkEquals(0x51, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(20), "DPAD_DOWN");
        checkEquals(0x50, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(21), "DPAD_LEFT");
        checkEquals(0x4F, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(22), "DPAD_RIGHT");
        checkEquals(0x39, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(115), "CAPS_LOCK");
        checkEquals(0x46, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(120), "SYSRQ");
        checkEquals(0x47, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(116), "SCROLL_LOCK");
        checkEquals(0x48, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(121), "BREAK");
        // Punctuation
        checkEquals(0x2D, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(69), "MINUS");
        checkEquals(0x2E, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(70), "EQUALS");
        checkEquals(0x2F, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(71), "LEFT_BRACKET");
        checkEquals(0x30, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(72), "RIGHT_BRACKET");
        checkEquals(0x31, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(73), "BACKSLASH");
        checkEquals(0x33, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(74), "SEMICOLON");
        checkEquals(0x34, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(75), "APOSTROPHE");
        checkEquals(0x35, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(68), "GRAVE");
        checkEquals(0x36, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(55), "COMMA");
        checkEquals(0x37, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(56), "PERIOD");
        checkEquals(0x38, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(76), "SLASH");
        // Modifiers
        checkEquals(0xE0, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(113), "CTRL_LEFT");
        checkEquals(0xE4, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(114), "CTRL_RIGHT");
        checkEquals(0xE1, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(59), "SHIFT_LEFT");
        checkEquals(0xE5, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(60), "SHIFT_RIGHT");
        checkEquals(0xE2, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(57), "ALT_LEFT");
        checkEquals(0xE6, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(58), "ALT_RIGHT");
        checkEquals(0xE3, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(117), "META_LEFT");
        checkEquals(0xE7, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(118), "META_RIGHT");
        // Numpad (143..161)
        checkEquals(0x53, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(143), "NUM_LOCK");
        checkEquals(0x62, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(144), "NUMPAD_0");
        checkEquals(0x59, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(145), "NUMPAD_1");
        checkEquals(0x61, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(153), "NUMPAD_9");
        checkEquals(0x54, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(154), "NUMPAD_DIVIDE");
        checkEquals(0x55, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(155), "NUMPAD_MULTIPLY");
        checkEquals(0x56, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(156), "NUMPAD_SUBTRACT");
        checkEquals(0x57, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(157), "NUMPAD_ADD");
        checkEquals(0x63, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(158), "NUMPAD_DOT");
        checkEquals(0x85, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(159), "NUMPAD_COMMA");
        checkEquals(0x58, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(160), "NUMPAD_ENTER");
        checkEquals(0x67, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(161), "NUMPAD_EQUALS");
        // Unknown
        checkEquals(0, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(0), "UNKNOWN");
        checkEquals(0, ExternalInputMapper.mapAndroidKeyCodeToHidUsage(9999), "OUT_OF_RANGE");
    }

    private static void testKeyEventsAndModifierBits() {
        final ExternalInputMapper mapper = new ExternalInputMapper();
        check(mapper.handleKeyEvent(9999, true, false, false) == null, "unknown key ignored");

        // Press Left Shift (59 -> 0xE1)
        final ExternalInputMapper.WireInputEvent shiftDown = mapper.handleKeyEvent(59, true, false, false);
        check(shiftDown != null, "shiftDown non-null");
        checkEquals(ExternalInputMapper.KEY_KIND, shiftDown.kind, "shiftDown kind");
        checkEquals(0xE1, shiftDown.keycode, "shiftDown usage");
        checkEquals(ExternalInputMapper.HID_MOD_SHIFT | ExternalInputMapper.HID_FLAG_KEY_DOWN,
            shiftDown.flags, "shiftDown flags");

        // Press A (29 -> 0x04) while Shift held
        final ExternalInputMapper.WireInputEvent aDown = mapper.handleKeyEvent(29, true, false, false);
        checkEquals(0x04, aDown.keycode, "aDown usage");
        checkEquals(ExternalInputMapper.HID_MOD_SHIFT | ExternalInputMapper.HID_FLAG_KEY_DOWN,
            aDown.flags, "aDown carries shift bit");

        // Repeat A
        final ExternalInputMapper.WireInputEvent aRepeat = mapper.handleKeyEvent(29, true, true, false);
        checkEquals(
            ExternalInputMapper.HID_MOD_SHIFT
                | ExternalInputMapper.HID_FLAG_KEY_DOWN
                | ExternalInputMapper.HID_FLAG_REPEAT,
            aRepeat.flags, "aRepeat flags");

        // Release A while Shift still held
        final ExternalInputMapper.WireInputEvent aUp = mapper.handleKeyEvent(29, false, false, false);
        checkEquals(0x04, aUp.keycode, "aUp usage");
        checkEquals(ExternalInputMapper.HID_MOD_SHIFT, aUp.flags, "aUp keeps shift bit");

        // Release Shift
        final ExternalInputMapper.WireInputEvent shiftUp = mapper.handleKeyEvent(59, false, false, false);
        checkEquals(0, shiftUp.flags, "shiftUp clears shift bit");
        check(!mapper.hasHeldKeys(), "no held keys after release");
    }

    private static void testSwapCtrlMetaMidHoldSafety() {
        final ExternalInputMapper mapper = new ExternalInputMapper();
        // Press Left Ctrl (113) with swapCtrlMeta=true -> emitted as Left Meta (0xE3) with HID_MOD_META
        final ExternalInputMapper.WireInputEvent ctrlDown = mapper.handleKeyEvent(113, true, false, true);
        checkEquals(0xE3, ctrlDown.keycode, "swapped left ctrl down emits left meta usage");
        checkEquals(ExternalInputMapper.HID_MOD_META | ExternalInputMapper.HID_FLAG_KEY_DOWN,
            ctrlDown.flags, "swapped left ctrl sets HID_MOD_META");

        // Toggle swapCtrlMeta=false mid-hold and press Right Meta (118) -> emits Right Meta (0xE7)
        final ExternalInputMapper.WireInputEvent rMetaDown = mapper.handleKeyEvent(118, true, false, false);
        checkEquals(0xE7, rMetaDown.keycode, "unswapped right meta emits 0xE7");

        // Now release Left Ctrl (113) with swapCtrlMeta=false -> MUST still release 0xE3 (the originally pressed usage)!
        final ExternalInputMapper.WireInputEvent ctrlUp = mapper.handleKeyEvent(113, false, false, false);
        checkEquals(0xE3, ctrlUp.keycode, "mid-hold toggle still releases originally pressed 0xE3");
        checkEquals(ExternalInputMapper.HID_MOD_META, ctrlUp.flags, "right meta still held");

        // Release Right Meta
        final ExternalInputMapper.WireInputEvent rMetaUp = mapper.handleKeyEvent(118, false, false, false);
        checkEquals(0xE7, rMetaUp.keycode, "releases 0xE7");
        checkEquals(0, rMetaUp.flags, "all modifiers released");

        // Also check Right Ctrl <-> Right Meta swap
        final ExternalInputMapper.WireInputEvent rCtrlSwapped = mapper.handleKeyEvent(114, true, false, true);
        checkEquals(0xE7, rCtrlSwapped.keycode, "swapped right ctrl emits right meta");
        final ExternalInputMapper.WireInputEvent rMetaSwapped = mapper.handleKeyEvent(118, true, false, true);
        checkEquals(0xE4, rMetaSwapped.keycode, "swapped right meta emits right ctrl");
        checkEquals(ExternalInputMapper.HID_MOD_META | ExternalInputMapper.HID_MOD_CTRL
            | ExternalInputMapper.HID_FLAG_KEY_DOWN, rMetaSwapped.flags, "both mod bits set");
        final ExternalInputMapper.WireInputEvent rCtrlUp = mapper.handleKeyEvent(114, false, false, false);
        checkEquals(0xE7, rCtrlUp.keycode, "right ctrl mid-hold release emits 0xE7");
        final ExternalInputMapper.WireInputEvent rMetaUp2 = mapper.handleKeyEvent(118, false, false, false);
        checkEquals(0xE4, rMetaUp2.keycode, "right meta mid-hold release emits 0xE4");
    }

    private static void testAbsoluteMouseMoveDragAndFiveButtons() {
        final ExternalInputMapper mapper = new ExternalInputMapper();
        // Move to center of 1000x500 display surface
        final ExternalInputMapper.WireInputEvent move =
            mapper.handleMousePositionOrDelta(500f, 250f, 1000f, 500f, false, false, false);
        checkEquals(ExternalInputMapper.MOUSE_KIND, move.kind, "abs move kind");
        checkEquals(ExternalInputMapper.MOUSE_ACTION_MOVE, move.action, "abs move action");
        checkEquals(0, move.flags, "abs move flags on display page");
        checkFloat(0.5f, move.x, "abs move x");
        checkFloat(0.5f, move.y, "abs move y");
        checkEquals(0, move.keycode, "abs move no buttons held");

        // Primary screen flag when in non-display mode
        final ExternalInputMapper.WireInputEvent movePrimary =
            mapper.handleMousePositionOrDelta(1500f, -20f, 1000f, 500f, false, false, true);
        checkEquals(ExternalInputMapper.MOUSE_FLAG_PRIMARY_SCREEN, movePrimary.flags, "primary screen flag");
        checkFloat(1.0f, movePrimary.x, "clamped max x");
        checkFloat(0.0f, movePrimary.y, "clamped min y");

        // Press all 5 buttons one check at a time
        final List<ExternalInputMapper.WireInputEvent> leftDown =
            mapper.handleMouseButtonsChanged(ExternalInputMapper.ANDROID_BUTTON_PRIMARY,
                true, 200f, 100f, 1000f, 500f, false, false);
        checkEquals(1, leftDown.size(), "left down emitted once");
        checkEquals(ExternalInputMapper.MOUSE_ACTION_BUTTON_DOWN, leftDown.get(0).action, "left down action");
        checkEquals(ExternalInputMapper.MOUSE_BUTTON_LEFT, leftDown.get(0).keycode, "left button id");
        checkEquals(ExternalInputMapper.MOUSE_FLAG_HAS_POSITION, leftDown.get(0).flags, "has position flag");
        checkFloat(0.2f, leftDown.get(0).x, "button down x");
        checkFloat(0.2f, leftDown.get(0).y, "button down y");

        // Duplicate notification with same buttonState emits nothing
        check(mapper.handleMouseButtonsChanged(ExternalInputMapper.ANDROID_BUTTON_PRIMARY,
            true, 200f, 100f, 1000f, 500f, false, false).isEmpty(), "duplicate button state ignored");

        // Drag while left button held
        final ExternalInputMapper.WireInputEvent drag =
            mapper.handleMousePositionOrDelta(400f, 300f, 1000f, 500f, false, false, false);
        checkEquals(1, drag.keycode, "drag move carries held button bitmask bit0");

        // Press secondary + tertiary + back + forward together
        final int allFive = ExternalInputMapper.ANDROID_BUTTON_PRIMARY
            | ExternalInputMapper.ANDROID_BUTTON_SECONDARY
            | ExternalInputMapper.ANDROID_BUTTON_TERTIARY
            | ExternalInputMapper.ANDROID_BUTTON_BACK
            | ExternalInputMapper.ANDROID_BUTTON_FORWARD;
        final List<ExternalInputMapper.WireInputEvent> fourMore =
            mapper.handleMouseButtonsChanged(allFive, true, 400f, 300f, 1000f, 500f, false, false);
        checkEquals(4, fourMore.size(), "4 additional buttons pressed");
        checkEquals(ExternalInputMapper.MOUSE_BUTTON_RIGHT, fourMore.get(0).keycode, "right");
        checkEquals(ExternalInputMapper.MOUSE_BUTTON_MIDDLE, fourMore.get(1).keycode, "middle");
        checkEquals(ExternalInputMapper.MOUSE_BUTTON_BACK, fourMore.get(2).keycode, "back");
        checkEquals(ExternalInputMapper.MOUSE_BUTTON_FORWARD, fourMore.get(3).keycode, "forward");
        checkEquals(0x1F, mapper.heldMouseButtonMask(), "all 5 button bits set");

        // Move carries full bitmask 0x1F
        final ExternalInputMapper.WireInputEvent dragAll =
            mapper.handleMousePositionOrDelta(600f, 250f, 1000f, 500f, false, false, false);
        checkEquals(0x1F, dragAll.keycode, "move carries 0x1F button bitmask");

        // Release all 5 buttons
        final List<ExternalInputMapper.WireInputEvent> allUp =
            mapper.handleMouseButtonsChanged(0, true, 600f, 250f, 1000f, 500f, false, false);
        checkEquals(5, allUp.size(), "all 5 buttons released");
        checkEquals(ExternalInputMapper.MOUSE_ACTION_BUTTON_UP, allUp.get(0).action, "up action");
        checkEquals(0, mapper.heldMouseButtonMask(), "mask cleared");
    }

    private static void testRelativeMouseDirectDeltaAndDiffFromLastSample() {
        final ExternalInputMapper mapper = new ExternalInputMapper();
        // Direct delta (from requestPointerCapture / SOURCE_MOUSE_RELATIVE)
        final ExternalInputMapper.WireInputEvent d0 =
            mapper.handleMousePositionOrDelta(0f, 0f, 1000f, 500f, true, true, false);
        check(d0 == null, "zero direct delta dropped");

        final ExternalInputMapper.WireInputEvent d1 =
            mapper.handleMousePositionOrDelta(12.5f, -7.25f, 1000f, 500f, true, true, false);
        check(d1 != null, "non-zero direct delta emitted");
        checkEquals(ExternalInputMapper.MOUSE_KIND, d1.kind, "rel kind");
        checkEquals(ExternalInputMapper.MOUSE_ACTION_MOVE, d1.action, "rel action");
        checkEquals(ExternalInputMapper.MOUSE_FLAG_RELATIVE, d1.flags, "rel flag");
        checkFloat(12.5f, d1.dx, "rel dx");
        checkFloat(-7.25f, d1.dy, "rel dy");

        // Diff-from-last-sample relative mode
        mapper.resetRelativeOrigin();
        final ExternalInputMapper.WireInputEvent firstSample =
            mapper.handleMousePositionOrDelta(100f, 200f, 1000f, 500f, false, true, false);
        check(firstSample == null, "first sample seeds origin without jump");
        final ExternalInputMapper.WireInputEvent secondSample =
            mapper.handleMousePositionOrDelta(115f, 190f, 1000f, 500f, false, true, false);
        check(secondSample != null, "second sample emits delta");
        checkEquals(ExternalInputMapper.MOUSE_FLAG_RELATIVE, secondSample.flags, "diff rel flag");
        checkFloat(15f, secondSample.dx, "diff dx");
        checkFloat(-10f, secondSample.dy, "diff dy");

        // Button press in relative mode sets MOUSE_FLAG_RELATIVE and clears x/y
        final List<ExternalInputMapper.WireInputEvent> relBtn =
            mapper.handleMouseButtonsChanged(ExternalInputMapper.ANDROID_BUTTON_SECONDARY,
                false, 0f, 0f, 1000f, 500f, true, true);
        checkEquals(1, relBtn.size(), "rel button emitted");
        checkEquals(ExternalInputMapper.MOUSE_FLAG_RELATIVE, relBtn.get(0).flags, "rel button flag");
        checkEquals(ExternalInputMapper.MOUSE_BUTTON_RIGHT, relBtn.get(0).keycode, "rel right button");
    }

    private static void testMouseScrollVerticalAndHorizontal() {
        final ExternalInputMapper mapper = new ExternalInputMapper();
        check(mapper.handleMouseScroll(0f, 0f, true, 500f, 250f, 1000f, 500f, false, false, false) == null,
            "zero scroll ignored");

        final ExternalInputMapper.WireInputEvent absScroll =
            mapper.handleMouseScroll(-1.0f, 3.0f, true, 500f, 250f, 1000f, 500f, false, false, false);
        checkEquals(ExternalInputMapper.MOUSE_KIND, absScroll.kind, "scroll kind");
        checkEquals(ExternalInputMapper.MOUSE_ACTION_SCROLL, absScroll.action, "scroll action");
        checkEquals(ExternalInputMapper.MOUSE_FLAG_HAS_POSITION, absScroll.flags, "abs scroll flags");
        checkFloat(0.5f, absScroll.x, "scroll x");
        checkFloat(0.5f, absScroll.y, "scroll y");
        checkFloat(-1.0f, absScroll.dx, "scroll dx");
        checkFloat(3.0f, absScroll.dy, "scroll dy");

        final ExternalInputMapper.WireInputEvent smoothRelScroll =
            mapper.handleMouseScroll(0f, -12.5f, false, 0f, 0f, 1000f, 500f, true, true, true);
        checkEquals(ExternalInputMapper.MOUSE_FLAG_RELATIVE | ExternalInputMapper.MOUSE_FLAG_SMOOTH_SCROLL,
            smoothRelScroll.flags, "smooth relative scroll flags");
        checkFloat(-12.5f, smoothRelScroll.dy, "smooth rel dy");

        final ExternalInputMapper.WireInputEvent primaryScroll =
            mapper.handleMouseScroll(2.0f, 0f, true, 250f, 400f, 1000f, 500f, false, false, true);
        checkEquals(ExternalInputMapper.MOUSE_FLAG_HAS_POSITION | ExternalInputMapper.MOUSE_FLAG_PRIMARY_SCREEN,
            primaryScroll.flags, "primary screen scroll flags");
    }

    private static void testBuildReleaseAllAndStylusIgnore() {
        final ExternalInputMapper mapper = new ExternalInputMapper();
        check(mapper.buildReleaseAll().isEmpty(), "empty release all when nothing held");

        // Stylus buttons (32, 64) must be completely ignored
        checkEquals(0, ExternalInputMapper.mapAndroidButtonToWireButton(32), "stylus primary ignored");
        checkEquals(0, ExternalInputMapper.mapAndroidButtonToWireButton(64), "stylus secondary ignored");
        checkEquals(0, ExternalInputMapper.androidButtonStateToWireMask(32 | 64), "stylus mask ignored");

        mapper.handleKeyEvent(29, true, false, false);
        mapper.handleMouseButtonsChanged(ExternalInputMapper.ANDROID_BUTTON_PRIMARY,
            true, 100f, 100f, 500f, 500f, false, false);
        check(mapper.hasHeldKeys(), "has held keys");
        check(mapper.hasHeldMouseButtons(), "has held mouse buttons");

        final List<ExternalInputMapper.WireInputEvent> rel = mapper.buildReleaseAll();
        checkEquals(2, rel.size(), "emits key and mouse release-all");
        checkEquals(ExternalInputMapper.KEY_KIND, rel.get(0).kind, "key release kind");
        checkEquals(ExternalInputMapper.HID_FLAG_RELEASE_ALL, rel.get(0).flags, "key release flag");
        checkEquals(ExternalInputMapper.MOUSE_KIND, rel.get(1).kind, "mouse release kind");
        checkEquals(ExternalInputMapper.MOUSE_ACTION_RELEASE_ALL, rel.get(1).action, "mouse release action");
        check(!mapper.hasHeldKeys(), "keys cleared");
        check(!mapper.hasHeldMouseButtons(), "mouse buttons cleared");
        check(mapper.buildReleaseAll().isEmpty(), "second release-all empty");
    }

    private static void testSettingsSearchEntry() {
        final List<MobileWorkspaceModel.SettingsSearchHit> hits =
            MobileWorkspaceModel.searchSettings("蓝牙键盘");
        check(!hits.isEmpty(), "search finds 蓝牙键盘");
        check("external_input".equals(hits.get(0).itemId), "top hit is external_input");
        check(hits.get(0).group == MobileWorkspaceModel.SettingsGroup.INPUT, "group is INPUT");
        check(!MobileWorkspaceModel.searchSettings("相对鼠标").isEmpty(), "search finds 相对鼠标");
        check(!MobileWorkspaceModel.searchSettings("交换Ctrl").isEmpty(), "search finds 交换Ctrl");
    }
}
