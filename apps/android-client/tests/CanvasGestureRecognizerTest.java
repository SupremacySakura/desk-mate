package dev.deskmate.client;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

/**
 * Pure Java 17 host-side unit tests for CanvasGestureRecognizer and PenRoutingLogic
 * palm-rejection / stylus-window activation gating (zero Android SDK dependency).
 * Executed via apps/common/tests/run_android_logic_test.sh.
 */
public final class CanvasGestureRecognizerTest {
    private static int failures = 0;

    private static void check(boolean condition, String msg) {
        if (!condition) {
            System.err.println("FAIL: " + msg);
            ++failures;
        }
    }

    private static void checkEquals(int actual, int expected, String msg) {
        if (actual != expected) {
            System.err.println("FAIL: " + msg + " (expected=" + expected + ", actual=" + actual + ")");
            ++failures;
        }
    }

    private static void checkEquals(String actual, String expected, String msg) {
        if (expected == null ? actual != null : !expected.equals(actual)) {
            System.err.println("FAIL: " + msg + " (expected=" + expected + ", actual=" + actual + ")");
            ++failures;
        }
    }

    private static final class RecordingListener implements CanvasGestureRecognizer.Listener {
        final List<CanvasGestureRecognizer.ShortcutSpec> shortcuts = new ArrayList<>();
        final List<List<CanvasGestureRecognizer.TrackpadOutputEvent>> trackpadBatches = new ArrayList<>();
        int trackpadCancelCount = 0;
        final List<Boolean> displayCancels = new ArrayList<>();
        final List<List<CanvasGestureRecognizer.DisplayOutputPoint>> displayFrames = new ArrayList<>();

        @Override
        public void onTriggerShortcut(CanvasGestureRecognizer.ShortcutSpec spec) {
            shortcuts.add(spec);
        }

        @Override
        public void onTrackpadFrame(List<CanvasGestureRecognizer.TrackpadOutputEvent> events) {
            trackpadBatches.add(new ArrayList<>(events));
        }

        @Override
        public void onTrackpadCancel() {
            ++trackpadCancelCount;
        }

        @Override
        public void onDisplayTouchFrame(boolean cancel, List<CanvasGestureRecognizer.DisplayOutputPoint> points) {
            displayCancels.add(cancel);
            displayFrames.add(new ArrayList<>(points));
        }
    }

    private static CanvasGestureRecognizer.PointerInput finger(int id, int phase, float x, float y) {
        return new CanvasGestureRecognizer.PointerInput(id, phase, x, y, 8f, 0.05f, false);
    }

    private static void testTwoFingerTapUndoMacAndWindows() {
        // macOS Undo: Cmd+Z, staggered second finger <= 140 ms
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, true);
        final RecordingListener listener = new RecordingListener();

        rec.processTouchFrame(1000L, 1200f, 800f,
            Collections.singletonList(finger(0, CanvasGestureRecognizer.PHASE_DOWN, 400f, 300f)),
            true, false, false, -1L, false, listener);
        rec.processTouchFrame(1080L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_MOVE, 403f, 302f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 480f, 305f)),
            true, false, false, -1L, false, listener);
        rec.processTouchFrame(1160L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 404f, 302f),
                finger(1, CanvasGestureRecognizer.PHASE_UP, 482f, 306f)),
            true, false, false, -1L, false, listener);

        checkEquals(listener.shortcuts.size(), 1, "macOS 2-finger tap triggers 1 shortcut");
        checkEquals(listener.shortcuts.get(0).action, CanvasGestureRecognizer.ACTION_UNDO, "action=undo");
        checkEquals(listener.shortcuts.get(0).modMask, TabletExpressKeys.HID_MOD_META, "macOS Undo Meta mask");
        checkEquals(listener.shortcuts.get(0).hidUsage, TabletExpressKeys.HID_KEY_Z, "macOS Undo Z");
        checkEquals(listener.shortcuts.get(0).toastText, "撤销 ⌘Z", "macOS Undo toast");
        checkEquals(listener.trackpadBatches.size(), 0, "quick tap emits no trackpad batches");
        check(rec.isIdle(), "recognizer returns idle after 2-finger tap");

        // Windows Undo: Ctrl+Z
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, false);
        final RecordingListener winListener = new RecordingListener();
        rec.processTouchFrame(2000L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 400f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 470f, 310f)),
            true, false, false, -1L, false, winListener);
        rec.processTouchFrame(2110L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 402f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_UP, 471f, 311f)),
            true, false, false, -1L, false, winListener);

        checkEquals(winListener.shortcuts.size(), 1, "Windows 2-finger tap triggers 1 shortcut");
        checkEquals(winListener.shortcuts.get(0).modMask, TabletExpressKeys.HID_MOD_CTRL, "Windows Undo Ctrl mask");
        checkEquals(winListener.shortcuts.get(0).hidUsage, TabletExpressKeys.HID_KEY_Z, "Windows Undo Z");
        checkEquals(winListener.shortcuts.get(0).toastText, "撤销 Ctrl+Z", "Windows Undo toast");

        // Reject too-slow 2-finger hold (> 280 ms) and late join (> 140 ms)
        final RecordingListener lateListener = new RecordingListener();
        rec.processTouchFrame(3000L, 1200f, 800f,
            Collections.singletonList(finger(0, CanvasGestureRecognizer.PHASE_DOWN, 400f, 300f)),
            true, false, false, -1L, false, lateListener);
        rec.processTouchFrame(3160L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_MOVE, 400f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 460f, 300f)),
            true, false, false, -1L, false, lateListener);
        rec.processTouchFrame(3210L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 400f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_UP, 460f, 300f)),
            true, false, false, -1L, false, lateListener);
        checkEquals(lateListener.shortcuts.size(), 0, "second finger joining >140ms does not trigger undo");

        final RecordingListener slowListener = new RecordingListener();
        rec.processTouchFrame(4000L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 400f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 470f, 300f)),
            true, false, false, -1L, false, slowListener);
        rec.processTouchFrame(4310L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 401f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_UP, 471f, 300f)),
            true, false, false, -1L, false, slowListener);
        checkEquals(slowListener.shortcuts.size(), 0, "2-finger tap >280ms does not trigger undo");
    }

    private static void testThreeFingerTapRedoMacAndWindows() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, true);
        final RecordingListener macListener = new RecordingListener();

        rec.processTouchFrame(1000L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 300f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 360f, 300f)),
            true, false, false, -1L, false, macListener);
        rec.processTouchFrame(1060L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_MOVE, 302f, 301f),
                finger(1, CanvasGestureRecognizer.PHASE_MOVE, 362f, 301f),
                finger(2, CanvasGestureRecognizer.PHASE_DOWN, 420f, 305f)),
            true, false, false, -1L, false, macListener);
        rec.processTouchFrame(1240L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 302f, 302f),
                finger(1, CanvasGestureRecognizer.PHASE_UP, 363f, 302f),
                finger(2, CanvasGestureRecognizer.PHASE_UP, 422f, 306f)),
            true, false, false, -1L, false, macListener);

        checkEquals(macListener.shortcuts.size(), 1, "macOS 3-finger tap triggers 1 shortcut");
        checkEquals(macListener.shortcuts.get(0).action, CanvasGestureRecognizer.ACTION_REDO, "action=redo");
        checkEquals(
            macListener.shortcuts.get(0).modMask,
            TabletExpressKeys.HID_MOD_META | TabletExpressKeys.HID_MOD_SHIFT,
            "macOS Redo Shift+Meta mask");
        checkEquals(macListener.shortcuts.get(0).hidUsage, TabletExpressKeys.HID_KEY_Z, "macOS Redo Z");
        checkEquals(macListener.shortcuts.get(0).toastText, "重做 ⇧⌘Z", "macOS Redo toast");

        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, false);
        final RecordingListener winListener = new RecordingListener();
        rec.processTouchFrame(2000L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 300f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 360f, 300f),
                finger(2, CanvasGestureRecognizer.PHASE_DOWN, 420f, 300f)),
            true, false, false, -1L, false, winListener);
        rec.processTouchFrame(2220L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 300f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_UP, 360f, 300f),
                finger(2, CanvasGestureRecognizer.PHASE_UP, 420f, 300f)),
            true, false, false, -1L, false, winListener);

        checkEquals(winListener.shortcuts.size(), 1, "Windows 3-finger tap triggers 1 shortcut");
        checkEquals(winListener.shortcuts.get(0).modMask, TabletExpressKeys.HID_MOD_CTRL, "Windows Redo Ctrl mask");
        checkEquals(winListener.shortcuts.get(0).hidUsage, TabletExpressKeys.HID_KEY_Y, "Windows Redo Y");
        checkEquals(winListener.shortcuts.get(0).toastText, "重做 Ctrl+Y", "Windows Redo toast");
    }

    private static void testTwoFingerPanAndPinchTrackpadNoUndo() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, true);
        final RecordingListener listener = new RecordingListener();

        // Both down together
        rec.processTouchFrame(1000L, 1000f, 500f,
            Arrays.asList(
                finger(10, CanvasGestureRecognizer.PHASE_DOWN, 400f, 250f),
                finger(11, CanvasGestureRecognizer.PHASE_DOWN, 500f, 250f)),
            true, false, false, -1L, false, listener);
        check(!rec.isActiveTrackpadPanPinch(), "not yet pan/pinch before threshold");
        checkEquals(listener.trackpadBatches.size(), 0, "no trackpad output before move threshold");

        // Move > 14 dp -> enters pan/pinch and emits initial DOWN batch + MOVE batch
        rec.processTouchFrame(1030L, 1000f, 500f,
            Arrays.asList(
                finger(10, CanvasGestureRecognizer.PHASE_MOVE, 430f, 250f),
                finger(11, CanvasGestureRecognizer.PHASE_MOVE, 535f, 250f)),
            true, false, false, -1L, false, listener);
        check(rec.isActiveTrackpadPanPinch(), "entered trackpad pan/pinch state on pan");
        check(listener.trackpadBatches.size() >= 2, "emitted initial DOWN + current MOVE trackpad batch");
        final List<CanvasGestureRecognizer.TrackpadOutputEvent> firstBatch = listener.trackpadBatches.get(0);
        checkEquals(firstBatch.size(), 2, "first batch has 2 DOWN pointers");
        checkEquals(firstBatch.get(0).kind, CanvasGestureRecognizer.TP_KIND_DOWN, "first batch kind DOWN");
        check(firstBatch.get(1).commit && !firstBatch.get(0).commit, "only last event has commit=true");

        // Lift one finger then second finger quickly (< 280 ms total) -> MUST NOT trigger Undo
        rec.processTouchFrame(1090L, 1000f, 500f,
            Arrays.asList(
                finger(10, CanvasGestureRecognizer.PHASE_UP, 430f, 250f),
                finger(11, CanvasGestureRecognizer.PHASE_MOVE, 540f, 255f)),
            true, false, false, -1L, false, listener);
        rec.processTouchFrame(1120L, 1000f, 500f,
            Collections.singletonList(finger(11, CanvasGestureRecognizer.PHASE_UP, 540f, 255f)),
            true, false, false, -1L, false, listener);

        checkEquals(listener.shortcuts.size(), 0, "moving > threshold then lifting never fires Undo");
        final List<CanvasGestureRecognizer.TrackpadOutputEvent> lastBatch =
            listener.trackpadBatches.get(listener.trackpadBatches.size() - 1);
        checkEquals(lastBatch.get(0).kind, CanvasGestureRecognizer.TP_KIND_UP, "final batch ends with TP_KIND_UP");
        checkEquals(lastBatch.get(0).activeCount, 0, "final batch activeCount=0");
        check(lastBatch.get(0).commit, "final UP batch sets commit=true");
        check(rec.isIdle(), "idle after all fingers lifted");

        // Pinch test (zero centroid move, span changes > 14 dp)
        final RecordingListener pinchListener = new RecordingListener();
        rec.processTouchFrame(2000L, 1000f, 500f,
            Arrays.asList(
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 450f, 250f),
                finger(2, CanvasGestureRecognizer.PHASE_DOWN, 550f, 250f)),
            true, false, false, -1L, false, pinchListener);
        rec.processTouchFrame(2040L, 1000f, 500f,
            Arrays.asList(
                finger(1, CanvasGestureRecognizer.PHASE_MOVE, 430f, 250f),
                finger(2, CanvasGestureRecognizer.PHASE_MOVE, 570f, 250f)),
            true, false, false, -1L, false, pinchListener);
        check(rec.isActiveTrackpadPanPinch(), "pinch span change > 14dp triggers trackpad pan/pinch");
        rec.processTouchFrame(2100L, 1000f, 500f,
            Arrays.asList(
                finger(1, CanvasGestureRecognizer.PHASE_UP, 430f, 250f),
                finger(2, CanvasGestureRecognizer.PHASE_UP, 570f, 250f)),
            true, false, false, -1L, false, pinchListener);
        checkEquals(pinchListener.shortcuts.size(), 0, "pinch never triggers Undo");
    }

    private static void testSingleFingerDroppedInDrawingTablet() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, true);
        final RecordingListener listener = new RecordingListener();

        rec.processTouchFrame(1000L, 1200f, 800f,
            Collections.singletonList(finger(0, CanvasGestureRecognizer.PHASE_DOWN, 200f, 200f)),
            true, false, false, -1L, false, listener);
        rec.processTouchFrame(1050L, 1200f, 800f,
            Collections.singletonList(finger(0, CanvasGestureRecognizer.PHASE_MOVE, 280f, 260f)),
            true, false, false, -1L, false, listener);
        rec.processTouchFrame(1120L, 1200f, 800f,
            Collections.singletonList(finger(0, CanvasGestureRecognizer.PHASE_UP, 280f, 260f)),
            true, false, false, -1L, false, listener);

        checkEquals(listener.shortcuts.size(), 0, "single finger in DrawingTablet triggers no shortcut");
        checkEquals(listener.trackpadBatches.size(), 0, "single finger in DrawingTablet emits no trackpad");
        checkEquals(listener.displayFrames.size(), 0, "single finger in DrawingTablet emits no display frames");
        check(rec.isIdle(), "idle after dropped single finger");
    }

    private static void testPenPriorityAndPalmRejection() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, true);
        final RecordingListener listener = new RecordingListener();

        // Start 2-finger pan/pinch while pen only hovering
        rec.processTouchFrame(1000L, 1000f, 500f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 300f, 250f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 380f, 250f)),
            true, true, false, -1L, false, listener);
        rec.processTouchFrame(1020L, 1000f, 500f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_MOVE, 330f, 250f),
                finger(1, CanvasGestureRecognizer.PHASE_MOVE, 410f, 250f)),
            true, true, false, -1L, false, listener);
        check(rec.isActiveTrackpadPanPinch(), "hovering pen still allows 2-finger pan/pinch");

        // Pen touches down (penTipDown=true) -> cancels active pan/pinch immediately and drops fingers
        rec.processTouchFrame(1040L, 1000f, 500f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_MOVE, 335f, 250f),
                finger(1, CanvasGestureRecognizer.PHASE_MOVE, 415f, 250f)),
            true, true, true, -1L, false, listener);
        checkEquals(listener.trackpadCancelCount, 1, "penTipDown cancels active pan/pinch");
        check(rec.isIdle(), "state reset idle during penTipDown");

        // Palm large touch (majorDp >= 48) + normal finger cannot form 2-finger Undo
        final RecordingListener palmListener = new RecordingListener();
        rec.processTouchFrame(2000L, 1000f, 500f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 300f, 250f),
                new CanvasGestureRecognizer.PointerInput(1, CanvasGestureRecognizer.PHASE_DOWN,
                    360f, 310f, 52f, 0.2f, false)),
            true, false, false, -1L, false, palmListener);
        rec.processTouchFrame(2090L, 1000f, 500f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 300f, 250f),
                new CanvasGestureRecognizer.PointerInput(1, CanvasGestureRecognizer.PHASE_UP,
                    360f, 310f, 52f, 0.2f, false)),
            true, false, false, -1L, false, palmListener);
        checkEquals(palmListener.shortcuts.size(), 0, "palm + 1 finger does not trigger 2-finger Undo");

        // Mid-gesture palm bloom cancels active trackpad stream to cooldown
        final RecordingListener bloomListener = new RecordingListener();
        rec.processTouchFrame(3000L, 1000f, 500f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 300f, 250f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 380f, 250f)),
            true, false, false, -1L, false, bloomListener);
        rec.processTouchFrame(3030L, 1000f, 500f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_MOVE, 330f, 250f),
                finger(1, CanvasGestureRecognizer.PHASE_MOVE, 410f, 250f)),
            true, false, false, -1L, false, bloomListener);
        check(rec.isActiveTrackpadPanPinch(), "active before bloom");
        rec.processTouchFrame(3050L, 1000f, 500f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_MOVE, 332f, 250f),
                new CanvasGestureRecognizer.PointerInput(1, CanvasGestureRecognizer.PHASE_MOVE,
                    415f, 250f, 10f, 0.55f, false)),
            true, false, false, -1L, false, bloomListener);
        checkEquals(bloomListener.trackpadCancelCount, 1, "palm bloom aborts active pan/pinch");
        rec.processTouchFrame(3080L, 1000f, 500f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 332f, 250f),
                new CanvasGestureRecognizer.PointerInput(1, CanvasGestureRecognizer.PHASE_UP,
                    415f, 250f, 10f, 0.55f, false)),
            true, false, false, -1L, false, bloomListener);
        check(rec.isIdle(), "cooldown recovers to idle after fingers lift");
    }

    private static void testPostLiftPalmRejectionVsMultiFingerDisplay() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, true);
        final long penLiftAt = 5000L;
        rec.recordStylusActivity(penLiftAt);

        // Single finger within 150ms post-lift window is suppressed in Display mode
        final RecordingListener suppressedSingle = new RecordingListener();
        rec.processTouchFrame(penLiftAt + 60L, 1200f, 800f,
            Collections.singletonList(finger(0, CanvasGestureRecognizer.PHASE_DOWN, 200f, 200f)),
            false, false, false, penLiftAt, false, suppressedSingle);
        rec.processTouchFrame(penLiftAt + 110L, 1200f, 800f,
            Collections.singletonList(finger(0, CanvasGestureRecognizer.PHASE_UP, 202f, 201f)),
            false, false, false, penLiftAt, false, suppressedSingle);
        checkEquals(suppressedSingle.displayFrames.size(), 0,
            "1-finger tap within 150ms after pen lift is blocked in Display mode");

        // Intentional 2-finger tap Undo at +60ms after pen lift WORKS immediately!
        final RecordingListener multiAfterLift = new RecordingListener();
        rec.processTouchFrame(penLiftAt + 60L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 300f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 380f, 300f)),
            false, false, false, penLiftAt, false, multiAfterLift);
        rec.processTouchFrame(penLiftAt + 120L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 302f, 301f),
                finger(1, CanvasGestureRecognizer.PHASE_UP, 382f, 302f)),
            false, false, false, penLiftAt, false, multiAfterLift);
        checkEquals(multiAfterLift.shortcuts.size(), 1,
            "2-finger Undo works within 150ms post-lift window");
        checkEquals(multiAfterLift.displayFrames.size(), 0,
            "2-finger Undo does not leak touch frames to display");

        // Display 2-finger pan promotes to display_pass_through cleanly without Undo
        final RecordingListener passListener = new RecordingListener();
        rec.processTouchFrame(penLiftAt + 300L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 300f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 380f, 300f)),
            false, false, false, penLiftAt, false, passListener);
        rec.processTouchFrame(penLiftAt + 350L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_MOVE, 340f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_MOVE, 420f, 300f)),
            false, false, false, penLiftAt, false, passListener);
        rec.processTouchFrame(penLiftAt + 400L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 340f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_UP, 420f, 300f)),
            false, false, false, penLiftAt, false, passListener);
        checkEquals(passListener.shortcuts.size(), 0, "Display 2-finger drag does not trigger Undo");
        check(passListener.displayFrames.size() >= 3, "Display 2-finger drag passes touch frames through");
    }

    private static void testDisplayTenSecondStylusActivationGate() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, true);

        check(!rec.isDisplayShortcutGateOpen(1000L), "gate closed before any stylus activity");
        rec.recordStylusActivity(10_000L);
        check(rec.isDisplayShortcutGateOpen(10_000L), "gate opens at stylus activity");
        check(rec.isDisplayShortcutGateOpen(19_999L), "gate open within 10s (9999ms)");
        check(rec.isDisplayShortcutGateOpen(20_000L), "gate still open at exact 10_000ms boundary");
        check(!rec.isDisplayShortcutGateOpen(20_001L), "gate closes after 10_000ms expires");

        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_ALWAYS, true);
        rec.clearStylusActivity();
        check(rec.isDisplayShortcutGateOpen(50_000L), "always mode keeps gate open without stylus");

        rec.setConfig(false, CanvasGestureRecognizer.ACTIVATION_ALWAYS, true);
        rec.recordStylusActivity(50_000L);
        check(!rec.isDisplayShortcutGateOpen(50_000L), "master disabled forces gate closed even in always");
    }

    private static void testModalAndCancelResetCleanup() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, true);
        final RecordingListener listener = new RecordingListener();

        // Active DrawingTablet trackpad stream -> modal open reset emits onTrackpadCancel
        rec.processTouchFrame(1000L, 1000f, 500f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 300f, 200f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 380f, 200f)),
            true, false, false, -1L, false, listener);
        rec.processTouchFrame(1030L, 1000f, 500f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_MOVE, 340f, 200f),
                finger(1, CanvasGestureRecognizer.PHASE_MOVE, 420f, 200f)),
            true, false, false, -1L, false, listener);
        check(rec.isActiveTrackpadPanPinch(), "active before reset");
        rec.reset(true, listener);
        checkEquals(listener.trackpadCancelCount, 1, "reset(true) emits onTrackpadCancel");
        check(rec.isIdle(), "idle after reset");

        // Disabled master switch during DrawingTablet aborts active gesture
        rec.processTouchFrame(2000L, 1000f, 500f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 300f, 200f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 380f, 200f)),
            true, false, false, -1L, false, listener);
        rec.processTouchFrame(2030L, 1000f, 500f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_MOVE, 340f, 200f),
                finger(1, CanvasGestureRecognizer.PHASE_MOVE, 420f, 200f)),
            true, false, false, -1L, false, listener);
        rec.setConfig(false, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, true);
        rec.processTouchFrame(2040L, 1000f, 500f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_MOVE, 350f, 200f),
                finger(1, CanvasGestureRecognizer.PHASE_MOVE, 430f, 200f)),
            true, false, false, -1L, false, listener);
        checkEquals(listener.trackpadCancelCount, 2, "disabling mid-gesture emits onTrackpadCancel");
        check(rec.isIdle(), "idle after disable mid-gesture");

        // Verify PenRoutingLogic single vs multi-finger suppression helpers
        final PenRoutingLogic pen = new PenRoutingLogic();
        pen.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_HOVER_MOVE, 100L);
        check(pen.shouldSuppressSingleFingerTouch(110L), "single finger suppressed during hover");
        check(!pen.shouldSuppressMultiFingerTouch(), "multi-finger NOT suppressed during hover");
        pen.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_DOWN, 120L);
        check(pen.shouldSuppressMultiFingerTouch(), "multi-finger suppressed during tipDown");
        pen.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_UP, 200L);
        check(pen.shouldSuppressSingleFingerTouch(250L), "single finger suppressed within 450ms post-lift (250)");
        check(pen.shouldSuppressSingleFingerTouch(649L), "single finger suppressed within 450ms post-lift (649)");
        check(!pen.shouldSuppressSingleFingerTouch(650L), "single finger allowed after 450ms post-lift");
        pen.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_HOVER_MOVE, 700L);
        check(pen.shouldSuppressSingleFingerTouch(1500L), "hover (penInRange) keeps suppression active");
        pen.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_HOVER_EXIT, 700L);
        check(pen.shouldSuppressSingleFingerTouch(1149L), "hover exit preserves 450ms suppression window");
        check(!pen.shouldSuppressSingleFingerTouch(1150L), "hover-refreshed window expires after 450ms");
        checkEquals(Long.toString(pen.getLastPenActivityAtMs()), "700", "lastPenActivityAtMs tracked");
    }

    private static void testFlagCanceledThreeFourFingerAndQuickSingleReplay() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_ALWAYS, true);

        // 8a: FLAG_CANCELED (canceled=true) aborts active TrackpadSurface cleanly without Undo/Redo
        final RecordingListener cancelListener = new RecordingListener();
        rec.processTouchFrame(1000L, 1000f, 600f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 300f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 380f, 300f)),
            true, false, false, -1L, false, cancelListener);
        rec.processTouchFrame(1025L, 1000f, 600f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_MOVE, 330f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_MOVE, 410f, 300f)),
            true, false, false, -1L, false, cancelListener);
        check(rec.isActiveTrackpadPanPinch(), "pan/pinch active before FLAG_CANCELED");
        rec.processTouchFrame(1045L, 1000f, 600f,
            Arrays.asList(
                new CanvasGestureRecognizer.PointerInput(0, CanvasGestureRecognizer.PHASE_CANCEL,
                    330f, 300f, 8f, 0.05f, true),
                finger(1, CanvasGestureRecognizer.PHASE_UP, 410f, 300f)),
            true, false, false, -1L, false, cancelListener);
        checkEquals(cancelListener.shortcuts.size(), 0, "FLAG_CANCELED does not trigger Undo/Redo");
        final List<CanvasGestureRecognizer.TrackpadOutputEvent> lastCancelBatch =
            cancelListener.trackpadBatches.get(cancelListener.trackpadBatches.size() - 1);
        checkEquals(lastCancelBatch.get(0).kind, CanvasGestureRecognizer.TP_KIND_CANCEL,
            "FLAG_CANCELED emits TP_KIND_CANCEL");
        check(rec.isIdle(), "idle after FLAG_CANCELED full lift");

        // 8b: 3-finger timeout (> 320 ms) and 4-finger abort do NOT trigger Redo/Undo
        final RecordingListener slowThreeListener = new RecordingListener();
        rec.processTouchFrame(2000L, 1000f, 600f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 300f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 360f, 300f),
                finger(2, CanvasGestureRecognizer.PHASE_DOWN, 420f, 300f)),
            true, false, false, -1L, false, slowThreeListener);
        rec.processTouchFrame(2340L, 1000f, 600f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 300f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_UP, 360f, 300f),
                finger(2, CanvasGestureRecognizer.PHASE_UP, 420f, 300f)),
            true, false, false, -1L, false, slowThreeListener);
        checkEquals(slowThreeListener.shortcuts.size(), 0, "3-finger tap >320ms does not trigger Redo");

        final RecordingListener fourFingerListener = new RecordingListener();
        rec.processTouchFrame(3000L, 1000f, 600f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 200f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 260f, 300f),
                finger(2, CanvasGestureRecognizer.PHASE_DOWN, 320f, 300f),
                finger(3, CanvasGestureRecognizer.PHASE_DOWN, 380f, 300f)),
            true, false, false, -1L, false, fourFingerListener);
        rec.processTouchFrame(3090L, 1000f, 600f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 200f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_UP, 260f, 300f),
                finger(2, CanvasGestureRecognizer.PHASE_UP, 320f, 300f),
                finger(3, CanvasGestureRecognizer.PHASE_UP, 380f, 300f)),
            true, false, false, -1L, false, fourFingerListener);
        checkEquals(fourFingerListener.shortcuts.size(), 0, "4-finger gesture aborts without Undo/Redo");
        check(rec.isIdle(), "idle after 4-finger lift");

        // 8c: Display mode quick (< 70 ms) single-finger tap replays down + up frames
        final RecordingListener tapReplayListener = new RecordingListener();
        rec.processTouchFrame(4000L, 1000f, 500f,
            Collections.singletonList(finger(0, CanvasGestureRecognizer.PHASE_DOWN, 250f, 125f)),
            false, false, false, -1L, false, tapReplayListener);
        checkEquals(tapReplayListener.displayFrames.size(), 0,
            "single-finger down waits during 70ms classification window");
        rec.processTouchFrame(4045L, 1000f, 500f,
            Collections.singletonList(finger(0, CanvasGestureRecognizer.PHASE_UP, 251f, 126f)),
            false, false, false, -1L, false, tapReplayListener);
        checkEquals(tapReplayListener.displayFrames.size(), 2,
            "quick <70ms Display single-finger tap replays DOWN then UP");
        checkEquals(tapReplayListener.displayFrames.get(0).size(), 1, "replayed DOWN has 1 point");
        checkEquals(tapReplayListener.displayFrames.get(1).size(), 0, "replayed UP has 0 points");
    }

    private static void testPenTipDownRestingTwoFingersNoMoveColdStartUndo() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, true);
        final RecordingListener listener = new RecordingListener();

        // While drawing (penTipDown=true), two fingers are resting on the screen.
        rec.processTouchFrame(5000L, 1000f, 600f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 300f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 380f, 300f)),
            true, true, true, -1L, false, listener);
        check(rec.isIdle(), "resting fingers blocked during penTipDown");

        // Stylus lifts (!penTipDown), resting fingers emit isolated PHASE_MOVE and then lift < 280 ms.
        // MUST NOT cold-start a tap from MOVE and trigger Undo!
        rec.processTouchFrame(5020L, 1000f, 600f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_MOVE, 301f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_MOVE, 381f, 300f)),
            true, false, false, 5015L, false, listener);
        rec.processTouchFrame(5090L, 1000f, 600f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 301f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_UP, 381f, 300f)),
            true, false, false, 5015L, false, listener);
        checkEquals(listener.shortcuts.size(), 0,
            "resting 2 fingers lifting after penTipDown MUST NOT cold-start Undo");
        checkEquals(listener.trackpadBatches.size(), 0,
            "resting 2 fingers moving briefly after penTipDown MUST NOT emit trackpad batches");

        // Resting finger 0 moving while fresh finger 1 taps DOWN must also not pair into 2-finger Undo.
        rec.processTouchFrame(6000L, 1000f, 600f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_MOVE, 301f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 420f, 300f)),
            true, false, false, -1L, false, listener);
        rec.processTouchFrame(6080L, 1000f, 600f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 301f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_UP, 420f, 300f)),
            true, false, false, -1L, false, listener);
        checkEquals(listener.shortcuts.size(), 0,
            "stale pre-existing MOVE finger + 1 fresh DOWN finger MUST NOT trigger Undo");
    }

    private static void testStylusPointerFilteringWithCoexistingWrist() {
        // Wrist (index 0, FINGER) resting while stylus (index 1, STYLUS) draws/moves/lifts.
        final int[] wristPlusStylus = new int[] {
            PenRoutingLogic.TOOL_TYPE_FINGER,
            PenRoutingLogic.TOOL_TYPE_STYLUS
        };
        checkEquals(
            PenRoutingLogic.selectStylusPointerIndex(true, 1, wristPlusStylus), 1,
            "ACTION_POINTER_DOWN picks stylus at index 1 instead of wrist at index 0");
        checkEquals(
            PenRoutingLogic.selectStylusPointerIndex(false, 0, wristPlusStylus), 1,
            "ACTION_MOVE scans past wrist at index 0 and selects stylus at index 1");

        // Wrist lifts (ACTION_POINTER_UP, actionIndex=0) while eraser remains at index 1.
        final int[] wristPlusEraser = new int[] {
            PenRoutingLogic.TOOL_TYPE_FINGER,
            PenRoutingLogic.TOOL_TYPE_ERASER
        };
        checkEquals(
            PenRoutingLogic.selectStylusPointerIndex(true, 0, wristPlusEraser), 1,
            "wrist ACTION_POINTER_UP still resolves active eraser at index 1");

        // No stylus pointer present -> -1 (never misroute wrist/finger as pen).
        final int[] wristOnly = new int[] {
            PenRoutingLogic.TOOL_TYPE_FINGER,
            PenRoutingLogic.TOOL_TYPE_FINGER
        };
        checkEquals(
            PenRoutingLogic.selectStylusPointerIndex(false, 0, wristOnly), -1,
            "returns -1 when only fingers/wrist are present");
    }

    private static void testIgnoredPalmIdsPersistAcrossPenTipDownAndLift() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, false);
        final RecordingListener listener = new RecordingListener();
        rec.recordStylusActivity(1000L, 0.25f, 0.25f);

        // Palm id=7 rests on screen -> ignored
        rec.processTouchFrame(1000L, 1200f, 800f,
            Collections.singletonList(new CanvasGestureRecognizer.PointerInput(
                7, CanvasGestureRecognizer.PHASE_DOWN, 900f, 700f, 52f, 0.30f, false)),
            false, false, false, -1L, false, listener);
        check(rec.isIgnoredPalmId(7), "palm id=7 added to ignoredPalmIds");

        // Stylus touches down -> notifyPenTipDown AND processTouchFrame(penTipDown=true) MUST preserve id=7
        rec.notifyPenTipDown(listener);
        check(rec.isIgnoredPalmId(7), "notifyPenTipDown preserves resting ignoredPalmIds");
        rec.processTouchFrame(1100L, 1200f, 800f, Collections.emptyList(),
            false, true, true, -1L, false, listener);
        check(rec.isIgnoredPalmId(7), "processTouchFrame(penTipDown) with empty inputs keeps ignoredPalmIds");

        // Stylus lifts well past 450ms; resting palm id=7 continues moving (600ms later) -> STILL ignored!
        rec.processTouchFrame(1800L, 1200f, 800f,
            Collections.singletonList(new CanvasGestureRecognizer.PointerInput(
                7, CanvasGestureRecognizer.PHASE_MOVE, 905f, 704f, 10f, 0.06f, false)),
            false, false, false, 1150L, false, listener);
        check(rec.isIgnoredPalmId(7), "resting palm remains ignored past 450ms until lift");
        checkEquals(listener.displayFrames.size(), 0, "persistent palm leaks 0 display frames");

        // Even if a real finger (id=8) touches while resting palm (id=7) stays on screen, id=7 does not pair
        rec.processTouchFrame(1850L, 1200f, 800f,
            Arrays.asList(
                new CanvasGestureRecognizer.PointerInput(
                    7, CanvasGestureRecognizer.PHASE_MOVE, 905f, 704f, 10f, 0.06f, false),
                finger(8, CanvasGestureRecognizer.PHASE_DOWN, 400f, 300f)),
            false, false, false, 1150L, false, listener);
        rec.processTouchFrame(1900L, 1200f, 800f,
            Arrays.asList(
                new CanvasGestureRecognizer.PointerInput(
                    7, CanvasGestureRecognizer.PHASE_MOVE, 905f, 704f, 10f, 0.06f, false),
                finger(8, CanvasGestureRecognizer.PHASE_UP, 401f, 301f)),
            false, false, false, 1150L, false, listener);
        checkEquals(listener.shortcuts.size(), 0, "ignored palm + 1 finger MUST NOT trigger 2-finger Undo");

        // Explicit UP removes palm id=7 from ignoredPalmIds
        rec.processTouchFrame(2000L, 1200f, 800f,
            Collections.singletonList(new CanvasGestureRecognizer.PointerInput(
                7, CanvasGestureRecognizer.PHASE_UP, 905f, 704f, 10f, 0.06f, false)),
            false, false, false, 1150L, false, listener);
        check(!rec.isIgnoredPalmId(7), "explicit UP removes palm id=7 from ignoredPalmIds");

        // Re-down palm id=7, then disappear from active snapshot -> also pruned cleanly
        rec.processTouchFrame(2100L, 1200f, 800f,
            Collections.singletonList(new CanvasGestureRecognizer.PointerInput(
                7, CanvasGestureRecognizer.PHASE_DOWN, 900f, 700f, 52f, 0.30f, false)),
            false, false, false, 1150L, false, listener);
        check(rec.isIgnoredPalmId(7), "palm id=7 re-ignored on palm down");
        rec.processTouchFrame(2200L, 1200f, 800f,
            Collections.singletonList(finger(8, CanvasGestureRecognizer.PHASE_DOWN, 400f, 300f)),
            false, false, false, 1150L, false, listener);
        check(!rec.isIgnoredPalmId(7), "pointer missing from active snapshot is pruned from ignoredPalmIds");
    }

    private static void testPalmWindowExtendedTo450msAndHoverRefresh() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, false);
        final long liftAt = 5000L;
        rec.recordStylusActivity(liftAt, 0.5f, 0.5f);

        // At +400 ms (< 450 ms), single finger MUST still be suppressed in Display mode
        final RecordingListener withinWindow = new RecordingListener();
        rec.processTouchFrame(liftAt + 400L, 1200f, 800f,
            Collections.singletonList(finger(0, CanvasGestureRecognizer.PHASE_DOWN, 500f, 400f)),
            false, false, false, liftAt, false, withinWindow);
        rec.processTouchFrame(liftAt + 440L, 1200f, 800f,
            Collections.singletonList(finger(0, CanvasGestureRecognizer.PHASE_UP, 501f, 401f)),
            false, false, false, liftAt, false, withinWindow);
        checkEquals(withinWindow.displayFrames.size(), 0,
            "single finger within 450ms post-lift window is suppressed");

        // Hover (penInRange=true) at liftAt + 600ms refreshes the 450ms window even if caller passes stale liftAt
        final RecordingListener hovered = new RecordingListener();
        rec.processTouchFrame(liftAt + 600L, 1200f, 800f,
            Collections.emptyList(),
            false, true, false, liftAt, false, hovered);
        // At liftAt + 900ms (300ms after last penInRange), single finger MUST still be suppressed!
        rec.processTouchFrame(liftAt + 900L, 1200f, 800f,
            Collections.singletonList(finger(1, CanvasGestureRecognizer.PHASE_DOWN, 500f, 400f)),
            false, false, false, liftAt, false, hovered);
        rec.processTouchFrame(liftAt + 940L, 1200f, 800f,
            Collections.singletonList(finger(1, CanvasGestureRecognizer.PHASE_UP, 500f, 400f)),
            false, false, false, liftAt, false, hovered);
        checkEquals(hovered.displayFrames.size(), 0,
            "penInRange hover continuously refreshes/extends 450ms palm suppression window");

        // After 450ms past last hover (at liftAt + 1100ms), normal single finger tap replays when !penOnlyMode
        final RecordingListener unlocked = new RecordingListener();
        rec.processTouchFrame(liftAt + 1100L, 1200f, 800f,
            Collections.singletonList(finger(2, CanvasGestureRecognizer.PHASE_DOWN, 500f, 400f)),
            false, false, false, liftAt, false, unlocked);
        rec.processTouchFrame(liftAt + 1135L, 1200f, 800f,
            Collections.singletonList(finger(2, CanvasGestureRecognizer.PHASE_UP, 501f, 400f)),
            false, false, false, liftAt, false, unlocked);
        checkEquals(unlocked.displayFrames.size(), 2,
            "single finger replays after 450ms post-hover window expires");
    }

    private static void testTightenedSideWristEdgeAndDwellRejection() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, false);
        rec.recordStylusActivity(1000L, 0.25f, 0.25f);
        final RecordingListener listener = new RecordingListener();

        // 1. Tightened center threshold: majorDp = 38 (was < 48, now >= 36) rejected immediately
        rec.processTouchFrame(1050L, 1200f, 800f,
            Collections.singletonList(new CanvasGestureRecognizer.PointerInput(
                10, CanvasGestureRecognizer.PHASE_DOWN, 500f, 400f, 38f, 0.15f, false)),
            false, false, false, 1000L, false, listener);
        check(rec.isIgnoredPalmId(10), "majorDp=38 locked as palm under tightened 36dp threshold");
        rec.processTouchFrame(1080L, 1200f, 800f,
            Collections.singletonList(new CanvasGestureRecognizer.PointerInput(
                10, CanvasGestureRecognizer.PHASE_UP, 500f, 400f, 38f, 0.15f, false)),
            false, false, false, 1000L, false, listener);

        // 2. Edge side-wrist threshold: majorDp = 25 near bottom-right edge rejected immediately
        rec.processTouchFrame(1150L, 1200f, 800f,
            Collections.singletonList(new CanvasGestureRecognizer.PointerInput(
                11, CanvasGestureRecognizer.PHASE_DOWN, 1170f, 770f, 25f, 0.10f, false)),
            false, false, false, 1000L, false, listener);
        check(rec.isIgnoredPalmId(11), "edge contact majorDp=25 locked as side-wrist palm");
        rec.processTouchFrame(1180L, 1200f, 800f,
            Collections.singletonList(new CanvasGestureRecognizer.PointerInput(
                11, CanvasGestureRecognizer.PHASE_UP, 1170f, 770f, 25f, 0.10f, false)),
            false, false, false, 1000L, false, listener);

        // 3. Light stationary dwell far from pen tip near edge (majorDp = 16, moves <= 2dp for 130ms)
        rec.processTouchFrame(1600L, 1200f, 800f,
            Collections.singletonList(new CanvasGestureRecognizer.PointerInput(
                12, CanvasGestureRecognizer.PHASE_DOWN, 1165f, 765f, 16f, 0.08f, false)),
            false, false, false, -1L, false, listener);
        rec.processTouchFrame(1740L, 1200f, 800f,
            Collections.singletonList(new CanvasGestureRecognizer.PointerInput(
                12, CanvasGestureRecognizer.PHASE_MOVE, 1167f, 766f, 16f, 0.08f, false)),
            false, false, false, -1L, false, listener);
        check(rec.isIgnoredPalmId(12), "stationary edge wrist dwell >= 120ms locked into ignoredPalmIds");
        checkEquals(listener.displayFrames.size(), 0, "side-wrist dwell leaks 0 display touch frames");
    }

    private static void testPenOnlyModeAndCanvasTouchGateBehavior() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        // Even if stylus window expired (or master canvas gestures switch was off), penOnlyMode keeps gate open!
        rec.setConfig(false, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, false, true);
        rec.clearStylusActivity();
        check(rec.isDisplayShortcutGateOpen(500_000L),
            "penOnlyMode keeps display gesture gate active indefinitely without 10s expiry");

        // 1. Single-finger tap AND single-finger swipe are 100% blocked
        final RecordingListener singleBlocked = new RecordingListener();
        rec.processTouchFrame(1000L, 1200f, 800f,
            Collections.singletonList(finger(0, CanvasGestureRecognizer.PHASE_DOWN, 400f, 300f)),
            false, false, false, -1L, false, singleBlocked);
        rec.processTouchFrame(1030L, 1200f, 800f,
            Collections.singletonList(finger(0, CanvasGestureRecognizer.PHASE_UP, 401f, 300f)),
            false, false, false, -1L, false, singleBlocked);
        rec.processTouchFrame(2000L, 1200f, 800f,
            Collections.singletonList(finger(1, CanvasGestureRecognizer.PHASE_DOWN, 400f, 300f)),
            false, false, false, -1L, false, singleBlocked);
        rec.processTouchFrame(2150L, 1200f, 800f,
            Collections.singletonList(finger(1, CanvasGestureRecognizer.PHASE_MOVE, 520f, 380f)),
            false, false, false, -1L, false, singleBlocked);
        rec.processTouchFrame(2200L, 1200f, 800f,
            Collections.singletonList(finger(1, CanvasGestureRecognizer.PHASE_UP, 520f, 380f)),
            false, false, false, -1L, false, singleBlocked);
        checkEquals(singleBlocked.displayFrames.size(), 0,
            "penOnlyMode blocks 100% of single-finger taps and swipes");
        checkEquals(singleBlocked.shortcuts.size(), 0, "penOnlyMode single finger triggers no shortcuts");

        // 2. Two-finger tap Undo AND three-finger tap Redo still work cleanly
        final RecordingListener tapShortcuts = new RecordingListener();
        rec.processTouchFrame(3000L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 300f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 370f, 300f)),
            false, false, false, -1L, false, tapShortcuts);
        rec.processTouchFrame(3080L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 301f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_UP, 371f, 300f)),
            false, false, false, -1L, false, tapShortcuts);
        rec.processTouchFrame(3500L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 300f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 360f, 300f),
                finger(2, CanvasGestureRecognizer.PHASE_DOWN, 420f, 300f)),
            false, false, false, -1L, false, tapShortcuts);
        rec.processTouchFrame(3580L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 300f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_UP, 360f, 300f),
                finger(2, CanvasGestureRecognizer.PHASE_UP, 420f, 300f)),
            false, false, false, -1L, false, tapShortcuts);
        checkEquals(tapShortcuts.shortcuts.size(), 2, "penOnlyMode allows 2-finger Undo and 3-finger Redo");
        checkEquals(tapShortcuts.shortcuts.get(0).action, CanvasGestureRecognizer.ACTION_UNDO, "first shortcut Undo");
        checkEquals(tapShortcuts.shortcuts.get(1).action, CanvasGestureRecognizer.ACTION_REDO, "second shortcut Redo");
        checkEquals(tapShortcuts.displayFrames.size(), 0, "Undo/Redo taps leak 0 display touch frames");

        // 3. Two-finger pan/pinch passes through; lifting 1 finger cleanly closes out without 1-finger drag!
        final RecordingListener pinchPass = new RecordingListener();
        rec.processTouchFrame(4000L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_DOWN, 400f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_DOWN, 500f, 300f)),
            false, false, false, -1L, false, pinchPass);
        rec.processTouchFrame(4030L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_MOVE, 370f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_MOVE, 535f, 300f)),
            false, false, false, -1L, false, pinchPass);
        check(pinchPass.displayFrames.size() >= 2, "penOnlyMode forwards 2-finger pinch/pan frames");
        checkEquals(pinchPass.displayFrames.get(0).size(), 2, "2-finger start has 2 contacts");
        checkEquals(pinchPass.displayFrames.get(1).size(), 2, "2-finger move has 2 contacts");
        // Finger 0 lifts slightly earlier than finger 1 -> immediately releases instead of 1-finger drag!
        rec.processTouchFrame(4080L, 1200f, 800f,
            Arrays.asList(
                finger(0, CanvasGestureRecognizer.PHASE_UP, 370f, 300f),
                finger(1, CanvasGestureRecognizer.PHASE_MOVE, 560f, 300f)),
            false, false, false, -1L, false, pinchPass);
        final List<CanvasGestureRecognizer.DisplayOutputPoint> closingFrame =
            pinchPass.displayFrames.get(pinchPass.displayFrames.size() - 1);
        checkEquals(closingFrame.size(), 0, "trailing single finger after 2-finger pinch immediately releases");
        rec.processTouchFrame(4100L, 1200f, 800f,
            Collections.singletonList(finger(1, CanvasGestureRecognizer.PHASE_UP, 560f, 300f)),
            false, false, false, -1L, false, pinchPass);
        check(rec.isIdle(), "returns idle after remaining finger lifts");
    }

    public static void main(String[] args) {
        testTwoFingerTapUndoMacAndWindows();
        testThreeFingerTapRedoMacAndWindows();
        testTwoFingerPanAndPinchTrackpadNoUndo();
        testSingleFingerDroppedInDrawingTablet();
        testPenPriorityAndPalmRejection();
        testPostLiftPalmRejectionVsMultiFingerDisplay();
        testDisplayTenSecondStylusActivationGate();
        testModalAndCancelResetCleanup();
        testFlagCanceledThreeFourFingerAndQuickSingleReplay();
        testPenTipDownRestingTwoFingersNoMoveColdStartUndo();
        testStylusPointerFilteringWithCoexistingWrist();
        testIgnoredPalmIdsPersistAcrossPenTipDownAndLift();
        testPalmWindowExtendedTo450msAndHoverRefresh();
        testTightenedSideWristEdgeAndDwellRejection();
        testPenOnlyModeAndCanvasTouchGateBehavior();

        if (failures > 0) {
            System.err.println("CanvasGestureRecognizerTest FAILED with " + failures + " failure(s)");
            System.exit(1);
        }
        System.out.println("PASS all Android CanvasGestureRecognizer & palm-gating unit tests");
    }
}
