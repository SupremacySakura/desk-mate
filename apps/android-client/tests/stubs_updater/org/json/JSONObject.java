package org.json;

import java.util.HashMap;
import java.util.Map;

/** Minimal flat JSONObject stub sufficient for AppUpdater unit tests. */
public final class JSONObject {
    private final Map<String, Object> fields = new HashMap<>();

    public JSONObject(String json) {
        if (json == null) {
            throw new IllegalArgumentException("null json");
        }
        final String trimmed = json.trim();
        if (!trimmed.startsWith("{") || !trimmed.endsWith("}")) {
            throw new IllegalArgumentException("invalid json object: " + trimmed);
        }
        parseObject(trimmed);
    }

    private void parseObject(String s) {
        int i = 1;
        final int end = s.length() - 1;
        while (i < end) {
            while (i < end && Character.isWhitespace(s.charAt(i))) {
                i++;
            }
            if (i >= end) {
                break;
            }
            final ParsedString key = readString(s, i);
            i = key.next;
            while (i < end && Character.isWhitespace(s.charAt(i))) {
                i++;
            }
            if (i >= end || s.charAt(i) != ':') {
                throw new IllegalArgumentException("expected ':' at " + i);
            }
            i++;
            while (i < end && Character.isWhitespace(s.charAt(i))) {
                i++;
            }
            final char c = s.charAt(i);
            final Object value;
            if (c == '"') {
                final ParsedString str = readString(s, i);
                value = str.value;
                i = str.next;
            } else {
                int j = i;
                while (j < end && s.charAt(j) != ',') {
                    j++;
                }
                final String token = s.substring(i, j).trim();
                if ("true".equals(token)) {
                    value = Boolean.TRUE;
                } else if ("false".equals(token)) {
                    value = Boolean.FALSE;
                } else if ("null".equals(token)) {
                    value = null;
                } else {
                    value = Long.parseLong(token);
                }
                i = j;
            }
            fields.put(key.value, value);
            while (i < end && Character.isWhitespace(s.charAt(i))) {
                i++;
            }
            if (i < end) {
                if (s.charAt(i) != ',') {
                    throw new IllegalArgumentException("expected ',' at " + i);
                }
                i++;
            }
        }
    }

    private static final class ParsedString {
        final String value;
        final int next;

        ParsedString(String value, int next) {
            this.value = value;
            this.next = next;
        }
    }

    private static ParsedString readString(String s, int start) {
        if (s.charAt(start) != '"') {
            throw new IllegalArgumentException("expected '\"' at " + start);
        }
        final StringBuilder sb = new StringBuilder();
        int i = start + 1;
        while (i < s.length()) {
            final char c = s.charAt(i++);
            if (c == '\\' && i < s.length()) {
                final char esc = s.charAt(i++);
                switch (esc) {
                    case '"' -> sb.append('"');
                    case '\\' -> sb.append('\\');
                    case 'n' -> sb.append('\n');
                    case 'r' -> sb.append('\r');
                    case 't' -> sb.append('\t');
                    default -> sb.append(esc);
                }
            } else if (c == '"') {
                return new ParsedString(sb.toString(), i);
            } else {
                sb.append(c);
            }
        }
        throw new IllegalArgumentException("unterminated string");
    }

    public boolean optBoolean(String name, boolean fallback) {
        final Object v = fields.get(name);
        return v instanceof Boolean b ? b : fallback;
    }

    public String optString(String name, String fallback) {
        final Object v = fields.get(name);
        return v instanceof String s ? s : fallback;
    }

    public long optLong(String name, long fallback) {
        final Object v = fields.get(name);
        return v instanceof Long l ? l : fallback;
    }
}
