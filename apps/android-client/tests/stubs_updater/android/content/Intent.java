package android.content;

import android.net.Uri;

public class Intent {
    public Intent() {}
    public Intent(Context packageContext, Class<?> cls) {}
    public Intent(String action, Uri uri) {}

    public Intent setAction(String action) {
        return this;
    }

    public Intent setPackage(String packageName) {
        return this;
    }
}
