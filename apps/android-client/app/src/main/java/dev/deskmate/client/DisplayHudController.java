package dev.deskmate.client;

import android.content.Context;
import android.graphics.Typeface;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.DecelerateInterpolator;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.Locale;

/**
 * Manages the full-screen display HUD (top-left return/toggle buttons and
 * top-right two-row telemetry capsule) with incremental diff updates.
 */
final class DisplayHudController {
    private final Context context;
    private final boolean isPhone;
    private final LinearLayout container;

    private TextView hudReturnBtn;
    private TextView hudRotateBtn;
    private ImageButton hudToggleBtn;
    private LinearLayout hudMetricsPill;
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

    private boolean hudStateInitialized;
    private boolean lastHudExpanded;
    private boolean lastHudPortrait;
    private boolean lastHudShowFps;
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

    DisplayHudController(Context context, boolean isPhone, LinearLayout container) {
        this.context = context;
        this.isPhone = isPhone;
        this.container = container;
    }

    void init(Runnable onReturnHome, Runnable onToggleOrientation, Runnable onToggleControls) {
        hudStateInitialized = false;
        container.removeAllViews();
        container.setOrientation(LinearLayout.HORIZONTAL);
        container.setGravity(Gravity.CENTER_VERTICAL);

        hudReturnBtn = new TextView(context);
        hudReturnBtn.setText("返回主页");
        hudReturnBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 12f : 12.5f);
        hudReturnBtn.setTypeface(Typeface.DEFAULT_BOLD);
        hudReturnBtn.setTextColor(StudioDrawables.COLOR_HUD_INK);
        hudReturnBtn.setGravity(Gravity.CENTER);
        hudReturnBtn.setBackground(StudioDrawables.pill(
            context, StudioDrawables.COLOR_HUD_BG, StudioDrawables.COLOR_HUD_BORDER, 0.8f));
        hudReturnBtn.setPadding(dp(isPhone ? 12f : 14f), 0, dp(isPhone ? 12f : 14f), 0);
        UiIcons.setLeadingCompoundIcon(
            hudReturnBtn, R.drawable.ic_quiet_back, StudioDrawables.COLOR_HUD_INK, 18f, 5f);
        final LinearLayout.LayoutParams retLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(isPhone ? 34f : 38f));
        retLp.rightMargin = dp(8f);
        UiModels.attachPressScale(hudReturnBtn);
        hudReturnBtn.setOnClickListener(v -> onReturnHome.run());
        container.addView(hudReturnBtn, retLp);

        hudRotateBtn = new TextView(context);
        hudRotateBtn.setText("竖屏");
        hudRotateBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 12f : 12.5f);
        hudRotateBtn.setTypeface(Typeface.DEFAULT_BOLD);
        hudRotateBtn.setTextColor(StudioDrawables.COLOR_HUD_INK);
        hudRotateBtn.setGravity(Gravity.CENTER);
        hudRotateBtn.setBackground(StudioDrawables.pill(
            context, StudioDrawables.COLOR_HUD_BG, StudioDrawables.COLOR_HUD_BORDER, 0.8f));
        hudRotateBtn.setPadding(dp(isPhone ? 11f : 13f), 0, dp(isPhone ? 11f : 13f), 0);
        UiIcons.setLeadingCompoundIcon(
            hudRotateBtn, R.drawable.ic_quiet_refresh, StudioDrawables.COLOR_HUD_INK, 16f, 5f);
        final LinearLayout.LayoutParams rotLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(isPhone ? 34f : 38f));
        rotLp.rightMargin = dp(8f);
        UiModels.attachPressScale(hudRotateBtn);
        hudRotateBtn.setOnClickListener(v -> onToggleOrientation.run());
        container.addView(hudRotateBtn, rotLp);

        hudToggleBtn = new ImageButton(context);
        hudToggleBtn.setImageResource(R.drawable.ic_quiet_chevron_down);
        hudToggleBtn.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        hudToggleBtn.setPadding(0, 0, 0, 0);
        hudToggleBtn.setContentDescription("展开控制栏");
        UiIcons.tint(hudToggleBtn, StudioDrawables.COLOR_HUD_INK);
        hudToggleBtn.setBackground(StudioDrawables.pill(
            context, StudioDrawables.COLOR_HUD_BG, StudioDrawables.COLOR_HUD_BORDER, 0.8f));
        UiModels.attachPressScale(hudToggleBtn);
        hudToggleBtn.setOnClickListener(v -> onToggleControls.run());
        container.addView(hudToggleBtn, new LinearLayout.LayoutParams(
            dp(isPhone ? 34f : 38f), dp(isPhone ? 34f : 38f)));

        final View spacer = new View(context);
        container.addView(spacer, new LinearLayout.LayoutParams(0, 1, 1f));

        hudMetricsPill = new LinearLayout(context);
        hudMetricsPill.setOrientation(LinearLayout.VERTICAL);
        hudMetricsPill.setGravity(Gravity.END);
        hudMetricsPill.setClickable(false);
        hudMetricsPill.setFocusable(false);
        hudMetricsPill.setBackground(StudioDrawables.card(
            context, StudioDrawables.COLOR_HUD_BG, StudioDrawables.COLOR_HUD_BORDER, 16f, 0.8f));
        hudMetricsPill.setPadding(
            dp(isPhone ? 10f : 14f), dp(isPhone ? 6f : 7f),
            dp(isPhone ? 10f : 14f), dp(isPhone ? 6f : 7f));

        final LinearLayout row1 = new LinearLayout(context);
        row1.setOrientation(LinearLayout.HORIZONTAL);
        row1.setGravity(Gravity.CENTER_VERTICAL);

        final View pillDot = new View(context);
        pillDot.setBackground(StudioDrawables.circleDot(StudioDrawables.COLOR_HUD_ACCENT));
        final LinearLayout.LayoutParams pillDotLp = new LinearLayout.LayoutParams(dp(6f), dp(6f));
        pillDotLp.rightMargin = dp(isPhone ? 6f : 8f);
        row1.addView(pillDot, pillDotLp);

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
        hudMetricsPill.addView(row1, row1Lp);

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

        hudMetricsPill.addView(row2, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        container.addView(hudMetricsPill, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    void update(boolean controlsExpanded,
                boolean isPortrait,
                boolean showFps,
                int fps,
                int rxFps,
                double bitrateMbps,
                String activeCodec,
                String activeResolution,
                double dropRatePct,
                double linkRttMs,
                double decodeAvgMs,
                int batteryLevel) {
        final String bitrateText = String.format(Locale.US, "%.1f", bitrateMbps);
        final String codecText = !activeCodec.isEmpty() ? activeCodec : "--";
        final String dropText = String.format(Locale.US, "丢帧 %.2f%%", dropRatePct);
        final boolean dropPositive = dropRatePct > 0.0;
        final String rttText = linkRttMs >= 0.0
            ? String.format(Locale.US, "链路 %.1f ms", linkRttMs)
            : "链路 --";
        final String decodeText = decodeAvgMs >= 0.0
            ? String.format(Locale.US, "解码 %.2f ms", decodeAvgMs)
            : "解码 --";
        final String batteryText = batteryLevel >= 0 ? ("电量 " + batteryLevel + "%") : "";
        if (hudStateInitialized &&
            controlsExpanded == lastHudExpanded &&
            isPortrait == lastHudPortrait &&
            showFps == lastHudShowFps &&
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
        if (!hudStateInitialized || isPortrait != lastHudPortrait) {
            hudRotateBtn.setText(isPortrait ? "横屏" : "竖屏");
            hudRotateBtn.setContentDescription(isPortrait ? "切换为横屏副屏" : "切换为竖屏副屏");
        }
        if (!hudStateInitialized || controlsExpanded != lastHudExpanded) {
            final boolean animate = hudStateInitialized && UiModels.areAnimationsEnabled(context);
            final float targetRotation = controlsExpanded ? 180f : 0f;
            hudToggleBtn.setContentDescription(controlsExpanded ? "收起控制栏" : "展开控制栏");
            final View[] expandableBtns = new View[] { hudReturnBtn, hudRotateBtn };
            if (animate) {
                hudToggleBtn.animate().rotation(targetRotation)
                    .setDuration(180L)
                    .setInterpolator(new DecelerateInterpolator())
                    .start();
                for (final View btn : expandableBtns) {
                    if (controlsExpanded) {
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
                            .setDuration(140L)
                            .setInterpolator(new DecelerateInterpolator())
                            .withEndAction(() -> {
                                if (!lastHudExpanded) {
                                    btn.setVisibility(View.GONE);
                                    btn.setAlpha(1f);
                                    btn.setScaleX(1f);
                                    btn.setScaleY(1f);
                                }
                            })
                            .start();
                    }
                }
            } else {
                hudToggleBtn.setRotation(targetRotation);
                for (final View btn : expandableBtns) {
                    btn.setAlpha(1f);
                    btn.setScaleX(1f);
                    btn.setScaleY(1f);
                    btn.setVisibility(controlsExpanded ? View.VISIBLE : View.GONE);
                }
            }
        }
        if (!hudStateInitialized || showFps != lastHudShowFps) {
            hudMetricsPill.setVisibility(showFps ? View.VISIBLE : View.GONE);
        }
        if (showFps) {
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
        lastHudShowFps = showFps;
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
