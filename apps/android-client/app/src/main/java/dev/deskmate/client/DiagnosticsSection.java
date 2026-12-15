package dev.deskmate.client;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Typeface;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

/**
 * Builds and updates the Diagnostics page (compact and wide layouts).
 */
final class DiagnosticsSection {
    interface Callbacks {
        void onReconnectUsb();
        void onCopySummary();
        void onBackSettings();
        void onBackHome();
    }

    private WiredLinkSchematicView schematicView;
    private LinearLayout faultBannerCard;
    private TextView faultTitleView;
    private TextView faultDetailView;
    private TextView copySummaryButtonView;
    private boolean lastFaultWarning;
    private final List<TextView> diagnosticValueViews = new ArrayList<>();

    void clear() {
        schematicView = null;
        faultBannerCard = null;
        faultTitleView = null;
        faultDetailView = null;
        copySummaryButtonView = null;
        lastFaultWarning = false;
        diagnosticValueViews.clear();
    }

    WiredLinkSchematicView getSchematicView() {
        return schematicView;
    }

    void build(Activity activity,
               StudioDrawables.Palette palette,
               LinearLayout parent,
               boolean compactLayout,
               Callbacks callbacks) {
        clear();
        if (compactLayout) {
            final LinearLayout col = new LinearLayout(activity);
            col.setOrientation(LinearLayout.VERTICAL);
            col.setPadding(
                UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
                UiModels.dp(activity, 16f), UiModels.dp(activity, 20f));
            col.addView(UiModels.makePageHeader(activity, palette, "连接与解码诊断", 19f),
                UiModels.bottomMarginLp(activity, 12f));
            col.addView(buildFaultBannerCard(activity, palette),
                UiModels.bottomMarginLp(activity, 10f));
            col.addView(buildDiagnosticsCard(activity, palette, true),
                UiModels.bottomMarginLp(activity, 12f));
            col.addView(makeReconnectUsbButton(activity, palette, UiModels.dp(activity, 42f),
                callbacks::onReconnectUsb), UiModels.bottomMarginLp(activity, 10f));
            col.addView(makeCopySummaryButton(activity, palette, UiModels.dp(activity, 42f),
                callbacks::onCopySummary));
            parent.addView(col, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            return;
        }

        final LinearLayout wrapper = new LinearLayout(activity);
        wrapper.setOrientation(LinearLayout.HORIZONTAL);
        wrapper.setGravity(Gravity.TOP);
        wrapper.setPadding(
            UiModels.dp(activity, 28f), UiModels.dp(activity, 18f),
            UiModels.dp(activity, 28f), UiModels.dp(activity, 24f));

        final LinearLayout leftCol = new LinearLayout(activity);
        leftCol.setOrientation(LinearLayout.VERTICAL);
        schematicView = new WiredLinkSchematicView(activity);
        leftCol.addView(schematicView, UiModels.bottomMarginLp(activity, 10f));
        leftCol.addView(makeReconnectUsbButton(activity, palette, UiModels.dp(activity, 38f),
            callbacks::onReconnectUsb), UiModels.bottomMarginLp(activity, 10f));
        leftCol.addView(makeCopySummaryButton(activity, palette, UiModels.dp(activity, 38f),
            callbacks::onCopySummary));
        final LinearLayout.LayoutParams leftLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 0.35f);
        leftLp.rightMargin = UiModels.dp(activity, 24f);
        wrapper.addView(leftCol, leftLp);

        final LinearLayout rightCol = new LinearLayout(activity);
        rightCol.setOrientation(LinearLayout.VERTICAL);
        rightCol.addView(UiModels.makePageHeader(activity, palette, "连接与解码诊断", 20f),
            UiModels.bottomMarginLp(activity, 12f));
        rightCol.addView(buildFaultBannerCard(activity, palette),
            UiModels.bottomMarginLp(activity, 10f));
        rightCol.addView(buildDiagnosticsCard(activity, palette, false),
            UiModels.bottomMarginLp(activity, 12f));

        final LinearLayout btnRow = new LinearLayout(activity);
        btnRow.setOrientation(LinearLayout.HORIZONTAL);
        btnRow.addView(UiModels.makeSmallActionButton(activity, palette, "返回系统设置", false,
            R.drawable.ic_quiet_back, callbacks::onBackSettings),
            UiModels.rightMarginLp(activity, 10f));
        btnRow.addView(UiModels.makeSmallActionButton(activity, palette, "返回主页", true,
            callbacks::onBackHome));
        rightCol.addView(btnRow);

        wrapper.addView(rightCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 0.65f));

        parent.addView(wrapper, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        UiModels.clampMaxWidth(activity, wrapper, 1000);
    }

    void updateValues(String[] vals) {
        if (vals != null && diagnosticValueViews.size() == vals.length) {
            for (int i = 0; i < vals.length; i++) {
                UiModels.setTextIfChanged(diagnosticValueViews.get(i), vals[i]);
            }
        }
    }

    void updateFault(Activity activity, StudioDrawables.Palette palette,
                     ConnectionDiagnostics.Attribution fault) {
        if (faultBannerCard == null || faultTitleView == null || faultDetailView == null) {
            return;
        }
        final boolean show = fault != null
            && fault.kind != ConnectionDiagnostics.FaultKind.NONE
            && !fault.title.isEmpty();
        final int targetVis = show ? View.VISIBLE : View.GONE;
        if (faultBannerCard.getVisibility() != targetVis) {
            faultBannerCard.setVisibility(targetVis);
        }
        if (!show) {
            return;
        }
        if (lastFaultWarning != fault.isWarning) {
            lastFaultWarning = fault.isWarning;
            faultBannerCard.setBackground(StudioDrawables.card(
                activity,
                fault.isWarning ? palette.warningSoft : palette.surface,
                fault.isWarning ? palette.warningBorder : palette.hairline,
                16f, 0.8f));
        }
        UiModels.setTextIfChanged(faultTitleView, fault.title);
        UiModels.setTextIfChanged(faultDetailView, fault.detail);
    }

    private View buildFaultBannerCard(Activity activity, StudioDrawables.Palette palette) {
        faultBannerCard = new LinearLayout(activity);
        faultBannerCard.setOrientation(LinearLayout.VERTICAL);
        faultBannerCard.setVisibility(View.GONE);
        faultBannerCard.setPadding(
            UiModels.dp(activity, 14f), UiModels.dp(activity, 12f),
            UiModels.dp(activity, 14f), UiModels.dp(activity, 12f));
        faultBannerCard.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 16f, 0.8f));

        faultTitleView = new TextView(activity);
        faultTitleView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        faultTitleView.setTypeface(Typeface.DEFAULT_BOLD);
        faultTitleView.setTextColor(palette.ink);
        faultBannerCard.addView(faultTitleView, UiModels.bottomMarginLp(activity, 4f));

        faultDetailView = new TextView(activity);
        faultDetailView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        faultDetailView.setLineSpacing(UiModels.dp(activity, 2.5f), 1.0f);
        faultDetailView.setTextColor(palette.inkSecondary);
        faultBannerCard.addView(faultDetailView);
        return faultBannerCard;
    }

    private View buildDiagnosticsCard(Activity activity, StudioDrawables.Palette palette, boolean compact) {
        final String[] labels = {
            "连接状态", "USB 链路", "当前主机", "会话阶段", "工作模式", "默认进入模式", "上次工作模式",
            "主机能力", "触控后端", "协商编码",
            "输出规格", "实时性能", "链路与解码延迟", "解码抖动(5s)", "帧统计",
            "触控转发", "失败原因", "错误详情"
        };
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        for (int index = 0; index < labels.length; index++) {
            if (index > 0) {
                card.addView(UiModels.makeHairlineDivider(activity, palette.softHairline, 0.8f));
            }
            final LinearLayout row = new LinearLayout(activity);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setPadding(
                UiModels.dp(activity, 14f), UiModels.dp(activity, 10f),
                UiModels.dp(activity, 14f), UiModels.dp(activity, 10f));

            final TextView lbl = new TextView(activity);
            lbl.setText(labels[index]);
            lbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12f : 12.5f);
            lbl.setTextColor(palette.inkMuted);
            row.addView(lbl, new LinearLayout.LayoutParams(
                UiModels.dp(activity, compact ? 78f : 96f), ViewGroup.LayoutParams.WRAP_CONTENT));

            final TextView val = new TextView(activity);
            val.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12f : 12.5f);
            val.setTypeface(Typeface.DEFAULT_BOLD);
            val.setTextColor(palette.ink);
            row.addView(val, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            diagnosticValueViews.add(val);
            card.addView(row);
        }
        return card;
    }

    private View makeReconnectUsbButton(Activity activity, StudioDrawables.Palette palette,
                                        int heightPx, Runnable onTap) {
        final TextView btn = new TextView(activity);
        btn.setText("重新握手 USB 连接");
        btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        btn.setTypeface(Typeface.DEFAULT_BOLD);
        btn.setTextColor(palette.accent);
        btn.setGravity(Gravity.CENTER);
        btn.setBackground(StudioDrawables.card(
            activity, palette.accentSoft, Color.TRANSPARENT, 12f, 0f));
        btn.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, heightPx));
        UiModels.attachPressScale(btn);
        btn.setOnClickListener(v -> onTap.run());
        return btn;
    }

    private View makeCopySummaryButton(Activity activity, StudioDrawables.Palette palette,
                                       int heightPx, Runnable onTap) {
        final TextView btn = new TextView(activity);
        copySummaryButtonView = btn;
        btn.setText("复制诊断摘要");
        btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        btn.setTypeface(Typeface.DEFAULT_BOLD);
        btn.setTextColor(palette.ink);
        btn.setGravity(Gravity.CENTER);
        btn.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 12f, 0.8f));
        btn.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, heightPx));
        UiModels.attachPressScale(btn);
        btn.setOnClickListener(v -> {
            onTap.run();
            if (copySummaryButtonView == btn) {
                btn.setText("已复制诊断摘要");
                btn.postDelayed(() -> {
                    if (copySummaryButtonView == btn) {
                        btn.setText("复制诊断摘要");
                    }
                }, 1800L);
            }
        });
        return btn;
    }
}
