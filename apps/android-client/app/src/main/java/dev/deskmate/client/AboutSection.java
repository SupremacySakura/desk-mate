package dev.deskmate.client;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Typeface;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Builds the About & Privacy panel shared by Settings ("关于") and the
 * standalone About page, mirroring HarmonyOS AboutView.ets.
 */
final class AboutSection {
    static final String APP_DISPLAY_NAME = "桌伴副屏";
    static final String CONTACT_EMAIL = "3118654731@qq.com";
    static final String PRIVACY_UPDATED_DATE = "2026-12-13";
    static final String PRIVACY_ONE_LINE_COMMITMENT =
        "画面与触控仅在本地 USB 连接中实时处理，不联网、不上传、不存储。";

    private static final String[][] PRIVACY_SECTIONS = {
        {
            "1. 我们收集的信息",
            "桌伴副屏不收集、不上传、不存储您的个人信息。应用不申请网络权限，不接入广告、统计分析或第三方 SDK。"
        },
        {
            "2. 本地处理的数据",
            "为实现有线扩展屏与键盘触控板功能，应用会通过 USB 配件连接接收电脑端传输的画面与媒体状态，并将您在手机或平板上的触控与按键输入回传给电脑端。上述数据仅在本地内存中实时处理，不写入本地存储，不通过互联网传输，不与我们或任何第三方共享。"
        },
        {
            "3. 设备与权限",
            "应用仅在用户确认系统弹窗后访问 USB 配件接口用于建立本地有线连接，并按需使用振动反馈权限。麦克风权限（RECORD_AUDIO）仅在您主动开启「平板变电脑麦克风」功能时按需动态申请，仅限应用前台活跃会话期间使用（不做后台录音），采集的音频仅通过本地 USB 直连实时传输至电脑，不存储、不联网上传。应用不申请网络、位置、通讯录、相册、摄像头等权限。"
        },
        {
            "4. 数据共享与跨境传输",
            "我们不共享、不转让、不公开披露您的数据，也不进行数据跨境传输。"
        },
        {
            "5. 未成年人保护",
            "应用不面向未成年人单独收集信息。"
        },
        {
            "6. 您的权利",
            "您可以随时断开 USB 或卸载应用以停止数据处理；如有疑问，请联系 " + CONTACT_EMAIL + "。"
        },
        {
            "7. 政策更新",
            "如本政策发生变更，我们会在应用内或发布页面同步更新。"
        }
    };

    private AboutSection() {}

    static View buildInfoPanel(Activity activity,
                               StudioDrawables.Palette palette,
                               boolean compact,
                               String versionName,
                               int versionCode,
                               String packageName) {
        final LinearLayout col = new LinearLayout(activity);
        col.setOrientation(LinearLayout.VERTICAL);

        col.addView(buildAppHeaderCard(activity, palette, versionName, versionCode, packageName),
            UiModels.bottomMarginLp(activity, 12f));
        col.addView(buildCommitmentCard(activity, palette),
            UiModels.bottomMarginLp(activity, 12f));
        col.addView(buildInfoRowsCard(activity, palette, compact, versionName, versionCode),
            UiModels.bottomMarginLp(activity, 12f));
        col.addView(DesktopDownloadCard.build(activity, palette, compact),
            UiModels.bottomMarginLp(activity, 12f));
        col.addView(buildPrivacyPolicyCard(activity, palette));
        return col;
    }

    static void buildStandalone(Activity activity,
                                StudioDrawables.Palette palette,
                                LinearLayout parent,
                                boolean compact,
                                String versionName,
                                int versionCode,
                                String packageName) {
        if (compact) {
            final LinearLayout col = new LinearLayout(activity);
            col.setOrientation(LinearLayout.VERTICAL);
            col.setPadding(
                UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
                UiModels.dp(activity, 16f), UiModels.dp(activity, 20f));
            col.addView(buildInfoPanel(activity, palette, true, versionName, versionCode, packageName));
            parent.addView(col, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            return;
        }

        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.TOP);
        row.setPadding(
            UiModels.dp(activity, 24f), UiModels.dp(activity, 18f),
            UiModels.dp(activity, 24f), UiModels.dp(activity, 24f));

        final LinearLayout left = new LinearLayout(activity);
        left.setOrientation(LinearLayout.VERTICAL);
        left.addView(buildAppHeaderCard(activity, palette, versionName, versionCode, packageName),
            UiModels.bottomMarginLp(activity, 12f));
        left.addView(buildInfoRowsCard(activity, palette, false, versionName, versionCode));
        final LinearLayout.LayoutParams leftLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 0.36f);
        leftLp.rightMargin = UiModels.dp(activity, 24f);
        row.addView(left, leftLp);

        final LinearLayout right = new LinearLayout(activity);
        right.setOrientation(LinearLayout.VERTICAL);
        right.addView(buildCommitmentCard(activity, palette),
            UiModels.bottomMarginLp(activity, 12f));
        right.addView(DesktopDownloadCard.build(activity, palette, false),
            UiModels.bottomMarginLp(activity, 12f));
        right.addView(buildPrivacyPolicyCard(activity, palette));
        row.addView(right, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 0.64f));

        parent.addView(row, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        UiModels.clampMaxWidth(activity, row, 1040);
    }

    private static View buildAppHeaderCard(Activity activity,
                                           StudioDrawables.Palette palette,
                                           String versionName,
                                           int versionCode,
                                           String packageName) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.HORIZONTAL);
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setPadding(
            UiModels.dp(activity, 14f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 14f), UiModels.dp(activity, 14f));
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        final ImageView icon = new ImageView(activity);
        icon.setImageResource(R.mipmap.ic_launcher_round);
        icon.setScaleType(ImageView.ScaleType.CENTER_CROP);
        final LinearLayout.LayoutParams iconLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 48f), UiModels.dp(activity, 48f));
        iconLp.rightMargin = UiModels.dp(activity, 14f);
        card.addView(icon, iconLp);

        final LinearLayout textCol = new LinearLayout(activity);
        textCol.setOrientation(LinearLayout.VERTICAL);

        final TextView title = new TextView(activity);
        title.setText(APP_DISPLAY_NAME);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.ink);
        textCol.addView(title, UiModels.bottomMarginLp(activity, 3f));

        final TextView ver = new TextView(activity);
        ver.setText("版本 v" + versionName + " (" + versionCode + ")");
        ver.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        ver.setTextColor(palette.inkSecondary);
        ver.setFontFeatureSettings("tnum");
        textCol.addView(ver, UiModels.bottomMarginLp(activity, 2f));

        final TextView pkg = new TextView(activity);
        pkg.setText(packageName);
        pkg.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        pkg.setTextColor(palette.inkMuted);
        textCol.addView(pkg);

        card.addView(textCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return card;
    }

    private static View buildCommitmentCard(Activity activity, StudioDrawables.Palette palette) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(
            UiModels.dp(activity, 14f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 14f), UiModels.dp(activity, 14f));
        card.setBackground(StudioDrawables.card(
            activity, palette.positiveSoft, Color.TRANSPARENT, 18f, 0f));

        final TextView title = new TextView(activity);
        title.setText("本地隐私承诺");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.positive);
        card.addView(title, UiModels.bottomMarginLp(activity, 6f));

        final TextView body = new TextView(activity);
        body.setText(PRIVACY_ONE_LINE_COMMITMENT);
        body.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        body.setLineSpacing(UiModels.dp(activity, 3f), 1.0f);
        body.setTextColor(palette.ink);
        card.addView(body);
        return card;
    }

    private static View buildInfoRowsCard(Activity activity,
                                          StudioDrawables.Palette palette,
                                          boolean compact,
                                          String versionName,
                                          int versionCode) {
        final String[][] rows = {
            { "当前版本", "v" + versionName + " (" + versionCode + ")" },
            { "联系邮箱", CONTACT_EMAIL },
            { "联网与权限", "无网络权限 · 仅使用本地 USB 配件接口" }
        };
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        for (int i = 0; i < rows.length; i++) {
            if (i > 0) {
                final View div = UiModels.makeHairlineDivider(activity, palette.softHairline, 0.8f);
                final LinearLayout.LayoutParams lp = (LinearLayout.LayoutParams) div.getLayoutParams();
                lp.leftMargin = UiModels.dp(activity, 14f);
                lp.rightMargin = UiModels.dp(activity, 14f);
                card.addView(div);
            }
            final LinearLayout row = new LinearLayout(activity);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setPadding(
                UiModels.dp(activity, 14f), UiModels.dp(activity, 10f),
                UiModels.dp(activity, 14f), UiModels.dp(activity, 10f));

            final TextView lbl = new TextView(activity);
            lbl.setText(rows[i][0]);
            lbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12f : 12.5f);
            lbl.setTextColor(palette.inkMuted);
            row.addView(lbl, new LinearLayout.LayoutParams(
                UiModels.dp(activity, compact ? 74f : 84f), ViewGroup.LayoutParams.WRAP_CONTENT));

            final TextView val = new TextView(activity);
            val.setText(rows[i][1]);
            val.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12f : 12.5f);
            val.setTypeface(Typeface.DEFAULT_BOLD);
            val.setTextColor(palette.ink);
            val.setFontFeatureSettings("tnum");
            row.addView(val, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            card.addView(row);
        }
        return card;
    }

    private static View buildPrivacyPolicyCard(Activity activity, StudioDrawables.Palette palette) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f));
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        final LinearLayout hdr = new LinearLayout(activity);
        hdr.setOrientation(LinearLayout.HORIZONTAL);
        hdr.setGravity(Gravity.CENTER_VERTICAL);
        final TextView hdrTitle = new TextView(activity);
        hdrTitle.setText("隐私政策全文");
        hdrTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        hdrTitle.setTypeface(Typeface.DEFAULT_BOLD);
        hdrTitle.setTextColor(palette.ink);
        hdr.addView(hdrTitle, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView hdrDate = new TextView(activity);
        hdrDate.setText("更新：" + PRIVACY_UPDATED_DATE);
        hdrDate.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        hdrDate.setTextColor(palette.inkMuted);
        hdr.addView(hdrDate);
        card.addView(hdr, UiModels.bottomMarginLp(activity, 10f));

        card.addView(UiModels.makeHairlineDivider(activity, palette.softHairline, 0.8f),
            UiModels.bottomMarginLp(activity, 10f));

        for (int i = 0; i < PRIVACY_SECTIONS.length; i++) {
            if (i > 0) {
                card.addView(UiModels.makeHairlineDivider(activity, palette.softHairline, 0.8f),
                    UiModels.bottomMarginLp(activity, 8f));
            }
            final TextView secTitle = new TextView(activity);
            secTitle.setText(PRIVACY_SECTIONS[i][0]);
            secTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            secTitle.setTypeface(Typeface.DEFAULT_BOLD);
            secTitle.setTextColor(palette.ink);
            card.addView(secTitle, UiModels.bottomMarginLp(activity, 4f));

            final TextView secBody = new TextView(activity);
            secBody.setText(PRIVACY_SECTIONS[i][1]);
            secBody.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            secBody.setLineSpacing(UiModels.dp(activity, 3f), 1.0f);
            secBody.setTextColor(palette.inkSecondary);
            card.addView(secBody, UiModels.bottomMarginLp(activity,
                i + 1 < PRIVACY_SECTIONS.length ? 8f : 0f));
        }
        return card;
    }
}
