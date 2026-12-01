package dev.deskmate.client;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.drawable.Drawable;
import android.view.View;
import android.widget.ImageView;
import android.widget.TextView;

/**
 * Framework-only helpers for the shared Quiet Glyph VectorDrawables.
 */
final class UiIcons {
    private static final int[] STATE_DISABLED = { -android.R.attr.state_enabled };
    private static final int[] STATE_DEFAULT = {};

    private UiIcons() {}

    static void tint(ImageView view, int color) {
        view.setImageTintList(iconTint(color));
    }

    static ImageView decorativeImage(Context context, int drawableRes, int color, float sizeDp) {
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
        final Drawable icon = view.getContext().getDrawable(drawableRes).mutate();
        icon.setTintList(iconTint(color));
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
