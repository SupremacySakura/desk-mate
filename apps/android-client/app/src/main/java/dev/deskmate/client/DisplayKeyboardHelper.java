package dev.deskmate.client;

import java.util.Locale;

/**
 * Pure Java layout sizing and OS-detection helpers for the Android Display
 * floating computer keyboard overlay, aligned 1:1 with HarmonyOS
 * {@code DisplayKeyboardHelper.ets}. Zero Android SDK imports so it compiles
 * and runs on host JDK 17.
 */
final class DisplayKeyboardHelper {
    private DisplayKeyboardHelper() {}

    static boolean resolveDefaultOsLayoutIsMac(String hostOs, String handshakeHostOs) {
        final String hs = handshakeHostOs != null ? handshakeHostOs.trim().toLowerCase(Locale.ROOT) : "";
        final String ho = hostOs != null ? hostOs.trim().toLowerCase(Locale.ROOT) : "";
        if ("windows".equals(hs) || "windows".equals(ho)) {
            return false;
        }
        return true;
    }

    static int computeDisplayKeyboardHeightDp(float containerHeightDp,
                                              boolean isPhone,
                                              boolean isPortrait,
                                              boolean includeFunctionRow) {
        if (!Float.isFinite(containerHeightDp) || containerHeightDp <= 0f) {
            if (isPortrait) {
                if (isPhone) {
                    return includeFunctionRow ? 285 : 250;
                }
                return includeFunctionRow ? 330 : 290;
            }
            if (isPhone) {
                return includeFunctionRow ? 240 : 210;
            }
            return includeFunctionRow ? 320 : 280;
        }

        final int heightDp;
        if (isPortrait) {
            if (isPhone) {
                heightDp = includeFunctionRow
                    ? clampHeight(Math.round(containerHeightDp * 0.40f), 240, 325)
                    : clampHeight(Math.round(containerHeightDp * 0.35f), 210, 290);
            } else {
                heightDp = includeFunctionRow
                    ? clampHeight(Math.round(containerHeightDp * 0.36f), 275, 380)
                    : clampHeight(Math.round(containerHeightDp * 0.32f), 240, 340);
            }
        } else if (isPhone) {
            heightDp = includeFunctionRow
                ? clampHeight(Math.round(containerHeightDp * 0.54f), 195, 295)
                : clampHeight(Math.round(containerHeightDp * 0.48f), 170, 260);
        } else {
            heightDp = includeFunctionRow
                ? clampHeight(Math.round(containerHeightDp * 0.43f), 250, 410)
                : clampHeight(Math.round(containerHeightDp * 0.38f), 220, 360);
        }

        final int maxAllowedDp = Math.max(160, (int) Math.floor(containerHeightDp * 0.52f));
        return Math.min(heightDp, maxAllowedDp);
    }

    private static int clampHeight(int value, int minDp, int maxDp) {
        return Math.min(maxDp, Math.max(minDp, value));
    }
}
