package dev.deskmate.client;

import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.text.InputType;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.FrameLayout.LayoutParams;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/** Shared Quiet Squircle builders used by the ExpressKeys, Touch Bar and Vibe editors. */
final class EditorModalUi {
    private final Context context;
    StudioDrawables.Palette palette;

    EditorModalUi(Context context, StudioDrawables.Palette palette) {
        this.context = context;
        this.palette = palette;
    }

    private int dp(float val) {
        return DeviceLayout.dp(context, val);
    }

    interface TabClick {
        void onTab(int index);
    }

    static final class ModalShell {
        final LinearLayout card;
        final TextView hostBadgeView;
        final LinearLayout tabBar;
        final TextView[] tabButtons;
        final ScrollView bodyScroll;
        final LinearLayout body;

        ModalShell(LinearLayout card, TextView hostBadgeView, LinearLayout tabBar,
                   TextView[] tabButtons, ScrollView bodyScroll, LinearLayout body) {
            this.card = card;
            this.hostBadgeView = hostBadgeView;
            this.tabBar = tabBar;
            this.tabButtons = tabButtons;
            this.bodyScroll = bodyScroll;
            this.body = body;
        }
    }

    ModalShell buildModalShell(FrameLayout root, LinearLayout card, String title,
                               boolean badgeVisible, String tab0, String tab1,
                               Runnable onClose, TabClick onTab) {
        root.setLayoutParams(new LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        root.setBackgroundColor(0x88000000);
        root.setClickable(true);
        root.setFocusable(true);
        root.setOnClickListener(v -> onClose.run());

        card.setOrientation(LinearLayout.VERTICAL);
        card.setClickable(true);
        card.setPadding(dp(16f), dp(14f), dp(16f), dp(14f));
        card.setBackground(StudioDrawables.card(
            context, palette.cardSolid, palette.hairline, 20f, 1f));

        final LinearLayout header = new LinearLayout(context);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        final TextView titleView = new TextView(context);
        titleView.setText(title);
        titleView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.5f);
        titleView.setTypeface(Typeface.DEFAULT_BOLD);
        titleView.setTextColor(palette.ink);
        header.addView(titleView, UiModels.rightMarginLp(context, 8f));

        final TextView hostBadgeView = new TextView(context);
        hostBadgeView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        hostBadgeView.setTypeface(Typeface.DEFAULT_BOLD);
        hostBadgeView.setTextColor(palette.accent);
        hostBadgeView.setPadding(dp(8f), dp(3f), dp(8f), dp(3f));
        hostBadgeView.setBackground(StudioDrawables.card(
            context, palette.accentSoft, Color.TRANSPARENT, 6f, 0f));
        hostBadgeView.setVisibility(badgeVisible ? View.VISIBLE : View.GONE);
        header.addView(hostBadgeView);

        header.addView(new View(context), new LinearLayout.LayoutParams(0, 1, 1f));
        final ImageButton closeBtn = makeIconBtn(context, R.drawable.ic_quiet_close, "关闭设置");
        closeBtn.setOnClickListener(v -> onClose.run());
        header.addView(closeBtn, new LinearLayout.LayoutParams(dp(30f), dp(30f)));
        card.addView(header, UiModels.bottomMarginLp(context, 10f));

        final LinearLayout tabBar = new LinearLayout(context);
        tabBar.setOrientation(LinearLayout.HORIZONTAL);
        tabBar.setPadding(dp(3f), dp(3f), dp(3f), dp(3f));
        tabBar.setBackground(StudioDrawables.card(
            context, palette.subtle, palette.softHairline, 10f, 0.7f));
        final TextView b0 = makeModalTabButton(tab0, 0, onTab);
        final TextView b1 = makeModalTabButton(tab1, 1, onTab);
        final LinearLayout.LayoutParams t1Lp = new LinearLayout.LayoutParams(0, dp(32f), 1f);
        t1Lp.rightMargin = dp(4f);
        tabBar.addView(b0, t1Lp);
        tabBar.addView(b1, new LinearLayout.LayoutParams(0, dp(32f), 1f));
        card.addView(tabBar, UiModels.bottomMarginLp(context, 10f));

        final ScrollView bodyScroll = new ScrollView(context);
        bodyScroll.setVerticalScrollBarEnabled(false);
        final LinearLayout body = new LinearLayout(context);
        body.setOrientation(LinearLayout.VERTICAL);
        bodyScroll.addView(body, new LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(bodyScroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        root.addView(card, new LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
        return new ModalShell(card, hostBadgeView, tabBar,
            new TextView[] { b0, b1 }, bodyScroll, body);
    }

    private TextView makeModalTabButton(String label, int idx, TabClick onTab) {
        final TextView tv = new TextView(context);
        tv.setText(label);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        tv.setGravity(Gravity.CENTER);
        UiModels.attachPressScale(tv);
        tv.setOnClickListener(v -> onTab.onTab(idx));
        return tv;
    }

    LinearLayout makeSectionCard(Context ctx) {
        final LinearLayout cardBox = new LinearLayout(ctx);
        cardBox.setOrientation(LinearLayout.VERTICAL);
        cardBox.setPadding(dp(12f), dp(10f), dp(12f), dp(10f));
        cardBox.setBackground(StudioDrawables.card(
            ctx, palette.surface, palette.hairline, 14f, 0.7f));
        return cardBox;
    }

    void addToggleRow(Context ctx, LinearLayout parent, String title, String subtitle,
                              boolean checked, Runnable onToggle) {
        final LinearLayout row = new LinearLayout(ctx);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(7f), 0, dp(7f));
        row.setOnClickListener(v -> onToggle.run());

        final LinearLayout textCol = new LinearLayout(ctx);
        textCol.setOrientation(LinearLayout.VERTICAL);
        final TextView tv = new TextView(ctx);
        tv.setText(title);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(palette.ink);
        textCol.addView(tv);
        if (subtitle != null && !subtitle.isEmpty()) {
            final TextView sv = new TextView(ctx);
            sv.setText(subtitle);
            sv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
            sv.setTextColor(palette.inkMuted);
            textCol.addView(sv);
        }
        row.addView(textCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final FrameLayout pill = new FrameLayout(ctx);
        pill.setBackground(StudioDrawables.pill(
            ctx, checked ? palette.accent : palette.subtle,
            checked ? Color.TRANSPARENT : palette.hairline, checked ? 0f : 0.7f));
        final View knob = new View(ctx);
        knob.setBackground(StudioDrawables.circleDot(checked ? palette.accentFg : palette.inkMuted));
        final LayoutParams kLp = new LayoutParams(dp(16f), dp(16f),
            (checked ? Gravity.END : Gravity.START) | Gravity.CENTER_VERTICAL);
        kLp.setMargins(dp(3f), 0, dp(3f), 0);
        pill.addView(knob, kLp);
        final LinearLayout.LayoutParams pLp = new LinearLayout.LayoutParams(dp(40f), dp(22f));
        pLp.leftMargin = dp(10f);
        row.addView(pill, pLp);

        parent.addView(row);
    }

    TextView makeMiniLabel(Context ctx, String text) {
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(palette.inkMuted);
        return tv;
    }

    EditText makeTextInput(Context ctx, String initial, String hint, boolean multiLine) {
        final EditText et = new EditText(ctx);
        et.setText(initial != null ? initial : "");
        et.setHint(hint);
        et.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        et.setTextColor(palette.ink);
        et.setHintTextColor(palette.inkMuted);
        et.setPadding(dp(11f), dp(9f), dp(11f), dp(9f));
        et.setBackground(StudioDrawables.card(
            ctx, palette.subtle, palette.hairline, 10f, 0.8f));
        if (multiLine) {
            et.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
            et.setMinLines(2);
            et.setMaxLines(4);
            et.setGravity(Gravity.TOP | Gravity.START);
        } else {
            et.setSingleLine(true);
            et.setInputType(InputType.TYPE_CLASS_TEXT);
        }
        return et;
    }

    TextView makePillChip(Context ctx, String text, boolean active, boolean enabled, Runnable onTap) {
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        tv.setTextColor(active ? palette.accentFg : palette.inkSecondary);
        tv.setGravity(Gravity.CENTER);
        tv.setMaxLines(1);
        tv.setEllipsize(TextUtils.TruncateAt.END);
        tv.setPadding(dp(10f), dp(5f), dp(10f), dp(5f));
        tv.setMinHeight(dp(28f));
        tv.setBackground(StudioDrawables.card(
            ctx, active ? palette.accent : palette.subtle,
            active ? Color.TRANSPARENT : palette.softHairline, 8f, active ? 0f : 0.6f));
        tv.setEnabled(enabled);
        tv.setAlpha(enabled ? 1f : 0.5f);
        if (enabled) {
            UiModels.attachPressScale(tv);
            tv.setOnClickListener(v -> onTap.run());
        }
        return tv;
    }

    TextView makeSolidChip(Context ctx, String text, int fg, int bg, Runnable onTap) {
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(fg);
        tv.setGravity(Gravity.CENTER);
        tv.setPadding(dp(11f), dp(5f), dp(11f), dp(5f));
        tv.setMinHeight(dp(28f));
        tv.setBackground(StudioDrawables.card(ctx, bg, Color.TRANSPARENT, 8f, 0f));
        UiModels.attachPressScale(tv);
        tv.setOnClickListener(v -> onTap.run());
        return tv;
    }

    View makeIconTextChip(Context ctx, int iconRes, String text, boolean active,
                                  boolean enabled, Runnable onTap) {
        final LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.HORIZONTAL);
        box.setGravity(Gravity.CENTER_VERTICAL);
        box.setPadding(dp(9f), dp(5f), dp(10f), dp(5f));
        box.setMinimumHeight(dp(28f));
        box.setBackground(StudioDrawables.card(
            ctx, active ? palette.accentSoft : palette.subtle,
            active ? palette.accentBorder : palette.softHairline, 8f, 0.7f));
        final int fg = active ? palette.accent : palette.inkSecondary;
        box.addView(UiIcons.decorativeImage(ctx, iconRes, fg, 12f), UiModels.rightMarginLp(ctx, 4f));
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTextColor(fg);
        box.addView(tv);
        box.setEnabled(enabled);
        box.setAlpha(enabled ? 1f : 0.45f);
        if (enabled) {
            UiModels.attachPressScale(box);
            box.setOnClickListener(v -> onTap.run());
        }
        return box;
    }

    View makePlusTextChip(Context ctx, String text, boolean enabled, Runnable onTap) {
        final LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.HORIZONTAL);
        box.setGravity(Gravity.CENTER_VERTICAL);
        box.setPadding(dp(9f), dp(5f), dp(10f), dp(5f));
        box.setMinimumHeight(dp(28f));
        box.setBackground(StudioDrawables.card(
            ctx, palette.accentSoft, palette.accentBorder, 8f, 0.7f));
        box.addView(makePlusIcon(palette.accent, 12f, 9f), UiModels.rightMarginLp(ctx, 4f));
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(palette.accent);
        box.addView(tv);
        box.setEnabled(enabled);
        box.setAlpha(enabled ? 1f : 0.45f);
        if (enabled) {
            UiModels.attachPressScale(box);
            box.setOnClickListener(v -> onTap.run());
        }
        return box;
    }

    View makePlusSolidChip(Context ctx, String text, Runnable onTap) {
        final LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.HORIZONTAL);
        box.setGravity(Gravity.CENTER_VERTICAL);
        box.setPadding(dp(10f), dp(5f), dp(11f), dp(5f));
        box.setMinimumHeight(dp(28f));
        box.setBackground(StudioDrawables.card(ctx, palette.accent, Color.TRANSPARENT, 8f, 0f));
        box.addView(makePlusIcon(palette.accentFg, 12f, 9f), UiModels.rightMarginLp(ctx, 4f));
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(palette.accentFg);
        box.addView(tv);
        UiModels.attachPressScale(box);
        box.setOnClickListener(v -> onTap.run());
        return box;
    }

    View makeDangerChip(Context ctx, String text, Runnable onTap) {
        final LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.HORIZONTAL);
        box.setGravity(Gravity.CENTER_VERTICAL);
        box.setPadding(dp(9f), dp(5f), dp(10f), dp(5f));
        box.setMinimumHeight(dp(28f));
        box.setBackground(StudioDrawables.card(
            ctx, palette.dangerSoft, palette.dangerBorder, 8f, 0.7f));
        box.addView(UiIcons.decorativeImage(ctx, R.drawable.ic_quiet_trash, palette.danger, 12f),
            UiModels.rightMarginLp(ctx, 4f));
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(palette.danger);
        box.addView(tv);
        UiModels.attachPressScale(box);
        box.setOnClickListener(v -> onTap.run());
        return box;
    }

    View makeListIconBtn(Context ctx, int iconRes, int tint, String desc,
                                 boolean enabled, Runnable onTap) {
        final FrameLayout btn = new FrameLayout(ctx);
        btn.setContentDescription(desc);
        btn.setEnabled(enabled);
        btn.setAlpha(enabled ? 1f : 0.35f);
        btn.addView(UiIcons.decorativeImage(ctx, iconRes, enabled ? tint : palette.inkMuted, 13f),
            new LayoutParams(dp(13f), dp(13f), Gravity.CENTER));
        if (enabled) {
            UiModels.attachPressScale(btn);
            btn.setOnClickListener(v -> onTap.run());
        }
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(26f), dp(26f));
        lp.leftMargin = dp(2f);
        btn.setLayoutParams(lp);
        return btn;
    }

    ImageButton makeIconBtn(Context ctx, int iconRes, String desc) {
        final ImageButton btn = new ImageButton(ctx);
        btn.setImageResource(iconRes);
        btn.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        btn.setPadding(dp(6f), dp(6f), dp(6f), dp(6f));
        btn.setContentDescription(desc);
        UiIcons.tint(btn, palette.inkSecondary);
        btn.setBackground(StudioDrawables.card(ctx, palette.subtle, Color.TRANSPARENT, 9f, 0f));
        UiModels.attachPressScale(btn);
        return btn;
    }

    View makeInfoBanner(Context ctx, int iconColor, int bg, int border,
                                String title, String message) {
        final LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.HORIZONTAL);
        box.setGravity(title != null ? Gravity.TOP : Gravity.CENTER_VERTICAL);
        box.setPadding(dp(10f), dp(10f), dp(10f), dp(10f));
        box.setBackground(StudioDrawables.card(ctx, bg, border, 10f, 0.7f));
        box.addView(UiIcons.decorativeImage(ctx, R.drawable.ic_quiet_info, iconColor, 15f),
            UiModels.rightMarginLp(ctx, 8f));
        final LinearLayout col = new LinearLayout(ctx);
        col.setOrientation(LinearLayout.VERTICAL);
        if (title != null) {
            final TextView t = new TextView(ctx);
            t.setText(title);
            t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            t.setTypeface(Typeface.DEFAULT_BOLD);
            t.setTextColor(palette.ink);
            col.addView(t, UiModels.bottomMarginLp(ctx, 2f));
        }
        final TextView m = new TextView(ctx);
        m.setText(message);
        m.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        m.setTextColor(palette.inkSecondary);
        col.addView(m);
        box.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return box;
    }

    void addSection(LinearLayout body, Context ctx, String title, View content) {
        body.addView(makeMiniLabel(ctx, title), UiModels.bottomMarginLp(ctx, 5f));
        body.addView(content, UiModels.bottomMarginLp(ctx, 12f));
    }

    TextView makeKeyChipTnum(Context ctx, String text, boolean active, Runnable onTap) {
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        tv.setFontFeatureSettings("tnum");
        tv.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        tv.setTextColor(active ? palette.accentFg : palette.inkSecondary);
        tv.setGravity(Gravity.CENTER);
        tv.setMinWidth(dp(34f));
        tv.setMinHeight(dp(26f));
        tv.setPadding(dp(8f), dp(4f), dp(8f), dp(4f));
        tv.setBackground(StudioDrawables.card(
            ctx, active ? palette.accent : palette.subtle,
            active ? Color.TRANSPARENT : palette.softHairline, 6f, active ? 0f : 0.6f));
        UiModels.attachPressScale(tv);
        tv.setOnClickListener(v -> onTap.run());
        return tv;
    }

    TextView makeKeyChip(Context ctx, String text, boolean active, Runnable onTap) {
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        tv.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        tv.setTextColor(active ? palette.accentFg : palette.inkSecondary);
        tv.setGravity(Gravity.CENTER);
        tv.setMinWidth(dp(34f));
        tv.setMinHeight(dp(26f));
        tv.setPadding(dp(8f), dp(4f), dp(8f), dp(4f));
        tv.setBackground(StudioDrawables.card(
            ctx, active ? palette.accent : palette.subtle,
            active ? Color.TRANSPARENT : palette.softHairline, 6f, active ? 0f : 0.6f));
        UiModels.attachPressScale(tv);
        tv.setOnClickListener(v -> onTap.run());
        return tv;
    }

    FrameLayout makePlusIcon(int color, float boxDp, float armDp) {
        return plusIconView(context, color, boxDp, armDp);
    }

    static FrameLayout plusIconView(Context ctx, int color, float boxDp, float armDp) {
        final FrameLayout box = new FrameLayout(ctx);
        final int armPx = DeviceLayout.dp(ctx, armDp);
        final int thickPx = Math.max(2, DeviceLayout.dp(ctx, 1.5f));
        final View hBar = new View(ctx);
        hBar.setBackground(makeSolidBar(color));
        box.addView(hBar, new LayoutParams(armPx, thickPx, Gravity.CENTER));
        final View vBar = new View(ctx);
        vBar.setBackground(makeSolidBar(color));
        box.addView(vBar, new LayoutParams(thickPx, armPx, Gravity.CENTER));
        final int boxPx = DeviceLayout.dp(ctx, boxDp);
        box.setLayoutParams(new LinearLayout.LayoutParams(boxPx, boxPx));
        return box;
    }

    static GradientDrawable makeSolidBar(int color) {
        final GradientDrawable gd = new GradientDrawable();
        gd.setShape(GradientDrawable.RECTANGLE);
        gd.setColor(color);
        gd.setCornerRadius(2f);
        return gd;
    }

    LinearLayout.LayoutParams weightLp(int leftMargin, float weight, int rightMargin) {
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, weight);
        lp.leftMargin = leftMargin;
        lp.rightMargin = rightMargin;
        return lp;
    }

    void styleTabButton(TextView tv, boolean active) {
        tv.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        tv.setTextColor(active ? palette.accentFg : palette.inkSecondary);
        tv.setBackground(active
            ? StudioDrawables.card(context, palette.accent, Color.TRANSPARENT, 8f, 0f)
            : null);
    }

    TextView makePillChip(Context ctx, String text, boolean active) {
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        tv.setTextColor(active ? palette.accentFg : palette.inkSecondary);
        tv.setGravity(Gravity.CENTER);
        tv.setMaxLines(1);
        tv.setEllipsize(TextUtils.TruncateAt.END);
        tv.setBackground(StudioDrawables.card(
            ctx, active ? palette.accent : palette.subtle,
            active ? Color.TRANSPARENT : palette.softHairline, 8f, active ? 0f : 0.6f));
        UiModels.attachPressScale(tv);
        return tv;
    }

    void refreshCardChrome(LinearLayout card, TextView hostBadgeView, LinearLayout tabBar) {
        final Context ctx = context;
        card.setBackground(StudioDrawables.card(ctx, palette.cardSolid, palette.hairline, 20f, 1f));
        hostBadgeView.setTextColor(palette.accent);
        hostBadgeView.setBackground(StudioDrawables.card(
            ctx, palette.accentSoft, Color.TRANSPARENT, 6f, 0f));
        tabBar.setBackground(StudioDrawables.card(
            ctx, palette.subtle, palette.softHairline, 10f, 0.7f));
    }

    static void hideSoftKeyboard(View anchor) {
        final InputMethodManager imm =
            (InputMethodManager) anchor.getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm != null && anchor.getWindowToken() != null) {
            imm.hideSoftInputFromWindow(anchor.getWindowToken(), 0);
        }
    }

    static final class WrapFlowLayout extends ViewGroup {
        private final int hGapPx;
        private final int vGapPx;

        WrapFlowLayout(Context context, int hGapPx, int vGapPx) {
            super(context);
            this.hGapPx = hGapPx;
            this.vGapPx = vGapPx;
        }

        @Override
        protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
            final int maxW = MeasureSpec.getMode(widthMeasureSpec) == MeasureSpec.UNSPECIFIED
                ? Integer.MAX_VALUE : MeasureSpec.getSize(widthMeasureSpec);
            final int availW = Math.max(1, maxW - getPaddingLeft() - getPaddingRight());
            int x = 0, y = 0, rowH = 0, maxLineW = 0;
            for (int i = 0; i < getChildCount(); i++) {
                final View child = getChildAt(i);
                if (child.getVisibility() == GONE) continue;
                measureChild(child, widthMeasureSpec, heightMeasureSpec);
                final int cw = child.getMeasuredWidth();
                final int ch = child.getMeasuredHeight();
                if (x > 0 && x + cw > availW) {
                    maxLineW = Math.max(maxLineW, x - hGapPx);
                    x = 0;
                    y += rowH + vGapPx;
                    rowH = 0;
                }
                x += cw + hGapPx;
                rowH = Math.max(rowH, ch);
            }
            if (x > 0) maxLineW = Math.max(maxLineW, x - hGapPx);
            final int totalH = (rowH > 0 ? (y + rowH) : 0) + getPaddingTop() + getPaddingBottom();
            final int desiredW = MeasureSpec.getMode(widthMeasureSpec) == MeasureSpec.EXACTLY
                ? maxW : (maxLineW + getPaddingLeft() + getPaddingRight());
            setMeasuredDimension(
                resolveSize(desiredW, widthMeasureSpec),
                resolveSize(totalH, heightMeasureSpec));
        }

        @Override
        protected void onLayout(boolean changed, int l, int t, int r, int b) {
            final int availW = Math.max(1, (r - l) - getPaddingLeft() - getPaddingRight());
            int x = getPaddingLeft(), y = getPaddingTop(), rowH = 0;
            final int rightLimit = getPaddingLeft() + availW;
            for (int i = 0; i < getChildCount(); i++) {
                final View child = getChildAt(i);
                if (child.getVisibility() == GONE) continue;
                final int cw = child.getMeasuredWidth();
                final int ch = child.getMeasuredHeight();
                if (x > getPaddingLeft() && x + cw > rightLimit) {
                    x = getPaddingLeft();
                    y += rowH + vGapPx;
                    rowH = 0;
                }
                child.layout(x, y, x + cw, y + ch);
                x += cw + hGapPx;
                rowH = Math.max(rowH, ch);
            }
        }
    }

    static final class BoundedCardLayout extends LinearLayout {
        private final float hMarginDp;
        private final float vMarginDp;
        private final float minWDp;
        private final float maxWDp;
        private final float heightRatio;
        private final float fallbackHDp;

        BoundedCardLayout(Context context, float hMarginDp, float vMarginDp, float minWDp, float maxWDp,
                          float heightRatio, float fallbackHDp) {
            super(context);
            this.hMarginDp = hMarginDp;
            this.vMarginDp = vMarginDp;
            this.minWDp = minWDp;
            this.maxWDp = maxWDp;
            this.heightRatio = heightRatio;
            this.fallbackHDp = fallbackHDp;
        }

        @Override
        protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
            final int parentW = MeasureSpec.getSize(widthMeasureSpec);
            final int parentH = MeasureSpec.getSize(heightMeasureSpec);
            final int hMargin = DeviceLayout.dp(getContext(), hMarginDp);
            final int vMargin = DeviceLayout.dp(getContext(), vMarginDp);
            final int minW = DeviceLayout.dp(getContext(), minWDp);
            final int maxW = DeviceLayout.dp(getContext(), maxWDp);
            final int targetW = parentW > 0
                ? Math.min(Math.max(minW, parentW - hMargin * 2), maxW)
                : maxW;
            final int targetH = parentH > 0
                ? Math.min(Math.round(parentH * heightRatio), parentH - vMargin * 2)
                : DeviceLayout.dp(getContext(), fallbackHDp);
            super.onMeasure(
                MeasureSpec.makeMeasureSpec(targetW, MeasureSpec.EXACTLY),
                MeasureSpec.makeMeasureSpec(targetH, MeasureSpec.EXACTLY));
        }
    }
}
