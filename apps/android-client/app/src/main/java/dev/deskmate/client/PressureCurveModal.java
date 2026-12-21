package dev.deskmate.client;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.DashPathEffect;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Full-screen dark OLED overlay modal for interactive cubic-Bezier pressure curve
 * editing and bypass local-only pen-test preview, mirroring HarmonyOS
 * PressureCurveModal.ets and visually aligned with ExpressKeysEditorModal.java.
 *
 * Strictly local: never touches NativeBridge or PenInputRouter.
 */
final class PressureCurveModal extends FrameLayout {
    interface Callbacks {
        void onChangeConfig(PressureCurve.Config next);
        void onClose();
    }

    private static final int COLOR_SCRIM = 0x8C000000;
    private static final int COLOR_CARD_BG = 0xE6151922;
    private static final int COLOR_CARD_BORDER = 0x1AFFFFFF;
    private static final int COLOR_PANE_BG = 0xFF10131A;
    private static final int COLOR_PANE_BORDER = 0x10FFFFFF;
    private static final int COLOR_INK_PRIMARY = 0xFFF4F4F6;
    private static final int COLOR_INK_SECONDARY = 0xFFD6DBE5;
    private static final int COLOR_INK_MUTED = 0xFF858D9D;
    private int accentColor() {
        return StudioDrawables.palette(getContext()).accent;
    }

    private int accentFgColor() {
        return StudioDrawables.palette(getContext()).accentFg;
    }

    private static final int MAX_SKETCH_POINTS = 4000;
    private static final float HANDLE_HIT_RADIUS_DP = 34f;

    private static final class SketchPoint {
        final float x;
        final float y;
        final float rawPressure;

        SketchPoint(float x, float y, float rawPressure) {
            this.x = x;
            this.y = y;
            this.rawPressure = rawPressure;
        }
    }

    private static final class SketchStroke {
        final boolean isEraser;
        final List<SketchPoint> points = new ArrayList<>();

        SketchStroke(boolean isEraser) {
            this.isEraser = isEraser;
        }
    }

    private final Callbacks callbacks;
    private final PressureCurve previewCurve = new PressureCurve();
    private PressureCurve.Config draftConfig = PressureCurve.createDefaultConfig();

    private int draggingHandle; // 0: none, 1: P1, 2: P2
    private boolean hasUncommittedDrag;
    private boolean liveActive;
    private boolean liveIsStylus;
    private boolean liveUsedFinger;
    private float liveRawPressure;
    private float liveMappedPressure;

    private final List<SketchStroke> strokes = new ArrayList<>();
    private SketchStroke activeStroke;
    private int totalSketchPoints;
    private boolean hoverActive;
    private float hoverX;
    private float hoverY;

    private final View scrimView;
    private final LinearLayout modalCard;
    private final TextView modeBadgeView;
    private final LinearLayout resetBtn;
    private final ImageView resetIconView;
    private final TextView resetLabelView;
    private final TextView[] presetSegButtons = new TextView[PressureCurve.PRESET_OPTIONS.length];

    private final ScrollView bodyScrollView;
    private final LinearLayout splitBody;
    private final LinearLayout curvePane;
    private final LinearLayout sketchPane;
    private final TextView coordsLabelView;
    private final TextView modeDescView;
    private final CurveCanvasView curveCanvasView;
    private final LinearLayout clearBtn;
    private final ImageView clearIconView;
    private final TextView clearLabelView;
    private final TextView telemetryValueView;
    private final TextView telemetrySourceBadge;
    private final View telemetryBarFill;
    private final FrameLayout telemetryBarTrack;
    private final SketchPreviewView sketchPreviewView;
    private boolean lastStackedLayout;
    private String lastModeUiKey = "";
    private int lastClearBtnState = -1;
    private int lastTelemetrySourceState = -1;
    private boolean lastTelemetryActiveState;
    private TextView headerTitleView;
    private LinearLayout.LayoutParams resetBtnLp;
    private TextView doneBtnView;

    PressureCurveModal(Context context, Callbacks callbacks) {
        super(context);
        this.callbacks = callbacks;
        setLayoutParams(new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        scrimView = new View(context);
        scrimView.setBackgroundColor(COLOR_SCRIM);
        scrimView.setOnClickListener(v -> closeModal());
        addView(scrimView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        modalCard = new BoundedModalCardLayout(context);
        modalCard.setOrientation(LinearLayout.VERTICAL);
        modalCard.setPadding(dp(16f), dp(16f), dp(16f), dp(16f));
        modalCard.setBackground(StudioDrawables.card(
            context, COLOR_CARD_BG, COLOR_CARD_BORDER, 18f, 0.7f));
        modalCard.setElevation(dp(14f));
        modalCard.setClickable(true);
        modalCard.setFocusable(true);

        // Header Row
        final LinearLayout header = new LinearLayout(context);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);

        final LinearLayout headerLeft = new LinearLayout(context);
        headerLeft.setOrientation(LinearLayout.HORIZONTAL);
        headerLeft.setGravity(Gravity.CENTER_VERTICAL);

        headerTitleView = new TextView(context);
        headerTitleView.setText("压感曲线与试笔");
        headerTitleView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.5f);
        headerTitleView.setTypeface(Typeface.DEFAULT_BOLD);
        headerTitleView.setTextColor(COLOR_INK_PRIMARY);
        headerTitleView.setMaxLines(1);
        headerTitleView.setEllipsize(TextUtils.TruncateAt.END);
        final LinearLayout.LayoutParams titleLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        titleLp.rightMargin = dp(8f);
        headerLeft.addView(headerTitleView, titleLp);

        modeBadgeView = new TextView(context);
        modeBadgeView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        modeBadgeView.setTypeface(Typeface.DEFAULT_BOLD);
        modeBadgeView.setTextColor(accentColor());
        modeBadgeView.setMaxLines(1);
        modeBadgeView.setPadding(dp(8f), dp(3f), dp(8f), dp(3f));
        modeBadgeView.setBackground(StudioDrawables.pill(
            context, StudioDrawables.withAlpha(accentColor(), 0x26),
            StudioDrawables.withAlpha(accentColor(), 0x66), 0.6f));
        headerLeft.addView(modeBadgeView);

        final LinearLayout.LayoutParams hlLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        hlLp.rightMargin = dp(8f);
        header.addView(headerLeft, hlLp);

        resetBtn = new LinearLayout(context);
        resetBtn.setOrientation(LinearLayout.HORIZONTAL);
        resetBtn.setGravity(Gravity.CENTER_VERTICAL);
        resetBtn.setPadding(dp(11f), 0, dp(12f), 0);
        resetIconView = UiIcons.decorativeImage(
            context, R.drawable.ic_quiet_refresh, COLOR_INK_SECONDARY, 12f);
        resetBtn.addView(resetIconView, new LinearLayout.LayoutParams(dp(12f), dp(12f)));
        resetLabelView = new TextView(context);
        resetLabelView.setText("恢复线性");
        resetLabelView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        resetLabelView.setTypeface(Typeface.DEFAULT_BOLD);
        resetLabelView.setMaxLines(1);
        final LinearLayout.LayoutParams rLblLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rLblLp.leftMargin = dp(4f);
        resetBtn.addView(resetLabelView, rLblLp);
        UiModels.attachPressScale(resetBtn);
        resetBtn.setOnClickListener(v -> selectPreset(PressureCurve.MODE_LINEAR));
        resetBtnLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(30f));
        resetBtnLp.rightMargin = dp(8f);
        header.addView(resetBtn, resetBtnLp);

        doneBtnView = new TextView(context);
        doneBtnView.setText("完成");
        doneBtnView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        doneBtnView.setTypeface(Typeface.DEFAULT_BOLD);
        doneBtnView.setTextColor(Color.WHITE);
        doneBtnView.setGravity(Gravity.CENTER);
        doneBtnView.setMaxLines(1);
        doneBtnView.setPadding(dp(16f), 0, dp(16f), 0);
        doneBtnView.setTextColor(accentFgColor());
        doneBtnView.setBackground(StudioDrawables.pill(
            context, accentColor(), StudioDrawables.withAlpha(accentColor(), 0x99), 0.6f));
        UiModels.attachPressScale(doneBtnView);
        doneBtnView.setOnClickListener(v -> closeModal());
        header.addView(doneBtnView, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(30f)));
        modalCard.addView(header, UiModels.bottomMarginLp(context, 12f));

        // Preset Segmented Track
        final LinearLayout presetTrack = new LinearLayout(context);
        presetTrack.setOrientation(LinearLayout.HORIZONTAL);
        presetTrack.setGravity(Gravity.CENTER_VERTICAL);
        presetTrack.setPadding(dp(3f), dp(3f), dp(3f), dp(3f));
        presetTrack.setBackground(StudioDrawables.pill(
            context, COLOR_PANE_BG, COLOR_PANE_BORDER, 0.6f));
        for (int i = 0; i < PressureCurve.PRESET_OPTIONS.length; ++i) {
            final PressureCurve.PresetOption opt = PressureCurve.PRESET_OPTIONS[i];
            final TextView seg = new TextView(context);
            seg.setText(opt.label);
            seg.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            seg.setGravity(Gravity.CENTER);
            seg.setMaxLines(1);
            UiModels.attachPressScale(seg);
            seg.setOnClickListener(v -> selectPreset(opt.mode));
            presetSegButtons[i] = seg;
            final LinearLayout.LayoutParams segLp = new LinearLayout.LayoutParams(
                0, dp(30f), 1f);
            if (i + 1 < PressureCurve.PRESET_OPTIONS.length) {
                segLp.rightMargin = dp(3f);
            }
            presetTrack.addView(seg, segLp);
        }
        modalCard.addView(presetTrack, UiModels.bottomMarginLp(context, 12f));

        // Curve Editor Pane
        curvePane = new LinearLayout(context);
        curvePane.setOrientation(LinearLayout.VERTICAL);
        curvePane.setPadding(dp(12f), dp(12f), dp(12f), dp(12f));
        curvePane.setBackground(StudioDrawables.card(
            context, COLOR_PANE_BG, COLOR_PANE_BORDER, 14f, 0.6f));

        final LinearLayout curveHdr = new LinearLayout(context);
        curveHdr.setOrientation(LinearLayout.HORIZONTAL);
        curveHdr.setGravity(Gravity.CENTER_VERTICAL);
        final TextView curveTitle = new TextView(context);
        curveTitle.setText("响应曲线");
        curveTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        curveTitle.setTypeface(Typeface.DEFAULT_BOLD);
        curveTitle.setTextColor(COLOR_INK_SECONDARY);
        curveHdr.addView(curveTitle, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        coordsLabelView = new TextView(context);
        coordsLabelView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        coordsLabelView.setFontFeatureSettings("\"tnum\" 1");
        coordsLabelView.setTextColor(COLOR_INK_MUTED);
        coordsLabelView.setMaxLines(1);
        curveHdr.addView(coordsLabelView);
        curvePane.addView(curveHdr, UiModels.bottomMarginLp(context, 8f));

        curveCanvasView = new CurveCanvasView(context);
        curvePane.addView(curveCanvasView, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        modeDescView = new TextView(context);
        modeDescView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        modeDescView.setTextColor(COLOR_INK_MUTED);
        modeDescView.setMaxLines(2);
        final LinearLayout.LayoutParams descLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        descLp.topMargin = dp(8f);
        curvePane.addView(modeDescView, descLp);

        // Bypass Real-Time Pen Test Preview Pane
        sketchPane = new LinearLayout(context);
        sketchPane.setOrientation(LinearLayout.VERTICAL);
        sketchPane.setPadding(dp(12f), dp(12f), dp(12f), dp(12f));
        sketchPane.setBackground(StudioDrawables.card(
            context, COLOR_PANE_BG, COLOR_PANE_BORDER, 14f, 0.6f));

        final LinearLayout sketchHdr = new LinearLayout(context);
        sketchHdr.setOrientation(LinearLayout.HORIZONTAL);
        sketchHdr.setGravity(Gravity.CENTER_VERTICAL);
        final TextView sketchTitle = new TextView(context);
        sketchTitle.setText("旁路实时试笔预览");
        sketchTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        sketchTitle.setTypeface(Typeface.DEFAULT_BOLD);
        sketchTitle.setTextColor(COLOR_INK_SECONDARY);
        sketchHdr.addView(sketchTitle, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        clearBtn = new LinearLayout(context);
        clearBtn.setOrientation(LinearLayout.HORIZONTAL);
        clearBtn.setGravity(Gravity.CENTER_VERTICAL);
        clearBtn.setPadding(dp(9f), 0, dp(10f), 0);
        clearIconView = UiIcons.decorativeImage(
            context, R.drawable.ic_quiet_trash, COLOR_INK_SECONDARY, 12f);
        clearBtn.addView(clearIconView, new LinearLayout.LayoutParams(dp(12f), dp(12f)));
        clearLabelView = new TextView(context);
        clearLabelView.setText("清空");
        clearLabelView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        clearLabelView.setTypeface(Typeface.DEFAULT_BOLD);
        final LinearLayout.LayoutParams clrLblLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        clrLblLp.leftMargin = dp(4f);
        clearBtn.addView(clearLabelView, clrLblLp);
        UiModels.attachPressScale(clearBtn);
        clearBtn.setOnClickListener(v -> clearSketch());
        sketchHdr.addView(clearBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(26f)));
        sketchPane.addView(sketchHdr, UiModels.bottomMarginLp(context, 8f));

        // Tabular Live Telemetry Strip
        final LinearLayout telemetryCard = new LinearLayout(context);
        telemetryCard.setOrientation(LinearLayout.VERTICAL);
        telemetryCard.setPadding(dp(10f), dp(8f), dp(10f), dp(8f));
        telemetryCard.setBackground(StudioDrawables.card(
            context, 0xFF151A24, 0x14FFFFFF, 10f, 0.6f));

        final LinearLayout telTopRow = new LinearLayout(context);
        telTopRow.setOrientation(LinearLayout.HORIZONTAL);
        telTopRow.setGravity(Gravity.CENTER_VERTICAL);
        telemetryValueView = new TextView(context);
        telemetryValueView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        telemetryValueView.setTypeface(Typeface.DEFAULT_BOLD);
        telemetryValueView.setFontFeatureSettings("\"tnum\" 1");
        telemetryValueView.setMaxLines(1);
        telTopRow.addView(telemetryValueView, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        telemetrySourceBadge = new TextView(context);
        telemetrySourceBadge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        telemetrySourceBadge.setPadding(dp(7f), dp(2f), dp(7f), dp(2f));
        telemetrySourceBadge.setMaxLines(1);
        telTopRow.addView(telemetrySourceBadge);
        telemetryCard.addView(telTopRow, UiModels.bottomMarginLp(context, 5f));

        telemetryBarTrack = new FrameLayout(context);
        telemetryBarTrack.setBackground(StudioDrawables.pill(context, 0xFF1A202C, Color.TRANSPARENT, 0f));
        telemetryBarFill = new View(context);
        telemetryBarFill.setBackground(StudioDrawables.pill(context, accentColor(), Color.TRANSPARENT, 0f));
        telemetryBarFill.setPivotX(0f);
        telemetryBarFill.setScaleX(0f);
        telemetryBarTrack.addView(telemetryBarFill, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        telemetryCard.addView(telemetryBarTrack, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(4f)));
        sketchPane.addView(telemetryCard, UiModels.bottomMarginLp(context, 8f));

        sketchPreviewView = new SketchPreviewView(context);
        sketchPreviewView.setBackground(StudioDrawables.card(
            context, 0xFF090C11, 0x16FFFFFF, 10f, 0.6f));
        sketchPane.addView(sketchPreviewView, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        // Responsive body host
        bodyScrollView = new ScrollView(context);
        bodyScrollView.setFillViewport(true);
        bodyScrollView.setVerticalScrollBarEnabled(false);

        splitBody = new LinearLayout(context);
        bodyScrollView.addView(splitBody, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        modalCard.addView(bodyScrollView, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        addView(modalCard, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));

        applySplitOrientation(false);
        syncUiState();
    }

    private final class BoundedModalCardLayout extends LinearLayout {
        BoundedModalCardLayout(Context context) {
            super(context);
        }

        @Override
        protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
            final int parentW = MeasureSpec.getSize(widthMeasureSpec);
            final int parentH = MeasureSpec.getSize(heightMeasureSpec);
            final int targetW = parentW > 0
                ? Math.min(Math.round(parentW * 0.92f), dp(860f))
                : dp(860f);
            final int targetH = parentH > 0
                ? Math.min(Math.round(parentH * 0.90f), dp(590f))
                : dp(590f);
            super.onMeasure(
                MeasureSpec.makeMeasureSpec(targetW, MeasureSpec.EXACTLY),
                MeasureSpec.makeMeasureSpec(targetH, MeasureSpec.EXACTLY));
        }

        @Override
        protected void onSizeChanged(int w, int h, int oldw, int oldh) {
            super.onSizeChanged(w, h, oldw, oldh);
            final boolean stacked = w > 0 && w < dp(600f);
            if (stacked != lastStackedLayout) {
                post(() -> {
                    if (stacked != lastStackedLayout) {
                        applySplitOrientation(stacked);
                    }
                });
            }
        }
    }

    private void applySplitOrientation(boolean stacked) {
        lastStackedLayout = stacked;
        headerTitleView.setTextSize(TypedValue.COMPLEX_UNIT_SP, stacked ? 14f : 15.5f);
        resetBtn.setPadding(dp(stacked ? 8f : 11f), 0, dp(stacked ? 9f : 12f), 0);
        resetLabelView.setTextSize(TypedValue.COMPLEX_UNIT_SP, stacked ? 11f : 12f);
        resetBtnLp.rightMargin = dp(stacked ? 6f : 8f);
        resetBtn.setLayoutParams(resetBtnLp);
        doneBtnView.setTextSize(TypedValue.COMPLEX_UNIT_SP, stacked ? 11.5f : 12.5f);
        doneBtnView.setPadding(dp(stacked ? 12f : 16f), 0, dp(stacked ? 12f : 16f), 0);

        splitBody.removeAllViews();
        if (stacked) {
            splitBody.setOrientation(LinearLayout.VERTICAL);
            final LinearLayout.LayoutParams cPaneLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(296f));
            cPaneLp.bottomMargin = dp(12f);
            splitBody.addView(curvePane, cPaneLp);
            final LinearLayout.LayoutParams sPaneLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(296f));
            splitBody.addView(sketchPane, sPaneLp);
        } else {
            splitBody.setOrientation(LinearLayout.HORIZONTAL);
            final LinearLayout.LayoutParams cPaneLp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
            cPaneLp.rightMargin = dp(12f);
            splitBody.addView(curvePane, cPaneLp);
            final LinearLayout.LayoutParams sPaneLp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
            splitBody.addView(sketchPane, sPaneLp);
        }
    }

    @Override
    public boolean onHoverEvent(MotionEvent event) {
        // Consume any hover events over the modal scrim/card/curve pane so they
        // never fall through to the underlying TabletCanvasView.
        return true;
    }

    void open(PressureCurve.Config cfg) {
        this.draftConfig = PressureCurve.cloneConfig(cfg);
        this.previewCurve.setConfig(this.draftConfig);
        this.draggingHandle = 0;
        this.hasUncommittedDrag = false;
        this.activeStroke = null;
        this.liveActive = false;
        this.hoverActive = false;
        this.liveIsStylus = false;
        this.liveUsedFinger = false;
        this.liveRawPressure = 0f;
        this.liveMappedPressure = 0f;
        syncUiState();
        curveCanvasView.invalidate();
        sketchPreviewView.invalidate();
        setVisibility(View.VISIBLE);
        animateOpen();
    }

    void closeModal() {
        flushDragCommit();
        this.draggingHandle = 0;
        this.activeStroke = null;
        this.liveActive = false;
        this.hoverActive = false;
        this.liveIsStylus = false;
        this.liveUsedFinger = false;
        this.liveRawPressure = 0f;
        this.liveMappedPressure = 0f;
        setVisibility(View.GONE);
        if (callbacks != null) {
            callbacks.onClose();
        }
    }

    void dispose() {
        scrimView.animate().cancel();
        modalCard.animate().cancel();
    }

    private void animateOpen() {
        scrimView.animate().cancel();
        modalCard.animate().cancel();
        if (!UiModels.areAnimationsEnabled(getContext())) {
            scrimView.setAlpha(1f);
            modalCard.setAlpha(1f);
            modalCard.setScaleX(1f);
            modalCard.setScaleY(1f);
            return;
        }
        scrimView.setAlpha(0f);
        scrimView.animate().alpha(1f).setDuration(200L)
            .setInterpolator(UiModels.UI_SPRING_INTERPOLATOR).start();
        modalCard.setAlpha(0f);
        modalCard.setScaleX(0.95f);
        modalCard.setScaleY(0.95f);
        modalCard.animate().alpha(1f).scaleX(1f).scaleY(1f)
            .setDuration(240L).setInterpolator(UiModels.UI_SPRING_INTERPOLATOR).start();
    }

    private void flushDragCommit() {
        if (hasUncommittedDrag) {
            hasUncommittedDrag = false;
            if (callbacks != null) {
                callbacks.onChangeConfig(PressureCurve.cloneConfig(draftConfig));
            }
        }
    }

    private void selectPreset(String mode) {
        hasUncommittedDrag = false;
        draggingHandle = 0;
        if (PressureCurve.MODE_CUSTOM.equals(mode)) {
            draftConfig = PressureCurve.createCustomConfig(
                draftConfig.x1, draftConfig.y1, draftConfig.x2, draftConfig.y2);
        } else {
            draftConfig = PressureCurve.createPresetConfig(mode);
        }
        previewCurve.setConfig(draftConfig);
        if (liveRawPressure > 0f) {
            liveMappedPressure = previewCurve.evaluate(liveRawPressure);
        }
        if (callbacks != null) {
            callbacks.onChangeConfig(PressureCurve.cloneConfig(draftConfig));
        }
        syncUiState();
        curveCanvasView.invalidate();
        sketchPreviewView.invalidate();
    }

    private void clearSketch() {
        strokes.clear();
        activeStroke = null;
        totalSketchPoints = 0;
        hoverActive = false;
        liveActive = false;
        liveIsStylus = false;
        liveRawPressure = 0f;
        liveMappedPressure = 0f;
        liveUsedFinger = false;
        syncClearAndTelemetryUi();
        curveCanvasView.invalidate();
        sketchPreviewView.invalidate();
    }

    private void syncUiState() {
        syncCurveUiState();
        syncClearAndTelemetryUi();
    }

    private void syncCurveUiState() {
        final Context ctx = getContext();
        final String mode = draftConfig.mode != null ? draftConfig.mode : PressureCurve.MODE_LINEAR;
        if (!mode.equals(lastModeUiKey)) {
            lastModeUiKey = mode;
            final boolean isLinear = PressureCurve.MODE_LINEAR.equals(mode);
            modeBadgeView.setText(PressureCurve.modeLabel(mode));
            modeDescView.setText(PressureCurve.modeDescription(mode));

            resetBtn.setEnabled(!isLinear);
            resetBtn.setBackground(StudioDrawables.pill(
                ctx, isLinear ? 0xFF171B24 : 0xFF1E2432,
                isLinear ? 0x0FFFFFFF : 0x1AFFFFFF, 0.6f));
            UiIcons.tint(resetIconView, isLinear ? 0xFF646C7D : COLOR_INK_SECONDARY);
            resetLabelView.setTextColor(isLinear ? 0xFF646C7D : COLOR_INK_SECONDARY);

            for (int i = 0; i < PressureCurve.PRESET_OPTIONS.length; ++i) {
                final boolean selected = PressureCurve.PRESET_OPTIONS[i].mode.equals(mode);
                final TextView seg = presetSegButtons[i];
                seg.setBackground(selected
                    ? StudioDrawables.pill(ctx, accentColor(), StudioDrawables.withAlpha(accentColor(), 0x99), 0.6f)
                    : null);
                seg.setTypeface(selected ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
                seg.setTextColor(selected ? Color.WHITE : 0xFF9AA3B5);
            }
        }

        UiModels.setTextIfChanged(coordsLabelView, String.format(
            Locale.US,
            "P1(%.2f, %.2f)  P2(%.2f, %.2f)",
            draftConfig.x1, draftConfig.y1, draftConfig.x2, draftConfig.y2));
    }

    private void syncClearAndTelemetryUi() {
        final Context ctx = getContext();
        final int clearState = strokes.isEmpty() ? 0 : 1;
        if (clearState != lastClearBtnState) {
            lastClearBtnState = clearState;
            final boolean hasStrokes = clearState == 1;
            clearBtn.setEnabled(hasStrokes);
            clearBtn.setBackground(StudioDrawables.pill(
                ctx, hasStrokes ? 0xFF1E2432 : 0xFF141821,
                hasStrokes ? 0x1AFFFFFF : 0x0DFFFFFF, 0.6f));
            UiIcons.tint(clearIconView, hasStrokes ? COLOR_INK_SECONDARY : 0xFF646C7D);
            clearLabelView.setTextColor(hasStrokes ? COLOR_INK_SECONDARY : 0xFF646C7D);
        }

        UiModels.setTextIfChanged(telemetryValueView, String.format(
            Locale.US,
            "原始 %.2f  →  映射 %.2f",
            liveRawPressure, liveMappedPressure));
        if (liveActive != lastTelemetryActiveState) {
            lastTelemetryActiveState = liveActive;
            telemetryValueView.setTextColor(liveActive ? Color.WHITE : 0xFFB7C1D4);
        }

        final int sourceState = liveUsedFinger ? 2 : (liveIsStylus ? 1 : 0);
        if (sourceState != lastTelemetrySourceState) {
            lastTelemetrySourceState = sourceState;
            if (sourceState == 2) {
                telemetrySourceBadge.setText("手指模拟 · 请用笔实测");
                telemetrySourceBadge.setTextColor(0xFFFBBF24);
                telemetrySourceBadge.setBackground(StudioDrawables.pill(ctx, 0x26F59E0B, Color.TRANSPARENT, 0f));
            } else if (sourceState == 1) {
                telemetrySourceBadge.setText("手写笔实测");
                telemetrySourceBadge.setTextColor(accentColor());
                telemetrySourceBadge.setBackground(StudioDrawables.pill(ctx, 0x16FFFFFF, Color.TRANSPARENT, 0f));
            } else {
                telemetrySourceBadge.setText("就绪");
                telemetrySourceBadge.setTextColor(0xFF7C8598);
                telemetrySourceBadge.setBackground(StudioDrawables.pill(ctx, 0x16FFFFFF, Color.TRANSPARENT, 0f));
            }
        }

        telemetryBarFill.setPivotX(0f);
        telemetryBarFill.setScaleX(PressureCurve.clamp01Float(liveMappedPressure));
    }

    // -------------------------------------------------------------------------
    // Interactive Cubic-Bezier Curve Canvas
    // -------------------------------------------------------------------------

    private final class CurveCanvasView extends View {
        private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint gridPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint diagPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint tangentPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint glowPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint curvePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint guidePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint handleFillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint handleStrokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint labelPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path areaPath = new Path();
        private final Path curvePath = new Path();
        private final RectF plotRect = new RectF();

        private float grabOffsetX;
        private float grabOffsetY;

        CurveCanvasView(Context context) {
            super(context);
            gridPaint.setStyle(Paint.Style.STROKE);
            diagPaint.setStyle(Paint.Style.STROKE);
            diagPaint.setColor(0x38FFFFFF);
            diagPaint.setStrokeWidth(Math.max(1f, dpF(1.1f)));
            diagPaint.setPathEffect(new DashPathEffect(new float[] { dpF(4f), dpF(4f) }, 0f));

            tangentPaint.setStyle(Paint.Style.STROKE);
            tangentPaint.setColor(StudioDrawables.withAlpha(accentColor(), 0x73));
            tangentPaint.setStrokeWidth(Math.max(1f, dpF(1.2f)));

            glowPaint.setStyle(Paint.Style.STROKE);
            glowPaint.setColor(StudioDrawables.withAlpha(accentColor(), 0x42));
            glowPaint.setStrokeWidth(dpF(6f));
            glowPaint.setStrokeCap(Paint.Cap.ROUND);
            glowPaint.setStrokeJoin(Paint.Join.ROUND);

            curvePaint.setStyle(Paint.Style.STROKE);
            curvePaint.setColor(0xFF4C8DFF);
            curvePaint.setStrokeWidth(dpF(2.4f));
            curvePaint.setStrokeCap(Paint.Cap.ROUND);
            curvePaint.setStrokeJoin(Paint.Join.ROUND);

            guidePaint.setStyle(Paint.Style.STROKE);
            guidePaint.setColor(StudioDrawables.withAlpha(accentColor(), 0x73));
            guidePaint.setStrokeWidth(Math.max(1f, dpF(1f)));
            guidePaint.setPathEffect(new DashPathEffect(new float[] { dpF(3f), dpF(3f) }, 0f));

            handleStrokePaint.setStyle(Paint.Style.STROKE);
            handleStrokePaint.setStrokeWidth(dpF(2.2f));

            labelPaint.setTextSize(TypedValue.applyDimension(
                TypedValue.COMPLEX_UNIT_SP, 10f, getResources().getDisplayMetrics()));
        }

        private void computePlotRect(int w, int h, RectF out) {
            final float padX = dpF(26f);
            final float padY = dpF(22f);
            final float availW = Math.max(1f, w - padX * 2f);
            final float availH = Math.max(1f, h - padY * 2f);
            final float size = Math.min(availW, availH);
            final float left = (w - size) * 0.5f;
            final float top = (h - size) * 0.5f;
            out.set(left, top, left + size, top + size);
        }

        private float normXToCanvas(double nx) {
            return plotRect.left + (float) PressureCurve.clamp01(nx) * plotRect.width();
        }

        private float normYToCanvas(double ny) {
            return plotRect.top + (1f - (float) PressureCurve.clamp01(ny)) * plotRect.height();
        }

        private double canvasToNormX(float px) {
            return plotRect.width() > 0f ? (px - plotRect.left) / plotRect.width() : 0.5;
        }

        private double canvasToNormY(float py) {
            return plotRect.height() > 0f ? 1.0 - (py - plotRect.top) / plotRect.height() : 0.5;
        }

        @SuppressLint("ClickableViewAccessibility")
        @Override
        public boolean onTouchEvent(MotionEvent event) {
            if (getWidth() <= 0 || getHeight() <= 0) {
                return false;
            }
            computePlotRect(getWidth(), getHeight(), plotRect);
            final float p1x = normXToCanvas(draftConfig.x1);
            final float p1y = normYToCanvas(draftConfig.y1);
            final float p2x = normXToCanvas(draftConfig.x2);
            final float p2y = normYToCanvas(draftConfig.y2);

            final int action = event.getActionMasked();
            final float ex = event.getX();
            final float ey = event.getY();

            if (action == MotionEvent.ACTION_DOWN) {
                final float hitR = dpF(HANDLE_HIT_RADIUS_DP);
                final float d1 = (float) Math.hypot(ex - p1x, ey - p1y);
                final float d2 = (float) Math.hypot(ex - p2x, ey - p2y);
                int chosen = 0;
                if (d1 <= hitR && (d1 <= d2 || d2 > hitR)) {
                    chosen = 1;
                    grabOffsetX = ex - p1x;
                    grabOffsetY = ey - p1y;
                } else if (d2 <= hitR) {
                    chosen = 2;
                    grabOffsetX = ex - p2x;
                    grabOffsetY = ey - p2y;
                }
                draggingHandle = chosen;
                if (chosen != 0 && getParent() != null) {
                    getParent().requestDisallowInterceptTouchEvent(true);
                }
                invalidate();
                return chosen != 0;
            }

            if (action == MotionEvent.ACTION_MOVE) {
                if (draggingHandle == 0) {
                    return false;
                }
                final float targetX = ex - grabOffsetX;
                final float targetY = ey - grabOffsetY;
                final double nx = PressureCurve.clampControlX(canvasToNormX(targetX));
                final double ny = PressureCurve.clampControlY(canvasToNormY(targetY));

                draftConfig = (draggingHandle == 1)
                    ? PressureCurve.createCustomConfig(nx, ny, draftConfig.x2, draftConfig.y2)
                    : PressureCurve.createCustomConfig(draftConfig.x1, draftConfig.y1, nx, ny);
                previewCurve.setConfig(draftConfig);
                hasUncommittedDrag = true;
                if (liveRawPressure > 0f) {
                    liveMappedPressure = previewCurve.evaluate(liveRawPressure);
                    syncClearAndTelemetryUi();
                }
                syncCurveUiState();
                invalidate();
                sketchPreviewView.invalidate();
                return true;
            }

            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                if (draggingHandle != 0) {
                    draggingHandle = 0;
                    flushDragCommit();
                    invalidate();
                }
                if (getParent() != null) {
                    getParent().requestDisallowInterceptTouchEvent(false);
                }
                return true;
            }
            return super.onTouchEvent(event);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            final int w = getWidth();
            final int h = getHeight();
            if (w <= 0 || h <= 0) return;

            computePlotRect(w, h, plotRect);
            final float left = plotRect.left;
            final float top = plotRect.top;
            final float right = plotRect.right;
            final float bottom = plotRect.bottom;
            final float size = plotRect.width();

            fillPaint.setColor(0xFF090C11);
            canvas.drawRect(plotRect, fillPaint);

            // 4x4 grid
            gridPaint.setColor(0x12FFFFFF);
            gridPaint.setStrokeWidth(Math.max(1f, dpF(0.8f)));
            for (int i = 1; i <= 3; ++i) {
                final float f = i * 0.25f;
                final float gx = left + size * f;
                final float gy = top + size * f;
                canvas.drawLine(gx, top, gx, bottom, gridPaint);
                canvas.drawLine(left, gy, right, gy, gridPaint);
            }

            // Outer border
            gridPaint.setColor(0x29FFFFFF);
            gridPaint.setStrokeWidth(Math.max(1f, dpF(1f)));
            canvas.drawRect(plotRect, gridPaint);

            // 45-degree linear reference dashed diagonal
            canvas.drawLine(left, bottom, right, top, diagPaint);

            // Shaded area & curve path
            areaPath.reset();
            curvePath.reset();
            areaPath.moveTo(left, bottom);
            final int steps = 64;
            for (int i = 0; i <= steps; ++i) {
                final float nx = (float) i / (float) steps;
                final float ny = previewCurve.evaluate(nx);
                final float cx = normXToCanvas(nx);
                final float cy = normYToCanvas(ny);
                areaPath.lineTo(cx, cy);
                if (i == 0) {
                    curvePath.moveTo(cx, cy);
                } else {
                    curvePath.lineTo(cx, cy);
                }
            }
            areaPath.lineTo(right, bottom);
            areaPath.close();
            fillPaint.setColor(StudioDrawables.withAlpha(accentColor(), 0x1C));
            canvas.drawPath(areaPath, fillPaint);

            // Tangent handle lines
            final float p1x = normXToCanvas(draftConfig.x1);
            final float p1y = normYToCanvas(draftConfig.y1);
            final float p2x = normXToCanvas(draftConfig.x2);
            final float p2y = normYToCanvas(draftConfig.y2);
            canvas.drawLine(left, bottom, p1x, p1y, tangentPaint);
            canvas.drawLine(right, top, p2x, p2y, tangentPaint);

            // Curve glow + main stroke
            canvas.drawPath(curvePath, glowPaint);
            canvas.drawPath(curvePath, curvePaint);

            // Live operating point from test sketch canvas
            if (liveActive) {
                final float opX = normXToCanvas(liveRawPressure);
                final float opY = normYToCanvas(liveMappedPressure);
                canvas.drawLine(opX, bottom, opX, opY, guidePaint);
                canvas.drawLine(opX, opY, left, opY, guidePaint);

                fillPaint.setColor(StudioDrawables.withAlpha(accentColor(), 0x47));
                canvas.drawCircle(opX, opY, dpF(10f), fillPaint);

                fillPaint.setColor(Color.WHITE);
                canvas.drawCircle(opX, opY, dpF(4.5f), fillPaint);
                handleStrokePaint.setColor(accentColor());
                canvas.drawCircle(opX, opY, dpF(4.5f), handleStrokePaint);
            }

            // Endpoints P0 & P3
            fillPaint.setColor(0xFF737D91);
            canvas.drawCircle(left, bottom, dpF(3.2f), fillPaint);
            canvas.drawCircle(right, top, dpF(3.2f), fillPaint);

            // Draggable handles P1 & P2
            drawHandle(canvas, p1x, p1y, "P1", draggingHandle == 1);
            drawHandle(canvas, p2x, p2y, "P2", draggingHandle == 2);

            // Axis labels
            labelPaint.setColor(0xCC858D9D);
            labelPaint.setTextAlign(Paint.Align.LEFT);
            canvas.drawText("0", left, bottom + dpF(13f), labelPaint);
            labelPaint.setTextAlign(Paint.Align.RIGHT);
            canvas.drawText("1.0", right, bottom + dpF(13f), labelPaint);
            canvas.drawText("1.0", left - dpF(5f), top + dpF(8f), labelPaint);
            labelPaint.setTextAlign(Paint.Align.CENTER);
            canvas.drawText("输入压感", left + size * 0.5f, bottom + dpF(13f), labelPaint);
        }

        private void drawHandle(Canvas canvas, float hx, float hy, String tag, boolean active) {
            if (active) {
                fillPaint.setColor(StudioDrawables.withAlpha(accentColor(), 0x42));
                canvas.drawCircle(hx, hy, dpF(17f), fillPaint);
            }
            final float r = dpF(active ? 9f : 7.5f);
            handleFillPaint.setColor(0xFF151922);
            canvas.drawCircle(hx, hy, r, handleFillPaint);
            handleStrokePaint.setColor(active ? Color.WHITE : accentColor());
            canvas.drawCircle(hx, hy, r, handleStrokePaint);

            fillPaint.setColor(active ? Color.WHITE : StudioDrawables.withAlpha(accentColor(), 0xCC));
            canvas.drawCircle(hx, hy, dpF(2.4f), fillPaint);

            final float labelY = (hy - plotRect.top) < dpF(22f) ? hy + dpF(18f) : hy - dpF(12f);
            labelPaint.setColor(active ? Color.WHITE : 0xD9D6DBE5);
            labelPaint.setTextAlign(Paint.Align.CENTER);
            canvas.drawText(tag, hx, labelY, labelPaint);
        }
    }

    // -------------------------------------------------------------------------
    // Bypass Local-Only Pen Test Sketch Preview Canvas
    // -------------------------------------------------------------------------

    private final class SketchPreviewView extends View {
        private final Paint dotPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint hintPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint hoverPaint = new Paint(Paint.ANTI_ALIAS_FLAG);

        SketchPreviewView(Context context) {
            super(context);
            dotPaint.setColor(0x12FFFFFF);
            hintPaint.setTextAlign(Paint.Align.CENTER);

            strokePaint.setStyle(Paint.Style.STROKE);
            strokePaint.setStrokeCap(Paint.Cap.ROUND);
            strokePaint.setStrokeJoin(Paint.Join.ROUND);

            hoverPaint.setStyle(Paint.Style.STROKE);
            hoverPaint.setColor(StudioDrawables.withAlpha(accentColor(), 0x8C));
            hoverPaint.setStrokeWidth(Math.max(1f, dpF(1.2f)));
        }

        private float strokeWidthForMapped(float mapped) {
            return dpF(1.6f + PressureCurve.clamp01Float(mapped) * 16.4f);
        }

        private void trimCapacityIfNeeded() {
            while (totalSketchPoints > MAX_SKETCH_POINTS && strokes.size() > 1) {
                final SketchStroke removed = strokes.remove(0);
                totalSketchPoints -= removed.points.size();
            }
        }

        @SuppressLint("ClickableViewAccessibility")
        @Override
        public boolean onTouchEvent(MotionEvent event) {
            // Bypass preview strictly stays local — never calls NativeBridge or PenInputRouter.
            final int action = event.getActionMasked();
            if (action == MotionEvent.ACTION_DOWN && getParent() != null) {
                getParent().requestDisallowInterceptTouchEvent(true);
            }
            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                if (getParent() != null) {
                    getParent().requestDisallowInterceptTouchEvent(false);
                }
            }

            final int toolType = event.getToolType(0);
            final boolean isStylus = PenInputRouter.isStylusToolType(toolType);
            final boolean isEraser = toolType == MotionEvent.TOOL_TYPE_ERASER;

            if (action == MotionEvent.ACTION_DOWN) {
                final float rawP = resolvePressure(isStylus, event.getPressure());
                final SketchStroke stroke = new SketchStroke(isEraser);
                stroke.points.add(new SketchPoint(event.getX(), event.getY(), rawP));
                activeStroke = stroke;
                strokes.add(stroke);
                totalSketchPoints += 1;
                trimCapacityIfNeeded();

                liveActive = true;
                liveIsStylus = isStylus;
                liveUsedFinger = !isStylus;
                liveRawPressure = rawP;
                liveMappedPressure = previewCurve.evaluate(rawP);
                syncClearAndTelemetryUi();
                invalidate();
                curveCanvasView.invalidate();
                return true;
            }

            if (action == MotionEvent.ACTION_MOVE) {
                if (activeStroke != null) {
                    final int hist = event.getHistorySize();
                    for (int h = 0; h < hist; ++h) {
                        final float hp = resolvePressure(isStylus, event.getHistoricalPressure(0, h));
                        activeStroke.points.add(new SketchPoint(
                            event.getHistoricalX(0, h), event.getHistoricalY(0, h), hp));
                        totalSketchPoints += 1;
                    }
                    final float rawP = resolvePressure(isStylus, event.getPressure());
                    activeStroke.points.add(new SketchPoint(event.getX(), event.getY(), rawP));
                    totalSketchPoints += 1;
                    trimCapacityIfNeeded();

                    liveActive = true;
                    liveIsStylus = isStylus;
                    liveUsedFinger = !isStylus;
                    liveRawPressure = rawP;
                    liveMappedPressure = previewCurve.evaluate(rawP);
                }
                syncClearAndTelemetryUi();
                invalidate();
                curveCanvasView.invalidate();
                return true;
            }

            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                activeStroke = null;
                liveActive = false;
                syncClearAndTelemetryUi();
                invalidate();
                curveCanvasView.invalidate();
                return true;
            }
            return super.onTouchEvent(event);
        }

        private float resolvePressure(boolean isStylus, float eventPressure) {
            if (isStylus) {
                return PressureCurve.clamp01Float(eventPressure);
            }
            return (eventPressure > 0.01f && eventPressure < 0.99f)
                ? PressureCurve.clamp01Float(eventPressure)
                : 0.48f;
        }

        @Override
        public boolean onHoverEvent(MotionEvent event) {
            final int action = event.getActionMasked();
            if (action == MotionEvent.ACTION_HOVER_ENTER || action == MotionEvent.ACTION_HOVER_MOVE) {
                hoverActive = true;
                hoverX = event.getX();
                hoverY = event.getY();
                invalidate();
                return true;
            }
            if (action == MotionEvent.ACTION_HOVER_EXIT) {
                hoverActive = false;
                invalidate();
                return true;
            }
            return super.onHoverEvent(event);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            final int w = getWidth();
            final int h = getHeight();
            if (w <= 0 || h <= 0) return;

            // Subtle dot grid
            final float step = dpF(20f);
            final float dotR = Math.max(1f, dpF(0.8f));
            for (float gx = dpF(18f); gx < w - dpF(8f); gx += step) {
                for (float gy = dpF(18f); gy < h - dpF(8f); gy += step) {
                    canvas.drawCircle(gx, gy, dotR, dotPaint);
                }
            }

            if (strokes.isEmpty()) {
                hintPaint.setColor(0xB8858D9D);
                hintPaint.setTextSize(TypedValue.applyDimension(
                    TypedValue.COMPLEX_UNIT_SP, 11.5f, getResources().getDisplayMetrics()));
                canvas.drawText("直接在此试画（仅本地预览，不发送到主机）",
                    w * 0.5f, h * 0.5f - dpF(6f), hintPaint);
                hintPaint.setColor(0x7A858D9D);
                hintPaint.setTextSize(TypedValue.applyDimension(
                    TypedValue.COMPLEX_UNIT_SP, 10f, getResources().getDisplayMetrics()));
                canvas.drawText("线条粗细随映射压感实时变化",
                    w * 0.5f, h * 0.5f + dpF(14f), hintPaint);
            } else {
                for (final SketchStroke stroke : strokes) {
                    final List<SketchPoint> pts = stroke.points;
                    if (pts.isEmpty()) continue;
                    final int color = stroke.isEraser ? 0xFFFBBF24 : 0xFFE2ECFF;
                    if (pts.size() == 1) {
                        final SketchPoint p0 = pts.get(0);
                        final float mapped = previewCurve.evaluate(p0.rawPressure);
                        dotPaint.setColor(color);
                        canvas.drawCircle(p0.x, p0.y, strokeWidthForMapped(mapped) * 0.5f, dotPaint);
                        dotPaint.setColor(0x12FFFFFF);
                        continue;
                    }
                    strokePaint.setColor(color);
                    for (int i = 1; i < pts.size(); ++i) {
                        final SketchPoint prev = pts.get(i - 1);
                        final SketchPoint curr = pts.get(i);
                        final float mapped = previewCurve.evaluate(curr.rawPressure);
                        strokePaint.setStrokeWidth(strokeWidthForMapped(mapped));
                        canvas.drawLine(prev.x, prev.y, curr.x, curr.y, strokePaint);
                    }
                }
            }

            if (hoverActive && !liveActive) {
                canvas.drawCircle(hoverX, hoverY, dpF(6f), hoverPaint);
            }
        }
    }

    private int dp(float val) {
        return DeviceLayout.dp(getContext(), val);
    }

    private float dpF(float val) {
        final float density = getResources().getDisplayMetrics().density;
        return val * (density > 0f ? density : 1f);
    }
}
