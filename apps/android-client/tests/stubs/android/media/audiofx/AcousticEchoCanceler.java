package android.media.audiofx;

public final class AcousticEchoCanceler {
    public static AcousticEchoCanceler create(int sessionId) { return new AcousticEchoCanceler(); }
    public static boolean isAvailable() { return true; }
    public int setEnabled(boolean enabled) { return 0; }
    public boolean getEnabled() { return true; }
    public void release() {}
}
