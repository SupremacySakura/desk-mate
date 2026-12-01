package dev.deskmate.client;

import android.content.Context;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;

/**
 * Neutral tactile light/dark adaptive palette tokens and pure Android
 * framework Drawable factories.
 */
final class StudioDrawables {
    static final class Palette {
        final boolean dark;
        final int canvas;
        final int surface;
        final int segThumb;
        final int subtle;
        final int hairline;
        final int softHairline;

        final int ink;
        final int inkSecondary;
        final int inkMuted;

        final int accent;
        final int accentFg;
        final int accentSoft;
        final int accentBorder;

        final int positive;
        final int positiveSoft;
        final int positiveBorder;

        final int warning;
        final int warningSoft;
        final int warningBorder;

        final int danger;
        final int dangerSoft;
        final int dangerBorder;

        Palette(boolean dark,
                int canvas, int surface, int segThumb, int subtle, int hairline, int softHairline,
                int ink, int inkSecondary, int inkMuted,
                int accent, int accentFg, int accentSoft, int accentBorder,
                int positive, int positiveSoft, int positiveBorder,
                int warning, int warningSoft, int warningBorder,
                int danger, int dangerSoft, int dangerBorder) {
            this.dark = dark;
            this.canvas = canvas;
            this.surface = surface;
            this.segThumb = segThumb;
            this.subtle = subtle;
            this.hairline = hairline;
            this.softHairline = softHairline;
            this.ink = ink;
            this.inkSecondary = inkSecondary;
            this.inkMuted = inkMuted;
            this.accent = accent;
            this.accentFg = accentFg;
            this.accentSoft = accentSoft;
            this.accentBorder = accentBorder;
            this.positive = positive;
            this.positiveSoft = positiveSoft;
            this.positiveBorder = positiveBorder;
            this.warning = warning;
            this.warningSoft = warningSoft;
            this.warningBorder = warningBorder;
            this.danger = danger;
            this.dangerSoft = dangerSoft;
            this.dangerBorder = dangerBorder;
        }
    }

    static final Palette LIGHT = new Palette(
        false,
        0xFFF3F4F6, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFECEEF2, 0xFFE6E7EC, 0xFFEFEFF3,
        0xFF1B1C22, 0xFF5F616B, 0xFF9194A0,
        0xFF2E7BFF, 0xFFFFFFFF, 0xFFEBF3FF, 0xFFC7DFFF,
        0xFF17804C, 0xFFEAF8F1, 0xFFBCEAD3,
        0xFFB25E09, 0xFFFEF6E7, 0xFFF9DFA8,
        0xFFD93848, 0xFFFDEEEF, 0xFFFAC7CC
    );

    static final Palette DARK = new Palette(
        true,
        0xFF141518, 0xFF23252B, 0xFF343842, 0xFF2B2E36, 0xFF2E313A, 0xFF272A32,
        0xFFF4F4F6, 0xFFA3A6B1, 0xFF727580,
        0xFF3D82FF, 0xFFFFFFFF, 0xFF1D2B45, 0xFF2F4E87,
        0xFF36CF8E, 0xFF132C22, 0xFF225742,
        0xFFF5B238, 0xFF2D2415, 0xFF59441A,
        0xFFF8717D, 0xFF2F171A, 0xFF60262C
    );

    static final int COLOR_HUD_BG = 0xD916171B;
    static final int COLOR_HUD_BORDER = 0x22FFFFFF;
    static final int COLOR_HUD_DIVIDER = 0xFF2E313A;
    static final int COLOR_HUD_INK = 0xFFF4F4F6;
    static final int COLOR_HUD_SECONDARY = 0xFFA3A6B1;
    static final int COLOR_HUD_MUTED = 0xFF9194A0;
    static final int COLOR_HUD_ACCENT = 0xFF4C8DFF;
    static final int COLOR_HUD_DROP = 0xFFF8717D;

    private StudioDrawables() {}

    static Palette palette(Context context) {
        final int nightMode = context.getResources().getConfiguration().uiMode
            & Configuration.UI_MODE_NIGHT_MASK;
        return nightMode == Configuration.UI_MODE_NIGHT_YES ? DARK : LIGHT;
    }

    static GradientDrawable card(Context context, int fillColor, int strokeColor,
                                 float radiusDp, float strokeDp) {
        final GradientDrawable gd = new GradientDrawable();
        gd.setShape(GradientDrawable.RECTANGLE);
        gd.setColor(fillColor);
        gd.setCornerRadius(DeviceLayout.dp(context, radiusDp));
        if (strokeDp > 0f && strokeColor != Color.TRANSPARENT) {
            gd.setStroke(Math.max(1, DeviceLayout.dp(context, strokeDp)), strokeColor);
        }
        return gd;
    }

    static GradientDrawable pill(Context context, int fillColor, int strokeColor,
                                 float strokeDp) {
        return card(context, fillColor, strokeColor, 999f, strokeDp);
    }

    static Drawable primaryButton(Context context, Palette p) {
        return pill(context, p.accent, Color.TRANSPARENT, 0f);
    }

    static GradientDrawable circleDot(int fillColor) {
        final GradientDrawable gd = new GradientDrawable();
        gd.setShape(GradientDrawable.OVAL);
        gd.setColor(fillColor);
        return gd;
    }
}
