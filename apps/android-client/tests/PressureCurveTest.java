package dev.deskmate.client;

/**
 * Pure Java 17 host-side unit tests for PressureCurve (3 presets, custom Bezier,
 * monotonicity, NaN/Inf/out-of-bounds clamping, strict JSON serialization/deserialization
 * fault tolerance, and PenRoutingLogic pressure mapping integration).
 */
public final class PressureCurveTest {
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

    private static void testPresetsAndEndpoints() {
        final PressureCurve linear = new PressureCurve(PressureCurve.createPresetConfig(PressureCurve.MODE_LINEAR));
        checkApprox(linear.evaluate(0f), 0f, 1e-6f, "linear 0 -> 0");
        checkApprox(linear.evaluate(1f), 1f, 1e-6f, "linear 1 -> 1");
        checkApprox(linear.evaluate(0.25f), 0.25f, 1e-4f, "linear 0.25 -> 0.25");
        checkApprox(linear.evaluate(0.5f), 0.5f, 1e-4f, "linear 0.5 -> 0.5");
        checkApprox(linear.evaluate(0.75f), 0.75f, 1e-4f, "linear 0.75 -> 0.75");

        final PressureCurve soft = new PressureCurve(PressureCurve.createPresetConfig(PressureCurve.MODE_SOFT));
        checkApprox(soft.evaluate(0f), 0f, 1e-6f, "soft 0 -> 0");
        checkApprox(soft.evaluate(1f), 1f, 1e-6f, "soft 1 -> 1");
        check(soft.evaluate(0.25f) > 0.25f, "soft boosts low pressure");
        check(soft.evaluate(0.5f) > 0.5f, "soft boosts mid pressure");

        final PressureCurve firm = new PressureCurve(PressureCurve.createPresetConfig(PressureCurve.MODE_FIRM));
        checkApprox(firm.evaluate(0f), 0f, 1e-6f, "firm 0 -> 0");
        checkApprox(firm.evaluate(1f), 1f, 1e-6f, "firm 1 -> 1");
        check(firm.evaluate(0.25f) < 0.25f, "firm attenuates low pressure");
        check(firm.evaluate(0.5f) < 0.5f, "firm attenuates mid pressure");

        // Soft > Linear > Firm for interior points
        for (int i = 1; i < 20; ++i) {
            final float x = i / 20f;
            check(soft.evaluate(x) > linear.evaluate(x) && linear.evaluate(x) > firm.evaluate(x),
                "ordering soft > linear > firm at x=" + x);
        }
    }

    private static void testMonotonicityAndBounds() {
        final String[] modes = {
            PressureCurve.MODE_SOFT, PressureCurve.MODE_LINEAR, PressureCurve.MODE_FIRM
        };
        for (final String mode : modes) {
            final PressureCurve curve = new PressureCurve(PressureCurve.createPresetConfig(mode));
            float prev = -1f;
            for (int i = 0; i <= 500; ++i) {
                final float x = i / 500f;
                final float y = curve.evaluate(x);
                check(Float.isFinite(y) && y >= 0f && y <= 1f, mode + " output within [0,1]");
                check(y >= prev - 1e-6f, mode + " monotonically non-decreasing at x=" + x);
                prev = y;
            }
        }

        // Custom curve with extreme x1=0.95, x2=0.05 still keeps x(t) strictly monotonic and valid output
        final PressureCurve.Config extremeX = PressureCurve.createCustomConfig(1.5, 0.2, -0.5, 0.8);
        check(Math.abs(extremeX.x1 - PressureCurve.MAX_X) < 1e-6, "x1 clamped to 0.95");
        check(Math.abs(extremeX.x2 - PressureCurve.MIN_X) < 1e-6, "x2 clamped to 0.05");
        final PressureCurve extremeCurve = new PressureCurve(extremeX);
        checkApprox(extremeCurve.evaluate(0f), 0f, 1e-6f, "custom extreme 0 -> 0");
        checkApprox(extremeCurve.evaluate(1f), 1f, 1e-6f, "custom extreme 1 -> 1");
        float prevY = -1f;
        for (int i = 0; i <= 200; ++i) {
            final float x = i / 200f;
            final float y = extremeCurve.evaluate(x);
            check(Float.isFinite(y) && y >= 0f && y <= 1f, "custom extreme output within [0,1]");
            check(y >= prevY - 1e-5f, "custom extreme monotonic at x=" + x);
            prevY = y;
        }

        // Non-convex control points (y1=1.0, y2=0.0): y'(t) = 3(1-2t)^2 >= 0 so curve remains monotonic
        final PressureCurve nonConvex = new PressureCurve(
            PressureCurve.createCustomConfig(0.05, 1.0, 0.95, 0.0));
        checkApprox(nonConvex.evaluate(0f), 0f, 1e-6f, "non-convex 0 -> 0");
        checkApprox(nonConvex.evaluate(1f), 1f, 1e-6f, "non-convex 1 -> 1");
        float prevNonConvex = -1f;
        for (int i = 0; i <= 256; ++i) {
            final float x = i / 256f;
            final float y = nonConvex.evaluate(x);
            check(Float.isFinite(y) && y >= 0f && y <= 1f, "non-convex output within [0,1]");
            check(y >= prevNonConvex - 1e-5f, "non-convex monotonic at x=" + x);
            prevNonConvex = y;
        }

        // isSameConfig precision threshold (< 5e-5) and null-mode safety
        final PressureCurve.Config cA = PressureCurve.createCustomConfig(0.2000, 0.5000, 0.7000, 0.8000);
        final PressureCurve.Config cB = PressureCurve.createCustomConfig(0.2001, 0.5000, 0.7000, 0.8000);
        check(!PressureCurve.isSameConfig(cA, cB), "0.2001 vs 0.2000 should not be treated as equal");
        final PressureCurve.Config nullMode = new PressureCurve.Config(1, null, 0.33, 0.33, 0.67, 0.67);
        check(!PressureCurve.isSameConfig(nullMode, cA), "isSameConfig handles null mode without NPE");
        check(PressureCurve.isSameConfig(nullMode, new PressureCurve.Config(1, null, 0.33, 0.33, 0.67, 0.67)),
            "isSameConfig matches two null modes safely");

        // NaN / Inf / out-of-range inputs
        final PressureCurve soft = new PressureCurve(PressureCurve.createPresetConfig(PressureCurve.MODE_SOFT));
        checkApprox(soft.evaluate(Float.NaN), 0f, 1e-6f, "NaN -> 0");
        checkApprox(soft.evaluate(Float.POSITIVE_INFINITY), 0f, 1e-6f, "+Inf -> 0");
        checkApprox(soft.evaluate(Float.NEGATIVE_INFINITY), 0f, 1e-6f, "-Inf -> 0");
        checkApprox(soft.evaluate(-0.5f), 0f, 1e-6f, "-0.5 -> 0");
        checkApprox(soft.evaluate(1.5f), 1f, 1e-6f, "1.5 -> 1");
    }

    private static void testSerializationAndFaultTolerance() {
        final PressureCurve.Config custom = PressureCurve.createCustomConfig(0.22, 0.68, 0.74, 0.92);
        final String json = PressureCurve.serializeConfig(custom);
        final PressureCurve.Config roundTrip = PressureCurve.parseConfigJson(json);
        check(PressureCurve.MODE_CUSTOM.equals(roundTrip.mode), "round-trip custom mode");
        check(PressureCurve.isSameConfig(custom, roundTrip), "round-trip custom coordinates match");

        for (final String preset : new String[] {
            PressureCurve.MODE_SOFT, PressureCurve.MODE_LINEAR, PressureCurve.MODE_FIRM
        }) {
            final PressureCurve.Config p = PressureCurve.createPresetConfig(preset);
            final PressureCurve.Config parsed = PressureCurve.parseConfigJson(PressureCurve.serializeConfig(p));
            check(preset.equals(parsed.mode) && PressureCurve.isSameConfig(p, parsed),
                "round-trip preset " + preset);
        }

        // Malformed / wrong schemaVersion / out-of-bounds / invalid types -> safe fallback to linear
        final String[] badInputs = {
            null,
            "",
            "   ",
            "{bad",
            "[]",
            "{\"schemaVersion\":2,\"mode\":\"soft\"}",
            "{\"schemaVersion\":1.5,\"mode\":\"soft\"}",
            "{\"schemaVersion\":\"1\",\"mode\":\"soft\"}",
            "{\"mode\":\"soft\"}",
            "{\"schemaVersion\":1,\"mode\":\"unknown\"}",
            "{\"schemaVersion\":1,\"mode\":\"custom\",\"x1\":0.04,\"y1\":0.5,\"x2\":0.7,\"y2\":0.8}",
            "{\"schemaVersion\":1,\"mode\":\"custom\",\"x1\":0.96,\"y1\":0.5,\"x2\":0.7,\"y2\":0.8}",
            "{\"schemaVersion\":1,\"mode\":\"custom\",\"x1\":0.2,\"y1\":-0.1,\"x2\":0.7,\"y2\":0.8}",
            "{\"schemaVersion\":1,\"mode\":\"custom\",\"x1\":0.2,\"y1\":0.5,\"x2\":0.7,\"y2\":1.01}",
            "{\"schemaVersion\":1,\"mode\":\"custom\",\"x1\":\"0.2\",\"y1\":0.5,\"x2\":0.7,\"y2\":0.8}",
            "{\"schemaVersion\":1,\"mode\":\"custom\",\"x1\":0.2,\"y1\":0.5,\"x2\":0.7}",
            "{\"schemaVersion\":1,\"mode\":\"soft\"} trailing",
            "{\"schemaVersion\":4294967297,\"mode\":\"soft\"}",
            "{\"schemaVersion\":1,\"mode\":\"soft\",\"x1\":4294967297}",
            "{\"schemaVersion\":1,\"mode\":\"soft\",\"x1\":0.99}",
            "{\"schemaVersion\":1,\"mode\":\"soft\",\"y2\":-0.1}",
            "{\"schemaVersion\":1,\"mode\":\"soft\",\"extra\":[[[[[[[[[1]]]]]]]]]}"
        };
        for (final String bad : badInputs) {
            final PressureCurve.Config fallback = PressureCurve.parseConfigJson(bad);
            check(PressureCurve.MODE_LINEAR.equals(fallback.mode),
                "invalid JSON falls back to linear: " + bad);
        }

        // Cross-platform schemaVersion 1.0 parity
        final PressureCurve.Config verFloat = PressureCurve.parseConfigJson(
            "{\"schemaVersion\":1.0,\"mode\":\"soft\"}");
        check(PressureCurve.MODE_SOFT.equals(verFloat.mode),
            "schemaVersion 1.0 accepted as integer-equivalent 1");

        // 4096-char JSON limit check
        final StringBuilder pad4096 = new StringBuilder();
        pad4096.append("{\"schemaVersion\":1,\"mode\":\"soft\",\"pad\":\"");
        while (pad4096.length() < 4094) {
            pad4096.append('a');
        }
        pad4096.append("\"}");
        check(pad4096.length() == 4096, "constructed exact 4096-byte JSON");
        check(PressureCurve.MODE_SOFT.equals(PressureCurve.parseConfigJson(pad4096.toString()).mode),
            "exact 4096-byte JSON accepted");
        final String over4096 = pad4096.toString().replace("\"pad\":\"", "\"pad\":\"x");
        check(over4096.length() > 4096, "constructed >4096-byte JSON");
        check(PressureCurve.MODE_LINEAR.equals(PressureCurve.parseConfigJson(over4096).mode),
            ">4096-byte JSON falls back to linear");

        // Nesting depth == 8 accepted vs depth > 8 rejected
        check(PressureCurve.MODE_SOFT.equals(PressureCurve.parseConfigJson(
            "{\"schemaVersion\":1,\"mode\":\"soft\",\"extra\":[[[[[[[1]]]]]]]}").mode),
            "unknown value nesting depth <= 8 accepted");
    }

    private static void testPenRoutingIntegration() {
        final PenRoutingLogic logic = new PenRoutingLogic();
        logic.setPressureCurveConfig(PressureCurve.createPresetConfig(PressureCurve.MODE_SOFT));

        final float raw = 0.35f;
        final float expectedSoft = new PressureCurve(
            PressureCurve.createPresetConfig(PressureCurve.MODE_SOFT)).evaluate(raw);

        checkApprox(logic.mapTouchPressure(PenRoutingLogic.PEN_PHASE_DOWN, raw), expectedSoft, 1e-6f,
            "DOWN applies pressure curve");
        checkApprox(logic.mapTouchPressure(PenRoutingLogic.PEN_PHASE_MOVE, raw), expectedSoft, 1e-6f,
            "MOVE applies pressure curve");

        // Hover / Up / Cancel must never emit non-zero pressure
        checkApprox(logic.mapTouchPressure(PenRoutingLogic.PEN_PHASE_HOVER_ENTER, raw), 0f, 1e-6f,
            "HOVER_ENTER keeps 0 pressure");
        checkApprox(logic.mapTouchPressure(PenRoutingLogic.PEN_PHASE_HOVER_MOVE, raw), 0f, 1e-6f,
            "HOVER_MOVE keeps 0 pressure");
        checkApprox(logic.mapTouchPressure(PenRoutingLogic.PEN_PHASE_HOVER_EXIT, raw), 0f, 1e-6f,
            "HOVER_EXIT keeps 0 pressure");
        checkApprox(logic.mapTouchPressure(PenRoutingLogic.PEN_PHASE_UP, raw), 0f, 1e-6f,
            "UP keeps 0 pressure");
        checkApprox(logic.mapTouchPressure(PenRoutingLogic.PEN_PHASE_CANCEL, raw), 0f, 1e-6f,
            "CANCEL keeps 0 pressure");

        // Invalid JSON config safely resets curve to linear
        logic.setPressureCurveConfigJson("{corrupt");
        checkApprox(logic.mapTouchPressure(PenRoutingLogic.PEN_PHASE_MOVE, 0.42f), 0.42f, 1e-6f,
            "corrupt config json resets router curve to linear");
    }

    public static void main(String[] args) {
        testPresetsAndEndpoints();
        testMonotonicityAndBounds();
        testSerializationAndFaultTolerance();
        testPenRoutingIntegration();
        if (failures != 0) {
            System.err.println(failures + " Android pressure curve test(s) failed");
            System.exit(1);
        }
        System.out.println("all Android pressure curve tests passed");
    }
}
