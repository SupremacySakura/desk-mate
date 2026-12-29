package dev.deskmate.client;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Typeface;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Consumer-layered Connection Status & Diagnostics page aligned 1:1 with
 * HarmonyOS DiagnosticsView.ets:
 *  - Health conclusion card with inline "复制完整诊断信息" capsule (inv/onInv)
 *  - 2x2 consumer metric cards (连接方式 / 画面流畅度 / 操作延迟 / 传输稳定度)
 *  - Conditional USB reconnect button when disconnected
 *  - Collapsible "展开底层专业日志" engineering details card
 *  - Strict per-device inspection when opened via Home card long-press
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
        boolean lanIsUsbIp;
        String transportTag = "none";
        boolean clientSupportsHevc444;
        boolean needsRetry;
        String retryLabel = "重新连接 USB";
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
        final List<String[]> detailRows = new ArrayList<>();
    }

    private View heroDotView;
    private TextView heroDotTitle;
    private TextView heroSubtitle;
    private final TextView[] cardValues = new TextView[4];
    private TextView copyBtnText;
    private View retryBtn;
    private TextView retryBtnText;
    private LinearLayout techRowsContainer;
    private TextView techToggleTitle;
    private ImageView techToggleChevron;
    private boolean techExpanded;

    private StudioDrawables.Palette palette;
    private boolean wideLayout;

    void build(Activity activity,
               StudioDrawables.Palette palette,
               LinearLayout parent,
               boolean wide,
               Data initial,
               Callbacks cb) {
        this.palette = palette;
        this.wideLayout = wide;
        this.techExpanded = false;

        final LinearLayout root = new LinearLayout(activity);
        root.setOrientation(LinearLayout.VERTICAL);
        final int padH = UiModels.dp(activity, 18f);
        root.setPadding(padH, UiModels.dp(activity, 14f), padH, UiModels.dp(activity, 24f));

        // Top Bar
        root.addView(buildTopBar(activity, palette, cb), UiModels.bottomMarginLp(activity, 12f));

        // 1. Health Conclusion Card (title + subtitle on left, capsule on right)
        final LinearLayout heroCard = new LinearLayout(activity);
        heroCard.setOrientation(LinearLayout.HORIZONTAL);
        heroCard.setGravity(Gravity.CENTER_VERTICAL);
        heroCard.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f));
        heroCard.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 16f, 0.8f));

        final LinearLayout heroCol = new LinearLayout(activity);
        heroCol.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout heroTitleRow = new LinearLayout(activity);
        heroTitleRow.setOrientation(LinearLayout.HORIZONTAL);
        heroTitleRow.setGravity(Gravity.CENTER_VERTICAL);

        heroDotView = new View(activity);
        heroDotView.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        heroDotView.setBackground(StudioDrawables.circleDot(palette.offline));
        final int dotPx = UiModels.dp(activity, 8f);
        final LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(dotPx, dotPx);
        dotLp.rightMargin = UiModels.dp(activity, 7f);
        heroTitleRow.addView(heroDotView, dotLp);

        heroDotTitle = new TextView(activity);
        heroDotTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16.5f);
        heroDotTitle.setTypeface(Typeface.DEFAULT_BOLD);
        heroTitleRow.addView(heroDotTitle, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        heroCol.addView(heroTitleRow, UiModels.bottomMarginLp(activity, 4f));

        heroSubtitle = new TextView(activity);
        heroSubtitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        heroSubtitle.setTextColor(palette.inkSecondary);
        heroSubtitle.setLineSpacing(UiModels.dp(activity, 2f), 1f);
        heroCol.addView(heroSubtitle);

        final LinearLayout.LayoutParams hcLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        hcLp.rightMargin = UiModels.dp(activity, 12f);
        heroCard.addView(heroCol, hcLp);

        copyBtnText = new TextView(activity);
        copyBtnText.setText("复制完整诊断信息");
        copyBtnText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        copyBtnText.setTypeface(Typeface.DEFAULT_BOLD);
        copyBtnText.setTextColor(palette.accentFg);
        copyBtnText.setGravity(Gravity.CENTER);
        copyBtnText.setPadding(
            UiModels.dp(activity, 14f), 0,
            UiModels.dp(activity, 14f), 0);
        copyBtnText.setBackground(StudioDrawables.accentButton(activity, palette));
        UiModels.attachPressScale(copyBtnText);
        copyBtnText.setOnClickListener(v -> cb.onCopyDiagnostics());
        heroCard.addView(copyBtnText, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 36f)));

        root.addView(heroCard, UiModels.bottomMarginLp(activity, 12f));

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
                    UiModels.dp(activity, 16f), UiModels.dp(activity, 16f),
                    UiModels.dp(activity, 16f), UiModels.dp(activity, 16f));
                tile.setBackground(StudioDrawables.card(
                    activity, palette.surface, palette.hairline, 16f, 0.8f));

                final TextView lbl = new TextView(activity);
                lbl.setText(titles[idx]);
                lbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
                lbl.setTextColor(palette.inkSecondary);
                tile.addView(lbl, UiModels.bottomMarginLp(activity, 6f));

                final TextView val = new TextView(activity);
                val.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f);
                val.setTypeface(Typeface.DEFAULT_BOLD);
                val.setTextColor(palette.ink);
                val.setFontFeatureSettings("tnum");
                val.setSingleLine(true);
                val.setEllipsize(TextUtils.TruncateAt.END);
                tile.addView(val);
                cardValues[idx] = val;

                final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                if (colIdx == 0) {
                    lp.rightMargin = UiModels.dp(activity, 10f);
                }
                row.addView(tile, lp);
            }
            root.addView(row, UiModels.bottomMarginLp(activity, 10f));
        }

        // 3. Conditional reconnect action
        final TextView retry = new TextView(activity);
        retry.setText("重新连接 USB");
        retry.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        retry.setTypeface(Typeface.DEFAULT_BOLD);
        retry.setTextColor(palette.accentDeep);
        retry.setGravity(Gravity.CENTER);
        retry.setBackground(StudioDrawables.card(
            activity, palette.accentSoft, Color.TRANSPARENT, 12f, 0f));
        UiModels.attachPressScale(retry);
        retry.setOnClickListener(v -> cb.onRetryConnection());
        retryBtn = retry;
        retryBtnText = retry;
        final LinearLayout.LayoutParams retryLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, UiModels.dp(activity, 42f));
        retryLp.bottomMargin = UiModels.dp(activity, 12f);
        root.addView(retry, retryLp);

        // 4. Collapsible Engineering Details (collapsed by default)
        final LinearLayout techCard = new LinearLayout(activity);
        techCard.setOrientation(LinearLayout.VERTICAL);
        techCard.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        final LinearLayout techHdr = new LinearLayout(activity);
        techHdr.setOrientation(LinearLayout.HORIZONTAL);
        techHdr.setGravity(Gravity.CENTER_VERTICAL);
        techHdr.setClickable(true);
        techHdr.setFocusable(true);
        techHdr.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 13f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 13f));

        techToggleTitle = new TextView(activity);
        techToggleTitle.setText("展开底层专业日志");
        techToggleTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        techToggleTitle.setTypeface(Typeface.DEFAULT_BOLD);
        techToggleTitle.setTextColor(palette.inkSecondary);
        techHdr.addView(techToggleTitle, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        techToggleChevron = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.CHEVRON_DOWN, palette.inkMuted, 16f);
        techHdr.addView(techToggleChevron, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f)));

        techRowsContainer = new LinearLayout(activity);
        techRowsContainer.setOrientation(LinearLayout.VERTICAL);
        techRowsContainer.setVisibility(View.GONE);
        techRowsContainer.setPadding(0, 0, 0, UiModels.dp(activity, 6f));

        techHdr.setOnClickListener(v -> {
            techExpanded = !techExpanded;
            techToggleTitle.setText(techExpanded ? "收起底层专业日志" : "展开底层专业日志");
            UiModels.animateChevron(techToggleChevron, techExpanded, 180f);
            techRowsContainer.setVisibility(techExpanded ? View.VISIBLE : View.GONE);
        });

        techCard.addView(techHdr);
        techCard.addView(techRowsContainer);
        root.addView(techCard);

        parent.addView(root, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        UiModels.clampMaxWidth(activity, root, 820);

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
            activity, VectorGlyphDrawable.Glyph.BACK, palette.ink, 16f);
        final int gPx = UiModels.dp(activity, 16f);
        backBtn.addView(backIcon, new FrameLayout.LayoutParams(gPx, gPx, Gravity.CENTER));
        UiModels.attachPressScale(backBtn);
        backBtn.setOnClickListener(v -> cb.onBack());
        final LinearLayout.LayoutParams backLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 36f), UiModels.dp(activity, 36f));
        backLp.rightMargin = UiModels.dp(activity, 10f);
        bar.addView(backBtn, backLp);

        final TextView title = new TextView(activity);
        title.setText("连接状态");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 17f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.ink);
        bar.addView(title);
        return bar;
    }

    void update(Activity activity, Data data) {
        if (heroDotTitle == null || palette == null || data == null) {
            return;
        }
        final String activeTransport = data.connected
            ? ThemeTokens.resolveActiveTransport(data.usbConnected, data.lanActive)
            : "none";
        final boolean isLan = "lan".equals(activeTransport);
        final boolean isUsbIp = isLan && (data.lanIsUsbIp || LanClientPolicy.isUsbTransport(data.transportTag));
        final boolean effectiveConnected = data.connected && !"none".equals(activeTransport);

        final ThemeTokens.StabilityLevel level = ThemeTokens.gradeStability(
            effectiveConnected,
            data.streaming,
            isLan,
            data.fps,
            data.rttMs,
            data.lanLossPct,
            data.framesDropped,
            data.lanUnrecoverable);

        final ThemeTokens.StabilityLevel visualLevel = effectiveConnected
            ? level
            : ThemeTokens.StabilityLevel.WAITING;
        StudioDrawables.updateCircleDotColor(
            heroDotView, StudioDrawables.stabilityDotColor(palette, visualLevel));
        UiModels.setTextIfChanged(heroDotTitle, level.title);
        heroDotTitle.setTextColor(StudioDrawables.stabilityTextColor(palette, visualLevel));

        final String subtitleText;
        if (!effectiveConnected) {
            final boolean hasSpecificHost = !TextUtils.isEmpty(data.hostName)
                && !"未连接电脑".equals(data.hostName);
            subtitleText = hasSpecificHost
                ? (data.hostName + " 当前未连接，点击下方重连或在首页选择配对")
                : "请使用 USB 数据线直连，或在首页通过局域网配对电脑";
        } else {
            final String ch = isUsbIp
                ? "USB 共享网络"
                : (isLan ? "局域网高速直连" : "USB 有线直连");
            subtitleText = (data.streaming && data.fps > 0)
                ? (ch + " · " + data.fps + " FPS 流畅运行")
                : (ch + " · 正在同步画面参数");
        }
        UiModels.setTextIfChanged(heroSubtitle, subtitleText);

        // Card 1: 连接方式
        UiModels.setTextIfChanged(
            cardValues[0],
            isUsbIp ? "USB 共享网络" : ThemeTokens.consumerTransportLabel(activeTransport));

        // Card 2: 画面流畅度
        final String fpsText = (effectiveConnected && data.streaming && data.fps > 0)
            ? (data.fps + " FPS")
            : "--";
        UiModels.setTextIfChanged(cardValues[1], fpsText);

        // Card 3: 操作延迟
        final String rttText = (effectiveConnected && data.rttMs >= 0.0)
            ? String.format(Locale.US, "%.1f ms", data.rttMs)
            : "--";
        UiModels.setTextIfChanged(cardValues[2], rttText);

        // Card 4: 传输稳定度
        final String stabText;
        boolean highlightGreen = false;
        if (!effectiveConnected) {
            stabText = "--";
        } else {
            final double loss = isLan ? data.lanLossPct : 0.0;
            final int stab = Math.max(0, Math.min(100, (int) Math.round(100.0 - loss)));
            stabText = stab + "%";
            highlightGreen = stab >= 95;
        }
        UiModels.setTextIfChanged(cardValues[3], stabText);
        cardValues[3].setTextColor(highlightGreen ? palette.onlineText : palette.ink);

        UiModels.setTextIfChanged(copyBtnText, data.copied ? "已复制诊断" : "复制完整诊断信息");

        final boolean showRetry = !effectiveConnected && data.needsRetry && !isLan;
        retryBtn.setVisibility(showRetry ? View.VISIBLE : View.GONE);
        if (showRetry) {
            UiModels.setTextIfChanged(retryBtnText, data.retryLabel);
        }

        // Populate technical rows when expanded or freshly built
        if (techRowsContainer != null && (techExpanded || techRowsContainer.getChildCount() == 0)) {
            techRowsContainer.removeAllViews();
            final boolean compact = !wideLayout;
            for (int i = 0; i < data.detailRows.size(); i++) {
                final String[] kv = data.detailRows.get(i);
                final View div = UiModels.makeHairlineDivider(activity, palette.softHairline, 0.8f);
                final LinearLayout.LayoutParams dLp = (LinearLayout.LayoutParams) div.getLayoutParams();
                dLp.leftMargin = UiModels.dp(activity, 16f);
                dLp.rightMargin = UiModels.dp(activity, 16f);
                techRowsContainer.addView(div);

                final LinearLayout kvRow = new LinearLayout(activity);
                kvRow.setOrientation(LinearLayout.HORIZONTAL);
                kvRow.setGravity(Gravity.TOP);
                kvRow.setPadding(
                    UiModels.dp(activity, 16f), UiModels.dp(activity, 9f),
                    UiModels.dp(activity, 16f), UiModels.dp(activity, 9f));

                final TextView kTv = new TextView(activity);
                kTv.setText(kv[0]);
                kTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
                kTv.setTextColor(palette.inkMuted);
                final LinearLayout.LayoutParams kLp = new LinearLayout.LayoutParams(
                    UiModels.dp(activity, compact ? 84f : 104f), ViewGroup.LayoutParams.WRAP_CONTENT);
                kLp.rightMargin = UiModels.dp(activity, 12f);
                kvRow.addView(kTv, kLp);

                final TextView vTv = new TextView(activity);
                vTv.setText(kv[1]);
                vTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
                vTv.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
                vTv.setTextColor(palette.ink);
                vTv.setFontFeatureSettings("tnum");
                kvRow.addView(vTv, new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
                techRowsContainer.addView(kvRow);
            }
        }
    }
}
