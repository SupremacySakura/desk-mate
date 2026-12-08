package dev.deskmate.client;

import java.util.List;

/**
 * Pure Java 17 host-side unit tests for DeskMate Android Drawing Tablet math,
 * 150 ms palm-rejection state machine, and ExpressKeys multi-profile JSON engine.
 * Executed via apps/common/tests/run_android_logic_test.sh with zero Android stubs.
 */
public final class DrawingTabletLogicTest {
    private static int failures = 0;

    private static void check(boolean condition, String msg) {
        if (!condition) {
            System.err.println("FAIL: " + msg);
            ++failures;
        }
    }

    private static void checkApprox(float actual, float expected, float eps, String msg) {
        if (!Float.isFinite(actual) || Math.abs(actual - expected) > eps) {
            System.err.println("FAIL: " + msg + " (expected=" + expected + ", actual=" + actual + ")");
            ++failures;
        }
    }

    private static void testTiltConversion() {
        final PenRoutingLogic.TiltXY zero = PenRoutingLogic.androidTiltToTiltXY(0f, 0f);
        checkApprox(zero.tiltX, 0f, 1e-4f, "tilt=0 tiltX");
        checkApprox(zero.tiltY, 0f, 1e-4f, "tilt=0 tiltY");

        // orientation=0 in Android means pen tip points top (-Y) => tiltY = -tiltDeg, tiltX = 0
        final float tilt30 = (float) Math.toRadians(30.0);
        final PenRoutingLogic.TiltXY upTilt = PenRoutingLogic.androidTiltToTiltXY(tilt30, 0f);
        checkApprox(upTilt.tiltX, 0f, 1e-3f, "orientation=0 tiltX");
        checkApprox(upTilt.tiltY, -30f, 1e-3f, "orientation=0 tiltY");

        // orientation=+PI/2 means pen tilted toward +X => tiltX = +30, tiltY = 0
        final PenRoutingLogic.TiltXY rightTilt = PenRoutingLogic.androidTiltToTiltXY(
            tilt30, (float) (Math.PI / 2.0));
        checkApprox(rightTilt.tiltX, 30f, 1e-3f, "orientation=PI/2 tiltX");
        checkApprox(rightTilt.tiltY, 0f, 1e-3f, "orientation=PI/2 tiltY");

        // Non-finite guards & clamping
        final PenRoutingLogic.TiltXY nanTilt = PenRoutingLogic.androidTiltToTiltXY(Float.NaN, 0f);
        checkApprox(nanTilt.tiltX, 0f, 1e-4f, "NaN tiltX");
        checkApprox(nanTilt.tiltY, 0f, 1e-4f, "NaN tiltY");

        final PenRoutingLogic.TiltXY infTilt = PenRoutingLogic.androidTiltToTiltXY(0.5f, Float.POSITIVE_INFINITY);
        checkApprox(infTilt.tiltX, 0f, 1e-4f, "Inf tiltX");

        final PenRoutingLogic.TiltXY extreme = PenRoutingLogic.androidTiltToTiltXY(
            (float) Math.toRadians(110.0), (float) (Math.PI / 2.0));
        check(extreme.tiltX >= -90f && extreme.tiltX <= 90f, "clamped tiltX");
        check(extreme.tiltY >= -90f && extreme.tiltY <= 90f, "clamped tiltY");

        checkApprox(PenRoutingLogic.normalizeTwist(-30f), 330f, 1e-4f, "twist -30 -> 330");
        checkApprox(PenRoutingLogic.normalizeTwist(405f), 45f, 1e-4f, "twist 405 -> 45");
        checkApprox(PenRoutingLogic.normalizeTwist(Float.NaN), 0f, 1e-4f, "twist NaN -> 0");
    }

    private static void testActiveRectAndNormalization() {
        // 16:10 tablet canvas mapping 16:9 target (2560x1440) with 14px inset
        final PenRoutingLogic.SurfaceRect propWide = PenRoutingLogic.computeTabletActiveRect(
            1628f, 1028f, 2560, 1440, true, 14f);
        checkApprox(propWide.left, 14f, 1e-3f, "prop wide left");
        checkApprox(propWide.width, 1600f, 1e-3f, "prop wide width");
        checkApprox(propWide.height, 900f, 1e-2f, "prop wide height 16:9");
        checkApprox(propWide.top, 14f + (1000f - 900f) * 0.5f, 1e-2f, "prop wide top centered");

        // Portrait target (1080x1920) on landscape canvas (1628x1028) -> centered horizontally
        final PenRoutingLogic.SurfaceRect propTall = PenRoutingLogic.computeTabletActiveRect(
            1628f, 1028f, 1080, 1920, true, 14f);
        checkApprox(propTall.top, 14f, 1e-3f, "prop tall top");
        checkApprox(propTall.height, 1000f, 1e-3f, "prop tall height");
        checkApprox(propTall.width, 1000f * (1080f / 1920f), 1e-1f, "prop tall width");
        checkApprox(propTall.left, 14f + (1600f - propTall.width) * 0.5f, 1e-2f, "prop tall left centered");

        // Stretch mode fills full usable area regardless of target aspect ratio
        final PenRoutingLogic.SurfaceRect stretched = PenRoutingLogic.computeTabletActiveRect(
            1628f, 1028f, 1080, 1920, false, 14f);
        checkApprox(stretched.left, 14f, 1e-3f, "stretch left");
        checkApprox(stretched.top, 14f, 1e-3f, "stretch top");
        checkApprox(stretched.width, 1600f, 1e-3f, "stretch width");
        checkApprox(stretched.height, 1000f, 1e-3f, "stretch height");

        // Normalization & out-of-bounds clamping
        checkApprox(PenRoutingLogic.normalizeCoord(14f, 14f, 1600f), 0f, 1e-4f, "norm min");
        checkApprox(PenRoutingLogic.normalizeCoord(814f, 14f, 1600f), 0.5f, 1e-4f, "norm mid");
        checkApprox(PenRoutingLogic.normalizeCoord(1614f, 14f, 1600f), 1f, 1e-4f, "norm max");
        checkApprox(PenRoutingLogic.normalizeCoord(0f, 14f, 1600f), 0f, 1e-4f, "norm clamp low");
        checkApprox(PenRoutingLogic.normalizeCoord(2000f, 14f, 1600f), 1f, 1e-4f, "norm clamp high");
        checkApprox(PenRoutingLogic.normalizeCoord(Float.NaN, 0f, 100f), 0f, 1e-4f, "norm NaN");
    }

    private static void testPalmRejectionAndFlags() {
        final PenRoutingLogic router = new PenRoutingLogic();
        check(!router.shouldSuppressFingerTouch(1000L), "initially not suppressing");

        router.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_HOVER_ENTER, 1000L);
        check(router.isPenInRange(), "hover enter -> inRange");
        check(!router.isPenDown(), "hover enter -> !penDown");
        check(router.shouldSuppressFingerTouch(1005L), "hover suppresses finger");

        router.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_DOWN, 1010L);
        check(router.isPenDown(), "down -> penDown");
        check(router.shouldSuppressFingerTouch(1010L), "down suppresses finger");

        router.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_UP, 1050L);
        check(!router.isPenDown(), "up -> !penDown");
        check(router.shouldSuppressFingerTouch(1100L), "50ms after up still suppresses");
        check(router.shouldSuppressFingerTouch(1199L), "149ms after up still suppresses");
        check(!router.shouldSuppressFingerTouch(1200L), "150ms after up releases palm rejection");

        router.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_HOVER_ENTER, 1300L);
        router.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_HOVER_EXIT, 1310L);
        check(router.shouldSuppressFingerTouch(1400L), "90ms after hover exit suppresses");
        check(!router.shouldSuppressFingerTouch(1460L), "150ms after hover exit releases");

        router.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_DOWN, 1500L);
        router.resetState();
        check(!router.shouldSuppressFingerTouch(1510L), "resetState clears suppression");

        router.setSoftwareEraser(true);
        router.setSoftwareBarrelSecondary(true);
        final int flags = router.buildFlags(true, true, true, false, false, false);
        check((flags & PenRoutingLogic.PEN_FLAG_IN_RANGE) != 0, "flag IN_RANGE");
        check((flags & PenRoutingLogic.PEN_FLAG_TIP_DOWN) != 0, "flag TIP_DOWN");
        check((flags & PenRoutingLogic.PEN_FLAG_DRAWING_TABLET_SURFACE) != 0, "flag TABLET_SURFACE");
        check((flags & PenRoutingLogic.PEN_FLAG_ERASER) != 0, "flag software ERASER");
        check((flags & PenRoutingLogic.PEN_FLAG_BARREL_SECONDARY) != 0, "flag software BARREL_SECONDARY");
    }

    private static void testExpressKeysProfilesAndJsonRepair() {
        final TabletExpressKeys.Config def = TabletExpressKeys.createDefaultConfig();
        check(def.schemaVersion == TabletExpressKeys.SCHEMA_VERSION, "schemaVersion == 1");
        check(def.profiles.size() == 3, "3 built-in profiles");
        check("general_drawing".equals(def.activeProfileId), "default active profile");
        check(def.profiles.get(0).keys.size() == 9, "paint profile has 9 slots");
        check(def.profiles.get(1).keys.size() == 7, "notes profile has 7 slots");
        check(def.profiles.get(2).keys.size() == 8, "design profile has 8 slots");

        // Built-in redo uses winOverride (Shift+Cmd+Z on macOS, Ctrl+Y on Windows)
        final TabletExpressKeys.KeySlot redo = def.profiles.get(0).keys.get(1);
        check("redo".equals(redo.id), "slot 1 is redo");
        check(TabletExpressKeys.formatShortcut(redo, true).equals("\u21E7\u2318Z"),
            "macOS redo shortcut format");
        check(TabletExpressKeys.formatShortcut(redo, false).equals("Ctrl+Y"),
            "Windows redo shortcut format");

        // JSON round-trip with Unicode & quote escaping
        final TabletExpressKeys.Config renamed = TabletExpressKeys.renameProfileInConfig(
            def, "general_drawing", "PS \"插画\"");
        check("PS \"插画\"".equals(renamed.profiles.get(0).name), "built-in profile rename allowed");
        final String json = TabletExpressKeys.serializeConfig(renamed);
        final TabletExpressKeys.Config parsed = TabletExpressKeys.parseConfigJson(json);
        check(parsed.profiles.size() == 3, "round-trip profile count");
        check("PS \"插画\"".equals(parsed.profiles.get(0).name), "round-trip escaped quote name");
        check(parsed.profiles.get(0).keys.get(1).winOverride != null, "round-trip preserves winOverride");
        check(parsed.profiles.get(0).keys.get(3).repeatOnHold, "round-trip preserves repeatOnHold");

        // Corrupt JSON recovery
        check(TabletExpressKeys.parseConfigJson("").profiles.size() == 3, "empty json -> default");
        check(TabletExpressKeys.parseConfigJson("{bad").profiles.size() == 3, "malformed json -> default");
        check(TabletExpressKeys.parseConfigJson("{\"schemaVersion\":99,\"profiles\":[]}").profiles.size() == 3,
            "wrong schemaVersion -> default");

        // Partial built-in restoration & empty slot repair
        final String partialJson = "{\"schemaVersion\":1,\"activeProfileId\":\"missing\","
            + "\"profiles\":[{\"id\":\"custom_1\",\"name\":\"Blender\",\"isBuiltIn\":false,\"keys\":[]}]}";
        final TabletExpressKeys.Config repaired = TabletExpressKeys.parseConfigJson(partialJson);
        check(repaired.profiles.size() == 4, "partial repair keeps custom + restores 3 built-ins");
        TabletExpressKeys.Profile customFound = null;
        for (final TabletExpressKeys.Profile p : repaired.profiles) {
            if ("custom_1".equals(p.id)) {
                customFound = p;
                break;
            }
        }
        check(customFound != null && customFound.keys.size() == 1, "empty custom keys repaired to MIN_SLOTS=1");

        // Profile create / duplicate / cap at MAX_PROFILES (12) / delete / restore
        TabletExpressKeys.Config working = TabletExpressKeys.createBlankProfileInConfig(renamed, null);
        check(working.profiles.size() == 4, "blank profile added");
        check(TabletExpressKeys.getActiveProfile(working).keys.size() == 1, "blank starts with 1 key");

        working = TabletExpressKeys.duplicateProfileInConfig(
            working, "general_drawing", null);
        check(working.profiles.size() == 5, "duplicated profile added");
        final String dupId = working.activeProfileId;

        // Restore single built-in restores factory name without deleting custom profiles
        working = TabletExpressKeys.restoreSingleBuiltInProfile(
            working, "general_drawing");
        check("通用绘画".equals(working.profiles.get(0).name), "single restore resets built-in name");
        check(working.profiles.size() == 5, "single restore keeps custom profiles");

        // Restore all built-ins preserves custom profiles
        working = TabletExpressKeys.renameProfileInConfig(
            working, "notes_annotation", "Custom Notes");
        working = TabletExpressKeys.restoreAllBuiltInProfiles(working);
        check("笔记批注".equals(working.profiles.get(1).name), "restoreAll resets built-in");
        check(working.profiles.size() == 5, "restoreAll preserves custom profiles");

        // Built-in delete is blocked; custom delete succeeds
        final int beforeDelBuiltIn = working.profiles.size();
        working = TabletExpressKeys.deleteCustomProfileInConfig(
            working, "general_drawing");
        check(working.profiles.size() == beforeDelBuiltIn, "cannot delete built-in profile");
        working = TabletExpressKeys.deleteCustomProfileInConfig(working, dupId);
        check(working.profiles.size() == beforeDelBuiltIn - 1, "deleted custom profile");

        // Cap at MAX_PROFILES = 12
        for (int i = 0; i < 20; ++i) {
            working = TabletExpressKeys.createBlankProfileInConfig(working, null);
        }
        check(working.profiles.size() == TabletExpressKeys.MAX_PROFILES, "profile count capped at 12");

        // Slot list helpers & HID primary modifier mask
        final List<TabletExpressKeys.KeySlot> slots =
            TabletExpressKeys.createDefaultConfig().profiles.get(0).keys;
        check(TabletExpressKeys.keyShortLabel(TabletExpressKeys.HID_KEY_LBRACKET, true, false).equals("["),
            "left bracket label");
        final TabletExpressKeys.KeySlot undoSlot = slots.get(0);
        check((TabletExpressKeys.resolveEffectiveTap(undoSlot, true).modMask
            & TabletExpressKeys.HID_MOD_META) != 0, "mac primary mod resolves to HID_MOD_META");
        check((TabletExpressKeys.resolveEffectiveTap(undoSlot, false).modMask
            & TabletExpressKeys.HID_MOD_CTRL) != 0, "win primary mod resolves to HID_MOD_CTRL");
        check(TabletExpressKeys.resolveHoldUsage(
                new TabletExpressKeys.KeySlot("hold", "Cmd", TabletExpressKeys.ACTION_KEY_HOLD,
                    true, 0, 0, false, null), true) == TabletExpressKeys.HID_KEY_LMETA,
            "mac primary hold resolves to HID_KEY_LMETA");
        check(TabletExpressKeys.resolveHoldUsage(
                new TabletExpressKeys.KeySlot("hold", "Ctrl", TabletExpressKeys.ACTION_KEY_HOLD,
                    true, 0, 0, false, null), false) == TabletExpressKeys.HID_KEY_LCTRL,
            "win primary hold resolves to HID_KEY_LCTRL");
        check(slots.size() >= TabletExpressKeys.MIN_SLOTS && slots.size() <= TabletExpressKeys.MAX_SLOTS,
            "slot bounds check");
    }

    public static void main(String[] args) {
        testTiltConversion();
        testActiveRectAndNormalization();
        testPalmRejectionAndFlags();
        testExpressKeysProfilesAndJsonRepair();
        if (failures != 0) {
            System.err.println(failures + " Android drawing tablet logic test(s) failed");
            System.exit(1);
        }
        System.out.println("all Android drawing tablet logic tests passed");
    }
}
