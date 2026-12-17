package dev.deskmate.client;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.Typeface;
import android.hardware.display.DisplayManager;
import android.hardware.usb.UsbAccessory;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.text.InputType;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Display;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

public final class MainActivity extends Activity implements SurfaceHolder.Callback {
    private static final String PREFS_NAME = "deskmate_prefs";
    private static final String KEY_SHOW_FPS = "deskMateShowFps";
    private static final String KEY_CODEC = "deskMateCodec";
    private static final String KEY_STREAM_QUALITY = "deskMateStreamQuality";
    private static final String KEY_MAX_BITRATE_MBPS = "deskMateMaxBitrateMbps";
    private static final String KEY_COLOR_PROFILE = "deskMateColorProfile";
    private static final String KEY_DYNAMIC_RANGE_MODE = "deskMateDynamicRangeMode";
    private static final String KEY_REFRESH_HZ = "deskMateRefreshHz";
    private static final String KEY_RESOLUTION = "deskMateResolution";
    private static final String KEY_CUSTOM_WIDTH = "deskMateCustomWidth";
    private static final String KEY_CUSTOM_HEIGHT = "deskMateCustomHeight";
    private static final String KEY_SAFE_AREA_MODE = "deskMateSafeAreaMode";
    private static final String KEY_DISPLAY_ORIENTATION = "deskMateDisplayOrientation";
    private static final String KEY_KEYBOARD_HAPTICS = "deskMateKeyboardHaptics";
    private static final String KEY_TRACKPAD_SPEED = "deskMateTrackpadSpeed";
    private static final String KEY_TRACKPAD_SCROLL_SPEED = "deskMateTrackpadScrollSpeed";
    private static final String KEY_RECENT_HOSTS = "deskMateRecentHosts";
    private static final String KEY_ASKED_NOTIF_PERMISSION = "deskMateAskedNotifPermission";
    private static final String KEY_CLIPBOARD_SYNC_RECEIVE = "deskMateClipboardSyncReceive";
    private static final String KEY_DEFAULT_CONNECT_MODE = "default_connect_mode";
    private static final String KEY_LAST_WORK_MODE = "last_work_mode";
    private static final String KEY_LAN_FEC_MODE = "deskMateLanFecMode";
    private static final int REQ_POST_NOTIFICATIONS = 1001;
    private static final int REQ_RECORD_AUDIO = 1002;

    private static final long DISPLAY_STALL_TIMEOUT_MS = 4000L;
    private static final long DISPLAY_DISCONNECTED_TIMEOUT_MS = 2000L;
    private static final long DISPLAY_RECONNECT_FALLBACK_MS = 5000L;
    private static final long AUTO_ROTATE_DEBOUNCE_MS = 600L;
    private static final long[] KEYBOARD_RECONNECT_DELAYS_MS = {
        800L, 1500L, 2500L, 4000L, 6000L
    };

    private StudioDrawables.Palette palette;

    private View rootView;
    private SurfaceView surfaceView;
    private LinearLayout shellContainer;
    private LinearLayout headerContainer;
    private View headerDivider;
    private FrameLayout bodyHost;
    private ScrollView scrollView;
    private LinearLayout contentContainer;
    private LinearLayout settingsSplitContainer;
    private FrameLayout keyboardContainer;
    private FrameLayout tabletContainer;
    private FrameLayout displayHudContainer;
    private FrameLayout displayTransitionOverlay;
    private TextView displayTransitionTitleView;
    private TextView displayTransitionSubtitleView;
    private final DisplayTransitionState displayTransition = new DisplayTransitionState();

    private DisplayHudController displayHudController;
    private final PenInputRouter displayPenInputRouter = new PenInputRouter();
    private final CanvasGestureRecognizer displayGestureRecognizer = new CanvasGestureRecognizer();
    private boolean hadActiveFingerContacts;
    private boolean hadLegacyDirectFingerContacts;
    private boolean displayCanvasTouchActive;
    private boolean canvasGesturesEnabled = true;
    private String canvasGestureActivation = CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW;
    private boolean penOnlyMode = false;
    private LinearLayout displayGestureToastPill;
    private TextView displayGestureToastTextView;
    private Runnable displayGestureToastHideTask;
    private KeyboardTrackpadView keyboardTrackpadView;
    private DrawingTabletView drawingTabletView;
    private PressureCurveModal settingsPressureCurveModal;
    private PressureCurve.Config pressureCurveConfig = PressureCurve.createDefaultConfig();
    private final HomeSection homeSection = new HomeSection();
    private final SettingsSection settingsSection = new SettingsSection();
    private final DiagnosticsSection diagnosticsSection = new DiagnosticsSection();

    private AccessoryLink accessoryLink;
    private LanNsdDiscovery lanNsdDiscovery;
    private boolean lanSessionActive;
    private boolean lanConnecting;
    private String lanActiveTransport = "none";
    private String lanTargetIp = "";
    private int lanTargetPort = LanClientPolicy.DEFAULT_TCP_PORT;
    private String lanTargetHostName = "";
    private String lanStatusNotice = "";
    private int lanFecMode = LanClientPolicy.FEC_AUTO;
    private boolean lanScanning;
    private final List<LanClientPolicy.LanHostEntry> lanNsdHosts = new ArrayList<>();
    private final List<LanClientPolicy.LanHostEntry> lanUdpHosts = new ArrayList<>();
    private final List<LanClientPolicy.LanHostEntry> lanTrustedHosts = new ArrayList<>();
    private List<LanClientPolicy.LanHostEntry> mergedLanHosts = new ArrayList<>();
    private final BackgroundAudioKeeper backgroundAudioKeeper = new BackgroundAudioKeeper();
    private final MicCapturer micCapturer = new MicCapturer();
    private final MicSessionGate micGate = new MicSessionGate();
    private MicSessionGate.PermissionToken pendingMicPermissionToken = null;
    private boolean micActive = false;
    private boolean micMuted = false;
    private boolean micHeadphoneHintShown = false;
    private boolean askedNotificationPermission;
    private long nativeHandle;
    private Surface surface;
    private ParcelFileDescriptor pendingDescriptor;
    private boolean started;
    private boolean touchCaptureActive;

    private final Handler handler = new Handler(Looper.getMainLooper());
    private int[] pointerIds = new int[10];
    private float[] pointerXs = new float[10];
    private float[] pointerYs = new float[10];

    private SharedPreferences prefs;
    private boolean isPhone;
    private boolean compactLayout;
    private String appVersionName = "1.21.0";
    private int appVersionCode = 24;
    private String appPackageName = "dev.deskmate.client";

    private WindowInsets lastWindowInsets;
    private DeviceLayout.SafeInsets safeInsets = new DeviceLayout.SafeInsets(0, 0, 0, 0);
    private DeviceLayout.SafeInsets cutoutInsets = new DeviceLayout.SafeInsets(0, 0, 0, 0);
    private int cornerRadiusPx;
    private DisplayManager displayManager;
    private final DisplayManager.DisplayListener displayListener = new DisplayManager.DisplayListener() {
        @Override public void onDisplayAdded(int displayId) {}
        @Override public void onDisplayRemoved(int displayId) {}

        @Override
        public void onDisplayChanged(int displayId) {
            final Display current = currentDisplay();
            if (current != null && current.getDisplayId() != displayId) {
                return;
            }
            if (rootView != null) {
                rootView.requestApplyInsets();
            }
            reportDisplayMetrics();
            applyDisplayViewport();
        }
    };

    private UiModels.Page page = UiModels.Page.HOME;
    private UiModels.Page diagnosticsReturnPage = UiModels.Page.HOME;
    private AccessoryLink.Snapshot link =
        new AccessoryLink.Snapshot(AccessoryLink.State.SEARCHING, "starting", -1);
    private long linkAuthorizingSinceMs;
    private long linkSearchingSinceMs = System.currentTimeMillis();
    private UiModels.EngineSnapshot engine;
    private String rawEngineJson = "{}";

    private boolean frameReady;
    private boolean controlsExpanded;
    private boolean showFps;
    private String preferredCodec = "auto";
    private int streamQualityPreset;
    private int maxBitrateMbps;
    private int colorProfileMode;
    private int activeColorProfile;
    private int dynamicRangeMode;
    private int activeDynamicRange;
    private String activePixelFormat = "nv12";
    private boolean clientSupportsHevcMain10;
    private boolean clientSupportsHdr10Display;
    private String hevcHwCodecName = "";
    private int currentWorkMode = 1;
    private int lastDisplayWorkMode = 1;
    private boolean hostSupportsMirrorDisplay = true;
    private boolean hostSupportsStreamQuality = true;
    private boolean hostSupportsStylusPen;
    private boolean hostSupportsCanvasNativeTouch;
    private boolean hostSupportsColorProfile;
    private boolean hostSupportsHdr10;
    private boolean hdrFallback8Bit;
    private boolean hostSupportsClipboardSync;
    private boolean clipboardSyncReceive = true;
    private boolean usbAutoLaunch = UsbAutoLaunchPolicy.DEFAULT_ENABLED;
    private static final long MIRROR_AUTO_ENTER_TIMEOUT_MS = 6000L;
    private String defaultConnectMode = DefaultConnectModePolicy.MODE_STAY_HOME;
    private String lastWorkMode = "";
    private final DefaultConnectModePolicy.SessionController defaultConnectModeController =
        new DefaultConnectModePolicy.SessionController();
    private boolean pendingMirrorAutoEnter;
    private long pendingMirrorAutoEnterSinceMs;
    private long pendingMirrorBaselineRendered;
    private final ClipboardSyncHelper clipboardEchoGuard = new ClipboardSyncHelper();
    private int tabletTargetWidth;
    private int tabletTargetHeight;
    private long lastWorkModeRejectionCount;
    private int preferredRefreshHz;
    private String preferredResolution = "auto";
    private int customWidth = 1920;
    private int customHeight = 1080;
    private String customResolutionError = "";
    private String safeAreaMode = DeviceLayout.SAFE_AREA_AUTO;
    private String displayOrientation = DeviceLayout.ORIENTATION_LANDSCAPE;
    private boolean keyboardHaptics = true;
    private float trackpadSpeed = UiModels.DEFAULT_TRACKPAD_SPEED;
    private float trackpadScrollSpeed = UiModels.DEFAULT_TRACKPAD_SCROLL_SPEED;
    private String recentHostsJson = "[]";
    private String recentHostRecordedSig = "";
    private String handshakeHostOs = "unknown";
    private String trackpadBackend = "unknown";

    private Boolean sessionPortraitOverride;
    private boolean lastReportedPortrait;
    private boolean codecChangedWhileConnected;
    private boolean refreshChangedWhileConnected;
    private boolean resolutionChangedWhileConnected;
    private boolean safeAreaChangedWhileConnected;
    private boolean orientationChangedWhileConnected;
    private UiModels.SettingsCategory settingsCategory = UiModels.SettingsCategory.VIDEO;
    private String mobileExpandedCategory = UiModels.SettingsCategory.VIDEO.name();
    private boolean resolutionExpanded;
    private boolean refreshExpanded;

    private int fps;
    private int rxFps;
    private double dropRatePct;
    private double bitrateMbps;
    private double decodeAvgMs = -1.0;
    private double linkRttMs = -1.0;
    private int batteryLevel = -1;
    private String activeCodec = "";
    private String activeResolution = "";
    private long lastRendered;
    private long lastReceived;
    private long lastDropped;
    private long lastRxBytes;
    private long lastSampleAt;
    private long lastBatterySampleAt;
    private boolean activityResumed = true;
    private long displayStallSince;
    private long displayStallLastRendered;
    private long displayStallLastReceived;
    private long displayReconnectBaselineRendered;
    private boolean displayReconnectSawTransition;
    private boolean displayAutoReconnectAttempted;
    private long displayAutoReconnectAt;

    private static final long WORK_MODE_SWITCH_GRACE_MS = 1200L;

    private String keyboardReconnectState = "connected";
    private int keyboardReconnectAttempt;
    private long keyboardWorkModeLastSentAt;
    private int pendingWorkModeTarget;
    private long pendingWorkModeSentAt;
    private int lastObservedWorkMode;

    private String lastStructureKey = "";
    private TextView topStatusTextView;
    private View topStatusDotView;
    private LinearLayout topStatusBadgeView;

    private float lastPreferredRefreshHz = -1.0f;
    private String lastBadgeStateKey = "";
    private int lastSurfaceLeft = Integer.MIN_VALUE;
    private int lastSurfaceTop = Integer.MIN_VALUE;
    private int lastSurfaceWidth = Integer.MIN_VALUE;
    private int lastSurfaceHeight = Integer.MIN_VALUE;

    private final Runnable refreshTick = new Runnable() {
        @Override
        public void run() {
            pollEngineState();
            final long delayMs =
                (page == UiModels.Page.DISPLAY && frameReady && !showFps && !displayTransition.isVisible())
                    ? 1000L : 250L;
            handler.postDelayed(this, delayMs);
        }
    };

    private final Runnable retryAccessory = new Runnable() {
        @Override
        public void run() {
            if (accessoryLink != null) {
                accessoryLink.openAccessory();
            }
        }
    };

    private final Runnable autoRotateReconnect = new Runnable() {
        @Override
        public void run() {
            if (page == UiModels.Page.DISPLAY
                && DeviceLayout.ORIENTATION_AUTO.equals(displayOrientation)
                && sessionPortraitOverride == null
                && link.state == AccessoryLink.State.CONNECTED
                && started && nativeHandle != 0L) {
                final boolean currentPortrait = isCurrentConfigurationPortrait();
                if (currentPortrait != lastReportedPortrait) {
                    applyDisplayOrientationSwitch();
                }
            }
        }
    };

    private final Runnable keyboardReconnectStep = this::runKeyboardReconnectStep;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_main);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        loadAppMetadata();
        palette = StudioDrawables.palette(this);
        prefs = getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        showFps = prefs.getBoolean(KEY_SHOW_FPS, false);
        preferredCodec = UiModels.normalizeCodec(prefs.getString(KEY_CODEC, "auto"));
        streamQualityPreset = UiModels.normalizeStreamQualityPreset(prefs.getInt(KEY_STREAM_QUALITY, 0));
        maxBitrateMbps = UiModels.normalizeMaxBitrateMbps(prefs.getInt(KEY_MAX_BITRATE_MBPS, 0));
        colorProfileMode = UiModels.normalizeColorProfileMode(prefs.getInt(KEY_COLOR_PROFILE, 0));
        dynamicRangeMode = HdrDisplayPolicy.normalizeDynamicRangeMode(
            prefs.getInt(KEY_DYNAMIC_RANGE_MODE, HdrDisplayPolicy.DYNAMIC_RANGE_SDR_8BIT));
        final HardwareHdrProbe.Result hdrProbe = HardwareHdrProbe.probe(this);
        clientSupportsHevcMain10 = hdrProbe.supportsHevcMain10;
        clientSupportsHdr10Display = hdrProbe.supportsHdr10Display;
        hevcHwCodecName = hdrProbe.hevcHwCodecName != null ? hdrProbe.hevcHwCodecName : "";
        preferredRefreshHz = UiModels.normalizeRefreshHz(prefs.getInt(KEY_REFRESH_HZ, 0));
        preferredResolution = UiModels.normalizeResolutionKey(prefs.getString(KEY_RESOLUTION, "auto"));
        customWidth = UiModels.clampCustomWidth(prefs.getInt(KEY_CUSTOM_WIDTH, 1920));
        customHeight = UiModels.clampCustomHeight(prefs.getInt(KEY_CUSTOM_HEIGHT, 1080));
        safeAreaMode = DeviceLayout.normalizeSafeAreaMode(
            prefs.getString(KEY_SAFE_AREA_MODE, DeviceLayout.SAFE_AREA_AUTO));
        displayOrientation = DeviceLayout.normalizeOrientationMode(
            prefs.getString(KEY_DISPLAY_ORIENTATION, DeviceLayout.ORIENTATION_LANDSCAPE));
        keyboardHaptics = prefs.getBoolean(KEY_KEYBOARD_HAPTICS, true);
        clipboardSyncReceive = prefs.getBoolean(KEY_CLIPBOARD_SYNC_RECEIVE, true);
        defaultConnectMode = DefaultConnectModePolicy.normalizePreference(
            prefs.getString(KEY_DEFAULT_CONNECT_MODE, DefaultConnectModePolicy.MODE_STAY_HOME));
        lastWorkMode = DefaultConnectModePolicy.normalizeLastWorkMode(
            prefs.getString(KEY_LAST_WORK_MODE, ""));
        lanFecMode = LanClientPolicy.normalizeFecMode(
            prefs.getInt(KEY_LAN_FEC_MODE, LanClientPolicy.FEC_AUTO));
        usbAutoLaunch = prefs.getBoolean(UsbAutoLaunchPolicy.PREF_KEY, UsbAutoLaunchPolicy.DEFAULT_ENABLED);
        applyUsbAutoLaunchComponentState(usbAutoLaunch);
        trackpadSpeed = UiModels.normalizeTrackpadSpeed(
            prefs.getFloat(KEY_TRACKPAD_SPEED, UiModels.DEFAULT_TRACKPAD_SPEED));
        trackpadScrollSpeed = UiModels.normalizeTrackpadScrollSpeed(
            prefs.getFloat(KEY_TRACKPAD_SCROLL_SPEED, UiModels.DEFAULT_TRACKPAD_SCROLL_SPEED));
        recentHostsJson = prefs.getString(KEY_RECENT_HOSTS, "[]");
        pressureCurveConfig = PressureCurve.parseConfigJson(
            prefs.getString(PressureCurve.STORAGE_KEY_CONFIG, ""));
        canvasGesturesEnabled = prefs.getBoolean(CanvasGestureRecognizer.STORAGE_KEY_ENABLED, true);
        canvasGestureActivation = CanvasGestureRecognizer.normalizeActivationMode(
            prefs.getString(CanvasGestureRecognizer.STORAGE_KEY_ACTIVATION,
                CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW));
        penOnlyMode = prefs.getBoolean(CanvasGestureRecognizer.STORAGE_KEY_PEN_ONLY, false);
        displayPenInputRouter.setPressureCurveConfig(pressureCurveConfig);
        settingsSection.setPressureCurveConfig(pressureCurveConfig);
        settingsSection.setCanvasGestureSettings(
            canvasGesturesEnabled, canvasGestureActivation, penOnlyMode);

        isPhone = DeviceLayout.isPhoneDevice(this);
        compactLayout = DeviceLayout.isCompactLayout(this);
        cornerRadiusPx = DeviceLayout.readRoundedCornerRadiusPx(this, null, isPhone);

        rootView = findViewById(R.id.root);
        surfaceView = findViewById(R.id.video_surface);
        shellContainer = findViewById(R.id.shell_container);
        keyboardContainer = findViewById(R.id.keyboard_container);
        tabletContainer = findViewById(R.id.tablet_container);
        displayHudContainer = findViewById(R.id.display_hud);

        shellContainer.setBackgroundColor(palette.canvas);
        shellContainer.setClickable(true);
        shellContainer.setFocusable(true);
        refreshBatteryLevel(true);
        initShellSkeleton();
        initDisplayTransitionOverlay();

        displayHudController = new DisplayHudController(this, isPhone, displayHudContainer);
        displayHudController.init(
            () -> navigate(UiModels.Page.HOME),
            this::enterKeyboardTrackpadMode,
            this::toggleMirrorModeInSession,
            this::toggleDisplayOrientationInSession,
            () -> setPenOnlyMode(!penOnlyMode),
            this::toggleMicLocalMute,
            () -> {
                controlsExpanded = false;
                updateDisplayHudState();
                sendLocalClipboardToHost();
            },
            () -> {
                controlsExpanded = !controlsExpanded;
                updateDisplayHudState();
            });
        initDisplayGestureToastPill();

        rootView.setOnApplyWindowInsetsListener((v, insets) -> {
            lastWindowInsets = insets;
            safeInsets = DeviceLayout.readSafeInsets(insets);
            cutoutInsets = DeviceLayout.readCutoutInsets(insets);
            cornerRadiusPx = DeviceLayout.readRoundedCornerRadiusPx(this, insets, isPhone);
            reportDisplayMetrics();
            applyChromeInsets();
            applyDisplayViewport();
            return insets;
        });
        rootView.addOnLayoutChangeListener((v, left, top, right, bottom,
                                            oldLeft, oldTop, oldRight, oldBottom) -> {
            if ((right - left) != (oldRight - oldLeft) ||
                (bottom - top) != (oldBottom - oldTop)) {
                applyDisplayViewport();
            }
        });

        displayManager = (DisplayManager) getSystemService(Context.DISPLAY_SERVICE);
        if (displayManager != null) {
            displayManager.registerDisplayListener(displayListener, handler);
        }

        surfaceView.getHolder().addCallback(this);
        surfaceView.setOnTouchListener((view, event) -> handleTouch(event));
        surfaceView.setOnHoverListener((view, event) -> handleSurfaceHover(event));

        nativeHandle = NativeBridge.create();
        NativeBridge.setClipboardListener(nativeHandle, utf8Bytes -> {
            if (utf8Bytes == null || utf8Bytes.length == 0) {
                return;
            }
            final String text = new String(utf8Bytes, StandardCharsets.UTF_8);
            handler.post(() -> handleRemoteClipboardText(text, utf8Bytes));
        });
        reportDisplayMetrics();
        NativeBridge.setPreferredCodec(nativeHandle, preferredCodec);
        NativeBridge.setStreamQuality(nativeHandle, streamQualityPreset, maxBitrateMbps);
        NativeBridge.setClientHdrCapabilities(
            nativeHandle, clientSupportsHevcMain10, clientSupportsHdr10Display, hevcHwCodecName);
        NativeBridge.setColorProfile(nativeHandle, colorProfileMode);
        NativeBridge.setDynamicRangeMode(nativeHandle, dynamicRangeMode);
        NativeBridge.setPreferredRefreshHz(nativeHandle, preferredRefreshHz);
        syncPreferredResolutionToNative();
        syncDisplayTrackpadTuning();
        NativeBridge.setTouchEnabled(nativeHandle, false);

        keyboardTrackpadView = new KeyboardTrackpadView(this, nativeHandle, isPhone,
            new KeyboardTrackpadView.Callbacks() {
                @Override public void onReturnHome() { exitKeyboardToHome(); }
                @Override public void onSwitchToDisplay() { switchKeyboardToDisplayMode(); }
                @Override public void onRetryReconnect() { beginKeyboardAutoReconnect(true); }

                @Override
                public void onChangeTrackpadSpeed(float speed) {
                    selectTrackpadSpeed(speed);
                }

                @Override
                public void onChangeTrackpadScrollSpeed(float speed) {
                    selectTrackpadScrollSpeed(speed);
                }

                @Override
                public void onTouchBarConfigChanged(String configJson) {
                    prefs.edit().putString(TouchBarCustomScenes.STORAGE_KEY_CONFIG, configJson).apply();
                }

                @Override
                public void onTouchBarRecentAppsChanged(String recentAppsJson) {
                    prefs.edit().putString(TouchBarCustomScenes.STORAGE_KEY_RECENT_APPS, recentAppsJson).apply();
                }

                @Override
                public void onTouchBarClipboardTextSent(String text) {
                    if (text != null && !text.isEmpty()) {
                        clipboardEchoGuard.recordLocalSent(
                            text,
                            System.currentTimeMillis());
                    }
                }
            });
        keyboardTrackpadView.loadTouchBarPreferences(
            prefs.getString(TouchBarCustomScenes.STORAGE_KEY_CONFIG, ""),
            prefs.getString(TouchBarCustomScenes.STORAGE_KEY_RECENT_APPS, "[]"));
        keyboardContainer.addView(keyboardTrackpadView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        drawingTabletView = new DrawingTabletView(this, nativeHandle,
            new DrawingTabletView.Callbacks() {
                @Override public void onReturnHome() { exitDrawingTabletToHome(); }
                @Override public void onSwitchToDisplay() { switchDrawingTabletToDisplayMode(); }

                @Override
                public void onConfigChanged(String configJson) {
                    prefs.edit().putString(TabletExpressKeys.STORAGE_KEY_CONFIG, configJson).apply();
                }

                @Override
                public void onPressureCurveConfigChanged(String configJson) {
                    applyPressureCurveConfig(PressureCurve.parseConfigJson(configJson));
                }

                @Override
                public void onForceProportionsChanged(boolean forceProportions) {
                    prefs.edit().putBoolean(
                        TabletExpressKeys.STORAGE_KEY_PROPORTIONS, forceProportions).apply();
                }

                @Override
                public void onExpressKeysOnRightChanged(boolean expressKeysOnRight) {
                    prefs.edit().putBoolean(
                        TabletExpressKeys.STORAGE_KEY_ON_RIGHT, expressKeysOnRight).apply();
                }

                @Override
                public void onExpressKeysCollapsedChanged(boolean expressKeysCollapsed) {
                    prefs.edit().putBoolean(
                        TabletExpressKeys.STORAGE_KEY_COLLAPSED, expressKeysCollapsed).apply();
                }

                @Override
                public void onCanvasGesturesEnabledChanged(boolean enabled) {
                    setCanvasGesturesEnabled(enabled);
                }
            });
        drawingTabletView.loadPreferences(
            prefs.getString(TabletExpressKeys.STORAGE_KEY_CONFIG, ""),
            prefs.getString(PressureCurve.STORAGE_KEY_CONFIG, ""),
            prefs.getBoolean(TabletExpressKeys.STORAGE_KEY_PROPORTIONS, true),
            prefs.getBoolean(TabletExpressKeys.STORAGE_KEY_ON_RIGHT, false),
            prefs.getBoolean(TabletExpressKeys.STORAGE_KEY_COLLAPSED, false),
            canvasGesturesEnabled,
            trackpadSpeed,
            trackpadScrollSpeed);
        tabletContainer.addView(drawingTabletView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        accessoryLink = new AccessoryLink(this, new AccessoryLink.Listener() {
            @Override
            public void onStateChanged(AccessoryLink.Snapshot snapshot) {
                final boolean wasConnected = (link.state == AccessoryLink.State.CONNECTED);
                final boolean becameConnected =
                    (snapshot.state == AccessoryLink.State.CONNECTED && !wasConnected);
                if (snapshot.state != AccessoryLink.State.CONNECTED && wasConnected) {
                    handleLinkLost(snapshot);
                }
                final long nowMs = System.currentTimeMillis();
                if (snapshot.state == AccessoryLink.State.AUTHORIZING) {
                    if (link.state != AccessoryLink.State.AUTHORIZING || linkAuthorizingSinceMs == 0L) {
                        linkAuthorizingSinceMs = nowMs;
                    }
                    linkSearchingSinceMs = 0L;
                } else if (snapshot.state == AccessoryLink.State.SEARCHING) {
                    if (link.state != AccessoryLink.State.SEARCHING || linkSearchingSinceMs == 0L) {
                        linkSearchingSinceMs = nowMs;
                    }
                    linkAuthorizingSinceMs = 0L;
                } else {
                    linkAuthorizingSinceMs = 0L;
                    linkSearchingSinceMs = 0L;
                }
                link = snapshot;
                if (becameConnected) {
                    recordRecentUsbHost();
                }
                renderAll();
            }

            @Override
            public void onAccessory(ParcelFileDescriptor descriptor, UsbAccessory accessory) {
                if (lanSessionActive) {
                    stopLanSession(false);
                }
                pendingDescriptor = descriptor;
                startSession();
                renderAll();
            }

            @Override
            public void onDetached() {
                pendingDescriptor = null;
                if (keyboardTrackpadView != null) {
                    keyboardTrackpadView.releaseAllTouchBarModifiers();
                }
                stopSession();
                if (page == UiModels.Page.KEYBOARD) {
                    beginKeyboardAutoReconnect(false);
                } else {
                    if (page == UiModels.Page.DRAWING_TABLET && drawingTabletView != null) {
                        drawingTabletView.onDeactivated();
                    }
                    resetSessionUiState();
                }
                renderAll();
                handler.removeCallbacks(retryAccessory);
                handler.postDelayed(retryAccessory, 500L);
            }
        });

        lanNsdDiscovery = new LanNsdDiscovery(this, hosts -> handler.post(() -> {
            lanNsdHosts.clear();
            if (hosts != null) {
                lanNsdHosts.addAll(hosts);
            }
            rebuildMergedLanHosts();
        }));
        lanNsdDiscovery.start();
        refreshLanHosts();

        DeviceLayout.applyWindowPresentation(this, isPhone, false, effectiveOrientationMode(), false);
        renderAll();
        accessoryLink.start();
        handler.post(refreshTick);
    }

    @SuppressWarnings("deprecation")
    private void loadAppMetadata() {
        appPackageName = getPackageName();
        try {
            final PackageInfo info = getPackageManager().getPackageInfo(appPackageName, 0);
            if (info.versionName != null && !info.versionName.isEmpty()) {
                appVersionName = info.versionName;
            }
            if (Build.VERSION.SDK_INT >= 28) {
                appVersionCode = (int) info.getLongVersionCode();
            } else {
                appVersionCode = info.versionCode;
            }
        } catch (Exception ignored) {
        }
    }

    @Override
    protected void onStart() {
        super.onStart();
        boolean liveStreaming = false;
        long liveSessionGen = 0L;
        long liveRequestGen = 0L;
        boolean liveHostRequested = false;
        boolean liveRemoteMuted = false;
        if (nativeHandle != 0L && link.state == AccessoryLink.State.CONNECTED) {
            final UiModels.EngineSnapshot snap = UiModels.parseEngine(NativeBridge.snapshot(nativeHandle));
            if (snap != null) {
                engine = snap;
                liveStreaming = "streaming".equals(snap.session);
                liveSessionGen = snap.micSessionGen;
                liveRequestGen = snap.micRequestGen;
                liveHostRequested = snap.micRequested;
                liveRemoteMuted = snap.micRemoteMuted;
            }
        }
        final boolean shouldResume = micGate.onForeground(
            liveStreaming, liveSessionGen, liveRequestGen, liveHostRequested, liveRemoteMuted);
        if (shouldResume) {
            startLocalMicWithPermission(liveSessionGen, liveRequestGen, liveRemoteMuted);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        activityResumed = true;
        displayStallSince = 0L;
        if (link.state == AccessoryLink.State.CONNECTED
                && engine != null
                && "streaming".equals(engine.session)
                && engine.audioActive) {
            syncBackgroundAudioKeepAlive(true);
        }
    }

    @Override
    protected void onPause() {
        activityResumed = false;
        displayStallSince = 0L;
        micGate.onTransientPause();
        displayPenInputRouter.cancelIfActive(nativeHandle, false, null);
        displayGestureRecognizer.reset(true, displayGestureListener);
        hideDisplayGestureToastImmediate();
        if (hadActiveFingerContacts && nativeHandle != 0L) {
            NativeBridge.touchFrameWithOptions(
                nativeHandle, true, displayCanvasTouchActive && hostSupportsCanvasNativeTouch,
                0, null, null, null);
            hadActiveFingerContacts = false;
            hadLegacyDirectFingerContacts = false;
            displayCanvasTouchActive = false;
        }
        if (page == UiModels.Page.KEYBOARD || page == UiModels.Page.DRAWING_TABLET) {
            if (keyboardTrackpadView != null && page == UiModels.Page.KEYBOARD) {
                keyboardTrackpadView.releaseAllTouchBarModifiers();
            }
            if (drawingTabletView != null && page == UiModels.Page.DRAWING_TABLET) {
                drawingTabletView.onDeactivated();
            }
            sendReleaseAllAndCancel();
        }
        if (settingsPressureCurveModal != null
                && settingsPressureCurveModal.getVisibility() == View.VISIBLE) {
            settingsPressureCurveModal.closeModal();
        }
        super.onPause();
    }

    @Override
    protected void onStop() {
        if (!isChangingConfigurations()) {
            if (keyboardTrackpadView != null) {
                keyboardTrackpadView.releaseAllTouchBarModifiers();
            }
            pendingMicPermissionToken = null;
            final boolean wasActive = micGate.onTrueBackground();
            stopLocalMicCapture(wasActive);
            updateDisplayHudState();
            lastStructureKey = "";
        }
        super.onStop();
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        if (accessoryLink != null) {
            accessoryLink.openAccessory();
        }
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        palette = StudioDrawables.palette(this);
        compactLayout = DeviceLayout.isCompactLayout(this);
        lastStructureKey = "";
        shellContainer.setBackgroundColor(palette.canvas);
        if (headerDivider != null) {
            headerDivider.setBackgroundColor(palette.softHairline);
        }
        DeviceLayout.applyWindowPresentation(
            this, isPhone, page == UiModels.Page.DISPLAY,
            effectiveOrientationMode(), page == UiModels.Page.KEYBOARD,
            page == UiModels.Page.DRAWING_TABLET);
        if (rootView != null) {
            rootView.requestApplyInsets();
        }
        if (page == UiModels.Page.DISPLAY
            && DeviceLayout.ORIENTATION_AUTO.equals(displayOrientation)
            && sessionPortraitOverride == null
            && link.state == AccessoryLink.State.CONNECTED
            && started) {
            final boolean currentPortrait = isCurrentConfigurationPortrait();
            if (currentPortrait != lastReportedPortrait) {
                handler.removeCallbacks(autoRotateReconnect);
                handler.postDelayed(autoRotateReconnect, AUTO_ROTATE_DEBOUNCE_MS);
            } else {
                handler.removeCallbacks(autoRotateReconnect);
            }
        } else {
            handler.removeCallbacks(autoRotateReconnect);
            reportDisplayMetrics();
        }
        renderAll();
        applyChromeInsets();
        applyDisplayViewport();
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        if (settingsPressureCurveModal != null
                && settingsPressureCurveModal.getVisibility() == View.VISIBLE) {
            settingsPressureCurveModal.closeModal();
            return;
        }
        if (page == UiModels.Page.DIAGNOSTICS) {
            navigate(diagnosticsReturnPage);
            return;
        }
        if (page == UiModels.Page.ABOUT) {
            navigate(UiModels.Page.SETTINGS);
            return;
        }
        if (page == UiModels.Page.KEYBOARD) {
            if (keyboardTrackpadView != null && keyboardTrackpadView.handleBackPressed()) {
                return;
            }
            exitKeyboardToHome();
            return;
        }
        if (page == UiModels.Page.DRAWING_TABLET) {
            if (drawingTabletView != null && drawingTabletView.handleBackPressed()) {
                return;
            }
            exitDrawingTabletToHome();
            return;
        }
        if (page != UiModels.Page.HOME) {
            navigate(UiModels.Page.HOME);
            return;
        }
        super.onBackPressed();
    }

    private void initShellSkeleton() {
        shellContainer.removeAllViews();
        shellContainer.setOrientation(LinearLayout.VERTICAL);

        headerContainer = new LinearLayout(this);
        headerContainer.setOrientation(LinearLayout.HORIZONTAL);
        headerContainer.setGravity(Gravity.CENTER_VERTICAL);
        headerContainer.setBackgroundColor(palette.canvas);
        shellContainer.addView(headerContainer, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        headerDivider = UiModels.makeHairlineDivider(this, palette.softHairline, 0.8f);
        shellContainer.addView(headerDivider);

        bodyHost = new FrameLayout(this);

        scrollView = new ScrollView(this);
        scrollView.setFillViewport(true);
        scrollView.setVerticalScrollBarEnabled(false);
        contentContainer = new LinearLayout(this);
        contentContainer.setOrientation(LinearLayout.VERTICAL);
        contentContainer.setGravity(Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        scrollView.addView(contentContainer, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        bodyHost.addView(scrollView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        settingsSplitContainer = new LinearLayout(this);
        settingsSplitContainer.setOrientation(LinearLayout.VERTICAL);
        settingsSplitContainer.setGravity(Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        settingsSplitContainer.setVisibility(View.GONE);
        bodyHost.addView(settingsSplitContainer, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        shellContainer.addView(bodyHost, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
    }

    private void showToast(String msg) {
        Toast.makeText(this, msg, Toast.LENGTH_SHORT).show();
    }

    private String localDeviceLabel() {
        final String model = Build.MODEL != null ? Build.MODEL.trim() : "";
        if (!model.isEmpty()) {
            return model;
        }
        return isPhone ? "安卓手机" : "安卓平板";
    }

    private boolean isTransportConnected() {
        return link.state == AccessoryLink.State.CONNECTED || lanSessionActive;
    }

    private AccessoryLink.State effectiveLinkState() {
        return isTransportConnected() ? AccessoryLink.State.CONNECTED : link.state;
    }

    private String activeTransportTag() {
        if (link.state == AccessoryLink.State.CONNECTED) {
            return "usb";
        }
        if (lanSessionActive) {
            return LanClientPolicy.isLanTransport(lanActiveTransport)
                ? lanActiveTransport : "lan_udp";
        }
        return "none";
    }

    private UiModels.ResolvedUsbHostIdentity activeHostIdentity() {
        if (lanSessionActive && link.state != AccessoryLink.State.CONNECTED) {
            final String name = !lanTargetHostName.isEmpty() ? lanTargetHostName : lanTargetIp;
            final String os = ("macos".equals(handshakeHostOs) || "windows".equals(handshakeHostOs))
                ? handshakeHostOs : "desktop";
            return new UiModels.ResolvedUsbHostIdentity("lan:" + lanTargetIp, name, os);
        }
        return UiModels.resolveUsbHostIdentity(
            link.hostSerial, link.hostDescription, handshakeHostOs);
    }

    private void recordRecentUsbHost() {
        final UiModels.ResolvedUsbHostIdentity identity = activeHostIdentity();
        final String channel = (lanSessionActive && link.state != AccessoryLink.State.CONNECTED)
            ? "lan" : "usb";
        final String sig = identity.id + "|" + identity.name + "|" + identity.os
            + "|" + channel + "|" + activeCodec + "|" + activeResolution + "|" + (frameReady ? 1 : 0);
        if (sig.equals(recentHostRecordedSig) && !recentHostRecordedSig.isEmpty()) {
            return;
        }
        recentHostRecordedSig = sig;
        final List<UiModels.RecentHostRecord> current = UiModels.parseRecentHostsJson(recentHostsJson);
        final UiModels.RecentHostRecord nextRecord = new UiModels.RecentHostRecord(
            identity.id, identity.name, identity.os, channel,
            System.currentTimeMillis(), activeResolution, activeCodec);
        recentHostsJson = UiModels.serializeRecentHosts(
            UiModels.upsertRecentHost(current, nextRecord, 6));
        prefs.edit().putString(KEY_RECENT_HOSTS, recentHostsJson).apply();
    }

    private List<UiModels.HostDeviceItem> visibleRecentHosts() {
        final List<UiModels.RecentHostRecord> records = UiModels.parseRecentHostsJson(recentHostsJson);
        final boolean hideActive = isTransportConnected()
            || isDisconnected()
            || link.state == AccessoryLink.State.ERROR;
        final UiModels.ResolvedUsbHostIdentity active = activeHostIdentity();
        final UiModels.RecentHostRecord activeStub = new UiModels.RecentHostRecord(
            active.id, active.name, active.os,
            (lanSessionActive && link.state != AccessoryLink.State.CONNECTED) ? "lan" : "usb",
            0L, "", "");
        final long nowMs = System.currentTimeMillis();
        final List<UiModels.HostDeviceItem> out = new ArrayList<>();
        for (final UiModels.RecentHostRecord r : records) {
            if (hideActive && UiModels.isSameRecentHost(r, activeStub)) {
                continue;
            }
            out.add(UiModels.recentRecordToOfflineItem(r, nowMs));
        }
        return out;
    }

    private void handleDisconnectUsb() {
        if (lanSessionActive && link.state != AccessoryLink.State.CONNECTED) {
            stopLanSession(true);
            return;
        }
        stopSession();
        if (accessoryLink != null) {
            accessoryLink.disconnectSession();
        }
        showToast("已断开 USB 会话，点击重新连接即可恢复");
    }

    private void handleRemoveRecentHost(UiModels.HostDeviceItem host) {
        new AlertDialog.Builder(this)
            .setTitle("移除历史设备")
            .setMessage("确定从最近连接列表中移除「" + host.name + "」吗？")
            .setNegativeButton("取消", null)
            .setPositiveButton("删除", (dialog, which) -> {
                final List<UiModels.RecentHostRecord> current =
                    UiModels.parseRecentHostsJson(recentHostsJson);
                recentHostsJson = UiModels.serializeRecentHosts(
                    UiModels.removeRecentHost(current, host.id));
                prefs.edit().putString(KEY_RECENT_HOSTS, recentHostsJson).apply();
                lastStructureKey = "";
                renderAll();
                showToast("已移除「" + host.name + "」");
            })
            .show();
    }

    private void handleLinkLost(AccessoryLink.Snapshot nextSnapshot) {
        defaultConnectModeController.resetSession();
        clearPendingMirrorAutoEnter();
        final boolean calm = nextSnapshot.state == AccessoryLink.State.DISCONNECTED
            && ("peer_disconnected".equals(nextSnapshot.message)
                || "user_disconnected".equals(nextSnapshot.message));
        if (page == UiModels.Page.KEYBOARD) {
            resetTelemetryOnly();
            if (calm) {
                clearKeyboardReconnectState();
                sendReleaseAllAndCancel();
                navigate(UiModels.Page.HOME);
                if ("peer_disconnected".equals(nextSnapshot.message)) {
                    showToast("电脑端已主动断开连接");
                }
            } else {
                beginKeyboardAutoReconnect(false);
            }
        } else {
            if (page == UiModels.Page.DRAWING_TABLET && drawingTabletView != null) {
                drawingTabletView.onDeactivated();
                sendReleaseAllAndCancel();
            }
            resetSessionUiState();
        }
    }

    private void resetTelemetryOnly() {
        clearPendingMirrorAutoEnter();
        displayTransition.clear();
        syncDisplayTransitionUi();
        frameReady = false;
        fps = 0;
        rxFps = 0;
        dropRatePct = 0.0;
        bitrateMbps = 0.0;
        decodeAvgMs = -1.0;
        linkRttMs = -1.0;
        activeCodec = "";
        activeResolution = "";
        handshakeHostOs = "unknown";
        trackpadBackend = "unknown";
        currentWorkMode = 1;
        lastDisplayWorkMode = 1;
        hostSupportsMirrorDisplay = true;
        hostSupportsStreamQuality = true;
        hostSupportsStylusPen = false;
        hostSupportsCanvasNativeTouch = false;
        hostSupportsColorProfile = false;
        activeColorProfile = 0;
        hostSupportsHdr10 = false;
        activeDynamicRange = 0;
        activePixelFormat = "nv12";
        hdrFallback8Bit = false;
        hostSupportsClipboardSync = false;
        pendingMicPermissionToken = null;
        micGate.onDisconnectOrStopService();
        stopLocalMicCapture(false);
        micHeadphoneHintShown = false;
        applyWindowColorMode();
        clipboardEchoGuard.reset();
        tabletTargetWidth = 0;
        tabletTargetHeight = 0;
        lastWorkModeRejectionCount = 0L;
        pendingWorkModeTarget = 0;
        pendingWorkModeSentAt = 0L;
        lastObservedWorkMode = 0;
        recentHostRecordedSig = "";
        lastRendered = 0L;
        lastReceived = 0L;
        lastDropped = 0L;
        lastRxBytes = 0L;
        lastSampleAt = 0L;
        engine = null;
        rawEngineJson = "{}";
        displayPenInputRouter.cancelIfActive(nativeHandle, false, null);
        displayPenInputRouter.resetPalmRejectionState();
        displayGestureRecognizer.reset(true, displayGestureListener);
        displayGestureRecognizer.clearStylusActivity();
        hideDisplayGestureToastImmediate();
        hadActiveFingerContacts = false;
        hadLegacyDirectFingerContacts = false;
        displayCanvasTouchActive = false;
        applyWindowPreferredRefreshRate(0.0f);
        syncBackgroundAudioKeepAlive(false);
        syncTouchCapture();
    }

    private void sendReleaseAllAndCancel() {
        if (nativeHandle != 0L) {
            NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
                KeyboardLayout.HID_FLAG_RELEASE_ALL, 0f, 0f, 0f, 0f, 0);
            NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_CANCEL, 0,
                KeyboardLayout.TP_FLAG_SURFACE, 0f, 0f, 0f, 0f, 0);
        }
    }

    private void clearKeyboardReconnectState() {
        handler.removeCallbacks(keyboardReconnectStep);
        keyboardReconnectState = "connected";
        keyboardReconnectAttempt = 0;
    }

    private void beginKeyboardAutoReconnect(boolean immediate) {
        if (page != UiModels.Page.KEYBOARD) {
            return;
        }
        if (keyboardTrackpadView != null) {
            keyboardTrackpadView.releaseAllTouchBarModifiers();
        }
        sendReleaseAllAndCancel();
        if (!immediate && "reconnecting".equals(keyboardReconnectState)) {
            return;
        }
        handler.removeCallbacks(keyboardReconnectStep);
        keyboardReconnectState = "reconnecting";
        keyboardReconnectAttempt = 0;
        updateKeyboardViewState();
        if (immediate) {
            runKeyboardReconnectStep();
        } else {
            handler.postDelayed(keyboardReconnectStep, KEYBOARD_RECONNECT_DELAYS_MS[0]);
        }
    }

    private void runKeyboardReconnectStep() {
        if (page != UiModels.Page.KEYBOARD || !"reconnecting".equals(keyboardReconnectState)) {
            clearKeyboardReconnectState();
            return;
        }
        final int maxAttempts = KEYBOARD_RECONNECT_DELAYS_MS.length;
        if (keyboardReconnectAttempt >= maxAttempts) {
            keyboardReconnectState = "failed";
            updateKeyboardViewState();
            return;
        }
        keyboardReconnectAttempt += 1;
        updateKeyboardViewState();
        if (link.state == AccessoryLink.State.CONNECTED && started && nativeHandle != 0L
                && NativeBridge.isRunning(nativeHandle)) {
            triggerReconnect();
        } else if (accessoryLink != null) {
            accessoryLink.retry();
        }
        final long nextDelay = keyboardReconnectAttempt < maxAttempts
            ? KEYBOARD_RECONNECT_DELAYS_MS[keyboardReconnectAttempt]
            : 4000L;
        handler.postDelayed(keyboardReconnectStep, nextDelay);
    }

    private void completeKeyboardReconnectRecovery() {
        final boolean wasReconnecting = !"connected".equals(keyboardReconnectState);
        clearKeyboardReconnectState();
        defaultConnectModeController.markActiveSessionConsumed();
        if (nativeHandle != 0L) {
            NativeBridge.setWorkMode(nativeHandle, 2);
            keyboardWorkModeLastSentAt = System.currentTimeMillis();
        }
        if (wasReconnecting && keyboardTrackpadView != null) {
            keyboardTrackpadView.onReconnected();
            showToast("键盘与触控板已自动重连");
        }
        updateKeyboardViewState();
    }

    private void recordLastWorkMode(String workMode) {
        final String normalized = DefaultConnectModePolicy.normalizeLastWorkMode(workMode);
        if (normalized.isEmpty() || normalized.equals(lastWorkMode)) {
            return;
        }
        lastWorkMode = normalized;
        if (prefs != null) {
            prefs.edit().putString(KEY_LAST_WORK_MODE, normalized).apply();
        }
    }

    private void clearPendingMirrorAutoEnter() {
        pendingMirrorAutoEnter = false;
        pendingMirrorAutoEnterSinceMs = 0L;
        pendingMirrorBaselineRendered = 0L;
    }

    private boolean beginMirrorDisplayEntry() {
        currentWorkMode = 3;
        lastDisplayWorkMode = 3;
        markPendingWorkMode(3);
        recordLastWorkMode(DefaultConnectModePolicy.MODE_MIRROR_DISPLAY);
        if (nativeHandle != 0L) {
            NativeBridge.setWorkMode(nativeHandle, 3);
        }
        final boolean mirrorFrameAlreadyReady =
            frameReady && engine != null && engine.workMode == 3;
        if (mirrorFrameAlreadyReady) {
            clearPendingMirrorAutoEnter();
            resetDisplayStallWatchdog();
            navigate(UiModels.Page.DISPLAY);
            return true;
        }
        pendingMirrorAutoEnter = true;
        pendingMirrorAutoEnterSinceMs = System.currentTimeMillis();
        pendingMirrorBaselineRendered =
            (engine != null && engine.workMode != 3) ? engine.decoderRendered : 0L;
        return false;
    }

    private boolean maybeCompletePendingMirrorAutoEnter() {
        if (!pendingMirrorAutoEnter) {
            return false;
        }
        if (page != UiModels.Page.HOME) {
            clearPendingMirrorAutoEnter();
            return false;
        }
        final long rendered = (engine != null) ? engine.decoderRendered : 0L;
        final boolean renderedAdvanced = rendered > pendingMirrorBaselineRendered
            || (pendingMirrorBaselineRendered > 0L
                && rendered > 0L
                && rendered < pendingMirrorBaselineRendered);
        if (engine != null && engine.workMode == 3 && frameReady && renderedAdvanced) {
            clearPendingMirrorAutoEnter();
            resetDisplayStallWatchdog();
            navigate(UiModels.Page.DISPLAY);
            return true;
        }
        if (System.currentTimeMillis() - pendingMirrorAutoEnterSinceMs >= MIRROR_AUTO_ENTER_TIMEOUT_MS) {
            clearPendingMirrorAutoEnter();
            showToast("镜像主屏准备超时，已停留在首页");
        }
        return false;
    }

    private boolean maybeAutoEnterDefaultWorkMode(boolean sessionReady) {
        final DefaultConnectModePolicy.Decision decision = defaultConnectModeController.evaluate(
            true,
            sessionReady,
            frameReady,
            page == UiModels.Page.HOME,
            defaultConnectMode,
            lastWorkMode,
            hostSupportsMirrorDisplay,
            hostSupportsStylusPen,
            isPhone);
        if (decision.action == DefaultConnectModePolicy.Action.STAY_HOME_WITH_NOTICE) {
            if (decision.noticeMessage != null && !decision.noticeMessage.isEmpty()) {
                showToast(decision.noticeMessage);
            }
            return false;
        }
        if (decision.action != DefaultConnectModePolicy.Action.ENTER_MODE) {
            return false;
        }
        if (DefaultConnectModePolicy.MODE_EXTEND_DISPLAY.equals(decision.targetWorkMode)) {
            currentWorkMode = 1;
            lastDisplayWorkMode = 1;
            markPendingWorkMode(1);
            if (nativeHandle != 0L) {
                NativeBridge.setWorkMode(nativeHandle, 1);
            }
            recordLastWorkMode(DefaultConnectModePolicy.MODE_EXTEND_DISPLAY);
            resetDisplayStallWatchdog();
            navigate(UiModels.Page.DISPLAY);
            return true;
        }
        if (DefaultConnectModePolicy.MODE_MIRROR_DISPLAY.equals(decision.targetWorkMode)) {
            return beginMirrorDisplayEntry();
        }
        if (DefaultConnectModePolicy.MODE_KEYBOARD_TRACKPAD.equals(decision.targetWorkMode)) {
            enterKeyboardTrackpadMode();
            return true;
        }
        if (DefaultConnectModePolicy.MODE_DRAWING_TABLET.equals(decision.targetWorkMode)) {
            enterDrawingTabletMode();
            return true;
        }
        return false;
    }

    private void enterKeyboardTrackpadMode() {
        clearKeyboardReconnectState();
        defaultConnectModeController.markConsumedForCurrentSession();
        recordLastWorkMode(DefaultConnectModePolicy.MODE_KEYBOARD_TRACKPAD);
        if (nativeHandle != 0L) {
            NativeBridge.setWorkMode(nativeHandle, 2);
            keyboardWorkModeLastSentAt = System.currentTimeMillis();
        }
        navigate(UiModels.Page.KEYBOARD);
    }

    private void markPendingWorkMode(int targetMode) {
        pendingWorkModeTarget = targetMode;
        pendingWorkModeSentAt = (targetMode > 0) ? System.currentTimeMillis() : 0L;
    }

    private void switchKeyboardToDisplayMode() {
        clearKeyboardReconnectState();
        sendReleaseAllAndCancel();
        resetDisplayStallWatchdog();
        final int restoreMode = (lastDisplayWorkMode == 3 && hostSupportsMirrorDisplay) ? 3 : 1;
        currentWorkMode = restoreMode;
        markPendingWorkMode(restoreMode);
        recordLastWorkMode(restoreMode == 3
            ? DefaultConnectModePolicy.MODE_MIRROR_DISPLAY
            : DefaultConnectModePolicy.MODE_EXTEND_DISPLAY);
        if (nativeHandle != 0L) {
            NativeBridge.setWorkMode(nativeHandle, restoreMode);
        }
        navigate(UiModels.Page.DISPLAY);
    }

    private void exitKeyboardToHome() {
        clearKeyboardReconnectState();
        if (link.state == AccessoryLink.State.CONNECTED && !isDisconnected()) {
            defaultConnectModeController.markActiveSessionConsumed();
        }
        sendReleaseAllAndCancel();
        final int restoreMode = (lastDisplayWorkMode == 3 && hostSupportsMirrorDisplay) ? 3 : 1;
        currentWorkMode = restoreMode;
        markPendingWorkMode(restoreMode);
        if (nativeHandle != 0L) {
            NativeBridge.setWorkMode(nativeHandle, restoreMode);
        }
        navigate(UiModels.Page.HOME);
    }

    private void enterDrawingTabletMode() {
        defaultConnectModeController.markConsumedForCurrentSession();
        recordLastWorkMode(DefaultConnectModePolicy.MODE_DRAWING_TABLET);
        currentWorkMode = 4;
        markPendingWorkMode(4);
        if (nativeHandle != 0L) {
            NativeBridge.setWorkMode(nativeHandle, 4);
        }
        navigate(UiModels.Page.DRAWING_TABLET);
    }

    private void switchDrawingTabletToDisplayMode() {
        sendReleaseAllAndCancel();
        resetDisplayStallWatchdog();
        final int restoreMode = (lastDisplayWorkMode == 3 && hostSupportsMirrorDisplay) ? 3 : 1;
        currentWorkMode = restoreMode;
        markPendingWorkMode(restoreMode);
        recordLastWorkMode(restoreMode == 3
            ? DefaultConnectModePolicy.MODE_MIRROR_DISPLAY
            : DefaultConnectModePolicy.MODE_EXTEND_DISPLAY);
        if (nativeHandle != 0L) {
            NativeBridge.setWorkMode(nativeHandle, restoreMode);
        }
        navigate(UiModels.Page.DISPLAY);
    }

    private void exitDrawingTabletToHome() {
        if (link.state == AccessoryLink.State.CONNECTED && !isDisconnected()) {
            defaultConnectModeController.markActiveSessionConsumed();
        }
        sendReleaseAllAndCancel();
        final int restoreMode = (lastDisplayWorkMode == 3 && hostSupportsMirrorDisplay) ? 3 : 1;
        currentWorkMode = restoreMode;
        markPendingWorkMode(restoreMode);
        if (nativeHandle != 0L) {
            NativeBridge.setWorkMode(nativeHandle, restoreMode);
        }
        navigate(UiModels.Page.HOME);
    }

    private void initDisplayTransitionOverlay() {
        if (!(rootView instanceof ViewGroup) || displayHudContainer == null) {
            return;
        }
        final ViewGroup root = (ViewGroup) rootView;
        displayTransitionOverlay = new FrameLayout(this);
        displayTransitionOverlay.setBackgroundColor(Color.parseColor("#0B0E14"));
        displayTransitionOverlay.setClickable(true);
        displayTransitionOverlay.setFocusable(true);
        displayTransitionOverlay.setVisibility(View.GONE);

        final LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setGravity(Gravity.CENTER_HORIZONTAL);

        final ProgressBar spinner = new ProgressBar(this);
        spinner.setIndeterminate(true);
        spinner.setIndeterminateTintList(ColorStateList.valueOf(Color.parseColor("#60A5FA")));
        final int spinnerSize = dp(36);
        content.addView(spinner, new LinearLayout.LayoutParams(spinnerSize, spinnerSize));

        displayTransitionTitleView = new TextView(this);
        displayTransitionTitleView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f);
        displayTransitionTitleView.setTypeface(Typeface.DEFAULT_BOLD);
        displayTransitionTitleView.setTextColor(Color.parseColor("#F3F6FB"));
        displayTransitionTitleView.setSingleLine(true);
        displayTransitionTitleView.setEllipsize(TextUtils.TruncateAt.END);
        final LinearLayout.LayoutParams titleLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        titleLp.topMargin = dp(12);
        content.addView(displayTransitionTitleView, titleLp);

        displayTransitionSubtitleView = new TextView(this);
        displayTransitionSubtitleView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        displayTransitionSubtitleView.setTextColor(Color.parseColor("#94A3B8"));
        displayTransitionSubtitleView.setSingleLine(true);
        displayTransitionSubtitleView.setEllipsize(TextUtils.TruncateAt.END);
        final LinearLayout.LayoutParams subLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        subLp.topMargin = dp(6);
        content.addView(displayTransitionSubtitleView, subLp);

        final FrameLayout.LayoutParams contentLp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER);
        displayTransitionOverlay.addView(content, contentLp);

        final int hudIndex = root.indexOfChild(displayHudContainer);
        final FrameLayout.LayoutParams overlayLp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
        if (hudIndex >= 0) {
            root.addView(displayTransitionOverlay, hudIndex, overlayLp);
        } else {
            root.addView(displayTransitionOverlay, overlayLp);
        }
    }

    private void syncDisplayTransitionUi() {
        if (displayTransitionOverlay == null) {
            return;
        }
        final boolean shouldShow = (page == UiModels.Page.DISPLAY) && displayTransition.isVisible();
        final int targetVisibility = shouldShow ? View.VISIBLE : View.GONE;
        if (displayTransitionOverlay.getVisibility() != targetVisibility) {
            displayTransitionOverlay.setVisibility(targetVisibility);
        }
        if (shouldShow) {
            final String title = displayTransition.getTitle();
            if (displayTransitionTitleView != null) {
                displayTransitionTitleView.setText(
                    (title != null && !title.isEmpty()) ? title : "正在切换显示模式…");
            }
            final String subtitle = displayTransition.getSubtitle();
            if (displayTransitionSubtitleView != null) {
                if (subtitle != null && !subtitle.isEmpty()) {
                    displayTransitionSubtitleView.setText(subtitle);
                    displayTransitionSubtitleView.setVisibility(View.VISIBLE);
                } else {
                    displayTransitionSubtitleView.setVisibility(View.GONE);
                }
            }
        }
    }

    private void toggleMirrorModeInSession() {
        if (!hostSupportsMirrorDisplay) {
            showToast("请将电脑端升级至最新版本以启用镜像主屏");
            return;
        }
        final int nextMode = (currentWorkMode == 3) ? 1 : 3;
        final long baselineKeyframesRendered = (engine != null) ? engine.decoderKeyframesRendered : 0L;
        final long baselineDecoderOpens = (engine != null) ? engine.decoderOpens : 0L;
        final long baselineWorkModeAckRevision = (engine != null) ? engine.workModeAckRevision : 0L;
        currentWorkMode = nextMode;
        lastDisplayWorkMode = nextMode;
        markPendingWorkMode(nextMode);
        recordLastWorkMode(nextMode == 3
            ? DefaultConnectModePolicy.MODE_MIRROR_DISPLAY
            : DefaultConnectModePolicy.MODE_EXTEND_DISPLAY);
        controlsExpanded = false;
        displayTransition.beginModeSwitch(
            nextMode,
            baselineKeyframesRendered,
            baselineDecoderOpens,
            baselineWorkModeAckRevision,
            System.currentTimeMillis());
        syncDisplayTransitionUi();
        if (nativeHandle != 0L) {
            NativeBridge.setWorkMode(nativeHandle, nextMode);
        }
        updateDisplayHudState();
        showToast(nextMode == 3 ? "已切换为镜像主屏" : "已切换为扩展副屏");
    }

    private void handleSelectWorkMode(UiModels.WorkModeItem mode) {
        if (UiModels.WORK_MODE_EXTEND_DISPLAY.equals(mode.id)
                || UiModels.WORK_MODE_MIRROR_DISPLAY.equals(mode.id)) {
            if (link.state == AccessoryLink.State.ERROR) {
                accessoryLink.retry();
                return;
            }
            if (isDisconnected()) {
                triggerReconnect();
                return;
            }
            if (isTransportConnected()) {
                final boolean mirror = UiModels.WORK_MODE_MIRROR_DISPLAY.equals(mode.id);
                if (mirror && !hostSupportsMirrorDisplay) {
                    showToast("请将电脑端升级至最新版本以启用镜像主屏");
                    return;
                }
                if (mirror) {
                    defaultConnectModeController.markActiveSessionConsumed();
                    if (!beginMirrorDisplayEntry()) {
                        showToast("正在准备镜像画面，请稍候…");
                    }
                    return;
                }
                if (frameReady) {
                    currentWorkMode = 1;
                    lastDisplayWorkMode = 1;
                    markPendingWorkMode(1);
                    defaultConnectModeController.markActiveSessionConsumed();
                    recordLastWorkMode(DefaultConnectModePolicy.MODE_EXTEND_DISPLAY);
                    if (nativeHandle != 0L) NativeBridge.setWorkMode(nativeHandle, 1);
                    resetDisplayStallWatchdog();
                    navigate(UiModels.Page.DISPLAY);
                    return;
                }
                showToast("正在准备扩展画面，请稍候…");
                return;
            }
            showToast("请先通过 USB 或局域网连接电脑");
            return;
        }
        if (UiModels.WORK_MODE_KEYBOARD_TRACKPAD.equals(mode.id)) {
            if (link.state == AccessoryLink.State.ERROR) {
                accessoryLink.retry();
                return;
            }
            if (isDisconnected()) {
                triggerReconnect();
                return;
            }
            if (isTransportConnected()) {
                enterKeyboardTrackpadMode();
                return;
            }
            showToast("请先通过 USB 或局域网连接电脑");
            return;
        }
        if (UiModels.WORK_MODE_DRAWING_TABLET.equals(mode.id)) {
            if (link.state == AccessoryLink.State.ERROR) {
                accessoryLink.retry();
                return;
            }
            if (isDisconnected()) {
                triggerReconnect();
                return;
            }
            if (isTransportConnected()) {
                if (!hostSupportsStylusPen) {
                    showToast("请将电脑端升级至最新版本以启用数位板模式");
                    return;
                }
                enterDrawingTabletMode();
                return;
            }
            showToast("请先通过 USB 或局域网连接电脑");
        }
    }

    private void resetDisplayStallWatchdog() {
        displayStallSince = 0L;
        displayStallLastRendered = 0L;
        displayStallLastReceived = 0L;
        displayReconnectBaselineRendered = 0L;
        displayReconnectSawTransition = false;
        displayAutoReconnectAttempted = false;
        displayAutoReconnectAt = 0L;
    }

    private void triggerReconnect() {
        codecChangedWhileConnected = false;
        refreshChangedWhileConnected = false;
        resolutionChangedWhileConnected = false;
        safeAreaChangedWhileConnected = false;
        orientationChangedWhileConnected = false;
        reportDisplayMetrics();
        syncPreferredResolutionToNative();
        if (link.state == AccessoryLink.State.CONNECTED && started && nativeHandle != 0L) {
            if (NativeBridge.reconnectSession(nativeHandle)) {
                frameReady = false;
                fps = 0;
                rxFps = 0;
                dropRatePct = 0.0;
                bitrateMbps = 0.0;
                decodeAvgMs = -1.0;
                linkRttMs = -1.0;
                lastRendered = 0L;
                lastReceived = 0L;
                lastDropped = 0L;
                lastRxBytes = 0L;
                lastSampleAt = 0L;
                applyWindowPreferredRefreshRate(0.0f);
                syncTouchCapture();
                renderAll();
                return;
            }
        }
        if (accessoryLink != null) {
            if (link.state == AccessoryLink.State.CONNECTED) {
                accessoryLink.reconnect();
            } else {
                accessoryLink.retry();
            }
        }
    }

    private void resetSessionUiState() {
        codecChangedWhileConnected = false;
        refreshChangedWhileConnected = false;
        resolutionChangedWhileConnected = false;
        safeAreaChangedWhileConnected = false;
        orientationChangedWhileConnected = false;
        sessionPortraitOverride = null;
        handler.removeCallbacks(autoRotateReconnect);
        defaultConnectModeController.resetSession();
        resetDisplayStallWatchdog();
        resetTelemetryOnly();
        if (page == UiModels.Page.DISPLAY || page == UiModels.Page.DRAWING_TABLET) {
            if (page == UiModels.Page.DRAWING_TABLET && drawingTabletView != null) {
                drawingTabletView.onDeactivated();
            }
            navigate(UiModels.Page.HOME);
        }
    }

    private void pollEngineState() {
        if (nativeHandle == 0L) {
            return;
        }
        final String json = NativeBridge.snapshot(nativeHandle);
        if (!json.equals(rawEngineJson)) {
            rawEngineJson = json;
            engine = UiModels.parseEngine(json);
        }
        final boolean onKeyboardPage = (page == UiModels.Page.KEYBOARD);
        if (lanSessionActive && engine != null && link.state != AccessoryLink.State.CONNECTED) {
            if (LanClientPolicy.isLanTransport(engine.transport)) {
                lanActiveTransport = engine.transport;
            }
            if (engine.lanHostName != null && !engine.lanHostName.isEmpty()) {
                lanTargetHostName = engine.lanHostName;
            }
            if ("streaming".equals(engine.session)) {
                lanConnecting = false;
                lanStatusNotice = "";
            } else if ("failed".equals(engine.session)
                    || "disconnected".equals(engine.session)
                    || "stopped".equals(engine.session)) {
                final String rawErr = !engine.lanError.isEmpty() ? engine.lanError : engine.error;
                final boolean needPair = rawErr != null && rawErr.toLowerCase(Locale.US).contains("pairing_required");
                final String friendlyErr = LanClientPolicy.formatLanError(rawErr);
                final String failedIp = lanTargetIp;
                final int failedPort = lanTargetPort;
                final String failedName = lanTargetHostName;
                lanSessionActive = false;
                lanConnecting = false;
                lanActiveTransport = "none";
                started = false;
                lanStatusNotice = friendlyErr;
                resetSessionUiState();
                refreshLanHosts();
                if (needPair && !failedIp.isEmpty()) {
                    showLanPinDialog(failedIp, failedPort, failedName);
                } else if (!friendlyErr.isEmpty()) {
                    showToast(friendlyErr);
                }
                renderAll();
                return;
            }
        }
        if (isTransportConnected() && engine != null) {
            final boolean audioKeepAliveWanted =
                "streaming".equals(engine.session) && engine.audioActive;
            syncBackgroundAudioKeepAlive(audioKeepAliveWanted);
            syncMicStateFromEngine(engine);
            if (onKeyboardPage) {
                if ("disconnected".equals(engine.session)
                        || "stopped".equals(engine.session)
                        || "failed".equals(engine.session)) {
                    defaultConnectModeController.resetSession();
                    frameReady = false;
                    fps = 0;
                    rxFps = 0;
                    if (keyboardTrackpadView != null) {
                        keyboardTrackpadView.releaseAllTouchBarModifiers();
                    }
                    if ("peer_disconnected".equals(engine.failure)) {
                        clearKeyboardReconnectState();
                        sendReleaseAllAndCancel();
                        navigate(UiModels.Page.HOME);
                        showToast("电脑端已主动断开连接");
                        return;
                    }
                    if ("connected".equals(keyboardReconnectState)) {
                        beginKeyboardAutoReconnect(false);
                    }
                    return;
                }
                if (engine.hostOs != null && !engine.hostOs.isEmpty()) {
                    handshakeHostOs = engine.hostOs;
                }
                if (engine.trackpadBackend != null && !engine.trackpadBackend.isEmpty()) {
                    trackpadBackend = engine.trackpadBackend;
                }
                final boolean keyboardSessionReady = "streaming".equals(engine.session)
                    || "paused".equals(engine.session)
                    || "reconfiguring".equals(engine.session)
                    || "awaiting_first_idr".equals(engine.session);
                if (keyboardSessionReady) {
                    defaultConnectModeController.markActiveSessionConsumed();
                }
                if ("streaming".equals(engine.session)) {
                    if (!"connected".equals(keyboardReconnectState)) {
                        completeKeyboardReconnectRecovery();
                    } else if (engine.workMode != 2
                            && (System.currentTimeMillis() - keyboardWorkModeLastSentAt) >= 1200L) {
                        NativeBridge.setWorkMode(nativeHandle, 2);
                        keyboardWorkModeLastSentAt = System.currentTimeMillis();
                    }
                }
                updateKeyboardViewState();
                return;
            }

            updateTelemetry(engine);
            if ("disconnected".equals(engine.session)
                    || "stopped".equals(engine.session)
                    || "failed".equals(engine.session)) {
                defaultConnectModeController.resetSession();
                clearPendingMirrorAutoEnter();
                displayTransition.clear();
                syncDisplayTransitionUi();
                frameReady = false;
                hostSupportsCanvasNativeTouch = false;
                hostSupportsColorProfile = false;
                activeColorProfile = 0;
                hostSupportsHdr10 = false;
                activeDynamicRange = 0;
                activePixelFormat = "nv12";
                hdrFallback8Bit = false;
                hostSupportsClipboardSync = false;
                applyWindowColorMode();
                displayCanvasTouchActive = false;
                fps = 0;
                rxFps = 0;
                dropRatePct = 0.0;
                bitrateMbps = 0.0;
                decodeAvgMs = -1.0;
                linkRttMs = -1.0;
                applyWindowPreferredRefreshRate(0.0f);
                if (page == UiModels.Page.DISPLAY) {
                    resetDisplayStallWatchdog();
                    syncTouchCapture();
                    navigate(UiModels.Page.HOME);
                    return;
                }
                if (page == UiModels.Page.DRAWING_TABLET) {
                    if (drawingTabletView != null) {
                        drawingTabletView.onDeactivated();
                    }
                    sendReleaseAllAndCancel();
                    syncTouchCapture();
                    navigate(UiModels.Page.HOME);
                    return;
                }
                syncTouchCapture();
                renderAll();
                return;
            }
            final boolean sessionReady = "streaming".equals(engine.session)
                || "paused".equals(engine.session)
                || "reconfiguring".equals(engine.session)
                || "awaiting_first_idr".equals(engine.session);
            if ("streaming".equals(engine.session)
                    && "attached".equals(engine.surface)
                    && engine.decoderRendered > 0L) {
                frameReady = true;
                recordRecentUsbHost();
                applyWindowPreferredRefreshRate(UiModels.parseNegotiatedRefreshHz(activeResolution));
            } else if (!sessionReady) {
                frameReady = false;
                applyWindowPreferredRefreshRate(0.0f);
            }
            if (maybeCompletePendingMirrorAutoEnter()) {
                return;
            }
            if (maybeAutoEnterDefaultWorkMode(sessionReady)) {
                return;
            }
            if (page == UiModels.Page.DISPLAY) {
                final long nowMs = System.currentTimeMillis();
                final boolean sessionStreaming = "streaming".equals(engine.session);
                final boolean sessionPaused = "paused".equals(engine.session);
                final boolean sessionReconfiguring =
                    "reconfiguring".equals(engine.session) || "awaiting_first_idr".equals(engine.session);
                final boolean surfaceAttached = "attached".equals(engine.surface);
                final long renderedNow = engine.decoderRendered;
                final long receivedNow = engine.framesReceived;
                displayTransition.onSessionSample(
                    true,
                    true,
                    engine.session,
                    engine.workMode > 0 ? engine.workMode : currentWorkMode,
                    engine.decoderKeyframesRendered,
                    engine.decoderOpens,
                    engine.workModeAckRevision,
                    nowMs
                );
                syncDisplayTransitionUi();
                if (!activityResumed || !surfaceAttached || sessionPaused) {
                    displayStallSince = 0L;
                    displayStallLastRendered = renderedNow;
                    displayStallLastReceived = receivedNow;
                } else if (displayAutoReconnectAttempted) {
                    if (!sessionStreaming || renderedNow < displayReconnectBaselineRendered) {
                        displayReconnectSawTransition = true;
                    }
                    final boolean recovered = sessionStreaming && renderedNow > 0L &&
                        (displayReconnectSawTransition ||
                         renderedNow > displayReconnectBaselineRendered) &&
                        (fps > 0 || renderedNow != displayStallLastRendered);
                    if (recovered) {
                        displayStallLastRendered = renderedNow;
                        displayStallLastReceived = receivedNow;
                        displayStallSince = 0L;
                        displayAutoReconnectAttempted = false;
                        displayAutoReconnectAt = 0L;
                        displayReconnectSawTransition = false;
                    } else if (nowMs - displayAutoReconnectAt >= DISPLAY_RECONNECT_FALLBACK_MS) {
                        resetDisplayStallWatchdog();
                        frameReady = false;
                        applyWindowPreferredRefreshRate(0.0f);
                        navigate(UiModels.Page.HOME);
                        return;
                    }
                } else if (sessionStreaming && (fps > 0 || renderedNow > displayStallLastRendered ||
                           receivedNow <= displayStallLastReceived)) {
                    displayStallLastRendered = renderedNow;
                    displayStallLastReceived = receivedNow;
                    displayStallSince = 0L;
                } else {
                    if (displayStallSince == 0L) {
                        displayStallSince = nowMs;
                        displayStallLastRendered = renderedNow;
                        displayStallLastReceived = receivedNow;
                    }
                    final long stallLimit = sessionStreaming
                        ? DISPLAY_STALL_TIMEOUT_MS
                        : (sessionReconfiguring ? 6000L : DISPLAY_DISCONNECTED_TIMEOUT_MS);
                    if (nowMs - displayStallSince >= stallLimit) {
                        if (!sessionStreaming) {
                            resetDisplayStallWatchdog();
                            frameReady = false;
                            applyWindowPreferredRefreshRate(0.0f);
                            syncTouchCapture();
                            navigate(UiModels.Page.HOME);
                            return;
                        }
                        displayAutoReconnectAttempted = true;
                        displayAutoReconnectAt = nowMs;
                        displayReconnectBaselineRendered = renderedNow;
                        displayReconnectSawTransition = false;
                        triggerReconnect();
                        return;
                    }
                }
            }
            syncTouchCapture();
        } else {
            syncBackgroundAudioKeepAlive(false);
            if (page == UiModels.Page.DISPLAY) {
                resetDisplayStallWatchdog();
                navigate(UiModels.Page.HOME);
                return;
            }
            if (page == UiModels.Page.DRAWING_TABLET) {
                if (drawingTabletView != null) {
                    drawingTabletView.onDeactivated();
                }
                sendReleaseAllAndCancel();
                navigate(UiModels.Page.HOME);
                return;
            }
        }
        renderAll();
    }

    private void syncBackgroundAudioKeepAlive(boolean active) {
        if (active && activityResumed && Build.VERSION.SDK_INT >= 33 && !askedNotificationPermission) {
            if (checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                    != PackageManager.PERMISSION_GRANTED) {
                askedNotificationPermission = true;
                if (prefs != null && !prefs.getBoolean(KEY_ASKED_NOTIF_PERMISSION, false)) {
                    prefs.edit().putBoolean(KEY_ASKED_NOTIF_PERMISSION, true).apply();
                    try {
                        requestPermissions(
                            new String[] { Manifest.permission.POST_NOTIFICATIONS },
                            REQ_POST_NOTIFICATIONS);
                    } catch (Exception ignored) {
                    }
                }
            } else {
                askedNotificationPermission = true;
            }
        }
        final String hostName = active ? activeHostIdentity().name : "";
        backgroundAudioKeeper.sync(this, active, hostName, activityResumed);
    }

    private void refreshBatteryLevel(boolean force) {
        final long now = System.currentTimeMillis();
        if (!force && lastBatterySampleAt > 0L && (now - lastBatterySampleAt) < 15000L) {
            return;
        }
        lastBatterySampleAt = now;
        try {
            final BatteryManager bm = (BatteryManager) getSystemService(Context.BATTERY_SERVICE);
            if (bm != null) {
                final int cap = bm.getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY);
                if (cap >= 0 && cap <= 100) {
                    batteryLevel = cap;
                }
            }
        } catch (Exception ignored) {
        }
    }

    private void updateTelemetry(UiModels.EngineSnapshot parsed) {
        if (parsed == null) {
            fps = 0;
            rxFps = 0;
            dropRatePct = 0.0;
            bitrateMbps = 0.0;
            decodeAvgMs = -1.0;
            linkRttMs = -1.0;
            activeCodec = "";
            activeResolution = "";
            return;
        }
        final String prevResolution = activeResolution;
        activeCodec = parsed.codec != null ? parsed.codec : "";
        activeResolution = parsed.resolution != null ? parsed.resolution : "";
        final boolean workModeRejected = parsed.workModeRejectionCount > lastWorkModeRejectionCount;
        if (workModeRejected) {
            lastWorkModeRejectionCount = parsed.workModeRejectionCount;
            pendingWorkModeTarget = 0;
            pendingWorkModeSentAt = 0L;
            clearPendingMirrorAutoEnter();
            displayTransition.onWorkModeRejected();
            syncDisplayTransitionUi();
            showToast("当前电脑无物理显示器，无法切换该模式");
        }
        final long nowMs = System.currentTimeMillis();
        if (pendingWorkModeTarget > 0
                && (parsed.workMode == pendingWorkModeTarget
                    || (nowMs - pendingWorkModeSentAt) >= WORK_MODE_SWITCH_GRACE_MS)) {
            pendingWorkModeTarget = 0;
            pendingWorkModeSentAt = 0L;
        }
        final boolean workModeGraceActive = (pendingWorkModeTarget > 0);
        final boolean workModeChanged = (parsed.workMode > 0 && parsed.workMode != lastObservedWorkMode);
        if (parsed.workMode > 0) {
            lastObservedWorkMode = parsed.workMode;
            if (!workModeGraceActive) {
                currentWorkMode = parsed.workMode;
                if (parsed.workMode == 1 || parsed.workMode == 3) {
                    lastDisplayWorkMode = parsed.workMode;
                }
            }
        }
        final boolean handshakeEstablished =
            "streaming".equals(parsed.session) || "paused".equals(parsed.session)
            || "reconfiguring".equals(parsed.session) || "awaiting_first_idr".equals(parsed.session);
        if (handshakeEstablished) {
            hostSupportsMirrorDisplay = parsed.hostSupportsMirrorDisplay;
            hostSupportsStreamQuality = parsed.hostSupportsStreamQuality;
            hostSupportsStylusPen = parsed.hostSupportsStylusPen;
            hostSupportsCanvasNativeTouch = parsed.hostSupportsCanvasNativeTouch;
            hostSupportsColorProfile = parsed.hostSupportsColorProfile;
            hostSupportsHdr10 = parsed.hostSupportsHdr10;
            hdrFallback8Bit = parsed.hdrFallback8Bit;
            hostSupportsClipboardSync = parsed.hostSupportsClipboardSync;
            final int nextActiveColor = UiModels.normalizeColorProfileMode(parsed.activeColorProfile);
            final int nextActiveDr = HdrDisplayPolicy.normalizeDynamicRangeMode(parsed.activeDynamicRange);
            final String nextPixelFormat = (parsed.activePixelFormat != null && !parsed.activePixelFormat.isEmpty())
                ? parsed.activePixelFormat
                : "nv12";
            if (activeColorProfile != nextActiveColor
                    || activeDynamicRange != nextActiveDr
                    || !nextPixelFormat.equals(activePixelFormat)) {
                activeColorProfile = nextActiveColor;
                activeDynamicRange = nextActiveDr;
                activePixelFormat = nextPixelFormat;
                applyWindowColorMode();
            }
        }
        if (parsed.tabletTargetWidth > 0) {
            tabletTargetWidth = parsed.tabletTargetWidth;
        }
        if (parsed.tabletTargetHeight > 0) {
            tabletTargetHeight = parsed.tabletTargetHeight;
        }
        if (!workModeGraceActive && (workModeChanged || workModeRejected)
                && "streaming".equals(parsed.session)) {
            if (parsed.workMode == 4 && !isPhone && page == UiModels.Page.DISPLAY) {
                resetDisplayStallWatchdog();
                recordLastWorkMode(DefaultConnectModePolicy.MODE_DRAWING_TABLET);
                navigate(UiModels.Page.DRAWING_TABLET);
            } else if ((parsed.workMode == 1 || parsed.workMode == 3)
                    && page == UiModels.Page.DRAWING_TABLET) {
                if (drawingTabletView != null) {
                    drawingTabletView.onDeactivated();
                }
                sendReleaseAllAndCancel();
                resetDisplayStallWatchdog();
                recordLastWorkMode(parsed.workMode == 3
                    ? DefaultConnectModePolicy.MODE_MIRROR_DISPLAY
                    : DefaultConnectModePolicy.MODE_EXTEND_DISPLAY);
                navigate(UiModels.Page.DISPLAY);
            }
        }
        if (parsed.hostOs != null && !parsed.hostOs.isEmpty()) {
            handshakeHostOs = parsed.hostOs;
        }
        if (parsed.trackpadBackend != null && !parsed.trackpadBackend.isEmpty()) {
            trackpadBackend = parsed.trackpadBackend;
        }
        final long totalDropped = parsed.framesDropped + parsed.decoderDropped;
        decodeAvgMs = parsed.decodeAvgMs >= 0.0 ? parsed.decodeAvgMs : -1.0;
        linkRttMs = parsed.linkRttMs >= 0.0 ? parsed.linkRttMs : -1.0;
        refreshBatteryLevel(false);
        if (page == UiModels.Page.DISPLAY && !TextUtils.equals(prevResolution, activeResolution)) {
            applyDisplayViewport();
        }

        final long now = System.currentTimeMillis();
        final long rendered = parsed.decoderRendered;
        final long received = parsed.framesReceived;
        final long rxBytes = parsed.rxBytes;
        if (lastSampleAt == 0L || rendered < lastRendered ||
            received < lastReceived || totalDropped < lastDropped ||
            rxBytes < lastRxBytes) {
            lastRendered = rendered;
            lastReceived = received;
            lastDropped = totalDropped;
            lastRxBytes = rxBytes;
            lastSampleAt = now;
            return;
        }
        final long elapsedMs = now - lastSampleAt;
        if (elapsedMs < 450L) {
            return;
        }
        final long frameDelta = rendered - lastRendered;
        final long rxDelta = received - lastReceived;
        final long dropDelta = Math.max(0L, totalDropped - lastDropped);
        final long byteDelta = rxBytes - lastRxBytes;
        fps = Math.round((float) (frameDelta * 1000L) / (float) elapsedMs);
        rxFps = Math.round((float) (rxDelta * 1000L) / (float) elapsedMs);
        final long denom = rxDelta + dropDelta;
        dropRatePct = denom > 0L ? ((double) dropDelta * 100.0 / (double) denom) : 0.0;
        bitrateMbps = ((double) byteDelta * 8.0) / ((double) elapsedMs * 1000.0);
        lastRendered = rendered;
        lastReceived = received;
        lastDropped = totalDropped;
        lastRxBytes = rxBytes;
        lastSampleAt = now;
    }

    private void navigate(UiModels.Page target) {
        final boolean leavingDisplay = (page == UiModels.Page.DISPLAY && target != UiModels.Page.DISPLAY);
        final boolean leavingKeyboard = (page == UiModels.Page.KEYBOARD && target != UiModels.Page.KEYBOARD);
        final boolean enteringKeyboard = (page != UiModels.Page.KEYBOARD && target == UiModels.Page.KEYBOARD);
        final boolean leavingTablet =
            (page == UiModels.Page.DRAWING_TABLET && target != UiModels.Page.DRAWING_TABLET);
        final boolean enteringTablet =
            (page != UiModels.Page.DRAWING_TABLET && target == UiModels.Page.DRAWING_TABLET);
        controlsExpanded = false;
        if (settingsPressureCurveModal != null
                && settingsPressureCurveModal.getVisibility() == View.VISIBLE) {
            settingsPressureCurveModal.closeModal();
        }
        if (leavingDisplay) {
            handler.removeCallbacks(autoRotateReconnect);
            sessionPortraitOverride = null;
            displayTransition.clear();
            syncDisplayTransitionUi();
            displayGestureRecognizer.reset(true, displayGestureListener);
            hideDisplayGestureToastImmediate();
        }
        if (leavingKeyboard && keyboardTrackpadView != null) {
            keyboardTrackpadView.onDeactivated();
        }
        if (leavingTablet && drawingTabletView != null) {
            drawingTabletView.onDeactivated();
        }
        if (target != UiModels.Page.HOME) {
            clearPendingMirrorAutoEnter();
        }
        resetDisplayStallWatchdog();
        page = target;
        if (target == UiModels.Page.DISPLAY) {
            refreshBatteryLevel(true);
        }
        if (enteringKeyboard && keyboardTrackpadView != null) {
            keyboardTrackpadView.onActivated();
        }
        if (enteringTablet && drawingTabletView != null) {
            drawingTabletView.onActivated();
        }
        syncTouchCapture();
        DeviceLayout.applyWindowPresentation(
            this, isPhone, page == UiModels.Page.DISPLAY,
            effectiveOrientationMode(), page == UiModels.Page.KEYBOARD,
            page == UiModels.Page.DRAWING_TABLET);
        final boolean shellPageSwap = (target == UiModels.Page.HOME
            || target == UiModels.Page.SETTINGS
            || target == UiModels.Page.DIAGNOSTICS
            || target == UiModels.Page.ABOUT);
        lastStructureKey = "";
        renderAll();
        applyChromeInsets();
        applyDisplayViewport();
        if (shellPageSwap) {
            UiModels.animateCardSwap(
                (target == UiModels.Page.SETTINGS && !compactLayout)
                    ? settingsSplitContainer : scrollView);
        }
        if (leavingDisplay || leavingKeyboard || leavingTablet) {
            handler.removeCallbacks(refreshTick);
            handler.post(refreshTick);
        }
    }

    private void syncDisplayTrackpadTuning() {
        if (nativeHandle != 0L) {
            NativeBridge.setDisplayTrackpadTuning(nativeHandle, trackpadSpeed, trackpadScrollSpeed);
        }
    }

    private void syncTouchCapture() {
        final boolean active =
            (page == UiModels.Page.DISPLAY && isTransportConnected() && frameReady);
        if (active != touchCaptureActive) {
            touchCaptureActive = active;
            if (!active) {
                displayGestureRecognizer.reset(true, displayGestureListener);
                hideDisplayGestureToastImmediate();
                displayPenInputRouter.cancelIfActive(nativeHandle, false, null);
                hadActiveFingerContacts = false;
                hadLegacyDirectFingerContacts = false;
            }
            if (active) {
                syncDisplayTrackpadTuning();
            }
            if (nativeHandle != 0L) {
                NativeBridge.setTouchEnabled(nativeHandle, active);
            }
        }
    }

    private void selectTrackpadSpeed(float speed) {
        final float norm = UiModels.normalizeTrackpadSpeed(speed);
        if (Math.abs(trackpadSpeed - norm) < 0.001f) {
            return;
        }
        trackpadSpeed = norm;
        prefs.edit().putFloat(KEY_TRACKPAD_SPEED, norm).apply();
        syncDisplayTrackpadTuning();
        if (drawingTabletView != null) {
            drawingTabletView.setTrackpadTuning(trackpadSpeed, trackpadScrollSpeed);
        }
        updateKeyboardViewState();
        updateShellLiveValues();
    }

    private void selectTrackpadScrollSpeed(float speed) {
        final float norm = UiModels.normalizeTrackpadScrollSpeed(speed);
        if (Math.abs(trackpadScrollSpeed - norm) < 0.001f) {
            return;
        }
        trackpadScrollSpeed = norm;
        prefs.edit().putFloat(KEY_TRACKPAD_SCROLL_SPEED, norm).apply();
        syncDisplayTrackpadTuning();
        if (drawingTabletView != null) {
            drawingTabletView.setTrackpadTuning(trackpadSpeed, trackpadScrollSpeed);
        }
        updateKeyboardViewState();
        updateShellLiveValues();
    }

    private void selectCodec(String codec) {
        final String normalized = UiModels.normalizeCodec(codec);
        if (preferredCodec.equals(normalized)) {
            return;
        }
        preferredCodec = normalized;
        prefs.edit().putString(KEY_CODEC, normalized).apply();
        if (nativeHandle != 0L) {
            NativeBridge.setPreferredCodec(nativeHandle, normalized);
        }
        if (link.state == AccessoryLink.State.CONNECTED) {
            codecChangedWhileConnected = true;
        }
        renderAll();
    }

    private void selectStreamQuality(int preset) {
        final int normalized = UiModels.normalizeStreamQualityPreset(preset);
        if (streamQualityPreset == normalized) {
            return;
        }
        streamQualityPreset = normalized;
        prefs.edit().putInt(KEY_STREAM_QUALITY, normalized).apply();
        if (nativeHandle != 0L) {
            NativeBridge.setStreamQuality(nativeHandle, normalized, maxBitrateMbps);
        }
        final boolean established = engine != null && (
            "streaming".equals(engine.session) || "paused".equals(engine.session)
            || "reconfiguring".equals(engine.session) || "awaiting_first_idr".equals(engine.session));
        if (link.state == AccessoryLink.State.CONNECTED && established && !hostSupportsStreamQuality) {
            showToast("当前电脑端版本暂不支持实时画质切换");
        }
        updateShellLiveValues();
    }

    private void selectMaxBitrateMbps(int mbps) {
        final int normalized = UiModels.normalizeMaxBitrateMbps(mbps);
        if (maxBitrateMbps == normalized) {
            return;
        }
        maxBitrateMbps = normalized;
        prefs.edit().putInt(KEY_MAX_BITRATE_MBPS, normalized).apply();
        if (nativeHandle != 0L) {
            NativeBridge.setStreamQuality(nativeHandle, streamQualityPreset, normalized);
        }
        final boolean established = engine != null && (
            "streaming".equals(engine.session) || "paused".equals(engine.session)
            || "reconfiguring".equals(engine.session) || "awaiting_first_idr".equals(engine.session));
        if (link.state == AccessoryLink.State.CONNECTED && established && !hostSupportsStreamQuality) {
            showToast("当前电脑端版本暂不支持最高码率调节");
        }
        updateShellLiveValues();
    }

    private void selectColorProfile(int mode) {
        final int normalized = UiModels.normalizeColorProfileMode(mode);
        if (colorProfileMode == normalized) {
            return;
        }
        colorProfileMode = normalized;
        prefs.edit().putInt(KEY_COLOR_PROFILE, normalized).apply();
        if (nativeHandle != 0L) {
            NativeBridge.setColorProfile(nativeHandle, normalized);
        }
        final boolean established = engine != null && (
            "streaming".equals(engine.session) || "paused".equals(engine.session)
            || "reconfiguring".equals(engine.session) || "awaiting_first_idr".equals(engine.session));
        if (link.state == AccessoryLink.State.CONNECTED && established && !hostSupportsColorProfile) {
            showToast("当前电脑端版本暂不支持色彩模式切换");
        }
        updateShellLiveValues();
    }

    private void selectDynamicRangeMode(int mode) {
        final int normalized = HdrDisplayPolicy.normalizeDynamicRangeMode(mode);
        if (normalized != HdrDisplayPolicy.DYNAMIC_RANGE_SDR_8BIT && !clientSupportsHevcMain10) {
            showToast("当前设备暂不支持硬件 HEVC Main10 解码");
            return;
        }
        if (normalized == HdrDisplayPolicy.DYNAMIC_RANGE_HDR10_PQ && !clientSupportsHdr10Display) {
            showToast("当前屏幕暂不支持 HDR10 显示");
            return;
        }
        final boolean established = engine != null && (
            "streaming".equals(engine.session) || "paused".equals(engine.session)
            || "reconfiguring".equals(engine.session) || "awaiting_first_idr".equals(engine.session));
        if (normalized != HdrDisplayPolicy.DYNAMIC_RANGE_SDR_8BIT
                && link.state == AccessoryLink.State.CONNECTED && established && !hostSupportsHdr10) {
            showToast("当前电脑端版本暂不支持 10-bit / HDR");
            return;
        }
        if (dynamicRangeMode == normalized) {
            return;
        }
        dynamicRangeMode = normalized;
        prefs.edit().putInt(KEY_DYNAMIC_RANGE_MODE, normalized).apply();
        if (nativeHandle != 0L) {
            NativeBridge.setDynamicRangeMode(nativeHandle, normalized);
        }
        updateShellLiveValues();
    }

    private void applyWindowColorMode() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O || getWindow() == null) {
            return;
        }
        final int policyMode = HdrDisplayPolicy.resolveWindowColorMode(
            activeColorProfile,
            activeDynamicRange,
            "p010".equalsIgnoreCase(activePixelFormat),
            clientSupportsHdr10Display);
        final int target;
        if (policyMode == HdrDisplayPolicy.WINDOW_COLOR_MODE_HDR) {
            target = ActivityInfo.COLOR_MODE_HDR;
        } else if (policyMode == HdrDisplayPolicy.WINDOW_COLOR_MODE_WIDE_COLOR_GAMUT) {
            target = ActivityInfo.COLOR_MODE_WIDE_COLOR_GAMUT;
        } else {
            target = ActivityInfo.COLOR_MODE_DEFAULT;
        }
        if (getWindow().getColorMode() != target) {
            getWindow().setColorMode(target);
        }
    }

    private void selectRefreshHz(int encodedHz) {
        final int normalized = UiModels.normalizeRefreshHz(encodedHz);
        if (preferredRefreshHz == normalized) {
            return;
        }
        preferredRefreshHz = normalized;
        prefs.edit().putInt(KEY_REFRESH_HZ, normalized).apply();
        if (nativeHandle != 0L) {
            NativeBridge.setPreferredRefreshHz(nativeHandle, normalized);
        }
        if (link.state == AccessoryLink.State.CONNECTED) {
            refreshChangedWhileConnected = true;
        }
        renderAll();
    }

    private void syncPreferredResolutionToNative() {
        if (nativeHandle == 0L) {
            return;
        }
        final int[] dims = UiModels.resolveTargetResolutionDims(
            preferredResolution, customWidth, customHeight, resolveEffectivePortrait());
        NativeBridge.setPreferredResolution(nativeHandle, dims[0], dims[1]);
    }

    private void selectResolution(String key) {
        final String normalized = UiModels.normalizeResolutionKey(key);
        customResolutionError = "";
        if (preferredResolution.equals(normalized)) {
            renderAll();
            return;
        }
        preferredResolution = normalized;
        prefs.edit().putString(KEY_RESOLUTION, normalized).apply();
        syncPreferredResolutionToNative();
        if (link.state == AccessoryLink.State.CONNECTED) {
            resolutionChangedWhileConnected = true;
        }
        renderAll();
    }

    private void applyCustomResolution(String rawWText, String rawHText) {
        final int rawW;
        final int rawH;
        try {
            rawW = Integer.parseInt(rawWText);
            rawH = Integer.parseInt(rawHText);
        } catch (NumberFormatException ignored) {
            customResolutionError = "请输入有效的正整数宽高";
            updateShellLiveValues();
            return;
        }
        if (rawW <= 0 || rawH <= 0) {
            customResolutionError = "请输入有效的正整数宽高";
            updateShellLiveValues();
            return;
        }
        final int landW = Math.max(rawW, rawH) & ~1;
        final int landH = Math.min(rawW, rawH) & ~1;
        if (landW < 640 || landW > 3840 || landH < 480 || landH > 2160) {
            customResolutionError = "范围需在 640–3840 × 480–2160 之间";
            updateShellLiveValues();
            return;
        }
        if ((double) landW / (double) landH > 3.5) {
            customResolutionError = "长宽比不能超过 3.5:1";
            updateShellLiveValues();
            return;
        }
        customResolutionError = "";
        final boolean changed = !"custom".equals(preferredResolution)
            || customWidth != landW || customHeight != landH;
        customWidth = landW;
        customHeight = landH;
        preferredResolution = "custom";
        prefs.edit()
            .putString(KEY_RESOLUTION, "custom")
            .putInt(KEY_CUSTOM_WIDTH, landW)
            .putInt(KEY_CUSTOM_HEIGHT, landH)
            .apply();
        settingsSection.syncCustomInputs(landW, landH);
        syncPreferredResolutionToNative();
        if (changed && link.state == AccessoryLink.State.CONNECTED) {
            resolutionChangedWhileConnected = true;
        }
        renderAll();
    }

    private void selectSafeAreaMode(String mode) {
        final String normalized = DeviceLayout.normalizeSafeAreaMode(mode);
        if (safeAreaMode.equals(normalized)) {
            return;
        }
        safeAreaMode = normalized;
        prefs.edit().putString(KEY_SAFE_AREA_MODE, normalized).apply();
        reportDisplayMetrics();
        applyDisplayViewport();
        if (link.state == AccessoryLink.State.CONNECTED) {
            safeAreaChangedWhileConnected = true;
        }
        renderAll();
    }

    private boolean isCurrentConfigurationPortrait() {
        final int orientation = getResources().getConfiguration().orientation;
        if (orientation == Configuration.ORIENTATION_PORTRAIT) return true;
        if (orientation == Configuration.ORIENTATION_LANDSCAPE) return false;
        final int w = rootView != null && rootView.getWidth() > 0
            ? rootView.getWidth() : getResources().getDisplayMetrics().widthPixels;
        final int h = rootView != null && rootView.getHeight() > 0
            ? rootView.getHeight() : getResources().getDisplayMetrics().heightPixels;
        return h > w;
    }

    private String effectiveOrientationMode() {
        if (sessionPortraitOverride != null) {
            return sessionPortraitOverride
                ? DeviceLayout.ORIENTATION_PORTRAIT
                : DeviceLayout.ORIENTATION_LANDSCAPE;
        }
        return displayOrientation;
    }

    private boolean resolveEffectivePortrait() {
        if (sessionPortraitOverride != null) return sessionPortraitOverride;
        if (DeviceLayout.ORIENTATION_PORTRAIT.equals(displayOrientation)) return true;
        if (DeviceLayout.ORIENTATION_AUTO.equals(displayOrientation)) return isCurrentConfigurationPortrait();
        return false;
    }

    private void selectDisplayOrientation(String mode) {
        final String normalized = DeviceLayout.normalizeOrientationMode(mode);
        if (displayOrientation.equals(normalized) && sessionPortraitOverride == null) return;
        displayOrientation = normalized;
        sessionPortraitOverride = null;
        handler.removeCallbacks(autoRotateReconnect);
        prefs.edit().putString(KEY_DISPLAY_ORIENTATION, normalized).apply();
        reportDisplayMetrics();
        syncPreferredResolutionToNative();
        DeviceLayout.applyWindowPresentation(
            this, isPhone, page == UiModels.Page.DISPLAY,
            effectiveOrientationMode(), page == UiModels.Page.KEYBOARD,
            page == UiModels.Page.DRAWING_TABLET);
        if (link.state == AccessoryLink.State.CONNECTED) {
            orientationChangedWhileConnected = true;
        }
        renderAll();
    }

    private void applyDisplayOrientationSwitch() {
        handler.removeCallbacks(autoRotateReconnect);
        DeviceLayout.applyWindowPresentation(
            this, isPhone, page == UiModels.Page.DISPLAY,
            effectiveOrientationMode(), page == UiModels.Page.KEYBOARD,
            page == UiModels.Page.DRAWING_TABLET);
        reportDisplayMetrics();
        syncPreferredResolutionToNative();
        if (link.state == AccessoryLink.State.CONNECTED && started && nativeHandle != 0L) {
            displayAutoReconnectAttempted = true;
            displayAutoReconnectAt = System.currentTimeMillis();
            displayReconnectBaselineRendered = engine != null ? engine.decoderRendered : lastRendered;
            displayReconnectSawTransition = false;
            displayStallSince = 0L;
            displayTransition.beginOrientationSwitch(
                resolveEffectivePortrait(),
                engine != null ? engine.decoderKeyframesRendered : 0L,
                engine != null ? engine.decoderOpens : 0L,
                displayAutoReconnectAt);
            syncDisplayTransitionUi();
            triggerReconnect();
        } else {
            renderAll();
        }
    }

    private void toggleDisplayOrientationInSession() {
        final boolean nextPortrait = !resolveEffectivePortrait();
        sessionPortraitOverride = nextPortrait;
        controlsExpanded = false;
        applyDisplayOrientationSwitch();
    }

    private DeviceLayout.DisplayViewport currentDisplayViewport() {
        int winW = rootView != null ? rootView.getWidth() : 0;
        int winH = rootView != null ? rootView.getHeight() : 0;
        if (winW <= 0 || winH <= 0) {
            winW = getResources().getDisplayMetrics().widthPixels;
            winH = getResources().getDisplayMetrics().heightPixels;
        }
        if (page != UiModels.Page.DISPLAY) {
            return new DeviceLayout.DisplayViewport(
                0, 0, Math.max(1, winW), Math.max(1, winH),
                safeInsets.left, safeInsets.right, safeInsets.top, safeInsets.bottom);
        }
        return DeviceLayout.computeDisplayViewport(
            winW, winH, cutoutInsets, cornerRadiusPx,
            DeviceLayout.safeDensity(this), isPhone, safeAreaMode, activeResolution);
    }

    private void applyDisplayViewport() {
        if (surfaceView == null) return;
        final int targetLeft;
        final int targetTop;
        final int targetWidth;
        final int targetHeight;
        final DeviceLayout.DisplayViewport vp = currentDisplayViewport();
        if (page != UiModels.Page.DISPLAY) {
            targetLeft = 0;
            targetTop = 0;
            targetWidth = ViewGroup.LayoutParams.MATCH_PARENT;
            targetHeight = ViewGroup.LayoutParams.MATCH_PARENT;
        } else {
            targetLeft = vp.leftPx;
            targetTop = vp.topPx;
            targetWidth = vp.widthPx;
            targetHeight = vp.heightPx;
        }
        if (targetLeft != lastSurfaceLeft || targetTop != lastSurfaceTop ||
            targetWidth != lastSurfaceWidth || targetHeight != lastSurfaceHeight) {
            lastSurfaceLeft = targetLeft;
            lastSurfaceTop = targetTop;
            lastSurfaceWidth = targetWidth;
            lastSurfaceHeight = targetHeight;
            final FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
                targetWidth, targetHeight, Gravity.TOP | Gravity.LEFT);
            lp.leftMargin = targetLeft;
            lp.topMargin = targetTop;
            surfaceView.setLayoutParams(lp);
        }
        if (displayHudController != null) {
            displayHudController.setSafePadding(
                Math.max(dp(14f), vp.safeLeftPx + dp(6f)),
                Math.max(dp(10f), vp.safeTopPx + dp(8f)),
                Math.max(dp(14f), vp.safeRightPx + dp(6f)),
                Math.max(dp(10f), vp.safeBottomPx + dp(8f)));
        }
    }

    private void reportDisplayMetrics() {
        if (nativeHandle == 0L) return;
        final boolean targetPortrait = resolveEffectivePortrait();
        lastReportedPortrait = targetPortrait;
        final DeviceLayout.DisplayMetricsPx metrics =
            DeviceLayout.computeDisplayMetricsPx(
                this, lastWindowInsets, isPhone, safeAreaMode,
                Math.round(currentRefreshHz()), targetPortrait);
        NativeBridge.setDisplayMetrics(
            nativeHandle, metrics.widthPx, metrics.heightPx, metrics.refreshHz);
    }

    private void applyChromeInsets() {
        if (headerContainer != null) {
            headerContainer.setPadding(
                dp(compactLayout ? 16f : 24f) + safeInsets.left,
                Math.max(safeInsets.top + dp(6f), dp(compactLayout ? 12f : 16f)),
                dp(compactLayout ? 16f : 24f) + safeInsets.right,
                dp(10f));
        }
        if (contentContainer != null) {
            contentContainer.setPadding(0, 0, 0, Math.max(dp(16f), safeInsets.bottom + dp(8f)));
        }
        if (keyboardTrackpadView != null) {
            keyboardTrackpadView.applyThemeAndSafeInsets(
                palette,
                Math.max(dp(10f), Math.max(safeInsets.left, cutoutInsets.left)),
                Math.max(dp(6f), cutoutInsets.top > 0 ? cutoutInsets.top + dp(2f) : dp(6f)),
                Math.max(dp(10f), Math.max(safeInsets.right, cutoutInsets.right)),
                Math.max(dp(8f), safeInsets.bottom));
        }
        if (drawingTabletView != null) {
            drawingTabletView.applySafeInsets(
                Math.max(dp(10f), Math.max(safeInsets.left, cutoutInsets.left)),
                Math.max(dp(8f), cutoutInsets.top > 0 ? cutoutInsets.top + dp(2f) : dp(8f)),
                Math.max(dp(10f), Math.max(safeInsets.right, cutoutInsets.right)),
                Math.max(dp(8f), safeInsets.bottom));
        }
        if (displayHudController != null) {
            final DeviceLayout.DisplayViewport vp = currentDisplayViewport();
            displayHudController.setSafePadding(
                Math.max(dp(14f), vp.safeLeftPx + dp(6f)),
                Math.max(dp(10f), vp.safeTopPx + dp(8f)),
                Math.max(dp(14f), vp.safeRightPx + dp(6f)),
                Math.max(dp(10f), vp.safeBottomPx + dp(8f)));
            updateDisplayGestureToastMargin(vp);
        }
    }

    private void updateKeyboardViewState() {
        if (keyboardTrackpadView == null) return;
        final UiModels.ResolvedUsbHostIdentity host = activeHostIdentity();
        keyboardTrackpadView.updateState(
            host.name, host.os, handshakeHostOs, trackpadBackend,
            keyboardHaptics, trackpadSpeed, trackpadScrollSpeed,
            keyboardReconnectState, keyboardReconnectAttempt,
            KEYBOARD_RECONNECT_DELAYS_MS.length);
    }

    private void updateDrawingTabletViewState() {
        if (drawingTabletView == null) return;
        final UiModels.ResolvedUsbHostIdentity host = activeHostIdentity();
        drawingTabletView.updateState(
            host.name, host.os, handshakeHostOs, tabletTargetWidth, tabletTargetHeight);
    }

    private void renderAll() {
        if (page == UiModels.Page.DISPLAY) {
            shellContainer.setVisibility(View.GONE);
            keyboardContainer.setVisibility(View.GONE);
            tabletContainer.setVisibility(View.GONE);
            displayHudContainer.setVisibility(View.VISIBLE);
            applyDisplayViewport();
            updateDisplayHudState();
            return;
        }
        if (page == UiModels.Page.KEYBOARD) {
            shellContainer.setVisibility(View.GONE);
            displayHudContainer.setVisibility(View.GONE);
            tabletContainer.setVisibility(View.GONE);
            keyboardContainer.setVisibility(View.VISIBLE);
            updateKeyboardViewState();
            return;
        }
        if (page == UiModels.Page.DRAWING_TABLET) {
            shellContainer.setVisibility(View.GONE);
            displayHudContainer.setVisibility(View.GONE);
            keyboardContainer.setVisibility(View.GONE);
            tabletContainer.setVisibility(View.VISIBLE);
            updateDrawingTabletViewState();
            return;
        }

        displayHudContainer.setVisibility(View.GONE);
        keyboardContainer.setVisibility(View.GONE);
        tabletContainer.setVisibility(View.GONE);
        shellContainer.setVisibility(View.VISIBLE);

        final UiModels.ResolvedUsbHostIdentity host = activeHostIdentity();
        final String structureKey = palette.dark + "|" + compactLayout + "|" + page.name()
            + "|" + effectiveLinkState().name() + "|" + activeTransportTag()
            + "|" + frameReady + "|" + isDisconnected()
            + "|" + isPeerDisconnected() + "|" + isUserDisconnected()
            + "|" + hostSupportsMirrorDisplay
            + "|" + hostSupportsStylusPen
            + "|" + hostSupportsClipboardSync
            + "|" + micActive + "|" + micMuted
            + "|" + host.id + "|" + host.name + "|" + host.os
            + "|" + recentHostsJson.hashCode()
            + "|" + lanScanning + "|" + lanFecMode
            + "|" + lanStatusNotice.hashCode()
            + "|" + mergedLanHosts.size()
            + "|" + isPhone;
        if (!structureKey.equals(lastStructureKey)) {
            lastStructureKey = structureKey;
            rebuildShellViews();
            applyChromeInsets();
        }
        updateShellLiveValues();
    }

    private void updateDisplayHudState() {
        if (displayHudController != null) {
            displayHudController.update(
                controlsExpanded, resolveEffectivePortrait(),
                currentWorkMode == 3, hostSupportsMirrorDisplay,
                hostSupportsClipboardSync, penOnlyMode,
                micActive, micMuted,
                showFps, fps, rxFps, bitrateMbps,
                HdrDisplayPolicy.formatCodecWithBitDepth(activeCodec, activePixelFormat, activeDynamicRange),
                activeResolution, dropRatePct,
                linkRttMs, decodeAvgMs, batteryLevel);
        }
    }

    private void rebuildShellViews() {
        lastBadgeStateKey = "";
        topStatusTextView = null;
        topStatusDotView = null;
        topStatusBadgeView = null;
        homeSection.clear();
        settingsSection.clear();
        diagnosticsSection.clear();

        buildUnifiedHeader();
        buildScrollBody();
    }

    private String subpageTitle() {
        if (page == UiModels.Page.SETTINGS) return "系统设置";
        if (page == UiModels.Page.DIAGNOSTICS) return "连接诊断";
        if (page == UiModels.Page.ABOUT) return "关于与隐私";
        return AboutSection.APP_DISPLAY_NAME;
    }

    private View makeTopActionIconButton(int iconRes, boolean active, String desc, Runnable onTap) {
        final ImageButton btn = new ImageButton(this);
        btn.setImageResource(iconRes);
        btn.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        btn.setPadding(dp(8f), dp(8f), dp(8f), dp(8f));
        btn.setContentDescription(desc);
        UiIcons.tint(btn, active ? palette.accent : palette.inkSecondary);
        btn.setBackground(StudioDrawables.card(
            this,
            active ? palette.accentSoft : palette.surface,
            active ? palette.accentBorder : palette.hairline,
            10f, 0.8f));
        UiModels.attachPressScale(btn);
        btn.setOnClickListener(v -> onTap.run());
        btn.setLayoutParams(new LinearLayout.LayoutParams(dp(34f), dp(34f)));
        return btn;
    }

    private void buildUnifiedHeader() {
        headerContainer.removeAllViews();
        headerContainer.setBackgroundColor(palette.canvas);

        if (page == UiModels.Page.HOME) {
            final FrameLayout brandBadge = new FrameLayout(this);
            brandBadge.setBackground(StudioDrawables.card(
                this, palette.accent, Color.TRANSPARENT, 8f, 0f));
            final ImageView icon = UiIcons.decorativeImage(
                this, R.drawable.ic_quiet_display, palette.accentFg, 16f);
            brandBadge.addView(icon, new FrameLayout.LayoutParams(dp(16f), dp(16f), Gravity.CENTER));
            final LinearLayout.LayoutParams bLp = new LinearLayout.LayoutParams(dp(28f), dp(28f));
            bLp.rightMargin = dp(9f);
            headerContainer.addView(brandBadge, bLp);

            final TextView brand = new TextView(this);
            brand.setText(AboutSection.APP_DISPLAY_NAME);
            brand.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f);
            brand.setTypeface(Typeface.DEFAULT_BOLD);
            brand.setLetterSpacing(-0.02f);
            brand.setTextColor(palette.ink);
            headerContainer.addView(brand, UiModels.rightMarginLp(this, 9f));

            if (!compactLayout) {
                final TextView devTag = new TextView(this);
                devTag.setText(localDeviceLabel());
                devTag.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
                devTag.setTypeface(Typeface.DEFAULT_BOLD);
                devTag.setTextColor(palette.inkMuted);
                devTag.setMaxLines(1);
                devTag.setEllipsize(TextUtils.TruncateAt.END);
                devTag.setMaxWidth(dp(180f));
                devTag.setPadding(dp(8f), dp(3f), dp(8f), dp(3f));
                devTag.setBackground(StudioDrawables.pill(
                    this, palette.subtle, Color.TRANSPARENT, 0f));
                headerContainer.addView(devTag);
            }
        } else {
            final View backBtn = makeTopActionIconButton(
                R.drawable.ic_quiet_back, false, "返回", this::onBackPressed);
            final LinearLayout.LayoutParams bLp = (LinearLayout.LayoutParams) backBtn.getLayoutParams();
            bLp.rightMargin = dp(10f);
            headerContainer.addView(backBtn, bLp);

            final TextView title = new TextView(this);
            title.setText(subpageTitle());
            title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f);
            title.setTypeface(Typeface.DEFAULT_BOLD);
            title.setLetterSpacing(-0.02f);
            title.setTextColor(palette.ink);
            headerContainer.addView(title, UiModels.rightMarginLp(this, 10f));

            if (!compactLayout) {
                headerContainer.addView(makeStatusBadge());
            }
        }

        headerContainer.addView(new View(this), new LinearLayout.LayoutParams(0, 1, 1f));

        final View diagBtn = makeTopActionIconButton(
            R.drawable.ic_quiet_diagnostics, page == UiModels.Page.DIAGNOSTICS, "连接诊断", () -> {
                if (page != UiModels.Page.DIAGNOSTICS) {
                    diagnosticsReturnPage = page == UiModels.Page.SETTINGS
                        ? UiModels.Page.SETTINGS : UiModels.Page.HOME;
                    navigate(UiModels.Page.DIAGNOSTICS);
                }
            });
        final LinearLayout.LayoutParams dLp = (LinearLayout.LayoutParams) diagBtn.getLayoutParams();
        dLp.rightMargin = dp(8f);
        headerContainer.addView(diagBtn, dLp);

        headerContainer.addView(makeTopActionIconButton(
            R.drawable.ic_quiet_settings,
            page == UiModels.Page.SETTINGS || page == UiModels.Page.ABOUT,
            "系统设置", () -> {
                if (page != UiModels.Page.SETTINGS) {
                    navigate(UiModels.Page.SETTINGS);
                }
            }));
    }

    private View makeStatusBadge() {
        topStatusBadgeView = new LinearLayout(this);
        topStatusBadgeView.setOrientation(LinearLayout.HORIZONTAL);
        topStatusBadgeView.setGravity(Gravity.CENTER_VERTICAL);
        topStatusBadgeView.setPadding(dp(9f), dp(3.5f), dp(9f), dp(3.5f));

        topStatusDotView = new View(this);
        final LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(dp(6f), dp(6f));
        dotLp.rightMargin = dp(6f);
        topStatusBadgeView.addView(topStatusDotView, dotLp);

        topStatusTextView = new TextView(this);
        topStatusTextView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        topStatusTextView.setTypeface(Typeface.DEFAULT_BOLD);
        topStatusBadgeView.addView(topStatusTextView);
        return topStatusBadgeView;
    }

    private SettingsSection.Callbacks settingsCallbacks() {
        return new SettingsSection.Callbacks() {
            @Override
            public void onSelectCategory(UiModels.SettingsCategory category) {
                if (settingsCategory != category) {
                    settingsCategory = category;
                    if (settingsSection.selectSplitCategoryInPlace(
                            MainActivity.this, palette, settingsCategory, isPhone, showFps,
                            usbAutoLaunch, keyboardHaptics, clipboardSyncReceive, trackpadSpeed, trackpadScrollSpeed,
                            preferredResolution, customWidth, customHeight,
                            resolutionExpanded, refreshExpanded,
                            appVersionName, appVersionCode, appPackageName,
                            settingsCallbacks())) {
                        updateShellLiveValues();
                    } else {
                        lastStructureKey = "";
                        renderAll();
                    }
                }
            }

            @Override
            public void onToggleMobileCategory(String categoryName) {
                mobileExpandedCategory = categoryName.equals(mobileExpandedCategory) ? "" : categoryName;
                if (!settingsSection.selectCompactCategoryInPlace(
                        MainActivity.this, palette, mobileExpandedCategory)) {
                    lastStructureKey = "";
                    renderAll();
                }
            }

            @Override
            public void onToggleResolutionExpanded() {
                resolutionExpanded = !resolutionExpanded;
                settingsSection.setResolutionExpanded(resolutionExpanded);
            }

            @Override
            public void onToggleRefreshExpanded() {
                refreshExpanded = !refreshExpanded;
                settingsSection.setRefreshExpanded(refreshExpanded);
            }

            @Override
            public void onToggleShowFps(boolean enabled) {
                showFps = enabled;
                prefs.edit().putBoolean(KEY_SHOW_FPS, enabled).apply();
            }

            @Override
            public void onToggleKeyboardHaptics(boolean enabled) {
                keyboardHaptics = enabled;
                prefs.edit().putBoolean(KEY_KEYBOARD_HAPTICS, enabled).apply();
                updateKeyboardViewState();
            }

            @Override
            public void onSelectTrackpadSpeed(float speed) {
                selectTrackpadSpeed(speed);
            }

            @Override
            public void onSelectTrackpadScrollSpeed(float speed) {
                selectTrackpadScrollSpeed(speed);
            }

            @Override public void onSelectSafeArea(String mode) { selectSafeAreaMode(mode); }
            @Override public void onSelectDisplayOrientation(String mode) { selectDisplayOrientation(mode); }
            @Override public void onSelectCodec(String codec) { selectCodec(codec); }
            @Override public void onSelectStreamQuality(int preset) { selectStreamQuality(preset); }
            @Override public void onSelectMaxBitrateMbps(int mbps) { selectMaxBitrateMbps(mbps); }
            @Override public void onSelectColorProfile(int mode) { selectColorProfile(mode); }
            @Override public void onSelectDynamicRangeMode(int mode) { selectDynamicRangeMode(mode); }
            @Override public void onSelectResolution(String key) { selectResolution(key); }

            @Override
            public void onApplyCustomResolution(String rawWidth, String rawHeight) {
                applyCustomResolution(rawWidth, rawHeight);
            }

            @Override public void onSelectRefreshHz(int encodedHz) { selectRefreshHz(encodedHz); }
            @Override public void onReconnect() { triggerReconnect(); }

            @Override
            public void onOpenDiagnostics() {
                diagnosticsReturnPage = UiModels.Page.SETTINGS;
                navigate(UiModels.Page.DIAGNOSTICS);
            }

            @Override
            public void onOpenPressureCurve() {
                openSettingsPressureCurveModal();
            }

            @Override
            public void onToggleCanvasGesturesEnabled(boolean enabled) {
                setCanvasGesturesEnabled(enabled);
            }

            @Override
            public void onSelectCanvasGestureActivation(String mode) {
                setCanvasGestureActivation(mode);
            }

            @Override
            public void onTogglePenOnlyMode(boolean enabled) {
                setPenOnlyMode(enabled);
            }

            @Override
            public void onToggleClipboardSyncReceive(boolean enabled) {
                clipboardSyncReceive = enabled;
                prefs.edit().putBoolean(KEY_CLIPBOARD_SYNC_RECEIVE, enabled).apply();
            }

            @Override
            public void onToggleUsbAutoLaunch(boolean enabled) {
                usbAutoLaunch = enabled;
                prefs.edit().putBoolean(UsbAutoLaunchPolicy.PREF_KEY, enabled).apply();
                applyUsbAutoLaunchComponentState(enabled);
                showToast(enabled ? "已开启 USB 连接自动唤起应用" : "已关闭自动唤起，插线时需手动打开应用");
            }

            @Override
            public void onSelectDefaultConnectMode(String mode) {
                defaultConnectMode = DefaultConnectModePolicy.normalizePreference(mode);
                prefs.edit().putString(KEY_DEFAULT_CONNECT_MODE, defaultConnectMode).apply();
                updateShellLiveValues();
            }
        };
    }

    private void applyUsbAutoLaunchComponentState(boolean enabled) {
        try {
            final ComponentName alias = new ComponentName(
                this, UsbAutoLaunchPolicy.aliasClassName(getPackageName()));
            getPackageManager().setComponentEnabledSetting(
                alias,
                UsbAutoLaunchPolicy.componentEnabledState(enabled),
                PackageManager.DONT_KILL_APP);
        } catch (Exception ignored) {
        }
    }

    private void setCanvasGesturesEnabled(boolean enabled) {
        canvasGesturesEnabled = enabled;
        prefs.edit().putBoolean(CanvasGestureRecognizer.STORAGE_KEY_ENABLED, enabled).apply();
        syncDisplayGestureConfig();
        settingsSection.setCanvasGestureSettings(
            canvasGesturesEnabled, canvasGestureActivation, penOnlyMode);
        if (drawingTabletView != null) {
            drawingTabletView.setCanvasGesturesEnabled(enabled);
        }
    }

    private void setCanvasGestureActivation(String mode) {
        canvasGestureActivation = CanvasGestureRecognizer.normalizeActivationMode(mode);
        prefs.edit().putString(CanvasGestureRecognizer.STORAGE_KEY_ACTIVATION, canvasGestureActivation).apply();
        syncDisplayGestureConfig();
        settingsSection.setCanvasGestureSettings(
            canvasGesturesEnabled, canvasGestureActivation, penOnlyMode);
    }

    private void setPenOnlyMode(boolean enabled) {
        penOnlyMode = enabled;
        prefs.edit().putBoolean(CanvasGestureRecognizer.STORAGE_KEY_PEN_ONLY, enabled).apply();
        syncDisplayGestureConfig();
        settingsSection.setCanvasGestureSettings(
            canvasGesturesEnabled, canvasGestureActivation, penOnlyMode);
        updateDisplayHudState();
    }

    private boolean isDisplayMacHost() {
        if ("macos".equals(handshakeHostOs)) {
            return true;
        }
        if ("windows".equals(handshakeHostOs)) {
            return false;
        }
        return "macos".equals(activeHostIdentity().os);
    }

    private void syncDisplayGestureConfig() {
        displayGestureRecognizer.setConfig(
            canvasGesturesEnabled, canvasGestureActivation, isDisplayMacHost(), penOnlyMode);
        if (!canvasGesturesEnabled && !penOnlyMode && !displayGestureRecognizer.isIdle()) {
            displayGestureRecognizer.reset(true, displayGestureListener);
        }
    }

    private void initDisplayGestureToastPill() {
        if (displayHudContainer == null || displayGestureToastPill != null) return;
        displayGestureToastPill = new LinearLayout(this);
        displayGestureToastPill.setOrientation(LinearLayout.HORIZONTAL);
        displayGestureToastPill.setGravity(Gravity.CENTER_VERTICAL);
        displayGestureToastPill.setPadding(dp(13f), dp(8f), dp(14f), dp(8f));
        displayGestureToastPill.setBackground(StudioDrawables.card(
            this, 0xE6161C28, 0x2EFFFFFF, 14f, 0.8f));
        displayGestureToastPill.setElevation(dp(6f));
        displayGestureToastPill.setClickable(false);
        displayGestureToastPill.setFocusable(false);
        final View dot = new View(this);
        dot.setBackground(StudioDrawables.circleDot(0xFF60A5FA));
        final LinearLayout.LayoutParams dLp = new LinearLayout.LayoutParams(dp(6f), dp(6f));
        dLp.rightMargin = dp(7f);
        displayGestureToastPill.addView(dot, dLp);
        displayGestureToastTextView = new TextView(this);
        displayGestureToastTextView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        displayGestureToastTextView.setTypeface(Typeface.DEFAULT_BOLD);
        displayGestureToastTextView.setTextColor(0xFFF3F6FB);
        displayGestureToastTextView.setMaxLines(1);
        displayGestureToastPill.addView(displayGestureToastTextView);
        displayGestureToastPill.setVisibility(View.GONE);
        final FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.gravity = Gravity.TOP | Gravity.CENTER_HORIZONTAL;
        lp.topMargin = dp(56f);
        displayHudContainer.addView(displayGestureToastPill, lp);
    }

    private void updateDisplayGestureToastMargin(DeviceLayout.DisplayViewport vp) {
        if (displayGestureToastPill == null || vp == null) return;
        final FrameLayout.LayoutParams lp =
            (FrameLayout.LayoutParams) displayGestureToastPill.getLayoutParams();
        final int targetTop = Math.max(dp(10f), vp.safeTopPx + dp(8f)) + dp(46f);
        if (lp != null && lp.topMargin != targetTop) {
            lp.topMargin = targetTop;
            displayGestureToastPill.setLayoutParams(lp);
        }
    }

    private void hideDisplayGestureToastImmediate() {
        if (displayGestureToastHideTask != null) {
            handler.removeCallbacks(displayGestureToastHideTask);
            displayGestureToastHideTask = null;
        }
        if (displayGestureToastPill != null) {
            displayGestureToastPill.animate().cancel();
            displayGestureToastPill.setVisibility(View.GONE);
        }
    }

    private void showDisplayGestureToast(String text) {
        showDisplayGestureToast(text, 820L);
    }

    private void showDisplayGestureToast(String text, long durationMs) {
        if (displayGestureToastPill == null || text == null || text.isEmpty()) return;
        if (displayGestureToastHideTask != null) {
            handler.removeCallbacks(displayGestureToastHideTask);
            displayGestureToastHideTask = null;
        }
        UiModels.setTextIfChanged(displayGestureToastTextView, text);
        updateDisplayGestureToastMargin(currentDisplayViewport());
        displayGestureToastPill.animate().cancel();
        displayGestureToastPill.setVisibility(View.VISIBLE);
        if (UiModels.areAnimationsEnabled(this)) {
            displayGestureToastPill.setAlpha(0f);
            displayGestureToastPill.setTranslationY(-dp(4f));
            displayGestureToastPill.animate()
                .alpha(1f)
                .translationY(0f)
                .setDuration(180L)
                .setInterpolator(UiModels.UI_SPRING_INTERPOLATOR)
                .start();
        } else {
            displayGestureToastPill.setAlpha(1f);
            displayGestureToastPill.setTranslationY(0f);
        }
        displayGestureToastHideTask = () -> {
            displayGestureToastHideTask = null;
            if (displayGestureToastPill == null) return;
            if (UiModels.areAnimationsEnabled(this)) {
                displayGestureToastPill.animate()
                    .alpha(0f)
                    .translationY(-dp(3f))
                    .setDuration(180L)
                    .withEndAction(() -> displayGestureToastPill.setVisibility(View.GONE))
                    .start();
            } else {
                displayGestureToastPill.setVisibility(View.GONE);
            }
        };
        handler.postDelayed(displayGestureToastHideTask, durationMs);
    }

    private void showClipboardToast(String msg) {
        if (isFinishing() || isDestroyed()) {
            return;
        }
        if (page == UiModels.Page.DISPLAY) {
            showDisplayGestureToast(msg, 1500L);
            return;
        }
        showToast(msg);
    }

    private void handleRemoteClipboardText(String text, byte[] utf8Bytes) {
        if (isFinishing() || isDestroyed() || !clipboardSyncReceive
                || link.state != AccessoryLink.State.CONNECTED) {
            return;
        }
        if (text == null || text.isEmpty() || !ClipboardSyncHelper.isWithinLimit(utf8Bytes)) {
            return;
        }
        final long nowMs = System.currentTimeMillis();
        if (clipboardEchoGuard.shouldSuppressRemoteReceive(utf8Bytes, nowMs)) {
            return;
        }
        clipboardEchoGuard.recordRemoteReceived(utf8Bytes, nowMs);
        try {
            final ClipboardManager clipboard =
                (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
            if (clipboard != null) {
                clipboard.setPrimaryClip(ClipData.newPlainText("DeskMate", text));
                showClipboardToast("已同步电脑剪贴板");
            }
        } catch (Exception ignored) {
        }
    }

    private void sendLocalClipboardToHost() {
        if (link.state != AccessoryLink.State.CONNECTED || isDisconnected()
                || !hostSupportsClipboardSync || nativeHandle == 0L) {
            showClipboardToast("当前电脑端暂不支持剪贴板同步");
            return;
        }
        try {
            final ClipboardManager clipboard =
                (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
            if (clipboard == null || !clipboard.hasPrimaryClip()) {
                showClipboardToast("剪贴板暂无纯文本");
                return;
            }
            final ClipData clip = clipboard.getPrimaryClip();
            if (clip == null || clip.getItemCount() <= 0) {
                showClipboardToast("剪贴板暂无纯文本");
                return;
            }
            final CharSequence coerced = clip.getItemAt(0).coerceToText(this);
            final String text = coerced != null ? coerced.toString() : "";
            final ClipboardSyncHelper.PreparedSend prepared =
                clipboardEchoGuard.prepareLocalSend(text, System.currentTimeMillis());
            if (prepared.status == ClipboardSyncHelper.SendCheck.EMPTY) {
                showClipboardToast("剪贴板暂无纯文本");
                return;
            }
            if (prepared.status == ClipboardSyncHelper.SendCheck.TOO_LARGE) {
                showClipboardToast("剪贴板文本超过 64 KB，已跳过同步");
                return;
            }
            if (prepared.status == ClipboardSyncHelper.SendCheck.ECHO_SUPPRESSED) {
                showClipboardToast("已是最新同步内容");
                return;
            }
            final int sendStatus = NativeBridge.sendClipboardUtf8(nativeHandle, prepared.utf8Bytes);
            if (sendStatus == ClipboardSyncHelper.STATUS_QUEUED) {
                showClipboardToast("已发送剪贴板到电脑");
            } else if (sendStatus == ClipboardSyncHelper.STATUS_TOO_LARGE) {
                showClipboardToast("剪贴板文本超过 64 KB，已跳过同步");
            } else if (sendStatus == ClipboardSyncHelper.STATUS_EMPTY) {
                showClipboardToast("剪贴板暂无纯文本");
            } else if (sendStatus == ClipboardSyncHelper.STATUS_NOT_NEGOTIATED) {
                showClipboardToast("当前电脑端暂不支持剪贴板同步");
            } else {
                showClipboardToast("发送剪贴板失败");
            }
        } catch (Exception ignored) {
            showClipboardToast("读取剪贴板失败");
        }
    }

    private void sendDisplayShortcutSpec(CanvasGestureRecognizer.ShortcutSpec spec) {
        if (nativeHandle == 0L || spec == null || spec.hidUsage == 0) return;
        final int[] modUsages = new int[4];
        final int[] modBits = new int[4];
        int count = 0;
        if ((spec.modMask & TabletExpressKeys.HID_MOD_CTRL) != 0) {
            modUsages[count] = TabletExpressKeys.HID_KEY_LCTRL;
            modBits[count++] = TabletExpressKeys.HID_MOD_CTRL;
        }
        if ((spec.modMask & TabletExpressKeys.HID_MOD_ALT) != 0) {
            modUsages[count] = TabletExpressKeys.HID_KEY_LALT;
            modBits[count++] = TabletExpressKeys.HID_MOD_ALT;
        }
        if ((spec.modMask & TabletExpressKeys.HID_MOD_SHIFT) != 0) {
            modUsages[count] = TabletExpressKeys.HID_KEY_LSHIFT;
            modBits[count++] = TabletExpressKeys.HID_MOD_SHIFT;
        }
        if ((spec.modMask & TabletExpressKeys.HID_MOD_META) != 0) {
            modUsages[count] = TabletExpressKeys.HID_KEY_LMETA;
            modBits[count++] = TabletExpressKeys.HID_MOD_META;
        }
        int runningMask = 0;
        for (int i = 0; i < count; i++) {
            runningMask |= modBits[i];
            NativeBridge.sendInput(nativeHandle, TabletExpressKeys.KEY_KIND, 0,
                runningMask | TabletExpressKeys.HID_FLAG_KEY_DOWN, 0f, 0f, 0f, 0f, modUsages[i]);
        }
        NativeBridge.sendInput(nativeHandle, TabletExpressKeys.KEY_KIND, 0,
            runningMask | TabletExpressKeys.HID_FLAG_KEY_DOWN, 0f, 0f, 0f, 0f, spec.hidUsage);
        NativeBridge.sendInput(nativeHandle, TabletExpressKeys.KEY_KIND, 0,
            runningMask, 0f, 0f, 0f, 0f, spec.hidUsage);
        for (int i = count - 1; i >= 0; i--) {
            runningMask &= ~modBits[i];
            NativeBridge.sendInput(nativeHandle, TabletExpressKeys.KEY_KIND, 0,
                runningMask, 0f, 0f, 0f, 0f, modUsages[i]);
        }
    }

    private final CanvasGestureRecognizer.Listener displayGestureListener =
        new CanvasGestureRecognizer.Listener() {
            @Override
            public void onTriggerShortcut(CanvasGestureRecognizer.ShortcutSpec spec) {
                sendDisplayShortcutSpec(spec);
                showDisplayGestureToast(spec.toastText);
            }

            @Override
            public void onTrackpadFrame(List<CanvasGestureRecognizer.TrackpadOutputEvent> events) {
            }

            @Override
            public void onTrackpadCancel() {
            }

            @Override
            public void onDisplayTouchFrame(boolean cancel, List<CanvasGestureRecognizer.DisplayOutputPoint> points) {
                if (nativeHandle == 0L) return;
                final long nowMs = SystemClock.uptimeMillis();
                if (!cancel && points != null && points.size() == 2
                        && hostSupportsCanvasNativeTouch
                        && displayGestureRecognizer.isDisplayShortcutGateOpen(nowMs)) {
                    displayCanvasTouchActive = true;
                } else if (!cancel && points != null && points.size() >= 3) {
                    displayCanvasTouchActive = false;
                }
                final boolean sendCanvasTouch =
                    hostSupportsCanvasNativeTouch && displayCanvasTouchActive;
                if (cancel || points == null) {
                    hadActiveFingerContacts = false;
                    displayCanvasTouchActive = false;
                    NativeBridge.touchFrameWithOptions(
                        nativeHandle, true, sendCanvasTouch, 0, null, null, null);
                    return;
                }
                final float density = Math.max(1f, getResources().getDisplayMetrics().density);
                final int count = points.size();
                ensureCapacity(count);
                for (int i = 0; i < count; i++) {
                    final CanvasGestureRecognizer.DisplayOutputPoint pt = points.get(i);
                    pointerIds[i] = pt.id;
                    pointerXs[i] = pt.xDp * density;
                    pointerYs[i] = pt.yDp * density;
                }
                hadActiveFingerContacts = count > 0;
                NativeBridge.touchFrameWithOptions(
                    nativeHandle, false, sendCanvasTouch, count, pointerIds, pointerXs, pointerYs);
                if (count == 0) {
                    displayCanvasTouchActive = false;
                }
            }
        };

    private void applyPressureCurveConfig(PressureCurve.Config next) {
        pressureCurveConfig = PressureCurve.cloneConfig(next);
        prefs.edit().putString(
            PressureCurve.STORAGE_KEY_CONFIG,
            PressureCurve.serializeConfig(pressureCurveConfig)).apply();
        displayPenInputRouter.setPressureCurveConfig(pressureCurveConfig);
        settingsSection.setPressureCurveConfig(pressureCurveConfig);
        if (drawingTabletView != null) {
            drawingTabletView.setPressureCurveConfig(pressureCurveConfig);
        }
    }

    private void openSettingsPressureCurveModal() {
        if (settingsPressureCurveModal == null && rootView instanceof ViewGroup) {
            settingsPressureCurveModal = new PressureCurveModal(this, new PressureCurveModal.Callbacks() {
                @Override
                public void onChangeConfig(PressureCurve.Config next) {
                    applyPressureCurveConfig(next);
                }

                @Override
                public void onClose() {
                    if (settingsPressureCurveModal != null) {
                        settingsPressureCurveModal.setVisibility(View.GONE);
                    }
                }
            });
            settingsPressureCurveModal.setVisibility(View.GONE);
            ((ViewGroup) rootView).addView(
                settingsPressureCurveModal,
                new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.MATCH_PARENT));
        }
        if (settingsPressureCurveModal != null) {
            settingsPressureCurveModal.open(pressureCurveConfig);
        }
    }

    private boolean hasPendingReconnectChange() {
        return link.state == AccessoryLink.State.CONNECTED && (
            codecChangedWhileConnected
                || refreshChangedWhileConnected
                || resolutionChangedWhileConnected
                || safeAreaChangedWhileConnected
                || orientationChangedWhileConnected);
    }

    private void buildScrollBody() {
        contentContainer.removeAllViews();
        settingsSplitContainer.removeAllViews();
        if (page == UiModels.Page.SETTINGS && !compactLayout) {
            scrollView.setVisibility(View.GONE);
            settingsSplitContainer.setVisibility(View.VISIBLE);
            settingsSection.buildSplit(
                this, palette, settingsSplitContainer, settingsCategory, isPhone, showFps,
                usbAutoLaunch, keyboardHaptics, clipboardSyncReceive, trackpadSpeed, trackpadScrollSpeed,
                preferredResolution, customWidth, customHeight,
                resolutionExpanded, refreshExpanded, hasPendingReconnectChange(),
                appVersionName, appVersionCode, appPackageName, settingsCallbacks());
            return;
        }
        settingsSplitContainer.setVisibility(View.GONE);
        scrollView.setVisibility(View.VISIBLE);
        contentContainer.setGravity(Gravity.TOP | Gravity.CENTER_HORIZONTAL);

        if (page == UiModels.Page.HOME) {
            final UiModels.ResolvedUsbHostIdentity host = activeHostIdentity();
            final AccessoryLink.State effState = effectiveLinkState();
            homeSection.build(
                this, palette, contentContainer, compactLayout, isPhone,
                effState, frameReady, isDisconnected(), isPeerDisconnected(), isUserDisconnected(),
                host.name, host.os, activeTransportTag(), hostSupportsClipboardSync,
                micActive, micMuted,
                UiModels.buildWorkModesForState(
                    effState, frameReady, isDisconnected(), isPhone,
                    hostSupportsMirrorDisplay, hostSupportsStylusPen),
                visibleRecentHosts(),
                mergedLanHosts,
                lanScanning,
                lanFecMode,
                lanStatusNotice,
                new HomeSection.Callbacks() {
                    @Override public void onDisconnect() { handleDisconnectUsb(); }
                    @Override public void onRetryUsb() { accessoryLink.retry(); }
                    @Override public void onReconnect() { triggerReconnect(); }
                    @Override public void onSelectWorkMode(UiModels.WorkModeItem mode) { handleSelectWorkMode(mode); }

                    @Override
                    public void onSelectRecentHost(UiModels.HostDeviceItem item) {
                        showToast(item.name + " 当前离线，请通过 USB 或局域网连接电脑");
                    }

                    @Override
                    public void onRemoveRecentHost(UiModels.HostDeviceItem item) {
                        handleRemoveRecentHost(item);
                    }

                    @Override
                    public void onToggleGuide() {
                        homeSection.toggleGuide();
                    }

                    @Override
                    public void onSendClipboard() {
                        sendLocalClipboardToHost();
                    }

                    @Override
                    public void onToggleMicMute() {
                        toggleMicLocalMute();
                    }

                    @Override
                    public void onRefreshLanHosts() {
                        refreshLanHosts();
                    }

                    @Override
                    public void onSelectLanHost(LanClientPolicy.LanHostEntry entry) {
                        handleSelectLanHost(entry);
                    }

                    @Override
                    public void onForgetLanHost(LanClientPolicy.LanHostEntry entry) {
                        handleForgetLanHost(entry);
                    }

                    @Override
                    public void onOpenLanManualDialog() {
                        showLanManualDialog();
                    }

                    @Override
                    public void onOpenLanQrUriDialog() {
                        showLanQrUriDialog();
                    }

                    @Override
                    public void onCycleLanFecMode() {
                        cycleLanFecMode();
                    }
                });
        } else if (page == UiModels.Page.SETTINGS) {
            settingsSection.buildCompact(
                this, palette, contentContainer, mobileExpandedCategory, isPhone, showFps,
                usbAutoLaunch, keyboardHaptics, clipboardSyncReceive, trackpadSpeed, trackpadScrollSpeed,
                preferredResolution, customWidth, customHeight,
                resolutionExpanded, refreshExpanded, hasPendingReconnectChange(),
                appVersionName, appVersionCode, appPackageName, settingsCallbacks());
        } else if (page == UiModels.Page.ABOUT) {
            AboutSection.buildStandalone(
                this, palette, contentContainer, compactLayout,
                appVersionName, appVersionCode, appPackageName);
        } else {
            diagnosticsSection.build(
                this, palette, contentContainer, compactLayout,
                new DiagnosticsSection.Callbacks() {
                    @Override public void onReconnectUsb() { triggerReconnect(); }
                    @Override public void onCopySummary() { copyDiagnosticSummary(); }
                    @Override public void onBackSettings() { navigate(UiModels.Page.SETTINGS); }
                    @Override public void onBackHome() { navigate(UiModels.Page.HOME); }
                });
        }
    }

    private void updateShellLiveValues() {
        final int dotColor = statusAccentColor();
        if (topStatusDotView != null) {
            topStatusDotView.setBackground(StudioDrawables.circleDot(dotColor));
        }
        if (topStatusBadgeView != null && topStatusTextView != null) {
            final String badgeKey = palette.dark + "|" + shortStatusLabel() + "|" + link.state.name()
                + "|" + frameReady + "|" + isDisconnected() + "|" + isCalmDisconnect();
            UiModels.setTextIfChanged(topStatusTextView, shortStatusLabel());
            if (!badgeKey.equals(lastBadgeStateKey)) {
                lastBadgeStateKey = badgeKey;
                final int fg;
                final int bg;
                if (frameReady) {
                    fg = palette.accent; bg = palette.accentSoft;
                } else if (isDisconnected()) {
                    fg = isCalmDisconnect() ? palette.inkSecondary : palette.warning;
                    bg = isCalmDisconnect() ? palette.subtle : palette.warningSoft;
                } else if (link.state == AccessoryLink.State.CONNECTED) {
                    fg = palette.positive; bg = palette.positiveSoft;
                } else if (link.state == AccessoryLink.State.AUTHORIZING) {
                    fg = palette.warning; bg = palette.warningSoft;
                } else if (link.state == AccessoryLink.State.ERROR) {
                    fg = palette.danger; bg = palette.dangerSoft;
                } else {
                    fg = palette.inkSecondary; bg = palette.subtle;
                }
                topStatusTextView.setTextColor(fg);
                topStatusBadgeView.setBackground(StudioDrawables.pill(this, bg, Color.TRANSPARENT, 0f));
            }
        }

        final WiredLinkSchematicView schematic = diagnosticsSection.getSchematicView();
        if (schematic != null) {
            schematic.updateState(
                link.state == AccessoryLink.State.CONNECTED, frameReady,
                isDisconnected(), isCalmDisconnect(), fps, activeCodec, activeResolution,
                true, isPhone);
        }

        homeSection.updateLiveValues(
            compactLayout, effectiveLinkState(), frameReady, isDisconnected(), statusTitle(), statusDetail(),
            activeHostIdentity().os, activeCodec, activeResolution,
            preferredCodec, fps, bitrateMbps);

        settingsSection.setPendingReconnect(hasPendingReconnectChange());
        final boolean sessionConnected = link.state == AccessoryLink.State.CONNECTED
            && engine != null && ("streaming".equals(engine.session)
                || "paused".equals(engine.session)
                || "reconfiguring".equals(engine.session)
                || "awaiting_first_idr".equals(engine.session));
        settingsSection.updateLiveValues(
            this, palette, activeCodec, activeResolution,
            safeAreaMode, displayOrientation, preferredCodec,
            streamQualityPreset, maxBitrateMbps,
            colorProfileMode, activeColorProfile, hostSupportsColorProfile,
            dynamicRangeMode, activeDynamicRange, activePixelFormat,
            clientSupportsHevcMain10, clientSupportsHdr10Display,
            hostSupportsHdr10, hdrFallback8Bit, sessionConnected,
            preferredResolution,
            customWidth, customHeight, customResolutionError, preferredRefreshHz,
            trackpadSpeed, trackpadScrollSpeed,
            defaultConnectMode, lastWorkMode);

        diagnosticsSection.updateFault(this, palette, currentFaultAttribution());
        diagnosticsSection.updateValues(diagnosticValues());
    }

    private String[] diagnosticValues() {
        final String rttLabel = linkRttMs >= 0.0
            ? String.format(Locale.US, "%.1f ms", linkRttMs) : "--";
        final String decodeLabel = decodeAvgMs >= 0.0
            ? String.format(Locale.US, "%.2f ms", decodeAvgMs) : "--";
        final String resTarget = UiModels.resolutionDisplayName(
            preferredResolution, customWidth, customHeight);
        final UiModels.ResolvedUsbHostIdentity host = activeHostIdentity();
        final boolean hasHost = link.state == AccessoryLink.State.CONNECTED
            || isDisconnected() || link.state == AccessoryLink.State.ERROR;
        final String hostRow = hasHost
            ? (host.name + " · " + UiModels.hostOsDisplayName(host.os) + " (" + host.id + ")")
            : "尚未连接";
        final String defaultModeLabel = DefaultConnectModePolicy.diagnosticPreferenceLabel(defaultConnectMode);
        final String lastWorkModeLabel = DefaultConnectModePolicy.diagnosticLastWorkModeLabel(lastWorkMode);
        if (engine == null) {
            return new String[] {
                statusTitle(), link.message, hostRow, "尚未建立",
                "扩展副屏", defaultModeLabel, lastWorkModeLabel, "尚未建立", KeyboardLayout.trackpadBackendLabel(trackpadBackend),
                "未协商（偏好：" + UiModels.codecDisplayName(preferredCodec) + "）",
                "未协商（目标：" + resTarget + " · " + UiModels.refreshDisplayName(preferredRefreshHz) + "）",
                "Rx 0 / Rd 0 FPS · 0.0 Mbps · 丢帧 0.00%",
                "USB RTT -- · 解码 --",
                "pushMax 0.00ms · out 0.00/0.00/0.00ms",
                "收 0 · 交 0 · 渲 0 · 丢 0 · 错 0",
                "已发送 0 · 丢弃 0", "无", "暂无会话数据"
            };
        }
        final long totalDrop = engine.framesDropped + engine.decoderDropped;
        final String spec = !engine.resolution.isEmpty()
            ? engine.resolution
            : (!engine.profile.isEmpty() ? engine.profile : "未协商");
        final String targetLabel = !engine.preferredRefreshLabel.isEmpty()
            ? engine.preferredRefreshLabel
            : UiModels.refreshDisplayName(preferredRefreshHz);
        final String dispResPart = (engine.displayResolution != null && !engine.displayResolution.isEmpty())
            ? (engine.displayResolution + "@") : "";
        return new String[] {
            statusTitle(),
            link.message,
            hostRow,
            engine.session,
            engine.workMode == 4 ? "数位板"
                : (engine.workMode == 3 ? "镜像主屏"
                    : (engine.workMode == 2 ? "键盘与触控板" : "扩展副屏")),
            defaultModeLabel,
            lastWorkModeLabel,
            String.format(Locale.US, "0x%04X · 镜像=%s · 画质=%s · 压感笔=%s · 画布触控=%s · 色彩=%s · HDR10=%s · 剪贴板=%s · 麦克风=%s",
                engine.inputCapabilities,
                engine.hostSupportsMirrorDisplay ? "支持" : "否",
                engine.hostSupportsStreamQuality ? "支持" : "否",
                engine.hostSupportsStylusPen ? "支持" : "否",
                engine.hostSupportsCanvasNativeTouch ? "支持" : "否",
                engine.hostSupportsColorProfile ? "支持" : "否",
                engine.hostSupportsHdr10 ? "支持" : "否",
                engine.hostSupportsClipboardSync ? "支持" : "否",
                engine.hostSupportsMicUplink ? (micActive ? (micMuted ? "已静音" : "收音中") : "支持") : "否"),
            KeyboardLayout.trackpadBackendLabel(engine.trackpadBackend),
            (!engine.codec.isEmpty()
                ? HdrDisplayPolicy.formatCodecWithBitDepth(engine.codec, activePixelFormat, activeDynamicRange)
                : "未协商")
                + "（偏好：" + UiModels.codecDisplayName(engine.preferredCodec)
                + " · " + UiModels.streamQualityDisplayName(streamQualityPreset)
                + " / " + UiModels.maxBitrateDisplayName(maxBitrateMbps)
                + " / " + UiModels.colorProfileDisplayName(activeColorProfile)
                + " / " + HdrDisplayPolicy.dynamicRangeDisplayName(activeDynamicRange)
                + (hdrFallback8Bit ? " [已回退8-bit]" : "") + "）",
            spec + "（目标：" + resTarget + " · " + targetLabel
                + " / 屏幕 " + dispResPart + engine.displayRefreshHz + "Hz）",
            "Rx " + rxFps + " / Rd " + fps + " FPS · "
                + String.format(Locale.US, "%.1f", bitrateMbps) + " Mbps · 丢帧 "
                + String.format(Locale.US, "%.2f%%", dropRatePct),
            (lanSessionActive && link.state != AccessoryLink.State.CONNECTED
                ? (LanClientPolicy.formatTransportLabel(activeTransportTag())
                    + " RTT " + (engine.lanRttMs >= 0.0
                        ? String.format(Locale.US, "%.1f ms", engine.lanRttMs) : rttLabel)
                    + " · 丢包 " + String.format(Locale.US, "%.2f%%", engine.lanLossPct)
                    + " · FEC恢复 " + engine.lanFecRecovered
                    + " · 解码 " + decodeLabel)
                : ("USB RTT " + rttLabel + " · 解码 " + decodeLabel)),
            String.format(Locale.US, "pushMax %.2fms · out %.2f/%.2f/%.2fms (%d帧)",
                engine.decoderPushMaxGapMs, engine.decoderOutMinGapMs,
                engine.decoderOutAvgGapMs, engine.decoderOutMaxGapMs,
                engine.decoderFrames5s),
            "收 " + engine.framesReceived + " · 交 " + engine.decoderSubmitted
                + " · 渲 " + engine.decoderRendered + " · 丢 " + totalDrop
                + " · 错 " + engine.decoderErrors,
            "已发送 " + engine.inputSent + " · 丢弃 " + engine.inputRejected,
            !engine.failure.isEmpty() ? engine.failure : "无",
            !engine.error.isEmpty() ? engine.error : "无"
        };
    }

    private boolean isDisconnected() {
        if (frameReady) return false;
        if (link.state == AccessoryLink.State.DISCONNECTED) return true;
        if (link.state != AccessoryLink.State.CONNECTED || engine == null) return false;
        return "disconnected".equals(engine.session)
            || "stopped".equals(engine.session)
            || "failed".equals(engine.session);
    }

    private boolean isUserDisconnected() {
        return isDisconnected() && link.state == AccessoryLink.State.DISCONNECTED
            && "user_disconnected".equals(link.message);
    }

    private boolean isPeerDisconnected() {
        if (!isDisconnected()) return false;
        if (link.state == AccessoryLink.State.DISCONNECTED && "peer_disconnected".equals(link.message)) {
            return true;
        }
        return engine != null && "peer_disconnected".equals(engine.failure);
    }

    private boolean isCalmDisconnect() {
        return isPeerDisconnected() || isUserDisconnected();
    }

    private String shortStatusLabel() {
        if (frameReady) return "推流中";
        if (isDisconnected()) return isCalmDisconnect() ? "已断开" : "连接中断";
        if (link.state == AccessoryLink.State.CONNECTED) return "协商中";
        if (link.state == AccessoryLink.State.AUTHORIZING) return "待授权";
        if (link.state == AccessoryLink.State.ERROR) return "异常";
        return "待机";
    }

    private ConnectionDiagnostics.Signals buildDiagnosticSignals() {
        final ConnectionDiagnostics.Signals s = new ConnectionDiagnostics.Signals();
        final long nowMs = System.currentTimeMillis();
        final UiModels.ResolvedUsbHostIdentity host = activeHostIdentity();
        final boolean hasHost = link.state == AccessoryLink.State.CONNECTED
            || isDisconnected() || link.state == AccessoryLink.State.ERROR;
        s.linkState = link.state.name().toLowerCase(Locale.ROOT);
        s.linkMessage = link.message != null ? link.message : "";
        s.frameReady = frameReady;
        s.disconnected = isDisconnected();
        s.peerDisconnected = isPeerDisconnected();
        s.userDisconnected = isUserDisconnected();
        s.sessionStage = engine != null ? engine.session : "";
        s.engineFailure = engine != null ? engine.failure : "";
        s.engineError = engine != null ? engine.error : "";
        s.authorizingElapsedMs = (link.state == AccessoryLink.State.AUTHORIZING && linkAuthorizingSinceMs > 0L)
            ? Math.max(0L, nowMs - linkAuthorizingSinceMs) : 0L;
        s.waitingElapsedMs = (link.state == AccessoryLink.State.SEARCHING && linkSearchingSinceMs > 0L)
            ? Math.max(0L, nowMs - linkSearchingSinceMs) : 0L;
        s.isPhone = isPhone;
        s.hostLabel = hasHost
            ? (host.name + " · " + UiModels.hostOsDisplayName(host.os) + " (" + host.id + ")")
            : "尚未连接";
        s.activeCodec = activeCodec;
        s.activeResolution = activeResolution;
        s.fps = fps;
        s.bitrateMbps = bitrateMbps;
        s.linkRttMs = linkRttMs;
        s.decodeAvgMs = decodeAvgMs;
        s.defaultConnectMode = defaultConnectMode;
        s.lastWorkMode = lastWorkMode;
        s.appVersionName = appVersionName;
        s.deviceModel = Build.MODEL != null ? Build.MODEL : "Android";
        return s;
    }

    private ConnectionDiagnostics.Attribution currentFaultAttribution() {
        return ConnectionDiagnostics.classify(buildDiagnosticSignals());
    }

    private void copyDiagnosticSummary() {
        final ConnectionDiagnostics.Signals signals = buildDiagnosticSignals();
        final ConnectionDiagnostics.Attribution fault = ConnectionDiagnostics.classify(signals);
        final String summary = ConnectionDiagnostics.buildDiagnosticSummary(signals, fault);
        final ClipboardManager clipboard =
            (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        if (clipboard != null) {
            clipboard.setPrimaryClip(ClipData.newPlainText("DeskMate Diagnostics", summary));
            showToast("已复制诊断摘要");
        } else {
            showToast("复制诊断摘要失败");
        }
    }

    private String statusTitle() {
        final ConnectionDiagnostics.Attribution fault = currentFaultAttribution();
        if (!fault.title.isEmpty()) {
            return fault.title;
        }
        if (link.state == AccessoryLink.State.CONNECTED) {
            return frameReady ? "扩展桌面已就绪" : "正在准备画面";
        }
        return "连接数据线即可扩展";
    }

    private String statusDetail() {
        final ConnectionDiagnostics.Attribution fault = currentFaultAttribution();
        if (!fault.detail.isEmpty()) {
            return fault.detail;
        }
        if (link.state == AccessoryLink.State.CONNECTED) {
            if (frameReady) {
                return "已建立低延迟有线扩展桌面，可随时进入全屏画面与反向触控。";
            }
            return "USB 已连接，正在协商编码格式与虚拟显示器首帧画面。";
        }
        return isPhone
            ? "连接电脑后将自动匹配手机比例创建虚拟扩展屏，支持横屏与竖屏副屏、低延迟画面与反向触控。"
            : "连接电脑后将自动匹配平板比例创建虚拟扩展屏，支持横屏与竖屏副屏、低延迟画面与反向触控。";
    }

    private int statusAccentColor() {
        if (frameReady) return palette.accent;
        if (isDisconnected()) return isCalmDisconnect() ? palette.inkMuted : palette.warning;
        if (link.state == AccessoryLink.State.CONNECTED) return palette.positive;
        if (link.state == AccessoryLink.State.AUTHORIZING) return palette.warning;
        if (link.state == AccessoryLink.State.ERROR) return palette.danger;
        return palette.inkMuted;
    }

    private int dp(float value) {
        return DeviceLayout.dp(this, value);
    }

    private void startSession() {
        if (started || pendingDescriptor == null || surface == null || !surface.isValid()) {
            return;
        }
        final int surfaceWidth = surfaceView.getWidth();
        final int surfaceHeight = surfaceView.getHeight();
        if (surfaceWidth <= 0 || surfaceHeight <= 0) {
            return;
        }
        final boolean targetPortrait = resolveEffectivePortrait();
        lastReportedPortrait = targetPortrait;
        final DeviceLayout.DisplayMetricsPx metrics =
            DeviceLayout.computeDisplayMetricsPx(
                this, lastWindowInsets, isPhone, safeAreaMode,
                Math.round(currentRefreshHz()), targetPortrait);
        NativeBridge.setPreferredCodec(nativeHandle, preferredCodec);
        NativeBridge.setStreamQuality(nativeHandle, streamQualityPreset, maxBitrateMbps);
        NativeBridge.setClientHdrCapabilities(
            nativeHandle, clientSupportsHevcMain10, clientSupportsHdr10Display, hevcHwCodecName);
        NativeBridge.setColorProfile(nativeHandle, colorProfileMode);
        NativeBridge.setDynamicRangeMode(nativeHandle, dynamicRangeMode);
        NativeBridge.setPreferredRefreshHz(nativeHandle, preferredRefreshHz);
        syncPreferredResolutionToNative();
        syncDisplayTrackpadTuning();
        NativeBridge.setDisplayMetrics(
            nativeHandle, metrics.widthPx, metrics.heightPx, metrics.refreshHz);
        started = NativeBridge.start(nativeHandle, pendingDescriptor.getFd(),
            surface, metrics.widthPx, metrics.heightPx, metrics.refreshHz);
        NativeBridge.setViewport(nativeHandle, surfaceWidth, surfaceHeight);
        if (!started) {
            link = new AccessoryLink.Snapshot(
                AccessoryLink.State.ERROR, "failed to start native client engine", -1);
            renderAll();
        } else {
            pendingDescriptor = null;
            if (page == UiModels.Page.KEYBOARD) {
                NativeBridge.setWorkMode(nativeHandle, 2);
                keyboardWorkModeLastSentAt = System.currentTimeMillis();
            } else if (page == UiModels.Page.DRAWING_TABLET) {
                markPendingWorkMode(4);
                NativeBridge.setWorkMode(nativeHandle, 4);
            }
        }
    }

    @SuppressWarnings("deprecation")
    private Display currentDisplay() {
        if (Build.VERSION.SDK_INT >= 30) return getDisplay();
        final WindowManager wm = (WindowManager) getSystemService(Context.WINDOW_SERVICE);
        return wm != null ? wm.getDefaultDisplay() : null;
    }

    @SuppressWarnings("deprecation")
    private float currentRefreshHz() {
        final Display display = currentDisplay();
        if (display == null) return 60.0f;
        float bestHz = display.getRefreshRate();
        final Display.Mode current = display.getMode();
        final Display.Mode[] modes = display.getSupportedModes();
        if (current != null && modes != null) {
            final int curW = current.getPhysicalWidth();
            final int curH = current.getPhysicalHeight();
            for (final Display.Mode mode : modes) {
                if (mode.getPhysicalWidth() == curW &&
                    mode.getPhysicalHeight() == curH &&
                    mode.getRefreshRate() > bestHz) {
                    bestHz = mode.getRefreshRate();
                }
            }
        }
        return bestHz > 0.0f ? bestHz : 60.0f;
    }

    private void applyWindowPreferredRefreshRate(float hz) {
        final float target = hz > 0.0f ? hz : 0.0f;
        if (Math.abs(target - lastPreferredRefreshHz) < 0.1f) return;
        lastPreferredRefreshHz = target;
        final WindowManager.LayoutParams params = getWindow().getAttributes();
        params.preferredRefreshRate = target;
        getWindow().setAttributes(params);
    }


    private void syncMicStateFromEngine(UiModels.EngineSnapshot snap) {
        if (snap == null) {
            return;
        }
        final boolean streaming = "streaming".equals(snap.session);
        final MicSessionGate.HostSyncResult res = micGate.onHostSnapshot(
            streaming, snap.micSessionGen, snap.micRequestGen,
            snap.micRequested, snap.micRemoteMuted, snap.micControlSeq);
        if (res.action == MicSessionGate.HostAction.STOP_AND_CLEAR) {
            pendingMicPermissionToken = null;
            if (micActive || micCapturer.isRunning()) {
                stopLocalMicCapture(false);
                updateDisplayHudState();
                lastStructureKey = "";
            } else if (nativeHandle != 0L) {
                NativeBridge.setMicCaptureGate(nativeHandle, false, 0L, 0L);
            }
        } else if (res.action == MicSessionGate.HostAction.REJECT_BACKGROUND_START) {
            pendingMicPermissionToken = null;
            if (micActive || micCapturer.isRunning()) {
                stopLocalMicCapture(true);
                updateDisplayHudState();
                lastStructureKey = "";
            } else if (nativeHandle != 0L) {
                NativeBridge.setMicCaptureGate(nativeHandle, false, 0L, 0L);
                NativeBridge.sendMicControl(nativeHandle, 5, 0x00, 48000, 1);
            }
        } else if (res.action == MicSessionGate.HostAction.UPDATE_MUTE) {
            micMuted = res.remoteMuted;
            micCapturer.setMuted(micMuted);
            micGate.setLocalMuted(micMuted);
            updateDisplayHudState();
        } else if (res.action == MicSessionGate.HostAction.START_OR_REQUEST_PERMISSION) {
            startLocalMicWithPermission(res.sessionGen, res.hostRequestGen, res.remoteMuted);
        }
        if (snap.audioActive && micActive && !micMuted && !micHeadphoneHintShown) {
            micHeadphoneHintShown = true;
            showToast("同时开启电脑音频与平板麦克风时，建议佩戴耳机以防回声");
        }
    }

    private void startLocalMicWithPermission(long sessionGen, long hostRequestGen, boolean initialMuted) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M &&
                checkSelfPermission(Manifest.permission.RECORD_AUDIO)
                    != PackageManager.PERMISSION_GRANTED) {
            final MicSessionGate.PermissionToken token = micGate.beginPermissionRequest();
            if (token != null) {
                pendingMicPermissionToken = token;
                requestPermissions(
                    new String[] { Manifest.permission.RECORD_AUDIO },
                    REQ_RECORD_AUDIO);
            }
            return;
        }
        startLocalMicNow(sessionGen, hostRequestGen, initialMuted);
    }

    private void startLocalMicNow(long sessionGen, long hostRequestGen, boolean initialMuted) {
        if (nativeHandle == 0L || link.state != AccessoryLink.State.CONNECTED) {
            return;
        }
        final UiModels.EngineSnapshot live = UiModels.parseEngine(NativeBridge.snapshot(nativeHandle));
        if (live == null
                || live.micSessionGen != sessionGen
                || live.micRequestGen != hostRequestGen
                || !micGate.canStartCaptureNow(
                    "streaming".equals(live.session), live.micSessionGen, live.micRequestGen, live.micRequested)) {
            return;
        }
        NativeBridge.setMicCaptureGate(nativeHandle, true, sessionGen, hostRequestGen);
        final boolean startedOk = micCapturer.start((pcm, len, sampleRate, channels) -> {
            final long handle = nativeHandle;
            final boolean accepted = handle != 0L
                && NativeBridge.sendUplinkMicPcm(handle, pcm, len, sampleRate, channels, 0x0001);
            if (!accepted) {
                handler.post(() -> {
                    if (micCapturer.isRunning() || micActive) {
                        stopLocalMicCapture(false);
                        updateDisplayHudState();
                        lastStructureKey = "";
                    }
                });
            }
        });
        if (!startedOk) {
            NativeBridge.setMicCaptureGate(nativeHandle, false, 0L, 0L);
            micGate.onCaptureStopped();
            NativeBridge.sendMicControl(nativeHandle, 5, 0x04, 48000, 1);
            showToast("麦克风启动失败，请检查系统录音权限");
            return;
        }
        final UiModels.EngineSnapshot after = UiModels.parseEngine(NativeBridge.snapshot(nativeHandle));
        if (after == null
                || after.micSessionGen != sessionGen
                || after.micRequestGen != hostRequestGen
                || !micGate.canStartCaptureNow(
                    "streaming".equals(after.session), after.micSessionGen, after.micRequestGen, after.micRequested)) {
            stopLocalMicCapture(false);
            updateDisplayHudState();
            return;
        }
        micActive = true;
        micMuted = initialMuted;
        micCapturer.setMuted(micMuted);
        micGate.onCaptureStarted(sessionGen, hostRequestGen, initialMuted);
        final int flags = 0x01 | (micCapturer.isAecNsEnabled() ? 0x02 : 0x00);
        NativeBridge.sendMicControl(nativeHandle, 5, flags, 48000, 1);
        updateDisplayHudState();
        lastStructureKey = "";
    }

    private void stopLocalMicCapture(boolean notifyHostStopped) {
        micCapturer.stop();
        micActive = false;
        micMuted = false;
        micGate.onCaptureStopped();
        if (nativeHandle != 0L) {
            NativeBridge.setMicCaptureGate(nativeHandle, false, 0L, 0L);
            if (notifyHostStopped) {
                NativeBridge.sendMicControl(nativeHandle, 5, 0x00, 48000, 1);
            }
        }
    }

    private void toggleMicLocalMute() {
        if (!micActive || nativeHandle == 0L) {
            return;
        }
        micMuted = !micMuted;
        micCapturer.setMuted(micMuted);
        micGate.setLocalMuted(micMuted);
        NativeBridge.sendMicControl(nativeHandle, micMuted ? 3 : 4, 0x01, 48000, 1);
        updateDisplayHudState();
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQ_RECORD_AUDIO) {
            final MicSessionGate.PermissionToken token = pendingMicPermissionToken;
            pendingMicPermissionToken = null;
            final boolean granted = grantResults != null && grantResults.length > 0
                && grantResults[0] == PackageManager.PERMISSION_GRANTED;
            boolean liveStreaming = false;
            long liveSessionGen = 0L;
            long liveRequestGen = 0L;
            boolean liveHostRequested = false;
            boolean liveRemoteMuted = false;
            if (nativeHandle != 0L && link.state == AccessoryLink.State.CONNECTED) {
                final UiModels.EngineSnapshot live =
                    UiModels.parseEngine(NativeBridge.snapshot(nativeHandle));
                if (live != null) {
                    engine = live;
                    liveStreaming = "streaming".equals(live.session);
                    liveSessionGen = live.micSessionGen;
                    liveRequestGen = live.micRequestGen;
                    liveHostRequested = live.micRequested;
                    liveRemoteMuted = live.micRemoteMuted;
                }
            }
            final MicSessionGate.PermissionDecision decision = micGate.onPermissionResult(
                token, granted, liveStreaming, liveSessionGen, liveRequestGen, liveHostRequested);
            if (decision == MicSessionGate.PermissionDecision.START_CAPTURE && token != null) {
                startLocalMicNow(token.sessionGen, token.hostRequestGen, liveRemoteMuted);
            } else if (decision == MicSessionGate.PermissionDecision.REPORT_DENIED) {
                stopLocalMicCapture(false);
                if (nativeHandle != 0L) {
                    NativeBridge.sendMicControl(nativeHandle, 5, 0x04, 48000, 1);
                }
                showToast("未授予麦克风权限，无法开启平板麦克风");
                updateDisplayHudState();
            } else {
                if (micActive || micCapturer.isRunning()) {
                    stopLocalMicCapture(false);
                    updateDisplayHudState();
                }
            }
        }
    }

    private void stopSession() {
        defaultConnectModeController.resetSession();
        clearPendingMirrorAutoEnter();
        syncBackgroundAudioKeepAlive(false);
        pendingMicPermissionToken = null;
        micGate.onDisconnectOrStopService();
        stopLocalMicCapture(false);
        displayPenInputRouter.cancelIfActive(nativeHandle, false, null);
        displayPenInputRouter.resetPalmRejectionState();
        displayGestureRecognizer.reset(true, displayGestureListener);
        displayGestureRecognizer.clearStylusActivity();
        hideDisplayGestureToastImmediate();
        hadActiveFingerContacts = false;
        hadLegacyDirectFingerContacts = false;
        displayCanvasTouchActive = false;
        if (nativeHandle == 0L) return;
        pendingDescriptor = null;
        NativeBridge.requestStop(nativeHandle);
        if (accessoryLink != null) {
            accessoryLink.close();
        }
        NativeBridge.stop(nativeHandle);
        started = false;
    }

    private PenRoutingLogic.SurfaceRect surfaceViewRect() {
        final int w = surfaceView != null ? surfaceView.getWidth() : 0;
        final int h = surfaceView != null ? surfaceView.getHeight() : 0;
        return new PenRoutingLogic.SurfaceRect(
            0f, 0f, Math.max(1f, (float) w), Math.max(1f, (float) h));
    }

    private boolean handleSurfaceHover(MotionEvent event) {
        if (!started || !touchCaptureActive || nativeHandle == 0L) {
            return false;
        }
        if (PenInputRouter.hasStylusPointer(event)) {
            if (!hostSupportsStylusPen) {
                displayGestureRecognizer.recordStylusActivity(SystemClock.uptimeMillis());
                return false;
            }
            final boolean handled = displayPenInputRouter.handleHoverEvent(
                nativeHandle, event, surfaceViewRect(), false, null);
            displayGestureRecognizer.recordStylusActivity(
                SystemClock.uptimeMillis(),
                displayPenInputRouter.getLastNormXOrNegative(),
                displayPenInputRouter.getLastNormYOrNegative());
            return handled;
        }
        return false;
    }

    private boolean handleTouch(MotionEvent event) {
        if (!started || !touchCaptureActive) return false;
        final long nowMs = SystemClock.uptimeMillis();
        if (PenInputRouter.hasStylusPointer(event)) {
            if (!hostSupportsStylusPen) {
                displayGestureRecognizer.recordStylusActivity(nowMs);
                return false;
            }
            if (hadActiveFingerContacts) {
                NativeBridge.touchFrameWithOptions(
                    nativeHandle, true, displayCanvasTouchActive && hostSupportsCanvasNativeTouch,
                    0, null, null, null);
                hadActiveFingerContacts = false;
                hadLegacyDirectFingerContacts = false;
                displayCanvasTouchActive = false;
            }
            final boolean handled = displayPenInputRouter.handleTouchEvent(
                nativeHandle, event, surfaceViewRect(), false, null);
            displayGestureRecognizer.recordStylusActivity(
                nowMs,
                displayPenInputRouter.getLastNormXOrNegative(),
                displayPenInputRouter.getLastNormYOrNegative());
            if (displayPenInputRouter.isPenDown()) {
                displayGestureRecognizer.notifyPenTipDown(displayGestureListener);
            }
            return handled;
        }

        syncDisplayGestureConfig();
        if (displayGestureRecognizer.isDisplayShortcutGateOpen(nowMs)
                || !displayGestureRecognizer.isIdle()) {
            if (hadLegacyDirectFingerContacts) {
                NativeBridge.touchFrame(nativeHandle, true, 0, null, null, null);
                hadLegacyDirectFingerContacts = false;
                hadActiveFingerContacts = false;
            }
            final float density = Math.max(1f, getResources().getDisplayMetrics().density);
            final PenRoutingLogic.SurfaceRect rect = surfaceViewRect();
            final List<CanvasGestureRecognizer.PointerInput> pointers =
                DrawingTabletView.extractCanvasPointerInputs(event, density);
            displayGestureRecognizer.processTouchFrame(
                nowMs,
                rect.width / density,
                rect.height / density,
                pointers,
                false,
                hostSupportsStylusPen && displayPenInputRouter.isPenInRange(),
                hostSupportsStylusPen && displayPenInputRouter.isPenDown(),
                hostSupportsStylusPen ? displayPenInputRouter.getLastPenInactiveAtMs() : -1L,
                event.getActionMasked() == MotionEvent.ACTION_CANCEL,
                displayGestureListener);
            return true;
        }

        if (hostSupportsStylusPen) {
            final boolean blocked = displayPenInputRouter.shouldSuppressMultiFingerTouch()
                || (event.getPointerCount() <= 1
                    && displayPenInputRouter.shouldSuppressSingleFingerTouch(nowMs));
            if (blocked) {
                if (hadActiveFingerContacts) {
                    NativeBridge.touchFrame(nativeHandle, true, 0, null, null, null);
                    hadActiveFingerContacts = false;
                    hadLegacyDirectFingerContacts = false;
                }
                return true;
            }
        }
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
            case MotionEvent.ACTION_MOVE:
                hadActiveFingerContacts = event.getPointerCount() > 0;
                hadLegacyDirectFingerContacts = hadActiveFingerContacts;
                sendPointerFrame(event);
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                hadActiveFingerContacts = (event.getPointerCount() - 1) > 0;
                hadLegacyDirectFingerContacts = hadActiveFingerContacts;
                sendPointerFrameExcluding(event, event.getActionIndex());
                break;
            case MotionEvent.ACTION_CANCEL:
                hadActiveFingerContacts = false;
                hadLegacyDirectFingerContacts = false;
                NativeBridge.touchFrame(nativeHandle, true, 0, null, null, null);
                break;
            default:
                break;
        }
        return true;
    }

    private void sendPointerFrame(MotionEvent event) {
        final int count = event.getPointerCount();
        ensureCapacity(count);
        for (int index = 0; index < count; ++index) {
            pointerIds[index] = event.getPointerId(index);
            pointerXs[index] = event.getX(index);
            pointerYs[index] = event.getY(index);
        }
        NativeBridge.touchFrame(nativeHandle, false, count, pointerIds, pointerXs, pointerYs);
    }

    private void sendPointerFrameExcluding(MotionEvent event, int skipIndex) {
        final int count = event.getPointerCount();
        ensureCapacity(count);
        int written = 0;
        for (int index = 0; index < count; ++index) {
            if (index == skipIndex) continue;
            pointerIds[written] = event.getPointerId(index);
            pointerXs[written] = event.getX(index);
            pointerYs[written] = event.getY(index);
            ++written;
        }
        NativeBridge.touchFrame(nativeHandle, false, written, pointerIds, pointerXs, pointerYs);
    }

    private void ensureCapacity(int count) {
        if (pointerIds.length >= count) return;
        pointerIds = new int[count];
        pointerXs = new float[count];
        pointerYs = new float[count];
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        surface = holder.getSurface();
        NativeBridge.setSurface(nativeHandle, surface);
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        final Surface holderSurface = holder.getSurface();
        if (holderSurface != surface) {
            surface = holderSurface;
            NativeBridge.setSurface(nativeHandle, surface);
        }
        NativeBridge.setViewport(nativeHandle, width, height);
        startSession();
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        NativeBridge.setSurface(nativeHandle, null);
        surface = null;
    }

    private String lanTrustStorePath() {
        return new File(getFilesDir(), "lan_trust.json").getAbsolutePath();
    }

    private void rebuildMergedLanHosts() {
        mergedLanHosts = LanClientPolicy.mergeHosts(lanNsdHosts, lanUdpHosts, lanTrustedHosts);
        lastStructureKey = "";
        renderAll();
    }

    private void refreshLanHosts() {
        if (lanScanning) {
            return;
        }
        lanScanning = true;
        lastStructureKey = "";
        renderAll();
        final String trustPath = lanTrustStorePath();
        new Thread(() -> {
            final String discoveredJson = NativeBridge.discoverLanHosts(800);
            final String trustedJson = NativeBridge.getLanTrustedHosts(trustPath);
            final List<LanClientPolicy.LanHostEntry> udpParsed = parseLanHostsJson(discoveredJson, true, false);
            final List<LanClientPolicy.LanHostEntry> trustedParsed = parseLanHostsJson(trustedJson, false, true);
            handler.post(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                lanScanning = false;
                lanUdpHosts.clear();
                lanUdpHosts.addAll(udpParsed);
                lanTrustedHosts.clear();
                lanTrustedHosts.addAll(trustedParsed);
                rebuildMergedLanHosts();
            });
        }, "deskmate-lan-discover").start();
    }

    private List<LanClientPolicy.LanHostEntry> parseLanHostsJson(String rawJson, boolean online, boolean trusted) {
        final List<LanClientPolicy.LanHostEntry> out = new ArrayList<>();
        if (rawJson == null || rawJson.trim().isEmpty()) {
            return out;
        }
        try {
            final JSONArray arr = new JSONArray(rawJson);
            for (int i = 0; i < arr.length(); i++) {
                final JSONObject obj = arr.optJSONObject(i);
                if (obj == null) {
                    continue;
                }
                final String ip = obj.optString("ip", obj.optString("lastIp", "")).trim();
                if (!ip.isEmpty() && !LanClientPolicy.isPrivateLanAddress(ip, false)) {
                    continue;
                }
                final int port = obj.optInt("tcpPort", obj.optInt("port", LanClientPolicy.DEFAULT_TCP_PORT));
                final String name = obj.optString("hostName", obj.optString("name", ip));
                final String os = obj.optString("osTag", obj.optString("os", "desktop"));
                final String fp = obj.optString("fingerprint", "");
                final long lastSeen = obj.optLong("lastSeenMs", obj.optLong("lastSeenAt", 0L));
                out.add(new LanClientPolicy.LanHostEntry(ip, port, name, os, fp, online, trusted, lastSeen));
            }
        } catch (Exception ignored) {
        }
        return out;
    }

    private void startLanConnection(String hostIp, int port, String pin, String qrUri,
                                    String expectedFingerprint, String hostName) {
        if (nativeHandle == 0L) {
            return;
        }
        if (link.state == AccessoryLink.State.CONNECTED) {
            showToast("当前已通过 USB 有线连接，无需切换局域网");
            return;
        }
        String resolvedIp = hostIp != null ? hostIp.trim() : "";
        int resolvedPort = port > 0 && port <= 65535 ? port : LanClientPolicy.DEFAULT_TCP_PORT;
        String resolvedName = hostName != null ? hostName.trim() : "";
        String resolvedFingerprint = expectedFingerprint != null ? expectedFingerprint.trim() : "";
        final String trimmedQr = qrUri != null ? qrUri.trim() : "";
        if (!trimmedQr.isEmpty()) {
            final LanClientPolicy.ParsedPairingUri parsed = LanClientPolicy.parsePairingUri(trimmedQr, false);
            if (!parsed.valid) {
                lanStatusNotice = parsed.error;
                showToast(parsed.error);
                renderAll();
                return;
            }
            resolvedIp = parsed.ip;
            resolvedPort = parsed.port;
            if (resolvedFingerprint.isEmpty()) {
                resolvedFingerprint = parsed.fingerprint;
            }
            if (resolvedName.isEmpty()) {
                resolvedName = !parsed.hostName.isEmpty() ? parsed.hostName : parsed.ip;
            }
        } else if (!LanClientPolicy.isPrivateLanAddress(resolvedIp, false)) {
            lanStatusNotice = "仅允许连接局域网私网 IP 地址";
            showToast(lanStatusNotice);
            renderAll();
            return;
        }
        if (lanSessionActive) {
            NativeBridge.stopLan(nativeHandle);
            lanSessionActive = false;
        }
        final boolean targetPortrait = resolveEffectivePortrait();
        lastReportedPortrait = targetPortrait;
        final DeviceLayout.DisplayMetricsPx metrics =
            DeviceLayout.computeDisplayMetricsPx(
                this, lastWindowInsets, isPhone, safeAreaMode,
                Math.round(currentRefreshHz()), targetPortrait);
        NativeBridge.setPreferredCodec(nativeHandle, preferredCodec);
        NativeBridge.setStreamQuality(nativeHandle, streamQualityPreset, maxBitrateMbps);
        NativeBridge.setClientHdrCapabilities(
            nativeHandle, clientSupportsHevcMain10, clientSupportsHdr10Display, hevcHwCodecName);
        NativeBridge.setColorProfile(nativeHandle, colorProfileMode);
        NativeBridge.setDynamicRangeMode(nativeHandle, dynamicRangeMode);
        NativeBridge.setPreferredRefreshHz(nativeHandle, preferredRefreshHz);
        syncPreferredResolutionToNative();
        syncDisplayTrackpadTuning();
        NativeBridge.setDisplayMetrics(
            nativeHandle, metrics.widthPx, metrics.heightPx, metrics.refreshHz);
        final boolean ok = NativeBridge.startLan(
            nativeHandle, resolvedIp, resolvedPort,
            pin != null ? pin.trim() : "", trimmedQr, resolvedFingerprint,
            lanTrustStorePath(), localDeviceLabel(), lanFecMode,
            surface, metrics.widthPx, metrics.heightPx, metrics.refreshHz);
        if (!ok) {
            lanStatusNotice = "无法启动局域网会话，请检查网络与私网地址";
            showToast(lanStatusNotice);
            renderAll();
            return;
        }
        final int surfaceWidth = surfaceView != null ? surfaceView.getWidth() : 0;
        final int surfaceHeight = surfaceView != null ? surfaceView.getHeight() : 0;
        if (surfaceWidth > 0 && surfaceHeight > 0) {
            NativeBridge.setViewport(nativeHandle, surfaceWidth, surfaceHeight);
        }
        lanSessionActive = true;
        lanConnecting = true;
        started = true;
        lanTargetIp = resolvedIp;
        lanTargetPort = resolvedPort;
        lanTargetHostName = !resolvedName.isEmpty() ? resolvedName : resolvedIp;
        lanActiveTransport = "lan_udp";
        lanStatusNotice = "正在连接 " + lanTargetHostName + " (" + resolvedIp + ")…";
        lastStructureKey = "";
        renderAll();
    }

    private void stopLanSession(boolean showUserToast) {
        if (nativeHandle != 0L) {
            NativeBridge.stopLan(nativeHandle);
        }
        lanSessionActive = false;
        lanConnecting = false;
        lanActiveTransport = "none";
        started = false;
        resetSessionUiState();
        lastStructureKey = "";
        renderAll();
        if (showUserToast) {
            showToast("已断开局域网连接");
        }
    }

    private void handleSelectLanHost(LanClientPolicy.LanHostEntry host) {
        if (host == null) {
            return;
        }
        if (host.ip.isEmpty()) {
            showToast("该已信任电脑当前离线，请确认电脑已开启无线服务");
            return;
        }
        if (host.trusted) {
            startLanConnection(host.ip, host.port, "", "", host.fingerprint, host.hostName);
        } else {
            showLanPinDialog(host.ip, host.port, host.hostName);
        }
    }

    private void handleForgetLanHost(LanClientPolicy.LanHostEntry host) {
        if (host == null || host.fingerprint.isEmpty()) {
            return;
        }
        new AlertDialog.Builder(this)
            .setTitle("遗忘已信任电脑")
            .setMessage("确定移除「" + host.hostName + "」的局域网信任记录吗？下次连接需重新配对。")
            .setNegativeButton("取消", null)
            .setPositiveButton("移除", (dialog, which) -> {
                NativeBridge.forgetLanHost(lanTrustStorePath(), host.fingerprint);
                refreshLanHosts();
                showToast("已遗忘「" + host.hostName + "」");
            })
            .show();
    }

    private void showLanPinDialog(String hostIp, int port, String hostName) {
        final EditText pinInput = new EditText(this);
        pinInput.setHint("输入电脑端显示的 6 位数字配对码");
        pinInput.setInputType(InputType.TYPE_CLASS_NUMBER);
        pinInput.setSingleLine(true);
        new AlertDialog.Builder(this)
            .setTitle("配对 " + (hostName != null && !hostName.isEmpty() ? hostName : hostIp))
            .setMessage("目标私网地址：" + hostIp + ":" + port)
            .setView(pinInput)
            .setNegativeButton("取消", null)
            .setPositiveButton("连接", (dialog, which) -> {
                final String pin = pinInput.getText().toString().trim();
                if (!LanClientPolicy.isValidPin(pin)) {
                    showToast("请输入 6 位数字配对码");
                    return;
                }
                startLanConnection(hostIp, port, pin, "", "", hostName);
            })
            .show();
    }

    private void showLanManualDialog() {
        final LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        final int pad = dp(18f);
        box.setPadding(pad, dp(8f), pad, 0);

        final EditText ipInput = new EditText(this);
        ipInput.setHint("私网 IP，例如 192.168.1.100");
        ipInput.setSingleLine(true);
        if (!lanTargetIp.isEmpty()) {
            ipInput.setText(lanTargetIp);
        }
        box.addView(ipInput);

        final EditText pinInput = new EditText(this);
        pinInput.setHint("6 位配对码（已信任电脑可留空）");
        pinInput.setInputType(InputType.TYPE_CLASS_NUMBER);
        pinInput.setSingleLine(true);
        box.addView(pinInput);

        new AlertDialog.Builder(this)
            .setTitle("手动局域网连接")
            .setView(box)
            .setNegativeButton("取消", null)
            .setPositiveButton("连接", (dialog, which) -> {
                final String ip = ipInput.getText().toString().trim();
                final String pin = pinInput.getText().toString().trim();
                if (!LanClientPolicy.isPrivateLanAddress(ip, false)) {
                    showToast("仅允许输入局域网私网 IP 地址");
                    return;
                }
                if (!pin.isEmpty() && !LanClientPolicy.isValidPin(pin)) {
                    showToast("配对码须为 6 位数字");
                    return;
                }
                startLanConnection(ip, LanClientPolicy.DEFAULT_TCP_PORT, pin, "", "", ip);
            })
            .show();
    }

    private void showLanQrUriDialog() {
        final EditText uriInput = new EditText(this);
        uriInput.setHint("粘贴 deskmate://pair?v=2&... 配对链接");
        uriInput.setSingleLine(true);
        new AlertDialog.Builder(this)
            .setTitle("粘贴配对链接")
            .setMessage("可先使用系统相机扫描电脑端二维码复制链接，再粘贴到此处完成零手输配对。")
            .setView(uriInput)
            .setNegativeButton("取消", null)
            .setPositiveButton("配对连接", (dialog, which) -> {
                final String uri = uriInput.getText().toString().trim();
                final LanClientPolicy.ParsedPairingUri parsed = LanClientPolicy.parsePairingUri(uri, false);
                if (!parsed.valid) {
                    showToast(parsed.error);
                    return;
                }
                startLanConnection(parsed.ip, parsed.port, "", uri, parsed.fingerprint, parsed.hostName);
            })
            .show();
    }

    private void cycleLanFecMode() {
        lanFecMode = (lanFecMode + 1) % 3;
        prefs.edit().putInt(KEY_LAN_FEC_MODE, lanFecMode).apply();
        lastStructureKey = "";
        renderAll();
        showToast("局域网 FEC 模式：" + LanClientPolicy.fecModeLabel(lanFecMode));
    }

    @Override
    protected void onDestroy() {
        handler.removeCallbacks(refreshTick);
        handler.removeCallbacks(retryAccessory);
        handler.removeCallbacks(autoRotateReconnect);
        if (lanNsdDiscovery != null) {
            lanNsdDiscovery.stop();
            lanNsdDiscovery = null;
        }
        if (lanSessionActive && nativeHandle != 0L) {
            NativeBridge.stopLan(nativeHandle);
            lanSessionActive = false;
        }
        hideDisplayGestureToastImmediate();
        clearKeyboardReconnectState();
        backgroundAudioKeeper.dispose(this);
        pendingMicPermissionToken = null;
        micGate.onDisconnectOrStopService();
        stopLocalMicCapture(false);
        if (displayHudController != null) {
            displayHudController.dispose();
        }
        if (keyboardTrackpadView != null) {
            keyboardTrackpadView.dispose();
        }
        if (drawingTabletView != null) {
            drawingTabletView.dispose();
        }
        if (settingsPressureCurveModal != null) {
            settingsPressureCurveModal.dispose();
        }
        if (displayManager != null) {
            displayManager.unregisterDisplayListener(displayListener);
            displayManager = null;
        }
        if (nativeHandle != 0L) {
            NativeBridge.setTouchEnabled(nativeHandle, false);
        }
        stopSession();
        if (accessoryLink != null) {
            accessoryLink.stop();
        }
        if (nativeHandle != 0L) {
            NativeBridge.setClipboardListener(nativeHandle, null);
            NativeBridge.destroy(nativeHandle);
            nativeHandle = 0L;
        }
        super.onDestroy();
    }
}
