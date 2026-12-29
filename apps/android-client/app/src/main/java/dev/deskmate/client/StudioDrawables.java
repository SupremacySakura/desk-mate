package dev.deskmate.client;

import android.content.Context;
import android.content.SharedPreferences;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.view.View;

/**
 * Oink quiet-neutral + customizable accent palette tokens and pure Android
 * framework Drawable factories, pixel-aligned with HarmonyOS & Moonlight V+.
 */
final class StudioDrawables {
    private static final String PREFS_NAME = "deskmate_prefs";
    static final String PREF_APPEARANCE_MODE = "appearance_mode";
    static final String PREF_ACCENT_PRESET = "accent_preset";
    static final String PREF_ACCENT_CUSTOM_HEX = "accent_custom_hex";

    static final class Palette {
        final boolean dark;
        final int canvas;
        final int surface;
        final int cardSolid;
        final int segThumb;
        final int subtle;
        final int hairline;
        final int softHairline;

        final int ink;
        final int inkSecondary;
        final int inkMuted;

        final int inv;
        final int onInv;
        final int botCircle;

        final int accent;
        final int accentDeep;
        final int accentFg;
        final int accentSoft;
        final int accentBorder;
        final String accentKey;

        final int online;
        final int onlineText;
        final int positive;
        final int positiveSoft;
        final int positiveBorder;

        final int warning;
        final int warningSoft;
        final int warningBorder;

        final int offline;

        final int danger;
        final int dangerSoft;
        final int dangerBorder;

        Palette(ThemeTokens.ColorSet cs) {
            this.dark = cs.dark;
            this.canvas = cs.bg;
            this.surface = cs.surface;
            this.cardSolid = cs.cardSolid;
            this.segThumb = cs.dark ? cs.cardSolid : cs.surface;
            this.subtle = cs.well;
            this.hairline = cs.border;
            this.softHairline = cs.divider;

            this.ink = cs.text;
            this.inkSecondary = cs.text2;
            this.inkMuted = cs.text3;

            this.inv = cs.inv;
            this.onInv = cs.onInv;
            this.botCircle = cs.botCircle;

            this.accent = cs.accent.primary;
            this.accentDeep = cs.accent.deep;
            this.accentFg = cs.accent.onPrimary;
            this.accentSoft = cs.accent.soft;
            this.accentBorder = cs.accent.border;
            this.accentKey = cs.accent.key;

            this.online = cs.online;
            this.onlineText = cs.onlineText;
            this.positive = cs.onlineText;
            this.positiveSoft = cs.onlineSoft;
            this.positiveBorder = cs.onlineBorder;

            this.warning = cs.unpaired;
            this.warningSoft = cs.unpairedSoft;
            this.warningBorder = cs.unpairedBorder;

            this.offline = cs.offline;

            this.danger = cs.danger;
            this.dangerSoft = cs.dangerSoft;
            this.dangerBorder = cs.dangerBorder;
        }
    }

    static final Palette LIGHT = new Palette(
        ThemeTokens.buildColorSet(false, ThemeTokens.ACCENT_AMBER, ""));
    static final Palette DARK = new Palette(
        ThemeTokens.buildColorSet(true, ThemeTokens.ACCENT_AMBER, ""));

    static final int COLOR_HUD_BG = 0xD9151413;
    static final int COLOR_HUD_BORDER = 0x22FFFFFF;
    static final int COLOR_HUD_DIVIDER = 0x1FFFFFFF;
    static final int COLOR_HUD_INK = 0xFFF4F4F6;
    static final int COLOR_HUD_SECONDARY = 0xFFAEACA8;
    static final int COLOR_HUD_MUTED = 0xFF7A7875;
    static final int COLOR_HUD_ACCENT = 0xFFF5B82E;
    static final int COLOR_HUD_DROP = 0xFFF8717D;

    private StudioDrawables() {}

    static String loadAppearanceMode(Context context) {
        final SharedPreferences prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        return ThemeTokens.normalizeAppearanceMode(
            prefs.getString(PREF_APPEARANCE_MODE, ThemeTokens.APPEARANCE_SYSTEM));
    }

    static void saveAppearanceMode(Context context, String mode) {
        context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            .edit()
            .putString(PREF_APPEARANCE_MODE, ThemeTokens.normalizeAppearanceMode(mode))
            .apply();
    }

    static String loadAccentPreset(Context context) {
        final SharedPreferences prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        return ThemeTokens.normalizeAccentKey(
            prefs.getString(PREF_ACCENT_PRESET, ThemeTokens.ACCENT_AMBER));
    }

    static String loadAccentCustomHex(Context context) {
        final SharedPreferences prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        return prefs.getString(PREF_ACCENT_CUSTOM_HEX, "");
    }

    static void saveAccentPreset(Context context, String presetKey, String customHex) {
        final SharedPreferences.Editor editor = context
            .getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE).edit();
        editor.putString(PREF_ACCENT_PRESET, ThemeTokens.normalizeAccentKey(presetKey));
        if (customHex != null) {
            editor.putString(PREF_ACCENT_CUSTOM_HEX, customHex.trim());
        }
        editor.apply();
    }

    static Palette palette(Context context) {
        final int nightMode = context.getResources().getConfiguration().uiMode
            & Configuration.UI_MODE_NIGHT_MASK;
        final boolean systemDark = nightMode == Configuration.UI_MODE_NIGHT_YES;
        final boolean isDark = ThemeTokens.resolveIsDark(loadAppearanceMode(context), systemDark);
        final String accentKey = loadAccentPreset(context);
        final String customHex = loadAccentCustomHex(context);
        return new Palette(ThemeTokens.buildColorSet(isDark, accentKey, customHex));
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

    static GradientDrawable bottomSheet(Context context, int fillColor, int strokeColor,
                                        float topRadiusDp, float strokeDp) {
        final GradientDrawable gd = new GradientDrawable();
        gd.setShape(GradientDrawable.RECTANGLE);
        gd.setColor(fillColor);
        final float r = DeviceLayout.dp(context, topRadiusDp);
        gd.setCornerRadii(new float[] { r, r, r, r, 0f, 0f, 0f, 0f });
        if (strokeDp > 0f && strokeColor != Color.TRANSPARENT) {
            gd.setStroke(Math.max(1, DeviceLayout.dp(context, strokeDp)), strokeColor);
        }
        return gd;
    }

    static GradientDrawable pill(Context context, int fillColor, int strokeColor,
                                 float strokeDp) {
        return card(context, fillColor, strokeColor, 999f, strokeDp);
    }

    static int withAlpha(int color, int alpha) {
        return (Math.max(0, Math.min(255, alpha)) << 24) | (color & 0x00FFFFFF);
    }

    static Drawable primaryButton(Context context, Palette p) {
        return pill(context, p.accent, Color.TRANSPARENT, 0f);
    }

    static Drawable accentButton(Context context, Palette p) {
        return pill(context, p.accent, Color.TRANSPARENT, 0f);
    }

    static GradientDrawable circleDot(int fillColor) {
        final GradientDrawable gd = new GradientDrawable();
        gd.setShape(GradientDrawable.OVAL);
        gd.setColor(fillColor);
        return gd;
    }

    static void updateCircleDotColor(View view, int fillColor) {
        if (view == null) {
            return;
        }
        final Drawable bg = view.getBackground();
        if (bg instanceof GradientDrawable) {
            ((GradientDrawable) bg).setColor(fillColor);
        } else {
            view.setBackground(circleDot(fillColor));
        }
    }

    static int stabilityDotColor(Palette p, ThemeTokens.StabilityLevel level) {
        if (level == ThemeTokens.StabilityLevel.EXCELLENT
                || level == ThemeTokens.StabilityLevel.GOOD) {
            return p.online;
        }
        if (level == ThemeTokens.StabilityLevel.FLUCTUATING) {
            return p.warning;
        }
        return p.offline;
    }

    static int stabilityTextColor(Palette p, ThemeTokens.StabilityLevel level) {
        if (level == ThemeTokens.StabilityLevel.EXCELLENT
                || level == ThemeTokens.StabilityLevel.GOOD) {
            return p.onlineText;
        }
        if (level == ThemeTokens.StabilityLevel.FLUCTUATING) {
            return p.warning;
        }
        return p.inkSecondary;
    }

    static GradientDrawable circleButton(Context context, int fillColor, int strokeColor,
                                         float strokeDp) {
        final GradientDrawable gd = new GradientDrawable();
        gd.setShape(GradientDrawable.OVAL);
        gd.setColor(fillColor);
        if (strokeDp > 0f && strokeColor != Color.TRANSPARENT) {
            gd.setStroke(Math.max(1, DeviceLayout.dp(context, strokeDp)), strokeColor);
        }
        return gd;
    }
}
