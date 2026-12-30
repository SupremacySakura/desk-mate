package android.content;

import java.util.HashMap;
import java.util.Map;

public interface SharedPreferences {
    int getInt(String key, int defValue);
    long getLong(String key, long defValue);
    Editor edit();

    interface Editor {
        Editor putInt(String key, int value);
        Editor putLong(String key, long value);
        Editor remove(String key);
        Editor clear();
        boolean commit();
        void apply();
    }

    final class InMemory implements SharedPreferences {
        private final Map<String, Object> data = new HashMap<>();

        @Override
        public synchronized int getInt(String key, int defValue) {
            final Object v = data.get(key);
            return v instanceof Integer ? (Integer) v : defValue;
        }

        @Override
        public synchronized long getLong(String key, long defValue) {
            final Object v = data.get(key);
            return v instanceof Long ? (Long) v : defValue;
        }

        @Override
        public Editor edit() {
            return new EditorImpl(this);
        }

        private static final class EditorImpl implements Editor {
            private final InMemory owner;
            private final Map<String, Object> pending = new HashMap<>();
            private boolean clearAll;

            EditorImpl(InMemory owner) {
                this.owner = owner;
            }

            @Override
            public Editor putInt(String key, int value) {
                pending.put(key, value);
                return this;
            }

            @Override
            public Editor putLong(String key, long value) {
                pending.put(key, value);
                return this;
            }

            @Override
            public Editor remove(String key) {
                pending.put(key, this);
                return this;
            }

            @Override
            public Editor clear() {
                clearAll = true;
                pending.clear();
                return this;
            }

            @Override
            public boolean commit() {
                synchronized (owner) {
                    if (clearAll) {
                        owner.data.clear();
                    }
                    for (Map.Entry<String, Object> entry : pending.entrySet()) {
                        if (entry.getValue() == this) {
                            owner.data.remove(entry.getKey());
                        } else {
                            owner.data.put(entry.getKey(), entry.getValue());
                        }
                    }
                }
                return true;
            }

            @Override
            public void apply() {
                commit();
            }
        }
    }
}
