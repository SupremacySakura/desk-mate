package dev.deskmate.client;

import java.util.Locale;
import java.util.Objects;

/**
 * Pure Java stylus pressure-curve model, 257-point LUT cubic Bezier evaluator,
 * 4 presets (soft / linear / firm / custom), and strict JSON serialization/deserialization
 * mirroring HarmonyOS PressureCurve.ets 1:1 (zero android.* or org.json.* dependencies).
 */
final class PressureCurve {
    static final String STORAGE_KEY_CONFIG = "deskMatePenPressureCurveConfig";
    static final int SCHEMA_VERSION = 1;

    static final int LUT_SEGMENTS = 256;
    static final int LUT_SIZE = LUT_SEGMENTS + 1;
    static final double MIN_X = 0.05;
    static final double MAX_X = 0.95;
    static final double MIN_Y = 0.0;
    static final double MAX_Y = 1.0;

    static final String MODE_SOFT = "soft";
    static final String MODE_LINEAR = "linear";
    static final String MODE_FIRM = "firm";
    static final String MODE_CUSTOM = "custom";

    private static final int MAX_CONFIG_JSON_LEN = 4096;
    private static final int SOLVER_ITERATIONS = 30;

    @FunctionalInterface
    interface RustEvaluator {
        float eval(int mode, float gamma, float p0, float p1, float p2, float p3, float raw);
    }

    private static volatile RustEvaluator rustEvaluator;

    static void setRustEvaluator(RustEvaluator evaluator) {
        rustEvaluator = evaluator;
    }

    private static int modeToNativeCode(String mode) {
        if (MODE_SOFT.equals(mode)) {
            return 0;
        }
        if (MODE_FIRM.equals(mode)) {
            return 2;
        }
        if (MODE_CUSTOM.equals(mode)) {
            return 3;
        }
        return 1;
    }

    static final class Config {
        final int schemaVersion;
        final String mode;
        final double x1;
        final double y1;
        final double x2;
        final double y2;

        Config(int schemaVersion, String mode, double x1, double y1, double x2, double y2) {
            this.schemaVersion = schemaVersion;
            this.mode = mode;
            this.x1 = x1;
            this.y1 = y1;
            this.x2 = x2;
            this.y2 = y2;
        }
    }

    static final class PresetOption {
        final String mode;
        final String label;
        final String subtitle;

        PresetOption(String mode, String label, String subtitle) {
            this.mode = mode;
            this.label = label;
            this.subtitle = subtitle;
        }
    }

    static final PresetOption[] PRESET_OPTIONS = {
        new PresetOption(MODE_SOFT, "轻柔", "轻压高响应"),
        new PresetOption(MODE_LINEAR, "线性", "1:1 默认"),
        new PresetOption(MODE_FIRM, "偏硬", "重压可控"),
        new PresetOption(MODE_CUSTOM, "自定义", "贝塞尔曲线")
    };

    private Config config;
    private final double[] lut = new double[LUT_SIZE];
    private boolean lutInitialized;

    PressureCurve() {
        this(createDefaultConfig());
    }

    PressureCurve(Config initialConfig) {
        this.config = createDefaultConfig();
        setConfig(initialConfig != null ? initialConfig : createDefaultConfig());
    }

    static double clamp01(double value) {
        if (!Double.isFinite(value)) {
            return 0.0;
        }
        return Math.min(1.0, Math.max(0.0, value));
    }

    static float clamp01Float(float value) {
        if (!Float.isFinite(value)) {
            return 0f;
        }
        return Math.min(1f, Math.max(0f, value));
    }

    static double clampControlX(double value) {
        if (!Double.isFinite(value)) {
            return 0.5;
        }
        return Math.min(MAX_X, Math.max(MIN_X, value));
    }

    static double clampControlY(double value) {
        if (!Double.isFinite(value)) {
            return 0.5;
        }
        return Math.min(MAX_Y, Math.max(MIN_Y, value));
    }

    private static double roundCoord(double value) {
        return Math.round(value * 10000.0) / 10000.0;
    }

    static Config createPresetConfig(String mode) {
        if (MODE_SOFT.equals(mode)) {
            return new Config(SCHEMA_VERSION, MODE_SOFT, 0.20, 0.55, 0.55, 0.90);
        }
        if (MODE_FIRM.equals(mode)) {
            return new Config(SCHEMA_VERSION, MODE_FIRM, 0.45, 0.10, 0.80, 0.45);
        }
        return new Config(SCHEMA_VERSION, MODE_LINEAR, 0.33, 0.33, 0.67, 0.67);
    }

    static Config createDefaultConfig() {
        return createPresetConfig(MODE_LINEAR);
    }

    static Config createCustomConfig(double x1, double y1, double x2, double y2) {
        return new Config(
            SCHEMA_VERSION,
            MODE_CUSTOM,
            roundCoord(clampControlX(x1)),
            roundCoord(clampControlY(y1)),
            roundCoord(clampControlX(x2)),
            roundCoord(clampControlY(y2))
        );
    }

    static Config cloneConfig(Config cfg) {
        if (cfg == null) {
            return createDefaultConfig();
        }
        return new Config(cfg.schemaVersion, cfg.mode, cfg.x1, cfg.y1, cfg.x2, cfg.y2);
    }

    static boolean isSameConfig(Config a, Config b) {
        if (a == null || b == null) {
            return false;
        }
        return Objects.equals(a.mode, b.mode)
            && Math.abs(a.x1 - b.x1) < 5e-5
            && Math.abs(a.y1 - b.y1) < 5e-5
            && Math.abs(a.x2 - b.x2) < 5e-5
            && Math.abs(a.y2 - b.y2) < 5e-5;
    }

    static String modeLabel(String mode) {
        if (MODE_SOFT.equals(mode)) {
            return "轻柔";
        }
        if (MODE_FIRM.equals(mode)) {
            return "偏硬";
        }
        if (MODE_CUSTOM.equals(mode)) {
            return "自定义";
        }
        return "线性";
    }

    static String modeDescription(String mode) {
        if (MODE_SOFT.equals(mode)) {
            return "轻触即可输出较高压感，适合轻松起笔与柔边笔刷";
        }
        if (MODE_FIRM.equals(mode)) {
            return "需要更大下压力才达高压感，适合精细线稿与硬边控笔";
        }
        if (MODE_CUSTOM.equals(mode)) {
            return "自定义双控制点三次贝塞尔压感响应曲线";
        }
        return "输入与输出保持 1:1 线性对应，适合大多数绘画场景（默认）";
    }

    static String formatSummary(Config cfg) {
        final Config safe = cfg != null ? cfg : createDefaultConfig();
        if (MODE_LINEAR.equals(safe.mode)) {
            return "线性（默认）· 1:1 直通";
        }
        return String.format(
            Locale.US,
            "%s · P1(%.2f, %.2f) P2(%.2f, %.2f)",
            modeLabel(safe.mode), safe.x1, safe.y1, safe.x2, safe.y2);
    }

    static String serializeConfig(Config cfg) {
        final Config safe = (cfg != null && MODE_CUSTOM.equals(cfg.mode))
            ? createCustomConfig(cfg.x1, cfg.y1, cfg.x2, cfg.y2)
            : createPresetConfig(cfg != null ? cfg.mode : MODE_LINEAR);
        return String.format(
            Locale.US,
            "{\"schemaVersion\":%d,\"mode\":\"%s\",\"x1\":%s,\"y1\":%s,\"x2\":%s,\"y2\":%s}",
            safe.schemaVersion,
            safe.mode,
            formatNumber(safe.x1),
            formatNumber(safe.y1),
            formatNumber(safe.x2),
            formatNumber(safe.y2));
    }

    private static String formatNumber(double value) {
        final double rounded = roundCoord(value);
        if (Math.abs(rounded - Math.rint(rounded)) < 1e-9) {
            return Long.toString(Math.round(rounded));
        }
        String s = String.format(Locale.US, "%.4f", rounded);
        int end = s.length();
        while (end > 0 && s.charAt(end - 1) == '0') {
            --end;
        }
        if (end > 0 && s.charAt(end - 1) == '.') {
            --end;
        }
        return s.substring(0, end);
    }

    private static boolean isValidMode(String mode) {
        return MODE_SOFT.equals(mode)
            || MODE_LINEAR.equals(mode)
            || MODE_FIRM.equals(mode)
            || MODE_CUSTOM.equals(mode);
    }

    private static boolean isControlXInRange(double value) {
        return Double.isFinite(value) && value >= MIN_X && value <= MAX_X;
    }

    private static boolean isControlYInRange(double value) {
        return Double.isFinite(value) && value >= MIN_Y && value <= MAX_Y;
    }

    static Config parseConfigJson(String raw) {
        if (raw == null) {
            return createDefaultConfig();
        }
        final String trimmed = raw.trim();
        if (trimmed.isEmpty() || trimmed.length() > MAX_CONFIG_JSON_LEN) {
            return createDefaultConfig();
        }
        try {
            final StrictFlatJson parser = new StrictFlatJson(trimmed);
            return parser.parseConfig();
        } catch (RuntimeException ignored) {
            return createDefaultConfig();
        }
    }

    private static final class StrictFlatJson {
        private final String src;
        private int pos;

        StrictFlatJson(String src) {
            this.src = src;
        }

        Config parseConfig() {
            skipWs();
            if (pos >= src.length() || src.charAt(pos) != '{') {
                return createDefaultConfig();
            }
            ++pos;
            skipWs();
            boolean hasSchemaVersion = false;
            int schemaVersion = -1;
            String mode = null;
            boolean hasX1 = false, hasY1 = false, hasX2 = false, hasY2 = false;
            double x1 = 0.0, y1 = 0.0, x2 = 0.0, y2 = 0.0;

            if (pos < src.length() && src.charAt(pos) == '}') {
                ++pos;
                skipWs();
                return createDefaultConfig();
            }

            while (pos < src.length()) {
                skipWs();
                final String key = readString();
                if (key == null) {
                    return createDefaultConfig();
                }
                skipWs();
                if (pos >= src.length() || src.charAt(pos) != ':') {
                    return createDefaultConfig();
                }
                ++pos;
                skipWs();

                if ("schemaVersion".equals(key)) {
                    final NumberToken num = readNumber();
                    if (num == null || num.value != (double) SCHEMA_VERSION) {
                        return createDefaultConfig();
                    }
                    hasSchemaVersion = true;
                    schemaVersion = SCHEMA_VERSION;
                } else if ("mode".equals(key)) {
                    final String val = readString();
                    if (val == null || !isValidMode(val)) {
                        return createDefaultConfig();
                    }
                    mode = val;
                } else if ("x1".equals(key)) {
                    final NumberToken num = readNumber();
                    if (num == null) return createDefaultConfig();
                    hasX1 = true;
                    x1 = num.value;
                } else if ("y1".equals(key)) {
                    final NumberToken num = readNumber();
                    if (num == null) return createDefaultConfig();
                    hasY1 = true;
                    y1 = num.value;
                } else if ("x2".equals(key)) {
                    final NumberToken num = readNumber();
                    if (num == null) return createDefaultConfig();
                    hasX2 = true;
                    x2 = num.value;
                } else if ("y2".equals(key)) {
                    final NumberToken num = readNumber();
                    if (num == null) return createDefaultConfig();
                    hasY2 = true;
                    y2 = num.value;
                } else {
                    if (!skipUnknownValue(0)) {
                        return createDefaultConfig();
                    }
                }

                skipWs();
                if (pos >= src.length()) {
                    return createDefaultConfig();
                }
                final char ch = src.charAt(pos);
                if (ch == ',') {
                    ++pos;
                } else if (ch == '}') {
                    ++pos;
                    break;
                } else {
                    return createDefaultConfig();
                }
            }
            skipWs();
            if (pos != src.length() || !hasSchemaVersion || schemaVersion != SCHEMA_VERSION || mode == null) {
                return createDefaultConfig();
            }
            if (!MODE_CUSTOM.equals(mode)) {
                if ((hasX1 && !isControlXInRange(x1))
                        || (hasY1 && !isControlYInRange(y1))
                        || (hasX2 && !isControlXInRange(x2))
                        || (hasY2 && !isControlYInRange(y2))) {
                    return createDefaultConfig();
                }
                return createPresetConfig(mode);
            }
            if (!hasX1 || !hasY1 || !hasX2 || !hasY2) {
                return createDefaultConfig();
            }
            if (!isControlXInRange(x1) || !isControlYInRange(y1)
                    || !isControlXInRange(x2) || !isControlYInRange(y2)) {
                return createDefaultConfig();
            }
            return createCustomConfig(x1, y1, x2, y2);
        }

        private void skipWs() {
            while (pos < src.length()) {
                final char c = src.charAt(pos);
                if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                    ++pos;
                } else {
                    break;
                }
            }
        }

        private String readString() {
            if (pos >= src.length() || src.charAt(pos) != '"') {
                return null;
            }
            ++pos;
            final StringBuilder sb = new StringBuilder();
            while (pos < src.length()) {
                final char c = src.charAt(pos++);
                if (c == '"') {
                    return sb.toString();
                }
                if (c < 0x20) {
                    return null;
                }
                if (c == '\\') {
                    if (pos >= src.length()) return null;
                    final char esc = src.charAt(pos++);
                    switch (esc) {
                        case '"': sb.append('"'); break;
                        case '\\': sb.append('\\'); break;
                        case '/': sb.append('/'); break;
                        case 'b': sb.append('\b'); break;
                        case 'f': sb.append('\f'); break;
                        case 'n': sb.append('\n'); break;
                        case 'r': sb.append('\r'); break;
                        case 't': sb.append('\t'); break;
                        case 'u':
                            if (pos + 4 > src.length()) return null;
                            int code = 0;
                            for (int i = 0; i < 4; ++i) {
                                final char hx = src.charAt(pos++);
                                final int d = Character.digit(hx, 16);
                                if (d < 0) return null;
                                code = (code << 4) | d;
                            }
                            sb.append((char) code);
                            break;
                        default:
                            return null;
                    }
                } else {
                    sb.append(c);
                }
            }
            return null;
        }

        private static final class NumberToken {
            final double value;
            final boolean isInteger;

            NumberToken(double value, boolean isInteger) {
                this.value = value;
                this.isInteger = isInteger;
            }
        }

        private NumberToken readNumber() {
            final int start = pos;
            if (pos < src.length() && src.charAt(pos) == '-') {
                ++pos;
            }
            if (pos >= src.length()) return null;
            if (src.charAt(pos) == '0') {
                ++pos;
                if (pos < src.length() && Character.isDigit(src.charAt(pos))) {
                    return null;
                }
            } else if (Character.isDigit(src.charAt(pos))) {
                while (pos < src.length() && Character.isDigit(src.charAt(pos))) {
                    ++pos;
                }
            } else {
                return null;
            }
            boolean isInt = true;
            if (pos < src.length() && src.charAt(pos) == '.') {
                isInt = false;
                ++pos;
                if (pos >= src.length() || !Character.isDigit(src.charAt(pos))) {
                    return null;
                }
                while (pos < src.length() && Character.isDigit(src.charAt(pos))) {
                    ++pos;
                }
            }
            if (pos < src.length() && (src.charAt(pos) == 'e' || src.charAt(pos) == 'E')) {
                isInt = false;
                ++pos;
                if (pos < src.length() && (src.charAt(pos) == '+' || src.charAt(pos) == '-')) {
                    ++pos;
                }
                if (pos >= src.length() || !Character.isDigit(src.charAt(pos))) {
                    return null;
                }
                while (pos < src.length() && Character.isDigit(src.charAt(pos))) {
                    ++pos;
                }
            }
            final double val = Double.parseDouble(src.substring(start, pos));
            if (!Double.isFinite(val)) {
                return null;
            }
            return new NumberToken(val, isInt);
        }

        private boolean skipUnknownValue(int depth) {
            if (depth > 8) return false;
            skipWs();
            if (pos >= src.length()) return false;
            final char c = src.charAt(pos);
            if (c == '"') {
                return readString() != null;
            }
            if (c == '-' || Character.isDigit(c)) {
                return readNumber() != null;
            }
            if (src.startsWith("true", pos)) {
                pos += 4;
                return true;
            }
            if (src.startsWith("false", pos)) {
                pos += 5;
                return true;
            }
            if (src.startsWith("null", pos)) {
                pos += 4;
                return true;
            }
            if (c == '{') {
                ++pos;
                skipWs();
                if (pos < src.length() && src.charAt(pos) == '}') {
                    ++pos;
                    return true;
                }
                while (pos < src.length()) {
                    skipWs();
                    if (readString() == null) return false;
                    skipWs();
                    if (pos >= src.length() || src.charAt(pos) != ':') return false;
                    ++pos;
                    if (!skipUnknownValue(depth + 1)) return false;
                    skipWs();
                    if (pos >= src.length()) return false;
                    final char sep = src.charAt(pos++);
                    if (sep == '}') return true;
                    if (sep != ',') return false;
                }
                return false;
            }
            if (c == '[') {
                ++pos;
                skipWs();
                if (pos < src.length() && src.charAt(pos) == ']') {
                    ++pos;
                    return true;
                }
                while (pos < src.length()) {
                    if (!skipUnknownValue(depth + 1)) return false;
                    skipWs();
                    if (pos >= src.length()) return false;
                    final char sep = src.charAt(pos++);
                    if (sep == ']') return true;
                    if (sep != ',') return false;
                }
                return false;
            }
            return false;
        }
    }

    static double cubicBezier1D(double p1, double p2, double t) {
        final double u = 1.0 - t;
        return 3.0 * u * u * t * p1 + 3.0 * u * t * t * p2 + t * t * t;
    }

    static double solveCubicBezierTForX(double x1, double x2, double targetX) {
        final double x = clamp01(targetX);
        if (x <= 0.0) {
            return 0.0;
        }
        if (x >= 1.0) {
            return 1.0;
        }
        double lo = 0.0;
        double hi = 1.0;
        for (int i = 0; i < SOLVER_ITERATIONS; ++i) {
            final double mid = 0.5 * (lo + hi);
            if (cubicBezier1D(x1, x2, mid) < x) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        return 0.5 * (lo + hi);
    }

    void setConfig(Config next) {
        final Config normalized = (next != null && MODE_CUSTOM.equals(next.mode))
            ? createCustomConfig(next.x1, next.y1, next.x2, next.y2)
            : createPresetConfig(next != null ? next.mode : MODE_LINEAR);
        if (lutInitialized && isSameConfig(this.config, normalized)) {
            return;
        }
        this.config = normalized;
        rebuildLut();
        lutInitialized = true;
    }

    void setConfigJson(String rawJson) {
        setConfig(parseConfigJson(rawJson));
    }

    Config getConfig() {
        return cloneConfig(config);
    }

    private void rebuildLut() {
        lut[0] = 0.0;
        lut[LUT_SEGMENTS] = 1.0;
        final boolean isLinear = MODE_LINEAR.equals(config.mode);
        for (int i = 1; i < LUT_SEGMENTS; ++i) {
            final double targetX = (double) i / (double) LUT_SEGMENTS;
            if (isLinear) {
                lut[i] = targetX;
            } else {
                final double t = solveCubicBezierTForX(config.x1, config.x2, targetX);
                lut[i] = clamp01(cubicBezier1D(config.y1, config.y2, t));
            }
        }
    }

    float evaluate(float rawPressure) {
        final RustEvaluator evaluator = rustEvaluator;
        if (evaluator != null) {
            final Config current = this.config;
            return evaluator.eval(
                modeToNativeCode(current.mode),
                1.0f,
                (float) current.x1,
                (float) current.y1,
                (float) current.x2,
                (float) current.y2,
                rawPressure);
        }
        final double x = clamp01((double) rawPressure);
        if (x <= 0.0) {
            return 0f;
        }
        if (x >= 1.0) {
            return 1f;
        }
        if (MODE_LINEAR.equals(config.mode)) {
            return (float) x;
        }
        final double scaled = x * LUT_SEGMENTS;
        final int idx = Math.min(LUT_SEGMENTS - 1, Math.max(0, (int) Math.floor(scaled)));
        final double frac = scaled - idx;
        final double y0 = lut[idx];
        final double y1 = lut[idx + 1];
        return (float) clamp01(y0 + (y1 - y0) * frac);
    }
}
