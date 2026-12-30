package android.content;

import android.content.pm.PackageManager;
import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

public class Context {
    public static final int MODE_PRIVATE = 0;

    private static final Map<String, SharedPreferences.InMemory> PREFS_STORE =
        new ConcurrentHashMap<>();

    private final File cacheDir;
    private final PackageManager packageManager;
    private final String packageName;
    public final List<Intent> startedActivities = new ArrayList<>();

    public Context(File cacheDir, PackageManager packageManager, String packageName) {
        this.cacheDir = cacheDir;
        this.packageManager = packageManager;
        this.packageName = packageName;
    }

    public static void resetSharedPreferencesForTest() {
        PREFS_STORE.clear();
    }

    public Context getApplicationContext() {
        return this;
    }

    public File getCacheDir() {
        return cacheDir;
    }

    public PackageManager getPackageManager() {
        return packageManager;
    }

    public String getPackageName() {
        return packageName;
    }

    public SharedPreferences getSharedPreferences(String name, int mode) {
        return PREFS_STORE.computeIfAbsent(name, k -> new SharedPreferences.InMemory());
    }

    public void startActivity(Intent intent) {
        startedActivities.add(intent);
    }
}
