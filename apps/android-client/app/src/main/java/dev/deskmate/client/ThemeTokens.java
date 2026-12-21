package dev.deskmate.client;

import java.util.Locale;

/**
 * Pure Java Oink quiet-neutral + accent theme tokens, 10 mobile settings
 * category metadata, and consumer diagnostics stability grading.
 *
 * Keep zero Android SDK imports so this file compiles and runs directly under
 * host JDK 17 in apps/common/tests/run_android_logic_test.sh.
 */
final class ThemeTokens {
    static final String APPEARANCE_SYSTEM = "system";
    static final String APPEARANCE_LIGHT = "light";
    static final String APPEARANCE_DARK = "dark";

    static final String ACCENT_AMBER = "amber";
    static final String ACCENT_PINK = "pink";
    static final String ACCENT_ORANGE = "orange";
    static final String ACCENT_TEAL = "teal";
    static final String ACCENT_VIOLET = "violet";
    static final String ACCENT_BLUE = "blue";
    static final String ACCENT_CUSTOM = "custom";

    static final class AccentPreset {
        final String key;
        final String label;
        final int primary;
        final int deepLight;
        final int deepDark;
        final int softLight;
        final int softDark;
        final int onPrimaryLight;
        final int onPrimaryDark;

        AccentPreset(String key, String label, int primary,
                     int deepLight, int deepDark,
                     int softLight, int softDark,
                     int onPrimaryLight, int onPrimaryDark) {
            this.key = key;
            this.label = label;
            this.primary = primary;
            this.deepLight = deepLight;
            this.deepDark = deepDark;
            this.softLight = softLight;
            this.softDark = softDark;
            this.onPrimaryLight = onPrimaryLight;
            this.onPrimaryDark = onPrimaryDark;
        }
    }

    static final AccentPreset[] PRESET_ACCENTS = {
        new AccentPreset(
            ACCENT_AMBER, "琥珀", 0xFFF5B82E,
            0xFFA66E06, 0xFFF5C85B,
            0x33F5B82E, 0x2EF5B82E,
            0xFF1B1C22, 0xFF1B1A18),
        new AccentPreset(
            ACCENT_PINK, "樱粉", 0xFFFF6B8E,
            0xFFD42E62, 0xFFFF8AA5,
            0x29FF6B8E, 0x29FF6B8E,
            0xFFFFFFFF, 0xFFFFFFFF),
        new AccentPreset(
            ACCENT_ORANGE, "暖橙", 0xFFFF7A2F,
            0xFFC2470A, 0xFFFF9B61,
            0x29FF7A2F, 0x29FF7A2F,
            0xFFFFFFFF, 0xFFFFFFFF),
        new AccentPreset(
            ACCENT_TEAL, "青碧", 0xFF0D9488,
            0xFF0F766E, 0xFF2DD4BF,
            0x260D9488, 0x260D9488,
            0xFFFFFFFF, 0xFFFFFFFF),
        new AccentPreset(
            ACCENT_VIOLET, "紫罗兰", 0xFF8B5CF6,
            0xFF6D28D9, 0xFFB794F6,
            0x298B5CF6, 0x298B5CF6,
            0xFFFFFFFF, 0xFFFFFFFF),
        new AccentPreset(
            ACCENT_BLUE, "静蓝", 0xFF2E7BFF,
            0xFF1D5FD1, 0xFF6CA4FF,
            0x242E7BFF, 0x242E7BFF,
            0xFFFFFFFF, 0xFFFFFFFF)
    };

    static String presetAccentHex(String presetKey) {
        final String key = normalizeAccentKey(presetKey);
        for (int i = 0; i < PRESET_ACCENTS.length; i++) {
            if (PRESET_ACCENTS[i].key.equals(key)) {
                return formatHexRgb(PRESET_ACCENTS[i].primary);
            }
        }
        return formatHexRgb(PRESET_ACCENTS[0].primary);
    }

    static boolean shouldReturnHomeOnDisconnect(String page, boolean linkConnected,
                                                boolean disconnected, boolean lanSessionActive,
                                                boolean displayReconnectPending) {
        if (page == null || displayReconnectPending) {
            return false;
        }
        final boolean isDevicePage =
            "modes".equals(page)
                || "mode_grid".equals(page)
                || "display".equals(page)
                || "keyboard".equals(page)
                || "keyboard_trackpad".equals(page)
                || "drawing_tablet".equals(page);
        if (!isDevicePage) {
            return false;
        }
        return disconnected || (!linkConnected && !lanSessionActive);
    }

    static boolean isDisplayReconnectGraceActive(boolean autoReconnectAttempted,
                                                 boolean orientationReconnectPending,
                                                 long reconnectStartedAtMs,
                                                 long nowMs,
                                                 long fallbackTimeoutMs) {
        if ((!autoReconnectAttempted && !orientationReconnectPending)
                || reconnectStartedAtMs <= 0L
                || fallbackTimeoutMs <= 0L
                || nowMs < reconnectStartedAtMs) {
            return false;
        }
        return (nowMs - reconnectStartedAtMs) < fallbackTimeoutMs;
    }

    static final class AccentSpec {
        final String key;
        final String label;
        final int primary;
        final int deep;
        final int soft;
        final int border;
        final int onPrimary;

        AccentSpec(String key, String label, int primary, int deep,
                   int soft, int border, int onPrimary) {
            this.key = key;
            this.label = label;
            this.primary = primary;
            this.deep = deep;
            this.soft = soft;
            this.border = border;
            this.onPrimary = onPrimary;
        }
    }

    static final class ColorSet {
        final boolean dark;
        final int bg;
        final int surface;
        final int cardSolid;
        final int well;
        final int border;
        final int divider;
        final int text;
        final int text2;
        final int text3;
        final int inv;
        final int onInv;
        final int online;
        final int onlineText;
        final int onlineSoft;
        final int onlineBorder;
        final int unpaired;
        final int unpairedSoft;
        final int unpairedBorder;
        final int offline;
        final int danger;
        final int dangerSoft;
        final int dangerBorder;
        final int botCircle;
        final AccentSpec accent;

        ColorSet(boolean dark,
                 int bg, int surface, int cardSolid, int well, int border, int divider,
                 int text, int text2, int text3, int inv, int onInv,
                 int online, int onlineText, int onlineSoft, int onlineBorder,
                 int unpaired, int unpairedSoft, int unpairedBorder,
                 int offline, int danger, int dangerSoft, int dangerBorder,
                 int botCircle, AccentSpec accent) {
            this.dark = dark;
            this.bg = bg;
            this.surface = surface;
            this.cardSolid = cardSolid;
            this.well = well;
            this.border = border;
            this.divider = divider;
            this.text = text;
            this.text2 = text2;
            this.text3 = text3;
            this.inv = inv;
            this.onInv = onInv;
            this.online = online;
            this.onlineText = onlineText;
            this.onlineSoft = onlineSoft;
            this.onlineBorder = onlineBorder;
            this.unpaired = unpaired;
            this.unpairedSoft = unpairedSoft;
            this.unpairedBorder = unpairedBorder;
            this.offline = offline;
            this.danger = danger;
            this.dangerSoft = dangerSoft;
            this.dangerBorder = dangerBorder;
            this.botCircle = botCircle;
            this.accent = accent;
        }
    }

    static final class SettingsCategorySpec {
        final String id;
        final String title;

        SettingsCategorySpec(String id, String title) {
            this.id = id;
            this.title = title;
        }
    }

    /**
     * Strict 10 mobile-only settings categories aligned verbatim with HarmonyOS.
     * Each title is strictly 2–3 Chinese characters.
     */
    static final SettingsCategorySpec[] MOBILE_SETTINGS_CATEGORIES = {
        new SettingsCategorySpec("video", "视频"),
        new SettingsCategorySpec("display", "画面"),
        new SettingsCategorySpec("connect", "连接"),
        new SettingsCategorySpec("touch", "触控"),
        new SettingsCategorySpec("stylus", "手写笔"),
        new SettingsCategorySpec("audio", "音频"),
        new SettingsCategorySpec("clipboard", "剪贴板"),
        new SettingsCategorySpec("appearance", "界面"),
        new SettingsCategorySpec("diagnostics", "诊断"),
        new SettingsCategorySpec("about", "关于")
    };

    enum StabilityLevel {
        WAITING("waiting", "等待连接", "请通过 USB 数据线或局域网连接电脑"),
        EXCELLENT("excellent", "连接非常稳定", "画面流畅、延迟低，适合长时间办公或绘画"),
        GOOD("good", "连接良好", "画面与操作整体平稳，可正常使用"),
        FLUCTUATING("fluctuating", "存在波动", "检测到偶发丢帧或网络抖动，建议靠近路由器或改用 USB");

        final String id;
        final String title;
        final String subtitle;

        StabilityLevel(String id, String title, String subtitle) {
            this.id = id;
            this.title = title;
            this.subtitle = subtitle;
        }
    }

    private ThemeTokens() {}

    static String normalizeAppearanceMode(String raw) {
        if (APPEARANCE_LIGHT.equals(raw) || APPEARANCE_DARK.equals(raw)) {
            return raw;
        }
        return APPEARANCE_SYSTEM;
    }

    static boolean resolveIsDark(String appearanceMode, boolean systemDark) {
        final String mode = normalizeAppearanceMode(appearanceMode);
        if (APPEARANCE_DARK.equals(mode)) {
            return true;
        }
        if (APPEARANCE_LIGHT.equals(mode)) {
            return false;
        }
        return systemDark;
    }

    static String normalizeAccentKey(String raw) {
        if (ACCENT_CUSTOM.equals(raw)) {
            return ACCENT_CUSTOM;
        }
        if (raw != null) {
            for (int i = 0; i < PRESET_ACCENTS.length; i++) {
                if (PRESET_ACCENTS[i].key.equals(raw)) {
                    return raw;
                }
            }
        }
        return ACCENT_AMBER;
    }

    /**
     * Parses "#RRGGBB" or "RRGGBB" into 0xFFRRGGBB. Returns 0 when invalid.
     */
    static int parseHexRgb(String raw) {
        if (raw == null) {
            return 0;
        }
        String s = raw.trim();
        if (s.startsWith("#")) {
            s = s.substring(1);
        }
        if (s.length() != 6) {
            return 0;
        }
        int rgb = 0;
        for (int i = 0; i < 6; i++) {
            final int digit = Character.digit(s.charAt(i), 16);
            if (digit < 0) {
                return 0;
            }
            rgb = (rgb << 4) | digit;
        }
        return 0xFF000000 | rgb;
    }

    static String formatHexRgb(int argb) {
        return String.format(Locale.US, "#%06X", argb & 0x00FFFFFF);
    }

    static double relativeLuminance(int argb) {
        final double r = linearizeChannel(((argb >> 16) & 0xFF) / 255.0);
        final double g = linearizeChannel(((argb >> 8) & 0xFF) / 255.0);
        final double b = linearizeChannel((argb & 0xFF) / 255.0);
        return 0.2126 * r + 0.7152 * g + 0.0722 * b;
    }

    private static double linearizeChannel(double c) {
        return c <= 0.03928 ? (c / 12.92) : Math.pow((c + 0.055) / 1.055, 2.4);
    }

    static int computeContrastForeground(int bgArgb, boolean dark) {
        return relativeLuminance(bgArgb) > 0.42
            ? (dark ? 0xFF1B1A18 : 0xFF1B1C22)
            : 0xFFFFFFFF;
    }

    static int withAlpha(int argb, int alpha) {
        final int clamped = Math.max(0, Math.min(255, alpha));
        return (clamped << 24) | (argb & 0x00FFFFFF);
    }

    static int blendRgb(int baseArgb, int targetArgb, double ratio) {
        final double t = Math.max(0.0, Math.min(1.0, ratio));
        final int r = (int) Math.round(((baseArgb >> 16) & 0xFF) * (1.0 - t)
            + ((targetArgb >> 16) & 0xFF) * t);
        final int g = (int) Math.round(((baseArgb >> 8) & 0xFF) * (1.0 - t)
            + ((targetArgb >> 8) & 0xFF) * t);
        final int b = (int) Math.round((baseArgb & 0xFF) * (1.0 - t)
            + (targetArgb & 0xFF) * t);
        return 0xFF000000 | ((r & 0xFF) << 16) | ((g & 0xFF) << 8) | (b & 0xFF);
    }

    static AccentSpec resolveAccent(String presetKey, String customHex, boolean dark) {
        final String key = normalizeAccentKey(presetKey);
        if (ACCENT_CUSTOM.equals(key)) {
            final int parsed = parseHexRgb(customHex);
            if (parsed != 0) {
                final int deep = dark
                    ? blendRgb(parsed, 0xFFFFFFFF, 0.24)
                    : blendRgb(parsed, 0xFF000000, 0.28);
                final int soft = withAlpha(parsed, dark ? 0x2E : 0x2A);
                final int border = withAlpha(parsed, dark ? 0x55 : 0x48);
                final int onPrimary = computeContrastForeground(parsed, dark);
                return new AccentSpec(
                    ACCENT_CUSTOM, formatHexRgb(parsed), parsed, deep, soft, border, onPrimary);
            }
        }
        AccentPreset preset = PRESET_ACCENTS[0];
        for (int i = 0; i < PRESET_ACCENTS.length; i++) {
            if (PRESET_ACCENTS[i].key.equals(key)) {
                preset = PRESET_ACCENTS[i];
                break;
            }
        }
        return new AccentSpec(
            preset.key,
            preset.label,
            preset.primary,
            dark ? preset.deepDark : preset.deepLight,
            dark ? preset.softDark : preset.softLight,
            withAlpha(preset.primary, dark ? 0x55 : 0x48),
            dark ? preset.onPrimaryDark : preset.onPrimaryLight);
    }

    static ColorSet buildColorSet(boolean dark, String accentKey, String customHex) {
        final AccentSpec accent = resolveAccent(accentKey, customHex, dark);
        if (dark) {
            return new ColorSet(
                true,
                0xFF151413, 0xFF242321, 0xFF2A2927, 0xFF1B1A18, 0x14FFFFFF, 0x13FFFFFF,
                0xFFF4F4F6, 0xFFAEACA8, 0xFF7A7875, 0xFFEEEEF0, 0xFF1B1C22,
                0xFF5FD99A, 0xFF5FD99A, 0x265FD99A, 0x485FD99A,
                0xFFFFC35C, 0x26FFC35C, 0x48FFC35C,
                0xFF7A7875, 0xFFF8717D, 0x24F8717D, 0x48F8717D,
                0xFF2E2C29, accent);
        }
        return new ColorSet(
            false,
            0xFFF4F4F6, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFECECEF, 0x141B1C22, 0x121B1C22,
            0xFF1B1C22, 0xFF5F606A, 0xFF9698A2, 0xFF1B1C22, 0xFFF4F4F6,
            0xFF2FBF71, 0xFF17794D, 0x242FBF71, 0x482FBF71,
            0xFFF5A524, 0x26F5A524, 0x48F5A524,
            0xFF9698A2, 0xFFD93848, 0x20D93848, 0x48D93848,
            0xFFE9E9EE, accent);
    }

    /**
     * Arbitrates the active transport while protecting an active LAN session
     * from idle/unplugged USB prompts. USB preempts only when physically connected.
     */
    static String resolveActiveTransport(boolean usbConnected, boolean lanActive) {
        if (usbConnected) {
            return "usb";
        }
        if (lanActive) {
            return "lan";
        }
        return "none";
    }

    /**
     * Returns true when a multi-finger touch/trackpad frame should be blocked
     * by the user's 3-finger or macOS 4-finger gesture settings.
     */
    static boolean shouldBlockMultiFingerGesture(int pointerCount,
                                                 boolean threeFingerEnabled,
                                                 boolean macFourFingerEnabled) {
        if (pointerCount == 3 && !threeFingerEnabled) {
            return true;
        }
        return pointerCount >= 4 && !macFourFingerEnabled;
    }

    /**
     * Consumer-facing stability grade for the layered Diagnostics page.
     */
    static StabilityLevel gradeStability(boolean connected,
                                         boolean streaming,
                                         boolean isLan,
                                         int fps,
                                         double rttMs,
                                         double lossPct,
                                         long droppedFrames,
                                         long unrecoverableFec) {
        if (!connected) {
            return StabilityLevel.WAITING;
        }
        if (!streaming) {
            return StabilityLevel.GOOD;
        }
        final boolean highRtt = rttMs >= 0.0 && rttMs > (isLan ? 28.0 : 14.0);
        final boolean modRtt = rttMs >= 0.0 && rttMs > (isLan ? 12.0 : 6.0);
        final boolean highLoss = lossPct >= 1.5 || unrecoverableFec > 5L;
        final boolean modLoss = lossPct >= 0.3 || droppedFrames > 20L;
        final boolean lowFps = fps > 0 && fps < 45;
        if (highRtt || highLoss || lowFps) {
            return StabilityLevel.FLUCTUATING;
        }
        if (modRtt || modLoss || (fps > 0 && fps < 56)) {
            return StabilityLevel.GOOD;
        }
        return StabilityLevel.EXCELLENT;
    }

    static String consumerTransportLabel(String activeTransport) {
        if ("usb".equals(activeTransport)) {
            return "USB 有线直连";
        }
        if ("lan".equals(activeTransport)) {
            return "局域网高速直连";
        }
        return "未连接";
    }

    static String consumerFluencyLabel(boolean connected, boolean streaming, int fps) {
        if (!connected) {
            return "待连接";
        }
        if (!streaming || fps <= 0) {
            return "准备中";
        }
        if (fps >= 100) {
            return fps + " FPS · 丝滑";
        }
        if (fps >= 55) {
            return fps + " FPS · 流畅";
        }
        if (fps >= 40) {
            return fps + " FPS · 一般";
        }
        return fps + " FPS · 偏低";
    }

    static String consumerLatencyLabel(boolean connected, double rttMs) {
        if (!connected || rttMs < 0.0) {
            return "--";
        }
        if (rttMs <= 5.0) {
            return String.format(Locale.US, "%.1f ms · 极低", rttMs);
        }
        if (rttMs <= 15.0) {
            return String.format(Locale.US, "%.1f ms · 灵敏", rttMs);
        }
        if (rttMs <= 30.0) {
            return String.format(Locale.US, "%.1f ms · 良好", rttMs);
        }
        return String.format(Locale.US, "%.1f ms · 偏高", rttMs);
    }

    static String consumerStabilityMetricLabel(boolean connected, boolean isLan,
                                               double lossPct, long fecRecovered) {
        if (!connected) {
            return "等待连接";
        }
        if (!isLan) {
            return "有线零丢包";
        }
        if (lossPct < 0.1) {
            return fecRecovered > 0 ? "极稳 · FEC 护航" : "极稳 · 零丢包";
        }
        if (lossPct < 1.0) {
            return String.format(Locale.US, "平稳 · 丢包 %.1f%%", lossPct);
        }
        return String.format(Locale.US, "波动 · 丢包 %.1f%%", lossPct);
    }
}
