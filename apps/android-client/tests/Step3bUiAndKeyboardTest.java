package dev.deskmate.client;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;

public final class Step3bUiAndKeyboardTest {
    private static int failures = 0;

    private static void check(boolean cond, String label) {
        if (!cond) {
            System.err.println("FAIL: " + label);
            failures += 1;
        }
    }

    private static void testShouldReturnHomeOnDisconnect() {
        final String[] devicePages = {
            "modes", "mode_grid", "display", "keyboard", "keyboard_trackpad", "drawing_tablet"
        };
        for (String p : devicePages) {
            check(ThemeTokens.shouldReturnHomeOnDisconnect(p, false, true, false, false),
                p + " returns home when disconnected");
            check(ThemeTokens.shouldReturnHomeOnDisconnect(p, false, false, false, false),
                p + " returns home when neither USB nor LAN connected");
            check(!ThemeTokens.shouldReturnHomeOnDisconnect(p, true, false, false, false),
                p + " stays when USB connected");
            check(!ThemeTokens.shouldReturnHomeOnDisconnect(p, false, false, true, false),
                p + " stays when LAN active");
            check(!ThemeTokens.shouldReturnHomeOnDisconnect(p, false, true, false, true),
                p + " stays during displayReconnectPending grace");
        }
        final String[] nonDevicePages = { "home", "settings", "diagnostics", "about", "" };
        for (String p : nonDevicePages) {
            check(!ThemeTokens.shouldReturnHomeOnDisconnect(p, false, true, false, false),
                "non-device page '" + p + "' stays put");
        }
    }

    private static void testDisplayKeyboardHelper() {
        check(!DisplayKeyboardHelper.resolveDefaultOsLayoutIsMac("desktop", "windows"),
            "handshake windows chooses Win layout");
        check(!DisplayKeyboardHelper.resolveDefaultOsLayoutIsMac("windows", "unknown"),
            "hostOs windows chooses Win layout");
        check(DisplayKeyboardHelper.resolveDefaultOsLayoutIsMac("macos", "macos"),
            "macOS chooses Mac layout");
        check(DisplayKeyboardHelper.resolveDefaultOsLayoutIsMac("desktop", "unknown"),
            "unknown defaults to Mac layout");

        // Fallback heights when containerHeightDp <= 0
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(0f, false, false, false) == 280,
            "tablet landscape 5-row fallback");
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(0f, false, false, true) == 320,
            "tablet landscape 6-row fallback");
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(0f, true, false, false) == 210,
            "phone landscape 5-row fallback");
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(0f, true, false, true) == 240,
            "phone landscape 6-row fallback");
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(0f, true, true, false) == 250,
            "phone portrait 5-row fallback");
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(0f, false, true, true) == 330,
            "tablet portrait 6-row fallback");

        // Tablet landscape clamped [220, 360] (5-row) / [250, 410] (6-row) & <= 52%
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(800f, false, false, false) == 304,
            "tablet landscape 800dp 5-row ~38%");
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(800f, false, false, true) == 344,
            "tablet landscape 800dp 6-row ~43%");
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(1200f, false, false, false) == 360,
            "tablet landscape 1200dp 5-row clamped max 360");
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(1200f, false, false, true) == 410,
            "tablet landscape 1200dp 6-row clamped max 410");

        // Phone landscape clamped [170, 260] (5-row) / [195, 295] (6-row) & <= 52%
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(390f, true, false, false) == 187,
            "phone landscape 390dp 5-row ~48%");
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(390f, true, false, true) == 202,
            "phone landscape 390dp 6-row capped at floor(390*0.52)=202");

        // Portrait height clamps
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(844f, true, true, false) == 290,
            "phone portrait 844dp 5-row clamped 290");
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(844f, true, true, true) == 325,
            "phone portrait 844dp 6-row clamped 325");
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(1100f, false, true, false) == 340,
            "tablet portrait 1100dp 5-row clamped 340");
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(1100f, false, true, true) == 380,
            "tablet portrait 1100dp 6-row clamped 380");

        // Hard 52% floor >= 160dp protection
        check(DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(260f, true, false, false) == 160,
            "very short container still obeys min 160dp cap");
    }

    private static void testThemePresetHexAndContrast() {
        for (ThemeTokens.AccentPreset preset : ThemeTokens.PRESET_ACCENTS) {
            final String hex = ThemeTokens.presetAccentHex(preset.key);
            final int parsed = ThemeTokens.parseHexRgb(hex);
            check(parsed != 0, "preset hex parses: " + preset.key + " -> " + hex);
            check((parsed & 0x00FFFFFF) == (preset.primary & 0x00FFFFFF),
                "preset hex matches primary RGB for " + preset.key);
            final ThemeTokens.ColorSet light = ThemeTokens.buildColorSet(false, preset.key, hex);
            final ThemeTokens.ColorSet dark = ThemeTokens.buildColorSet(true, preset.key, hex);
            check(light.accent.primary == preset.primary, "light accent matches preset " + preset.key);
            check(dark.accent.primary == preset.primary, "dark accent matches preset " + preset.key);
        }
    }

    private static String readSource(String rel) throws IOException {
        final Path p = Paths.get(rel);
        return new String(Files.readAllBytes(p), StandardCharsets.UTF_8);
    }

    private static void testSourceContracts() throws IOException {
        final String base = "apps/android-client/app/src/main/java/dev/deskmate/client/";
        final String settings = readSource(base + "SettingsSection.java");
        check(!settings.contains("StudioDrawables.primaryButton"),
            "SettingsSection must not leave white primaryButton calls");
        final String rows = readSource(base + "SettingsRows.java");
        check(rows.contains("StudioDrawables.pill(activity, p.accent"),
            "SettingsRows pill segment selected state uses p.accent");
        check(!rows.contains("StudioDrawables.pill(activity, p.inv"),
            "SettingsRows pill segment no longer uses p.inv");

        final String home = readSource(base + "HomeSection.java");
        check(home.contains("final int cols = 2;"),
            "HomeSection mode grid uses 2x2 on all screen widths");
        check(home.contains("onSendClipboardFromModes"),
            "HomeSection bottom bar wires clipboard paste action");

        final String hud = readSource(base + "DisplayHudController.java");
        check(hud.contains("R.drawable.ic_quiet_keyboard"),
            "DisplayHudController uses ic_quiet_keyboard for floating keyboard button");
        check(hud.contains("性能显示") && hud.contains("隐藏性能"),
            "DisplayHudController has telemetry toggle pill");
        check(hud.contains("Wi-Fi UDP") && hud.contains("Wi-Fi TCP") && hud.contains("Wi-Fi 连接中"),
            "DisplayHudController shows wireless transport labels");
        check(!hud.contains("0xC793C5FD") && !hud.contains("0xBF16243A"),
            "DisplayHudController removes legacy hardcoded blue");

        final String kbdPanel = readSource(base + "KeyboardPanelView.java");
        check(kbdPanel.contains("void setIncludeFunctionRow("),
            "KeyboardPanelView supports dynamic function row toggle");
        check(kbdPanel.contains("void setTranslucentSurface("),
            "KeyboardPanelView supports translucent overlay surface");
        check(!kbdPanel.contains("0x4A2E7BFF"),
            "KeyboardPanelView uses live palette.accent highlight");

        final String overlay = readSource(base + "DisplayKeyboardOverlay.java");
        check(overlay.contains("HID_USAGE_ESC = 0x29"),
            "DisplayKeyboardOverlay sends Esc 0x29");
        check(overlay.contains("HID_FLAG_RELEASE_ALL"),
            "DisplayKeyboardOverlay releases all keys on layout/fn toggle");
        check(overlay.contains("public boolean onTouchEvent(MotionEvent event)")
                && overlay.contains("return false;"),
            "DisplayKeyboardOverlay passes through canvas touches above deck");

        final String main = readSource(base + "MainActivity.java");
        check(main.contains("ThemeTokens.presetAccentHex(presetKey)"),
            "MainActivity syncs preset HEX into custom accent storage");
        check(main.contains("UiModels.shouldReturnHomeOnDisconnect("),
            "MainActivity uses shouldReturnHomeOnDisconnect");
        final int mirrorFnIdx = main.indexOf("private void toggleMirrorModeInSession()");
        check(mirrorFnIdx >= 0, "toggleMirrorModeInSession exists");
        final int closeIdx = main.indexOf("closeDisplayKeyboard(true);", mirrorFnIdx);
        final int setWmIdx = main.indexOf("NativeBridge.setWorkMode(nativeHandle, nextMode);", mirrorFnIdx);
        check(closeIdx > mirrorFnIdx && setWmIdx > closeIdx,
            "toggleMirrorModeInSession calls closeDisplayKeyboard(true) before setWorkMode");
    }

    public static void main(String[] args) throws IOException {
        testShouldReturnHomeOnDisconnect();
        testDisplayKeyboardHelper();
        testThemePresetHexAndContrast();
        testSourceContracts();
        if (failures != 0) {
            System.exit(1);
        }
        System.out.println("all Android Step 3B UI and keyboard tests passed");
    }
}
