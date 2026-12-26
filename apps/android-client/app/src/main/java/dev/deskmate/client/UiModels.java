package dev.deskmate.client;

import android.animation.ValueAnimator;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Build;
import android.provider.Settings;
import android.text.TextUtils;
import android.transition.AutoTransition;
import android.transition.TransitionManager;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.DecelerateInterpolator;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Calendar;
import java.util.List;
import java.util.Locale;

/**
 * Shared UI models, option tables, host identity/history helpers, trackpad
 * tuning helpers, snapshot parser, and lightweight layout utilities mirroring
 * HarmonyOS UiModels.ets.
 */
final class UiModels {
    enum Page {
        HOME,
        PC_MODES,
        SETTINGS,
        DIAGNOSTICS,
        ABOUT,
        DISPLAY,
        KEYBOARD,
        DRAWING_TABLET
    }

    enum SettingsCategory {
        VIDEO("视频"),
        DISPLAY("画面"),
        CONNECT("连接"),
        TOUCH("触控"),
        STYLUS("手写笔"),
        AUDIO("音频"),
        CLIPBOARD("剪贴板"),
        APPEARANCE("界面"),
        DIAGNOSTICS("诊断"),
        ABOUT("关于");

        final String title;

        SettingsCategory(String title) {
            this.title = title;
        }
    }

    static final String[] SAFE_AREA_VALUES = {
        DeviceLayout.SAFE_AREA_AUTO,
        DeviceLayout.SAFE_AREA_SYMMETRIC,
        DeviceLayout.SAFE_AREA_FULLSCREEN
    };
    static final String[] SAFE_AREA_TITLES = { "自动避让", "对称居中", "全屏铺满" };
    static final String[] SAFE_AREA_SUBTITLES = { "避开挖孔与四角", "左右对称留边", "无安全区内缩" };

    static final String[] ORIENTATION_VALUES = {
        DeviceLayout.ORIENTATION_LANDSCAPE,
        DeviceLayout.ORIENTATION_PORTRAIT,
        DeviceLayout.ORIENTATION_AUTO
    };
    static final String[] ORIENTATION_TITLES = { "横屏", "竖屏", "自动旋转" };

    static final String[] CODEC_VALUES = { "auto", "hevc", "h264" };
    static final String[] CODEC_TITLES = { "自动", "HEVC", "H.264" };
    static final String[] CODEC_SUBTITLES = { "优先 HEVC", "H.265", "AVC" };

    static final int[] STREAM_QUALITY_VALUES = { 0, 1 };
    static final String[] STREAM_QUALITY_TITLES = { "标准", "文字清晰" };

    static final int[] MAX_BITRATE_VALUES = { 0, 15, 25, 45, 60, 80 };
    static final String[] MAX_BITRATE_TITLES = {
        "自动", "15 Mbps", "25 Mbps", "45 Mbps", "60 Mbps", "80 Mbps"
    };
    static final String[] MAX_BITRATE_SUBTITLES = {
        "按画质自适应", "省流", "均衡", "高清", "超清", "极清"
    };

    static final int[] COLOR_PROFILE_VALUES = { 0, 1, 2 };
    static final String[] COLOR_PROFILE_TITLES = { "自动", "标准 sRGB", "广色域 P3" };

    static final int[] DYNAMIC_RANGE_VALUES = { 0, 1, 2 };
    static final String[] DYNAMIC_RANGE_TITLES = { "关闭（8-bit）", "10-bit SDR", "真 HDR" };

    static final String[] RESOLUTION_VALUES = {
        "auto", "1280x720", "1920x1080", "1920x1200",
        "2560x1440", "2560x1600", "2160x1440", "custom"
    };
    static final int[] RESOLUTION_WIDTHS = {
        0, 1280, 1920, 1920, 2560, 2560, 2160, 0
    };
    static final int[] RESOLUTION_HEIGHTS = {
        0, 720, 1080, 1200, 1440, 1600, 1440, 0
    };
    static final String[] RESOLUTION_TITLES = {
        "自适应", "1280×720", "1920×1080", "1920×1200",
        "2560×1440", "2560×1600", "2160×1440", "自定义"
    };
    static final String[] RESOLUTION_SUBTITLES = {
        "跟随屏幕", "720p · 16:9", "1080p · 16:9", "1200p · 16:10",
        "2K · 16:9", "2.5K · 16:10", "3:2 高清", "手动输入"
    };

    static final int[] REFRESH_VALUES = { 0, 60, 5994, 90, 120, 11988, 144 };
    static final String[] REFRESH_TITLES = {
        "自动", "60 Hz", "59.94 Hz", "90 Hz", "120 Hz", "119.88 Hz", "144 Hz"
    };
    static final String[] REFRESH_SUBTITLES = {
        "跟随屏幕", "标准", "NTSC", "流畅", "高刷", "高刷 NTSC", "极速"
    };

    static final float TRACKPAD_SPEED_MIN = 0.4f;
    static final float TRACKPAD_SPEED_MAX = 3.5f;
    static final float TRACKPAD_SPEED_STEP = 0.05f;
    static final float DEFAULT_TRACKPAD_SPEED = 1.8f;

    static final float TRACKPAD_SCROLL_SPEED_MIN = 0.3f;
    static final float TRACKPAD_SCROLL_SPEED_MAX = 3.0f;
    static final float TRACKPAD_SCROLL_SPEED_STEP = 0.05f;
    static final float DEFAULT_TRACKPAD_SCROLL_SPEED = 1.0f;

    static final String PRIMARY_USB_HOST_ID = "usb-host-primary";
    static final String PRIMARY_USB_HOST_NAME = "桌伴电脑主机";

    static final String WORK_MODE_EXTEND_DISPLAY = "extend_display";
    static final String WORK_MODE_MIRROR_DISPLAY = "mirror_display";
    static final String WORK_MODE_KEYBOARD_TRACKPAD = "keyboard_trackpad";
    static final String WORK_MODE_DRAWING_TABLET = "drawing_tablet";

    static final class WorkModeItem {
        final String id;
        final String title;
        final String description;
        final String tag;
        final int iconRes;
        final boolean primary;
        final boolean available;

        WorkModeItem(String id, String title, String description, String tag,
                     int iconRes, boolean primary, boolean available) {
            this.id = id;
            this.title = title;
            this.description = description;
            this.tag = tag;
            this.iconRes = iconRes;
            this.primary = primary;
            this.available = available;
        }
    }

    static final class ResolvedUsbHostIdentity {
        final String id;
        final String name;
        final String os; // "macos" | "windows" | "desktop"

        ResolvedUsbHostIdentity(String id, String name, String os) {
            this.id = id;
            this.name = name;
            this.os = os;
        }
    }

    static final class RecentHostRecord {
        final String id;
        final String name;
        final String os;
        final String channel;
        final long lastConnectedAt;
        final String lastResolution;
        final String lastCodec;

        RecentHostRecord(String id, String name, String os, String channel,
                         long lastConnectedAt, String lastResolution, String lastCodec) {
            this.id = id;
            this.name = name;
            this.os = os;
            this.channel = channel;
            this.lastConnectedAt = lastConnectedAt;
            this.lastResolution = lastResolution != null ? lastResolution : "";
            this.lastCodec = lastCodec != null ? lastCodec : "";
        }
    }

    static final class HostDeviceItem {
        final String id;
        final String name;
        final String os;
        final String channelLabel;
        final String metaText;
        final long lastConnectedAt;

        HostDeviceItem(String id, String name, String os, String channelLabel,
                       String metaText, long lastConnectedAt) {
            this.id = id;
            this.name = name;
            this.os = os;
            this.channelLabel = channelLabel;
            this.metaText = metaText;
            this.lastConnectedAt = lastConnectedAt;
        }
    }

    static final class EngineSnapshot {
        String session = "idle";
        String failure = "";
        String profile = "";
        String codec = "";
        String resolution = "";
        String preferredCodec = "auto";
        int preferredRefreshHz;
        String preferredRefreshLabel = "自动";
        String preferredResolution = "auto";
        String displayResolution = "";
        int displayRefreshHz;
        long rxBytes;
        String surface = "none";
        long framesReceived;
        long framesDropped;
        long decoderRendered;
        long decoderKeyframesRendered;
        long decoderSubmitted;
        long decoderDropped;
        long decoderErrors;
        double decoderPushMaxGapMs;
        double decoderOutMinGapMs;
        double decoderOutAvgGapMs;
        double decoderOutMaxGapMs;
        long decoderFrames5s;
        long decoderPushJitter2x;
        long decoderPushJitter3x;
        long decoderOutJitter2x;
        long decoderOutJitter3x;
        long decoderWinPushJitter2x;
        long decoderWinPushJitter3x;
        long decoderWinOutJitter2x;
        long decoderWinOutJitter3x;
        long decoderRecoveries;
        double decodeAvgMs = -1.0;
        double linkRttMs = -1.0;
        long decoderOpens;
        long inputSent;
        long inputRejected;
        int workMode = 1;
        long workModeRejectionCount;
        long workModeAckRevision;
        int streamQualityPreset;
        int maxBitrateMbps;
        int colorProfileMode;
        int activeColorProfile;
        int dynamicRangeMode;
        int activeDynamicRange;
        String activePixelFormat = "nv12";
        boolean clientSupportsHevcMain10;
        boolean clientSupportsHdr10Display;
        boolean clientSupportsHevc444;
        boolean hasClientSupportsHevc444;
        boolean hostSupportsMirrorDisplay;
        boolean hostSupportsStreamQuality;
        boolean hostSupportsStylusPen;
        boolean hostSupportsCanvasNativeTouch;
        boolean hostSupportsColorProfile;
        boolean hostSupportsHdr10;
        boolean hdrFallback8Bit;
        boolean hostSupportsClipboardSync;
        boolean hostSupportsTextInput;
        boolean hostSupportsMicUplink;
        boolean micRequested;
        boolean micRemoteMuted;
        boolean micDriverUnavailable;
        boolean micHostAck;
        boolean micHotStandby;
        boolean micMuted = true;
        long micControlSeq;
        long micSessionGen;
        long micRequestGen;
        int tabletTargetWidth;
        int tabletTargetHeight;
        String hostOs = "unknown";
        String trackpadBackend = "unknown";
        long inputCapabilities;
        boolean audioActive;
        double audioFillMs;
        double audioTargetMs;
        double audioRatePpm;
        long audioUnderruns;
        long audioTrims;
        String audioMode = "未启用";
        String transport = "none";
        boolean lanIsUsbIp;
        String lanIp = "";
        String lanHostName = "";
        String lanFingerprint = "";
        double lanRttMs = -1.0;
        double lanLossPct = 0.0;
        long lanFecRecovered;
        long lanUnrecoverable;
        long lanBitrateKbps;
        String lanError = "";
        long streamId;
        long sessionGeneration;
        long clientReceiveFrames;
        long clientReceiveWindowFrames;
        long clientReceiveWindowElapsedNs;
        double clientReceiveWindowFps;
        long clientReceiveEpoch;
        long clientReceiveRollbackCount;
        boolean clientReceiveRollbackDetected;
        long clientSubmitFrames;
        long clientSubmitWindowFrames;
        long clientSubmitWindowElapsedNs;
        double clientSubmitWindowFps;
        long clientSubmitEpoch;
        long clientSubmitRollbackCount;
        boolean clientSubmitRollbackDetected;
        long clientRenderFrames;
        long clientRenderWindowFrames;
        long clientRenderWindowElapsedNs;
        double clientRenderWindowFps;
        long clientRenderEpoch;
        long clientRenderRollbackCount;
        boolean clientRenderRollbackDetected;
        long keyframeCount;
        long keyframeWindow;
        long keyframeEpoch;
        long keyframeRollbackCount;
        boolean keyframeRollbackDetected;
        long mftCongestion;
        long mftCongestionWindow;
        long idrReject;
        long idrRejectWindow;
        long idrRejectEpoch;
        long idrRejectRollbackCount;
        boolean idrRejectRollbackDetected;
        long unrecoverable;
        long unrecoverableWindow;
        long unrecoverableEpoch;
        long unrecoverableRollbackCount;
        boolean unrecoverableRollbackDetected;
        long udpBytesReceived;
        long udpDataBytesReceived;
        long udpFecBytesReceived;
        long udpBytesWindow;
        long udpDataBytesWindow;
        long udpFecBytesWindow;
        long tcpBytesReceived;
        long tcpBytesSent;
        long tcpBytesWindow;
        long tcpFallbackFrames;
        long tcpFallbackFramesWindow;
        long tcpVideoFrames;
        long tcpVideoFramesWindow;
        double measuredBitrateKbps;
        long targetBitrateKbps;
        String targetBitrateSource = "client_max_cap";
        long recoveryRequests;
        long recoveryPeerRequests;
        long recoveryCongestionRequests;
        long recoveryClientRequests;
        long recoveryCompleted;
        long recoverySuperseded;
        long recoveryPending;
        long recoveryLastWaitNs;
        long recoveryMaxWaitNs;
        long recoveryEpoch;
        String recoveryLastSource = "none";
        long idrCooldownRejects;
        boolean lastDisconnectValid;
        String lastDisconnectReason = "";
        long lastDisconnectGeneration;
        long lastDisconnectLinkId;
        long lastDisconnectAtUnixMs;
        long reconnectAttempts;
        long reconnectCompleted;
        long reconnectLastDurationMs;
        long reconnectMaxDurationMs;
        String reconnectLastSource = "";
        String error = "";
    }

    private UiModels() {}

    static boolean shouldReturnHomeOnDisconnect(String page,
                                                boolean linkConnected,
                                                boolean disconnected,
                                                boolean lanSessionActive,
                                                boolean displayReconnectPending) {
        return ThemeTokens.shouldReturnHomeOnDisconnect(
            page, linkConnected, disconnected, lanSessionActive, displayReconnectPending);
    }

    static boolean isDisplayReconnectGraceActive(boolean autoReconnectAttempted,
                                                 boolean orientationReconnectPending,
                                                 long reconnectStartedAtMs,
                                                 long nowMs,
                                                 long fallbackTimeoutMs) {
        return ThemeTokens.isDisplayReconnectGraceActive(
            autoReconnectAttempted,
            orientationReconnectPending,
            reconnectStartedAtMs,
            nowMs,
            fallbackTimeoutMs);
    }

    static EngineSnapshot parseEngine(String json) {
        if (json == null || json.isEmpty() || "{}".equals(json)) {
            return null;
        }
        try {
            final JSONObject obj = new JSONObject(json);
            final EngineSnapshot snap = new EngineSnapshot();
            snap.session = obj.optString("session", obj.optString("state", "idle"));
            snap.failure = obj.optString("failure", "");
            snap.profile = obj.optString("profile", "");
            snap.codec = obj.optString("codec", "");
            snap.resolution = obj.optString("resolution", "");
            snap.preferredCodec = obj.optString("preferredCodec", "auto");
            snap.preferredRefreshHz = obj.optInt("preferredRefreshHz", 0);
            snap.preferredRefreshLabel = obj.optString("preferredRefreshLabel", "自动");
            snap.preferredResolution = obj.optString("preferredResolution", "auto");
            snap.displayResolution = obj.optString("displayResolution", "");
            snap.displayRefreshHz = obj.optInt("displayRefreshHz", 0);
            snap.rxBytes = obj.optLong("rxBytes", obj.optLong("rx", 0L));
            snap.surface = obj.optString("surface", "none");
            snap.framesReceived = obj.optLong("framesReceived", 0L);
            snap.framesDropped = obj.optLong("framesDropped", 0L);
            snap.decoderRendered = obj.optLong("decoderRendered", 0L);
            snap.decoderKeyframesRendered = obj.optLong("decoderKeyframesRendered", 0L);
            snap.decoderSubmitted = obj.optLong("decoderSubmitted", 0L);
            snap.decoderDropped = obj.optLong("decoderDropped", 0L);
            snap.decoderErrors = obj.optLong("decoderErrors", 0L);
            snap.decoderPushMaxGapMs = obj.optDouble("decoderPushMaxGapMs", 0.0);
            snap.decoderOutMinGapMs = obj.optDouble("decoderOutMinGapMs", 0.0);
            snap.decoderOutAvgGapMs = obj.optDouble("decoderOutAvgGapMs", 0.0);
            snap.decoderOutMaxGapMs = obj.optDouble("decoderOutMaxGapMs", 0.0);
            snap.decoderFrames5s = obj.optLong("decoderFrames5s", 0L);
            snap.decoderPushJitter2x = obj.optLong("decoderPushJitter2x", 0L);
            snap.decoderPushJitter3x = obj.optLong("decoderPushJitter3x", 0L);
            snap.decoderOutJitter2x = obj.optLong("decoderOutJitter2x", 0L);
            snap.decoderOutJitter3x = obj.optLong("decoderOutJitter3x", 0L);
            snap.decoderWinPushJitter2x = obj.optLong("decoderWinPushJitter2x", 0L);
            snap.decoderWinPushJitter3x = obj.optLong("decoderWinPushJitter3x", 0L);
            snap.decoderWinOutJitter2x = obj.optLong("decoderWinOutJitter2x", 0L);
            snap.decoderWinOutJitter3x = obj.optLong("decoderWinOutJitter3x", 0L);
            snap.decoderRecoveries = obj.optLong("decoderRecoveries", 0L);
            snap.decodeAvgMs = obj.optDouble("decodeAvgMs", -1.0);
            snap.linkRttMs = obj.optDouble("linkRttMs", -1.0);
            snap.decoderOpens = obj.optLong("decoderOpens", 0L);
            snap.inputSent = obj.optLong("inputSent", obj.optLong("input", 0L));
            snap.inputRejected = obj.optLong("inputRejected", 0L);
            snap.workMode = obj.optInt("workMode", 1);
            snap.workModeRejectionCount = obj.optLong("workModeRejectionCount", 0L);
            snap.workModeAckRevision = obj.optLong("workModeAckRevision", 0L);
            snap.streamQualityPreset = obj.optInt("streamQualityPreset", 0);
            snap.maxBitrateMbps = obj.optInt("maxBitrateMbps", 0);
            snap.colorProfileMode = obj.optInt("colorProfileMode", 0);
            snap.activeColorProfile = obj.optInt("activeColorProfile", 0);
            snap.dynamicRangeMode = obj.optInt("dynamicRangeMode", 0);
            snap.activeDynamicRange = obj.optInt("activeDynamicRange", 0);
            snap.activePixelFormat = obj.optString("activePixelFormat", "nv12");
            snap.clientSupportsHevcMain10 = obj.optBoolean("clientSupportsHevcMain10", false);
            snap.clientSupportsHdr10Display = obj.optBoolean("clientSupportsHdr10Display", false);
            snap.hasClientSupportsHevc444 = obj.has("clientSupportsHevc444");
            snap.clientSupportsHevc444 = obj.optBoolean("clientSupportsHevc444", false);
            snap.hostSupportsMirrorDisplay = obj.optBoolean("hostSupportsMirrorDisplay", false);
            snap.hostSupportsStreamQuality = obj.optBoolean("hostSupportsStreamQuality", false);
            snap.hostSupportsStylusPen = obj.optBoolean("hostSupportsStylusPen", false);
            snap.hostSupportsCanvasNativeTouch = obj.optBoolean("hostSupportsCanvasNativeTouch", false);
            snap.hostSupportsColorProfile = obj.optBoolean("hostSupportsColorProfile", false);
            snap.hostSupportsHdr10 = obj.optBoolean("hostSupportsHdr10", false);
            snap.hdrFallback8Bit = obj.optBoolean("hdrFallback8Bit", false);
            snap.hostSupportsClipboardSync = obj.optBoolean("hostSupportsClipboardSync", false);
            snap.hostSupportsTextInput = obj.optBoolean("hostSupportsTextInput", false);
            snap.hostSupportsMicUplink = obj.optBoolean("hostSupportsMicUplink", false);
            snap.micRequested = obj.optBoolean("micRequested", false);
            snap.micRemoteMuted = obj.optBoolean("micRemoteMuted", false);
            snap.micDriverUnavailable = obj.optBoolean("micDriverUnavailable", false);
            snap.micHostAck = obj.optBoolean("micHostAck", false);
            snap.micHotStandby = obj.optBoolean("micHotStandby", false);
            snap.micMuted = obj.optBoolean("micMuted", true);
            snap.micControlSeq = obj.optLong("micControlSeq", 0L);
            snap.micSessionGen = obj.optLong("micSessionGen", 0L);
            snap.micRequestGen = obj.optLong("micRequestGen", 0L);
            snap.tabletTargetWidth = obj.optInt("tabletTargetWidth", 0);
            snap.tabletTargetHeight = obj.optInt("tabletTargetHeight", 0);
            snap.hostOs = obj.optString("hostOs", "unknown");
            snap.trackpadBackend = obj.optString("trackpadBackend", "unknown");
            snap.inputCapabilities = obj.optLong("inputCapabilities", 0L);
            snap.audioActive = obj.optBoolean("audioActive", false);
            snap.audioFillMs = obj.optDouble("audioFillMs", 0.0);
            snap.audioTargetMs = obj.optDouble("audioTargetMs", 0.0);
            snap.audioRatePpm = obj.optDouble("audioRatePpm", 0.0);
            snap.audioUnderruns = obj.optLong("audioUnderruns", 0L);
            snap.audioTrims = obj.optLong("audioTrims", 0L);
            snap.audioMode = obj.optString("audioMode", "未启用");
            snap.transport = obj.optString("transport", "none");
            snap.lanIsUsbIp = obj.optBoolean("lanIsUsbIp", false);
            snap.lanIp = obj.optString("lanIp", "");
            snap.lanHostName = obj.optString("lanHostName", "");
            snap.lanFingerprint = obj.optString("lanFingerprint", "");
            snap.lanRttMs = obj.optDouble("lanRttMs", -1.0);
            snap.lanLossPct = obj.optDouble("lanLossPct", 0.0);
            snap.lanFecRecovered = obj.optLong("lanFecRecovered", 0L);
            snap.lanUnrecoverable = obj.optLong("lanUnrecoverable", 0L);
            snap.lanBitrateKbps = obj.optLong("lanBitrateKbps", 0L);
            snap.lanError = obj.optString("lanError", "");
            snap.streamId = obj.optLong("streamId", 0L);
            snap.sessionGeneration = obj.optLong("sessionGeneration", 0L);
            snap.clientReceiveFrames = obj.optLong("clientReceiveFrames", 0L);
            snap.clientReceiveWindowFrames = obj.optLong("clientReceiveWindowFrames", 0L);
            snap.clientReceiveWindowElapsedNs = obj.optLong("clientReceiveWindowElapsedNs", 0L);
            snap.clientReceiveWindowFps = obj.optDouble("clientReceiveWindowFps", 0.0);
            snap.clientReceiveEpoch = obj.optLong("clientReceiveEpoch", 0L);
            snap.clientReceiveRollbackCount = obj.optLong("clientReceiveRollbackCount", 0L);
            snap.clientReceiveRollbackDetected = obj.optBoolean("clientReceiveRollbackDetected", false);
            snap.clientSubmitFrames = obj.optLong("clientSubmitFrames", 0L);
            snap.clientSubmitWindowFrames = obj.optLong("clientSubmitWindowFrames", 0L);
            snap.clientSubmitWindowElapsedNs = obj.optLong("clientSubmitWindowElapsedNs", 0L);
            snap.clientSubmitWindowFps = obj.optDouble("clientSubmitWindowFps", 0.0);
            snap.clientSubmitEpoch = obj.optLong("clientSubmitEpoch", 0L);
            snap.clientSubmitRollbackCount = obj.optLong("clientSubmitRollbackCount", 0L);
            snap.clientSubmitRollbackDetected = obj.optBoolean("clientSubmitRollbackDetected", false);
            snap.clientRenderFrames = obj.optLong("clientRenderFrames", 0L);
            snap.clientRenderWindowFrames = obj.optLong("clientRenderWindowFrames", 0L);
            snap.clientRenderWindowElapsedNs = obj.optLong("clientRenderWindowElapsedNs", 0L);
            snap.clientRenderWindowFps = obj.optDouble("clientRenderWindowFps", 0.0);
            snap.clientRenderEpoch = obj.optLong("clientRenderEpoch", 0L);
            snap.clientRenderRollbackCount = obj.optLong("clientRenderRollbackCount", 0L);
            snap.clientRenderRollbackDetected = obj.optBoolean("clientRenderRollbackDetected", false);
            snap.keyframeCount = obj.optLong("keyframeCount", 0L);
            snap.keyframeWindow = obj.optLong("keyframeWindow", 0L);
            snap.keyframeEpoch = obj.optLong("keyframeEpoch", 0L);
            snap.keyframeRollbackCount = obj.optLong("keyframeRollbackCount", 0L);
            snap.keyframeRollbackDetected = obj.optBoolean("keyframeRollbackDetected", false);
            snap.mftCongestion = obj.optLong("mftCongestion", 0L);
            snap.mftCongestionWindow = obj.optLong("mftCongestionWindow", 0L);
            snap.idrReject = obj.optLong("idrReject", 0L);
            snap.idrRejectWindow = obj.optLong("idrRejectWindow", 0L);
            snap.idrRejectEpoch = obj.optLong("idrRejectEpoch", 0L);
            snap.idrRejectRollbackCount = obj.optLong("idrRejectRollbackCount", 0L);
            snap.idrRejectRollbackDetected = obj.optBoolean("idrRejectRollbackDetected", false);
            snap.unrecoverable = obj.optLong("unrecoverable", 0L);
            snap.unrecoverableWindow = obj.optLong("unrecoverableWindow", 0L);
            snap.unrecoverableEpoch = obj.optLong("unrecoverableEpoch", 0L);
            snap.unrecoverableRollbackCount = obj.optLong("unrecoverableRollbackCount", 0L);
            snap.unrecoverableRollbackDetected = obj.optBoolean("unrecoverableRollbackDetected", false);
            snap.udpBytesReceived = obj.optLong("udpBytesReceived", 0L);
            snap.udpDataBytesReceived = obj.optLong("udpDataBytesReceived", 0L);
            snap.udpFecBytesReceived = obj.optLong("udpFecBytesReceived", 0L);
            snap.udpBytesWindow = obj.optLong("udpBytesWindow", 0L);
            snap.udpDataBytesWindow = obj.optLong("udpDataBytesWindow", 0L);
            snap.udpFecBytesWindow = obj.optLong("udpFecBytesWindow", 0L);
            snap.tcpBytesReceived = obj.optLong("tcpBytesReceived", 0L);
            snap.tcpBytesSent = obj.optLong("tcpBytesSent", 0L);
            snap.tcpBytesWindow = obj.optLong("tcpBytesWindow", 0L);
            snap.tcpFallbackFrames = obj.optLong("tcpFallbackFrames", 0L);
            snap.tcpFallbackFramesWindow = obj.optLong("tcpFallbackFramesWindow", 0L);
            snap.tcpVideoFrames = obj.optLong("tcpVideoFrames", 0L);
            snap.tcpVideoFramesWindow = obj.optLong("tcpVideoFramesWindow", 0L);
            snap.measuredBitrateKbps = obj.optDouble("measuredBitrateKbps", 0.0);
            snap.targetBitrateKbps = obj.optLong("targetBitrateKbps", 0L);
            snap.targetBitrateSource = obj.optString("targetBitrateSource", "client_max_cap");
            snap.recoveryRequests = obj.optLong("recoveryRequests", 0L);
            snap.recoveryPeerRequests = obj.optLong("recoveryPeerRequests", 0L);
            snap.recoveryCongestionRequests = obj.optLong("recoveryCongestionRequests", 0L);
            snap.recoveryClientRequests = obj.optLong("recoveryClientRequests", 0L);
            snap.recoveryCompleted = obj.optLong("recoveryCompleted", 0L);
            snap.recoverySuperseded = obj.optLong("recoverySuperseded", 0L);
            snap.recoveryPending = obj.optLong("recoveryPending", 0L);
            snap.recoveryLastWaitNs = obj.optLong("recoveryLastWaitNs", 0L);
            snap.recoveryMaxWaitNs = obj.optLong("recoveryMaxWaitNs", 0L);
            snap.recoveryEpoch = obj.optLong("recoveryEpoch", 0L);
            snap.recoveryLastSource = obj.optString("recoveryLastSource", "none");
            snap.idrCooldownRejects = obj.optLong("idrCooldownRejects", 0L);
            snap.lastDisconnectValid = obj.optBoolean("lastDisconnectValid", false);
            snap.lastDisconnectReason = obj.optString("lastDisconnectReason", "");
            snap.lastDisconnectGeneration = obj.optLong("lastDisconnectGeneration", 0L);
            snap.lastDisconnectLinkId = obj.optLong("lastDisconnectLinkId", 0L);
            snap.lastDisconnectAtUnixMs = obj.optLong("lastDisconnectAtUnixMs", 0L);
            snap.reconnectAttempts = obj.optLong("reconnectAttempts", 0L);
            snap.reconnectCompleted = obj.optLong("reconnectCompleted", 0L);
            snap.reconnectLastDurationMs = obj.optLong("reconnectLastDurationMs", 0L);
            snap.reconnectMaxDurationMs = obj.optLong("reconnectMaxDurationMs", 0L);
            snap.reconnectLastSource = obj.optString("reconnectLastSource", "");
            snap.error = obj.optString("error", "");
            return snap;
        } catch (Exception ignored) {
            return null;
        }
    }

    static float normalizeTrackpadSpeed(float value) {
        if (!Float.isFinite(value)) {
            return DEFAULT_TRACKPAD_SPEED;
        }
        final float clamped = Math.min(TRACKPAD_SPEED_MAX, Math.max(TRACKPAD_SPEED_MIN, value));
        return Math.round(clamped * 20f) / 20f;
    }

    static String formatTrackpadSpeed(float value) {
        return String.format(Locale.US, "%.2f×", normalizeTrackpadSpeed(value));
    }

    static float normalizeTrackpadScrollSpeed(float value) {
        if (!Float.isFinite(value)) {
            return DEFAULT_TRACKPAD_SCROLL_SPEED;
        }
        final float clamped = Math.min(
            TRACKPAD_SCROLL_SPEED_MAX, Math.max(TRACKPAD_SCROLL_SPEED_MIN, value));
        return Math.round(clamped * 20f) / 20f;
    }

    static String formatTrackpadScrollSpeed(float value) {
        return String.format(Locale.US, "%.2f×", normalizeTrackpadScrollSpeed(value));
    }

    static int encodeTrackpadScrollSpeedForWire(float value) {
        return Math.round(normalizeTrackpadScrollSpeed(value) * 1000f);
    }

    static int normalizeStreamQualityPreset(int value) {
        return value == 1 ? 1 : 0;
    }

    static String streamQualityDisplayName(int preset) {
        return normalizeStreamQualityPreset(preset) == 1 ? "文字清晰" : "标准";
    }

    static int normalizeMaxBitrateMbps(int value) {
        if (value <= 0) {
            return 0;
        }
        return Math.min(120, Math.max(5, value));
    }

    static String maxBitrateDisplayName(int mbps) {
        final int normalized = normalizeMaxBitrateMbps(mbps);
        return normalized == 0 ? "自动" : (normalized + " Mbps");
    }

    static int normalizeColorProfileMode(int mode) {
        return (mode >= 0 && mode <= 2) ? mode : 0;
    }

    static String colorProfileDisplayName(int mode) {
        final int normalized = normalizeColorProfileMode(mode);
        if (normalized == 1) {
            return "标准 sRGB";
        }
        if (normalized == 2) {
            return "广色域 P3";
        }
        return "自动";
    }

    static List<WorkModeItem> buildWorkModesForState(
            AccessoryLink.State linkState,
            boolean frameReady,
            boolean disconnected,
            boolean isPhone,
            boolean hostSupportsMirrorDisplay) {
        return buildWorkModesForState(
            linkState, frameReady, disconnected, isPhone, hostSupportsMirrorDisplay, true);
    }

    static List<WorkModeItem> buildWorkModesForState(
            AccessoryLink.State linkState,
            boolean frameReady,
            boolean disconnected,
            boolean isPhone,
            boolean hostSupportsMirrorDisplay,
            boolean hostSupportsStylusPen) {
        final List<WorkModeItem> list = new ArrayList<>(4);
        String dispTag = "默认推荐";
        String dispDesc = "独立扩展桌面 · 支持触控与音频同步";
        if (linkState == AccessoryLink.State.ERROR) {
            dispTag = "需重试";
            dispDesc = "点击重试 USB 连接并恢复扩展桌面";
        } else if (disconnected) {
            dispTag = "可重连";
            dispDesc = "无需拔插数据线 · 点击重新连接扩展桌面";
        } else if (frameReady) {
            dispTag = isPhone ? "自动横屏" : "默认推荐";
        } else if (linkState == AccessoryLink.State.CONNECTED) {
            dispTag = "准备中";
            dispDesc = "正在同步虚拟屏分辨率与首帧画面";
        }
        list.add(new WorkModeItem(
            WORK_MODE_EXTEND_DISPLAY, "扩展副屏", dispDesc, dispTag,
            R.drawable.ic_quiet_display, true, true));

        String mirrorTag = "待连接";
        String mirrorDesc = "同步显示电脑主屏画面 · 适合演示与共享";
        boolean mirrorAvail = true;
        if (linkState == AccessoryLink.State.ERROR) {
            mirrorTag = "需重试";
        } else if (disconnected) {
            mirrorTag = "重连可用";
        } else if (linkState == AccessoryLink.State.CONNECTED && !hostSupportsMirrorDisplay) {
            mirrorTag = "需更新主机";
            mirrorDesc = "请升级电脑端桌伴至最新版本以启用镜像主屏";
            mirrorAvail = false;
        } else if (frameReady) {
            mirrorTag = isPhone ? "自动横屏" : "镜像模式";
        } else if (linkState == AccessoryLink.State.CONNECTED) {
            mirrorTag = "准备中";
        }
        list.add(new WorkModeItem(
            WORK_MODE_MIRROR_DISPLAY, "镜像主屏", mirrorDesc, mirrorTag,
            R.drawable.ic_quiet_display, false, mirrorAvail));

        String kbTag = "待连接";
        if (linkState == AccessoryLink.State.ERROR) {
            kbTag = "需重试";
        } else if (disconnected) {
            kbTag = "重连可用";
        } else if (linkState == AccessoryLink.State.CONNECTED) {
            kbTag = isPhone ? "自动横屏" : "外设模式";
        }
        list.add(new WorkModeItem(
            WORK_MODE_KEYBOARD_TRACKPAD, "键盘与触控板",
            "上键盘下触控板 · 低功耗键鼠输入与多指手势", kbTag,
            R.drawable.ic_quiet_touch, false, true));

        if (!isPhone) {
            String tabTag = "待连接";
            String tabDesc = "压感与倾斜手写画板 · 暗色画布与侧边快捷键";
            boolean tabAvail = true;
            if (linkState == AccessoryLink.State.ERROR) {
                tabTag = "需重试";
            } else if (disconnected) {
                tabTag = "重连可用";
            } else if (linkState == AccessoryLink.State.CONNECTED && !hostSupportsStylusPen) {
                tabTag = "需更新主机";
                tabDesc = "请升级电脑端桌伴至最新版本以启用数位板模式";
                tabAvail = false;
            } else if (linkState == AccessoryLink.State.CONNECTED) {
                tabTag = "绘画模式";
            }
            list.add(new WorkModeItem(
                WORK_MODE_DRAWING_TABLET, "数位板",
                tabDesc, tabTag,
                R.drawable.ic_quiet_touch, false, tabAvail));
        }
        return list;
    }

    static String hostOsDisplayName(String os) {
        if ("macos".equals(os)) {
            return "macOS";
        }
        if ("windows".equals(os)) {
            return "Windows";
        }
        return "桌面主机";
    }

    private static String normalizeHostOs(String value) {
        if ("macos".equals(value) || "windows".equals(value)) {
            return value;
        }
        return "desktop";
    }

    private static String normalizeHostChannel(String value) {
        return "lan".equals(value) ? "lan" : "usb";
    }

    private static boolean isCanonicalUsbHostId(String id) {
        return id != null && (id.startsWith("usb:macos:")
            || id.startsWith("usb:windows:")
            || id.startsWith("usb:desktop:"));
    }

    private static boolean isGenericHostDisplayName(String name) {
        final String trimmed = name != null ? name.trim() : "";
        return trimmed.isEmpty()
            || PRIMARY_USB_HOST_NAME.equals(trimmed)
            || "Mac 电脑".equals(trimmed)
            || "Windows 电脑".equals(trimmed)
            || "DeskMate".equals(trimmed)
            || "DeskMate Extended Display".equals(trimmed);
    }

    private static boolean areCompatibleHostOs(String a, String b) {
        return TextUtils.equals(a, b) || "desktop".equals(a) || "desktop".equals(b);
    }

    static boolean isSameRecentHost(RecentHostRecord a, RecentHostRecord b) {
        if (TextUtils.equals(a.id, b.id)) {
            return true;
        }
        if (!TextUtils.equals(a.channel, b.channel)) {
            return false;
        }
        if (!areCompatibleHostOs(a.os, b.os)) {
            return false;
        }
        final boolean aGeneric = isGenericHostDisplayName(a.name);
        final boolean bGeneric = isGenericHostDisplayName(b.name);
        if (!aGeneric && !bGeneric
                && a.name.trim().toLowerCase(Locale.US)
                    .equals(b.name.trim().toLowerCase(Locale.US))) {
            return true;
        }
        return (PRIMARY_USB_HOST_ID.equals(a.id) && aGeneric)
            || (PRIMARY_USB_HOST_ID.equals(b.id) && bGeneric);
    }

    private static RecentHostRecord mergeRecentHostRecords(RecentHostRecord preferred,
                                                           RecentHostRecord fallback) {
        final boolean usePrefId = isCanonicalUsbHostId(preferred.id)
            || !isCanonicalUsbHostId(fallback.id);
        final boolean usePrefName = !isGenericHostDisplayName(preferred.name)
            || isGenericHostDisplayName(fallback.name);
        return new RecentHostRecord(
            usePrefId ? preferred.id : fallback.id,
            usePrefName ? preferred.name : fallback.name,
            !"desktop".equals(preferred.os) ? preferred.os : fallback.os,
            preferred.channel,
            Math.max(preferred.lastConnectedAt, fallback.lastConnectedAt),
            !preferred.lastResolution.isEmpty() ? preferred.lastResolution : fallback.lastResolution,
            !preferred.lastCodec.isEmpty() ? preferred.lastCodec : fallback.lastCodec);
    }

    static List<RecentHostRecord> parseRecentHostsJson(String raw) {
        final List<RecentHostRecord> out = new ArrayList<>();
        if (raw == null || raw.trim().isEmpty()) {
            return out;
        }
        try {
            final JSONArray arr = new JSONArray(raw);
            for (int i = 0; i < arr.length(); i++) {
                final JSONObject obj = arr.optJSONObject(i);
                if (obj == null) {
                    continue;
                }
                final String id = obj.optString("id", "").trim();
                final String name = obj.optString("name", "").trim();
                if (id.isEmpty() || name.isEmpty()) {
                    continue;
                }
                final long ts = Math.max(0L, obj.optLong("lastConnectedAt", 0L));
                final RecentHostRecord candidate = new RecentHostRecord(
                    id, name,
                    normalizeHostOs(obj.optString("os", "desktop")),
                    normalizeHostChannel(obj.optString("channel", "usb")),
                    ts,
                    obj.optString("lastResolution", "").trim(),
                    obj.optString("lastCodec", "").trim());
                boolean merged = false;
                for (int j = 0; j < out.size(); j++) {
                    if (isSameRecentHost(out.get(j), candidate)) {
                        out.set(j, candidate.lastConnectedAt > out.get(j).lastConnectedAt
                            ? mergeRecentHostRecords(candidate, out.get(j))
                            : mergeRecentHostRecords(out.get(j), candidate));
                        merged = true;
                        break;
                    }
                }
                if (!merged && out.size() < 6) {
                    out.add(candidate);
                }
            }
        } catch (Exception ignored) {
            return new ArrayList<>();
        }
        return out;
    }

    static String serializeRecentHosts(List<RecentHostRecord> records) {
        final JSONArray arr = new JSONArray();
        for (final RecentHostRecord r : records) {
            try {
                final JSONObject obj = new JSONObject();
                obj.put("id", r.id);
                obj.put("name", r.name);
                obj.put("os", r.os);
                obj.put("channel", r.channel);
                obj.put("lastConnectedAt", r.lastConnectedAt);
                obj.put("lastResolution", r.lastResolution);
                obj.put("lastCodec", r.lastCodec);
                arr.put(obj);
            } catch (Exception ignored) {
            }
        }
        return arr.toString();
    }

    static List<RecentHostRecord> upsertRecentHost(List<RecentHostRecord> records,
                                                   RecentHostRecord next, int maxCount) {
        final int limit = maxCount > 0 ? maxCount : 6;
        RecentHostRecord mergedNext = next;
        final List<RecentHostRecord> rest = new ArrayList<>();
        for (final RecentHostRecord item : records) {
            if (isSameRecentHost(item, mergedNext)) {
                mergedNext = mergeRecentHostRecords(mergedNext, item);
            } else {
                rest.add(item);
            }
        }
        final List<RecentHostRecord> out = new ArrayList<>(limit);
        out.add(mergedNext);
        for (int i = 0; i < rest.size() && out.size() < limit; i++) {
            out.add(rest.get(i));
        }
        return out;
    }

    static List<RecentHostRecord> removeRecentHost(List<RecentHostRecord> records, String targetId) {
        final List<RecentHostRecord> out = new ArrayList<>();
        for (final RecentHostRecord r : records) {
            if (!TextUtils.equals(r.id, targetId)) {
                out.add(r);
            }
        }
        return out;
    }

    private static String fnv1a32Hex(String input) {
        int hash = 0x811c9dc5;
        for (int i = 0; i < input.length(); i++) {
            hash ^= (input.charAt(i) & 0xff);
            hash *= 0x01000193;
        }
        return String.format(Locale.US, "%08x", hash);
    }

    private static boolean isGenericHostSerial(String serial) {
        final String lower = serial.toLowerCase(Locale.US);
        return lower.isEmpty() || "1.0".equals(lower) || "0".equals(lower)
            || "unknown".equals(lower) || "deskmate".equals(lower);
    }

    private static boolean isGenericHostDescription(String desc) {
        return desc.isEmpty()
            || "Wired extended display for HarmonyOS devices".equals(desc)
            || "DeskMate Extended Display".equals(desc)
            || "DeskMate".equals(desc);
    }

    static ResolvedUsbHostIdentity resolveUsbHostIdentity(
            String serial, String description, String fallbackOs) {
        final String trimmedSerial = serial != null ? serial.trim() : "";
        final String trimmedDesc = description != null ? description.trim() : "";
        String os = "desktop";
        String id = "";

        if (trimmedSerial.startsWith("dm:v1:")) {
            final String[] parts = trimmedSerial.split(":");
            if (parts.length >= 4 && !parts[3].isEmpty()) {
                if ("macos".equals(parts[2])) {
                    os = "macos";
                } else if ("windows".equals(parts[2])) {
                    os = "windows";
                }
                id = "usb:" + os + ":" + parts[3];
            }
        } else if (!isGenericHostSerial(trimmedSerial)) {
            id = "usb:" + trimmedSerial;
        }

        if ("desktop".equals(os) && fallbackOs != null) {
            if ("macos".equals(fallbackOs)) {
                os = "macos";
            } else if ("windows".equals(fallbackOs)) {
                os = "windows";
            }
        }

        String parsedName = "";
        if (trimmedDesc.startsWith("DeskMate · ")) {
            parsedName = trimmedDesc.substring("DeskMate · ".length()).trim();
        } else if (trimmedDesc.startsWith("DeskMate - ")) {
            parsedName = trimmedDesc.substring("DeskMate - ".length()).trim();
        } else if (!isGenericHostDescription(trimmedDesc)) {
            parsedName = trimmedDesc;
        }

        if (id.isEmpty() && !parsedName.isEmpty()) {
            id = "usb:name:" + fnv1a32Hex(parsedName.toLowerCase(Locale.US));
        }
        if (id.isEmpty()) {
            id = PRIMARY_USB_HOST_ID;
        }

        String name = parsedName;
        if (name.isEmpty()) {
            if ("macos".equals(os)) {
                name = "Mac 电脑";
            } else if ("windows".equals(os)) {
                name = "Windows 电脑";
            } else {
                name = PRIMARY_USB_HOST_NAME;
            }
        }
        return new ResolvedUsbHostIdentity(id, name, os);
    }

    static String formatRelativeConnectedTime(long timestampMs, long nowMs) {
        if (timestampMs <= 0L) {
            return "最近";
        }
        final long diffMs = Math.max(0L, nowMs - timestampMs);
        if (diffMs < 60_000L) {
            return "刚刚";
        }
        if (diffMs < 3_600_000L) {
            return Math.max(1L, diffMs / 60_000L) + " 分钟前";
        }
        final Calendar target = Calendar.getInstance();
        target.setTimeInMillis(timestampMs);
        final Calendar now = Calendar.getInstance();
        now.setTimeInMillis(nowMs);
        final String hhmm = String.format(Locale.US, "%02d:%02d",
            target.get(Calendar.HOUR_OF_DAY), target.get(Calendar.MINUTE));
        final Calendar startNow = (Calendar) now.clone();
        startNow.set(Calendar.HOUR_OF_DAY, 0);
        startNow.set(Calendar.MINUTE, 0);
        startNow.set(Calendar.SECOND, 0);
        startNow.set(Calendar.MILLISECOND, 0);
        final Calendar startTarget = (Calendar) target.clone();
        startTarget.set(Calendar.HOUR_OF_DAY, 0);
        startTarget.set(Calendar.MINUTE, 0);
        startTarget.set(Calendar.SECOND, 0);
        startTarget.set(Calendar.MILLISECOND, 0);
        final long dayDiff = Math.round(
            (double) (startNow.getTimeInMillis() - startTarget.getTimeInMillis()) / 86_400_000.0);
        if (dayDiff == 0L) {
            return "今天 " + hhmm;
        }
        if (dayDiff == 1L) {
            return "昨天 " + hhmm;
        }
        if (dayDiff > 1L && dayDiff <= 6L) {
            return dayDiff + " 天前";
        }
        return (target.get(Calendar.MONTH) + 1) + "月" + target.get(Calendar.DAY_OF_MONTH) + "日 " + hhmm;
    }

    static HostDeviceItem recentRecordToOfflineItem(RecentHostRecord record, long nowMs) {
        final String timeText = formatRelativeConnectedTime(record.lastConnectedAt, nowMs);
        final String channelText = "lan".equals(record.channel) ? "局域网" : "USB 直连";
        final String osPrefix = !"desktop".equals(record.os)
            ? (hostOsDisplayName(record.os) + " · ")
            : "";
        final String meta = !record.lastResolution.isEmpty()
            ? (osPrefix + "上次连接：" + timeText + " · " + channelText + " · " + record.lastResolution)
            : (osPrefix + "上次连接：" + timeText + " · " + channelText);
        return new HostDeviceItem(record.id, record.name, record.os, "离线", meta, record.lastConnectedAt);
    }

    static String normalizeCodec(String value) {
        if ("hevc".equals(value) || "h264".equals(value)) {
            return value;
        }
        return "auto";
    }

    static String codecDisplayName(String value) {
        if ("hevc".equals(value)) {
            return "HEVC (H.265)";
        }
        if ("h264".equals(value)) {
            return "H.264 (AVC)";
        }
        return "自动（优先 HEVC）";
    }

    static int normalizeRefreshHz(int encodedHz) {
        for (int candidate : REFRESH_VALUES) {
            if (candidate == encodedHz) {
                return encodedHz;
            }
        }
        return 0;
    }

    static String refreshDisplayName(int encodedHz) {
        for (int i = 0; i < REFRESH_VALUES.length; i++) {
            if (REFRESH_VALUES[i] == encodedHz) {
                return REFRESH_TITLES[i];
            }
        }
        return "自动";
    }

    static String normalizeResolutionKey(String value) {
        if (value != null) {
            for (String candidate : RESOLUTION_VALUES) {
                if (candidate.equals(value)) {
                    return candidate;
                }
            }
        }
        return "auto";
    }

    static int clampCustomWidth(int value) {
        final int clamped = Math.min(3840, Math.max(640, value));
        return clamped & ~1;
    }

    static int clampCustomHeight(int value) {
        final int clamped = Math.min(2160, Math.max(480, value));
        return clamped & ~1;
    }

    static int[] resolveTargetResolutionDims(String preferredResolution, int customWidth, int customHeight) {
        return resolveTargetResolutionDims(preferredResolution, customWidth, customHeight, false);
    }

    static int[] resolveTargetResolutionDims(String preferredResolution, int customWidth, int customHeight, boolean portrait) {
        final String key = normalizeResolutionKey(preferredResolution);
        if ("auto".equals(key)) {
            return new int[] { 0, 0 };
        }
        int landW = 0;
        int landH = 0;
        if ("custom".equals(key)) {
            landW = clampCustomWidth(Math.max(customWidth, customHeight));
            landH = clampCustomHeight(Math.min(customWidth, customHeight));
        } else {
            for (int i = 0; i < RESOLUTION_VALUES.length; i++) {
                if (RESOLUTION_VALUES[i].equals(key)) {
                    landW = RESOLUTION_WIDTHS[i];
                    landH = RESOLUTION_HEIGHTS[i];
                    break;
                }
            }
        }
        if (landW <= 0 || landH <= 0) {
            return new int[] { 0, 0 };
        }
        return portrait ? new int[] { landH, landW } : new int[] { landW, landH };
    }

    static String resolutionDisplayName(String preferredResolution, int customWidth, int customHeight) {
        final String key = normalizeResolutionKey(preferredResolution);
        if ("auto".equals(key)) {
            return "自适应（跟随屏幕）";
        }
        if ("custom".equals(key)) {
            final int[] dims = resolveTargetResolutionDims(preferredResolution, customWidth, customHeight);
            return "自定义（" + dims[0] + "×" + dims[1] + "）";
        }
        for (int i = 0; i < RESOLUTION_VALUES.length; i++) {
            if (RESOLUTION_VALUES[i].equals(key)) {
                return RESOLUTION_TITLES[i];
            }
        }
        return "自适应";
    }

    static float parseNegotiatedRefreshHz(String resolution) {
        if (resolution == null) {
            return 0.0f;
        }
        final int at = resolution.lastIndexOf('@');
        if (at < 0 || at + 1 >= resolution.length()) {
            return 0.0f;
        }
        try {
            final float hz = Float.parseFloat(resolution.substring(at + 1).trim());
            return hz > 0.0f ? hz : 0.0f;
        } catch (NumberFormatException ignored) {
            return 0.0f;
        }
    }

    static void setTextIfChanged(TextView view, String text) {
        if (view != null && !TextUtils.equals(view.getText(), text)) {
            view.setText(text);
        }
    }

    static int dp(Context context, float value) {
        return DeviceLayout.dp(context, value);
    }

    static LinearLayout.LayoutParams bottomMarginLp(Context context, float dpVal) {
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(context, dpVal);
        return lp;
    }

    static LinearLayout.LayoutParams rightMarginLp(Context context, float dpVal) {
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.rightMargin = dp(context, dpVal);
        return lp;
    }

    static View makeHairlineDivider(Context context, int color, float strokeDp) {
        final View divider = new View(context);
        divider.setBackgroundColor(color);
        divider.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, Math.max(1, dp(context, strokeDp))));
        return divider;
    }

    private static volatile boolean reduceMotionOverride;

    static void setReduceMotion(boolean enabled) {
        reduceMotionOverride = enabled;
    }

    static boolean isReduceMotion() {
        return reduceMotionOverride;
    }

    static boolean areAnimationsEnabled(Context context) {
        if (reduceMotionOverride) {
            return false;
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            return ValueAnimator.areAnimatorsEnabled();
        }
        try {
            return Settings.Global.getFloat(
                context.getContentResolver(), Settings.Global.ANIMATOR_DURATION_SCALE, 1f) > 0f;
        } catch (Throwable ignored) {
            return true;
        }
    }

    static float rubberbandOffset(float overscroll, float dimension, float coeff) {
        if (dimension <= 0f || overscroll == 0f) {
            return 0f;
        }
        final float sign = overscroll < 0f ? -1f : 1f;
        final float abs = Math.abs(overscroll);
        return sign * ((1.0f - (1.0f / ((abs * coeff / dimension) + 1.0f))) * dimension);
    }

    static final android.view.animation.Interpolator UI_SPRING_INTERPOLATOR =
        new android.view.animation.PathInterpolator(0.22f, 1.0f, 0.36f, 1.0f);

    @SuppressLint("ClickableViewAccessibility")
    static void attachPressScale(View view) {
        view.setOnTouchListener((v, event) -> {
            if (!areAnimationsEnabled(v.getContext())) {
                return false;
            }
            final int action = event.getActionMasked();
            if (action == MotionEvent.ACTION_DOWN) {
                v.animate().cancel();
                v.animate().scaleX(0.97f).scaleY(0.97f)
                    .setDuration(85L)
                    .setInterpolator(UI_SPRING_INTERPOLATOR)
                    .start();
            } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                v.animate().cancel();
                v.animate().scaleX(1f).scaleY(1f)
                    .setDuration(180L)
                    .setInterpolator(UI_SPRING_INTERPOLATOR)
                    .start();
            }
            return false;
        });
    }

    /**
     * Bounds-only layout transition (mirrors HarmonyOS uiSpringAnimateParam):
     * smoothly reflows sibling positions/sizes without Fade-Out blanking.
     */
    static void beginBoundsTransition(ViewGroup container) {
        beginBoundsTransition(container, 260L);
    }

    static void beginBoundsTransition(ViewGroup container, long durationMs) {
        if (container == null || !areAnimationsEnabled(container.getContext())) {
            return;
        }
        final android.transition.ChangeBounds changeBounds = new android.transition.ChangeBounds();
        changeBounds.setDuration(durationMs);
        changeBounds.setInterpolator(UI_SPRING_INTERPOLATOR);
        TransitionManager.beginDelayedTransition(container, changeBounds);
    }

    static void beginGentleTransition(ViewGroup container) {
        beginBoundsTransition(container, 260L);
    }

    /**
     * Mirrors HarmonyOS Motion.ets panelExpandTransition:
     * animates only the expanding panel (opacity + subtle Y slide + optional scale).
     */
    static void animatePanelEnter(View view, float offsetYDp, boolean withScale) {
        if (view == null) return;
        view.animate().cancel();
        if (!areAnimationsEnabled(view.getContext())) {
            view.setAlpha(1f);
            view.setTranslationY(0f);
            view.setScaleX(1f);
            view.setScaleY(1f);
            return;
        }
        view.setAlpha(0f);
        view.setTranslationY(dp(view.getContext(), offsetYDp));
        if (withScale) {
            view.setPivotX(view.getWidth() > 0 ? view.getWidth() * 0.5f : 0f);
            view.setPivotY(0f);
            view.setScaleX(0.98f);
            view.setScaleY(0.98f);
        }
        final android.view.ViewPropertyAnimator anim = view.animate()
            .alpha(1f)
            .translationY(0f)
            .setDuration(260L)
            .setInterpolator(UI_SPRING_INTERPOLATOR);
        if (withScale) {
            anim.scaleX(1f).scaleY(1f);
        }
        anim.start();
    }

    /**
     * Mirrors HarmonyOS Motion.ets cardSwapTransition:
     * subtle opacity + 0.98->1.0 scale entrance anchored at top-center.
     */
    static void animateCardSwap(View view) {
        if (view == null) return;
        view.animate().cancel();
        if (!areAnimationsEnabled(view.getContext())) {
            view.setAlpha(1f);
            view.setScaleX(1f);
            view.setScaleY(1f);
            return;
        }
        view.setAlpha(0f);
        view.setScaleX(0.985f);
        view.setScaleY(0.985f);
        view.post(() -> {
            view.setPivotX(view.getWidth() * 0.5f);
            view.setPivotY(0f);
            view.animate()
                .alpha(1f)
                .scaleX(1f)
                .scaleY(1f)
                .setDuration(260L)
                .setInterpolator(UI_SPRING_INTERPOLATOR)
                .start();
        });
    }

    static void animateChevron(View chevron, boolean expanded, float expandedDeg) {
        if (chevron == null) return;
        final float target = expanded ? expandedDeg : 0f;
        chevron.animate().cancel();
        if (!areAnimationsEnabled(chevron.getContext())) {
            chevron.setRotation(target);
            return;
        }
        chevron.animate()
            .rotation(target)
            .setDuration(240L)
            .setInterpolator(UI_SPRING_INTERPOLATOR)
            .start();
    }

    static TextView makePageHeader(Context context, StudioDrawables.Palette palette,
                                   String titleText, float titleSp) {
        final TextView title = new TextView(context);
        title.setText(titleText);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, titleSp);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setLetterSpacing(-0.02f);
        title.setTextColor(palette.ink);
        return title;
    }

    static View makeSmallActionButton(Context context, StudioDrawables.Palette palette,
                                      String label, boolean accentTone, Runnable onTap) {
        return makeSmallActionButton(context, palette, label, accentTone, 0, onTap);
    }

    static View makeSmallActionButton(Context context, StudioDrawables.Palette palette,
                                      String label, boolean accentTone, int leadingIconRes,
                                      Runnable onTap) {
        final TextView btn = new TextView(context);
        btn.setText(label);
        btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        btn.setTypeface(accentTone ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        btn.setTextColor(accentTone ? palette.accent : palette.ink);
        btn.setGravity(Gravity.CENTER);
        btn.setPadding(dp(context, 16f), 0, dp(context, 16f), 0);
        if (leadingIconRes != 0) {
            UiIcons.setLeadingCompoundIcon(
                btn, leadingIconRes, accentTone ? palette.accent : palette.ink, 18f, 6f);
        }
        btn.setBackground(StudioDrawables.card(
            context,
            accentTone ? palette.accentSoft : palette.subtle,
            Color.TRANSPARENT,
            12f, 0f));
        btn.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(context, 38f)));
        attachPressScale(btn);
        btn.setOnClickListener(v -> onTap.run());
        return btn;
    }

    static ImageView makeChevronView(Context context, StudioDrawables.Palette palette,
                                     boolean expanded) {
        final ImageView icon = UiIcons.decorativeImage(
            context,
            R.drawable.ic_quiet_chevron_right,
            palette.inkMuted,
            18f);
        icon.setRotation(expanded ? 90f : 0f);
        icon.setLayoutParams(new LinearLayout.LayoutParams(dp(context, 18f), dp(context, 18f)));
        return icon;
    }

    static void clampMaxWidth(Activity activity, LinearLayout view, int maxWidthDp) {
        final float widthDp = DeviceLayout.windowWidthDp(activity);
        if (widthDp > maxWidthDp) {
            final ViewGroup.LayoutParams lp = view.getLayoutParams();
            lp.width = dp(activity, maxWidthDp);
            view.setLayoutParams(lp);
        }
    }
}
