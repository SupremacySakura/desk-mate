package dev.deskmate.client;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Shader;
import android.view.View;

/** Interpolates and draws the Touch Bar spectrum independently of the panel. */
final class SpectrumCanvasView extends View {
    private static final int[] SPECTRUM_PALETTE = {
        0xFF00E5FF, 0xFF12D6FF, 0xFF28C0FF, 0xFF3D9FFF,
        0xFF4C82FF, 0xFF6675FF, 0xFF806BFF, 0xFF9B63FF,
        0xFFB85CFF, 0xFFD458E0, 0xFFEE54BD, 0xFFFF5CA8
    };

    private int dp(float value) {
        return UiModels.dp(getContext(), value);
    }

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
