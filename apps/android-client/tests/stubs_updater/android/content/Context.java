package android.content;

import android.content.pm.PackageManager;
import java.io.File;

public class Context {
    private final File cacheDir;
    private final PackageManager packageManager;
    private final String packageName;

    public Context(File cacheDir, PackageManager packageManager, String packageName) {
        this.cacheDir = cacheDir;
        this.packageManager = packageManager;
        this.packageName = packageName;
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
}
