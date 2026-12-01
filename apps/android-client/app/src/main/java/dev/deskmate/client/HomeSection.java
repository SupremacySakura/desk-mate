package dev.deskmate.client;

import android.app.Activity;
import android.graphics.Typeface;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.Locale;

/**
 * Builds and updates the Home page (compact phone and wide tablet layouts).
 */
final class HomeSection {
    interface Callbacks {
        void onRetryUsb();
        void onReconnect();
        void onEnterDisplay();
        void onOpenSettings();
        void onOpenDiagnostics();
    }

    private WiredLinkSchematicView schematicView;
    private TextView statusTitleView;
    private TextView statusDetailView;
    private TextView liveSpecValueView;
    private TextView livePerfValueView;

    void clear() {
        schematicView = null;
        statusTitleView = null;
        statusDetailView = null;
        liveSpecValueView = null;
        livePerfValueView = null;
    }

    WiredLinkSchematicView getSchematicView() {
        return schematicView;
    }

    void build(Activity activity,
               StudioDrawables.Palette palette,
               LinearLayout parent,
               boolean compactLayout,
               boolean isPhone,
               AccessoryLink.State linkState,
               boolean frameReady,
               boolean disconnected,
               Callbacks callbacks) {
        clear();
        schematicView = new WiredLinkSchematicView(activity);
        if (compactLayout) {
            final LinearLayout col = new LinearLayout(activity);
            col.setOrientation(LinearLayout.VERTICAL);
            col.setPadding(
                UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
                UiModels.dp(activity, 16f), UiModels.dp(activity, 20f));
            col.addView(schematicView, UiModels.bottomMarginLp(activity, 14f));
            col.addView(buildStatusHeaderBlock(activity, palette, true),
                UiModels.bottomMarginLp(activity, 14f));

            if (linkState == AccessoryLink.State.ERROR) {
                col.addView(UiModels.makePrimaryButton(activity, palette, "重试 USB 连接", true,
                    callbacks::onRetryUsb), UiModels.bottomMarginLp(activity, 14f));
            } else if (disconnected) {
                col.addView(UiModels.makePrimaryButton(activity, palette, "重新连接", true,
                    callbacks::onReconnect), UiModels.bottomMarginLp(activity, 14f));
            } else if (frameReady) {
                col.addView(UiModels.makePrimaryButton(activity, palette,
                    isPhone ? "进入横屏扩展桌面" : "进入扩展桌面",
                    true, callbacks::onEnterDisplay), UiModels.bottomMarginLp(activity, 14f));
            }

            if (linkState == AccessoryLink.State.SEARCHING ||
                linkState == AccessoryLink.State.AUTHORIZING) {
                col.addView(buildConnectionGuideCard(activity, palette, isPhone));
            } else if (linkState == AccessoryLink.State.CONNECTED && !disconnected) {
                col.addView(buildLiveSpecCard(activity, palette, frameReady));
            }

            parent.addView(col, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            return;
        }

        final LinearLayout wrapper = new LinearLayout(activity);
        wrapper.setOrientation(LinearLayout.HORIZONTAL);
        wrapper.setGravity(Gravity.CENTER_VERTICAL);
        wrapper.setPadding(
            UiModels.dp(activity, 28f), UiModels.dp(activity, 20f),
            UiModels.dp(activity, 28f), UiModels.dp(activity, 20f));

        final LinearLayout leftCol = new LinearLayout(activity);
        leftCol.setOrientation(LinearLayout.VERTICAL);
        leftCol.addView(schematicView);
        final LinearLayout.LayoutParams leftLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 0.44f);
        leftLp.rightMargin = UiModels.dp(activity, 24f);
        wrapper.addView(leftCol, leftLp);

        final LinearLayout rightCol = new LinearLayout(activity);
        rightCol.setOrientation(LinearLayout.VERTICAL);
        rightCol.addView(buildStatusHeaderBlock(activity, palette, false),
            UiModels.bottomMarginLp(activity, 14f));

        if (linkState == AccessoryLink.State.SEARCHING ||
            linkState == AccessoryLink.State.AUTHORIZING) {
            rightCol.addView(buildConnectionGuideCard(activity, palette, isPhone),
                UiModels.bottomMarginLp(activity, 14f));
        } else if (linkState == AccessoryLink.State.CONNECTED && !disconnected) {
            rightCol.addView(buildLiveSpecCard(activity, palette, frameReady),
                UiModels.bottomMarginLp(activity, 14f));
        }

        if (linkState == AccessoryLink.State.ERROR) {
            rightCol.addView(UiModels.makePrimaryButton(activity, palette, "重试 USB 连接", false,
                callbacks::onRetryUsb), UiModels.bottomMarginLp(activity, 14f));
        } else if (disconnected) {
            rightCol.addView(UiModels.makePrimaryButton(activity, palette, "重新连接", false,
                callbacks::onReconnect), UiModels.bottomMarginLp(activity, 14f));
        } else if (frameReady) {
            rightCol.addView(UiModels.makePrimaryButton(activity, palette, "进入扩展桌面", false,
                callbacks::onEnterDisplay), UiModels.bottomMarginLp(activity, 14f));
        }

        final LinearLayout quickRow = new LinearLayout(activity);
        quickRow.setOrientation(LinearLayout.HORIZONTAL);
        quickRow.addView(UiModels.makeSmallActionButton(activity, palette, "编码与浮窗设置", false,
            callbacks::onOpenSettings), UiModels.rightMarginLp(activity, 10f));
        quickRow.addView(UiModels.makeSmallActionButton(activity, palette, "查看连接诊断", true,
            callbacks::onOpenDiagnostics));
        rightCol.addView(quickRow);

        wrapper.addView(rightCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 0.56f));

        parent.addView(wrapper, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        UiModels.clampMaxWidth(activity, wrapper, 1000);
    }

    void updateLiveValues(String statusTitle,
                          String statusDetail,
                          String activeCodec,
                          String activeResolution,
                          String preferredCodec,
                          int fps,
                          double bitrateMbps) {
        UiModels.setTextIfChanged(statusTitleView, statusTitle);
        UiModels.setTextIfChanged(statusDetailView, statusDetail);
        if (liveSpecValueView != null) {
            final String codecText = !activeCodec.isEmpty()
                ? activeCodec
                : UiModels.codecDisplayName(preferredCodec);
            final String resText = !activeResolution.isEmpty() ? activeResolution : "协商中";
            UiModels.setTextIfChanged(liveSpecValueView, codecText + " · " + resText);
        }
        if (livePerfValueView != null) {
            UiModels.setTextIfChanged(livePerfValueView,
                fps + " FPS · " + String.format(Locale.US, "%.1f", bitrateMbps) + " Mbps · 触控就绪");
        }
    }

    private View buildStatusHeaderBlock(Activity activity, StudioDrawables.Palette palette, boolean compact) {
        final LinearLayout col = new LinearLayout(activity);
        col.setOrientation(LinearLayout.VERTICAL);

        statusTitleView = new TextView(activity);
        statusTitleView.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 20f : 24f);
        statusTitleView.setTypeface(Typeface.DEFAULT_BOLD);
        statusTitleView.setLetterSpacing(-0.02f);
        statusTitleView.setTextColor(palette.ink);
        col.addView(statusTitleView, UiModels.bottomMarginLp(activity, 6f));

        statusDetailView = new TextView(activity);
        statusDetailView.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 13f : 13.5f);
        statusDetailView.setLineSpacing(UiModels.dp(activity, 3f), 1.0f);
        statusDetailView.setTextColor(palette.inkSecondary);
        col.addView(statusDetailView);

        return col;
    }

    private View buildConnectionGuideCard(Activity activity, StudioDrawables.Palette palette, boolean isPhone) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        card.addView(makeStepRow(activity, palette, "1", "确保电脑端的 DeskMate 已启动运行"));
        card.addView(UiModels.makeHairlineDivider(activity, palette.softHairline, 0.8f));
        card.addView(makeStepRow(activity, palette, "2",
            "使用高速 USB-C 数据线连接电脑与" + (isPhone ? "手机" : "平板")));
        card.addView(UiModels.makeHairlineDivider(activity, palette.softHairline, 0.8f));
        card.addView(makeStepRow(activity, palette, "3", "系统弹出访问确认时点击允许 USB 配件连接"));
        return card;
    }

    private View makeStepRow(Activity activity, StudioDrawables.Palette palette, String num, String text) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(
            UiModels.dp(activity, 14f), UiModels.dp(activity, 10f),
            UiModels.dp(activity, 14f), UiModels.dp(activity, 10f));

        final TextView numView = new TextView(activity);
        numView.setText(num);
        numView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        numView.setTypeface(Typeface.DEFAULT_BOLD);
        numView.setTextColor(palette.accent);
        row.addView(numView, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 22f), ViewGroup.LayoutParams.WRAP_CONTENT));

        final TextView textView = new TextView(activity);
        textView.setText(text);
        textView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        textView.setTextColor(palette.inkSecondary);
        row.addView(textView, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return row;
    }

    private View buildLiveSpecCard(Activity activity, StudioDrawables.Palette palette, boolean frameReady) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        final LinearLayout specRow = new LinearLayout(activity);
        specRow.setOrientation(LinearLayout.HORIZONTAL);
        specRow.setGravity(Gravity.CENTER_VERTICAL);
        specRow.setPadding(
            UiModels.dp(activity, 14f), UiModels.dp(activity, 11f),
            UiModels.dp(activity, 14f), UiModels.dp(activity, 11f));

        final TextView specLabel = new TextView(activity);
        specLabel.setText("显示规格");
        specLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        specLabel.setTextColor(palette.inkMuted);
        specRow.addView(specLabel, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 68f), ViewGroup.LayoutParams.WRAP_CONTENT));

        liveSpecValueView = new TextView(activity);
        liveSpecValueView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        liveSpecValueView.setTypeface(Typeface.DEFAULT_BOLD);
        liveSpecValueView.setTextColor(palette.ink);
        specRow.addView(liveSpecValueView, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        card.addView(specRow);

        if (frameReady) {
            card.addView(UiModels.makeHairlineDivider(activity, palette.softHairline, 0.8f));

            final LinearLayout perfRow = new LinearLayout(activity);
            perfRow.setOrientation(LinearLayout.HORIZONTAL);
            perfRow.setGravity(Gravity.CENTER_VERTICAL);
            perfRow.setPadding(
                UiModels.dp(activity, 14f), UiModels.dp(activity, 11f),
                UiModels.dp(activity, 14f), UiModels.dp(activity, 11f));

            final TextView perfLabel = new TextView(activity);
            perfLabel.setText("实时性能");
            perfLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            perfLabel.setTextColor(palette.accent);
            perfRow.addView(perfLabel, new LinearLayout.LayoutParams(
                UiModels.dp(activity, 68f), ViewGroup.LayoutParams.WRAP_CONTENT));

            livePerfValueView = new TextView(activity);
            livePerfValueView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
            livePerfValueView.setTypeface(Typeface.DEFAULT_BOLD);
            livePerfValueView.setTextColor(palette.ink);
            perfRow.addView(livePerfValueView, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            card.addView(perfRow);
        }
        return card;
    }
}
