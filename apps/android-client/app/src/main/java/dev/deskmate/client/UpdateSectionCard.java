package dev.deskmate.client;

import android.app.Activity;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ClipDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.LayerDrawable;
import android.text.InputType;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

/**
 * Quiet Squircle in-app update controls embedded in Settings -> 关于.
 * Supports live in-place progress updates without rebuilding the scroll tree.
 */
final class UpdateSectionCard {
    interface Callbacks {
        void onCheckUpdate();
        void onStartUpdate();
        void onOpenInstallPermission();
        void onCancelUpdate();
        void onCopyDownloadUrl();
        void onOpenReleasesPage();
        void onToggleAutoCheck(boolean enabled);
        void onSelectMirrorPreset(String prefix);
        void onSaveCustomMirror(String prefix);
    }

    static final String TAG_STATUS_TEXT = "update_status_text";
    static final String TAG_PROGRESS_BAR = "update_progress_bar";
    static final String TAG_PROGRESS_LABEL = "update_progress_label";

    private UpdateSectionCard() {}

    static void buildIntoCard(Activity activity,
                              StudioDrawables.Palette p,
                              LinearLayout card,
                              String currentVersionName,
                              long currentVersionCode,
                              UpdatePolicy.Snapshot snap,
                              boolean autoCheckEnabled,
                              String mirrorPrefix,
                              boolean compact,
                              Callbacks cb) {
        final UpdatePolicy.Snapshot s = snap != null ? snap : UpdatePolicy.Snapshot.idle();

        // Header row: Quiet update glyph + version + status badge
        final LinearLayout header = new LinearLayout(activity);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 10f));

        final FrameLayout iconBox = new FrameLayout(activity);
        final boolean hasNew = s.hasActionableUpdate();
        iconBox.setBackground(StudioDrawables.card(
            activity, hasNew ? p.accentSoft : p.subtle, Color.TRANSPARENT, 10f, 0f));
        final ImageView icon = UiIcons.decorativeImage(
            activity, R.drawable.ic_quiet_update, hasNew ? p.accent : p.inkSecondary, 18f);
        final int iconPx = UiModels.dp(activity, 18f);
        iconBox.addView(icon, new FrameLayout.LayoutParams(iconPx, iconPx, Gravity.CENTER));
        final LinearLayout.LayoutParams boxLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 34f), UiModels.dp(activity, 34f));
        boxLp.rightMargin = UiModels.dp(activity, 10f);
        header.addView(iconBox, boxLp);

        final LinearLayout tCol = new LinearLayout(activity);
        tCol.setOrientation(LinearLayout.VERTICAL);

        final TextView titleTv = new TextView(activity);
        titleTv.setText("应用更新");
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        tCol.addView(titleTv, UiModels.bottomMarginLp(activity, 2f));

        final TextView verTv = new TextView(activity);
        verTv.setText("当前版本 v" + currentVersionName + " (" + currentVersionCode + ")");
        verTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        verTv.setTextColor(p.inkMuted);
        verTv.setFontFeatureSettings("tnum");
        tCol.addView(verTv);
        header.addView(tCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        header.addView(buildStatusBadge(activity, p, s));
        card.addView(header);

        // Status / error detail line
        final String statusLine = resolveStatusLine(s, currentVersionName);
        final TextView statusTv = new TextView(activity);
        statusTv.setTag(TAG_STATUS_TEXT);
        statusTv.setText(statusLine);
        statusTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        statusTv.setLineSpacing(UiModels.dp(activity, 2.5f), 1.0f);
        statusTv.setTextColor(s.state == UpdatePolicy.State.FAILED
            ? p.danger
            : (hasNew ? p.ink : p.inkSecondary));
        statusTv.setFontFeatureSettings("tnum");
        card.addView(statusTv, UiModels.bottomMarginLp(activity,
            s.state == UpdatePolicy.State.DOWNLOADING
                || s.state == UpdatePolicy.State.VERIFYING ? 8f : 10f));

        // Progress bar (visible during DOWNLOADING / VERIFYING)
        if (s.state == UpdatePolicy.State.DOWNLOADING
                || s.state == UpdatePolicy.State.VERIFYING) {
            final LinearLayout progWrap = new LinearLayout(activity);
            progWrap.setOrientation(LinearLayout.VERTICAL);

            final ProgressBar bar = new ProgressBar(
                activity, null, android.R.attr.progressBarStyleHorizontal);
            bar.setTag(TAG_PROGRESS_BAR);
            bar.setMax(100);
            bar.setIndeterminate(s.state == UpdatePolicy.State.VERIFYING || s.totalBytes <= 0L);
            bar.setProgress(s.progressPercent());
            styleProgressBar(activity, bar, p);
            progWrap.addView(bar, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, UiModels.dp(activity, 6f)));

            final TextView progLbl = new TextView(activity);
            progLbl.setTag(TAG_PROGRESS_LABEL);
            progLbl.setText(s.state == UpdatePolicy.State.VERIFYING
                ? "正在校验 SHA-256 与 Ed25519 数字签名…"
                : UpdatePolicy.formatProgressText(s.downloadedBytes, s.totalBytes));
            progLbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            progLbl.setTextColor(p.inkMuted);
            progLbl.setFontFeatureSettings("tnum");
            final LinearLayout.LayoutParams lblLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lblLp.topMargin = UiModels.dp(activity, 5f);
            progWrap.addView(progLbl, lblLp);

            card.addView(progWrap, UiModels.bottomMarginLp(activity, 10f));
        }

        // Release notes preview when a new version is discovered
        if (hasNew && s.manifest != null && !TextUtils.isEmpty(s.manifest.notes)) {
            final LinearLayout notesBox = new LinearLayout(activity);
            notesBox.setOrientation(LinearLayout.VERTICAL);
            notesBox.setPadding(
                UiModels.dp(activity, 12f), UiModels.dp(activity, 10f),
                UiModels.dp(activity, 12f), UiModels.dp(activity, 10f));
            notesBox.setBackground(StudioDrawables.card(
                activity, p.subtle, Color.TRANSPARENT, 12f, 0f));

            final TextView notesHdr = new TextView(activity);
            final String sizeLabel = s.manifest.size > 0L
                ? (" · " + UpdatePolicy.formatBytes(s.manifest.size)) : "";
            notesHdr.setText("新版本 v" + s.manifest.version + sizeLabel);
            notesHdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            notesHdr.setTypeface(Typeface.DEFAULT_BOLD);
            notesHdr.setTextColor(p.ink);
            notesHdr.setFontFeatureSettings("tnum");
            notesBox.addView(notesHdr, UiModels.bottomMarginLp(activity, 4f));

            final TextView notesTv = new TextView(activity);
            notesTv.setText(s.manifest.notes);
            notesTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            notesTv.setLineSpacing(UiModels.dp(activity, 2.5f), 1.0f);
            notesTv.setTextColor(p.inkSecondary);
            notesBox.addView(notesTv);

            card.addView(notesBox, UiModels.bottomMarginLp(activity, 10f));
        }

        // Action buttons row
        final LinearLayout actionRow = new LinearLayout(activity);
        actionRow.setOrientation(LinearLayout.HORIZONTAL);
        actionRow.setGravity(Gravity.CENTER_VERTICAL);

        final TextView primaryBtn = buildPrimaryButton(activity, p, s, cb);
        actionRow.addView(primaryBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 34f)));

        if (s.state == UpdatePolicy.State.CHECKING
                || s.state == UpdatePolicy.State.DOWNLOADING) {
            final LinearLayout.LayoutParams cancelLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 34f));
            cancelLp.leftMargin = UiModels.dp(activity, 8f);
            actionRow.addView(
                makeSecondaryButton(activity, p, "取消", cb::onCancelUpdate), cancelLp);
        } else if (hasNew) {
            final LinearLayout.LayoutParams recheckLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 34f));
            recheckLp.leftMargin = UiModels.dp(activity, 8f);
            actionRow.addView(
                makeSecondaryButton(activity, p, "重新检查", cb::onCheckUpdate), recheckLp);
        }
        card.addView(actionRow, UiModels.bottomMarginLp(activity, 10f));

        // Secondary fallback links (copy download link / open Releases)
        final boolean showFallback = hasNew
            || s.state == UpdatePolicy.State.FAILED
            || s.signatureMismatch;
        if (showFallback) {
            final LinearLayout linkRow = new LinearLayout(activity);
            linkRow.setOrientation(LinearLayout.HORIZONTAL);
            linkRow.setGravity(Gravity.CENTER_VERTICAL);

            final LinearLayout.LayoutParams copyLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 30f));
            copyLp.rightMargin = UiModels.dp(activity, 8f);
            linkRow.addView(
                makeLinkPill(activity, p, R.drawable.ic_quiet_copy, "复制下载链接", cb::onCopyDownloadUrl),
                copyLp);

            linkRow.addView(
                makeLinkPill(activity, p, R.drawable.ic_quiet_info, "浏览器打开 Releases", cb::onOpenReleasesPage),
                new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 30f)));

            card.addView(linkRow, UiModels.bottomMarginLp(activity, 12f));
        }

        // Auto-check toggle (default OFF)
        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addSwitchRow(
            activity, p, card,
            "启动时自动检查更新",
            "默认关闭；开启后仅在首页空闲态静默检查",
            autoCheckEnabled,
            cb::onToggleAutoCheck);

        // GitHub mirror presets + custom HTTPS prefix
        SettingsRows.addDivider(activity, p, card);
        final String activePresetId = UpdatePolicy.mirrorPresetId(mirrorPrefix);
        final String[] presetIds = new String[UpdatePolicy.MIRROR_PRESETS.length];
        final String[] presetLabels = new String[UpdatePolicy.MIRROR_PRESETS.length];
        for (int i = 0; i < UpdatePolicy.MIRROR_PRESETS.length; i++) {
            presetIds[i] = UpdatePolicy.MIRROR_PRESETS[i].id;
            presetLabels[i] = UpdatePolicy.MIRROR_PRESETS[i].label;
        }
        SettingsRows.addPillSegmentRow(
            activity, p, card,
            "GitHub 加速线路",
            "拉取更新清单与 APK 时使用，仅 HTTPS",
            presetIds, presetLabels, activePresetId,
            null, compact, true,
            id -> {
                for (int i = 0; i < UpdatePolicy.MIRROR_PRESETS.length; i++) {
                    if (UpdatePolicy.MIRROR_PRESETS[i].id.equals(id)) {
                        cb.onSelectMirrorPreset(UpdatePolicy.MIRROR_PRESETS[i].prefix);
                        return;
                    }
                }
            });

        // Custom HTTPS mirror prefix input
        final LinearLayout customMirrorWrap = new LinearLayout(activity);
        customMirrorWrap.setOrientation(LinearLayout.VERTICAL);
        customMirrorWrap.setPadding(0, 0, 0, UiModels.dp(activity, 13f));

        final LinearLayout inputRow = new LinearLayout(activity);
        inputRow.setOrientation(LinearLayout.HORIZONTAL);
        inputRow.setGravity(Gravity.CENTER_VERTICAL);

        final EditText mirrorInput = SettingsRows.makeCompactInput(
            activity, p,
            "自定义 HTTPS 加速前缀（留空为直连）",
            mirrorPrefix,
            InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        final LinearLayout.LayoutParams editLp = new LinearLayout.LayoutParams(
            0, UiModels.dp(activity, 34f), 1f);
        editLp.rightMargin = UiModels.dp(activity, 8f);
        inputRow.addView(mirrorInput, editLp);

        final TextView errTv = new TextView(activity);
        errTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        errTv.setTextColor(p.danger);
        errTv.setVisibility(View.GONE);

        final TextView saveBtn = makeSecondaryButton(activity, p, "保存", () -> {
            final String raw = mirrorInput.getText() != null
                ? mirrorInput.getText().toString().trim() : "";
            if (!UpdatePolicy.isValidMirrorPrefix(raw)) {
                errTv.setText("请输入合法的 https:// 加速前缀（不含空格或查询参数）");
                errTv.setVisibility(View.VISIBLE);
                return;
            }
            errTv.setVisibility(View.GONE);
            cb.onSaveCustomMirror(UpdatePolicy.normalizeMirrorPrefix(raw));
        });
        inputRow.addView(saveBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 34f)));

        customMirrorWrap.addView(inputRow);
        final LinearLayout.LayoutParams errLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        errLp.topMargin = UiModels.dp(activity, 4f);
        customMirrorWrap.addView(errTv, errLp);
        card.addView(customMirrorWrap);
    }

    static void updateLiveProgress(View root, UpdatePolicy.Snapshot s, String currentVersionName) {
        if (root == null || s == null) {
            return;
        }
        final View barView = root.findViewWithTag(TAG_PROGRESS_BAR);
        if (barView instanceof ProgressBar) {
            final ProgressBar bar = (ProgressBar) barView;
            final boolean indet = s.state == UpdatePolicy.State.VERIFYING || s.totalBytes <= 0L;
            if (bar.isIndeterminate() != indet) {
                bar.setIndeterminate(indet);
            }
            if (!indet) {
                bar.setProgress(s.progressPercent());
            }
        }
        final View lblView = root.findViewWithTag(TAG_PROGRESS_LABEL);
        if (lblView instanceof TextView) {
            final String text = s.state == UpdatePolicy.State.VERIFYING
                ? "正在校验 SHA-256 与 Ed25519 数字签名…"
                : UpdatePolicy.formatProgressText(s.downloadedBytes, s.totalBytes);
            UiModels.setTextIfChanged((TextView) lblView, text);
        }
        final View statusView = root.findViewWithTag(TAG_STATUS_TEXT);
        if (statusView instanceof TextView) {
            UiModels.setTextIfChanged((TextView) statusView, resolveStatusLine(s, currentVersionName));
        }
    }

    private static View buildStatusBadge(Activity activity,
                                         StudioDrawables.Palette p,
                                         UpdatePolicy.Snapshot s) {
        final String label;
        final int bg;
        final int fg;
        switch (s.state) {
            case CHECKING:
                label = "检查中";
                bg = p.subtle;
                fg = p.inkSecondary;
                break;
            case UP_TO_DATE:
                label = "已是最新";
                bg = p.positiveSoft;
                fg = p.onlineText;
                break;
            case AVAILABLE:
                label = s.manifest != null ? ("发现 v" + s.manifest.version) : "有新版本";
                bg = p.accentSoft;
                fg = p.accentDeep;
                break;
            case DOWNLOADING:
                label = "下载中";
                bg = p.accentSoft;
                fg = p.accentDeep;
                break;
            case VERIFYING:
                label = "验签中";
                bg = p.accentSoft;
                fg = p.accentDeep;
                break;
            case AWAITING_PERMISSION:
                label = "待授权";
                bg = p.warningSoft;
                fg = p.warning;
                break;
            case INSTALLING:
                label = "安装中";
                bg = p.accentSoft;
                fg = p.accentDeep;
                break;
            case FAILED:
                label = "更新异常";
                bg = p.dangerSoft;
                fg = p.danger;
                break;
            case IDLE:
            default:
                label = "Ed25519 验签";
                bg = p.positiveSoft;
                fg = p.onlineText;
                break;
        }
        final TextView badge = new TextView(activity);
        badge.setText(label);
        badge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        badge.setTypeface(Typeface.DEFAULT_BOLD);
        badge.setTextColor(fg);
        badge.setFontFeatureSettings("tnum");
        badge.setPadding(
            UiModels.dp(activity, 8f), UiModels.dp(activity, 3f),
            UiModels.dp(activity, 8f), UiModels.dp(activity, 3f));
        badge.setBackground(StudioDrawables.pill(activity, bg, Color.TRANSPARENT, 0f));
        return badge;
    }

    private static TextView buildPrimaryButton(Activity activity,
                                               StudioDrawables.Palette p,
                                               UpdatePolicy.Snapshot s,
                                               Callbacks cb) {
        final String label;
        final Runnable action;
        final boolean enabled;

        if (s.state == UpdatePolicy.State.CHECKING) {
            label = "检查中…";
            action = null;
            enabled = false;
        } else if (s.state == UpdatePolicy.State.DOWNLOADING) {
            label = "下载中…";
            action = null;
            enabled = false;
        } else if (s.state == UpdatePolicy.State.VERIFYING) {
            label = "校验中…";
            action = null;
            enabled = false;
        } else if (s.state == UpdatePolicy.State.INSTALLING) {
            label = "安装中…";
            action = null;
            enabled = false;
        } else if (s.state == UpdatePolicy.State.AWAITING_PERMISSION) {
            label = "前往授权安装";
            action = cb::onOpenInstallPermission;
            enabled = true;
        } else if (s.state == UpdatePolicy.State.AVAILABLE
                && s.manifest != null && s.manifest.hasArtifact) {
            label = "立即更新";
            action = cb::onStartUpdate;
            enabled = true;
        } else if (s.state == UpdatePolicy.State.FAILED
                && s.manifest != null && s.manifest.hasArtifact && !s.signatureMismatch) {
            label = "重试更新";
            action = cb::onStartUpdate;
            enabled = true;
        } else {
            label = "检查更新";
            action = cb::onCheckUpdate;
            enabled = true;
        }

        final TextView btn = new TextView(activity);
        btn.setText(label);
        btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        btn.setTypeface(Typeface.DEFAULT_BOLD);
        btn.setTextColor(enabled ? p.accentFg : p.inkMuted);
        btn.setGravity(Gravity.CENTER);
        btn.setSingleLine(true);
        btn.setPadding(UiModels.dp(activity, 14f), 0, UiModels.dp(activity, 14f), 0);
        btn.setBackground(enabled
            ? StudioDrawables.accentButton(activity, p)
            : StudioDrawables.card(activity, p.subtle, Color.TRANSPARENT, 10f, 0f));
        btn.setEnabled(enabled);
        if (enabled && action != null) {
            UiModels.attachPressScale(btn);
            btn.setOnClickListener(v -> action.run());
        }
        return btn;
    }

    private static TextView makeSecondaryButton(Activity activity,
                                                StudioDrawables.Palette p,
                                                String label,
                                                Runnable onTap) {
        final TextView btn = new TextView(activity);
        btn.setText(label);
        btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        btn.setTypeface(Typeface.DEFAULT_BOLD);
        btn.setTextColor(p.ink);
        btn.setGravity(Gravity.CENTER);
        btn.setSingleLine(true);
        btn.setPadding(UiModels.dp(activity, 12f), 0, UiModels.dp(activity, 12f), 0);
        btn.setBackground(StudioDrawables.card(
            activity, p.subtle, p.hairline, 10f, 0.8f));
        UiModels.attachPressScale(btn);
        btn.setOnClickListener(v -> onTap.run());
        return btn;
    }

    private static LinearLayout makeLinkPill(Activity activity,
                                             StudioDrawables.Palette p,
                                             int iconRes,
                                             String label,
                                             Runnable onTap) {
        final LinearLayout pill = new LinearLayout(activity);
        pill.setOrientation(LinearLayout.HORIZONTAL);
        pill.setGravity(Gravity.CENTER_VERTICAL);
        pill.setClickable(true);
        pill.setFocusable(true);
        pill.setPadding(UiModels.dp(activity, 10f), 0, UiModels.dp(activity, 10f), 0);
        pill.setBackground(StudioDrawables.pill(activity, p.subtle, Color.TRANSPARENT, 0f));

        final ImageView icon = UiIcons.decorativeImage(activity, iconRes, p.inkSecondary, 13f);
        final int iconPx = UiModels.dp(activity, 13f);
        final LinearLayout.LayoutParams iLp = new LinearLayout.LayoutParams(iconPx, iconPx);
        iLp.rightMargin = UiModels.dp(activity, 4f);
        pill.addView(icon, iLp);

        final TextView tv = new TextView(activity);
        tv.setText(label);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTextColor(p.inkSecondary);
        tv.setSingleLine(true);
        pill.addView(tv);

        UiModels.attachPressScale(pill);
        pill.setOnClickListener(v -> onTap.run());
        return pill;
    }

    private static String resolveStatusLine(UpdatePolicy.Snapshot s, String currentVersionName) {
        if (s.state == UpdatePolicy.State.FAILED && !s.errorMessage.isEmpty()) {
            return s.errorMessage;
        }
        if (!s.statusMessage.isEmpty()) {
            return s.statusMessage;
        }
        switch (s.state) {
            case CHECKING:
                return "正在从 GitHub Releases 拉取签名清单…";
            case UP_TO_DATE:
                return "当前已是最新版本（v" + currentVersionName + "）";
            case AVAILABLE:
                if (s.manifest != null) {
                    return s.manifest.hasArtifact
                        ? ("发现新版本 v" + s.manifest.version + "，下载后将自动校验 SHA-256 与 Ed25519 签名")
                        : ("发现新版本 v" + s.manifest.version + "（暂未附带 Android 安装包）");
                }
                return "发现可用新版本";
            case DOWNLOADING:
                return "正在下载签名安装包…";
            case VERIFYING:
                return "正在校验安装包完整性与数字签名…";
            case AWAITING_PERMISSION:
                return "安装包已校验通过，请允许安装未知应用后自动继续安装";
            case INSTALLING:
                return "正在等待系统安装器完成安装…";
            case IDLE:
            default:
                return "核心画面、触控与音频 100% 本地直连；仅主动检查或开启自动检查时访问 GitHub Releases 拉取签名更新。";
        }
    }

    private static void styleProgressBar(Activity activity,
                                         ProgressBar bar,
                                         StudioDrawables.Palette p) {
        final int radius = UiModels.dp(activity, 3f);
        final GradientDrawable bg = new GradientDrawable();
        bg.setShape(GradientDrawable.RECTANGLE);
        bg.setColor(p.subtle);
        bg.setCornerRadius(radius);

        final GradientDrawable fg = new GradientDrawable();
        fg.setShape(GradientDrawable.RECTANGLE);
        fg.setColor(p.accent);
        fg.setCornerRadius(radius);

        final LayerDrawable layers = new LayerDrawable(new Drawable[] {
            bg,
            new ClipDrawable(fg, Gravity.START, ClipDrawable.HORIZONTAL)
        });
        layers.setId(0, android.R.id.background);
        layers.setId(1, android.R.id.progress);
        bar.setProgressDrawable(layers);
        bar.setIndeterminateTintList(ColorStateList.valueOf(p.accent));
    }
}
