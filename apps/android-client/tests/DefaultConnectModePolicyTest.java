package dev.deskmate.client;

import java.util.List;

/**
 * Unit tests for DefaultConnectModePolicy (pure Java, zero Android SDK deps).
 */
public final class DefaultConnectModePolicyTest {
    private static int passed = 0;

    private static void check(boolean cond, String msg) {
        if (!cond) {
            throw new AssertionError("FAIL: " + msg);
        }
        passed++;
    }

    private static void checkEq(Object expected, Object actual, String msg) {
        if ((expected == null && actual != null)
                || (expected != null && !expected.equals(actual))) {
            throw new AssertionError(
                "FAIL: " + msg + " (expected=" + expected + ", actual=" + actual + ")");
        }
        passed++;
    }

    public static void main(String[] args) {
        testOptionsMetadataOrderAndCopy();
        testNormalization();
        testSummaryAndDiagnosticLabels();
        testStayHomeDefaultDoesNotAutoEnter();
        testAutoEnterAllFourModes();
        testOneShotAntiBounceBackAndReconnect();
        testNeverInterruptNonHomePage();
        testWaitForSessionReadyAndFrameReady();
        testMirrorUnsupportedDowngrade();
        testDrawingTabletDowngradeOnPhoneAndOldHost();
        testRestoreLastWithAndWithoutMemory();
        testManualEntryMarksConsumedWhileWaitingForFrame();
        testKeyboardReconnectRecoveryThenReturnHomeDoesNotBounceBack();
        testMirrorDisplayDoesNotWaitForMode1FrameReady();
        System.out.println("DefaultConnectModePolicyTest: " + passed + " assertions passed");
    }

    private static void testOptionsMetadataOrderAndCopy() {
        final List<DefaultConnectModePolicy.Option> opts = DefaultConnectModePolicy.options();
        checkEq(6, opts.size(), "must expose exactly 6 options");
        checkEq("stay_home", opts.get(0).value, "option 0 value");
        checkEq("停留在首页", opts.get(0).title, "option 0 title");
        checkEq("extend_display", opts.get(1).value, "option 1 value");
        checkEq("扩展副屏", opts.get(1).title, "option 1 title");
        checkEq("mirror_display", opts.get(2).value, "option 2 value");
        checkEq("镜像主屏", opts.get(2).title, "option 2 title");
        checkEq("keyboard_trackpad", opts.get(3).value, "option 3 value");
        checkEq("键盘与触控板", opts.get(3).title, "option 3 title");
        checkEq("drawing_tablet", opts.get(4).value, "option 4 value");
        checkEq("数位板", opts.get(4).title, "option 4 title");
        checkEq("restore_last", opts.get(5).value, "option 5 value");
        checkEq("恢复上次模式", opts.get(5).title, "option 5 title");
    }

    private static void testNormalization() {
        checkEq("stay_home", DefaultConnectModePolicy.normalizePreference(null), "null pref");
        checkEq("stay_home", DefaultConnectModePolicy.normalizePreference(""), "empty pref");
        checkEq("stay_home", DefaultConnectModePolicy.normalizePreference("unknown"), "invalid pref");
        checkEq("extend_display", DefaultConnectModePolicy.normalizePreference(" extend_display "), "trimmed pref");
        checkEq("restore_last", DefaultConnectModePolicy.normalizePreference("restore_last"), "restore_last pref");

        checkEq("", DefaultConnectModePolicy.normalizeLastWorkMode(null), "null last mode");
        checkEq("", DefaultConnectModePolicy.normalizeLastWorkMode(""), "empty last mode");
        checkEq("", DefaultConnectModePolicy.normalizeLastWorkMode("stay_home"), "stay_home not a work mode");
        checkEq("", DefaultConnectModePolicy.normalizeLastWorkMode("restore_last"), "restore_last not a work mode");
        checkEq("extend_display", DefaultConnectModePolicy.normalizeLastWorkMode("extend_display"), "valid extend");
        checkEq("mirror_display", DefaultConnectModePolicy.normalizeLastWorkMode("mirror_display"), "valid mirror");
        checkEq("keyboard_trackpad", DefaultConnectModePolicy.normalizeLastWorkMode("keyboard_trackpad"), "valid keyboard");
        checkEq("drawing_tablet", DefaultConnectModePolicy.normalizeLastWorkMode("drawing_tablet"), "valid tablet");
    }

    private static void testSummaryAndDiagnosticLabels() {
        checkEq(
            "连接后停留在首页，手动选择模式",
            DefaultConnectModePolicy.summaryText("stay_home", ""),
            "stay_home summary");
        checkEq(
            "恢复上次模式 · 暂无记录，将停留在首页",
            DefaultConnectModePolicy.summaryText("restore_last", ""),
            "restore_last empty summary");
        checkEq(
            "恢复上次模式 · 当前记忆：镜像主屏",
            DefaultConnectModePolicy.summaryText("restore_last", "mirror_display"),
            "restore_last populated summary");
        checkEq(
            "停留在首页 (stay_home)",
            DefaultConnectModePolicy.diagnosticPreferenceLabel("invalid"),
            "diagnostic pref fallback");
        checkEq(
            "暂无记录",
            DefaultConnectModePolicy.diagnosticLastWorkModeLabel(""),
            "diagnostic last empty");
        checkEq(
            "数位板 (drawing_tablet)",
            DefaultConnectModePolicy.diagnosticLastWorkModeLabel("drawing_tablet"),
            "diagnostic last valid");
    }

    private static void testStayHomeDefaultDoesNotAutoEnter() {
        final DefaultConnectModePolicy.SessionController ctrl =
            new DefaultConnectModePolicy.SessionController();
        final DefaultConnectModePolicy.Decision d = ctrl.evaluate(
            true, true, true, true, "stay_home", "extend_display", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.NONE, d.action, "stay_home stays on home");
        check(ctrl.isAutoEnterConsumedForSession(), "stay_home consumes session");
    }

    private static void testAutoEnterAllFourModes() {
        final String[] modes = {
            "extend_display", "mirror_display", "keyboard_trackpad", "drawing_tablet"
        };
        for (String mode : modes) {
            final DefaultConnectModePolicy.SessionController ctrl =
                new DefaultConnectModePolicy.SessionController();
            final DefaultConnectModePolicy.Decision d = ctrl.evaluate(
                true, true, true, true, mode, "", true, true, false);
            checkEq(DefaultConnectModePolicy.Action.ENTER_MODE, d.action, "enter " + mode);
            checkEq(mode, d.targetWorkMode, "target matches " + mode);
            check(ctrl.isAutoEnterConsumedForSession(), "consumed after entering " + mode);
        }
    }

    private static void testOneShotAntiBounceBackAndReconnect() {
        final DefaultConnectModePolicy.SessionController ctrl =
            new DefaultConnectModePolicy.SessionController();

        // Session 1 established on HOME -> enters extend_display once.
        final DefaultConnectModePolicy.Decision first = ctrl.evaluate(
            true, true, true, true, "extend_display", "", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.ENTER_MODE, first.action, "session 1 enters");
        checkEq("extend_display", first.targetWorkMode, "session 1 target");

        // User taps "Back to Home" during same connected session -> must NOT bounce back.
        final DefaultConnectModePolicy.Decision afterReturnHome = ctrl.evaluate(
            true, true, true, true, "extend_display", "extend_display", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.NONE, afterReturnHome.action, "no bounce-back in same session");

        // Session disconnects -> resets consumed state.
        final DefaultConnectModePolicy.Decision disconnected = ctrl.evaluate(
            false, false, false, true, "extend_display", "extend_display", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.NONE, disconnected.action, "disconnected returns NONE");
        check(!ctrl.isAutoEnterConsumedForSession(), "consumed reset on disconnect");

        // New session 2 established -> enters again once.
        final DefaultConnectModePolicy.Decision second = ctrl.evaluate(
            true, true, true, true, "extend_display", "extend_display", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.ENTER_MODE, second.action, "session 2 enters again");
        checkEq("extend_display", second.targetWorkMode, "session 2 target");
    }

    private static void testNeverInterruptNonHomePage() {
        final DefaultConnectModePolicy.SessionController ctrl =
            new DefaultConnectModePolicy.SessionController();

        // Connection becomes ready while user is on SETTINGS (isOnHomePage = false).
        final DefaultConnectModePolicy.Decision onSettings = ctrl.evaluate(
            true, true, true, false, "extend_display", "", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.NONE, onSettings.action, "skip when on settings");
        check(ctrl.isAutoEnterConsumedForSession(), "consumed when skipped on non-home page");

        // User later returns to HOME in the same session -> must NOT suddenly jump.
        final DefaultConnectModePolicy.Decision laterOnHome = ctrl.evaluate(
            true, true, true, true, "extend_display", "", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.NONE, laterOnHome.action, "no delayed jump after closing settings");
    }

    private static void testWaitForSessionReadyAndFrameReady() {
        final DefaultConnectModePolicy.SessionController ctrl =
            new DefaultConnectModePolicy.SessionController();

        // Connected link but handshake not yet ready -> wait without consuming.
        final DefaultConnectModePolicy.Decision preHandshake = ctrl.evaluate(
            true, false, false, true, "extend_display", "", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.NONE, preHandshake.action, "wait before handshake");
        check(!ctrl.isAutoEnterConsumedForSession(), "not consumed before handshake");

        // Handshake ready but first frame not rendered yet for display mode -> wait without consuming.
        final DefaultConnectModePolicy.Decision preFrame = ctrl.evaluate(
            true, true, false, true, "extend_display", "", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.NONE, preFrame.action, "wait for frameReady for display mode");
        check(!ctrl.isAutoEnterConsumedForSession(), "not consumed before frameReady");

        // First frame arrives -> enter extend_display.
        final DefaultConnectModePolicy.Decision ready = ctrl.evaluate(
            true, true, true, true, "extend_display", "", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.ENTER_MODE, ready.action, "enter once frameReady");
        checkEq("extend_display", ready.targetWorkMode, "target extend_display");

        // Non-display mode (keyboard_trackpad) does NOT need frameReady once sessionReady is true.
        final DefaultConnectModePolicy.SessionController kbCtrl =
            new DefaultConnectModePolicy.SessionController();
        final DefaultConnectModePolicy.Decision kbReady = kbCtrl.evaluate(
            true, true, false, true, "keyboard_trackpad", "", true, true, true);
        checkEq(DefaultConnectModePolicy.Action.ENTER_MODE, kbReady.action, "keyboard enters without frameReady");
        checkEq("keyboard_trackpad", kbReady.targetWorkMode, "target keyboard_trackpad");
    }

    private static void testMirrorUnsupportedDowngrade() {
        final DefaultConnectModePolicy.SessionController ctrl =
            new DefaultConnectModePolicy.SessionController();

        final DefaultConnectModePolicy.Decision d = ctrl.evaluate(
            true, true, true, true, "mirror_display", "", false, true, false);
        checkEq(DefaultConnectModePolicy.Action.STAY_HOME_WITH_NOTICE, d.action, "mirror unsupported downgrades");
        checkEq(DefaultConnectModePolicy.NOTICE_MIRROR_UNSUPPORTED, d.noticeMessage, "mirror notice");
        check(ctrl.isAutoEnterConsumedForSession(), "mirror downgrade consumes session");

        // Subsequent poll in same session must not repeat notice.
        final DefaultConnectModePolicy.Decision second = ctrl.evaluate(
            true, true, true, true, "mirror_display", "", false, true, false);
        checkEq(DefaultConnectModePolicy.Action.NONE, second.action, "no repeated notice");
    }

    private static void testDrawingTabletDowngradeOnPhoneAndOldHost() {
        final DefaultConnectModePolicy.SessionController phoneCtrl =
            new DefaultConnectModePolicy.SessionController();
        final DefaultConnectModePolicy.Decision phoneDecision = phoneCtrl.evaluate(
            true, true, false, true, "drawing_tablet", "", true, true, true);
        checkEq(DefaultConnectModePolicy.Action.STAY_HOME_WITH_NOTICE, phoneDecision.action, "phone downgrades tablet");
        checkEq(DefaultConnectModePolicy.NOTICE_DRAWING_TABLET_PHONE_UNSUPPORTED, phoneDecision.noticeMessage, "phone notice");
        check(phoneCtrl.isAutoEnterConsumedForSession(), "phone downgrade consumes");

        final DefaultConnectModePolicy.SessionController oldHostCtrl =
            new DefaultConnectModePolicy.SessionController();
        final DefaultConnectModePolicy.Decision oldHostDecision = oldHostCtrl.evaluate(
            true, true, false, true, "drawing_tablet", "", true, false, false);
        checkEq(DefaultConnectModePolicy.Action.STAY_HOME_WITH_NOTICE, oldHostDecision.action, "old host downgrades tablet");
        checkEq(DefaultConnectModePolicy.NOTICE_DRAWING_TABLET_HOST_UNSUPPORTED, oldHostDecision.noticeMessage, "old host notice");
        check(oldHostCtrl.isAutoEnterConsumedForSession(), "old host downgrade consumes");
    }

    private static void testRestoreLastWithAndWithoutMemory() {
        final DefaultConnectModePolicy.SessionController emptyCtrl =
            new DefaultConnectModePolicy.SessionController();
        final DefaultConnectModePolicy.Decision emptyDecision = emptyCtrl.evaluate(
            true, true, true, true, "restore_last", "", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.NONE, emptyDecision.action, "restore_last empty stays home silently");
        check(emptyCtrl.isAutoEnterConsumedForSession(), "restore_last empty consumes");

        final DefaultConnectModePolicy.SessionController validCtrl =
            new DefaultConnectModePolicy.SessionController();
        final DefaultConnectModePolicy.Decision validDecision = validCtrl.evaluate(
            true, true, true, true, "restore_last", "mirror_display", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.ENTER_MODE, validDecision.action, "restore_last enters saved mode");
        checkEq("mirror_display", validDecision.targetWorkMode, "restore_last target mirror");

        final DefaultConnectModePolicy.SessionController fallbackCtrl =
            new DefaultConnectModePolicy.SessionController();
        final DefaultConnectModePolicy.Decision fallbackDecision = fallbackCtrl.evaluate(
            true, true, true, true, "restore_last", "mirror_display", false, true, false);
        checkEq(DefaultConnectModePolicy.Action.STAY_HOME_WITH_NOTICE, fallbackDecision.action,
            "restore_last mirror downgrades if host unsupported");
    }

    private static void testManualEntryMarksConsumedWhileWaitingForFrame() {
        final DefaultConnectModePolicy.SessionController ctrl =
            new DefaultConnectModePolicy.SessionController();
        final DefaultConnectModePolicy.Decision waiting = ctrl.evaluate(
            true, true, false, true, "extend_display", "", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.NONE, waiting.action, "waiting for frame");
        ctrl.markConsumedForCurrentSession();
        check(ctrl.isAutoEnterConsumedForSession(), "manual entry marks consumed");

        final DefaultConnectModePolicy.Decision afterFrame = ctrl.evaluate(
            true, true, true, true, "extend_display", "", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.NONE, afterFrame.action, "no auto-enter after manual entry");
    }

    private static void testKeyboardReconnectRecoveryThenReturnHomeDoesNotBounceBack() {
        final DefaultConnectModePolicy.SessionController ctrl =
            new DefaultConnectModePolicy.SessionController();

        // Initial session enters keyboard_trackpad.
        final DefaultConnectModePolicy.Decision initial = ctrl.evaluate(
            true, true, false, true, "keyboard_trackpad", "", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.ENTER_MODE, initial.action, "initial keyboard enter");
        check(ctrl.isAutoEnterConsumedForSession(), "initial session consumed");

        // Transient disconnect while staying on KEYBOARD page calls resetSession().
        ctrl.resetSession();
        check(!ctrl.wasConnected(), "wasConnected reset on keyboard disconnect");
        check(!ctrl.isAutoEnterConsumedForSession(), "consumed reset on keyboard disconnect");

        // Reconnect recovers on KEYBOARD page without ever calling evaluate() on HOME.
        ctrl.markActiveSessionConsumed();
        check(ctrl.wasConnected(), "wasConnected restored on active session consumption");
        check(ctrl.isAutoEnterConsumedForSession(), "consumed set on active session consumption");

        // User taps 'Back to Home' -> next HOME poll must return NONE and never bounce back.
        final DefaultConnectModePolicy.Decision afterReturnHome = ctrl.evaluate(
            true, true, true, true, "keyboard_trackpad", "keyboard_trackpad", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.NONE, afterReturnHome.action,
            "no bounce-back after keyboard reconnect recovery and return home");

        // Even if default mode is extend_display and only exitKeyboardToHome() called
        // markActiveSessionConsumed() after resetSession(), returning HOME still returns NONE.
        final DefaultConnectModePolicy.SessionController exitFallbackCtrl =
            new DefaultConnectModePolicy.SessionController();
        exitFallbackCtrl.resetSession();
        exitFallbackCtrl.markActiveSessionConsumed();
        final DefaultConnectModePolicy.Decision afterFallbackExit = exitFallbackCtrl.evaluate(
            true, true, true, true, "extend_display", "keyboard_trackpad", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.NONE, afterFallbackExit.action,
            "defensive exit consumption prevents bounce-back");
    }

    private static void testMirrorDisplayDoesNotWaitForMode1FrameReady() {
        // Handshake not ready yet -> still wait without consuming.
        final DefaultConnectModePolicy.SessionController waitHandshakeCtrl =
            new DefaultConnectModePolicy.SessionController();
        final DefaultConnectModePolicy.Decision preHandshake = waitHandshakeCtrl.evaluate(
            true, false, false, true, "mirror_display", "", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.NONE, preHandshake.action,
            "mirror_display waits before sessionReady");
        check(!waitHandshakeCtrl.isAutoEnterConsumedForSession(),
            "mirror_display not consumed before sessionReady");

        // sessionReady=true, frameReady=false, hostSupportsMirrorDisplay=true -> enter immediately.
        final DefaultConnectModePolicy.Decision immediateMirror = waitHandshakeCtrl.evaluate(
            true, true, false, true, "mirror_display", "", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.ENTER_MODE, immediateMirror.action,
            "mirror_display enters immediately without Mode 1 frameReady");
        checkEq("mirror_display", immediateMirror.targetWorkMode, "target mirror_display");
        check(waitHandshakeCtrl.isAutoEnterConsumedForSession(), "mirror_display consumes session");

        // restore_last hitting mirror_display also enters immediately when frameReady=false.
        final DefaultConnectModePolicy.SessionController restoreMirrorCtrl =
            new DefaultConnectModePolicy.SessionController();
        final DefaultConnectModePolicy.Decision restoreMirror = restoreMirrorCtrl.evaluate(
            true, true, false, true, "restore_last", "mirror_display", true, true, false);
        checkEq(DefaultConnectModePolicy.Action.ENTER_MODE, restoreMirror.action,
            "restore_last mirror_display enters without Mode 1 frameReady");
        checkEq("mirror_display", restoreMirror.targetWorkMode, "restore_last target mirror_display");
        check(restoreMirrorCtrl.isAutoEnterConsumedForSession(), "restore_last mirror_display consumes");

        // hostSupportsMirrorDisplay=false with frameReady=false -> immediately downgrade to home.
        final DefaultConnectModePolicy.SessionController unsupportedCtrl =
            new DefaultConnectModePolicy.SessionController();
        final DefaultConnectModePolicy.Decision unsupportedMirror = unsupportedCtrl.evaluate(
            true, true, false, true, "mirror_display", "", false, true, false);
        checkEq(DefaultConnectModePolicy.Action.STAY_HOME_WITH_NOTICE, unsupportedMirror.action,
            "unsupported mirror_display downgrades immediately without waiting for frameReady");
        checkEq(DefaultConnectModePolicy.NOTICE_MIRROR_UNSUPPORTED, unsupportedMirror.noticeMessage,
            "unsupported mirror notice");
        check(unsupportedCtrl.isAutoEnterConsumedForSession(), "unsupported mirror consumes session");

        // restore_last hitting mirror_display with hostSupportsMirrorDisplay=false, frameReady=false.
        final DefaultConnectModePolicy.SessionController restoreUnsupportedCtrl =
            new DefaultConnectModePolicy.SessionController();
        final DefaultConnectModePolicy.Decision restoreUnsupported = restoreUnsupportedCtrl.evaluate(
            true, true, false, true, "restore_last", "mirror_display", false, true, false);
        checkEq(DefaultConnectModePolicy.Action.STAY_HOME_WITH_NOTICE, restoreUnsupported.action,
            "restore_last unsupported mirror downgrades immediately");
        check(restoreUnsupportedCtrl.isAutoEnterConsumedForSession(),
            "restore_last unsupported mirror consumes session");
    }
}
