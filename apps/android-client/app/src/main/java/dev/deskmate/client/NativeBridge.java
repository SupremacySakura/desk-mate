package dev.deskmate.client;

import android.util.Log;
import android.view.Surface;
import java.nio.charset.StandardCharsets;

final class NativeBridge {
    private static final boolean RUST_MOBILE_CORE_AVAILABLE;

    static {
        System.loadLibrary("deskmate_android_ffi");
        boolean rustMobileCoreAvailable = false;
        try {
            final float probe = evalPressureCurveRust(
                1, 1.0f, 0.33f, 0.33f, 0.67f, 0.67f, 0.5f);
            rustMobileCoreAvailable = Float.isFinite(probe);
        } catch (UnsatisfiedLinkError error) {
            Log.d("DeskMateNative", "Rust mobile core symbols unavailable; using Java fallback");
        }
        RUST_MOBILE_CORE_AVAILABLE = rustMobileCoreAvailable;
        if (RUST_MOBILE_CORE_AVAILABLE) {
            PressureCurve.setRustEvaluator(NativeBridge::evalPressureCurveRust);
            BridgeJson.setRustInvoker(NativeBridge::invokeMobileCoreJson);
        }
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

    static String decodeQrLuma(byte[] yPlane, int width, int height, int rowStride) {
        return decodeQrLumaRust(yPlane, width, height, rowStride);
    }

    private static native String decodeQrLumaRust(byte[] yPlane, int width, int height, int rowStride);

    static boolean isRustMobileCoreAvailable() {
        return RUST_MOBILE_CORE_AVAILABLE;
    }

    static float evalPressureCurve(int mode, float gamma, float p0, float p1,
                                   float p2, float p3, float raw) {
        if (!RUST_MOBILE_CORE_AVAILABLE) {
            return PressureCurve.clamp01Float(raw);
        }
        return evalPressureCurveRust(mode, gamma, p0, p1, p2, p3, raw);
    }

    static String invokeMobileCoreJson(String op, String reqJson) {
        if (!RUST_MOBILE_CORE_AVAILABLE || op == null || op.isEmpty()) {
            return null;
        }
        try {
            return invokeMobileCoreJsonRust(op, reqJson != null ? reqJson : "{}");
        } catch (UnsatisfiedLinkError error) {
            return null;
        }
    }

    private static native float evalPressureCurveRust(int mode, float gamma,
                                                      float p0, float p1,
                                                      float p2, float p3,
                                                      float raw);

    private static native String invokeMobileCoreJsonRust(String op, String reqJson);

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

    static native void setAutoReconnect(long handle, boolean enabled);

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

    static native boolean reportMicPermissionDeniedForRequest(long handle,
                                                              long expectedSessionGen,
                                                              long expectedRequestGen);

    static native boolean isRustMicAvailable();

    static native boolean startNativeMicCapture(long handle, int sampleRateHz,
                                                int channels, boolean aecNsEnabled,
                                                boolean startMuted);

    static native void stopNativeMicCapture(long handle);

    static native void setNativeMicLocalMuted(long handle, boolean muted);

    static native float getNativeMicRmsLevel(long handle);

    static native boolean setNativeMicAecEnabled(long handle, boolean enabled);

    static native boolean isNativeMicRunning(long handle);

    static native boolean isNativeMicAecNsEnabled(long handle);

    static native boolean nativeMicNeedsReopen(long handle);

    static native void touch(long handle, int action, int pointerId, float x,
                             float y);

    static native void touchFrame(long handle, boolean cancel, int count,
                                  int[] ids, float[] xs, float[] ys);

    static native void touchFrameWithOptions(long handle, boolean cancel,
                                             boolean canvasTouch, int count,
                                             int[] ids, float[] xs, float[] ys);

    static native String snapshot(long handle);
}
