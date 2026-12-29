package dev.deskmate.client;

/**
 * Pure timeout helper for USB accessory permission prompts.
 * Kept free of Android framework imports so host JDK unit tests can verify it.
 */
final class UsbPermissionTimeoutPolicy {
    static final long DEFAULT_TIMEOUT_MS = 15_000L;

    private UsbPermissionTimeoutPolicy() {}

    /**
     * Returns true when an in-flight USB permission request has exceeded timeoutMs.
     * A non-positive requestedAtMs or a clock rewind safely reports not expired unless
     * timeoutMs is non-positive.
     */
    static boolean isExpired(long requestedAtMs, long nowMs, long timeoutMs) {
        if (requestedAtMs <= 0L) {
            return false;
        }
        if (timeoutMs <= 0L) {
            return true;
        }
        if (nowMs < requestedAtMs) {
            return false;
        }
        return (nowMs - requestedAtMs) >= timeoutMs;
    }

    static boolean shouldResetOnAttach(boolean hasPermission, boolean autoStartSuspended) {
        return !hasPermission && !autoStartSuspended;
    }
}
