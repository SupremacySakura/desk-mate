package dev.deskmate.client;

import android.content.Context;
import android.view.View;
import android.widget.ImageView;

/**
 * Shared Canvas-drawn linear vector icon for the 10 mobile settings categories.
 */
final class SettingsCategoryIconView extends ImageView {
    private final VectorGlyphDrawable glyphDrawable;

    SettingsCategoryIconView(Context context, UiModels.SettingsCategory category, int color) {
        super(context);
        this.glyphDrawable = new VectorGlyphDrawable(glyphForCategory(category), color);
        setImageDrawable(glyphDrawable);
        setScaleType(ScaleType.FIT_CENTER);
        setContentDescription(null);
        setFocusable(false);
        setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
    }

    void setTintColor(int color) {
        glyphDrawable.setColor(color);
    }

    static VectorGlyphDrawable.Glyph glyphForCategory(UiModels.SettingsCategory category) {
        switch (category) {
            case VIDEO:
                return VectorGlyphDrawable.Glyph.CAT_VIDEO;
            case DISPLAY:
                return VectorGlyphDrawable.Glyph.CAT_DISPLAY;
            case CONNECT:
                return VectorGlyphDrawable.Glyph.CAT_CONNECT;
            case TOUCH:
                return VectorGlyphDrawable.Glyph.CAT_TOUCH;
            case STYLUS:
                return VectorGlyphDrawable.Glyph.CAT_STYLUS;
            case AUDIO:
                return VectorGlyphDrawable.Glyph.CAT_AUDIO;
            case CLIPBOARD:
                return VectorGlyphDrawable.Glyph.CAT_CLIPBOARD;
            case APPEARANCE:
                return VectorGlyphDrawable.Glyph.CAT_APPEARANCE;
            case DIAGNOSTICS:
                return VectorGlyphDrawable.Glyph.CAT_DIAGNOSTICS;
            case ABOUT:
            default:
                return VectorGlyphDrawable.Glyph.CAT_ABOUT;
        }
    }
}
