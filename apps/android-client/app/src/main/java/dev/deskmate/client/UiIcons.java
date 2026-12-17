package dev.deskmate.client;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.drawable.Drawable;
import android.view.View;
import android.widget.ImageView;
import android.widget.TextView;

/**
 * Framework-only helpers for Quiet Glyph VectorDrawables and Canvas-drawn
 * VectorGlyphDrawable icons.
 */
final class UiIcons {
    private static final int[] STATE_DISABLED = { -android.R.attr.state_enabled };
    private static final int[] STATE_DEFAULT = {};

    private UiIcons() {}

    static void tint(ImageView view, int color) {
        if (view.getDrawable() instanceof VectorGlyphDrawable) {
            ((VectorGlyphDrawable) view.getDrawable()).setColor(color);
            return;
        }
        view.setImageTintList(iconTint(color));
    }

    static ImageView glyphImage(Context context, VectorGlyphDrawable.Glyph glyph,
                                int color, float sizeDp) {
        return VectorGlyphDrawable.createView(context, glyph, color, sizeDp);
    }

    static ImageView decorativeImage(Context context, int drawableRes, int color, float sizeDp) {
        if (drawableRes == R.drawable.ic_quiet_settings) {
            return glyphImage(context, VectorGlyphDrawable.Glyph.GEAR, color, sizeDp);
        }
        final ImageView view = new ImageView(context);
        view.setImageResource(drawableRes);
        view.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        tint(view, color);
        view.setContentDescription(null);
        view.setFocusable(false);
        view.setClickable(false);
        view.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        final int sizePx = DeviceLayout.dp(context, sizeDp);
        view.setMinimumWidth(sizePx);
        view.setMinimumHeight(sizePx);
        return view;
    }

    static void setLeadingCompoundIcon(TextView view, int drawableRes, int color,
                                       float sizeDp, float gapDp) {
        final Drawable icon = drawableRes == R.drawable.ic_quiet_settings
            ? new VectorGlyphDrawable(VectorGlyphDrawable.Glyph.GEAR, color)
            : view.getContext().getDrawable(drawableRes).mutate();
        if (!(icon instanceof VectorGlyphDrawable)) {
            icon.setTintList(iconTint(color));
        }
        final int sizePx = DeviceLayout.dp(view.getContext(), sizeDp);
        icon.setBounds(0, 0, sizePx, sizePx);
        view.setCompoundDrawablesRelative(icon, null, null, null);
        view.setCompoundDrawablePadding(DeviceLayout.dp(view.getContext(), gapDp));
    }

    private static ColorStateList iconTint(int color) {
        final int disabled = Color.argb(
            Math.round(Color.alpha(color) * 0.4f),
            Color.red(color),
            Color.green(color),
            Color.blue(color));
        return new ColorStateList(
            new int[][] { STATE_DISABLED, STATE_DEFAULT },
            new int[] { disabled, color });
    }
}
