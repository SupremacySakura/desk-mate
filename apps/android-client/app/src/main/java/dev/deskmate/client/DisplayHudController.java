package dev.deskmate.client;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.VelocityTracker;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.DecelerateInterpolator;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Full-screen display HUD mirroring HarmonyOS DisplayHudOverlay.ets (T30):
 * - Draggable toggle pill with 1:1 tracking, rubberband overscroll, momentum
 *   edge snap (left/right), and 3.5s idle dimming
 * - Streamlined 5-item default primary pills via MobileWorkspaceModel.HudBarModel:
 *   返回 / 模式 / 旋转 / 悬浮键盘 / 更多
 * - Inline "更多" popover/drawer with capability-filtered secondary actions,
 *   visually separated 断开连接, and "自定义常用栏" / "恢复默认"
 * - Mandatory unhideable safety badges (mic/mute, pen-only, fault retry)
 * - Top-right two-row telemetry capsule with incremental diff updates
 */
final class DisplayHudController {
    interface PrimaryBarListener {
        void onPrimaryActionsChanged(List<MobileWorkspaceModel.HudActionId> actions);
    }

    private static final long IDLE_DIM_DELAY_MS = 3500L;
    private static final float IDLE_DIM_OPACITY = 0.36f;

    private final Context context;
    private final boolean isPhone;
    private final FrameLayout container;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final MobileWorkspaceModel.HudBarModel hudBarModel = new MobileWorkspaceModel.HudBarModel();

    private LinearLayout controlCluster;
    private FrameLayout hudToggleSlot;
    private ImageButton hudToggleBtn;
    private ImageView hudPenBadgeView;
    private View hudMicDotView;
    private TextView hudReturnBtn;
    private TextView hudModeBtn;
    private TextView hudRotateBtn;
    private TextView hudDisplayKeyboardBtn;
    private TextView hudMoreBtn;

    private LinearLayout hudSafetyStrip;
    private LinearLayout hudSafetyMicBadge;
    private View hudSafetyMicDot;
    private TextView hudSafetyMicText;
    private LinearLayout hudSafetyPenBadge;
    private LinearLayout hudSafetyRetryBadge;

    private ScrollView hudMoreDrawer;
    private LinearLayout hudMoreDrawerContent;
    private boolean moreDrawerOpen;
    private boolean customizeBarExpanded;

    private Runnable onOpenModePickerCb;
    private Runnable onSwitchToKeyboardCb;
    private Runnable onToggleShowFpsCb;
    private Runnable onToggleMirrorModeCb;
    private Runnable onTogglePenOnlyModeCb;
    private Runnable onToggleMicMuteCb;
    private Runnable onSendClipboardCb;
    private Runnable onOpenDiagnosticsCb;
    private Runnable onReconnectCb;
    private Runnable onDisconnectCb;
    private PrimaryBarListener primaryBarListener;

    private boolean faultPresent;
    private String faultMessage = "";

    private LinearLayout hudMetricsPill;
    private View hudPillDot;
    private TextView hudTransportValue;
    private View hudTransportDivider;
    private TextView hudFpsValue;
    private TextView hudBitrateValue;
    private TextView hudCodecValue;
    private View hudResDivider;
    private TextView hudResValue;
    private TextView hudDropValue;
    private TextView hudRttValue;
    private TextView hudDecodeValue;
    private View hudBatteryDivider;
    private TextView hudBatteryValue;

    private boolean dockRight;
    private float hudX;
    private float hudY;
    private boolean positionInitialized;
    private boolean isDragging;
    private boolean isIdleDimmed;
    private float dragDownRawX;
    private float dragDownRawY;
    private float dragStartX;
    private float dragStartY;
    private VelocityTracker velocityTracker;

    private int padLeftPx;
    private int padTopPx;
    private int padRightPx;
    private int padBottomPx;

    private Runnable onToggleControlsCallback;

    private boolean hudStateInitialized;
    private boolean lastHudExpanded;
    private boolean lastHudPortrait;
    private boolean lastHudMirrorMode;
    private boolean lastHudDisplayKeyboardActive;
    private boolean lastHudPenOnlyMode;
    private boolean lastHudMicActive;
    private boolean lastHudMicMuted;
    private boolean lastHudSupportsMirror = true;
    private boolean lastHudSupportsClipboard;
    private boolean lastHudShowFps;
    private int lastHudAccent;
    private String lastHudTransport = "";
    private int lastHudFps = -1;
    private int lastHudRxFps = -1;
    private String lastHudBitrateText = "";
    private String lastHudCodec = "";
    private String lastHudRes = "";
    private String lastHudDropText = "";
    private boolean lastHudDropPositive;
    private String lastHudRttText = "";
    private String lastHudDecodeText = "";
    private String lastHudBatteryText = "";

    private final Runnable idleDimTask = () -> {
        if (!lastHudExpanded && !isDragging) {
            isIdleDimmed = true;
            applyClusterAlpha();
        }
    };

    DisplayHudController(Context context, boolean isPhone, FrameLayout container) {
        this.context = context;
        this.isPhone = isPhone;
        this.container = container;
        this.padLeftPx = dp(14f);
        this.padTopPx = dp(10f);
        this.padRightPx = dp(14f);
        this.padBottomPx = dp(10f);
    }

    void setSecondaryCallbacks(Runnable onOpenModePicker,
                               Runnable onOpenDiagnostics,
                               Runnable onReconnect,
                               Runnable onDisconnect,
                               PrimaryBarListener listener) {
        this.onOpenModePickerCb = onOpenModePicker;
        this.onOpenDiagnosticsCb = onOpenDiagnostics;
        this.onReconnectCb = onReconnect;
        this.onDisconnectCb = onDisconnect;
        this.primaryBarListener = listener;
        rebuildMoreDrawerContent();
    }

    void setSavedPrimaryActions(List<MobileWorkspaceModel.HudActionId> actions) {
        if (actions == null || actions.isEmpty()) {
            hudBarModel.resetDefaults();
        } else {
            hudBarModel.customizePrimaryBar(actions);
        }
        rebuildClusterOrder();
        applyPrimaryActionVisibility();
    }

    void setFaultState(boolean faultPresent, String faultMessage) {
        final String msg = faultMessage != null ? faultMessage : "";
        if (this.faultPresent == faultPresent && this.faultMessage.equals(msg)) {
            return;
        }
        this.faultPresent = faultPresent;
        this.faultMessage = msg;
        updateSafetyBadges();
    }

    @SuppressLint("ClickableViewAccessibility")
    void init(Runnable onReturnHome,
              Runnable onSwitchToKeyboard,
              Runnable onToggleDisplayKeyboard,
              Runnable onToggleShowFps,
              Runnable onToggleMirrorMode,
              Runnable onToggleOrientation,
              Runnable onTogglePenOnlyMode,
              Runnable onToggleMicMute,
              Runnable onSendClipboard,
              Runnable onToggleControls) {
        this.onToggleControlsCallback = onToggleControls;
        this.onSwitchToKeyboardCb = onSwitchToKeyboard;
        this.onToggleShowFpsCb = onToggleShowFps;
        this.onToggleMirrorModeCb = onToggleMirrorMode;
        this.onTogglePenOnlyModeCb = onTogglePenOnlyMode;
        this.onToggleMicMuteCb = onToggleMicMute;
        this.onSendClipboardCb = onSendClipboard;
        hudStateInitialized = false;
        positionInitialized = false;
        dockRight = false;
        isDragging = false;
        isIdleDimmed = false;
        moreDrawerOpen = false;
        customizeBarExpanded = false;
        handler.removeCallbacks(idleDimTask);
        container.removeAllViews();

        // 1. Top-right two-row telemetry capsule
        hudMetricsPill = buildTelemetryCapsule();
        final FrameLayout.LayoutParams metricsLp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.TOP | Gravity.END);
        metricsLp.topMargin = padTopPx;
        metricsLp.rightMargin = padRightPx;
        container.addView(hudMetricsPill, metricsLp);

        // 2. Draggable control cluster (5 streamlined primary actions via HudBarModel)
        controlCluster = new LinearLayout(context);
        controlCluster.setOrientation(LinearLayout.HORIZONTAL);
        controlCluster.setGravity(Gravity.CENTER_VERTICAL);

        hudToggleBtn = new ImageButton(context);
        hudToggleBtn.setImageResource(R.drawable.ic_quiet_chevron_right);
        hudToggleBtn.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        hudToggleBtn.setPadding(0, 0, 0, 0);
        hudToggleBtn.setContentDescription("展开显示工具栏");
        UiIcons.tint(hudToggleBtn, StudioDrawables.COLOR_HUD_INK);
        hudToggleBtn.setBackground(StudioDrawables.pill(
            context, StudioDrawables.COLOR_HUD_BG, StudioDrawables.COLOR_HUD_BORDER, 0.8f));

        final int pillPx = pillSizePx();
        hudToggleSlot = new FrameLayout(context);
        hudToggleBtn.setLayoutParams(new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        hudToggleBtn.setOnTouchListener((v, event) -> handleToggleTouch(event));
        hudToggleSlot.addView(hudToggleBtn);

        final int badgePx = dp(9f);
        final int accentNow = StudioDrawables.palette(context).accent;
        hudPenBadgeView = UiIcons.decorativeImage(
            context, R.drawable.ic_quiet_edit, StudioDrawables.withAlpha(accentNow, 0xD9), 9f);
        final FrameLayout.LayoutParams badgeLp = new FrameLayout.LayoutParams(
            badgePx, badgePx, Gravity.BOTTOM | Gravity.END);
        badgeLp.rightMargin = dp(4f);
        badgeLp.bottomMargin = dp(4f);
        hudPenBadgeView.setVisibility(View.GONE);
        hudToggleSlot.addView(hudPenBadgeView, badgeLp);

        final int micDotPx = dp(7f);
        hudMicDotView = new View(context);
        hudMicDotView.setBackground(StudioDrawables.circleDot(0xFF22C55E));
        final FrameLayout.LayoutParams micDotLp = new FrameLayout.LayoutParams(
            micDotPx, micDotPx, Gravity.TOP | Gravity.END);
        micDotLp.rightMargin = dp(4f);
        micDotLp.topMargin = dp(4f);
        hudMicDotView.setVisibility(View.GONE);
        hudToggleSlot.addView(hudMicDotView, micDotLp);

        hudReturnBtn = makeActionPill("返回", R.drawable.ic_quiet_back, 16f, () -> {
            wakeFromIdle();
            setMoreDrawerOpen(false);
            onReturnHome.run();
        });
        hudReturnBtn.setContentDescription("返回首页（保持当前连接）");

        hudModeBtn = makeActionPill("模式", R.drawable.ic_quiet_display, 15f, () -> {
            wakeFromIdle();
            setMoreDrawerOpen(false);
            if (onOpenModePickerCb != null) {
                onOpenModePickerCb.run();
            } else if (onToggleMirrorModeCb != null) {
                onToggleMirrorModeCb.run();
            }
        });
        hudModeBtn.setContentDescription("切换工作模式");

        hudRotateBtn = makeActionPill("旋转", R.drawable.ic_quiet_refresh, 15f, () -> {
            wakeFromIdle();
            onToggleOrientation.run();
        });

        hudDisplayKeyboardBtn = makeActionPill("悬浮键盘", R.drawable.ic_quiet_keyboard, 15f, () -> {
            wakeFromIdle();
            setMoreDrawerOpen(false);
            if (onToggleDisplayKeyboard != null) {
                onToggleDisplayKeyboard.run();
            }
        });
        hudDisplayKeyboardBtn.setContentDescription("展开悬浮键盘（保留当前画面）");

        hudMoreBtn = makeActionPill("更多", R.drawable.ic_quiet_more, 15f, () -> {
            wakeFromIdle();
            setMoreDrawerOpen(!moreDrawerOpen);
        });
        hudMoreBtn.setContentDescription("更多工具与自定义常用栏");

        hudToggleSlot.setLayoutParams(new LinearLayout.LayoutParams(pillPx, pillPx));

        rebuildClusterOrder();
        container.addView(controlCluster, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.TOP | Gravity.START));

        // 3. Mandatory unhideable safety badge strip (always visible regardless of collapse/customization)
        hudSafetyStrip = buildSafetyStrip();
        container.addView(hudSafetyStrip, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.TOP | Gravity.START));

        // 4. Inline "更多" popover/drawer (dynamically clamped maxHeight with visible scrollbar)
        hudMoreDrawer = new ScrollView(context);
        hudMoreDrawer.setVerticalScrollBarEnabled(true);
        hudMoreDrawer.setScrollbarFadingEnabled(false);
        hudMoreDrawer.setScrollBarStyle(View.SCROLLBARS_INSIDE_OVERLAY);
        hudMoreDrawer.setOverScrollMode(View.OVER_SCROLL_IF_CONTENT_SCROLLS);
        hudMoreDrawer.setFillViewport(false);
        hudMoreDrawer.setVisibility(View.GONE);
        hudMoreDrawer.setBackground(StudioDrawables.card(
            context, 0xEC1B1A18, StudioDrawables.COLOR_HUD_BORDER, 16f, 0.9f));
        hudMoreDrawer.setElevation(dp(8f));

        hudMoreDrawerContent = new LinearLayout(context);
        hudMoreDrawerContent.setOrientation(LinearLayout.VERTICAL);
        final int drawerPad = dp(isPhone ? 8f : 10f);
        hudMoreDrawerContent.setPadding(drawerPad, drawerPad, drawerPad, drawerPad);
        hudMoreDrawer.addView(hudMoreDrawerContent, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        final int drawerW = dp(isPhone ? 236f : 264f);
        container.addView(hudMoreDrawer, new FrameLayout.LayoutParams(
            drawerW, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.START));

        rebuildMoreDrawerContent();

        container.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or_, ob) -> {
            if ((r - l) != (or_ - ol) || (b - t) != (ob - ot)) {
                reclampDockedPosition();
            }
        });
        scheduleIdleDim();
    }

    void setSafePadding(int leftPx, int topPx, int rightPx, int bottomPx) {
        padLeftPx = Math.max(dp(14f), leftPx);
        padTopPx = Math.max(dp(10f), topPx);
        padRightPx = Math.max(dp(14f), rightPx);
        padBottomPx = Math.max(dp(10f), bottomPx);
        if (hudMetricsPill != null) {
            final FrameLayout.LayoutParams lp =
                (FrameLayout.LayoutParams) hudMetricsPill.getLayoutParams();
            if (lp != null) {
                lp.topMargin = padTopPx;
                lp.rightMargin = padRightPx;
                hudMetricsPill.setLayoutParams(lp);
            }
        }
        reclampDockedPosition();
    }

    void dispose() {
        handler.removeCallbacks(idleDimTask);
        if (velocityTracker != null) {
            velocityTracker.recycle();
            velocityTracker = null;
        }
    }

    void updatePalette(StudioDrawables.Palette palette) {
        if (palette == null) {
            return;
        }
        lastHudAccent = palette.accent;
        if (hudPillDot != null) {
            hudPillDot.setBackground(StudioDrawables.circleDot(palette.accent));
        }
        if (hudTransportValue != null) {
            hudTransportValue.setTextColor(palette.accent);
        }
        if (hudPenBadgeView != null) {
            UiIcons.tint(hudPenBadgeView, StudioDrawables.withAlpha(palette.accent, 0xD9));
        }
        styleDisplayKeyboardPill(lastHudDisplayKeyboardActive);
        styleMorePill(moreDrawerOpen);
        updateSafetyBadges();
        rebuildMoreDrawerContent();
    }

    private static String transportShortLabel(String transport) {
        if (transport == null) {
            return "";
        }
        if ("lan_usb_ip_udp_fec".equals(transport) || "usb_ip_udp_fec".equals(transport)) {
            return "USB-IP UDP";
        }
        if ("lan_usb_ip_tcp".equals(transport) || "usb_ip_tcp".equals(transport)) {
            return "USB-IP TCP";
        }
        if ("lan_udp".equals(transport) || "lan_udp_fec".equals(transport)) {
            return "Wi-Fi UDP";
        }
        if ("lan_tcp".equals(transport)) {
            return "Wi-Fi TCP";
        }
        if ("lan_connecting".equals(transport)) {
            return "Wi-Fi 连接中";
        }
        return LanClientPolicy.formatHudTransportLabel(transport);
    }

    void update(boolean controlsExpanded,
                boolean isPortrait,
                boolean isMirrorMode,
                boolean displayKeyboardActive,
                boolean hostSupportsMirrorDisplay,
                boolean hostSupportsClipboardSync,
                boolean penOnlyMode,
                boolean micActive,
                boolean micMuted,
                boolean showFps,
                String activeTransport,
                int fps,
                int rxFps,
                double bitrateMbps,
                String activeCodec,
                String activeResolution,
                double dropRatePct,
                double linkRttMs,
                double decodeAvgMs,
                int batteryLevel) {
        final StudioDrawables.Palette tp = StudioDrawables.palette(context);
        final String transport = activeTransport != null ? activeTransport : "usb";
        final boolean isLan = LanClientPolicy.isLanTransport(transport)
            || "lan_connecting".equals(transport);
        final String transportText = isLan ? transportShortLabel(transport) : "";
        final String bitrateText = String.format(Locale.US, "%.1f", bitrateMbps);
        final String codecText = !activeCodec.isEmpty() ? activeCodec : "--";
        final String dropText = isLan
            ? String.format(Locale.US, "丢包 %.2f%%", dropRatePct)
            : String.format(Locale.US, "丢帧 %.2f%%", dropRatePct);
        final boolean dropPositive = dropRatePct > 0.0;
        final String rttText = isLan
            ? (linkRttMs >= 0.0 ? String.format(Locale.US, "RTT %.1f ms", linkRttMs) : "RTT --")
            : (linkRttMs >= 0.0 ? String.format(Locale.US, "链路 %.1f ms", linkRttMs) : "链路 --");
        final String decodeText = decodeAvgMs >= 0.0
            ? String.format(Locale.US, "解码 %.2f ms", decodeAvgMs)
            : "解码 --";
        final String batteryText = batteryLevel >= 0 ? ("电量 " + batteryLevel + "%") : "";
        if (hudStateInitialized &&
            controlsExpanded == lastHudExpanded &&
            isPortrait == lastHudPortrait &&
            isMirrorMode == lastHudMirrorMode &&
            displayKeyboardActive == lastHudDisplayKeyboardActive &&
            hostSupportsMirrorDisplay == lastHudSupportsMirror &&
            hostSupportsClipboardSync == lastHudSupportsClipboard &&
            penOnlyMode == lastHudPenOnlyMode &&
            micActive == lastHudMicActive &&
            micMuted == lastHudMicMuted &&
            showFps == lastHudShowFps &&
            tp.accent == lastHudAccent &&
            transportText.equals(lastHudTransport) &&
            fps == lastHudFps &&
            rxFps == lastHudRxFps &&
            bitrateText.equals(lastHudBitrateText) &&
            codecText.equals(lastHudCodec) &&
            activeResolution.equals(lastHudRes) &&
            dropText.equals(lastHudDropText) &&
            dropPositive == lastHudDropPositive &&
            rttText.equals(lastHudRttText) &&
            decodeText.equals(lastHudDecodeText) &&
            batteryText.equals(lastHudBatteryText)) {
            return;
        }
        if (!hudStateInitialized || tp.accent != lastHudAccent) {
            if (hudPillDot != null) {
                hudPillDot.setBackground(StudioDrawables.circleDot(tp.accent));
            }
            if (hudTransportValue != null) {
                hudTransportValue.setTextColor(tp.accent);
            }
            if (hudPenBadgeView != null) {
                UiIcons.tint(hudPenBadgeView, StudioDrawables.withAlpha(tp.accent, 0xD9));
            }
        }
        if (!hudStateInitialized || isPortrait != lastHudPortrait) {
            hudRotateBtn.setText(isPortrait ? "转横屏" : "转竖屏");
            hudRotateBtn.setContentDescription(isPortrait ? "切换为横屏副屏" : "切换为竖屏副屏");
        }
        if (!hudStateInitialized || isMirrorMode != lastHudMirrorMode || tp.accent != lastHudAccent) {
            if (hudModeBtn != null) {
                hudModeBtn.setText(isMirrorMode ? "模式·镜像" : "模式");
            }
        }
        if (!hudStateInitialized || displayKeyboardActive != lastHudDisplayKeyboardActive
            || tp.accent != lastHudAccent) {
            styleDisplayKeyboardPill(displayKeyboardActive);
        }
        if (!hudStateInitialized || controlsExpanded != lastHudExpanded ||
            penOnlyMode != lastHudPenOnlyMode) {
            if (hudPenBadgeView != null) {
                hudPenBadgeView.setVisibility(
                    (penOnlyMode && !controlsExpanded) ? View.VISIBLE : View.GONE);
            }
        }
        if (!hudStateInitialized || controlsExpanded != lastHudExpanded ||
            micActive != lastHudMicActive || micMuted != lastHudMicMuted) {
            if (hudMicDotView != null) {
                hudMicDotView.setBackground(StudioDrawables.circleDot(
                    micMuted ? 0xFF94A3B8 : 0xFF22C55E));
                hudMicDotView.setVisibility(
                    (micActive && !controlsExpanded) ? View.VISIBLE : View.GONE);
            }
        }
        if (!hudStateInitialized || controlsExpanded != lastHudExpanded ||
            isMirrorMode != lastHudMirrorMode ||
            hostSupportsMirrorDisplay != lastHudSupportsMirror ||
            hostSupportsClipboardSync != lastHudSupportsClipboard ||
            micActive != lastHudMicActive) {
            lastHudExpanded = controlsExpanded;
            if (controlsExpanded) {
                wakeFromIdle();
            } else {
                setMoreDrawerOpen(false);
                scheduleIdleDim();
            }
            final boolean animate = hudStateInitialized && UiModels.areAnimationsEnabled(context);
            final float targetRotation = chevronRotationAngle();
            hudToggleBtn.setContentDescription(controlsExpanded ? "收起显示工具栏" : "展开显示工具栏");
            final List<MobileWorkspaceModel.HudActionId> activePrimary = hudBarModel.primaryActions();
            final MobileWorkspaceModel.HudActionId[] actionIds = new MobileWorkspaceModel.HudActionId[] {
                MobileWorkspaceModel.HudActionId.RETURN_HOME,
                MobileWorkspaceModel.HudActionId.WORK_MODE,
                MobileWorkspaceModel.HudActionId.ROTATE,
                MobileWorkspaceModel.HudActionId.FLOATING_KEYBOARD,
                MobileWorkspaceModel.HudActionId.MORE
            };
            final View[] expandableBtns = new View[] {
                hudReturnBtn, hudModeBtn, hudRotateBtn, hudDisplayKeyboardBtn, hudMoreBtn
            };
            if (animate) {
                hudToggleBtn.animate().rotation(targetRotation)
                    .setDuration(180L)
                    .setInterpolator(new DecelerateInterpolator())
                    .start();
                for (int idx = 0; idx < expandableBtns.length; idx++) {
                    final View btn = expandableBtns[idx];
                    final boolean allowed = activePrimary.contains(actionIds[idx])
                        && (actionIds[idx] != MobileWorkspaceModel.HudActionId.ROTATE || !isMirrorMode);
                    final boolean showBtn = controlsExpanded && allowed;
                    if (showBtn) {
                        btn.setVisibility(View.VISIBLE);
                        btn.setAlpha(0f);
                        btn.setScaleX(0.94f);
                        btn.setScaleY(0.94f);
                        btn.animate().alpha(1f).scaleX(1f).scaleY(1f)
                            .setDuration(180L)
                            .setInterpolator(new DecelerateInterpolator())
                            .withEndAction(null)
                            .start();
                    } else {
                        btn.animate().alpha(0f).scaleX(0.94f).scaleY(0.94f)
                            .setDuration(130L)
                            .setInterpolator(new DecelerateInterpolator())
                            .withEndAction(() -> {
                                btn.setVisibility(View.GONE);
                                btn.setAlpha(1f);
                                btn.setScaleX(1f);
                                btn.setScaleY(1f);
                                applyClusterPosition();
                            })
                            .start();
                    }
                }
            } else {
                hudToggleBtn.setRotation(targetRotation);
                for (int idx = 0; idx < expandableBtns.length; idx++) {
                    final View btn = expandableBtns[idx];
                    final boolean allowed = activePrimary.contains(actionIds[idx])
                        && (actionIds[idx] != MobileWorkspaceModel.HudActionId.ROTATE || !isMirrorMode);
                    btn.setAlpha(1f);
                    btn.setScaleX(1f);
                    btn.setScaleY(1f);
                    btn.setVisibility((controlsExpanded && allowed) ? View.VISIBLE : View.GONE);
                }
            }
            controlCluster.post(this::applyClusterPosition);
        }
        if (!hudStateInitialized || showFps != lastHudShowFps) {
            lastHudShowFps = showFps;
            hudMetricsPill.setVisibility(showFps ? View.VISIBLE : View.GONE);
            reclampDockedPosition();
        }
        if (showFps) {
            if (!hudStateInitialized || !lastHudShowFps || !transportText.equals(lastHudTransport)) {
                if (!transportText.isEmpty()) {
                    hudTransportValue.setVisibility(View.VISIBLE);
                    hudTransportDivider.setVisibility(View.VISIBLE);
                    hudTransportValue.setText(transportText);
                } else {
                    hudTransportValue.setVisibility(View.GONE);
                    hudTransportDivider.setVisibility(View.GONE);
                }
            }
            if (!hudStateInitialized || !lastHudShowFps || fps != lastHudFps || rxFps != lastHudRxFps) {
                hudFpsValue.setText("Rx " + rxFps + " / Rd " + fps);
            }
            if (!hudStateInitialized || !lastHudShowFps || !bitrateText.equals(lastHudBitrateText)) {
                hudBitrateValue.setText(bitrateText);
            }
            if (!hudStateInitialized || !lastHudShowFps || !codecText.equals(lastHudCodec)) {
                hudCodecValue.setText(codecText);
            }
            if (!hudStateInitialized || !lastHudShowFps || !activeResolution.equals(lastHudRes)) {
                if (!activeResolution.isEmpty()) {
                    hudResDivider.setVisibility(View.VISIBLE);
                    hudResValue.setVisibility(View.VISIBLE);
                    hudResValue.setText(activeResolution);
                } else {
                    hudResDivider.setVisibility(View.GONE);
                    hudResValue.setVisibility(View.GONE);
                }
            }
            if (!hudStateInitialized || !lastHudShowFps
                || !dropText.equals(lastHudDropText) || dropPositive != lastHudDropPositive) {
                hudDropValue.setText(dropText);
                hudDropValue.setTextColor(dropPositive
                    ? StudioDrawables.COLOR_HUD_DROP
                    : StudioDrawables.COLOR_HUD_SECONDARY);
            }
            if (!hudStateInitialized || !lastHudShowFps || !rttText.equals(lastHudRttText)) {
                hudRttValue.setText(rttText);
            }
            if (!hudStateInitialized || !lastHudShowFps || !decodeText.equals(lastHudDecodeText)) {
                hudDecodeValue.setText(decodeText);
            }
            if (!hudStateInitialized || !lastHudShowFps || !batteryText.equals(lastHudBatteryText)) {
                if (!batteryText.isEmpty()) {
                    hudBatteryDivider.setVisibility(View.VISIBLE);
                    hudBatteryValue.setVisibility(View.VISIBLE);
                    hudBatteryValue.setText(batteryText);
                } else {
                    hudBatteryDivider.setVisibility(View.GONE);
                    hudBatteryValue.setVisibility(View.GONE);
                }
            }
        }
        hudStateInitialized = true;
        lastHudExpanded = controlsExpanded;
        lastHudPortrait = isPortrait;
        lastHudMirrorMode = isMirrorMode;
        lastHudDisplayKeyboardActive = displayKeyboardActive;
        lastHudSupportsMirror = hostSupportsMirrorDisplay;
        lastHudSupportsClipboard = hostSupportsClipboardSync;
        lastHudPenOnlyMode = penOnlyMode;
        lastHudMicActive = micActive;
        lastHudMicMuted = micMuted;
        lastHudShowFps = showFps;
        lastHudAccent = tp.accent;
        lastHudTransport = transportText;
        lastHudFps = fps;
        lastHudRxFps = rxFps;
        lastHudBitrateText = bitrateText;
        lastHudCodec = codecText;
        lastHudRes = activeResolution;
        lastHudDropText = dropText;
        lastHudDropPositive = dropPositive;
        lastHudRttText = rttText;
        lastHudDecodeText = decodeText;
        lastHudBatteryText = batteryText;
        updateSafetyBadges();
        if (moreDrawerOpen) {
            rebuildMoreDrawerContent();
        }
    }

    private boolean handleToggleTouch(MotionEvent event) {
        final int action = event.getActionMasked();
        switch (action) {
            case MotionEvent.ACTION_DOWN:
                wakeFromIdle();
                dragDownRawX = event.getRawX();
                dragDownRawY = event.getRawY();
                dragStartX = hudX;
                dragStartY = hudY;
                isDragging = false;
                if (velocityTracker != null) {
                    velocityTracker.recycle();
                }
                velocityTracker = VelocityTracker.obtain();
                velocityTracker.addMovement(event);
                return true;

            case MotionEvent.ACTION_MOVE:
                if (velocityTracker != null) {
                    velocityTracker.addMovement(event);
                }
                final float dx = event.getRawX() - dragDownRawX;
                final float dy = event.getRawY() - dragDownRawY;
                if (!isDragging && Math.hypot(dx, dy) >= dp(6f)) {
                    isDragging = true;
                    if (lastHudExpanded && onToggleControlsCallback != null) {
                        onToggleControlsCallback.run();
                    }
                }
                if (isDragging) {
                    final int w = container.getWidth();
                    final int h = container.getHeight();
                    if (w > 0 && h > 0) {
                        final float maxX = Math.max(padLeftPx, w - padRightPx - pillSizePx());
                        final float maxY = Math.max(padTopPx, h - padBottomPx - pillSizePx());
                        final float rawX = dragStartX + dx;
                        final float rawY = dragStartY + dy;
                        final float rbDim = dp(90f);
                        if (rawX < padLeftPx) {
                            hudX = padLeftPx + UiModels.rubberbandOffset(rawX - padLeftPx, rbDim, 0.45f);
                        } else if (rawX > maxX) {
                            hudX = maxX + UiModels.rubberbandOffset(rawX - maxX, rbDim, 0.45f);
                        } else {
                            hudX = rawX;
                        }
                        if (rawY < padTopPx) {
                            hudY = padTopPx + UiModels.rubberbandOffset(rawY - padTopPx, rbDim, 0.45f);
                        } else if (rawY > maxY) {
                            hudY = maxY + UiModels.rubberbandOffset(rawY - maxY, rbDim, 0.45f);
                        } else {
                            hudY = rawY;
                        }
                        applyClusterPosition();
                    }
                }
                return true;

            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                float vx = 0f;
                float vy = 0f;
                if (velocityTracker != null) {
                    velocityTracker.addMovement(event);
                    velocityTracker.computeCurrentVelocity(1000);
                    vx = velocityTracker.getXVelocity();
                    vy = velocityTracker.getYVelocity();
                    velocityTracker.recycle();
                    velocityTracker = null;
                }
                if (isDragging) {
                    finishDrag(vx, vy);
                } else if (action == MotionEvent.ACTION_UP && onToggleControlsCallback != null) {
                    onToggleControlsCallback.run();
                } else {
                    scheduleIdleDim();
                }
                return true;
            default:
                return false;
        }
    }

    private void finishDrag(float vxPxPerSec, float vyPxPerSec) {
        isDragging = false;
        final int w = container.getWidth();
        final int h = container.getHeight();
        if (w <= 0 || h <= 0) {
            scheduleIdleDim();
            return;
        }
        // Momentum projection (~140ms)
        final float projX = hudX + vxPxPerSec * 0.14f;
        final float projY = hudY + vyPxPerSec * 0.14f;
        final boolean nextRight = (projX + pillSizePx() * 0.5f) >= (w * 0.5f);
        final float targetX = nextRight
            ? Math.max(padLeftPx, w - padRightPx - pillSizePx())
            : padLeftPx;
        final float minY = minYForSide(nextRight);
        final float maxY = Math.max(padTopPx, h - padBottomPx - pillSizePx());
        final float targetY = Math.min(maxY, Math.max(minY, projY));

        final boolean sideChanged = (nextRight != dockRight);
        dockRight = nextRight;
        if (sideChanged) {
            rebuildClusterOrder();
            hudToggleBtn.setRotation(chevronRotationAngle());
        }
        hudX = targetX;
        hudY = targetY;

        if (UiModels.areAnimationsEnabled(context)) {
            final float endTx = targetTranslationX();
            controlCluster.animate()
                .translationX(endTx)
                .translationY(hudY)
                .setDuration(240L)
                .setInterpolator(new DecelerateInterpolator(1.6f))
                .start();
        } else {
            applyClusterPosition();
        }
        scheduleIdleDim();
    }

    private void rebuildClusterOrder() {
        if (controlCluster == null) {
            return;
        }
        controlCluster.removeAllViews();
        final int gap = dp(8f);
        final List<MobileWorkspaceModel.HudActionId> primary = hudBarModel.primaryActions();
        final List<View> orderedViews = new ArrayList<>(primary.size());
        for (int i = 0; i < primary.size(); i++) {
            final View v = viewForAction(primary.get(i));
            if (v != null) {
                orderedViews.add(v);
            }
        }
        if (!dockRight) {
            controlCluster.addView(hudToggleSlot, withRightMargin(pillSizePx(), pillSizePx(), gap));
            for (int i = 0; i < orderedViews.size(); i++) {
                controlCluster.addView(orderedViews.get(i),
                    withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(),
                        i + 1 < orderedViews.size() ? gap : 0));
            }
        } else {
            for (int i = orderedViews.size() - 1; i >= 0; i--) {
                controlCluster.addView(orderedViews.get(i),
                    withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            }
            controlCluster.addView(hudToggleSlot, withRightMargin(pillSizePx(), pillSizePx(), 0));
        }
    }

    private View viewForAction(MobileWorkspaceModel.HudActionId id) {
        if (id == null) {
            return null;
        }
        switch (id) {
            case RETURN_HOME:
                return hudReturnBtn;
            case WORK_MODE:
                return hudModeBtn;
            case ROTATE:
                return hudRotateBtn;
            case FLOATING_KEYBOARD:
                return hudDisplayKeyboardBtn;
            case MORE:
                return hudMoreBtn;
            default:
                return null;
        }
    }

    private void applyPrimaryActionVisibility() {
        final List<MobileWorkspaceModel.HudActionId> activePrimary = hudBarModel.primaryActions();
        final MobileWorkspaceModel.HudActionId[] actionIds = new MobileWorkspaceModel.HudActionId[] {
            MobileWorkspaceModel.HudActionId.RETURN_HOME,
            MobileWorkspaceModel.HudActionId.WORK_MODE,
            MobileWorkspaceModel.HudActionId.ROTATE,
            MobileWorkspaceModel.HudActionId.FLOATING_KEYBOARD,
            MobileWorkspaceModel.HudActionId.MORE
        };
        final View[] views = new View[] {
            hudReturnBtn, hudModeBtn, hudRotateBtn, hudDisplayKeyboardBtn, hudMoreBtn
        };
        for (int i = 0; i < views.length; i++) {
            if (views[i] == null) {
                continue;
            }
            final boolean allowed = activePrimary.contains(actionIds[i])
                && (actionIds[i] != MobileWorkspaceModel.HudActionId.ROTATE || !lastHudMirrorMode);
            views[i].setVisibility((lastHudExpanded && allowed) ? View.VISIBLE : View.GONE);
        }
        if (controlCluster != null) {
            controlCluster.post(this::applyClusterPosition);
        }
    }

    private void setMoreDrawerOpen(boolean open) {
        if (moreDrawerOpen == open && hudMoreDrawer != null) {
            return;
        }
        moreDrawerOpen = open;
        styleMorePill(open);
        if (hudMoreDrawer == null) {
            return;
        }
        if (open) {
            rebuildMoreDrawerContent();
            hudMoreDrawer.scrollTo(0, 0);
            positionMoreDrawer(true);
            hudMoreDrawer.setVisibility(View.VISIBLE);
            if (UiModels.areAnimationsEnabled(context)) {
                final int drawerW = dp(isPhone ? 236f : 264f);
                hudMoreDrawer.setAlpha(0f);
                hudMoreDrawer.setScaleX(0.95f);
                hudMoreDrawer.setScaleY(0.95f);
                hudMoreDrawer.setPivotX(dockRight ? drawerW : 0f);
                hudMoreDrawer.setPivotY(0f);
                hudMoreDrawer.animate().alpha(1f).scaleX(1f).scaleY(1f)
                    .setDuration(180L)
                    .setInterpolator(new DecelerateInterpolator())
                    .start();
            } else {
                hudMoreDrawer.setAlpha(1f);
                hudMoreDrawer.setScaleX(1f);
                hudMoreDrawer.setScaleY(1f);
            }
        } else {
            customizeBarExpanded = false;
            if (UiModels.areAnimationsEnabled(context)) {
                hudMoreDrawer.animate().alpha(0f).scaleX(0.95f).scaleY(0.95f)
                    .setDuration(130L)
                    .setInterpolator(new DecelerateInterpolator())
                    .withEndAction(() -> {
                        if (!moreDrawerOpen) {
                            hudMoreDrawer.setVisibility(View.GONE);
                        }
                    })
                    .start();
            } else {
                hudMoreDrawer.setVisibility(View.GONE);
            }
        }
    }

    private LinearLayout buildSafetyStrip() {
        final LinearLayout strip = new LinearLayout(context);
        strip.setOrientation(LinearLayout.HORIZONTAL);
        strip.setGravity(Gravity.CENTER_VERTICAL);

        hudSafetyMicBadge = new LinearLayout(context);
        hudSafetyMicBadge.setOrientation(LinearLayout.HORIZONTAL);
        hudSafetyMicBadge.setGravity(Gravity.CENTER_VERTICAL);
        hudSafetyMicBadge.setClickable(true);
        hudSafetyMicBadge.setFocusable(true);
        hudSafetyMicBadge.setPadding(dp(9f), dp(4f), dp(9f), dp(4f));
        hudSafetyMicBadge.setBackground(StudioDrawables.pill(
            context, 0xCC123023, 0x8022C55E, 0.8f));
        hudSafetyMicDot = new View(context);
        hudSafetyMicDot.setBackground(StudioDrawables.circleDot(0xFF22C55E));
        final LinearLayout.LayoutParams dLp = new LinearLayout.LayoutParams(dp(6.5f), dp(6.5f));
        dLp.rightMargin = dp(5f);
        hudSafetyMicBadge.addView(hudSafetyMicDot, dLp);
        hudSafetyMicText = new TextView(context);
        hudSafetyMicText.setText("收音中");
        hudSafetyMicText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        hudSafetyMicText.setTypeface(Typeface.DEFAULT_BOLD);
        hudSafetyMicText.setTextColor(0xFF86EFAC);
        hudSafetyMicBadge.addView(hudSafetyMicText);
        hudSafetyMicBadge.setOnClickListener(v -> {
            if (onToggleMicMuteCb != null) onToggleMicMuteCb.run();
        });
        hudSafetyMicBadge.setVisibility(View.GONE);
        strip.addView(hudSafetyMicBadge, withRightMargin(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, dp(6f)));

        hudSafetyPenBadge = new LinearLayout(context);
        hudSafetyPenBadge.setOrientation(LinearLayout.HORIZONTAL);
        hudSafetyPenBadge.setGravity(Gravity.CENTER_VERTICAL);
        hudSafetyPenBadge.setClickable(true);
        hudSafetyPenBadge.setFocusable(true);
        hudSafetyPenBadge.setPadding(dp(9f), dp(4f), dp(9f), dp(4f));
        hudSafetyPenBadge.setBackground(StudioDrawables.pill(
            context, StudioDrawables.COLOR_HUD_BG, StudioDrawables.COLOR_HUD_BORDER, 0.8f));
        final ImageView penIv = UiIcons.decorativeImage(
            context, R.drawable.ic_quiet_edit, StudioDrawables.COLOR_HUD_INK, 12f);
        final LinearLayout.LayoutParams pLp = new LinearLayout.LayoutParams(dp(12f), dp(12f));
        pLp.rightMargin = dp(4f);
        hudSafetyPenBadge.addView(penIv, pLp);
        final TextView penTv = new TextView(context);
        penTv.setText("仅笔");
        penTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        penTv.setTypeface(Typeface.DEFAULT_BOLD);
        penTv.setTextColor(StudioDrawables.COLOR_HUD_INK);
        hudSafetyPenBadge.addView(penTv);
        hudSafetyPenBadge.setOnClickListener(v -> {
            if (onTogglePenOnlyModeCb != null) onTogglePenOnlyModeCb.run();
        });
        hudSafetyPenBadge.setVisibility(View.GONE);
        strip.addView(hudSafetyPenBadge, withRightMargin(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, dp(6f)));

        hudSafetyRetryBadge = new LinearLayout(context);
        hudSafetyRetryBadge.setOrientation(LinearLayout.HORIZONTAL);
        hudSafetyRetryBadge.setGravity(Gravity.CENTER_VERTICAL);
        hudSafetyRetryBadge.setClickable(true);
        hudSafetyRetryBadge.setFocusable(true);
        hudSafetyRetryBadge.setPadding(dp(9f), dp(4f), dp(9f), dp(4f));
        hudSafetyRetryBadge.setBackground(StudioDrawables.pill(
            context, 0xD9451A03, 0x99F59E0B, 0.8f));
        final ImageView warnIv = UiIcons.decorativeImage(
            context, R.drawable.ic_quiet_warning, 0xFFFCD34D, 12f);
        final LinearLayout.LayoutParams wLp = new LinearLayout.LayoutParams(dp(12f), dp(12f));
        wLp.rightMargin = dp(4f);
        hudSafetyRetryBadge.addView(warnIv, wLp);
        final TextView retryTv = new TextView(context);
        retryTv.setText("立即重试");
        retryTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        retryTv.setTypeface(Typeface.DEFAULT_BOLD);
        retryTv.setTextColor(0xFFFCD34D);
        hudSafetyRetryBadge.addView(retryTv);
        hudSafetyRetryBadge.setOnClickListener(v -> {
            if (onReconnectCb != null) onReconnectCb.run();
        });
        hudSafetyRetryBadge.setVisibility(View.GONE);
        strip.addView(hudSafetyRetryBadge, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return strip;
    }

    private void updateSafetyBadges() {
        if (hudSafetyStrip == null) {
            return;
        }
        final MobileWorkspaceModel.HudSafetyState safety =
            new MobileWorkspaceModel.HudSafetyState(
                lastHudMicActive, lastHudMicMuted, false, lastHudPenOnlyMode,
                faultPresent, faultMessage);
        final List<MobileWorkspaceModel.HudSafetyBadge> badges =
            hudBarModel.visibleSafetyBadges(safety);

        final boolean showMic = badges.contains(MobileWorkspaceModel.HudSafetyBadge.MIC_STATUS_AND_MUTE);
        hudSafetyMicBadge.setVisibility(showMic ? View.VISIBLE : View.GONE);
        if (showMic) {
            hudSafetyMicBadge.setBackground(StudioDrawables.pill(
                context,
                lastHudMicMuted ? StudioDrawables.COLOR_HUD_BG : 0xCC123023,
                lastHudMicMuted ? StudioDrawables.COLOR_HUD_BORDER : 0x8022C55E,
                0.8f));
            hudSafetyMicDot.setBackground(StudioDrawables.circleDot(
                lastHudMicMuted ? 0xFF94A3B8 : 0xFF22C55E));
            hudSafetyMicText.setText(lastHudMicMuted ? "麦已静音" : "收音中");
            hudSafetyMicText.setTextColor(
                lastHudMicMuted ? StudioDrawables.COLOR_HUD_SECONDARY : 0xFF86EFAC);
        }

        hudSafetyPenBadge.setVisibility(
            badges.contains(MobileWorkspaceModel.HudSafetyBadge.PEN_PALM_REJECTION)
                ? View.VISIBLE : View.GONE);
        hudSafetyRetryBadge.setVisibility(
            badges.contains(MobileWorkspaceModel.HudSafetyBadge.DIRECT_RETRY)
                ? View.VISIBLE : View.GONE);
        positionSafetyStrip();
    }

    private void rebuildMoreDrawerContent() {
        if (hudMoreDrawerContent == null) {
            return;
        }
        hudMoreDrawerContent.removeAllViews();
        final StudioDrawables.Palette tp = StudioDrawables.palette(context);

        final TextView hdr = new TextView(context);
        hdr.setText("更多工具");
        hdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 11f : 11.5f);
        hdr.setTypeface(Typeface.DEFAULT_BOLD);
        hdr.setTextColor(StudioDrawables.COLOR_HUD_MUTED);
        hdr.setPadding(dp(6f), dp(isPhone ? 1f : 2f), dp(6f), dp(isPhone ? 4f : 6f));
        hudMoreDrawerContent.addView(hdr);

        final MobileWorkspaceModel.HudCapabilities caps = new MobileWorkspaceModel.HudCapabilities(
            false, false, false, false,
            true, false,
            lastHudMicActive, lastHudMicActive ? "" : "可在「音频与协同」或 Vibe 面板开启",
            lastHudSupportsClipboard, lastHudSupportsClipboard ? "" : "",
            true, true, true, true);
        final List<MobileWorkspaceModel.HudMoreItem> items = hudBarModel.buildMoreDrawer(caps);

        // Mirror / Extend toggle (when supported)
        if (lastHudSupportsMirror) {
            hudMoreDrawerContent.addView(makeDrawerRow(
                lastHudMirrorMode ? "切换为扩展副屏" : "切换为镜像主屏",
                R.drawable.ic_quiet_display,
                StudioDrawables.COLOR_HUD_INK,
                lastHudMirrorMode ? "当前：镜像主屏" : "当前：扩展副屏",
                true, () -> {
                    setMoreDrawerOpen(false);
                    if (onToggleMirrorModeCb != null) onToggleMirrorModeCb.run();
                }));
        }

        // Trackpad mode (explicitly distinct non-video mode from 悬浮键盘)
        hudMoreDrawerContent.addView(makeDrawerRow(
            "触控板模式",
            R.drawable.ic_quiet_touch,
            StudioDrawables.COLOR_HUD_INK,
            "切至无视频键鼠操控（与悬浮键盘不同）",
            true, () -> {
                setMoreDrawerOpen(false);
                if (onSwitchToKeyboardCb != null) onSwitchToKeyboardCb.run();
            }));

        for (int i = 0; i < items.size(); i++) {
            final MobileWorkspaceModel.HudMoreItem item = items.get(i);
            if ("pen_only_palm_rejection".equals(item.id)) {
                hudMoreDrawerContent.addView(makeDrawerRow(
                    lastHudPenOnlyMode ? "关闭仅笔防误触" : "开启仅笔防误触",
                    R.drawable.ic_quiet_edit,
                    lastHudPenOnlyMode ? tp.accent : StudioDrawables.COLOR_HUD_INK,
                    lastHudPenOnlyMode ? "已启用手掌屏蔽" : "手写笔绘画时屏蔽手掌误触",
                    true, () -> {
                        if (onTogglePenOnlyModeCb != null) onTogglePenOnlyModeCb.run();
                    }));
            } else if ("mic".equals(item.id)) {
                hudMoreDrawerContent.addView(makeDrawerRow(
                    item.executable ? (lastHudMicMuted ? "取消麦克风静音" : "静音麦克风") : "麦克风",
                    lastHudMicMuted ? R.drawable.ic_quiet_audio_off : R.drawable.ic_quiet_audio,
                    item.executable ? StudioDrawables.COLOR_HUD_INK : StudioDrawables.COLOR_HUD_MUTED,
                    item.executable ? (lastHudMicMuted ? "当前已静音" : "当前正在前台收音") : item.unlockHint,
                    item.executable, () -> {
                        if (item.executable && onToggleMicMuteCb != null) {
                            onToggleMicMuteCb.run();
                        }
                    }));
            } else if ("clipboard".equals(item.id)) {
                hudMoreDrawerContent.addView(makeDrawerRow(
                    "发送剪贴板至电脑",
                    R.drawable.ic_quiet_copy,
                    StudioDrawables.COLOR_HUD_INK,
                    "",
                    true, () -> {
                        setMoreDrawerOpen(false);
                        if (onSendClipboardCb != null) onSendClipboardCb.run();
                    }));
            } else if ("perf_overlay".equals(item.id)) {
                hudMoreDrawerContent.addView(makeDrawerRow(
                    lastHudShowFps ? "隐藏性能胶囊" : "显示性能胶囊",
                    R.drawable.ic_quiet_performance,
                    lastHudShowFps ? tp.accent : StudioDrawables.COLOR_HUD_INK,
                    "帧率、码率、丢帧与解码耗时",
                    true, () -> {
                        if (onToggleShowFpsCb != null) onToggleShowFpsCb.run();
                    }));
            } else if ("connection_diagnostics".equals(item.id)) {
                hudMoreDrawerContent.addView(makeDrawerRow(
                    "连接诊断",
                    R.drawable.ic_quiet_diagnostics,
                    StudioDrawables.COLOR_HUD_INK,
                    "",
                    true, () -> {
                        setMoreDrawerOpen(false);
                        if (onOpenDiagnosticsCb != null) onOpenDiagnosticsCb.run();
                    }));
            } else if ("reconnect".equals(item.id)) {
                hudMoreDrawerContent.addView(makeDrawerRow(
                    "重新连接",
                    R.drawable.ic_quiet_reconnect,
                    StudioDrawables.COLOR_HUD_INK,
                    "",
                    true, () -> {
                        setMoreDrawerOpen(false);
                        if (onReconnectCb != null) onReconnectCb.run();
                    }));
            }
        }

        // Customize primary bar section
        final View div1 = new View(context);
        div1.setBackgroundColor(StudioDrawables.COLOR_HUD_DIVIDER);
        final LinearLayout.LayoutParams d1Lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, Math.max(1, dp(0.8f)));
        d1Lp.topMargin = dp(isPhone ? 4f : 6f);
        d1Lp.bottomMargin = dp(isPhone ? 4f : 6f);
        hudMoreDrawerContent.addView(div1, d1Lp);

        hudMoreDrawerContent.addView(makeDrawerRow(
            customizeBarExpanded ? "收起常用栏自定义" : "自定义常用栏",
            R.drawable.ic_quiet_settings,
            StudioDrawables.COLOR_HUD_INK,
            "「更多」与安全状态徽章不可隐藏",
            true, () -> {
                customizeBarExpanded = !customizeBarExpanded;
                rebuildMoreDrawerContent();
                if (customizeBarExpanded && hudMoreDrawer != null) {
                    positionMoreDrawer(true);
                    hudMoreDrawer.post(() -> {
                        if (moreDrawerOpen && customizeBarExpanded && hudMoreDrawer != null) {
                            hudMoreDrawer.smoothScrollTo(0, hudMoreDrawerContent.getHeight());
                        }
                    });
                }
            }));

        if (customizeBarExpanded) {
            final MobileWorkspaceModel.HudActionId[] customizable = new MobileWorkspaceModel.HudActionId[] {
                MobileWorkspaceModel.HudActionId.RETURN_HOME,
                MobileWorkspaceModel.HudActionId.WORK_MODE,
                MobileWorkspaceModel.HudActionId.ROTATE,
                MobileWorkspaceModel.HudActionId.FLOATING_KEYBOARD
            };
            final List<MobileWorkspaceModel.HudActionId> current = hudBarModel.primaryActions();
            for (int i = 0; i < customizable.length; i++) {
                final MobileWorkspaceModel.HudActionId action = customizable[i];
                final boolean enabled = current.contains(action);
                hudMoreDrawerContent.addView(makeCustomizeChipRow(action, enabled, tp));
            }
            final TextView resetBtn = new TextView(context);
            resetBtn.setText("恢复默认");
            resetBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            resetBtn.setTypeface(Typeface.DEFAULT_BOLD);
            resetBtn.setTextColor(StudioDrawables.COLOR_HUD_INK);
            resetBtn.setGravity(Gravity.CENTER);
            resetBtn.setPadding(0, dp(7f), 0, dp(7f));
            resetBtn.setBackground(StudioDrawables.pill(
                context, 0x26FFFFFF, StudioDrawables.COLOR_HUD_BORDER, 0.8f));
            UiModels.attachPressScale(resetBtn);
            resetBtn.setOnClickListener(v -> {
                hudBarModel.resetDefaults();
                rebuildClusterOrder();
                applyPrimaryActionVisibility();
                if (primaryBarListener != null) {
                    primaryBarListener.onPrimaryActionsChanged(hudBarModel.primaryActions());
                }
                rebuildMoreDrawerContent();
            });
            final LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            rLp.topMargin = dp(4f);
            hudMoreDrawerContent.addView(resetBtn, rLp);
        }

        // Visually separated dangerous Disconnect action (distinct from 返回!)
        final View div2 = new View(context);
        div2.setBackgroundColor(StudioDrawables.COLOR_HUD_DIVIDER);
        final LinearLayout.LayoutParams d2Lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, Math.max(1, dp(0.8f)));
        d2Lp.topMargin = dp(isPhone ? 4f : 6f);
        d2Lp.bottomMargin = dp(isPhone ? 4f : 6f);
        hudMoreDrawerContent.addView(div2, d2Lp);

        hudMoreDrawerContent.addView(makeDrawerRow(
            "断开连接",
            R.drawable.ic_quiet_power,
            0xFFF87171,
            "结束当前主机连接并返回首页",
            true, () -> {
                setMoreDrawerOpen(false);
                if (onDisconnectCb != null) onDisconnectCb.run();
            }));
        if (moreDrawerOpen) {
            positionMoreDrawer(false);
        }
    }

    private View makeDrawerRow(String title,
                               int iconRes,
                               int fgColor,
                               String subtitle,
                               boolean clickable,
                               Runnable onClick) {
        final LinearLayout row = new LinearLayout(context);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        final int vPad = dp(isPhone ? 5.5f : 8f);
        row.setPadding(dp(8f), vPad, dp(8f), vPad);
        row.setBackground(StudioDrawables.card(context, Color.TRANSPARENT, Color.TRANSPARENT, 10f, 0f));

        final ImageView iv = UiIcons.decorativeImage(context, iconRes, fgColor, 15f);
        final LinearLayout.LayoutParams iLp = new LinearLayout.LayoutParams(dp(15f), dp(15f));
        iLp.rightMargin = dp(9f);
        row.addView(iv, iLp);

        final LinearLayout col = new LinearLayout(context);
        col.setOrientation(LinearLayout.VERTICAL);
        final TextView tv = new TextView(context);
        tv.setText(title);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 12f : 12.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(fgColor);
        tv.setSingleLine(true);
        tv.setEllipsize(TextUtils.TruncateAt.END);
        col.addView(tv);
        if (!TextUtils.isEmpty(subtitle)) {
            final TextView sub = new TextView(context);
            sub.setText(subtitle);
            sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10f : 10.5f);
            sub.setTextColor(StudioDrawables.COLOR_HUD_MUTED);
            sub.setMaxLines(2);
            col.addView(sub);
        }
        row.addView(col, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        if (clickable) {
            row.setClickable(true);
            row.setFocusable(true);
            UiModels.attachPressScale(row);
            row.setOnClickListener(v -> onClick.run());
        }
        return row;
    }

    private View makeCustomizeChipRow(MobileWorkspaceModel.HudActionId action,
                                      boolean checked,
                                      StudioDrawables.Palette tp) {
        final LinearLayout row = new LinearLayout(context);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setClickable(true);
        row.setFocusable(true);
        row.setPadding(dp(10f), dp(isPhone ? 4.5f : 6f), dp(10f), dp(isPhone ? 4.5f : 6f));

        final TextView tv = new TextView(context);
        tv.setText(action.title);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        tv.setTextColor(checked ? StudioDrawables.COLOR_HUD_INK : StudioDrawables.COLOR_HUD_MUTED);
        row.addView(tv, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final ImageView check = UiIcons.decorativeImage(
            context, R.drawable.ic_quiet_check,
            checked ? tp.accent : StudioDrawables.COLOR_HUD_MUTED, 14f);
        check.setAlpha(checked ? 1f : 0.25f);
        row.addView(check, new LinearLayout.LayoutParams(dp(14f), dp(14f)));

        row.setOnClickListener(v -> {
            final List<MobileWorkspaceModel.HudActionId> next =
                new ArrayList<>(hudBarModel.primaryActions());
            if (checked) {
                next.remove(action);
            } else if (!next.contains(action)) {
                next.add(action);
            }
            hudBarModel.customizePrimaryBar(next);
            rebuildClusterOrder();
            applyPrimaryActionVisibility();
            if (primaryBarListener != null) {
                primaryBarListener.onPrimaryActionsChanged(hudBarModel.primaryActions());
            }
            rebuildMoreDrawerContent();
        });
        return row;
    }

    private void styleMorePill(boolean active) {
        if (hudMoreBtn == null) {
            return;
        }
        final StudioDrawables.Palette tp = StudioDrawables.palette(context);
        final int bg = active ? tp.accent : StudioDrawables.COLOR_HUD_BG;
        final int border = active ? tp.accent : StudioDrawables.COLOR_HUD_BORDER;
        final int fg = active ? tp.accentFg : StudioDrawables.COLOR_HUD_INK;
        hudMoreBtn.setBackground(StudioDrawables.pill(context, bg, border, 0.8f));
        hudMoreBtn.setTextColor(fg);
        UiIcons.setLeadingCompoundIcon(hudMoreBtn, R.drawable.ic_quiet_more, fg, 15f, 5f);
    }

    private void styleDisplayKeyboardPill(boolean active) {
        if (hudDisplayKeyboardBtn == null) {
            return;
        }
        final StudioDrawables.Palette tp = StudioDrawables.palette(context);
        final int bg = active ? tp.accent : StudioDrawables.COLOR_HUD_BG;
        final int border = active ? tp.accent : StudioDrawables.COLOR_HUD_BORDER;
        final int fg = active ? tp.accentFg : StudioDrawables.COLOR_HUD_INK;
        hudDisplayKeyboardBtn.setBackground(StudioDrawables.pill(context, bg, border, 0.8f));
        hudDisplayKeyboardBtn.setTextColor(fg);
        hudDisplayKeyboardBtn.setContentDescription(active ? "收起悬浮键盘" : "展开悬浮键盘（保留当前画面）");
        UiIcons.setLeadingCompoundIcon(hudDisplayKeyboardBtn, R.drawable.ic_quiet_keyboard, fg, 15f, 5f);
    }

    private LinearLayout.LayoutParams withRightMargin(int w, int h, int marginPx) {
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(w, h);
        lp.rightMargin = marginPx;
        return lp;
    }

    private float targetTranslationX() {
        if (!dockRight) {
            return hudX;
        }
        final int clusterW = controlCluster.getWidth() > 0 ? controlCluster.getWidth() : pillSizePx();
        return hudX + pillSizePx() - clusterW;
    }

    private void applyClusterPosition() {
        if (controlCluster == null) {
            return;
        }
        controlCluster.setTranslationX(targetTranslationX());
        controlCluster.setTranslationY(hudY);
        positionSafetyStrip();
        if (moreDrawerOpen) {
            positionMoreDrawer();
        }
    }

    private void positionSafetyStrip() {
        if (hudSafetyStrip == null) {
            return;
        }
        final int containerW = container.getWidth();
        final float sy = hudY + pillSizePx() + dp(6f);
        final float sx;
        if (dockRight && containerW > 0) {
            final int sw = hudSafetyStrip.getWidth();
            sx = Math.max(padLeftPx, containerW - padRightPx - sw);
        } else {
            sx = padLeftPx;
        }
        hudSafetyStrip.setTranslationX(sx);
        hudSafetyStrip.setTranslationY(sy);
    }

    private void positionMoreDrawer() {
        positionMoreDrawer(false);
    }

    private int visibleSafetyStripOffsetPx() {
        if (hudSafetyStrip == null) {
            return 0;
        }
        boolean anyVisible = false;
        for (int i = 0; i < hudSafetyStrip.getChildCount(); i++) {
            if (hudSafetyStrip.getChildAt(i).getVisibility() == View.VISIBLE) {
                anyVisible = true;
                break;
            }
        }
        if (!anyVisible) {
            return 0;
        }
        final int spec = View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED);
        hudSafetyStrip.measure(spec, spec);
        final int measuredH = Math.max(hudSafetyStrip.getMeasuredHeight(), hudSafetyStrip.getHeight());
        return (measuredH > 0 ? measuredH : dp(22f)) + dp(6f);
    }

    private void positionMoreDrawer(boolean allowShiftHudUp) {
        if (hudMoreDrawer == null || hudMoreDrawerContent == null) {
            return;
        }
        final int containerW = container.getWidth();
        final int containerH = container.getHeight();
        final int drawerW = dp(isPhone ? 236f : 264f);
        if (containerH <= 0 || containerW <= 0) {
            final float dx = padLeftPx;
            final float dy = hudY + pillSizePx() + dp(isPhone ? 6f : 8f);
            hudMoreDrawer.setTranslationX(dx);
            hudMoreDrawer.setTranslationY(dy);
            return;
        }

        final int wSpec = View.MeasureSpec.makeMeasureSpec(drawerW, View.MeasureSpec.EXACTLY);
        final int hSpec = View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED);
        hudMoreDrawerContent.measure(wSpec, hSpec);
        final int desiredH = Math.max(dp(80f), hudMoreDrawerContent.getMeasuredHeight());

        final int gapPx = dp(isPhone ? 6f : 8f);
        final int safetyOffset = visibleSafetyStripOffsetPx();
        final float bottomLimit = containerH - padBottomPx;
        final float minHudY = minYForSide(dockRight);

        if (allowShiftHudUp && hudY > minHudY) {
            final float availBelow = bottomLimit - (hudY + pillSizePx() + safetyOffset + gapPx);
            if (availBelow < desiredH) {
                final float idealHudY = bottomLimit - desiredH - pillSizePx() - safetyOffset - gapPx;
                final float nextHudY = Math.max(minHudY, Math.min(hudY, idealHudY));
                if (nextHudY < hudY) {
                    hudY = nextHudY;
                    if (controlCluster != null) {
                        controlCluster.setTranslationY(hudY);
                    }
                    positionSafetyStrip();
                }
            }
        }

        final float desiredY = hudY + pillSizePx() + safetyOffset + gapPx;
        final int minDrawerH = Math.min(desiredH, dp(96f));
        final float maxDrawerY = Math.max(padTopPx, bottomLimit - minDrawerH);
        final float dy = Math.min(maxDrawerY, Math.max(padTopPx, desiredY));
        final int maxDrawerH = Math.max(dp(72f), (int) Math.floor(bottomLimit - dy));
        final int finalH = Math.min(desiredH, maxDrawerH);

        final FrameLayout.LayoutParams lp =
            (FrameLayout.LayoutParams) hudMoreDrawer.getLayoutParams();
        if (lp != null && (lp.width != drawerW || lp.height != finalH)) {
            lp.width = drawerW;
            lp.height = finalH;
            hudMoreDrawer.setLayoutParams(lp);
        }

        final float rawDx = dockRight
            ? (containerW - padRightPx - drawerW)
            : padLeftPx;
        final float maxDx = Math.max(padLeftPx, containerW - padRightPx - drawerW);
        final float dx = Math.max(padLeftPx, Math.min(maxDx, rawDx));
        hudMoreDrawer.setTranslationX(dx);
        hudMoreDrawer.setTranslationY(dy);
    }

    private void reclampDockedPosition() {
        final int w = container.getWidth();
        final int h = container.getHeight();
        if (w <= 0 || h <= 0) {
            return;
        }
        if (!positionInitialized) {
            hudX = padLeftPx;
            hudY = padTopPx;
            positionInitialized = true;
            applyClusterPosition();
            return;
        }
        if (isDragging) {
            return;
        }
        hudX = dockRight ? Math.max(padLeftPx, w - padRightPx - pillSizePx()) : padLeftPx;
        final float maxY = Math.max(padTopPx, h - padBottomPx - pillSizePx());
        hudY = Math.min(maxY, Math.max(minYForSide(dockRight), hudY));
        applyClusterPosition();
    }

    private float minYForSide(boolean right) {
        if (right && lastHudShowFps) {
            return padTopPx + dp(isPhone ? 52f : 58f);
        }
        return padTopPx;
    }

    private float chevronRotationAngle() {
        if (!dockRight) {
            return lastHudExpanded ? 180f : 0f;
        }
        return lastHudExpanded ? 0f : 180f;
    }

    private void wakeFromIdle() {
        handler.removeCallbacks(idleDimTask);
        if (isIdleDimmed) {
            isIdleDimmed = false;
            applyClusterAlpha();
        }
    }

    private void scheduleIdleDim() {
        handler.removeCallbacks(idleDimTask);
        if (lastHudExpanded || isDragging) {
            return;
        }
        handler.postDelayed(idleDimTask, IDLE_DIM_DELAY_MS);
    }

    private void applyClusterAlpha() {
        if (controlCluster == null) {
            return;
        }
        final float target = (lastHudExpanded || isDragging || !isIdleDimmed) ? 1.0f : IDLE_DIM_OPACITY;
        if (UiModels.areAnimationsEnabled(context)) {
            controlCluster.animate()
                .alpha(target)
                .setDuration(isIdleDimmed ? 420L : 140L)
                .setInterpolator(new DecelerateInterpolator())
                .start();
        } else {
            controlCluster.setAlpha(target);
        }
    }

    private TextView makeActionPill(String text, int iconRes, float iconDp, Runnable onClick) {
        final TextView tv = new TextView(context);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 12f : 12.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(StudioDrawables.COLOR_HUD_INK);
        tv.setGravity(Gravity.CENTER);
        tv.setBackground(StudioDrawables.pill(
            context, StudioDrawables.COLOR_HUD_BG, StudioDrawables.COLOR_HUD_BORDER, 0.8f));
        tv.setPadding(dp(isPhone ? 11f : 13f), 0, dp(isPhone ? 11f : 13f), 0);
        UiIcons.setLeadingCompoundIcon(tv, iconRes, StudioDrawables.COLOR_HUD_INK, iconDp, 5f);
        UiModels.attachPressScale(tv);
        tv.setOnClickListener(v -> onClick.run());
        return tv;
    }

    private LinearLayout buildTelemetryCapsule() {
        final LinearLayout pill = new LinearLayout(context);
        pill.setOrientation(LinearLayout.VERTICAL);
        pill.setGravity(Gravity.END);
        pill.setClickable(false);
        pill.setFocusable(false);
        pill.setBackground(StudioDrawables.card(
            context, StudioDrawables.COLOR_HUD_BG, StudioDrawables.COLOR_HUD_BORDER, 16f, 0.8f));
        pill.setPadding(
            dp(isPhone ? 10f : 14f), dp(isPhone ? 6f : 7f),
            dp(isPhone ? 10f : 14f), dp(isPhone ? 6f : 7f));

        final LinearLayout row1 = new LinearLayout(context);
        row1.setOrientation(LinearLayout.HORIZONTAL);
        row1.setGravity(Gravity.CENTER_VERTICAL);

        final StudioDrawables.Palette tp = StudioDrawables.palette(context);
        hudPillDot = new View(context);
        hudPillDot.setBackground(StudioDrawables.circleDot(tp.accent));
        final LinearLayout.LayoutParams pillDotLp = new LinearLayout.LayoutParams(dp(6f), dp(6f));
        pillDotLp.rightMargin = dp(isPhone ? 6f : 8f);
        row1.addView(hudPillDot, pillDotLp);

        hudTransportValue = makeHudText("", tp.accent, isPhone ? 10f : 11f, true);
        hudTransportValue.setVisibility(View.GONE);
        row1.addView(hudTransportValue);
        hudTransportDivider = makeHudDivider();
        hudTransportDivider.setVisibility(View.GONE);
        row1.addView(hudTransportDivider);

        hudFpsValue = makeHudText("Rx 0 / Rd 0", StudioDrawables.COLOR_HUD_INK, isPhone ? 11f : 12.5f, true);
        final TextView fpsUnit = makeHudText("FPS", StudioDrawables.COLOR_HUD_MUTED, isPhone ? 9.5f : 10.5f, false);
        row1.addView(hudFpsValue, UiModels.rightMarginLp(context, 3f));
        row1.addView(fpsUnit);

        row1.addView(makeHudDivider());

        hudBitrateValue = makeHudText("0.0", StudioDrawables.COLOR_HUD_INK, isPhone ? 11f : 12.5f, true);
        final TextView mbpsUnit = makeHudText("Mbps", StudioDrawables.COLOR_HUD_MUTED, isPhone ? 9.5f : 10.5f, false);
        row1.addView(hudBitrateValue, UiModels.rightMarginLp(context, 3f));
        row1.addView(mbpsUnit);

        row1.addView(makeHudDivider());

        hudCodecValue = makeHudText("--", StudioDrawables.COLOR_HUD_INK, isPhone ? 10.5f : 11.5f, true);
        row1.addView(hudCodecValue);

        hudResDivider = makeHudDivider();
        row1.addView(hudResDivider);
        hudResValue = makeHudText("", StudioDrawables.COLOR_HUD_MUTED, isPhone ? 10.5f : 11.5f, false);
        row1.addView(hudResValue);

        final LinearLayout.LayoutParams row1Lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        row1Lp.bottomMargin = dp(isPhone ? 3f : 4f);
        pill.addView(row1, row1Lp);

        final LinearLayout row2 = new LinearLayout(context);
        row2.setOrientation(LinearLayout.HORIZONTAL);
        row2.setGravity(Gravity.CENTER_VERTICAL);

        hudDropValue = makeHudText("丢帧 0.00%", StudioDrawables.COLOR_HUD_SECONDARY, isPhone ? 10f : 11f, false);
        row2.addView(hudDropValue);

        row2.addView(makeHudDivider());

        hudRttValue = makeHudText("链路 --", StudioDrawables.COLOR_HUD_SECONDARY, isPhone ? 10f : 11f, false);
        row2.addView(hudRttValue);

        row2.addView(makeHudDivider());

        hudDecodeValue = makeHudText("解码 --", StudioDrawables.COLOR_HUD_SECONDARY, isPhone ? 10f : 11f, false);
        row2.addView(hudDecodeValue);

        hudBatteryDivider = makeHudDivider();
        row2.addView(hudBatteryDivider);
        hudBatteryValue = makeHudText("", StudioDrawables.COLOR_HUD_SECONDARY, isPhone ? 10f : 11f, false);
        row2.addView(hudBatteryValue);

        pill.addView(row2, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return pill;
    }

    private int pillSizePx() {
        return dp(isPhone ? 34f : 38f);
    }

    private TextView makeHudText(String text, int color, float sp, boolean bold) {
        final TextView tv = new TextView(context);
        tv.setText(text);
        tv.setTextColor(color);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        tv.setTypeface(bold ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        tv.setFontFeatureSettings("tnum");
        tv.setMaxLines(1);
        return tv;
    }

    private View makeHudDivider() {
        final View v = new View(context);
        v.setBackgroundColor(StudioDrawables.COLOR_HUD_DIVIDER);
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            Math.max(1, dp(1f)), dp(12f));
        lp.leftMargin = dp(isPhone ? 7f : 10f);
        lp.rightMargin = dp(isPhone ? 7f : 10f);
        v.setLayoutParams(lp);
        return v;
    }

    private int dp(float value) {
        return UiModels.dp(context, value);
    }
}
