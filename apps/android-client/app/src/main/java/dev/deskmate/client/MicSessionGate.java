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
        final boolean localMuted;
        final boolean effectiveMuted;

        HostSyncResult(HostAction action, long sessionGen, long hostRequestGen, boolean remoteMuted) {
            this(action, sessionGen, hostRequestGen, remoteMuted, false, remoteMuted);
        }

        HostSyncResult(
                HostAction action,
                long sessionGen,
                long hostRequestGen,
                boolean remoteMuted,
                boolean localMuted,
                boolean effectiveMuted) {
            this.action = action;
            this.sessionGen = sessionGen;
            this.hostRequestGen = hostRequestGen;
            this.remoteMuted = remoteMuted;
            this.localMuted = localMuted;
            this.effectiveMuted = effectiveMuted;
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
    private boolean userLocalMuted;
    private long userLocalMutedSessionGen;
    private long userLocalMutedHostRequestGen;
    private boolean reconfigPaused;

    private boolean permissionPending;
    private long pendingPermissionLocalGen;

    synchronized HostSyncResult onHostSnapshot(
            boolean streaming,
            long liveSessionGen,
            long liveHostRequestGen,
            boolean liveHostRequested,
            boolean liveRemoteMuted,
            long controlSeq) {
        return onHostSnapshot(
            streaming, streaming, liveSessionGen, liveHostRequestGen,
            liveHostRequested, liveRemoteMuted, controlSeq);
    }

    synchronized HostSyncResult onHostSnapshot(
            boolean connected,
            boolean streaming,
            long liveSessionGen,
            long liveHostRequestGen,
            boolean liveHostRequested,
            boolean liveRemoteMuted,
            long controlSeq) {
        if (!connected || !streaming || liveSessionGen <= 0L) {
            final boolean isTransientReconfig = connected
                && liveSessionGen > 0L
                && liveHostRequested
                && sessionGen > 0L
                && liveSessionGen == sessionGen
                && liveHostRequestGen == hostRequestGen
                && hostRequested;
            final boolean shouldStop = captureActive || permissionPending
                || (!isTransientReconfig && hostRequested);
            invalidatePendingAndBumpLocalGen();
            sessionStreaming = false;
            captureActive = false;
            activeSessionGen = 0L;
            activeHostRequestGen = 0L;
            if (isTransientReconfig) {
                final boolean preservedUserMute = isUserLocalMutedFor(sessionGen, hostRequestGen);
                final boolean effectiveMuted = preservedUserMute || liveRemoteMuted;
                reconfigPaused = true;
                hostRemoteMuted = liveRemoteMuted;
                localMuted = preservedUserMute;
                lastControlSeq = controlSeq;
                return new HostSyncResult(
                    shouldStop ? HostAction.STOP_AND_CLEAR : HostAction.NONE,
                    sessionGen, hostRequestGen, liveRemoteMuted, preservedUserMute, effectiveMuted);
            }
            reconfigPaused = false;
            sessionGen = 0L;
            hostRequestGen = 0L;
            hostRequested = false;
            hostRemoteMuted = false;
            lastControlSeq = controlSeq;
            clearUserLocalMute();
            return new HostSyncResult(
                shouldStop ? HostAction.STOP_AND_CLEAR : HostAction.NONE,
                0L, 0L, false, false, false);
        }

        final boolean wasStreaming = sessionStreaming;
        final boolean wasReconfigPaused = reconfigPaused;
        reconfigPaused = false;
        final boolean sessionChanged = (sessionGen != liveSessionGen);
        if (sessionChanged) {
            invalidatePendingAndBumpLocalGen();
            sessionGen = liveSessionGen;
            sessionStreaming = true;
            lastControlSeq = 0L;
            hostRequestGen = 0L;
            hostRequested = false;
            hostRemoteMuted = false;
            clearUserLocalMute();
            if (captureActive) {
                captureActive = false;
                activeSessionGen = 0L;
                activeHostRequestGen = 0L;
                if (!liveHostRequested) {
                    lastControlSeq = controlSeq;
                    hostRequestGen = liveHostRequestGen;
                    return new HostSyncResult(HostAction.STOP_AND_CLEAR, liveSessionGen, liveHostRequestGen, false);
                }
            }
        } else {
            sessionStreaming = true;
        }

        final boolean requestChanged = (liveHostRequestGen != hostRequestGen);
        final boolean stateChanged = sessionChanged
            || ((!wasStreaming || wasReconfigPaused) && liveHostRequested)
            || controlSeq != lastControlSeq
            || requestChanged
            || liveHostRequested != hostRequested
            || liveRemoteMuted != hostRemoteMuted;
        if (!stateChanged) {
            final boolean preservedUserMute = isUserLocalMutedFor(sessionGen, hostRequestGen);
            return new HostSyncResult(
                HostAction.NONE, sessionGen, hostRequestGen, hostRemoteMuted,
                preservedUserMute, preservedUserMute || hostRemoteMuted);
        }

        lastControlSeq = controlSeq;
        hostRequestGen = liveHostRequestGen;
        hostRequested = liveHostRequested;
        hostRemoteMuted = liveRemoteMuted;

        if (requestChanged) {
            clearUserLocalMute();
        }

        if (!liveHostRequested) {
            final boolean shouldStop = captureActive || permissionPending;
            invalidatePendingAndBumpLocalGen();
            captureActive = false;
            activeSessionGen = 0L;
            activeHostRequestGen = 0L;
            clearUserLocalMute();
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
            final boolean preservedUserMute = isUserLocalMutedFor(sessionGen, hostRequestGen);
            if (!preservedUserMute) {
                clearUserLocalMute();
            } else {
                localMuted = true;
            }
            return new HostSyncResult(
                shouldStop ? HostAction.STOP_AND_CLEAR : HostAction.REJECT_BACKGROUND_START,
                sessionGen, hostRequestGen, liveRemoteMuted,
                preservedUserMute, preservedUserMute || liveRemoteMuted);
        }

        final boolean preservedUserMute = isUserLocalMutedFor(sessionGen, hostRequestGen);
        final boolean effectiveMuted = preservedUserMute || liveRemoteMuted;
        if (captureActive
                && activeSessionGen == sessionGen
                && activeHostRequestGen == hostRequestGen) {
            localMuted = effectiveMuted;
            return new HostSyncResult(
                HostAction.UPDATE_MUTE, sessionGen, hostRequestGen,
                liveRemoteMuted, preservedUserMute, effectiveMuted);
        }

        invalidatePendingAndBumpLocalGen();
        localMuted = preservedUserMute;
        return new HostSyncResult(
            HostAction.START_OR_REQUEST_PERMISSION, sessionGen, hostRequestGen,
            liveRemoteMuted, preservedUserMute, effectiveMuted);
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
            reconfigPaused = false;
            captureActive = false;
            activeSessionGen = 0L;
            activeHostRequestGen = 0L;
            clearUserLocalMute();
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
        reconfigPaused = false;
        captureActive = true;
        activeSessionGen = startedSessionGen;
        activeHostRequestGen = startedHostRequestGen;
        final boolean preservedUserMute = isUserLocalMutedFor(startedSessionGen, startedHostRequestGen);
        if (!preservedUserMute) {
            clearUserLocalMute();
        }
        localMuted = muted || preservedUserMute;
        permissionPending = false;
        pendingPermissionLocalGen = 0L;
    }

    synchronized void onCaptureStopped() {
        captureActive = false;
        activeSessionGen = 0L;
        activeHostRequestGen = 0L;
        if (!hasPreservedUserLocalMute()) {
            clearUserLocalMute();
        }
    }

    synchronized boolean onTrueBackground() {
        inForeground = false;
        reconfigPaused = false;
        final boolean shouldStop = captureActive || permissionPending;
        invalidatePendingAndBumpLocalGen();
        captureActive = false;
        activeSessionGen = 0L;
        activeHostRequestGen = 0L;
        if (!hasPreservedUserLocalMute()) {
            clearUserLocalMute();
        }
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
        return onForeground(
            liveStreaming, liveStreaming, liveSessionGen,
            liveHostRequestGen, liveHostRequested, liveRemoteMuted);
    }

    synchronized boolean onForeground(
            boolean connected,
            boolean liveStreaming,
            long liveSessionGen,
            long liveHostRequestGen,
            boolean liveHostRequested,
            boolean liveRemoteMuted) {
        inForeground = true;
        if (!connected || !liveStreaming || liveSessionGen <= 0L) {
            final boolean isTransientReconfig = connected
                && liveSessionGen > 0L
                && liveHostRequested
                && sessionGen > 0L
                && liveSessionGen == sessionGen
                && liveHostRequestGen == hostRequestGen
                && hostRequested;
            sessionStreaming = false;
            invalidatePendingAndBumpLocalGen();
            if (isTransientReconfig) {
                reconfigPaused = true;
                hostRemoteMuted = liveRemoteMuted;
                localMuted = isUserLocalMutedFor(sessionGen, hostRequestGen);
                return false;
            }
            reconfigPaused = false;
            sessionGen = 0L;
            hostRequestGen = 0L;
            hostRequested = false;
            hostRemoteMuted = false;
            clearUserLocalMute();
            return false;
        }
        reconfigPaused = false;
        if (sessionGen != liveSessionGen || hostRequestGen != liveHostRequestGen || !liveHostRequested) {
            clearUserLocalMute();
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
        localMuted = isUserLocalMutedFor(sessionGen, hostRequestGen);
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
        reconfigPaused = false;
        sessionStreaming = false;
        sessionGen = 0L;
        hostRequestGen = 0L;
        hostRequested = false;
        hostRemoteMuted = false;
        lastControlSeq = 0L;
        captureActive = false;
        activeSessionGen = 0L;
        activeHostRequestGen = 0L;
        clearUserLocalMute();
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

    synchronized boolean effectiveMuted(long targetSessionGen, long targetHostRequestGen, boolean remoteMuted) {
        return remoteMuted || isUserLocalMutedFor(targetSessionGen, targetHostRequestGen);
    }

    synchronized void setLocalMuted(boolean muted) {
        if (captureActive) {
            localMuted = muted;
            if (muted) {
                userLocalMuted = true;
                userLocalMutedSessionGen = activeSessionGen;
                userLocalMutedHostRequestGen = activeHostRequestGen;
            } else {
                userLocalMuted = false;
                userLocalMutedSessionGen = 0L;
                userLocalMutedHostRequestGen = 0L;
            }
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

    private boolean isUserLocalMutedFor(long targetSessionGen, long targetHostRequestGen) {
        return userLocalMuted
            && targetSessionGen > 0L
            && userLocalMutedSessionGen == targetSessionGen
            && userLocalMutedHostRequestGen == targetHostRequestGen;
    }

    private boolean hasPreservedUserLocalMute() {
        return hostRequested && isUserLocalMutedFor(sessionGen, hostRequestGen);
    }

    private void clearUserLocalMute() {
        localMuted = false;
        userLocalMuted = false;
        userLocalMutedSessionGen = 0L;
        userLocalMutedHostRequestGen = 0L;
    }

    private void invalidatePendingAndBumpLocalGen() {
        permissionPending = false;
        pendingPermissionLocalGen = 0L;
        localRequestGen += 1L;
    }
}
