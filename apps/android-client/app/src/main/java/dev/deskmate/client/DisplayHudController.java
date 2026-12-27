package dev.deskmate.client;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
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
import android.widget.TextView;

import java.util.Locale;

/**
 * Full-screen display HUD mirroring HarmonyOS DisplayHudOverlay.ets:
 * - Draggable toggle pill with 1:1 tracking, rubberband overscroll, momentum
 *   edge snap (left/right), and 3.5s idle dimming
 * - Expandable pills: 返回主页 / 横竖屏翻转 / 触控板
 * - Top-right two-row telemetry capsule with incremental diff updates
 */
final class DisplayHudController {
    private static final long IDLE_DIM_DELAY_MS = 3500L;
    private static final float IDLE_DIM_OPACITY = 0.36f;

    private final Context context;
    private final boolean isPhone;
    private final FrameLayout container;
    private final Handler handler = new Handler(Looper.getMainLooper());

    private LinearLayout controlCluster;
    private FrameLayout hudToggleSlot;
    private ImageButton hudToggleBtn;
    private ImageView hudPenBadgeView;
    private View hudMicDotView;
    private TextView hudReturnBtn;
    private TextView hudMirrorBtn;
    private TextView hudRotateBtn;
    private TextView hudKeyboardBtn;
    private TextView hudDisplayKeyboardBtn;
    private TextView hudTelemetryBtn;
    private TextView hudPenOnlyBtn;
    private TextView hudMicBtn;
    private TextView hudClipboardBtn;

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
        hudStateInitialized = false;
        positionInitialized = false;
        dockRight = false;
        isDragging = false;
        isIdleDimmed = false;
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

        // 2. Draggable control cluster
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

        hudReturnBtn = makeActionPill("返回主页", R.drawable.ic_quiet_back, 18f, () -> {
            wakeFromIdle();
            onReturnHome.run();
        });
        hudMirrorBtn = makeActionPill("镜像", R.drawable.ic_quiet_display, 15f, () -> {
            wakeFromIdle();
            onToggleMirrorMode.run();
        });
        hudRotateBtn = makeActionPill("竖屏", R.drawable.ic_quiet_refresh, 15f, () -> {
            wakeFromIdle();
            onToggleOrientation.run();
        });
        hudKeyboardBtn = makeActionPill("触控板", R.drawable.ic_quiet_touch, 16f, () -> {
            wakeFromIdle();
            onSwitchToKeyboard.run();
        });
        hudDisplayKeyboardBtn = makeActionPill("键盘", R.drawable.ic_quiet_keyboard, 15f, () -> {
            wakeFromIdle();
            if (onToggleDisplayKeyboard != null) {
                onToggleDisplayKeyboard.run();
            }
        });
        hudTelemetryBtn = makeActionPill("性能显示", R.drawable.ic_quiet_performance, 15f, () -> {
            wakeFromIdle();
            if (onToggleShowFps != null) {
                onToggleShowFps.run();
            }
        });
        hudPenOnlyBtn = makeActionPill("仅笔防误触", R.drawable.ic_quiet_edit, 15f, () -> {
            wakeFromIdle();
            if (onTogglePenOnlyMode != null) {
                onTogglePenOnlyMode.run();
            }
        });
        hudMicBtn = makeActionPill("收音中", R.drawable.ic_quiet_display, 14f, () -> {
            wakeFromIdle();
            if (onToggleMicMute != null) {
                onToggleMicMute.run();
            }
        });
        hudMicBtn.setCompoundDrawablesWithIntrinsicBounds(null, null, null, null);
        hudClipboardBtn = makeActionPill("剪贴板", R.drawable.ic_quiet_copy, 15f, () -> {
            wakeFromIdle();
            onSendClipboard.run();
        });

        // Reserve unused parameter reference cleanly if null wasn't passed
        hudToggleSlot.setLayoutParams(new LinearLayout.LayoutParams(pillPx, pillPx));

        rebuildClusterOrder();
        container.addView(controlCluster, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.TOP | Gravity.START));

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
        styleTelemetryPill(lastHudShowFps);
        stylePenOnlyPill(lastHudPenOnlyMode);
        styleMirrorPill(lastHudMirrorMode);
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
            hudRotateBtn.setText(isPortrait ? "横屏" : "竖屏");
            hudRotateBtn.setContentDescription(isPortrait ? "切换为横屏副屏" : "切换为竖屏副屏");
        }
        if (!hudStateInitialized || isMirrorMode != lastHudMirrorMode || tp.accent != lastHudAccent) {
            hudMirrorBtn.setText(isMirrorMode ? "扩展" : "镜像");
            hudMirrorBtn.setContentDescription(isMirrorMode ? "切换为扩展副屏" : "切换为镜像主屏");
            styleMirrorPill(isMirrorMode);
        }
        if (!hudStateInitialized || displayKeyboardActive != lastHudDisplayKeyboardActive
            || tp.accent != lastHudAccent) {
            styleDisplayKeyboardPill(displayKeyboardActive);
        }
        if (!hudStateInitialized || showFps != lastHudShowFps || tp.accent != lastHudAccent) {
            styleTelemetryPill(showFps);
        }
        if (!hudStateInitialized || penOnlyMode != lastHudPenOnlyMode || tp.accent != lastHudAccent) {
            stylePenOnlyPill(penOnlyMode);
        }
        if (!hudStateInitialized || micActive != lastHudMicActive ||
            micMuted != lastHudMicMuted) {
            styleMicPill(micMuted);
            if (hudMicDotView != null) {
                hudMicDotView.setBackground(StudioDrawables.circleDot(
                    micMuted ? 0xFF94A3B8 : 0xFF22C55E));
            }
        }
        if (!hudStateInitialized || controlsExpanded != lastHudExpanded ||
            penOnlyMode != lastHudPenOnlyMode) {
            if (hudPenBadgeView != null) {
                hudPenBadgeView.setVisibility(
                    (penOnlyMode && !controlsExpanded) ? View.VISIBLE : View.GONE);
            }
        }
        if (!hudStateInitialized || controlsExpanded != lastHudExpanded ||
            micActive != lastHudMicActive) {
            if (hudMicDotView != null) {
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
                scheduleIdleDim();
            }
            final boolean animate = hudStateInitialized && UiModels.areAnimationsEnabled(context);
            final float targetRotation = chevronRotationAngle();
            hudToggleBtn.setContentDescription(controlsExpanded ? "收起显示工具栏" : "展开显示工具栏");
            final View[] expandableBtns = new View[] {
                hudReturnBtn, hudMirrorBtn, hudRotateBtn, hudKeyboardBtn,
                hudDisplayKeyboardBtn, hudTelemetryBtn, hudPenOnlyBtn, hudMicBtn, hudClipboardBtn
            };
            final boolean[] btnAllowed = new boolean[] {
                true, hostSupportsMirrorDisplay, !isMirrorMode, true,
                true, true, true, micActive, hostSupportsClipboardSync
            };
            if (animate) {
                hudToggleBtn.animate().rotation(targetRotation)
                    .setDuration(180L)
                    .setInterpolator(new DecelerateInterpolator())
                    .start();
                for (int idx = 0; idx < expandableBtns.length; idx++) {
                    final View btn = expandableBtns[idx];
                    final boolean showBtn = controlsExpanded && btnAllowed[idx];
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
                    btn.setAlpha(1f);
                    btn.setScaleX(1f);
                    btn.setScaleY(1f);
                    btn.setVisibility((controlsExpanded && btnAllowed[idx]) ? View.VISIBLE : View.GONE);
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
        if (!dockRight) {
            controlCluster.addView(hudToggleSlot, withRightMargin(pillSizePx(), pillSizePx(), gap));
            controlCluster.addView(hudReturnBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudMirrorBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudRotateBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudKeyboardBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudDisplayKeyboardBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudTelemetryBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudPenOnlyBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudMicBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudClipboardBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), 0));
        } else {
            controlCluster.addView(hudClipboardBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudMicBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudPenOnlyBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudTelemetryBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudDisplayKeyboardBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudKeyboardBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudRotateBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudMirrorBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudReturnBtn, withRightMargin(ViewGroup.LayoutParams.WRAP_CONTENT, pillSizePx(), gap));
            controlCluster.addView(hudToggleSlot, withRightMargin(pillSizePx(), pillSizePx(), 0));
        }
    }

    private void styleMicPill(boolean muted) {
        if (hudMicBtn == null) {
            return;
        }
        final int bg = muted ? StudioDrawables.COLOR_HUD_BG : 0xBF123023;
        final int border = muted ? StudioDrawables.COLOR_HUD_BORDER : 0x7022C55E;
        final int textColor = muted ? StudioDrawables.COLOR_HUD_SECONDARY : 0xFF86EFAC;
        hudMicBtn.setBackground(StudioDrawables.pill(context, bg, border, 0.8f));
        hudMicBtn.setTextColor(textColor);
        hudMicBtn.setText(muted ? "● 麦已静音" : "● 收音中");
        hudMicBtn.setContentDescription(muted ? "取消麦克风静音" : "静音麦克风");
    }

    private void styleMirrorPill(boolean active) {
        if (hudMirrorBtn == null) {
            return;
        }
        final StudioDrawables.Palette tp = StudioDrawables.palette(context);
        final int bg = active ? StudioDrawables.withAlpha(tp.accent, 0x33) : StudioDrawables.COLOR_HUD_BG;
        final int border = active ? tp.accent : StudioDrawables.COLOR_HUD_BORDER;
        final int iconColor = active ? tp.accent : StudioDrawables.COLOR_HUD_INK;
        hudMirrorBtn.setBackground(StudioDrawables.pill(context, bg, border, 0.8f));
        hudMirrorBtn.setTextColor(StudioDrawables.COLOR_HUD_INK);
        UiIcons.setLeadingCompoundIcon(hudMirrorBtn, R.drawable.ic_quiet_display, iconColor, 15f, 5f);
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
        hudDisplayKeyboardBtn.setContentDescription(active ? "收起悬浮键盘" : "展开悬浮键盘");
        UiIcons.setLeadingCompoundIcon(hudDisplayKeyboardBtn, R.drawable.ic_quiet_keyboard, fg, 15f, 5f);
    }

    private void styleTelemetryPill(boolean active) {
        if (hudTelemetryBtn == null) {
            return;
        }
        final StudioDrawables.Palette tp = StudioDrawables.palette(context);
        final int bg = active ? StudioDrawables.withAlpha(tp.accent, 0x33) : StudioDrawables.COLOR_HUD_BG;
        final int border = active ? tp.accent : StudioDrawables.COLOR_HUD_BORDER;
        final int iconColor = active ? tp.accent : StudioDrawables.COLOR_HUD_INK;
        hudTelemetryBtn.setText(active ? "隐藏性能" : "性能显示");
        hudTelemetryBtn.setBackground(StudioDrawables.pill(context, bg, border, 0.8f));
        hudTelemetryBtn.setTextColor(StudioDrawables.COLOR_HUD_INK);
        hudTelemetryBtn.setContentDescription(active ? "隐藏性能显示" : "开启性能显示");
        UiIcons.setLeadingCompoundIcon(hudTelemetryBtn, R.drawable.ic_quiet_performance, iconColor, 15f, 5f);
    }

    private void stylePenOnlyPill(boolean active) {
        if (hudPenOnlyBtn == null) {
            return;
        }
        final StudioDrawables.Palette tp = StudioDrawables.palette(context);
        final int bg = active ? tp.accent : StudioDrawables.COLOR_HUD_BG;
        final int border = active ? tp.accent : StudioDrawables.COLOR_HUD_BORDER;
        final int fg = active ? tp.accentFg : StudioDrawables.COLOR_HUD_INK;
        hudPenOnlyBtn.setBackground(StudioDrawables.pill(context, bg, border, 0.8f));
        hudPenOnlyBtn.setTextColor(fg);
        hudPenOnlyBtn.setContentDescription(active ? "关闭仅笔防误触" : "开启仅笔防误触");
        UiIcons.setLeadingCompoundIcon(hudPenOnlyBtn, R.drawable.ic_quiet_edit, fg, 15f, 5f);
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
