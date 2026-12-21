package dev.deskmate.client;

/**
 * Pure Java display auto-reconnect quota policy aligned 1:1 with HarmonyOS
 * {@code DisplayAutoReconnectPolicy} in {@code DisplayRecoveryWatchdog.ets}.
 * Zero Android SDK imports so it compiles and runs on host JDK 17.
 */
final class DisplayAutoReconnectPolicy {
    static final int DISPLAY_MAX_AUTO_RECONNECT_ATTEMPTS = 1;
    static final long DISPLAY_HEALTHY_RESET_MIN_FRAMES = 30L;
    static final long DISPLAY_HEALTHY_RESET_MIN_DURATION_MS = 5000L;

    static final class Sample {
        long nowMs;
        boolean isStreaming;
        boolean inForegroundWithSurface;
        boolean reconnectPending;
        boolean renderDead;
        boolean renderActive;
        long framesRendered;
        long decoderRecoveries;
    }

    private int attempts;
    private boolean healthyActive;
    private long healthyStartAtMs;
    private long healthyStartRendered;
    private long healthyStartRecoveries;
    private long lastRenderedSeen;
    private long lastRecoveriesSeen;

    int getAttempts() {
        return attempts;
    }

    void resetForNewLinkOrManualReconnect() {
        attempts = 0;
        clearHealthyWindow();
    }

    void clearHealthyWindow() {
        healthyActive = false;
        healthyStartAtMs = 0L;
        healthyStartRendered = 0L;
        healthyStartRecoveries = 0L;
        lastRenderedSeen = 0L;
        lastRecoveriesSeen = 0L;
    }

    boolean canAutoReconnect(boolean enabled) {
        return enabled && attempts < DISPLAY_MAX_AUTO_RECONNECT_ATTEMPTS;
    }

    boolean consumeAutoReconnectAttempt(boolean enabled) {
        if (!canAutoReconnect(enabled)) {
            return false;
        }
        attempts += 1;
        clearHealthyWindow();
        return true;
    }

    boolean observeRenderSample(Sample sample) {
        if (sample == null) {
            return false;
        }
        if (attempts == 0) {
            clearHealthyWindow();
            lastRenderedSeen = sample.framesRendered;
            lastRecoveriesSeen = sample.decoderRecoveries;
            return false;
        }

        final boolean canCountHealthy =
            sample.isStreaming
                && sample.inForegroundWithSurface
                && !sample.reconnectPending
                && !sample.renderDead
                && sample.renderActive
                && sample.framesRendered > 0L;

        if (!canCountHealthy) {
            clearHealthyWindow();
            return false;
        }

        if (!healthyActive) {
            healthyActive = true;
            healthyStartAtMs = sample.nowMs;
            healthyStartRendered = sample.framesRendered;
            healthyStartRecoveries = sample.decoderRecoveries;
            lastRenderedSeen = sample.framesRendered;
            lastRecoveriesSeen = sample.decoderRecoveries;
            return false;
        }

        if (sample.framesRendered < lastRenderedSeen
                || sample.decoderRecoveries != healthyStartRecoveries
                || sample.decoderRecoveries < lastRecoveriesSeen
                || sample.nowMs < healthyStartAtMs) {
            healthyActive = true;
            healthyStartAtMs = sample.nowMs;
            healthyStartRendered = sample.framesRendered;
            healthyStartRecoveries = sample.decoderRecoveries;
            lastRenderedSeen = sample.framesRendered;
            lastRecoveriesSeen = sample.decoderRecoveries;
            return false;
        }

        lastRenderedSeen = sample.framesRendered;
        lastRecoveriesSeen = sample.decoderRecoveries;

        final long renderedDelta = sample.framesRendered - healthyStartRendered;
        final long healthyDurationMs = sample.nowMs - healthyStartAtMs;
        if (renderedDelta >= DISPLAY_HEALTHY_RESET_MIN_FRAMES
                && healthyDurationMs >= DISPLAY_HEALTHY_RESET_MIN_DURATION_MS) {
            attempts = 0;
            clearHealthyWindow();
            return true;
        }
        return false;
    }
}
