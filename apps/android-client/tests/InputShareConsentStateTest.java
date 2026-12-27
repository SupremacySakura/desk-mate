package dev.deskmate.client;

/**
 * Unit tests for InputShareConsentState (pure Java, zero Android SDK deps).
 * Covers PRD v2.5.0 Sections 5.1, 5.2, and acceptance cases H02-H04.
 */
public final class InputShareConsentStateTest {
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
        testPrdLabelsAndDefaults();
        testUnverifiedCombinationBlockedHonestly();
        testDenyDismissAndTimeoutNeverGrantControl();
        testAllowOnceNeverPersistsAcrossSessions();
        testAllowAlwaysIdentityVerificationAndSameNameIsolation();
        testTrustedHostNeverAutoTakesOverActiveControl();
        testFocusTransitionsAndStaleGenerationRejection();
        testBackgroundTransitionPreservesPersistentStopBanner();
        testImmediateStopRevokeLockExitDisconnectInvalidation();
        testRevokeOtherHostDoesNotStopActiveHost();
        System.out.println("InputShareConsentStateTest: " + passed + " assertions passed");
    }

    private static void testPrdLabelsAndDefaults() {
        checkEq(
            "允许此电脑使用键盘和鼠标操控本设备上的第三方应用",
            InputShareConsentState.SCOPE_EXPLANATION,
            "scope explanation");
        checkEq(
            "退到后台仍可通过常驻状态栏或桌伴随时停止，也可在电脑端按紧急快捷键取回",
            InputShareConsentState.STOP_EXPLANATION,
            "stop explanation");
        checkEq(
            "仅本次允许",
            InputShareConsentState.choiceLabel(InputShareConsentState.ConsentChoice.ALLOW_ONCE),
            "allow once label");
        checkEq(
            "始终允许这台电脑",
            InputShareConsentState.choiceLabel(InputShareConsentState.ConsentChoice.ALLOW_ALWAYS),
            "allow always label");
        checkEq(
            "拒绝控制",
            InputShareConsentState.choiceLabel(InputShareConsentState.ConsentChoice.DENY),
            "deny label");
        checkEq("已就绪，按快捷键控制此平板", InputShareConsentState.STATUS_STANDBY_READY, "standby label");
        checkEq("正在被电脑控制 · 点击停止", InputShareConsentState.STATUS_ACTIVELY_CONTROLLING, "active label");
        checkEq("停止键鼠共享", InputShareConsentState.STOP_BUTTON_LABEL, "stop button label");
        checkEq(
            InputShareConsentState.ConsentChoice.ALLOW_ONCE,
            InputShareConsentState.DEFAULT_PROMPT_CHOICE,
            "default choice is ALLOW_ONCE");
    }

    private static void testUnverifiedCombinationBlockedHonestly() {
        final InputShareConsentState.InputShareConsentController ctrl =
            new InputShareConsentState.InputShareConsentController();
        final InputShareConsentState.Phase p = ctrl.requestEntry(
            "MacBook Pro", "sha256:host-alpha", true, false, 10L, 1000L);
        checkEq(InputShareConsentState.Phase.UNSUPPORTED_COMBINATION, p, "unverified enters UNSUPPORTED_COMBINATION");
        checkEq(
            InputShareConsentState.StopReason.HOST_UNVERIFIED_COMBINATION,
            ctrl.getStopReason(),
            "stop reason HOST_UNVERIFIED_COMBINATION");
        check(ctrl.preservesOtherFourModes(), "preserves other 4 modes");
        check(!ctrl.isAuthorized(), "never authorized when unverified");
        check(!ctrl.isAllowAlwaysOptionEnabled(), "allow always disabled when unverified");
        checkEq(0L, ctrl.getAuthGeneration(), "no authGeneration issued");
        check(!ctrl.isPersistentStopBannerRequired(), "no stop banner when unsupported");
        check(ctrl.getExplanation().contains("AOA HID"), "honest AOA HID explanation");
        check(!ctrl.onHostFocusEntered(0L), "focus enter 0 rejected");
        check(!ctrl.onHostFocusEntered(1L), "focus enter 1 rejected");

        // Attempting respondToPrompt when not prompting must stay UNSUPPORTED_COMBINATION.
        final InputShareConsentState.Phase afterResp = ctrl.respondToPrompt(
            InputShareConsentState.ConsentChoice.ALLOW_ALWAYS, 1005L);
        checkEq(InputShareConsentState.Phase.UNSUPPORTED_COMBINATION, afterResp, "respond ignored when unsupported");
        check(!ctrl.isAuthorized(), "still unauthorized");
        checkEq(0, ctrl.getAllowList().size(), "allow list untouched");
    }

    private static void testDenyDismissAndTimeoutNeverGrantControl() {
        // DENY
        final InputShareConsentState.InputShareConsentController denyCtrl =
            new InputShareConsentState.InputShareConsentController();
        checkEq(
            InputShareConsentState.Phase.PROMPTING_CONSENT,
            denyCtrl.requestEntry("PC-A", "sha256:a", true, true, 1L, 100L),
            "deny flow prompts");
        checkEq(InputShareConsentState.ConsentChoice.ALLOW_ONCE, denyCtrl.getDefaultChoice(), "default highlight ALLOW_ONCE");
        checkEq(
            InputShareConsentState.Phase.REVOKED_OR_STOPPED,
            denyCtrl.respondToPrompt(InputShareConsentState.ConsentChoice.DENY, 200L),
            "DENY transitions to REVOKED_OR_STOPPED");
        checkEq(InputShareConsentState.StopReason.CONSENT_CANCELLED, denyCtrl.getStopReason(), "DENY reason");
        checkEq(0L, denyCtrl.getAuthGeneration(), "DENY issues no authGeneration");
        check(!denyCtrl.isAuthorized(), "DENY not authorized");
        checkEq(0, denyCtrl.getAllowList().size(), "DENY does not persist");

        // Dismiss
        final InputShareConsentState.InputShareConsentController dismissCtrl =
            new InputShareConsentState.InputShareConsentController();
        dismissCtrl.requestEntry("PC-B", "sha256:b", true, true, 2L, 300L);
        checkEq(
            InputShareConsentState.Phase.REVOKED_OR_STOPPED,
            dismissCtrl.onPromptDismissed(),
            "dismiss transitions to REVOKED_OR_STOPPED");
        checkEq(InputShareConsentState.StopReason.CONSENT_CANCELLED, dismissCtrl.getStopReason(), "dismiss reason");
        checkEq(0L, dismissCtrl.getAuthGeneration(), "dismiss issues no authGeneration");
        check(!dismissCtrl.isAuthorized(), "dismiss not authorized");

        // Timeout
        final InputShareConsentState.InputShareConsentController timeoutCtrl =
            new InputShareConsentState.InputShareConsentController();
        timeoutCtrl.requestEntry("PC-C", "sha256:c", true, true, 3L, 400L);
        checkEq(
            InputShareConsentState.Phase.REVOKED_OR_STOPPED,
            timeoutCtrl.onPromptTimeout(30400L),
            "timeout transitions to REVOKED_OR_STOPPED");
        checkEq(InputShareConsentState.StopReason.CONSENT_TIMED_OUT, timeoutCtrl.getStopReason(), "timeout reason");
        checkEq(0L, timeoutCtrl.getAuthGeneration(), "timeout issues no authGeneration");
        check(!timeoutCtrl.isAuthorized(), "timeout not authorized");
        check(!timeoutCtrl.onHostFocusEntered(1L), "timeout rejects focus enter");
    }

    private static void testAllowOnceNeverPersistsAcrossSessions() {
        final InputShareConsentState.TrustedHostAllowList allowList =
            new InputShareConsentState.TrustedHostAllowList();
        final InputShareConsentState.InputShareConsentController ctrl =
            new InputShareConsentState.InputShareConsentController(allowList);

        ctrl.requestEntry("Office Mac", "sha256:office-mac", true, true, 1L, 1000L);
        check(ctrl.isAllowAlwaysOptionEnabled(), "allow always enabled for verified stable host");
        final InputShareConsentState.Phase standby =
            ctrl.respondToPrompt(InputShareConsentState.ConsentChoice.ALLOW_ONCE, 1100L);
        checkEq(InputShareConsentState.Phase.STANDBY_READY, standby, "ALLOW_ONCE moves to STANDBY_READY");
        checkEq(1L, ctrl.getAuthGeneration(), "authGeneration 1 issued");
        check(!ctrl.wasPersistedLongTerm(), "ALLOW_ONCE not persisted long-term");
        check(!allowList.isTrusted("sha256:office-mac", true), "allowList does not trust ALLOW_ONCE host");
        checkEq(0, allowList.size(), "allowList empty after ALLOW_ONCE");

        // Next session must NOT recognize host as trusted and issues monotonic authGeneration.
        ctrl.onTransportDisconnected();
        checkEq(0L, ctrl.getAuthGeneration(), "authGeneration invalidated on disconnect");

        ctrl.requestEntry("Office Mac", "sha256:office-mac", true, true, 2L, 2000L);
        checkEq(InputShareConsentState.Phase.PROMPTING_CONSENT, ctrl.getPhase(), "session 2 prompts again");
        check(!ctrl.isTrustedHostRecognized(), "session 2 does NOT recognize ALLOW_ONCE host as trusted");
        ctrl.respondToPrompt(InputShareConsentState.ConsentChoice.ALLOW_ONCE, 2100L);
        checkEq(2L, ctrl.getAuthGeneration(), "monotonic authGeneration 2 issued");
    }

    private static void testAllowAlwaysIdentityVerificationAndSameNameIsolation() {
        final InputShareConsentState.TrustedHostAllowList allowList =
            new InputShareConsentState.TrustedHostAllowList();

        // Direct allow-list rules
        check(!allowList.grantAlways("sha256:weak", "MacBook Pro", false), "unverified rejected by allowList");
        check(!allowList.grantAlways("   ", "MacBook Pro", true), "blank hash rejected by allowList");
        check(!allowList.grantAlways(null, "MacBook Pro", true), "null hash rejected by allowList");
        checkEq(0, allowList.size(), "no entries after rejected grants");

        // Controller weak identity: option disabled, ALLOW_ALWAYS downgrades safely to ALLOW_ONCE
        final InputShareConsentState.InputShareConsentController weakCtrl =
            new InputShareConsentState.InputShareConsentController(allowList);
        weakCtrl.requestEntry("MacBook Pro", "serial-only-123", false, true, 1L, 1000L);
        check(!weakCtrl.isAllowAlwaysOptionEnabled(), "allow always disabled for unverified identity");
        checkEq(InputShareConsentState.ConsentChoice.ALLOW_ONCE, weakCtrl.getDefaultChoice(), "default ALLOW_ONCE");
        weakCtrl.respondToPrompt(InputShareConsentState.ConsentChoice.ALLOW_ALWAYS, 1050L);
        checkEq(InputShareConsentState.Phase.STANDBY_READY, weakCtrl.getPhase(), "safe downgrade enters STANDBY_READY");
        checkEq(InputShareConsentState.ConsentChoice.ALLOW_ONCE, weakCtrl.getLastEffectiveChoice(), "effective choice downgraded to ALLOW_ONCE");
        check(!weakCtrl.wasPersistedLongTerm(), "weak identity not persisted");
        check(!allowList.isTrusted("serial-only-123", false), "weak host not trusted");
        check(!allowList.isTrusted("serial-only-123", true), "weak host not stored even if later claimed verified");
        checkEq(0, allowList.size(), "allowList still empty");

        // Verified stable identity granted ALLOW_ALWAYS
        final InputShareConsentState.InputShareConsentController strongCtrl =
            new InputShareConsentState.InputShareConsentController(allowList);
        strongCtrl.requestEntry("MacBook Pro", "sha256:mbp-one", true, true, 2L, 2000L);
        check(strongCtrl.isAllowAlwaysOptionEnabled(), "allow always enabled for verified stable identity");
        strongCtrl.respondToPrompt(InputShareConsentState.ConsentChoice.ALLOW_ALWAYS, 2100L);
        checkEq(InputShareConsentState.Phase.STANDBY_READY, strongCtrl.getPhase(), "strong ALLOW_ALWAYS moves to STANDBY_READY");
        checkEq(InputShareConsentState.ConsentChoice.ALLOW_ALWAYS, strongCtrl.getLastEffectiveChoice(), "effective choice ALLOW_ALWAYS");
        check(strongCtrl.wasPersistedLongTerm(), "persisted long-term");
        check(allowList.isTrusted("sha256:mbp-one", true), "mbp-one is trusted");
        check(!allowList.isTrusted("sha256:mbp-one", false), "trust rejected if caller reports unverified");

        // Same display name ("MacBook Pro") with DIFFERENT hash MUST NOT share trust.
        check(!allowList.isTrusted("sha256:mbp-impostor", true), "same-name different-hash host NOT trusted");
        strongCtrl.requestEntry("MacBook Pro", "sha256:mbp-impostor", true, true, 3L, 3000L);
        check(!strongCtrl.isTrustedHostRecognized(), "impostor host NOT recognized as trusted");
        checkEq(InputShareConsentState.Phase.PROMPTING_CONSENT, strongCtrl.getPhase(), "impostor prompted");
    }

    private static void testTrustedHostNeverAutoTakesOverActiveControl() {
        final InputShareConsentState.TrustedHostAllowList allowList =
            new InputShareConsentState.TrustedHostAllowList();
        allowList.grantAlways("sha256:trusted-pc", "Workstation", true);

        final InputShareConsentState.InputShareConsentController ctrl =
            new InputShareConsentState.InputShareConsentController(allowList);
        final InputShareConsentState.Phase p = ctrl.requestEntry(
            "Workstation", "sha256:trusted-pc", true, true, 5L, 5000L);
        checkEq(InputShareConsentState.Phase.PROMPTING_CONSENT, p, "trusted host still opens PROMPTING_CONSENT");
        check(ctrl.isTrustedHostRecognized(), "trusted host recognized");
        checkEq(InputShareConsentState.ConsentChoice.ALLOW_ONCE, ctrl.getDefaultChoice(), "default remains ALLOW_ONCE");
        check(!ctrl.isActivelyControlling(), "trusted host NEVER auto-takes over active control");
        check(!ctrl.isAuthorized(), "not authorized before explicit prompt response");
        checkEq(0L, ctrl.getAuthGeneration(), "no authGeneration before response");
    }

    private static void testFocusTransitionsAndStaleGenerationRejection() {
        final InputShareConsentState.InputShareConsentController ctrl =
            new InputShareConsentState.InputShareConsentController();
        ctrl.requestEntry("Studio Mac", "sha256:studio", true, true, 1L, 100L);
        ctrl.respondToPrompt(InputShareConsentState.ConsentChoice.ALLOW_ONCE, 200L);
        final long gen1 = ctrl.getAuthGeneration();
        checkEq(1L, gen1, "gen1 issued");
        checkEq(InputShareConsentState.STATUS_STANDBY_READY, ctrl.statusLabel(), "standby status label");

        // Stale/invalid generations rejected
        check(!ctrl.onHostFocusEntered(0L), "gen 0 rejected");
        check(!ctrl.onHostFocusEntered(gen1 + 1L), "future gen rejected");
        checkEq(InputShareConsentState.Phase.STANDBY_READY, ctrl.getPhase(), "still standby");

        // Valid enter & leave
        check(ctrl.onHostFocusEntered(gen1), "valid gen1 enters active");
        checkEq(InputShareConsentState.Phase.ACTIVELY_CONTROLLING, ctrl.getPhase(), "phase ACTIVELY_CONTROLLING");
        check(ctrl.isActivelyControlling(), "isActivelyControlling true");
        checkEq(InputShareConsentState.STATUS_ACTIVELY_CONTROLLING, ctrl.statusLabel(), "active status label");

        check(!ctrl.onHostFocusLeft(gen1 + 1L), "stale leave rejected");
        checkEq(InputShareConsentState.Phase.ACTIVELY_CONTROLLING, ctrl.getPhase(), "still active after stale leave");

        check(ctrl.onHostFocusLeft(gen1), "valid gen1 leaves active");
        checkEq(InputShareConsentState.Phase.STANDBY_READY, ctrl.getPhase(), "back to STANDBY_READY");
        check(!ctrl.isActivelyControlling(), "isActivelyControlling false");

        // New session invalidates gen1 even if not explicitly stopped.
        ctrl.requestEntry("Studio Mac", "sha256:studio", true, true, 2L, 300L);
        ctrl.respondToPrompt(InputShareConsentState.ConsentChoice.ALLOW_ONCE, 400L);
        final long gen2 = ctrl.getAuthGeneration();
        check(gen2 > gen1, "authGeneration is strictly monotonic");
        check(!ctrl.onHostFocusEntered(gen1), "stale gen1 rejected in session 2");
        check(ctrl.onHostFocusEntered(gen2), "gen2 accepted in session 2");
    }

    private static void testBackgroundTransitionPreservesPersistentStopBanner() {
        final InputShareConsentState.InputShareConsentController ctrl =
            new InputShareConsentState.InputShareConsentController();
        ctrl.requestEntry("PC", "sha256:pc", true, true, 1L, 100L);
        ctrl.respondToPrompt(InputShareConsentState.ConsentChoice.ALLOW_ONCE, 200L);
        final long gen = ctrl.getAuthGeneration();

        check(ctrl.isPersistentStopBannerRequired(), "banner required in foreground STANDBY_READY");
        ctrl.onAppMovedToBackground();
        check(ctrl.isAppInBackground(), "app marked in background");
        checkEq(InputShareConsentState.Phase.STANDBY_READY, ctrl.getPhase(), "background preserves STANDBY_READY");
        checkEq(gen, ctrl.getAuthGeneration(), "background preserves authGeneration");
        check(ctrl.isPersistentStopBannerRequired(), "banner STILL required in background STANDBY_READY");

        check(ctrl.onHostFocusEntered(gen), "host can enter focus while app is in background");
        checkEq(InputShareConsentState.Phase.ACTIVELY_CONTROLLING, ctrl.getPhase(), "active in background");
        check(ctrl.isPersistentStopBannerRequired(), "banner STILL required in background ACTIVELY_CONTROLLING");

        ctrl.onAppReturnedToForeground();
        check(!ctrl.isAppInBackground(), "app returned to foreground");
        checkEq(InputShareConsentState.Phase.ACTIVELY_CONTROLLING, ctrl.getPhase(), "foreground preserves active");
        checkEq(gen, ctrl.getAuthGeneration(), "foreground preserves authGeneration");
        check(ctrl.isPersistentStopBannerRequired(), "banner required after returning to foreground");
    }

    private static void testImmediateStopRevokeLockExitDisconnectInvalidation() {
        // 1. User tap stop
        final InputShareConsentState.InputShareConsentController c1 =
            new InputShareConsentState.InputShareConsentController();
        c1.requestEntry("PC", "sha256:pc", true, true, 1L, 100L);
        c1.respondToPrompt(InputShareConsentState.ConsentChoice.ALLOW_ALWAYS, 200L);
        final long g1 = c1.getAuthGeneration();
        c1.onHostFocusEntered(g1);
        c1.onUserTapStop();
        checkEq(InputShareConsentState.Phase.REVOKED_OR_STOPPED, c1.getPhase(), "tap stop phase");
        checkEq(InputShareConsentState.StopReason.USER_TAPPED_STOP, c1.getStopReason(), "tap stop reason");
        check(c1.isMustSendStopControl(), "tap stop sets mustSendStopControl");
        checkEq(0L, c1.getAuthGeneration(), "tap stop invalidates authGeneration");
        check(!c1.isPersistentStopBannerRequired(), "banner cleared after stop");
        check(!c1.onHostFocusEntered(g1), "stale focus enter rejected after tap stop");
        check(c1.getAllowList().isTrusted("sha256:pc", true), "tap stop keeps long-term trust (only revoke removes)");
        c1.acknowledgeStopControlSent();
        check(!c1.isMustSendStopControl(), "ack clears mustSendStopControl");

        // 2. Revoke host removes from allowList AND stops active session
        final InputShareConsentState.InputShareConsentController c2 =
            new InputShareConsentState.InputShareConsentController();
        c2.requestEntry("PC", "sha256:pc", true, true, 1L, 100L);
        c2.respondToPrompt(InputShareConsentState.ConsentChoice.ALLOW_ALWAYS, 200L);
        final long g2 = c2.getAuthGeneration();
        c2.onHostFocusEntered(g2);
        check(c2.onRevokeHost("sha256:pc"), "revoke returns true");
        checkEq(InputShareConsentState.Phase.REVOKED_OR_STOPPED, c2.getPhase(), "revoke phase");
        checkEq(InputShareConsentState.StopReason.USER_REVOKED_TRUST, c2.getStopReason(), "revoke reason");
        check(c2.isMustSendStopControl(), "revoke sets mustSendStopControl");
        checkEq(0L, c2.getAuthGeneration(), "revoke invalidates authGeneration");
        check(!c2.getAllowList().isTrusted("sha256:pc", true), "revoke removes from allowList");
        check(!c2.onHostFocusEntered(g2), "stale focus enter rejected after revoke");

        // 3. Screen lock
        final InputShareConsentState.InputShareConsentController c3 =
            new InputShareConsentState.InputShareConsentController();
        c3.requestEntry("PC", "sha256:pc", true, true, 1L, 100L);
        c3.respondToPrompt(InputShareConsentState.ConsentChoice.ALLOW_ONCE, 200L);
        final long g3 = c3.getAuthGeneration();
        c3.onHostFocusEntered(g3);
        c3.onScreenLocked();
        checkEq(InputShareConsentState.Phase.REVOKED_OR_STOPPED, c3.getPhase(), "lock phase");
        checkEq(InputShareConsentState.StopReason.SCREEN_LOCKED, c3.getStopReason(), "lock reason");
        check(c3.isMustSendStopControl(), "lock sets mustSendStopControl");
        checkEq(0L, c3.getAuthGeneration(), "lock invalidates authGeneration");
        check(!c3.onHostFocusEntered(g3), "stale focus enter rejected after lock");

        // 4. Exit mode
        final InputShareConsentState.InputShareConsentController c4 =
            new InputShareConsentState.InputShareConsentController();
        c4.requestEntry("PC", "sha256:pc", true, true, 1L, 100L);
        c4.respondToPrompt(InputShareConsentState.ConsentChoice.ALLOW_ONCE, 200L);
        final long g4 = c4.getAuthGeneration();
        c4.onExitMode();
        checkEq(InputShareConsentState.Phase.REVOKED_OR_STOPPED, c4.getPhase(), "exit phase");
        checkEq(InputShareConsentState.StopReason.MODE_EXITED, c4.getStopReason(), "exit reason");
        check(c4.isMustSendStopControl(), "exit sets mustSendStopControl");
        checkEq(0L, c4.getAuthGeneration(), "exit invalidates authGeneration");
        check(!c4.onHostFocusEntered(g4), "stale focus enter rejected after exit");

        // 5. Transport disconnected
        final InputShareConsentState.InputShareConsentController c5 =
            new InputShareConsentState.InputShareConsentController();
        c5.requestEntry("PC", "sha256:pc", true, true, 1L, 100L);
        c5.respondToPrompt(InputShareConsentState.ConsentChoice.ALLOW_ONCE, 200L);
        final long g5 = c5.getAuthGeneration();
        c5.onHostFocusEntered(g5);
        c5.onTransportDisconnected();
        checkEq(InputShareConsentState.Phase.REVOKED_OR_STOPPED, c5.getPhase(), "disconnect phase");
        checkEq(InputShareConsentState.StopReason.TRANSPORT_DISCONNECTED, c5.getStopReason(), "disconnect reason");
        check(c5.isMustSendStopControl(), "disconnect sets mustSendStopControl");
        checkEq(0L, c5.getAuthGeneration(), "disconnect invalidates authGeneration");
        check(!c5.onHostFocusEntered(g5), "stale focus enter rejected after disconnect");
    }

    private static void testRevokeOtherHostDoesNotStopActiveHost() {
        final InputShareConsentState.TrustedHostAllowList allowList =
            new InputShareConsentState.TrustedHostAllowList();
        allowList.grantAlways("sha256:host-a", "MacBook Pro", true);
        allowList.grantAlways("sha256:host-b", "MacBook Pro", true);

        final InputShareConsentState.InputShareConsentController ctrl =
            new InputShareConsentState.InputShareConsentController(allowList);
        ctrl.requestEntry("MacBook Pro", "sha256:host-b", true, true, 1L, 100L);
        ctrl.respondToPrompt(InputShareConsentState.ConsentChoice.ALLOW_ALWAYS, 200L);
        final long genB = ctrl.getAuthGeneration();
        ctrl.onHostFocusEntered(genB);

        // Revoke host-a while host-b is active.
        check(ctrl.onRevokeHost("sha256:host-a"), "revoke host-a returns true");
        check(!allowList.isTrusted("sha256:host-a", true), "host-a revoked");
        check(allowList.isTrusted("sha256:host-b", true), "host-b still trusted");
        checkEq(InputShareConsentState.Phase.ACTIVELY_CONTROLLING, ctrl.getPhase(), "host-b stays active");
        checkEq(genB, ctrl.getAuthGeneration(), "host-b authGeneration untouched");
    }
}
