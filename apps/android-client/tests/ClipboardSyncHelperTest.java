package dev.deskmate.client;

import java.nio.charset.StandardCharsets;

public final class ClipboardSyncHelperTest {
    private static int failures = 0;

    private static void check(boolean cond, String label) {
        if (!cond) {
            System.err.println("FAIL: " + label);
            failures += 1;
        }
    }

    public static void main(String[] args) {
        // 1. FNV-1a 32-bit vectors aligned with Rust deskmate-protocol golden/protocol tests (testdata/golden).
        check(ClipboardSyncHelper.fnv1a32Unsigned("") == 0x811C9DC5L,
            "FNV-1a empty string must equal 0x811C9DC5");
        check(ClipboardSyncHelper.fnv1a32Unsigned("Hi") == 0x67EB44BAL,
            "FNV-1a 'Hi' must equal 0x67EB44BA");

        // 2. Multi-byte CJK + 4-byte supplementary plane Emoji UTF-8 counting.
        {
            final String emojiSample = "你好👋🚀";
            final byte[] utf8 = ClipboardSyncHelper.encodeUtf8(emojiSample);
            // 2 CJK chars (6 bytes) + 2 emoji (8 bytes) = 14 UTF-8 bytes
            // (whereas String.length() is 2 + 4 = 6 UTF-16 code units).
            check(emojiSample.length() == 6, "UTF-16 code unit count sanity check");
            check(utf8.length == 14, "UTF-8 byte length must count CJK and 4-byte emoji accurately");
            check(ClipboardSyncHelper.isWithinLimit(utf8), "14 B sample must be within limit");
            check(ClipboardSyncHelper.fnv1a32Unsigned(emojiSample) ==
                ClipboardSyncHelper.fnv1a32Unsigned(utf8),
                "String and UTF-8 byte FNV-1a hashes must match");
        }

        // 3. Exact 64 KiB (65,536 B) boundary checks.
        {
            final String exact64k = "a".repeat(ClipboardSyncHelper.MAX_UTF8_BYTES);
            final String over64kAscii = "a".repeat(ClipboardSyncHelper.MAX_UTF8_BYTES + 1);
            // 21,846 * 3 bytes = 65,538 UTF-8 bytes even though String.length() < 65536.
            final String over64kCjk = "中".repeat(21846);
            final String exact64kCjk = "中".repeat(21845) + "a"; // 21845*3 + 1 = 65536

            final ClipboardSyncHelper guard = new ClipboardSyncHelper();
            check(guard.prepareLocalSend(null, 1000L).status == ClipboardSyncHelper.SendCheck.EMPTY,
                "null text must be EMPTY");
            check(guard.prepareLocalSend("", 1000L).status == ClipboardSyncHelper.SendCheck.EMPTY,
                "empty text must be EMPTY");
            check(guard.prepareLocalSend(exact64k, 1000L).status == ClipboardSyncHelper.SendCheck.OK,
                "exact 65536 ASCII bytes must be OK");
            check(guard.prepareLocalSend(exact64kCjk, 1000L).status == ClipboardSyncHelper.SendCheck.OK,
                "exact 65536 multi-byte UTF-8 bytes must be OK");
            check(guard.prepareLocalSend(over64kAscii, 1000L).status == ClipboardSyncHelper.SendCheck.TOO_LARGE,
                "65537 ASCII bytes must be TOO_LARGE");
            check(over64kCjk.length() < ClipboardSyncHelper.MAX_UTF8_BYTES,
                "CJK overflow test string has < 65536 UTF-16 chars");
            check(over64kCjk.getBytes(StandardCharsets.UTF_8).length == 65538,
                "CJK overflow test string has 65538 UTF-8 bytes");
            check(guard.prepareLocalSend(over64kCjk, 1000L).status == ClipboardSyncHelper.SendCheck.TOO_LARGE,
                "65538 CJK UTF-8 bytes must be TOO_LARGE");
        }

        // 4. 1500 ms echo suppression window and expiry.
        {
            final ClipboardSyncHelper guard = new ClipboardSyncHelper();
            final String remoteText = "DeskMate 剪贴板测试 📋";
            guard.recordRemoteReceived(remoteText, 10_000L);

            check(guard.prepareLocalSend(remoteText, 10_000L).status ==
                ClipboardSyncHelper.SendCheck.ECHO_SUPPRESSED,
                "same content at 0 ms must be suppressed");
            check(guard.prepareLocalSend(remoteText, 11_499L).status ==
                ClipboardSyncHelper.SendCheck.ECHO_SUPPRESSED,
                "same content at 1499 ms must still be suppressed");
            check(guard.prepareLocalSend("Different text", 10_500L).status ==
                ClipboardSyncHelper.SendCheck.OK,
                "different text inside window must be allowed");
            check(guard.prepareLocalSend(remoteText, 11_500L).status ==
                ClipboardSyncHelper.SendCheck.OK,
                "same content at 1500 ms boundary must be released");

            guard.recordRemoteReceived(remoteText, 20_000L);
            guard.reset();
            check(guard.prepareLocalSend(remoteText, 20_100L).status ==
                ClipboardSyncHelper.SendCheck.OK,
                "reset() must clear suppression immediately");
        }

        // 5. Local-sent -> remote-receive echo suppression (Touch Bar text snippet).
        {
            final ClipboardSyncHelper guard = new ClipboardSyncHelper();
            final String snippet = "git status -sb";
            guard.recordLocalSent(snippet, 30_000L);

            check(guard.shouldSuppressRemoteReceive(snippet, 30_000L),
                "remote echo of local sent snippet at 0 ms must be suppressed");
            check(guard.shouldSuppressRemoteReceive(snippet, 31_499L),
                "remote echo of local sent snippet at 1499 ms must still be suppressed");
            check(!guard.shouldSuppressRemoteReceive("other text", 30_500L),
                "different remote text inside window must not be suppressed");
            check(!guard.shouldSuppressRemoteReceive(snippet, 31_500L),
                "remote echo at 1500 ms boundary must be allowed");

            // Clock rollback clears suppression cleanly
            guard.recordLocalSent(snippet, 40_000L);
            check(!guard.shouldSuppressRemoteReceive(snippet, 39_999L),
                "clock rollback must not trap remote receive suppression");

            guard.recordLocalSent(snippet, 50_000L);
            guard.reset();
            check(!guard.shouldSuppressRemoteReceive(snippet, 50_100L),
                "reset() must clear local-sent echo guard");
        }

        if (failures != 0) {
            System.exit(1);
        }
        System.out.println("all Android ClipboardSyncHelper tests passed");
    }
}
