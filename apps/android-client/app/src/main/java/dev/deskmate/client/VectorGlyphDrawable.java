package dev.deskmate.client;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.drawable.Drawable;
import android.view.View;
import android.widget.ImageView;

/**
 * Pure Canvas linear vector icons (24x24 virtual coordinate space, 1.85 stroke)
 * providing crisp mechanical gear, all 10 mobile settings category glyphs, and
 * Moonlight V+ navigation/action icons with zero external icon libraries.
 */
final class VectorGlyphDrawable extends Drawable {
    enum Glyph {
        // 10 Settings categories
        CAT_VIDEO,
        CAT_DISPLAY,
        CAT_CONNECT,
        CAT_TOUCH,
        CAT_STYLUS,
        CAT_AUDIO,
        CAT_CLIPBOARD,
        CAT_APPEARANCE,
        CAT_DIAGNOSTICS,
        CAT_ABOUT,
        // Navigation & action icons
        GEAR,
        APP_LOGO,
        SCAN_QR,
        FLASHLIGHT,
        KEY_PAIR,
        STATUS_PULSE,
        REFRESH,
        PLUS,
        BACK,
        GRID,
        LIST,
        PLAY,
        CHEVRON_RIGHT,
        CHEVRON_DOWN,
        CLOSE,
        COPY,
        CHECK,
        // OS & mode glyphs
        OS_MAC,
        OS_WINDOWS,
        OS_DESKTOP,
        MODE_EXTEND,
        MODE_MIRROR,
        MODE_TABLET,
        MODE_TRACKPAD
    }

    private final Glyph glyph;
    private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private final RectF rectF = new RectF();
    private int color;

    VectorGlyphDrawable(Glyph glyph, int color) {
        this.glyph = glyph;
        this.color = color;
        strokePaint.setStyle(Paint.Style.STROKE);
        strokePaint.setStrokeCap(Paint.Cap.ROUND);
        strokePaint.setStrokeJoin(Paint.Join.ROUND);
        strokePaint.setColor(color);
        fillPaint.setStyle(Paint.Style.FILL);
        fillPaint.setColor(color);
    }

    void setColor(int newColor) {
        if (this.color != newColor) {
            this.color = newColor;
            strokePaint.setColor(newColor);
            fillPaint.setColor(newColor);
            invalidateSelf();
        }
    }

    static ImageView createView(Context context, Glyph glyph, int color, float sizeDp) {
        final ImageView iv = new ImageView(context);
        iv.setImageDrawable(new VectorGlyphDrawable(glyph, color));
        iv.setScaleType(ImageView.ScaleType.FIT_CENTER);
        iv.setContentDescription(null);
        iv.setFocusable(false);
        iv.setClickable(false);
        iv.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        final int px = DeviceLayout.dp(context, sizeDp);
        iv.setMinimumWidth(px);
        iv.setMinimumHeight(px);
        return iv;
    }

    static void updateViewColor(ImageView iv, int color) {
        if (iv != null && iv.getDrawable() instanceof VectorGlyphDrawable) {
            ((VectorGlyphDrawable) iv.getDrawable()).setColor(color);
        }
    }

    @Override
    public void draw(Canvas canvas) {
        final Rect b = getBounds();
        final float w = b.width();
        final float h = b.height();
        if (w <= 0f || h <= 0f) {
            return;
        }
        final float size = Math.min(w, h);
        final float ox = b.left + (w - size) * 0.5f;
        final float oy = b.top + (h - size) * 0.5f;
        final float s = size / 24f;

        canvas.save();
        canvas.translate(ox, oy);
        canvas.scale(s, s);
        strokePaint.setStrokeWidth(1.85f);

        switch (glyph) {
            case GEAR:
                drawMechanicalGear(canvas);
                break;
            case APP_LOGO:
                drawAppLogo(canvas);
                break;
            case SCAN_QR:
                drawScanQr(canvas);
                break;
            case FLASHLIGHT:
                drawFlashlight(canvas);
                break;
            case CAT_VIDEO:
                drawCatVideo(canvas);
                break;
            case CAT_DISPLAY:
            case MODE_EXTEND:
                drawMonitor(canvas, true);
                break;
            case CAT_CONNECT:
                drawCatConnect(canvas);
                break;
            case CAT_TOUCH:
            case MODE_TRACKPAD:
                drawCatTouch(canvas);
                break;
            case CAT_STYLUS:
            case MODE_TABLET:
                drawCatStylus(canvas);
                break;
            case CAT_AUDIO:
                drawCatAudio(canvas);
                break;
            case CAT_CLIPBOARD:
                drawCatClipboard(canvas);
                break;
            case CAT_APPEARANCE:
                drawCatAppearance(canvas);
                break;
            case CAT_DIAGNOSTICS:
            case STATUS_PULSE:
                drawPulse(canvas);
                break;
            case CAT_ABOUT:
                drawInfoCircle(canvas);
                break;
            case KEY_PAIR:
                drawKeyPair(canvas);
                break;
            case REFRESH:
                drawRefresh(canvas);
                break;
            case PLUS:
                strokePaint.setStrokeWidth(2.2f);
                canvas.drawLine(12f, 5f, 12f, 19f, strokePaint);
                canvas.drawLine(5f, 12f, 19f, 12f, strokePaint);
                break;
            case BACK:
                strokePaint.setStrokeWidth(2.1f);
                canvas.drawLine(15f, 5.5f, 8.5f, 12f, strokePaint);
                canvas.drawLine(8.5f, 12f, 15f, 18.5f, strokePaint);
                break;
            case GRID:
                drawGrid(canvas);
                break;
            case LIST:
                drawList(canvas);
                break;
            case PLAY:
                drawPlay(canvas);
                break;
            case CHEVRON_RIGHT:
                strokePaint.setStrokeWidth(2.0f);
                canvas.drawLine(9.5f, 6.5f, 15f, 12f, strokePaint);
                canvas.drawLine(15f, 12f, 9.5f, 17.5f, strokePaint);
                break;
            case CHEVRON_DOWN:
                strokePaint.setStrokeWidth(2.0f);
                canvas.drawLine(6.5f, 9.5f, 12f, 15f, strokePaint);
                canvas.drawLine(12f, 15f, 17.5f, 9.5f, strokePaint);
                break;
            case CLOSE:
                strokePaint.setStrokeWidth(2.1f);
                canvas.drawLine(6.5f, 6.5f, 17.5f, 17.5f, strokePaint);
                canvas.drawLine(17.5f, 6.5f, 6.5f, 17.5f, strokePaint);
                break;
            case COPY:
                drawCopy(canvas);
                break;
            case CHECK:
                strokePaint.setStrokeWidth(2.2f);
                canvas.drawLine(5.5f, 12.5f, 10f, 17f, strokePaint);
                canvas.drawLine(10f, 17f, 18.5f, 7.5f, strokePaint);
                break;
            case OS_MAC:
                drawMacLaptop(canvas);
                break;
            case OS_WINDOWS:
                drawWindowsGrid(canvas);
                break;
            case OS_DESKTOP:
                drawMonitor(canvas, false);
                break;
            case MODE_MIRROR:
                drawMirror(canvas);
                break;
        }
        canvas.restore();
    }

    /** Crisp 8-tooth precision mechanical gear. */
    private void drawMechanicalGear(Canvas canvas) {
        strokePaint.setStrokeWidth(1.75f);
        path.reset();
        final int teeth = 8;
        final float cx = 12f;
        final float cy = 12f;
        final float rOuter = 9.4f;
        final float rInner = 6.9f;
        final double step = (Math.PI * 2.0) / teeth;
        for (int i = 0; i < teeth; i++) {
            final double base = i * step - Math.PI / 2.0;
            final double a1 = base - step * 0.22;
            final double a2 = base - step * 0.13;
            final double a3 = base + step * 0.13;
            final double a4 = base + step * 0.22;
            final float x1 = cx + (float) (Math.cos(a1) * rInner);
            final float y1 = cy + (float) (Math.sin(a1) * rInner);
            final float x2 = cx + (float) (Math.cos(a2) * rOuter);
            final float y2 = cy + (float) (Math.sin(a2) * rOuter);
            final float x3 = cx + (float) (Math.cos(a3) * rOuter);
            final float y3 = cy + (float) (Math.sin(a3) * rOuter);
            final float x4 = cx + (float) (Math.cos(a4) * rInner);
            final float y4 = cy + (float) (Math.sin(a4) * rInner);
            if (i == 0) {
                path.moveTo(x1, y1);
            } else {
                path.lineTo(x1, y1);
            }
            path.lineTo(x2, y2);
            path.lineTo(x3, y3);
            path.lineTo(x4, y4);
        }
        path.close();
        canvas.drawPath(path, strokePaint);
        canvas.drawCircle(cx, cy, 3.1f, strokePaint);
    }

    private void drawAppLogo(Canvas canvas) {
        strokePaint.setStrokeWidth(2.0f);
        rectF.set(2f, 4f, 15f, 14f);
        canvas.drawRoundRect(rectF, 2.2f, 2.2f, strokePaint);
        rectF.set(10.5f, 10f, 22f, 20f);
        canvas.drawRoundRect(rectF, 2.2f, 2.2f, strokePaint);
    }

    private void drawScanQr(Canvas canvas) {
        strokePaint.setStrokeWidth(1.9f);
        // Top-left bracket
        path.reset();
        path.moveTo(4f, 8f);
        path.lineTo(4f, 5.5f);
        rectF.set(4f, 4f, 7f, 7f);
        path.arcTo(rectF, 180f, 90f, false);
        path.lineTo(8f, 4f);
        canvas.drawPath(path, strokePaint);
        // Top-right bracket
        path.reset();
        path.moveTo(16f, 4f);
        path.lineTo(18.5f, 4f);
        rectF.set(17f, 4f, 20f, 7f);
        path.arcTo(rectF, 270f, 90f, false);
        path.lineTo(20f, 8f);
        canvas.drawPath(path, strokePaint);
        // Bottom-right bracket
        path.reset();
        path.moveTo(20f, 16f);
        path.lineTo(20f, 18.5f);
        rectF.set(17f, 17f, 20f, 20f);
        path.arcTo(rectF, 0f, 90f, false);
        path.lineTo(16f, 20f);
        canvas.drawPath(path, strokePaint);
        // Bottom-left bracket
        path.reset();
        path.moveTo(8f, 20f);
        path.lineTo(5.5f, 20f);
        rectF.set(4f, 17f, 7f, 20f);
        path.arcTo(rectF, 90f, 90f, false);
        path.lineTo(4f, 16f);
        canvas.drawPath(path, strokePaint);
        // Center scan line
        canvas.drawLine(5.5f, 12f, 18.5f, 12f, strokePaint);
    }

    private void drawFlashlight(Canvas canvas) {
        strokePaint.setStrokeWidth(1.85f);
        path.reset();
        path.moveTo(13f, 3.5f);
        path.lineTo(6.5f, 13f);
        path.lineTo(12f, 13f);
        path.lineTo(11f, 20.5f);
        path.lineTo(17.5f, 11f);
        path.lineTo(12f, 11f);
        path.close();
        canvas.drawPath(path, strokePaint);
    }

    private void drawCatVideo(Canvas canvas) {
        rectF.set(3f, 5.5f, 21f, 18.5f);
        canvas.drawRoundRect(rectF, 2.6f, 2.6f, strokePaint);
        path.reset();
        path.moveTo(10.2f, 9.2f);
        path.lineTo(15.6f, 12f);
        path.lineTo(10.2f, 14.8f);
        path.close();
        canvas.drawPath(path, strokePaint);
    }

    private void drawMonitor(Canvas canvas, boolean withInnerFrame) {
        rectF.set(3f, 4.5f, 21f, 16f);
        canvas.drawRoundRect(rectF, 2.2f, 2.2f, strokePaint);
        canvas.drawLine(8.5f, 19.5f, 15.5f, 19.5f, strokePaint);
        canvas.drawLine(12f, 16f, 12f, 19.5f, strokePaint);
        if (withInnerFrame) {
            canvas.drawLine(6.2f, 8.2f, 6.2f, 10.6f, strokePaint);
            canvas.drawLine(6.2f, 8.2f, 8.6f, 8.2f, strokePaint);
            canvas.drawLine(17.8f, 12.6f, 17.8f, 10.2f, strokePaint);
            canvas.drawLine(17.8f, 12.6f, 15.4f, 12.6f, strokePaint);
        }
    }

    private void drawCatConnect(Canvas canvas) {
        rectF.set(3.5f, 5.5f, 20.5f, 22.5f);
        canvas.drawArc(rectF, 225f, 90f, false, strokePaint);
        rectF.set(6.8f, 8.8f, 17.2f, 19.2f);
        canvas.drawArc(rectF, 225f, 90f, false, strokePaint);
        canvas.drawCircle(12f, 17.6f, 1.35f, fillPaint);
    }

    private void drawCatTouch(Canvas canvas) {
        rectF.set(3.5f, 5f, 20.5f, 19f);
        canvas.drawRoundRect(rectF, 2.6f, 2.6f, strokePaint);
        canvas.drawLine(3.5f, 14.5f, 20.5f, 14.5f, strokePaint);
        canvas.drawLine(12f, 14.5f, 12f, 19f, strokePaint);
    }

    private void drawCatStylus(Canvas canvas) {
        path.reset();
        path.moveTo(16.8f, 4.2f);
        path.lineTo(19.8f, 7.2f);
        path.lineTo(9.2f, 17.8f);
        path.lineTo(5f, 19f);
        path.lineTo(6.2f, 14.8f);
        path.close();
        canvas.drawPath(path, strokePaint);
        canvas.drawLine(14.5f, 6.5f, 17.5f, 9.5f, strokePaint);
    }

    private void drawCatAudio(Canvas canvas) {
        path.reset();
        path.moveTo(4.5f, 9.5f);
        path.lineTo(8.5f, 9.5f);
        path.lineTo(13f, 5.8f);
        path.lineTo(13f, 18.2f);
        path.lineTo(8.5f, 14.5f);
        path.lineTo(4.5f, 14.5f);
        path.close();
        canvas.drawPath(path, strokePaint);
        rectF.set(13.2f, 8.5f, 18.8f, 15.5f);
        canvas.drawArc(rectF, -45f, 90f, false, strokePaint);
        rectF.set(14.5f, 6.2f, 21.2f, 17.8f);
        canvas.drawArc(rectF, -45f, 90f, false, strokePaint);
    }

    private void drawCatClipboard(Canvas canvas) {
        rectF.set(5f, 5.2f, 19f, 20.2f);
        canvas.drawRoundRect(rectF, 2.2f, 2.2f, strokePaint);
        rectF.set(8.5f, 3.2f, 15.5f, 6.8f);
        canvas.drawRoundRect(rectF, 1.2f, 1.2f, strokePaint);
        canvas.drawLine(8.5f, 11.2f, 15.5f, 11.2f, strokePaint);
        canvas.drawLine(8.5f, 15.2f, 13.5f, 15.2f, strokePaint);
    }

    private void drawCatAppearance(Canvas canvas) {
        canvas.drawCircle(12f, 12f, 8.2f, strokePaint);
        canvas.drawCircle(9.2f, 9.6f, 1.15f, fillPaint);
        canvas.drawCircle(14.8f, 9.6f, 1.15f, fillPaint);
        canvas.drawCircle(8.6f, 13.8f, 1.15f, fillPaint);
        canvas.drawCircle(14.5f, 14.8f, 1.55f, strokePaint);
    }

    private void drawPulse(Canvas canvas) {
        path.reset();
        path.moveTo(3f, 12.5f);
        path.lineTo(7.2f, 12.5f);
        path.lineTo(9.8f, 6.2f);
        path.lineTo(13.8f, 17.8f);
        path.lineTo(16.6f, 12.5f);
        path.lineTo(21f, 12.5f);
        canvas.drawPath(path, strokePaint);
    }

    private void drawInfoCircle(Canvas canvas) {
        canvas.drawCircle(12f, 12f, 8.5f, strokePaint);
        canvas.drawCircle(12f, 8.4f, 1.1f, fillPaint);
        canvas.drawLine(12f, 11.4f, 12f, 16.4f, strokePaint);
    }

    private void drawKeyPair(Canvas canvas) {
        canvas.drawCircle(8.2f, 12f, 3.6f, strokePaint);
        canvas.drawLine(11.8f, 12f, 20.5f, 12f, strokePaint);
        canvas.drawLine(17.5f, 12f, 17.5f, 15.2f, strokePaint);
        canvas.drawLine(20.5f, 12f, 20.5f, 14.5f, strokePaint);
    }

    private void drawRefresh(Canvas canvas) {
        rectF.set(4.5f, 4.5f, 19.5f, 19.5f);
        canvas.drawArc(rectF, -60f, 290f, false, strokePaint);
        path.reset();
        path.moveTo(15.2f, 4.5f);
        path.lineTo(18.8f, 5.2f);
        path.lineTo(18.2f, 8.8f);
        canvas.drawPath(path, strokePaint);
    }

    private void drawGrid(Canvas canvas) {
        rectF.set(4f, 4f, 10.5f, 10.5f);
        canvas.drawRoundRect(rectF, 1.5f, 1.5f, strokePaint);
        rectF.set(13.5f, 4f, 20f, 10.5f);
        canvas.drawRoundRect(rectF, 1.5f, 1.5f, strokePaint);
        rectF.set(4f, 13.5f, 10.5f, 20f);
        canvas.drawRoundRect(rectF, 1.5f, 1.5f, strokePaint);
        rectF.set(13.5f, 13.5f, 20f, 20f);
        canvas.drawRoundRect(rectF, 1.5f, 1.5f, strokePaint);
    }

    private void drawList(Canvas canvas) {
        canvas.drawLine(5f, 7f, 19f, 7f, strokePaint);
        canvas.drawLine(5f, 12f, 19f, 12f, strokePaint);
        canvas.drawLine(5f, 17f, 19f, 17f, strokePaint);
    }

    private void drawPlay(Canvas canvas) {
        path.reset();
        path.moveTo(8f, 5.8f);
        path.lineTo(18.5f, 12f);
        path.lineTo(8f, 18.2f);
        path.close();
        canvas.drawPath(path, fillPaint);
    }

    private void drawCopy(Canvas canvas) {
        rectF.set(8.5f, 8.5f, 19.5f, 19.5f);
        canvas.drawRoundRect(rectF, 2f, 2f, strokePaint);
        path.reset();
        path.moveTo(6.2f, 15.5f);
        path.lineTo(5.5f, 15.5f);
        path.lineTo(4.5f, 14.5f);
        path.lineTo(4.5f, 5.5f);
        path.lineTo(5.5f, 4.5f);
        path.lineTo(14.5f, 4.5f);
        path.lineTo(15.5f, 5.5f);
        path.lineTo(15.5f, 6.2f);
        canvas.drawPath(path, strokePaint);
    }

    private void drawMacLaptop(Canvas canvas) {
        rectF.set(4.5f, 5.5f, 19.5f, 15.8f);
        canvas.drawRoundRect(rectF, 1.8f, 1.8f, strokePaint);
        canvas.drawLine(2.8f, 18.5f, 21.2f, 18.5f, strokePaint);
    }

    private void drawWindowsGrid(Canvas canvas) {
        path.reset();
        path.moveTo(3f, 4.5f);
        path.lineTo(11f, 3.3f);
        path.lineTo(11f, 11.5f);
        path.lineTo(3f, 11.5f);
        path.close();
        canvas.drawPath(path, fillPaint);

        path.reset();
        path.moveTo(12f, 3.2f);
        path.lineTo(21f, 2f);
        path.lineTo(21f, 11.5f);
        path.lineTo(12f, 11.5f);
        path.close();
        canvas.drawPath(path, fillPaint);

        path.reset();
        path.moveTo(3f, 12.5f);
        path.lineTo(11f, 12.5f);
        path.lineTo(11f, 20.7f);
        path.lineTo(3f, 19.5f);
        path.close();
        canvas.drawPath(path, fillPaint);

        path.reset();
        path.moveTo(12f, 12.5f);
        path.lineTo(21f, 12.5f);
        path.lineTo(21f, 22f);
        path.lineTo(12f, 20.7f);
        path.close();
        canvas.drawPath(path, fillPaint);
    }

    private void drawMirror(Canvas canvas) {
        rectF.set(3.2f, 4.5f, 15.2f, 14.2f);
        canvas.drawRoundRect(rectF, 2f, 2f, strokePaint);
        rectF.set(8.8f, 9.8f, 20.8f, 19.5f);
        canvas.drawRoundRect(rectF, 2f, 2f, strokePaint);
    }

    @Override
    public void setAlpha(int alpha) {
        strokePaint.setAlpha(alpha);
        fillPaint.setAlpha(alpha);
    }

    @Override
    public void setColorFilter(ColorFilter colorFilter) {
        strokePaint.setColorFilter(colorFilter);
        fillPaint.setColorFilter(colorFilter);
    }

    @Override
    @SuppressWarnings("deprecation")
    public int getOpacity() {
        return PixelFormat.TRANSLUCENT;
    }
}
