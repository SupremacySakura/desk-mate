package dev.deskmate.client;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.util.TypedValue;
import android.view.MotionEvent;
import android.view.View;

// -------------------------------------------------------------------------
// OLED Canvas Surface & Zero-Latency Stylus Reticle
// -------------------------------------------------------------------------

final class TabletCanvasView extends View {
    interface Host {
        boolean disposed();
        boolean transitioning();
        boolean editing();
        boolean erasing();
        boolean proportional();
        String aspectRatio();
        PenRoutingLogic.SurfaceRect activeRect(float width, float height, float inset);
        boolean onTouch(MotionEvent event);
        boolean onHover(MotionEvent event);
    }

    private final int backgroundColor;
    private final Host host;

    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint bracketPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint reticleOuterFill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint reticleOuterStroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint reticleInnerFill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint reticleInnerStroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF outerRect = new RectF();
    private final RectF activeRectF = new RectF();
    private final Path bracketPath = new Path();

    private boolean surfaceLayoutReady;
    private float curLeft;
    private float curTop;
    private float curWidth = 400f;
    private float curHeight = 250f;
    private float animTargetLeft;
    private float animTargetTop;
    private float animTargetWidth;
    private float animTargetHeight;
    private ValueAnimator boundsAnimator;

    private PenRoutingLogic.VisualFeedback penFeedback =
        new PenRoutingLogic.VisualFeedback(false, false, 0f, 0f, 0f, false);

    TabletCanvasView(Context context, int backgroundColor, Host host) {
        super(context);
        this.backgroundColor = backgroundColor;
        this.host = host;
        strokePaint.setStyle(Paint.Style.STROKE);
        bracketPaint.setStyle(Paint.Style.STROKE);
        bracketPaint.setStrokeCap(Paint.Cap.ROUND);
        bracketPaint.setStrokeJoin(Paint.Join.ROUND);

        textPaint.setTextSize(TypedValue.applyDimension(
            TypedValue.COMPLEX_UNIT_SP, 10.5f, getResources().getDisplayMetrics()));
        textPaint.setTextAlign(Paint.Align.CENTER);
        textPaint.setFontFeatureSettings("\"tnum\" 1");
        textPaint.setLetterSpacing(0.03f);

        reticleOuterStroke.setStyle(Paint.Style.STROKE);
        reticleOuterStroke.setStrokeWidth(Math.max(1f, dpF(0.6f)));
        reticleInnerStroke.setStyle(Paint.Style.STROKE);
        reticleInnerStroke.setStrokeWidth(Math.max(1.5f, dpF(1f)));
    }

    void dispose() {
        if (boundsAnimator != null) {
            boundsAnimator.cancel();
            boundsAnimator = null;
        }
    }

    void clearPenFeedback() {
        penFeedback = new PenRoutingLogic.VisualFeedback(
            false, false, penFeedback.x, penFeedback.y, 0f, host.erasing());
        invalidate();
    }

    void onPenFeedback(PenRoutingLogic.VisualFeedback fb) {
        penFeedback = fb;
        invalidate();
    }

    PenRoutingLogic.SurfaceRect targetSurfaceRect() {
        final float w = Math.max(1f, getWidth());
        final float h = Math.max(1f, getHeight());
        return host.activeRect(w, h, dpF(14f));
    }

    void syncTargetRect(boolean animate) {
        if (host.disposed() || getWidth() <= 0 || getHeight() <= 0) {
            return;
        }
        final PenRoutingLogic.SurfaceRect target = targetSurfaceRect();
        if (!surfaceLayoutReady || !animate || host.transitioning()
                || !UiModels.areAnimationsEnabled(getContext())) {
            surfaceLayoutReady = true;
            if (boundsAnimator != null) {
                boundsAnimator.cancel();
            }
            curLeft = target.left;
            curTop = target.top;
            curWidth = target.width;
            curHeight = target.height;
            invalidate();
            return;
        }
        if (boundsAnimator != null && boundsAnimator.isRunning()
                && Math.abs(animTargetLeft - target.left) < 0.5f
                && Math.abs(animTargetTop - target.top) < 0.5f
                && Math.abs(animTargetWidth - target.width) < 0.5f
                && Math.abs(animTargetHeight - target.height) < 0.5f) {
            return;
        }
        final float startL = curLeft;
        final float startT = curTop;
        final float startW = curWidth;
        final float startH = curHeight;
        if (Math.abs(startL - target.left) < 0.5f && Math.abs(startT - target.top) < 0.5f
                && Math.abs(startW - target.width) < 0.5f && Math.abs(startH - target.height) < 0.5f) {
            return;
        }
        if (boundsAnimator != null) {
            boundsAnimator.cancel();
        }
        animTargetLeft = target.left;
        animTargetTop = target.top;
        animTargetWidth = target.width;
        animTargetHeight = target.height;
        boundsAnimator = ValueAnimator.ofFloat(0f, 1f);
        boundsAnimator.setDuration(320L);
        boundsAnimator.setInterpolator(UiModels.UI_SPRING_INTERPOLATOR);
        boundsAnimator.addUpdateListener(anim -> {
            final float t = (Float) anim.getAnimatedValue();
            curLeft = startL + (target.left - startL) * t;
            curTop = startT + (target.top - startT) * t;
            curWidth = startW + (target.width - startW) * t;
            curHeight = startH + (target.height - startH) * t;
            invalidate();
        });
        boundsAnimator.start();
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        if (w > 0 && h > 0) {
            syncTargetRect(surfaceLayoutReady && !host.transitioning());
        }
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        return host.onTouch(event);
    }

    @Override
    public boolean onHoverEvent(MotionEvent event) {
        return host.onHover(event);
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        final int w = getWidth();
        final int h = getHeight();
        if (w <= 0 || h <= 0) return;

        // Outer OLED canvas container
        final float outerRadius = dpF(16f);
        outerRect.set(0f, 0f, w, h);
        fillPaint.setColor(backgroundColor);
        canvas.drawRoundRect(outerRect, outerRadius, outerRadius, fillPaint);

        strokePaint.setStrokeWidth(Math.max(1f, dpF(0.6f)));
        strokePaint.setColor(0x0EFFFFFF);
        outerRect.inset(0.5f, 0.5f);
        canvas.drawRoundRect(outerRect, outerRadius, outerRadius, strokePaint);

        // Active mapped surface
        activeRectF.set(curLeft, curTop, curLeft + curWidth, curTop + curHeight);
        final float innerRadius = dpF(14f);
        fillPaint.setColor(host.erasing() ? 0xFF14100A : 0xFF0D1017);
        canvas.drawRoundRect(activeRectF, innerRadius, innerRadius, fillPaint);

        strokePaint.setStrokeWidth(Math.max(1f, dpF(0.7f)));
        strokePaint.setColor(host.erasing() ? 0x52F59E0B : (host.editing() ? 0x4D3D82FF : 0x18FFFFFF));
        canvas.drawRoundRect(activeRectF, innerRadius, innerRadius, strokePaint);

        // 4 L-shaped registration brackets
        drawCornerBrackets(canvas, activeRectF);

        // Bottom watermark / mode banner
        final String bannerText;
        final int bannerColor;
        if (host.editing()) {
            bannerText = "快捷键编辑模式已开启 · 轻触侧栏按键可直接修改，点「完成」恢复绘画";
            bannerColor = 0xFF8AB4FF;
        } else if (host.erasing()) {
            bannerText = "软橡皮已开启 · 再次轻触橡皮按键切回画笔";
            bannerColor = 0xFFE5A93B;
        } else if (host.proportional()) {
            bannerText = host.aspectRatio() + " · 等比映射";
            bannerColor = 0xFF535D70;
        } else {
            bannerText = "铺满画布";
            bannerColor = 0xFF535D70;
        }
        textPaint.setColor(bannerColor);
        canvas.drawText(
            bannerText,
            activeRectF.centerX(),
            activeRectF.bottom - dpF(10f),
            textPaint);

        // Zero-latency stylus hover/contact reticle
        final int accentColor = StudioDrawables.palette(getContext()).accent;
        if (penFeedback.active) {
            final float outerDiaDp = penFeedback.inContact
                ? (26f + penFeedback.pressure * 20f) : 24f;
            final float innerDiaDp = penFeedback.inContact
                ? (7f + penFeedback.pressure * 7f) : 7f;

            reticleOuterFill.setColor(penFeedback.inContact
                ? (penFeedback.eraser ? 0x26F59E0B : StudioDrawables.withAlpha(accentColor, 0x24))
                : (penFeedback.eraser ? 0x12F59E0B : StudioDrawables.withAlpha(accentColor, 0x14)));
            reticleOuterStroke.setColor(penFeedback.eraser
                ? 0x55FBBF24 : StudioDrawables.withAlpha(accentColor, 0x55));

            reticleInnerFill.setColor(penFeedback.inContact
                ? (penFeedback.eraser ? 0xFFFBBF24 : accentColor)
                : StudioDrawables.withAlpha(accentColor, 0x55));
            reticleInnerStroke.setColor(penFeedback.eraser
                ? 0xFFFCD34D : StudioDrawables.withAlpha(accentColor, 0xD0));

            final float outerR = dpF(outerDiaDp) * 0.5f;
            final float innerR = dpF(innerDiaDp) * 0.5f;
            canvas.drawCircle(penFeedback.x, penFeedback.y, outerR, reticleOuterFill);
            canvas.drawCircle(penFeedback.x, penFeedback.y, outerR, reticleOuterStroke);
            canvas.drawCircle(penFeedback.x, penFeedback.y, innerR, reticleInnerFill);
            canvas.drawCircle(penFeedback.x, penFeedback.y, innerR, reticleInnerStroke);
        }
    }

    private void drawCornerBrackets(Canvas canvas, RectF rect) {
        final float inset = dpF(8f);
        final float arm = dpF(14f);
        final float cornerR = dpF(4f);
        final int accentColor = StudioDrawables.palette(getContext()).accent;
        bracketPaint.setStrokeWidth(Math.max(2f, dpF(1.5f)));
        bracketPaint.setColor(host.erasing()
            ? 0x99F59E0B
            : (host.editing()
                ? StudioDrawables.withAlpha(accentColor, 0x80)
                : (host.proportional()
                    ? StudioDrawables.withAlpha(accentColor, 0x66)
                    : 0x2EFFFFFF)));

        final float left = rect.left + inset;
        final float top = rect.top + inset;
        final float right = rect.right - inset;
        final float bottom = rect.bottom - inset;
        if (right - left < arm * 2f || bottom - top < arm * 2f) {
            return;
        }

        // Top-left
        bracketPath.reset();
        bracketPath.moveTo(left, top + arm);
        bracketPath.lineTo(left, top + cornerR);
        bracketPath.quadTo(left, top, left + cornerR, top);
        bracketPath.lineTo(left + arm, top);
        canvas.drawPath(bracketPath, bracketPaint);

        // Top-right
        bracketPath.reset();
        bracketPath.moveTo(right - arm, top);
        bracketPath.lineTo(right - cornerR, top);
        bracketPath.quadTo(right, top, right, top + cornerR);
        bracketPath.lineTo(right, top + arm);
        canvas.drawPath(bracketPath, bracketPaint);

        // Bottom-left
        bracketPath.reset();
        bracketPath.moveTo(left, bottom - arm);
        bracketPath.lineTo(left, bottom - cornerR);
        bracketPath.quadTo(left, bottom, left + cornerR, bottom);
        bracketPath.lineTo(left + arm, bottom);
        canvas.drawPath(bracketPath, bracketPaint);

        // Bottom-right
        bracketPath.reset();
        bracketPath.moveTo(right - arm, bottom);
        bracketPath.lineTo(right - cornerR, bottom);
        bracketPath.quadTo(right, bottom, right, bottom - cornerR);
        bracketPath.lineTo(right, bottom - arm);
        canvas.drawPath(bracketPath, bracketPaint);
    }

    private float dpF(float val) {
        final float density = getResources().getDisplayMetrics().density;
        return val * (density > 0f ? density : 1f);
    }
}
