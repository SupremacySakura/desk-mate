package android.media.audiofx;

public final class NoiseSuppressor {
    public static NoiseSuppressor create(int sessionId) { return new NoiseSuppressor(); }
    public static boolean isAvailable() { return true; }
    public int setEnabled(boolean enabled) { return 0; }
    public boolean getEnabled() { return true; }
    public void release() {}
}
