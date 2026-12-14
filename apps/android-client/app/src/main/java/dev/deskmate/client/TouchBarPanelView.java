package dev.deskmate.client;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.text.TextUtils;
import android.util.Base64;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Calendar;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Cross-platform Touch Bar panel mirroring HarmonyOS TouchBarPanel.ets:
 * - 45ms polling of touchBarStateJson() with media/art/spectrum version diffing
 * - Background Bitmap album art decoding + dynamic aurora gradient background
 * - Isolated 30fps 12-band SpectrumCanvasView
 * - Three center modes: lyrics (swipe next/prev, tap copy, tablet expanded scrub),
 *   customizable scenes (4-8 slots, 4 safe actions, 350ms debounced app/category matcher),
 *   and host stats
 * - Right system controls (macOS IME toggle, brightness, volume, mute, screenshot)
 * - Overlay TouchBarFluidSliderView for luminous volume/brightness scrubbing
 */
final class TouchBarPanelView extends LinearLayout {
    interface Callbacks {
        void onTouchBarActivity();
        void onRequestOpenEditor();
        void onClipboardTextSent(String text);
        void onRecentAppsChanged(String recentAppsJson);
        void onActiveSceneChanged(String sceneName);
        default int getExternalModifierMask() { return 0; }
    }

    private enum CenterMode {
        LYRICS("歌词", 0xFFFF5CA8, 0x22FF5CA8, 0x48FF5CA8),
        SCENE("场景", 0xFF3D82FF, 0x223D82FF, 0x483D82FF),
        STATS("监控", 0xFF36CF8E, 0x2236CF8E, 0x4836CF8E);

        final String label;
        final int dotColor;
        final int bgTint;
        final int borderTint;

        CenterMode(String label, int dotColor, int bgTint, int borderTint) {
            this.label = label;
            this.dotColor = dotColor;
            this.bgTint = bgTint;
            this.borderTint = borderTint;
        }
    }

    private static final int[] SPECTRUM_PALETTE = {
        0xFF00E5FF, 0xFF12D6FF, 0xFF28C0FF, 0xFF3D9FFF,
        0xFF4C82FF, 0xFF6675FF, 0xFF806BFF, 0xFF9B63FF,
        0xFFB85CFF, 0xFFD458E0, 0xFFEE54BD, 0xFFFF5CA8
    };

    private final long nativeHandle;
    private final boolean isPhone;
    private final Callbacks callbacks;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final ExecutorService artExecutor = Executors.newSingleThreadExecutor();

    private boolean isMacLayout = true;
    private boolean keyboardHaptics = true;
    private boolean fnActive;
    private boolean expandedDeck;
    private boolean polling;

    private boolean hostSupported;
    private CenterMode centerMode = CenterMode.SCENE;
    private boolean modePinnedByUser;
    private String sliderKind = "none"; // "none" | "volume" | "brightness"
    private int volumePct = 65;
    private int brightnessPct = 80;
    private boolean isMuted;
    private String imeLabel = "中";
    private int cpuPct;
    private int memPct;
    private int batteryPct = 255;
    private String hostClockLabel = "--:--";

    // Custom scenes & 350ms debounced matcher state
    private TouchBarCustomScenes.TouchBarConfig customConfig = TouchBarCustomScenes.createDefaultConfig();
    private final TouchBarCustomScenes.TouchBarSceneMatcher sceneMatcher =
        new TouchBarCustomScenes.TouchBarSceneMatcher();
    private List<TouchBarCustomScenes.RecentAppRecord> recentApps = new ArrayList<>();
    private String activeSceneId = TouchBarCustomScenes.SCENE_ID_GENERAL;
    private String foregroundAppId = "";
    private String foregroundAppName = "";
    private int foregroundAppCategory;
    private int configRevision;

    // Modifier hold & auto-paste safety tracking
    private final Set<Integer> activeModifierHoldUsages = new HashSet<>();
    private final Set<Integer> lockedModifierHoldUsages = new HashSet<>();
    private final Map<Integer, Long> modifierDownAtMs = new HashMap<>();
    private final Map<Integer, Boolean> modifierWasLockedOnDown = new HashMap<>();
    private final List<Runnable> pendingAutoPasteTasks = new ArrayList<>();

    private boolean mediaPlaying;
    private long mediaTrackId;
    private String mediaTitle = "";
    private String mediaArtist = "";
    private String mediaSource = "";
    private long mediaDurationMs;
    private long mediaPositionMs;
    private String lyricText = "";
    private String lyricSub = "";
    private String lyricNext = "";
    private long lyricStartMs;
    private long lyricEndMs;
    private Bitmap artBitmap;
    private String lastArtKey = "";
    private int artDecodeSeq;
    private int accentPrimaryGlow = 0x383D82FF;
    private int accentSecondaryGlow = 0x2E9B63FF;
    private int accentSolidColor = 0xFF4C82FF;
    private final int[] spectrumBars = { 18, 28, 40, 56, 72, 64, 52, 44, 36, 28, 22, 16 };
    private boolean copiedBanner;
    private boolean isScrubbingMedia;
    private long scrubPreviewMs;

    private long lastWireVersion = -1L;
    private long lastMediaVersion = -1L;
    private long lastSpectrumVersion = -1L;
    private long pendingSeekUntilMs;
    private long lastMediaRxDeviceUs;
    private long lastDeviceNowUs;
    private long lastAnchorPosMs;
    private double lastPlaybackRate;

    private final List<Runnable> pendingMacroTasks = new ArrayList<>();
    private int heldMacroMainUsage;
    private final List<Integer> heldMacroModBits = new ArrayList<>();
    private final List<Integer> heldMacroModUsages = new ArrayList<>();

    private float lyricSwipeStartX = -1f;
    private boolean lyricSwipeTriggered;

    // Views
    private LinearLayout expandedHeaderContainer;
    private ImageView expArtView;
    private TextView expLyricPrimaryView;
    private TextView expLyricSecondaryView;
    private LinearLayout expScrubRow;
    private TextView expPosText;
    private MediaScrubView expScrubView;
    private TextView expDurText;
    private SpectrumCanvasView expSpectrumView;

    private FrameLayout mainBarStack;
    private TextView escBtn;
    private LinearLayout fnKeysRow;
    private LinearLayout normalCenterAndRight;
    private LinearLayout modePillBtn;
    private View modePillDot;
    private TextView modePillLabel;
    private FrameLayout centerSlot;

    // Lyrics capsule views
    private FrameLayout lyricsCapsuleRoot;
    private ImageView capArtView;
    private TextView capPrimaryView;
    private TextView capSecondaryView;
    private SpectrumCanvasView capSpectrumView;
    private ImageButton capPlayPauseBtn;
    private View capProgressBar;

    // Scene slots strip views
    private HorizontalScrollView macroScroll;
    private LinearLayout macroRow;
    private String lastRenderedSceneKey = "";
    private final List<SlotViewHolder> slotViewHolders = new ArrayList<>();

    private static final class SlotViewHolder {
        final TouchBarCustomScenes.TouchBarSlot slot;
        final LinearLayout container;
        final View lockDot;
        final ImageView iconView;
        final TextView labelView;
        final TextView hintView;
        final boolean isModHold;
        final int modUsage;

        SlotViewHolder(TouchBarCustomScenes.TouchBarSlot slot, LinearLayout container,
                       View lockDot, ImageView iconView, TextView labelView, TextView hintView,
                       boolean isModHold, int modUsage) {
            this.slot = slot;
            this.container = container;
            this.lockDot = lockDot;
            this.iconView = iconView;
            this.labelView = labelView;
            this.hintView = hintView;
            this.isModHold = isModHold;
            this.modUsage = modUsage;
        }
    }

    // Stats strip views
    private LinearLayout statsRow;
    private View cpuDot;
    private TextView cpuText;
    private TextView ramText;
    private LinearLayout batteryChip;
    private TextView batteryText;
    private TextView clockText;

    // Right system control views
    private TextView imeBtn;
    private ImageButton muteBtn;
    private TouchBarFluidSliderView fluidSliderView;

    private final Runnable pollTask = new Runnable() {
        @Override
        public void run() {
            if (!polling) {
                return;
            }
            pollState();
            handler.postDelayed(this, 45L);
        }
    };

    private final Runnable clearCopiedTask = () -> {
        copiedBanner = false;
        refreshLyricsViews();
    };

    TouchBarPanelView(Context context, long nativeHandle, boolean isPhone, Callbacks callbacks) {
        super(context);
        this.nativeHandle = nativeHandle;
        this.isPhone = isPhone;
        this.callbacks = callbacks;
        setOrientation(VERTICAL);
        setPadding(dp(8f), dp(5f), dp(8f), dp(5f));
        applyPanelBackground();
        buildViews();
    }

    void setCustomScenesConfig(TouchBarCustomScenes.TouchBarConfig cfg) {
        releaseAllTouchBarModifiers();
        this.customConfig = cfg != null ? cfg.copy() : TouchBarCustomScenes.createDefaultConfig();
        this.configRevision++;
        final TouchBarCustomScenes.MatchResult immediate =
            TouchBarCustomScenes.TouchBarSceneMatcher.resolveImmediate(
                this.customConfig, foregroundAppId, foregroundAppCategory);
        this.activeSceneId = immediate.sceneId;
        this.sceneMatcher.forceScene(immediate.sceneId, immediate.explicitAppMatch);
        this.lastRenderedSceneKey = "";
        refreshCenterModeUi();
        notifyActiveSceneName();
    }

    void setRecentApps(List<TouchBarCustomScenes.RecentAppRecord> recents) {
        this.recentApps = recents != null ? new ArrayList<>(recents) : new ArrayList<>();
    }

    TouchBarCustomScenes.TouchBarConfig getCustomScenesConfig() {
        return customConfig.copy();
    }

    List<TouchBarCustomScenes.RecentAppRecord> getRecentApps() {
        return new ArrayList<>(recentApps);
    }

    String getCurrentSceneId() {
        return activeSceneId;
    }

    String getCurrentSceneName() {
        final TouchBarCustomScenes.TouchBarScene scene = resolveActiveScene();
        return scene != null ? scene.name : "通用效率";
    }

    String getForegroundAppId() {
        return foregroundAppId;
    }

    String getForegroundAppName() {
        return foregroundAppName;
    }

    int getForegroundAppCategory() {
        return foregroundAppCategory;
    }

    private TouchBarCustomScenes.TouchBarScene resolveActiveScene() {
        final TouchBarCustomScenes.TouchBarScene found =
            TouchBarCustomScenes.findSceneById(customConfig.scenes, activeSceneId);
        if (found != null) return found;
        return customConfig.scenes.get(0);
    }

    private void notifyActiveSceneName() {
        if (callbacks != null) {
            callbacks.onActiveSceneChanged(getCurrentSceneName());
        }
    }

    void updateProps(boolean isMac, boolean haptics, boolean fnActive, boolean expandedDeck) {
        final boolean macChanged = (this.isMacLayout != isMac);
        final boolean fnChanged = (this.fnActive != fnActive);
        final boolean expChanged = (this.expandedDeck != expandedDeck);
        this.isMacLayout = isMac;
        this.keyboardHaptics = haptics;
        this.fnActive = fnActive;
        this.expandedDeck = expandedDeck && !isPhone;

        if (macChanged) {
            releaseAllTouchBarModifiers();
            escBtn.setText(isMac ? "esc" : "Esc");
            imeBtn.setVisibility(!isPhone && isMac ? VISIBLE : GONE);
            lastRenderedSceneKey = "";
            rebuildSceneStripIfNeeded();
        }
        if (fnChanged) {
            fnKeysRow.setVisibility(fnActive ? VISIBLE : GONE);
            normalCenterAndRight.setVisibility(fnActive ? GONE : VISIBLE);
        }
        if (expChanged) {
            expandedHeaderContainer.setVisibility(this.expandedDeck ? VISIBLE : GONE);
            refreshLyricsViews();
        }
        if (!"none".equals(sliderKind)) {
            fluidSliderView.configure("brightness".equals(sliderKind),
                "brightness".equals(sliderKind) ? brightnessPct : volumePct,
                isMuted, keyboardHaptics);
        }
    }

    void startPolling() {
        if (polling) {
            return;
        }
        polling = true;
        if (nativeHandle != 0L) {
            NativeBridge.touchBarSubscribe(nativeHandle,
                KeyboardLayout.TB_FEAT_ALL_DEFAULT,
                KeyboardLayout.TB_SUB_FLAGS_DEFAULT, 24, 16);
        }
        pollState();
        handler.removeCallbacks(pollTask);
        handler.postDelayed(pollTask, 45L);
    }

    void onReconnected() {
        releaseAllTouchBarModifiers();
        lastWireVersion = -1L;
        lastMediaVersion = -1L;
        lastSpectrumVersion = -1L;
        if (polling && nativeHandle != 0L) {
            NativeBridge.touchBarSubscribe(nativeHandle,
                KeyboardLayout.TB_FEAT_ALL_DEFAULT,
                KeyboardLayout.TB_SUB_FLAGS_DEFAULT, 24, 16);
            pollState();
        }
    }

    void stopPolling() {
        polling = false;
        handler.removeCallbacks(pollTask);
        handler.removeCallbacks(clearCopiedTask);
        releaseAllTouchBarModifiers();
        if (fluidSliderView != null) {
            fluidSliderView.stopAnimation();
        }
        if (capSpectrumView != null) {
            capSpectrumView.stopLoop();
        }
        if (expSpectrumView != null) {
            expSpectrumView.stopLoop();
        }
        if (nativeHandle != 0L) {
            NativeBridge.touchBarSubscribe(nativeHandle, 0, 0, 0, 0);
        }
    }

    /**
     * Mandatory anti-stuck-key safeguard: releases all active/locked Touch Bar modifier holds,
     * cancels pending auto-paste timers and macro taps, and clears local highlight state.
     */
    void releaseAllTouchBarModifiers() {
        for (final Runnable task : pendingAutoPasteTasks) {
            handler.removeCallbacks(task);
        }
        pendingAutoPasteTasks.clear();
        flushPendingMacroTap();

        final boolean hadMods = !activeModifierHoldUsages.isEmpty() || !lockedModifierHoldUsages.isEmpty();
        if (hadMods && nativeHandle != 0L) {
            final Set<Integer> allHeld = new HashSet<>(activeModifierHoldUsages);
            allHeld.addAll(lockedModifierHoldUsages);
            for (final Integer usage : allHeld) {
                if (usage != null && usage > 0) {
                    NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
                        0, 0f, 0f, 0f, 0f, usage);
                }
            }
            NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
                KeyboardLayout.HID_FLAG_RELEASE_ALL, 0f, 0f, 0f, 0f, 0);
        }
        activeModifierHoldUsages.clear();
        lockedModifierHoldUsages.clear();
        modifierDownAtMs.clear();
        modifierWasLockedOnDown.clear();
        if (hadMods) {
            refreshSceneSlotStatesInPlace();
        }
    }

    void dispose() {
        stopPolling();
        clearArtwork();
        artExecutor.shutdownNow();
    }

    private void buildViews() {
        final Context ctx = getContext();

        // 1. Tablet expanded lyrics header
        expandedHeaderContainer = buildExpandedLyricsHeader(ctx);
        expandedHeaderContainer.setVisibility(GONE);
        final LayoutParams expLp = new LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        expLp.bottomMargin = dp(6f);
        addView(expandedHeaderContainer, expLp);

        // 2. Main bar stack (bar + overlay fluid slider)
        mainBarStack = new FrameLayout(ctx);
        final int barH = dp(isPhone ? 32f : 36f);

        final LinearLayout barRow = new LinearLayout(ctx);
        barRow.setOrientation(HORIZONTAL);
        barRow.setGravity(Gravity.CENTER_VERTICAL);

        escBtn = new TextView(ctx);
        escBtn.setText("esc");
        escBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11.5f);
        escBtn.setTypeface(Typeface.DEFAULT_BOLD);
        escBtn.setTextColor(0xFFF5F6FA);
        escBtn.setGravity(Gravity.CENTER);
        escBtn.setPadding(dp(isPhone ? 9f : 12f), 0, dp(isPhone ? 9f : 12f), 0);
        escBtn.setBackground(StudioDrawables.card(ctx, 0x22FFFFFF, 0x2CFFFFFF, 8f, 0.7f));
        UiModels.attachPressScale(escBtn);
        escBtn.setOnClickListener(v -> sendHidTap(0x29, 0, false));
        barRow.addView(escBtn, new LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(isPhone ? 28f : 32f)));

        barRow.addView(makeVertDivider(ctx));

        // Fn F1..F12 strip
        fnKeysRow = new LinearLayout(ctx);
        fnKeysRow.setOrientation(HORIZONTAL);
        fnKeysRow.setGravity(Gravity.CENTER_VERTICAL);
        fnKeysRow.setVisibility(GONE);
        for (int i = 0; i < 12; i++) {
            final int usage = 0x3A + i;
            final TextView fk = new TextView(ctx);
            fk.setText("F" + (i + 1));
            fk.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 9.5f : 10.5f);
            fk.setTypeface(Typeface.DEFAULT_BOLD);
            fk.setTextColor(0xFFF5F6FA);
            fk.setGravity(Gravity.CENTER);
            fk.setBackground(StudioDrawables.card(ctx, 0x1EFFFFFF, 0x28FFFFFF, 7f, 0.7f));
            UiModels.attachPressScale(fk);
            fk.setOnClickListener(v -> sendHidTap(usage, 0, false));
            final LayoutParams lp = new LayoutParams(0, dp(isPhone ? 28f : 30f), 1f);
            if (i < 11) lp.rightMargin = dp(isPhone ? 3f : 4f);
            fnKeysRow.addView(fk, lp);
        }
        barRow.addView(fnKeysRow, new LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));

        // Normal center + right controls
        normalCenterAndRight = new LinearLayout(ctx);
        normalCenterAndRight.setOrientation(HORIZONTAL);
        normalCenterAndRight.setGravity(Gravity.CENTER_VERTICAL);

        modePillBtn = new LinearLayout(ctx);
        modePillBtn.setOrientation(HORIZONTAL);
        modePillBtn.setGravity(Gravity.CENTER_VERTICAL);
        modePillBtn.setPadding(dp(8f), 0, dp(9f), 0);
        modePillDot = new View(ctx);
        final LayoutParams dotLp = new LayoutParams(dp(5f), dp(5f));
        dotLp.rightMargin = dp(4f);
        modePillBtn.addView(modePillDot, dotLp);
        modePillLabel = new TextView(ctx);
        modePillLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        modePillLabel.setTypeface(Typeface.DEFAULT_BOLD);
        modePillLabel.setTextColor(0xFFF4F6FC);
        modePillLabel.setMaxLines(1);
        modePillLabel.setEllipsize(TextUtils.TruncateAt.END);
        modePillLabel.setMaxWidth(dp(isPhone ? 68f : 96f));
        modePillBtn.addView(modePillLabel);
        UiModels.attachPressScale(modePillBtn);
        modePillBtn.setOnClickListener(v -> cycleCenterMode());
        modePillBtn.setOnLongClickListener(v -> {
            releaseAllTouchBarModifiers();
            KeyboardLayout.triggerHaptic(getContext(), keyboardHaptics, true);
            if (callbacks != null) {
                callbacks.onRequestOpenEditor();
            }
            return true;
        });
        final LayoutParams mpLp = new LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(isPhone ? 26f : 30f));
        mpLp.rightMargin = dp(isPhone ? 5f : 7f);
        normalCenterAndRight.addView(modePillBtn, mpLp);

        centerSlot = new FrameLayout(ctx);
        lyricsCapsuleRoot = buildLyricsCapsule(ctx);
        macroScroll = buildMacroStrip(ctx);
        statsRow = buildStatsStrip(ctx);
        centerSlot.addView(lyricsCapsuleRoot, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        centerSlot.addView(macroScroll, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        centerSlot.addView(statsRow, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        normalCenterAndRight.addView(centerSlot, new LayoutParams(
            0, dp(isPhone ? 28f : 32f), 1f));

        normalCenterAndRight.addView(makeVertDivider(ctx));

        // Right system buttons
        final LinearLayout rightRow = new LinearLayout(ctx);
        rightRow.setOrientation(HORIZONTAL);
        rightRow.setGravity(Gravity.CENTER_VERTICAL);

        imeBtn = new TextView(ctx);
        imeBtn.setText(imeLabel);
        imeBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        imeBtn.setTypeface(Typeface.DEFAULT_BOLD);
        imeBtn.setTextColor(0xE4FFFFFF);
        imeBtn.setGravity(Gravity.CENTER);
        imeBtn.setPadding(dp(8f), 0, dp(8f), 0);
        imeBtn.setBackground(StudioDrawables.card(ctx, 0x18FFFFFF, 0x24FFFFFF, 8f, 0.7f));
        imeBtn.setVisibility(!isPhone && isMacLayout ? VISIBLE : GONE);
        UiModels.attachPressScale(imeBtn);
        imeBtn.setOnClickListener(v -> sendAction(KeyboardLayout.TB_ACTION_SWITCH_IME, 0, ""));
        final LayoutParams imeLp = new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(30f));
        imeLp.rightMargin = dp(4f);
        rightRow.addView(imeBtn, imeLp);

        rightRow.addView(makeRightIconBtn(ctx, R.drawable.ic_quiet_brightness, 0xFFFFD147,
            0x28FFB800, 0x55FFB800, "调节亮度", () -> openSlider("brightness")),
            makeRightIconLp(true));

        rightRow.addView(makeRightIconBtn(ctx, R.drawable.ic_quiet_audio, 0xFF3CE0FF,
            0x2800C8FF, 0x553D82FF, "调节音量", () -> openSlider("volume")),
            makeRightIconLp(true));

        muteBtn = makeRightIconBtn(ctx, R.drawable.ic_quiet_audio_low, 0xFFD4E4FF,
            0x1EFFFFFF, 0x26FFFFFF, "静音",
            () -> sendAction(KeyboardLayout.TB_ACTION_TOGGLE_MUTE, 0, ""));
        rightRow.addView(muteBtn, makeRightIconLp(true));

        rightRow.addView(makeRightIconBtn(ctx, R.drawable.ic_quiet_screenshot, 0xFFD4B5FF,
            0x249B63FF, 0x489B63FF, "截屏",
            () -> sendAction(KeyboardLayout.TB_ACTION_SCREENSHOT, 0, "")),
            makeRightIconLp(false));

        normalCenterAndRight.addView(rightRow);
        barRow.addView(normalCenterAndRight, new LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
        mainBarStack.addView(barRow, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, barH));

        fluidSliderView = new TouchBarFluidSliderView(ctx, isPhone,
            new TouchBarFluidSliderView.Callbacks() {
                @Override
                public void onValueChange(int pct) {
                    applyFluidSliderValue(sliderKind, pct);
                }

                @Override
                public void onToggleMute() {
                    sendAction(KeyboardLayout.TB_ACTION_TOGGLE_MUTE, 0, "");
                }

                @Override
                public void onDismiss() {
                    closeSlider();
                }
            });
        fluidSliderView.setVisibility(GONE);
        mainBarStack.addView(fluidSliderView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, barH));

        addView(mainBarStack, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, barH));

        refreshCenterModeUi();
    }

    private LinearLayout buildExpandedLyricsHeader(Context ctx) {
        final LinearLayout row = new LinearLayout(ctx);
        row.setOrientation(HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(6f), dp(2f), dp(6f), dp(6f));

        final FrameLayout artBox = new FrameLayout(ctx);
        artBox.setBackground(StudioDrawables.card(ctx, 0x24FFFFFF, 0x38FFFFFF, 9f, 0.7f));
        expArtView = new ImageView(ctx);
        expArtView.setScaleType(ImageView.ScaleType.CENTER_CROP);
        expArtView.setImageResource(R.drawable.ic_quiet_music);
        UiIcons.tint(expArtView, 0xFFE8F0FF);
        artBox.addView(expArtView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        final LayoutParams artLp = new LayoutParams(dp(44f), dp(44f));
        artLp.rightMargin = dp(12f);
        row.addView(artBox, artLp);

        final LinearLayout midCol = new LinearLayout(ctx);
        midCol.setOrientation(VERTICAL);
        expLyricPrimaryView = new TextView(ctx);
        expLyricPrimaryView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        expLyricPrimaryView.setTypeface(Typeface.DEFAULT_BOLD);
        expLyricPrimaryView.setTextColor(Color.WHITE);
        expLyricPrimaryView.setMaxLines(1);
        expLyricPrimaryView.setEllipsize(TextUtils.TruncateAt.END);
        midCol.addView(expLyricPrimaryView, UiModels.bottomMarginLp(ctx, 2f));

        expLyricSecondaryView = new TextView(ctx);
        expLyricSecondaryView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        expLyricSecondaryView.setTextColor(0x94FFFFFF);
        expLyricSecondaryView.setMaxLines(1);
        expLyricSecondaryView.setEllipsize(TextUtils.TruncateAt.END);
        midCol.addView(expLyricSecondaryView, UiModels.bottomMarginLp(ctx, 3f));

        expScrubRow = new LinearLayout(ctx);
        expScrubRow.setOrientation(HORIZONTAL);
        expScrubRow.setGravity(Gravity.CENTER_VERTICAL);
        expPosText = new TextView(ctx);
        expPosText.setText("00:00");
        expPosText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
        expPosText.setTextColor(0x96FFFFFF);
        expPosText.setFontFeatureSettings("tnum");
        expScrubRow.addView(expPosText, new LayoutParams(dp(34f), ViewGroup.LayoutParams.WRAP_CONTENT));

        expScrubView = new MediaScrubView(ctx);
        expScrubRow.addView(expScrubView, new LayoutParams(0, dp(18f), 1f));

        expDurText = new TextView(ctx);
        expDurText.setText("--:--");
        expDurText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
        expDurText.setTextColor(0x96FFFFFF);
        expDurText.setFontFeatureSettings("tnum");
        expDurText.setGravity(Gravity.END);
        expScrubRow.addView(expDurText, new LayoutParams(dp(34f), ViewGroup.LayoutParams.WRAP_CONTENT));
        expScrubRow.setVisibility(GONE);
        midCol.addView(expScrubRow);

        final LayoutParams midLp = new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        midLp.rightMargin = dp(12f);
        row.addView(midCol, midLp);

        expSpectrumView = new SpectrumCanvasView(ctx, 3.0f, 2.2f);
        row.addView(expSpectrumView, new LayoutParams(dp(62f), dp(32f)));
        return row;
    }

    @SuppressLint("ClickableViewAccessibility")
    private FrameLayout buildLyricsCapsule(Context ctx) {
        final FrameLayout root = new FrameLayout(ctx);
        root.setBackground(StudioDrawables.card(ctx, 0x18FFFFFF, 0x26FFFFFF, 9f, 0.7f));
        root.setClipToOutline(true);

        final LinearLayout inner = new LinearLayout(ctx);
        inner.setOrientation(HORIZONTAL);
        inner.setGravity(Gravity.CENTER_VERTICAL);
        inner.setPadding(dp(4f), 0, dp(6f), 0);

        final FrameLayout artBox = new FrameLayout(ctx);
        artBox.setBackground(StudioDrawables.card(ctx, 0x24FFFFFF, 0x30FFFFFF, 6f, 0.6f));
        capArtView = new ImageView(ctx);
        capArtView.setScaleType(ImageView.ScaleType.CENTER_CROP);
        capArtView.setImageResource(R.drawable.ic_quiet_music);
        UiIcons.tint(capArtView, 0xFFE8F0FF);
        artBox.addView(capArtView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        final LayoutParams artLp = new LayoutParams(dp(24f), dp(24f));
        artLp.rightMargin = dp(8f);
        inner.addView(artBox, artLp);

        final LinearLayout textCol = new LinearLayout(ctx);
        textCol.setOrientation(VERTICAL);
        capPrimaryView = new TextView(ctx);
        capPrimaryView.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 11f : 12f);
        capPrimaryView.setTypeface(Typeface.DEFAULT_BOLD);
        capPrimaryView.setTextColor(Color.WHITE);
        capPrimaryView.setMaxLines(1);
        capPrimaryView.setEllipsize(TextUtils.TruncateAt.END);
        textCol.addView(capPrimaryView);

        if (!isPhone) {
            capSecondaryView = new TextView(ctx);
            capSecondaryView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9.5f);
            capSecondaryView.setTextColor(0x8AFFFFFF);
            capSecondaryView.setMaxLines(1);
            capSecondaryView.setEllipsize(TextUtils.TruncateAt.END);
            capSecondaryView.setFontFeatureSettings("tnum");
            textCol.addView(capSecondaryView);
        }

        textCol.setOnTouchListener((v, event) -> {
            final int act = event.getActionMasked();
            if (act == MotionEvent.ACTION_DOWN) {
                lyricSwipeStartX = event.getX();
                lyricSwipeTriggered = false;
                return true;
            } else if (act == MotionEvent.ACTION_MOVE && lyricSwipeStartX >= 0f && !lyricSwipeTriggered) {
                final float dx = event.getX() - lyricSwipeStartX;
                if (Math.abs(dx) >= dp(36f)) {
                    lyricSwipeTriggered = true;
                    sendAction(dx < 0f
                        ? KeyboardLayout.TB_ACTION_MEDIA_NEXT
                        : KeyboardLayout.TB_ACTION_MEDIA_PREV, 0, "");
                }
                return true;
            } else if (act == MotionEvent.ACTION_UP) {
                if (!lyricSwipeTriggered) {
                    copyLyricToHost();
                }
                lyricSwipeStartX = -1f;
                lyricSwipeTriggered = false;
                return true;
            } else if (act == MotionEvent.ACTION_CANCEL) {
                lyricSwipeStartX = -1f;
                lyricSwipeTriggered = false;
                return true;
            }
            return false;
        });

        final LayoutParams textLp = new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        textLp.rightMargin = dp(6f);
        inner.addView(textCol, textLp);

        if (!isPhone) {
            capSpectrumView = new SpectrumCanvasView(ctx, 2.2f, 1.8f);
            final LayoutParams spLp = new LayoutParams(dp(48f), dp(16f));
            spLp.rightMargin = dp(6f);
            inner.addView(capSpectrumView, spLp);
        }

        final ImageButton prevBtn = makeMiniMediaBtn(ctx, R.drawable.ic_quiet_skip_back, 0xD9FFFFFF,
            Color.TRANSPARENT, Color.TRANSPARENT, "上一首",
            () -> sendAction(KeyboardLayout.TB_ACTION_MEDIA_PREV, 0, ""));
        inner.addView(prevBtn, new LayoutParams(dp(24f), dp(24f)));

        capPlayPauseBtn = makeMiniMediaBtn(ctx, R.drawable.ic_quiet_play, Color.WHITE,
            0x22FFFFFF, 0x24FFFFFF, "播放",
            () -> sendAction(KeyboardLayout.TB_ACTION_MEDIA_PLAY_PAUSE, 0, ""));
        final LayoutParams ppLp = new LayoutParams(dp(24f), dp(24f));
        ppLp.leftMargin = dp(2f);
        ppLp.rightMargin = dp(2f);
        inner.addView(capPlayPauseBtn, ppLp);

        final ImageButton nextBtn = makeMiniMediaBtn(ctx, R.drawable.ic_quiet_skip_forward, 0xD9FFFFFF,
            Color.TRANSPARENT, Color.TRANSPARENT, "下一首",
            () -> sendAction(KeyboardLayout.TB_ACTION_MEDIA_NEXT, 0, ""));
        inner.addView(nextBtn, new LayoutParams(dp(24f), dp(24f)));

        root.addView(inner, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        capProgressBar = new View(ctx);
        capProgressBar.setBackgroundColor(accentSolidColor);
        root.addView(capProgressBar, new FrameLayout.LayoutParams(0, dp(2f), Gravity.BOTTOM | Gravity.START));
        return root;
    }

    private HorizontalScrollView buildMacroStrip(Context ctx) {
        final HorizontalScrollView hsv = new HorizontalScrollView(ctx);
        hsv.setHorizontalScrollBarEnabled(false);
        macroRow = new LinearLayout(ctx);
        macroRow.setOrientation(HORIZONTAL);
        macroRow.setGravity(Gravity.CENTER_VERTICAL);
        hsv.addView(macroRow, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.MATCH_PARENT));
        return hsv;
    }

    private LinearLayout buildStatsStrip(Context ctx) {
        final LinearLayout row = new LinearLayout(ctx);
        row.setOrientation(HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);

        final LinearLayout cpuChip = makeStatChip(ctx, 0x1E3D82FF, 0x383D82FF);
        cpuDot = new View(ctx);
        cpuDot.setBackground(StudioDrawables.circleDot(0xFF4CE0FF));
        final LayoutParams dLp = new LayoutParams(dp(5f), dp(5f));
        dLp.rightMargin = dp(4f);
        cpuChip.addView(cpuDot, dLp);
        cpuText = makeStatText(ctx, "CPU 0%", 0xFFF4F5F9);
        cpuChip.addView(cpuText);
        row.addView(cpuChip, UiModels.rightMarginLp(ctx, 6f));

        final LinearLayout ramChip = makeStatChip(ctx, 0x1E8B5CF6, 0x388B5CF6);
        final View ramDot = new View(ctx);
        ramDot.setBackground(StudioDrawables.circleDot(0xFFA78BFA));
        final LayoutParams rLp = new LayoutParams(dp(5f), dp(5f));
        rLp.rightMargin = dp(4f);
        ramChip.addView(ramDot, rLp);
        ramText = makeStatText(ctx, "RAM 0%", 0xFFF4F5F9);
        ramChip.addView(ramText);
        row.addView(ramChip, UiModels.rightMarginLp(ctx, 6f));

        batteryChip = makeStatChip(ctx, 0x1E36CF8E, 0x3836CF8E);
        final View batDot = new View(ctx);
        batDot.setBackground(StudioDrawables.circleDot(0xFF36CF8E));
        final LayoutParams bLp = new LayoutParams(dp(5f), dp(5f));
        bLp.rightMargin = dp(4f);
        batteryChip.addView(batDot, bLp);
        batteryText = makeStatText(ctx, "电量 --%", 0xFF36CF8E);
        batteryChip.addView(batteryText);
        batteryChip.setVisibility(GONE);
        row.addView(batteryChip, UiModels.rightMarginLp(ctx, 6f));

        clockText = makeStatText(ctx, "--:--", 0xFFE8ECF6);
        clockText.setPadding(dp(9f), dp(5f), dp(9f), dp(5f));
        clockText.setBackground(StudioDrawables.card(ctx, 0x18FFFFFF, 0x24FFFFFF, 8f, 0.6f));
        row.addView(clockText);
        return row;
    }

    private LinearLayout makeStatChip(Context ctx, int bg, int border) {
        final LinearLayout chip = new LinearLayout(ctx);
        chip.setOrientation(HORIZONTAL);
        chip.setGravity(Gravity.CENTER_VERTICAL);
        chip.setPadding(dp(8f), dp(5f), dp(9f), dp(5f));
        chip.setBackground(StudioDrawables.card(ctx, bg, border, 8f, 0.6f));
        return chip;
    }

    private TextView makeStatText(Context ctx, String text, int color) {
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(color);
        tv.setFontFeatureSettings("tnum");
        return tv;
    }

    private ImageButton makeMiniMediaBtn(Context ctx, int iconRes, int tint,
                                         int bg, int border, String desc, Runnable onClick) {
        final ImageButton btn = new ImageButton(ctx);
        btn.setImageResource(iconRes);
        btn.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        btn.setPadding(dp(5f), dp(5f), dp(5f), dp(5f));
        btn.setContentDescription(desc);
        UiIcons.tint(btn, tint);
        btn.setBackground(bg != Color.TRANSPARENT
            ? StudioDrawables.card(ctx, bg, border, 6f, 0.6f)
            : null);
        UiModels.attachPressScale(btn);
        btn.setOnClickListener(v -> onClick.run());
        return btn;
    }

    private ImageButton makeRightIconBtn(Context ctx, int iconRes, int tint,
                                         int bg, int border, String desc, Runnable onClick) {
        final ImageButton btn = new ImageButton(ctx);
        btn.setImageResource(iconRes);
        btn.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        final int pad = dp(isPhone ? 5f : 6f);
        btn.setPadding(pad, pad, pad, pad);
        btn.setContentDescription(desc);
        UiIcons.tint(btn, tint);
        btn.setBackground(StudioDrawables.card(ctx, bg, border, 8f, 0.7f));
        UiModels.attachPressScale(btn);
        btn.setOnClickListener(v -> onClick.run());
        return btn;
    }

    private LayoutParams makeRightIconLp(boolean withRightMargin) {
        final LayoutParams lp = new LayoutParams(
            dp(isPhone ? 28f : 30f), dp(isPhone ? 26f : 30f));
        if (withRightMargin) {
            lp.rightMargin = dp(4f);
        }
        return lp;
    }

    private View makeVertDivider(Context ctx) {
        final View v = new View(ctx);
        v.setBackgroundColor(0x26FFFFFF);
        final LayoutParams lp = new LayoutParams(Math.max(1, dp(0.8f)), dp(16f));
        lp.leftMargin = dp(isPhone ? 5f : 7f);
        lp.rightMargin = dp(isPhone ? 5f : 7f);
        v.setLayoutParams(lp);
        return v;
    }

    private void pollState() {
        if (nativeHandle == 0L) {
            return;
        }
        final String raw = NativeBridge.touchBarStateJson(nativeHandle);
        if (raw == null || raw.isEmpty()) {
            return;
        }
        final JSONObject parsed;
        try {
            parsed = new JSONObject(raw);
        } catch (Exception ignored) {
            return;
        }

        final long nowMs = System.currentTimeMillis();
        final long version = parsed.optLong("version", -1L);
        final long deviceNowUs = parsed.optLong("deviceNowUs", 0L);
        lastDeviceNowUs = deviceNowUs;

        if (version != lastWireVersion) {
            lastWireVersion = version;
            hostSupported = parsed.optBoolean("supported", false);

            final JSONObject sys = parsed.optJSONObject("system");
            if (sys != null) {
                final int vPct = sys.optInt("volumePct", 255);
                if (vPct <= 100 && !"volume".equals(sliderKind)) {
                    volumePct = vPct;
                }
                final int bPct = sys.optInt("brightnessPct", 255);
                if (bPct <= 100 && !"brightness".equals(sliderKind)) {
                    brightnessPct = bPct;
                }
                isMuted = (sys.optInt("stateFlags", 0) & 0x0001) != 0;
                cpuPct = sys.optInt("cpuPct", 0);
                memPct = sys.optInt("memPct", 0);
                batteryPct = sys.optInt("batteryPct", 255);
                final String ime = sys.optString("imeLabel", "");
                if (!ime.isEmpty()) {
                    imeLabel = ime;
                    UiModels.setTextIfChanged(imeBtn, imeLabel);
                }
                final long epochMs = sys.optLong("hostEpochMs", 0L);
                if (epochMs > 0L) {
                    final Calendar cal = Calendar.getInstance();
                    cal.setTimeInMillis(epochMs);
                    hostClockLabel = String.format(Locale.US, "%02d:%02d",
                        cal.get(Calendar.HOUR_OF_DAY), cal.get(Calendar.MINUTE));
                }

                foregroundAppId = sys.optString("appId", "").trim();
                foregroundAppName = sys.optString("appName", "").trim();
                if (foregroundAppName.isEmpty()) foregroundAppName = foregroundAppId;
                foregroundAppCategory = TouchBarCustomScenes.clampCategory(sys.optInt("appCategory", 0));

                if (!foregroundAppId.isEmpty()) {
                    final TouchBarCustomScenes.RecentAppUpdateResult recentRes =
                        TouchBarCustomScenes.recordRecentApp(
                            recentApps, isMacLayout ? "macos" : "windows",
                            foregroundAppId, foregroundAppName, foregroundAppCategory, nowMs);
                    if (recentRes.dirty) {
                        recentApps = recentRes.list;
                        if (callbacks != null) {
                            callbacks.onRecentAppsChanged(
                                TouchBarCustomScenes.serializeRecentApps(recentApps));
                        }
                    }
                }

                refreshRightControlsUi();
                refreshStatsViews();
            }

            final JSONObject media = parsed.optJSONObject("media");
            if (media != null) {
                final long mediaVer = media.optLong("version", parsed.optLong("mediaVersion", version));
                final long trackId = media.optLong("trackId", 0L);
                final boolean trackSwitched = (trackId != mediaTrackId);
                if (trackSwitched || mediaVer != lastMediaVersion) {
                    lastMediaVersion = mediaVer;
                    mediaPlaying = media.optInt("playbackState", 0) == 1;
                    mediaTrackId = trackId;
                    mediaTitle = media.optString("title", "");
                    mediaArtist = media.optString("artist", "");
                    mediaSource = media.optString("sourceApp", "");
                    mediaDurationMs = media.optLong("durationMs", 0L);
                    final double rawRate = media.optInt("playbackRateX1000", 1000) / 1000.0;
                    lastPlaybackRate = mediaPlaying ? (rawRate > 0.01 ? rawRate : 1.0) : 0.0;
                    if (trackSwitched) {
                        isScrubbingMedia = false;
                        pendingSeekUntilMs = 0L;
                        clearArtwork();
                    }
                    final boolean inSeekGrace = !trackSwitched && pendingSeekUntilMs > 0L
                        && nowMs < pendingSeekUntilMs;
                    if (!isScrubbingMedia && !inSeekGrace) {
                        final long posMs = media.optLong("positionMs", 0L);
                        lastAnchorPosMs = posMs;
                        final long rxUs = media.optLong("rxDeviceUs", 0L);
                        lastMediaRxDeviceUs = rxUs > 0L ? rxUs : deviceNowUs;
                        mediaPositionMs = posMs;
                    }
                    final boolean blockLyricsForExplicitApp =
                        customConfig.preferAppSceneOverLyrics && sceneMatcher.isCurrentExplicitAppMatch();
                    if (!modePinnedByUser && mediaPlaying && !mediaTitle.isEmpty() && !blockLyricsForExplicitApp) {
                        centerMode = CenterMode.LYRICS;
                    }
                }
            } else {
                lastMediaVersion = -1L;
                mediaPlaying = false;
                mediaTrackId = 0L;
                mediaTitle = "";
                mediaArtist = "";
                mediaSource = "";
                mediaDurationMs = 0L;
                mediaPositionMs = 0L;
                lastMediaRxDeviceUs = 0L;
                lastAnchorPosMs = 0L;
                lastPlaybackRate = 0.0;
                isScrubbingMedia = false;
                pendingSeekUntilMs = 0L;
            }

            final JSONObject lyric = parsed.optJSONObject("lyric");
            if (lyric != null && media != null && lyric.optLong("trackId", -1L) == mediaTrackId) {
                lyricText = lyric.optString("text", "");
                lyricSub = lyric.optString("sub", "");
                lyricNext = lyric.optString("next", "");
                lyricStartMs = lyric.optLong("startMs", 0L);
                lyricEndMs = lyric.optLong("endMs", 0L);
            } else {
                lyricText = "";
                lyricSub = "";
                lyricNext = "";
                lyricStartMs = 0L;
                lyricEndMs = 0L;
            }

            final JSONObject art = parsed.optJSONObject("art");
            if (art != null && media != null && art.optLong("trackId", -1L) == mediaTrackId) {
                final String dataUri = art.optString("dataUri", "");
                if (!dataUri.isEmpty()) {
                    final long artVer = art.optLong("version", parsed.optLong("artVersion", 0L));
                    decodeArtworkAsync(mediaTrackId, artVer, dataUri);
                    final int r = clampByte(art.optInt("r", 61));
                    final int g = clampByte(art.optInt("g", 130));
                    final int b = clampByte(art.optInt("b", 255));
                    accentPrimaryGlow = Color.argb(0x46, r, g, b);
                    accentSecondaryGlow = Color.argb(0x2C,
                        Math.min(255, b + 55), Math.min(255, r + 35), Math.min(255, g + 70));
                    accentSolidColor = Color.argb(0xFF,
                        Math.max(85, r), Math.max(85, g), Math.max(105, b));
                    applyPanelBackground();
                } else {
                    resetArtAccent();
                }
            } else {
                resetArtAccent();
            }

            final JSONObject spec = parsed.optJSONObject("spectrum");
            if (spec != null) {
                final long spVer = spec.optLong("version", parsed.optLong("spectrumVersion", version));
                if (spVer != lastSpectrumVersion) {
                    lastSpectrumVersion = spVer;
                    final boolean silent = spec.optBoolean("silent", true);
                    final JSONArray bands = spec.optJSONArray("bands");
                    if (silent || bands == null || bands.length() == 0) {
                        for (int i = 0; i < 12; i++) spectrumBars[i] = 8;
                    } else {
                        final int srcLen = bands.length();
                        for (int i = 0; i < 12; i++) {
                            final int srcIdx = Math.min(srcLen - 1, (i * srcLen) / 12);
                            spectrumBars[i] = Math.max(8, bands.optInt(srcIdx, 8));
                        }
                    }
                    if (capSpectrumView != null) capSpectrumView.updateBands(spectrumBars, mediaPlaying);
                    if (expSpectrumView != null) expSpectrumView.updateBands(spectrumBars, mediaPlaying);
                }
            }

            refreshCenterModeUi();
            refreshLyricsViews();
        }

        // Advance 350ms debounced scene matcher on every poll tick
        final TouchBarCustomScenes.MatcherStepResult step =
            sceneMatcher.update(customConfig, foregroundAppId, foregroundAppCategory, nowMs);
        if (step.switched) {
            releaseAllTouchBarModifiers();
            activeSceneId = step.activeSceneId;
            if (step.shouldSwitchAwayFromLyrics && centerMode == CenterMode.LYRICS && !modePinnedByUser) {
                centerMode = CenterMode.SCENE;
            }
            refreshCenterModeUi();
            notifyActiveSceneName();
        }

        if (mediaPlaying && !isScrubbingMedia && lastMediaRxDeviceUs > 0L && deviceNowUs > 0L) {
            final double rate = lastPlaybackRate > 0.01 ? lastPlaybackRate : 1.0;
            final double elapsedMs = Math.max(0.0, (deviceNowUs - lastMediaRxDeviceUs) / 1000.0) * rate;
            final long nextPos = Math.round(lastAnchorPosMs + elapsedMs);
            mediaPositionMs = mediaDurationMs > 0L ? Math.min(mediaDurationMs, nextPos) : nextPos;
            refreshProgressBars();
        }
    }

    private void resetArtAccent() {
        clearArtwork();
        if (accentPrimaryGlow != 0x383D82FF) {
            accentPrimaryGlow = 0x383D82FF;
            accentSecondaryGlow = 0x2E9B63FF;
            accentSolidColor = 0xFF4C82FF;
            applyPanelBackground();
        }
    }

    private void clearArtwork() {
        artDecodeSeq += 1;
        lastArtKey = "";
        artBitmap = null;
        applyArtworkToViews();
    }

    private void decodeArtworkAsync(long trackId, long artVer, String dataUri) {
        final String key = trackId + "-" + artVer + "-" + dataUri.length();
        if (key.equals(lastArtKey)) {
            return;
        }
        lastArtKey = key;
        final int seq = ++artDecodeSeq;
        final int markerIdx = dataUri.indexOf("base64,");
        if (markerIdx < 0) {
            return;
        }
        final String b64 = dataUri.substring(markerIdx + "base64,".length());
        if (b64.isEmpty()) {
            return;
        }
        artExecutor.execute(() -> {
            try {
                final byte[] bytes = Base64.decode(b64, Base64.DEFAULT);
                final Bitmap bmp = BitmapFactory.decodeByteArray(bytes, 0, bytes.length);
                if (bmp != null) {
                    handler.post(() -> {
                        if (seq == artDecodeSeq) {
                            artBitmap = bmp;
                            applyArtworkToViews();
                        } else {
                            bmp.recycle();
                        }
                    });
                }
            } catch (Throwable ignored) {
            }
        });
    }

    private void applyArtworkToViews() {
        if (capArtView != null) {
            if (artBitmap != null) {
                capArtView.setImageTintList(null);
                capArtView.setImageBitmap(artBitmap);
            } else {
                capArtView.setImageResource(R.drawable.ic_quiet_music);
                UiIcons.tint(capArtView, 0xFFE8F0FF);
            }
        }
        if (expArtView != null) {
            if (artBitmap != null) {
                expArtView.setImageTintList(null);
                expArtView.setImageBitmap(artBitmap);
            } else {
                expArtView.setImageResource(R.drawable.ic_quiet_music);
                UiIcons.tint(expArtView, 0xFFE8F0FF);
            }
        }
    }

    private void applyPanelBackground() {
        final GradientDrawable gd = new GradientDrawable(
            GradientDrawable.Orientation.LEFT_RIGHT,
            new int[] {
                blendOverDark(accentPrimaryGlow),
                blendOverDark(accentSecondaryGlow),
                blendOverDark(0x1800E5FF)
            });
        gd.setCornerRadius(dp(13f));
        gd.setStroke(Math.max(1, dp(0.85f)), 0x2CFFFFFF);
        setBackground(gd);
    }

    private static int blendOverDark(int fg) {
        final int baseR = 0x0D;
        final int baseG = 0x0F;
        final int baseB = 0x14;
        final float a = Color.alpha(fg) / 255f;
        final int r = Math.round(Color.red(fg) * a + baseR * (1f - a));
        final int g = Math.round(Color.green(fg) * a + baseG * (1f - a));
        final int b = Math.round(Color.blue(fg) * a + baseB * (1f - a));
        return Color.argb(0xFF, clampByte(r), clampByte(g), clampByte(b));
    }

    private static int clampByte(int v) {
        return Math.max(0, Math.min(255, v));
    }

    private void cycleCenterMode() {
        releaseAllTouchBarModifiers();
        modePinnedByUser = true;
        if (centerMode == CenterMode.LYRICS) {
            centerMode = CenterMode.SCENE;
        } else if (centerMode == CenterMode.SCENE) {
            centerMode = CenterMode.STATS;
        } else {
            centerMode = (mediaPlaying || !mediaTitle.isEmpty()) ? CenterMode.LYRICS : CenterMode.SCENE;
        }
        KeyboardLayout.triggerHaptic(getContext(), keyboardHaptics, false);
        refreshCenterModeUi();
    }

    private void refreshCenterModeUi() {
        final boolean isPinnedScene = centerMode == CenterMode.SCENE
            && !customConfig.pinnedSceneId.isEmpty()
            && customConfig.pinnedSceneId.equals(activeSceneId);
        final int dotCol = isPinnedScene ? 0xFFFFB020 : centerMode.dotColor;
        modePillDot.setBackground(StudioDrawables.circleDot(dotCol));
        final String pillText = centerMode == CenterMode.SCENE
            ? getCurrentSceneName()
            : centerMode.label;
        UiModels.setTextIfChanged(modePillLabel, pillText);
        modePillBtn.setBackground(StudioDrawables.card(
            getContext(), centerMode.bgTint, centerMode.borderTint, 8f, 0.7f));

        lyricsCapsuleRoot.setVisibility(centerMode == CenterMode.LYRICS ? VISIBLE : GONE);
        statsRow.setVisibility(centerMode == CenterMode.STATS ? VISIBLE : GONE);
        macroScroll.setVisibility(centerMode == CenterMode.SCENE ? VISIBLE : GONE);
        if (centerMode == CenterMode.SCENE) {
            rebuildSceneStripIfNeeded();
        }
    }

    @SuppressLint("ClickableViewAccessibility")
    private void rebuildSceneStripIfNeeded() {
        if (centerMode != CenterMode.SCENE) {
            return;
        }
        final TouchBarCustomScenes.TouchBarScene scene = resolveActiveScene();
        if (scene == null) return;
        final String renderKey = configRevision + "|" + scene.id + "|" + isMacLayout;
        if (renderKey.equals(lastRenderedSceneKey)) {
            refreshSceneSlotStatesInPlace();
            return;
        }
        lastRenderedSceneKey = renderKey;
        macroRow.removeAllViews();
        slotViewHolders.clear();

        final Context ctx = getContext();
        final List<TouchBarCustomScenes.TouchBarSlot> slots = scene.slots;
        for (int i = 0; i < slots.size(); i++) {
            final TouchBarCustomScenes.TouchBarSlot slot = slots.get(i);
            final boolean isModHold = TouchBarCustomScenes.ACTION_MODIFIER_HOLD.equals(slot.actionType);
            final int modUsage = isModHold
                ? TouchBarCustomScenes.resolveModifierForHost(slot, isMacLayout).hidUsage : 0;
            final int solid = TouchBarEditorModal.accentSolidColor(slot.accentColor);

            final LinearLayout btn = new LinearLayout(ctx);
            btn.setOrientation(HORIZONTAL);
            btn.setGravity(Gravity.CENTER_VERTICAL);
            btn.setPadding(dp(9f), 0, dp(9f), 0);

            View lockDot = null;
            if (isModHold) {
                lockDot = new View(ctx);
                lockDot.setBackground(StudioDrawables.circleDot(solid));
                final LayoutParams ldLp = new LayoutParams(dp(5f), dp(5f));
                ldLp.rightMargin = dp(4f);
                btn.addView(lockDot, ldLp);
            }

            ImageView iv = null;
            final int iconRes = TouchBarEditorModal.iconResForName(slot.icon);
            if (iconRes != 0) {
                iv = UiIcons.decorativeImage(ctx, iconRes, solid, 12f);
                final LayoutParams ivLp = new LayoutParams(dp(12f), dp(12f));
                ivLp.rightMargin = dp(4f);
                btn.addView(iv, ivLp);
            }

            final TextView lbl = new TextView(ctx);
            lbl.setText(slot.label);
            lbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11f);
            lbl.setTypeface(Typeface.DEFAULT_BOLD);
            lbl.setTextColor(0xFFF4F5F9);
            btn.addView(lbl);

            TextView hint = null;
            if (!isPhone) {
                hint = new TextView(ctx);
                hint.setText(TouchBarCustomScenes.formatSlotHint(slot, isMacLayout));
                hint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9.5f);
                hint.setTextColor(0x80FFFFFF);
                final LayoutParams hLp = new LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                hLp.leftMargin = dp(4f);
                btn.addView(hint, hLp);
            }

            UiModels.attachPressScale(btn);
            if (isModHold) {
                btn.setOnTouchListener((v, event) -> handleModifierHoldTouch(slot, event));
            } else {
                btn.setOnClickListener(v -> executeSlotAction(slot));
            }

            final LayoutParams bLp = new LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(isPhone ? 26f : 30f));
            if (i + 1 < slots.size()) {
                bLp.rightMargin = dp(5f);
            }
            macroRow.addView(btn, bLp);
            slotViewHolders.add(new SlotViewHolder(slot, btn, lockDot, iv, lbl, hint, isModHold, modUsage));
        }
        refreshSceneSlotStatesInPlace();
    }

    private void refreshSceneSlotStatesInPlace() {
        final Context ctx = getContext();
        for (int i = 0; i < slotViewHolders.size(); i++) {
            final SlotViewHolder h = slotViewHolders.get(i);
            final boolean isLocked = h.isModHold && lockedModifierHoldUsages.contains(h.modUsage);
            final boolean isHeld = h.isModHold && activeModifierHoldUsages.contains(h.modUsage);
            final boolean active = isLocked || isHeld;
            final int solid = TouchBarEditorModal.accentSolidColor(h.slot.accentColor);
            final int bg = TouchBarEditorModal.accentBgColor(h.slot.accentColor, active);
            final int border = active ? solid : TouchBarEditorModal.accentBorderColor(h.slot.accentColor);
            h.container.setBackground(StudioDrawables.card(ctx, bg, border, 8f, active ? 1.2f : 0.7f));
            if (h.lockDot != null) {
                h.lockDot.setVisibility(isLocked ? VISIBLE : GONE);
            }
            if (h.iconView != null) {
                UiIcons.tint(h.iconView, active ? 0xFFFFFFFF : solid);
            }
            h.labelView.setTextColor(active ? 0xFFFFFFFF : 0xFFF4F5F9);
            if (h.hintView != null) {
                h.hintView.setTextColor(active ? 0xD8FFFFFF : 0x80FFFFFF);
            }
        }
    }

    private void executeSlotAction(TouchBarCustomScenes.TouchBarSlot slot) {
        if (slot == null) return;
        if (callbacks != null) callbacks.onTouchBarActivity();

        if (TouchBarCustomScenes.ACTION_SHORTCUT.equals(slot.actionType)) {
            final TouchBarCustomScenes.ResolvedShortcut sc =
                TouchBarCustomScenes.resolveShortcutForHost(slot, isMacLayout);
            if (sc.hidUsage > 0) {
                sendHidTap(sc.hidUsage, sc.modMask, false);
            }
            return;
        }
        if (TouchBarCustomScenes.ACTION_SYSTEM.equals(slot.actionType)) {
            sendAction(slot.systemActionKind, 0, "");
            return;
        }
        if (TouchBarCustomScenes.ACTION_TEXT_SNIPPET.equals(slot.actionType)) {
            final String safeText = TouchBarCustomScenes.truncateUtf8Bytes(
                slot.textSnippet, TouchBarCustomScenes.MAX_TEXT_SNIPPET_UTF8_BYTES);
            if (safeText.isEmpty()) return;
            // Anti-echo guard MUST be notified before sending TB_ACTION_COPY_TEXT
            if (callbacks != null) {
                callbacks.onClipboardTextSent(safeText);
            }
            sendAction(TouchBarCustomScenes.TB_ACTION_COPY_TEXT, 0, safeText);
            if (slot.autoPaste) {
                final Runnable pasteTask = new Runnable() {
                    @Override
                    public void run() {
                        pendingAutoPasteTasks.remove(this);
                        if (!polling || nativeHandle == 0L) return;
                        final int mod = isMacLayout
                            ? KeyboardLayout.HID_MOD_META : KeyboardLayout.HID_MOD_CTRL;
                        sendHidTap(0x19, mod, false); // V
                    }
                };
                pendingAutoPasteTasks.add(pasteTask);
                handler.postDelayed(pasteTask, TouchBarCustomScenes.AUTO_PASTE_DELAY_MS);
            }
        }
    }

    private boolean handleModifierHoldTouch(TouchBarCustomScenes.TouchBarSlot slot, MotionEvent event) {
        final TouchBarCustomScenes.ResolvedModifier mod =
            TouchBarCustomScenes.resolveModifierForHost(slot, isMacLayout);
        final int usage = mod.hidUsage;
        final int action = event.getActionMasked();
        final long nowMs = System.currentTimeMillis();

        if (action == MotionEvent.ACTION_DOWN) {
            if (callbacks != null) callbacks.onTouchBarActivity();
            final boolean wasLocked = lockedModifierHoldUsages.contains(usage);
            modifierWasLockedOnDown.put(usage, wasLocked);
            modifierDownAtMs.put(usage, nowMs);
            if (!wasLocked) {
                activeModifierHoldUsages.add(usage);
                sendModifierKeyEvent(usage, true);
            }
            KeyboardLayout.triggerHaptic(getContext(), keyboardHaptics, false);
            refreshSceneSlotStatesInPlace();
            return true;
        } else if (action == MotionEvent.ACTION_UP) {
            final boolean wasLocked = Boolean.TRUE.equals(modifierWasLockedOnDown.remove(usage));
            final Long downAt = modifierDownAtMs.remove(usage);
            final long elapsed = downAt != null ? Math.max(0L, nowMs - downAt) : 0L;
            if (wasLocked) {
                lockedModifierHoldUsages.remove(usage);
                activeModifierHoldUsages.remove(usage);
                sendModifierKeyEvent(usage, false);
            } else if (elapsed < TouchBarCustomScenes.MODIFIER_LOCK_THRESHOLD_MS) {
                // Short tap (< 260ms): toggle into locked state (keep Down on host)
                lockedModifierHoldUsages.add(usage);
                activeModifierHoldUsages.remove(usage);
            } else {
                // Long hold (>= 260ms): release on lift
                activeModifierHoldUsages.remove(usage);
                sendModifierKeyEvent(usage, false);
            }
            refreshSceneSlotStatesInPlace();
            return true;
        } else if (action == MotionEvent.ACTION_CANCEL) {
            modifierWasLockedOnDown.remove(usage);
            modifierDownAtMs.remove(usage);
            if (activeModifierHoldUsages.remove(usage) && !lockedModifierHoldUsages.contains(usage)) {
                sendModifierKeyEvent(usage, false);
            }
            refreshSceneSlotStatesInPlace();
            return true;
        }
        return false;
    }

    int getHeldModifierMask() {
        int mask = 0;
        for (final Integer u : activeModifierHoldUsages) {
            if (u != null) mask |= TouchBarCustomScenes.modifierBitForUsage(u);
        }
        for (final Integer u : lockedModifierHoldUsages) {
            if (u != null) mask |= TouchBarCustomScenes.modifierBitForUsage(u);
        }
        return mask & (KeyboardLayout.HID_MOD_SHIFT | KeyboardLayout.HID_MOD_CTRL
            | KeyboardLayout.HID_MOD_ALT | KeyboardLayout.HID_MOD_META);
    }

    private int currentHeldModifierMask() {
        final int externalMask = callbacks != null ? callbacks.getExternalModifierMask() : 0;
        return (getHeldModifierMask() | externalMask) & (KeyboardLayout.HID_MOD_SHIFT
            | KeyboardLayout.HID_MOD_CTRL | KeyboardLayout.HID_MOD_ALT | KeyboardLayout.HID_MOD_META);
    }

    private void sendModifierKeyEvent(int hidUsage, boolean down) {
        if (nativeHandle == 0L) return;
        final int flags = (down ? KeyboardLayout.HID_FLAG_KEY_DOWN : 0) | currentHeldModifierMask();
        NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
            flags, 0f, 0f, 0f, 0f, hidUsage);
    }

    private void refreshRightControlsUi() {
        if (muteBtn != null) {
            muteBtn.setImageResource(isMuted ? R.drawable.ic_quiet_audio_off : R.drawable.ic_quiet_audio_low);
            UiIcons.tint(muteBtn, isMuted ? 0xFFFF6B81 : 0xFFD4E4FF);
            muteBtn.setBackground(StudioDrawables.card(
                getContext(),
                isMuted ? 0x3EFF4D6D : 0x1EFFFFFF,
                isMuted ? 0x78FF4D6D : 0x26FFFFFF,
                8f, 0.7f));
        }
        if (!"none".equals(sliderKind)) {
            fluidSliderView.configure("brightness".equals(sliderKind),
                "brightness".equals(sliderKind) ? brightnessPct : volumePct,
                isMuted, keyboardHaptics);
        }
    }

    private void refreshStatsViews() {
        final int dotCol = cpuPct >= 80 ? 0xFFFF6B7A : (cpuPct >= 50 ? 0xFFFFB833 : 0xFF4CE0FF);
        cpuDot.setBackground(StudioDrawables.circleDot(dotCol));
        UiModels.setTextIfChanged(cpuText, "CPU " + cpuPct + "%");
        UiModels.setTextIfChanged(ramText, "RAM " + memPct + "%");
        if (batteryPct <= 100) {
            batteryChip.setVisibility(VISIBLE);
            UiModels.setTextIfChanged(batteryText, "电量 " + batteryPct + "%");
        } else {
            batteryChip.setVisibility(GONE);
        }
        UiModels.setTextIfChanged(clockText, hostClockLabel);
    }

    private void refreshLyricsViews() {
        final String primary = displayLyricPrimary();
        final String secondary = displayLyricSecondary();
        final String capPrimary = (expandedDeck && !isPhone && !mediaTitle.isEmpty())
            ? (!mediaArtist.isEmpty() ? (mediaTitle + " · " + mediaArtist) : mediaTitle)
            : primary;
        String capSecondary = secondary;
        if (expandedDeck && !isPhone && !mediaTitle.isEmpty()) {
            if (!mediaSource.isEmpty() && mediaDurationMs > 0L) {
                capSecondary = mediaSource + " · " + formatMs(shownMediaPosMs()) + " / " + formatMs(mediaDurationMs);
            } else if (!mediaSource.isEmpty()) {
                capSecondary = mediaSource;
            }
        }

        UiModels.setTextIfChanged(capPrimaryView, capPrimary);
        capPrimaryView.setTextColor(copiedBanner ? 0xFF36CF8E : Color.WHITE);
        if (capSecondaryView != null) {
            UiModels.setTextIfChanged(capSecondaryView, capSecondary);
        }
        capPlayPauseBtn.setImageResource(mediaPlaying ? R.drawable.ic_quiet_pause : R.drawable.ic_quiet_play);
        capPlayPauseBtn.setBackground(StudioDrawables.card(
            getContext(),
            mediaPlaying ? 0x3A3D82FF : 0x22FFFFFF,
            mediaPlaying ? 0x666EA8FF : 0x24FFFFFF,
            6f, 0.6f));

        UiModels.setTextIfChanged(expLyricPrimaryView, primary);
        expLyricPrimaryView.setTextColor(copiedBanner ? 0xFF36CF8E : Color.WHITE);
        UiModels.setTextIfChanged(expLyricSecondaryView, secondary);
        expScrubRow.setVisibility((mediaDurationMs > 0L || mediaPlaying) ? VISIBLE : GONE);
        refreshProgressBars();
    }

    private void refreshProgressBars() {
        final float ratio = mediaDurationMs > 0L
            ? Math.max(0f, Math.min(1f, (float) shownMediaPosMs() / (float) mediaDurationMs))
            : (lyricEndMs > lyricStartMs && mediaPositionMs >= lyricStartMs
                ? Math.max(0f, Math.min(1f, (float) (mediaPositionMs - lyricStartMs) / (float) Math.max(1L, lyricEndMs - lyricStartMs)))
                : 0f);
        if (capProgressBar != null && lyricsCapsuleRoot != null) {
            final int totalW = lyricsCapsuleRoot.getWidth();
            if (totalW > 0) {
                final int targetW = (!mediaTitle.isEmpty() && ratio > 0f) ? Math.round(totalW * ratio) : 0;
                final FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) capProgressBar.getLayoutParams();
                if (lp.width != targetW) {
                    lp.width = targetW;
                    capProgressBar.setLayoutParams(lp);
                }
                capProgressBar.setBackgroundColor(accentSolidColor);
            }
        }
        if (expandedDeck && expScrubRow.getVisibility() == VISIBLE) {
            UiModels.setTextIfChanged(expPosText, formatMs(shownMediaPosMs()));
            expPosText.setTextColor(isScrubbingMedia ? Color.WHITE : 0x96FFFFFF);
            UiModels.setTextIfChanged(expDurText, mediaDurationMs > 0L ? formatMs(mediaDurationMs) : "--:--");
            expScrubView.updateProgress(ratio, accentSolidColor, isScrubbingMedia);
        }
    }

    private long shownMediaPosMs() {
        final long raw = isScrubbingMedia ? scrubPreviewMs : mediaPositionMs;
        if (mediaDurationMs > 0L) {
            return Math.max(0L, Math.min(mediaDurationMs, raw));
        }
        return Math.max(0L, raw);
    }

    private String displayLyricPrimary() {
        if (copiedBanner) return "已复制歌词到电脑剪贴板";
        if (!lyricText.isEmpty()) return lyricText;
        if (!mediaTitle.isEmpty()) {
            return !mediaArtist.isEmpty() ? (mediaTitle + " · " + mediaArtist) : mediaTitle;
        }
        return "等待电脑播放音乐…";
    }

    private String displayLyricSecondary() {
        if (!lyricSub.isEmpty()) return lyricSub;
        if (!lyricNext.isEmpty()) return "下一句：" + lyricNext;
        if (!mediaSource.isEmpty()) return mediaSource;
        return "支持汽水音乐 / 网易云 / QQ音乐 / Apple Music / Spotify";
    }

    private void copyLyricToHost() {
        final String text = !lyricText.isEmpty() ? lyricText : mediaTitle;
        if (text.isEmpty()) return;
        if (callbacks != null) {
            callbacks.onClipboardTextSent(text);
        }
        sendAction(KeyboardLayout.TB_ACTION_COPY_TEXT, 0, text);
        copiedBanner = true;
        refreshLyricsViews();
        handler.removeCallbacks(clearCopiedTask);
        handler.postDelayed(clearCopiedTask, 1200L);
    }

    private void openSlider(String kind) {
        sliderKind = kind;
        fluidSliderView.configure("brightness".equals(kind),
            "brightness".equals(kind) ? brightnessPct : volumePct,
            isMuted, keyboardHaptics);
        fluidSliderView.setVisibility(VISIBLE);
        fluidSliderView.startAnimation();
        KeyboardLayout.triggerHaptic(getContext(), keyboardHaptics, false);
    }

    private void closeSlider() {
        sliderKind = "none";
        fluidSliderView.stopAnimation();
        fluidSliderView.setVisibility(GONE);
    }

    private void applyFluidSliderValue(String kind, int pct) {
        final int clamped = Math.max(0, Math.min(100, pct));
        if ("volume".equals(kind)) {
            final int prev = volumePct;
            volumePct = clamped;
            if (hostSupported && nativeHandle != 0L) {
                NativeBridge.touchBarAction(nativeHandle, KeyboardLayout.TB_ACTION_SET_VOLUME, clamped, "");
            } else if (clamped != prev) {
                sendHidTap(clamped > prev ? 0xE9 : 0xEA, 0, true);
            }
        } else if ("brightness".equals(kind)) {
            final int prev = brightnessPct;
            brightnessPct = clamped;
            if (hostSupported && nativeHandle != 0L) {
                NativeBridge.touchBarAction(nativeHandle, KeyboardLayout.TB_ACTION_SET_BRIGHTNESS, clamped, "");
            } else if (clamped != prev) {
                sendHidTap(clamped > prev ? 0x6F : 0x70, 0, true);
            }
        }
    }

    private void sendAction(int kind, int param, String payload) {
        if (callbacks != null) callbacks.onTouchBarActivity();
        if (hostSupported && nativeHandle != 0L) {
            NativeBridge.touchBarAction(nativeHandle, kind, param, payload != null ? payload : "");
            KeyboardLayout.triggerHaptic(getContext(), keyboardHaptics, false);
            return;
        }
        if (kind == KeyboardLayout.TB_ACTION_TOGGLE_MUTE) sendHidTap(0xE2, 0, true);
        else if (kind == KeyboardLayout.TB_ACTION_SCREENSHOT) sendHidTap(0x20A, 0, true);
        else if (kind == KeyboardLayout.TB_ACTION_MEDIA_PLAY_PAUSE) sendHidTap(0xCD, 0, true);
        else if (kind == KeyboardLayout.TB_ACTION_MEDIA_NEXT) sendHidTap(0xB5, 0, true);
        else if (kind == KeyboardLayout.TB_ACTION_MEDIA_PREV) sendHidTap(0xB6, 0, true);
    }

    private void flushPendingMacroTap() {
        for (final Runnable task : pendingMacroTasks) {
            handler.removeCallbacks(task);
        }
        pendingMacroTasks.clear();
        if (nativeHandle == 0L) {
            heldMacroMainUsage = 0;
            heldMacroModBits.clear();
            heldMacroModUsages.clear();
            return;
        }
        final int persistedMask = currentHeldModifierMask();
        int activeMask = persistedMask;
        for (int b : heldMacroModBits) activeMask |= b;
        if (heldMacroMainUsage != 0) {
            NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0, activeMask,
                0f, 0f, 0f, 0f, heldMacroMainUsage);
            heldMacroMainUsage = 0;
        }
        for (int i = heldMacroModUsages.size() - 1; i >= 0; i--) {
            final int bit = heldMacroModBits.get(i);
            if ((persistedMask & bit) == 0) {
                activeMask &= ~bit;
                NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
                    activeMask | persistedMask, 0f, 0f, 0f, 0f, heldMacroModUsages.get(i));
            }
        }
        heldMacroModBits.clear();
        heldMacroModUsages.clear();
    }

    private void sendHidTap(int usage, int modMask, boolean consumerPage) {
        if (callbacks != null) callbacks.onTouchBarActivity();
        flushPendingMacroTap();
        if (nativeHandle == 0L) return;

        final int persistedModMask = currentHeldModifierMask();
        final List<Integer> modBits = new ArrayList<>();
        final List<Integer> modUsages = new ArrayList<>();
        if (!consumerPage && modMask != 0) {
            if ((modMask & KeyboardLayout.HID_MOD_CTRL) != 0 && (persistedModMask & KeyboardLayout.HID_MOD_CTRL) == 0) {
                modBits.add(KeyboardLayout.HID_MOD_CTRL); modUsages.add(0xE0);
            }
            if ((modMask & KeyboardLayout.HID_MOD_SHIFT) != 0 && (persistedModMask & KeyboardLayout.HID_MOD_SHIFT) == 0) {
                modBits.add(KeyboardLayout.HID_MOD_SHIFT); modUsages.add(0xE1);
            }
            if ((modMask & KeyboardLayout.HID_MOD_ALT) != 0 && (persistedModMask & KeyboardLayout.HID_MOD_ALT) == 0) {
                modBits.add(KeyboardLayout.HID_MOD_ALT); modUsages.add(0xE2);
            }
            if ((modMask & KeyboardLayout.HID_MOD_META) != 0 && (persistedModMask & KeyboardLayout.HID_MOD_META) == 0) {
                modBits.add(KeyboardLayout.HID_MOD_META); modUsages.add(0xE3);
            }
        }

        if (modUsages.isEmpty()) {
            final int baseFlags = (consumerPage ? KeyboardLayout.HID_FLAG_CONSUMER_PAGE : 0) | persistedModMask;
            NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
                baseFlags | KeyboardLayout.HID_FLAG_KEY_DOWN, 0f, 0f, 0f, 0f, usage);
            heldMacroMainUsage = consumerPage ? 0 : usage;
            final Runnable up = () -> {
                final int upFlags = (consumerPage ? KeyboardLayout.HID_FLAG_CONSUMER_PAGE : 0) | currentHeldModifierMask();
                NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
                    upFlags, 0f, 0f, 0f, 0f, usage);
                heldMacroMainUsage = 0;
            };
            pendingMacroTasks.add(up);
            handler.postDelayed(up, 28L);
            KeyboardLayout.triggerHaptic(getContext(), keyboardHaptics, true);
            return;
        }

        int fullMask = persistedModMask;
        for (int i = 0; i < modUsages.size(); i++) {
            fullMask |= modBits.get(i);
            NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
                fullMask | KeyboardLayout.HID_FLAG_KEY_DOWN, 0f, 0f, 0f, 0f, modUsages.get(i));
        }
        heldMacroModBits.addAll(modBits);
        heldMacroModUsages.addAll(modUsages);
        final int finalMask = fullMask;

        final Runnable keyDown = () -> {
            NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
                (finalMask | currentHeldModifierMask()) | KeyboardLayout.HID_FLAG_KEY_DOWN,
                0f, 0f, 0f, 0f, usage);
            heldMacroMainUsage = usage;
        };
        final Runnable keyUp = () -> {
            NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
                finalMask | currentHeldModifierMask(), 0f, 0f, 0f, 0f, usage);
            heldMacroMainUsage = 0;
        };
        final Runnable modUp = () -> {
            final int currentPersisted = currentHeldModifierMask();
            int releaseMask = finalMask | currentPersisted;
            for (int i = modUsages.size() - 1; i >= 0; i--) {
                final int bit = modBits.get(i);
                if ((currentPersisted & bit) == 0) {
                    releaseMask &= ~bit;
                    NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
                        releaseMask | currentPersisted, 0f, 0f, 0f, 0f, modUsages.get(i));
                }
            }
            heldMacroModBits.clear();
            heldMacroModUsages.clear();
            pendingMacroTasks.clear();
        };
        pendingMacroTasks.add(keyDown);
        pendingMacroTasks.add(keyUp);
        pendingMacroTasks.add(modUp);
        handler.postDelayed(keyDown, 22L);
        handler.postDelayed(keyUp, 58L);
        handler.postDelayed(modUp, 82L);
        KeyboardLayout.triggerHaptic(getContext(), keyboardHaptics, true);
    }

    private static String formatMs(long ms) {
        final long totalSec = Math.max(0L, ms / 1000L);
        final long m = totalSec / 60L;
        final long s = totalSec % 60L;
        return String.format(Locale.US, "%02d:%02d", m, s);
    }

    private int dp(float value) {
        return UiModels.dp(getContext(), value);
    }

    private final class MediaScrubView extends View {
        private final Paint trackPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint thumbPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF rect = new RectF();
        private float ratio;
        private int accent = 0xFF4C82FF;
        private boolean scrubbing;

        MediaScrubView(Context context) {
            super(context);
            trackPaint.setColor(0x24FFFFFF);
            thumbPaint.setColor(Color.WHITE);
        }

        void updateProgress(float ratio, int accent, boolean scrubbing) {
            this.ratio = Math.max(0f, Math.min(1f, ratio));
            this.accent = accent;
            this.scrubbing = scrubbing;
            invalidate();
        }

        @Override
        protected void onDraw(Canvas canvas) {
            final int w = getWidth();
            final int h = getHeight();
            if (w <= 4 || h <= 4) return;
            final float barH = dp(scrubbing ? 6f : 4f);
            final float top = (h - barH) * 0.5f;
            final float r = barH * 0.5f;
            rect.set(0f, top, w, top + barH);
            canvas.drawRoundRect(rect, r, r, trackPaint);

            final float fillW = w * ratio;
            if (fillW > 1f) {
                fillPaint.setShader(new LinearGradient(0f, 0f, w, 0f,
                    new int[] { 0xFF00E5FF, accent, 0xFFFF5CA8 },
                    new float[] { 0f, 0.55f, 1f }, Shader.TileMode.CLAMP));
                rect.set(0f, top, fillW, top + barH);
                canvas.drawRoundRect(rect, r, r, fillPaint);
            }
            if (mediaDurationMs > 0L) {
                final float thumbR = dp(scrubbing ? 6f : 4f);
                final float cx = Math.max(thumbR, Math.min(w - thumbR, fillW));
                canvas.drawCircle(cx, h * 0.5f, thumbR, thumbPaint);
            }
        }

        @SuppressLint("ClickableViewAccessibility")
        @Override
        public boolean onTouchEvent(MotionEvent event) {
            if (mediaDurationMs <= 0L || getWidth() <= 0) return false;
            final float r = Math.max(0f, Math.min(1f, event.getX() / getWidth()));
            final long targetMs = Math.round(r * mediaDurationMs);
            final int act = event.getActionMasked();
            if (act == MotionEvent.ACTION_DOWN) {
                isScrubbingMedia = true;
                scrubPreviewMs = targetMs;
                KeyboardLayout.triggerHaptic(getContext(), keyboardHaptics, false);
                refreshProgressBars();
                return true;
            } else if (act == MotionEvent.ACTION_MOVE && isScrubbingMedia) {
                scrubPreviewMs = targetMs;
                refreshProgressBars();
                return true;
            } else if (act == MotionEvent.ACTION_UP) {
                if (isScrubbingMedia) {
                    isScrubbingMedia = false;
                    mediaPositionMs = targetMs;
                    lastAnchorPosMs = targetMs;
                    pendingSeekUntilMs = System.currentTimeMillis() + 800L;
                    if (lastDeviceNowUs > 0L) {
                        lastMediaRxDeviceUs = lastDeviceNowUs;
                    }
                    sendAction(KeyboardLayout.TB_ACTION_MEDIA_SEEK_MS, (int) targetMs, "");
                    refreshProgressBars();
                }
                return true;
            } else if (act == MotionEvent.ACTION_CANCEL) {
                isScrubbingMedia = false;
                refreshProgressBars();
                return true;
            }
            return false;
        }
    }

    private final class SpectrumCanvasView extends View {
        private final float barWidthDp;
        private final float barGapDp;
        private final Paint barPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF barRect = new RectF();
        private final float[] displayLevels = { 10, 12, 16, 20, 24, 20, 16, 14, 12, 10, 9, 8 };
        private final int[] targetBands = { 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8 };
        private boolean playing;
        private boolean running;
        private float phase;

        private final Runnable tick = new Runnable() {
            @Override
            public void run() {
                if (!running) return;
                phase += 0.24f;
                float maxDelta = 0f;
                for (int i = 0; i < 12; i++) {
                    float target = 8f;
                    if (playing) {
                        final float breath = (float) Math.sin(phase * (1.2 + i * 0.14) + i * 0.65) * 6f;
                        target = Math.max(12f, Math.min(255f, targetBands[i] + breath));
                    }
                    final float cur = displayLevels[i];
                    final float rate = target > cur ? 0.56f : 0.28f;
                    final float next = cur + (target - cur) * rate;
                    displayLevels[i] = next;
                    maxDelta = Math.max(maxDelta, Math.abs(target - next));
                }
                invalidate();
                if (!playing && maxDelta < 0.6f) {
                    stopLoop();
                } else {
                    postDelayed(this, 33L);
                }
            }
        };

        SpectrumCanvasView(Context context, float barWidthDp, float barGapDp) {
            super(context);
            this.barWidthDp = barWidthDp;
            this.barGapDp = barGapDp;
        }

        void updateBands(int[] bands, boolean playing) {
            this.playing = playing;
            System.arraycopy(bands, 0, targetBands, 0, Math.min(12, bands.length));
            if (!UiModels.areAnimationsEnabled(getContext())) {
                stopLoop();
                for (int i = 0; i < 12; i++) {
                    displayLevels[i] = playing ? Math.max(10f, targetBands[i]) : 8f;
                }
                invalidate();
                return;
            }
            if (!running) {
                running = true;
                removeCallbacks(tick);
                postDelayed(tick, 33L);
            }
        }

        void stopLoop() {
            running = false;
            removeCallbacks(tick);
        }

        @Override
        protected void onDetachedFromWindow() {
            stopLoop();
            super.onDetachedFromWindow();
        }

        @Override
        protected void onDraw(Canvas canvas) {
            final int w = getWidth();
            final int h = getHeight();
            if (w <= 2 || h <= 2) return;
            final float bw = dp(barWidthDp);
            final float gap = dp(barGapDp);
            final float totalW = 12 * bw + 11 * gap;
            final float startX = Math.max(0f, (w - totalW) * 0.5f);
            final float r = bw * 0.5f;
            for (int i = 0; i < 12; i++) {
                final float lvl = Math.max(8f, Math.min(255f, displayLevels[i]));
                final float barH = Math.max(dp(3f), (lvl / 255f) * (h - dp(2f)));
                final float x = startX + i * (bw + gap);
                final float y = h - barH;
                final int color = SPECTRUM_PALETTE[i % SPECTRUM_PALETTE.length];
                barPaint.setShader(new LinearGradient(x, y, x, h,
                    new int[] { Color.WHITE, color, color },
                    new float[] { 0f, 0.28f, 1f }, Shader.TileMode.CLAMP));
                barRect.set(x, y, x + bw, h);
                canvas.drawRoundRect(barRect, r, r, barPaint);
            }
        }
    }
}
