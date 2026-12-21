package dev.deskmate.client;

/**
 * Pure Java display render-dead watchdog aligned 1:1 with HarmonyOS
 * {@code DisplayRecoveryWatchdog.ets}. Zero Android SDK imports so it compiles
 * and runs on host JDK 17.
 */
final class DisplayRecoveryWatchdog {
    static final long DISPLAY_RENDER_DEAD_TIMEOUT_MS = 4000L;
    static final long DISPLAY_LOCAL_RECOVERY_GRACE_MS = 2500L;
    static final long DISPLAY_RECENT_ACTIVITY_WINDOW_MS = 1500L;

    static final class Sample {
        long nowMs;
        boolean isLanTransport;
        boolean isStreaming;
        boolean inForegroundWithSurface;
        int workMode;
        int fps;
        long framesReceived;
        long framesDroppedWaitingKeyframe;
        long framesSubmitted;
        long framesRendered;
        long lanUnrecoverable;
        long decoderRecoveries;
        boolean waitingForKeyframe;
    }

    private long lastRendered;
    private long lastReceived;
    private long lastSubmitted;
    private long lastWaitingDrops;
    private long lastUnrecoverable;
    private long prevSampleReceived;
    private long prevSampleSubmitted;
    private long prevSampleWaitingDrops;
    private long prevSampleUnrecoverable;
    private boolean hasPrevSample;
    private long lastInputActivityAtMs;
    private int lastWorkMode;
    private long lastDecoderRecoveries;
    private long lastRenderProgressAtMs;
    private long localRecoveryGraceUntilMs;
    private boolean localRecoveryGraceUsed;

    void reset() {
        reset(0L);
    }

    void reset(long nowMs) {
        lastRendered = 0L;
        lastReceived = 0L;
        lastSubmitted = 0L;
        lastWaitingDrops = 0L;
        lastUnrecoverable = 0L;
        prevSampleReceived = 0L;
        prevSampleSubmitted = 0L;
        prevSampleWaitingDrops = 0L;
        prevSampleUnrecoverable = 0L;
        hasPrevSample = false;
        lastInputActivityAtMs = 0L;
        lastWorkMode = 0;
        lastDecoderRecoveries = 0L;
        lastRenderProgressAtMs = nowMs;
        localRecoveryGraceUntilMs = 0L;
        localRecoveryGraceUsed = false;
    }

    long getLastRenderProgressAtMs() {
        return lastRenderProgressAtMs;
    }

    long getLastRenderedObserved() {
        return lastRendered;
    }

    boolean isInLocalRecoveryGrace(long nowMs) {
        return localRecoveryGraceUntilMs > 0L && nowMs < localRecoveryGraceUntilMs;
    }

    boolean evaluateRenderDead(Sample sample) {
        if (sample == null) {
            return false;
        }
        final boolean isVideoMode = sample.workMode != 2 && sample.workMode != 4;
        final boolean modeChanged = lastWorkMode != 0 && sample.workMode != lastWorkMode;
        lastWorkMode = sample.workMode;

        if (sample.decoderRecoveries > lastDecoderRecoveries) {
            lastDecoderRecoveries = sample.decoderRecoveries;
            if (sample.isStreaming && !localRecoveryGraceUsed) {
                localRecoveryGraceUsed = true;
                localRecoveryGraceUntilMs = sample.nowMs + DISPLAY_LOCAL_RECOVERY_GRACE_MS;
            }
        } else if (sample.decoderRecoveries < lastDecoderRecoveries) {
            lastDecoderRecoveries = sample.decoderRecoveries;
        }

        if (sample.framesRendered > 0L && sample.framesRendered != lastRendered) {
            syncProgress(sample, true);
            return false;
        }

        if (lastRenderProgressAtMs == 0L
                || !sample.inForegroundWithSurface
                || !sample.isStreaming
                || !isVideoMode
                || modeChanged) {
            syncProgress(sample, !sample.isStreaming);
            return false;
        }

        final long prevReceived = hasPrevSample ? prevSampleReceived : sample.framesReceived;
        final long prevSubmitted = hasPrevSample ? prevSampleSubmitted : sample.framesSubmitted;
        final long prevWaitingDrops = hasPrevSample
            ? prevSampleWaitingDrops : sample.framesDroppedWaitingKeyframe;
        final long prevUnrecoverable = hasPrevSample
            ? prevSampleUnrecoverable : sample.lanUnrecoverable;

        boolean stepReceivedDelta = false;
        boolean stepSubmittedDelta = false;
        boolean stepWaitingDropsDelta = false;
        boolean stepUnrecoverableDelta = false;
        boolean receivedRegressed = false;

        if (sample.framesReceived < prevReceived) {
            lastReceived = sample.framesReceived;
            receivedRegressed = true;
        } else if (sample.framesReceived > prevReceived) {
            stepReceivedDelta = true;
        }
        if (sample.framesSubmitted < prevSubmitted) {
            lastSubmitted = sample.framesSubmitted;
        } else if (sample.framesSubmitted > prevSubmitted) {
            stepSubmittedDelta = true;
        }
        if (sample.framesDroppedWaitingKeyframe < prevWaitingDrops) {
            lastWaitingDrops = sample.framesDroppedWaitingKeyframe;
        } else if (sample.framesDroppedWaitingKeyframe > prevWaitingDrops) {
            stepWaitingDropsDelta = true;
        }
        if (sample.lanUnrecoverable < prevUnrecoverable) {
            lastUnrecoverable = sample.lanUnrecoverable;
        } else if (sample.lanUnrecoverable > prevUnrecoverable) {
            stepUnrecoverableDelta = true;
        }

        prevSampleReceived = sample.framesReceived;
        prevSampleSubmitted = sample.framesSubmitted;
        prevSampleWaitingDrops = sample.framesDroppedWaitingKeyframe;
        prevSampleUnrecoverable = sample.lanUnrecoverable;
        hasPrevSample = true;

        final boolean hasStepActivity =
            stepReceivedDelta
                || (sample.isLanTransport
                    && (stepSubmittedDelta
                        || stepWaitingDropsDelta
                        || stepUnrecoverableDelta));
        if (hasStepActivity) {
            lastInputActivityAtMs = sample.nowMs;
        } else if (receivedRegressed) {
            lastInputActivityAtMs = 0L;
        }

        if (sample.framesReceived < lastReceived) {
            lastReceived = sample.framesReceived;
        }
        if (sample.framesSubmitted < lastSubmitted) {
            lastSubmitted = sample.framesSubmitted;
        }
        if (sample.framesDroppedWaitingKeyframe < lastWaitingDrops) {
            lastWaitingDrops = sample.framesDroppedWaitingKeyframe;
        }
        if (sample.lanUnrecoverable < lastUnrecoverable) {
            lastUnrecoverable = sample.lanUnrecoverable;
        }

        final boolean hasRecentActivity =
            lastInputActivityAtMs > 0L
                && sample.nowMs >= lastInputActivityAtMs
                && (sample.nowMs - lastInputActivityAtMs) <= DISPLAY_RECENT_ACTIVITY_WINDOW_MS;
        if (!hasRecentActivity) {
            lastRenderProgressAtMs = sample.nowMs;
            return false;
        }

        final boolean inLocalRecoveryGrace = isInLocalRecoveryGrace(sample.nowMs);
        return sample.fps == 0
            && !inLocalRecoveryGrace
            && (sample.nowMs - lastRenderProgressAtMs) >= DISPLAY_RENDER_DEAD_TIMEOUT_MS;
    }

    private void syncProgress(Sample sample, boolean clearGrace) {
        lastRendered = sample.framesRendered;
        lastReceived = sample.framesReceived;
        lastSubmitted = sample.framesSubmitted;
        lastWaitingDrops = sample.framesDroppedWaitingKeyframe;
        lastUnrecoverable = sample.lanUnrecoverable;
        prevSampleReceived = sample.framesReceived;
        prevSampleSubmitted = sample.framesSubmitted;
        prevSampleWaitingDrops = sample.framesDroppedWaitingKeyframe;
        prevSampleUnrecoverable = sample.lanUnrecoverable;
        hasPrevSample = true;
        lastInputActivityAtMs = 0L;
        lastRenderProgressAtMs = sample.nowMs;
        if (clearGrace) {
            localRecoveryGraceUntilMs = 0L;
            localRecoveryGraceUsed = false;
        }
    }
}
