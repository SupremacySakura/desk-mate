package dev.deskmate.client;

public final class HdrDisplayPolicyTest {
    private static int failures = 0;

    private static void check(boolean condition, String message) {
        if (!condition) {
            System.err.println("FAIL: " + message);
            failures++;
        }
    }

    public static void main(String[] args) {
        testNormalizationAndLabels();
        testEffectiveDynamicRangeClamping();
        testWindowColorModeSelection();
        testOptionEnablementAndHints();
        testCodecBitDepthFormatting();

        if (failures > 0) {
            System.err.println("HdrDisplayPolicyTest failed with " + failures + " failure(s).");
            System.exit(1);
        }
        System.out.println("HdrDisplayPolicyTest passed.");
    }

    private static void testNormalizationAndLabels() {
        check(HdrDisplayPolicy.normalizeDynamicRangeMode(-1) == 0, "negative normalizes to 0");
        check(HdrDisplayPolicy.normalizeDynamicRangeMode(0) == 0, "0 stays 0");
        check(HdrDisplayPolicy.normalizeDynamicRangeMode(1) == 1, "1 stays 1");
        check(HdrDisplayPolicy.normalizeDynamicRangeMode(2) == 2, "2 stays 2");
        check(HdrDisplayPolicy.normalizeDynamicRangeMode(99) == 0, "out-of-range normalizes to 0");
        check("关闭（8-bit）".equals(HdrDisplayPolicy.dynamicRangeDisplayName(0)), "8-bit label");
        check("10-bit SDR".equals(HdrDisplayPolicy.dynamicRangeDisplayName(1)), "10-bit SDR label");
        check("真 HDR".equals(HdrDisplayPolicy.dynamicRangeDisplayName(2)), "HDR label");
    }

    private static void testEffectiveDynamicRangeClamping() {
        // Old host without kInputCapHdr10 forces 8-bit.
        check(HdrDisplayPolicy.resolveEffectiveDynamicRange(2, true, true, false, false) == 0,
            "old host forces Sdr8Bit");
        // Device without HW Main10 forces 8-bit.
        check(HdrDisplayPolicy.resolveEffectiveDynamicRange(1, false, true, true, false) == 0,
            "no HW Main10 forces Sdr8Bit");
        // Runtime Main10 fallback latches 8-bit.
        check(HdrDisplayPolicy.resolveEffectiveDynamicRange(2, true, true, true, true) == 0,
            "runtime fallback forces Sdr8Bit");
        // Main10 decoder without HDR10 display clamps Hdr10Pq -> Sdr10Bit.
        check(HdrDisplayPolicy.resolveEffectiveDynamicRange(2, true, false, true, false) == 1,
            "no HDR10 display clamps PQ to Sdr10Bit");
        // Full capability preserves Hdr10Pq.
        check(HdrDisplayPolicy.resolveEffectiveDynamicRange(2, true, true, true, false) == 2,
            "full capability preserves Hdr10Pq");
    }

    private static void testWindowColorModeSelection() {
        // Active P010 + Hdr10Pq + HDR10 display selects COLOR_MODE_HDR.
        check(HdrDisplayPolicy.resolveWindowColorMode(2, 2, true, true)
                == HdrDisplayPolicy.WINDOW_COLOR_MODE_HDR,
            "P010 HDR10 PQ selects HDR window mode");
        // P010 + 10-bit SDR + DisplayP3 selects WIDE_COLOR_GAMUT.
        check(HdrDisplayPolicy.resolveWindowColorMode(2, 1, true, true)
                == HdrDisplayPolicy.WINDOW_COLOR_MODE_WIDE_COLOR_GAMUT,
            "P010 10-bit SDR with P3 selects wide color gamut");
        // Non-P010 falls back to P3 or default even if activeDynamicRange == 2.
        check(HdrDisplayPolicy.resolveWindowColorMode(0, 2, false, true)
                == HdrDisplayPolicy.WINDOW_COLOR_MODE_DEFAULT,
            "NV12 does not enter HDR window mode");
        // Display lacking HDR10 does not enter HDR window mode.
        check(HdrDisplayPolicy.resolveWindowColorMode(1, 2, true, false)
                == HdrDisplayPolicy.WINDOW_COLOR_MODE_DEFAULT,
            "non-HDR10 display stays default");
    }

    private static void testOptionEnablementAndHints() {
        check(HdrDisplayPolicy.isOptionEnabled(0, false, false, true, false),
            "8-bit option always enabled");
        check(!HdrDisplayPolicy.isOptionEnabled(1, false, true, false, true),
            "10-bit disabled without HW Main10");
        check(!HdrDisplayPolicy.isOptionEnabled(1, true, true, true, false),
            "10-bit disabled when connected to old host");
        check(HdrDisplayPolicy.isOptionEnabled(1, true, false, true, true),
            "10-bit SDR enabled when Main10 + host HDR10 supported");
        check(!HdrDisplayPolicy.isOptionEnabled(2, true, false, true, true),
            "True HDR disabled without HDR10 display");
        check(HdrDisplayPolicy.isOptionEnabled(2, true, true, true, true),
            "True HDR enabled when all capabilities present");
        check(HdrDisplayPolicy.shouldShowDualSupportHint(0, true, true, false),
            "dual support hint shown on default 8-bit");
        check(!HdrDisplayPolicy.shouldShowDualSupportHint(1, true, true, false),
            "dual support hint hidden once 10-bit enabled");
        check(!HdrDisplayPolicy.shouldShowDualSupportHint(0, true, true, true),
            "dual support hint hidden during 8-bit fallback");
    }

    private static void testCodecBitDepthFormatting() {
        check("HEVC 10-bit HDR".equals(
                HdrDisplayPolicy.formatCodecWithBitDepth("HEVC", "p010", 2)),
            "HEVC P010 HDR label");
        check("HEVC 10-bit".equals(
                HdrDisplayPolicy.formatCodecWithBitDepth("HEVC", "p010", 1)),
            "HEVC P010 SDR label");
        check("HEVC".equals(
                HdrDisplayPolicy.formatCodecWithBitDepth("HEVC", "nv12", 0)),
            "HEVC NV12 label");
        check("".equals(
                HdrDisplayPolicy.formatCodecWithBitDepth("", "p010", 2)),
            "empty codec stays empty");
    }
}
