package dev.deskmate.client;

import android.content.Context;
import android.view.View;
import android.widget.ImageView;

/**
 * Shared Quiet Glyph icon for settings category rows.
 */
final class SettingsCategoryIconView extends ImageView {
    SettingsCategoryIconView(Context context, UiModels.SettingsCategory category, int color) {
        super(context);
        setImageResource(iconResource(category));
        setScaleType(ScaleType.CENTER_INSIDE);
        UiIcons.tint(this, color);
        setContentDescription(null);
        setFocusable(false);
        setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
    }

    void setTintColor(int color) {
        UiIcons.tint(this, color);
    }

    private static int iconResource(UiModels.SettingsCategory category) {
        if (category == UiModels.SettingsCategory.VIDEO) {
            return R.drawable.ic_quiet_video;
        }
        if (category == UiModels.SettingsCategory.DISPLAY) {
            return R.drawable.ic_quiet_display;
        }
        if (category == UiModels.SettingsCategory.INPUT) {
            return R.drawable.ic_quiet_touch;
        }
        if (category == UiModels.SettingsCategory.PERF) {
            return R.drawable.ic_quiet_performance;
        }
        return R.drawable.ic_quiet_info;
    }
}
