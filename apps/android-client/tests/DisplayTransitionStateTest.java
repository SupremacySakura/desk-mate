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
        testModeSwitchRejectsStalePFramesAndPreAckFrames();
        testModeSwitchToMirrorDismissesOnDecoderReopenKeyframe();
        testModeSwitchToExtendSameResolutionDismissesAfterAckAndKeyframe();
        testOrientationSwitchRejectsPreTransitionAndDismissesOnNewKeyframe();
        testAutoTriggerOnReconfiguringAndAwaitingFirstIdr();
        testTimeoutAutoDismissAt10Seconds();
        testWorkModeRejectedAndDisconnectClear();
        testLeavingDisplayPageClearsOverlay();
        testSurfaceGenerationInvalidationAndReadinessStages();
        testNonVideoModesNeverWaitAndReportInputChannelReady();
        testStaticBlackScreenDoesNotTriggerStallOrRegressReadiness();

        if (failures > 0) {
            System.err.println("DisplayTransitionStateTest failed with " + failures + " failure(s).");
            System.exit(1);
        }
        System.out.println("DisplayTransitionStateTest passed.");
    }

    private static void testModeSwitchRejectsStalePFramesAndPreAckFrames() {
        DisplayTransitionState state = new DisplayTransitionState();
        check(!state.isVisible(), "initially hidden");

        state.beginModeSwitch(DisplayTransitionState.WORK_MODE_MIRROR, 5L, 2L, 3L, 1000L);
        check(state.isVisible(), "visible immediately on mode switch");
        check("正在切换为镜像主屏…".equals(state.getTitle()), "mirror title");
        check("正在重新协商分辨率与首帧画面".equals(state.getSubtitle()), "mirror subtitle");

        // Residual P-frames on old stream: keyframesRendered unchanged (5L) -> must stay visible.
        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_EXTENDED, 5L, 2L, 3L, 1250L);
        check(state.isVisible(), "stays visible while residual P-frames render on old mode");

        // Even if workMode appears matched locally before ACK or keyframe -> must stay visible.
        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_MIRROR, 6L, 2L, 3L, 1400L);
        check(state.isVisible(), "stays visible before host ACK or transition even if keyframe count rose");

        // Host ACK arrives (rev=4) and workMode=MIRROR, but only P-frames (keyframes still 5L) -> must stay visible.
        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_MIRROR, 5L, 2L, 4L, 1600L);
        check(state.isVisible(), "stays visible after host ACK until a new keyframe actually renders");
    }

    private static void testModeSwitchToMirrorDismissesOnDecoderReopenKeyframe() {
        DisplayTransitionState state = new DisplayTransitionState();
        state.beginModeSwitch(DisplayTransitionState.WORK_MODE_MIRROR, 10L, 2L, 1L, 1000L);

        // Enters reconfiguring -> stays visible.
        state.onSessionSample(true, true, "reconfiguring", DisplayTransitionState.WORK_MODE_MIRROR, 10L, 2L, 2L, 1300L);
        check(state.isVisible(), "stays visible during reconfiguring");

        // Decoder reopened (opens=3), streaming resumed, but first IDR not yet rendered (keyframes=0) -> stays visible.
        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_MIRROR, 0L, 3L, 2L, 1600L);
        check(state.isVisible(), "stays visible after decoder reopen until first keyframe renders");

        // First IDR rendered on new decoder (keyframes=1, opens=3) -> clears.
        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_MIRROR, 1L, 3L, 2L, 1850L);
        check(!state.isVisible(), "clears once reopened decoder renders its first keyframe");
    }

    private static void testModeSwitchToExtendSameResolutionDismissesAfterAckAndKeyframe() {
        DisplayTransitionState state = new DisplayTransitionState();
        state.beginModeSwitch(DisplayTransitionState.WORK_MODE_EXTENDED, 12L, 4L, 7L, 2000L);
        check(state.isVisible(), "visible on extend switch");
        check("正在切换为扩展副屏…".equals(state.getTitle()), "extend title");

        // Host ACK observed (rev=8), same decoder (opens=4), new keyframe rendered (13 > 12) -> clears.
        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_EXTENDED, 13L, 4L, 8L, 2400L);
        check(!state.isVisible(), "clears when host ACK and new keyframe render on same decoder");
    }

    private static void testOrientationSwitchRejectsPreTransitionAndDismissesOnNewKeyframe() {
        DisplayTransitionState state = new DisplayTransitionState();
        state.beginOrientationSwitch(true, 8L, 2L, 3000L);
        check(state.isVisible(), "visible on portrait switch");
        check("正在切换为竖屏副屏…".equals(state.getTitle()), "portrait title");

        // Still streaming before reconnect/reopen even if an old keyframe renders -> stays visible.
        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_EXTENDED, 9L, 2L, 1L, 3250L);
        check(state.isVisible(), "stays visible before reconnect transition or decoder reopen");

        // Drops to awaiting_first_idr, then resumes streaming with no new keyframe -> stays visible.
        state.onSessionSample(true, true, "awaiting_first_idr", DisplayTransitionState.WORK_MODE_EXTENDED, 9L, 2L, 1L, 3500L);
        check(state.isVisible(), "stays visible while awaiting_first_idr");

        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_EXTENDED, 8L, 2L, 1L, 3600L);
        check(state.isVisible(), "stays visible until new keyframe renders after transition");

        // New keyframe rendered after transition -> clears.
        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_EXTENDED, 9L, 2L, 1L, 3750L);
        check(!state.isVisible(), "clears when new keyframe renders after orientation switch");

        // Landscape label check.
        state.beginOrientationSwitch(false, 9L, 2L, 4000L);
        check("正在切换为横屏副屏…".equals(state.getTitle()), "landscape title");
    }

    private static void testAutoTriggerOnReconfiguringAndAwaitingFirstIdr() {
        DisplayTransitionState state = new DisplayTransitionState();
        state.onSessionSample(true, true, "reconfiguring", DisplayTransitionState.WORK_MODE_EXTENDED, 20L, 3L, 5L, 5000L);
        check(state.isVisible(), "auto-shows on reconfiguring in display page");
        check("正在重新协商画面…".equals(state.getTitle()), "reconfiguring title");

        // Streaming resumed without a new keyframe -> stays visible.
        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_EXTENDED, 20L, 3L, 5L, 5150L);
        check(state.isVisible(), "stays visible on streaming until new keyframe renders");

        // New keyframe rendered -> clears.
        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_EXTENDED, 21L, 3L, 5L, 5250L);
        check(!state.isVisible(), "clears when new keyframe renders after auto-triggered reconfiguring");

        state.onSessionSample(true, true, "awaiting_first_idr", DisplayTransitionState.WORK_MODE_MIRROR, 21L, 3L, 5L, 6000L);
        check(state.isVisible(), "auto-shows on awaiting_first_idr in display page");
        check("正在重新协商画面…".equals(state.getTitle()), "awaiting_first_idr title");
    }

    private static void testTimeoutAutoDismissAt10Seconds() {
        DisplayTransitionState state = new DisplayTransitionState();
        state.beginModeSwitch(DisplayTransitionState.WORK_MODE_MIRROR, 30L, 2L, 4L, 10000L);
        check(state.isVisible(), "visible before timeout");

        state.onSessionSample(true, true, "reconfiguring", DisplayTransitionState.WORK_MODE_EXTENDED, 30L, 2L, 4L, 19999L);
        check(state.isVisible(), "still visible just before 10000ms timeout");

        state.onSessionSample(true, true, "reconfiguring", DisplayTransitionState.WORK_MODE_EXTENDED, 30L, 2L, 4L, 20000L);
        check(!state.isVisible(), "auto-clears at 10000ms timeout to avoid stuck overlay");
    }

    private static void testWorkModeRejectedAndDisconnectClear() {
        DisplayTransitionState state = new DisplayTransitionState();
        state.beginModeSwitch(DisplayTransitionState.WORK_MODE_MIRROR, 40L, 2L, 4L, 20000L);
        check(state.isVisible(), "visible before rejection");
        state.onWorkModeRejected();
        check(!state.isVisible(), "clears immediately on work mode rejection");

        state.beginModeSwitch(DisplayTransitionState.WORK_MODE_MIRROR, 40L, 2L, 4L, 21000L);
        state.onSessionSample(true, false, "disconnected", DisplayTransitionState.WORK_MODE_EXTENDED, 40L, 2L, 4L, 21250L);
        check(!state.isVisible(), "clears on disconnect");
    }

    private static void testLeavingDisplayPageClearsOverlay() {
        DisplayTransitionState state = new DisplayTransitionState();
        state.beginModeSwitch(DisplayTransitionState.WORK_MODE_MIRROR, 5L, 1L, 2L, 30000L);
        check(state.isVisible(), "visible on display page");
        state.onSessionSample(false, true, "reconfiguring", DisplayTransitionState.WORK_MODE_EXTENDED, 5L, 1L, 2L, 30250L);
        check(!state.isVisible(), "clears when leaving display page");
    }

    private static void testSurfaceGenerationInvalidationAndReadinessStages() {
        DisplayTransitionState state = new DisplayTransitionState();
        state.onSurfaceGenerationChanged(4L, 1000L);
        check(state.getSurfaceGeneration() == 4L, "surface generation updated to 4");
        check(state.getReadinessStage() == DisplayTransitionState.READINESS_WAITING, "gen 4 starts waiting");

        state.onPacketsReceived(4L);
        check(state.getReadinessStage() == DisplayTransitionState.READINESS_PACKETS_RECEIVED, "gen 4 packets received");
        state.onDecodedOutput(4L);
        check(state.getReadinessStage() == DisplayTransitionState.READINESS_DECODED_OUTPUT, "gen 4 decoded output");
        state.onFrameRenderCommitted(4L);
        check(state.getReadinessStage() == DisplayTransitionState.READINESS_RENDER_COMMITTED, "gen 4 render committed");
        check("画面已提交，等待显示确认".equals(state.getReadinessLabel()), "render committed label must not claim system presented");

        // Surface recreated: gen 4 -> gen 5 resets readiness evidence!
        state.onSurfaceGenerationChanged(5L, 2000L);
        check(state.getSurfaceGeneration() == 5L, "surface generation updated to 5");
        check(state.getReadinessStage() == DisplayTransitionState.READINESS_WAITING, "gen 5 resets readiness to waiting");

        // Stale evidence from gen 4 MUST be rejected.
        state.onPacketsReceived(4L);
        state.onDecodedOutput(4L);
        state.onFrameRenderCommitted(4L);
        state.onSystemPresented(4L);
        state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_EXTENDED, 10L, 1L, 1L, 2100L, 4L);
        check(state.getReadinessStage() == DisplayTransitionState.READINESS_WAITING, "stale gen 4 evidence must not confirm gen 5");

        // Same generation call is a no-op once gen 5 begins progressing.
        state.onPacketsReceived(5L);
        state.onSurfaceGenerationChanged(5L, 2150L);
        check(state.getReadinessStage() == DisplayTransitionState.READINESS_PACKETS_RECEIVED, "same gen change must not reset readiness");

        // New gen 5 frame confirms RENDER_COMMITTED only (never SYSTEM_PRESENTED).
        state.onFrameRenderCommitted(5L);
        check(state.getReadinessStage() == DisplayTransitionState.READINESS_RENDER_COMMITTED, "gen 5 commit advances to RENDER_COMMITTED");
        check("画面已提交，等待显示确认".equals(state.getReadinessLabel()), "gen 5 render committed label");

        // Stale gen 4 presentation cannot upgrade gen 5.
        state.onSystemPresented(4L);
        check(state.getReadinessStage() == DisplayTransitionState.READINESS_RENDER_COMMITTED, "stale gen 4 presented ignored");

        // Explicit gen 5 system presentation upgrades to SYSTEM_PRESENTED, and repeated commit does not regress it.
        state.onSystemPresented(5L);
        check(state.getReadinessStage() == DisplayTransitionState.READINESS_SYSTEM_PRESENTED, "gen 5 explicit system presentation");
        state.onFrameRenderCommitted(5L);
        check(state.getReadinessStage() == DisplayTransitionState.READINESS_SYSTEM_PRESENTED, "readiness stage is monotonic within surface generation");
    }

    private static void testNonVideoModesNeverWaitAndReportInputChannelReady() {
        final int[] nonVideoModes = {
            DisplayTransitionState.WORK_MODE_KEYBOARD,
            DisplayTransitionState.WORK_MODE_DRAWING,
            DisplayTransitionState.WORK_MODE_INPUT_SHARE
        };
        for (int mode : nonVideoModes) {
            DisplayTransitionState state = new DisplayTransitionState();
            state.beginModeSwitch(mode, 0L, 0L, 0L, 1000L);
            check(!state.isVisible(), "non-video mode " + mode + " never shows waiting overlay on switch");

            state.onSessionSample(true, true, "awaiting_first_idr", mode, 0L, 0L, 0L, 1500L);
            check(!state.isVisible(), "non-video mode " + mode + " never shows overlay on awaiting_first_idr");
            check(state.getReadinessStage() == DisplayTransitionState.READINESS_INPUT_CHANNEL_READY,
                    "non-video mode " + mode + " transitions directly to INPUT_CHANNEL_READY");

            state.onSessionSample(true, true, "streaming", mode, 0L, 0L, 0L, 25000L);
            check(!state.isVisible(), "non-video mode " + mode + " never times out waiting for video");
            check(state.getReadinessStage() == DisplayTransitionState.READINESS_INPUT_CHANNEL_READY,
                    "non-video mode " + mode + " stays INPUT_CHANNEL_READY");
        }
    }

    private static void testStaticBlackScreenDoesNotTriggerStallOrRegressReadiness() {
        DisplayTransitionState state = new DisplayTransitionState();
        state.onSurfaceGenerationChanged(1L, 1000L);
        state.onFrameRenderCommitted(1L);
        check(!state.isVisible(), "hidden after first frame");
        check(state.getReadinessStage() == DisplayTransitionState.READINESS_RENDER_COMMITTED, "committed after first frame");

        // Constant frame count (static black desktop with zero pixel diff) for 30s.
        for (long t = 2000L; t <= 32000L; t += 2000L) {
            state.onSessionSample(true, true, "streaming", DisplayTransitionState.WORK_MODE_EXTENDED, 1L, 1L, 1L, t, 1L);
            check(!state.isVisible(), "static black screen must not show stall overlay at t=" + t);
            check(state.getReadinessStage() == DisplayTransitionState.READINESS_RENDER_COMMITTED,
                    "static black screen must keep RENDER_COMMITTED at t=" + t);
        }
    }
}
