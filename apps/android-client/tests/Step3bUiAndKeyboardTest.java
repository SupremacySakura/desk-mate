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

    private static void testDisplayReconnectGraceTimeout() {
        final long startMs = 10_000L;
        final long timeoutMs = 5_000L;

        // USB display soft-reconnect followed by terminal disconnected state:
        // stays within grace under 5000ms, expires and returns home at/after 5000ms.
        final boolean graceStart = ThemeTokens.isDisplayReconnectGraceActive(
            true, false, startMs, startMs, timeoutMs);
        check(graceStart, "grace active at start");
        check(!ThemeTokens.shouldReturnHomeOnDisconnect(
            "display", false, true, false, graceStart),
            "display stays in grace at t=0ms");

        final boolean graceAlmost = ThemeTokens.isDisplayReconnectGraceActive(
            true, false, startMs, startMs + 4_999L, timeoutMs);
        check(graceAlmost, "grace active at 4999ms");
        check(!ThemeTokens.shouldReturnHomeOnDisconnect(
            "display", false, true, false, graceAlmost),
            "display stays in grace at t=4999ms");

        final boolean graceAtLimit = ThemeTokens.isDisplayReconnectGraceActive(
            true, false, startMs, startMs + 5_000L, timeoutMs);
        check(!graceAtLimit, "grace expired at 5000ms");
        check(ThemeTokens.shouldReturnHomeOnDisconnect(
            "display", false, true, false, graceAtLimit),
            "display returns home at t=5000ms");

        final boolean graceAfter = ThemeTokens.isDisplayReconnectGraceActive(
            true, false, startMs, startMs + 6_500L, timeoutMs);
        check(!graceAfter, "grace expired after 5000ms");
        check(ThemeTokens.shouldReturnHomeOnDisconnect(
            "display", false, true, false, graceAfter),
            "display returns home after 5000ms");

        // Orientation reconnect pending behaves identically.
        check(ThemeTokens.isDisplayReconnectGraceActive(
            false, true, startMs, startMs + 1_000L, timeoutMs),
            "orientation reconnect keeps grace under 5000ms");
        check(!ThemeTokens.isDisplayReconnectGraceActive(
            false, true, startMs, startMs + 5_000L, timeoutMs),
            "orientation reconnect expires at 5000ms");

        // Edge guards: no pending flags, missing start timestamp, clock rollback, zero timeout.
        check(!ThemeTokens.isDisplayReconnectGraceActive(
            false, false, startMs, startMs + 100L, timeoutMs),
            "no pending flag means no grace");
        check(!ThemeTokens.isDisplayReconnectGraceActive(
            true, false, 0L, startMs + 100L, timeoutMs),
            "zero start timestamp means no grace");
        check(!ThemeTokens.isDisplayReconnectGraceActive(
            true, false, -5L, startMs + 100L, timeoutMs),
            "negative start timestamp means no grace");
        check(!ThemeTokens.isDisplayReconnectGraceActive(
            true, false, startMs, startMs - 1L, timeoutMs),
            "clock rollback fails safe to expired");
        check(!ThemeTokens.isDisplayReconnectGraceActive(
            true, false, startMs, startMs + 100L, 0L),
            "non-positive timeout fails safe to expired");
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
        check(!rows.contains("Color.WHITE"),
            "SettingsRows has no hardcoded Color.WHITE thumb");

        final String home = readSource(base + "HomeSection.java");
        check(home.contains("final int cols = 2;"),
            "HomeSection mode grid uses 2x2 on all screen widths");
        check(home.contains("onSendClipboardFromModes"),
            "HomeSection bottom bar wires clipboard paste action");
        check(!home.contains("0xFFFDE68A") && !home.contains("0x33FDE68A"),
            "HomeSection has no hardcoded amber pill color");
        check(home.contains("palette.warningBorder"),
            "HomeSection update pill uses palette.warningBorder");

        final String hud = readSource(base + "DisplayHudController.java");
        check(hud.contains("R.drawable.ic_quiet_keyboard"),
            "DisplayHudController uses ic_quiet_keyboard for floating keyboard button");
        check((hud.contains("性能显示") || hud.contains("显示性能胶囊")) && hud.contains("隐藏性能"),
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

        final String uiModels = readSource(base + "UiModels.java");
        check(uiModels.contains("ThemeTokens.isDisplayReconnectGraceActive("),
            "UiModels delegates isDisplayReconnectGraceActive to ThemeTokens");

        final String nativeBridge = readSource(base + "NativeBridge.java");
        check(nativeBridge.contains("static native void setAutoReconnect(long handle, boolean enabled);"),
            "NativeBridge declares setAutoReconnect");

        final int createIdx = main.indexOf("nativeHandle = NativeBridge.create();");
        final int initSyncIdx = main.indexOf("NativeBridge.setAutoReconnect(nativeHandle, autoReconnect);", createIdx);
        check(createIdx >= 0 && initSyncIdx > createIdx,
            "MainActivity syncs autoReconnect after NativeBridge.create()");

        final int toggleIdx = main.indexOf("public void onToggleAutoReconnect(boolean enabled)");
        final int toggleSyncIdx = main.indexOf("NativeBridge.setAutoReconnect(nativeHandle, enabled);", toggleIdx);
        check(toggleIdx >= 0 && toggleSyncIdx > toggleIdx,
            "onToggleAutoReconnect forwards setting to NativeBridge.setAutoReconnect");
        final int toggleCancelIdx = main.indexOf("clearKeyboardReconnectState();", toggleIdx);
        check(toggleCancelIdx > toggleIdx && toggleCancelIdx < toggleIdx + 450,
            "onToggleAutoReconnect cancels pending keyboard reconnect timer when disabled");

        final int startLanFnIdx = main.indexOf("private void startLanConnection(String hostIp, int port, String pin, String qrUri,\n                                    String expectedFingerprint, String hostName,\n                                    boolean isUsbIpHint, boolean userInitiated)");
        final int startLanSyncIdx = main.indexOf("NativeBridge.setAutoReconnect(nativeHandle, autoReconnect);", startLanFnIdx);
        final int startLanCallIdx = main.indexOf("NativeBridge.startLanWithOptions(", startLanFnIdx);
        check(startLanFnIdx >= 0 && startLanSyncIdx > startLanFnIdx && startLanCallIdx > startLanSyncIdx,
            "startLanConnection syncs autoReconnect before NativeBridge.startLanWithOptions");

        final int startUsbFnIdx = main.indexOf("started = NativeBridge.start(nativeHandle, pendingDescriptor.getFd(),");
        final int startUsbSyncIdx = main.lastIndexOf("NativeBridge.setAutoReconnect(nativeHandle, autoReconnect);", startUsbFnIdx);
        check(startUsbFnIdx >= 0 && startUsbSyncIdx >= 0 && startUsbFnIdx - startUsbSyncIdx < 1200,
            "startSession syncs autoReconnect before NativeBridge.start");

        check(main.contains("(errCode + \" \" + errDetail).toLowerCase(Locale.US).contains(\"pairing_required\")"),
            "LAN failure handler checks both lanError and error for pairing_required");
        check(main.contains("\"reconnecting\".equals(engine.session) || \"connecting\".equals(engine.session)")
                && main.contains("(sessionReconfiguring || sessionReconnecting)"),
            "display stall guard grants extended window for reconnecting/connecting states");

        final int termIdx = main.indexOf("if (\"disconnected\".equals(engine.session)");
        check(termIdx >= 0, "terminal disconnect branch exists");
        final int termGraceIdx = main.indexOf("UiModels.isDisplayReconnectGraceActive(", termIdx);
        final int termReturnIdx = main.indexOf("UiModels.shouldReturnHomeOnDisconnect(", termIdx);
        check(termGraceIdx > termIdx && termReturnIdx > termGraceIdx,
            "terminal disconnect branch evaluates isDisplayReconnectGraceActive before shouldReturnHomeOnDisconnect");

        final int dispPollIdx = main.indexOf("syncDisplayTransitionUi();", termReturnIdx);
        final int noSurfIdx = main.indexOf("if (!activityResumed || !surfaceAttached || sessionPaused)", dispPollIdx);
        check(dispPollIdx > termReturnIdx && noSurfIdx > dispPollIdx,
            "display polling branch exists");
        final int preNoSurfGraceIdx = main.indexOf("if (reconnectPending && !reconnectGrace)", dispPollIdx);
        final int preNoSurfCloseIdx = main.indexOf("closeDisplayKeyboard(true);", preNoSurfGraceIdx);
        check(preNoSurfGraceIdx > dispPollIdx && preNoSurfGraceIdx < noSurfIdx
                && preNoSurfCloseIdx > preNoSurfGraceIdx && preNoSurfCloseIdx < noSurfIdx,
            "display polling branch enforces reconnect grace expiry and closes keyboard before !surfaceAttached guard");

        final String dialogs = readSource(base + "StudioDialogs.java");
        final int makeInputIdx = dialogs.indexOf("private static EditText makeOinkInput(");
        check(makeInputIdx >= 0, "makeOinkInput overload exists");
        final int makeInputImplIdx = dialogs.indexOf("boolean borderlessRest)", makeInputIdx);
        final int setMinHeightIdx = dialogs.indexOf("edit.setMinHeight(minHeightPx);", makeInputImplIdx);
        final int makeInputEndIdx = dialogs.indexOf("return edit;", makeInputImplIdx);
        check(makeInputImplIdx > makeInputIdx && setMinHeightIdx > makeInputImplIdx && setMinHeightIdx < makeInputEndIdx,
            "makeOinkInput sets minHeight to guard against WRAP_CONTENT collapse");
        final int pinEditIdx = dialogs.indexOf("final EditText pinEdit = makeOinkInput(");
        check(pinEditIdx >= 0, "pinEdit exists in showLanManualDialog");
        final int pinLpIdx = dialogs.indexOf("UiModels.dp(activity, 44f)", pinEditIdx);
        final int pinAddIdx = dialogs.indexOf("sheet.addView(pinEdit, pinLp);", pinEditIdx);
        check(pinLpIdx > pinEditIdx && pinAddIdx > pinLpIdx,
            "pinEdit uses explicit 44dp height LayoutParams matching ipEdit/portEdit");
        check(!dialogs.contains("sheet.addView(pinEdit, UiModels.bottomMarginLp"),
            "pinEdit must not use WRAP_CONTENT bottomMarginLp");
        final int qrUriAddIdx = dialogs.indexOf("shell.card.addView(input, inputLp);");
        check(qrUriAddIdx >= 0 && !dialogs.contains("shell.card.addView(input, UiModels.bottomMarginLp"),
            "showLanQrUriDialog input uses explicit 46dp height LayoutParams");

        final int emptyBtnRowIdx = home.indexOf("final LinearLayout btnRow = new LinearLayout(activity);");
        check(emptyBtnRowIdx >= 0, "HomeSection empty state btnRow exists");
        final int emptyBtnGravityIdx = home.indexOf("btnRow.setGravity(Gravity.CENTER);", emptyBtnRowIdx);
        final int emptyBtnLpGravityIdx = home.indexOf("btnRowLp.gravity = Gravity.CENTER_HORIZONTAL;", emptyBtnRowIdx);
        final int emptyBtnAddIdx = home.indexOf("card.addView(btnRow, btnRowLp);", emptyBtnRowIdx);
        check(emptyBtnGravityIdx > emptyBtnRowIdx && emptyBtnLpGravityIdx > emptyBtnGravityIdx
                && emptyBtnAddIdx > emptyBtnLpGravityIdx,
            "HomeSection empty state btnRow centers buttons horizontally");
    }

    public static void main(String[] args) throws IOException {
        testShouldReturnHomeOnDisconnect();
        testDisplayReconnectGraceTimeout();
        testDisplayKeyboardHelper();
        testThemePresetHexAndContrast();
        testSourceContracts();
        if (failures != 0) {
            System.exit(1);
        }
        System.out.println("all Android Step 3B UI and keyboard tests passed");
    }
}
