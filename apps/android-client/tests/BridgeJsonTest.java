package dev.deskmate.client;

import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.function.Supplier;

public final class BridgeJsonTest {
    private static int checks = 0;

    private static void check(boolean cond, String label) {
        checks++;
        if (!cond) {
            throw new AssertionError("BridgeJsonTest failed: " + label);
        }
    }

    private static boolean throwsRuntime(Supplier<Object> action) {
        try {
            action.get();
            return false;
        } catch (RuntimeException expected) {
            return true;
        }
    }

    private static String nest(int count, String leaf) {
        final StringBuilder sb = new StringBuilder();
        for (int i = 0; i < count; i++) {
            sb.append("{\"k\":");
        }
        sb.append(leaf);
        for (int i = 0; i < count; i++) {
            sb.append('}');
        }
        return sb.toString();
    }

    private static void testEscapingAndLocale() {
        final Locale previous = Locale.getDefault();
        try {
            Locale.setDefault(new Locale.Builder().setLanguage("ar").setRegion("EG").build());
            final StringBuilder sb = new StringBuilder();
            BridgeJson.appendJsonString(sb, "\"\\/\b\f\n\r\t\u0000\u001f\u007f中😀");
            check("\"\\\"\\\\/\\b\\f\\n\\r\\t\\u0000\\u001f\u007f中😀\"".equals(sb.toString()),
                "escapes quotes, backslash, control chars, keeps DEL and unicode");
            sb.setLength(0);
            BridgeJson.appendJsonString(sb, null);
            check("\"\"".equals(sb.toString()), "null serializes as empty string");
            sb.setLength(0);
            BridgeJson.appendKey(sb, "k", true);
            BridgeJson.appendKey(sb, "k2", false);
            check("\"k\":,\"k2\":".equals(sb.toString()), "appendKey comma placement");
        } finally {
            Locale.setDefault(previous);
        }
    }

    private static void testStandardParserAndArraySwitch() {
        final Map<?, ?> root = (Map<?, ?>) new BridgeJson(
            "{\"s\":\"a\\\"b\\\\c\\/\\u4e2d\\uD83D\\uDE00\",\"n\":-12,\"f\":1.25e2,\"b\":true,\"z\":null,\"s\":\"last\"}",
            false).parse();
        check("last".equals(root.get("s")), "duplicate key last-wins");
        check(root.size() == 5, "five keys retained");
        final Object parsedEsc = new BridgeJson("{\"s\":\"a\\\"b\\\\c\\/\\u4e2d\\uD83D\\uDE00\"}", false).parse();
        check("a\"b\\c/中😀".equals(((Map<?, ?>) parsedEsc).get("s")), "escape and surrogate decoding");
        check(root.get("n") instanceof Long && ((Long) root.get("n")) == -12L, "integer is Long in standard mode");
        check(root.get("f") instanceof Double && ((Double) root.get("f")) == 125.0, "exponent float is Double");
        check(Boolean.TRUE.equals(root.get("b")) && root.containsKey("z") && root.get("z") == null,
            "boolean and explicit null parsed");
        check(throwsRuntime(() -> new BridgeJson("[1,2]", false).parse()), "allowArrays=false rejects array");
        final List<?> arr = (List<?>) new BridgeJson(" [1, {\"x\":[null]}] ", true).parse();
        check(arr.size() == 2 && ((List<?>) ((Map<?, ?>) arr.get(1)).get("x")).get(0) == null,
            "allowArrays=true parses nested arrays");
        check(throwsRuntime(() -> new BridgeJson("{\"a\":1} trailing", true).parse()), "trailing data rejected");
        check(throwsRuntime(() -> new BridgeJson("{\"a\":9223372036854775808}", true).parse()), "Long overflow rejected in standard mode");
        check(throwsRuntime(() -> new BridgeJson("{\"a\":1,}", true).parse()), "trailing comma rejected");
        check(throwsRuntime(() -> new BridgeJson("\"\\q\"", true).parse()), "unknown escape rejected");
        check(throwsRuntime(() -> new BridgeJson("\"unterminated", true).parse()), "unterminated string rejected");
        check(throwsRuntime(() -> new BridgeJson("", true).parse()), "empty input rejected");
    }

    private static void testTabletStrictMode() {
        check(!throwsRuntime(() -> BridgeJson.tablet(nest(31, "{}"), 1024, 32).parse()), "32 nested containers allowed");
        check(throwsRuntime(() -> BridgeJson.tablet(nest(32, "{}"), 4096, 32).parse()), "33rd nested container rejected even if empty");
        check(throwsRuntime(() -> BridgeJson.tablet("{\"s\":\"raw\nnewline\"}", 1024, 32).parse()), "raw control char rejected");
        check(throwsRuntime(() -> BridgeJson.tablet("\"raw\u0001\"", 1024, 32).parse()), "raw U+0001 rejected");
        final Object hex = BridgeJson.tablet("{\"s\":\"\\u0041\\uFFFF\\u0000\"}", 1024, 32).parse();
        check("A\uFFFF\u0000".equals(((Map<?, ?>) hex).get("s")), "ASCII hex escape accepted");
        check(throwsRuntime(() -> BridgeJson.tablet("\"\\u+041\"", 1024, 32).parse()), "signed unicode escape rejected in tablet mode");
        check(throwsRuntime(() -> BridgeJson.tablet("\"\\u-041\"", 1024, 32).parse()), "negative unicode escape rejected in tablet mode");
        check(throwsRuntime(() -> BridgeJson.tablet("\"\\u１２３４\"", 1024, 32).parse()), "non-ASCII hex digits rejected in tablet mode");
        final Map<?, ?> nums = (Map<?, ?>) BridgeJson.tablet("{\"a\":1,\"b\":9223372036854775808}", 1024, 32).parse();
        check(nums.get("a") instanceof Double && nums.get("b") instanceof Double,
            "tablet numbers all materialize as Double including >Long.MAX_VALUE");
        check(throwsRuntime(() -> BridgeJson.tablet("1234", 3, 32).parse()), "tablet max length enforced");
        check(!throwsRuntime(() -> BridgeJson.tablet("1234", 4, 32).parse()), "tablet exact max length accepted");
    }

    private static void testTouchBarModeAndMapTypes() {
        final Map<?, ?> nums = (Map<?, ?>) BridgeJson.touchBar("{\"i\":7,\"f\":1.5}", 1024, 32).parse();
        check(nums.get("i") instanceof Double && nums.get("i").equals(7.0),
            "touchbar integer tokens preserve Double materialization");
        check(nums.get("f") instanceof Double && nums.get("f").equals(1.5), "touchbar float Double");
        check(throwsRuntime(() -> BridgeJson.touchBar("9223372036854775808", 1024, 32).parse()),
            "touchbar integer branch still validates Long range");
        check(!throwsRuntime(() -> BridgeJson.touchBar(nest(31, "{\"a\":1}"), 1024, 32).parse()),
            "touchbar 32 nested containers with scalar leaf allowed");
        check(!throwsRuntime(() -> BridgeJson.touchBar(nest(32, "{}"), 1024, 32).parse()),
            "touchbar 33 nested containers with empty innermost allowed");
        check(throwsRuntime(() -> BridgeJson.touchBar(nest(32, "{\"a\":1}"), 1024, 32).parse()),
            "touchbar value inside 33rd container exceeds depth limit");
        check(!throwsRuntime(() -> BridgeJson.touchBar("\"raw\ntab\"", 1024, 32).parse()),
            "touchbar permits raw control chars in strings like original reader");
    }

    private static void testTypedHelpersAndBridgeEnvelope() {
        final Map<?, ?> m = Map.of("s", "v", "b", Boolean.TRUE, "n", 42L);
        check("v".equals(BridgeJson.optString(m, "s", "f")), "optString hit");
        check("f".equals(BridgeJson.optString(m, "b", "f")), "optString type mismatch fallback");
        check(BridgeJson.optBoolean(m, "b", false) && !BridgeJson.optBoolean(m, "s", false), "optBoolean");
        check(BridgeJson.optInt(m, "n", -1) == 42 && BridgeJson.optLong(m, "n", -1L) == 42L, "optInt/optLong");
        check(BridgeJson.optInt(m, "missing", 9) == 9 && BridgeJson.optLong(m, "s", 8L) == 8L, "optInt/optLong fallback");

        final String withExtraArray = "{\"ok\":true,\"data\":{\"result\":\"valid\"},\"extra\":[1,2]}";
        check(BridgeJson.parseBridgeData(withExtraArray, true, Map.class) != null,
            "allowArrays=true envelope ignores extra array fields");
        check(BridgeJson.parseBridgeData(withExtraArray, false, Map.class) == null,
            "allowArrays=false envelope still rejects arrays anywhere in payload");
        check(BridgeJson.parseBridgeData("{\"ok\":false,\"data\":{}}", true, Map.class) == null,
            "ok=false rejected");
        check(BridgeJson.parseBridgeData("{\"ok\":true,\"data\":[]}", true, Map.class) == null,
            "data type mismatch rejected");
        check(BridgeJson.parseBridgeData("{\"ok\":true,\"data\":[1]}", true, List.class) instanceof List<?>,
            "List data type accepted");
        check(BridgeJson.parseBridgeData(null, true, Map.class) == null
                && BridgeJson.parseBridgeData("", true, Map.class) == null, "null/empty bridge response");
    }

    private static String referenceShortcut(int mask, String key, boolean mac) {
        final List<String> parts = new java.util.ArrayList<>();
        if ((mask & TabletExpressKeys.HID_MOD_CTRL) != 0) parts.add(mac ? "⌃" : "Ctrl");
        if ((mask & TabletExpressKeys.HID_MOD_ALT) != 0) parts.add(mac ? "⌥" : "Alt");
        if ((mask & TabletExpressKeys.HID_MOD_SHIFT) != 0) parts.add(mac ? "⇧" : "Shift");
        if ((mask & TabletExpressKeys.HID_MOD_META) != 0) parts.add(mac ? "⌘" : "Win");
        if (mac) {
            final StringBuilder sb = new StringBuilder();
            for (String p : parts) sb.append(p);
            return sb.append(key).toString();
        }
        parts.add(key);
        return String.join("+", parts);
    }

    private static void testSharedRustInvokerAndShortcuts() {
        final int[] expectedUsages = { 0xE0, 0xE2, 0xE1, 0xE3 };
        final int[] expectedBits = { 0x20, 0x40, 0x10, 0x80 };
        for (int mask = 0; mask < 256; mask++) {
            for (int held : new int[] { 0, 0x20, 0x10, 0xF0, 0xFF }) {
                for (int exclude : new int[] { 0, 0x20, 0x40, 0x10, 0x80 }) {
                    final int[] usages = new int[4];
                    final int[] bits = new int[4];
                    final int count = TabletExpressKeys.collectMissingModifiers(
                        mask, held, exclude, usages, bits);
                    int expectedCount = 0;
                    for (int i = 0; i < 4; i++) {
                        if ((mask & expectedBits[i]) != 0
                                && (held & expectedBits[i]) == 0
                                && expectedBits[i] != exclude) {
                            check(usages[expectedCount] == expectedUsages[i]
                                    && bits[expectedCount] == expectedBits[i],
                                "missing mod order at i=" + expectedCount);
                            expectedCount++;
                        }
                    }
                    check(count == expectedCount, "missing mod count");
                }
            }
        }
        for (int mask = 0; mask < 256; mask++) {
            check(referenceShortcut(mask, "K", true).equals(
                TabletExpressKeys.formatShortcutCombo(mask, "K", true)), "mac combo mask=" + mask);
            check(referenceShortcut(mask, "K", false).equals(
                TabletExpressKeys.formatShortcutCombo(mask, "K", false)), "win combo mask=" + mask);
        }
        BridgeJson.setRustInvoker(null);
        try {
            check(!MobileWorkspaceModel.searchWorkModes("display", true).isEmpty(),
                "null rust invoker uses Java work mode search");
            check(VibeCodingModel.validatePromptText("") == VibeCodingModel.PromptValidationResult.EMPTY,
                "null rust invoker uses Java prompt validation");
            check(ConnectionDiagnostics.evaluateConnectionHealth(null) != null,
                "null rust invoker uses Java health fallback");

            final String modeId = MobileWorkspaceModel.workModes().get(0).id;
            final String[] lastCall = new String[2];
            BridgeJson.setRustInvoker((op, req) -> {
                lastCall[0] = op;
                lastCall[1] = req;
                switch (op) {
                    case "mobile_workspace.search_work_modes":
                        return "{\"ok\":true,\"data\":[{\"id\":\"" + modeId + "\"}]}";
                    case "mobile_workspace.search_settings":
                        return "{\"ok\":true,\"data\":{\"hits\":[]}}";
                    case "vibe_coding.validate_prompt":
                        return "{\"ok\":true,\"data\":{\"result\":\"too_long\"}}";
                    case "connection_diagnostics.evaluate_health":
                        return "{\"ok\":true,\"data\":{\"stabilityPct\":77,\"title\":\"T\",\"subtitle\":\"S\"}}";
                    default:
                        return null;
                }
            });
            final List<MobileWorkspaceModel.WorkModeSpec> modes =
                MobileWorkspaceModel.searchWorkModes("display", false);
            check(modes.size() == 1 && modeId.equals(modes.get(0).id), "rust work mode result used");
            check(lastCall[1].contains("\"query\":\"display\"") && lastCall[1].contains("\"isPhone\":false"),
                "work mode rust request JSON well formed: " + lastCall[1]);
            new BridgeJson(lastCall[1], true).parse();
            check(MobileWorkspaceModel.searchSettings("hdr").isEmpty()
                    && "{\"query\":\"hdr\"}".equals(lastCall[1]),
                "rust settings result and query JSON used");
            check(VibeCodingModel.validatePromptText("ok") == VibeCodingModel.PromptValidationResult.TOO_LONG,
                "rust prompt validation result used");
            final ConnectionDiagnostics.HealthResult health =
                ConnectionDiagnostics.evaluateConnectionHealth(new ConnectionDiagnostics.HealthInput());
            check(health.stabilityPct == 77 && "T".equals(health.title), "rust health result used");

            BridgeJson.setRustInvoker((op, req) -> null);
            check(VibeCodingModel.validatePromptText("") == VibeCodingModel.PromptValidationResult.EMPTY,
                "null rust response falls back to Java logic");
            check(!MobileWorkspaceModel.searchWorkModes("display", true).isEmpty(),
                "null rust search response falls back to Java logic");

            BridgeJson.setRustInvoker((op, req) -> "{\"ok\":true,\"data\":");
            check(VibeCodingModel.validatePromptText("ok") == VibeCodingModel.PromptValidationResult.VALID,
                "malformed rust prompt response falls back to Java logic");
            check(!MobileWorkspaceModel.searchWorkModes("display", true).isEmpty(),
                "malformed rust work mode response falls back to Java logic");

            BridgeJson.setRustInvoker((op, req) -> {
                throw new IllegalStateException("bridge boom");
            });
            check(throwsRuntime(() -> VibeCodingModel.validatePromptText("ok")),
                "invoker exception propagates like baseline for prompt");
            check(throwsRuntime(() -> MobileWorkspaceModel.searchWorkModes("display", true)),
                "invoker exception propagates like baseline for search");
            check(throwsRuntime(() -> MobileWorkspaceModel.searchSettings("hdr")),
                "invoker exception propagates like baseline for settings search");
            check(throwsRuntime(() -> ConnectionDiagnostics.evaluateConnectionHealth(
                new ConnectionDiagnostics.HealthInput())),
                "invoker exception propagates like baseline for health");
        } finally {
            BridgeJson.setRustInvoker(null);
        }
    }

    public static void main(String[] args) {
        testEscapingAndLocale();
        testStandardParserAndArraySwitch();
        testTabletStrictMode();
        testTouchBarModeAndMapTypes();
        testTypedHelpersAndBridgeEnvelope();
        testSharedRustInvokerAndShortcuts();
        System.out.println("BridgeJsonTest PASS (" + checks + " assertions)");
    }
}
