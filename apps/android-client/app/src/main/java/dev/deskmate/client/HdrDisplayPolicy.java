package dev.deskmate.client;

/**
 * Pure-Java 10-bit / HDR display and capability gating policy.
 * Kept free of android.* imports so it runs in the offline host JVM test suite.
 */
final class HdrDisplayPolicy {
    static final int DYNAMIC_RANGE_SDR_8BIT = 0;
    static final int DYNAMIC_RANGE_SDR_10BIT = 1;
    static final int DYNAMIC_RANGE_HDR10_PQ = 2;

    // Matches android.content.pm.ActivityInfo.COLOR_MODE_* constants.
    static final int WINDOW_COLOR_MODE_DEFAULT = 0;
    static final int WINDOW_COLOR_MODE_WIDE_COLOR_GAMUT = 1;
    static final int WINDOW_COLOR_MODE_HDR = 2;

    private HdrDisplayPolicy() {}

    static int normalizeDynamicRangeMode(int mode) {
        return (mode == DYNAMIC_RANGE_SDR_10BIT || mode == DYNAMIC_RANGE_HDR10_PQ)
            ? mode
            : DYNAMIC_RANGE_SDR_8BIT;
    }

    static String dynamicRangeDisplayName(int mode) {
        final int normalized = normalizeDynamicRangeMode(mode);
        if (normalized == DYNAMIC_RANGE_SDR_10BIT) {
            return "10-bit SDR";
        }
        if (normalized == DYNAMIC_RANGE_HDR10_PQ) {
            return "真 HDR";
        }
        return "关闭（8-bit）";
    }

    static int resolveEffectiveDynamicRange(
            int requestedMode,
            boolean clientSupportsHevcMain10,
            boolean clientSupportsHdr10Display,
            boolean hostSupportsHdr10,
            boolean runtimeMain10Fallback) {
        final int normalized = normalizeDynamicRangeMode(requestedMode);
        if (!hostSupportsHdr10 || !clientSupportsHevcMain10 || runtimeMain10Fallback) {
            return DYNAMIC_RANGE_SDR_8BIT;
        }
        if (normalized == DYNAMIC_RANGE_HDR10_PQ && !clientSupportsHdr10Display) {
            return DYNAMIC_RANGE_SDR_10BIT;
        }
        return normalized;
    }

    static int resolveWindowColorMode(
            int activeColorProfile,
            int activeDynamicRange,
            boolean activePixelFormatP010,
            boolean clientSupportsHdr10Display) {
        if (activePixelFormatP010
                && activeDynamicRange == DYNAMIC_RANGE_HDR10_PQ
                && clientSupportsHdr10Display) {
            return WINDOW_COLOR_MODE_HDR;
        }
        if (activeColorProfile == 2) {
            return WINDOW_COLOR_MODE_WIDE_COLOR_GAMUT;
        }
        return WINDOW_COLOR_MODE_DEFAULT;
    }

    static boolean isOptionEnabled(
            int optionValue,
            boolean clientSupportsHevcMain10,
            boolean clientSupportsHdr10Display,
            boolean isConnected,
            boolean hostSupportsHdr10) {
        if (optionValue == DYNAMIC_RANGE_SDR_8BIT) {
            return true;
        }
        if (!clientSupportsHevcMain10) {
            return false;
        }
        if (isConnected && !hostSupportsHdr10) {
            return false;
        }
        if (optionValue == DYNAMIC_RANGE_HDR10_PQ && !clientSupportsHdr10Display) {
            return false;
        }
        return true;
    }

    static boolean shouldShowDualSupportHint(
            int dynamicRangeMode,
            boolean clientSupportsHevcMain10,
            boolean hostSupportsHdr10,
            boolean hdrFallback8Bit) {
        return !hdrFallback8Bit
            && normalizeDynamicRangeMode(dynamicRangeMode) == DYNAMIC_RANGE_SDR_8BIT
            && clientSupportsHevcMain10
            && hostSupportsHdr10;
    }

    static String formatCodecWithBitDepth(
            String codec,
            String pixelFormat,
            int activeDynamicRange) {
        if (codec == null || codec.isEmpty()) {
            return "";
        }
        if ("p010".equalsIgnoreCase(pixelFormat)) {
            return normalizeDynamicRangeMode(activeDynamicRange) == DYNAMIC_RANGE_HDR10_PQ
                ? (codec + " 10-bit HDR")
                : (codec + " 10-bit");
        }
        return codec;
    }
}
