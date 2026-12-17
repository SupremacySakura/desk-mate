package dev.deskmate.client;

import android.annotation.SuppressLint;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.text.TextUtils;
import android.util.SparseArray;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.TextView;

import java.util.HashMap;
import java.util.List;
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
    }

    private enum LayoutMode {
        SPLIT("键鼠"),
        KEYBOARD("键盘"),
        TRACKPAD("触控");

        final String label;
        LayoutMode(String label) { this.label = label; }
    }

    private static final long PALM_REJECTION_COOLDOWN_MS = 75L;
    private static final float PALM_PROMOTE_TRAVEL_DP = 8f;
    private static final float EDGE_DEADZONE_DP = 9f;
    private static final long DOUBLE_TAP_LOCK_WINDOW_MS = 320L;
    private static final int TP_SINGLE_MOVE_FLAGS =
        KeyboardLayout.TP_FLAG_SURFACE
        | KeyboardLayout.TP_FLAG_MULTI_TOUCH
        | KeyboardLayout.TP_FLAG_FRAME_COMMIT
        | (1 << KeyboardLayout.TP_FLAG_COUNT_SHIFT);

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
    }

    void setMultiFingerGestureConfig(boolean threeFingerEnabled, boolean macFourFingerEnabled) {
        this.threeFingerGestureEnabled = threeFingerEnabled;
        this.macFourFingerGestureEnabled = macFourFingerEnabled;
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
        if (touchBarPanel != null) {
            touchBarPanel.updateProps(isMacLayout, keyboardHaptics, fnActive,
                layoutMode == LayoutMode.KEYBOARD && touchBarExpanded);
        }
    }

    void onActivated() {
        if (touchBarPanel != null) {
            touchBarPanel.startPolling();
        }
    }

    void onDeactivated() {
        releaseAllTouchBarModifiers();
        emitSafetyReleaseAll();
        if (touchBarEditorModal != null && touchBarEditorModal.getVisibility() == VISIBLE) {
            touchBarEditorModal.closeModal();
        }
        if (keyboardPanel != null) keyboardPanel.clearAllState();
        if (trackpadPanel != null) trackpadPanel.clearAllState();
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
            ? new LayoutMode[] { LayoutMode.KEYBOARD, LayoutMode.TRACKPAD }
            : new LayoutMode[] { LayoutMode.SPLIT, LayoutMode.KEYBOARD, LayoutMode.TRACKPAD };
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

    private void setLayoutMode(LayoutMode next) {
        if (isPhone && next == LayoutMode.SPLIT) return;
        if (next == layoutMode) return;
        releaseAllTouchBarModifiers();
        emitSafetyReleaseAll();
        layoutMode = next;
        touchBarExpanded = (next == LayoutMode.KEYBOARD && !isPhone);
        if (touchBarPanel != null) {
            touchBarPanel.updateProps(isMacLayout, keyboardHaptics, fnActive, touchBarExpanded);
        }
        refreshChrome();
        rebuildBody();
        UiModels.animateCardSwap(bodySlot);
    }

    private void rebuildBody() {
        bodySlot.removeAllViews();
        final Context ctx = getContext();
        keyboardPanel = null;
        trackpadPanel = null;

        if (layoutMode == LayoutMode.KEYBOARD || (isPhone && layoutMode == LayoutMode.SPLIT)) {
            if (!isPhone) {
                bodySlot.addView(new View(ctx), new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, 0, touchBarExpanded ? 25f : 33f));
            }
            keyboardPanel = new KeyboardPanelView(ctx, true);
            bodySlot.addView(keyboardPanel, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, isPhone ? 1f : 67f));
        } else if (layoutMode == LayoutMode.SPLIT) {
            keyboardPanel = new KeyboardPanelView(ctx, false);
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

            trackpadPanel = new TrackpadPanelView(ctx);
            final LinearLayout.LayoutParams tpLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 50f);
            tpLp.rightMargin = dp(12f);
            lower.addView(trackpadPanel, tpLp);

            lower.addView(makePalmRestDeck(ctx), new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.MATCH_PARENT, 25f));
            bodySlot.addView(lower, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 44f));
        } else {
            trackpadPanel = new TrackpadPanelView(ctx);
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
            tv.setTextColor(active ? palette.ink : palette.inkSecondary);
            tv.setBackground(active
                ? StudioDrawables.card(getContext(), palette.segThumb, Color.TRANSPARENT, isPhone ? 7f : 8f, 0f)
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

    // ─────────────────────────────────────────────────────────────────────────
    // Isolated Canvas-backed Keyboard Panel (zero View-tree diffs per keypress)
    // ─────────────────────────────────────────────────────────────────────────
    private final class KeyboardPanelView extends View {
        private final boolean includeFunctionRow;
        private final Paint bgPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint keyFillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint keyStrokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint shiftTextPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint hlFillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint hlStrokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF rect = new RectF();

        private final SparseArray<ActiveKeyTouch> activeTouches = new SparseArray<>();
        private final SparseArray<Long> lastModTapMs = new SparseArray<>();
        private int lockedModBits;
        private boolean fnLocked;
        private long lastFnTapMs;
        private boolean lastNotifiedFn;

        private final class ActiveKeyTouch {
            final KeyboardLayout.KeyDef key;
            final int sentUsage;
            final long downAtMs;
            final boolean wasLockedOnDown;

            ActiveKeyTouch(KeyboardLayout.KeyDef key, int sentUsage, long downAtMs, boolean wasLockedOnDown) {
                this.key = key;
                this.sentUsage = sentUsage;
                this.downAtMs = downAtMs;
                this.wasLockedOnDown = wasLockedOnDown;
            }
        }

        KeyboardPanelView(Context context, boolean includeFunctionRow) {
            super(context);
            this.includeFunctionRow = includeFunctionRow;
            keyStrokePaint.setStyle(Paint.Style.STROKE);
            keyStrokePaint.setStrokeWidth(Math.max(1f, dp(0.8f)));
            hlStrokePaint.setStyle(Paint.Style.STROKE);
            textPaint.setTextAlign(Paint.Align.CENTER);
            textPaint.setTypeface(Typeface.DEFAULT_BOLD);
            shiftTextPaint.setTextAlign(Paint.Align.CENTER);
            updatePalette(palette);
        }

        void updatePalette(StudioDrawables.Palette p) {
            setBackground(StudioDrawables.card(getContext(), p.canvas, p.hairline, 14f, 0.8f));
            invalidate();
        }

        void setOsLayout(boolean mac) {
            clearAllState();
            invalidate();
        }

        void clearAllState() {
            activeTouches.clear();
            lastModTapMs.clear();
            lockedModBits = 0;
            fnLocked = false;
            lastFnTapMs = 0L;
            notifyFnIfChanged();
            invalidate();
        }

        private boolean isFnCurrentlyActive() {
            if (fnLocked) return true;
            for (int i = 0; i < activeTouches.size(); i++) {
                if (activeTouches.valueAt(i).key.isFn) return true;
            }
            return false;
        }

        private void notifyFnIfChanged() {
            final boolean active = isFnCurrentlyActive();
            if (active != lastNotifiedFn) {
                lastNotifiedFn = active;
                fnActive = active;
                if (touchBarPanel != null) {
                    touchBarPanel.updateProps(isMacLayout, keyboardHaptics, fnActive,
                        layoutMode == LayoutMode.KEYBOARD && touchBarExpanded);
                }
            }
        }

        int currentOwnModSnapshotMask() {
            int mask = lockedModBits;
            for (int i = 0; i < activeTouches.size(); i++) {
                final KeyboardLayout.KeyDef k = activeTouches.valueAt(i).key;
                if (k.isModifier) mask |= k.modBit;
            }
            return mask & (KeyboardLayout.HID_MOD_SHIFT | KeyboardLayout.HID_MOD_CTRL
                | KeyboardLayout.HID_MOD_ALT | KeyboardLayout.HID_MOD_META);
        }

        private int currentModSnapshotMask() {
            final int tbMask = touchBarPanel != null ? touchBarPanel.getHeldModifierMask() : 0;
            return (currentOwnModSnapshotMask() | tbMask) & (KeyboardLayout.HID_MOD_SHIFT
                | KeyboardLayout.HID_MOD_CTRL | KeyboardLayout.HID_MOD_ALT | KeyboardLayout.HID_MOD_META);
        }

        private void sendStandardKey(int usage, boolean down) {
            if (nativeHandle == 0L) return;
            final int flags = (down ? KeyboardLayout.HID_FLAG_KEY_DOWN : 0) | currentModSnapshotMask();
            NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0, flags,
                0f, 0f, 0f, 0f, usage);
        }

        private KeyboardLayout.KeyDef hitTest(float x, float y) {
            final int w = getWidth();
            final int h = getHeight();
            if (w <= 0 || h <= 0) return null;
            final List<List<KeyboardLayout.KeyDef>> rows =
                KeyboardLayout.buildLaptopKeyboardRows(isMacLayout, includeFunctionRow);
            final float pad = dp(6f);
            final float innerW = Math.max(1f, w - pad * 2f);
            final float innerH = Math.max(1f, h - pad * 2f);
            final float relX = Math.max(0f, Math.min(innerW - 0.01f, x - pad));
            final float relY = Math.max(0f, Math.min(innerH - 0.01f, y - pad));
            final float rowFloat = (relY / innerH) * rows.size();
            final int rowIdx = Math.max(0, Math.min(rows.size() - 1, (int) Math.floor(rowFloat)));
            final float rowFracY = rowFloat - rowIdx;
            final List<KeyboardLayout.KeyDef> row = rows.get(rowIdx);
            final float totalW = row.get(0).rowTotalWeight;
            final float targetW = (relX / innerW) * totalW;
            for (int i = 0; i < row.size(); i++) {
                final KeyboardLayout.KeyDef def = row.get(i);
                if (targetW <= (def.weightBefore + def.weight) || i == row.size() - 1) {
                    if (def.splitBottomKey != null && rowFracY >= 0.5f) {
                        return def.splitBottomKey;
                    }
                    return def;
                }
            }
            return null;
        }

        private void releasePointer(int pointerId, boolean isCancel) {
            final ActiveKeyTouch entry = activeTouches.get(pointerId);
            if (entry == null) return;
            activeTouches.remove(pointerId);
            final KeyboardLayout.KeyDef key = entry.key;
            final long nowMs = System.currentTimeMillis();

            if (key.isFn) {
                if (isCancel || entry.wasLockedOnDown) {
                    fnLocked = false;
                    sendStandardKey(KeyboardLayout.HID_USAGE_FN, false);
                } else {
                    final boolean quick = (nowMs - entry.downAtMs) <= 220L;
                    if (quick && lastFnTapMs > 0L && (nowMs - lastFnTapMs) <= DOUBLE_TAP_LOCK_WINDOW_MS) {
                        fnLocked = true;
                        lastFnTapMs = 0L;
                    } else {
                        lastFnTapMs = quick ? nowMs : 0L;
                        if (!isFnCurrentlyActive()) {
                            sendStandardKey(KeyboardLayout.HID_USAGE_FN, false);
                        }
                    }
                }
                notifyFnIfChanged();
                invalidate();
                return;
            }

            if (key.isModifier) {
                if (isCancel || entry.wasLockedOnDown) {
                    lockedModBits &= ~key.modBit;
                    sendStandardKey(key.hidUsage, false);
                } else {
                    final Long prevTap = lastModTapMs.get(key.modBit);
                    final boolean quick = (nowMs - entry.downAtMs) <= 220L;
                    if (quick && prevTap != null && (nowMs - prevTap) <= DOUBLE_TAP_LOCK_WINDOW_MS) {
                        lockedModBits |= key.modBit;
                        lastModTapMs.remove(key.modBit);
                    } else {
                        if (quick) lastModTapMs.put(key.modBit, nowMs);
                        else lastModTapMs.remove(key.modBit);
                        boolean siblingHeld = false;
                        for (int i = 0; i < activeTouches.size(); i++) {
                            if (activeTouches.valueAt(i).key.id.equals(key.id)) {
                                siblingHeld = true;
                                break;
                            }
                        }
                        if (!siblingHeld && (lockedModBits & key.modBit) == 0) {
                            sendStandardKey(key.hidUsage, false);
                        }
                    }
                }
                notifyFnIfChanged();
                invalidate();
                return;
            }

            if (entry.sentUsage != 0) {
                boolean sameUsageHeld = false;
                for (int i = 0; i < activeTouches.size(); i++) {
                    if (activeTouches.valueAt(i).sentUsage == entry.sentUsage) {
                        sameUsageHeld = true;
                        break;
                    }
                }
                if (!sameUsageHeld) {
                    sendStandardKey(entry.sentUsage, false);
                }
            }
            notifyFnIfChanged();
            invalidate();
        }

        @SuppressLint("ClickableViewAccessibility")
        @Override
        public boolean onTouchEvent(MotionEvent event) {
            final int action = event.getActionMasked();
            final long nowMs = System.currentTimeMillis();
            if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
                final int idx = event.getActionIndex();
                final int pid = event.getPointerId(idx);
                final KeyboardLayout.KeyDef hit = hitTest(event.getX(idx), event.getY(idx));
                if (hit != null) {
                    if (activeTouches.get(pid) != null) {
                        releasePointer(pid, true);
                    }
                    final boolean wasLocked = (hit.isModifier && (lockedModBits & hit.modBit) != 0)
                        || (hit.isFn && fnLocked);
                    final boolean triggerIme = hit.isImeSwitch && !isFnCurrentlyActive();
                    int resolvedUsage = triggerIme ? 0 : hit.hidUsage;
                    if (!triggerIme && !hit.isFn && !hit.isModifier && isFnCurrentlyActive()) {
                        final int mapped = KeyboardLayout.resolveFnComboUsage(hit.hidUsage);
                        if (mapped >= 0) resolvedUsage = mapped;
                    }
                    activeTouches.put(pid, new ActiveKeyTouch(hit, resolvedUsage, nowMs, wasLocked));
                    lastKeyDownAtMs = nowMs;
                    // Send HID immediately before UI redraw or vibrator IPC
                    if (triggerIme) {
                        if (nativeHandle != 0L) {
                            NativeBridge.touchBarAction(nativeHandle, KeyboardLayout.TB_ACTION_SWITCH_IME, 0, "");
                        }
                    } else if ((!hit.isModifier && !hit.isFn) || !wasLocked) {
                        sendStandardKey(resolvedUsage, true);
                    }
                    notifyFnIfChanged();
                    invalidate();
                    KeyboardLayout.triggerHaptic(getContext(), keyboardHaptics, false);
                }
                return true;
            } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
                final int idx = event.getActionIndex();
                releasePointer(event.getPointerId(idx), false);
                return true;
            } else if (action == MotionEvent.ACTION_CANCEL) {
                while (activeTouches.size() > 0) {
                    releasePointer(activeTouches.keyAt(0), true);
                }
                return true;
            }
            return true;
        }

        private boolean isKeyActive(String keyId) {
            for (int i = 0; i < activeTouches.size(); i++) {
                if (activeTouches.valueAt(i).key.id.equals(keyId)) return true;
            }
            return false;
        }

        private boolean isKeyLocked(KeyboardLayout.KeyDef key) {
            return (key.isModifier && (lockedModBits & key.modBit) != 0)
                || (key.isFn && fnLocked);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            final int w = getWidth();
            final int h = getHeight();
            if (w <= 4 || h <= 4) return;
            final List<List<KeyboardLayout.KeyDef>> rows =
                KeyboardLayout.buildLaptopKeyboardRows(isMacLayout, includeFunctionRow);
            final float pad = dp(6f);
            final float rowGap = dp(isPhone ? 4f : 6f);
            final float colGap = dp(isPhone ? 3.5f : 5f);
            final float innerW = Math.max(1f, w - pad * 2f);
            final float innerH = Math.max(1f, h - pad * 2f);
            final float rowH = (innerH - (rows.size() - 1) * rowGap) / rows.size();

            for (int r = 0; r < rows.size(); r++) {
                final List<KeyboardLayout.KeyDef> row = rows.get(r);
                final float availW = innerW - (row.size() - 1) * colGap;
                final float baseY = pad + r * (rowH + rowGap);
                for (int c = 0; c < row.size(); c++) {
                    final KeyboardLayout.KeyDef key = row.get(c);
                    final float kx = pad + c * colGap + (key.weightBefore / key.rowTotalWeight) * availW;
                    final float kw = (key.weight / key.rowTotalWeight) * availW;
                    if (key.splitBottomKey != null) {
                        final float splitGap = dp(isPhone ? 2f : 3f);
                        final float halfH = Math.max(1f, (rowH - splitGap) * 0.5f);
                        drawKeycap(canvas, key, kx, baseY, kw, halfH, dp(isPhone ? 5f : 6f));
                        drawKeycap(canvas, key.splitBottomKey, kx, baseY + halfH + splitGap, kw, halfH, dp(isPhone ? 5f : 6f));
                    } else {
                        drawKeycap(canvas, key, kx, baseY, kw, rowH, dp(isPhone ? 7f : 9f));
                    }
                }
            }
        }

        private void drawKeycap(Canvas canvas, KeyboardLayout.KeyDef key,
                                float x, float y, float w, float h, float radius) {
            final boolean special = key.isAction || key.isModifier || key.isFn;
            keyFillPaint.setColor(special ? palette.subtle : palette.surface);
            keyStrokePaint.setColor(palette.hairline);
            rect.set(x, y, x + w, y + h);
            canvas.drawRoundRect(rect, radius, radius, keyFillPaint);
            canvas.drawRoundRect(rect, radius, radius, keyStrokePaint);

            final float cx = x + w * 0.5f;
            final float cy = y + h * 0.5f;
            if (key.glyphRes != 0) {
                final Drawable d = getContext().getDrawable(key.glyphRes);
                if (d != null) {
                    final int sz = dp(isPhone ? 11f : 12.5f);
                    d.setTint(palette.ink);
                    d.setBounds(Math.round(cx - sz * 0.5f), Math.round(cy - sz * 0.5f),
                        Math.round(cx + sz * 0.5f), Math.round(cy + sz * 0.5f));
                    d.draw(canvas);
                }
            } else if (!key.shiftLabel.isEmpty() && !isPhone) {
                shiftTextPaint.setColor(palette.inkMuted);
                shiftTextPaint.setTextSize(sp(9.5f));
                textPaint.setColor(palette.ink);
                textPaint.setTextSize(sp(12.5f));
                canvas.drawText(key.shiftLabel, cx, cy - dp(4f), shiftTextPaint);
                canvas.drawText(key.label, cx, cy + dp(9f), textPaint);
            } else if (!key.label.isEmpty()) {
                textPaint.setColor(palette.ink);
                textPaint.setTextSize(sp(special ? (isPhone ? 10f : 11.5f) : (isPhone ? 12f : 13.5f)));
                final Paint.FontMetrics fm = textPaint.getFontMetrics();
                canvas.drawText(key.label, cx, cy - (fm.ascent + fm.descent) * 0.5f, textPaint);
            }

            final boolean locked = isKeyLocked(key);
            final boolean active = isKeyActive(key.id);
            if (locked || active) {
                hlFillPaint.setColor(locked ? 0x4A2E7BFF : 0x362E7BFF);
                hlStrokePaint.setColor(palette.accent);
                hlStrokePaint.setStrokeWidth(dp(locked ? 1.5f : 1.15f));
                canvas.drawRoundRect(rect, radius, radius, hlFillPaint);
                canvas.drawRoundRect(rect, radius, radius, hlStrokePaint);
                if (locked) {
                    bgPaint.setColor(palette.accent);
                    canvas.drawCircle(x + dp(8f), y + dp(7.5f), dp(2.5f), bgPaint);
                }
            }
        }

        private float sp(float v) {
            return TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, v, getResources().getDisplayMetrics());
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Isolated Multitouch Trackpad Panel + Bottom Physical Left/Right Buttons
    // ─────────────────────────────────────────────────────────────────────────
    private final class TrackpadPanelView extends LinearLayout {
        private final class TouchSample {
            final int id;
            float normX;
            float normY;
            TouchSample(int id, float nx, float ny) { this.id = id; this.normX = nx; this.normY = ny; }
        }

        private final class PendingPalm {
            final float startX;
            final float startY;
            PendingPalm(float sx, float sy) { this.startX = sx; this.startY = sy; }
        }

        private final FrameLayout surfaceArea;
        private final ImageView centerIcon;
        private final TextView centerHint;
        private final TextView leftBtn;
        private final TextView rightBtn;

        private final SparseArray<TouchSample> activeTouches = new SparseArray<>();
        private final SparseArray<PendingPalm> pendingPalms = new SparseArray<>();
        private boolean multiFingerBlocked;
        private boolean leftPressed;
        private boolean rightPressed;
        private int leftBtnPointerId = -1;
        private int rightBtnPointerId = -1;

        @SuppressLint("ClickableViewAccessibility")
        TrackpadPanelView(Context context) {
            super(context);
            setOrientation(VERTICAL);
            setClipToOutline(true);

            surfaceArea = new FrameLayout(context);
            final LinearLayout hintCol = new LinearLayout(context);
            hintCol.setOrientation(VERTICAL);
            hintCol.setGravity(Gravity.CENTER_HORIZONTAL);
            hintCol.setPadding(dp(16f), 0, dp(16f), 0);
            centerIcon = UiIcons.decorativeImage(context, R.drawable.ic_quiet_touch, palette.inkMuted, 18f);
            final LayoutParams iLp = new LayoutParams(dp(18f), dp(18f));
            iLp.bottomMargin = dp(6f);
            hintCol.addView(centerIcon, iLp);
            centerHint = new TextView(context);
            centerHint.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11.5f);
            centerHint.setFontFeatureSettings("tnum");
            centerHint.setGravity(Gravity.CENTER);
            centerHint.setMaxLines(2);
            centerHint.setEllipsize(TextUtils.TruncateAt.END);
            hintCol.addView(centerHint, new LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            surfaceArea.addView(hintCol, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
            surfaceArea.setOnTouchListener((v, e) -> handleSurfaceTouch(e));
            addView(surfaceArea, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

            addView(UiModels.makeHairlineDivider(context, palette.softHairline, 0.8f));

            final LinearLayout btnRow = new LinearLayout(context);
            btnRow.setOrientation(HORIZONTAL);
            btnRow.setGravity(Gravity.CENTER_VERTICAL);

            leftBtn = new TextView(context);
            leftBtn.setGravity(Gravity.CENTER);
            leftBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11.5f);
            leftBtn.setOnTouchListener((v, e) -> handlePhysicalButtonTouch(false, e));
            btnRow.addView(leftBtn, new LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 68f));

            final View vDiv = new View(context);
            vDiv.setBackgroundColor(palette.hairline);
            btnRow.addView(vDiv, new LayoutParams(Math.max(1, dp(0.8f)), dp(isPhone ? 20f : 24f)));

            rightBtn = new TextView(context);
            rightBtn.setText("右键");
            rightBtn.setGravity(Gravity.CENTER);
            rightBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11.5f);
            rightBtn.setOnTouchListener((v, e) -> handlePhysicalButtonTouch(true, e));
            btnRow.addView(rightBtn, new LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 32f));

            addView(btnRow, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(isPhone ? 32f : 38f)));
            refreshVisualState();
        }

        void updatePalette(StudioDrawables.Palette p) {
            refreshVisualState();
        }

        void clearAllState() {
            if (leftPressed) emitPhysicalButton(false, false);
            if (rightPressed) emitPhysicalButton(true, false);
            activeTouches.clear();
            pendingPalms.clear();
            multiFingerBlocked = false;
            refreshVisualState();
        }

        private void emitPhysicalButton(boolean isRight, boolean down) {
            final int pointerId = isRight ? 1 : 0;
            final int flags = KeyboardLayout.TP_FLAG_SURFACE | KeyboardLayout.TP_FLAG_BUTTON_EVENT
                | (isRight ? 0 : KeyboardLayout.TP_FLAG_PRIMARY_BUTTON);
            if (nativeHandle != 0L) {
                NativeBridge.sendInput(nativeHandle,
                    down ? KeyboardLayout.TP_KIND_DOWN : KeyboardLayout.TP_KIND_UP,
                    pointerId, flags, 0f, 0f, 0f, 0f, 0);
            }
            if (isRight) rightPressed = down;
            else leftPressed = down;
            if (down) KeyboardLayout.triggerHaptic(getContext(), keyboardHaptics, false);
            refreshVisualState();
        }

        private boolean handlePhysicalButtonTouch(boolean isRight, MotionEvent event) {
            final int action = event.getActionMasked();
            final int pid = event.getPointerId(event.getActionIndex());
            if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
                if (isRight && !rightPressed) {
                    rightBtnPointerId = pid;
                    emitPhysicalButton(true, true);
                } else if (!isRight && !leftPressed) {
                    leftBtnPointerId = pid;
                    emitPhysicalButton(false, true);
                }
            } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP
                    || action == MotionEvent.ACTION_CANCEL) {
                if (isRight && rightPressed && (rightBtnPointerId < 0 || rightBtnPointerId == pid)) {
                    rightBtnPointerId = -1;
                    emitPhysicalButton(true, false);
                } else if (!isRight && leftPressed && (leftBtnPointerId < 0 || leftBtnPointerId == pid)) {
                    leftBtnPointerId = -1;
                    emitPhysicalButton(false, false);
                }
            }
            return true;
        }

        private float clamp01(float v) {
            return Math.max(0f, Math.min(1f, v));
        }

        private void emitAtomicFrame(int liftedId, int liftedKind, TouchSample liftedSample, int downId) {
            if (nativeHandle == 0L) return;
            final int totalCount = activeTouches.size();
            final int gestureFingerCount = totalCount + (liftedSample != null ? 1 : 0);
            if (ThemeTokens.shouldBlockMultiFingerGesture(
                    totalCount, threeFingerGestureEnabled, macFourFingerGestureEnabled)
                    || ThemeTokens.shouldBlockMultiFingerGesture(
                        gestureFingerCount, threeFingerGestureEnabled, macFourFingerGestureEnabled)) {
                if (!multiFingerBlocked) {
                    multiFingerBlocked = true;
                    NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_CANCEL, 0,
                        KeyboardLayout.TP_FLAG_SURFACE, 0f, 0f, 0f, 0f, 0);
                }
                if (totalCount == 0) {
                    multiFingerBlocked = false;
                }
                return;
            }
            if (multiFingerBlocked) {
                if (totalCount == 0) {
                    multiFingerBlocked = false;
                }
                return;
            }
            final float w = Math.max(1f, surfaceArea.getWidth());
            final float h = Math.max(1f, surfaceArea.getHeight());
            final float aspect = w / h;
            final float speedMul = UiModels.normalizeTrackpadSpeed(trackpadSpeed);
            final int scrollWire = UiModels.encodeTrackpadScrollSpeedForWire(trackpadScrollSpeed);
            final int baseFlags = KeyboardLayout.TP_FLAG_SURFACE | KeyboardLayout.TP_FLAG_MULTI_TOUCH
                | ((Math.min(totalCount, 15) & 0x0F) << KeyboardLayout.TP_FLAG_COUNT_SHIFT);

            final int frameLen = (liftedSample != null ? 1 : 0) + totalCount;
            int emitted = 0;
            if (liftedSample != null) {
                final int flags = (++emitted == frameLen)
                    ? (baseFlags | KeyboardLayout.TP_FLAG_FRAME_COMMIT) : baseFlags;
                NativeBridge.sendInput(nativeHandle, liftedKind, liftedId, flags,
                    liftedSample.normX, liftedSample.normY, aspect, speedMul, scrollWire);
            }
            for (int i = 0; i < totalCount; i++) {
                final TouchSample s = activeTouches.valueAt(i);
                final int kind = (s.id == downId) ? KeyboardLayout.TP_KIND_DOWN : KeyboardLayout.TP_KIND_MOVE;
                final int flags = (++emitted == frameLen)
                    ? (baseFlags | KeyboardLayout.TP_FLAG_FRAME_COMMIT) : baseFlags;
                NativeBridge.sendInput(nativeHandle, kind, s.id, flags,
                    s.normX, s.normY, aspect, speedMul, scrollWire);
            }
        }

        private boolean handleSurfaceTouch(MotionEvent event) {
            final float w = surfaceArea.getWidth();
            final float h = surfaceArea.getHeight();
            if (w <= 0f || h <= 0f) return true;
            final int action = event.getActionMasked();

            // Zero-allocation fast path for 1-finger active movement
            if (!multiFingerBlocked && action == MotionEvent.ACTION_MOVE && event.getPointerCount() == 1 && activeTouches.size() == 1) {
                final int pid = event.getPointerId(0);
                final TouchSample existing = activeTouches.get(pid);
                if (existing != null) {
                    existing.normX = clamp01(event.getX(0) / w);
                    existing.normY = clamp01(event.getY(0) / h);
                    if (nativeHandle != 0L) {
                        NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_MOVE, pid,
                            TP_SINGLE_MOVE_FLAGS, existing.normX, existing.normY,
                            w / h, UiModels.normalizeTrackpadSpeed(trackpadSpeed),
                            UiModels.encodeTrackpadScrollSpeedForWire(trackpadScrollSpeed));
                    }
                    return true;
                }
            }

            final long nowMs = System.currentTimeMillis();
            final float edgePx = dp(EDGE_DEADZONE_DP);
            final float promotePx = dp(PALM_PROMOTE_TRAVEL_DP);

            if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
                final int idx = event.getActionIndex();
                final int pid = event.getPointerId(idx);
                final float tx = event.getX(idx);
                final float ty = event.getY(idx);
                if (activeTouches.size() == 0 && (tx < edgePx || tx > (w - edgePx))) return true;
                if (activeTouches.size() == 0 && lastKeyDownAtMs > 0L
                        && (nowMs - lastKeyDownAtMs) < PALM_REJECTION_COOLDOWN_MS) {
                    pendingPalms.put(pid, new PendingPalm(tx, ty));
                    return true;
                }
                if (activeTouches.size() >= 10 && activeTouches.get(pid) == null) return true;
                pendingPalms.remove(pid);
                activeTouches.put(pid, new TouchSample(pid, clamp01(tx / w), clamp01(ty / h)));
                emitAtomicFrame(-1, 0, null, pid);
                refreshVisualState();
            } else if (action == MotionEvent.ACTION_MOVE) {
                int promotedDownId = -1;
                boolean anyChanged = false;
                final int pCount = event.getPointerCount();
                for (int i = 0; i < pCount; i++) {
                    final int pid = event.getPointerId(i);
                    final float tx = event.getX(i);
                    final float ty = event.getY(i);
                    final float nx = clamp01(tx / w);
                    final float ny = clamp01(ty / h);
                    final TouchSample existing = activeTouches.get(pid);
                    if (existing != null) {
                        existing.normX = nx;
                        existing.normY = ny;
                        anyChanged = true;
                    } else {
                        final PendingPalm palm = pendingPalms.get(pid);
                        if (palm != null) {
                            final double travel = Math.hypot(tx - palm.startX, ty - palm.startY);
                            if ((nowMs - lastKeyDownAtMs) >= PALM_REJECTION_COOLDOWN_MS || travel >= promotePx) {
                                pendingPalms.remove(pid);
                                if (activeTouches.size() < 10) {
                                    activeTouches.put(pid, new TouchSample(pid, nx, ny));
                                    promotedDownId = pid;
                                    anyChanged = true;
                                }
                            }
                        }
                    }
                }
                // Prune any stale activeTouches whose POINTER_UP was missed.
                for (int i = activeTouches.size() - 1; i >= 0; i--) {
                    final int trackedId = activeTouches.keyAt(i);
                    if (event.findPointerIndex(trackedId) < 0) {
                        final TouchSample ghost = activeTouches.valueAt(i);
                        activeTouches.removeAt(i);
                        emitAtomicFrame(trackedId, KeyboardLayout.TP_KIND_UP, ghost, -1);
                        refreshVisualState();
                    }
                }
                if (anyChanged) {
                    emitAtomicFrame(-1, 0, null, promotedDownId);
                    if (promotedDownId >= 0) refreshVisualState();
                }
            } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
                final int idx = event.getActionIndex();
                final int pid = event.getPointerId(idx);
                final float nx = clamp01(event.getX(idx) / w);
                final float ny = clamp01(event.getY(idx) / h);
                final PendingPalm palm = pendingPalms.get(pid);
                if (palm != null) {
                    pendingPalms.remove(pid);
                    if ((nowMs - lastKeyDownAtMs) >= PALM_REJECTION_COOLDOWN_MS && nativeHandle != 0L) {
                        final float aspect = w / h;
                        final float speedMul = UiModels.normalizeTrackpadSpeed(trackpadSpeed);
                        final int scrollWire = UiModels.encodeTrackpadScrollSpeedForWire(trackpadScrollSpeed);
                        NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_DOWN, pid,
                            TP_SINGLE_MOVE_FLAGS, nx, ny, aspect, speedMul, scrollWire);
                        NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_UP, pid,
                            KeyboardLayout.TP_FLAG_SURFACE | KeyboardLayout.TP_FLAG_MULTI_TOUCH
                                | KeyboardLayout.TP_FLAG_FRAME_COMMIT,
                            nx, ny, aspect, speedMul, scrollWire);
                    }
                    return true;
                }
                final TouchSample existing = activeTouches.get(pid);
                if (existing != null) {
                    existing.normX = nx;
                    existing.normY = ny;
                    activeTouches.remove(pid);
                    emitAtomicFrame(pid, KeyboardLayout.TP_KIND_UP, existing, -1);
                    refreshVisualState();
                }
            } else if (action == MotionEvent.ACTION_CANCEL) {
                pendingPalms.clear();
                activeTouches.clear();
                multiFingerBlocked = false;
                if (nativeHandle != 0L) {
                    NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_CANCEL, 0,
                        KeyboardLayout.TP_FLAG_SURFACE, 0f, 0f, 0f, 0f, 0);
                }
                refreshVisualState();
            }
            return true;
        }

        private void refreshVisualState() {
            final boolean active = activeTouches.size() > 0 || leftPressed || rightPressed;
            setBackground(StudioDrawables.card(
                getContext(),
                palette.surface,
                active ? palette.accentBorder : palette.hairline,
                14f, active ? 1.3f : 0.85f));
            UiIcons.tint(centerIcon, active ? palette.accent : palette.inkMuted);

            if (leftPressed) {
                centerHint.setText("左键按压中 · 滑动可拖拽");
                centerHint.setTextColor(palette.accent);
                centerHint.setPadding(dp(10f), dp(3f), dp(10f), dp(3f));
                centerHint.setBackground(StudioDrawables.pill(
                    getContext(), palette.accentSoft, palette.accentBorder, 0.7f));
            } else if (activeTouches.size() > 0) {
                centerHint.setText(activeTouches.size() + " 指触控中");
                centerHint.setTextColor(palette.accent);
                centerHint.setPadding(dp(10f), dp(3f), dp(10f), dp(3f));
                centerHint.setBackground(StudioDrawables.pill(
                    getContext(), palette.accentSoft, palette.accentBorder, 0.7f));
            } else {
                centerHint.setText(isPhone
                    ? "单指移动 · 双指滚轮 · 底部按压拖拽"
                    : "单指移动/轻点 · 双指滚轮/右键 · 底部支持物理按压拖拽");
                centerHint.setTextColor(palette.inkMuted);
                centerHint.setPadding(0, 0, 0, 0);
                centerHint.setBackground(null);
            }

            leftBtn.setText(leftPressed ? "左键已按下" : "左键按压 / 拖拽");
            leftBtn.setTypeface(leftPressed ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            leftBtn.setTextColor(leftPressed ? palette.accent : palette.inkSecondary);
            leftBtn.setBackgroundColor(leftPressed ? palette.accentSoft : palette.subtle);

            rightBtn.setTypeface(rightPressed ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            rightBtn.setTextColor(rightPressed ? palette.accent : palette.inkSecondary);
            rightBtn.setBackgroundColor(rightPressed ? palette.accentSoft : palette.subtle);
        }
    }
}
