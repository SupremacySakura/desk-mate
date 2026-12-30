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

    private static void testLocalMutePreservedAcrossTransientReconfig() {
        final MicSessionGate gate = new MicSessionGate();
        // Start streaming and capture with remoteMuted = false.
        final MicSessionGate.HostSyncResult startRes =
            gate.onHostSnapshot(true, true, 1L, 1L, true, false, 1L);
        expect(startRes.action == MicSessionGate.HostAction.START_OR_REQUEST_PERMISSION,
            "Initial Start should request permission/start");
        expect(!startRes.effectiveMuted, "Initial effectiveMuted should be false");
        gate.onCaptureStarted(1L, 1L, startRes.effectiveMuted);

        // User mutes locally.
        gate.setLocalMuted(true);
        expect(gate.isLocalMuted(), "Local mute must be recorded");

        // Display reconfig: connected=true, streaming=false, micRequested=true, same (sessionGen, requestGen).
        final MicSessionGate.HostSyncResult reconfigStop =
            gate.onHostSnapshot(true, false, 1L, 1L, true, false, 1L);
        expect(reconfigStop.action == MicSessionGate.HostAction.STOP_AND_CLEAR,
            "Reconfig must pause active capture");
        expect(reconfigStop.localMuted, "Reconfig must preserve localMuted intent");
        expect(reconfigStop.effectiveMuted, "Reconfig effectiveMuted must stay true");
        expect(gate.isLocalMuted(), "Gate localMuted must stay true during reconfig");

        // Simulate MainActivity.stopLocalMicCapture(false) calling onCaptureStopped().
        gate.onCaptureStopped();
        expect(!gate.isCaptureActive(), "Capture should be paused during reconfig");
        expect(gate.isLocalMuted(), "onCaptureStopped during reconfig must preserve localMuted");

        // Repeated reconfig poll deduplicates to NONE and keeps mute intent.
        final MicSessionGate.HostSyncResult reconfigPoll =
            gate.onHostSnapshot(true, false, 1L, 1L, true, false, 2L);
        expect(reconfigPoll.action == MicSessionGate.HostAction.NONE,
            "Repeated reconfig poll must return NONE");
        expect(reconfigPoll.effectiveMuted, "Repeated reconfig poll must keep effectiveMuted=true");

        // Streaming resumes on the same (sessionGen, requestGen) with remoteMuted=false.
        final MicSessionGate.HostSyncResult resumed =
            gate.onHostSnapshot(true, true, 1L, 1L, true, false, 2L);
        expect(resumed.action == MicSessionGate.HostAction.START_OR_REQUEST_PERMISSION,
            "Resuming from reconfig must restart capture");
        expect(resumed.localMuted, "Resumed localMuted must stay true");
        expect(resumed.effectiveMuted, "Resumed initial/effective mute must be true");
        expect(gate.effectiveMuted(1L, 1L, false),
            "effectiveMuted helper must preserve local mute across reconfig");

        // Capture restarts with effectiveMuted (even if caller passed remoteMuted=false defensively).
        gate.onCaptureStarted(1L, 1L, resumed.effectiveMuted);
        expect(gate.isCaptureActive(), "Capture active after reconfig resume");
        expect(gate.isLocalMuted(), "localMuted must remain true after capture restarts");

        // Host sends an UPDATE_MUTE with remoteMuted=false: user local mute must NOT be wiped.
        final MicSessionGate.HostSyncResult hostUnmute =
            gate.onHostSnapshot(true, true, 1L, 1L, true, false, 3L);
        expect(hostUnmute.action == MicSessionGate.HostAction.UPDATE_MUTE,
            "Control seq change emits UPDATE_MUTE");
        expect(hostUnmute.localMuted, "User local mute must survive remote unmute snapshot");
        expect(hostUnmute.effectiveMuted, "effectiveMuted must remain true while user muted locally");
        expect(gate.isLocalMuted(), "Gate localMuted remains true");

        // User explicitly unmutes locally: now unmuted.
        gate.setLocalMuted(false);
        expect(!gate.isLocalMuted(), "Explicit user unmute must clear localMuted");
        expect(!gate.effectiveMuted(1L, 1L, false), "effectiveMuted becomes false after user unmute");
    }

    private static void testRemoteOnlyMuteClearedWhenHostUnmutesAfterReconfig() {
        final MicSessionGate gate = new MicSessionGate();
        final MicSessionGate.HostSyncResult startRes =
            gate.onHostSnapshot(true, true, 2L, 1L, true, true, 1L);
        expect(startRes.effectiveMuted, "Remote mute starts muted");
        gate.onCaptureStarted(2L, 1L, startRes.effectiveMuted);
        expect(gate.isLocalMuted(), "Effective capture mute is true");

        // Reconfig with remoteMuted still true, then resume with remoteMuted=false.
        gate.onHostSnapshot(true, false, 2L, 1L, true, true, 1L);
        gate.onCaptureStopped();
        final MicSessionGate.HostSyncResult resumed =
            gate.onHostSnapshot(true, true, 2L, 1L, true, false, 2L);
        expect(resumed.action == MicSessionGate.HostAction.START_OR_REQUEST_PERMISSION,
            "Resume restarts capture");
        expect(!resumed.localMuted, "User had not muted locally");
        expect(!resumed.effectiveMuted, "Host unmute takes effect when user did not mute locally");
    }

    private static void testTrueTeardownsClearLocalMute() {
        // 1. True disconnect (!connected) clears localMuted even if sessionGen/requestGen unchanged.
        final MicSessionGate g1 = new MicSessionGate();
        g1.onHostSnapshot(true, true, 1L, 1L, true, false, 1L);
        g1.onCaptureStarted(1L, 1L, false);
        g1.setLocalMuted(true);
        final MicSessionGate.HostSyncResult disc =
            g1.onHostSnapshot(false, false, 1L, 1L, true, false, 1L);
        expect(disc.action == MicSessionGate.HostAction.STOP_AND_CLEAR, "Disconnect stops capture");
        expect(!g1.isLocalMuted(), "Disconnect must clear localMuted");
        final MicSessionGate.HostSyncResult afterDisc =
            g1.onHostSnapshot(true, true, 1L, 1L, true, false, 2L);
        expect(!afterDisc.localMuted && !afterDisc.effectiveMuted,
            "Reconnect must not carry stale localMuted");

        // 2. Host Stop (!micRequested) during reconfig clears localMuted.
        final MicSessionGate g2 = new MicSessionGate();
        g2.onHostSnapshot(true, true, 1L, 1L, true, false, 1L);
        g2.onCaptureStarted(1L, 1L, false);
        g2.setLocalMuted(true);
        g2.onHostSnapshot(true, false, 1L, 1L, true, false, 1L);
        g2.onCaptureStopped();
        expect(g2.isLocalMuted(), "Preserved during reconfig");
        g2.onHostSnapshot(true, false, 1L, 2L, false, false, 2L);
        expect(!g2.isLocalMuted(), "Host Stop during reconfig must clear localMuted");
        final MicSessionGate.HostSyncResult afterStop =
            g2.onHostSnapshot(true, true, 1L, 3L, true, false, 3L);
        expect(!afterStop.localMuted && !afterStop.effectiveMuted,
            "New Start after Stop must not inherit localMuted");

        // 3. Bumped requestGen during reconfig clears localMuted.
        final MicSessionGate g3 = new MicSessionGate();
        g3.onHostSnapshot(true, true, 1L, 1L, true, false, 1L);
        g3.onCaptureStarted(1L, 1L, false);
        g3.setLocalMuted(true);
        g3.onHostSnapshot(true, false, 1L, 1L, true, false, 1L);
        g3.onCaptureStopped();
        g3.onHostSnapshot(true, false, 1L, 2L, true, false, 2L);
        expect(!g3.isLocalMuted(), "Bumped requestGen during reconfig must clear localMuted");
        final MicSessionGate.HostSyncResult afterReqBump =
            g3.onHostSnapshot(true, true, 1L, 2L, true, false, 2L);
        expect(!afterReqBump.localMuted && !afterReqBump.effectiveMuted,
            "Bumped requestGen must not inherit old localMuted");

        // 4. Bumped sessionGen clears localMuted.
        final MicSessionGate g4 = new MicSessionGate();
        g4.onHostSnapshot(true, true, 1L, 1L, true, false, 1L);
        g4.onCaptureStarted(1L, 1L, false);
        g4.setLocalMuted(true);
        final MicSessionGate.HostSyncResult newSession =
            g4.onHostSnapshot(true, true, 2L, 1L, true, false, 1L);
        expect(!newSession.localMuted && !newSession.effectiveMuted,
            "New sessionGen must clear localMuted");
        expect(!g4.isLocalMuted(), "Gate localMuted cleared on new sessionGen");

        // 5. Bumped requestGen directly while streaming clears localMuted.
        final MicSessionGate g5 = new MicSessionGate();
        g5.onHostSnapshot(true, true, 1L, 1L, true, false, 1L);
        g5.onCaptureStarted(1L, 1L, false);
        g5.setLocalMuted(true);
        final MicSessionGate.HostSyncResult reqBumpLive =
            g5.onHostSnapshot(true, true, 1L, 2L, true, false, 2L);
        expect(reqBumpLive.action == MicSessionGate.HostAction.START_OR_REQUEST_PERMISSION,
            "Live requestGen bump restarts request");
        expect(!reqBumpLive.localMuted && !reqBumpLive.effectiveMuted,
            "Live requestGen bump must clear localMuted");
    }

    private static void testBackgroundDuringReconfigPreservesUserLocalMute() {
        // Exact P0-01 regression sequence:
        // Streaming (localMuted=true) -> Reconfiguring (connected=true, streaming=false, same gen)
        // -> onCaptureStopped -> onTrueBackground (notifyHost==false, localMuted STILL true!)
        // -> onForeground (same gen, streaming=true, hostRequested=true, remoteMuted=false)
        // -> resume triggers with effectiveMuted==true && localMuted==true.
        final MicSessionGate gate = new MicSessionGate();
        final MicSessionGate.HostSyncResult startRes =
            gate.onHostSnapshot(true, true, 1L, 1L, true, false, 1L);
        expect(startRes.action == MicSessionGate.HostAction.START_OR_REQUEST_PERMISSION,
            "Initial Start requests permission/start");
        gate.onCaptureStarted(1L, 1L, startRes.effectiveMuted);
        gate.setLocalMuted(true);
        expect(gate.isLocalMuted(), "User local mute enabled");

        final MicSessionGate.HostSyncResult reconfigRes =
            gate.onHostSnapshot(true, false, 1L, 1L, true, false, 1L);
        expect(reconfigRes.action == MicSessionGate.HostAction.STOP_AND_CLEAR,
            "Reconfig pauses active capture");
        expect(reconfigRes.localMuted && reconfigRes.effectiveMuted,
            "Reconfig preserves local mute");
        gate.onCaptureStopped();
        expect(!gate.isCaptureActive(), "Capture stopped during reconfig");
        expect(gate.isLocalMuted(), "onCaptureStopped during reconfig preserves local mute");

        final boolean notifyHost = gate.onTrueBackground();
        expect(!notifyHost, "onTrueBackground during reconfig must return notifyHost=false");
        // MainActivity.onStop() calls stopLocalMicCapture(wasActive) -> onCaptureStopped() right after onTrueBackground().
        gate.onCaptureStopped();
        expect(gate.isLocalMuted(), "localMuted MUST remain true after onTrueBackground during reconfig");
        expect(gate.effectiveMuted(1L, 1L, false),
            "effectiveMuted MUST remain true while in background on same gen");

        // Case 1: Return to foreground once streaming resumes on same (sessionGen, requestGen).
        final boolean shouldResume = gate.onForeground(true, 1L, 1L, true, false);
        expect(shouldResume, "onForeground on same gen with hostRequested=true must resume");
        expect(gate.isLocalMuted(), "localMuted MUST stay true on foreground resume");
        expect(gate.effectiveMuted(1L, 1L, false),
            "initialMuted/effectiveMuted MUST stay true on foreground resume");

        // A follow-up snapshot (new seq before capture restarted) must also carry effectiveMuted=true.
        final MicSessionGate.HostSyncResult postFgSnap =
            gate.onHostSnapshot(true, true, 1L, 1L, true, false, 2L);
        expect(postFgSnap.action == MicSessionGate.HostAction.START_OR_REQUEST_PERMISSION,
            "Snapshot before capture restart requests start");
        expect(postFgSnap.localMuted && postFgSnap.effectiveMuted,
            "Snapshot before capture restart preserves local mute");

        gate.onCaptureStarted(1L, 1L, postFgSnap.effectiveMuted);
        expect(gate.isLocalMuted(), "Capture restarts locally muted");

        // Case 2: Background during reconfig -> return to foreground while STILL reconfiguring.
        gate.onHostSnapshot(true, false, 1L, 1L, true, false, 2L);
        gate.onCaptureStopped();
        expect(!gate.onTrueBackground(), "Second background during reconfig notifyHost=false");
        gate.onCaptureStopped();
        expect(gate.isLocalMuted(), "localMuted preserved on second background");
        expect(!gate.onForeground(true, false, 1L, 1L, true, false),
            "Returning while still reconfiguring does not start capture yet");
        expect(gate.isLocalMuted(), "localMuted preserved when returning while still reconfiguring");
        final MicSessionGate.HostSyncResult resumedAfterReconfig =
            gate.onHostSnapshot(true, true, 1L, 1L, true, false, 3L);
        expect(resumedAfterReconfig.action == MicSessionGate.HostAction.START_OR_REQUEST_PERMISSION,
            "Resuming streaming after still-reconfig foreground starts capture");
        expect(resumedAfterReconfig.localMuted && resumedAfterReconfig.effectiveMuted,
            "Resumed capture keeps local mute");

        // Case 3: Background during streaming (notifyHost=true) with localMuted=true, host keeps same gen.
        final MicSessionGate gBgLive = new MicSessionGate();
        gBgLive.onHostSnapshot(true, true, 5L, 1L, true, false, 1L);
        gBgLive.onCaptureStarted(5L, 1L, false);
        gBgLive.setLocalMuted(true);
        expect(gBgLive.onTrueBackground(), "Active background notifyHost=true");
        gBgLive.onCaptureStopped();
        expect(gBgLive.isLocalMuted(), "localMuted preserved while host request stays on same gen");
        // Background snapshot on same gen must NOT wipe local mute.
        final MicSessionGate.HostSyncResult bgSeqUpdate =
            gBgLive.onHostSnapshot(true, true, 5L, 1L, true, false, 2L);
        expect(bgSeqUpdate.action == MicSessionGate.HostAction.REJECT_BACKGROUND_START,
            "Background snapshot emits REJECT_BACKGROUND_START");
        expect(bgSeqUpdate.localMuted && bgSeqUpdate.effectiveMuted,
            "Background snapshot on same gen preserves user local mute");
        expect(gBgLive.onForeground(true, 5L, 1L, true, false), "Foreground resumes same gen");
        expect(gBgLive.isLocalMuted() && gBgLive.effectiveMuted(5L, 1L, false),
            "Foreground after live background keeps user local mute");

        // Case 4: Background -> onForeground with NEW requestGen clears localMuted.
        final MicSessionGate gNewReq = new MicSessionGate();
        gNewReq.onHostSnapshot(true, true, 6L, 1L, true, false, 1L);
        gNewReq.onCaptureStarted(6L, 1L, false);
        gNewReq.setLocalMuted(true);
        expect(gNewReq.onTrueBackground(), "Active capture background");
        gNewReq.onCaptureStopped();
        expect(gNewReq.isLocalMuted(), "localMuted preserved until gen changes");
        expect(gNewReq.onForeground(true, 6L, 2L, true, false),
            "Foreground with new requestGen resumes");
        expect(!gNewReq.isLocalMuted() && !gNewReq.effectiveMuted(6L, 2L, false),
            "Foreground with new requestGen MUST clear localMuted");
        expect(gNewReq.effectiveMuted(6L, 2L, true),
            "effectiveMuted reflects remoteMuted when localMuted was cleared");

        // Case 5: Streaming (localMuted=true) -> Reconfig -> Background -> Host Stop -> Foreground clears localMuted.
        final MicSessionGate gHostStop = new MicSessionGate();
        gHostStop.onHostSnapshot(true, true, 7L, 1L, true, false, 1L);
        gHostStop.onCaptureStarted(7L, 1L, false);
        gHostStop.setLocalMuted(true);
        gHostStop.onHostSnapshot(true, false, 7L, 1L, true, false, 1L);
        gHostStop.onCaptureStopped();
        expect(!gHostStop.onTrueBackground(), "Reconfig background notifyHost=false");
        gHostStop.onCaptureStopped();
        expect(gHostStop.isLocalMuted(), "Preserved before host Stop");
        expect(!gHostStop.onForeground(true, 7L, 2L, false, false),
            "Foreground after host Stop must not resume");
        expect(!gHostStop.isLocalMuted() && !gHostStop.effectiveMuted(7L, 2L, false),
            "Host Stop MUST clear localMuted");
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
        testLocalMutePreservedAcrossTransientReconfig();
        testRemoteOnlyMuteClearedWhenHostUnmutesAfterReconfig();
        testTrueTeardownsClearLocalMute();
        testBackgroundDuringReconfigPreservesUserLocalMute();
        System.out.println("MicSessionGateTest: ALL PASSED");
    }
}
