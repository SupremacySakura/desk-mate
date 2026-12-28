package dev.deskmate.client;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

final class BridgeJson {
    @FunctionalInterface
    interface RustInvoker {
        String invoke(String op, String reqJson);
    }

    private static volatile RustInvoker rustInvoker;

    private static final int NUM_STANDARD = 0;
    private static final int NUM_DOUBLE_TOKEN = 1;
    private static final int NUM_TOUCHBAR_TOKEN = 2;

    private final String s;
    private int pos;
    private final boolean allowArrays;
    private final int maxDepth;
    private final int numberStyle;
    private final boolean strictStrings;
    private final boolean containerDepth;
    private int openContainers;

    BridgeJson(String s, boolean allowArrays) {
        this(s, allowArrays, 0, NUM_STANDARD, false, true);
    }

    private BridgeJson(String s, boolean allowArrays, int maxDepth,
                       int numberStyle, boolean strictStrings, boolean containerDepth) {
        this.allowArrays = allowArrays;
        this.maxDepth = maxDepth;
        this.numberStyle = numberStyle;
        this.strictStrings = strictStrings;
        this.containerDepth = containerDepth;
        this.s = s;
    }

    static BridgeJson tablet(String s, int maxLength, int maxDepth) {
        if (s.length() > maxLength) {
            throw new IllegalArgumentException("json exceeds max length");
        }
        return new BridgeJson(s, true, maxDepth, NUM_DOUBLE_TOKEN, true, true);
    }

    static BridgeJson touchBar(String s, int maxLength, int maxDepth) {
        if (s.length() > maxLength) {
            throw new IllegalArgumentException("json exceeds max length");
        }
        return new BridgeJson(s, true, maxDepth, NUM_TOUCHBAR_TOKEN, false, false);
    }

    static <T> T parseBridgeData(String resp, boolean allowArrays, Class<T> dataType) {
        if (resp == null || resp.isEmpty()) {
            return null;
        }
        try {
            final Object rootObj = new BridgeJson(resp, allowArrays).parse();
            if (!(rootObj instanceof Map<?, ?> root) || !Boolean.TRUE.equals(root.get("ok"))) {
                return null;
            }
            final Object data = root.get("data");
            return dataType.isInstance(data) ? dataType.cast(data) : null;
        } catch (RuntimeException ignored) {
            return null;
        }
    }

    static String optString(Map<?, ?> map, String key, String fallback) {
        final Object v = map.get(key);
        return v instanceof String ? (String) v : fallback;
    }

    static boolean optBoolean(Map<?, ?> map, String key, boolean fallback) {
        final Object v = map.get(key);
        return v instanceof Boolean ? (Boolean) v : fallback;
    }

    static int optInt(Map<?, ?> map, String key, int fallback) {
        final Object v = map.get(key);
        return v instanceof Number ? ((Number) v).intValue() : fallback;
    }

    static long optLong(Map<?, ?> map, String key, long fallback) {
        final Object v = map.get(key);
        return v instanceof Number ? ((Number) v).longValue() : fallback;
    }

    static void appendKey(StringBuilder sb, String key, boolean first) {
        if (!first) sb.append(',');
        sb.append('"').append(key).append("\":");
    }

    static void setRustInvoker(RustInvoker invoker) {
        rustInvoker = invoker;
    }

    static RustInvoker rustInvoker() {
        return rustInvoker;
    }

    Object parse() {
        skipWs();
        final Object v = parseValue(0);
        skipWs();
        if (pos != s.length()) {
            throw new IllegalArgumentException("trailing data at " + pos);
        }
        return v;
    }

    private Object parseValue(int depth) {
        if (!containerDepth && maxDepth > 0 && depth > maxDepth) {
            throw new IllegalArgumentException("max depth exceeded");
        }
        skipWs();
        if (pos >= s.length()) {
            throw new IllegalArgumentException("unexpected EOF");
        }
        final char c = s.charAt(pos);
        if (c == '{') return parseObject(depth);
        if (allowArrays && c == '[') return parseArray(depth);
        if (c == '"') return parseString();
        if (c == 't' && s.startsWith("true", pos)) { pos += 4; return Boolean.TRUE; }
        if (c == 'f' && s.startsWith("false", pos)) { pos += 5; return Boolean.FALSE; }
        if (c == 'n' && s.startsWith("null", pos)) { pos += 4; return null; }
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        throw new IllegalArgumentException("unexpected char at " + pos);
    }

    private void enterContainer() {
        if (containerDepth && maxDepth > 0 && ++openContainers > maxDepth) {
            throw new IllegalArgumentException("json nesting too deep");
        }
    }

    private void exitContainer() {
        if (containerDepth && maxDepth > 0) {
            openContainers--;
        }
    }

    private Map<String, Object> parseObject(int depth) {
        enterContainer();
        try {
            expect('{');
            final Map<String, Object> map = new LinkedHashMap<>();
            skipWs();
            if (peek('}')) { pos++; return map; }
            while (true) {
                skipWs();
                final String key = parseString();
                skipWs();
                expect(':');
                final Object val = parseValue(depth + 1);
                map.put(key, val);
                skipWs();
                if (peek('}')) { pos++; return map; }
                expect(',');
            }
        } finally {
            exitContainer();
        }
    }

    private List<Object> parseArray(int depth) {
        enterContainer();
        try {
            expect('[');
            final List<Object> list = new ArrayList<>();
            skipWs();
            if (peek(']')) { pos++; return list; }
            while (true) {
                list.add(parseValue(depth + 1));
                skipWs();
                if (peek(']')) { pos++; return list; }
                expect(',');
            }
        } finally {
            exitContainer();
        }
    }

    private String parseString() {
        expect('"');
        final StringBuilder sb = new StringBuilder();
        while (pos < s.length()) {
            final char c = s.charAt(pos++);
            if (c == '"') return sb.toString();
            if (c == '\\') {
                if (pos >= s.length()) throw new IllegalArgumentException("unterminated escape");
                final char e = s.charAt(pos++);
                switch (e) {
                    case '"': sb.append('"'); break;
                    case '\\': sb.append('\\'); break;
                    case '/': sb.append('/'); break;
                    case 'b': sb.append('\b'); break;
                    case 'f': sb.append('\f'); break;
                    case 'n': sb.append('\n'); break;
                    case 'r': sb.append('\r'); break;
                    case 't': sb.append('\t'); break;
                    case 'u':
                        if (pos + 4 > s.length()) throw new IllegalArgumentException("bad unicode escape");
                        if (strictStrings) {
                            int codeUnit = 0;
                            for (int j = 0; j < 4; j++) {
                                final int digit = asciiHex(s.charAt(pos + j));
                                if (digit < 0) throw new IllegalArgumentException("bad unicode escape");
                                codeUnit = (codeUnit << 4) | digit;
                            }
                            sb.append((char) codeUnit);
                        } else {
                            sb.append((char) Integer.parseInt(s.substring(pos, pos + 4), 16));
                        }
                        pos += 4;
                        break;
                    default:
                        throw new IllegalArgumentException("unknown escape");
                }
            } else if (strictStrings && c < 0x20) {
                throw new IllegalArgumentException("unescaped control char");
            } else {
                sb.append(c);
            }
        }
        throw new IllegalArgumentException("unterminated string");
    }

    private static int asciiHex(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    }

    private Number parseNumber() {
        if (numberStyle != NUM_STANDARD) {
            return parseTokenNumber(numberStyle == NUM_DOUBLE_TOKEN);
        }
        final int start = pos;
        if (peek('-')) pos++;
        while (pos < s.length() && Character.isDigit(s.charAt(pos))) pos++;
        boolean isFloat = false;
        if (peek('.')) {
            isFloat = true;
            pos++;
            while (pos < s.length() && Character.isDigit(s.charAt(pos))) pos++;
        }
        if (peek('e') || peek('E')) {
            isFloat = true;
            pos++;
            if (peek('+') || peek('-')) pos++;
            while (pos < s.length() && Character.isDigit(s.charAt(pos))) pos++;
        }
        final String raw = s.substring(start, pos);
        return isFloat ? (Number) Double.parseDouble(raw) : (Number) Long.parseLong(raw);
    }

    private Number parseTokenNumber(boolean alwaysDouble) {
        final int start = pos;
        if (!alwaysDouble && peek('-')) pos++;
        boolean isFloat = false;
        while (pos < s.length()) {
            final char c = s.charAt(pos);
            if (c >= '0' && c <= '9') {
                pos++;
            } else if (c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') {
                isFloat = true;
                pos++;
            } else {
                break;
            }
        }
        final String token = s.substring(start, pos);
        if (alwaysDouble || isFloat) {
            return Double.valueOf(token);
        }
        return Double.valueOf((double) Long.parseLong(token));
    }

    private void skipWs() {
        while (pos < s.length()) {
            final char c = s.charAt(pos);
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') pos++;
            else break;
        }
    }

    private boolean peek(char c) {
        return pos < s.length() && s.charAt(pos) == c;
    }

    private void expect(char c) {
        if (!peek(c)) {
            throw new IllegalArgumentException("expected '" + c + "' at " + pos);
        }
        pos++;
    }

    static void appendJsonString(StringBuilder sb, String value) {
        sb.append('"');
        if (value != null) {
            for (int i = 0; i < value.length(); i++) {
                final char c = value.charAt(i);
                switch (c) {
                    case '"': sb.append("\\\""); break;
                    case '\\': sb.append("\\\\"); break;
                    case '\b': sb.append("\\b"); break;
                    case '\f': sb.append("\\f"); break;
                    case '\n': sb.append("\\n"); break;
                    case '\r': sb.append("\\r"); break;
                    case '\t': sb.append("\\t"); break;
                    default:
                        if (c < 0x20) {
                            sb.append(String.format(Locale.US, "\\u%04x", (int) c));
                        } else {
                            sb.append(c);
                        }
                        break;
                }
            }
        }
        sb.append('"');
    }
}
