package android.content;

import android.net.Uri;
import java.util.HashMap;
import java.util.Map;

public class Intent {
    public static final int FLAG_ACTIVITY_NEW_TASK = 0x10000000;
    public static final String EXTRA_INTENT = "android.intent.extra.INTENT";

    private String action;
    private int flags;
    private final Map<String, Object> extras = new HashMap<>();

    public Intent() {}
    public Intent(Context packageContext, Class<?> cls) {}
    public Intent(String action, Uri uri) {
        this.action = action;
    }

    public Intent setAction(String action) {
        this.action = action;
        return this;
    }

    public String getAction() {
        return action;
    }

    public Intent setPackage(String packageName) {
        return this;
    }

    public Intent addFlags(int flags) {
        this.flags |= flags;
        return this;
    }

    public int getFlags() {
        return flags;
    }

    public Intent putExtra(String name, int value) {
        extras.put(name, value);
        return this;
    }

    public Intent putExtra(String name, long value) {
        extras.put(name, value);
        return this;
    }

    public Intent putExtra(String name, String value) {
        extras.put(name, value);
        return this;
    }

    public Intent putExtra(String name, Intent value) {
        extras.put(name, value);
        return this;
    }

    public int getIntExtra(String name, int defaultValue) {
        final Object v = extras.get(name);
        return v instanceof Integer ? (Integer) v : defaultValue;
    }

    public long getLongExtra(String name, long defaultValue) {
        final Object v = extras.get(name);
        return v instanceof Long ? (Long) v : defaultValue;
    }

    public String getStringExtra(String name) {
        final Object v = extras.get(name);
        return v instanceof String ? (String) v : null;
    }

    @SuppressWarnings("unchecked")
    public <T> T getParcelableExtra(String name, Class<T> clazz) {
        final Object v = extras.get(name);
        return clazz != null && clazz.isInstance(v) ? (T) v : null;
    }

    public Intent getParcelableExtra(String name) {
        return getParcelableExtra(name, Intent.class);
    }
}
