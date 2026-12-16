package dev.deskmate.client;

public final class DisplayTransitionStateTest {
    private static int failures = 0;

    private static void check(boolean condition, String message) {
        if (!condition) {
            System.err.println("FAIL: " + message);
            failures++;
        }
    }

    public static void main(String[] args) {
        testModeSwitchToMirrorAndDismissOnNewFrame();
        testModeSwitchToExtendAndDismissOnRenderedReset();
        testOrientationSwitchAndDismissAfterSawNonStreaming();
        testAutoTriggerOnReconfiguringAndAwaitingFirstIdr();
        testTimeoutAutoDismiss();
        testWorkModeRejectedAndDisconnectClear();
        testLeavingDisplayPageClearsOverlay();

        if (failures > 0) {
            System.err.println("DisplayTransitionStateTest failed with " + failures + " failure(s).");
            System.exit(1);
        }
        System.out.println("DisplayTransitionStateTest passed.");
    }

    private static void testModeSwitchToMirrorAndDismissOnNewFrame() {
        DisplayTransitionState state = new DisplayTransitionState();
        check(!state.isVisible(), "initially hidden");

        state.beginModeSwitch(DisplayTransitionState.WORK_MODE_MIRROR, 120L, 1000L);
        check(state.isVisible(), "visible immediately on mode switch");
        check("正在切换为镜像主屏…".equals(state.getTitle()), "mirror title");
        check("正在重新协商分辨率与首帧画面".equals(state.getSubtitle()), "mirror subtitle");

        // Same rendered frame count on old mode -> must stay visible.
        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_EXTENDED, 120L, 1250L);
        check(state.isVisible(), "stays visible while still on old mode with unchanged frame count");

        // Enters reconfiguring -> stays visible and records transition.
        state.onSessionSample(true, true, "reconfiguring", DisplayTransitionState.WORK_MODE_EXTENDED, 120L, 1500L);
        check(state.isVisible(), "stays visible during reconfiguring");

        // Returns to streaming with rendered frames > 0 after transition -> clears.
        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_MIRROR, 121L, 1750L);
        check(!state.isVisible(), "clears once streaming resumes after transition");
    }

    private static void testModeSwitchToExtendAndDismissOnRenderedReset() {
        DisplayTransitionState state = new DisplayTransitionState();
        state.beginModeSwitch(DisplayTransitionState.WORK_MODE_EXTENDED, 500L, 2000L);
        check(state.isVisible(), "visible on extend switch");
        check("正在切换为扩展副屏…".equals(state.getTitle()), "extend title");

        // Decoder reset (rendered < baseline) while streaming -> clears.
        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_EXTENDED, 1L, 2400L);
        check(!state.isVisible(), "clears when rendered counter resets below baseline");
    }

    private static void testOrientationSwitchAndDismissAfterSawNonStreaming() {
        DisplayTransitionState state = new DisplayTransitionState();
        state.beginOrientationSwitch(true, 80L, 3000L);
        check(state.isVisible(), "visible on portrait switch");
        check("正在切换为竖屏副屏…".equals(state.getTitle()), "portrait title");

        // Still streaming at same frame -> stays visible.
        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_EXTENDED, 80L, 3250L);
        check(state.isVisible(), "stays visible before reconnect transition");

        // Drops to awaiting_first_idr then resumes streaming -> clears.
        state.onSessionSample(true, true, "awaiting_first_idr", DisplayTransitionState.WORK_MODE_EXTENDED, 80L, 3500L);
        check(state.isVisible(), "stays visible while awaiting_first_idr");

        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_EXTENDED, 81L, 3750L);
        check(!state.isVisible(), "clears when streaming resumes after orientation switch");

        // Landscape label check.
        state.beginOrientationSwitch(false, 90L, 4000L);
        check("正在切换为横屏副屏…".equals(state.getTitle()), "landscape title");
    }

    private static void testAutoTriggerOnReconfiguringAndAwaitingFirstIdr() {
        DisplayTransitionState state = new DisplayTransitionState();
        state.onSessionSample(true, true, "reconfiguring", DisplayTransitionState.WORK_MODE_EXTENDED, 200L, 5000L);
        check(state.isVisible(), "auto-shows on reconfiguring in display page");
        check("正在重新协商画面…".equals(state.getTitle()), "reconfiguring title");

        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_EXTENDED, 201L, 5250L);
        check(!state.isVisible(), "clears when streaming resumes after auto-triggered reconfiguring");

        state.onSessionSample(true, true, "awaiting_first_idr", DisplayTransitionState.WORK_MODE_MIRROR, 201L, 6000L);
        check(state.isVisible(), "auto-shows on awaiting_first_idr in display page");
        check("正在重新协商画面…".equals(state.getTitle()), "awaiting_first_idr title");
    }

    private static void testTimeoutAutoDismiss() {
        DisplayTransitionState state = new DisplayTransitionState();
        state.beginModeSwitch(DisplayTransitionState.WORK_MODE_MIRROR, 300L, 10000L);
        check(state.isVisible(), "visible before timeout");

        state.onSessionSample(true, true, "reconfiguring", DisplayTransitionState.WORK_MODE_EXTENDED, 300L, 15999L);
        check(state.isVisible(), "still visible just before 6000ms timeout");

        state.onSessionSample(true, true, "reconfiguring", DisplayTransitionState.WORK_MODE_EXTENDED, 300L, 16000L);
        check(!state.isVisible(), "auto-clears at 6000ms timeout to avoid stuck overlay");
    }

    private static void testWorkModeRejectedAndDisconnectClear() {
        DisplayTransitionState state = new DisplayTransitionState();
        state.beginModeSwitch(DisplayTransitionState.WORK_MODE_MIRROR, 400L, 20000L);
        check(state.isVisible(), "visible before rejection");
        state.onWorkModeRejected();
        check(!state.isVisible(), "clears immediately on work mode rejection");

        state.beginModeSwitch(DisplayTransitionState.WORK_MODE_MIRROR, 400L, 21000L);
        state.onSessionSample(true, false, "disconnected", DisplayTransitionState.WORK_MODE_EXTENDED, 400L, 21250L);
        check(!state.isVisible(), "clears on disconnect");
    }

    private static void testLeavingDisplayPageClearsOverlay() {
        DisplayTransitionState state = new DisplayTransitionState();
        state.beginModeSwitch(DisplayTransitionState.WORK_MODE_MIRROR, 50L, 30000L);
        check(state.isVisible(), "visible on display page");
        state.onSessionSample(false, true, "reconfiguring", DisplayTransitionState.WORK_MODE_EXTENDED, 50L, 30250L);
        check(!state.isVisible(), "clears when leaving display page");
    }
}
