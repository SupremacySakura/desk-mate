package dev.deskmate.client;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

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
        checkApprox(extreme.tiltX, 90f, 1e-3f, "L10: clamped tiltRad > pi/2 tiltX");
        checkApprox(extreme.tiltY, 0f, 1e-3f, "L10: clamped tiltRad > pi/2 no orthogonal -90 flip");

        final PenRoutingLogic.TiltXY extremeUp = PenRoutingLogic.androidTiltToTiltXY(
            (float) Math.toRadians(110.0), 0f);
        checkApprox(extremeUp.tiltX, 0f, 1e-3f, "L10: extreme orientation=0 tiltX stays 0");
        checkApprox(extremeUp.tiltY, -90f, 1e-3f, "L10: extreme orientation=0 tiltY clamped -90");

        final PenRoutingLogic.TiltXY negativeTilt = PenRoutingLogic.androidTiltToTiltXY(-0.5f, 1.0f);
        checkApprox(negativeTilt.tiltX, 0f, 1e-4f, "L10: negative tiltRad clamped to 0 tiltX");
        checkApprox(negativeTilt.tiltY, 0f, 1e-4f, "L10: negative tiltRad clamped to 0 tiltY");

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

        // L11: surfaceRect validation rejects NaN/Inf/non-positive dimensions
        check(PenRoutingLogic.isValidSurfaceRect(new PenRoutingLogic.SurfaceRect(0f, 0f, 100f, 50f)),
            "valid surface rect");
        check(!PenRoutingLogic.isValidSurfaceRect(null), "null surface rect invalid");
        check(!PenRoutingLogic.isValidSurfaceRect(new PenRoutingLogic.SurfaceRect(0f, 0f, Float.NaN, 50f)),
            "L11: NaN width surface rect invalid");
        check(!PenRoutingLogic.isValidSurfaceRect(new PenRoutingLogic.SurfaceRect(0f, 0f, 100f, Float.NaN)),
            "L11: NaN height surface rect invalid");
        check(!PenRoutingLogic.isValidSurfaceRect(new PenRoutingLogic.SurfaceRect(Float.NaN, 0f, 100f, 50f)),
            "L11: NaN left surface rect invalid");
        check(!PenRoutingLogic.isValidSurfaceRect(new PenRoutingLogic.SurfaceRect(0f, 0f, 0f, 50f)),
            "L11: zero width surface rect invalid");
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
        check(router.shouldSuppressFingerTouch(1499L), "449ms after up still suppresses");
        check(!router.shouldSuppressFingerTouch(1500L), "450ms after up releases palm rejection");

        router.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_HOVER_ENTER, 1300L);
        router.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_HOVER_MOVE, 1350L);
        check(router.shouldSuppressFingerTouch(1355L), "hover move refreshes suppression");
        router.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_HOVER_EXIT, 1360L);
        check(router.shouldSuppressFingerTouch(1809L), "449ms after hover exit suppresses");
        check(!router.shouldSuppressFingerTouch(1810L), "450ms after hover exit releases");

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

        // M6: hover recovery clears stale penDown by emitting PEN_PHASE_UP first
        final PenRoutingLogic m6Router = new PenRoutingLogic();
        m6Router.setSoftwareEraser(true);
        m6Router.setSoftwareBarrelSecondary(true);
        m6Router.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_DOWN, 2000L);
        check(m6Router.isPenDown(), "M6: penDown active before hover recovery");
        final List<int[]> packets = new ArrayList<>();
        final PenRoutingLogic.PenPacketSink sink =
            (phase, f, nx, ny, pr, tx, ty, tw) -> packets.add(new int[] { phase, f });
        final boolean recovered = m6Router.recoverStalePenDownForHover(
            true, false, false, false, 0.5f, 0.5f, 0f, 0f, 2010L, sink);
        check(recovered, "M6: stale penDown recovered");
        check(!m6Router.isPenDown(), "M6: penDown cleared by hover recovery");
        check(packets.size() == 1 && packets.get(0)[0] == PenRoutingLogic.PEN_PHASE_UP,
            "M6: hover recovery emits PEN_PHASE_UP");

        // M6: cancelIfActive clears softwareBarrelSecondary and omits stale software flags
        packets.clear();
        m6Router.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_DOWN, 2020L);
        check(m6Router.cancelIfActive(true, 2030L, sink), "M6: cancelIfActive runs when active");
        check(!m6Router.isSoftwareBarrelSecondaryEnabled(),
            "M6: cancelIfActive clears softwareBarrelSecondary");
        check(!m6Router.isPenDown() && !m6Router.isPenInRange(), "M6: cancelIfActive clears pen state");
        check(packets.size() == 2
                && packets.get(0)[0] == PenRoutingLogic.PEN_PHASE_UP
                && packets.get(1)[0] == PenRoutingLogic.PEN_PHASE_CANCEL,
            "M6: cancelIfActive emits UP then CANCEL when penDown");
        for (final int[] pkt : packets) {
            check((pkt[1] & PenRoutingLogic.PEN_FLAG_ERASER) == 0,
                "M6: cancel frame omits stale software ERASER flag");
            check((pkt[1] & PenRoutingLogic.PEN_FLAG_BARREL_SECONDARY) == 0,
                "M6: cancel frame omits stale software BARREL_SECONDARY flag");
            check((pkt[1] & PenRoutingLogic.PEN_FLAG_DRAWING_TABLET_SURFACE) != 0,
                "M6: cancel frame keeps DRAWING_TABLET_SURFACE flag");
        }
        // Also clears softwareBarrelSecondary even when pen is not in range or down
        m6Router.setSoftwareBarrelSecondary(true);
        check(!m6Router.cancelIfActive(false, 2040L, sink), "M6: no packets when inactive");
        check(!m6Router.isSoftwareBarrelSecondaryEnabled(),
            "M6: softwareBarrelSecondary still cleared when inactive");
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

    private static void testHardeningAndBindingsRegression() {
        // M5: deep nesting (> 32) falls back to defaults without StackOverflowError
        final StringBuilder deep = new StringBuilder();
        for (int i = 0; i < 64; ++i) {
            deep.append('[');
        }
        for (int i = 0; i < 64; ++i) {
            deep.append(']');
        }
        final TabletExpressKeys.Config deepCfg = TabletExpressKeys.parseConfigJson(deep.toString());
        check(deepCfg.profiles.size() == 3, "M5: deep nested JSON falls back cleanly");

        // M5: oversized JSON (> 256 KiB) rejected cleanly
        final StringBuilder huge = new StringBuilder(270 * 1024);
        huge.append("{\"schemaVersion\":1,\"profiles\":[],\"pad\":\"");
        for (int i = 0; i < 265 * 1024; ++i) {
            huge.append('a');
        }
        huge.append("\"}");
        check(TabletExpressKeys.parseConfigJson(huge.toString()).profiles.size() == 3,
            "M5: oversized JSON falls back cleanly");

        // M5: fractional schemaVersion rejected; out-of-int-range hidUsage/modMask rejected
        check(TabletExpressKeys.parseConfigJson("{\"schemaVersion\":1.4,\"profiles\":[]}").profiles.size() == 3,
            "M5: fractional schemaVersion rejected");
        final String badIntJson = "{\"schemaVersion\":1,\"activeProfileId\":\"custom_num\","
            + "\"profiles\":[{\"id\":\"custom_num\",\"name\":\"NumTest\",\"isBuiltIn\":false,"
            + "\"keys\":[{\"id\":\"k1\",\"label\":\"K1\",\"actionType\":\"key_tap\","
            + "\"usePrimaryMod\":false,\"modMask\":4294967297,\"hidUsage\":4294967297,\"repeatOnHold\":false},"
            + "{\"id\":\"k2\",\"label\":\"K2\",\"actionType\":\"key_tap\","
            + "\"usePrimaryMod\":false,\"modMask\":16.5,\"hidUsage\":29.4,\"repeatOnHold\":false}]}]}";
        final TabletExpressKeys.Config badIntCfg = TabletExpressKeys.parseConfigJson(badIntJson);
        final TabletExpressKeys.Profile numProf = TabletExpressKeys.getActiveProfile(badIntCfg);
        check("custom_num".equals(numProf.id), "M5: profile parsed while invalid ints repaired");
        check(numProf.keys.get(0).hidUsage == TabletExpressKeys.HID_KEY_Z
                && numProf.keys.get(0).modMask == 0,
            "M5: out-of-int-range hidUsage/modMask rejected without wraparound");
        check(numProf.keys.get(1).hidUsage == TabletExpressKeys.HID_KEY_Z
                && numProf.keys.get(1).modMask == 0,
            "M5: fractional hidUsage/modMask rejected");

        // L11: 12 custom profiles JSON still preserves all 3 built-in profiles within MAX_PROFILES
        final StringBuilder twelveCustom = new StringBuilder();
        twelveCustom.append("{\"schemaVersion\":1,\"activeProfileId\":\"c1\",\"profiles\":[");
        for (int i = 1; i <= 12; ++i) {
            if (i > 1) twelveCustom.append(',');
            twelveCustom.append("{\"id\":\"c").append(i).append("\",\"name\":\"Custom ").append(i)
                .append("\",\"isBuiltIn\":false,\"keys\":[]}");
        }
        twelveCustom.append("]}");
        final TabletExpressKeys.Config cappedCfg = TabletExpressKeys.parseConfigJson(twelveCustom.toString());
        check(cappedCfg.profiles.size() == TabletExpressKeys.MAX_PROFILES,
            "L11: 12 custom JSON caps total at MAX_PROFILES=12");
        int builtInCount = 0;
        for (final TabletExpressKeys.Profile p : cappedCfg.profiles) {
            if (p.isBuiltIn) ++builtInCount;
        }
        check(builtInCount == 3, "L11: all 3 built-in profiles preserved alongside custom profiles");

        // L11: invalid signed unicode escape (u+041) rejected
        final String badUnicode = "{\"schemaVersion\":1,\"profiles\":[{\"id\":\"c1\",\"name\":\"\\u+041\",\"keys\":[]}]}";
        final TabletExpressKeys.Config badUniCfg = TabletExpressKeys.parseConfigJson(badUnicode);
        check(badUniCfg.profiles.size() == 3 && "通用绘画".equals(badUniCfg.profiles.get(0).name),
            "L11: invalid signed unicode escape rejected and falls back to default");

        // L11: duplicate fallback slotId deduplicated
        final String dupSlotJson = "{\"schemaVersion\":1,\"activeProfileId\":\"dup_slots\","
            + "\"profiles\":[{\"id\":\"dup_slots\",\"name\":\"DupSlots\",\"isBuiltIn\":false,\"keys\":["
            + "{\"id\":\"slot_2_1\",\"label\":\"A\",\"actionType\":\"key_tap\",\"usePrimaryMod\":false,\"modMask\":0,\"hidUsage\":4,\"repeatOnHold\":false},"
            + "{\"id\":\"\",\"label\":\"B\",\"actionType\":\"key_tap\",\"usePrimaryMod\":false,\"modMask\":0,\"hidUsage\":5,\"repeatOnHold\":false}"
            + "]}]}";
        final TabletExpressKeys.Config dupSlotCfg = TabletExpressKeys.parseConfigJson(dupSlotJson);
        final TabletExpressKeys.Profile dupSlotProf = TabletExpressKeys.getActiveProfile(dupSlotCfg);
        final Set<String> slotIds = new HashSet<>();
        for (final TabletExpressKeys.KeySlot ks : dupSlotProf.keys) {
            slotIds.add(ks.id);
        }
        check(slotIds.size() == dupSlotProf.keys.size(), "L11: fallback slotId deduplicated");

        // H4: actionType switching normalization
        final TabletExpressKeys.KeySlot holdModSlot = new TabletExpressKeys.KeySlot(
            "s1", "Shift", TabletExpressKeys.ACTION_KEY_HOLD, false, 0,
            TabletExpressKeys.HID_KEY_LSHIFT, false, null);
        TabletExpressKeys.applyActionTypeChange(holdModSlot, TabletExpressKeys.ACTION_KEY_TAP);
        check(holdModSlot.hidUsage == TabletExpressKeys.HID_KEY_Z,
            "H4: key_hold modifier -> key_tap resets illegal modifier usage to Z");

        final TabletExpressKeys.KeySlot tapPrimarySlot = new TabletExpressKeys.KeySlot(
            "s2", "Undo", TabletExpressKeys.ACTION_KEY_TAP, true, TabletExpressKeys.HID_MOD_SHIFT,
            TabletExpressKeys.HID_KEY_Z, false, null);
        TabletExpressKeys.applyActionTypeChange(tapPrimarySlot, TabletExpressKeys.ACTION_KEY_HOLD);
        check(!tapPrimarySlot.usePrimaryMod && tapPrimarySlot.hidUsage == TabletExpressKeys.HID_KEY_Z,
            "H4: key_tap -> key_hold never leaves both usePrimaryMod=true and hidUsage!=0");
        check(tapPrimarySlot.modMask == 0 && !tapPrimarySlot.repeatOnHold,
            "H4: key_tap -> key_hold clears modMask and repeatOnHold");

        final TabletExpressKeys.KeySlot tapPrimaryZero = new TabletExpressKeys.KeySlot(
            "s3", "Pri", TabletExpressKeys.ACTION_KEY_TAP, true, 0, 0, false, null);
        TabletExpressKeys.applyActionTypeChange(tapPrimaryZero, TabletExpressKeys.ACTION_KEY_HOLD);
        check(tapPrimaryZero.usePrimaryMod && tapPrimaryZero.hidUsage == 0,
            "H4: key_tap(primary,0) -> key_hold preserves primary hold cleanly");

        // H4: Windows winOverride rendering & materialization on edit
        final TabletExpressKeys.KeySlot winRedo =
            TabletExpressKeys.createDefaultConfig().profiles.get(0).keys.get(1);
        check(!TabletExpressKeys.effectiveTapUsePrimaryMod(winRedo, false),
            "H4: Windows effective redo usePrimaryMod is false");
        check(TabletExpressKeys.effectiveTapModMask(winRedo, false) == TabletExpressKeys.HID_MOD_CTRL,
            "H4: Windows effective redo modMask is CTRL");
        check(TabletExpressKeys.effectiveTapHidUsage(winRedo, false) == TabletExpressKeys.HID_KEY_Y,
            "H4: Windows effective redo hidUsage is Y");
        final TabletExpressKeys.KeySlot editedWinRedo = TabletExpressKeys.cloneSlot(winRedo);
        TabletExpressKeys.materializeWinOverrideIfNeeded(editedWinRedo, false);
        editedWinRedo.modMask |= TabletExpressKeys.HID_MOD_SHIFT;
        check(editedWinRedo.winOverride == null, "H4: winOverride cleared after materialization");
        check("Ctrl+Shift+Y".equals(TabletExpressKeys.formatShortcut(editedWinRedo, false)),
            "H4: editing Windows Redo mutates Ctrl+Y into Ctrl+Shift+Y");
    }

    private static void testPenCoordinateStabilization() {
        final PenRoutingLogic logic = new PenRoutingLogic();
        logic.resolveAndTrackNorm(PenRoutingLogic.PEN_PHASE_HOVER_ENTER, 0.62f, 0.38f);
        logic.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_HOVER_ENTER, 100L);

        // HoverExit with bogus (0, 0) must ignore incoming coordinates and preserve (0.62, 0.38)
        final PenRoutingLogic.ResolvedNorm exitNorm =
            logic.resolveAndTrackNorm(PenRoutingLogic.PEN_PHASE_HOVER_EXIT, 0f, 0f);
        check(exitNorm.reusedLast, "HoverExit reuses last valid norm");
        checkApprox(exitNorm.nx, 0.62f, 1e-4f, "HoverExit preserves lastNormX");
        checkApprox(exitNorm.ny, 0.38f, 1e-4f, "HoverExit preserves lastNormY");
        checkApprox(logic.getLastNormX(), 0.62f, 1e-4f, "HoverExit does not overwrite lastNormX");
        checkApprox(logic.getLastNormY(), 0.38f, 1e-4f, "HoverExit does not overwrite lastNormY");

        // Cancel with bogus (0, 0) must also preserve last valid coordinates
        logic.resolveAndTrackNorm(PenRoutingLogic.PEN_PHASE_DOWN, 0.62f, 0.38f);
        logic.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_DOWN, 110L);
        final PenRoutingLogic.ResolvedNorm cancelNorm =
            logic.resolveAndTrackNorm(PenRoutingLogic.PEN_PHASE_CANCEL, 0f, 0f);
        check(cancelNorm.reusedLast, "Cancel reuses last valid norm");
        checkApprox(cancelNorm.nx, 0.62f, 1e-4f, "Cancel preserves lastNormX");
        checkApprox(cancelNorm.ny, 0.38f, 1e-4f, "Cancel preserves lastNormY");
        logic.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_CANCEL, 120L);

        // Active stroke: normal small slide on Up is preserved
        logic.resolveAndTrackNorm(PenRoutingLogic.PEN_PHASE_DOWN, 0.50f, 0.50f);
        logic.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_DOWN, 200L);
        logic.resolveAndTrackNorm(PenRoutingLogic.PEN_PHASE_MOVE, 0.60f, 0.40f);
        logic.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_MOVE, 210L);
        final PenRoutingLogic.ResolvedNorm smallSlideUp =
            logic.resolveAndTrackNorm(PenRoutingLogic.PEN_PHASE_UP, 0.63f, 0.42f);
        check(!smallSlideUp.reusedLast, "Normal small Up slide is allowed");
        checkApprox(smallSlideUp.nx, 0.63f, 1e-4f, "Small Up slide nx");
        checkApprox(smallSlideUp.ny, 0.42f, 1e-4f, "Small Up slide ny");
        logic.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_UP, 220L);

        // Active stroke: large jump on Up (e.g. to (0, 0) or far corner) reuses last Move point
        logic.resolveAndTrackNorm(PenRoutingLogic.PEN_PHASE_DOWN, 0.60f, 0.40f);
        logic.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_DOWN, 300L);
        final PenRoutingLogic.ResolvedNorm largeJumpUp =
            logic.resolveAndTrackNorm(PenRoutingLogic.PEN_PHASE_UP, 0.0f, 0.0f);
        check(largeJumpUp.reusedLast, "Large jump Up is stabilized to last valid norm");
        checkApprox(largeJumpUp.nx, 0.60f, 1e-4f, "Large jump Up preserves x");
        checkApprox(largeJumpUp.ny, 0.40f, 1e-4f, "Large jump Up preserves y");
        logic.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_UP, 310L);

        // Active stroke near top-left: origin corner snap (0.04, 0.04) -> (0, 0) is also caught
        logic.resolveAndTrackNorm(PenRoutingLogic.PEN_PHASE_DOWN, 0.04f, 0.04f);
        logic.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_DOWN, 400L);
        final PenRoutingLogic.ResolvedNorm cornerSnapUp =
            logic.resolveAndTrackNorm(PenRoutingLogic.PEN_PHASE_UP, 0.0f, 0.0f);
        check(cornerSnapUp.reusedLast, "Origin corner snap Up is stabilized");
        checkApprox(cornerSnapUp.nx, 0.04f, 1e-4f, "Origin corner snap Up preserves x");
        checkApprox(cornerSnapUp.ny, 0.04f, 1e-4f, "Origin corner snap Up preserves y");
    }

    public static void main(String[] args) {
        testTiltConversion();
        testActiveRectAndNormalization();
        testPalmRejectionAndFlags();
        testExpressKeysProfilesAndJsonRepair();
        testHardeningAndBindingsRegression();
        testPenCoordinateStabilization();
        if (failures != 0) {
            System.err.println(failures + " Android drawing tablet logic test(s) failed");
            System.exit(1);
        }
        System.out.println("all Android drawing tablet logic tests passed");
    }
}
