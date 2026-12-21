package dev.deskmate.client;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Pure Java 17 unit tests verifying 3/4/5-finger concurrent frames and
 * non-pen 3/4-finger swipe passthrough through CanvasGestureRecognizer
 * without being swallowed by canvas tap/undo-redo gestures.
 */
public final class MultiFingerTouchPassthroughTest {
    private static int passed = 0;

    private static void check(boolean cond, String msg) {
        if (!cond) {
            throw new AssertionError("FAILED: " + msg);
        }
        passed++;
    }

    private static final class RecordingListener implements CanvasGestureRecognizer.Listener {
        final List<CanvasGestureRecognizer.ShortcutSpec> shortcuts = new ArrayList<>();
        final List<List<CanvasGestureRecognizer.DisplayOutputPoint>> displayFrames = new ArrayList<>();
        int displayCancels = 0;

        @Override
        public void onTriggerShortcut(CanvasGestureRecognizer.ShortcutSpec spec) {
            shortcuts.add(spec);
        }

        @Override
        public void onTrackpadFrame(List<CanvasGestureRecognizer.TrackpadOutputEvent> events) {}

        @Override
        public void onTrackpadCancel() {}

        @Override
        public void onDisplayTouchFrame(boolean cancel, List<CanvasGestureRecognizer.DisplayOutputPoint> points) {
            if (cancel) {
                displayCancels++;
            }
            displayFrames.add(new ArrayList<>(points));
        }
    }

    private static CanvasGestureRecognizer.PointerInput pt(int id, int phase, float x, float y) {
        return new CanvasGestureRecognizer.PointerInput(id, phase, x, y, 8f, 0.05f, false);
    }

    private static void testNonPenGateClosedDoesNotIntercept() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, true, false);
        // No stylus activity recorded -> gate is closed; MainActivity sends 3/4/5-finger directly.
        check(!rec.isDisplayShortcutGateOpen(1000L), "gate closed when stylus never used");

        // Stylus activity recorded, then 11 seconds pass -> gate closes again.
        rec.recordStylusActivity(1000L, 0.5f, 0.5f);
        check(rec.isDisplayShortcutGateOpen(5000L), "gate open within 10s stylus window");
        check(!rec.isDisplayShortcutGateOpen(12000L), "gate closed after 10s stylus window");
    }

    private static void testThreeFingerSwipePassthroughEvenWhenGateOpen() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_ALWAYS, true, false);
        final RecordingListener listener = new RecordingListener();

        // 3 fingers land
        rec.processTouchFrame(1000L, 1000f, 600f, Arrays.asList(
            pt(0, CanvasGestureRecognizer.PHASE_DOWN, 400f, 300f),
            pt(1, CanvasGestureRecognizer.PHASE_DOWN, 500f, 300f),
            pt(2, CanvasGestureRecognizer.PHASE_DOWN, 600f, 300f)
        ), false, false, false, -1L, false, listener);

        // Swipe up 40dp (> PAN_MOVE_THRESHOLD_DP = 14dp)
        rec.processTouchFrame(1030L, 1000f, 600f, Arrays.asList(
            pt(0, CanvasGestureRecognizer.PHASE_MOVE, 400f, 260f),
            pt(1, CanvasGestureRecognizer.PHASE_MOVE, 500f, 260f),
            pt(2, CanvasGestureRecognizer.PHASE_MOVE, 600f, 260f)
        ), false, false, false, -1L, false, listener);

        check(listener.shortcuts.isEmpty(), "3-finger swipe must not trigger undo/redo shortcut");
        check(listener.displayFrames.size() >= 2, "3-finger swipe emits start + current frames");
        final List<CanvasGestureRecognizer.DisplayOutputPoint> last =
            listener.displayFrames.get(listener.displayFrames.size() - 1);
        check(last.size() == 3, "3-finger swipe preserves all 3 contacts");

        // Lift all 3 fingers
        rec.processTouchFrame(1080L, 1000f, 600f, Arrays.asList(
            pt(0, CanvasGestureRecognizer.PHASE_UP, 400f, 220f),
            pt(1, CanvasGestureRecognizer.PHASE_UP, 500f, 220f),
            pt(2, CanvasGestureRecognizer.PHASE_UP, 600f, 220f)
        ), false, false, false, -1L, false, listener);
        check(listener.displayFrames.get(listener.displayFrames.size() - 1).isEmpty(),
            "all 3 fingers lifted cleanly");
        check(rec.isIdle(), "recognizer returns to idle after 3-finger swipe");
    }

    private static void testFourAndFiveFingerImmediatePassthrough() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_ALWAYS, true, false);
        final RecordingListener listener = new RecordingListener();

        // 4 fingers land simultaneously -> immediate display pass-through
        rec.processTouchFrame(2000L, 1000f, 600f, Arrays.asList(
            pt(10, CanvasGestureRecognizer.PHASE_DOWN, 300f, 300f),
            pt(11, CanvasGestureRecognizer.PHASE_DOWN, 400f, 300f),
            pt(12, CanvasGestureRecognizer.PHASE_DOWN, 500f, 300f),
            pt(13, CanvasGestureRecognizer.PHASE_DOWN, 600f, 300f)
        ), false, false, false, -1L, false, listener);

        check(listener.shortcuts.isEmpty(), "4-finger down must not trigger shortcut");
        check(!listener.displayFrames.isEmpty(), "4-finger down passes through immediately");
        check(listener.displayFrames.get(listener.displayFrames.size() - 1).size() == 4,
            "4-finger frame carries all 4 contacts");

        // 5th finger joins and all 5 move together
        rec.processTouchFrame(2020L, 1000f, 600f, Arrays.asList(
            pt(10, CanvasGestureRecognizer.PHASE_MOVE, 300f, 280f),
            pt(11, CanvasGestureRecognizer.PHASE_MOVE, 400f, 280f),
            pt(12, CanvasGestureRecognizer.PHASE_MOVE, 500f, 280f),
            pt(13, CanvasGestureRecognizer.PHASE_MOVE, 600f, 280f),
            pt(14, CanvasGestureRecognizer.PHASE_DOWN, 700f, 280f)
        ), false, false, false, -1L, false, listener);

        check(listener.displayFrames.get(listener.displayFrames.size() - 1).size() == 5,
            "5-finger frame carries all 5 contacts");

        // Lift all 5 fingers
        rec.processTouchFrame(2090L, 1000f, 600f, Arrays.asList(
            pt(10, CanvasGestureRecognizer.PHASE_UP, 300f, 240f),
            pt(11, CanvasGestureRecognizer.PHASE_UP, 400f, 240f),
            pt(12, CanvasGestureRecognizer.PHASE_UP, 500f, 240f),
            pt(13, CanvasGestureRecognizer.PHASE_UP, 600f, 240f),
            pt(14, CanvasGestureRecognizer.PHASE_UP, 700f, 240f)
        ), false, false, false, -1L, false, listener);
        check(listener.displayFrames.get(listener.displayFrames.size() - 1).isEmpty(),
            "all 5 fingers lifted cleanly");
        check(rec.isIdle(), "recognizer returns to idle after 5-finger gesture");
    }

    private static void testThreeFingerTapWithinStylusWindowStillTriggersRedo() {
        final CanvasGestureRecognizer rec = new CanvasGestureRecognizer();
        rec.setConfig(true, CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW, true, false);
        rec.recordStylusActivity(3000L, 0.5f, 0.5f);
        final RecordingListener listener = new RecordingListener();

        // 3-finger quick tap (within 320ms, < 14dp travel) -> Redo
        rec.processTouchFrame(3500L, 1000f, 600f, Arrays.asList(
            pt(1, CanvasGestureRecognizer.PHASE_DOWN, 400f, 300f),
            pt(2, CanvasGestureRecognizer.PHASE_DOWN, 460f, 300f),
            pt(3, CanvasGestureRecognizer.PHASE_DOWN, 520f, 300f)
        ), false, false, false, 3000L, false, listener);

        rec.processTouchFrame(3620L, 1000f, 600f, Arrays.asList(
            pt(1, CanvasGestureRecognizer.PHASE_UP, 402f, 301f),
            pt(2, CanvasGestureRecognizer.PHASE_UP, 461f, 301f),
            pt(3, CanvasGestureRecognizer.PHASE_UP, 521f, 301f)
        ), false, false, false, 3000L, false, listener);

        check(listener.shortcuts.size() == 1
            && CanvasGestureRecognizer.ACTION_REDO.equals(listener.shortcuts.get(0).action),
            "3-finger tap within 10s stylus window still triggers Redo");
    }

    public static void main(String[] args) {
        testNonPenGateClosedDoesNotIntercept();
        testThreeFingerSwipePassthroughEvenWhenGateOpen();
        testFourAndFiveFingerImmediatePassthrough();
        testThreeFingerTapWithinStylusWindowStillTriggersRedo();
        System.out.println("MultiFingerTouchPassthroughTest: all " + passed + " checks passed");
    }
}
