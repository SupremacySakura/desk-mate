package dev.deskmate.client;

import android.view.Surface;
import java.nio.charset.StandardCharsets;

final class NativeBridge {
    static {
        System.loadLibrary("deskmate_client");
    }

    static final int ACTION_DOWN = 0;
    static final int ACTION_MOVE = 1;
    static final int ACTION_UP = 2;
    static final int ACTION_CANCEL = 3;

    private NativeBridge() {}

    static native long create();

    static native boolean start(long handle, int accessoryFd, Surface surface,
                                int width, int height, int refreshHz);

    static native boolean startLan(long handle, String hostIp, int tcpPort,
                                   String pin, String qrUri,
                                   String expectedFingerprint,
                                   String trustStorePath, String deviceName,
                                   int fecMode, Surface surface,
                                   int width, int height, int refreshHz);

    static native boolean startLanWithOptions(long handle, String hostIp, int tcpPort,
                                              String pin, String qrUri,
                                              String expectedFingerprint,
                                              String trustStorePath, String deviceName,
                                              int fecMode, boolean allowPreemptUsb,
                                              boolean targetIsUsbIpHint, Surface surface,
                                              int width, int height, int refreshHz);

    static native void stopLan(long handle);

    static native String discoverLanHosts(int timeoutMs);

    static native String discoverLanHostsWithIfaces(int timeoutMs, String extraIfacesJson);

    static native String probeLanHost(String targetIp, int timeoutMs);

    static native String getLanTrustedHosts(String trustStorePath);

    static native boolean forgetLanHost(String trustStorePath, String fingerprint);

    static native String parseLanPairingUri(String uri);

    static native String parseAndVerifyUpdateManifest(String manifestJson,
                                                      String currentVersion,
                                                      String platformKey);

    static native String verifyUpdateArtifactFile(String filePath,
                                                  String version,
                                                  String platformKey,
                                                  String expectedSha256,
                                                  long expectedSize,
                                                  String signatureHex);

    static native String applyUpdateMirrorPrefix(String url, String mirrorPrefix);

    static native String decodeQrLuma(byte[] yPlane, int width, int height, int rowStride);

    static native boolean isRunning(long handle);

    static native boolean reconnectSession(long handle);

    static native void requestStop(long handle);

    static native void stop(long handle);

    static native void destroy(long handle);

    static native void setSurface(long handle, Surface surface);

    static native void setViewport(long handle, int width, int height);

    static native void setDisplayMetrics(long handle, int width, int height,
                                         int refreshHz);

    static native void setPreferredCodec(long handle, String codec);

    static native void setPreferredRefreshHz(long handle, int refreshHz);

    static native void setPreferredResolution(long handle, int width, int height);

    static native void setTouchEnabled(long handle, boolean enabled);

    static native void setAudioPlaybackEnabled(long handle, boolean enabled);

    static native void setDisplayTrackpadTuning(long handle, float pointerSpeed,
                                                float scrollSpeed);

    static native boolean setWorkMode(long handle, int mode);

    static native boolean setStreamQuality(long handle, int preset,
                                           int maxBitrateMbps);

    static native boolean setColorProfile(long handle, int colorMode);

    static native boolean setDynamicRangeMode(long handle, int dynamicRangeMode);

    static native void setClientHdrCapabilities(long handle,
                                                boolean supportsHevcMain10,
                                                boolean supportsHdr10Display,
                                                String hevcHwCodecName);

    static native void setClientHevc444Support(long handle,
                                               boolean supportsHevc444);

    static native boolean sendInput(long handle, int kind, int pointerId,
                                    int flags, float x, float y, float dx,
                                    float dy, int keycode);

    static native boolean sendTextInputUtf8(long handle, byte[] utf8Bytes);

    static boolean sendTextInput(long handle, String text) {
        if (handle == 0L || text == null || text.isEmpty()) {
            return false;
        }
        return sendTextInputUtf8(handle, text.getBytes(StandardCharsets.UTF_8));
    }

    static native boolean sendPenInput(long handle, int phase, int flags,
                                       float x, float y, float pressure,
                                       float tiltX, float tiltY, float twist);

    static native boolean touchBarSubscribe(long handle, int featureMask,
                                            int flags, int spectrumHz,
                                            int spectrumBands);

    static native boolean touchBarAction(long handle, int actionKind,
                                         int paramI32, String payload);

    static native String touchBarStateJson(long handle);

    interface ClipboardListener {
        void onClipboardReceived(byte[] utf8Bytes);
    }

    static native void setClipboardListener(long handle, ClipboardListener listener);

    static native int sendClipboardUtf8(long handle, byte[] utf8Bytes);

    static native boolean setMicCaptureGate(long handle, boolean active,
                                            long sessionGen, long requestGen);

    static native boolean requestMicHotStandby(long handle, boolean enabled);

    static native boolean setMicMuted(long handle, boolean muted);

    static native boolean sendUplinkMicPcm(long handle, byte[] pcmBytes,
                                           int length, int sampleRateHz,
                                           int channels, int flags);

    static native boolean sendMicControl(long handle, int command, int flags,
                                         int sampleRateHz, int channels);

    static native void touch(long handle, int action, int pointerId, float x,
                             float y);

    static native void touchFrame(long handle, boolean cancel, int count,
                                  int[] ids, float[] xs, float[] ys);

    static native void touchFrameWithOptions(long handle, boolean cancel,
                                             boolean canvasTouch, int count,
                                             int[] ids, float[] xs, float[] ys);

    static native String snapshot(long handle);
}
