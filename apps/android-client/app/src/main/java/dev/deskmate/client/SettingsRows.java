package dev.deskmate.client;

import android.app.Activity;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ClipDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.LayerDrawable;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;

/** Shared settings controls. Each row uses the palette and listeners of its own screen. */
final class SettingsRows {
    private SettingsRows() {}

    static void addDivider(Activity activity, StudioDrawables.Palette p, LinearLayout card) {
        card.addView(UiModels.makeHairlineDivider(activity, p.softHairline, 0.8f));
    }

    static void addDisclosureRow(Activity activity, StudioDrawables.Palette p,
                                         LinearLayout card, String title, String subtitle,
                                         boolean expanded, Runnable onToggle, View expandedBody) {
        final LinearLayout wrap = new LinearLayout(activity);
        wrap.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setClickable(true);
        row.setFocusable(true);
        row.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f));

        final LinearLayout tCol = new LinearLayout(activity);
        tCol.setOrientation(LinearLayout.VERTICAL);
        final TextView titleTv = new TextView(activity);
        titleTv.setText(title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        tCol.addView(titleTv);

        if (!TextUtils.isEmpty(subtitle)) {
            final TextView subTv = new TextView(activity);
            subTv.setText(subtitle);
            subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            subTv.setTextColor(p.inkMuted);
            subTv.setSingleLine(true);
            subTv.setEllipsize(TextUtils.TruncateAt.END);
            subTv.setFontFeatureSettings("tnum");
            final LinearLayout.LayoutParams sLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            sLp.topMargin = UiModels.dp(activity, 2f);
            tCol.addView(subTv, sLp);
        }
        final LinearLayout.LayoutParams tLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        tLp.rightMargin = UiModels.dp(activity, 10f);
        row.addView(tCol, tLp);

        final ImageView chev = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.CHEVRON_RIGHT,
            expanded ? p.accent : p.inkMuted, 16f);
        chev.setRotation(expanded ? 90f : 0f);
        row.addView(chev, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f)));

        row.setOnClickListener(v -> onToggle.run());
        wrap.addView(row);

        if (expanded && expandedBody != null) {
            final LinearLayout bodyWrap = new LinearLayout(activity);
            bodyWrap.setOrientation(LinearLayout.VERTICAL);
            bodyWrap.setPadding(0, 0, 0, UiModels.dp(activity, 12f));
            bodyWrap.addView(expandedBody);
            wrap.addView(bodyWrap);
        }
        card.addView(wrap);
    }

    /**
     * Centered WRAP_CONTENT capsule segmented picker matching SettingsView.ets
     * SettingsPillSegment: surfaceAlt outer track, inv dark capsule + onInv text
     * for the selected item.
     */
    static void addPillSegmentRow(Activity activity, StudioDrawables.Palette p,
                                          LinearLayout card, String title, String subtitle,
                                          String[] values, String[] labels, String selected,
                                          boolean[] enabledFlags, boolean compact, boolean dense,
                                          StringConsumer onSelect) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.VERTICAL);
        row.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f));

        final TextView titleTv = new TextView(activity);
        titleTv.setText(title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        row.addView(titleTv, UiModels.bottomMarginLp(activity, TextUtils.isEmpty(subtitle) ? 10f : 2f));

        if (!TextUtils.isEmpty(subtitle)) {
            final TextView subTv = new TextView(activity);
            subTv.setText(subtitle);
            subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            subTv.setTextColor(p.inkMuted);
            row.addView(subTv, UiModels.bottomMarginLp(activity, 10f));
        }

        final LinearLayout track = new LinearLayout(activity);
        track.setOrientation(LinearLayout.HORIZONTAL);
        track.setGravity(Gravity.CENTER_VERTICAL);
        track.setPadding(
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f),
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f));
        track.setBackground(StudioDrawables.pill(activity, p.subtle, Color.TRANSPARENT, 0f));

        final int segH = UiModels.dp(activity, compact ? 30f : 32f);
        final int segPadH = UiModels.dp(activity,
            compact ? (dense ? 9f : 11f) : (dense ? 14f : 16f));
        final float fontSizeSp = compact ? (dense ? 11f : 11.5f) : 12f;

        for (int i = 0; i < values.length; i++) {
            final String v = values[i];
            final boolean isSel = v.equals(selected);
            final boolean isEnabled = (enabledFlags == null || i >= enabledFlags.length || enabledFlags[i]);
            final TextView seg = new TextView(activity);
            seg.setText(labels[i]);
            seg.setTextSize(TypedValue.COMPLEX_UNIT_SP, fontSizeSp);
            seg.setTypeface(isSel ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            seg.setTextColor(!isEnabled ? p.inkMuted : (isSel ? p.accentFg : p.inkSecondary));
            seg.setAlpha(isEnabled ? 1.0f : 0.45f);
            seg.setGravity(Gravity.CENTER);
            seg.setSingleLine(true);
            seg.setPadding(segPadH, 0, segPadH, 0);
            seg.setBackground(isSel
                ? StudioDrawables.pill(activity, p.accent, Color.TRANSPARENT, 0f)
                : null);
            UiModels.attachPressScale(seg);
            seg.setOnClickListener(view -> onSelect.accept(v));
            track.addView(seg, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, segH));
        }

        final LinearLayout.LayoutParams trackLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        trackLp.gravity = Gravity.CENTER_HORIZONTAL;
        row.addView(track, trackLp);
        card.addView(row);
    }

    /**
     * Same-row horizontal slider matching HarmonyOS Picture 2:
     * Title+subtitle on left (weight=1), compact slider in middle, tabular readout on right.
     */
    static void addBitrateSliderRow(Activity activity, StudioDrawables.Palette p,
                                            LinearLayout card, int currentMbps, boolean compact,
                                            IntConsumer onChange) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f));

        final LinearLayout tCol = new LinearLayout(activity);
        tCol.setOrientation(LinearLayout.VERTICAL);
        final TextView titleTv = new TextView(activity);
        titleTv.setText("码率上限");
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        tCol.addView(titleTv);

        final TextView subTv = new TextView(activity);
        subTv.setText("动态码率封顶（0 为自动）");
        subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        subTv.setTextColor(p.inkMuted);
        tCol.addView(subTv);

        final LinearLayout.LayoutParams tLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        tLp.rightMargin = UiModels.dp(activity, 10f);
        row.addView(tCol, tLp);

        final SeekBar bar = new SeekBar(activity);
        bar.setMax(24);  // 0..120 Mbps step 5
        final int initProg = currentMbps <= 0 ? 0 : Math.max(1, Math.min(24, currentMbps / 5));
        bar.setProgress(initProg);
        styleOutSetSeekBar(activity, bar, p);
        row.addView(bar, new LinearLayout.LayoutParams(
            UiModels.dp(activity, compact ? 92f : 132f), ViewGroup.LayoutParams.WRAP_CONTENT));

        final TextView readout = new TextView(activity);
        readout.setText(UiModels.maxBitrateDisplayName(currentMbps));
        readout.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        readout.setTextColor(p.inkSecondary);
        readout.setFontFeatureSettings("tnum");
        readout.setGravity(Gravity.END);
        final LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 56f), ViewGroup.LayoutParams.WRAP_CONTENT);
        rLp.leftMargin = UiModels.dp(activity, 8f);
        row.addView(readout, rLp);

        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                final int mbps = progress == 0 ? 0 : progress * 5;
                readout.setText(UiModels.maxBitrateDisplayName(mbps));
            }

            @Override public void onStartTrackingTouch(SeekBar seekBar) {}

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {
                final int progress = seekBar.getProgress();
                onChange.accept(progress == 0 ? 0 : progress * 5);
            }
        });
        card.addView(row);
    }

    static void addFloatSliderRow(Activity activity, StudioDrawables.Palette p,
                                          LinearLayout card, String title, String subtitle,
                                          float minVal, float maxVal, float step, float current,
                                          boolean compact, FloatFormatter formatter, FloatConsumer onChange) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f));

        final LinearLayout tCol = new LinearLayout(activity);
        tCol.setOrientation(LinearLayout.VERTICAL);
        final TextView titleTv = new TextView(activity);
        titleTv.setText(title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        tCol.addView(titleTv);

        if (!TextUtils.isEmpty(subtitle)) {
            final TextView subTv = new TextView(activity);
            subTv.setText(subtitle);
            subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            subTv.setTextColor(p.inkMuted);
            tCol.addView(subTv);
        }
        final LinearLayout.LayoutParams tLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        tLp.rightMargin = UiModels.dp(activity, 10f);
        row.addView(tCol, tLp);

        final int steps = Math.max(1, Math.round((maxVal - minVal) / step));
        final SeekBar bar = new SeekBar(activity);
        bar.setMax(steps);
        bar.setProgress(Math.max(0, Math.min(steps, Math.round((current - minVal) / step))));
        styleOutSetSeekBar(activity, bar, p);
        row.addView(bar, new LinearLayout.LayoutParams(
            UiModels.dp(activity, compact ? 92f : 132f), ViewGroup.LayoutParams.WRAP_CONTENT));

        final TextView readout = new TextView(activity);
        readout.setText(formatter.format(current));
        readout.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        readout.setTextColor(p.inkSecondary);
        readout.setFontFeatureSettings("tnum");
        readout.setGravity(Gravity.END);
        final LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 46f), ViewGroup.LayoutParams.WRAP_CONTENT);
        rLp.leftMargin = UiModels.dp(activity, 8f);
        row.addView(readout, rLp);

        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                readout.setText(formatter.format(minVal + progress * step));
            }

            @Override public void onStartTrackingTouch(SeekBar seekBar) {}

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {
                onChange.accept(minVal + seekBar.getProgress() * step);
            }
        });
        card.addView(row);
    }

    static void addSwitchRow(Activity activity, StudioDrawables.Palette p,
                                     LinearLayout card, String title, String subtitle,
                                     boolean checked, BoolConsumer onToggle) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f));

        final LinearLayout tCol = new LinearLayout(activity);
        tCol.setOrientation(LinearLayout.VERTICAL);

        final TextView titleTv = new TextView(activity);
        titleTv.setText(title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        tCol.addView(titleTv);

        if (!TextUtils.isEmpty(subtitle)) {
            final TextView subTv = new TextView(activity);
            subTv.setText(subtitle);
            subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            subTv.setTextColor(p.inkMuted);
            subTv.setSingleLine(true);
            subTv.setEllipsize(TextUtils.TruncateAt.END);
            final LinearLayout.LayoutParams sLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            sLp.topMargin = UiModels.dp(activity, 2f);
            tCol.addView(subTv, sLp);
        }

        final LinearLayout.LayoutParams tLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        tLp.rightMargin = UiModels.dp(activity, 12f);
        row.addView(tCol, tLp);

        final Switch sw = new Switch(activity);
        sw.setChecked(checked);
        tintSwitch(sw, p);
        sw.setOnCheckedChangeListener((btn, isChecked) -> onToggle.accept(isChecked));
        row.addView(sw);
        card.addView(row);
    }

    static void addActionRow(Activity activity, StudioDrawables.Palette p,
                                     LinearLayout card, String title, String subtitle,
                                     Runnable onTap) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setClickable(true);
        row.setFocusable(true);
        row.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f));

        final LinearLayout tCol = new LinearLayout(activity);
        tCol.setOrientation(LinearLayout.VERTICAL);

        final TextView titleTv = new TextView(activity);
        titleTv.setText(title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        tCol.addView(titleTv);

        if (!TextUtils.isEmpty(subtitle)) {
            final TextView subTv = new TextView(activity);
            subTv.setText(subtitle);
            subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            subTv.setTextColor(p.inkMuted);
            subTv.setSingleLine(true);
            subTv.setEllipsize(TextUtils.TruncateAt.END);
            final LinearLayout.LayoutParams sLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            sLp.topMargin = UiModels.dp(activity, 2f);
            tCol.addView(subTv, sLp);
        }

        final LinearLayout.LayoutParams tLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        tLp.rightMargin = UiModels.dp(activity, 10f);
        row.addView(tCol, tLp);

        final ImageView chev = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.CHEVRON_RIGHT, p.inkMuted, 16f);
        row.addView(chev, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f)));

        UiModels.attachPressScale(row);
        row.setOnClickListener(v -> onTap.run());
        card.addView(row);
    }

    static EditText makeCompactInput(Activity activity, StudioDrawables.Palette p,
                                             String hint, String value, int inputType) {
        final EditText edit = new EditText(activity);
        edit.setHint(hint);
        edit.setHintTextColor(p.inkMuted);
        edit.setTextColor(p.ink);
        edit.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        edit.setSingleLine(true);
        edit.setInputType(inputType);
        edit.setImeOptions(EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        edit.setPadding(UiModels.dp(activity, 10f), 0, UiModels.dp(activity, 10f), 0);
        edit.setGravity(Gravity.CENTER_VERTICAL);
        edit.setBackground(StudioDrawables.card(
            activity, p.subtle, Color.TRANSPARENT, 9f, 0f));
        edit.setOnFocusChangeListener((v, hasFocus) -> v.setBackground(StudioDrawables.card(
            activity, p.subtle, hasFocus ? p.accent : Color.TRANSPARENT, 9f, hasFocus ? 1.2f : 0f)));
        if (!TextUtils.isEmpty(value)) {
            edit.setText(value);
            edit.setSelection(value.length());
        }
        return edit;
    }

    private static void styleOutSetSeekBar(Activity activity, SeekBar bar, StudioDrawables.Palette p) {
        final int trackH = UiModels.dp(activity, 4f);
        final int radius = UiModels.dp(activity, 2f);
        final GradientDrawable bg = new GradientDrawable();
        bg.setShape(GradientDrawable.RECTANGLE);
        bg.setColor(p.subtle);
        bg.setCornerRadius(radius);
        bg.setSize(-1, trackH);

        final GradientDrawable fg = new GradientDrawable();
        fg.setShape(GradientDrawable.RECTANGLE);
        fg.setColor(p.accent);
        fg.setCornerRadius(radius);
        fg.setSize(-1, trackH);

        final LayerDrawable layers = new LayerDrawable(new Drawable[] {
            bg,
            new ClipDrawable(fg, Gravity.START, ClipDrawable.HORIZONTAL)
        });
        layers.setId(0, android.R.id.background);
        layers.setId(1, android.R.id.progress);
        bar.setProgressDrawable(layers);

        final int thumbSize = UiModels.dp(activity, 18f);
        final GradientDrawable thumb = new GradientDrawable();
        thumb.setShape(GradientDrawable.OVAL);
        thumb.setColor(p.accent);
        thumb.setStroke(Math.max(1, UiModels.dp(activity, 1.5f)), ThemeTokens.withAlpha(p.accentFg, 0x55));
        thumb.setSize(thumbSize, thumbSize);
        bar.setThumb(thumb);
        bar.setThumbOffset(thumbSize / 2);
        bar.setSplitTrack(false);
    }

    private static void tintSwitch(Switch sw, StudioDrawables.Palette p) {
        final int[][] states = new int[][] {
            new int[] { android.R.attr.state_checked },
            new int[] {}
        };
        sw.setTrackTintList(new ColorStateList(states, new int[] {
            p.accent,
            p.subtle
        }));
        sw.setThumbTintList(new ColorStateList(states, new int[] {
            p.accentFg,
            p.surface
        }));
    }

    interface StringConsumer { void accept(String value); }
    interface IntConsumer { void accept(int value); }
    interface FloatConsumer { void accept(float value); }
    interface BoolConsumer { void accept(boolean value); }
    interface FloatFormatter { String format(float value); }
}
