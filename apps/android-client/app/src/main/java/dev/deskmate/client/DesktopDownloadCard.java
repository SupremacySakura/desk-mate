package dev.deskmate.client;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.text.Layout;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

/**
 * Compact card displaying the official desktop host download URLs for macOS and
 * Windows with permission-free local clipboard copy and zero external link jumps.
 * Mirrors HarmonyOS DesktopDownloadCard.ets.
 */
final class DesktopDownloadCard {
    static final String TITLE = "电脑端下载";
    static final String BADGE = "macOS / Windows";
    static final String ENTRY_PROMPT = "电脑还没安装？";
    static final String OFFICIAL_DOWNLOAD_URL = "https://supremacysakura.github.io/desk-mate/";
    static final String RELEASES_DOWNLOAD_URL =
        "https://github.com/SupremacySakura/desk-mate/releases";
    static final String COPY_ACTION_TEXT = "复制下载链接";
    static final String GUIDE_NOTE =
        "需在 macOS / Windows 电脑安装「桌伴副屏」桌面端，用 USB 线连接后即可使用；请在电脑浏览器输入或复制上述地址下载。";
    static final String OFFLINE_INSTALL_GUIDE =
        "离线环境可使用已提前下载的桌面端安装包完成安装，再用 USB 数据线直连，无需联网即可使用。";
    static final String DOWNLOAD_QR_BADGE = "下载码 · macOS / Windows";
    static final String DOWNLOAD_QR_HINT = "用系统相机打开下载页";
    static final String PAIRING_QR_BADGE = "配对码 · 本地直连";
    static final String PAIRING_QR_HINT = "用桌伴扫码连接这台电脑";
    static final String SCAN_FALLBACK_DENIED =
        "未授予相机权限，已停止重复请求。请改用 6 位配对码或手动输入电脑 IP 连接。";
    static final String SCAN_FALLBACK_CANCELLED =
        "已取消扫码，请改用 6 位配对码或手动输入电脑 IP 连接。";
    static final String SCAN_FALLBACK_UNAVAILABLE =
        "当前设备无法启动扫码，请改用 6 位配对码或手动输入电脑 IP 连接。";
    static final String COPY_TOAST = "已复制，请在电脑浏览器中打开";
    static final String COPY_FAILED_TOAST = "复制失败，请手动输入网址";

    static final String[][] DOWNLOAD_URLS = {
        { "website", "官网与下载指引", OFFICIAL_DOWNLOAD_URL },
        { "releases", "GitHub Releases", RELEASES_DOWNLOAD_URL }
    };

    enum QrPurpose {
        DOWNLOAD,
        PAIRING
    }

    enum ScanFallbackReason {
        PERMISSION_DENIED,
        CANCELLED,
        UNAVAILABLE
    }

    static final class ScanFallbackGuidance {
        final ScanFallbackReason reason;
        final String message;
        final boolean suggestPinPairing;
        final boolean suggestManualIp;
        final boolean retryPermissionAutomatically;

        ScanFallbackGuidance(
                ScanFallbackReason reason,
                String message,
                boolean suggestPinPairing,
                boolean suggestManualIp,
                boolean retryPermissionAutomatically) {
            this.reason = reason;
            this.message = message;
            this.suggestPinPairing = suggestPinPairing;
            this.suggestManualIp = suggestManualIp;
            this.retryPermissionAutomatically = retryPermissionAutomatically;
        }
    }

    private DesktopDownloadCard() {}

    static boolean isOfficialDownloadUrl(String url) {
        if (url == null) {
            return false;
        }
        final String trimmed = url.trim();
        return OFFICIAL_DOWNLOAD_URL.equals(trimmed) || RELEASES_DOWNLOAD_URL.equals(trimmed);
    }

    static String qrPurposeHint(QrPurpose purpose) {
        return purpose == QrPurpose.DOWNLOAD ? DOWNLOAD_QR_HINT : PAIRING_QR_HINT;
    }

    static String qrPurposeBadge(QrPurpose purpose) {
        return purpose == QrPurpose.DOWNLOAD ? DOWNLOAD_QR_BADGE : PAIRING_QR_BADGE;
    }

    static ScanFallbackGuidance scanFallbackGuidance(ScanFallbackReason reason) {
        if (reason == ScanFallbackReason.PERMISSION_DENIED) {
            return new ScanFallbackGuidance(reason, SCAN_FALLBACK_DENIED, true, true, false);
        }
        if (reason == ScanFallbackReason.CANCELLED) {
            return new ScanFallbackGuidance(reason, SCAN_FALLBACK_CANCELLED, true, true, false);
        }
        return new ScanFallbackGuidance(reason, SCAN_FALLBACK_UNAVAILABLE, true, true, false);
    }

    static String installGuideSummary(boolean offline) {
        return ENTRY_PROMPT + " " + (offline ? OFFLINE_INSTALL_GUIDE : GUIDE_NOTE);
    }

    static View build(Activity activity, StudioDrawables.Palette palette, boolean compact) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        final int pad = UiModels.dp(activity, compact ? 14f : 16f);
        card.setPadding(pad, pad, pad, pad);
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        final LinearLayout headerRow = new LinearLayout(activity);
        headerRow.setOrientation(LinearLayout.HORIZONTAL);
        headerRow.setGravity(Gravity.CENTER_VERTICAL);

        final int iconBoxSize = UiModels.dp(activity, 32f);
        final FrameLayout iconBox = new FrameLayout(activity);
        iconBox.setBackground(StudioDrawables.card(
            activity, palette.accentSoft, Color.TRANSPARENT, 9f, 0f));
        final ImageView icon = UiIcons.decorativeImage(
            activity, R.drawable.ic_quiet_display, palette.accent, 17f);
        final int gPx = UiModels.dp(activity, 17f);
        iconBox.addView(icon, new FrameLayout.LayoutParams(gPx, gPx, Gravity.CENTER));
        final LinearLayout.LayoutParams boxLp = new LinearLayout.LayoutParams(iconBoxSize, iconBoxSize);
        boxLp.rightMargin = UiModels.dp(activity, 10f);
        headerRow.addView(iconBox, boxLp);

        final TextView titleTv = new TextView(activity);
        titleTv.setText(TITLE);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 14f : 14.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(palette.ink);
        headerRow.addView(titleTv, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView badgeTv = new TextView(activity);
        badgeTv.setText(BADGE);
        badgeTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        badgeTv.setTypeface(Typeface.DEFAULT_BOLD);
        badgeTv.setTextColor(palette.accent);
        badgeTv.setPadding(
            UiModels.dp(activity, 8f), UiModels.dp(activity, 3f),
            UiModels.dp(activity, 8f), UiModels.dp(activity, 3f));
        badgeTv.setBackground(StudioDrawables.pill(
            activity, palette.accentSoft, Color.TRANSPARENT, 0f));
        headerRow.addView(badgeTv);
        card.addView(headerRow, UiModels.bottomMarginLp(activity, 10f));

        final CopyStateController copyState = new CopyStateController();
        for (int i = 0; i < DOWNLOAD_URLS.length; i++) {
            final String id = DOWNLOAD_URLS[i][0];
            final String label = DOWNLOAD_URLS[i][1];
            final String url = DOWNLOAD_URLS[i][2];
            card.addView(
                buildUrlTile(activity, palette, compact, id, label, url, copyState),
                UiModels.bottomMarginLp(activity, i + 1 < DOWNLOAD_URLS.length ? 8f : 10f));
        }

        final TextView noteTv = new TextView(activity);
        noteTv.setText(GUIDE_NOTE);
        noteTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        noteTv.setLineSpacing(UiModels.dp(activity, 2.5f), 1.0f);
        noteTv.setTextColor(palette.inkSecondary);
        card.addView(noteTv, UiModels.bottomMarginLp(activity, 6f));

        final TextView offlineNoteTv = new TextView(activity);
        offlineNoteTv.setText(OFFLINE_INSTALL_GUIDE);
        offlineNoteTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        offlineNoteTv.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        offlineNoteTv.setTextColor(palette.inkSecondary);
        card.addView(offlineNoteTv);
        return card;
    }

    private static View buildUrlTile(Activity activity,
                                     StudioDrawables.Palette palette,
                                     boolean compact,
                                     String id,
                                     String label,
                                     String url,
                                     CopyStateController copyState) {
        final LinearLayout tile = new LinearLayout(activity);
        tile.setOrientation(LinearLayout.HORIZONTAL);
        tile.setGravity(Gravity.CENTER_VERTICAL);
        tile.setPadding(
            UiModels.dp(activity, 12f), UiModels.dp(activity, 10f),
            UiModels.dp(activity, 10f), UiModels.dp(activity, 10f));
        tile.setBackground(StudioDrawables.card(
            activity, palette.subtle, Color.TRANSPARENT, 12f, 0f));

        final LinearLayout textCol = new LinearLayout(activity);
        textCol.setOrientation(LinearLayout.VERTICAL);

        final TextView labelTv = new TextView(activity);
        labelTv.setText(label);
        labelTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        labelTv.setTypeface(Typeface.DEFAULT_BOLD);
        labelTv.setTextColor(palette.inkSecondary);
        textCol.addView(labelTv, UiModels.bottomMarginLp(activity, 3f));

        final TextView urlTv = new TextView(activity);
        urlTv.setAutoLinkMask(0);
        urlTv.setLinksClickable(false);
        urlTv.setBreakStrategy(Layout.BREAK_STRATEGY_SIMPLE);
        urlTv.setText(url);
        urlTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12f : 12.5f);
        urlTv.setLineSpacing(UiModels.dp(activity, 2.5f), 1.0f);
        urlTv.setTextColor(palette.ink);
        textCol.addView(urlTv);

        final LinearLayout.LayoutParams textLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        textLp.rightMargin = UiModels.dp(activity, 10f);
        tile.addView(textCol, textLp);

        final LinearLayout copyBtn = new LinearLayout(activity);
        copyBtn.setOrientation(LinearLayout.HORIZONTAL);
        copyBtn.setGravity(Gravity.CENTER_VERTICAL);
        copyBtn.setClickable(true);
        copyBtn.setFocusable(true);
        copyBtn.setContentDescription("复制" + label);
        copyBtn.setPadding(
            UiModels.dp(activity, 10f), 0,
            UiModels.dp(activity, 10f), 0);
        copyBtn.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 10f, 0.8f));

        final ImageView copyIcon = UiIcons.decorativeImage(
            activity, R.drawable.ic_quiet_copy, palette.accent, 13.5f);
        final int iconPx = UiModels.dp(activity, 13.5f);
        final LinearLayout.LayoutParams iconLp = new LinearLayout.LayoutParams(iconPx, iconPx);
        iconLp.rightMargin = UiModels.dp(activity, 4f);
        copyBtn.addView(copyIcon, iconLp);

        final TextView copyText = new TextView(activity);
        copyText.setText("复制");
        copyText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        copyText.setTypeface(Typeface.DEFAULT_BOLD);
        copyText.setTextColor(palette.accent);
        copyBtn.addView(copyText);

        copyBtn.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 32f)));
        UiModels.attachPressScale(copyBtn);

        copyState.register(id, copyBtn, copyIcon, copyText, palette);
        copyBtn.setOnClickListener(v -> {
            if (copyToClipboard(activity, label, url)) {
                copyState.markCopied(activity, id);
                Toast.makeText(activity, COPY_TOAST, Toast.LENGTH_SHORT).show();
            } else {
                Toast.makeText(activity, COPY_FAILED_TOAST, Toast.LENGTH_SHORT).show();
            }
        });
        tile.addView(copyBtn);
        return tile;
    }

    private static boolean copyToClipboard(Context context, String label, String url) {
        try {
            final ClipboardManager clipboard =
                (ClipboardManager) context.getSystemService(Context.CLIPBOARD_SERVICE);
            if (clipboard == null) {
                return false;
            }
            clipboard.setPrimaryClip(ClipData.newPlainText(label, url));
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }

    private static final class CopyStateController {
        private final java.util.ArrayList<ButtonSlot> slots = new java.util.ArrayList<>();
        private Runnable activeResetTask;
        private View activeHostView;

        void register(String id, LinearLayout btn, ImageView icon, TextView text,
                      StudioDrawables.Palette palette) {
            final ButtonSlot slot = new ButtonSlot(id, btn, icon, text, palette);
            slots.add(slot);
            btn.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener() {
                @Override
                public void onViewAttachedToWindow(View v) {}

                @Override
                public void onViewDetachedFromWindow(View v) {
                    if (activeHostView == v && activeResetTask != null) {
                        v.removeCallbacks(activeResetTask);
                        activeResetTask = null;
                        activeHostView = null;
                    }
                }
            });
        }

        void markCopied(Context context, String copiedId) {
            if (activeHostView != null && activeResetTask != null) {
                activeHostView.removeCallbacks(activeResetTask);
                activeResetTask = null;
                activeHostView = null;
            }
            LinearLayout copiedBtn = null;
            for (int i = 0; i < slots.size(); i++) {
                final ButtonSlot slot = slots.get(i);
                final boolean copied = slot.id.equals(copiedId);
                slot.applyState(context, copied);
                if (copied) {
                    copiedBtn = slot.btn;
                }
            }
            if (copiedBtn != null) {
                final LinearLayout targetBtn = copiedBtn;
                activeHostView = targetBtn;
                activeResetTask = () -> {
                    activeResetTask = null;
                    activeHostView = null;
                    for (int i = 0; i < slots.size(); i++) {
                        slots.get(i).applyState(context, false);
                    }
                };
                targetBtn.postDelayed(activeResetTask, 1600L);
            }
        }

        private static final class ButtonSlot {
            final String id;
            final LinearLayout btn;
            final ImageView icon;
            final TextView text;
            final StudioDrawables.Palette palette;

            ButtonSlot(String id, LinearLayout btn, ImageView icon, TextView text,
                       StudioDrawables.Palette palette) {
                this.id = id;
                this.btn = btn;
                this.icon = icon;
                this.text = text;
                this.palette = palette;
            }

            void applyState(Context context, boolean copied) {
                btn.setBackground(StudioDrawables.card(
                    context,
                    copied ? palette.positiveSoft : palette.surface,
                    copied ? palette.positiveBorder : palette.hairline,
                    10f,
                    0.8f));
                icon.setImageResource(copied ? R.drawable.ic_quiet_check : R.drawable.ic_quiet_copy);
                UiIcons.tint(icon, copied ? palette.positive : palette.accent);
                text.setText(copied ? "已复制" : "复制");
                text.setTextColor(copied ? palette.positive : palette.accent);
            }
        }
    }
}
