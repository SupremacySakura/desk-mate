package dev.deskmate.client;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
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
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.Locale;

public final class MainActivity extends Activity implements SurfaceHolder.Callback {
    private static final String PREFS_NAME = "deskmate_prefs";
    private static final String KEY_SHOW_FPS = "deskMateShowFps";
    private static final String KEY_CODEC = "deskMateCodec";
    private static final String KEY_REFRESH_HZ = "deskMateRefreshHz";
    private static final String KEY_RESOLUTION = "deskMateResolution";
    private static final String KEY_CUSTOM_WIDTH = "deskMateCustomWidth";
    private static final String KEY_CUSTOM_HEIGHT = "deskMateCustomHeight";
    private static final String KEY_SAFE_AREA_MODE = "deskMateSafeAreaMode";
    private static final String KEY_DISPLAY_ORIENTATION = "deskMateDisplayOrientation";

    private static final long DISPLAY_STALL_TIMEOUT_MS = 4000L;
    private static final long DISPLAY_DISCONNECTED_TIMEOUT_MS = 2000L;
    private static final long DISPLAY_RECONNECT_FALLBACK_MS = 5000L;
    private static final long AUTO_ROTATE_DEBOUNCE_MS = 600L;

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
    private View bottomDivider;
    private LinearLayout bottomContainer;
    private LinearLayout displayHudContainer;

    private DisplayHudController displayHudController;
    private final HomeSection homeSection = new HomeSection();
    private final SettingsSection settingsSection = new SettingsSection();
    private final DiagnosticsSection diagnosticsSection = new DiagnosticsSection();

    private AccessoryLink accessoryLink;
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
    private WindowInsets lastWindowInsets;
    private DeviceLayout.SafeInsets safeInsets = new DeviceLayout.SafeInsets(0, 0, 0, 0);
    private DeviceLayout.SafeInsets cutoutInsets = new DeviceLayout.SafeInsets(0, 0, 0, 0);
    private int cornerRadiusPx;
    private DisplayManager displayManager;
    private final DisplayManager.DisplayListener displayListener = new DisplayManager.DisplayListener() {
        @Override
        public void onDisplayAdded(int displayId) {}

        @Override
        public void onDisplayRemoved(int displayId) {}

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
    private AccessoryLink.Snapshot link =
        new AccessoryLink.Snapshot(AccessoryLink.State.SEARCHING, "starting", -1);
    private UiModels.EngineSnapshot engine;
    private String rawEngineJson = "{}";

    private boolean frameReady;
    private boolean enteredThisLink;
    private boolean controlsExpanded;
    private boolean showFps;
    private String preferredCodec = "auto";
    private int preferredRefreshHz = 0;
    private String preferredResolution = "auto";
    private int customWidth = 1920;
    private int customHeight = 1080;
    private String customResolutionError = "";
    private String safeAreaMode = DeviceLayout.SAFE_AREA_AUTO;
    private String displayOrientation = DeviceLayout.ORIENTATION_LANDSCAPE;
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
    private long droppedFrames;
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

    private String lastStructureKey = "";
    private TextView topStatusTextView;
    private View topStatusDotView;
    private LinearLayout topStatusBadgeView;
    private TextView whisperCodecView;
    private View whisperDotView;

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
                (page == UiModels.Page.DISPLAY && frameReady && !showFps) ? 1000L : 250L;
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

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_main);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        palette = StudioDrawables.palette(this);
        prefs = getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        showFps = prefs.getBoolean(KEY_SHOW_FPS, false);
        preferredCodec = UiModels.normalizeCodec(prefs.getString(KEY_CODEC, "auto"));
        preferredRefreshHz = UiModels.normalizeRefreshHz(prefs.getInt(KEY_REFRESH_HZ, 0));
        preferredResolution = UiModels.normalizeResolutionKey(prefs.getString(KEY_RESOLUTION, "auto"));
        customWidth = UiModels.clampCustomWidth(prefs.getInt(KEY_CUSTOM_WIDTH, 1920));
        customHeight = UiModels.clampCustomHeight(prefs.getInt(KEY_CUSTOM_HEIGHT, 1080));
        safeAreaMode = DeviceLayout.normalizeSafeAreaMode(
            prefs.getString(KEY_SAFE_AREA_MODE, DeviceLayout.SAFE_AREA_AUTO));
        displayOrientation = DeviceLayout.normalizeOrientationMode(
            prefs.getString(KEY_DISPLAY_ORIENTATION, DeviceLayout.ORIENTATION_LANDSCAPE));
        isPhone = DeviceLayout.isPhoneDevice(this);
        compactLayout = DeviceLayout.isCompactLayout(this);
        cornerRadiusPx = DeviceLayout.readRoundedCornerRadiusPx(this, null, isPhone);

        rootView = findViewById(R.id.root);
        surfaceView = findViewById(R.id.video_surface);
        shellContainer = findViewById(R.id.shell_container);
        displayHudContainer = findViewById(R.id.display_hud);

        shellContainer.setBackgroundColor(palette.canvas);
        shellContainer.setClickable(true);
        shellContainer.setFocusable(true);
        refreshBatteryLevel(true);
        initShellSkeleton();

        displayHudController = new DisplayHudController(this, isPhone, displayHudContainer);
        displayHudController.init(
            () -> navigate(UiModels.Page.HOME),
            this::toggleDisplayOrientationInSession,
            () -> {
                controlsExpanded = !controlsExpanded;
                updateDisplayHudState();
            });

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

        nativeHandle = NativeBridge.create();
        reportDisplayMetrics();
        NativeBridge.setPreferredCodec(nativeHandle, preferredCodec);
        NativeBridge.setPreferredRefreshHz(nativeHandle, preferredRefreshHz);
        syncPreferredResolutionToNative();
        NativeBridge.setTouchEnabled(nativeHandle, false);

        accessoryLink = new AccessoryLink(this, new AccessoryLink.Listener() {
            @Override
            public void onStateChanged(AccessoryLink.Snapshot snapshot) {
                if (snapshot.state != AccessoryLink.State.CONNECTED &&
                    link.state == AccessoryLink.State.CONNECTED) {
                    resetSessionUiState();
                }
                link = snapshot;
                renderAll();
            }

            @Override
            public void onAccessory(ParcelFileDescriptor descriptor, UsbAccessory accessory) {
                pendingDescriptor = descriptor;
                startSession();
                renderAll();
            }

            @Override
            public void onDetached() {
                pendingDescriptor = null;
                stopSession();
                resetSessionUiState();
                renderAll();
                handler.removeCallbacks(retryAccessory);
                handler.postDelayed(retryAccessory, 500L);
            }
        });

        DeviceLayout.applyWindowPresentation(this, isPhone, false, effectiveOrientationMode());
        renderAll();
        accessoryLink.start();
        handler.post(refreshTick);
    }

    @Override
    protected void onResume() {
        super.onResume();
        activityResumed = true;
        displayStallSince = 0L;
    }

    @Override
    protected void onPause() {
        activityResumed = false;
        displayStallSince = 0L;
        super.onPause();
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
            headerDivider.setBackgroundColor(palette.hairline);
        }
        if (bottomDivider != null) {
            bottomDivider.setBackgroundColor(palette.hairline);
        }
        DeviceLayout.applyWindowPresentation(
            this, isPhone, page == UiModels.Page.DISPLAY, effectiveOrientationMode());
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
        if (page == UiModels.Page.DIAGNOSTICS) {
            navigate(UiModels.Page.SETTINGS);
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

        headerDivider = UiModels.makeHairlineDivider(this, palette.hairline, 0.8f);
        headerDivider.setVisibility(View.GONE);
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

        bottomDivider = UiModels.makeHairlineDivider(this, palette.hairline, 0.8f);
        shellContainer.addView(bottomDivider);

        bottomContainer = new LinearLayout(this);
        bottomContainer.setOrientation(LinearLayout.HORIZONTAL);
        bottomContainer.setGravity(Gravity.CENTER_VERTICAL);
        shellContainer.addView(bottomContainer, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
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
        frameReady = false;
        enteredThisLink = false;
        fps = 0;
        rxFps = 0;
        dropRatePct = 0.0;
        bitrateMbps = 0.0;
        decodeAvgMs = -1.0;
        linkRttMs = -1.0;
        activeCodec = "";
        activeResolution = "";
        droppedFrames = 0L;
        codecChangedWhileConnected = false;
        refreshChangedWhileConnected = false;
        resolutionChangedWhileConnected = false;
        safeAreaChangedWhileConnected = false;
        orientationChangedWhileConnected = false;
        sessionPortraitOverride = null;
        handler.removeCallbacks(autoRotateReconnect);
        lastRendered = 0L;
        lastReceived = 0L;
        lastDropped = 0L;
        lastRxBytes = 0L;
        lastSampleAt = 0L;
        resetDisplayStallWatchdog();
        engine = null;
        rawEngineJson = "{}";
        applyWindowPreferredRefreshRate(0.0f);
        syncTouchCapture();
        if (page == UiModels.Page.DISPLAY) {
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
        if (link.state == AccessoryLink.State.CONNECTED && engine != null) {
            updateTelemetry(engine);
            if ("disconnected".equals(engine.session) ||
                "stopped".equals(engine.session) ||
                "failed".equals(engine.session)) {
                frameReady = false;
                fps = 0;
                rxFps = 0;
                dropRatePct = 0.0;
                bitrateMbps = 0.0;
                decodeAvgMs = -1.0;
                linkRttMs = -1.0;
                applyWindowPreferredRefreshRate(0.0f);
                if (page == UiModels.Page.DISPLAY) {
                    enteredThisLink = false;
                    resetDisplayStallWatchdog();
                    syncTouchCapture();
                    navigate(UiModels.Page.HOME);
                    return;
                }
                syncTouchCapture();
                renderAll();
                return;
            }
            if ("streaming".equals(engine.session) &&
                "attached".equals(engine.surface) &&
                engine.decoderRendered > 0L) {
                frameReady = true;
                applyWindowPreferredRefreshRate(UiModels.parseNegotiatedRefreshHz(activeResolution));
                if (!enteredThisLink) {
                    enteredThisLink = true;
                    navigate(UiModels.Page.DISPLAY);
                    return;
                }
            } else if (!"streaming".equals(engine.session) &&
                       !"paused".equals(engine.session)) {
                frameReady = false;
                applyWindowPreferredRefreshRate(0.0f);
            }
            if (page == UiModels.Page.DISPLAY) {
                final long nowMs = System.currentTimeMillis();
                final boolean sessionStreaming = "streaming".equals(engine.session);
                final boolean sessionPaused = "paused".equals(engine.session);
                final boolean surfaceAttached = "attached".equals(engine.surface);
                final long renderedNow = engine.decoderRendered;
                final long receivedNow = engine.framesReceived;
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
                        : DISPLAY_DISCONNECTED_TIMEOUT_MS;
                    if (nowMs - displayStallSince >= stallLimit) {
                        if (!sessionStreaming) {
                            resetDisplayStallWatchdog();
                            frameReady = false;
                            enteredThisLink = false;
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
        } else if (page == UiModels.Page.DISPLAY) {
            resetDisplayStallWatchdog();
            navigate(UiModels.Page.HOME);
            return;
        }
        renderAll();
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
            // Keep previous battery level if query fails.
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
            droppedFrames = 0L;
            return;
        }
        final String prevResolution = activeResolution;
        activeCodec = parsed.codec != null ? parsed.codec : "";
        activeResolution = parsed.resolution != null ? parsed.resolution : "";
        final long totalDropped = parsed.framesDropped + parsed.decoderDropped;
        droppedFrames = totalDropped;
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
        controlsExpanded = false;
        if (leavingDisplay) {
            handler.removeCallbacks(autoRotateReconnect);
            sessionPortraitOverride = null;
        }
        resetDisplayStallWatchdog();
        page = target;
        if (target == UiModels.Page.DISPLAY) {
            refreshBatteryLevel(true);
        }
        syncTouchCapture();
        DeviceLayout.applyWindowPresentation(
            this, isPhone, page == UiModels.Page.DISPLAY, effectiveOrientationMode());
        lastStructureKey = "";
        renderAll();
        applyChromeInsets();
        applyDisplayViewport();
        if (leavingDisplay) {
            handler.removeCallbacks(refreshTick);
            handler.post(refreshTick);
        }
    }

    private void syncTouchCapture() {
        final boolean active =
            (page == UiModels.Page.DISPLAY && link.state == AccessoryLink.State.CONNECTED && frameReady);
        if (active != touchCaptureActive) {
            touchCaptureActive = active;
            if (nativeHandle != 0L) {
                NativeBridge.setTouchEnabled(nativeHandle, active);
            }
        }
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
        if (orientation == Configuration.ORIENTATION_PORTRAIT) {
            return true;
        }
        if (orientation == Configuration.ORIENTATION_LANDSCAPE) {
            return false;
        }
        final int w = rootView != null && rootView.getWidth() > 0
            ? rootView.getWidth()
            : getResources().getDisplayMetrics().widthPixels;
        final int h = rootView != null && rootView.getHeight() > 0
            ? rootView.getHeight()
            : getResources().getDisplayMetrics().heightPixels;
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
        if (sessionPortraitOverride != null) {
            return sessionPortraitOverride;
        }
        if (DeviceLayout.ORIENTATION_PORTRAIT.equals(displayOrientation)) {
            return true;
        }
        if (DeviceLayout.ORIENTATION_AUTO.equals(displayOrientation)) {
            return isCurrentConfigurationPortrait();
        }
        return false;
    }

    private void selectDisplayOrientation(String mode) {
        final String normalized = DeviceLayout.normalizeOrientationMode(mode);
        if (displayOrientation.equals(normalized) && sessionPortraitOverride == null) {
            return;
        }
        displayOrientation = normalized;
        sessionPortraitOverride = null;
        handler.removeCallbacks(autoRotateReconnect);
        prefs.edit().putString(KEY_DISPLAY_ORIENTATION, normalized).apply();
        reportDisplayMetrics();
        syncPreferredResolutionToNative();
        DeviceLayout.applyWindowPresentation(
            this, isPhone, page == UiModels.Page.DISPLAY, effectiveOrientationMode());
        if (link.state == AccessoryLink.State.CONNECTED) {
            orientationChangedWhileConnected = true;
        }
        renderAll();
    }

    private void applyDisplayOrientationSwitch() {
        handler.removeCallbacks(autoRotateReconnect);
        DeviceLayout.applyWindowPresentation(
            this, isPhone, page == UiModels.Page.DISPLAY, effectiveOrientationMode());
        reportDisplayMetrics();
        syncPreferredResolutionToNative();
        if (link.state == AccessoryLink.State.CONNECTED && started && nativeHandle != 0L) {
            displayAutoReconnectAttempted = true;
            displayAutoReconnectAt = System.currentTimeMillis();
            displayReconnectBaselineRendered = engine != null ? engine.decoderRendered : lastRendered;
            displayReconnectSawTransition = false;
            displayStallSince = 0L;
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
            winW,
            winH,
            cutoutInsets,
            cornerRadiusPx,
            DeviceLayout.safeDensity(this),
            isPhone,
            safeAreaMode,
            activeResolution);
    }

    private void applyDisplayViewport() {
        if (surfaceView == null) {
            return;
        }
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
        if (displayHudContainer != null) {
            displayHudContainer.setPadding(
                Math.max(dp(14f), vp.safeLeftPx + dp(6f)),
                Math.max(dp(10f), vp.safeTopPx + dp(8f)),
                Math.max(dp(14f), vp.safeRightPx + dp(6f)),
                0);
        }
    }

    private void reportDisplayMetrics() {
        if (nativeHandle == 0L) {
            return;
        }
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
            if (compactLayout) {
                headerContainer.setPadding(
                    dp(16f) + safeInsets.left,
                    Math.max(safeInsets.top + dp(6f), dp(14f)),
                    dp(16f) + safeInsets.right,
                    dp(10f));
            } else {
                headerContainer.setPadding(
                    dp(28f) + safeInsets.left,
                    Math.max(safeInsets.top + dp(8f), dp(18f)),
                    dp(28f) + safeInsets.right,
                    dp(10f));
            }
        }
        if (bottomContainer != null) {
            if (compactLayout) {
                bottomContainer.setPadding(
                    dp(12f) + safeInsets.left, dp(6f),
                    dp(12f) + safeInsets.right, Math.max(dp(8f), safeInsets.bottom));
            } else {
                bottomContainer.setMinimumHeight(dp(32f) + safeInsets.bottom);
                bottomContainer.setPadding(
                    dp(28f) + safeInsets.left, dp(6f),
                    dp(28f) + safeInsets.right, Math.max(dp(6f), safeInsets.bottom));
            }
        }
        if (displayHudContainer != null) {
            final DeviceLayout.DisplayViewport vp = currentDisplayViewport();
            displayHudContainer.setPadding(
                Math.max(dp(14f), vp.safeLeftPx + dp(6f)),
                Math.max(dp(10f), vp.safeTopPx + dp(8f)),
                Math.max(dp(14f), vp.safeRightPx + dp(6f)),
                0);
        }
    }

    private void renderAll() {
        if (page == UiModels.Page.DISPLAY) {
            shellContainer.setVisibility(View.GONE);
            displayHudContainer.setVisibility(View.VISIBLE);
            applyDisplayViewport();
            updateDisplayHudState();
            return;
        }

        displayHudContainer.setVisibility(View.GONE);
        shellContainer.setVisibility(View.VISIBLE);

        final String structureKey = palette.dark + "|" + compactLayout + "|" + page.name()
            + "|" + link.state.name() + "|" + frameReady + "|" + isDisconnected()
            + "|" + isPeerDisconnected() + "|" + codecChangedWhileConnected
            + "|" + refreshChangedWhileConnected + "|" + resolutionChangedWhileConnected
            + "|" + preferredResolution.equals("custom")
            + "|" + safeAreaChangedWhileConnected
            + "|" + orientationChangedWhileConnected
            + "|" + settingsCategory.name() + "|" + mobileExpandedCategory
            + "|" + resolutionExpanded + "|" + refreshExpanded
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
                controlsExpanded, resolveEffectivePortrait(), showFps, fps, rxFps, bitrateMbps,
                activeCodec, activeResolution, dropRatePct,
                linkRttMs, decodeAvgMs, batteryLevel);
        }
    }

    private void rebuildShellViews() {
        lastBadgeStateKey = "";
        topStatusTextView = null;
        topStatusDotView = null;
        topStatusBadgeView = null;
        whisperCodecView = null;
        whisperDotView = null;
        homeSection.clear();
        settingsSection.clear();
        diagnosticsSection.clear();

        buildHeader();
        buildScrollBody();
        buildBottomBar();
    }

    private void buildHeader() {
        headerContainer.removeAllViews();
        headerContainer.setBackgroundColor(palette.canvas);

        if (compactLayout) {
            if (page != UiModels.Page.HOME) {
                headerContainer.addView(makeBackHeaderButton(dp(32f), dp(12f)));
            } else {
                headerContainer.addView(makeBrandTitle());
            }
            final View spacer = new View(this);
            headerContainer.addView(spacer, new LinearLayout.LayoutParams(0, 1, 1f));
            headerContainer.addView(makeStatusBadge());
            return;
        }

        if (page != UiModels.Page.HOME) {
            headerContainer.addView(makeBackHeaderButton(dp(34f), dp(13f)));
        } else {
            headerContainer.addView(makeBrandTitle(), UiModels.rightMarginLp(this, 10f));
            headerContainer.addView(makeStatusBadge());
        }

        final View spacer = new View(this);
        headerContainer.addView(spacer, new LinearLayout.LayoutParams(0, 1, 1f));

        final LinearLayout pillGroup = new LinearLayout(this);
        pillGroup.setOrientation(LinearLayout.HORIZONTAL);
        pillGroup.setGravity(Gravity.CENTER_VERTICAL);
        pillGroup.setPadding(dp(3f), dp(3f), dp(3f), dp(3f));
        pillGroup.setBackground(StudioDrawables.pill(
            this, palette.subtle, Color.TRANSPARENT, 0f));
        pillGroup.addView(makeHeaderTab(UiModels.Page.HOME, "连接"));
        pillGroup.addView(makeHeaderTab(UiModels.Page.SETTINGS, "设置"));
        pillGroup.addView(makeHeaderTab(UiModels.Page.DIAGNOSTICS, "诊断"));
        headerContainer.addView(pillGroup);
    }

    private View makeStatusBadge() {
        topStatusBadgeView = new LinearLayout(this);
        topStatusBadgeView.setOrientation(LinearLayout.HORIZONTAL);
        topStatusBadgeView.setGravity(Gravity.CENTER_VERTICAL);
        topStatusBadgeView.setPadding(dp(10f), dp(4f), dp(10f), dp(4f));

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

    private View makeBrandTitle() {
        final TextView brand = new TextView(this);
        brand.setText("桌伴副屏");
        brand.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15f);
        brand.setTypeface(Typeface.DEFAULT_BOLD);
        brand.setTextColor(palette.ink);
        return brand;
    }

    private View makeBackHeaderButton(int heightPx, int padHPx) {
        final LinearLayout btn = new LinearLayout(this);
        btn.setOrientation(LinearLayout.HORIZONTAL);
        btn.setGravity(Gravity.CENTER_VERTICAL);
        btn.setPadding(padHPx, 0, padHPx, 0);
        btn.setBackground(StudioDrawables.pill(
            this, palette.subtle, Color.TRANSPARENT, 0f));
        btn.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, heightPx));

        final TextView label = new TextView(this);
        label.setText("返回");
        label.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        label.setTextColor(palette.ink);
        label.setGravity(Gravity.CENTER_VERTICAL);
        UiIcons.setLeadingCompoundIcon(label, R.drawable.ic_quiet_back, palette.inkSecondary, 18f, 5f);
        btn.addView(label);

        UiModels.attachPressScale(btn);
        btn.setOnClickListener(v -> onBackPressed());
        return btn;
    }

    private View makeHeaderTab(UiModels.Page target, String labelText) {
        final boolean active = (page == target);
        final TextView tv = new TextView(this);
        tv.setText(labelText);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        tv.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        tv.setTextColor(active ? palette.ink : palette.inkSecondary);
        tv.setGravity(Gravity.CENTER);
        tv.setPadding(dp(14f), dp(6f), dp(14f), dp(6f));
        if (active) {
            tv.setBackground(StudioDrawables.pill(this, palette.segThumb, Color.TRANSPARENT, 0f));
        }
        UiModels.attachPressScale(tv);
        tv.setOnClickListener(v -> navigate(target));
        return tv;
    }

    private SettingsSection.Callbacks settingsCallbacks() {
        return new SettingsSection.Callbacks() {
            @Override
            public void onSelectCategory(UiModels.SettingsCategory category) {
                if (settingsCategory != category) {
                    settingsCategory = category;
                    renderAll();
                }
            }

            @Override
            public void onToggleMobileCategory(String categoryName) {
                UiModels.beginGentleTransition(contentContainer);
                mobileExpandedCategory = categoryName.equals(mobileExpandedCategory) ? "" : categoryName;
                renderAll();
            }

            @Override
            public void onToggleResolutionExpanded() {
                UiModels.beginGentleTransition(
                    compactLayout ? contentContainer : settingsSplitContainer);
                resolutionExpanded = !resolutionExpanded;
                renderAll();
            }

            @Override
            public void onToggleRefreshExpanded() {
                UiModels.beginGentleTransition(
                    compactLayout ? contentContainer : settingsSplitContainer);
                refreshExpanded = !refreshExpanded;
                renderAll();
            }

            @Override
            public void onToggleShowFps(boolean enabled) {
                showFps = enabled;
                prefs.edit().putBoolean(KEY_SHOW_FPS, enabled).apply();
            }

            @Override
            public void onSelectSafeArea(String mode) {
                selectSafeAreaMode(mode);
            }

            @Override
            public void onSelectDisplayOrientation(String mode) {
                selectDisplayOrientation(mode);
            }

            @Override
            public void onSelectCodec(String codec) {
                selectCodec(codec);
            }

            @Override
            public void onSelectResolution(String key) {
                selectResolution(key);
            }

            @Override
            public void onApplyCustomResolution(String rawWidth, String rawHeight) {
                applyCustomResolution(rawWidth, rawHeight);
            }

            @Override
            public void onSelectRefreshHz(int encodedHz) {
                selectRefreshHz(encodedHz);
            }

            @Override
            public void onReconnect() {
                triggerReconnect();
            }

            @Override
            public void onOpenDiagnostics() {
                navigate(UiModels.Page.DIAGNOSTICS);
            }
        };
    }

    private boolean hasPendingReconnectChange() {
        return link.state == AccessoryLink.State.CONNECTED && (
            codecChangedWhileConnected
                || refreshChangedWhileConnected
                || resolutionChangedWhileConnected
                || safeAreaChangedWhileConnected
                || orientationChangedWhileConnected
        );
    }

    private void buildScrollBody() {
        contentContainer.removeAllViews();
        settingsSplitContainer.removeAllViews();
        if (page == UiModels.Page.SETTINGS && !compactLayout) {
            scrollView.setVisibility(View.GONE);
            settingsSplitContainer.setVisibility(View.VISIBLE);
            settingsSection.buildSplit(
                this, palette, settingsSplitContainer, settingsCategory, isPhone, showFps,
                preferredResolution, customWidth, customHeight,
                resolutionExpanded, refreshExpanded, hasPendingReconnectChange(),
                settingsCallbacks());
            return;
        }
        settingsSplitContainer.setVisibility(View.GONE);
        scrollView.setVisibility(View.VISIBLE);
        contentContainer.setGravity((!compactLayout && page == UiModels.Page.HOME)
            ? Gravity.CENTER
            : (Gravity.TOP | Gravity.CENTER_HORIZONTAL));

        if (page == UiModels.Page.HOME) {
            homeSection.build(
                this, palette, contentContainer, compactLayout, isPhone,
                link.state, frameReady, isDisconnected(),
                new HomeSection.Callbacks() {
                    @Override
                    public void onRetryUsb() {
                        accessoryLink.retry();
                    }

                    @Override
                    public void onReconnect() {
                        triggerReconnect();
                    }

                    @Override
                    public void onEnterDisplay() {
                        navigate(UiModels.Page.DISPLAY);
                    }

                    @Override
                    public void onOpenSettings() {
                        navigate(UiModels.Page.SETTINGS);
                    }

                    @Override
                    public void onOpenDiagnostics() {
                        navigate(UiModels.Page.DIAGNOSTICS);
                    }
                });
        } else if (page == UiModels.Page.SETTINGS) {
            settingsSection.buildCompact(
                this, palette, contentContainer, mobileExpandedCategory, isPhone, showFps,
                preferredResolution, customWidth, customHeight,
                resolutionExpanded, refreshExpanded, hasPendingReconnectChange(),
                settingsCallbacks());
        } else {
            diagnosticsSection.build(
                this, palette, contentContainer, compactLayout,
                new DiagnosticsSection.Callbacks() {
                    @Override
                    public void onReconnectUsb() {
                        triggerReconnect();
                    }

                    @Override
                    public void onBackSettings() {
                        navigate(UiModels.Page.SETTINGS);
                    }

                    @Override
                    public void onBackHome() {
                        navigate(UiModels.Page.HOME);
                    }
                });
        }
    }

    private void buildBottomBar() {
        bottomContainer.removeAllViews();
        bottomContainer.setBackgroundColor(palette.surface);

        if (compactLayout) {
            final LinearLayout track = new LinearLayout(this);
            track.setOrientation(LinearLayout.HORIZONTAL);
            track.setGravity(Gravity.CENTER_VERTICAL);
            track.setPadding(dp(3f), dp(3f), dp(3f), dp(3f));
            track.setBackground(StudioDrawables.pill(
                this, palette.subtle, Color.TRANSPARENT, 0f));
            track.addView(makeBottomTab(UiModels.Page.HOME, "连接"));
            track.addView(makeBottomTab(UiModels.Page.SETTINGS, "设置"));
            track.addView(makeBottomTab(UiModels.Page.DIAGNOSTICS, "诊断"));
            bottomContainer.addView(track, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            return;
        }

        final TextView leftNote = new TextView(this);
        leftNote.setText("USB-C AOA 硬件直连 · 自动 HiDPI 虚拟屏 · 多点与双指触控");
        leftNote.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        leftNote.setTextColor(palette.inkMuted);
        bottomContainer.addView(leftNote, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final LinearLayout rightGroup = new LinearLayout(this);
        rightGroup.setOrientation(LinearLayout.HORIZONTAL);
        rightGroup.setGravity(Gravity.CENTER_VERTICAL);

        whisperDotView = new View(this);
        final LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(dp(6f), dp(6f));
        dotLp.rightMargin = dp(6f);
        rightGroup.addView(whisperDotView, dotLp);

        whisperCodecView = new TextView(this);
        whisperCodecView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        whisperCodecView.setTextColor(palette.inkSecondary);
        rightGroup.addView(whisperCodecView);

        bottomContainer.addView(rightGroup);
    }

    private View makeBottomTab(UiModels.Page target, String labelText) {
        final boolean active = (page == target);
        final TextView tv = new TextView(this);
        tv.setText(labelText);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        tv.setGravity(Gravity.CENTER);
        tv.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        tv.setTextColor(active ? palette.ink : palette.inkSecondary);
        tv.setPadding(dp(8f), dp(7f), dp(8f), dp(7f));
        if (active) {
            tv.setBackground(StudioDrawables.pill(
                this, palette.segThumb, Color.TRANSPARENT, 0f));
        }
        UiModels.attachPressScale(tv);
        tv.setOnClickListener(v -> navigate(target));
        tv.setLayoutParams(new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return tv;
    }

    private void updateShellLiveValues() {
        final int dotColor = statusAccentColor();
        if (topStatusDotView != null) {
            topStatusDotView.setBackground(StudioDrawables.circleDot(dotColor));
        }
        if (topStatusBadgeView != null && topStatusTextView != null) {
            final String badgeKey = palette.dark + "|" + shortStatusLabel() + "|" + link.state.name()
                + "|" + frameReady + "|" + isDisconnected() + "|" + isPeerDisconnected();
            UiModels.setTextIfChanged(topStatusTextView, shortStatusLabel());
            if (!badgeKey.equals(lastBadgeStateKey)) {
                lastBadgeStateKey = badgeKey;
                final int fg;
                final int bg;
                if (frameReady) {
                    fg = palette.accent;
                    bg = palette.accentSoft;
                } else if (isDisconnected()) {
                    if (isPeerDisconnected()) {
                        fg = palette.inkSecondary;
                        bg = palette.subtle;
                    } else {
                        fg = palette.warning;
                        bg = palette.warningSoft;
                    }
                } else if (link.state == AccessoryLink.State.CONNECTED) {
                    fg = palette.positive;
                    bg = palette.positiveSoft;
                } else if (link.state == AccessoryLink.State.AUTHORIZING) {
                    fg = palette.warning;
                    bg = palette.warningSoft;
                } else if (link.state == AccessoryLink.State.ERROR) {
                    fg = palette.danger;
                    bg = palette.dangerSoft;
                } else {
                    fg = palette.inkSecondary;
                    bg = palette.subtle;
                }
                topStatusTextView.setTextColor(fg);
                topStatusBadgeView.setBackground(StudioDrawables.pill(this, bg, Color.TRANSPARENT, 0f));
            }
        }

        final WiredLinkSchematicView schematic = page == UiModels.Page.HOME
            ? homeSection.getSchematicView()
            : diagnosticsSection.getSchematicView();
        if (schematic != null) {
            schematic.updateState(
                link.state == AccessoryLink.State.CONNECTED,
                frameReady,
                isDisconnected(),
                isPeerDisconnected(),
                fps,
                activeCodec,
                activeResolution,
                page != UiModels.Page.HOME || compactLayout,
                isPhone);
        }

        homeSection.updateLiveValues(
            statusTitle(), statusDetail(), activeCodec, activeResolution,
            preferredCodec, fps, bitrateMbps);

        settingsSection.updateLiveValues(
            this, palette, activeCodec, activeResolution,
            safeAreaMode, displayOrientation, preferredCodec, preferredResolution,
            customWidth, customHeight, customResolutionError, preferredRefreshHz);

        diagnosticsSection.updateValues(diagnosticValues());

        if (whisperDotView != null) {
            whisperDotView.setBackground(StudioDrawables.circleDot(dotColor));
        }
        if (whisperCodecView != null) {
            final String codecPart = !activeCodec.isEmpty()
                ? activeCodec
                : preferredCodec.toUpperCase(Locale.US);
            final String resPart = !activeResolution.isEmpty() ? activeResolution : "待机";
            UiModels.setTextIfChanged(whisperCodecView, codecPart + " · " + resPart);
        }
    }

    private String[] diagnosticValues() {
        final String rttLabel = linkRttMs >= 0.0
            ? String.format(Locale.US, "%.1f ms", linkRttMs)
            : "--";
        final String decodeLabel = decodeAvgMs >= 0.0
            ? String.format(Locale.US, "%.2f ms", decodeAvgMs)
            : "--";
        final String resTarget = UiModels.resolutionDisplayName(
            preferredResolution, customWidth, customHeight);
        if (engine == null) {
            return new String[] {
                statusTitle(),
                link.message,
                "尚未建立",
                "未协商（偏好：" + UiModels.codecDisplayName(preferredCodec) + "）",
                "未协商（目标：" + resTarget + " · " + UiModels.refreshDisplayName(preferredRefreshHz) + "）",
                "Rx 0 / Rd 0 FPS · 0.0 Mbps · 丢帧 0.00%",
                "USB RTT -- · 解码 --",
                "pushMax 0.00ms · out 0.00/0.00/0.00ms",
                "收 0 · 交 0 · 渲 0 · 丢 0 · 错 0",
                "已发送 0 · 丢弃 0",
                "无",
                "暂无会话数据"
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
            ? (engine.displayResolution + "@")
            : "";
        return new String[] {
            statusTitle(),
            link.message,
            engine.session,
            (!engine.codec.isEmpty() ? engine.codec : "未协商")
                + "（偏好：" + UiModels.codecDisplayName(engine.preferredCodec) + "）",
            spec + "（目标：" + resTarget + " · " + targetLabel
                + " / 屏幕 " + dispResPart + engine.displayRefreshHz + "Hz）",
            "Rx " + rxFps + " / Rd " + fps + " FPS · "
                + String.format(Locale.US, "%.1f", bitrateMbps) + " Mbps · 丢帧 "
                + String.format(Locale.US, "%.2f%%", dropRatePct),
            "USB RTT " + rttLabel + " · 解码 " + decodeLabel,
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
        if (link.state != AccessoryLink.State.CONNECTED || frameReady || engine == null) {
            return false;
        }
        return "disconnected".equals(engine.session)
            || "stopped".equals(engine.session)
            || "failed".equals(engine.session);
    }

    private boolean isPeerDisconnected() {
        return isDisconnected() && engine != null && "peer_disconnected".equals(engine.failure);
    }

    private String shortStatusLabel() {
        if (frameReady) {
            return "推流中";
        }
        if (isDisconnected()) {
            return isPeerDisconnected() ? "已断开" : "连接中断";
        }
        if (link.state == AccessoryLink.State.CONNECTED) {
            return "协商中";
        }
        if (link.state == AccessoryLink.State.AUTHORIZING) {
            return "待授权";
        }
        if (link.state == AccessoryLink.State.ERROR) {
            return "异常";
        }
        return "待机";
    }

    private String statusTitle() {
        if (link.state == AccessoryLink.State.ERROR) {
            return link.message.contains("permission") ? "需要 USB 配件授权" : "暂时无法连接";
        }
        if (link.state == AccessoryLink.State.AUTHORIZING) {
            return "等待 USB 配件授权";
        }
        if (link.state == AccessoryLink.State.CONNECTED) {
            if (frameReady) {
                return "扩展桌面已就绪";
            }
            if (isDisconnected()) {
                return isPeerDisconnected() ? "连接已断开" : "连接已意外断开";
            }
            return "正在准备画面";
        }
        return "连接数据线即可扩展";
    }

    private String statusDetail() {
        if (link.state == AccessoryLink.State.ERROR) {
            return link.message.contains("permission")
                ? "点按下方重试，并在系统提示弹窗中允许 USB 配件连接。"
                : "请检查电脑端桌伴副屏状态与 USB 数据线连接后重试。";
        }
        if (link.state == AccessoryLink.State.AUTHORIZING) {
            return "请在系统提示弹窗中点击允许，建立高速 USB 配件通信通道。";
        }
        if (link.state == AccessoryLink.State.CONNECTED) {
            if (frameReady) {
                return "已建立低延迟有线扩展桌面，可随时进入全屏画面与反向触控。";
            }
            if (isDisconnected()) {
                return isPeerDisconnected()
                    ? "电脑端已主动断开连接。无需拔插数据线，点击下方「重新连接」即可直接恢复。"
                    : "与电脑端的有线会话已中断。无需拔插数据线，点击下方「重新连接」即可重新握手。";
            }
            return "USB 已连接，正在协商编码格式与虚拟显示器首帧画面。";
        }
        if (isPhone) {
            return "连接电脑后将自动匹配手机比例创建虚拟扩展屏，支持横屏与竖屏副屏、低延迟画面与反向触控。";
        }
        return "连接电脑后将自动匹配平板比例创建虚拟扩展屏，支持横屏与竖屏副屏、低延迟画面与反向触控。";
    }

    private int statusAccentColor() {
        if (frameReady) {
            return palette.accent;
        }
        if (isDisconnected()) {
            return isPeerDisconnected() ? palette.inkMuted : palette.warning;
        }
        if (link.state == AccessoryLink.State.CONNECTED) {
            return palette.positive;
        }
        if (link.state == AccessoryLink.State.AUTHORIZING) {
            return palette.warning;
        }
        if (link.state == AccessoryLink.State.ERROR) {
            return palette.danger;
        }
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
        NativeBridge.setPreferredRefreshHz(nativeHandle, preferredRefreshHz);
        syncPreferredResolutionToNative();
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
        }
    }

    @SuppressWarnings("deprecation")
    private Display currentDisplay() {
        if (Build.VERSION.SDK_INT >= 30) {
            return getDisplay();
        }
        final WindowManager wm = (WindowManager) getSystemService(Context.WINDOW_SERVICE);
        return wm != null ? wm.getDefaultDisplay() : null;
    }

    @SuppressWarnings("deprecation")
    private float currentRefreshHz() {
        final Display display = currentDisplay();
        if (display == null) {
            return 60.0f;
        }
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
        if (Math.abs(target - lastPreferredRefreshHz) < 0.1f) {
            return;
        }
        lastPreferredRefreshHz = target;
        final WindowManager.LayoutParams params = getWindow().getAttributes();
        params.preferredRefreshRate = target;
        getWindow().setAttributes(params);
    }

    private void stopSession() {
        if (nativeHandle == 0L) {
            return;
        }
        pendingDescriptor = null;
        NativeBridge.requestStop(nativeHandle);
        if (accessoryLink != null) {
            accessoryLink.close();
        }
        NativeBridge.stop(nativeHandle);
        started = false;
    }

    private boolean handleTouch(MotionEvent event) {
        if (!started || !touchCaptureActive) {
            return false;
        }
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
            case MotionEvent.ACTION_MOVE:
                sendPointerFrame(event);
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                sendPointerFrameExcluding(event, event.getActionIndex());
                break;
            case MotionEvent.ACTION_CANCEL:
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
            if (index == skipIndex) {
                continue;
            }
            pointerIds[written] = event.getPointerId(index);
            pointerXs[written] = event.getX(index);
            pointerYs[written] = event.getY(index);
            ++written;
        }
        NativeBridge.touchFrame(nativeHandle, false, written, pointerIds, pointerXs, pointerYs);
    }

    private void ensureCapacity(int count) {
        if (pointerIds.length >= count) {
            return;
        }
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

    @Override
    protected void onDestroy() {
        handler.removeCallbacks(refreshTick);
        handler.removeCallbacks(retryAccessory);
        handler.removeCallbacks(autoRotateReconnect);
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
            NativeBridge.destroy(nativeHandle);
            nativeHandle = 0L;
        }
        super.onDestroy();
    }
}
