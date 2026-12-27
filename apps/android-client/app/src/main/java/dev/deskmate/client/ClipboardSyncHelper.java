package dev.deskmate.client;

import java.nio.charset.StandardCharsets;

/**
 * Pure-Java helper for DeskMate USB clipboard synchronization:
 * - UTF-8 byte encoding and 64 KiB (65,536 B) payload limit checks
 * - FNV-1a 32-bit hashing aligned with rust/crates/deskmate-protocol/src/protocol.rs
 * - 1,500 ms echo suppression guard to prevent host<->device feedback loops
 */
final class ClipboardSyncHelper {
    static final int MAX_UTF8_BYTES = 65536;
    static final long ECHO_SUPPRESSION_WINDOW_MS = 1500L;

    static final int STATUS_QUEUED = 0;
    static final int STATUS_TOO_LARGE = 1;
    static final int STATUS_NOT_NEGOTIATED = 2;
    static final int STATUS_EMPTY = 3;
    static final int STATUS_INVALID_UTF8 = 4;

    enum SendCheck {
        OK,
        EMPTY,
        TOO_LARGE,
        ECHO_SUPPRESSED
    }

    static final class PreparedSend {
        final SendCheck status;
        final byte[] utf8Bytes;

        PreparedSend(SendCheck status, byte[] utf8Bytes) {
            this.status = status;
            this.utf8Bytes = utf8Bytes;
        }
    }

    private int lastRemoteHash32;
    private long lastRemoteAtMs;
    private boolean hasRemoteRecord;
    private int lastLocalHash32;
    private long lastLocalAtMs;
    private boolean hasLocalRecord;

    static byte[] encodeUtf8(String text) {
        if (text == null || text.isEmpty()) {
            return new byte[0];
        }
        return text.getBytes(StandardCharsets.UTF_8);
    }

    static int fnv1a32(byte[] utf8Bytes) {
        int hash = 0x811C9DC5;
        if (utf8Bytes == null) {
            return hash;
        }
        for (byte b : utf8Bytes) {
            hash ^= (b & 0xFF);
            hash *= 0x01000193;
        }
        return hash;
    }

    static long fnv1a32Unsigned(byte[] utf8Bytes) {
        return Integer.toUnsignedLong(fnv1a32(utf8Bytes));
    }

    static long fnv1a32Unsigned(String text) {
        return fnv1a32Unsigned(encodeUtf8(text));
    }

    static boolean isWithinLimit(byte[] utf8Bytes) {
        return utf8Bytes != null && utf8Bytes.length > 0 && utf8Bytes.length <= MAX_UTF8_BYTES;
    }

    synchronized void reset() {
        lastRemoteHash32 = 0;
        lastRemoteAtMs = 0L;
        hasRemoteRecord = false;
        lastLocalHash32 = 0;
        lastLocalAtMs = 0L;
        hasLocalRecord = false;
    }

    synchronized void recordRemoteReceived(byte[] utf8Bytes, long nowMs) {
        lastRemoteHash32 = fnv1a32(utf8Bytes);
        lastRemoteAtMs = nowMs;
        hasRemoteRecord = true;
    }

    synchronized void recordRemoteReceived(String text, long nowMs) {
        recordRemoteReceived(encodeUtf8(text), nowMs);
    }

    synchronized void recordLocalSent(byte[] utf8Bytes, long nowMs) {
        lastLocalHash32 = fnv1a32(utf8Bytes);
        lastLocalAtMs = nowMs;
        hasLocalRecord = true;
    }

    synchronized void recordLocalSent(String text, long nowMs) {
        recordLocalSent(encodeUtf8(text), nowMs);
    }

    synchronized boolean shouldSuppressLocalSend(byte[] utf8Bytes, long nowMs) {
        if (!hasRemoteRecord) {
            return false;
        }
        if (nowMs < lastRemoteAtMs || (nowMs - lastRemoteAtMs) >= ECHO_SUPPRESSION_WINDOW_MS) {
            lastRemoteHash32 = 0;
            lastRemoteAtMs = 0L;
            hasRemoteRecord = false;
            return false;
        }
        return fnv1a32(utf8Bytes) == lastRemoteHash32;
    }

    synchronized boolean shouldSuppressLocalSend(String text, long nowMs) {
        return shouldSuppressLocalSend(encodeUtf8(text), nowMs);
    }

    synchronized boolean shouldSuppressRemoteReceive(byte[] utf8Bytes, long nowMs) {
        if (!hasLocalRecord) {
            return false;
        }
        if (nowMs < lastLocalAtMs || (nowMs - lastLocalAtMs) >= ECHO_SUPPRESSION_WINDOW_MS) {
            lastLocalHash32 = 0;
            lastLocalAtMs = 0L;
            hasLocalRecord = false;
            return false;
        }
        return fnv1a32(utf8Bytes) == lastLocalHash32;
    }

    synchronized boolean shouldSuppressRemoteReceive(String text, long nowMs) {
        return shouldSuppressRemoteReceive(encodeUtf8(text), nowMs);
    }

    synchronized PreparedSend prepareLocalSend(String text, long nowMs) {
        final byte[] utf8 = encodeUtf8(text);
        if (utf8.length == 0) {
            return new PreparedSend(SendCheck.EMPTY, utf8);
        }
        if (utf8.length > MAX_UTF8_BYTES) {
            return new PreparedSend(SendCheck.TOO_LARGE, utf8);
        }
        if (shouldSuppressLocalSend(utf8, nowMs)) {
            return new PreparedSend(SendCheck.ECHO_SUPPRESSED, utf8);
        }
        return new PreparedSend(SendCheck.OK, utf8);
    }
}
