package dev.deskmate.client;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.text.TextUtils;
import android.transition.ChangeBounds;
import android.transition.Transition;
import android.transition.TransitionManager;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * Pure Drawing Tablet mode (WorkMode::DrawingTablet = 4) mirroring HarmonyOS
 * DrawingTabletView.ets 1:1:
 * - OLED #07090D dark canvas backdrop + active mapping surface (#0D1017 / warm amber #14100A)
 * - Critically damped spring interpolation on active-area bounds (等比 / 铺满 & rail collapse)
 * - Zero-latency custom Canvas dual-ring stylus hover/contact reticle
 * - Multi-profile collapsible 88dp left/right ExpressKeys rail with 10dp scroll slop & repeat-on-hold
 * - Anchored quick profile popover + ExpressKeysEditorModal
 */
final class DrawingTabletView extends FrameLayout {
    interface Callbacks {
        void onReturnHome();
        void onSwitchToDisplay();
        void onConfigChanged(String configJson);
        void onPressureCurveConfigChanged(String configJson);
        void onForceProportionsChanged(boolean forceProportions);
        void onExpressKeysOnRightChanged(boolean expressKeysOnRight);
        void onExpressKeysCollapsedChanged(boolean expressKeysCollapsed);
        void onCanvasGesturesEnabledChanged(boolean enabled);
    }

    private static final float EXPRESS_KEY_SCROLL_SLOP_DP = 10f;
    private static final int COLOR_BG_OLED = 0xFF07090D;

    private StudioDrawables.Palette themePalette() {
        return StudioDrawables.palette(getContext());
    }

    private volatile long nativeHandle;
    private final Callbacks callbacks;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final PenInputRouter penRouter = new PenInputRouter();

    private String hostName = "电脑主机";
    private String hostOs = "desktop";
    private String handshakeHostOs = "unknown";
    private int targetWidthPx;
    private int targetHeightPx;

    private boolean forceProportions = true;
    private boolean expressKeysOnRight;
    private boolean expressKeysCollapsed;
    private boolean canvasGesturesEnabled = true;
    private float trackpadSpeed = UiModels.DEFAULT_TRACKPAD_SPEED;
    private float trackpadScrollSpeed = UiModels.DEFAULT_TRACKPAD_SCROLL_SPEED;
    private TabletExpressKeys.Config expressKeysConfig = TabletExpressKeys.createDefaultConfig();
    private PressureCurve.Config pressureCurveConfig = PressureCurve.createDefaultConfig();
    private final CanvasGestureRecognizer gestureRecognizer = new CanvasGestureRecognizer();

    private boolean softwareEraser;
    private boolean editMode;
    private boolean profilePopoverOpen;
    private boolean editorOpen;
    private boolean pressureModalOpen;
    private boolean isDisposed;
    private long workspaceTransitionUntilMs;

    private int padLeftPx;
    private int padRightPx;
    private int padTopPx;
    private int padBottomPx;

    private final Set<String> activeHoldKeyIds = new HashSet<>();
    private final Set<String> activeSecondaryPenIds = new HashSet<>();
    private final Map<String, Integer> heldSlotUsageMap = new HashMap<>();
    private int heldModMask;

    private final Set<String> activeTapSlotIds = new HashSet<>();
    private final Map<String, ExpressTouchSession> expressTouchSessions = new HashMap<>();

    private static final class ExpressTouchSession {
        final String slotId;
        float startRawX;
        float startRawY;
        boolean moved;
        boolean didRepeat;
        boolean pressed;
        boolean repeatActive;
        boolean repeatPulseOn;
        Runnable repeatInitialTask;
        Runnable repeatIntervalTask;

        ExpressTouchSession(String slotId, float startRawX, float startRawY) {
            this.slotId = slotId;
            this.startRawX = startRawX;
            this.startRawY = startRawY;
            this.pressed = true;
        }
    }

    private final LinearLayout mainColumn;
    private final LinearLayout toolbarRow;
    private final LinearLayout workspaceRow;
    private final LinearLayout sidebarContainer;
    private final TabletCanvasView canvasView;
    private final FrameLayout popoverHost;
    private final ExpressKeysEditorModal editorModal;
    private final PressureCurveModal pressureCurveModal;
    private final LinearLayout gestureToastPill;
    private final TextView gestureToastTextView;
    private Runnable gestureToastHideTask;

    // Toolbar views updated dynamically
    private View statusDotView;
    private TextView hostNameView;
    private TextView targetResView;
    private TextView propOnBtn;
    private TextView propOffBtn;
    private LinearLayout pressureBtnView;
    private View pressureDotView;
    private TextView pressureLabelView;
    private LinearLayout gestureBtnView;
    private View gestureDotView;
    private TextView gestureLabelView;
    private TextView sideToggleBtn;
    private TextView collapseToggleBtn;

    private final CanvasGestureRecognizer.Listener gestureListener =
        new CanvasGestureRecognizer.Listener() {
            @Override
            public void onTriggerShortcut(CanvasGestureRecognizer.ShortcutSpec spec) {
                sendShortcutSpec(spec);
                showGestureToast(spec.toastText);
            }

            @Override
            public void onTrackpadFrame(List<CanvasGestureRecognizer.TrackpadOutputEvent> events) {
                sendTrackpadGestureEvents(events);
            }

            @Override
            public void onTrackpadCancel() {
                if (!isDisposed && nativeHandle != 0L) {
                    NativeBridge.sendInput(
                        nativeHandle, KeyboardLayout.TP_KIND_CANCEL, 0,
                        KeyboardLayout.TP_FLAG_SURFACE, 0f, 0f, 0f, 0f, 0);
                }
            }

            @Override
            public void onDisplayTouchFrame(boolean cancel, List<CanvasGestureRecognizer.DisplayOutputPoint> points) {
            }
        };

    // Sidebar views & live slot visual references (updated in-place without rebuilding View tree on touch)
    private TextView profileBtnLabel;
    private ImageView profileBtnChevron;
    private LinearLayout profileBtnView;
    private FrameLayout sidebarKeysHost;
    private int sidebarKeysHeightPx;
    private TextView editModeBtn;
    private final Map<String, SlotVisualRefs> slotVisualMap = new HashMap<>();

    private static final class SlotVisualRefs {
        final FrameLayout container;
        final TextView labelView;
        final ImageView editGlyph;
        final TextView subLabelView;
        final View repeatDotView;

        SlotVisualRefs(FrameLayout container, TextView labelView, ImageView editGlyph,
                       TextView subLabelView, View repeatDotView) {
            this.container = container;
            this.labelView = labelView;
            this.editGlyph = editGlyph;
            this.subLabelView = subLabelView;
            this.repeatDotView = repeatDotView;
        }
    }

    DrawingTabletView(Context context, long nativeHandle, Callbacks callbacks) {
        super(context);
        this.nativeHandle = nativeHandle;
        this.callbacks = callbacks;
        this.padLeftPx = dp(12f);
        this.padRightPx = dp(12f);
        this.padTopPx = dp(10f);
        this.padBottomPx = dp(10f);

        setBackgroundColor(COLOR_BG_OLED);
        setClickable(true);
        setFocusable(true);

        mainColumn = new LinearLayout(context);
        mainColumn.setOrientation(LinearLayout.VERTICAL);
        mainColumn.setPadding(padLeftPx, padTopPx, padRightPx, padBottomPx);
        mainColumn.setBackgroundColor(COLOR_BG_OLED);

        toolbarRow = buildToolbar(context);
        mainColumn.addView(toolbarRow, UiModels.bottomMarginLp(context, 8f));

        workspaceRow = new LinearLayout(context);
        workspaceRow.setOrientation(LinearLayout.HORIZONTAL);
        workspaceRow.setClipChildren(false);

        sidebarContainer = buildSidebarShell(context);
        canvasView = new TabletCanvasView(context, COLOR_BG_OLED, new TabletCanvasView.Host() {
            @Override public boolean disposed() { return isDisposed; }
            @Override public boolean transitioning() { return isWorkspaceTransitioning(); }
            @Override public boolean editing() { return editMode; }
            @Override public boolean erasing() { return softwareEraser; }
            @Override public boolean proportional() { return forceProportions; }
            @Override public String aspectRatio() { return aspectRatioText(); }

            @Override public PenRoutingLogic.SurfaceRect activeRect(float w, float h, float inset) {
                final int effW = targetWidthPx > 0 ? targetWidthPx : 16;
                final int effH = targetHeightPx > 0 ? targetHeightPx : 10;
                return PenRoutingLogic.computeTabletActiveRect(
                    w, h, effW, effH, forceProportions, inset);
            }

            @Override public boolean onTouch(MotionEvent event) { return handleCanvasTouch(event); }
            @Override public boolean onHover(MotionEvent event) { return handleCanvasHover(event); }
        });

        mainColumn.addView(workspaceRow, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        addView(mainColumn, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        popoverHost = new FrameLayout(context);
        popoverHost.setVisibility(View.GONE);
        addView(popoverHost, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        gestureToastPill = new LinearLayout(context);
        gestureToastPill.setOrientation(LinearLayout.HORIZONTAL);
        gestureToastPill.setGravity(Gravity.CENTER_VERTICAL);
        gestureToastPill.setPadding(dp(13f), dp(8f), dp(14f), dp(8f));
        gestureToastPill.setBackground(StudioDrawables.card(
            context, 0xE6161C28, 0x2EFFFFFF, 14f, 0.8f));
        gestureToastPill.setElevation(dp(6f));
        gestureToastPill.setClickable(false);
        gestureToastPill.setFocusable(false);
        final View toastDot = new View(context);
        toastDot.setBackground(StudioDrawables.circleDot(themePalette().accent));
        final LinearLayout.LayoutParams tDotLp = new LinearLayout.LayoutParams(dp(6f), dp(6f));
        tDotLp.rightMargin = dp(7f);
        gestureToastPill.addView(toastDot, tDotLp);
        gestureToastTextView = new TextView(context);
        gestureToastTextView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        gestureToastTextView.setTypeface(Typeface.DEFAULT_BOLD);
        gestureToastTextView.setTextColor(0xFFF3F6FB);
        gestureToastTextView.setMaxLines(1);
        gestureToastPill.addView(gestureToastTextView);
        gestureToastPill.setVisibility(View.GONE);
        final FrameLayout.LayoutParams toastLp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        toastLp.gravity = Gravity.TOP | Gravity.CENTER_HORIZONTAL;
        toastLp.topMargin = padTopPx + dp(48f);
        addView(gestureToastPill, toastLp);

        editorModal = new ExpressKeysEditorModal(context, new ExpressKeysEditorModal.Callbacks() {
            @Override
            public void onChangeConfig(TabletExpressKeys.Config next) {
                applyExpressKeysConfig(next);
            }

            @Override
            public void onClose() {
                closeEditor();
            }
        });
        editorModal.setVisibility(View.GONE);
        addView(editorModal, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        pressureCurveModal = new PressureCurveModal(context, new PressureCurveModal.Callbacks() {
            @Override
            public void onChangeConfig(PressureCurve.Config next) {
                applyPressureCurveConfig(next);
            }

            @Override
            public void onClose() {
                closePressureModal();
            }
        });
        pressureCurveModal.setVisibility(View.GONE);
        addView(pressureCurveModal, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        layoutWorkspaceChildren(false);
        rebuildSidebarSlots();
        syncToolbarVisuals();
    }

    void loadPreferences(String configJson, String pressureCurveJson, boolean proportions,
                         boolean onRight, boolean collapsed, boolean gesturesEnabled,
                         float trackpadSpeed, float trackpadScrollSpeed) {
        if (isDisposed) return;
        this.expressKeysConfig = TabletExpressKeys.parseConfigJson(configJson);
        this.pressureCurveConfig = PressureCurve.parseConfigJson(pressureCurveJson);
        this.penRouter.setPressureCurveConfig(this.pressureCurveConfig);
        this.forceProportions = proportions;
        this.expressKeysOnRight = onRight;
        this.expressKeysCollapsed = collapsed;
        this.canvasGesturesEnabled = gesturesEnabled;
        this.trackpadSpeed = UiModels.normalizeTrackpadSpeed(trackpadSpeed);
        this.trackpadScrollSpeed = UiModels.normalizeTrackpadScrollSpeed(trackpadScrollSpeed);
        syncCanvasGestureConfig();
        layoutWorkspaceChildren(false);
        rebuildSidebarSlots();
        syncToolbarVisuals();
        canvasView.syncTargetRect(false);
    }

    void setCanvasGesturesEnabled(boolean enabled) {
        if (isDisposed) return;
        this.canvasGesturesEnabled = enabled;
        syncCanvasGestureConfig();
        syncToolbarVisuals();
    }

    void setTrackpadTuning(float speed, float scrollSpeed) {
        if (isDisposed) return;
        this.trackpadSpeed = UiModels.normalizeTrackpadSpeed(speed);
        this.trackpadScrollSpeed = UiModels.normalizeTrackpadScrollSpeed(scrollSpeed);
    }

    private void syncCanvasGestureConfig() {
        gestureRecognizer.setConfig(
            canvasGesturesEnabled,
            CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW,
            isMacHost());
        if (!canvasGesturesEnabled && !gestureRecognizer.isIdle()) {
            gestureRecognizer.reset(true, gestureListener);
        }
    }

    private void showGestureToast(String text) {
        if (isDisposed || text == null || text.isEmpty()) return;
        if (gestureToastHideTask != null) {
            handler.removeCallbacks(gestureToastHideTask);
            gestureToastHideTask = null;
        }
        UiModels.setTextIfChanged(gestureToastTextView, text);
        final FrameLayout.LayoutParams toastLp =
            (FrameLayout.LayoutParams) gestureToastPill.getLayoutParams();
        final int targetTop = padTopPx + dp(48f);
        if (toastLp != null && toastLp.topMargin != targetTop) {
            toastLp.topMargin = targetTop;
            gestureToastPill.setLayoutParams(toastLp);
        }
        gestureToastPill.animate().cancel();
        gestureToastPill.setVisibility(View.VISIBLE);
        if (UiModels.areAnimationsEnabled(getContext())) {
            gestureToastPill.setAlpha(0f);
            gestureToastPill.setTranslationY(-dp(4f));
            gestureToastPill.animate()
                .alpha(1f)
                .translationY(0f)
                .setDuration(180L)
                .setInterpolator(UiModels.UI_SPRING_INTERPOLATOR)
                .start();
        } else {
            gestureToastPill.setAlpha(1f);
            gestureToastPill.setTranslationY(0f);
        }
        gestureToastHideTask = () -> {
            gestureToastHideTask = null;
            if (isDisposed) return;
            if (UiModels.areAnimationsEnabled(getContext())) {
                gestureToastPill.animate()
                    .alpha(0f)
                    .translationY(-dp(3f))
                    .setDuration(180L)
                    .withEndAction(() -> gestureToastPill.setVisibility(View.GONE))
                    .start();
            } else {
                gestureToastPill.setVisibility(View.GONE);
            }
        };
        handler.postDelayed(gestureToastHideTask, 820L);
    }

    void setPressureCurveConfig(PressureCurve.Config cfg) {
        if (isDisposed) return;
        this.pressureCurveConfig = PressureCurve.cloneConfig(cfg);
        this.penRouter.setPressureCurveConfig(this.pressureCurveConfig);
        syncToolbarVisuals();
    }

    void updateState(String hostName, String hostOs, String handshakeHostOs,
                     int targetWidthPx, int targetHeightPx) {
        if (isDisposed) return;
        this.hostName = (hostName != null && !hostName.isEmpty()) ? hostName : "电脑主机";
        this.hostOs = (hostOs != null && !hostOs.isEmpty()) ? hostOs : "desktop";
        this.handshakeHostOs = (handshakeHostOs != null && !handshakeHostOs.isEmpty())
            ? handshakeHostOs : "unknown";
        final boolean dimsChanged =
            this.targetWidthPx != targetWidthPx || this.targetHeightPx != targetHeightPx;
        this.targetWidthPx = targetWidthPx;
        this.targetHeightPx = targetHeightPx;

        syncToolbarVisuals();
        syncCanvasGestureConfig();
        if (dimsChanged) {
            canvasView.syncTargetRect(true);
        }
        refreshAllSlotVisuals();
    }

    void applySafeInsets(int leftPx, int topPx, int rightPx, int bottomPx) {
        if (isDisposed) return;
        if (this.padLeftPx == leftPx && this.padTopPx == topPx
                && this.padRightPx == rightPx && this.padBottomPx == bottomPx) {
            return;
        }
        this.padLeftPx = leftPx;
        this.padTopPx = topPx;
        this.padRightPx = rightPx;
        this.padBottomPx = bottomPx;
        mainColumn.setPadding(leftPx, topPx, rightPx, bottomPx);
        final FrameLayout.LayoutParams toastLp =
            (FrameLayout.LayoutParams) gestureToastPill.getLayoutParams();
        if (toastLp != null) {
            toastLp.topMargin = topPx + dp(48f);
            gestureToastPill.setLayoutParams(toastLp);
        }
        if (profilePopoverOpen) {
            rebuildProfilePopover();
        }
    }

    void onActivated() {
        if (isDisposed) return;
        syncToolbarVisuals();
        canvasView.syncTargetRect(false);
        refreshAllSlotVisuals();
    }

    void onDeactivated() {
        if (isDisposed) return;
        closeProfilePopover();
        if (editorOpen) {
            editorModal.closeModal();
        }
        if (pressureModalOpen) {
            pressureCurveModal.closeModal();
        }
        releaseAllInputs();
        canvasView.clearPenFeedback();
    }

    void dispose() {
        if (isDisposed) return;
        releaseAllInputs();
        closeProfilePopover();
        if (editorOpen) {
            editorOpen = false;
            editorModal.setVisibility(View.GONE);
        }
        if (pressureModalOpen) {
            pressureModalOpen = false;
            pressureCurveModal.setVisibility(View.GONE);
        }
        workspaceTransitionUntilMs = 0L;
        isDisposed = true;
        nativeHandle = 0L;
        handler.removeCallbacksAndMessages(null);
        canvasView.dispose();
        editorModal.dispose();
        pressureCurveModal.dispose();
    }

    @Override
    public void onWindowFocusChanged(boolean hasWindowFocus) {
        super.onWindowFocusChanged(hasWindowFocus);
        if (!hasWindowFocus && !isDisposed) {
            releaseAllInputs();
            canvasView.clearPenFeedback();
        }
    }

    @Override
    protected void onDetachedFromWindow() {
        if (!isDisposed) {
            releaseAllInputs();
            canvasView.dispose();
            canvasView.clearPenFeedback();
            editorModal.dispose();
            pressureCurveModal.dispose();
        }
        super.onDetachedFromWindow();
    }

    boolean handleBackPressed() {
        if (pressureModalOpen) {
            pressureCurveModal.closeModal();
            return true;
        }
        if (editorOpen) {
            editorModal.closeModal();
            return true;
        }
        if (profilePopoverOpen) {
            closeProfilePopover();
            return true;
        }
        return false;
    }

    private boolean isMacHost() {
        if ("macos".equals(handshakeHostOs)) {
            return true;
        }
        if ("windows".equals(handshakeHostOs)) {
            return false;
        }
        return "macos".equals(hostOs);
    }

    private TabletExpressKeys.Profile activeProfile() {
        return TabletExpressKeys.getActiveProfile(expressKeysConfig);
    }

    private void applyExpressKeysConfig(TabletExpressKeys.Config next) {
        this.expressKeysConfig = next;
        final String serialized = TabletExpressKeys.serializeConfig(next);
        if (callbacks != null) {
            callbacks.onConfigChanged(serialized);
        }
        rebuildSidebarSlots();
        if (profilePopoverOpen) {
            rebuildProfilePopover();
        }
    }

    private void selectProfileById(String profileId) {
        closeProfilePopover();
        if (profileId.equals(expressKeysConfig.activeProfileId)) {
            return;
        }
        releaseTransientExpressInputs();
        final TabletExpressKeys.Config next = TabletExpressKeys.cloneConfig(expressKeysConfig);
        next.activeProfileId = profileId;
        applyExpressKeysConfig(next);
    }

    private void openEditor(int slotIndex, String initialAction) {
        if (isDisposed || nativeHandle == 0L) return;
        releaseTransientExpressInputs();
        gestureRecognizer.reset(true, gestureListener);
        penRouter.cancelIfActive(nativeHandle, true, canvasView::onPenFeedback);
        closeProfilePopover();
        editMode = false;
        syncSidebarHeaderFooterVisuals();
        refreshAllSlotVisuals();
        canvasView.invalidate();

        editorOpen = true;
        editorModal.setVisibility(View.VISIBLE);
        editorModal.open(expressKeysConfig, isMacHost(), slotIndex, initialAction);
    }

    private void closeEditor() {
        editorOpen = false;
        editorModal.setVisibility(View.GONE);
        rebuildSidebarSlots();
        syncToolbarVisuals();
    }

    private void applyPressureCurveConfig(PressureCurve.Config next) {
        this.pressureCurveConfig = PressureCurve.cloneConfig(next);
        this.penRouter.setPressureCurveConfig(this.pressureCurveConfig);
        syncToolbarVisuals();
        if (callbacks != null) {
            callbacks.onPressureCurveConfigChanged(PressureCurve.serializeConfig(this.pressureCurveConfig));
        }
    }

    private void openPressureModal() {
        if (isDisposed || nativeHandle == 0L) return;
        releaseTransientExpressInputs();
        gestureRecognizer.reset(true, gestureListener);
        penRouter.cancelIfActive(nativeHandle, true, canvasView::onPenFeedback);
        canvasView.clearPenFeedback();
        closeProfilePopover();
        editMode = false;
        syncSidebarHeaderFooterVisuals();
        refreshAllSlotVisuals();
        canvasView.invalidate();

        pressureModalOpen = true;
        pressureCurveModal.open(pressureCurveConfig);
    }

    private void closePressureModal() {
        pressureModalOpen = false;
        pressureCurveModal.setVisibility(View.GONE);
        syncToolbarVisuals();
    }

    private void closeProfilePopover() {
        if (!profilePopoverOpen) return;
        profilePopoverOpen = false;
        popoverHost.setVisibility(View.GONE);
        popoverHost.removeAllViews();
        syncSidebarHeaderFooterVisuals();
    }

    private void toggleProfilePopover() {
        if (isDisposed || nativeHandle == 0L) return;
        releaseTransientExpressInputs();
        gestureRecognizer.reset(true, gestureListener);
        penRouter.cancelIfActive(nativeHandle, true, canvasView::onPenFeedback);
        if (profilePopoverOpen) {
            closeProfilePopover();
        } else {
            profilePopoverOpen = true;
            syncSidebarHeaderFooterVisuals();
            rebuildProfilePopover();
        }
    }

    private boolean isWorkspaceTransitioning() {
        return workspaceTransitionUntilMs > 0L
            && SystemClock.uptimeMillis() < workspaceTransitionUntilMs;
    }

    private void layoutWorkspaceChildren(boolean animate) {
        workspaceTransitionUntilMs = 0L;
        if (animate && UiModels.areAnimationsEnabled(getContext())) {
            final ChangeBounds changeBounds = new ChangeBounds();
            changeBounds.setDuration(320L);
            changeBounds.setInterpolator(UiModels.UI_SPRING_INTERPOLATOR);
            changeBounds.addListener(new Transition.TransitionListener() {
                @Override public void onTransitionStart(Transition transition) {}
                @Override public void onTransitionEnd(Transition transition) {
                    workspaceTransitionUntilMs = 0L;
                    if (!isDisposed) {
                        canvasView.syncTargetRect(false);
                    }
                }
                @Override public void onTransitionCancel(Transition transition) {
                    workspaceTransitionUntilMs = 0L;
                }
                @Override public void onTransitionPause(Transition transition) {}
                @Override public void onTransitionResume(Transition transition) {}
            });
            workspaceTransitionUntilMs = SystemClock.uptimeMillis() + 350L;
            TransitionManager.beginDelayedTransition(workspaceRow, changeBounds);
        }
        workspaceRow.removeAllViews();
        final LinearLayout.LayoutParams canvasLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
        final LinearLayout.LayoutParams railLp = new LinearLayout.LayoutParams(
            dp(88f), ViewGroup.LayoutParams.MATCH_PARENT);

        if (!expressKeysCollapsed && !expressKeysOnRight) {
            railLp.rightMargin = dp(10f);
            workspaceRow.addView(sidebarContainer, railLp);
            sidebarContainer.setVisibility(View.VISIBLE);
        }
        workspaceRow.addView(canvasView, canvasLp);
        if (!expressKeysCollapsed && expressKeysOnRight) {
            railLp.leftMargin = dp(10f);
            workspaceRow.addView(sidebarContainer, railLp);
            sidebarContainer.setVisibility(View.VISIBLE);
        }
        if (expressKeysCollapsed) {
            sidebarContainer.setVisibility(View.GONE);
        }
    }

    // -------------------------------------------------------------------------
    // HID ExpressKeys Dispatch & Lifecycle Safety
    // -------------------------------------------------------------------------

    private void clearSlotRepeatTimers(ExpressTouchSession session) {
        if (session == null) {
            return;
        }
        if (session.repeatInitialTask != null) {
            handler.removeCallbacks(session.repeatInitialTask);
            session.repeatInitialTask = null;
        }
        if (session.repeatIntervalTask != null) {
            handler.removeCallbacks(session.repeatIntervalTask);
            session.repeatIntervalTask = null;
        }
        session.repeatActive = false;
        session.repeatPulseOn = false;
    }

    private void recomputeHeldModMask() {
        int mask = 0;
        for (Integer usage : heldSlotUsageMap.values()) {
            if (usage != null) {
                mask |= TabletExpressKeys.modBitForUsage(usage);
            }
        }
        heldModMask = mask;
    }

    private void releaseTransientExpressInputs() {
        final List<String> touchedIds = new ArrayList<>(expressTouchSessions.keySet());
        for (ExpressTouchSession session : expressTouchSessions.values()) {
            clearSlotRepeatTimers(session);
            session.pressed = false;
        }
        expressTouchSessions.clear();

        final List<String> prevTapIds = new ArrayList<>(activeTapSlotIds);
        activeTapSlotIds.clear();
        for (String id : touchedIds) refreshSlotVisual(id);
        for (String id : prevTapIds) {
            if (!touchedIds.contains(id)) {
                refreshSlotVisual(id);
            }
        }

        if (!heldSlotUsageMap.isEmpty() || heldModMask != 0) {
            heldSlotUsageMap.clear();
            heldModMask = 0;
            final List<String> prevHoldIds = new ArrayList<>(activeHoldKeyIds);
            activeHoldKeyIds.clear();
            for (String id : prevHoldIds) refreshSlotVisual(id);
            if (!isDisposed && nativeHandle != 0L) {
                NativeBridge.sendInput(nativeHandle, TabletExpressKeys.KEY_KIND, 0,
                    TabletExpressKeys.HID_FLAG_RELEASE_ALL, 0f, 0f, 0f, 0f, 0);
            }
        }
        if (!activeSecondaryPenIds.isEmpty()) {
            final List<String> prevSecIds = new ArrayList<>(activeSecondaryPenIds);
            activeSecondaryPenIds.clear();
            penRouter.setSoftwareBarrelSecondary(false);
            for (String id : prevSecIds) refreshSlotVisual(id);
        }
    }

    private void releaseAllInputs() {
        releaseTransientExpressInputs();
        gestureRecognizer.reset(true, gestureListener);
        penRouter.cancelIfActive(nativeHandle, true, canvasView::onPenFeedback);
        if (!isDisposed && nativeHandle != 0L) {
            NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_CANCEL, 0,
                KeyboardLayout.TP_FLAG_SURFACE, 0f, 0f, 0f, 0f, 0);
            NativeBridge.sendInput(nativeHandle, TabletExpressKeys.KEY_KIND, 0,
                TabletExpressKeys.HID_FLAG_RELEASE_ALL, 0f, 0f, 0f, 0f, 0);
        }
    }

    private void sendShortcutSpec(CanvasGestureRecognizer.ShortcutSpec spec) {
        if (isDisposed || nativeHandle == 0L || spec == null || spec.hidUsage == 0) return;
        final int[] modUsages = new int[4];
        final int[] modBits = new int[4];
        int count = 0;
        if ((spec.modMask & TabletExpressKeys.HID_MOD_CTRL) != 0
                && (heldModMask & TabletExpressKeys.HID_MOD_CTRL) == 0) {
            modUsages[count] = TabletExpressKeys.HID_KEY_LCTRL;
            modBits[count++] = TabletExpressKeys.HID_MOD_CTRL;
        }
        if ((spec.modMask & TabletExpressKeys.HID_MOD_ALT) != 0
                && (heldModMask & TabletExpressKeys.HID_MOD_ALT) == 0) {
            modUsages[count] = TabletExpressKeys.HID_KEY_LALT;
            modBits[count++] = TabletExpressKeys.HID_MOD_ALT;
        }
        if ((spec.modMask & TabletExpressKeys.HID_MOD_SHIFT) != 0
                && (heldModMask & TabletExpressKeys.HID_MOD_SHIFT) == 0) {
            modUsages[count] = TabletExpressKeys.HID_KEY_LSHIFT;
            modBits[count++] = TabletExpressKeys.HID_MOD_SHIFT;
        }
        if ((spec.modMask & TabletExpressKeys.HID_MOD_META) != 0
                && (heldModMask & TabletExpressKeys.HID_MOD_META) == 0) {
            modUsages[count] = TabletExpressKeys.HID_KEY_LMETA;
            modBits[count++] = TabletExpressKeys.HID_MOD_META;
        }

        int runningMask = heldModMask;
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

    private void sendTrackpadGestureEvents(List<CanvasGestureRecognizer.TrackpadOutputEvent> events) {
        if (isDisposed || nativeHandle == 0L || events == null || events.isEmpty()) return;
        final float speedMul = UiModels.normalizeTrackpadSpeed(trackpadSpeed);
        final int scrollWire = UiModels.encodeTrackpadScrollSpeedForWire(trackpadScrollSpeed);
        for (int i = 0; i < events.size(); i++) {
            final CanvasGestureRecognizer.TrackpadOutputEvent ev = events.get(i);
            final int countBits = (Math.min(ev.activeCount, 15) & 0x0F)
                << KeyboardLayout.TP_FLAG_COUNT_SHIFT;
            final int flags = KeyboardLayout.TP_FLAG_SURFACE
                | KeyboardLayout.TP_FLAG_MULTI_TOUCH
                | countBits
                | (ev.commit ? KeyboardLayout.TP_FLAG_FRAME_COMMIT : 0);
            NativeBridge.sendInput(
                nativeHandle, ev.kind, ev.pointerId, flags,
                ev.normX, ev.normY, ev.aspect, speedMul, scrollWire);
        }
    }

    static List<CanvasGestureRecognizer.PointerInput> extractCanvasPointerInputs(
            MotionEvent event, float density) {
        return CanvasPointerInputs.fromEvent(event, density);
    }

    private void sendTapExpressKey(TabletExpressKeys.KeySlot slot) {
        if (isDisposed || nativeHandle == 0L) return;
        final TabletExpressKeys.ResolvedTapCombo resolved =
            TabletExpressKeys.resolveEffectiveTap(slot, isMacHost());
        if (resolved.hidUsage == 0) {
            return;
        }
        final int[] modUsages = new int[4];
        final int[] modBits = new int[4];
        int count = 0;
        if ((resolved.modMask & TabletExpressKeys.HID_MOD_CTRL) != 0
                && (heldModMask & TabletExpressKeys.HID_MOD_CTRL) == 0) {
            modUsages[count] = TabletExpressKeys.HID_KEY_LCTRL;
            modBits[count++] = TabletExpressKeys.HID_MOD_CTRL;
        }
        if ((resolved.modMask & TabletExpressKeys.HID_MOD_ALT) != 0
                && (heldModMask & TabletExpressKeys.HID_MOD_ALT) == 0) {
            modUsages[count] = TabletExpressKeys.HID_KEY_LALT;
            modBits[count++] = TabletExpressKeys.HID_MOD_ALT;
        }
        if ((resolved.modMask & TabletExpressKeys.HID_MOD_SHIFT) != 0
                && (heldModMask & TabletExpressKeys.HID_MOD_SHIFT) == 0) {
            modUsages[count] = TabletExpressKeys.HID_KEY_LSHIFT;
            modBits[count++] = TabletExpressKeys.HID_MOD_SHIFT;
        }
        if ((resolved.modMask & TabletExpressKeys.HID_MOD_META) != 0
                && (heldModMask & TabletExpressKeys.HID_MOD_META) == 0) {
            modUsages[count] = TabletExpressKeys.HID_KEY_LMETA;
            modBits[count++] = TabletExpressKeys.HID_MOD_META;
        }

        int runningMask = heldModMask;
        for (int i = 0; i < count; i++) {
            runningMask |= modBits[i];
            NativeBridge.sendInput(nativeHandle, TabletExpressKeys.KEY_KIND, 0,
                runningMask | TabletExpressKeys.HID_FLAG_KEY_DOWN, 0f, 0f, 0f, 0f, modUsages[i]);
        }
        NativeBridge.sendInput(nativeHandle, TabletExpressKeys.KEY_KIND, 0,
            runningMask | TabletExpressKeys.HID_FLAG_KEY_DOWN, 0f, 0f, 0f, 0f, resolved.hidUsage);
        NativeBridge.sendInput(nativeHandle, TabletExpressKeys.KEY_KIND, 0,
            runningMask, 0f, 0f, 0f, 0f, resolved.hidUsage);
        for (int i = count - 1; i >= 0; i--) {
            runningMask &= ~modBits[i];
            NativeBridge.sendInput(nativeHandle, TabletExpressKeys.KEY_KIND, 0,
                runningMask, 0f, 0f, 0f, 0f, modUsages[i]);
        }
    }

    private void setHoldExpressKey(TabletExpressKeys.KeySlot slot, boolean down) {
        if (isDisposed || nativeHandle == 0L) return;
        if (down && !heldSlotUsageMap.containsKey(slot.id)) {
            final int usage = TabletExpressKeys.resolveHoldUsage(slot, isMacHost());
            if (usage == 0) return;
            final boolean alreadyHeldUsage = heldSlotUsageMap.containsValue(usage);
            heldSlotUsageMap.put(slot.id, usage);
            recomputeHeldModMask();
            activeHoldKeyIds.add(slot.id);
            refreshSlotVisual(slot.id);
            if (!alreadyHeldUsage) {
                NativeBridge.sendInput(nativeHandle, TabletExpressKeys.KEY_KIND, 0,
                    heldModMask | TabletExpressKeys.HID_FLAG_KEY_DOWN, 0f, 0f, 0f, 0f, usage);
            }
        } else if (!down && heldSlotUsageMap.containsKey(slot.id)) {
            final Integer usageObj = heldSlotUsageMap.remove(slot.id);
            final int usage = usageObj != null ? usageObj : 0;
            recomputeHeldModMask();
            activeHoldKeyIds.remove(slot.id);
            refreshSlotVisual(slot.id);
            if (usage != 0 && !heldSlotUsageMap.containsValue(usage)) {
                NativeBridge.sendInput(nativeHandle, TabletExpressKeys.KEY_KIND, 0,
                    heldModMask, 0f, 0f, 0f, 0f, usage);
            }
        }
    }

    private void setPenSecondaryHold(TabletExpressKeys.KeySlot slot, boolean down) {
        if (isDisposed || nativeHandle == 0L) return;
        final boolean alreadyHeld = activeSecondaryPenIds.contains(slot.id);
        if (down && !alreadyHeld) {
            activeSecondaryPenIds.add(slot.id);
            penRouter.setSoftwareBarrelSecondary(true);
            refreshSlotVisual(slot.id);
        } else if (!down && alreadyHeld) {
            activeSecondaryPenIds.remove(slot.id);
            penRouter.setSoftwareBarrelSecondary(!activeSecondaryPenIds.isEmpty());
            refreshSlotVisual(slot.id);
        }
    }

    private void handleExpressKeyTouch(TabletExpressKeys.KeySlot slot, int index, MotionEvent event) {
        if (isDisposed || nativeHandle == 0L) {
            return;
        }
        final int action = event.getActionMasked();
        ExpressTouchSession session = expressTouchSessions.get(slot.id);
        if (action == MotionEvent.ACTION_DOWN) {
            clearSlotRepeatTimers(session);
            session = new ExpressTouchSession(slot.id, event.getRawX(), event.getRawY());
            expressTouchSessions.put(slot.id, session);
            refreshSlotVisual(slot.id);
        } else if (action == MotionEvent.ACTION_MOVE) {
            if (session != null && !session.moved) {
                final double dist = Math.hypot(
                    event.getRawX() - session.startRawX,
                    event.getRawY() - session.startRawY);
                if (dist >= dp(EXPRESS_KEY_SCROLL_SLOP_DP)) {
                    session.moved = true;
                    session.pressed = false;
                    clearSlotRepeatTimers(session);
                    activeTapSlotIds.remove(slot.id);
                    refreshSlotVisual(slot.id);
                }
            }
            return;
        } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
            if (session != null) {
                session.pressed = false;
            }
        }

        if (editMode) {
            if (action == MotionEvent.ACTION_UP && session != null && !session.moved) {
                expressTouchSessions.remove(slot.id);
                refreshSlotVisual(slot.id);
                openEditor(index, "none");
                return;
            }
            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                expressTouchSessions.remove(slot.id);
                refreshSlotVisual(slot.id);
            }
            return;
        }

        if (TabletExpressKeys.ACTION_KEY_HOLD.equals(slot.actionType)) {
            if (action == MotionEvent.ACTION_DOWN) {
                setHoldExpressKey(slot, true);
            } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                setHoldExpressKey(slot, false);
            }
        } else if (TabletExpressKeys.ACTION_PEN_SECONDARY_HOLD.equals(slot.actionType)) {
            if (action == MotionEvent.ACTION_DOWN) {
                setPenSecondaryHold(slot, true);
            } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                setPenSecondaryHold(slot, false);
            }
        } else if (TabletExpressKeys.ACTION_ERASER_TOGGLE.equals(slot.actionType)) {
            if (action == MotionEvent.ACTION_DOWN) {
                activeTapSlotIds.add(slot.id);
                refreshSlotVisual(slot.id);
            } else if (action == MotionEvent.ACTION_UP) {
                if (session != null && !session.moved) {
                    softwareEraser = !softwareEraser;
                    penRouter.setSoftwareEraser(softwareEraser);
                    syncToolbarVisuals();
                    canvasView.invalidate();
                }
                activeTapSlotIds.remove(slot.id);
            } else if (action == MotionEvent.ACTION_CANCEL) {
                activeTapSlotIds.remove(slot.id);
            }
        } else if (TabletExpressKeys.ACTION_KEY_TAP.equals(slot.actionType)) {
            final boolean scrollableSidebar = shouldScrollSidebarKeys();
            if (action == MotionEvent.ACTION_DOWN) {
                activeTapSlotIds.add(slot.id);
                if (!scrollableSidebar && slot.repeatOnHold) {
                    sendTapExpressKey(slot);
                    session.didRepeat = true;
                }
                refreshSlotVisual(slot.id);
                if (slot.repeatOnHold) {
                    final ExpressTouchSession activeSession = session;
                    activeSession.repeatInitialTask = () -> {
                        activeSession.repeatInitialTask = null;
                        if (isDisposed || nativeHandle == 0L
                                || expressTouchSessions.get(slot.id) != activeSession
                                || activeSession.moved) {
                            return;
                        }
                        activeSession.repeatActive = true;
                        activeSession.repeatPulseOn = true;
                        activeSession.didRepeat = true;
                        sendTapExpressKey(slot);
                        refreshSlotVisual(slot.id);
                        activeSession.repeatIntervalTask = new Runnable() {
                            @Override
                            public void run() {
                                if (isDisposed || nativeHandle == 0L
                                        || expressTouchSessions.get(slot.id) != activeSession
                                        || activeSession.moved) {
                                    clearSlotRepeatTimers(activeSession);
                                    return;
                                }
                                activeSession.repeatPulseOn = !activeSession.repeatPulseOn;
                                sendTapExpressKey(slot);
                                refreshSlotVisual(slot.id);
                                handler.postDelayed(this, TabletExpressKeys.REPEAT_INTERVAL_MS);
                            }
                        };
                        handler.postDelayed(
                            activeSession.repeatIntervalTask, TabletExpressKeys.REPEAT_INTERVAL_MS);
                    };
                    handler.postDelayed(
                        activeSession.repeatInitialTask, TabletExpressKeys.REPEAT_INITIAL_DELAY_MS);
                }
            } else if (action == MotionEvent.ACTION_UP) {
                final boolean shouldFireOnUp = session != null && !session.moved && !session.didRepeat;
                clearSlotRepeatTimers(session);
                activeTapSlotIds.remove(slot.id);
                if (shouldFireOnUp) {
                    sendTapExpressKey(slot);
                }
            } else if (action == MotionEvent.ACTION_CANCEL) {
                clearSlotRepeatTimers(session);
                activeTapSlotIds.remove(slot.id);
            }
        }

        if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
            clearSlotRepeatTimers(session);
            expressTouchSessions.remove(slot.id);
            refreshSlotVisual(slot.id);
        }
    }

    // -------------------------------------------------------------------------
    // Top Floating Toolbar
    // -------------------------------------------------------------------------

    private LinearLayout buildToolbar(Context ctx) {
        final LinearLayout row = new LinearLayout(ctx);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);

        // Left Navigation + Target Status Capsule
        final LinearLayout leftCap = new LinearLayout(ctx);
        leftCap.setOrientation(LinearLayout.HORIZONTAL);
        leftCap.setGravity(Gravity.CENTER_VERTICAL);
        leftCap.setPadding(dp(4f), dp(4f), dp(8f), dp(4f));
        leftCap.setBackground(StudioDrawables.card(ctx, 0xB3141821, 0x16FFFFFF, 18f, 0.6f));

        final LinearLayout exitBtn = new LinearLayout(ctx);
        exitBtn.setOrientation(LinearLayout.HORIZONTAL);
        exitBtn.setGravity(Gravity.CENTER_VERTICAL);
        exitBtn.setPadding(dp(8f), 0, dp(9f), 0);
        exitBtn.setBackground(StudioDrawables.card(ctx, Color.TRANSPARENT, Color.TRANSPARENT, 14f, 0f));
        exitBtn.addView(UiIcons.decorativeImage(ctx, R.drawable.ic_quiet_back, 0xFFE2E6F0, 13.5f),
            new LinearLayout.LayoutParams(dp(13.5f), dp(13.5f)));
        final TextView exitTv = new TextView(ctx);
        exitTv.setText("退出");
        exitTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        exitTv.setTypeface(Typeface.DEFAULT_BOLD);
        exitTv.setTextColor(0xFFE2E6F0);
        final LinearLayout.LayoutParams exitTvLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        exitTvLp.leftMargin = dp(4f);
        exitBtn.addView(exitTv, exitTvLp);
        UiModels.attachPressScale(exitBtn);
        exitBtn.setOnClickListener(v -> {
            releaseAllInputs();
            if (callbacks != null) callbacks.onReturnHome();
        });
        final LinearLayout.LayoutParams exitLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(28f));
        exitLp.rightMargin = dp(8f);
        leftCap.addView(exitBtn, exitLp);

        final View sep = new View(ctx);
        sep.setBackgroundColor(0x1AFFFFFF);
        final LinearLayout.LayoutParams sepLp = new LinearLayout.LayoutParams(
            Math.max(1, dp(0.8f)), dp(14f));
        sepLp.rightMargin = dp(8f);
        leftCap.addView(sep, sepLp);

        statusDotView = new View(ctx);
        final LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(dp(6f), dp(6f));
        dotLp.rightMargin = dp(6f);
        leftCap.addView(statusDotView, dotLp);

        hostNameView = new TextView(ctx);
        hostNameView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        hostNameView.setTypeface(Typeface.DEFAULT_BOLD);
        hostNameView.setTextColor(0xFFE2E6F0);
        hostNameView.setMaxLines(1);
        hostNameView.setEllipsize(TextUtils.TruncateAt.END);
        hostNameView.setMaxWidth(dp(160f));
        leftCap.addView(hostNameView, UiModels.rightMarginLp(ctx, 6f));

        targetResView = new TextView(ctx);
        targetResView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        targetResView.setFontFeatureSettings("\"tnum\" 1");
        targetResView.setTextColor(0xFF929CB0);
        targetResView.setMaxLines(1);
        targetResView.setPadding(dp(6f), dp(2f), dp(6f), dp(2f));
        targetResView.setBackground(StudioDrawables.card(ctx, 0x12FFFFFF, Color.TRANSPARENT, 10f, 0f));
        final LinearLayout.LayoutParams resLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        resLp.rightMargin = dp(4f);
        leftCap.addView(targetResView, resLp);

        final LinearLayout.LayoutParams leftCapLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(36f));
        leftCapLp.rightMargin = dp(8f);
        row.addView(leftCap, leftCapLp);

        // Right Segmented & Action Controls Cluster (scrollable fallback on unusually narrow windows)
        final HorizontalScrollView rightScroll = new HorizontalScrollView(ctx);
        rightScroll.setHorizontalScrollBarEnabled(false);
        rightScroll.setFillViewport(true);
        final LinearLayout rightCluster = new LinearLayout(ctx);
        rightCluster.setOrientation(LinearLayout.HORIZONTAL);
        rightCluster.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);

        // Mapping Mode Segmented Control: 等比 | 铺满
        final LinearLayout propSeg = new LinearLayout(ctx);
        propSeg.setOrientation(LinearLayout.HORIZONTAL);
        propSeg.setGravity(Gravity.CENTER_VERTICAL);
        propSeg.setPadding(dp(4f), dp(4f), dp(4f), dp(4f));
        propSeg.setBackground(StudioDrawables.card(ctx, 0xB3141821, 0x16FFFFFF, 18f, 0.6f));

        propOnBtn = makeSegItem(ctx, "等比");
        propOnBtn.setOnClickListener(v -> {
            if (!forceProportions) {
                forceProportions = true;
                if (callbacks != null) callbacks.onForceProportionsChanged(true);
                syncToolbarVisuals();
                canvasView.syncTargetRect(true);
                canvasView.invalidate();
            }
        });
        final LinearLayout.LayoutParams ponLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(28f));
        ponLp.rightMargin = dp(2f);
        propSeg.addView(propOnBtn, ponLp);

        propOffBtn = makeSegItem(ctx, "铺满");
        propOffBtn.setOnClickListener(v -> {
            if (forceProportions) {
                forceProportions = false;
                if (callbacks != null) callbacks.onForceProportionsChanged(false);
                syncToolbarVisuals();
                canvasView.syncTargetRect(true);
                canvasView.invalidate();
            }
        });
        propSeg.addView(propOffBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(28f)));

        final LinearLayout.LayoutParams psLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(36f));
        psLp.rightMargin = dp(8f);
        rightCluster.addView(propSeg, psLp);

        // Pressure Curve Button Capsule
        pressureBtnView = new LinearLayout(ctx);
        pressureBtnView.setOrientation(LinearLayout.HORIZONTAL);
        pressureBtnView.setGravity(Gravity.CENTER_VERTICAL);
        pressureBtnView.setPadding(dp(11f), 0, dp(12f), 0);
        pressureDotView = new View(ctx);
        final LinearLayout.LayoutParams pDotLp = new LinearLayout.LayoutParams(dp(6f), dp(6f));
        pDotLp.rightMargin = dp(5f);
        pressureBtnView.addView(pressureDotView, pDotLp);
        pressureLabelView = new TextView(ctx);
        pressureLabelView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        pressureLabelView.setTypeface(Typeface.DEFAULT_BOLD);
        pressureLabelView.setMaxLines(1);
        pressureBtnView.addView(pressureLabelView);
        UiModels.attachPressScale(pressureBtnView);
        pressureBtnView.setOnClickListener(v -> openPressureModal());
        final LinearLayout.LayoutParams pcLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(36f));
        pcLp.rightMargin = dp(8f);
        rightCluster.addView(pressureBtnView, pcLp);

        // Canvas Gestures Quick Toggle Capsule
        gestureBtnView = new LinearLayout(ctx);
        gestureBtnView.setOrientation(LinearLayout.HORIZONTAL);
        gestureBtnView.setGravity(Gravity.CENTER_VERTICAL);
        gestureBtnView.setPadding(dp(11f), 0, dp(12f), 0);
        gestureDotView = new View(ctx);
        final LinearLayout.LayoutParams gDotLp = new LinearLayout.LayoutParams(dp(6f), dp(6f));
        gDotLp.rightMargin = dp(5f);
        gestureBtnView.addView(gestureDotView, gDotLp);
        gestureLabelView = new TextView(ctx);
        gestureLabelView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        gestureLabelView.setTypeface(Typeface.DEFAULT_BOLD);
        gestureLabelView.setMaxLines(1);
        gestureBtnView.addView(gestureLabelView);
        UiModels.attachPressScale(gestureBtnView);
        gestureBtnView.setOnClickListener(v -> {
            canvasGesturesEnabled = !canvasGesturesEnabled;
            syncCanvasGestureConfig();
            syncToolbarVisuals();
            if (callbacks != null) callbacks.onCanvasGesturesEnabledChanged(canvasGesturesEnabled);
            showGestureToast(canvasGesturesEnabled ? "画布双指手势已开启" : "画布双指手势已关闭");
        });
        final LinearLayout.LayoutParams gcLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(36f));
        gcLp.rightMargin = dp(8f);
        rightCluster.addView(gestureBtnView, gcLp);

        // ExpressKeys Toolbar Capsule (Side + Collapse + Customize)
        final LinearLayout keysSeg = new LinearLayout(ctx);
        keysSeg.setOrientation(LinearLayout.HORIZONTAL);
        keysSeg.setGravity(Gravity.CENTER_VERTICAL);
        keysSeg.setPadding(dp(4f), dp(4f), dp(4f), dp(4f));
        keysSeg.setBackground(StudioDrawables.card(ctx, 0xB3141821, 0x16FFFFFF, 18f, 0.6f));

        sideToggleBtn = makeSegItem(ctx, "栏·左");
        sideToggleBtn.setBackground(StudioDrawables.card(ctx, Color.TRANSPARENT, Color.TRANSPARENT, 14f, 0f));
        sideToggleBtn.setOnClickListener(v -> {
            releaseTransientExpressInputs();
            closeProfilePopover();
            expressKeysOnRight = !expressKeysOnRight;
            if (callbacks != null) callbacks.onExpressKeysOnRightChanged(expressKeysOnRight);
            layoutWorkspaceChildren(true);
            syncToolbarVisuals();
            canvasView.syncTargetRect(true);
        });
        final LinearLayout.LayoutParams stLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(28f));
        stLp.rightMargin = dp(2f);
        keysSeg.addView(sideToggleBtn, stLp);

        collapseToggleBtn = makeSegItem(ctx, "收起");
        collapseToggleBtn.setOnClickListener(v -> {
            releaseTransientExpressInputs();
            closeProfilePopover();
            expressKeysCollapsed = !expressKeysCollapsed;
            if (callbacks != null) callbacks.onExpressKeysCollapsedChanged(expressKeysCollapsed);
            layoutWorkspaceChildren(true);
            syncToolbarVisuals();
            canvasView.syncTargetRect(true);
        });
        final LinearLayout.LayoutParams ctLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(28f));
        ctLp.rightMargin = dp(2f);
        keysSeg.addView(collapseToggleBtn, ctLp);

        final LinearLayout custBtn = new LinearLayout(ctx);
        custBtn.setOrientation(LinearLayout.HORIZONTAL);
        custBtn.setGravity(Gravity.CENTER_VERTICAL);
        custBtn.setPadding(dp(10f), 0, dp(10f), 0);
        custBtn.setBackground(StudioDrawables.card(ctx, Color.TRANSPARENT, Color.TRANSPARENT, 14f, 0f));
        custBtn.addView(UiIcons.decorativeImage(ctx, R.drawable.ic_quiet_settings, themePalette().accent, 12.5f),
            new LinearLayout.LayoutParams(dp(12.5f), dp(12.5f)));
        final TextView custTv = new TextView(ctx);
        custTv.setText("自定义");
        custTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        custTv.setTypeface(Typeface.DEFAULT_BOLD);
        custTv.setTextColor(themePalette().accent);
        custTv.setMaxLines(1);
        final LinearLayout.LayoutParams custTvLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        custTvLp.leftMargin = dp(4f);
        custBtn.addView(custTv, custTvLp);
        UiModels.attachPressScale(custBtn);
        custBtn.setOnClickListener(v -> openEditor(0, "none"));
        keysSeg.addView(custBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(28f)));

        final LinearLayout.LayoutParams ksLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(36f));
        ksLp.rightMargin = dp(8f);
        rightCluster.addView(keysSeg, ksLp);

        // Switch Back to Display Mode
        final LinearLayout displayBtn = new LinearLayout(ctx);
        displayBtn.setOrientation(LinearLayout.HORIZONTAL);
        displayBtn.setGravity(Gravity.CENTER_VERTICAL);
        displayBtn.setPadding(dp(12f), 0, dp(13f), 0);
        displayBtn.setBackground(StudioDrawables.card(ctx, 0xB3182438, 0x385C92FF, 18f, 0.6f));
        displayBtn.addView(UiIcons.decorativeImage(ctx, R.drawable.ic_quiet_display, 0xFFD6E4FF, 13.5f),
            new LinearLayout.LayoutParams(dp(13.5f), dp(13.5f)));
        final TextView dispTv = new TextView(ctx);
        dispTv.setText("切回副屏");
        dispTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        dispTv.setTypeface(Typeface.DEFAULT_BOLD);
        dispTv.setTextColor(0xFFD6E4FF);
        dispTv.setMaxLines(1);
        final LinearLayout.LayoutParams dispTvLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        dispTvLp.leftMargin = dp(5f);
        displayBtn.addView(dispTv, dispTvLp);
        UiModels.attachPressScale(displayBtn);
        displayBtn.setOnClickListener(v -> {
            releaseAllInputs();
            if (callbacks != null) callbacks.onSwitchToDisplay();
        });
        rightCluster.addView(displayBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(36f)));

        rightScroll.addView(rightCluster, new HorizontalScrollView.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.MATCH_PARENT));
        row.addView(rightScroll, new LinearLayout.LayoutParams(0, dp(36f), 1f));
        return row;
    }

    private TextView makeSegItem(Context ctx, String label) {
        final TextView tv = new TextView(ctx);
        tv.setText(label);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setGravity(Gravity.CENTER);
        tv.setMaxLines(1);
        tv.setPadding(dp(10f), 0, dp(10f), 0);
        UiModels.attachPressScale(tv);
        return tv;
    }

    private void syncToolbarVisuals() {
        final Context ctx = getContext();
        statusDotView.setBackground(StudioDrawables.circleDot(
            softwareEraser ? 0xFFF59E0B : themePalette().accent));
        UiModels.setTextIfChanged(hostNameView, hostName);
        UiModels.setTextIfChanged(targetResView, targetResolutionLabel());

        propOnBtn.setTypeface(forceProportions ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        propOnBtn.setTextColor(forceProportions ? Color.WHITE : 0xFF8E97AA);
        propOnBtn.setBackground(StudioDrawables.card(
            ctx, forceProportions ? 0xFF28354E : Color.TRANSPARENT,
            forceProportions ? 0x30FFFFFF : Color.TRANSPARENT, 14f, forceProportions ? 0.6f : 0f));

        propOffBtn.setTypeface(!forceProportions ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        propOffBtn.setTextColor(!forceProportions ? Color.WHITE : 0xFF8E97AA);
        propOffBtn.setBackground(StudioDrawables.card(
            ctx, !forceProportions ? 0xFF28354E : Color.TRANSPARENT,
            !forceProportions ? 0x30FFFFFF : Color.TRANSPARENT, 14f, !forceProportions ? 0.6f : 0f));

        final boolean isLinearCurve = PressureCurve.MODE_LINEAR.equals(pressureCurveConfig.mode);
        final StudioDrawables.Palette tp = themePalette();
        pressureDotView.setBackground(StudioDrawables.circleDot(
            isLinearCurve ? 0xFF6F798E : tp.accent));
        UiModels.setTextIfChanged(
            pressureLabelView, "压感 · " + PressureCurve.modeLabel(pressureCurveConfig.mode));
        pressureLabelView.setTextColor(isLinearCurve ? 0xFFD6DCE7 : tp.accent);
        pressureBtnView.setBackground(StudioDrawables.card(
            ctx,
            isLinearCurve ? 0xB3141821 : StudioDrawables.withAlpha(tp.accent, 0x2E),
            isLinearCurve ? 0x16FFFFFF : StudioDrawables.withAlpha(tp.accent, 0x66),
            18f,
            0.6f));

        gestureDotView.setBackground(StudioDrawables.circleDot(
            canvasGesturesEnabled ? tp.accent : 0xFF6F798E));
        UiModels.setTextIfChanged(
            gestureLabelView, canvasGesturesEnabled ? "手势 · 开" : "手势 · 关");
        gestureLabelView.setTextColor(canvasGesturesEnabled ? tp.accent : 0xFF8E97AA);
        gestureBtnView.setBackground(StudioDrawables.card(
            ctx,
            canvasGesturesEnabled ? StudioDrawables.withAlpha(tp.accent, 0x2E) : 0xB3141821,
            canvasGesturesEnabled ? StudioDrawables.withAlpha(tp.accent, 0x66) : 0x16FFFFFF,
            18f,
            0.6f));

        sideToggleBtn.setText(expressKeysOnRight ? "栏·右" : "栏·左");
        sideToggleBtn.setTextColor(0xFFD6DCE7);

        collapseToggleBtn.setText(expressKeysCollapsed ? "展开按键" : "收起");
        collapseToggleBtn.setTextColor(expressKeysCollapsed ? tp.accent : 0xFFD6DCE7);
        collapseToggleBtn.setBackground(StudioDrawables.card(
            ctx, expressKeysCollapsed ? 0xFF243554 : Color.TRANSPARENT, Color.TRANSPARENT, 14f, 0f));
    }

    private String targetResolutionLabel() {
        if (targetWidthPx > 0 && targetHeightPx > 0) {
            return targetWidthPx + "×" + targetHeightPx;
        }
        return "主显示器";
    }

    private String aspectRatioText() {
        if (targetWidthPx <= 0 || targetHeightPx <= 0) {
            return "16:10";
        }
        int a = targetWidthPx;
        int b = targetHeightPx;
        while (b != 0) {
            final int t = a % b;
            a = b;
            b = t;
        }
        final int g = Math.max(1, a);
        final int rw = targetWidthPx / g;
        final int rh = targetHeightPx / g;
        if (rw <= 32 && rh <= 32) {
            return rw + ":" + rh;
        }
        return targetWidthPx + "×" + targetHeightPx;
    }

    // -------------------------------------------------------------------------
    // Collapsible 88dp ExpressKeys Sidebar
    // -------------------------------------------------------------------------

    private LinearLayout buildSidebarShell(Context ctx) {
        final LinearLayout rail = new LinearLayout(ctx);
        rail.setOrientation(LinearLayout.VERTICAL);
        rail.setPadding(dp(6f), dp(6f), dp(6f), dp(6f));
        rail.setBackground(StudioDrawables.card(ctx, 0xA8131720, 0x16FFFFFF, 16f, 0.6f));

        // Top active profile capsule
        profileBtnView = new LinearLayout(ctx);
        profileBtnView.setOrientation(LinearLayout.HORIZONTAL);
        profileBtnView.setGravity(Gravity.CENTER_VERTICAL);
        profileBtnView.setPadding(dp(7f), 0, dp(6f), 0);

        profileBtnLabel = new TextView(ctx);
        profileBtnLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        profileBtnLabel.setTypeface(Typeface.DEFAULT_BOLD);
        profileBtnLabel.setGravity(Gravity.CENTER);
        profileBtnLabel.setMaxLines(1);
        profileBtnLabel.setEllipsize(TextUtils.TruncateAt.END);
        profileBtnView.addView(profileBtnLabel, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        profileBtnChevron = UiIcons.decorativeImage(
            ctx, R.drawable.ic_quiet_chevron_down, 0xFF8C95A8, 10.5f);
        final LinearLayout.LayoutParams chevLp = new LinearLayout.LayoutParams(dp(10.5f), dp(10.5f));
        chevLp.leftMargin = dp(3f);
        profileBtnView.addView(profileBtnChevron, chevLp);
        UiModels.attachPressScale(profileBtnView);
        profileBtnView.setOnClickListener(v -> toggleProfilePopover());

        final LinearLayout.LayoutParams pCapLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(31f));
        pCapLp.bottomMargin = dp(6f);
        rail.addView(profileBtnView, pCapLp);

        // ExpressKeys slots container (ScrollView with uniform 52dp top-aligned keys)
        sidebarKeysHost = new FrameLayout(ctx);
        sidebarKeysHost.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            final int h = b - t;
            if (h > 0 && Math.abs(h - sidebarKeysHeightPx) >= 2) {
                sidebarKeysHeightPx = h;
            }
        });
        final LinearLayout.LayoutParams hostLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        hostLp.bottomMargin = dp(6f);
        rail.addView(sidebarKeysHost, hostLp);

        // Footer: Edit Mode toggle + Settings gear
        final LinearLayout footer = new LinearLayout(ctx);
        footer.setOrientation(LinearLayout.HORIZONTAL);
        footer.setGravity(Gravity.CENTER_VERTICAL);

        editModeBtn = new TextView(ctx);
        editModeBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        editModeBtn.setTypeface(Typeface.DEFAULT_BOLD);
        editModeBtn.setGravity(Gravity.CENTER);
        editModeBtn.setMaxLines(1);
        UiModels.attachPressScale(editModeBtn);
        editModeBtn.setOnClickListener(v -> {
            releaseTransientExpressInputs();
            closeProfilePopover();
            editMode = !editMode;
            syncSidebarHeaderFooterVisuals();
            refreshAllSlotVisuals();
            canvasView.invalidate();
        });
        final LinearLayout.LayoutParams emLp = new LinearLayout.LayoutParams(0, dp(29f), 1f);
        emLp.rightMargin = dp(4f);
        footer.addView(editModeBtn, emLp);

        final FrameLayout settingsBtn = new FrameLayout(ctx);
        settingsBtn.setContentDescription("自定义快捷键方案");
        settingsBtn.setBackground(StudioDrawables.card(ctx, 0xFF1E2430, 0x14FFFFFF, 10f, 0.6f));
        settingsBtn.addView(UiIcons.decorativeImage(ctx, R.drawable.ic_quiet_settings, 0xFFCBD1DD, 13.5f),
            new FrameLayout.LayoutParams(dp(13.5f), dp(13.5f), Gravity.CENTER));
        UiModels.attachPressScale(settingsBtn);
        settingsBtn.setOnClickListener(v -> openEditor(0, "none"));
        footer.addView(settingsBtn, new LinearLayout.LayoutParams(dp(30f), dp(29f)));

        rail.addView(footer, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return rail;
    }

    private boolean shouldScrollSidebarKeys() {
        final int count = activeProfile().keys.size();
        if (count <= 0) {
            return false;
        }
        final int contentHeightPx = count * dp(52f) + Math.max(0, count - 1) * dp(6f);
        return sidebarKeysHeightPx > 0 && contentHeightPx > sidebarKeysHeightPx;
    }

    private void syncSidebarHeaderFooterVisuals() {
        final Context ctx = getContext();
        profileBtnLabel.setText(activeProfile().name);
        profileBtnLabel.setTextColor(profilePopoverOpen ? Color.WHITE : 0xFFE2E7F0);
        profileBtnView.setBackground(StudioDrawables.card(
            ctx, profilePopoverOpen ? 0xFF243659 : 0xFF1E2430,
            profilePopoverOpen ? 0x665C92FF : 0x16FFFFFF, 10f, 0.6f));
        UiIcons.tint(profileBtnChevron, profilePopoverOpen ? themePalette().accent : 0xFF8C95A8);
        UiModels.animateChevron(profileBtnChevron, profilePopoverOpen, 180f);

        editModeBtn.setText(editMode ? "完成" : "编辑");
        editModeBtn.setTextColor(editMode ? Color.WHITE : 0xFFC4CCD9);
        editModeBtn.setBackground(StudioDrawables.card(
            ctx, editMode ? themePalette().accent : 0xFF1E2430,
            editMode ? 0x66669CFF : 0x14FFFFFF, 10f, 0.6f));
    }

    @SuppressLint("ClickableViewAccessibility")
    private void rebuildSidebarSlots() {
        releaseTransientExpressInputs();
        final Context ctx = getContext();
        sidebarKeysHost.removeAllViews();
        slotVisualMap.clear();

        final TabletExpressKeys.Profile profile = activeProfile();
        final List<TabletExpressKeys.KeySlot> keys = profile.keys;

        final LinearLayout listCol = new LinearLayout(ctx);
        listCol.setOrientation(LinearLayout.VERTICAL);

        for (int i = 0; i < keys.size(); i++) {
            final int index = i;
            final TabletExpressKeys.KeySlot slot = keys.get(i);
            final FrameLayout keyBtn = buildExpressKeyButton(ctx, slot);
            keyBtn.setOnTouchListener((v, event) -> {
                handleExpressKeyTouch(slot, index, event);
                return true;
            });

            final LinearLayout.LayoutParams kLp =
                new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(52f));
            if (i + 1 < keys.size()) {
                kLp.bottomMargin = dp(6f);
            }
            listCol.addView(keyBtn, kLp);
        }

        final ScrollView sv = new ScrollView(ctx);
        sv.setVerticalScrollBarEnabled(false);
        sv.addView(listCol, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        sidebarKeysHost.addView(sv, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        syncSidebarHeaderFooterVisuals();
        refreshAllSlotVisuals();
    }

    private FrameLayout buildExpressKeyButton(Context ctx, TabletExpressKeys.KeySlot slot) {
        final FrameLayout btn = new FrameLayout(ctx);

        final LinearLayout inner = new LinearLayout(ctx);
        inner.setOrientation(LinearLayout.VERTICAL);
        inner.setGravity(Gravity.CENTER);
        inner.setPadding(dp(5f), 0, dp(5f), 0);

        final LinearLayout titleRow = new LinearLayout(ctx);
        titleRow.setOrientation(LinearLayout.HORIZONTAL);
        titleRow.setGravity(Gravity.CENTER);

        final TextView lbl = new TextView(ctx);
        lbl.setText(slot.label);
        lbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        lbl.setTypeface(Typeface.DEFAULT_BOLD);
        lbl.setMaxLines(1);
        lbl.setEllipsize(TextUtils.TruncateAt.END);
        titleRow.addView(lbl);

        final ImageView editGlyph = UiIcons.decorativeImage(
            ctx, R.drawable.ic_quiet_edit, themePalette().accent, 10f);
        final LinearLayout.LayoutParams egLp = new LinearLayout.LayoutParams(dp(10f), dp(10f));
        egLp.leftMargin = dp(3f);
        titleRow.addView(editGlyph, egLp);

        inner.addView(titleRow, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        final TextView sub = new TextView(ctx);
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9.5f);
        sub.setFontFeatureSettings("\"tnum\" 1");
        sub.setLetterSpacing(0.02f);
        sub.setMaxLines(1);
        sub.setEllipsize(TextUtils.TruncateAt.END);
        sub.setGravity(Gravity.CENTER);
        final LinearLayout.LayoutParams subLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        subLp.topMargin = dp(2f);
        inner.addView(sub, subLp);

        btn.addView(inner, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        final View repeatDot = new View(ctx);
        final FrameLayout.LayoutParams rdLp = new FrameLayout.LayoutParams(
            dp(5f), dp(5f), Gravity.TOP | Gravity.END);
        rdLp.topMargin = dp(5f);
        rdLp.rightMargin = dp(5f);
        btn.addView(repeatDot, rdLp);

        slotVisualMap.put(slot.id, new SlotVisualRefs(btn, lbl, editGlyph, sub, repeatDot));
        return btn;
    }

    private boolean isExpressKeyActive(TabletExpressKeys.KeySlot slot) {
        if (editMode) return false;
        return (TabletExpressKeys.ACTION_ERASER_TOGGLE.equals(slot.actionType) && softwareEraser)
            || (TabletExpressKeys.ACTION_KEY_HOLD.equals(slot.actionType) && activeHoldKeyIds.contains(slot.id))
            || (TabletExpressKeys.ACTION_PEN_SECONDARY_HOLD.equals(slot.actionType) && activeSecondaryPenIds.contains(slot.id))
            || activeTapSlotIds.contains(slot.id);
    }

    private void refreshAllSlotVisuals() {
        for (TabletExpressKeys.KeySlot slot : activeProfile().keys) {
            refreshSlotVisual(slot.id);
        }
    }

    private void refreshSlotVisual(String slotId) {
        final SlotVisualRefs refs = slotVisualMap.get(slotId);
        if (refs == null) return;
        TabletExpressKeys.KeySlot slot = null;
        for (TabletExpressKeys.KeySlot candidate : activeProfile().keys) {
            if (candidate.id.equals(slotId)) {
                slot = candidate;
                break;
            }
        }
        if (slot == null) return;

        final ExpressTouchSession session = expressTouchSessions.get(slotId);
        final boolean active = isExpressKeyActive(slot);
        final boolean pressed = session != null && session.pressed;
        final boolean isEraser = TabletExpressKeys.ACTION_ERASER_TOGGLE.equals(slot.actionType);
        final boolean isRepeating = session != null && session.repeatActive;
        final boolean repeatPulse = isRepeating && session.repeatPulseOn;

        final StudioDrawables.Palette tp = themePalette();
        final int bg;
        if (isEraser && active) {
            bg = pressed ? 0xFFA86214 : 0xFFB96D16;
        } else if (active) {
            bg = pressed ? StudioDrawables.withAlpha(tp.accent, 0xDC) : tp.accent;
        } else if (editMode) {
            bg = pressed ? StudioDrawables.withAlpha(tp.accent, 0x44) : StudioDrawables.withAlpha(tp.accent, 0x2A);
        } else {
            bg = pressed ? 0xFF252C3B : 0xFF1A1F2B;
        }

        final int border;
        if (isEraser && active) {
            border = 0x99FBBF24;
        } else if (active) {
            border = StudioDrawables.withAlpha(tp.accent, 0x99);
        } else if (editMode) {
            border = StudioDrawables.withAlpha(tp.accent, 0x70);
        } else if (pressed) {
            border = 0x26FFFFFF;
        } else {
            border = 0x14FFFFFF;
        }

        refs.container.setBackground(StudioDrawables.card(
            getContext(), bg, border, 10f, (active || editMode) ? 0.8f : 0.6f));
        refs.container.setElevation(active ? dp(4f) : 0f);

        float targetScale = 1f;
        if (pressed) {
            targetScale = (isRepeating && UiModels.areAnimationsEnabled(getContext()))
                ? (repeatPulse ? 0.94f : 0.965f) : 0.95f;
        } else if (active) {
            targetScale = 0.97f;
        }
        refs.container.setScaleX(targetScale);
        refs.container.setScaleY(targetScale);

        refs.labelView.setText(slot.label);
        refs.labelView.setTextColor(active ? (isEraser ? Color.WHITE : tp.accentFg) : (pressed ? 0xFFF4F7FC : 0xFFE3E7F0));
        refs.editGlyph.setVisibility(editMode ? View.VISIBLE : View.GONE);

        final String subText = editMode
            ? "轻点编辑"
            : TabletExpressKeys.formatSidebarSubLabel(
                slot, isMacHost(), softwareEraser, activeSecondaryPenIds.contains(slot.id));
        refs.subLabelView.setText(subText);
        refs.subLabelView.setTextColor(editMode
            ? tp.accent
            : (active ? (isEraser ? 0xFFFEF3C7 : StudioDrawables.withAlpha(tp.accentFg, 0xD9)) : 0xFF7F889B));

        if (isRepeating) {
            refs.repeatDotView.setVisibility(View.VISIBLE);
            refs.repeatDotView.setBackground(StudioDrawables.circleDot(
                repeatPulse ? Color.WHITE : tp.accent));
            refs.repeatDotView.setAlpha(repeatPulse ? 1f : 0.45f);
        } else {
            refs.repeatDotView.setVisibility(View.GONE);
        }
    }

    // -------------------------------------------------------------------------
    // Anchored Profile Quick Popover
    // -------------------------------------------------------------------------

    private void rebuildProfilePopover() {
        final Context ctx = getContext();
        popoverHost.removeAllViews();
        if (!profilePopoverOpen || expressKeysCollapsed || editorOpen) {
            popoverHost.setVisibility(View.GONE);
            return;
        }
        popoverHost.setVisibility(View.VISIBLE);

        final View backdrop = new View(ctx);
        backdrop.setBackgroundColor(0x01000000);
        backdrop.setOnClickListener(v -> closeProfilePopover());
        popoverHost.addView(backdrop, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        final LinearLayout card = new LinearLayout(ctx);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(7f), dp(7f), dp(7f), dp(7f));
        card.setBackground(StudioDrawables.card(ctx, 0xDC151A23, 0x1FFFFFFF, 15f, 0.7f));
        card.setElevation(dp(12f));
        card.setClickable(true);

        final LinearLayout hdr = new LinearLayout(ctx);
        hdr.setOrientation(LinearLayout.HORIZONTAL);
        hdr.setGravity(Gravity.CENTER_VERTICAL);
        hdr.setPadding(dp(8f), dp(4f), dp(8f), dp(4f));
        final TextView hdrTitle = new TextView(ctx);
        hdrTitle.setText("快捷键场景");
        hdrTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        hdrTitle.setTypeface(Typeface.DEFAULT_BOLD);
        hdrTitle.setTextColor(0xFF8C95A8);
        hdr.addView(hdrTitle, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        final TextView hdrCount = new TextView(ctx);
        hdrCount.setText(expressKeysConfig.profiles.size() + "/" + TabletExpressKeys.MAX_PROFILES);
        hdrCount.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
        hdrCount.setFontFeatureSettings("\"tnum\" 1");
        hdrCount.setTextColor(0xFF6E7789);
        hdr.addView(hdrCount);
        card.addView(hdr, UiModels.bottomMarginLp(ctx, 4f));

        final int hostH = getHeight() > 0
            ? getHeight()
            : getResources().getDisplayMetrics().heightPixels;
        final int maxListHeightPx = Math.min(
            dp(260f), Math.max(dp(76f), hostH - padTopPx - padBottomPx - dp(196f)));
        final ScrollView profileScroll = new ScrollView(ctx) {
            @Override
            protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
                super.onMeasure(
                    widthMeasureSpec,
                    MeasureSpec.makeMeasureSpec(maxListHeightPx, MeasureSpec.AT_MOST));
            }
        };
        profileScroll.setVerticalScrollBarEnabled(true);
        final LinearLayout profileListCol = new LinearLayout(ctx);
        profileListCol.setOrientation(LinearLayout.VERTICAL);

        for (TabletExpressKeys.Profile profile : expressKeysConfig.profiles) {
            final boolean isActive = profile.id.equals(expressKeysConfig.activeProfileId);
            final LinearLayout item = new LinearLayout(ctx);
            item.setOrientation(LinearLayout.HORIZONTAL);
            item.setGravity(Gravity.CENTER_VERTICAL);
            item.setPadding(dp(8f), 0, dp(8f), 0);
            final StudioDrawables.Palette tp = themePalette();
            item.setBackground(StudioDrawables.card(
                ctx, isActive ? StudioDrawables.withAlpha(tp.accent, 0x30) : Color.TRANSPARENT,
                isActive ? StudioDrawables.withAlpha(tp.accent, 0x66) : Color.TRANSPARENT, 9f, isActive ? 0.6f : 0f));

            final TextView nameTv = new TextView(ctx);
            nameTv.setText(profile.name);
            nameTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            nameTv.setTypeface(isActive ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            nameTv.setTextColor(isActive ? Color.WHITE : 0xFFD0D6E2);
            nameTv.setMaxLines(1);
            nameTv.setEllipsize(TextUtils.TruncateAt.END);
            final LinearLayout.LayoutParams ntLp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            ntLp.rightMargin = dp(8f);
            item.addView(nameTv, ntLp);

            final TextView cntTv = new TextView(ctx);
            cntTv.setText(profile.keys.size() + "键");
            cntTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
            cntTv.setFontFeatureSettings("\"tnum\" 1");
            cntTv.setTextColor(isActive ? themePalette().accent : 0xFF7A8396);
            item.addView(cntTv);

            if (isActive) {
                final ImageView chk = UiIcons.decorativeImage(
                    ctx, R.drawable.ic_quiet_check, themePalette().accent, 13f);
                final LinearLayout.LayoutParams chkLp = new LinearLayout.LayoutParams(dp(13f), dp(13f));
                chkLp.leftMargin = dp(8f);
                item.addView(chk, chkLp);
            }
            UiModels.attachPressScale(item);
            item.setOnClickListener(v -> selectProfileById(profile.id));
            final LinearLayout.LayoutParams itemLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(34f));
            itemLp.bottomMargin = dp(4f);
            profileListCol.addView(item, itemLp);
        }
        profileScroll.addView(profileListCol, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(profileScroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        final View div = UiModels.makeHairlineDivider(ctx, 0x16FFFFFF, 0.6f);
        final LinearLayout.LayoutParams dLp = (LinearLayout.LayoutParams) div.getLayoutParams();
        dLp.topMargin = dp(3f);
        dLp.bottomMargin = dp(7f);
        card.addView(div, dLp);

        // Quick "+ 新增场景…" entry
        final boolean canAdd = expressKeysConfig.profiles.size() < TabletExpressKeys.MAX_PROFILES;
        final LinearLayout addBtn = new LinearLayout(ctx);
        addBtn.setOrientation(LinearLayout.HORIZONTAL);
        addBtn.setGravity(Gravity.CENTER_VERTICAL);
        addBtn.setPadding(dp(8f), 0, dp(8f), 0);
        addBtn.setBackground(StudioDrawables.card(
            ctx, canAdd ? 0xFF2A5EC7 : 0x18FFFFFF,
            canAdd ? 0xFF5C92FF : 0x12FFFFFF, 9f, 0.6f));
        addBtn.setEnabled(canAdd);
        addBtn.addView(makePlusIcon(canAdd ? Color.WHITE : 0xFF7A8396),
            UiModels.rightMarginLp(ctx, 7f));
        final TextView addTv = new TextView(ctx);
        addTv.setText(canAdd
            ? "新增场景…"
            : ("已达上限 (" + TabletExpressKeys.MAX_PROFILES + "/" + TabletExpressKeys.MAX_PROFILES + ")"));
        addTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        addTv.setTypeface(Typeface.DEFAULT_BOLD);
        addTv.setTextColor(canAdd ? Color.WHITE : 0xFF7A8396);
        addBtn.addView(addTv);
        if (canAdd) {
            UiModels.attachPressScale(addBtn);
            addBtn.setOnClickListener(v -> openEditor(0, "new_profile"));
        }
        final LinearLayout.LayoutParams abLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(34f));
        abLp.bottomMargin = dp(4f);
        card.addView(addBtn, abLp);

        // "管理与编辑按键…" entry
        final LinearLayout mgrBtn = new LinearLayout(ctx);
        mgrBtn.setOrientation(LinearLayout.HORIZONTAL);
        mgrBtn.setGravity(Gravity.CENTER_VERTICAL);
        mgrBtn.setPadding(dp(8f), 0, dp(8f), 0);
        mgrBtn.setBackground(StudioDrawables.card(ctx, Color.TRANSPARENT, Color.TRANSPARENT, 9f, 0f));
        mgrBtn.addView(UiIcons.decorativeImage(ctx, R.drawable.ic_quiet_edit, themePalette().accent, 13f),
            new LinearLayout.LayoutParams(dp(13f), dp(13f)));
        final TextView mgrTv = new TextView(ctx);
        mgrTv.setText("管理与编辑按键…");
        mgrTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        mgrTv.setTypeface(Typeface.DEFAULT_BOLD);
        mgrTv.setTextColor(themePalette().accent);
        final LinearLayout.LayoutParams mtLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        mtLp.leftMargin = dp(7f);
        mgrBtn.addView(mgrTv, mtLp);
        UiModels.attachPressScale(mgrBtn);
        mgrBtn.setOnClickListener(v -> openEditor(0, "none"));
        card.addView(mgrBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(34f)));

        final FrameLayout.LayoutParams cardLp = new FrameLayout.LayoutParams(
            dp(228f), ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.TOP | (expressKeysOnRight ? Gravity.END : Gravity.START));
        cardLp.topMargin = padTopPx + dp(44f);
        if (expressKeysOnRight) {
            cardLp.rightMargin = padRightPx + dp(96f);
        } else {
            cardLp.leftMargin = padLeftPx + dp(96f);
        }
        popoverHost.addView(card, cardLp);
        UiModels.animatePanelEnter(card, -4f, true);
    }

    private FrameLayout makePlusIcon(int color) {
        final FrameLayout box = new FrameLayout(getContext());
        final int armPx = dp(10f);
        final int thickPx = Math.max(2, dp(1.5f));

        final View hBar = new View(getContext());
        final GradientDrawable hg = new GradientDrawable();
        hg.setColor(color);
        hg.setCornerRadius(2f);
        hBar.setBackground(hg);
        box.addView(hBar, new FrameLayout.LayoutParams(armPx, thickPx, Gravity.CENTER));

        final View vBar = new View(getContext());
        final GradientDrawable vg = new GradientDrawable();
        vg.setColor(color);
        vg.setCornerRadius(2f);
        vBar.setBackground(vg);
        box.addView(vBar, new FrameLayout.LayoutParams(thickPx, armPx, Gravity.CENTER));

        box.setLayoutParams(new LinearLayout.LayoutParams(dp(13f), dp(13f)));
        return box;
    }

    private boolean handleCanvasTouch(MotionEvent event) {
        if (isDisposed || nativeHandle == 0L || pressureModalOpen || editorOpen
                || profilePopoverOpen || canvasView.getWidth() <= 0 || canvasView.getHeight() <= 0) {
            if (!gestureRecognizer.isIdle()) {
                gestureRecognizer.reset(true, gestureListener);
            }
            return false;
        }
        if (PenInputRouter.hasStylusPointer(event)) {
            penRouter.handleTouchEvent(
                nativeHandle, event, canvasView.targetSurfaceRect(), true, canvasView::onPenFeedback);
            gestureRecognizer.recordStylusActivity(
                SystemClock.uptimeMillis(),
                penRouter.getLastNormXOrNegative(),
                penRouter.getLastNormYOrNegative());
            if (penRouter.isPenDown()) {
                gestureRecognizer.notifyPenTipDown(gestureListener);
            }
            return true;
        }
        syncCanvasGestureConfig();
        final float density = Math.max(1f, canvasView.getResources().getDisplayMetrics().density);
        final List<CanvasGestureRecognizer.PointerInput> pointers =
            extractCanvasPointerInputs(event, density);
        gestureRecognizer.processTouchFrame(
            SystemClock.uptimeMillis(),
            canvasView.getWidth() / density,
            canvasView.getHeight() / density,
            pointers,
            true,
            penRouter.isPenInRange(),
            penRouter.isPenDown(),
            penRouter.getLastPenInactiveAtMs(),
            event.getActionMasked() == MotionEvent.ACTION_CANCEL,
            gestureListener);
        return true;
    }

    private boolean handleCanvasHover(MotionEvent event) {
        if (isDisposed || nativeHandle == 0L || pressureModalOpen || editorOpen
                || profilePopoverOpen || canvasView.getWidth() <= 0 || canvasView.getHeight() <= 0) {
            return false;
        }
        if (gestureRecognizer.isActiveTrackpadPanPinch()
                && event.getActionMasked() == MotionEvent.ACTION_HOVER_MOVE) {
            return true;
        }
        return penRouter.handleHoverEvent(
            nativeHandle, event, canvasView.targetSurfaceRect(), true, canvasView::onPenFeedback);
    }

    private int dp(float val) {
        return DeviceLayout.dp(getContext(), val);
    }
}
