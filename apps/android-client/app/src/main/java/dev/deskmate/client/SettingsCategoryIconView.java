package dev.deskmate.client;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.view.View;

/**
 * Vector stroke icon for settings categories (Video / Display / Performance).
 */
final class SettingsCategoryIconView extends View {
    private final UiModels.SettingsCategory category;
    private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();
    private final Path path = new Path();

    SettingsCategoryIconView(Context context, UiModels.SettingsCategory category, int color) {
        super(context);
        this.category = category;
        strokePaint.setStyle(Paint.Style.STROKE);
        strokePaint.setColor(color);
        strokePaint.setStrokeCap(Paint.Cap.ROUND);
        strokePaint.setStrokeJoin(Paint.Join.ROUND);
        strokePaint.setStrokeWidth(Math.max(1.5f, DeviceLayout.dp(context, 1.5f)));
        fillPaint.setStyle(Paint.Style.FILL);
        fillPaint.setColor(color);
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        final float w = getWidth();
        final float h = getHeight();
        final float s = Math.min(w, h);
        if (s <= 4f) {
            return;
        }
        final float ox = (w - s) * 0.5f;
        final float oy = (h - s) * 0.5f;
        if (category == UiModels.SettingsCategory.VIDEO) {
            rect.set(ox + s * 0.1f, oy + s * 0.24f, ox + s * 0.64f, oy + s * 0.76f);
            canvas.drawRoundRect(rect, s * 0.12f, s * 0.12f, strokePaint);
            path.reset();
            path.moveTo(ox + s * 0.64f, oy + s * 0.42f);
            path.lineTo(ox + s * 0.9f, oy + s * 0.28f);
            path.lineTo(ox + s * 0.9f, oy + s * 0.72f);
            path.lineTo(ox + s * 0.64f, oy + s * 0.58f);
            path.close();
            canvas.drawPath(path, strokePaint);
        } else if (category == UiModels.SettingsCategory.DISPLAY) {
            rect.set(ox + s * 0.1f, oy + s * 0.16f, ox + s * 0.9f, oy + s * 0.7f);
            canvas.drawRoundRect(rect, s * 0.1f, s * 0.1f, strokePaint);
            canvas.drawLine(ox + s * 0.36f, oy + s * 0.84f, ox + s * 0.64f, oy + s * 0.84f, strokePaint);
            canvas.drawLine(ox + s * 0.5f, oy + s * 0.7f, ox + s * 0.5f, oy + s * 0.84f, strokePaint);
        } else {
            canvas.drawLine(ox + s * 0.14f, oy + s * 0.34f, ox + s * 0.86f, oy + s * 0.34f, strokePaint);
            canvas.drawLine(ox + s * 0.14f, oy + s * 0.66f, ox + s * 0.86f, oy + s * 0.66f, strokePaint);
            canvas.drawCircle(ox + s * 0.36f, oy + s * 0.34f, s * 0.1f, fillPaint);
            canvas.drawCircle(ox + s * 0.66f, oy + s * 0.66f, s * 0.1f, fillPaint);
        }
    }
}
