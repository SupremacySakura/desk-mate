package dev.deskmate.client;

import android.annotation.SuppressLint;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.TextView;

import java.util.HashMap;
import java.util.Map;

/**
 * Full-screen landscape Keyboard & Trackpad peripheral mode mirroring
 * HarmonyOS KeyboardTrackpadView.ets:
 * - Top toolbar with status/backend pill, tablet/phone layout switcher
 *   (tablet: 键鼠 / 键盘 / 触控; phone: 键盘 / 触控), tuning drawer, switch to display
 * - Auto-reconnect banner
 * - Embedded TouchBarPanelView
 * - Custom Canvas-backed KeyboardPanelView (zero View-tree rebuilds per key)
 * - Zero-allocation fast-path TrackpadPanelView with physical left/right buttons
 *   and resting palm-rejection decks
 */
final class KeyboardTrackpadView extends FrameLayout {
    interface Callbacks {
        void onReturnHome();
        void onSwitchToDisplay();
        void onRetryReconnect();
        void onChangeTrackpadSpeed(float speed);
        void onChangeTrackpadScrollSpeed(float speed);
        void onTouchBarConfigChanged(String configJson);
        void onTouchBarRecentAppsChanged(String recentAppsJson);
        void onTouchBarClipboardTextSent(String text);
        void onVibeModeChanged(boolean active);
        void onVibeSettingsChanged(VibeCodingModel.Settings settings);
        void onVibeSetMicMuted(boolean muted);
        void onVibeTogglePhoneMic();
        float getVibeLiveRmsLevel();
    }

    enum LayoutMode {
        SPLIT("键鼠"),
        KEYBOARD("键盘"),
        TRACKPAD("触控"),
        VIBE("Vibe");

        final String label;
        LayoutMode(String label) { this.label = label; }
    }

    static final LayoutMode LAYOUT_SPLIT = LayoutMode.SPLIT;
    static final LayoutMode LAYOUT_KEYBOARD = LayoutMode.KEYBOARD;
    static final LayoutMode LAYOUT_TRACKPAD = LayoutMode.TRACKPAD;
    static final LayoutMode LAYOUT_VIBE = LayoutMode.VIBE;

    private final long nativeHandle;
    private final boolean isPhone;
    private final Callbacks callbacks;
    private StudioDrawables.Palette palette;

    private String hostName = "Mac 电脑";
    private String hostOs = "desktop";
    private String handshakeHostOs = "unknown";
    private String trackpadBackend = "unknown";
    private boolean keyboardHaptics = true;
    private boolean threeFingerGestureEnabled = true;
    private boolean macFourFingerGestureEnabled = true;
    private float trackpadSpeed = UiModels.DEFAULT_TRACKPAD_SPEED;
    private float trackpadScrollSpeed = UiModels.DEFAULT_TRACKPAD_SCROLL_SPEED;
    private String reconnectState = "connected";
    private int reconnectAttempt;
    private int reconnectMaxAttempts = 5;

    private boolean isMacLayout = true;
    private boolean osLayoutPinnedByUser;
    private LayoutMode layoutMode;
    private boolean tuningExpanded;
    private boolean fnActive;
    private boolean touchBarExpanded;
    private long lastKeyDownAtMs;
    private String currentTouchBarSceneName = "通用效率";

    // Shell root + modal overlay
    private LinearLayout contentRoot;
    private TouchBarEditorModal touchBarEditorModal;
    private VibeCodingEditorModal vibeEditorModal;
    private VibeCodingModel.Settings vibeSettings = VibeCodingModel.Settings.defaults();
    private boolean vibeConnected;
    private boolean vibeMicDriverUnavailable;
    private boolean vibeMicHostAck;
    private boolean vibeMicPermissionGranted;
    private boolean vibeMicStandbyActive;
    private String vibeLastForegroundAppId = "";
    private long vibeLastAppPollAtMs;

    // Toolbar & banner views
    private View statusDot;
    private TextView statusHostText;
    private TextView expandLyricsBtn;
    private final Map<LayoutMode, TextView> layoutModeBtns = new HashMap<>();
    private View tuningToggleBtn;
    private ImageView tuningToggleIcon;
    private TextView tuningToggleLabel;

    private LinearLayout reconnectBanner;
    private View reconnectDot;
    private TextView reconnectMsg;
    private TextView reconnectRetryBtn;

    private LinearLayout tuningDrawer;
    private TextView osMacBtn;
    private TextView osWinBtn;
    private TextView ptrSpeedLabel;
    private SeekBar ptrSpeedSeek;
    private TextView scrSpeedLabel;
    private SeekBar scrSpeedSeek;
    private TextView touchBarSceneEntryBtn;
    private TextView speedResetBtn;

    private TouchBarPanelView touchBarPanel;
    private LinearLayout bodySlot;
    private KeyboardPanelView keyboardPanel;
    private TrackpadPanelView trackpadPanel;
    private VibeCodingPanelView vibePanel;

    KeyboardTrackpadView(Context context, long nativeHandle, boolean isPhone, Callbacks callbacks) {
        super(context);
        this.nativeHandle = nativeHandle;
        this.isPhone = isPhone;
        this.callbacks = callbacks;
        this.palette = StudioDrawables.palette(context);
        this.layoutMode = isPhone ? LayoutMode.KEYBOARD : LayoutMode.SPLIT;

        setBackgroundColor(palette.canvas);
        setClickable(true);
        setFocusable(true);
        buildShell();
        rebuildBody();
    }

    void applyThemeAndSafeInsets(StudioDrawables.Palette newPalette,
                                 int leftPx, int topPx, int rightPx, int bottomPx) {
        this.palette = newPalette;
        setBackgroundColor(palette.canvas);
        if (contentRoot != null) {
            contentRoot.setPadding(
                Math.max(dp(isPhone ? 10f : 16f), leftPx),
                Math.max(dp(6f), topPx),
                Math.max(dp(isPhone ? 10f : 16f), rightPx),
                Math.max(dp(8f), bottomPx));
        }
        if (keyboardPanel != null) keyboardPanel.updatePalette(palette);
        if (trackpadPanel != null) trackpadPanel.updatePalette(palette);
        if (vibePanel != null) vibePanel.updatePalette(palette);
        if (vibeEditorModal != null) vibeEditorModal.updatePalette(palette);
    }

    boolean isVibeMode() {
        return layoutMode == LayoutMode.VIBE;
    }

    void setVibeSettings(VibeCodingModel.Settings settings) {
        this.vibeSettings = settings != null
            ? VibeCodingModel.parseSettings(VibeCodingModel.serializeSettings(settings))
            : VibeCodingModel.Settings.defaults();
        if (vibePanel != null) {
            vibePanel.setSettings(this.vibeSettings);
        }
    }

    void updateVibeSessionState(boolean connected,
                                boolean micDriverUnavailable,
                                boolean micHostAck,
                                boolean micPermissionGranted,
                                boolean micStandbyActive) {
        this.vibeConnected = connected;
        this.vibeMicDriverUnavailable = micDriverUnavailable;
        this.vibeMicHostAck = micHostAck;
        this.vibeMicPermissionGranted = micPermissionGranted;
        this.vibeMicStandbyActive = micStandbyActive;
        if (layoutMode == LayoutMode.VIBE && nativeHandle != 0L) {
            final long now = System.currentTimeMillis();
            if (now - vibeLastAppPollAtMs >= 300L) {
                vibeLastAppPollAtMs = now;
                pollVibeForegroundApp();
            }
        }
        if (vibePanel != null) {
            final boolean isWin = VibeCodingModel.isWindowsHost(handshakeHostOs)
                || VibeCodingModel.isWindowsHost(hostOs);
            vibePanel.updateSessionState(
                connected, isWin, micDriverUnavailable, micHostAck,
                micPermissionGranted, micStandbyActive, keyboardHaptics, trackpadSpeed,
                trackpadScrollSpeed, vibeLastForegroundAppId);
        }
    }

    private void pollVibeForegroundApp() {
        try {
            final String json = NativeBridge.touchBarStateJson(nativeHandle);
            if (json == null || json.isEmpty()) return;
            final org.json.JSONObject root = new org.json.JSONObject(json);
            final org.json.JSONObject sys = root.optJSONObject("system");
            if (sys != null) {
                final String appId = sys.optString("appId", "").trim();
                if (!appId.isEmpty()) {
                    vibeLastForegroundAppId = appId;
                }
            }
        } catch (Throwable ignored) {
            // Ignore malformed state JSON.
        }
    }

    void abortVibeSafety() {
        abortVibeSafety(true);
    }

    void abortVibeSafety(boolean emitToggleStop) {
        if (vibePanel != null) {
            vibePanel.abortSafety(emitToggleStop);
        }
    }

    void setMultiFingerGestureConfig(boolean threeFingerEnabled, boolean macFourFingerEnabled) {
        this.threeFingerGestureEnabled = threeFingerEnabled;
        this.macFourFingerGestureEnabled = macFourFingerEnabled;
        if (vibePanel != null) {
            vibePanel.setMultiFingerGestureConfig(threeFingerEnabled, macFourFingerEnabled);
        }
    }

    void loadTouchBarPreferences(String configJson, String recentAppsJson) {
        if (touchBarPanel == null) return;
        touchBarPanel.setCustomScenesConfig(TouchBarCustomScenes.parseConfigJson(configJson));
        touchBarPanel.setRecentApps(TouchBarCustomScenes.parseRecentAppsJson(recentAppsJson));
        currentTouchBarSceneName = touchBarPanel.getCurrentSceneName();
        refreshTouchBarSceneEntryLabel();
    }

    void releaseAllTouchBarModifiers() {
        if (touchBarPanel != null) {
            touchBarPanel.releaseAllTouchBarModifiers();
        }
    }

    boolean handleBackPressed() {
        if (vibeEditorModal != null && vibeEditorModal.getVisibility() == VISIBLE) {
            vibeEditorModal.closeModal();
            return true;
        }
        if (touchBarEditorModal != null && touchBarEditorModal.getVisibility() == VISIBLE) {
            touchBarEditorModal.closeModal();
            return true;
        }
        return false;
    }

    void updateState(String hostName,
                     String hostOs,
                     String handshakeHostOs,
                     String trackpadBackend,
                     boolean keyboardHaptics,
                     float trackpadSpeed,
                     float trackpadScrollSpeed,
                     String reconnectState,
                     int reconnectAttempt,
                     int reconnectMaxAttempts) {
        this.hostName = hostName != null ? hostName : "桌伴电脑主机";
        this.hostOs = hostOs != null ? hostOs : "desktop";
        this.handshakeHostOs = handshakeHostOs != null ? handshakeHostOs : "unknown";
        this.trackpadBackend = trackpadBackend != null ? trackpadBackend : "unknown";
        this.keyboardHaptics = keyboardHaptics;
        this.trackpadSpeed = UiModels.normalizeTrackpadSpeed(trackpadSpeed);
        this.trackpadScrollSpeed = UiModels.normalizeTrackpadScrollSpeed(trackpadScrollSpeed);
        this.reconnectState = reconnectState != null ? reconnectState : "connected";
        this.reconnectAttempt = reconnectAttempt;
        this.reconnectMaxAttempts = Math.max(1, reconnectMaxAttempts);

        if (!osLayoutPinnedByUser) {
            final boolean resolvedMac = !("windows".equals(this.handshakeHostOs)
                || "windows".equals(this.hostOs));
            if (resolvedMac != isMacLayout) {
                isMacLayout = resolvedMac;
                if (keyboardPanel != null) keyboardPanel.setOsLayout(isMacLayout);
            }
        }
        refreshChrome();
        if (vibePanel != null) {
            final boolean isWin = VibeCodingModel.isWindowsHost(this.handshakeHostOs)
                || VibeCodingModel.isWindowsHost(this.hostOs);
            vibePanel.updateSessionState(
                vibeConnected, isWin, vibeMicDriverUnavailable, vibeMicHostAck,
                vibeMicPermissionGranted, vibeMicStandbyActive, this.keyboardHaptics,
                this.trackpadSpeed, this.trackpadScrollSpeed, vibeLastForegroundAppId);
        }
        if (touchBarPanel != null) {
            touchBarPanel.updateProps(isMacLayout, keyboardHaptics, fnActive,
                layoutMode == LayoutMode.KEYBOARD && touchBarExpanded);
        }
    }

    void onActivated() {
        if (touchBarPanel != null && layoutMode != LayoutMode.VIBE) {
            touchBarPanel.startPolling();
        }
        if (vibePanel != null && layoutMode == LayoutMode.VIBE) {
            vibePanel.onActivated();
        }
    }

    void onDeactivated() {
        releaseAllTouchBarModifiers();
        emitSafetyReleaseAll();
        if (touchBarEditorModal != null && touchBarEditorModal.getVisibility() == VISIBLE) {
            touchBarEditorModal.closeModal();
        }
        if (vibeEditorModal != null && vibeEditorModal.getVisibility() == VISIBLE) {
            vibeEditorModal.closeModal();
        }
        if (keyboardPanel != null) keyboardPanel.clearAllState();
        if (trackpadPanel != null) trackpadPanel.clearAllState();
        if (vibePanel != null) vibePanel.onDeactivated();
        if (touchBarPanel != null) touchBarPanel.stopPolling();
    }

    void onReconnected() {
        if (touchBarPanel != null) touchBarPanel.onReconnected();
    }

    void dispose() {
        onDeactivated();
        if (touchBarPanel != null) touchBarPanel.dispose();
    }

    private void emitSafetyReleaseAll() {
        if (nativeHandle != 0L) {
            NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
                KeyboardLayout.HID_FLAG_RELEASE_ALL, 0f, 0f, 0f, 0f, 0);
            NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_CANCEL, 0,
                KeyboardLayout.TP_FLAG_SURFACE, 0f, 0f, 0f, 0f, 0);
        }
    }

    private void openTouchBarEditor() {
        if (touchBarPanel == null || touchBarEditorModal == null) return;
        releaseAllTouchBarModifiers();
        if (tuningExpanded) {
            tuningExpanded = false;
            if (tuningDrawer != null) tuningDrawer.setVisibility(GONE);
            refreshChrome();
        }
        touchBarEditorModal.open(
            touchBarPanel.getCustomScenesConfig(),
            touchBarPanel.getRecentApps(),
            isMacLayout,
            touchBarPanel.getCurrentSceneId(),
            touchBarPanel.getForegroundAppId(),
            touchBarPanel.getForegroundAppName(),
            touchBarPanel.getForegroundAppCategory());
    }

    private void refreshTouchBarSceneEntryLabel() {
        if (touchBarSceneEntryBtn == null) return;
        final String name = (currentTouchBarSceneName != null && !currentTouchBarSceneName.isEmpty())
            ? currentTouchBarSceneName : "通用效率";
        final String label = isPhone ? ("场景 · " + name) : ("自定义 Touch Bar 场景 · " + name);
        UiModels.setTextIfChanged(touchBarSceneEntryBtn, label);
    }

    private void buildShell() {
        final Context ctx = getContext();

        contentRoot = new LinearLayout(ctx);
        contentRoot.setOrientation(LinearLayout.VERTICAL);
        addView(contentRoot, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // 1. Top toolbar
        final LinearLayout bar = new LinearLayout(ctx);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(4f), 0, dp(4f), 0);
        final int btnH = dp(isPhone ? 30f : 32f);
        final float btnR = isPhone ? 9f : 10f;

        final ImageButton backBtn = new ImageButton(ctx);
        backBtn.setImageResource(R.drawable.ic_quiet_back);
        backBtn.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        backBtn.setPadding(dp(7f), dp(7f), dp(7f), dp(7f));
        backBtn.setContentDescription("返回主页");
        UiIcons.tint(backBtn, palette.ink);
        backBtn.setBackground(StudioDrawables.card(ctx, palette.surface, palette.hairline, btnR, 0.8f));
        UiModels.attachPressScale(backBtn);
        backBtn.setOnClickListener(v -> {
            releaseAllTouchBarModifiers();
            emitSafetyReleaseAll();
            callbacks.onReturnHome();
        });
        final LinearLayout.LayoutParams backLp = new LinearLayout.LayoutParams(btnH, btnH);
        backLp.rightMargin = dp(6f);
        bar.addView(backBtn, backLp);

        final LinearLayout statusPill = new LinearLayout(ctx);
        statusPill.setOrientation(LinearLayout.HORIZONTAL);
        statusPill.setGravity(Gravity.CENTER_VERTICAL);
        statusPill.setPadding(dp(9f), 0, dp(10f), 0);
        statusPill.setBackground(StudioDrawables.card(ctx, palette.surface, palette.hairline, btnR, 0.8f));
        statusDot = new View(ctx);
        final LinearLayout.LayoutParams sDotLp = new LinearLayout.LayoutParams(dp(6.5f), dp(6.5f));
        sDotLp.rightMargin = dp(6f);
        statusPill.addView(statusDot, sDotLp);
        statusHostText = new TextView(ctx);
        statusHostText.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 11f : 11.5f);
        statusHostText.setTypeface(Typeface.DEFAULT_BOLD);
        statusHostText.setTextColor(palette.ink);
        statusHostText.setMaxLines(1);
        statusHostText.setEllipsize(TextUtils.TruncateAt.END);
        statusHostText.setMaxWidth(dp(isPhone ? 96f : 220f));
        statusPill.addView(statusHostText);
        bar.addView(statusPill, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, btnH));

        bar.addView(new View(ctx), new LinearLayout.LayoutParams(0, 1, 1f));

        if (!isPhone) {
            expandLyricsBtn = new TextView(ctx);
            expandLyricsBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            expandLyricsBtn.setTypeface(Typeface.DEFAULT_BOLD);
            expandLyricsBtn.setGravity(Gravity.CENTER);
            expandLyricsBtn.setPadding(dp(10f), 0, dp(10f), 0);
            UiModels.attachPressScale(expandLyricsBtn);
            expandLyricsBtn.setOnClickListener(v -> {
                touchBarExpanded = !touchBarExpanded;
                refreshChrome();
                if (touchBarPanel != null) {
                    touchBarPanel.updateProps(isMacLayout, keyboardHaptics, fnActive,
                        layoutMode == LayoutMode.KEYBOARD && touchBarExpanded);
                }
                rebuildBody();
            });
            final LinearLayout.LayoutParams elLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, btnH);
            elLp.rightMargin = dp(6f);
            bar.addView(expandLyricsBtn, elLp);
        }

        // Layout mode segmented control
        final LinearLayout segTrack = new LinearLayout(ctx);
        segTrack.setOrientation(LinearLayout.HORIZONTAL);
        segTrack.setGravity(Gravity.CENTER_VERTICAL);
        segTrack.setPadding(dp(2.5f), dp(2.5f), dp(2.5f), dp(2.5f));
        segTrack.setBackground(StudioDrawables.card(ctx, palette.subtle, Color.TRANSPARENT, btnR, 0f));
        final LayoutMode[] modes = isPhone
            ? new LayoutMode[] { LayoutMode.KEYBOARD, LayoutMode.TRACKPAD, LayoutMode.VIBE }
            : new LayoutMode[] { LayoutMode.SPLIT, LayoutMode.KEYBOARD, LayoutMode.TRACKPAD, LayoutMode.VIBE };
        for (final LayoutMode m : modes) {
            final TextView seg = new TextView(ctx);
            seg.setText(m.label);
            seg.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11.5f);
            seg.setGravity(Gravity.CENTER);
            seg.setPadding(dp(isPhone ? 8f : 10f), 0, dp(isPhone ? 8f : 10f), 0);
            UiModels.attachPressScale(seg);
            seg.setOnClickListener(v -> setLayoutMode(m));
            layoutModeBtns.put(m, seg);
            segTrack.addView(seg, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(isPhone ? 25f : 27f)));
        }
        final LinearLayout.LayoutParams segLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, btnH);
        segLp.rightMargin = dp(6f);
        bar.addView(segTrack, segLp);

        // Tuning button
        final LinearLayout tuneBtn = new LinearLayout(ctx);
        tuneBtn.setOrientation(LinearLayout.HORIZONTAL);
        tuneBtn.setGravity(Gravity.CENTER_VERTICAL | Gravity.CENTER_HORIZONTAL);
        tuneBtn.setPadding(dp(isPhone ? 7f : 9f), 0, dp(isPhone ? 7f : 10f), 0);
        tuningToggleIcon = UiIcons.decorativeImage(ctx, R.drawable.ic_quiet_settings, palette.inkSecondary, 15f);
        tuneBtn.addView(tuningToggleIcon, new LinearLayout.LayoutParams(dp(15f), dp(15f)));
        if (!isPhone) {
            tuningToggleLabel = new TextView(ctx);
            tuningToggleLabel.setText("调校");
            tuningToggleLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            tuningToggleLabel.setTypeface(Typeface.DEFAULT_BOLD);
            final LinearLayout.LayoutParams tlLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            tlLp.leftMargin = dp(4f);
            tuneBtn.addView(tuningToggleLabel, tlLp);
        }
        UiModels.attachPressScale(tuneBtn);
        tuneBtn.setOnClickListener(v -> {
            UiModels.beginBoundsTransition(contentRoot);
            tuningExpanded = !tuningExpanded;
            tuningDrawer.setVisibility(tuningExpanded ? VISIBLE : GONE);
            if (tuningExpanded) {
                UiModels.animatePanelEnter(tuningDrawer, -6f, true);
            }
            refreshChrome();
        });
        tuningToggleBtn = tuneBtn;
        final LinearLayout.LayoutParams tuneLp = new LinearLayout.LayoutParams(
            isPhone ? btnH : ViewGroup.LayoutParams.WRAP_CONTENT, btnH);
        tuneLp.rightMargin = dp(6f);
        bar.addView(tuneBtn, tuneLp);

        // Switch to display button
        final TextView switchBtn = new TextView(ctx);
        switchBtn.setText("切回副屏");
        switchBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 11.5f : 12f);
        switchBtn.setTypeface(Typeface.DEFAULT_BOLD);
        switchBtn.setTextColor(palette.accentFg);
        switchBtn.setGravity(Gravity.CENTER);
        switchBtn.setPadding(dp(isPhone ? 9.5f : 11f), 0, dp(isPhone ? 9.5f : 11f), 0);
        switchBtn.setBackground(StudioDrawables.card(ctx, palette.accent, Color.TRANSPARENT, btnR, 0f));
        UiModels.attachPressScale(switchBtn);
        switchBtn.setOnClickListener(v -> {
            releaseAllTouchBarModifiers();
            emitSafetyReleaseAll();
            callbacks.onSwitchToDisplay();
        });
        bar.addView(switchBtn, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, btnH));

        final LinearLayout.LayoutParams barLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(isPhone ? 36f : 42f));
        barLp.bottomMargin = dp(isPhone ? 5f : 7f);
        contentRoot.addView(bar, barLp);

        // 2. Reconnect banner
        reconnectBanner = buildReconnectBanner(ctx);
        reconnectBanner.setVisibility(GONE);
        final LinearLayout.LayoutParams rbLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rbLp.bottomMargin = dp(isPhone ? 5f : 7f);
        contentRoot.addView(reconnectBanner, rbLp);

        // 3. Tuning drawer
        tuningDrawer = buildTuningDrawer(ctx);
        tuningDrawer.setVisibility(GONE);
        final LinearLayout.LayoutParams tdLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tdLp.bottomMargin = dp(isPhone ? 5f : 7f);
        contentRoot.addView(tuningDrawer, tdLp);

        // 4. Touch Bar
        touchBarPanel = new TouchBarPanelView(ctx, nativeHandle, isPhone,
            new TouchBarPanelView.Callbacks() {
                @Override
                public void onTouchBarActivity() {
                    lastKeyDownAtMs = System.currentTimeMillis();
                }

                @Override
                public void onRequestOpenEditor() {
                    openTouchBarEditor();
                }

                @Override
                public void onClipboardTextSent(String text) {
                    callbacks.onTouchBarClipboardTextSent(text);
                }

                @Override
                public void onRecentAppsChanged(String recentAppsJson) {
                    callbacks.onTouchBarRecentAppsChanged(recentAppsJson);
                }

                @Override
                public void onActiveSceneChanged(String sceneName) {
                    currentTouchBarSceneName = sceneName;
                    refreshTouchBarSceneEntryLabel();
                }

                @Override
                public int getExternalModifierMask() {
                    return keyboardPanel != null ? keyboardPanel.currentOwnModSnapshotMask() : 0;
                }
            });
        final LinearLayout.LayoutParams tbLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tbLp.bottomMargin = dp(isPhone ? 5f : 7f);
        contentRoot.addView(touchBarPanel, tbLp);

        // 5. Body container (keyboard / split / trackpad)
        bodySlot = new LinearLayout(ctx);
        bodySlot.setOrientation(LinearLayout.VERTICAL);
        contentRoot.addView(bodySlot, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        // 6. Edge-to-edge Touch Bar scene editor modal
        touchBarEditorModal = new TouchBarEditorModal(ctx, isPhone, new TouchBarEditorModal.Callbacks() {
            @Override
            public void onChangeConfig(TouchBarCustomScenes.TouchBarConfig config) {
                if (touchBarPanel != null) {
                    touchBarPanel.setCustomScenesConfig(config);
                    currentTouchBarSceneName = touchBarPanel.getCurrentSceneName();
                    refreshTouchBarSceneEntryLabel();
                }
                callbacks.onTouchBarConfigChanged(TouchBarCustomScenes.serializeConfig(config));
            }

            @Override
            public void onClose() {
                if (touchBarEditorModal != null) {
                    touchBarEditorModal.setVisibility(GONE);
                }
            }
        });
        touchBarEditorModal.setVisibility(GONE);
        addView(touchBarEditorModal, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // 7. Vibe Coding settings & slot editor modal
        vibeEditorModal = new VibeCodingEditorModal(ctx, isPhone,
            new VibeCodingEditorModal.Callbacks() {
                @Override
                public void onSettingsChanged(VibeCodingModel.Settings settings) {
                    vibeSettings = settings;
                    if (vibePanel != null) {
                        vibePanel.setSettings(settings);
                    }
                    callbacks.onVibeSettingsChanged(settings);
                }

                @Override
                public void onClose() {
                    if (vibeEditorModal != null) {
                        vibeEditorModal.setVisibility(GONE);
                    }
                }
            });
        vibeEditorModal.setVisibility(GONE);
        addView(vibeEditorModal, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
    }

    private LinearLayout buildReconnectBanner(Context ctx) {
        final LinearLayout row = new LinearLayout(ctx);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(12f), dp(6f), dp(10f), dp(6f));

        reconnectDot = new View(ctx);
        final LinearLayout.LayoutParams dLp = new LinearLayout.LayoutParams(dp(7f), dp(7f));
        dLp.rightMargin = dp(8f);
        row.addView(reconnectDot, dLp);

        reconnectMsg = new TextView(ctx);
        reconnectMsg.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 11f : 12f);
        reconnectMsg.setTypeface(Typeface.DEFAULT_BOLD);
        reconnectMsg.setMaxLines(1);
        reconnectMsg.setEllipsize(TextUtils.TruncateAt.END);
        row.addView(reconnectMsg, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        reconnectRetryBtn = new TextView(ctx);
        reconnectRetryBtn.setText("立即重试");
        reconnectRetryBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11.5f);
        reconnectRetryBtn.setTypeface(Typeface.DEFAULT_BOLD);
        reconnectRetryBtn.setTextColor(palette.accentFg);
        reconnectRetryBtn.setGravity(Gravity.CENTER);
        reconnectRetryBtn.setPadding(dp(10f), 0, dp(10f), 0);
        reconnectRetryBtn.setBackground(StudioDrawables.card(ctx, palette.accent, Color.TRANSPARENT, 7f, 0f));
        UiModels.attachPressScale(reconnectRetryBtn);
        reconnectRetryBtn.setOnClickListener(v -> callbacks.onRetryReconnect());
        final LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(isPhone ? 24f : 26f));
        rLp.leftMargin = dp(8f);
        rLp.rightMargin = dp(6f);
        row.addView(reconnectRetryBtn, rLp);

        final TextView homeBtn = new TextView(ctx);
        homeBtn.setText("返回首页");
        homeBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11.5f);
        homeBtn.setTypeface(Typeface.DEFAULT_BOLD);
        homeBtn.setTextColor(palette.inkSecondary);
        homeBtn.setGravity(Gravity.CENTER);
        homeBtn.setPadding(dp(9f), 0, dp(9f), 0);
        homeBtn.setBackground(StudioDrawables.card(ctx, palette.subtle, palette.hairline, 7f, 0.7f));
        UiModels.attachPressScale(homeBtn);
        homeBtn.setOnClickListener(v -> {
            releaseAllTouchBarModifiers();
            emitSafetyReleaseAll();
            callbacks.onReturnHome();
        });
        row.addView(homeBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(isPhone ? 24f : 26f)));
        return row;
    }

    private LinearLayout buildTuningDrawer(Context ctx) {
        final LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(isPhone ? LinearLayout.VERTICAL : LinearLayout.HORIZONTAL);
        box.setGravity(Gravity.CENTER_VERTICAL);
        box.setPadding(dp(10f), dp(6f), dp(10f), dp(6f));
        box.setBackground(StudioDrawables.card(ctx, palette.surface, palette.hairline, 12f, 0.8f));

        final LinearLayout osRow = new LinearLayout(ctx);
        osRow.setOrientation(LinearLayout.HORIZONTAL);
        osRow.setGravity(Gravity.CENTER_VERTICAL);
        final TextView osLbl = new TextView(ctx);
        osLbl.setText("键位");
        osLbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11.5f);
        osLbl.setTextColor(palette.inkMuted);
        osRow.addView(osLbl, UiModels.rightMarginLp(ctx, 6f));

        final LinearLayout osSeg = new LinearLayout(ctx);
        osSeg.setOrientation(LinearLayout.HORIZONTAL);
        osSeg.setPadding(dp(2.5f), dp(2.5f), dp(2.5f), dp(2.5f));
        osSeg.setBackground(StudioDrawables.card(ctx, palette.subtle, Color.TRANSPARENT, 9f, 0f));

        osMacBtn = new TextView(ctx);
        osMacBtn.setText("Mac");
        osMacBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11.5f);
        osMacBtn.setGravity(Gravity.CENTER);
        osMacBtn.setPadding(dp(10f), 0, dp(10f), 0);
        osMacBtn.setOnClickListener(v -> selectOsLayout(true));
        osSeg.addView(osMacBtn, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(24f)));

        osWinBtn = new TextView(ctx);
        osWinBtn.setText(isPhone ? "Win" : "Windows");
        osWinBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11.5f);
        osWinBtn.setGravity(Gravity.CENTER);
        osWinBtn.setPadding(dp(10f), 0, dp(10f), 0);
        osWinBtn.setOnClickListener(v -> selectOsLayout(false));
        osSeg.addView(osWinBtn, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(24f)));
        osRow.addView(osSeg);

        touchBarSceneEntryBtn = new TextView(ctx);
        touchBarSceneEntryBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11f);
        touchBarSceneEntryBtn.setTypeface(Typeface.DEFAULT_BOLD);
        touchBarSceneEntryBtn.setTextColor(palette.accent);
        touchBarSceneEntryBtn.setGravity(Gravity.CENTER);
        touchBarSceneEntryBtn.setMaxLines(1);
        touchBarSceneEntryBtn.setEllipsize(TextUtils.TruncateAt.END);
        touchBarSceneEntryBtn.setPadding(dp(9f), 0, dp(9f), 0);
        touchBarSceneEntryBtn.setBackground(StudioDrawables.card(
            ctx, palette.accentSoft, palette.accentBorder, 8f, 0.7f));
        UiModels.attachPressScale(touchBarSceneEntryBtn);
        touchBarSceneEntryBtn.setOnClickListener(v -> openTouchBarEditor());
        refreshTouchBarSceneEntryLabel();

        speedResetBtn = new TextView(ctx);
        speedResetBtn.setText("重置");
        speedResetBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        speedResetBtn.setTypeface(Typeface.DEFAULT_BOLD);
        speedResetBtn.setTextColor(palette.inkSecondary);
        speedResetBtn.setGravity(Gravity.CENTER);
        speedResetBtn.setPadding(dp(9f), 0, dp(9f), 0);
        speedResetBtn.setBackground(StudioDrawables.card(ctx, palette.subtle, Color.TRANSPARENT, 8f, 0f));
        speedResetBtn.setOnClickListener(v -> {
            callbacks.onChangeTrackpadSpeed(UiModels.DEFAULT_TRACKPAD_SPEED);
            callbacks.onChangeTrackpadScrollSpeed(UiModels.DEFAULT_TRACKPAD_SCROLL_SPEED);
        });

        final ImageButton closeBtn = new ImageButton(ctx);
        closeBtn.setImageResource(R.drawable.ic_quiet_close);
        closeBtn.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        closeBtn.setPadding(dp(5f), dp(5f), dp(5f), dp(5f));
        UiIcons.tint(closeBtn, palette.inkSecondary);
        closeBtn.setBackground(StudioDrawables.card(ctx, palette.subtle, Color.TRANSPARENT, 8f, 0f));
        closeBtn.setOnClickListener(v -> {
            tuningExpanded = false;
            tuningDrawer.setVisibility(GONE);
            refreshChrome();
        });

        final LinearLayout ptrRow = new LinearLayout(ctx);
        ptrRow.setOrientation(LinearLayout.HORIZONTAL);
        ptrRow.setGravity(Gravity.CENTER_VERTICAL);
        ptrSpeedLabel = new TextView(ctx);
        ptrSpeedLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11.5f);
        ptrSpeedLabel.setTypeface(Typeface.DEFAULT_BOLD);
        ptrSpeedLabel.setTextColor(palette.ink);
        ptrSpeedLabel.setFontFeatureSettings("tnum");
        ptrRow.addView(ptrSpeedLabel, new LinearLayout.LayoutParams(dp(isPhone ? 66f : 74f), ViewGroup.LayoutParams.WRAP_CONTENT));
        ptrSpeedSeek = new SeekBar(ctx);
        ptrSpeedSeek.setMax(Math.round((UiModels.TRACKPAD_SPEED_MAX - UiModels.TRACKPAD_SPEED_MIN) / UiModels.TRACKPAD_SPEED_STEP));
        ptrSpeedSeek.setProgressTintList(ColorStateList.valueOf(palette.accent));
        ptrSpeedSeek.setThumbTintList(ColorStateList.valueOf(palette.accent));
        ptrSpeedSeek.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar sb, int p, boolean fromUser) {
                if (fromUser) {
                    callbacks.onChangeTrackpadSpeed(UiModels.TRACKPAD_SPEED_MIN + p * UiModels.TRACKPAD_SPEED_STEP);
                }
            }
            @Override public void onStartTrackingTouch(SeekBar sb) {}
            @Override public void onStopTrackingTouch(SeekBar sb) {}
        });
        ptrRow.addView(ptrSpeedSeek, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final LinearLayout scrRow = new LinearLayout(ctx);
        scrRow.setOrientation(LinearLayout.HORIZONTAL);
        scrRow.setGravity(Gravity.CENTER_VERTICAL);
        scrSpeedLabel = new TextView(ctx);
        scrSpeedLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11.5f);
        scrSpeedLabel.setTypeface(Typeface.DEFAULT_BOLD);
        scrSpeedLabel.setTextColor(palette.ink);
        scrSpeedLabel.setFontFeatureSettings("tnum");
        scrRow.addView(scrSpeedLabel, new LinearLayout.LayoutParams(dp(isPhone ? 66f : 74f), ViewGroup.LayoutParams.WRAP_CONTENT));
        scrSpeedSeek = new SeekBar(ctx);
        scrSpeedSeek.setMax(Math.round((UiModels.TRACKPAD_SCROLL_SPEED_MAX - UiModels.TRACKPAD_SCROLL_SPEED_MIN) / UiModels.TRACKPAD_SCROLL_SPEED_STEP));
        scrSpeedSeek.setProgressTintList(ColorStateList.valueOf(palette.accent));
        scrSpeedSeek.setThumbTintList(ColorStateList.valueOf(palette.accent));
        scrSpeedSeek.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar sb, int p, boolean fromUser) {
                if (fromUser) {
                    callbacks.onChangeTrackpadScrollSpeed(UiModels.TRACKPAD_SCROLL_SPEED_MIN + p * UiModels.TRACKPAD_SCROLL_SPEED_STEP);
                }
            }
            @Override public void onStartTrackingTouch(SeekBar sb) {}
            @Override public void onStopTrackingTouch(SeekBar sb) {}
        });
        scrRow.addView(scrSpeedSeek, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        if (isPhone) {
            final LinearLayout.LayoutParams tbEntryLp = new LinearLayout.LayoutParams(
                0, dp(24f), 1f);
            tbEntryLp.leftMargin = dp(6f);
            tbEntryLp.rightMargin = dp(6f);
            osRow.addView(touchBarSceneEntryBtn, tbEntryLp);
            final LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(24f));
            rLp.rightMargin = dp(6f);
            osRow.addView(speedResetBtn, rLp);
            osRow.addView(closeBtn, new LinearLayout.LayoutParams(dp(24f), dp(24f)));
            box.addView(osRow, UiModels.bottomMarginLp(ctx, 6f));

            final LinearLayout sliders = new LinearLayout(ctx);
            sliders.setOrientation(LinearLayout.HORIZONTAL);
            final LinearLayout.LayoutParams pLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            pLp.rightMargin = dp(8f);
            sliders.addView(ptrRow, pLp);
            sliders.addView(scrRow, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            box.addView(sliders);
        } else {
            final LinearLayout.LayoutParams oLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            oLp.rightMargin = dp(10f);
            box.addView(osRow, oLp);
            final LinearLayout.LayoutParams pLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            pLp.rightMargin = dp(10f);
            box.addView(ptrRow, pLp);
            final LinearLayout.LayoutParams sLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            sLp.rightMargin = dp(10f);
            box.addView(scrRow, sLp);
            final LinearLayout.LayoutParams tbEntryLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(26f));
            tbEntryLp.rightMargin = dp(6f);
            box.addView(touchBarSceneEntryBtn, tbEntryLp);
            final LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(26f));
            rLp.rightMargin = dp(6f);
            box.addView(speedResetBtn, rLp);
            box.addView(closeBtn, new LinearLayout.LayoutParams(dp(26f), dp(26f)));
        }
        return box;
    }

    private void selectOsLayout(boolean mac) {
        if (isMacLayout == mac) return;
        releaseAllTouchBarModifiers();
        emitSafetyReleaseAll();
        osLayoutPinnedByUser = true;
        isMacLayout = mac;
        if (keyboardPanel != null) keyboardPanel.setOsLayout(mac);
        if (touchBarPanel != null) {
            touchBarPanel.updateProps(isMacLayout, keyboardHaptics, fnActive,
                layoutMode == LayoutMode.KEYBOARD && touchBarExpanded);
        }
        refreshChrome();
    }

    /**
     * Public/package entry point to open a specific layout (e.g. LAYOUT_VIBE)
     * directly without auto-starting recording, PTT lock, or sending messages.
     */
    void openLayoutMode(LayoutMode next) {
        if (next == null) {
            return;
        }
        if (isPhone && next == LayoutMode.SPLIT) {
            next = LayoutMode.KEYBOARD;
        }
        if (next == LayoutMode.VIBE && vibePanel != null) {
            vibePanel.abortSafety(false);
        }
        setLayoutMode(next);
    }

    private void setLayoutMode(LayoutMode next) {
        if (isPhone && next == LayoutMode.SPLIT) return;
        if (next == layoutMode) return;
        final boolean wasVibe = (layoutMode == LayoutMode.VIBE);
        final boolean enteringVibe = (next == LayoutMode.VIBE);
        releaseAllTouchBarModifiers();
        if (wasVibe && vibePanel != null) {
            vibePanel.onDeactivated();
        }
        emitSafetyReleaseAll();
        layoutMode = next;
        touchBarExpanded = (next == LayoutMode.KEYBOARD && !isPhone);
        if (touchBarPanel != null) {
            touchBarPanel.setVisibility(enteringVibe ? GONE : VISIBLE);
            if (enteringVibe) {
                touchBarPanel.stopPolling();
            } else {
                touchBarPanel.startPolling();
                touchBarPanel.updateProps(isMacLayout, keyboardHaptics, fnActive, touchBarExpanded);
            }
        }
        if (enteringVibe && tuningExpanded) {
            tuningExpanded = false;
            if (tuningDrawer != null) tuningDrawer.setVisibility(GONE);
        }
        refreshChrome();
        rebuildBody();
        if (wasVibe != enteringVibe) {
            callbacks.onVibeModeChanged(enteringVibe);
        }
        UiModels.animateCardSwap(bodySlot);
    }

    // Read live settings so a panel need not be rebuilt when preferences change.
    private final KeyboardPanelView.Input keyboardInput = new KeyboardPanelView.Input() {
        @Override public boolean isMacLayout() { return isMacLayout; }
        @Override public boolean hapticsEnabled() { return keyboardHaptics; }
        @Override public void onKeyDown(long nowMs) { lastKeyDownAtMs = nowMs; }
        @Override public int touchBarModifiers() {
            return touchBarPanel != null ? touchBarPanel.getHeldModifierMask() : 0;
        }

        @Override public void onFnChanged(boolean active) {
            fnActive = active;
            if (touchBarPanel != null) {
                touchBarPanel.updateProps(isMacLayout, keyboardHaptics, fnActive,
                    layoutMode == LayoutMode.KEYBOARD && touchBarExpanded);
            }
        }
    };

    private final TrackpadPanelView.Input trackpadInput = new TrackpadPanelView.Input() {
        @Override public boolean hapticsEnabled() { return keyboardHaptics; }
        @Override public boolean threeFingerEnabled() { return threeFingerGestureEnabled; }
        @Override public boolean fourFingerEnabled() { return macFourFingerGestureEnabled; }
        @Override public float pointerSpeed() { return trackpadSpeed; }
        @Override public float scrollSpeed() { return trackpadScrollSpeed; }
        @Override public long lastKeyDownAtMs() { return lastKeyDownAtMs; }
    };

    private void rebuildBody() {
        bodySlot.removeAllViews();
        final Context ctx = getContext();
        keyboardPanel = null;
        trackpadPanel = null;
        vibePanel = null;

        if (layoutMode == LayoutMode.VIBE) {
            vibePanel = new VibeCodingPanelView(ctx, nativeHandle, isPhone, palette,
                new VibeCodingPanelView.Callbacks() {
                    @Override
                    public void onSettingsChanged(VibeCodingModel.Settings settings) {
                        vibeSettings = settings;
                        callbacks.onVibeSettingsChanged(settings);
                    }

                    @Override
                    public void onSetMicMuted(boolean muted) {
                        callbacks.onVibeSetMicMuted(muted);
                    }

                    @Override
                    public void onRequestOpenSettings(int slotIndex) {
                        if (vibeEditorModal != null) {
                            final boolean isWin = VibeCodingModel.isWindowsHost(handshakeHostOs)
                                || VibeCodingModel.isWindowsHost(hostOs);
                            vibeEditorModal.open(vibeSettings, isWin, slotIndex);
                        }
                    }

                    @Override
                    public void onTogglePhoneMic() {
                        callbacks.onVibeTogglePhoneMic();
                    }

                    @Override
                    public float getLiveRmsLevel() {
                        return callbacks.getVibeLiveRmsLevel();
                    }

                    @Override
                    public long getHostLastKeyDownAtMs() {
                        return lastKeyDownAtMs;
                    }

                    @Override
                    public void onVibeKeyDown(long nowMs) {
                        if (nowMs > lastKeyDownAtMs) {
                            lastKeyDownAtMs = nowMs;
                        }
                    }
                });
            vibePanel.setSettings(vibeSettings);
            vibePanel.setMultiFingerGestureConfig(threeFingerGestureEnabled, macFourFingerGestureEnabled);
            final boolean isWin = VibeCodingModel.isWindowsHost(handshakeHostOs)
                || VibeCodingModel.isWindowsHost(hostOs);
            vibePanel.updateSessionState(
                vibeConnected, isWin, vibeMicDriverUnavailable, vibeMicHostAck,
                vibeMicPermissionGranted, vibeMicStandbyActive, keyboardHaptics, trackpadSpeed,
                trackpadScrollSpeed, vibeLastForegroundAppId);
            bodySlot.addView(vibePanel, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            vibePanel.onActivated();
        } else if (layoutMode == LayoutMode.KEYBOARD || (isPhone && layoutMode == LayoutMode.SPLIT)) {
            if (!isPhone) {
                bodySlot.addView(new View(ctx), new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, 0, touchBarExpanded ? 25f : 33f));
            }
            keyboardPanel = new KeyboardPanelView(ctx, nativeHandle, isPhone, palette, keyboardInput, true);
            bodySlot.addView(keyboardPanel, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, isPhone ? 1f : 67f));
        } else if (layoutMode == LayoutMode.SPLIT) {
            keyboardPanel = new KeyboardPanelView(ctx, nativeHandle, isPhone, palette, keyboardInput, false);
            final LinearLayout.LayoutParams kbLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 56f);
            kbLp.bottomMargin = dp(8f);
            bodySlot.addView(keyboardPanel, kbLp);

            final LinearLayout lower = new LinearLayout(ctx);
            lower.setOrientation(LinearLayout.HORIZONTAL);

            final View leftPalm = makePalmRestDeck(ctx);
            final LinearLayout.LayoutParams lp1 = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 25f);
            lp1.rightMargin = dp(12f);
            lower.addView(leftPalm, lp1);

            trackpadPanel = new TrackpadPanelView(ctx, nativeHandle, isPhone, palette, trackpadInput);
            final LinearLayout.LayoutParams tpLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 50f);
            tpLp.rightMargin = dp(12f);
            lower.addView(trackpadPanel, tpLp);

            lower.addView(makePalmRestDeck(ctx), new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.MATCH_PARENT, 25f));
            bodySlot.addView(lower, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 44f));
        } else {
            trackpadPanel = new TrackpadPanelView(ctx, nativeHandle, isPhone, palette, trackpadInput);
            bodySlot.addView(trackpadPanel, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        }
    }

    @SuppressLint("ClickableViewAccessibility")
    private View makePalmRestDeck(Context ctx) {
        final FrameLayout deck = new FrameLayout(ctx);
        deck.setBackground(StudioDrawables.card(ctx, palette.subtle, palette.softHairline, 14f, 0.7f));
        deck.setAlpha(0.68f);
        if (!isPhone) {
            final TextView tv = new TextView(ctx);
            tv.setText("掌托区");
            tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
            tv.setTextColor(palette.inkMuted);
            tv.setAlpha(0.55f);
            deck.addView(tv, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
        }
        deck.setOnTouchListener((v, e) -> true);
        return deck;
    }

    private void refreshChrome() {
        final int dotCol = "failed".equals(reconnectState) ? palette.danger
            : ("reconnecting".equals(reconnectState) ? palette.warning : palette.positive);
        statusDot.setBackground(StudioDrawables.circleDot(dotCol));
        UiModels.setTextIfChanged(statusHostText, isPhone
            ? UiModels.hostOsDisplayName(hostOs)
            : (hostName + " · " + KeyboardLayout.trackpadBackendLabel(trackpadBackend)));

        if (expandLyricsBtn != null) {
            expandLyricsBtn.setVisibility(layoutMode == LayoutMode.KEYBOARD ? VISIBLE : GONE);
            expandLyricsBtn.setText(touchBarExpanded ? "收起歌词条" : "展开歌词条");
            expandLyricsBtn.setTextColor(touchBarExpanded ? palette.accent : palette.inkSecondary);
            expandLyricsBtn.setBackground(StudioDrawables.card(
                getContext(),
                touchBarExpanded ? palette.accentSoft : palette.surface,
                touchBarExpanded ? palette.accentBorder : palette.hairline,
                10f, 0.8f));
        }

        for (final Map.Entry<LayoutMode, TextView> entry : layoutModeBtns.entrySet()) {
            final boolean active = (entry.getKey() == layoutMode);
            final TextView tv = entry.getValue();
            tv.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            tv.setTextColor(active ? palette.accentFg : palette.inkSecondary);
            tv.setBackground(active
                ? StudioDrawables.card(getContext(), palette.accent, Color.TRANSPARENT, isPhone ? 7f : 8f, 0f)
                : null);
        }

        tuningToggleBtn.setBackground(StudioDrawables.card(
            getContext(),
            tuningExpanded ? palette.accentSoft : palette.surface,
            tuningExpanded ? palette.accentBorder : palette.hairline,
            isPhone ? 9f : 10f, 0.8f));
        UiIcons.tint(tuningToggleIcon, tuningExpanded ? palette.accent : palette.inkSecondary);
        if (tuningToggleLabel != null) {
            tuningToggleLabel.setTextColor(tuningExpanded ? palette.accent : palette.inkSecondary);
        }

        if ("connected".equals(reconnectState)) {
            reconnectBanner.setVisibility(GONE);
        } else {
            reconnectBanner.setVisibility(VISIBLE);
            final boolean failed = "failed".equals(reconnectState);
            reconnectBanner.setBackground(StudioDrawables.card(
                getContext(),
                failed ? palette.dangerSoft : palette.warningSoft,
                failed ? palette.dangerBorder : palette.warningBorder,
                11f, 0.8f));
            reconnectDot.setBackground(StudioDrawables.circleDot(failed ? palette.danger : palette.warning));
            reconnectMsg.setTextColor(failed ? palette.danger : palette.warning);
            reconnectMsg.setText(failed
                ? "自动重连失败，请检查数据线或电脑端状态"
                : (reconnectAttempt > 0
                    ? ("连接已断开，正在自动重连（第 " + reconnectAttempt + "/" + reconnectMaxAttempts + " 次）…")
                    : "连接已断开，正在自动重连…"));
            reconnectRetryBtn.setText(failed ? "重新连接" : "立即重试");
        }

        // Tuning drawer values
        osMacBtn.setTypeface(isMacLayout ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        osMacBtn.setTextColor(isMacLayout ? palette.ink : palette.inkSecondary);
        osMacBtn.setBackground(isMacLayout
            ? StudioDrawables.card(getContext(), palette.segThumb, Color.TRANSPARENT, 7f, 0f) : null);
        osWinBtn.setTypeface(!isMacLayout ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        osWinBtn.setTextColor(!isMacLayout ? palette.ink : palette.inkSecondary);
        osWinBtn.setBackground(!isMacLayout
            ? StudioDrawables.card(getContext(), palette.segThumb, Color.TRANSPARENT, 7f, 0f) : null);

        UiModels.setTextIfChanged(ptrSpeedLabel, "指针 " + UiModels.formatTrackpadSpeed(trackpadSpeed));
        final int ptrProg = Math.round((trackpadSpeed - UiModels.TRACKPAD_SPEED_MIN) / UiModels.TRACKPAD_SPEED_STEP);
        if (ptrSpeedSeek.getProgress() != ptrProg) ptrSpeedSeek.setProgress(ptrProg);

        UiModels.setTextIfChanged(scrSpeedLabel, "滚动 " + UiModels.formatTrackpadScrollSpeed(trackpadScrollSpeed));
        final int scrProg = Math.round((trackpadScrollSpeed - UiModels.TRACKPAD_SCROLL_SPEED_MIN) / UiModels.TRACKPAD_SCROLL_SPEED_STEP);
        if (scrSpeedSeek.getProgress() != scrProg) scrSpeedSeek.setProgress(scrProg);

        final boolean atDefault = Math.abs(trackpadSpeed - UiModels.DEFAULT_TRACKPAD_SPEED) < 0.03f
            && Math.abs(trackpadScrollSpeed - UiModels.DEFAULT_TRACKPAD_SCROLL_SPEED) < 0.03f;
        speedResetBtn.setEnabled(!atDefault);
        speedResetBtn.setAlpha(atDefault ? 0.45f : 1f);
        refreshTouchBarSceneEntryLabel();
    }

    private int dp(float value) {
        return UiModels.dp(getContext(), value);
    }
}
