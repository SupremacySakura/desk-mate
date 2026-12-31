package dev.deskmate.client;

import android.Manifest;
import android.app.Activity;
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
import android.net.Uri;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Display;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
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
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.InterfaceAddress;
import java.net.NetworkInterface;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;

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
    private static final String KEY_TRANSITION_MASK = "deskMateTransitionMask";
    private static final String KEY_WIRED_FIRST = "deskMateWiredFirst";
    private static final String KEY_AUTO_RECONNECT = "deskMateAutoReconnect";
    private static final String KEY_THREE_FINGER_GESTURE = "deskMateThreeFingerGesture";
    private static final String KEY_MAC_FOUR_FINGER_GESTURE = "deskMateMacFourFingerGesture";
    private static final String KEY_EXTERNAL_INPUT_ENABLED = "external_input_enabled";
    private static final String KEY_EXTERNAL_MOUSE_RELATIVE_MODE = "external_mouse_relative_mode";
    private static final String KEY_EXTERNAL_KEYBOARD_SWAP_CTRL_CMD = "external_keyboard_swap_ctrl_cmd";
    private static final String KEY_AUDIO_PLAYBACK = "deskMateAudioPlayback";
    private static final String KEY_MIC_NOISE_SUPPRESSION = "deskMateMicNoiseSuppression";
    private static final String KEY_REDUCE_MOTION = "deskMateReduceMotion";
    private static final String KEY_MODES_GRID_LAYOUT = "deskMateModesGridLayout";
    private static final String KEY_MODE_ORDER = "deskMateModeOrder";
    private static final String KEY_PER_HOST_MODE_MEMORY = "deskMatePerHostModeMemory";
    private static final String KEY_HUD_PRIMARY_ACTIONS = "deskMateHudPrimaryActions";
    private static final int REQ_POST_NOTIFICATIONS = 1001;
    private static final int REQ_RECORD_AUDIO = 1002;
    private static final int REQ_CAMERA_QR = 1003;
    private static final int REQ_RECORD_AUDIO_VIBE = 1004;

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
    private FrameLayout pageHost;
    private FrameLayout keyboardContainer;
    private FrameLayout tabletContainer;
    private FrameLayout displayHudContainer;
    private FrameLayout displayTransitionOverlay;
    private ProgressBar displayTransitionSpinner;
    private TextView displayTransitionTitleView;
    private TextView displayTransitionSubtitleView;
    private final DisplayTransitionState displayTransition = new DisplayTransitionState();

    private DisplayHudController displayHudController;
    private DisplayKeyboardOverlay displayKeyboardOverlay;
    private boolean displayKeyboardActive;
    private final DisplayInputController displayInput = new DisplayInputController(
        new DisplayInputController.Host() {
            @Override public long nativeHandle() { return nativeHandle; }
            @Override public boolean supportsStylus() { return hostSupportsStylusPen; }
            @Override public boolean supportsCanvasTouch() { return hostSupportsCanvasNativeTouch; }
            @Override public boolean threeFingerEnabled() { return threeFingerGesture; }
            @Override public boolean fourFingerEnabled() { return macFourFingerGesture; }
            @Override public float density() { return getResources().getDisplayMetrics().density; }
            @Override public void refreshGestureConfig() { syncDisplayGestureConfig(); }
            @Override public void showShortcutToast(String text) { showDisplayGestureToast(text); }
        });
    private boolean canvasGesturesEnabled = true;
    private String canvasGestureActivation = CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW;
    private boolean penOnlyMode = false;
    private LinearLayout displayGestureToastPill;
    private View displayGestureToastDot;
    private TextView displayGestureToastTextView;
    private Runnable displayGestureToastHideTask;
    private boolean lanStreamingTrustRefreshed;
    private boolean pendingQuickLaunchExtend;
    private boolean resetSettingsRightScrollOnRebuild;
    private KeyboardTrackpadView keyboardTrackpadView;
    private DrawingTabletView drawingTabletView;
    private PressureCurveModal settingsPressureCurveModal;
    private PressureCurve.Config pressureCurveConfig = PressureCurve.createDefaultConfig();
    private final DiagnosticsSection diagnosticsSection = new DiagnosticsSection();
    private boolean diagnosticsCopiedFlag;
    private HomeSection.PcCardItem diagnosticsInspectTarget;
    private QrScannerView qrScannerView;
    private boolean qrScannerOpen;
    private boolean settingsResolutionExpanded;
    private boolean settingsRefreshExpanded;
    private boolean settingsDefaultConnectExpanded;
    private boolean settingsDownloadGuideExpanded;
    private boolean settingsPrivacyExpanded;

    private AccessoryLink accessoryLink;
    private LanNsdDiscovery lanNsdDiscovery;
    private boolean lanSessionActive;
    private boolean lanConnecting;
    private boolean lanIsUsbIp;
    private boolean lanUserInitiated;
    private String lanActiveTransport = "none";
    private String lanTargetIp = "";
    private int lanTargetPort = LanClientPolicy.DEFAULT_TCP_PORT;
    private String lanTargetHostName = "";
    private String lanTargetFingerprint = "";
    private String lanStatusNotice = "";
    private int lanFecMode = LanClientPolicy.FEC_AUTO;
    private boolean lanScanning;
    private final LanClientPolicy.LanDiscoveryCache lanDiscoveryCache =
        new LanClientPolicy.LanDiscoveryCache();
    private final List<LanClientPolicy.LanHostEntry> lanNsdHosts = new ArrayList<>();
    private final List<LanClientPolicy.LanHostEntry> lanUdpHosts = new ArrayList<>();
    private final List<LanClientPolicy.LanHostEntry> lanTrustedHosts = new ArrayList<>();
    private List<LanClientPolicy.LanHostEntry> mergedLanHosts = new ArrayList<>();
    private static final int MIC_SAMPLE_RATE_HZ = 48000;
    private static final int MIC_CHANNELS = 1;
    private final BackgroundAudioKeeper backgroundAudioKeeper = new BackgroundAudioKeeper();
    private final MicSessionGate micGate = new MicSessionGate();
    private MicSessionGate.PermissionToken pendingMicPermissionToken = null;
    private boolean micActive = false;
    private boolean micMuted = false;
    private boolean micHeadphoneHintShown = false;
    private VibeCodingModel.Settings vibeSettings = VibeCodingModel.Settings.defaults();
    private boolean keyboardVibeActive = false;
    private boolean vibeMicStandbyActive = false;
    private long vibeMicStandbyStartedAtMs = 0L;
    private boolean vibeDriverHintShown = false;
    private boolean vibeMicStartFailed = false;
    private boolean askedNotificationPermission;
    private volatile long nativeHandle;
    private Surface surface;
    private ParcelFileDescriptor pendingDescriptor;
    private boolean started;
    private boolean touchCaptureActive;

    private final Handler handler = new Handler(Looper.getMainLooper());

    private SharedPreferences prefs;
    private boolean isPhone;
    private boolean compactLayout;
    private String appVersionName = "2.6.0";
    private int appVersionCode = 35;
    private String appPackageName = "dev.deskmate.client";
    private AppUpdater appUpdater;
    private UpdatePolicy.Snapshot updateSnapshot = UpdatePolicy.Snapshot.idle();
    private boolean updateAutoCheck;
    private String updateMirrorPrefix = "";
    private boolean autoUpdateCheckScheduled;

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
    private String selectedPcNameForModes = "";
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
    private boolean clientSupportsHevc444;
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
    private boolean hostSupportsTextInput;
    private boolean clipboardSyncReceive = true;
    private boolean usbAutoLaunch = UsbAutoLaunchPolicy.DEFAULT_ENABLED;
    private boolean transitionMaskEnabled = true;
    private boolean wiredFirst = true;
    private boolean autoReconnect = true;
    private boolean threeFingerGesture = true;
    private boolean macFourFingerGesture = true;
    private boolean externalInputEnabled = true;
    private boolean externalMouseRelativeMode;
    private boolean externalKeyboardSwapCtrlCmd;
    private final ExternalInputMapper externalInputMapper = new ExternalInputMapper();
    private final int[] tmpSurfaceLoc = new int[2];
    private boolean pointerCaptureActive;
    private boolean pointerCaptureUserReleased;
    private boolean audioPlayback = true;
    private boolean micNoiseSuppression = true;
    private boolean reduceMotion;
    private boolean modesGridLayout = true;
    private final MobileWorkspaceModel.ModeOrderController modeOrderController =
        new MobileWorkspaceModel.ModeOrderController(false);
    private boolean modeReorderActive;
    private boolean hostSwitcherExpanded;
    private boolean suppressVibeAutoMicPrompt;
    private static final long MIRROR_AUTO_ENTER_TIMEOUT_MS = 6000L;
    private String defaultConnectMode = DefaultConnectModePolicy.MODE_STAY_HOME;
    private String lastWorkMode = "";
    private final DefaultConnectModePolicy.PerHostModeMemory perHostModeMemory =
        new DefaultConnectModePolicy.PerHostModeMemory();
    private int perHostModeMemoryRevision;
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
    private UiModels.SettingsCategory expandedPhoneCategory = UiModels.SettingsCategory.VIDEO;
    private MobileWorkspaceModel.SettingsGroup settingsGroup =
        MobileWorkspaceModel.SettingsGroup.GENERAL;
    private MobileWorkspaceModel.SettingsGroup expandedPhoneGroup =
        MobileWorkspaceModel.SettingsGroup.GENERAL;
    private String settingsHighlightedItemId = "";
    private final MobileWorkspaceModel.SettingsReturnTracker settingsReturnTracker =
        new MobileWorkspaceModel.SettingsReturnTracker();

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
    private final DisplayRecoveryWatchdog displayRecoveryWatchdog = new DisplayRecoveryWatchdog();
    private final DisplayAutoReconnectPolicy displayAutoReconnectPolicy = new DisplayAutoReconnectPolicy();
    private long displayStallSince;
    private long displayReconnectBaselineRendered;
    private boolean displayReconnectSawTransition;
    private boolean displayAutoReconnectAttempted;
    private boolean displayOrientationReconnectPending;
    private long displayAutoReconnectAt;

    private static final long WORK_MODE_SWITCH_GRACE_MS = 1200L;

    private String keyboardReconnectState = "connected";
    private int keyboardReconnectAttempt;
    private long keyboardWorkModeLastSentAt;
    private int pendingWorkModeTarget;
    private long pendingWorkModeSentAt;
    private int lastObservedWorkMode;

    private String lastStructureKey = "";
    private float lastPreferredRefreshHz = -1.0f;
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
                && isTransportConnected()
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
        clientSupportsHevc444 = hdrProbe.supportsHevc444;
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
        transitionMaskEnabled = prefs.getBoolean(KEY_TRANSITION_MASK, true);
        wiredFirst = prefs.getBoolean(KEY_WIRED_FIRST, true);
        autoReconnect = prefs.getBoolean(KEY_AUTO_RECONNECT, true);
        threeFingerGesture = prefs.getBoolean(KEY_THREE_FINGER_GESTURE, true);
        macFourFingerGesture = prefs.getBoolean(KEY_MAC_FOUR_FINGER_GESTURE, true);
        externalInputEnabled = prefs.getBoolean(KEY_EXTERNAL_INPUT_ENABLED, true);
        externalMouseRelativeMode = prefs.getBoolean(KEY_EXTERNAL_MOUSE_RELATIVE_MODE, false);
        externalKeyboardSwapCtrlCmd = prefs.getBoolean(KEY_EXTERNAL_KEYBOARD_SWAP_CTRL_CMD, false);
        audioPlayback = prefs.getBoolean(KEY_AUDIO_PLAYBACK, true);
        micNoiseSuppression = prefs.getBoolean(KEY_MIC_NOISE_SUPPRESSION, true);
        reduceMotion = prefs.getBoolean(KEY_REDUCE_MOTION, false);
        modesGridLayout = prefs.getBoolean(KEY_MODES_GRID_LAYOUT, true);
        updateAutoCheck = prefs.getBoolean(
            UpdatePolicy.PREF_AUTO_CHECK, UpdatePolicy.DEFAULT_AUTO_CHECK);
        updateMirrorPrefix = UpdatePolicy.normalizeMirrorPrefix(
            prefs.getString(UpdatePolicy.PREF_MIRROR_PREFIX, ""));
        UiModels.setReduceMotion(reduceMotion);
        vibeSettings = VibeCodingStore.load(this);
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
        displayInput.setPressureCurveConfig(pressureCurveConfig);

        isPhone = DeviceLayout.isPhoneDevice(this);
        compactLayout = DeviceLayout.isCompactLayout(this);
        cornerRadiusPx = DeviceLayout.readRoundedCornerRadiusPx(this, null, isPhone);

        modeOrderController.setGridLayout(modesGridLayout);
        modeOrderController.restore(prefs.getString(KEY_MODE_ORDER, ""), isPhone);
        modesGridLayout = modeOrderController.isGridLayout();
        loadPerHostModeMemory();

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
            this::toggleDisplayKeyboard,
            this::toggleShowFpsFromHud,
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
        displayHudController.setSavedPrimaryActions(loadSavedHudPrimaryActions());
        displayHudController.setSecondaryCallbacks(
            this::openDisplayModePicker,
            () -> {
                controlsExpanded = false;
                diagnosticsInspectTarget = null;
                diagnosticsReturnPage = UiModels.Page.DISPLAY;
                navigate(UiModels.Page.DIAGNOSTICS);
            },
            () -> {
                controlsExpanded = false;
                displayAutoReconnectPolicy.resetForNewLinkOrManualReconnect();
                triggerReconnect();
            },
            () -> {
                controlsExpanded = false;
                handleDisconnectUsb();
                navigate(UiModels.Page.HOME);
            },
            this::saveHudPrimaryActions);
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
        surfaceView.setFocusable(true);
        surfaceView.setFocusableInTouchMode(true);
        surfaceView.setOnTouchListener((view, event) -> {
            if (isExternalMouseEvent(event) && canRouteExternalInput()) {
                if (externalMouseRelativeMode && event.getActionMasked() == MotionEvent.ACTION_DOWN) {
                    pointerCaptureUserReleased = false;
                    syncExternalPointerCapture();
                }
                if (handleExternalMouseEvent(event, surfaceView, true,
                        event.isFromSource(InputDevice.SOURCE_MOUSE_RELATIVE), false)) {
                    return true;
                }
            }
            return started && touchCaptureActive && displayInput.handleTouch(surfaceView, event);
        });
        surfaceView.setOnHoverListener((view, event) -> {
            if (isExternalMouseEvent(event) && canRouteExternalInput()) {
                if (handleExternalMouseEvent(event, surfaceView, true,
                        event.isFromSource(InputDevice.SOURCE_MOUSE_RELATIVE), false)) {
                    return true;
                }
            }
            return started && touchCaptureActive && displayInput.handleSurfaceHover(surfaceView, event);
        });
        surfaceView.setOnGenericMotionListener((view, event) ->
            isExternalMouseEvent(event) && canRouteExternalInput()
                && handleExternalMouseEvent(event, surfaceView, true,
                    event.isFromSource(InputDevice.SOURCE_MOUSE_RELATIVE), false));
        attachCapturedPointerListener(surfaceView, false);

        nativeHandle = NativeBridge.create();
        displayKeyboardOverlay = new DisplayKeyboardOverlay(
            this, nativeHandle, isPhone, palette,
            new DisplayKeyboardOverlay.Host() {
                @Override public boolean isPortrait() { return resolveEffectivePortrait(); }
                @Override public boolean hapticsEnabled() { return keyboardHaptics; }
                @Override public void onClose() { closeDisplayKeyboard(true); }
            });
        if (rootView instanceof ViewGroup) {
            final ViewGroup vg = (ViewGroup) rootView;
            final int hudIdx = vg.indexOfChild(displayHudContainer);
            final FrameLayout.LayoutParams kbdLp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
            if (hudIdx >= 0) {
                vg.addView(displayKeyboardOverlay, hudIdx, kbdLp);
            } else {
                vg.addView(displayKeyboardOverlay, kbdLp);
            }
        }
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
        NativeBridge.setClientHevc444Support(nativeHandle, clientSupportsHevc444);
        NativeBridge.setColorProfile(nativeHandle, colorProfileMode);
        NativeBridge.setDynamicRangeMode(nativeHandle, dynamicRangeMode);
        NativeBridge.setPreferredRefreshHz(nativeHandle, preferredRefreshHz);
        syncPreferredResolutionToNative();
        syncDisplayTrackpadTuning();
        NativeBridge.setAudioPlaybackEnabled(nativeHandle, audioPlayback);
        NativeBridge.setAutoReconnect(nativeHandle, autoReconnect);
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

                @Override
                public void onVibeModeChanged(boolean active) {
                    keyboardVibeActive = active;
                    vibeDriverHintShown = false;
                    vibeMicStartFailed = false;
                    DeviceLayout.applyWindowPresentation(
                        MainActivity.this, isPhone, page == UiModels.Page.DISPLAY,
                        effectiveOrientationMode(), page == UiModels.Page.KEYBOARD,
                        page == UiModels.Page.DRAWING_TABLET, keyboardVibeActive);
                    if (active) {
                        startVibeMicStandbyIfEligible(!suppressVibeAutoMicPrompt);
                    } else {
                        stopVibeMicStandby();
                    }
                    updateKeyboardViewState();
                }

                @Override
                public void onVibeSettingsChanged(VibeCodingModel.Settings settings) {
                    final boolean prevPhoneMic = vibeSettings.phoneMicEnabled;
                    vibeSettings = settings != null
                        ? VibeCodingModel.parseSettings(VibeCodingModel.serializeSettings(settings))
                        : VibeCodingModel.Settings.defaults();
                    VibeCodingStore.save(MainActivity.this, vibeSettings);
                    if (keyboardVibeActive && page == UiModels.Page.KEYBOARD) {
                        if (vibeSettings.phoneMicEnabled) {
                            if (!prevPhoneMic) {
                                vibeMicStartFailed = false;
                            }
                            startVibeMicStandbyIfEligible(true);
                        } else {
                            vibeMicStartFailed = false;
                            stopVibeMicStandby();
                        }
                    }
                    updateKeyboardViewState();
                }

                @Override
                public void onVibeSetMicMuted(boolean muted) {
                    if (!vibeMicStandbyActive) {
                        return;
                    }
                    micMuted = muted;
                    if (nativeHandle != 0L) {
                        NativeBridge.setNativeMicLocalMuted(nativeHandle, muted);
                        NativeBridge.setMicMuted(nativeHandle, muted);
                    }
                }

                @Override
                public void onVibeTogglePhoneMic() {
                    vibeSettings.phoneMicEnabled = !vibeSettings.phoneMicEnabled;
                    vibeMicStartFailed = false;
                    VibeCodingStore.save(MainActivity.this, vibeSettings);
                    if (keyboardTrackpadView != null) {
                        keyboardTrackpadView.setVibeSettings(vibeSettings);
                    }
                    if (vibeSettings.phoneMicEnabled) {
                        startVibeMicStandbyIfEligible(true);
                    } else {
                        stopVibeMicStandby();
                    }
                    updateKeyboardViewState();
                }

                @Override
                public float getVibeLiveRmsLevel() {
                    if (!vibeMicStandbyActive || nativeHandle == 0L) {
                        return 0f;
                    }
                    return NativeBridge.getNativeMicRmsLevel(nativeHandle);
                }
            });
        keyboardTrackpadView.setVibeSettings(vibeSettings);
        keyboardTrackpadView.setMultiFingerGestureConfig(threeFingerGesture, macFourFingerGesture);
        keyboardTrackpadView.loadTouchBarPreferences(
            prefs.getString(TouchBarCustomScenes.STORAGE_KEY_CONFIG, ""),
            prefs.getString(TouchBarCustomScenes.STORAGE_KEY_RECENT_APPS, "[]"));
        keyboardContainer.addView(keyboardTrackpadView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        keyboardTrackpadView.setFocusable(true);
        keyboardTrackpadView.setFocusableInTouchMode(true);
        attachCapturedPointerListener(keyboardTrackpadView, true);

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
                // Protect active LAN / USB-IP session from unsolicited USB state transitions.
                if (lanSessionActive
                        && (snapshot.state != AccessoryLink.State.CONNECTED
                            || !LanClientPolicy.shouldPreemptLanForUsbAoa(
                                wiredFirst, true, lanIsUsbIp, lanUserInitiated))) {
                    return;
                }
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
                // Protect active LAN session: idle USB transitions must not clobber LAN UI
                if (!lanSessionActive || becameConnected) {
                    renderAll();
                }
            }

            @Override
            public void onAccessory(ParcelFileDescriptor descriptor, UsbAccessory accessory) {
                if (lanSessionActive) {
                    if (!LanClientPolicy.shouldPreemptLanForUsbAoa(
                            wiredFirst, true, lanIsUsbIp, lanUserInitiated)) {
                        if (accessoryLink != null) {
                            accessoryLink.close();
                        } else if (descriptor != null) {
                            try { descriptor.close(); } catch (Exception ignored) {}
                        }
                        renderAll();
                        return;
                    }
                    stopLanSession(false);
                }
                if (started && nativeHandle != 0L && !NativeBridge.isRunning(nativeHandle)) {
                    started = false;
                }
                pendingDescriptor = descriptor;
                startSession();
                renderAll();
            }

            @Override
            public void onAttachedChanged() {
                lastStructureKey = "";
                renderAll();
            }

            @Override
            public void onDetached() {
                pendingDescriptor = null;
                if (lanSessionActive) {
                    // Active LAN session is protected from USB detach events
                    return;
                }
                if (keyboardTrackpadView != null) {
                    keyboardTrackpadView.releaseAllTouchBarModifiers();
                }
                stopSession();
                if (page == UiModels.Page.KEYBOARD && autoReconnect) {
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

        lanNsdDiscovery = new LanNsdDiscovery(this, new LanNsdDiscovery.Listener() {
            @Override
            public void onHostsUpdated(List<LanClientPolicy.LanHostEntry> hosts) {
                handler.post(() -> {
                    lanNsdHosts.clear();
                    if (lanNsdDiscovery != null) {
                        lanNsdHosts.addAll(lanNsdDiscovery.currentHosts());
                    }
                    rebuildMergedLanHosts();
                });
            }

            @Override
            public void onHostLost(LanClientPolicy.LanHostEntry lostHost) {
                if (lostHost == null) {
                    return;
                }
                handler.post(() -> evictStaleLanHost(lostHost.ip, lostHost.fingerprint));
            }
        });
        lanNsdDiscovery.start();
        refreshLanHosts();

        DeviceLayout.applyWindowPresentation(this, isPhone, false, effectiveOrientationMode(), false);
        appUpdater = new AppUpdater(this, appVersionName, appVersionCode, this::onUpdateSnapshot);
        appUpdater.setMirrorPrefix(updateMirrorPrefix);
        renderAll();
        scheduleAutoUpdateCheckIfEligible();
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
        if (lanNsdDiscovery != null && (page == UiModels.Page.HOME || page == UiModels.Page.PC_MODES)) {
            lanNsdDiscovery.start();
        }
        boolean liveConnected = false;
        boolean liveStreaming = false;
        long liveSessionGen = 0L;
        long liveRequestGen = 0L;
        boolean liveHostRequested = false;
        boolean liveRemoteMuted = false;
        if (nativeHandle != 0L && isTransportConnected()) {
            final UiModels.EngineSnapshot snap = UiModels.parseEngine(NativeBridge.snapshot(nativeHandle));
            if (snap != null) {
                engine = snap;
                liveStreaming = "streaming".equals(snap.session);
                liveConnected = liveStreaming
                    || "paused".equals(snap.session)
                    || "reconfiguring".equals(snap.session)
                    || "awaiting_first_idr".equals(snap.session);
                liveSessionGen = snap.micSessionGen;
                liveRequestGen = snap.micRequestGen;
                liveHostRequested = snap.micRequested;
                liveRemoteMuted = snap.micRemoteMuted;
            }
        }
        final boolean shouldResume = micGate.onForeground(
            liveConnected, liveStreaming, liveSessionGen, liveRequestGen, liveHostRequested, liveRemoteMuted);
        if (shouldResume) {
            startLocalMicWithPermission(
                liveSessionGen, liveRequestGen,
                micGate.effectiveMuted(liveSessionGen, liveRequestGen, liveRemoteMuted));
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        activityResumed = true;
        vibeMicStartFailed = false;
        displayStallSince = 0L;
        if (lanNsdDiscovery != null && (page == UiModels.Page.HOME || page == UiModels.Page.PC_MODES)) {
            lanNsdDiscovery.start();
        }
        if (keyboardTrackpadView != null && page == UiModels.Page.KEYBOARD) {
            keyboardTrackpadView.onActivated();
            if (keyboardVibeActive) {
                startVibeMicStandbyIfEligible(false);
            }
            updateKeyboardViewState();
        }
        if (appUpdater != null) {
            appUpdater.onHostResumed();
        }
        syncBackgroundKeepAlive();
        syncExternalPointerCapture();
    }

    @Override
    protected void onPause() {
        activityResumed = false;
        displayStallSince = 0L;
        micGate.onTransientPause();
        releaseExternalInput();
        closeDisplayKeyboard(true);
        displayInput.cancelPen();
        displayInput.resetGestures();
        hideDisplayGestureToastImmediate();
        displayInput.cancelActiveFingers();
        if (page == UiModels.Page.KEYBOARD || page == UiModels.Page.DRAWING_TABLET) {
            if (keyboardTrackpadView != null && page == UiModels.Page.KEYBOARD) {
                keyboardTrackpadView.abortVibeSafety();
                stopVibeMicStandby();
                keyboardTrackpadView.onDeactivated();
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
        closeQrScanner();
        super.onPause();
    }

    @Override
    protected void onStop() {
        if (!isChangingConfigurations()) {
            releaseExternalInput();
            if (lanNsdDiscovery != null) {
                lanNsdDiscovery.stop();
            }
            closeDisplayKeyboard(true);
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
        DeviceLayout.applyWindowPresentation(
            this, isPhone, page == UiModels.Page.DISPLAY,
            effectiveOrientationMode(), page == UiModels.Page.KEYBOARD,
            page == UiModels.Page.DRAWING_TABLET, keyboardVibeActive);
        if (rootView != null) {
            rootView.requestApplyInsets();
        }
        if (page == UiModels.Page.DISPLAY
            && DeviceLayout.ORIENTATION_AUTO.equals(displayOrientation)
            && sessionPortraitOverride == null
            && isTransportConnected()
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
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (!hasFocus) {
            releaseExternalInput();
        } else {
            syncExternalPointerCapture();
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (event != null && isExternalKeyboardEvent(event) && !isReservedHardwareKey(event.getKeyCode())) {
            if (event.getKeyCode() == KeyEvent.KEYCODE_BACK) {
                if (isExternalPointerCaptureHeld()) {
                    pointerCaptureUserReleased = true;
                    releasePointerCaptureIfHeld();
                }
                return super.dispatchKeyEvent(event);
            }
            if (canRouteExternalInput()) {
                final int action = event.getAction();
                if (event.getKeyCode() == KeyEvent.KEYCODE_ESCAPE
                        && action == KeyEvent.ACTION_DOWN
                        && isExternalPointerCaptureHeld()) {
                    pointerCaptureUserReleased = true;
                    releaseExternalInput();
                    return true;
                }
                if (action == KeyEvent.ACTION_DOWN) {
                    sendExternalWireEvent(externalInputMapper.handleKeyEvent(
                        event.getKeyCode(), true, event.getRepeatCount() > 0,
                        externalKeyboardSwapCtrlCmd));
                    return true;
                }
                if (action == KeyEvent.ACTION_UP) {
                    sendExternalWireEvent(externalInputMapper.handleKeyEvent(
                        event.getKeyCode(), false, false,
                        externalKeyboardSwapCtrlCmd));
                    return true;
                }
            }
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (event != null && event.isFromSource(InputDevice.SOURCE_MOUSE_RELATIVE)
                && canRouteExternalInput()) {
            if (page == UiModels.Page.DISPLAY) {
                if (handleExternalMouseEvent(event, surfaceView, false, true, false)) {
                    return true;
                }
            } else if (page == UiModels.Page.KEYBOARD && keyboardTrackpadView != null) {
                if (handleExternalMouseEvent(event, keyboardTrackpadView, false, true, true)) {
                    return true;
                }
            }
        } else if (event != null && event.isFromSource(InputDevice.SOURCE_MOUSE)
                && canRouteExternalInput()
                && page == UiModels.Page.KEYBOARD
                && keyboardTrackpadView != null) {
            if (handleExternalMouseEvent(event, keyboardTrackpadView, false, false, true)) {
                return true;
            }
        }
        return super.dispatchGenericMotionEvent(event);
    }

    private boolean isExternalKeyboardEvent(KeyEvent event) {
        if (event == null || event.getDeviceId() <= 0) {
            return false;
        }
        final InputDevice device = event.getDevice();
        if (device == null || device.isVirtual()) {
            return false;
        }
        return (device.getSources() & InputDevice.SOURCE_KEYBOARD) == InputDevice.SOURCE_KEYBOARD;
    }

    private static boolean isReservedHardwareKey(int keyCode) {
        return keyCode == KeyEvent.KEYCODE_VOLUME_UP
            || keyCode == KeyEvent.KEYCODE_VOLUME_DOWN
            || keyCode == KeyEvent.KEYCODE_VOLUME_MUTE
            || keyCode == KeyEvent.KEYCODE_POWER
            || keyCode == KeyEvent.KEYCODE_CAMERA
            || keyCode == KeyEvent.KEYCODE_HEADSETHOOK;
    }

    private static boolean isExternalMouseEvent(MotionEvent event) {
        return event != null
            && (event.isFromSource(InputDevice.SOURCE_MOUSE)
                || event.isFromSource(InputDevice.SOURCE_MOUSE_RELATIVE));
    }

    private boolean isExternalInputTargetPage() {
        return page == UiModels.Page.DISPLAY || page == UiModels.Page.KEYBOARD;
    }

    private boolean isExternalInputOverlayBlocking() {
        if (qrScannerOpen || displayKeyboardActive || controlsExpanded) {
            return true;
        }
        if (settingsPressureCurveModal != null
                && settingsPressureCurveModal.getVisibility() == View.VISIBLE) {
            return true;
        }
        if (displayHudController != null && displayHudController.isMoreDrawerOpen()) {
            return true;
        }
        if (page == UiModels.Page.KEYBOARD
                && keyboardTrackpadView != null
                && keyboardTrackpadView.isModalOpen()) {
            return true;
        }
        if (!hasWindowFocus()) {
            return true;
        }
        final View focused = getCurrentFocus();
        return focused instanceof EditText;
    }

    private boolean canRouteExternalInput() {
        return externalInputEnabled
            && started
            && nativeHandle != 0L
            && isTransportConnected()
            && isExternalInputTargetPage()
            && !isExternalInputOverlayBlocking();
    }

    private void sendExternalWireEvent(ExternalInputMapper.WireInputEvent ev) {
        if (ev == null || nativeHandle == 0L) {
            return;
        }
        NativeBridge.sendInput(
            nativeHandle, ev.kind, ev.action, ev.flags,
            ev.x, ev.y, ev.dx, ev.dy, ev.keycode);
    }

    private void releaseExternalInput() {
        releasePointerCaptureIfHeld();
        final List<ExternalInputMapper.WireInputEvent> releaseEvents =
            externalInputMapper.buildReleaseAll();
        for (int i = 0; i < releaseEvents.size(); i++) {
            sendExternalWireEvent(releaseEvents.get(i));
        }
    }

    private View pointerCaptureHostView() {
        if (page == UiModels.Page.DISPLAY) {
            return surfaceView;
        }
        if (page == UiModels.Page.KEYBOARD) {
            return keyboardTrackpadView;
        }
        return null;
    }

    private boolean isExternalPointerCaptureHeld() {
        if (Build.VERSION.SDK_INT < 26) {
            return false;
        }
        if (surfaceView != null && surfaceView.hasPointerCapture()) {
            return true;
        }
        return keyboardTrackpadView != null && keyboardTrackpadView.hasPointerCapture();
    }

    private void releasePointerCaptureIfHeld() {
        pointerCaptureActive = false;
        if (Build.VERSION.SDK_INT >= 26) {
            if (surfaceView != null && surfaceView.hasPointerCapture()) {
                surfaceView.releasePointerCapture();
            }
            if (keyboardTrackpadView != null && keyboardTrackpadView.hasPointerCapture()) {
                keyboardTrackpadView.releasePointerCapture();
            }
        }
        externalInputMapper.resetRelativeOrigin();
    }

    private void syncExternalPointerCapture() {
        if (Build.VERSION.SDK_INT < 26) {
            return;
        }
        final boolean shouldCapture = canRouteExternalInput()
            && externalMouseRelativeMode
            && activityResumed
            && !pointerCaptureUserReleased;
        if (!shouldCapture) {
            if (pointerCaptureActive || isExternalPointerCaptureHeld()) {
                releasePointerCaptureIfHeld();
            }
            return;
        }
        final View host = pointerCaptureHostView();
        if (host == null || host.getVisibility() != View.VISIBLE) {
            return;
        }
        if (!host.hasPointerCapture()) {
            if (!host.hasFocus()) {
                host.requestFocus();
            }
            externalInputMapper.resetRelativeOrigin();
            host.requestPointerCapture();
        }
        pointerCaptureActive = true;
    }

    private void attachCapturedPointerListener(View host, boolean primaryScreen) {
        if (Build.VERSION.SDK_INT < 26 || host == null) {
            return;
        }
        host.setOnCapturedPointerListener((view, event) -> {
            if (!canRouteExternalInput() || !externalMouseRelativeMode) {
                releasePointerCaptureIfHeld();
                return false;
            }
            return handleExternalMouseEvent(event, view, true, true, primaryScreen);
        });
    }

    private boolean handleExternalMouseEvent(MotionEvent event,
                                             View targetView,
                                             boolean coordsAreViewLocal,
                                             boolean isDirectDelta,
                                             boolean primaryScreen) {
        if (event == null || targetView == null) {
            return false;
        }
        final int action = event.getActionMasked();
        final float width = targetView.getWidth();
        final float height = targetView.getHeight();
        float localX = event.getX();
        float localY = event.getY();
        if (!isDirectDelta && !coordsAreViewLocal) {
            targetView.getLocationInWindow(tmpSurfaceLoc);
            localX -= tmpSurfaceLoc[0];
            localY -= tmpSurfaceLoc[1];
        }
        final boolean hasPos = !isDirectDelta && !externalMouseRelativeMode
            && width > 0f && height > 0f;
        final boolean relative = isDirectDelta || externalMouseRelativeMode;

        switch (action) {
            case MotionEvent.ACTION_HOVER_ENTER:
                externalInputMapper.resetRelativeOrigin();
                return true;
            case MotionEvent.ACTION_HOVER_EXIT:
                externalInputMapper.resetRelativeOrigin();
                return false;
            case MotionEvent.ACTION_HOVER_MOVE:
            case MotionEvent.ACTION_MOVE: {
                final ExternalInputMapper.WireInputEvent moveEv =
                    externalInputMapper.handleMousePositionOrDelta(
                        localX, localY, width, height, isDirectDelta, relative, primaryScreen);
                sendExternalWireEvent(moveEv);
                final List<ExternalInputMapper.WireInputEvent> btnEvents =
                    externalInputMapper.handleMouseButtonsChanged(
                        event.getButtonState(), hasPos, localX, localY, width, height,
                        relative, primaryScreen);
                for (int i = 0; i < btnEvents.size(); i++) {
                    sendExternalWireEvent(btnEvents.get(i));
                }
                return true;
            }
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_BUTTON_PRESS:
            case MotionEvent.ACTION_BUTTON_RELEASE: {
                if (hasPos) {
                    sendExternalWireEvent(externalInputMapper.handleMouseAbsoluteMove(
                        localX, localY, width, height, primaryScreen));
                }
                final List<ExternalInputMapper.WireInputEvent> btnEvents =
                    externalInputMapper.handleMouseButtonsChanged(
                        event.getButtonState(), hasPos, localX, localY, width, height,
                        relative, primaryScreen);
                for (int i = 0; i < btnEvents.size(); i++) {
                    sendExternalWireEvent(btnEvents.get(i));
                }
                return true;
            }
            case MotionEvent.ACTION_SCROLL: {
                final float hScroll = event.getAxisValue(MotionEvent.AXIS_HSCROLL);
                final float vScroll = event.getAxisValue(MotionEvent.AXIS_VSCROLL);
                sendExternalWireEvent(externalInputMapper.handleMouseScroll(
                    hScroll, vScroll, hasPos, localX, localY, width, height,
                    relative, false, primaryScreen));
                return true;
            }
            case MotionEvent.ACTION_CANCEL:
                sendExternalWireEvent(externalInputMapper.releaseAllMouseButtons());
                return true;
            default:
                return false;
        }
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        if (qrScannerOpen) {
            closeQrScanner();
            return;
        }
        if (settingsPressureCurveModal != null
                && settingsPressureCurveModal.getVisibility() == View.VISIBLE) {
            settingsPressureCurveModal.closeModal();
            return;
        }
        if (page == UiModels.Page.DIAGNOSTICS) {
            navigate(diagnosticsReturnPage);
            return;
        }
        if (page == UiModels.Page.ABOUT || page == UiModels.Page.SETTINGS) {
            returnFromSettings();
            return;
        }
        if (page == UiModels.Page.PC_MODES) {
            navigate(UiModels.Page.HOME);
            return;
        }
        if (page == UiModels.Page.DISPLAY && displayKeyboardActive) {
            closeDisplayKeyboard(true);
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
        pageHost = new FrameLayout(this);
        shellContainer.addView(pageHost, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
    }

    private boolean isWideLayout() {
        return DeviceLayout.windowWidthDp(this) >= 600f;
    }

    private void refreshThemePalette() {
        palette = StudioDrawables.palette(this);
        shellContainer.setBackgroundColor(palette.canvas);
        if (displayTransitionSpinner != null) {
            displayTransitionSpinner.setIndeterminateTintList(ColorStateList.valueOf(palette.accent));
        }
        if (displayGestureToastDot != null) {
            displayGestureToastDot.setBackground(StudioDrawables.circleDot(palette.accent));
        }
        if (displayHudController != null) {
            displayHudController.updatePalette(palette);
        }
        if (displayKeyboardOverlay != null) {
            displayKeyboardOverlay.updatePalette(palette);
        }
        if (keyboardTrackpadView != null) {
            keyboardTrackpadView.applyThemeAndSafeInsets(
                palette, safeInsets.left, safeInsets.top, safeInsets.right, safeInsets.bottom);
        }
        lastStructureKey = "";
        renderAll();
        applyChromeInsets();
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

    private void syncAccessoryPreemptionPolicy() {
        if (accessoryLink != null) {
            final boolean protectLan = lanSessionActive
                && !LanClientPolicy.shouldPreemptLanForUsbAoa(
                    wiredFirst, true, lanIsUsbIp, lanUserInitiated);
            accessoryLink.setAutoStartSuspended(protectLan);
        }
    }

    private String activeTransportTag() {
        if (lanSessionActive) {
            if (LanClientPolicy.isLanTransport(lanActiveTransport)
                    || "lan_connecting".equals(lanActiveTransport)) {
                return lanActiveTransport;
            }
            return lanIsUsbIp ? "lan_usb_ip_udp_fec" : "lan_udp_fec";
        }
        if (link.state == AccessoryLink.State.CONNECTED) {
            return "usb";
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
        final boolean hideActive = isTransportConnected();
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

    private void handleRemoveRecentHostById(String id, String name) {
        StudioDialogs.showConfirmDialog(
            this, palette,
            "移除设备",
            "确定从列表中移除「" + name + "」吗？",
            "移除", true, () -> {
                final List<UiModels.RecentHostRecord> current =
                    UiModels.parseRecentHostsJson(recentHostsJson);
                recentHostsJson = UiModels.serializeRecentHosts(
                    UiModels.removeRecentHost(current, id));
                prefs.edit().putString(KEY_RECENT_HOSTS, recentHostsJson).apply();
                lastStructureKey = "";
                renderAll();
                showToast("已移除「" + name + "」");
            });
    }

    private void handleLinkLost(AccessoryLink.Snapshot nextSnapshot) {
        if (lanSessionActive) {
            return;
        }
        defaultConnectModeController.resetSession();
        clearPendingMirrorAutoEnter();
        final boolean calm = nextSnapshot.state == AccessoryLink.State.DISCONNECTED
            && ("peer_disconnected".equals(nextSnapshot.message)
                || "user_disconnected".equals(nextSnapshot.message));
        if (page == UiModels.Page.KEYBOARD) {
            resetTelemetryOnly();
            if (calm || !autoReconnect) {
                clearKeyboardReconnectState();
                sendReleaseAllAndCancel();
                navigate(UiModels.Page.HOME, false);
                if ("peer_disconnected".equals(nextSnapshot.message)) {
                    showToast("电脑端已主动断开连接");
                }
            } else {
                beginKeyboardAutoReconnect(false);
            }
        } else {
            if (page == UiModels.Page.DISPLAY) {
                closeDisplayKeyboard(true);
            }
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
        hostSupportsTextInput = false;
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
        releaseExternalInput();
        displayInput.resetSession();
        hideDisplayGestureToastImmediate();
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
        if (isTransportConnected() && started && nativeHandle != 0L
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

    private void persistModeOrder() {
        if (prefs != null) {
            prefs.edit()
                .putString(KEY_MODE_ORDER, modeOrderController.serialize())
                .putBoolean(KEY_MODES_GRID_LAYOUT, modeOrderController.isGridLayout())
                .apply();
        }
    }

    private String currentStableHostId() {
        final UiModels.ResolvedUsbHostIdentity host = activeHostIdentity();
        return host != null ? DefaultConnectModePolicy.normalizeHostId(host.id) : "";
    }

    private String currentActiveModeIdForUi() {
        if (!isTransportConnected()) {
            return "";
        }
        if (currentWorkMode == 3) {
            return UiModels.WORK_MODE_MIRROR_DISPLAY;
        }
        if (currentWorkMode == 4) {
            return UiModels.WORK_MODE_DRAWING_TABLET;
        }
        if (currentWorkMode == 2) {
            return UiModels.WORK_MODE_KEYBOARD_TRACKPAD;
        }
        if (frameReady) {
            return UiModels.WORK_MODE_EXTEND_DISPLAY;
        }
        return "";
    }

    private void loadPerHostModeMemory() {
        if (prefs == null) {
            return;
        }
        final String raw = prefs.getString(KEY_PER_HOST_MODE_MEMORY, "{}");
        if (raw == null || raw.trim().isEmpty()) {
            return;
        }
        try {
            final JSONObject obj = new JSONObject(raw);
            final java.util.Iterator<String> keys = obj.keys();
            while (keys.hasNext()) {
                final String hostId = keys.next();
                final JSONObject entry = obj.optJSONObject(hostId);
                if (entry == null) {
                    continue;
                }
                final String pref = entry.optString("pref", "");
                if (!pref.isEmpty()) {
                    perHostModeMemory.setHostDefaultPreference(hostId, pref);
                }
                final String last = entry.optString("last", "");
                final boolean vibe = entry.optBoolean("vibe", false);
                if (!last.isEmpty()) {
                    perHostModeMemory.recordModeOutcome(
                        hostId,
                        vibe && DefaultConnectModePolicy.MODE_KEYBOARD_TRACKPAD.equals(last)
                            ? DefaultConnectModePolicy.MODE_VIBE_CODING
                            : last,
                        true);
                }
            }
        } catch (Exception ignored) {
            // Corrupt preference JSON safely falls back to empty memory.
        }
    }

    private void savePerHostModeMemory() {
        if (prefs == null) {
            return;
        }
        try {
            final JSONObject obj = new JSONObject(prefs.getString(KEY_PER_HOST_MODE_MEMORY, "{}"));
            final String hostId = currentStableHostId();
            if (!hostId.isEmpty()) {
                final JSONObject entry = obj.optJSONObject(hostId) != null
                    ? obj.optJSONObject(hostId)
                    : new JSONObject();
                final String last = perHostModeMemory.getLastSuccessfulWorkMode(hostId);
                final boolean vibe = perHostModeMemory.wasLastModeVibeLayout(hostId);
                final String hostPref = perHostModeMemory.getHostDefaultPreference(hostId, "");
                if (!hostPref.isEmpty()) {
                    entry.put("pref", hostPref);
                }
                if (!last.isEmpty()) {
                    entry.put("last", last);
                    entry.put("vibe", vibe);
                }
                obj.put(hostId, entry);
            }
            prefs.edit().putString(KEY_PER_HOST_MODE_MEMORY, obj.toString()).apply();
        } catch (Exception ignored) {
        }
    }

    private List<MobileWorkspaceModel.HudActionId> loadSavedHudPrimaryActions() {
        final List<MobileWorkspaceModel.HudActionId> out = new ArrayList<>();
        if (prefs == null) {
            return out;
        }
        final String raw = prefs.getString(KEY_HUD_PRIMARY_ACTIONS, "");
        if (raw == null || raw.trim().isEmpty()) {
            return out;
        }
        final String[] parts = raw.split(",");
        final MobileWorkspaceModel.HudActionId[] all = MobileWorkspaceModel.HudActionId.values();
        for (int i = 0; i < parts.length; i++) {
            final String id = parts[i].trim();
            for (int j = 0; j < all.length; j++) {
                if (all[j].id.equals(id) && all[j] != MobileWorkspaceModel.HudActionId.DISCONNECT) {
                    out.add(all[j]);
                    break;
                }
            }
        }
        return out;
    }

    private void saveHudPrimaryActions(List<MobileWorkspaceModel.HudActionId> actions) {
        if (prefs == null) {
            return;
        }
        final StringBuilder sb = new StringBuilder();
        if (actions != null) {
            for (int i = 0; i < actions.size(); i++) {
                final MobileWorkspaceModel.HudActionId action = actions.get(i);
                if (action == null || action == MobileWorkspaceModel.HudActionId.DISCONNECT) {
                    continue;
                }
                if (sb.length() > 0) {
                    sb.append(',');
                }
                sb.append(action.id);
            }
        }
        prefs.edit().putString(KEY_HUD_PRIMARY_ACTIONS, sb.toString()).apply();
    }

    private boolean hasKnownHostForReturn() {
        if (isTransportConnected()) {
            return true;
        }
        if (!mergedLanHosts.isEmpty()) {
            return true;
        }
        return !visibleRecentHosts().isEmpty();
    }

    private void openSettingsFrom(UiModels.Page originPage,
                                  String scrollSection,
                                  MobileWorkspaceModel.SettingsGroup group,
                                  String itemId) {
        settingsReturnTracker.recordEntry(
            originPage.name(),
            currentStableHostId(),
            scrollSection,
            currentActiveModeIdForUi(),
            originPage == UiModels.Page.DISPLAY
                || originPage == UiModels.Page.KEYBOARD
                || originPage == UiModels.Page.DRAWING_TABLET);
        if (group != null) {
            settingsGroup = group;
            expandedPhoneGroup = group;
        }
        settingsHighlightedItemId = itemId != null ? itemId : "";
        resetSettingsRightScrollOnRebuild = true;
        navigate(UiModels.Page.SETTINGS);
    }

    private void returnFromSettings() {
        final MobileWorkspaceModel.ReturnDestination dest = settingsReturnTracker.resolveReturn(
            hasKnownHostForReturn(),
            isTransportConnected(),
            isTransportConnected() ? "" : "当前会话已结束，已返回对应电脑卡片");
        settingsHighlightedItemId = "";
        if (!dest.explanation.isEmpty()) {
            showToast(dest.explanation);
        }
        UiModels.Page target = UiModels.Page.HOME;
        try {
            target = UiModels.Page.valueOf(dest.page);
        } catch (Exception ignored) {
            target = UiModels.Page.HOME;
        }
        if (target == UiModels.Page.SETTINGS || target == UiModels.Page.ABOUT) {
            target = UiModels.Page.HOME;
        }
        navigate(target);
    }

    private void showInputShareInfoDialog() {
        StudioDialogs.showConfirmDialog(
            this, palette,
            "键鼠共享需要独立授权",
            DefaultConnectModePolicy.NOTICE_INPUT_SHARE_REQUIRES_CONSENT
                + "\n\n请在电脑端与本机完成独立授权和验证后再启用键鼠共享。",
            "我知道了", false, () -> {});
    }

    private void openDisplayModePicker() {
        controlsExpanded = false;
        releaseExternalInput();
        updateDisplayHudState();
        final List<StudioDialogs.OptionItem> items = new ArrayList<>();
        items.add(new StudioDialogs.OptionItem(
            currentWorkMode == 1 ? "扩展副屏（当前）" : "扩展副屏",
            false,
            () -> {
                if (currentWorkMode != 1) {
                    toggleMirrorModeInSession();
                }
            }));
        if (hostSupportsMirrorDisplay) {
            items.add(new StudioDialogs.OptionItem(
                currentWorkMode == 3 ? "镜像主屏（当前）" : "镜像主屏",
                false,
                () -> {
                    if (currentWorkMode != 3) {
                        toggleMirrorModeInSession();
                    }
                }));
        }
        if (!isPhone && hostSupportsStylusPen) {
            items.add(new StudioDialogs.OptionItem(
                "数位板", false, this::enterDrawingTabletMode));
        }
        items.add(new StudioDialogs.OptionItem(
            "键盘与触控板", false, this::enterKeyboardTrackpadMode));
        items.add(new StudioDialogs.OptionItem(
            MobileWorkspaceModel.VIBE_CODING_TITLE + "（快捷入口）",
            false, this::enterVibeCodingQuickEntry));
        items.add(new StudioDialogs.OptionItem(
            "键鼠共享（需独立授权）", false, this::showInputShareInfoDialog));
        StudioDialogs.showOptionsDialog(
            this, palette, "切换工作模式", "选择要切换的工作模式", items);
    }

    private void recordLastWorkMode(String workMode) {
        final String raw = workMode != null ? workMode.trim() : "";
        final String normalized = DefaultConnectModePolicy.normalizeLastWorkMode(raw);
        if (normalized.isEmpty()) {
            return;
        }
        final String hostId = currentStableHostId();
        boolean changed = false;
        if (!normalized.equals(lastWorkMode)) {
            lastWorkMode = normalized;
            if (prefs != null) {
                prefs.edit().putString(KEY_LAST_WORK_MODE, normalized).apply();
            }
            changed = true;
        }
        if (!hostId.isEmpty() && perHostModeMemory.recordModeOutcome(hostId, raw, true)) {
            perHostModeMemoryRevision++;
            savePerHostModeMemory();
            changed = true;
        }
        modeOrderController.recordUsage(raw);
        if (changed && page == UiModels.Page.HOME) {
            lastStructureKey = "";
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
        if (nativeHandle != 0L) {
            NativeBridge.setWorkMode(nativeHandle, 3);
        }
        final boolean mirrorFrameAlreadyReady =
            frameReady && engine != null && engine.workMode == 3;
        if (mirrorFrameAlreadyReady) {
            clearPendingMirrorAutoEnter();
            recordLastWorkMode(DefaultConnectModePolicy.MODE_MIRROR_DISPLAY);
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
        if (page != UiModels.Page.HOME && page != UiModels.Page.PC_MODES) {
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
            recordLastWorkMode(DefaultConnectModePolicy.MODE_MIRROR_DISPLAY);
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
        final String hostId = currentStableHostId();
        final String hostPref = perHostModeMemory.getHostDefaultPreference(
            hostId, defaultConnectMode);
        final String hostLast = perHostModeMemory.getLastSuccessfulWorkMode(hostId);
        final String effectiveLast = !hostLast.isEmpty() ? hostLast : lastWorkMode;
        final boolean hostLastVibe = !hostLast.isEmpty()
            && perHostModeMemory.wasLastModeVibeLayout(hostId);
        final DefaultConnectModePolicy.Decision decision = defaultConnectModeController.evaluate(
            true,
            sessionReady,
            frameReady,
            page == UiModels.Page.HOME,
            hostPref,
            effectiveLast,
            hostSupportsMirrorDisplay,
            hostSupportsStylusPen,
            isPhone,
            false,
            false,
            hostLastVibe,
            null,
            hostId);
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
            if (decision.openVibeLayout) {
                enterVibeCodingQuickEntry();
            } else {
                enterKeyboardTrackpadMode();
            }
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

    private void enterVibeCodingQuickEntry() {
        if (!lanSessionActive && link.state == AccessoryLink.State.ERROR) {
            accessoryLink.retry();
            return;
        }
        if (isDisconnected()) {
            triggerReconnect();
            return;
        }
        if (!isTransportConnected()) {
            showToast("请先通过 USB 或局域网连接电脑");
            return;
        }
        clearKeyboardReconnectState();
        defaultConnectModeController.markConsumedForCurrentSession();
        if (nativeHandle != 0L) {
            NativeBridge.setWorkMode(nativeHandle, 2);
            keyboardWorkModeLastSentAt = System.currentTimeMillis();
        }
        suppressVibeAutoMicPrompt = true;
        try {
            navigate(UiModels.Page.KEYBOARD);
            if (keyboardTrackpadView != null) {
                keyboardTrackpadView.openLayoutMode(KeyboardTrackpadView.LAYOUT_VIBE);
            }
        } finally {
            suppressVibeAutoMicPrompt = false;
        }
        recordLastWorkMode(DefaultConnectModePolicy.MODE_VIBE_CODING);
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
        if (isTransportConnected() && !isDisconnected()) {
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
        if (isTransportConnected() && !isDisconnected()) {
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
        displayTransitionOverlay.setBackgroundColor(Color.parseColor("#151413"));
        displayTransitionOverlay.setClickable(true);
        displayTransitionOverlay.setFocusable(true);
        displayTransitionOverlay.setVisibility(View.GONE);

        final LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setGravity(Gravity.CENTER_HORIZONTAL);

        displayTransitionSpinner = new ProgressBar(this);
        displayTransitionSpinner.setIndeterminate(true);
        displayTransitionSpinner.setIndeterminateTintList(ColorStateList.valueOf(palette.accent));
        final int spinnerSize = dp(36);
        content.addView(displayTransitionSpinner, new LinearLayout.LayoutParams(spinnerSize, spinnerSize));

        displayTransitionTitleView = new TextView(this);
        displayTransitionTitleView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f);
        displayTransitionTitleView.setTypeface(Typeface.DEFAULT_BOLD);
        displayTransitionTitleView.setTextColor(Color.parseColor("#F4F4F6"));
        displayTransitionTitleView.setSingleLine(true);
        displayTransitionTitleView.setEllipsize(TextUtils.TruncateAt.END);
        final LinearLayout.LayoutParams titleLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        titleLp.topMargin = dp(12);
        content.addView(displayTransitionTitleView, titleLp);

        displayTransitionSubtitleView = new TextView(this);
        displayTransitionSubtitleView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        displayTransitionSubtitleView.setTextColor(Color.parseColor("#AEACA8"));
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
        final boolean shouldShow = transitionMaskEnabled
            && (page == UiModels.Page.DISPLAY)
            && displayTransition.isVisible();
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

    private void toggleDisplayKeyboard() {
        if (displayKeyboardActive) {
            closeDisplayKeyboard(true);
            return;
        }
        controlsExpanded = false;
        displayKeyboardActive = true;
        releaseExternalInput();
        if (displayKeyboardOverlay != null) {
            final UiModels.ResolvedUsbHostIdentity host = activeHostIdentity();
            displayKeyboardOverlay.syncHostOs(host.os, handshakeHostOs);
            displayKeyboardOverlay.applyKeyboardHeight();
            displayKeyboardOverlay.setVisibility(View.VISIBLE);
        }
        updateDisplayHudState();
    }

    private void closeDisplayKeyboard(boolean releaseKeys) {
        final boolean wasActive = displayKeyboardActive
            || (displayKeyboardOverlay != null && displayKeyboardOverlay.getVisibility() == View.VISIBLE);
        displayKeyboardActive = false;
        if (displayKeyboardOverlay != null) {
            displayKeyboardOverlay.setVisibility(View.GONE);
            displayKeyboardOverlay.resetKeys();
        }
        if (wasActive && releaseKeys && nativeHandle != 0L) {
            NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
                KeyboardLayout.HID_FLAG_RELEASE_ALL, 0f, 0f, 0f, 0f, 0);
        }
        updateDisplayHudState();
    }

    private void toggleShowFpsFromHud() {
        showFps = !showFps;
        prefs.edit().putBoolean(KEY_SHOW_FPS, showFps).apply();
        updateDisplayHudState();
    }

    private void toggleMirrorModeInSession() {
        if (!hostSupportsMirrorDisplay) {
            showToast("请将电脑端升级至最新版本以启用镜像主屏");
            return;
        }
        closeDisplayKeyboard(true);
        final int nextMode = (currentWorkMode == 3) ? 1 : 3;
        final long baselineKeyframesRendered = (engine != null) ? engine.decoderKeyframesRendered : 0L;
        final long baselineDecoderOpens = (engine != null) ? engine.decoderOpens : 0L;
        final long baselineWorkModeAckRevision = (engine != null) ? engine.workModeAckRevision : 0L;
        currentWorkMode = nextMode;
        lastDisplayWorkMode = nextMode;
        markPendingWorkMode(nextMode);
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

    private void handleSelectWorkModeById(String modeId) {
        if (UiModels.WORK_MODE_EXTEND_DISPLAY.equals(modeId)
                || UiModels.WORK_MODE_MIRROR_DISPLAY.equals(modeId)) {
            if (!lanSessionActive && link.state == AccessoryLink.State.ERROR) {
                accessoryLink.retry();
                return;
            }
            if (isDisconnected()) {
                triggerReconnect();
                return;
            }
            if (isTransportConnected()) {
                final boolean mirror = UiModels.WORK_MODE_MIRROR_DISPLAY.equals(modeId);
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
        if (UiModels.WORK_MODE_KEYBOARD_TRACKPAD.equals(modeId)) {
            if (!lanSessionActive && link.state == AccessoryLink.State.ERROR) {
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
        if (UiModels.WORK_MODE_DRAWING_TABLET.equals(modeId)) {
            if (!lanSessionActive && link.state == AccessoryLink.State.ERROR) {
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
        displayRecoveryWatchdog.reset(System.currentTimeMillis());
        displayStallSince = 0L;
        displayReconnectBaselineRendered = 0L;
        displayReconnectSawTransition = false;
        displayAutoReconnectAttempted = false;
        displayOrientationReconnectPending = false;
        displayAutoReconnectAt = 0L;
    }

    private void switchOrReconnectUsb() {
        displayAutoReconnectPolicy.resetForNewLinkOrManualReconnect();
        if (lanSessionActive) {
            stopLanSession(false);
        }
        if (accessoryLink != null) {
            accessoryLink.reconnect();
        } else {
            stopSession();
        }
    }

    private void triggerReconnect() {
        codecChangedWhileConnected = false;
        refreshChangedWhileConnected = false;
        resolutionChangedWhileConnected = false;
        safeAreaChangedWhileConnected = false;
        orientationChangedWhileConnected = false;
        reportDisplayMetrics();
        syncPreferredResolutionToNative();
        final String sessionStage = engine != null ? engine.session : "";
        if (lanSessionActive) {
            if (started && nativeHandle != 0L && NativeBridge.reconnectSession(nativeHandle)) {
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
            }
            return;
        }
        if (LanClientPolicy.shouldUseInPlaceUsbReconnect(
                false, link.state == AccessoryLink.State.CONNECTED, started, sessionStage)
                && nativeHandle != 0L) {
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
        stopSession();
        if (accessoryLink != null) {
            accessoryLink.retry();
        }
    }

    private void resetSessionUiState() {
        codecChangedWhileConnected = false;
        refreshChangedWhileConnected = false;
        resolutionChangedWhileConnected = false;
        safeAreaChangedWhileConnected = false;
        orientationChangedWhileConnected = false;
        sessionPortraitOverride = null;
        pendingQuickLaunchExtend = false;
        lanStreamingTrustRefreshed = false;
        handler.removeCallbacks(autoRotateReconnect);
        defaultConnectModeController.resetSession();
        closeDisplayKeyboard(true);
        displayAutoReconnectPolicy.resetForNewLinkOrManualReconnect();
        resetDisplayStallWatchdog();
        resetTelemetryOnly();
        if (UiModels.shouldReturnHomeOnDisconnect(
                keepAlivePageKey(), false, true, false, false)) {
            if (page == UiModels.Page.DRAWING_TABLET && drawingTabletView != null) {
                drawingTabletView.onDeactivated();
            }
            navigate(UiModels.Page.HOME, false);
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
        if (lanSessionActive && engine != null) {
            if (LanClientPolicy.isLanTransport(engine.transport)) {
                lanActiveTransport = engine.transport;
                lanConnecting = false;
            }
            final boolean snapUsbIp =
                engine.lanIsUsbIp || LanClientPolicy.isUsbTransport(engine.transport);
            if (snapUsbIp != lanIsUsbIp
                    && (snapUsbIp || LanClientPolicy.isLanTransport(engine.transport))) {
                lanIsUsbIp = snapUsbIp;
                syncAccessoryPreemptionPolicy();
            }
            if (engine.lanHostName != null && !engine.lanHostName.isEmpty()) {
                lanTargetHostName = engine.lanHostName;
            }
            if (engine.lanFingerprint != null && !engine.lanFingerprint.isEmpty()) {
                lanTargetFingerprint = engine.lanFingerprint;
            }
            if (engine.hasClientSupportsHevc444) {
                clientSupportsHevc444 = engine.clientSupportsHevc444;
            }
            if ("streaming".equals(engine.session)) {
                lanConnecting = false;
                lanStatusNotice = "";
                if (!lanStreamingTrustRefreshed) {
                    lanStreamingTrustRefreshed = true;
                    refreshLanHosts();
                }
            } else if ("failed".equals(engine.session)
                    || "disconnected".equals(engine.session)
                    || "stopped".equals(engine.session)) {
                final String errCode = engine.lanError != null ? engine.lanError : "";
                final String errDetail = engine.error != null ? engine.error : "";
                final boolean needPair = (errCode + " " + errDetail).toLowerCase(Locale.US).contains("pairing_required");
                final String friendlyErr = LanClientPolicy.formatLanError(errCode, errDetail, lanTargetIp);
                final String failedIp = lanTargetIp;
                final int failedPort = lanTargetPort;
                final String failedName = lanTargetHostName;
                final String failedFp = lanTargetFingerprint;
                final boolean shouldEvict = LanClientPolicy.shouldEvictOnLanError(errCode, errDetail);
                lanSessionActive = false;
                lanConnecting = false;
                lanIsUsbIp = false;
                lanUserInitiated = false;
                lanActiveTransport = "none";
                lanTargetFingerprint = "";
                started = false;
                lanStatusNotice = friendlyErr;
                if (accessoryLink != null && !accessoryLink.isManualHold()
                        && accessoryLink.hasAttachedAccessory()) {
                    // Keep USB in manualHold on LAN failure so we do not bounce back into a stuck cable.
                    accessoryLink.disconnectSession();
                }
                syncAccessoryPreemptionPolicy();
                if (shouldEvict) {
                    evictStaleLanHost(failedIp, failedFp);
                }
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
            syncBackgroundKeepAlive();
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
                        keyboardTrackpadView.abortVibeSafety(false);
                        stopVibeMicStandby();
                        vibeMicStartFailed = false;
                        keyboardTrackpadView.releaseAllTouchBarModifiers();
                    }
                    if ("peer_disconnected".equals(engine.failure) || !autoReconnect) {
                        clearKeyboardReconnectState();
                        sendReleaseAllAndCancel();
                        navigate(UiModels.Page.HOME, false);
                        if ("peer_disconnected".equals(engine.failure)) {
                            showToast("电脑端已主动断开连接");
                        }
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
                if (!lanSessionActive && started && !NativeBridge.isRunning(nativeHandle)) {
                    started = false;
                }
                pendingQuickLaunchExtend = false;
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
                hostSupportsTextInput = false;
                applyWindowColorMode();
                displayInput.clearCanvasTouch();
                fps = 0;
                rxFps = 0;
                dropRatePct = 0.0;
                bitrateMbps = 0.0;
                decodeAvgMs = -1.0;
                linkRttMs = -1.0;
                applyWindowPreferredRefreshRate(0.0f);
                final long nowMs = System.currentTimeMillis();
                final boolean reconnectPending =
                    displayAutoReconnectAttempted || displayOrientationReconnectPending;
                final boolean reconnectGrace = UiModels.isDisplayReconnectGraceActive(
                    displayAutoReconnectAttempted,
                    displayOrientationReconnectPending,
                    displayAutoReconnectAt,
                    nowMs,
                    DISPLAY_RECONNECT_FALLBACK_MS);
                if (reconnectPending && !reconnectGrace) {
                    displayAutoReconnectAttempted = false;
                    displayOrientationReconnectPending = false;
                    displayAutoReconnectAt = 0L;
                    displayReconnectSawTransition = false;
                }
                if (UiModels.shouldReturnHomeOnDisconnect(
                        keepAlivePageKey(), false, true, false, reconnectGrace)) {
                    if (page == UiModels.Page.DISPLAY) {
                        closeDisplayKeyboard(true);
                        resetDisplayStallWatchdog();
                    }
                    if (page == UiModels.Page.DRAWING_TABLET) {
                        if (drawingTabletView != null) {
                            drawingTabletView.onDeactivated();
                        }
                        sendReleaseAllAndCancel();
                    }
                    syncTouchCapture();
                    navigate(UiModels.Page.HOME, false);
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
                if (pendingQuickLaunchExtend
                        && (page == UiModels.Page.HOME || page == UiModels.Page.PC_MODES)) {
                    pendingQuickLaunchExtend = false;
                    currentWorkMode = 1;
                    lastDisplayWorkMode = 1;
                    markPendingWorkMode(1);
                    defaultConnectModeController.markActiveSessionConsumed();
                    recordLastWorkMode(DefaultConnectModePolicy.MODE_EXTEND_DISPLAY);
                    if (nativeHandle != 0L) {
                        NativeBridge.setWorkMode(nativeHandle, 1);
                    }
                    resetDisplayStallWatchdog();
                    navigate(UiModels.Page.DISPLAY);
                    return;
                }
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
                final boolean reconnectPending =
                    displayAutoReconnectAttempted || displayOrientationReconnectPending;
                final boolean reconnectGrace = UiModels.isDisplayReconnectGraceActive(
                    displayAutoReconnectAttempted,
                    displayOrientationReconnectPending,
                    displayAutoReconnectAt,
                    nowMs,
                    DISPLAY_RECONNECT_FALLBACK_MS);
                if (reconnectPending && !reconnectGrace) {
                    closeDisplayKeyboard(true);
                    resetDisplayStallWatchdog();
                    frameReady = false;
                    applyWindowPreferredRefreshRate(0.0f);
                    syncTouchCapture();
                    navigate(UiModels.Page.HOME, false);
                    return;
                }
                if (!activityResumed || !surfaceAttached || sessionPaused) {
                    displayStallSince = 0L;
                    displayRecoveryWatchdog.reset(nowMs);
                    displayAutoReconnectPolicy.clearHealthyWindow();
                } else if (reconnectPending) {
                    if (!sessionStreaming || renderedNow < displayReconnectBaselineRendered) {
                        displayReconnectSawTransition = true;
                    }
                    final boolean recovered = sessionStreaming && renderedNow > 0L &&
                        (displayReconnectSawTransition ||
                         renderedNow > displayReconnectBaselineRendered) &&
                        (fps > 0 || renderedNow != displayRecoveryWatchdog.getLastRenderedObserved());
                    if (recovered) {
                        displayRecoveryWatchdog.reset(nowMs);
                        displayStallSince = 0L;
                        displayAutoReconnectAttempted = false;
                        displayOrientationReconnectPending = false;
                        displayAutoReconnectAt = 0L;
                        displayReconnectSawTransition = false;
                    } else if (!reconnectGrace) {
                        closeDisplayKeyboard(true);
                        resetDisplayStallWatchdog();
                        frameReady = false;
                        applyWindowPreferredRefreshRate(0.0f);
                        navigate(UiModels.Page.HOME, false);
                        return;
                    }
                } else {
                    final DisplayRecoveryWatchdog.Sample wdSample =
                        new DisplayRecoveryWatchdog.Sample();
                    wdSample.nowMs = nowMs;
                    wdSample.isLanTransport = LanClientPolicy.isLanTransport(activeTransportTag());
                    wdSample.isStreaming = sessionStreaming;
                    wdSample.inForegroundWithSurface = true;
                    wdSample.workMode = engine.workMode > 0 ? engine.workMode : currentWorkMode;
                    wdSample.fps = fps;
                    wdSample.framesReceived = receivedNow;
                    wdSample.framesDroppedWaitingKeyframe = engine.framesDropped + engine.decoderDropped;
                    wdSample.framesSubmitted = engine.decoderSubmitted;
                    wdSample.framesRendered = renderedNow;
                    wdSample.lanUnrecoverable = engine.lanUnrecoverable;
                    wdSample.decoderRecoveries = engine.decoderRecoveries;
                    wdSample.waitingForKeyframe = "awaiting_first_idr".equals(engine.session);

                    final boolean renderDead =
                        displayRecoveryWatchdog.evaluateRenderDead(wdSample);

                    final DisplayAutoReconnectPolicy.Sample arSample =
                        new DisplayAutoReconnectPolicy.Sample();
                    arSample.nowMs = nowMs;
                    arSample.isStreaming = sessionStreaming;
                    arSample.inForegroundWithSurface = true;
                    arSample.reconnectPending = false;
                    arSample.renderDead = renderDead;
                    arSample.renderActive = (fps > 0);
                    arSample.framesRendered = renderedNow;
                    arSample.decoderRecoveries = engine.decoderRecoveries;
                    displayAutoReconnectPolicy.observeRenderSample(arSample);

                    if (sessionStreaming) {
                        displayStallSince = 0L;
                        if (renderDead) {
                            if (!displayAutoReconnectPolicy.consumeAutoReconnectAttempt(autoReconnect)) {
                                resetDisplayStallWatchdog();
                                frameReady = false;
                                applyWindowPreferredRefreshRate(0.0f);
                                syncTouchCapture();
                                navigate(UiModels.Page.HOME, false);
                                return;
                            }
                            displayAutoReconnectAttempted = true;
                            displayAutoReconnectAt = nowMs;
                            displayReconnectBaselineRendered = renderedNow;
                            displayReconnectSawTransition = false;
                            triggerReconnect();
                            return;
                        }
                    } else {
                        if (displayStallSince == 0L) {
                            displayStallSince = nowMs;
                        }
                        final boolean sessionReconnecting =
                            "reconnecting".equals(engine.session) || "connecting".equals(engine.session);
                        final long stallLimit = (sessionReconfiguring || sessionReconnecting)
                            ? 6000L : DISPLAY_DISCONNECTED_TIMEOUT_MS;
                        if (nowMs - displayStallSince >= stallLimit) {
                            resetDisplayStallWatchdog();
                            frameReady = false;
                            applyWindowPreferredRefreshRate(0.0f);
                            syncTouchCapture();
                            navigate(UiModels.Page.HOME, false);
                            return;
                        }
                    }
                }
            }
            syncTouchCapture();
        } else {
            if (!lanSessionActive && !started && pendingDescriptor != null
                    && surface != null && surface.isValid()) {
                startSession();
            }
            syncBackgroundAudioKeepAlive(false);
            final long nowMs = System.currentTimeMillis();
            final boolean reconnectPending =
                displayAutoReconnectAttempted || displayOrientationReconnectPending;
            final boolean reconnectGrace = UiModels.isDisplayReconnectGraceActive(
                displayAutoReconnectAttempted,
                displayOrientationReconnectPending,
                displayAutoReconnectAt,
                nowMs,
                DISPLAY_RECONNECT_FALLBACK_MS);
            if (reconnectPending && !reconnectGrace) {
                displayAutoReconnectAttempted = false;
                displayOrientationReconnectPending = false;
                displayAutoReconnectAt = 0L;
                displayReconnectSawTransition = false;
            }
            if (UiModels.shouldReturnHomeOnDisconnect(
                    keepAlivePageKey(), false, false, false, reconnectGrace)) {
                if (page == UiModels.Page.DISPLAY) {
                    closeDisplayKeyboard(true);
                    resetDisplayStallWatchdog();
                }
                if (page == UiModels.Page.DRAWING_TABLET) {
                    if (drawingTabletView != null) {
                        drawingTabletView.onDeactivated();
                    }
                    sendReleaseAllAndCancel();
                }
                navigate(UiModels.Page.HOME, false);
                return;
            }
        }
        renderAll();
    }

    private String keepAlivePageKey() {
        if (page == UiModels.Page.DISPLAY) {
            return "display";
        }
        if (page == UiModels.Page.KEYBOARD) {
            return "keyboard";
        }
        if (page == UiModels.Page.DRAWING_TABLET) {
            return "drawing_tablet";
        }
        if (page == UiModels.Page.PC_MODES) {
            return "modes";
        }
        return "home";
    }

    private void syncBackgroundKeepAlive() {
        final BackgroundKeepAlivePolicy.Input input = new BackgroundKeepAlivePolicy.Input();
        input.linkConnected = isTransportConnected() && !isDisconnected();
        input.sessionStage = engine != null ? engine.session : "";
        input.page = keepAlivePageKey();
        input.workMode = (engine != null && engine.workMode > 0) ? engine.workMode : currentWorkMode;
        input.audioActive = engine != null && engine.audioActive;
        input.audioPlaybackEnabled = audioPlayback;
        input.transport = activeTransportTag();
        input.hostName = input.linkConnected ? activeHostIdentity().name : "";
        final BackgroundKeepAlivePolicy.Plan plan = BackgroundKeepAlivePolicy.evaluate(input);
        if (plan.mediaSessionWanted && activityResumed
                && Build.VERSION.SDK_INT >= 33 && !askedNotificationPermission) {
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
        backgroundAudioKeeper.syncKeepAlive(this, plan, activityResumed);
    }

    private void syncBackgroundAudioKeepAlive(boolean active) {
        if (!active) {
            backgroundAudioKeeper.syncKeepAlive(
                this,
                BackgroundKeepAlivePolicy.evaluate(new BackgroundKeepAlivePolicy.Input()),
                activityResumed);
            return;
        }
        syncBackgroundKeepAlive();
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
        if (parsed.hasClientSupportsHevc444) {
            clientSupportsHevc444 = parsed.clientSupportsHevc444;
        }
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
            hostSupportsTextInput = parsed.hostSupportsTextInput;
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
            } else if ((parsed.workMode == 1 || parsed.workMode == 3)
                    && page == UiModels.Page.DISPLAY && frameReady) {
                recordLastWorkMode(parsed.workMode == 3
                    ? DefaultConnectModePolicy.MODE_MIRROR_DISPLAY
                    : DefaultConnectModePolicy.MODE_EXTEND_DISPLAY);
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
        navigate(target, true);
    }

    private void navigate(UiModels.Page target, boolean animate) {
        final UiModels.Page previousPage = page;
        final boolean leavingDisplay = (page == UiModels.Page.DISPLAY && target != UiModels.Page.DISPLAY);
        final boolean leavingKeyboard = (page == UiModels.Page.KEYBOARD && target != UiModels.Page.KEYBOARD);
        final boolean enteringKeyboard = (page != UiModels.Page.KEYBOARD && target == UiModels.Page.KEYBOARD);
        final boolean leavingTablet =
            (page == UiModels.Page.DRAWING_TABLET && target != UiModels.Page.DRAWING_TABLET);
        final boolean enteringTablet =
            (page != UiModels.Page.DRAWING_TABLET && target == UiModels.Page.DRAWING_TABLET);
        controlsExpanded = false;
        if (target == UiModels.Page.DIAGNOSTICS) {
            diagnosticsCopiedFlag = false;
        } else {
            diagnosticsInspectTarget = null;
        }
        if (target != UiModels.Page.SETTINGS && target != UiModels.Page.ABOUT) {
            settingsResolutionExpanded = false;
            settingsRefreshExpanded = false;
            settingsDefaultConnectExpanded = false;
            settingsDownloadGuideExpanded = false;
            settingsPrivacyExpanded = false;
            settingsHighlightedItemId = "";
        }
        if (target != UiModels.Page.HOME && target != UiModels.Page.PC_MODES) {
            modeReorderActive = false;
        }
        if (settingsPressureCurveModal != null
                && settingsPressureCurveModal.getVisibility() == View.VISIBLE) {
            settingsPressureCurveModal.closeModal();
        }
        if (leavingDisplay || leavingKeyboard || !isExternalInputTargetPage()) {
            releaseExternalInput();
        }
        if (leavingDisplay) {
            closeDisplayKeyboard(true);
            handler.removeCallbacks(autoRotateReconnect);
            sessionPortraitOverride = null;
            displayTransition.clear();
            syncDisplayTransitionUi();
            displayInput.resetGestures();
            hideDisplayGestureToastImmediate();
        }
        if (leavingKeyboard && keyboardTrackpadView != null) {
            keyboardTrackpadView.abortVibeSafety();
            stopVibeMicStandby();
            keyboardTrackpadView.onDeactivated();
        }
        if (leavingTablet && drawingTabletView != null) {
            drawingTabletView.onDeactivated();
        }
        if (target != UiModels.Page.HOME && target != UiModels.Page.PC_MODES) {
            clearPendingMirrorAutoEnter();
        }
        resetDisplayStallWatchdog();
        page = target;
        syncBackgroundKeepAlive();
        if (target == UiModels.Page.DISPLAY) {
            pointerCaptureUserReleased = false;
            refreshBatteryLevel(true);
        }
        if (enteringKeyboard && keyboardTrackpadView != null) {
            pointerCaptureUserReleased = false;
            keyboardTrackpadView.onActivated();
            if (keyboardVibeActive) {
                vibeMicStartFailed = false;
                startVibeMicStandbyIfEligible(!suppressVibeAutoMicPrompt);
            }
        }
        if (enteringTablet && drawingTabletView != null) {
            drawingTabletView.onActivated();
        }
        syncTouchCapture();
        DeviceLayout.applyWindowPresentation(
            this, isPhone, page == UiModels.Page.DISPLAY,
            effectiveOrientationMode(), page == UiModels.Page.KEYBOARD,
            page == UiModels.Page.DRAWING_TABLET, keyboardVibeActive);
        final boolean shellPageSwap = (target == UiModels.Page.HOME
            || target == UiModels.Page.PC_MODES
            || target == UiModels.Page.SETTINGS
            || target == UiModels.Page.DIAGNOSTICS
            || target == UiModels.Page.ABOUT);
        lastStructureKey = "";
        renderAll();
        applyChromeInsets();
        applyDisplayViewport();
        if (animate && previousPage != target && shellPageSwap && !reduceMotion && pageHost != null) {
            UiModels.animateCardSwap(pageHost);
        } else if (pageHost != null) {
            pageHost.animate().cancel();
            pageHost.setAlpha(1f);
            pageHost.setScaleX(1f);
            pageHost.setScaleY(1f);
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
                displayInput.resetGestures();
                hideDisplayGestureToastImmediate();
                displayInput.cancelPen();
                displayInput.clearFingerContacts();
            }
            if (active) {
                syncDisplayTrackpadTuning();
            }
            if (nativeHandle != 0L) {
                NativeBridge.setTouchEnabled(nativeHandle, active);
            }
        }
        syncExternalPointerCapture();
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
        if (isTransportConnected()) {
            codecChangedWhileConnected = true;
        }
        lastStructureKey = "";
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
        if (isTransportConnected() && established && !hostSupportsStreamQuality) {
            showToast("当前电脑端版本暂不支持实时画质切换");
        }
        lastStructureKey = "";
        renderAll();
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
        if (isTransportConnected() && established && !hostSupportsStreamQuality) {
            showToast("当前电脑端版本暂不支持最高码率调节");
        }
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
        if (isTransportConnected() && established && !hostSupportsColorProfile) {
            showToast("当前电脑端版本暂不支持色彩模式切换");
        }
        lastStructureKey = "";
        renderAll();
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
                && isTransportConnected() && established && !hostSupportsHdr10) {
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
        lastStructureKey = "";
        renderAll();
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
        if (isTransportConnected()) {
            refreshChangedWhileConnected = true;
        }
        lastStructureKey = "";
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
        if (preferredResolution.equals(normalized)) {
            return;
        }
        preferredResolution = normalized;
        prefs.edit().putString(KEY_RESOLUTION, normalized).apply();
        syncPreferredResolutionToNative();
        if (isTransportConnected()) {
            resolutionChangedWhileConnected = true;
        }
        lastStructureKey = "";
        renderAll();
    }

    private void showCustomResolutionDialog() {
        StudioDialogs.showCustomResolutionDialog(
            this, palette, customWidth, customHeight, (w, h) ->
                applyCustomResolution(String.valueOf(w), String.valueOf(h)));
    }

    private void applyCustomResolution(String rawWText, String rawHText) {
        final int rawW;
        final int rawH;
        try {
            rawW = Integer.parseInt(rawWText);
            rawH = Integer.parseInt(rawHText);
        } catch (NumberFormatException ignored) {
            showToast("请输入有效的正整数宽高");
            return;
        }
        if (rawW <= 0 || rawH <= 0) {
            showToast("请输入有效的正整数宽高");
            return;
        }
        final int landW = Math.max(rawW, rawH) & ~1;
        final int landH = Math.min(rawW, rawH) & ~1;
        if (landW < 640 || landW > 3840 || landH < 480 || landH > 2160) {
            showToast("范围需在 640–3840 × 480–2160 之间");
            return;
        }
        if ((double) landW / (double) landH > 3.5) {
            showToast("长宽比不能超过 3.5:1");
            return;
        }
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
        syncPreferredResolutionToNative();
        if (changed && isTransportConnected()) {
            resolutionChangedWhileConnected = true;
        }
        lastStructureKey = "";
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
        if (isTransportConnected()) {
            safeAreaChangedWhileConnected = true;
        }
        lastStructureKey = "";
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
            page == UiModels.Page.DRAWING_TABLET, keyboardVibeActive);
        if (isTransportConnected()) {
            orientationChangedWhileConnected = true;
        }
        lastStructureKey = "";
        renderAll();
    }

    private void applyDisplayOrientationSwitch() {
        handler.removeCallbacks(autoRotateReconnect);
        DeviceLayout.applyWindowPresentation(
            this, isPhone, page == UiModels.Page.DISPLAY,
            effectiveOrientationMode(), page == UiModels.Page.KEYBOARD,
            page == UiModels.Page.DRAWING_TABLET, keyboardVibeActive);
        reportDisplayMetrics();
        syncPreferredResolutionToNative();
        if (isTransportConnected() && started && nativeHandle != 0L) {
            displayOrientationReconnectPending = true;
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
        if (displayKeyboardOverlay != null) {
            displayKeyboardOverlay.setSafePadding(
                Math.max(dp(14f), vp.safeLeftPx + dp(6f)),
                Math.max(dp(14f), vp.safeRightPx + dp(6f)),
                Math.max(dp(10f), vp.safeBottomPx + dp(6f)));
            displayKeyboardOverlay.applyKeyboardHeight();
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
        if (pageHost != null) {
            pageHost.setPadding(
                safeInsets.left,
                safeInsets.top,
                safeInsets.right,
                safeInsets.bottom);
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
        if (qrScannerView != null) {
            qrScannerView.applySafeInsets(
                safeInsets.left, safeInsets.top, safeInsets.right, safeInsets.bottom);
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
        final boolean hasMicPerm = Build.VERSION.SDK_INT < Build.VERSION_CODES.M
            || checkSelfPermission(Manifest.permission.RECORD_AUDIO)
                == PackageManager.PERMISSION_GRANTED;
        final boolean connected = isTransportConnected()
            && engine != null && "streaming".equals(engine.session);
        keyboardTrackpadView.updateVibeSessionState(
            connected,
            engine != null && engine.micDriverUnavailable,
            engine != null && engine.micHostAck,
            hasMicPerm,
            vibeMicStandbyActive);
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
        final boolean wide = isWideLayout();
        final String structureKey = palette.dark + "|" + palette.accent + "|" + wide + "|" + page.name()
            + "|" + effectiveLinkState().name() + "|" + link.state.name()
            + "|" + activeTransportTag()
            + "|" + (accessoryLink != null && accessoryLink.hasAttachedAccessory())
            + "|" + (accessoryLink != null ? accessoryLink.attachedHostSerial() : "")
            + "|" + (accessoryLink != null ? accessoryLink.attachedHostDescription() : "")
            + "|" + frameReady + "|" + isDisconnected()
            + "|" + (engine != null && engine.failure != null ? engine.failure : "")
            + "|" + hostSupportsMirrorDisplay + "|" + hostSupportsStylusPen
            + "|" + currentWorkMode + "|" + modesGridLayout
            + "|" + modeOrderController.serialize()
            + "|" + modeReorderActive + "|" + hostSwitcherExpanded
            + "|" + lastWorkMode + "|" + perHostModeMemoryRevision
            + "|" + settingsCategory.name()
            + "|" + (expandedPhoneCategory != null ? expandedPhoneCategory.name() : "none")
            + "|" + settingsGroup.name()
            + "|" + (expandedPhoneGroup != null ? expandedPhoneGroup.name() : "none")
            + "|" + settingsHighlightedItemId
            + "|" + settingsResolutionExpanded + "|" + settingsRefreshExpanded
            + "|" + settingsDefaultConnectExpanded + "|" + settingsDownloadGuideExpanded
            + "|" + settingsPrivacyExpanded
            + "|" + (codecChangedWhileConnected || refreshChangedWhileConnected
                || resolutionChangedWhileConnected || safeAreaChangedWhileConnected
                || orientationChangedWhileConnected)
            + "|" + canvasGestureActivation + "|" + penFingerGestureString()
            + "|" + externalInputEnabled + "|" + externalMouseRelativeMode
            + "|" + externalKeyboardSwapCtrlCmd
            + "|" + host.id + "|" + host.name + "|" + host.os
            + "|" + recentHostsJson.hashCode()
            + "|" + lanScanning + "|" + lanFecMode + "|" + lanIsUsbIp + "|" + lanStatusNotice.hashCode()
            + "|" + mergedLanHosts.size()
            + "|" + isPhone
            + "|" + updateSnapshot.state.name()
            + "|" + (updateSnapshot.manifest != null ? updateSnapshot.manifest.version : "")
            + "|" + updateSnapshot.signatureMismatch
            + "|" + updateSnapshot.errorMessage.hashCode()
            + "|" + updateAutoCheck
            + "|" + updateMirrorPrefix.hashCode();
        if (!structureKey.equals(lastStructureKey)) {
            lastStructureKey = structureKey;
            rebuildShellViews();
            applyChromeInsets();
        }
        updateShellLiveValues();
    }

    private void updateDisplayHudState() {
        if (displayHudController != null) {
            final String transportTag = activeTransportTag();
            final boolean isLan = LanClientPolicy.isLanTransport(transportTag);
            final double effRtt = (isLan && engine != null && engine.lanRttMs >= 0.0)
                ? engine.lanRttMs : linkRttMs;
            final double effLoss = (isLan && engine != null)
                ? Math.max(engine.lanLossPct, dropRatePct) : dropRatePct;
            final boolean hudFault = isDisconnected()
                || (!lanSessionActive && link.state == AccessoryLink.State.ERROR);
            displayHudController.setFaultState(
                hudFault, hudFault ? "连接异常，点击立即重试" : "");
            displayHudController.update(
                controlsExpanded, resolveEffectivePortrait(),
                currentWorkMode == 3, displayKeyboardActive,
                hostSupportsMirrorDisplay,
                hostSupportsClipboardSync, penOnlyMode,
                micActive, micMuted,
                showFps, transportTag, fps, rxFps, bitrateMbps,
                HdrDisplayPolicy.formatCodecWithBitDepth(activeCodec, activePixelFormat, activeDynamicRange),
                activeResolution, effLoss,
                effRtt, decodeAvgMs, batteryLevel);
        }
        if (displayKeyboardOverlay != null && page == UiModels.Page.DISPLAY) {
            final UiModels.ResolvedUsbHostIdentity host = activeHostIdentity();
            displayKeyboardOverlay.syncHostOs(host.os, handshakeHostOs);
        }
        if (controlsExpanded || (displayHudController != null && displayHudController.isMoreDrawerOpen())) {
            releaseExternalInput();
        } else {
            syncExternalPointerCapture();
        }
    }

    private void rebuildShellViews() {
        if (pageHost == null) {
            return;
        }
        int savedHomeScrollY = 0;
        int savedNavScrollY = 0;
        int savedRightScrollY = 0;
        int savedPhoneScrollY = 0;
        if (page == UiModels.Page.HOME) {
            final View homeScrollView = pageHost.findViewWithTag(HomeSection.TAG_HOME_SCROLL);
            if (homeScrollView instanceof ScrollView) {
                savedHomeScrollY = homeScrollView.getScrollY();
            }
        } else if (page == UiModels.Page.SETTINGS || page == UiModels.Page.ABOUT) {
            final View navView = pageHost.findViewWithTag(SettingsSection.TAG_TABLET_NAV_SCROLL);
            if (navView instanceof ScrollView) {
                savedNavScrollY = navView.getScrollY();
            }
            final View rightView = pageHost.findViewWithTag(SettingsSection.TAG_TABLET_RIGHT_SCROLL);
            if (rightView instanceof ScrollView) {
                savedRightScrollY = rightView.getScrollY();
            }
            final View phoneView = pageHost.findViewWithTag(SettingsSection.TAG_PHONE_ACCORDION_SCROLL);
            if (phoneView instanceof ScrollView) {
                savedPhoneScrollY = phoneView.getScrollY();
            }
        }
        if (resetSettingsRightScrollOnRebuild) {
            savedRightScrollY = 0;
            resetSettingsRightScrollOnRebuild = false;
        }
        pageHost.removeAllViews();
        final boolean wide = isWideLayout();
        if (page == UiModels.Page.HOME) {
            final View homeView = HomeSection.buildPcListScreen(
                this, palette, wide, buildPcListState(), homeCallbacks());
            pageHost.addView(homeView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            final int restoreHomeY = savedHomeScrollY;
            if (restoreHomeY > 0) {
                homeView.post(() -> {
                    final View v = homeView.findViewWithTag(HomeSection.TAG_HOME_SCROLL);
                    if (v instanceof ScrollView) v.scrollTo(0, restoreHomeY);
                });
            }
        } else if (page == UiModels.Page.PC_MODES) {
            final ScrollView scroll = new ScrollView(this);
            scroll.setFillViewport(true);
            scroll.setVerticalScrollBarEnabled(false);
            scroll.setBackgroundColor(palette.canvas);
            scroll.addView(
                HomeSection.buildPcModesScreen(
                    this, palette, wide, buildModesState(), homeCallbacks()),
                new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            pageHost.addView(scroll, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        } else if (page == UiModels.Page.SETTINGS || page == UiModels.Page.ABOUT) {
            if (page == UiModels.Page.ABOUT) {
                settingsCategory = UiModels.SettingsCategory.ABOUT;
                expandedPhoneCategory = UiModels.SettingsCategory.ABOUT;
                settingsGroup = MobileWorkspaceModel.SettingsGroup.GENERAL;
                expandedPhoneGroup = MobileWorkspaceModel.SettingsGroup.GENERAL;
                settingsHighlightedItemId = "update";
            }
            final View settingsView = SettingsSection.buildScreen(
                this, palette, wide, buildSettingsState(), settingsCallbacks());
            pageHost.addView(settingsView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            final int restoreNavY = savedNavScrollY;
            final int restoreRightY = savedRightScrollY;
            final int restorePhoneY = savedPhoneScrollY;
            if (restoreNavY > 0 || restoreRightY > 0 || restorePhoneY > 0) {
                settingsView.post(() -> {
                    if (restoreNavY > 0) {
                        final View v = settingsView.findViewWithTag(SettingsSection.TAG_TABLET_NAV_SCROLL);
                        if (v instanceof ScrollView) v.scrollTo(0, restoreNavY);
                    }
                    if (restoreRightY > 0) {
                        final View v = settingsView.findViewWithTag(SettingsSection.TAG_TABLET_RIGHT_SCROLL);
                        if (v instanceof ScrollView) v.scrollTo(0, restoreRightY);
                    }
                    if (restorePhoneY > 0) {
                        final View v = settingsView.findViewWithTag(SettingsSection.TAG_PHONE_ACCORDION_SCROLL);
                        if (v instanceof ScrollView) v.scrollTo(0, restorePhoneY);
                    }
                });
            }
        } else if (page == UiModels.Page.DIAGNOSTICS) {
            final ScrollView scroll = new ScrollView(this);
            scroll.setFillViewport(true);
            scroll.setVerticalScrollBarEnabled(false);
            scroll.setBackgroundColor(palette.canvas);
            final LinearLayout wrap = new LinearLayout(this);
            wrap.setOrientation(LinearLayout.VERTICAL);
            wrap.setGravity(Gravity.TOP | Gravity.CENTER_HORIZONTAL);
            diagnosticsSection.build(
                this, palette, wrap, wide, buildDiagnosticsData(),
                new DiagnosticsSection.Callbacks() {
                    @Override public void onBack() { navigate(diagnosticsReturnPage); }
                    @Override public void onCopyDiagnostics() { copyDiagnosticSummary(); }
                    @Override public void onRetryConnection() {
                        diagnosticsInspectTarget = null;
                        triggerReconnect();
                    }
                });
            scroll.addView(wrap, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            pageHost.addView(scroll, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        }
    }

    private void updateShellLiveValues() {
        if (page == UiModels.Page.DIAGNOSTICS) {
            diagnosticsSection.update(this, buildDiagnosticsData());
        } else if ((page == UiModels.Page.SETTINGS || page == UiModels.Page.ABOUT) && pageHost != null) {
            final DiagnosticsSection.Data diag = buildDiagnosticsData();
            final String activeTransport = ThemeTokens.resolveActiveTransport(
                diag.usbConnected, diag.lanActive);
            final ThemeTokens.StabilityLevel level = ThemeTokens.gradeStability(
                diag.connected, diag.streaming, "lan".equals(activeTransport),
                diag.fps, diag.rttMs, diag.lanLossPct, diag.framesDropped, diag.lanUnrecoverable);
            final String headline = level.title;
            final String detail;
            if (!diag.connected) {
                detail = "尚未连接电脑";
            } else {
                final String ch = diag.lanIsUsbIp
                    ? "USB 共享网络"
                    : ("lan".equals(activeTransport) ? "局域网高速直连" : "USB 有线直连");
                final String fpsStr = diag.fps > 0 ? (" · " + diag.fps + " FPS") : "";
                final String rttStr = diag.rttMs >= 0.0 ? String.format(Locale.US, " · %.1f ms", diag.rttMs) : "";
                detail = ch + fpsStr + rttStr;
            }
            SettingsSection.updateDiagnosticsSummary(
                pageHost, palette, level, headline, detail, diagnosticsCopiedFlag);
            UpdateSectionCard.updateLiveProgress(pageHost, updateSnapshot, appVersionName);
        }
    }

    private HomeSection.PcListState buildPcListState() {
        final HomeSection.PcListState state = new HomeSection.PcListState();
        state.lanScanning = lanScanning;
        state.lanStatusNotice = lanStatusNotice;
        if (updateSnapshot.hasActionableUpdate() && !isTransportConnected()) {
            state.updateBannerVersion = updateSnapshot.manifest.version;
        }
        final LanClientPolicy.HomeCardDedup dedup = new LanClientPolicy.HomeCardDedup();

        // 1. Active connected host (USB or LAN / USB-IP)
        final String activeTransport = ThemeTokens.resolveActiveTransport(
            link.state == AccessoryLink.State.CONNECTED && !lanSessionActive, lanSessionActive);
        if (!"none".equals(activeTransport)) {
            final UiModels.ResolvedUsbHostIdentity host = activeHostIdentity();
            final boolean isLan = "lan".equals(activeTransport);
            final boolean activeIsUsbIp = isLan
                && (lanIsUsbIp || LanClientPolicy.isUsbTransport(lanActiveTransport));
            final double rtt = (isLan && engine != null && engine.lanRttMs >= 0.0)
                ? engine.lanRttMs : linkRttMs;
            final String rttStr = rtt >= 0.0 ? String.format(Locale.US, " · %.1f ms", rtt) : "";
            final String fpsStr = (frameReady && fps > 0) ? (" · " + fps + "Hz") : "";
            final String addrLine = isLan
                ? (!lanTargetIp.isEmpty()
                    ? (lanTargetIp + ":" + lanTargetPort)
                    : LanClientPolicy.formatTransportLabel(lanActiveTransport))
                : "USB 直连通道";
            final boolean isLanConnecting = isLan && (lanConnecting || "lan_connecting".equals(lanActiveTransport));
            final boolean usbSessionDisconnected = !isLan && isDisconnected();
            final boolean usbSessionFailed = usbSessionDisconnected
                && (link.state == AccessoryLink.State.ERROR
                    || (engine != null && engine.failure != null && !engine.failure.isEmpty()));
            final String statusLine = frameReady
                ? ("已就绪" + fpsStr + rttStr)
                : (isLan
                    ? (isLanConnecting
                        ? "正在连接…"
                        : (activeIsUsbIp ? "USB 共享网络已连接 · 准备中" : "局域网已连接 · 准备中"))
                    : (usbSessionDisconnected
                        ? (usbSessionFailed ? "连接异常 · 点击重连" : "会话已断开 · 点击重连")
                        : "USB 已连接 · 准备中"));
            state.pcs.add(new HomeSection.PcCardItem(
                host.id, host.name, host.os, isLan ? "lan" : "usb",
                isLan ? lanTargetIp : "", isLan ? lanTargetPort : 0,
                isLan ? lanTargetFingerprint : "",
                !usbSessionDisconnected, true, !usbSessionDisconnected,
                addrLine, statusLine, false, activeIsUsbIp));
            dedup.record(
                isLan ? "lan" : "usb",
                host.id,
                isLan ? lanTargetIp : "",
                isLan ? lanTargetFingerprint : "",
                host.name);
        } else if (!lanSessionActive
                && (isDisconnected() || link.state == AccessoryLink.State.ERROR)) {
            final UiModels.ResolvedUsbHostIdentity host = activeHostIdentity();
            final boolean hasUsbToShow = accessoryLink == null
                || accessoryLink.hasAttachedAccessory()
                || !UiModels.PRIMARY_USB_HOST_ID.equals(host.id)
                || link.state == AccessoryLink.State.ERROR
                || !"user_disconnected".equals(link.message);
            if (hasUsbToShow) {
                final String statusLine = (link.state == AccessoryLink.State.ERROR)
                    ? "连接异常 · 点击重连"
                    : "已断开 · 点击重连";
                state.pcs.add(new HomeSection.PcCardItem(
                    host.id, host.name, host.os, "usb",
                    "", 0, "", false, true, false,
                    "上次连接记录", statusLine, false, false));
                dedup.record("usb", host.id, "", "", host.name);
            }
        }

        // 1b. Physically attached USB AOA accessory (kept visible even during active LAN)
        if (accessoryLink != null && accessoryLink.hasAttachedAccessory()) {
            final UiModels.ResolvedUsbHostIdentity usbHost = UiModels.resolveUsbHostIdentity(
                accessoryLink.attachedHostSerial(),
                accessoryLink.attachedHostDescription(),
                handshakeHostOs);
            if (!dedup.shouldSkipUsbStandby(usbHost.id, usbHost.name)) {
                final boolean usbOnline = lanSessionActive
                    || (link.state != AccessoryLink.State.AUTHORIZING
                        && link.state != AccessoryLink.State.ERROR);
                final String statusLine;
                if (lanSessionActive) {
                    statusLine = "USB 已插入 · 点击切换";
                } else if (link.state == AccessoryLink.State.AUTHORIZING) {
                    statusLine = "等待 USB 授权…";
                } else if (link.state == AccessoryLink.State.ERROR) {
                    statusLine = "连接异常 · 点击重连";
                } else {
                    statusLine = "USB 已连接 · 点击重连";
                }
                state.pcs.add(new HomeSection.PcCardItem(
                    usbHost.id, usbHost.name, usbHost.os, "usb",
                    "", 0, "", usbOnline, true, false,
                    "USB 直连通道", statusLine, false, false));
                dedup.record("usb", usbHost.id, "", "", usbHost.name);
            }
        }

        // 2. Discovered & trusted LAN hosts (never hidden by USB card with the same host name)
        for (int i = 0; i < mergedLanHosts.size(); i++) {
            final LanClientPolicy.LanHostEntry entry = mergedLanHosts.get(i);
            if (entry == null) continue;
            if (dedup.shouldSkipLanHost(entry.ip, entry.fingerprint)) {
                continue;
            }
            final String lanId = !entry.fingerprint.isEmpty()
                ? ("lan:" + entry.fingerprint) : ("lan:" + entry.ip);
            dedup.record("lan", lanId, entry.ip, entry.fingerprint, entry.hostName);
            final String addrLine;
            if (!entry.ip.isEmpty()) {
                addrLine = entry.ip + ":" + entry.port;
            } else if (entry.fingerprint.length() > 10) {
                addrLine = "指纹 " + entry.fingerprint.substring(0, 10);
            } else {
                addrLine = "已配对主机";
            }
            final boolean isUsbIpHost = entry.online && entry.isUsbIp;
            final String statusLine;
            if (entry.online) {
                if (isUsbIpHost) {
                    statusLine = entry.trusted
                        ? "USB 共享网络在线 · 已配对"
                        : "USB 共享网络 · 点击配对";
                } else {
                    statusLine = entry.trusted
                        ? "局域网在线 · 已配对"
                        : "待配对 · 点击输入 6 位码";
                }
            } else {
                statusLine = "离线";
            }
            state.pcs.add(new HomeSection.PcCardItem(
                lanId,
                entry.hostName,
                entry.osTag,
                "lan",
                entry.ip,
                entry.port,
                entry.fingerprint,
                entry.online,
                entry.trusted,
                false,
                addrLine,
                statusLine,
                false,
                isUsbIpHost));
        }

        // 3. Offline recent hosts (channel-scoped deduplication)
        final List<UiModels.HostDeviceItem> recents = visibleRecentHosts();
        for (int i = 0; i < recents.size(); i++) {
            final UiModels.HostDeviceItem r = recents.get(i);
            final boolean isLan = r.id.startsWith("lan:");
            final String rChannel = isLan ? "lan" : "usb";
            if (dedup.shouldSkipRecentHost(rChannel, r.id, r.name)) {
                continue;
            }
            dedup.record(rChannel, r.id, "", "", r.name);
            final boolean usbDisconnectedHint = !isLan
                && (isDisconnected() || link.state == AccessoryLink.State.ERROR);
            state.pcs.add(new HomeSection.PcCardItem(
                r.id, r.name, r.os, rChannel,
                "", 0, "",
                false, true, false,
                "上次连接记录", usbDisconnectedHint ? "已断开 · 点击重连" : "离线", true));
        }

        int online = 0;
        for (int i = 0; i < state.pcs.size(); i++) {
            if (state.pcs.get(i).online) {
                online++;
            }
        }
        state.onlineCount = online;
        state.totalCount = state.pcs.size();
        state.isPhone = isPhone;
        state.orderedModeIds.addAll(modeOrderController.orderedIds());
        state.modeReorderActive = modeReorderActive;
        state.modeOrderCustomized = modeOrderController.isUserCustomized();
        state.hostSwitcherExpanded = hostSwitcherExpanded;
        state.hostSupportsMirror = hostSupportsMirrorDisplay;
        state.hostSupportsStylus = hostSupportsStylusPen;
        state.hostConnected = isTransportConnected();
        state.frameReady = frameReady;
        state.usbLinkState = link.state.name();
        state.activeModeId = currentActiveModeIdForUi();
        final String activeHostId = currentStableHostId();
        final String lastForHost = perHostModeMemory.getLastSuccessfulWorkMode(activeHostId);
        final String effectiveLast = !lastForHost.isEmpty() ? lastForHost : lastWorkMode;
        final String recMode = DefaultConnectModePolicy.recommendedQuickAction(isPhone, effectiveLast);
        if (isPhone) {
            state.continueActionLabel = "选择工作模式";
        } else if (!lastForHost.isEmpty()
                && perHostModeMemory.wasLastModeVibeLayout(activeHostId)
                && DefaultConnectModePolicy.MODE_KEYBOARD_TRACKPAD.equals(lastForHost)) {
            state.continueActionLabel = "继续 " + MobileWorkspaceModel.VIBE_CODING_TITLE;
        } else if (!recMode.isEmpty()) {
            final String recTitle = DefaultConnectModePolicy.workModeTitle(recMode);
            state.continueActionLabel = !lastForHost.isEmpty() ? ("继续" + recTitle) : recTitle;
        }
        return state;
    }

    private HomeSection.ModesState buildModesState() {
        final HomeSection.ModesState s = new HomeSection.ModesState();
        final UiModels.ResolvedUsbHostIdentity host = activeHostIdentity();
        s.pcName = !selectedPcNameForModes.isEmpty() ? selectedPcNameForModes : host.name;
        s.activeTransport = ThemeTokens.resolveActiveTransport(
            link.state == AccessoryLink.State.CONNECTED && !lanSessionActive, lanSessionActive);
        s.lanIsUsbIp = "lan".equals(s.activeTransport)
            && (lanIsUsbIp || LanClientPolicy.isUsbTransport(activeTransportTag()));
        s.connected = !"none".equals(s.activeTransport);
        if (s.connected) {
            if (currentWorkMode == 3) {
                s.activeModeId = UiModels.WORK_MODE_MIRROR_DISPLAY;
            } else if (currentWorkMode == 4) {
                s.activeModeId = UiModels.WORK_MODE_DRAWING_TABLET;
            } else if (currentWorkMode == 2) {
                s.activeModeId = UiModels.WORK_MODE_KEYBOARD_TRACKPAD;
            } else if (frameReady) {
                s.activeModeId = UiModels.WORK_MODE_EXTEND_DISPLAY;
            }
        }
        s.refreshSummary = !activeResolution.isEmpty()
            ? activeResolution
            : UiModels.refreshDisplayName(preferredRefreshHz);
        s.threeFingerEnabled = threeFingerGesture;
        s.macFourFingerEnabled = macFourFingerGesture;
        s.gridLayout = modesGridLayout;
        s.hostSupportsMirror = hostSupportsMirrorDisplay;
        s.hostSupportsStylus = hostSupportsStylusPen;
        s.hostSupportsClipboardSync = hostSupportsClipboardSync;
        s.fps = fps;
        s.isPhone = isPhone;
        s.modeReorderActive = modeReorderActive;
        s.modeOrderCustomized = modeOrderController.isUserCustomized();
        s.orderedModeIds.addAll(modeOrderController.orderedIds());
        return s;
    }

    private String penFingerGestureString() {
        return penOnlyMode + "|" + canvasGesturesEnabled;
    }

    private SettingsSection.State buildSettingsState() {
        final SettingsSection.State s = new SettingsSection.State();
        s.activeCategory = settingsCategory;
        s.expandedPhoneCategory = expandedPhoneCategory;
        s.activeGroup = settingsGroup;
        s.expandedPhoneGroup = expandedPhoneGroup;
        s.highlightedItemId = settingsHighlightedItemId;
        s.resolutionExpanded = settingsResolutionExpanded;
        s.refreshExpanded = settingsRefreshExpanded;
        s.defaultConnectExpanded = settingsDefaultConnectExpanded;
        s.downloadGuideExpanded = settingsDownloadGuideExpanded;
        s.privacyExpanded = settingsPrivacyExpanded;
        s.pendingReconnect = codecChangedWhileConnected || refreshChangedWhileConnected
            || resolutionChangedWhileConnected || safeAreaChangedWhileConnected
            || orientationChangedWhileConnected;
        s.resolutionKey = preferredResolution;
        s.customWidth = customWidth;
        s.customHeight = customHeight;
        s.refreshHz = preferredRefreshHz;
        s.codec = preferredCodec;
        s.streamQuality = streamQualityPreset;
        s.maxBitrateMbps = maxBitrateMbps;
        s.colorProfile = colorProfileMode;
        s.dynamicRange = dynamicRangeMode;
        s.supports10Bit = clientSupportsHevcMain10;
        s.supportsHdr10 = clientSupportsHdr10Display;
        s.isConnected = isTransportConnected();
        s.hostSupportsHdr10 = hostSupportsHdr10;
        s.safeAreaMode = safeAreaMode;
        s.orientationMode = displayOrientation;
        s.transitionMaskEnabled = transitionMaskEnabled;
        s.defaultConnectMode = defaultConnectMode;
        s.lastWorkMode = lastWorkMode;
        s.lanFecLevel = lanFecMode;
        s.wiredFirst = wiredFirst;
        s.autoReconnect = autoReconnect;
        s.usbAutoLaunch = usbAutoLaunch;
        s.trackpadSpeed = trackpadSpeed;
        s.scrollSpeed = trackpadScrollSpeed;
        s.threeFingerGesture = threeFingerGesture;
        s.macFourFingerGesture = macFourFingerGesture;
        s.hapticsEnabled = keyboardHaptics;
        s.externalInputEnabled = externalInputEnabled;
        s.externalMouseRelativeMode = externalMouseRelativeMode;
        s.externalKeyboardSwapCtrlCmd = externalKeyboardSwapCtrlCmd;
        s.pressureCurveSummary = PressureCurve.modeLabel(pressureCurveConfig.mode);
        s.stylusOnly = penOnlyMode;
        s.penFingerGesture = canvasGesturesEnabled;
        s.canvasGestureActivation = canvasGestureActivation;
        s.audioPlayback = audioPlayback;
        s.micNoiseSuppression = micNoiseSuppression;
        s.clipboardSync = clipboardSyncReceive;
        s.accentPreset = StudioDrawables.loadAccentPreset(this);
        s.accentCustomHex = StudioDrawables.loadAccentCustomHex(this);
        s.appearanceMode = StudioDrawables.loadAppearanceMode(this);
        s.showFpsBadge = showFps;
        s.reduceMotion = reduceMotion;
        final DiagnosticsSection.Data diag = buildDiagnosticsDataForActive();
        final String activeTransport = ThemeTokens.resolveActiveTransport(
            diag.usbConnected, diag.lanActive);
        s.stabilityLevel = ThemeTokens.gradeStability(
            diag.connected, diag.streaming, "lan".equals(activeTransport),
            diag.fps, diag.rttMs, diag.lanLossPct, diag.framesDropped, diag.lanUnrecoverable);
        s.stabilityHeadline = s.stabilityLevel.title;
        if (!diag.connected) {
            s.stabilityDetail = "尚未连接电脑";
        } else {
            final String ch = diag.lanIsUsbIp
                ? "USB 共享网络"
                : ("lan".equals(activeTransport) ? "局域网高速直连" : "USB 有线直连");
            final String fpsStr = diag.fps > 0 ? (" · " + diag.fps + " FPS") : "";
            final String rttStr = diag.rttMs >= 0.0 ? String.format(Locale.US, " · %.1f ms", diag.rttMs) : "";
            s.stabilityDetail = ch + fpsStr + rttStr;
        }
        s.copiedDiagnostics = diagnosticsCopiedFlag;
        s.versionName = appVersionName;
        s.versionCode = appVersionCode;
        s.packageName = appPackageName;
        s.isPhone = isPhone;
        s.updateSnapshot = updateSnapshot;
        s.updateAutoCheck = updateAutoCheck;
        s.updateMirrorPrefix = updateMirrorPrefix;
        return s;
    }

    private DiagnosticsSection.Data buildDiagnosticsData() {
        if (diagnosticsInspectTarget != null && !diagnosticsInspectTarget.activeSession) {
            final DiagnosticsSection.Data d = new DiagnosticsSection.Data();
            d.usbConnected = false;
            d.lanActive = false;
            d.connected = false;
            d.streaming = false;
            d.needsRetry = "usb".equals(diagnosticsInspectTarget.channel);
            d.retryLabel = "usb".equals(diagnosticsInspectTarget.channel) ? "重新连接 USB" : "重试连接";
            d.hostName = diagnosticsInspectTarget.name;
            d.resolution = "--";
            d.codec = "--";
            d.fps = 0;
            d.rttMs = -1.0;
            d.decodeMs = -1.0;
            d.bitrateMbps = 0.0;
            d.copied = diagnosticsCopiedFlag;
            d.clientSupportsHevc444 = clientSupportsHevc444;
            d.detailRows.add(new String[] { "目标主机", diagnosticsInspectTarget.name });
            final String targetCh = diagnosticsInspectTarget.isUsbIp
                ? "USB 共享网络"
                : ("lan".equals(diagnosticsInspectTarget.channel) ? "局域网" : "USB 直连");
            d.detailRows.add(new String[] { "通道类型", targetCh });
            d.detailRows.add(new String[] { "状态", diagnosticsInspectTarget.statusLine });
            if (!diagnosticsInspectTarget.addressLine.isEmpty()) {
                d.detailRows.add(new String[] { "地址 / 摘要", diagnosticsInspectTarget.addressLine });
            }
            d.detailRows.add(new String[] { "HEVC 4:4:4 硬件解码", clientSupportsHevc444 ? "支持" : "不支持" });
            return d;
        }
        return buildDiagnosticsDataForActive();
    }

    private DiagnosticsSection.Data buildDiagnosticsDataForActive() {
        final DiagnosticsSection.Data d = new DiagnosticsSection.Data();
        d.usbConnected = (link.state == AccessoryLink.State.CONNECTED && !lanSessionActive);
        d.lanActive = lanSessionActive;
        d.connected = d.usbConnected || d.lanActive;
        d.streaming = d.connected && engine != null && "streaming".equals(engine.session);
        d.needsRetry = !d.lanActive && (isDisconnected() || link.state == AccessoryLink.State.ERROR);
        d.retryLabel = link.state == AccessoryLink.State.ERROR ? "重试连接" : "重新连接 USB";
        d.hostName = d.connected ? activeHostIdentity().name : "未连接电脑";
        d.resolution = !activeResolution.isEmpty() ? activeResolution : "--";
        d.codec = !activeCodec.isEmpty()
            ? HdrDisplayPolicy.formatCodecWithBitDepth(activeCodec, activePixelFormat, activeDynamicRange)
            : "--";
        d.fps = fps;
        final boolean isLan = "lan".equals(ThemeTokens.resolveActiveTransport(d.usbConnected, d.lanActive));
        final String transportTag = activeTransportTag();
        d.transportTag = transportTag;
        d.lanIsUsbIp = isLan && (lanIsUsbIp || LanClientPolicy.isUsbTransport(transportTag));
        d.clientSupportsHevc444 = clientSupportsHevc444;
        d.rttMs = (isLan && engine != null && engine.lanRttMs >= 0.0) ? engine.lanRttMs : linkRttMs;
        d.decodeMs = decodeAvgMs;
        d.bitrateMbps = bitrateMbps;
        d.lanLossPct = engine != null ? engine.lanLossPct : 0.0;
        d.lanFecRecovered = engine != null ? engine.lanFecRecovered : 0L;
        d.lanUnrecoverable = engine != null ? engine.lanUnrecoverable : 0L;
        d.framesDropped = engine != null ? (engine.framesDropped + engine.decoderDropped) : 0L;
        d.copied = diagnosticsCopiedFlag;
        d.detailRows.add(new String[] {
            "传输通道",
            isLan ? LanClientPolicy.formatTransportLabel(transportTag)
                  : (d.usbConnected ? "USB AOA" : "未连接")
        });
        d.detailRows.add(new String[] { "主机名称", d.hostName });
        d.detailRows.add(new String[] { "当前分辨率", d.resolution });
        d.detailRows.add(new String[] { "视频编码", d.codec });
        d.detailRows.add(new String[] { "HEVC 4:4:4 硬件解码", clientSupportsHevc444 ? "支持" : "不支持" });
        d.detailRows.add(new String[] { "实时帧率", d.fps > 0 ? (d.fps + " FPS") : "--" });
        d.detailRows.add(new String[] { "往返延迟", d.rttMs >= 0.0 ? String.format(Locale.US, "%.1f ms", d.rttMs) : "--" });
        d.detailRows.add(new String[] { "解码耗时", d.decodeMs >= 0.0 ? String.format(Locale.US, "%.1f ms", d.decodeMs) : "--" });
        d.detailRows.add(new String[] { "实时码率", d.bitrateMbps > 0.05 ? String.format(Locale.US, "%.1f Mbps", d.bitrateMbps) : "--" });
        d.detailRows.add(new String[] { "丢帧累计", String.valueOf(d.framesDropped) });
        if (engine != null) {
            final String audioModeLabel = (engine.audioMode != null && !engine.audioMode.isEmpty())
                ? engine.audioMode : "未启用";
            d.detailRows.add(new String[] { "音频通路", audioModeLabel });
            d.detailRows.add(new String[] {
                "音频缓冲",
                engine.audioActive || !"未启用".equals(audioModeLabel)
                    ? String.format(Locale.US,
                        "%.1f / %.1f ms · 漂移 %+.0f ppm · 欠载 %d · 裁剪 %d",
                        engine.audioFillMs,
                        engine.audioTargetMs,
                        engine.audioRatePpm,
                        engine.audioUnderruns,
                        engine.audioTrims)
                    : "未启用"
            });
            final String targetCap = engine.targetBitrateKbps > 0L
                ? String.format(Locale.US, "%d kbps（客户端上限）", engine.targetBitrateKbps)
                : "自动（未设置客户端上限）";
            d.detailRows.add(new String[] {
                "目标 / 实测码率",
                String.format(Locale.US, "%s / %.1f kbps", targetCap, engine.measuredBitrateKbps)
            });
            d.detailRows.add(new String[] {
                "客户端阶段 FPS",
                String.format(Locale.US, "接收 %.1f · 提交 %.1f · 渲染 %.1f",
                    engine.clientReceiveWindowFps,
                    engine.clientSubmitWindowFps,
                    engine.clientRenderWindowFps)
            });
            d.detailRows.add(new String[] {
                "UDP 字节",
                String.format(Locale.US, "总 %d · 数据 %d · FEC %d",
                    engine.udpBytesReceived,
                    engine.udpDataBytesReceived,
                    engine.udpFecBytesReceived)
            });
            d.detailRows.add(new String[] {
                "TCP 字节",
                String.format(Locale.US, "收 %d · 发 %d · 回退帧 %d · 视频帧 %d",
                    engine.tcpBytesReceived,
                    engine.tcpBytesSent,
                    engine.tcpFallbackFrames,
                    engine.tcpVideoFrames)
            });
            d.detailRows.add(new String[] {
                "恢复 / 关键帧",
                String.format(Locale.US,
                    "KF %d(+%d) · IDR拒绝 %d(+%d) · 不可恢复 %d(+%d) · 冷却拒绝 %d · MFT不适用",
                    engine.keyframeCount,
                    engine.keyframeWindow,
                    engine.idrReject,
                    engine.idrRejectWindow,
                    engine.unrecoverable,
                    engine.unrecoverableWindow,
                    engine.idrCooldownRejects)
            });
            d.detailRows.add(new String[] {
                "恢复请求",
                String.format(Locale.US,
                    "共 %d（对端 %d / 拥塞 %d / 客户端 %d）· 完成 %d · 等待中 %d · 最长 %.1f ms",
                    engine.recoveryRequests,
                    engine.recoveryPeerRequests,
                    engine.recoveryCongestionRequests,
                    engine.recoveryClientRequests,
                    engine.recoveryCompleted,
                    engine.recoveryPending,
                    engine.recoveryMaxWaitNs / 1000000.0)
            });
            if (engine.lastDisconnectValid) {
                d.detailRows.add(new String[] {
                    "最近断开",
                    String.format(Locale.US, "%s · 第 %d 代 · %d",
                        engine.lastDisconnectReason.isEmpty() ? "unknown" : engine.lastDisconnectReason,
                        engine.lastDisconnectGeneration,
                        engine.lastDisconnectAtUnixMs)
                });
            }
            if (engine.reconnectAttempts > 0L) {
                d.detailRows.add(new String[] {
                    "重连统计",
                    String.format(Locale.US, "尝试 %d · 完成 %d · 最近 %d ms · 最长 %d ms",
                        engine.reconnectAttempts,
                        engine.reconnectCompleted,
                        engine.reconnectLastDurationMs,
                        engine.reconnectMaxDurationMs)
                });
            }
        }
        if (isLan) {
            d.detailRows.add(new String[] { "FEC 恢复包", String.valueOf(d.lanFecRecovered) });
            d.detailRows.add(new String[] { "不可恢复丢失", String.valueOf(d.lanUnrecoverable) });
        }
        return d;
    }

    private HomeSection.Callbacks homeCallbacks() {
        return new HomeSection.Callbacks() {
            @Override
            public void onOpenDiagnostics() {
                diagnosticsInspectTarget = null;
                diagnosticsReturnPage = page;
                navigate(UiModels.Page.DIAGNOSTICS);
            }

            @Override
            public void onOpenLanManualConnect() {
                showLanManualDialog("", LanClientPolicy.DEFAULT_TCP_PORT, "");
            }

            @Override
            public void onOpenLanSheetForHost(HomeSection.PcCardItem pc) {
                showLanManualDialog(
                    pc.ip,
                    pc.port > 0 ? pc.port : LanClientPolicy.DEFAULT_TCP_PORT,
                    pc.name);
            }

            @Override
            public void onScanLanQr() {
                requestScanLanQr();
            }

            @Override
            public void onReconnectUsb() {
                switchOrReconnectUsb();
            }

            @Override
            public void onOpenUpdateSettings() {
                settingsCategory = UiModels.SettingsCategory.ABOUT;
                expandedPhoneCategory = UiModels.SettingsCategory.ABOUT;
                openSettingsFrom(
                    page, "update",
                    MobileWorkspaceModel.SettingsGroup.GENERAL, "update");
            }

            @Override
            public void onOpenSettings() {
                openSettingsFrom(page, "", null, "");
            }

            @Override
            public void onRefreshHosts() {
                refreshLanHosts();
                if (!lanSessionActive && accessoryLink != null && link.state != AccessoryLink.State.CONNECTED) {
                    accessoryLink.retry();
                }
                showToast("正在扫描局域网与 USB 电脑…");
            }

            @Override
            public void onOpenPcModes(HomeSection.PcCardItem pc) {
                selectedPcNameForModes = pc.name;
                if (pc.activeSession) {
                    if (isDisconnected()) {
                        triggerReconnect();
                        return;
                    }
                    navigate(UiModels.Page.PC_MODES);
                    return;
                }
                if ("lan".equals(pc.channel) && !pc.ip.isEmpty() && pc.paired) {
                    startLanConnection(pc.ip, pc.port, "", "", pc.fingerprint, pc.name, pc.isUsbIp, true);
                    navigate(UiModels.Page.PC_MODES);
                    return;
                }
                if ("usb".equals(pc.channel) && !pc.activeSession && pc.online) {
                    switchOrReconnectUsb();
                    return;
                }
                showPcOptionsDialog(pc);
            }

            @Override
            public void onQuickLaunchPc(HomeSection.PcCardItem pc) {
                selectedPcNameForModes = pc.name;
                if (pc.activeSession) {
                    handleSelectWorkModeById(UiModels.WORK_MODE_EXTEND_DISPLAY);
                    return;
                }
                if ("lan".equals(pc.channel) && !pc.ip.isEmpty() && pc.paired) {
                    pendingQuickLaunchExtend = true;
                    startLanConnection(pc.ip, pc.port, "", "", pc.fingerprint, pc.name, pc.isUsbIp, true);
                    return;
                }
                if ("usb".equals(pc.channel) && !pc.activeSession && pc.online) {
                    switchOrReconnectUsb();
                    return;
                }
                showPcOptionsDialog(pc);
            }

            @Override
            public void onOpenPcOptions(HomeSection.PcCardItem pc) {
                showPcOptionsDialog(pc);
            }

            @Override
            public void onBackFromModes() {
                navigate(UiModels.Page.HOME);
            }

            @Override
            public void onToggleModesViewStyle() {
                modesGridLayout = !modesGridLayout;
                modeOrderController.setGridLayout(modesGridLayout);
                persistModeOrder();
                lastStructureKey = "";
                renderAll();
            }

            @Override
            public void onSelectWorkMode(String modeId) {
                handleSelectWorkModeById(modeId);
            }

            @Override
            public void onSendClipboardFromModes() {
                sendLocalClipboardToHost();
            }

            @Override
            public void onDisconnectActive() {
                handleDisconnectUsb();
                navigate(UiModels.Page.HOME);
            }

            @Override
            public void onToggleModeReorder() {
                modeReorderActive = !modeReorderActive;
                lastStructureKey = "";
                renderAll();
            }

            @Override
            public void onMoveModeOrder(int fromIndex, int toIndex) {
                if (modeOrderController.reorder(fromIndex, toIndex)) {
                    persistModeOrder();
                    lastStructureKey = "";
                    renderAll();
                }
            }

            @Override
            public void onResetModeOrder() {
                modeOrderController.resetToDefault(isPhone);
                modeReorderActive = false;
                persistModeOrder();
                lastStructureKey = "";
                renderAll();
                showToast("已恢复默认模式顺序");
            }

            @Override
            public void onToggleHostSwitcher() {
                hostSwitcherExpanded = !hostSwitcherExpanded;
                lastStructureKey = "";
                renderAll();
            }

            @Override
            public void onContinueCurrentHost(HomeSection.PcCardItem pc) {
                selectedPcNameForModes = pc.name;
                final String lastForPc = perHostModeMemory.getLastSuccessfulWorkMode(pc.id);
                final String effectiveLast = !lastForPc.isEmpty() ? lastForPc : lastWorkMode;
                final String targetMode =
                    DefaultConnectModePolicy.recommendedQuickAction(isPhone, effectiveLast);
                if (pc.activeSession) {
                    if (isDisconnected()) {
                        triggerReconnect();
                        return;
                    }
                    if (isPhone || targetMode.isEmpty()) {
                        navigate(UiModels.Page.PC_MODES);
                        return;
                    }
                    if (!lastForPc.isEmpty()
                            && perHostModeMemory.wasLastModeVibeLayout(pc.id)
                            && DefaultConnectModePolicy.MODE_KEYBOARD_TRACKPAD.equals(targetMode)) {
                        enterVibeCodingQuickEntry();
                        return;
                    }
                    handleSelectWorkModeById(targetMode);
                    return;
                }
                if ("lan".equals(pc.channel) && !pc.ip.isEmpty() && pc.paired) {
                    pendingQuickLaunchExtend =
                        !isPhone && DefaultConnectModePolicy.MODE_EXTEND_DISPLAY.equals(targetMode);
                    startLanConnection(
                        pc.ip, pc.port, "", "", pc.fingerprint, pc.name, pc.isUsbIp, true);
                    if (isPhone) {
                        navigate(UiModels.Page.PC_MODES);
                    }
                    return;
                }
                if ("usb".equals(pc.channel) && !pc.activeSession) {
                    switchOrReconnectUsb();
                    return;
                }
                showPcOptionsDialog(pc);
            }

            @Override
            public void onSelectVibeCodingQuickEntry() {
                enterVibeCodingQuickEntry();
            }

            @Override
            public void onSelectInputShareInfo() {
                showInputShareInfoDialog();
            }
        };
    }

    private void showPcOptionsDialog(HomeSection.PcCardItem pc) {
        final List<StudioDialogs.OptionItem> items = new ArrayList<>();

        if ("lan".equals(pc.channel) && !pc.paired && !pc.ip.isEmpty()) {
            items.add(new StudioDialogs.OptionItem("输入 6 位码配对", false,
                () -> showLanManualDialog(pc.ip, pc.port, pc.name)));
            items.add(new StudioDialogs.OptionItem("扫描二维码配对", false, this::requestScanLanQr));
        }
        if (pc.online && pc.paired) {
            items.add(new StudioDialogs.OptionItem("选择工作模式", false,
                () -> homeCallbacks().onOpenPcModes(pc)));
        }
        if ("usb".equals(pc.channel) && !pc.activeSession) {
            final String retryLabel = lanSessionActive
                ? "切换到 USB 直连"
                : (link.state == AccessoryLink.State.ERROR ? "重试连接" : "重新连接 USB");
            items.add(new StudioDialogs.OptionItem(retryLabel, false, this::switchOrReconnectUsb));
        }
        items.add(new StudioDialogs.OptionItem("粘贴配对链接", false, this::showLanQrUriDialog));

        items.add(new StudioDialogs.OptionItem("查看连接状态", false, () -> {
            diagnosticsInspectTarget = pc;
            diagnosticsReturnPage = UiModels.Page.HOME;
            navigate(UiModels.Page.DIAGNOSTICS);
        }));

        if (pc.activeSession
                || ("usb".equals(pc.channel) && !lanSessionActive
                    && (link.state == AccessoryLink.State.AUTHORIZING
                        || link.state == AccessoryLink.State.ERROR))) {
            items.add(new StudioDialogs.OptionItem(
                link.state == AccessoryLink.State.AUTHORIZING ? "停止连接" : "断开当前连接",
                true, this::handleDisconnectUsb));
        }
        if ("lan".equals(pc.channel) && !pc.fingerprint.isEmpty()) {
            items.add(new StudioDialogs.OptionItem("忘记设备并移除", true,
                () -> handleForgetLanHost(new LanClientPolicy.LanHostEntry(
                    pc.ip, pc.port, pc.name, pc.os, pc.fingerprint, pc.online, pc.paired, 0L))));
        } else if (pc.isRecentRecord) {
            items.add(new StudioDialogs.OptionItem("移除设备", true,
                () -> handleRemoveRecentHostById(pc.id, pc.name)));
        }

        StudioDialogs.showOptionsDialog(this, palette, pc.name, pc.statusLine, items);
    }

    private SettingsSection.Callbacks settingsCallbacks() {
        return new SettingsSection.Callbacks() {
            @Override
            public void onBack() {
                returnFromSettings();
            }

            @Override
            public void onSelectCategory(UiModels.SettingsCategory category) {
                if (isWideLayout()) {
                    if (settingsCategory != category) {
                        settingsCategory = category;
                        resetSettingsRightScrollOnRebuild = true;
                        lastStructureKey = "";
                        renderAll();
                    }
                } else {
                    expandedPhoneCategory = (expandedPhoneCategory == category) ? null : category;
                    lastStructureKey = "";
                    renderAll();
                }
            }

            @Override
            public void onSelectGroup(MobileWorkspaceModel.SettingsGroup group) {
                if (isWideLayout()) {
                    if (settingsGroup != group) {
                        settingsGroup = group;
                        settingsHighlightedItemId = "";
                        resetSettingsRightScrollOnRebuild = true;
                        lastStructureKey = "";
                        renderAll();
                    }
                } else {
                    expandedPhoneGroup = (expandedPhoneGroup == group) ? null : group;
                    settingsHighlightedItemId = "";
                    lastStructureKey = "";
                    renderAll();
                }
            }

            @Override
            public void onJumpToSearchHit(MobileWorkspaceModel.SettingsGroup group, String itemId) {
                settingsGroup = group != null ? group : MobileWorkspaceModel.SettingsGroup.GENERAL;
                expandedPhoneGroup = settingsGroup;
                settingsHighlightedItemId = itemId != null ? itemId : "";
                resetSettingsRightScrollOnRebuild = true;
                lastStructureKey = "";
                renderAll();
            }

            @Override
            public void onOpenInputShareInfo() {
                showInputShareInfoDialog();
            }

            @Override
            public void onToggleResolutionExpanded() {
                settingsResolutionExpanded = !settingsResolutionExpanded;
                lastStructureKey = "";
                renderAll();
            }

            @Override
            public void onToggleRefreshExpanded() {
                settingsRefreshExpanded = !settingsRefreshExpanded;
                lastStructureKey = "";
                renderAll();
            }

            @Override
            public void onToggleDefaultConnectExpanded() {
                settingsDefaultConnectExpanded = !settingsDefaultConnectExpanded;
                lastStructureKey = "";
                renderAll();
            }

            @Override
            public void onToggleDownloadGuideExpanded() {
                settingsDownloadGuideExpanded = !settingsDownloadGuideExpanded;
                lastStructureKey = "";
                renderAll();
            }

            @Override
            public void onTogglePrivacyExpanded() {
                settingsPrivacyExpanded = !settingsPrivacyExpanded;
                lastStructureKey = "";
                renderAll();
            }

            @Override public void onSelectResolution(String key) { selectResolution(key); }
            @Override public void onApplyCustomResolution(String w, String h) { applyCustomResolution(w, h); }
            @Override public void onSelectRefreshHz(int encodedHz) { selectRefreshHz(encodedHz); }
            @Override public void onSelectCodec(String codec) { selectCodec(codec); }
            @Override public void onSelectStreamQuality(int preset) { selectStreamQuality(preset); }
            @Override public void onChangeMaxBitrateMbps(int mbps) { selectMaxBitrateMbps(mbps); }
            @Override public void onSelectColorProfile(int mode) { selectColorProfile(mode); }
            @Override public void onSelectDynamicRange(int mode) { selectDynamicRangeMode(mode); }
            @Override public void onSelectSafeArea(String mode) { selectSafeAreaMode(mode); }
            @Override public void onSelectOrientation(String mode) { selectDisplayOrientation(mode); }

            @Override
            public void onToggleTransitionMask(boolean enabled) {
                transitionMaskEnabled = enabled;
                prefs.edit().putBoolean(KEY_TRANSITION_MASK, enabled).apply();
                syncDisplayTransitionUi();
            }

            @Override
            public void onSelectDefaultConnectMode(String mode) {
                defaultConnectMode = DefaultConnectModePolicy.normalizePreference(mode);
                prefs.edit().putString(KEY_DEFAULT_CONNECT_MODE, defaultConnectMode).apply();
                lastStructureKey = "";
                renderAll();
            }

            @Override
            public void onSelectLanFecLevel(int level) {
                lanFecMode = LanClientPolicy.normalizeFecMode(level);
                prefs.edit().putInt(KEY_LAN_FEC_MODE, lanFecMode).apply();
                if (lanSessionActive) {
                    showToast("局域网抗抖动设置将在下次连接时生效");
                }
                lastStructureKey = "";
                renderAll();
            }

            @Override
            public void onToggleWiredFirst(boolean enabled) {
                wiredFirst = enabled;
                prefs.edit().putBoolean(KEY_WIRED_FIRST, enabled).apply();
                syncAccessoryPreemptionPolicy();
            }

            @Override
            public void onToggleAutoReconnect(boolean enabled) {
                autoReconnect = enabled;
                prefs.edit().putBoolean(KEY_AUTO_RECONNECT, enabled).apply();
                if (nativeHandle != 0L) {
                    NativeBridge.setAutoReconnect(nativeHandle, enabled);
                }
                if (!enabled && "reconnecting".equals(keyboardReconnectState)) {
                    clearKeyboardReconnectState();
                }
            }

            @Override
            public void onToggleUsbAutoLaunch(boolean enabled) {
                usbAutoLaunch = enabled;
                prefs.edit().putBoolean(UsbAutoLaunchPolicy.PREF_KEY, enabled).apply();
                applyUsbAutoLaunchComponentState(enabled);
                showToast(enabled ? "已开启 USB 连接自动唤起应用" : "已关闭自动唤起");
            }

            @Override public void onChangeTrackpadSpeed(float speed) { selectTrackpadSpeed(speed); }
            @Override public void onChangeScrollSpeed(float speed) { selectTrackpadScrollSpeed(speed); }

            @Override
            public void onToggleThreeFingerGesture(boolean enabled) {
                threeFingerGesture = enabled;
                prefs.edit().putBoolean(KEY_THREE_FINGER_GESTURE, enabled).apply();
                if (keyboardTrackpadView != null) {
                    keyboardTrackpadView.setMultiFingerGestureConfig(threeFingerGesture, macFourFingerGesture);
                }
            }

            @Override
            public void onToggleMacFourFingerGesture(boolean enabled) {
                macFourFingerGesture = enabled;
                prefs.edit().putBoolean(KEY_MAC_FOUR_FINGER_GESTURE, enabled).apply();
                if (keyboardTrackpadView != null) {
                    keyboardTrackpadView.setMultiFingerGestureConfig(threeFingerGesture, macFourFingerGesture);
                }
            }

            @Override
            public void onToggleHaptics(boolean enabled) {
                keyboardHaptics = enabled;
                prefs.edit().putBoolean(KEY_KEYBOARD_HAPTICS, enabled).apply();
                updateKeyboardViewState();
            }

            @Override
            public void onToggleExternalInput(boolean enabled) {
                externalInputEnabled = enabled;
                prefs.edit().putBoolean(KEY_EXTERNAL_INPUT_ENABLED, enabled).apply();
                if (!enabled) {
                    releaseExternalInput();
                } else {
                    pointerCaptureUserReleased = false;
                    syncExternalPointerCapture();
                }
                lastStructureKey = "";
                renderAll();
            }

            @Override
            public void onToggleExternalMouseRelative(boolean enabled) {
                externalMouseRelativeMode = enabled;
                prefs.edit().putBoolean(KEY_EXTERNAL_MOUSE_RELATIVE_MODE, enabled).apply();
                pointerCaptureUserReleased = false;
                externalInputMapper.resetRelativeOrigin();
                syncExternalPointerCapture();
                lastStructureKey = "";
                renderAll();
            }

            @Override
            public void onToggleExternalKeyboardSwapCtrlCmd(boolean enabled) {
                externalKeyboardSwapCtrlCmd = enabled;
                prefs.edit().putBoolean(KEY_EXTERNAL_KEYBOARD_SWAP_CTRL_CMD, enabled).apply();
                lastStructureKey = "";
                renderAll();
            }

            @Override public void onOpenPressureCurveDialog() { openSettingsPressureCurveModal(); }
            @Override public void onToggleStylusOnly(boolean enabled) { setPenOnlyMode(enabled); }
            @Override public void onTogglePenFingerGesture(boolean enabled) { setCanvasGesturesEnabled(enabled); }

            @Override
            public void onSelectCanvasGestureActivation(String mode) {
                canvasGestureActivation = CanvasGestureRecognizer.normalizeActivationMode(mode);
                prefs.edit().putString(CanvasGestureRecognizer.STORAGE_KEY_ACTIVATION,
                    canvasGestureActivation).apply();
                syncDisplayGestureConfig();
                lastStructureKey = "";
                renderAll();
            }

            @Override
            public void onToggleAudioPlayback(boolean enabled) {
                audioPlayback = enabled;
                prefs.edit().putBoolean(KEY_AUDIO_PLAYBACK, enabled).apply();
                if (nativeHandle != 0L) {
                    NativeBridge.setAudioPlaybackEnabled(nativeHandle, enabled);
                }
                syncBackgroundKeepAlive();
            }

            @Override
            public void onToggleMicNoiseSuppression(boolean enabled) {
                micNoiseSuppression = enabled;
                prefs.edit().putBoolean(KEY_MIC_NOISE_SUPPRESSION, enabled).apply();
                if (nativeHandle != 0L) {
                    NativeBridge.setNativeMicAecEnabled(nativeHandle, enabled);
                    if (micActive) {
                        final int flags = 0x01
                            | ((micNoiseSuppression
                                && NativeBridge.isNativeMicAecNsEnabled(nativeHandle))
                                    ? 0x02 : 0x00);
                        NativeBridge.sendMicControl(nativeHandle, 5, flags, MIC_SAMPLE_RATE_HZ, MIC_CHANNELS);
                    }
                }
            }

            @Override
            public void onToggleClipboardSync(boolean enabled) {
                clipboardSyncReceive = enabled;
                prefs.edit().putBoolean(KEY_CLIPBOARD_SYNC_RECEIVE, enabled).apply();
            }

            @Override
            public void onSelectAccentPreset(String presetKey) {
                StudioDrawables.saveAccentPreset(
                    MainActivity.this, presetKey, ThemeTokens.presetAccentHex(presetKey));
                refreshThemePalette();
            }

            @Override
            public void onApplyCustomAccentHex(String hex) {
                final int parsed = ThemeTokens.parseHexRgb(hex);
                if (parsed == 0) {
                    showToast("请输入有效的 6 位十六进制色值，如 #F5B82E");
                    return;
                }
                final String formatted = ThemeTokens.formatHexRgb(parsed);
                StudioDrawables.saveAccentPreset(
                    MainActivity.this, ThemeTokens.ACCENT_CUSTOM, formatted);
                refreshThemePalette();
            }

            @Override
            public void onSelectAppearanceMode(String mode) {
                StudioDrawables.saveAppearanceMode(MainActivity.this, mode);
                refreshThemePalette();
            }

            @Override
            public void onToggleFpsBadge(boolean enabled) {
                showFps = enabled;
                prefs.edit().putBoolean(KEY_SHOW_FPS, enabled).apply();
            }

            @Override
            public void onToggleReduceMotion(boolean enabled) {
                reduceMotion = enabled;
                prefs.edit().putBoolean(KEY_REDUCE_MOTION, enabled).apply();
                UiModels.setReduceMotion(enabled);
            }

            @Override
            public void onCopyDiagnostics() {
                copyDiagnosticSummary();
            }

            @Override
            public void onOpenDiagnosticsPage() {
                diagnosticsInspectTarget = null;
                diagnosticsReturnPage = UiModels.Page.SETTINGS;
                navigate(UiModels.Page.DIAGNOSTICS);
            }

            @Override
            public void onReconnectSession() {
                displayAutoReconnectPolicy.resetForNewLinkOrManualReconnect();
                triggerReconnect();
            }

            @Override
            public void onCheckUpdate() {
                if (appUpdater != null) {
                    appUpdater.checkForUpdates(updateMirrorPrefix, false);
                }
            }

            @Override
            public void onStartUpdate() {
                requestStartAppUpdate();
            }

            @Override
            public void onOpenInstallPermission() {
                requestOpenInstallPermission();
            }

            @Override
            public void onCancelUpdate() {
                if (appUpdater != null) {
                    appUpdater.cancel();
                }
            }

            @Override
            public void onCopyUpdateDownloadUrl() {
                copyUpdateDownloadUrl();
            }

            @Override
            public void onOpenUpdateReleasesPage() {
                openUpdateReleasesPage();
            }

            @Override
            public void onToggleUpdateAutoCheck(boolean enabled) {
                updateAutoCheck = enabled;
                prefs.edit().putBoolean(UpdatePolicy.PREF_AUTO_CHECK, enabled).apply();
                lastStructureKey = "";
                renderAll();
            }

            @Override
            public void onSelectUpdateMirrorPreset(String prefix) {
                saveUpdateMirrorPrefix(prefix);
            }

            @Override
            public void onSaveUpdateCustomMirror(String prefix) {
                saveUpdateMirrorPrefix(prefix);
            }
        };
    }

    private void onUpdateSnapshot(UpdatePolicy.Snapshot next) {
        final UpdatePolicy.Snapshot prev = updateSnapshot;
        updateSnapshot = next != null ? next : UpdatePolicy.Snapshot.idle();
        if (prev.state == UpdatePolicy.State.DOWNLOADING
                && updateSnapshot.state == UpdatePolicy.State.DOWNLOADING) {
            if ((page == UiModels.Page.SETTINGS || page == UiModels.Page.ABOUT) && pageHost != null) {
                UpdateSectionCard.updateLiveProgress(pageHost, updateSnapshot, appVersionName);
            }
            return;
        }
        if (updateSnapshot.silentCheck
                && updateSnapshot.state == UpdatePolicy.State.AVAILABLE
                && updateSnapshot.hasActionableUpdate()
                && page == UiModels.Page.HOME) {
            showToast("发现新版本 v" + updateSnapshot.manifest.version);
        }
        renderAll();
    }

    private void scheduleAutoUpdateCheckIfEligible() {
        if (!updateAutoCheck || autoUpdateCheckScheduled || appUpdater == null) {
            return;
        }
        autoUpdateCheckScheduled = true;
        handler.postDelayed(() -> {
            if (isFinishing() || isDestroyed() || appUpdater == null) {
                return;
            }
            // Only silently check on the idle Home page to avoid disturbing active sessions
            // or cancelling a persisted PackageInstaller session awaiting user confirmation.
            if (page == UiModels.Page.HOME
                    && !isTransportConnected()
                    && updateAutoCheck
                    && !appUpdater.hasValidPersistedInstallSession()) {
                appUpdater.checkForUpdates(updateMirrorPrefix, true);
            }
        }, 1500L);
    }

    private void disconnectAllTransportsForUpdate() {
        if (lanSessionActive) {
            stopLanSession(true);
        }
        if (link.state == AccessoryLink.State.CONNECTED || started) {
            stopSession();
            if (accessoryLink != null) {
                accessoryLink.disconnectSession();
            }
        }
    }

    private void requestStartAppUpdate() {
        if (appUpdater == null) {
            return;
        }
        if (isTransportConnected()) {
            StudioDialogs.showConfirmDialog(
                this, palette,
                "断开连接并更新？",
                "安装更新将短暂断开当前已连接的电脑会话，完成后可重新连接。",
                "断开并更新",
                false,
                () -> {
                    disconnectAllTransportsForUpdate();
                    if (appUpdater != null) {
                        appUpdater.startDownloadAndInstall(updateMirrorPrefix);
                    }
                });
            return;
        }
        appUpdater.startDownloadAndInstall(updateMirrorPrefix);
    }

    private void requestOpenInstallPermission() {
        if (appUpdater == null) {
            return;
        }
        if (isTransportConnected()) {
            StudioDialogs.showConfirmDialog(
                this, palette,
                "前往授权安装权限",
                "更新安装将短暂断开当前连接。请在系统设置中允许「桌伴副屏」安装未知应用，返回后将自动继续安装。",
                "断开并前往授权",
                false,
                () -> {
                    disconnectAllTransportsForUpdate();
                    if (appUpdater != null && !appUpdater.openInstallPermissionSettings(this)) {
                        showToast("无法打开安装权限设置，请在系统设置中手动开启");
                    }
                });
            return;
        }
        if (!appUpdater.openInstallPermissionSettings(this)) {
            showToast("无法打开安装权限设置，请在系统设置中手动开启");
        }
    }

    private void saveUpdateMirrorPrefix(String prefix) {
        if (!UpdatePolicy.isValidMirrorPrefix(prefix)) {
            showToast("加速前缀必须为合法的 https:// 地址");
            return;
        }
        updateMirrorPrefix = UpdatePolicy.normalizeMirrorPrefix(prefix);
        prefs.edit().putString(UpdatePolicy.PREF_MIRROR_PREFIX, updateMirrorPrefix).apply();
        if (appUpdater != null) {
            appUpdater.setMirrorPrefix(updateMirrorPrefix);
        }
        showToast(updateMirrorPrefix.isEmpty() ? "已切换为 GitHub 官方直连" : "已保存 GitHub 加速线路");
        lastStructureKey = "";
        renderAll();
    }

    private void copyUpdateDownloadUrl() {
        final String url = updateSnapshot.bestDownloadUrl(updateMirrorPrefix);
        try {
            final ClipboardManager cm =
                (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
            if (cm != null) {
                cm.setPrimaryClip(ClipData.newPlainText("DeskMate 更新链接", url));
                showToast("已复制下载链接");
                return;
            }
        } catch (Throwable ignored) {
        }
        showToast("复制失败，请前往 Releases 页面下载");
    }

    private void openUpdateReleasesPage() {
        final String url = updateSnapshot.bestReleaseUrl();
        try {
            final Intent intent = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            startActivity(intent);
        } catch (Throwable ignored) {
            copyUpdateDownloadUrl();
        }
    }

    private void showCustomAccentDialog() {
        final String cur = StudioDrawables.loadAccentCustomHex(this);
        StudioDialogs.showCustomAccentDialog(this, palette, cur, raw -> {
            final int parsed = ThemeTokens.parseHexRgb(raw);
            if (parsed == 0) {
                showToast("请输入有效的 6 位十六进制色值，如 #F5B82E");
                return;
            }
            final String formatted = ThemeTokens.formatHexRgb(parsed);
            StudioDrawables.saveAccentPreset(this, ThemeTokens.ACCENT_CUSTOM, formatted);
            refreshThemePalette();
        });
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
        if (drawingTabletView != null) {
            drawingTabletView.setCanvasGesturesEnabled(enabled);
        }
    }

    private void setPenOnlyMode(boolean enabled) {
        penOnlyMode = enabled;
        prefs.edit().putBoolean(CanvasGestureRecognizer.STORAGE_KEY_PEN_ONLY, enabled).apply();
        syncDisplayGestureConfig();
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
        displayInput.configureGestures(
            canvasGesturesEnabled, canvasGestureActivation, isDisplayMacHost(), penOnlyMode);
    }

    private void initDisplayGestureToastPill() {
        if (displayHudContainer == null || displayGestureToastPill != null) return;
        displayGestureToastPill = new LinearLayout(this);
        displayGestureToastPill.setOrientation(LinearLayout.HORIZONTAL);
        displayGestureToastPill.setGravity(Gravity.CENTER_VERTICAL);
        displayGestureToastPill.setPadding(dp(13f), dp(8f), dp(14f), dp(8f));
        displayGestureToastPill.setBackground(StudioDrawables.card(
            this, 0xE6242321, 0x2EFFFFFF, 14f, 0.8f));
        displayGestureToastPill.setElevation(dp(6f));
        displayGestureToastPill.setClickable(false);
        displayGestureToastPill.setFocusable(false);
        displayGestureToastDot = new View(this);
        displayGestureToastDot.setBackground(StudioDrawables.circleDot(palette.accent));
        final LinearLayout.LayoutParams dLp = new LinearLayout.LayoutParams(dp(6f), dp(6f));
        dLp.rightMargin = dp(7f);
        displayGestureToastPill.addView(displayGestureToastDot, dLp);
        displayGestureToastTextView = new TextView(this);
        displayGestureToastTextView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        displayGestureToastTextView.setTypeface(Typeface.DEFAULT_BOLD);
        displayGestureToastTextView.setTextColor(0xFFF4F4F6);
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
        if (!reduceMotion && UiModels.areAnimationsEnabled(this)) {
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
            if (!reduceMotion && UiModels.areAnimationsEnabled(this)) {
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
                || !isTransportConnected()) {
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
        if (!isTransportConnected() || isDisconnected()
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

    private void applyPressureCurveConfig(PressureCurve.Config next) {
        pressureCurveConfig = PressureCurve.cloneConfig(next);
        prefs.edit().putString(
            PressureCurve.STORAGE_KEY_CONFIG,
            PressureCurve.serializeConfig(pressureCurveConfig)).apply();
        displayInput.setPressureCurveConfig(pressureCurveConfig);
        if (drawingTabletView != null) {
            drawingTabletView.setPressureCurveConfig(pressureCurveConfig);
        }
        lastStructureKey = "";
        renderAll();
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

    private boolean isDisconnected() {
        if (frameReady) return false;
        if (lanSessionActive) {
            return engine != null && (
                "disconnected".equals(engine.session)
                || "stopped".equals(engine.session)
                || "failed".equals(engine.session));
        }
        if (link.state == AccessoryLink.State.DISCONNECTED) return true;
        if (link.state != AccessoryLink.State.CONNECTED || engine == null) return false;
        return "disconnected".equals(engine.session)
            || "stopped".equals(engine.session)
            || "failed".equals(engine.session);
    }

    private boolean isUserDisconnected() {
        return !lanSessionActive && isDisconnected()
            && link.state == AccessoryLink.State.DISCONNECTED
            && "user_disconnected".equals(link.message);
    }

    private boolean isPeerDisconnected() {
        if (!isDisconnected()) return false;
        if (!lanSessionActive && link.state == AccessoryLink.State.DISCONNECTED
                && "peer_disconnected".equals(link.message)) {
            return true;
        }
        return engine != null && "peer_disconnected".equals(engine.failure);
    }

    private ConnectionDiagnostics.Signals buildDiagnosticSignals() {
        final ConnectionDiagnostics.Signals s = new ConnectionDiagnostics.Signals();
        final long nowMs = System.currentTimeMillis();
        final UiModels.ResolvedUsbHostIdentity host = activeHostIdentity();
        final String activeTransport = ThemeTokens.resolveActiveTransport(
            link.state == AccessoryLink.State.CONNECTED && !lanSessionActive, lanSessionActive);
        final boolean isLan = "lan".equals(activeTransport);
        final boolean hasHost = !"none".equals(activeTransport)
            || isDisconnected() || link.state == AccessoryLink.State.ERROR;
        s.linkState = isLan ? "connected" : link.state.name().toLowerCase(Locale.ROOT);
        s.linkMessage = isLan ? ("lan:" + activeTransportTag()) : (link.message != null ? link.message : "");
        s.activeTransport = activeTransportTag();
        s.lanIsUsbIp = isLan && (lanIsUsbIp || LanClientPolicy.isUsbTransport(s.activeTransport));
        s.clientSupportsHevc444 = clientSupportsHevc444;
        s.frameReady = frameReady;
        s.disconnected = isDisconnected();
        s.peerDisconnected = isPeerDisconnected();
        s.userDisconnected = isUserDisconnected();
        s.sessionStage = engine != null ? engine.session : "";
        s.engineFailure = engine != null ? engine.failure : "";
        s.engineError = engine != null ? engine.error : "";
        s.authorizingElapsedMs = (!isLan && link.state == AccessoryLink.State.AUTHORIZING && linkAuthorizingSinceMs > 0L)
            ? Math.max(0L, nowMs - linkAuthorizingSinceMs) : 0L;
        s.waitingElapsedMs = (!isLan && link.state == AccessoryLink.State.SEARCHING && linkSearchingSinceMs > 0L)
            ? Math.max(0L, nowMs - linkSearchingSinceMs) : 0L;
        s.isPhone = isPhone;
        s.hostLabel = hasHost
            ? (host.name + " · " + UiModels.hostOsDisplayName(host.os) + " (" + host.id + ")")
            : "尚未连接";
        s.activeCodec = activeCodec;
        s.activeResolution = activeResolution;
        s.fps = fps;
        s.bitrateMbps = bitrateMbps;
        s.linkRttMs = (isLan && engine != null && engine.lanRttMs >= 0.0) ? engine.lanRttMs : linkRttMs;
        s.decodeAvgMs = decodeAvgMs;
        s.defaultConnectMode = defaultConnectMode;
        s.lastWorkMode = lastWorkMode;
        s.appVersionName = appVersionName;
        s.deviceModel = Build.MODEL != null ? Build.MODEL : "Android";
        if (engine != null) {
            s.measuredBitrateKbps = engine.measuredBitrateKbps;
            s.targetBitrateKbps = engine.targetBitrateKbps;
            s.clientReceiveWindowFps = engine.clientReceiveWindowFps;
            s.clientSubmitWindowFps = engine.clientSubmitWindowFps;
            s.clientRenderWindowFps = engine.clientRenderWindowFps;
            s.keyframeCount = engine.keyframeCount;
            s.keyframeWindow = engine.keyframeWindow;
            s.mftCongestion = engine.mftCongestion;
            s.mftCongestionWindow = engine.mftCongestionWindow;
            s.idrReject = engine.idrReject;
            s.idrRejectWindow = engine.idrRejectWindow;
            s.unrecoverable = engine.unrecoverable;
            s.unrecoverableWindow = engine.unrecoverableWindow;
            s.udpBytesReceived = engine.udpBytesReceived;
            s.udpDataBytesReceived = engine.udpDataBytesReceived;
            s.udpFecBytesReceived = engine.udpFecBytesReceived;
            s.udpBytesWindow = engine.udpBytesWindow;
            s.udpDataBytesWindow = engine.udpDataBytesWindow;
            s.udpFecBytesWindow = engine.udpFecBytesWindow;
            s.tcpBytesReceived = engine.tcpBytesReceived;
            s.tcpBytesSent = engine.tcpBytesSent;
            s.tcpBytesWindow = engine.tcpBytesWindow;
            s.tcpFallbackFrames = engine.tcpFallbackFrames;
            s.tcpVideoFrames = engine.tcpVideoFrames;
            s.recoveryRequests = engine.recoveryRequests;
            s.recoveryPeerRequests = engine.recoveryPeerRequests;
            s.recoveryCongestionRequests = engine.recoveryCongestionRequests;
            s.recoveryClientRequests = engine.recoveryClientRequests;
            s.recoveryCompleted = engine.recoveryCompleted;
            s.recoverySuperseded = engine.recoverySuperseded;
            s.recoveryPending = engine.recoveryPending;
            s.recoveryLastWaitNs = engine.recoveryLastWaitNs;
            s.recoveryMaxWaitNs = engine.recoveryMaxWaitNs;
            s.recoveryLastSource = engine.recoveryLastSource;
            s.lastDisconnectValid = engine.lastDisconnectValid;
            s.lastDisconnectReason = engine.lastDisconnectReason;
            s.lastDisconnectGeneration = engine.lastDisconnectGeneration;
            s.lastDisconnectLinkId = engine.lastDisconnectLinkId;
            s.lastDisconnectAtUnixMs = engine.lastDisconnectAtUnixMs;
            s.reconnectAttempts = engine.reconnectAttempts;
            s.reconnectCompleted = engine.reconnectCompleted;
            s.reconnectLastDurationMs = engine.reconnectLastDurationMs;
            s.reconnectMaxDurationMs = engine.reconnectMaxDurationMs;
            s.reconnectLastSource = engine.reconnectLastSource;
            s.decoderPushJitter3x = engine.decoderPushJitter3x;
            s.decoderOutJitter3x = engine.decoderOutJitter3x;
            s.decoderWinPushJitter3x = engine.decoderWinPushJitter3x;
            s.decoderWinOutJitter3x = engine.decoderWinOutJitter3x;
        }
        return s;
    }

    private void copyDiagnosticSummary() {
        final ConnectionDiagnostics.Signals signals = buildDiagnosticSignals();
        final ConnectionDiagnostics.Attribution fault = ConnectionDiagnostics.classify(signals);
        final String summary = ConnectionDiagnostics.buildDiagnosticSummary(signals, fault);
        final ClipboardManager clipboard =
            (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        if (clipboard != null) {
            clipboard.setPrimaryClip(ClipData.newPlainText("DeskMate Diagnostics", summary));
            diagnosticsCopiedFlag = true;
            updateShellLiveValues();
            showToast("已复制完整诊断信息");
        } else {
            showToast("复制诊断信息失败");
        }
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
        NativeBridge.setAudioPlaybackEnabled(nativeHandle, audioPlayback);
        NativeBridge.setAutoReconnect(nativeHandle, autoReconnect);
        NativeBridge.setPreferredCodec(nativeHandle, preferredCodec);
        NativeBridge.setStreamQuality(nativeHandle, streamQualityPreset, maxBitrateMbps);
        NativeBridge.setClientHdrCapabilities(
            nativeHandle, clientSupportsHevcMain10, clientSupportsHdr10Display, hevcHwCodecName);
        NativeBridge.setClientHevc444Support(nativeHandle, clientSupportsHevc444);
        NativeBridge.setColorProfile(nativeHandle, colorProfileMode);
        NativeBridge.setDynamicRangeMode(nativeHandle, dynamicRangeMode);
        NativeBridge.setPreferredRefreshHz(nativeHandle, preferredRefreshHz);
        syncPreferredResolutionToNative();
        syncDisplayTrackpadTuning();
        NativeBridge.setDisplayMetrics(
            nativeHandle, metrics.widthPx, metrics.heightPx, metrics.refreshHz);
        displayAutoReconnectPolicy.resetForNewLinkOrManualReconnect();
        resetDisplayStallWatchdog();
        started = NativeBridge.start(nativeHandle, pendingDescriptor.getFd(),
            surface, metrics.widthPx, metrics.heightPx, metrics.refreshHz);
        NativeBridge.setViewport(nativeHandle, surfaceWidth, surfaceHeight);
        if (!started) {
            if (accessoryLink != null) {
                accessoryLink.close();
            } else if (pendingDescriptor != null) {
                try { pendingDescriptor.close(); } catch (Exception ignored) {}
            }
            pendingDescriptor = null;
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

    private boolean isLocalMicCapturerRunning() {
        return nativeHandle != 0L && NativeBridge.isNativeMicRunning(nativeHandle);
    }

    private void syncMicStateFromEngine(UiModels.EngineSnapshot snap) {
        if (snap == null) {
            return;
        }
        final boolean streaming = "streaming".equals(snap.session);
        final boolean sessionAlive = streaming
            || "paused".equals(snap.session)
            || "reconfiguring".equals(snap.session)
            || "awaiting_first_idr".equals(snap.session);
        final boolean connected = isTransportConnected() && sessionAlive;
        if (nativeHandle != 0L && NativeBridge.nativeMicNeedsReopen(nativeHandle)) {
            if (vibeMicStandbyActive) {
                vibeMicStandbyActive = false;
                vibeMicStandbyStartedAtMs = 0L;
                vibeMicStartFailed = true;
                micMuted = true;
                NativeBridge.stopNativeMicCapture(nativeHandle);
                NativeBridge.requestMicHotStandby(nativeHandle, false);
                showToast("手机麦克风采集异常，已切换为仅发听写热键");
                updateKeyboardViewState();
                return;
            } else if (micActive) {
                stopLocalMicCapture(true);
                updateDisplayHudState();
                lastStructureKey = "";
                showToast("麦克风采集异常，已停止录音");
                return;
            }
        }
        if (vibeMicStandbyActive) {
            if (snap.micDriverUnavailable) {
                stopVibeMicStandby();
                if (!vibeDriverHintShown) {
                    vibeDriverHintShown = true;
                    showToast("电脑未安装虚拟麦驱动，已降级为仅发听写热键");
                }
                updateKeyboardViewState();
            } else if (!snap.micHotStandby
                    && (System.currentTimeMillis() - vibeMicStandbyStartedAtMs) > 900L) {
                // Host preempted / stopped hot-standby cleanly.
                stopVibeMicStandby();
                vibeMicStartFailed = true;
                updateKeyboardViewState();
            }
            return;
        }
        if (VibeCodingModel.shouldRestoreVibeMicStandby(
                activityResumed,
                page == UiModels.Page.KEYBOARD,
                keyboardVibeActive,
                vibeSettings.phoneMicEnabled,
                isTransportConnected(),
                streaming,
                snap.micDriverUnavailable,
                vibeMicStandbyActive,
                vibeMicStartFailed)) {
            startVibeMicStandbyIfEligible(false);
            if (vibeMicStandbyActive) {
                return;
            }
        }
        final MicSessionGate.HostSyncResult res = micGate.onHostSnapshot(
            connected, streaming, snap.micSessionGen, snap.micRequestGen,
            snap.micRequested, snap.micRemoteMuted, snap.micControlSeq);
        if (res.action == MicSessionGate.HostAction.STOP_AND_CLEAR) {
            pendingMicPermissionToken = null;
            if (micActive || isLocalMicCapturerRunning()) {
                stopLocalMicCapture(false);
                updateDisplayHudState();
                lastStructureKey = "";
            } else if (nativeHandle != 0L) {
                NativeBridge.setMicCaptureGate(nativeHandle, false, 0L, 0L);
            }
        } else if (res.action == MicSessionGate.HostAction.REJECT_BACKGROUND_START) {
            pendingMicPermissionToken = null;
            if (micActive || isLocalMicCapturerRunning()) {
                stopLocalMicCapture(true);
                updateDisplayHudState();
                lastStructureKey = "";
            } else if (nativeHandle != 0L) {
                NativeBridge.setMicCaptureGate(nativeHandle, false, 0L, 0L);
                NativeBridge.sendMicControl(nativeHandle, 5, 0x00, 48000, 1);
            }
        } else if (res.action == MicSessionGate.HostAction.UPDATE_MUTE) {
            micMuted = res.effectiveMuted;
            if (nativeHandle != 0L) {
                NativeBridge.setNativeMicLocalMuted(nativeHandle, micMuted);
            }
            updateDisplayHudState();
        } else if (res.action == MicSessionGate.HostAction.START_OR_REQUEST_PERMISSION) {
            startLocalMicWithPermission(res.sessionGen, res.hostRequestGen, res.effectiveMuted);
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
        if (nativeHandle == 0L || !isTransportConnected()) {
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
        final boolean effectiveMuted = micGate.effectiveMuted(sessionGen, hostRequestGen, initialMuted);
        NativeBridge.setMicCaptureGate(nativeHandle, true, sessionGen, hostRequestGen);
        final boolean startedOk = NativeBridge.startNativeMicCapture(
            nativeHandle, MIC_SAMPLE_RATE_HZ, MIC_CHANNELS,
            micNoiseSuppression, effectiveMuted);
        if (!startedOk) {
            micGate.onCaptureStopped();
            final UiModels.EngineSnapshot afterFail =
                UiModels.parseEngine(NativeBridge.snapshot(nativeHandle));
            final boolean stillCurrent = afterFail != null
                && "streaming".equals(afterFail.session)
                && afterFail.micRequested
                && afterFail.micSessionGen == sessionGen
                && afterFail.micRequestGen == hostRequestGen;
            if (stillCurrent) {
                NativeBridge.setMicCaptureGate(nativeHandle, false, 0L, 0L);
                if (NativeBridge.reportMicPermissionDeniedForRequest(
                        nativeHandle, sessionGen, hostRequestGen)) {
                    showToast("麦克风启动失败，请检查系统录音权限");
                }
            }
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
        micMuted = effectiveMuted;
        NativeBridge.setNativeMicLocalMuted(nativeHandle, micMuted);
        micGate.onCaptureStarted(sessionGen, hostRequestGen, effectiveMuted);
        final boolean aecActive = NativeBridge.isNativeMicAecNsEnabled(nativeHandle);
        final int flags = 0x01 | ((micNoiseSuppression && aecActive) ? 0x02 : 0x00);
        NativeBridge.sendMicControl(nativeHandle, 5, flags, MIC_SAMPLE_RATE_HZ, MIC_CHANNELS);
        updateDisplayHudState();
        lastStructureKey = "";
    }

    private void stopLocalMicCapture(boolean notifyHostStopped) {
        stopLocalMicCaptureForHandle(nativeHandle, notifyHostStopped);
    }

    private void stopLocalMicCaptureForHandle(long handle, boolean notifyHostStopped) {
        if (handle != 0L) {
            NativeBridge.stopNativeMicCapture(handle);
        }
        micActive = false;
        micGate.onCaptureStopped();
        micMuted = micGate.isLocalMuted();
        if (handle != 0L) {
            NativeBridge.setMicCaptureGate(handle, false, 0L, 0L);
            if (notifyHostStopped) {
                NativeBridge.sendMicControl(handle, 5, 0x00, MIC_SAMPLE_RATE_HZ, MIC_CHANNELS);
            }
        }
    }

    private void toggleMicLocalMute() {
        if (!micActive || nativeHandle == 0L) {
            return;
        }
        micMuted = !micMuted;
        NativeBridge.setNativeMicLocalMuted(nativeHandle, micMuted);
        micGate.setLocalMuted(micMuted);
        NativeBridge.sendMicControl(nativeHandle, micMuted ? 3 : 4, 0x01, MIC_SAMPLE_RATE_HZ, MIC_CHANNELS);
        updateDisplayHudState();
    }

    private void startVibeMicStandbyIfEligible(boolean allowRequestPermission) {
        if (!activityResumed || page != UiModels.Page.KEYBOARD || !keyboardVibeActive
                || !vibeSettings.phoneMicEnabled || nativeHandle == 0L
                || !isTransportConnected()) {
            return;
        }
        if (engine != null && engine.micDriverUnavailable) {
            return;
        }
        final boolean hasPerm = Build.VERSION.SDK_INT < Build.VERSION_CODES.M
            || checkSelfPermission(Manifest.permission.RECORD_AUDIO)
                == PackageManager.PERMISSION_GRANTED;
        if (!hasPerm) {
            if (allowRequestPermission && Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
                requestPermissions(
                    new String[] { Manifest.permission.RECORD_AUDIO },
                    REQ_RECORD_AUDIO_VIBE);
            }
            return;
        }
        if (vibeMicStandbyActive) {
            return;
        }
        final UiModels.EngineSnapshot live = UiModels.parseEngine(NativeBridge.snapshot(nativeHandle));
        if (live == null || !"streaming".equals(live.session) || live.micDriverUnavailable) {
            return;
        }
        // Stop any conflicting host-initiated capture before entering Vibe hot-standby.
        if (micActive || isLocalMicCapturerRunning()) {
            stopLocalMicCapture(false);
        }
        final boolean startedOk = NativeBridge.startNativeMicCapture(
            nativeHandle, MIC_SAMPLE_RATE_HZ, MIC_CHANNELS,
            micNoiseSuppression, true);
        if (!startedOk) {
            vibeMicStartFailed = true;
            showToast("手机麦克风启动失败，已切换为仅发听写热键");
            return;
        }
        final boolean nativeOk = NativeBridge.requestMicHotStandby(nativeHandle, true);
        if (!nativeOk) {
            vibeMicStartFailed = true;
            NativeBridge.stopNativeMicCapture(nativeHandle);
            return;
        }
        vibeMicStartFailed = false;
        vibeMicStandbyActive = true;
        vibeMicStandbyStartedAtMs = System.currentTimeMillis();
        micMuted = true;
        updateKeyboardViewState();
    }

    private void stopVibeMicStandby() {
        final boolean wasActive = vibeMicStandbyActive;
        vibeMicStandbyActive = false;
        vibeMicStandbyStartedAtMs = 0L;
        if (wasActive) {
            if (nativeHandle != 0L) {
                NativeBridge.setNativeMicLocalMuted(nativeHandle, true);
                NativeBridge.stopNativeMicCapture(nativeHandle);
                NativeBridge.requestMicHotStandby(nativeHandle, false);
            }
            micMuted = true;
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQ_RECORD_AUDIO_VIBE) {
            final boolean granted = grantResults != null && grantResults.length > 0
                && grantResults[0] == PackageManager.PERMISSION_GRANTED;
            if (granted && page == UiModels.Page.KEYBOARD && keyboardVibeActive
                    && vibeSettings.phoneMicEnabled) {
                vibeMicStartFailed = false;
                startVibeMicStandbyIfEligible(false);
            } else if (!granted) {
                showToast("未授予麦克风权限，已切换为仅发听写热键模式");
            }
            updateKeyboardViewState();
            return;
        }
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
            if (nativeHandle != 0L && isTransportConnected()) {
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
                startLocalMicNow(
                    token.sessionGen, token.hostRequestGen,
                    micGate.effectiveMuted(token.sessionGen, token.hostRequestGen, liveRemoteMuted));
            } else if (decision == MicSessionGate.PermissionDecision.REPORT_DENIED) {
                stopLocalMicCapture(false);
                boolean reported = true;
                if (nativeHandle != 0L) {
                    reported = token != null
                        ? NativeBridge.reportMicPermissionDeniedForRequest(
                            nativeHandle, token.sessionGen, token.hostRequestGen)
                        : NativeBridge.sendMicControl(nativeHandle, 5, 0x04, 48000, 1);
                }
                if (reported) {
                    showToast("未授予麦克风权限，无法开启平板麦克风");
                }
                updateDisplayHudState();
            } else {
                if (micActive || isLocalMicCapturerRunning()) {
                    stopLocalMicCapture(false);
                    updateDisplayHudState();
                }
            }
        } else if (requestCode == REQ_CAMERA_QR) {
            final boolean granted = grantResults != null && grantResults.length > 0
                && grantResults[0] == PackageManager.PERMISSION_GRANTED;
            if (granted) {
                openQrScanner();
            } else {
                showToast("未授予相机权限，可改用粘贴配对链接");
                showLanQrUriDialog();
            }
        }
    }

    private void stopSession() {
        stopSessionForHandle(nativeHandle);
    }

    private void stopSessionForHandle(long handle) {
        closeDisplayKeyboard(true);
        defaultConnectModeController.resetSession();
        clearPendingMirrorAutoEnter();
        syncBackgroundAudioKeepAlive(false);
        pendingMicPermissionToken = null;
        micGate.onDisconnectOrStopService();
        stopLocalMicCaptureForHandle(handle, false);
        releaseExternalInput();
        displayInput.resetSession();
        hideDisplayGestureToastImmediate();
        if (handle == 0L) return;
        pendingDescriptor = null;
        NativeBridge.requestStop(handle);
        if (accessoryLink != null) {
            accessoryLink.close();
        }
        NativeBridge.stop(handle);
        started = false;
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

    private String collectLocalNetHintsJson() {
        final JSONArray hints = new JSONArray();
        try {
            final Enumeration<NetworkInterface> ifaces = NetworkInterface.getNetworkInterfaces();
            if (ifaces == null) {
                return "[]";
            }
            final Set<String> seenIps = new HashSet<>();
            while (ifaces.hasMoreElements()) {
                final NetworkInterface iface = ifaces.nextElement();
                if (iface == null) {
                    continue;
                }
                try {
                    if (!iface.isUp() || iface.isLoopback()) {
                        continue;
                    }
                } catch (Exception ignored) {
                    continue;
                }
                final String ifName = iface.getName() != null ? iface.getName().trim() : "";
                final List<InterfaceAddress> addrs = iface.getInterfaceAddresses();
                if (addrs == null) {
                    continue;
                }
                for (int i = 0; i < addrs.size(); i++) {
                    final InterfaceAddress ifaceAddr = addrs.get(i);
                    if (ifaceAddr == null) {
                        continue;
                    }
                    final InetAddress inet = ifaceAddr.getAddress();
                    if (!(inet instanceof Inet4Address)) {
                        continue;
                    }
                    final String ip = inet.getHostAddress();
                    if (ip == null || !LanClientPolicy.isPrivateLanIpv4(ip, false)
                            || !seenIps.add(ip)) {
                        continue;
                    }
                    final String mask = LanClientPolicy.prefixLengthToNetmask(
                        ifaceAddr.getNetworkPrefixLength());
                    final JSONObject item = new JSONObject();
                    item.put("name", ifName);
                    item.put("ip", ip);
                    item.put("mask", mask);
                    hints.put(item);
                }
            }
        } catch (Throwable ignored) {
            return "[]";
        }
        return hints.toString();
    }

    private void evictStaleLanHost(String ip, String fingerprint) {
        final String trimmedIp = ip != null ? ip.trim() : "";
        final String trimmedFp = fingerprint != null ? fingerprint.trim() : "";
        if (trimmedIp.isEmpty() && trimmedFp.isEmpty()) {
            return;
        }
        lanDiscoveryCache.evictHost(trimmedIp, trimmedFp);
        for (int i = lanUdpHosts.size() - 1; i >= 0; i--) {
            final LanClientPolicy.LanHostEntry cur = lanUdpHosts.get(i);
            if (cur == null) continue;
            final boolean ipMatch = !trimmedIp.isEmpty() && cur.ip.equalsIgnoreCase(trimmedIp);
            final boolean fpMatch = !trimmedFp.isEmpty() && !cur.fingerprint.isEmpty()
                && cur.fingerprint.equalsIgnoreCase(trimmedFp);
            if (ipMatch || fpMatch) {
                lanUdpHosts.remove(i);
            }
        }
        for (int i = lanNsdHosts.size() - 1; i >= 0; i--) {
            final LanClientPolicy.LanHostEntry cur = lanNsdHosts.get(i);
            if (cur == null) continue;
            final boolean ipMatch = !trimmedIp.isEmpty() && cur.ip.equalsIgnoreCase(trimmedIp);
            final boolean fpMatch = !trimmedFp.isEmpty() && !cur.fingerprint.isEmpty()
                && cur.fingerprint.equalsIgnoreCase(trimmedFp);
            if (ipMatch || fpMatch) {
                lanNsdHosts.remove(i);
            }
        }
        rebuildMergedLanHosts();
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
            final String extraIfacesJson = collectLocalNetHintsJson();
            final String discoveredJson =
                NativeBridge.discoverLanHostsWithIfaces(800, extraIfacesJson);
            final String trustedJson = NativeBridge.getLanTrustedHosts(trustPath);
            final List<LanClientPolicy.LanHostEntry> udpParsed = parseLanHostsJson(discoveredJson, true, false);
            final List<LanClientPolicy.LanHostEntry> trustedParsed = parseLanHostsJson(trustedJson, false, true);
            handler.post(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                lanScanning = false;
                final List<LanClientPolicy.LanHostEntry> cached =
                    lanDiscoveryCache.update(udpParsed, System.currentTimeMillis());
                lanUdpHosts.clear();
                lanUdpHosts.addAll(cached);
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
                boolean isUsbIp = obj.optBoolean("isUsbIp", false);
                if (!isUsbIp && !ip.isEmpty()) {
                    final JSONArray usbIps = obj.optJSONArray("usbIps");
                    if (usbIps != null) {
                        for (int j = 0; j < usbIps.length(); j++) {
                            if (ip.equals(usbIps.optString(j, "").trim())) {
                                isUsbIp = true;
                                break;
                            }
                        }
                    }
                }
                out.add(new LanClientPolicy.LanHostEntry(
                    ip, port, name, os, fp, online, trusted, lastSeen, isUsbIp));
            }
        } catch (Exception ignored) {
        }
        return out;
    }

    private void startLanConnection(String hostIp, int port, String pin, String qrUri,
                                    String expectedFingerprint, String hostName) {
        startLanConnection(hostIp, port, pin, qrUri, expectedFingerprint, hostName, false, true);
    }

    private void startLanConnection(String hostIp, int port, String pin, String qrUri,
                                    String expectedFingerprint, String hostName,
                                    boolean isUsbIpHint, boolean userInitiated) {
        if (nativeHandle == 0L) {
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
                pendingQuickLaunchExtend = false;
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
            pendingQuickLaunchExtend = false;
            lanStatusNotice = "仅允许连接局域网私网 IP 地址";
            showToast(lanStatusNotice);
            renderAll();
            return;
        }
        boolean targetIsUsbIp = isUsbIpHint;
        if (!targetIsUsbIp) {
            for (int i = 0; i < mergedLanHosts.size(); i++) {
                final LanClientPolicy.LanHostEntry h = mergedLanHosts.get(i);
                if (h == null || !h.online) continue;
                final boolean fpHit = !resolvedFingerprint.isEmpty()
                    && !h.fingerprint.isEmpty()
                    && resolvedFingerprint.equalsIgnoreCase(h.fingerprint);
                final boolean ipHit = !resolvedIp.isEmpty() && resolvedIp.equalsIgnoreCase(h.ip);
                if ((fpHit || ipHit) && h.isUsbIp) {
                    targetIsUsbIp = true;
                    break;
                }
            }
        }
        final boolean usbConnected = (link.state == AccessoryLink.State.CONNECTED && !lanSessionActive);
        final boolean usbStreaming = usbConnected && frameReady
            && engine != null && "streaming".equals(engine.session);
        if (usbStreaming && !userInitiated && !targetIsUsbIp) {
            pendingQuickLaunchExtend = false;
            showToast("当前已通过 USB 有线连接，无需切换局域网");
            return;
        }
        final boolean allowPreemptUsb = userInitiated || targetIsUsbIp || !usbStreaming;
        if (userInitiated) {
            lanUserInitiated = true;
        }
        if (accessoryLink != null) {
            if (userInitiated || targetIsUsbIp) {
                accessoryLink.setAutoStartSuspended(true);
            }
            if (!lanSessionActive) {
                // Always stop USB cleanly and place AccessoryLink into manualHold
                // even if link.state drifted or USB was authorizing/preparing/error.
                stopSession();
                accessoryLink.disconnectSession();
            }
        }
        NativeBridge.setAudioPlaybackEnabled(nativeHandle, audioPlayback);
        NativeBridge.setAutoReconnect(nativeHandle, autoReconnect);
        displayAutoReconnectPolicy.resetForNewLinkOrManualReconnect();
        resetDisplayStallWatchdog();
        lanStreamingTrustRefreshed = false;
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
        NativeBridge.setClientHevc444Support(nativeHandle, clientSupportsHevc444);
        NativeBridge.setColorProfile(nativeHandle, colorProfileMode);
        NativeBridge.setDynamicRangeMode(nativeHandle, dynamicRangeMode);
        NativeBridge.setPreferredRefreshHz(nativeHandle, preferredRefreshHz);
        syncPreferredResolutionToNative();
        syncDisplayTrackpadTuning();
        NativeBridge.setDisplayMetrics(
            nativeHandle, metrics.widthPx, metrics.heightPx, metrics.refreshHz);
        final boolean ok = NativeBridge.startLanWithOptions(
            nativeHandle, resolvedIp, resolvedPort,
            pin != null ? pin.trim() : "", trimmedQr, resolvedFingerprint,
            lanTrustStorePath(), localDeviceLabel(), lanFecMode,
            allowPreemptUsb, targetIsUsbIp,
            surface, metrics.widthPx, metrics.heightPx, metrics.refreshHz);
        if (!ok) {
            pendingQuickLaunchExtend = false;
            lanIsUsbIp = false;
            lanUserInitiated = false;
            // Keep USB in manualHold so synchronous LAN failure never bounces back into stuck USB.
            if (accessoryLink != null && !accessoryLink.isManualHold()
                    && accessoryLink.hasAttachedAccessory()) {
                accessoryLink.disconnectSession();
            }
            syncAccessoryPreemptionPolicy();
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
        lanIsUsbIp = targetIsUsbIp;
        lanUserInitiated = userInitiated;
        started = true;
        lanTargetIp = resolvedIp;
        lanTargetPort = resolvedPort;
        lanTargetHostName = !resolvedName.isEmpty() ? resolvedName : resolvedIp;
        lanTargetFingerprint = resolvedFingerprint;
        lanActiveTransport = "lan_connecting";
        lanStatusNotice = "正在连接 " + lanTargetHostName + " (" + resolvedIp + ")…";
        syncAccessoryPreemptionPolicy();
        lastStructureKey = "";
        renderAll();
    }

    private void stopLanSession(boolean showUserToast) {
        if (nativeHandle != 0L) {
            NativeBridge.stopLan(nativeHandle);
        }
        lanSessionActive = false;
        lanConnecting = false;
        lanIsUsbIp = false;
        lanUserInitiated = false;
        lanActiveTransport = "none";
        lanTargetFingerprint = "";
        started = false;
        pendingQuickLaunchExtend = false;
        lanStreamingTrustRefreshed = false;
        syncAccessoryPreemptionPolicy();
        resetSessionUiState();
        refreshLanHosts();
        lastStructureKey = "";
        renderAll();
        if (showUserToast) {
            showToast("已断开局域网连接");
        }
    }

    private void handleForgetLanHost(LanClientPolicy.LanHostEntry host) {
        if (host == null || host.fingerprint.isEmpty()) {
            return;
        }
        StudioDialogs.showConfirmDialog(
            this, palette,
            "忘记设备并移除",
            "确定移除「" + host.hostName + "」的局域网信任记录吗？下次连接需重新配对。",
            "移除", true, () -> {
                final boolean persisted =
                    NativeBridge.forgetLanHost(lanTrustStorePath(), host.fingerprint);
                if (!LanClientPolicy.shouldFinalizeForgetLanHost(persisted)) {
                    refreshLanHosts();
                    showToast(LanClientPolicy.forgetLanHostResultMessage(host.hostName, false));
                    return;
                }
                for (int i = lanTrustedHosts.size() - 1; i >= 0; i--) {
                    if (host.fingerprint.equals(lanTrustedHosts.get(i).fingerprint)) {
                        lanTrustedHosts.remove(i);
                    }
                }
                final List<UiModels.RecentHostRecord> current =
                    UiModels.parseRecentHostsJson(recentHostsJson);
                recentHostsJson = UiModels.serializeRecentHosts(
                    UiModels.removeRecentHost(current, "lan:" + host.fingerprint));
                prefs.edit().putString(KEY_RECENT_HOSTS, recentHostsJson).apply();
                rebuildMergedLanHosts();
                refreshLanHosts();
                showToast(LanClientPolicy.forgetLanHostResultMessage(host.hostName, true));
            });
    }

    private void showLanPinDialog(String hostIp, int port, String hostName) {
        StudioDialogs.showLanPinDialog(this, palette, hostName, hostIp, port, pin -> {
            if (!LanClientPolicy.isValidPin(pin)) {
                showToast("请输入 6 位数字配对码");
                return;
            }
            startLanConnection(hostIp, port, pin, "", "", hostName);
        });
    }

    private void showLanManualDialog(String prefillIp, int prefillPort, String prefillTitle) {
        final LanClientPolicy.ManualLanProbeState probeState = new LanClientPolicy.ManualLanProbeState();
        StudioDialogs.showLanManualDialog(
            this, palette, prefillIp, prefillPort, prefillTitle,
            (ipText, portVal, pinText) -> {
                final String ip = ipText != null ? ipText.trim() : "";
                final int port = (portVal > 0 && portVal <= 65535)
                    ? portVal : LanClientPolicy.DEFAULT_TCP_PORT;
                final String pin = pinText != null ? pinText.trim() : "";
                if (!LanClientPolicy.isPrivateLanAddress(ip, false)) {
                    showToast(LanClientPolicy.formatLanError("non_private_address", "", ip));
                    return;
                }
                if (!pin.isEmpty() && !LanClientPolicy.isValidPin(pin)) {
                    showToast("配对码须为 6 位数字");
                    return;
                }
                final String expectedFp = probeState.getBoundFingerprintFor(ip);
                final String boundName = probeState.getBoundHostNameFor(ip);
                final String displayHost = !boundName.isEmpty() ? boundName : ip;
                startLanConnection(ip, port, pin, "", expectedFp, displayHost);
            },
            this::requestScanLanQr,
            (token, targetIp, gate, listener) -> {
                final String ip = targetIp != null ? targetIp.trim() : "";
                if (!LanClientPolicy.isPrivateLanAddress(ip, false)) {
                    handler.post(() -> {
                        if (isFinishing() || isDestroyed() || !gate.isDialogShowing()
                                || !probeState.canApplyProbeResult(token, gate.getCurrentIp())) {
                            return;
                        }
                        probeState.applyProbeResult(token, gate.getCurrentIp(), null);
                        showToast(LanClientPolicy.formatLanError("non_private_address", "", ip));
                        listener.onResult(null);
                    });
                    return;
                }
                new Thread(() -> {
                    final String rawJson = NativeBridge.probeLanHost(ip, 1500);
                    final List<LanClientPolicy.LanHostEntry> parsed = parseLanHostsJson(rawJson, true, false);
                    final LanClientPolicy.LanHostEntry hit = parsed.isEmpty() ? null : parsed.get(0);
                    handler.post(() -> {
                        if (isFinishing() || isDestroyed() || !gate.isDialogShowing()
                                || !probeState.canApplyProbeResult(token, gate.getCurrentIp())) {
                            return;
                        }
                        LanClientPolicy.LanHostEntry mergedHit = null;
                        if (hit != null) {
                            boolean trusted = false;
                            for (int i = 0; i < lanTrustedHosts.size(); i++) {
                                final LanClientPolicy.LanHostEntry t = lanTrustedHosts.get(i);
                                if (t != null && !hit.fingerprint.isEmpty()
                                        && hit.fingerprint.equalsIgnoreCase(t.fingerprint)) {
                                    trusted = true;
                                    break;
                                }
                            }
                            mergedHit = new LanClientPolicy.LanHostEntry(
                                hit.ip, hit.port, hit.hostName, hit.osTag, hit.fingerprint,
                                true, trusted, hit.lastSeenMs, hit.isUsbIp);
                        }
                        if (!probeState.applyProbeResult(token, gate.getCurrentIp(), mergedHit)) {
                            return;
                        }
                        if (mergedHit != null) {
                            final List<LanClientPolicy.LanHostEntry> cached =
                                lanDiscoveryCache.upsert(mergedHit, System.currentTimeMillis());
                            lanUdpHosts.clear();
                            lanUdpHosts.addAll(cached);
                            rebuildMergedLanHosts();
                        }
                        listener.onResult(mergedHit);
                    });
                }, "deskmate-lan-probe").start();
            },
            probeState);
    }

    private void requestScanLanQr() {
        if (checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) {
            openQrScanner();
        } else {
            requestPermissions(new String[] { Manifest.permission.CAMERA }, REQ_CAMERA_QR);
        }
    }

    private void openQrScanner() {
        if (isFinishing() || isDestroyed() || !(rootView instanceof ViewGroup)) {
            return;
        }
        closeQrScanner();
        qrScannerView = new QrScannerView(this, palette, new QrScannerView.Callbacks() {
            @Override
            public void onClose() {
                closeQrScanner();
            }

            @Override
            public void onSwitchToPasteUri() {
                closeQrScanner();
                showLanQrUriDialog();
            }

            @Override
            public void onQrUriScanned(String rawUri, LanClientPolicy.ParsedPairingUri parsed) {
                closeQrScanner();
                if (parsed == null || !parsed.valid) {
                    showToast(parsed != null && !parsed.error.isEmpty()
                        ? parsed.error
                        : "请扫描桌伴电脑端显示的配对二维码");
                    return;
                }
                startLanConnection(parsed.ip, parsed.port, "", rawUri, parsed.fingerprint, parsed.hostName);
            }
        });
        qrScannerView.applySafeInsets(
            safeInsets.left, safeInsets.top, safeInsets.right, safeInsets.bottom);
        ((ViewGroup) rootView).addView(qrScannerView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        qrScannerOpen = true;
        qrScannerView.start();
    }

    private void closeQrScanner() {
        qrScannerOpen = false;
        if (qrScannerView != null) {
            qrScannerView.close();
            if (qrScannerView.getParent() instanceof ViewGroup) {
                ((ViewGroup) qrScannerView.getParent()).removeView(qrScannerView);
            }
            qrScannerView = null;
        }
    }

    private void showLanQrUriDialog() {
        StudioDialogs.showLanQrUriDialog(this, palette, uri -> {
            final LanClientPolicy.ParsedPairingUri parsed = LanClientPolicy.parsePairingUri(uri, false);
            if (!parsed.valid) {
                showToast(parsed.error);
                return;
            }
            startLanConnection(parsed.ip, parsed.port, "", uri, parsed.fingerprint, parsed.hostName);
        });
    }

    @Override
    protected void onDestroy() {
        handler.removeCallbacks(refreshTick);
        handler.removeCallbacks(retryAccessory);
        handler.removeCallbacks(autoRotateReconnect);
        closeQrScanner();
        if (lanNsdDiscovery != null) {
            lanNsdDiscovery.stop();
            lanNsdDiscovery = null;
        }
        final long handle = nativeHandle;
        releaseExternalInput();
        nativeHandle = 0L;
        if (lanSessionActive && handle != 0L) {
            NativeBridge.stopLan(handle);
            lanSessionActive = false;
        }
        if (appUpdater != null) {
            appUpdater.dispose();
            appUpdater = null;
        }
        hideDisplayGestureToastImmediate();
        clearKeyboardReconnectState();
        backgroundAudioKeeper.dispose(this);
        pendingMicPermissionToken = null;
        micGate.onDisconnectOrStopService();
        stopLocalMicCaptureForHandle(handle, false);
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
        if (handle != 0L) {
            NativeBridge.setTouchEnabled(handle, false);
        }
        stopSessionForHandle(handle);
        if (accessoryLink != null) {
            accessoryLink.stop();
        }
        if (handle != 0L) {
            NativeBridge.setClipboardListener(handle, null);
            NativeBridge.destroy(handle);
        }
        super.onDestroy();
    }
}
