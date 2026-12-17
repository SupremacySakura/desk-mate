package dev.deskmate.client;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Typeface;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Consumer-layered Connection Status & Diagnostics page aligned with
 * DeskMate v2.0.0 Oink Moonlight V+ design:
 *  - Stability conclusion card (连接非常稳定 / 连接良好 / 存在波动 / 等待连接)
 *  - 4 consumer metric cards (连接方式 / 画面流畅度 / 操作延迟 / 传输稳定度)
 *  - Primary button to copy full engineering diagnostics log (no raw log wall).
 */
final class DiagnosticsSection {
    interface Callbacks {
        void onBack();
        void onCopyDiagnostics();
        void onRetryConnection();
    }

    static final class Data {
        boolean connected;
        boolean streaming;
        boolean usbConnected;
        boolean lanActive;
        boolean needsRetry;
        String retryLabel = "重试连接";
        String hostName = "未连接电脑";
        String resolution = "--";
        String codec = "--";
        int fps;
        double rttMs = -1.0;
        double decodeMs = -1.0;
        double bitrateMbps;
        double lanLossPct;
        long lanFecRecovered;
        long lanUnrecoverable;
        long framesDropped;
        boolean copied;
    }

    private TextView heroDotTitle;
    private TextView heroSubtitle;
    private View heroDot;
    private LinearLayout heroCard;

    private final TextView[] cardValues = new TextView[4];
    private final TextView[] cardSubs = new TextView[4];
    private TextView copyBtnText;
    private View retryBtn;
    private TextView retryBtnText;

    private StudioDrawables.Palette palette;

    void build(Activity activity,
               StudioDrawables.Palette palette,
               LinearLayout parent,
               boolean wide,
               Data initial,
               Callbacks cb) {
        this.palette = palette;

        final LinearLayout root = new LinearLayout(activity);
        root.setOrientation(LinearLayout.VERTICAL);
        final int padH = UiModels.dp(activity, wide ? 24f : 16f);
        root.setPadding(padH, UiModels.dp(activity, 12f), padH, UiModels.dp(activity, 28f));

        // Moonlight V+ Subpage Topbar: <- + title/subtitle
        root.addView(buildTopBar(activity, palette, cb), UiModels.bottomMarginLp(activity, 16f));

        // 1. Consumer stability conclusion card
        heroCard = new LinearLayout(activity);
        heroCard.setOrientation(LinearLayout.VERTICAL);
        heroCard.setPadding(
            UiModels.dp(activity, 18f), UiModels.dp(activity, 18f),
            UiModels.dp(activity, 18f), UiModels.dp(activity, 18f));
        heroCard.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        final LinearLayout heroTitleRow = new LinearLayout(activity);
        heroTitleRow.setOrientation(LinearLayout.HORIZONTAL);
        heroTitleRow.setGravity(Gravity.CENTER_VERTICAL);

        heroDot = new View(activity);
        final LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 10f), UiModels.dp(activity, 10f));
        dotLp.rightMargin = UiModels.dp(activity, 10f);
        heroTitleRow.addView(heroDot, dotLp);

        heroDotTitle = new TextView(activity);
        heroDotTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18f);
        heroDotTitle.setTypeface(Typeface.DEFAULT_BOLD);
        heroDotTitle.setTextColor(palette.ink);
        heroTitleRow.addView(heroDotTitle, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        heroCard.addView(heroTitleRow, UiModels.bottomMarginLp(activity, 6f));

        heroSubtitle = new TextView(activity);
        heroSubtitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        heroSubtitle.setTextColor(palette.inkSecondary);
        heroSubtitle.setLineSpacing(UiModels.dp(activity, 2f), 1f);
        heroCard.addView(heroSubtitle);

        root.addView(heroCard, UiModels.bottomMarginLp(activity, 14f));

        // 2. 4 Consumer metric cards (2x2 grid)
        final String[] titles = { "连接方式", "画面流畅度", "操作延迟", "传输稳定度" };
        for (int rowIdx = 0; rowIdx < 2; rowIdx++) {
            final LinearLayout row = new LinearLayout(activity);
            row.setOrientation(LinearLayout.HORIZONTAL);
            for (int colIdx = 0; colIdx < 2; colIdx++) {
                final int idx = rowIdx * 2 + colIdx;
                final LinearLayout tile = new LinearLayout(activity);
                tile.setOrientation(LinearLayout.VERTICAL);
                tile.setPadding(
                    UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
                    UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));
                tile.setBackground(StudioDrawables.card(
                    activity, palette.surface, palette.hairline, 16f, 0.8f));

                final TextView lbl = new TextView(activity);
                lbl.setText(titles[idx]);
                lbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
                lbl.setTextColor(palette.inkMuted);
                tile.addView(lbl, UiModels.bottomMarginLp(activity, 6f));

                final TextView val = new TextView(activity);
                val.setTextSize(TypedValue.COMPLEX_UNIT_SP, wide ? 16.5f : 15f);
                val.setTypeface(Typeface.DEFAULT_BOLD);
                val.setTextColor(palette.ink);
                val.setFontFeatureSettings("tnum");
                val.setSingleLine(true);
                tile.addView(val, UiModels.bottomMarginLp(activity, 4f));
                cardValues[idx] = val;

                final TextView sub = new TextView(activity);
                sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
                sub.setTextColor(palette.inkSecondary);
                sub.setFontFeatureSettings("tnum");
                sub.setSingleLine(true);
                tile.addView(sub);
                cardSubs[idx] = sub;

                final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                if (colIdx == 0) {
                    lp.rightMargin = UiModels.dp(activity, 10f);
                }
                row.addView(tile, lp);
            }
            root.addView(row, UiModels.bottomMarginLp(activity, rowIdx == 0 ? 10f : 18f));
        }

        // 3. Action bar: Primary "复制完整诊断信息" + conditional Retry
        final LinearLayout actions = new LinearLayout(activity);
        actions.setOrientation(LinearLayout.HORIZONTAL);
        actions.setGravity(Gravity.CENTER_VERTICAL);

        final LinearLayout copyBtn = new LinearLayout(activity);
        copyBtn.setOrientation(LinearLayout.HORIZONTAL);
        copyBtn.setGravity(Gravity.CENTER);
        copyBtn.setClickable(true);
        copyBtn.setFocusable(true);
        copyBtn.setPadding(
            UiModels.dp(activity, 20f), 0,
            UiModels.dp(activity, 20f), 0);
        copyBtn.setBackground(StudioDrawables.primaryButton(activity, palette));
        final ImageView copyIcon = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.COPY, palette.onInv, 16f);
        final LinearLayout.LayoutParams iconLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f));
        iconLp.rightMargin = UiModels.dp(activity, 8f);
        copyBtn.addView(copyIcon, iconLp);

        copyBtnText = new TextView(activity);
        copyBtnText.setText("复制完整诊断信息");
        copyBtnText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        copyBtnText.setTypeface(Typeface.DEFAULT_BOLD);
        copyBtnText.setTextColor(palette.onInv);
        copyBtn.addView(copyBtnText);
        UiModels.attachPressScale(copyBtn);
        copyBtn.setOnClickListener(v -> cb.onCopyDiagnostics());

        final LinearLayout.LayoutParams copyLp = new LinearLayout.LayoutParams(
            0, UiModels.dp(activity, 46f), 1f);
        actions.addView(copyBtn, copyLp);

        final LinearLayout retryWrap = new LinearLayout(activity);
        retryWrap.setOrientation(LinearLayout.HORIZONTAL);
        retryWrap.setGravity(Gravity.CENTER);
        retryWrap.setClickable(true);
        retryWrap.setFocusable(true);
        retryWrap.setPadding(
            UiModels.dp(activity, 18f), 0,
            UiModels.dp(activity, 18f), 0);
        retryWrap.setBackground(StudioDrawables.pill(
            activity, palette.surface, palette.hairline, 0.8f));
        retryBtnText = new TextView(activity);
        retryBtnText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        retryBtnText.setTypeface(Typeface.DEFAULT_BOLD);
        retryBtnText.setTextColor(palette.ink);
        retryWrap.addView(retryBtnText);
        UiModels.attachPressScale(retryWrap);
        retryWrap.setOnClickListener(v -> cb.onRetryConnection());
        final LinearLayout.LayoutParams retryLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 46f));
        retryLp.leftMargin = UiModels.dp(activity, 10f);
        actions.addView(retryWrap, retryLp);
        retryBtn = retryWrap;

        root.addView(actions, UiModels.bottomMarginLp(activity, 10f));

        final TextView hint = new TextView(activity);
        hint.setText("复制内容包含通道、编码、帧率与延迟详情，仅保存在本地剪贴板。");
        hint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        hint.setTextColor(palette.inkMuted);
        hint.setGravity(Gravity.CENTER_HORIZONTAL);
        root.addView(hint);

        parent.addView(root, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        UiModels.clampMaxWidth(activity, root, 760);

        update(activity, initial);
    }

    private static View buildTopBar(Activity activity, StudioDrawables.Palette palette,
                                    Callbacks cb) {
        final LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);

        final FrameLayout backBtn = new FrameLayout(activity);
        backBtn.setClickable(true);
        backBtn.setFocusable(true);
        backBtn.setContentDescription("返回");
        backBtn.setBackground(StudioDrawables.circleButton(
            activity, palette.surface, palette.hairline, 0.8f));
        final ImageView backIcon = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.BACK, palette.ink, 18f);
        final int gPx = UiModels.dp(activity, 18f);
        backBtn.addView(backIcon, new FrameLayout.LayoutParams(gPx, gPx, Gravity.CENTER));
        UiModels.attachPressScale(backBtn);
        backBtn.setOnClickListener(v -> cb.onBack());
        final LinearLayout.LayoutParams backLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 36f), UiModels.dp(activity, 36f));
        backLp.rightMargin = UiModels.dp(activity, 12f);
        bar.addView(backBtn, backLp);

        final LinearLayout titleCol = new LinearLayout(activity);
        titleCol.setOrientation(LinearLayout.VERTICAL);
        final TextView title = new TextView(activity);
        title.setText("连接状态");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.ink);
        titleCol.addView(title);

        final TextView sub = new TextView(activity);
        sub.setText("实时通道与画质健康");
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        sub.setTextColor(palette.inkMuted);
        titleCol.addView(sub);

        bar.addView(titleCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return bar;
    }

    void update(Activity activity, Data data) {
        if (heroDotTitle == null || palette == null || data == null) {
            return;
        }
        final String activeTransport = ThemeTokens.resolveActiveTransport(
            data.usbConnected, data.lanActive);
        final boolean isLan = "lan".equals(activeTransport);
        final boolean effectiveConnected = data.connected || !"none".equals(activeTransport);

        final ThemeTokens.StabilityLevel level = ThemeTokens.gradeStability(
            effectiveConnected,
            data.streaming,
            isLan,
            data.fps,
            data.rttMs,
            data.lanLossPct,
            data.framesDropped,
            data.lanUnrecoverable);

        final int dotColor;
        if (level == ThemeTokens.StabilityLevel.EXCELLENT || level == ThemeTokens.StabilityLevel.GOOD) {
            dotColor = palette.online;
        } else if (level == ThemeTokens.StabilityLevel.FLUCTUATING) {
            dotColor = palette.warning;
        } else {
            dotColor = palette.offline;
        }
        heroDot.setBackground(StudioDrawables.circleDot(dotColor));
        UiModels.setTextIfChanged(heroDotTitle, level.title);
        UiModels.setTextIfChanged(heroSubtitle, level.subtitle);

        // Card 1: 连接方式
        UiModels.setTextIfChanged(cardValues[0], ThemeTokens.consumerTransportLabel(activeTransport));
        final String transportSub = effectiveConnected
            ? (data.hostName + (isLan ? " · UDP+FEC" : " · AOA"))
            : "插线或局域网配对";
        UiModels.setTextIfChanged(cardSubs[0], transportSub);

        // Card 2: 画面流畅度
        UiModels.setTextIfChanged(
            cardValues[1], ThemeTokens.consumerFluencyLabel(effectiveConnected, data.streaming, data.fps));
        final String resSub = (data.resolution != null && !data.resolution.isEmpty() && !"--".equals(data.resolution))
            ? (data.resolution + (data.codec != null && !data.codec.isEmpty() && !"--".equals(data.codec)
                ? (" · " + data.codec) : ""))
            : "等待画面同步";
        UiModels.setTextIfChanged(cardSubs[1], resSub);

        // Card 3: 操作延迟
        UiModels.setTextIfChanged(
            cardValues[2], ThemeTokens.consumerLatencyLabel(effectiveConnected, data.rttMs));
        final String decSub = data.decodeMs >= 0.0
            ? String.format(java.util.Locale.US, "解码 %.1f ms", data.decodeMs)
            : "硬件加速解码";
        UiModels.setTextIfChanged(cardSubs[2], decSub);

        // Card 4: 传输稳定度
        UiModels.setTextIfChanged(
            cardValues[3],
            ThemeTokens.consumerStabilityMetricLabel(
                effectiveConnected, isLan, data.lanLossPct, data.lanFecRecovered));
        final String rateSub = data.bitrateMbps > 0.05
            ? String.format(java.util.Locale.US, "实时码率 %.1f Mbps", data.bitrateMbps)
            : (isLan ? "局域网智能纠错" : "本地直连无公网");
        UiModels.setTextIfChanged(cardSubs[3], rateSub);

        UiModels.setTextIfChanged(copyBtnText, data.copied ? "已复制诊断信息" : "复制完整诊断信息");

        final boolean showRetry = data.needsRetry && !data.lanActive;
        retryBtn.setVisibility(showRetry ? View.VISIBLE : View.GONE);
        if (showRetry) {
            UiModels.setTextIfChanged(retryBtnText, data.retryLabel);
        }
    }
}
