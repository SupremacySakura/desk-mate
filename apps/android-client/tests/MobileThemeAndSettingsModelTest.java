package dev.deskmate.client;

import java.util.HashSet;
import java.util.Set;

/**
 * Pure Java unit tests for DeskMate v2.0.0 Oink theme tokens, 6 preset accents
 * + custom #RRGGBB parsing/contrast, 10 strict <=3-char mobile settings
 * categories, LAN-protection transport arbitration, and consumer stability grading.
 */
public final class MobileThemeAndSettingsModelTest {
    private static int passed;

    private static void assertTrue(boolean cond, String msg) {
        if (!cond) {
            throw new AssertionError("FAIL: " + msg);
        }
        passed++;
    }

    private static void assertEquals(Object expected, Object actual, String msg) {
        if (expected == null ? actual != null : !expected.equals(actual)) {
            throw new AssertionError("FAIL: " + msg + " expected=" + expected + " actual=" + actual);
        }
        passed++;
    }

    private static void assertIntEquals(int expected, int actual, String msg) {
        if (expected != actual) {
            throw new AssertionError(
                String.format("FAIL: %s expected=0x%08X actual=0x%08X", msg, expected, actual));
        }
        passed++;
    }

    private static void testOinkNeutralPalettes() {
        final ThemeTokens.ColorSet light = ThemeTokens.buildColorSet(false, ThemeTokens.ACCENT_AMBER, "");
        assertIntEquals(0xFFF4F4F6, light.bg, "light bg");
        assertIntEquals(0xFFFFFFFF, light.surface, "light surface");
        assertIntEquals(0xFFECECEF, light.well, "light well");
        assertIntEquals(0x141B1C22, light.border, "light border");
        assertIntEquals(0x121B1C22, light.divider, "light divider");
        assertIntEquals(0xFF1B1C22, light.text, "light text");
        assertIntEquals(0xFF5F606A, light.text2, "light text2");
        assertIntEquals(0xFF9698A2, light.text3, "light text3");
        assertIntEquals(0xFF1B1C22, light.inv, "light inv");
        assertIntEquals(0xFFF4F4F6, light.onInv, "light onInv");
        assertIntEquals(0xFF2FBF71, light.online, "light online");
        assertIntEquals(0xFF17794D, light.onlineText, "light onlineText");
        assertIntEquals(0xFFF5A524, light.unpaired, "light unpaired");
        assertIntEquals(0xFFE9E9EE, light.botCircle, "light botCircle");

        final ThemeTokens.ColorSet dark = ThemeTokens.buildColorSet(true, ThemeTokens.ACCENT_AMBER, "");
        assertIntEquals(0xFF151413, dark.bg, "dark bg");
        assertIntEquals(0xFF242321, dark.surface, "dark surface");
        assertIntEquals(0xFF2A2927, dark.cardSolid, "dark cardSolid");
        assertIntEquals(0xFF1B1A18, dark.well, "dark well");
        assertIntEquals(0x14FFFFFF, dark.border, "dark border");
        assertIntEquals(0xFFF4F4F6, dark.text, "dark text");
        assertIntEquals(0xFFAEACA8, dark.text2, "dark text2");
        assertIntEquals(0xFF7A7875, dark.text3, "dark text3");
        assertIntEquals(0xFFEEEEF0, dark.inv, "dark inv");
        assertIntEquals(0xFF1B1C22, dark.onInv, "dark onInv");
        assertIntEquals(0xFF5FD99A, dark.online, "dark online");
        assertIntEquals(0xFF2E2C29, dark.botCircle, "dark botCircle");
    }

    private static void testSixPresetAccents() {
        assertIntEquals(6, ThemeTokens.PRESET_ACCENTS.length, "exact 6 preset accents");
        final int[] expectedRgb = {
            0xFFF5B82E, 0xFFFF6B8E, 0xFFFF7A2F, 0xFF0D9488, 0xFF8B5CF6, 0xFF2E7BFF
        };
        final String[] expectedKeys = {
            ThemeTokens.ACCENT_AMBER,
            ThemeTokens.ACCENT_PINK,
            ThemeTokens.ACCENT_ORANGE,
            ThemeTokens.ACCENT_TEAL,
            ThemeTokens.ACCENT_VIOLET,
            ThemeTokens.ACCENT_BLUE
        };
        for (int i = 0; i < expectedKeys.length; i++) {
            final ThemeTokens.AccentSpec light = ThemeTokens.resolveAccent(expectedKeys[i], "", false);
            final ThemeTokens.AccentSpec dark = ThemeTokens.resolveAccent(expectedKeys[i], "", true);
            assertEquals(expectedKeys[i], light.key, "preset key " + i);
            assertIntEquals(expectedRgb[i], light.primary, "preset light primary " + i);
            assertIntEquals(expectedRgb[i], dark.primary, "preset dark primary " + i);
        }
        // Unknown key defaults to amber
        final ThemeTokens.AccentSpec fallback = ThemeTokens.resolveAccent("unknown_key", "", false);
        assertEquals(ThemeTokens.ACCENT_AMBER, fallback.key, "unknown accent falls back to amber");
    }

    private static void testCustomHexParsingAndContrast() {
        assertIntEquals(0xFFE07A5F, ThemeTokens.parseHexRgb("#E07A5F"), "parse #RRGGBB");
        assertIntEquals(0xFF00FFAA, ThemeTokens.parseHexRgb("  00ffaa "), "parse RRGGBB trimmed");
        assertIntEquals(0, ThemeTokens.parseHexRgb("#FFF"), "reject 3-digit hex");
        assertIntEquals(0, ThemeTokens.parseHexRgb("#ZZZZZZ"), "reject non-hex");
        assertIntEquals(0, ThemeTokens.parseHexRgb(null), "reject null");
        assertEquals("#E07A5F", ThemeTokens.formatHexRgb(0xFFE07A5F), "format hex");

        // Bright yellow requires dark ink; deep indigo requires white ink
        assertIntEquals(0xFF1B1C22, ThemeTokens.computeContrastForeground(0xFFF5B82E, false), "amber light fg");
        assertIntEquals(0xFF1B1A18, ThemeTokens.computeContrastForeground(0xFFF5B82E, true), "amber dark fg");
        assertIntEquals(0xFFFFFFFF, ThemeTokens.computeContrastForeground(0xFF1E3A8A, false), "deep blue fg");

        final ThemeTokens.AccentSpec custom = ThemeTokens.resolveAccent(ThemeTokens.ACCENT_CUSTOM, "#E07A5F", false);
        assertEquals(ThemeTokens.ACCENT_CUSTOM, custom.key, "custom key");
        assertEquals("#E07A5F", custom.label, "custom label");
        assertIntEquals(0xFFE07A5F, custom.primary, "custom primary");

        // Invalid custom falls back to amber
        final ThemeTokens.AccentSpec badCustom = ThemeTokens.resolveAccent(ThemeTokens.ACCENT_CUSTOM, "bad", false);
        assertEquals(ThemeTokens.ACCENT_AMBER, badCustom.key, "invalid custom falls back to amber");
    }

    private static void testAppearanceModeResolution() {
        assertEquals(ThemeTokens.APPEARANCE_SYSTEM, ThemeTokens.normalizeAppearanceMode("invalid"), "default system");
        assertTrue(ThemeTokens.resolveIsDark(ThemeTokens.APPEARANCE_DARK, false), "dark overrides system light");
        assertTrue(!ThemeTokens.resolveIsDark(ThemeTokens.APPEARANCE_LIGHT, true), "light overrides system dark");
        assertTrue(ThemeTokens.resolveIsDark(ThemeTokens.APPEARANCE_SYSTEM, true), "system follows dark");
        assertTrue(!ThemeTokens.resolveIsDark(ThemeTokens.APPEARANCE_SYSTEM, false), "system follows light");
    }

    private static void testTenMobileSettingsCategories() {
        assertIntEquals(10, ThemeTokens.MOBILE_SETTINGS_CATEGORIES.length, "exact 10 settings categories");
        final String[] expectedTitles = {
            "视频", "画面", "连接", "触控", "手写笔", "音频", "剪贴板", "界面", "诊断", "关于"
        };
        final Set<String> seenIds = new HashSet<>();
        for (int i = 0; i < expectedTitles.length; i++) {
            final ThemeTokens.SettingsCategorySpec spec = ThemeTokens.MOBILE_SETTINGS_CATEGORIES[i];
            assertEquals(expectedTitles[i], spec.title, "category title " + i);
            assertTrue(spec.title.length() >= 2 && spec.title.length() <= 3,
                "category title strictly 2-3 chars: " + spec.title);
            assertTrue(seenIds.add(spec.id), "unique category id: " + spec.id);
        }
    }

    private static void testTransportArbitrationAndStabilityGrading() {
        // Active LAN must be protected when USB is unplugged
        assertEquals("lan", ThemeTokens.resolveActiveTransport(false, true), "LAN protected when USB unplugged");
        // USB physically attached preempts LAN
        assertEquals("usb", ThemeTokens.resolveActiveTransport(true, true), "USB preempts when connected");
        assertEquals("none", ThemeTokens.resolveActiveTransport(false, false), "neither connected");

        assertEquals(ThemeTokens.StabilityLevel.WAITING,
            ThemeTokens.gradeStability(false, false, false, 0, -1.0, 0.0, 0L, 0L), "waiting");
        assertEquals(ThemeTokens.StabilityLevel.EXCELLENT,
            ThemeTokens.gradeStability(true, true, false, 60, 2.1, 0.0, 0L, 0L), "usb excellent");
        assertEquals(ThemeTokens.StabilityLevel.EXCELLENT,
            ThemeTokens.gradeStability(true, true, true, 120, 6.5, 0.0, 0L, 0L), "lan excellent");
        assertEquals(ThemeTokens.StabilityLevel.GOOD,
            ThemeTokens.gradeStability(true, true, true, 60, 18.0, 0.4, 2L, 0L), "lan good");
        assertEquals(ThemeTokens.StabilityLevel.FLUCTUATING,
            ThemeTokens.gradeStability(true, true, true, 32, 35.0, 2.5, 40L, 8L), "lan fluctuating");

        assertEquals("USB 有线直连", ThemeTokens.consumerTransportLabel("usb"), "usb label");
        assertEquals("局域网高速直连", ThemeTokens.consumerTransportLabel("lan"), "lan label");
        assertEquals("未连接", ThemeTokens.consumerTransportLabel("none"), "none label");
    }

    private static void testMultiFingerGestureBlocking() {
        // 1 and 2 fingers are never blocked regardless of 3/4-finger toggles
        assertTrue(!ThemeTokens.shouldBlockMultiFingerGesture(1, false, false), "1-finger never blocked");
        assertTrue(!ThemeTokens.shouldBlockMultiFingerGesture(2, false, false), "2-finger never blocked");
        // 3-finger toggle gates 3-finger gestures only
        assertTrue(!ThemeTokens.shouldBlockMultiFingerGesture(3, true, false), "3-finger allowed when enabled");
        assertTrue(ThemeTokens.shouldBlockMultiFingerGesture(3, false, true), "3-finger blocked when disabled");
        assertTrue(ThemeTokens.shouldBlockMultiFingerGesture(3, false, false), "3-finger blocked when both disabled");
        // 4-finger toggle gates 4+ finger gestures only
        assertTrue(!ThemeTokens.shouldBlockMultiFingerGesture(4, false, true), "4-finger allowed when enabled");
        assertTrue(ThemeTokens.shouldBlockMultiFingerGesture(4, true, false), "4-finger blocked when disabled");
        assertTrue(ThemeTokens.shouldBlockMultiFingerGesture(5, true, false), "5-finger blocked when 4-finger disabled");
        assertTrue(!ThemeTokens.shouldBlockMultiFingerGesture(5, false, true), "5-finger allowed when 4-finger enabled");
    }

    public static void main(String[] args) {
        testOinkNeutralPalettes();
        testSixPresetAccents();
        testCustomHexParsingAndContrast();
        testAppearanceModeResolution();
        testTenMobileSettingsCategories();
        testTransportArbitrationAndStabilityGrading();
        testMultiFingerGestureBlocking();
        System.out.println("MobileThemeAndSettingsModelTest PASS (" + passed + " assertions)");
    }
}
