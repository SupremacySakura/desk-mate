package dev.deskmate.client;

/**
 * Pure-Java state gate guarding Android microphone permission callbacks,
 * host Start/Stop control races, session switches, and true-background stops.
 *
 * <p>All generation counters are strictly internal (no wire protocol changes).
 * Android permission dialogs trigger {@code onPause}/{@code onResume} without
 * calling {@code onStop}, so only true background ({@code onStop} when not
 * changing configurations) invalidates active capture and pending grants.</p>
 */
final class MicSessionGate {

    enum HostAction {
        NONE,
        START_OR_REQUEST_PERMISSION,
        UPDATE_MUTE,
        STOP_AND_CLEAR,
        REJECT_BACKGROUND_START
    }

    enum PermissionDecision {
        START_CAPTURE,
        REPORT_DENIED,
        IGNORE_STALE
    }

    static final class PermissionToken {
        final long localGen;
        final long sessionGen;
        final long hostRequestGen;

        PermissionToken(long localGen, long sessionGen, long hostRequestGen) {
            this.localGen = localGen;
            this.sessionGen = sessionGen;
            this.hostRequestGen = hostRequestGen;
        }
    }

    static final class HostSyncResult {
        final HostAction action;
        final long sessionGen;
        final long hostRequestGen;
        final boolean remoteMuted;

        HostSyncResult(HostAction action, long sessionGen, long hostRequestGen, boolean remoteMuted) {
            this.action = action;
            this.sessionGen = sessionGen;
            this.hostRequestGen = hostRequestGen;
            this.remoteMuted = remoteMuted;
        }
    }

    private boolean inForeground = true;
    private boolean sessionStreaming;
    private long sessionGen;
    private long hostRequestGen;
    private boolean hostRequested;
    private boolean hostRemoteMuted;
    private long lastControlSeq;

    private long localRequestGen;
    private boolean captureActive;
    private long activeSessionGen;
    private long activeHostRequestGen;
    private boolean localMuted;

    private boolean permissionPending;
    private long pendingPermissionLocalGen;

    synchronized HostSyncResult onHostSnapshot(
            boolean streaming,
            long liveSessionGen,
            long liveHostRequestGen,
            boolean liveHostRequested,
            boolean liveRemoteMuted,
            long controlSeq) {
        if (!streaming || liveSessionGen <= 0L) {
            final boolean shouldStop = captureActive || permissionPending || hostRequested;
            invalidatePendingAndBumpLocalGen();
            sessionStreaming = false;
            sessionGen = 0L;
            hostRequestGen = 0L;
            hostRequested = false;
            hostRemoteMuted = false;
            lastControlSeq = controlSeq;
            captureActive = false;
            activeSessionGen = 0L;
            activeHostRequestGen = 0L;
            localMuted = false;
            return new HostSyncResult(
                shouldStop ? HostAction.STOP_AND_CLEAR : HostAction.NONE,
                0L, 0L, false);
        }

        final boolean sessionChanged = (sessionGen != liveSessionGen);
        if (sessionChanged) {
            invalidatePendingAndBumpLocalGen();
            sessionGen = liveSessionGen;
            sessionStreaming = true;
            lastControlSeq = 0L;
            hostRequestGen = 0L;
            hostRequested = false;
            hostRemoteMuted = false;
            if (captureActive) {
                captureActive = false;
                activeSessionGen = 0L;
                activeHostRequestGen = 0L;
                localMuted = false;
                if (!liveHostRequested) {
                    lastControlSeq = controlSeq;
                    hostRequestGen = liveHostRequestGen;
                    return new HostSyncResult(HostAction.STOP_AND_CLEAR, liveSessionGen, liveHostRequestGen, false);
                }
            }
        } else {
            sessionStreaming = true;
        }

        final boolean stateChanged = sessionChanged
            || controlSeq != lastControlSeq
            || liveHostRequestGen != hostRequestGen
            || liveHostRequested != hostRequested
            || liveRemoteMuted != hostRemoteMuted;
        if (!stateChanged) {
            return new HostSyncResult(HostAction.NONE, sessionGen, hostRequestGen, hostRemoteMuted);
        }

        lastControlSeq = controlSeq;
        hostRequestGen = liveHostRequestGen;
        hostRequested = liveHostRequested;
        hostRemoteMuted = liveRemoteMuted;

        if (!liveHostRequested) {
            final boolean shouldStop = captureActive || permissionPending;
            invalidatePendingAndBumpLocalGen();
            captureActive = false;
            activeSessionGen = 0L;
            activeHostRequestGen = 0L;
            localMuted = false;
            return new HostSyncResult(
                shouldStop ? HostAction.STOP_AND_CLEAR : HostAction.NONE,
                sessionGen, hostRequestGen, false);
        }

        // Host requests Start. Never capture or prompt while in true background.
        // When already in background and locally inactive, emit one rejection receipt
        // per new host Start (deduplicated by stateChanged / controlSeq).
        if (!inForeground) {
            final boolean shouldStop = captureActive || permissionPending;
            invalidatePendingAndBumpLocalGen();
            captureActive = false;
            activeSessionGen = 0L;
            activeHostRequestGen = 0L;
            localMuted = false;
            return new HostSyncResult(
                shouldStop ? HostAction.STOP_AND_CLEAR : HostAction.REJECT_BACKGROUND_START,
                sessionGen, hostRequestGen, liveRemoteMuted);
        }

        if (captureActive
                && activeSessionGen == sessionGen
                && activeHostRequestGen == hostRequestGen) {
            localMuted = liveRemoteMuted;
            return new HostSyncResult(
                HostAction.UPDATE_MUTE, sessionGen, hostRequestGen, liveRemoteMuted);
        }

        invalidatePendingAndBumpLocalGen();
        return new HostSyncResult(
            HostAction.START_OR_REQUEST_PERMISSION, sessionGen, hostRequestGen, liveRemoteMuted);
    }

    synchronized PermissionToken beginPermissionRequest() {
        if (!inForeground || !sessionStreaming || !hostRequested || sessionGen <= 0L) {
            return null;
        }
        if (permissionPending && pendingPermissionLocalGen == localRequestGen) {
            return null;
        }
        permissionPending = true;
        pendingPermissionLocalGen = localRequestGen;
        return new PermissionToken(localRequestGen, sessionGen, hostRequestGen);
    }

    synchronized PermissionDecision onPermissionResult(
            PermissionToken token,
            boolean granted,
            boolean liveStreaming,
            long liveSessionGen,
            long liveHostRequestGen,
            boolean liveHostRequested) {
        if (token != null && permissionPending && token.localGen == pendingPermissionLocalGen) {
            permissionPending = false;
            pendingPermissionLocalGen = 0L;
        }
        final boolean valid = token != null
            && inForeground
            && sessionStreaming
            && hostRequested
            && liveStreaming
            && liveHostRequested
            && token.localGen == localRequestGen
            && token.sessionGen > 0L
            && token.sessionGen == sessionGen
            && token.sessionGen == liveSessionGen
            && token.hostRequestGen == hostRequestGen
            && token.hostRequestGen == liveHostRequestGen;
        if (!valid) {
            return PermissionDecision.IGNORE_STALE;
        }
        if (!granted) {
            invalidatePendingAndBumpLocalGen();
            captureActive = false;
            activeSessionGen = 0L;
            activeHostRequestGen = 0L;
            localMuted = false;
            return PermissionDecision.REPORT_DENIED;
        }
        return PermissionDecision.START_CAPTURE;
    }

    synchronized boolean canStartCaptureNow(
            boolean liveStreaming,
            long expectedSessionGen,
            long expectedHostRequestGen,
            boolean liveHostRequested) {
        return inForeground
            && sessionStreaming
            && hostRequested
            && liveStreaming
            && liveHostRequested
            && expectedSessionGen > 0L
            && expectedSessionGen == sessionGen
            && expectedHostRequestGen == hostRequestGen;
    }

    synchronized void onCaptureStarted(long startedSessionGen, long startedHostRequestGen, boolean muted) {
        captureActive = true;
        activeSessionGen = startedSessionGen;
        activeHostRequestGen = startedHostRequestGen;
        localMuted = muted;
        permissionPending = false;
        pendingPermissionLocalGen = 0L;
    }

    synchronized void onCaptureStopped() {
        captureActive = false;
        activeSessionGen = 0L;
        activeHostRequestGen = 0L;
        localMuted = false;
    }

    synchronized boolean onTrueBackground() {
        inForeground = false;
        final boolean shouldStop = captureActive || permissionPending;
        invalidatePendingAndBumpLocalGen();
        captureActive = false;
        activeSessionGen = 0L;
        activeHostRequestGen = 0L;
        localMuted = false;
        return shouldStop;
    }

    /**
     * Called on {@code Activity.onStart()}. Never reuses a stale pre-background
     * permission callback; if the same active host session still holds Start,
     * mints a fresh generation and returns {@code true} so the caller re-runs
     * full permission + session + lifecycle checks.
     */
    synchronized boolean onForeground(
            boolean liveStreaming,
            long liveSessionGen,
            long liveHostRequestGen,
            boolean liveHostRequested,
            boolean liveRemoteMuted) {
        inForeground = true;
        if (!liveStreaming || liveSessionGen <= 0L) {
            sessionStreaming = false;
            sessionGen = 0L;
            hostRequestGen = 0L;
            hostRequested = false;
            hostRemoteMuted = false;
            invalidatePendingAndBumpLocalGen();
            return false;
        }
        sessionStreaming = true;
        sessionGen = liveSessionGen;
        hostRequestGen = liveHostRequestGen;
        hostRequested = liveHostRequested;
        hostRemoteMuted = liveRemoteMuted;
        if (!liveHostRequested) {
            invalidatePendingAndBumpLocalGen();
            return false;
        }
        if (captureActive
                && activeSessionGen == liveSessionGen
                && activeHostRequestGen == liveHostRequestGen) {
            return false;
        }
        invalidatePendingAndBumpLocalGen();
        return true;
    }

    /**
     * Permission dialogs and transient overlays invoke onPause/onResume without
     * onStop; keep foreground status and pending permission tokens intact.
     */
    synchronized void onTransientPause() {
        // Intentionally does NOT invalidate inForeground or pendingPermissionLocalGen.
    }

    synchronized void onWorkModeChanged() {
        // Switching Extended/Mirror/Keyboard/DrawingTablet must NOT stop mic capture.
    }

    synchronized boolean onDisconnectOrStopService() {
        final boolean shouldStop = captureActive || permissionPending || hostRequested;
        invalidatePendingAndBumpLocalGen();
        sessionStreaming = false;
        sessionGen = 0L;
        hostRequestGen = 0L;
        hostRequested = false;
        hostRemoteMuted = false;
        lastControlSeq = 0L;
        captureActive = false;
        activeSessionGen = 0L;
        activeHostRequestGen = 0L;
        localMuted = false;
        return shouldStop;
    }

    synchronized boolean isInForeground() {
        return inForeground;
    }

    synchronized boolean isCaptureActive() {
        return captureActive;
    }

    synchronized boolean isLocalMuted() {
        return localMuted;
    }

    synchronized void setLocalMuted(boolean muted) {
        if (captureActive) {
            localMuted = muted;
        }
    }

    synchronized boolean isPermissionPending() {
        return permissionPending;
    }

    synchronized long getSessionGen() {
        return sessionGen;
    }

    synchronized long getHostRequestGen() {
        return hostRequestGen;
    }

    synchronized long getLocalRequestGen() {
        return localRequestGen;
    }

    private void invalidatePendingAndBumpLocalGen() {
        permissionPending = false;
        pendingPermissionLocalGen = 0L;
        localRequestGen += 1L;
    }
}
