package dev.deskmate.client;

/**
 * Pure-Java regression tests for P1-1 (permission grant race) and P1-4
 * (true background mic stop & safe foreground resume).
 */
public final class MicSessionGateTest {
    private static void expect(boolean cond, String msg) {
        if (!cond) {
            throw new AssertionError("FAIL: " + msg);
        }
    }

    private static void testStartThenGrantStartsNormally() {
        final MicSessionGate gate = new MicSessionGate();
        final MicSessionGate.HostSyncResult r1 =
            gate.onHostSnapshot(true, 1L, 1L, true, false, 1L);
        expect(r1.action == MicSessionGate.HostAction.START_OR_REQUEST_PERMISSION,
            "Start should trigger permission/start");
        final MicSessionGate.PermissionToken token = gate.beginPermissionRequest();
        expect(token != null, "Permission token must be issued");

        // Permission dialog triggers onPause()/onResume() (transient pause), NOT onStop().
        gate.onTransientPause();
        expect(gate.isInForeground(), "Transient pause must keep foreground state");

        final MicSessionGate.PermissionDecision decision =
            gate.onPermissionResult(token, true, true, 1L, 1L, true);
        expect(decision == MicSessionGate.PermissionDecision.START_CAPTURE,
            "Normal Start -> Grant must start capture");
        expect(gate.canStartCaptureNow(true, 1L, 1L, true),
            "Native start gate check must pass");
        gate.onCaptureStarted(1L, 1L, false);
        expect(gate.isCaptureActive(), "Capture should be active");
    }

    private static void testStartStopGrantDoesNotStart() {
        final MicSessionGate gate = new MicSessionGate();
        gate.onHostSnapshot(true, 1L, 1L, true, false, 1L);
        final MicSessionGate.PermissionToken token = gate.beginPermissionRequest();
        expect(token != null, "Token issued for Start");

        // Host sends Stop while permission dialog is open.
        final MicSessionGate.HostSyncResult stopRes =
            gate.onHostSnapshot(true, 1L, 2L, false, false, 2L);
        expect(stopRes.action == MicSessionGate.HostAction.STOP_AND_CLEAR,
            "Stop must clear pending permission");

        // User subsequently clicks Allow.
        final MicSessionGate.PermissionDecision decision =
            gate.onPermissionResult(token, true, true, 1L, 2L, false);
        expect(decision == MicSessionGate.PermissionDecision.IGNORE_STALE,
            "Start -> Stop -> Grant must NOT start");
        expect(!gate.isCaptureActive(), "Capture must remain stopped");
    }

    private static void testStartDisconnectGrantDoesNotStart() {
        final MicSessionGate gate = new MicSessionGate();
        gate.onHostSnapshot(true, 1L, 1L, true, false, 1L);
        final MicSessionGate.PermissionToken token = gate.beginPermissionRequest();
        expect(token != null, "Token issued for Start");

        // Session disconnects while permission dialog is open.
        final MicSessionGate.HostSyncResult discRes =
            gate.onHostSnapshot(false, 0L, 0L, false, false, 2L);
        expect(discRes.action == MicSessionGate.HostAction.STOP_AND_CLEAR,
            "Disconnect must invalidate pending request");

        // User clicks Allow after disconnect.
        final MicSessionGate.PermissionDecision decision =
            gate.onPermissionResult(token, true, false, 0L, 0L, false);
        expect(decision == MicSessionGate.PermissionDecision.IGNORE_STALE,
            "Start -> Disconnect -> Grant must NOT start");
        expect(!gate.isCaptureActive(), "Capture must remain stopped");
    }

    private static void testStartBackgroundGrantDoesNotStart() {
        final MicSessionGate gate = new MicSessionGate();
        gate.onHostSnapshot(true, 1L, 1L, true, false, 1L);
        final MicSessionGate.PermissionToken token = gate.beginPermissionRequest();
        expect(token != null, "Token issued for Start");

        // App moves to true background while permission dialog was pending.
        expect(gate.onTrueBackground(), "True background should report pending/active stop");
        expect(!gate.isInForeground(), "Should be marked background");

        // Late Grant callback arrives.
        final MicSessionGate.PermissionDecision decision =
            gate.onPermissionResult(token, true, true, 1L, 1L, true);
        expect(decision == MicSessionGate.PermissionDecision.IGNORE_STALE,
            "Start -> Background -> Grant must NOT start");
        expect(!gate.isCaptureActive(), "Capture must remain stopped in background");
    }

    private static void testRapidStartStopAndStaleCallbackIntoNewSession() {
        final MicSessionGate gate = new MicSessionGate();
        // Session 1 Start
        gate.onHostSnapshot(true, 1L, 1L, true, false, 1L);
        final MicSessionGate.PermissionToken oldToken = gate.beginPermissionRequest();
        expect(oldToken != null, "Session 1 token issued");

        // Rapid Stop -> Start -> Stop -> Disconnect -> Session 2 Start
        gate.onHostSnapshot(true, 1L, 2L, false, false, 2L);
        gate.onHostSnapshot(true, 1L, 3L, true, false, 3L);
        gate.onHostSnapshot(true, 1L, 4L, false, false, 4L);
        gate.onHostSnapshot(false, 0L, 0L, false, false, 5L);

        // New session 2 starts and requests mic
        final MicSessionGate.HostSyncResult s2 =
            gate.onHostSnapshot(true, 2L, 1L, true, false, 1L);
        expect(s2.action == MicSessionGate.HostAction.START_OR_REQUEST_PERMISSION,
            "Session 2 Start should request permission");
        final MicSessionGate.PermissionToken newToken = gate.beginPermissionRequest();
        expect(newToken != null, "Session 2 token issued");

        // Old callback (even Denied!) arrives late during Session 2: must NOT affect Session 2.
        final MicSessionGate.PermissionDecision staleDenied =
            gate.onPermissionResult(oldToken, false, true, 2L, 1L, true);
        expect(staleDenied == MicSessionGate.PermissionDecision.IGNORE_STALE,
            "Stale denied callback from Session 1 must be ignored");
        expect(gate.isPermissionPending(),
            "Stale callback must NOT clear Session 2 pending permission");

        // Session 2 valid Grant succeeds.
        final MicSessionGate.PermissionDecision validGrant =
            gate.onPermissionResult(newToken, true, true, 2L, 1L, true);
        expect(validGrant == MicSessionGate.PermissionDecision.START_CAPTURE,
            "Session 2 valid Grant must succeed");
    }

    private static void testActiveCaptureBackgroundAndForegroundFlows() {
        final MicSessionGate gate = new MicSessionGate();
        gate.onHostSnapshot(true, 10L, 1L, true, false, 1L);
        gate.onCaptureStarted(10L, 1L, false);
        expect(gate.isCaptureActive(), "Capture active");

        // Work-mode switch must NOT stop mic capture.
        gate.onWorkModeChanged();
        expect(gate.isCaptureActive(), "Work-mode switch must keep mic active");

        // True background stops capture.
        expect(gate.onTrueBackground(), "True background must stop active capture");
        expect(!gate.isCaptureActive(), "Capture stopped in background");

        // Case A: Host sent Stop while in background -> return to foreground stays stopped.
        gate.onHostSnapshot(true, 10L, 2L, false, false, 2L);
        expect(!gate.onForeground(true, 10L, 2L, false, false),
            "Foreground after host Stop must NOT resume capture");

        // Case B: New Start while active -> background -> host still holds Start -> foreground.
        gate.onHostSnapshot(true, 10L, 3L, true, false, 3L);
        gate.onCaptureStarted(10L, 3L, false);
        final long genBeforeBg = gate.getLocalRequestGen();
        gate.onTrueBackground();
        expect(!gate.isCaptureActive(), "Capture stopped on background");

        // Return to foreground with same active session still requesting Start:
        // must mint fresh generation and require full re-check.
        final boolean shouldResume = gate.onForeground(true, 10L, 3L, true, false);
        expect(shouldResume, "Foreground with active host Start should trigger safe resume");
        expect(gate.getLocalRequestGen() > genBeforeBg,
            "Foreground resume must mint fresh local generation");
    }

    private static void testPermissionDeniedReportsOnce() {
        final MicSessionGate gate = new MicSessionGate();
        gate.onHostSnapshot(true, 5L, 1L, true, false, 1L);
        final MicSessionGate.PermissionToken token = gate.beginPermissionRequest();
        expect(token != null, "Token issued");
        final MicSessionGate.PermissionDecision decision =
            gate.onPermissionResult(token, false, true, 5L, 1L, true);
        expect(decision == MicSessionGate.PermissionDecision.REPORT_DENIED,
            "Valid deny should report denied to host");
        expect(!gate.isCaptureActive(), "Capture inactive after deny");
        // Duplicate delivery of same token is ignored.
        final MicSessionGate.PermissionDecision dup =
            gate.onPermissionResult(token, true, true, 5L, 1L, true);
        expect(dup == MicSessionGate.PermissionDecision.IGNORE_STALE,
            "Reused token must be ignored");
    }

    private static void testBackgroundStartEmitsSingleRejectionReceiptAndDeduplicates() {
        final MicSessionGate gate = new MicSessionGate();
        // Start active in foreground, then move to true background (onStop sends one receipt).
        gate.onHostSnapshot(true, 20L, 1L, true, false, 1L);
        gate.onCaptureStarted(20L, 1L, false);
        expect(gate.onTrueBackground(),
            "Active -> background must trigger single onStop stop notification");
        expect(!gate.isCaptureActive(), "Capture must be inactive in background");

        // Polling the same snapshot while still in background must NOT emit a duplicate receipt.
        final MicSessionGate.HostSyncResult sameSnap =
            gate.onHostSnapshot(true, 20L, 1L, true, false, 1L);
        expect(sameSnap.action == MicSessionGate.HostAction.NONE,
            "Unchanged snapshot in background must not send duplicate receipt");

        // Already in background & inactive: a new explicit host Start must emit REJECT_BACKGROUND_START.
        final MicSessionGate.HostSyncResult bgStart1 =
            gate.onHostSnapshot(true, 20L, 2L, true, false, 2L);
        expect(bgStart1.action == MicSessionGate.HostAction.REJECT_BACKGROUND_START,
            "New explicit host Start while already in background must emit rejection receipt");
        expect(!gate.isCaptureActive(), "Must not start capture in background");
        expect(!gate.isPermissionPending(), "Must not open permission prompt in background");

        // Polling the same rejected snapshot again must deduplicate to NONE.
        final MicSessionGate.HostSyncResult bgStart1Poll =
            gate.onHostSnapshot(true, 20L, 2L, true, false, 2L);
        expect(bgStart1Poll.action == MicSessionGate.HostAction.NONE,
            "Repeated poll of same background Start snapshot must return NONE");

        // Host receives StatusReport(flags=0), clears its UI, and user clicks Start again -> new seq/gen.
        final MicSessionGate.HostSyncResult bgStart2 =
            gate.onHostSnapshot(true, 20L, 3L, true, false, 3L);
        expect(bgStart2.action == MicSessionGate.HostAction.REJECT_BACKGROUND_START,
            "Subsequent new explicit host Start in background must emit rejection receipt again");

        // Host clears Start, user returns to foreground, then host sends a fresh Start -> normal start.
        gate.onHostSnapshot(true, 20L, 4L, false, false, 4L);
        expect(!gate.onForeground(true, 20L, 4L, false, false),
            "Returning to foreground while host is stopped must remain idle");
        final MicSessionGate.HostSyncResult fgStart =
            gate.onHostSnapshot(true, 20L, 5L, true, false, 5L);
        expect(fgStart.action == MicSessionGate.HostAction.START_OR_REQUEST_PERMISSION,
            "New host Start after returning to foreground must start/request permission normally");
    }

    private static void testStatusReportResetPreventsGhostRecordingOnForeground() {
        final MicSessionGate gate = new MicSessionGate();

        // Scenario 1: Active capture -> true background (onStop sends StatusReport(0),
        // which resets native mic_requested=false and increments requestGen/controlSeq
        // even though host does NOT echo Stop).
        gate.onHostSnapshot(true, 30L, 1L, true, false, 1L);
        gate.onCaptureStarted(30L, 1L, false);
        expect(gate.onTrueBackground(), "onStop should report active stop");

        // Next poll observes engine-side reset (micRequested=false, gen=2, seq=2):
        // must return NONE (no duplicate StatusReport(0)).
        final MicSessionGate.HostSyncResult afterBgReset =
            gate.onHostSnapshot(true, 30L, 2L, false, false, 2L);
        expect(afterBgReset.action == MicSessionGate.HostAction.NONE,
            "Engine-side StatusReport(0) reset must not emit a duplicate stop/reject");

        // Returning to foreground must NOT resume ghost recording.
        expect(!gate.onForeground(true, 30L, 2L, false, false),
            "Foreground after background StatusReport(0) reset must NOT ghost-record");
        expect(!gate.isCaptureActive(), "Capture must remain inactive on foreground return");

        // Scenario 2: Already in background, host clicks Start -> REJECT_BACKGROUND_START
        // sends StatusReport(0) -> engine resets micRequested=false (gen=4, seq=4).
        gate.onTrueBackground();
        final MicSessionGate.HostSyncResult bgReject =
            gate.onHostSnapshot(true, 30L, 3L, true, false, 3L);
        expect(bgReject.action == MicSessionGate.HostAction.REJECT_BACKGROUND_START,
            "Background Start must trigger single REJECT_BACKGROUND_START");
        final MicSessionGate.HostSyncResult afterRejectReset =
            gate.onHostSnapshot(true, 30L, 4L, false, false, 4L);
        expect(afterRejectReset.action == MicSessionGate.HostAction.NONE,
            "Poll after REJECT_BACKGROUND_START reset must return NONE");
        expect(!gate.onForeground(true, 30L, 4L, false, false),
            "Foreground after background rejection must NOT ghost-record");

        // Only a subsequent explicit host Start (gen=5, seq=5) resumes in foreground.
        final MicSessionGate.HostSyncResult freshStart =
            gate.onHostSnapshot(true, 30L, 5L, true, false, 5L);
        expect(freshStart.action == MicSessionGate.HostAction.START_OR_REQUEST_PERMISSION,
            "Fresh host Start after foreground return must start normally");
    }

    public static void main(String[] args) {
        testStartThenGrantStartsNormally();
        testStartStopGrantDoesNotStart();
        testStartDisconnectGrantDoesNotStart();
        testStartBackgroundGrantDoesNotStart();
        testRapidStartStopAndStaleCallbackIntoNewSession();
        testActiveCaptureBackgroundAndForegroundFlows();
        testPermissionDeniedReportsOnce();
        testBackgroundStartEmitsSingleRejectionReceiptAndDeduplicates();
        testStatusReportResetPreventsGhostRecordingOnForeground();
        System.out.println("MicSessionGateTest: ALL PASSED");
    }
}
