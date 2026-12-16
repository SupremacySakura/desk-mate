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
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.List;
import java.util.Locale;

/**
 * Builds and updates the Home page mirroring HarmonyOS HomeView.ets:
 * - Active Hero Host Card + data-driven Work Mode cards when connected/disconnected/error
 * - Compact Status Banner Card with collapsible 3-step connection guide when waiting
 * - Horizontal scrollable Recent Hosts list with long-press removal
 */
final class HomeSection {
    interface Callbacks {
        void onDisconnect();
        void onRetryUsb();
        void onReconnect();
        void onSelectWorkMode(UiModels.WorkModeItem mode);
        void onSelectRecentHost(UiModels.HostDeviceItem host);
        void onRemoveRecentHost(UiModels.HostDeviceItem host);
        void onToggleGuide();
        void onSendClipboard();
        void onToggleMicMute();
        void onRefreshLanHosts();
        void onSelectLanHost(LanClientPolicy.LanHostEntry host);
        void onForgetLanHost(LanClientPolicy.LanHostEntry host);
        void onOpenLanManualDialog();
        void onOpenLanQrUriDialog();
        void onCycleLanFecMode();
    }

    private TextView heroSummaryView;
    private TextView bannerTitleView;
    private TextView bannerSubView;
    private ViewGroup guideCardContainer;
    private View guideBodyView;
    private TextView guideLabelView;
    private ImageView guideArrowView;
    private boolean guideExpanded;

    void clear() {
        heroSummaryView = null;
        bannerTitleView = null;
        bannerSubView = null;
        guideCardContainer = null;
        guideBodyView = null;
        guideLabelView = null;
        guideArrowView = null;
    }

    boolean isGuideExpanded() {
        return guideExpanded;
    }

    void toggleGuide() {
        guideExpanded = !guideExpanded;
        if (guideBodyView != null) {
            final ViewGroup animTarget = guideCardContainer != null && guideCardContainer.getParent() instanceof ViewGroup
                ? (ViewGroup) guideCardContainer.getParent()
                : guideCardContainer;
            UiModels.beginBoundsTransition(animTarget);
            guideBodyView.setVisibility(guideExpanded ? View.VISIBLE : View.GONE);
            if (guideExpanded) {
                UiModels.animatePanelEnter(guideBodyView, -6f, false);
            }
            if (guideLabelView != null) {
                guideLabelView.setText(guideExpanded ? "收起指引" : "连接指引");
            }
            UiModels.animateChevron(guideArrowView, guideExpanded, 180f);
        }
    }

    void build(Activity activity,
               StudioDrawables.Palette palette,
               LinearLayout parent,
               boolean compact,
               boolean isPhone,
               AccessoryLink.State linkState,
               boolean frameReady,
               boolean disconnected,
               boolean peerDisconnected,
               boolean userDisconnected,
               String activeHostName,
               String activeHostOs,
               String activeTransport,
               boolean hostSupportsClipboardSync,
               boolean micActive,
               boolean micMuted,
               List<UiModels.WorkModeItem> workModes,
               List<UiModels.HostDeviceItem> recentHosts,
               List<LanClientPolicy.LanHostEntry> lanHosts,
               boolean lanScanning,
               int lanFecMode,
               String lanStatusNotice,
               Callbacks callbacks) {
        clear();
        final boolean showHostCard = linkState == AccessoryLink.State.CONNECTED
            || disconnected
            || linkState == AccessoryLink.State.ERROR;

        final LinearLayout root = new LinearLayout(activity);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(
            UiModels.dp(activity, compact ? 14f : 24f),
            UiModels.dp(activity, compact ? 12f : 18f),
            UiModels.dp(activity, compact ? 14f : 24f),
            UiModels.dp(activity, compact ? 16f : 24f));

        if (showHostCard) {
            root.addView(buildHeroHostCard(
                activity, palette, compact, linkState, frameReady,
                disconnected, peerDisconnected, userDisconnected,
                activeHostName, activeHostOs, activeTransport, hostSupportsClipboardSync,
                micActive, micMuted, workModes, callbacks),
                UiModels.bottomMarginLp(activity, compact ? 16f : 20f));
        } else {
            root.addView(buildStatusBannerCard(
                activity, palette, compact, isPhone, linkState, callbacks),
                UiModels.bottomMarginLp(activity, compact ? 16f : 20f));
            root.addView(buildLanConnectCard(
                activity, palette, compact, lanHosts, lanScanning, lanFecMode,
                lanStatusNotice, callbacks),
                UiModels.bottomMarginLp(activity, compact ? 16f : 20f));
            root.addView(DesktopDownloadCard.build(activity, palette, compact),
                UiModels.bottomMarginLp(activity, compact ? 16f : 20f));
        }

        if (!recentHosts.isEmpty() || !showHostCard) {
            root.addView(buildRecentHostsSection(
                activity, palette, compact, showHostCard, recentHosts, callbacks));
        }

        parent.addView(root, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        UiModels.clampMaxWidth(activity, root, compact ? 1000 : 1040);
    }

    void updateLiveValues(boolean compact,
                          AccessoryLink.State linkState,
                          boolean frameReady,
                          boolean disconnected,
                          String statusTitle,
                          String statusDetail,
                          String activeHostOs,
                          String activeCodec,
                          String activeResolution,
                          String preferredCodec,
                          int fps,
                          double bitrateMbps) {
        if (bannerTitleView != null && statusTitle != null && !statusTitle.isEmpty()) {
            UiModels.setTextIfChanged(bannerTitleView, statusTitle);
        }
        if (bannerSubView != null && statusDetail != null && !statusDetail.isEmpty()) {
            UiModels.setTextIfChanged(bannerSubView, statusDetail);
        }
        if (heroSummaryView == null) {
            return;
        }
        final String osPrefix = compact && !"desktop".equals(activeHostOs)
            ? (UiModels.hostOsDisplayName(activeHostOs) + " · ")
            : "";
        final String summary;
        if (linkState == AccessoryLink.State.ERROR || disconnected) {
            summary = osPrefix + statusDetail;
        } else {
            final String codecLabel = !activeCodec.isEmpty()
                ? activeCodec
                : UiModels.codecDisplayName(preferredCodec);
            final String resLabel = !activeResolution.isEmpty() ? activeResolution : "协商中";
            if (frameReady) {
                summary = osPrefix + codecLabel + " · " + resLabel + " · "
                    + fps + " FPS · " + String.format(Locale.US, "%.1f", bitrateMbps)
                    + " Mbps · 音频就绪";
            } else {
                summary = osPrefix + codecLabel + " · " + resLabel + " · 正在同步首帧 · 音频待命";
            }
        }
        UiModels.setTextIfChanged(heroSummaryView, summary);
    }

    private View buildHeroHostCard(Activity activity,
                                   StudioDrawables.Palette palette,
                                   boolean compact,
                                   AccessoryLink.State linkState,
                                   boolean frameReady,
                                   boolean disconnected,
                                   boolean peerDisconnected,
                                   boolean userDisconnected,
                                   String activeHostName,
                                   String activeHostOs,
                                   String activeTransport,
                                   boolean hostSupportsClipboardSync,
                                   boolean micActive,
                                   boolean micMuted,
                                   List<UiModels.WorkModeItem> workModes,
                                   Callbacks callbacks) {
        final boolean calmDisconnect = disconnected && (peerDisconnected || userDisconnected);
        final int borderColor;
        final int iconBg;
        final int iconFg;
        final String pillText;
        final int pillDot;
        final int pillFg;
        final int pillBg;

        if (linkState == AccessoryLink.State.ERROR) {
            borderColor = palette.dangerBorder;
            iconBg = palette.dangerSoft;
            iconFg = palette.danger;
            pillText = "连接异常";
            pillDot = palette.danger;
            pillFg = palette.danger;
            pillBg = palette.dangerSoft;
        } else if (disconnected) {
            borderColor = calmDisconnect ? palette.hairline : palette.warningBorder;
            iconBg = calmDisconnect ? palette.subtle : palette.warningSoft;
            iconFg = calmDisconnect ? palette.inkSecondary : palette.warning;
            pillText = calmDisconnect ? "已断开" : "连接中断";
            pillDot = calmDisconnect ? palette.inkMuted : palette.warning;
            pillFg = calmDisconnect ? palette.inkSecondary : palette.warning;
            pillBg = calmDisconnect ? palette.subtle : palette.warningSoft;
        } else {
            borderColor = frameReady ? palette.accentBorder : palette.positiveBorder;
            iconBg = palette.accentSoft;
            iconFg = palette.accent;
            pillText = LanClientPolicy.isLanTransport(activeTransport)
                ? LanClientPolicy.formatTransportLabel(activeTransport)
                : "USB 直连";
            pillDot = palette.positive;
            pillFg = palette.positive;
            pillBg = palette.positiveSoft;
        }

        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        final int pad = UiModels.dp(activity, compact ? 18f : 26f);
        card.setPadding(pad, pad, pad, pad);
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, borderColor, compact ? 20f : 24f, 1.2f));

        // Top row: Host Icon + Title/Pills/Summary + Quick Action
        final LinearLayout headerRow = new LinearLayout(activity);
        headerRow.setOrientation(LinearLayout.HORIZONTAL);
        headerRow.setGravity(Gravity.CENTER_VERTICAL);

        final int iconBoxSize = UiModels.dp(activity, compact ? 48f : 56f);
        final FrameLayout iconBox = new FrameLayout(activity);
        iconBox.setBackground(StudioDrawables.card(
            activity, iconBg, Color.TRANSPARENT, 16f, 0f));
        final ImageView hostIcon = UiIcons.decorativeImage(
            activity, R.drawable.ic_quiet_display, iconFg, compact ? 23f : 26f);
        final int glyphPx = UiModels.dp(activity, compact ? 23f : 26f);
        iconBox.addView(hostIcon, new FrameLayout.LayoutParams(glyphPx, glyphPx, Gravity.CENTER));
        final LinearLayout.LayoutParams boxLp = new LinearLayout.LayoutParams(iconBoxSize, iconBoxSize);
        boxLp.rightMargin = UiModels.dp(activity, 14f);
        headerRow.addView(iconBox, boxLp);

        final LinearLayout infoCol = new LinearLayout(activity);
        infoCol.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout titleRow = new LinearLayout(activity);
        titleRow.setOrientation(LinearLayout.HORIZONTAL);
        titleRow.setGravity(Gravity.CENTER_VERTICAL);

        final TextView hostNameTv = new TextView(activity);
        hostNameTv.setText(activeHostName);
        hostNameTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 18f : 22f);
        hostNameTv.setTypeface(Typeface.DEFAULT_BOLD);
        hostNameTv.setLetterSpacing(-0.02f);
        hostNameTv.setTextColor(palette.ink);
        hostNameTv.setMaxLines(1);
        hostNameTv.setEllipsize(TextUtils.TruncateAt.END);
        if (compact) {
            titleRow.addView(hostNameTv, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        } else {
            final LinearLayout.LayoutParams nameLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            nameLp.rightMargin = UiModels.dp(activity, 8f);
            hostNameTv.setMaxWidth(UiModels.dp(activity, 360f));
            titleRow.addView(hostNameTv, nameLp);
            titleRow.addView(makeStatusPill(activity, pillDot, pillFg, pillBg, pillText, false),
                UiModels.rightMarginLp(activity, 8f));
            if (!"desktop".equals(activeHostOs)) {
                titleRow.addView(makeOsTagPill(activity, palette, activeHostOs, false));
            }
        }
        infoCol.addView(titleRow, UiModels.bottomMarginLp(activity, compact ? 7f : 6f));

        if (compact) {
            final LinearLayout subRow = new LinearLayout(activity);
            subRow.setOrientation(LinearLayout.HORIZONTAL);
            subRow.setGravity(Gravity.CENTER_VERTICAL);
            subRow.addView(makeStatusPill(activity, pillDot, pillFg, pillBg, pillText, true),
                UiModels.rightMarginLp(activity, 6f));
            if (!"desktop".equals(activeHostOs)) {
                subRow.addView(makeOsTagPill(activity, palette, activeHostOs, true));
            }
            subRow.addView(new View(activity), new LinearLayout.LayoutParams(0, 1, 1f));
            subRow.addView(makeHostQuickAction(activity, palette, true, linkState, disconnected, callbacks));
            infoCol.addView(subRow);
        } else {
            heroSummaryView = new TextView(activity);
            heroSummaryView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
            heroSummaryView.setLineSpacing(UiModels.dp(activity, 3f), 1.0f);
            heroSummaryView.setTextColor(palette.inkSecondary);
            heroSummaryView.setFontFeatureSettings("tnum");
            heroSummaryView.setMaxLines(2);
            heroSummaryView.setEllipsize(TextUtils.TruncateAt.END);
            infoCol.addView(heroSummaryView);
        }

        headerRow.addView(infoCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        if (!compact) {
            final View actionBtn = makeHostQuickAction(
                activity, palette, false, linkState, disconnected, callbacks);
            final LinearLayout.LayoutParams actLp = (LinearLayout.LayoutParams) actionBtn.getLayoutParams();
            actLp.leftMargin = UiModels.dp(activity, 12f);
            headerRow.addView(actionBtn, actLp);
        }

        card.addView(headerRow, UiModels.bottomMarginLp(activity, compact ? 14f : 22f));

        if (compact) {
            heroSummaryView = new TextView(activity);
            heroSummaryView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            heroSummaryView.setLineSpacing(UiModels.dp(activity, 3f), 1.0f);
            heroSummaryView.setTextColor(palette.inkSecondary);
            heroSummaryView.setFontFeatureSettings("tnum");
            heroSummaryView.setPadding(
                UiModels.dp(activity, 13f), UiModels.dp(activity, 10f),
                UiModels.dp(activity, 13f), UiModels.dp(activity, 10f));
            heroSummaryView.setBackground(StudioDrawables.card(
                activity, palette.subtle, Color.TRANSPARENT, 12f, 0f));
            card.addView(heroSummaryView, UiModels.bottomMarginLp(activity, 18f));
        }

        if (linkState == AccessoryLink.State.CONNECTED && !disconnected && micActive) {
            card.addView(buildMicIndicatorBar(activity, palette, compact, micMuted, callbacks),
                UiModels.bottomMarginLp(activity, compact ? 12f : 14f));
        }

        if (linkState == AccessoryLink.State.CONNECTED && !disconnected && hostSupportsClipboardSync) {
            card.addView(buildClipboardActionBar(activity, palette, compact, callbacks),
                UiModels.bottomMarginLp(activity, compact ? 16f : 20f));
        }

        card.addView(buildModeCardsSection(
            activity, palette, compact, linkState, frameReady, disconnected, workModes, callbacks));
        return card;
    }

    private View buildMicIndicatorBar(Activity activity,
                                      StudioDrawables.Palette palette,
                                      boolean compact,
                                      boolean micMuted,
                                      Callbacks callbacks) {
        final LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(
            UiModels.dp(activity, 13f), UiModels.dp(activity, 10f),
            UiModels.dp(activity, 13f), UiModels.dp(activity, 10f));
        bar.setBackground(StudioDrawables.card(
            activity,
            micMuted ? palette.subtle : palette.positiveSoft,
            micMuted ? palette.hairline : palette.positiveBorder,
            14f, 0.8f));

        final View dot = new View(activity);
        dot.setBackground(StudioDrawables.circleDot(
            micMuted ? palette.inkMuted : palette.positive));
        final LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 8f), UiModels.dp(activity, 8f));
        dotLp.rightMargin = UiModels.dp(activity, 10f);
        bar.addView(dot, dotLp);

        final LinearLayout textCol = new LinearLayout(activity);
        textCol.setOrientation(LinearLayout.VERTICAL);

        final TextView titleTv = new TextView(activity);
        titleTv.setText(micMuted ? "麦克风已静音" : "麦克风收音中");
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 13f : 13.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(micMuted ? palette.inkSecondary : palette.positive);
        textCol.addView(titleTv, UiModels.bottomMarginLp(activity, 2f));

        final TextView subTv = new TextView(activity);
        subTv.setText("纯 USB 实时音频上行 · 仅前台有效，切换模式不中断");
        subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        subTv.setTextColor(palette.inkMuted);
        textCol.addView(subTv);

        final LinearLayout.LayoutParams textLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        textLp.rightMargin = UiModels.dp(activity, 10f);
        bar.addView(textCol, textLp);

        final TextView muteBtn = new TextView(activity);
        muteBtn.setText(micMuted ? "取消静音" : "静音");
        muteBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 11.5f : 12.5f);
        muteBtn.setTypeface(Typeface.DEFAULT_BOLD);
        muteBtn.setTextColor(micMuted ? palette.accentFg : palette.ink);
        muteBtn.setGravity(Gravity.CENTER);
        muteBtn.setPadding(
            UiModels.dp(activity, compact ? 12f : 14f), 0,
            UiModels.dp(activity, compact ? 12f : 14f), 0);
        muteBtn.setBackground(StudioDrawables.pill(
            activity,
            micMuted ? palette.accent : palette.surface,
            micMuted ? Color.TRANSPARENT : palette.hairline,
            micMuted ? 0f : 0.8f));
        muteBtn.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, compact ? 30f : 32f)));
        UiModels.attachPressScale(muteBtn);
        muteBtn.setOnClickListener(v -> callbacks.onToggleMicMute());
        bar.addView(muteBtn);
        return bar;
    }

    private View buildClipboardActionBar(Activity activity,
                                         StudioDrawables.Palette palette,
                                         boolean compact,
                                         Callbacks callbacks) {
        final LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(
            UiModels.dp(activity, 13f), UiModels.dp(activity, 10f),
            UiModels.dp(activity, 13f), UiModels.dp(activity, 10f));
        bar.setBackground(StudioDrawables.card(
            activity, palette.subtle, Color.TRANSPARENT, 14f, 0f));

        final int iconBoxSize = UiModels.dp(activity, 32f);
        final FrameLayout iconBox = new FrameLayout(activity);
        iconBox.setBackground(StudioDrawables.card(
            activity, palette.accentSoft, Color.TRANSPARENT, 9f, 0f));
        final ImageView icon = UiIcons.decorativeImage(
            activity, R.drawable.ic_quiet_copy, palette.accent, 16f);
        final int glyphPx = UiModels.dp(activity, 16f);
        iconBox.addView(icon, new FrameLayout.LayoutParams(glyphPx, glyphPx, Gravity.CENTER));
        final LinearLayout.LayoutParams boxLp = new LinearLayout.LayoutParams(iconBoxSize, iconBoxSize);
        boxLp.rightMargin = UiModels.dp(activity, 10f);
        bar.addView(iconBox, boxLp);

        final LinearLayout textCol = new LinearLayout(activity);
        textCol.setOrientation(LinearLayout.VERTICAL);

        final TextView titleTv = new TextView(activity);
        titleTv.setText("跨端剪贴板同步");
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 13f : 13.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(palette.ink);
        textCol.addView(titleTv, UiModels.bottomMarginLp(activity, 2f));

        final TextView subTv = new TextView(activity);
        subTv.setText("纯 USB · UTF-8 纯文本，上限 64 KB");
        subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        subTv.setTextColor(palette.inkMuted);
        textCol.addView(subTv);

        final LinearLayout.LayoutParams textLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        textLp.rightMargin = UiModels.dp(activity, 10f);
        bar.addView(textCol, textLp);

        final TextView sendBtn = new TextView(activity);
        sendBtn.setText("发送剪贴板到电脑");
        sendBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 11.5f : 12.5f);
        sendBtn.setTypeface(Typeface.DEFAULT_BOLD);
        sendBtn.setTextColor(palette.accentFg);
        sendBtn.setGravity(Gravity.CENTER);
        sendBtn.setPadding(
            UiModels.dp(activity, compact ? 11f : 13f), 0,
            UiModels.dp(activity, compact ? 11f : 13f), 0);
        sendBtn.setBackground(StudioDrawables.pill(
            activity, palette.accent, Color.TRANSPARENT, 0f));
        UiIcons.setLeadingCompoundIcon(sendBtn, R.drawable.ic_quiet_copy, palette.accentFg, 14f, 5f);
        sendBtn.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, compact ? 32f : 34f)));
        UiModels.attachPressScale(sendBtn);
        sendBtn.setOnClickListener(v -> callbacks.onSendClipboard());
        bar.addView(sendBtn);

        return bar;
    }

    private View makeStatusPill(Activity activity, int dotColor, int fgColor,
                                int bgColor, String text, boolean compact) {
        final LinearLayout pill = new LinearLayout(activity);
        pill.setOrientation(LinearLayout.HORIZONTAL);
        pill.setGravity(Gravity.CENTER_VERTICAL);
        pill.setPadding(
            UiModels.dp(activity, compact ? 8f : 9f), UiModels.dp(activity, compact ? 3f : 3.5f),
            UiModels.dp(activity, compact ? 8f : 9f), UiModels.dp(activity, compact ? 3f : 3.5f));
        pill.setBackground(StudioDrawables.pill(activity, bgColor, Color.TRANSPARENT, 0f));

        final View dot = new View(activity);
        dot.setBackground(StudioDrawables.circleDot(dotColor));
        final LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 6f), UiModels.dp(activity, 6f));
        dotLp.rightMargin = UiModels.dp(activity, 5f);
        pill.addView(dot, dotLp);

        final TextView tv = new TextView(activity);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 11f : 11.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(fgColor);
        pill.addView(tv);
        return pill;
    }

    private View makeOsTagPill(Activity activity, StudioDrawables.Palette palette,
                               String os, boolean compact) {
        final TextView tv = new TextView(activity);
        tv.setText(UiModels.hostOsDisplayName(os));
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 11f : 11.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(palette.inkSecondary);
        tv.setPadding(
            UiModels.dp(activity, compact ? 8f : 9f), UiModels.dp(activity, compact ? 3f : 3.5f),
            UiModels.dp(activity, compact ? 8f : 9f), UiModels.dp(activity, compact ? 3f : 3.5f));
        tv.setBackground(StudioDrawables.pill(activity, palette.subtle, Color.TRANSPARENT, 0f));
        return tv;
    }

    private View makeHostQuickAction(Activity activity,
                                     StudioDrawables.Palette palette,
                                     boolean compact,
                                     AccessoryLink.State linkState,
                                     boolean disconnected,
                                     Callbacks callbacks) {
        final String label;
        final int fg;
        final int bg;
        final int border;
        final Runnable action;
        if (linkState == AccessoryLink.State.ERROR) {
            label = "重试连接";
            fg = palette.danger;
            bg = palette.dangerSoft;
            border = palette.dangerBorder;
            action = callbacks::onRetryUsb;
        } else if (disconnected) {
            label = "重新连接";
            fg = palette.accent;
            bg = palette.accentSoft;
            border = palette.accentBorder;
            action = callbacks::onReconnect;
        } else {
            label = "断开连接";
            fg = palette.inkSecondary;
            bg = palette.subtle;
            border = palette.hairline;
            action = callbacks::onDisconnect;
        }
        final TextView btn = new TextView(activity);
        btn.setText(label);
        btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 11.5f : 12.5f);
        btn.setTypeface(Typeface.DEFAULT_BOLD);
        btn.setTextColor(fg);
        btn.setGravity(Gravity.CENTER);
        btn.setPadding(
            UiModels.dp(activity, compact ? 11f : 14f), 0,
            UiModels.dp(activity, compact ? 11f : 14f), 0);
        btn.setBackground(StudioDrawables.card(activity, bg, border, compact ? 9f : 11f, 0.8f));
        btn.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, compact ? 30f : 36f)));
        UiModels.attachPressScale(btn);
        btn.setOnClickListener(v -> action.run());
        return btn;
    }

    private View buildModeCardsSection(Activity activity,
                                       StudioDrawables.Palette palette,
                                       boolean compact,
                                       AccessoryLink.State linkState,
                                       boolean frameReady,
                                       boolean disconnected,
                                       List<UiModels.WorkModeItem> workModes,
                                       Callbacks callbacks) {
        final LinearLayout section = new LinearLayout(activity);
        section.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout hdr = new LinearLayout(activity);
        hdr.setOrientation(LinearLayout.HORIZONTAL);
        hdr.setGravity(Gravity.CENTER_VERTICAL);
        final TextView title = new TextView(activity);
        title.setText("工作模式");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.inkMuted);
        hdr.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView hint = new TextView(activity);
        if (linkState == AccessoryLink.State.ERROR) {
            hint.setText("点击重试连接");
        } else if (disconnected) {
            hint.setText("点击恢复连接");
        } else if (frameReady) {
            hint.setText("请选择使用模式");
        } else {
            hint.setText("准备就绪后进入");
        }
        hint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        hint.setTextColor(palette.inkMuted);
        hdr.addView(hint);
        section.addView(hdr, UiModels.bottomMarginLp(activity, 12f));

        if (compact) {
            for (int i = 0; i < workModes.size(); i++) {
                section.addView(buildPhoneModeCard(activity, palette, workModes.get(i), callbacks),
                    UiModels.bottomMarginLp(activity, i + 1 < workModes.size() ? 12f : 0f));
            }
        } else {
            final int cols = workModes.size() == 4 ? 2 : 3;
            final int total = workModes.size();
            for (int start = 0; start < total; start += cols) {
                final LinearLayout row = new LinearLayout(activity);
                row.setOrientation(LinearLayout.HORIZONTAL);
                for (int c = 0; c < cols; c++) {
                    final int idx = start + c;
                    final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
                    if (c + 1 < cols) {
                        lp.rightMargin = UiModels.dp(activity, 14f);
                    }
                    if (idx < total) {
                        row.addView(
                            buildTabletModeCard(activity, palette, workModes.get(idx), callbacks),
                            lp);
                    } else {
                        row.addView(new View(activity), lp);
                    }
                }
                final LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                if (start + cols < total) {
                    rowLp.bottomMargin = UiModels.dp(activity, 14f);
                }
                section.addView(row, rowLp);
            }
        }
        return section;
    }

    private View buildTabletModeCard(Activity activity,
                                     StudioDrawables.Palette palette,
                                     UiModels.WorkModeItem mode,
                                     Callbacks callbacks) {
        final int bg = mode.primary ? palette.accent : palette.subtle;
        final int border = mode.primary ? Color.TRANSPARENT : palette.hairline;
        final int overlayBg = mode.primary ? 0x29FFFFFF : palette.surface;
        final int fgPrimary = mode.primary ? palette.accentFg : palette.ink;
        final int fgSecondary = mode.primary ? 0xCCFFFFFF : palette.inkSecondary;
        final int fgMuted = mode.primary ? palette.accentFg : palette.inkMuted;
        final int iconColor = mode.primary ? palette.accentFg : palette.accent;

        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setMinimumHeight(UiModels.dp(activity, 148f));
        final int pad = UiModels.dp(activity, 20f);
        card.setPadding(pad, pad, pad, pad);
        card.setBackground(StudioDrawables.card(
            activity, bg, border, 16f, mode.primary ? 0f : 0.8f));

        final LinearLayout topRow = new LinearLayout(activity);
        topRow.setOrientation(LinearLayout.HORIZONTAL);
        topRow.setGravity(Gravity.CENTER_VERTICAL);

        final FrameLayout iconBox = new FrameLayout(activity);
        iconBox.setBackground(StudioDrawables.card(activity, overlayBg, Color.TRANSPARENT, 13f, 0f));
        final ImageView icon = UiIcons.decorativeImage(activity, mode.iconRes, iconColor, 23f);
        final int gPx = UiModels.dp(activity, 23f);
        iconBox.addView(icon, new FrameLayout.LayoutParams(gPx, gPx, Gravity.CENTER));
        topRow.addView(iconBox, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 46f), UiModels.dp(activity, 46f)));
        topRow.addView(new View(activity), new LinearLayout.LayoutParams(0, 1, 1f));

        final TextView tagTv = new TextView(activity);
        tagTv.setText(mode.tag);
        tagTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tagTv.setTypeface(Typeface.DEFAULT_BOLD);
        tagTv.setTextColor(fgMuted);
        tagTv.setPadding(
            UiModels.dp(activity, 9f), UiModels.dp(activity, 4f),
            UiModels.dp(activity, 9f), UiModels.dp(activity, 4f));
        tagTv.setBackground(StudioDrawables.pill(activity, overlayBg, Color.TRANSPARENT, 0f));
        topRow.addView(tagTv);
        card.addView(topRow, UiModels.bottomMarginLp(activity, 16f));

        final LinearLayout titleRow = new LinearLayout(activity);
        titleRow.setOrientation(LinearLayout.HORIZONTAL);
        titleRow.setGravity(Gravity.CENTER_VERTICAL);
        final TextView titleTv = new TextView(activity);
        titleTv.setText(mode.title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(fgPrimary);
        titleTv.setMaxLines(1);
        titleTv.setEllipsize(TextUtils.TruncateAt.END);
        titleRow.addView(titleTv, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        final ImageView chevron = UiIcons.decorativeImage(
            activity, R.drawable.ic_quiet_chevron_right, fgMuted, 18f);
        titleRow.addView(chevron, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 18f), UiModels.dp(activity, 18f)));
        card.addView(titleRow, UiModels.bottomMarginLp(activity, 6f));

        final TextView descTv = new TextView(activity);
        descTv.setText(mode.description);
        descTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        descTv.setLineSpacing(UiModels.dp(activity, 3f), 1.0f);
        descTv.setTextColor(fgSecondary);
        descTv.setMaxLines(2);
        descTv.setEllipsize(TextUtils.TruncateAt.END);
        card.addView(descTv);

        UiModels.attachPressScale(card);
        card.setOnClickListener(v -> callbacks.onSelectWorkMode(mode));
        return card;
    }

    private View buildPhoneModeCard(Activity activity,
                                    StudioDrawables.Palette palette,
                                    UiModels.WorkModeItem mode,
                                    Callbacks callbacks) {
        final int bg = mode.primary ? palette.accent : palette.subtle;
        final int border = mode.primary ? Color.TRANSPARENT : palette.hairline;
        final int overlayBg = mode.primary ? 0x29FFFFFF : palette.surface;
        final int fgPrimary = mode.primary ? palette.accentFg : palette.ink;
        final int fgSecondary = mode.primary ? 0xCCFFFFFF : palette.inkSecondary;
        final int fgMuted = mode.primary ? palette.accentFg : palette.inkMuted;
        final int iconColor = mode.primary ? palette.accentFg : palette.accent;

        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.HORIZONTAL);
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setMinimumHeight(UiModels.dp(activity, 82f));
        final int pad = UiModels.dp(activity, 16f);
        card.setPadding(pad, pad, pad, pad);
        card.setBackground(StudioDrawables.card(
            activity, bg, border, 14f, mode.primary ? 0f : 0.8f));

        final FrameLayout iconBox = new FrameLayout(activity);
        iconBox.setBackground(StudioDrawables.card(activity, overlayBg, Color.TRANSPARENT, 13f, 0f));
        final ImageView icon = UiIcons.decorativeImage(activity, mode.iconRes, iconColor, 22f);
        final int gPx = UiModels.dp(activity, 22f);
        iconBox.addView(icon, new FrameLayout.LayoutParams(gPx, gPx, Gravity.CENTER));
        final LinearLayout.LayoutParams boxLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 46f), UiModels.dp(activity, 46f));
        boxLp.rightMargin = UiModels.dp(activity, 14f);
        card.addView(iconBox, boxLp);

        final LinearLayout textCol = new LinearLayout(activity);
        textCol.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout titleRow = new LinearLayout(activity);
        titleRow.setOrientation(LinearLayout.HORIZONTAL);
        titleRow.setGravity(Gravity.CENTER_VERTICAL);
        final TextView titleTv = new TextView(activity);
        titleTv.setText(mode.title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(fgPrimary);
        titleTv.setMaxLines(1);
        titleTv.setEllipsize(TextUtils.TruncateAt.END);
        titleRow.addView(titleTv, UiModels.rightMarginLp(activity, 6f));

        final TextView tagTv = new TextView(activity);
        tagTv.setText(mode.tag);
        tagTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        tagTv.setTypeface(Typeface.DEFAULT_BOLD);
        tagTv.setTextColor(fgMuted);
        tagTv.setPadding(
            UiModels.dp(activity, 8f), UiModels.dp(activity, 2.5f),
            UiModels.dp(activity, 8f), UiModels.dp(activity, 2.5f));
        tagTv.setBackground(StudioDrawables.pill(activity, overlayBg, Color.TRANSPARENT, 0f));
        titleRow.addView(tagTv);
        textCol.addView(titleRow, UiModels.bottomMarginLp(activity, 5f));

        final TextView descTv = new TextView(activity);
        descTv.setText(mode.description);
        descTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        descTv.setLineSpacing(UiModels.dp(activity, 2.5f), 1.0f);
        descTv.setTextColor(fgSecondary);
        descTv.setMaxLines(2);
        descTv.setEllipsize(TextUtils.TruncateAt.END);
        textCol.addView(descTv);

        final LinearLayout.LayoutParams textLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        textLp.rightMargin = UiModels.dp(activity, 8f);
        card.addView(textCol, textLp);

        final ImageView chevron = UiIcons.decorativeImage(
            activity, R.drawable.ic_quiet_chevron_right, fgMuted, 17f);
        card.addView(chevron, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 17f), UiModels.dp(activity, 17f)));

        UiModels.attachPressScale(card);
        card.setOnClickListener(v -> callbacks.onSelectWorkMode(mode));
        return card;
    }

    private View buildStatusBannerCard(Activity activity,
                                       StudioDrawables.Palette palette,
                                       boolean compact,
                                       boolean isPhone,
                                       AccessoryLink.State linkState,
                                       Callbacks callbacks) {
        final boolean authorizing = linkState == AccessoryLink.State.AUTHORIZING;
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        final int pad = UiModels.dp(activity, compact ? 14f : 18f);
        card.setPadding(pad, pad, pad, pad);
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        final LinearLayout topRow = new LinearLayout(activity);
        topRow.setOrientation(LinearLayout.HORIZONTAL);
        topRow.setGravity(Gravity.CENTER_VERTICAL);

        final FrameLayout dotBox = new FrameLayout(activity);
        final View halo = new View(activity);
        halo.setBackground(StudioDrawables.circleDot(
            authorizing ? palette.warningSoft : palette.accentSoft));
        final int haloPx = UiModels.dp(activity, 18f);
        dotBox.addView(halo, new FrameLayout.LayoutParams(haloPx, haloPx, Gravity.CENTER));
        final View dot = new View(activity);
        dot.setBackground(StudioDrawables.circleDot(
            authorizing ? palette.warning : palette.accent));
        final int dotPx = UiModels.dp(activity, 8f);
        dotBox.addView(dot, new FrameLayout.LayoutParams(dotPx, dotPx, Gravity.CENTER));
        final LinearLayout.LayoutParams dotBoxLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 20f), UiModels.dp(activity, 20f));
        dotBoxLp.rightMargin = UiModels.dp(activity, 12f);
        topRow.addView(dotBox, dotBoxLp);

        final LinearLayout textCol = new LinearLayout(activity);
        textCol.setOrientation(LinearLayout.VERTICAL);
        bannerTitleView = new TextView(activity);
        bannerTitleView.setText(authorizing ? "正在等待 USB 授权" : "等待设备连接");
        bannerTitleView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        bannerTitleView.setTypeface(Typeface.DEFAULT_BOLD);
        bannerTitleView.setTextColor(palette.ink);
        textCol.addView(bannerTitleView, UiModels.bottomMarginLp(activity, 3f));

        bannerSubView = new TextView(activity);
        bannerSubView.setText(authorizing
            ? "请在系统弹窗中点击允许 USB 配件连接"
            : "使用高速 USB-C 数据线直连电脑即可开始");
        bannerSubView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        bannerSubView.setLineSpacing(UiModels.dp(activity, 2.5f), 1.0f);
        bannerSubView.setTextColor(palette.inkSecondary);
        textCol.addView(bannerSubView);
        final LinearLayout.LayoutParams textLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        textLp.rightMargin = UiModels.dp(activity, 10f);
        topRow.addView(textCol, textLp);

        final LinearLayout guideBtn = new LinearLayout(activity);
        guideBtn.setOrientation(LinearLayout.HORIZONTAL);
        guideBtn.setGravity(Gravity.CENTER_VERTICAL);
        guideBtn.setPadding(
            UiModels.dp(activity, 11f), UiModels.dp(activity, 6f),
            UiModels.dp(activity, 10f), UiModels.dp(activity, 6f));
        guideBtn.setBackground(StudioDrawables.pill(
            activity, palette.subtle, Color.TRANSPARENT, 0f));

        guideLabelView = new TextView(activity);
        guideLabelView.setText(guideExpanded ? "收起指引" : "连接指引");
        guideLabelView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        guideLabelView.setTypeface(Typeface.DEFAULT_BOLD);
        guideLabelView.setTextColor(palette.inkSecondary);
        guideBtn.addView(guideLabelView, UiModels.rightMarginLp(activity, 4f));

        guideArrowView = UiIcons.decorativeImage(
            activity, R.drawable.ic_quiet_chevron_down, palette.inkSecondary, 14f);
        guideArrowView.setRotation(guideExpanded ? 180f : 0f);
        guideBtn.addView(guideArrowView, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 14f), UiModels.dp(activity, 14f)));
        UiModels.attachPressScale(guideBtn);
        guideBtn.setOnClickListener(v -> callbacks.onToggleGuide());
        topRow.addView(guideBtn);

        card.addView(topRow);
        guideCardContainer = card;

        final LinearLayout body = new LinearLayout(activity);
        body.setOrientation(LinearLayout.VERTICAL);
        final String devLabel = isPhone ? "手机" : "平板";
        final View div = UiModels.makeHairlineDivider(activity, palette.softHairline, 0.8f);
        final LinearLayout.LayoutParams divLp = (LinearLayout.LayoutParams) div.getLayoutParams();
        divLp.topMargin = UiModels.dp(activity, 12f);
        divLp.bottomMargin = UiModels.dp(activity, 12f);
        body.addView(div);

        if (compact) {
            body.addView(makeGuideStepTile(activity, palette, "1.", "确保电脑端的桌伴副屏已启动运行"),
                UiModels.bottomMarginLp(activity, 8f));
            body.addView(makeGuideStepTile(activity, palette, "2.", "使用高速 USB-C 数据线连接电脑与" + devLabel),
                UiModels.bottomMarginLp(activity, 8f));
            body.addView(makeGuideStepTile(activity, palette, "3.", "系统弹出访问确认时点击允许 USB 配件连接"));
        } else {
            final LinearLayout row = new LinearLayout(activity);
            row.setOrientation(LinearLayout.HORIZONTAL);
            final LinearLayout.LayoutParams s1 = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
            s1.rightMargin = UiModels.dp(activity, 10f);
            row.addView(makeGuideStepTile(activity, palette, "1.", "确保电脑端的桌伴副屏已启动运行"), s1);
            final LinearLayout.LayoutParams s2 = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
            s2.rightMargin = UiModels.dp(activity, 10f);
            row.addView(makeGuideStepTile(activity, palette, "2.", "使用高速 USB-C 数据线连接电脑与" + devLabel), s2);
            row.addView(makeGuideStepTile(activity, palette, "3.", "系统弹出访问确认时点击允许 USB 配件连接"),
                new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
            body.addView(row);
        }
        body.setVisibility(guideExpanded ? View.VISIBLE : View.GONE);
        guideBodyView = body;
        card.addView(body);
        return card;
    }

    private View makeGuideStepTile(Activity activity, StudioDrawables.Palette palette,
                                   String num, String text) {
        final LinearLayout tile = new LinearLayout(activity);
        tile.setOrientation(LinearLayout.HORIZONTAL);
        tile.setPadding(
            UiModels.dp(activity, 12f), UiModels.dp(activity, 10f),
            UiModels.dp(activity, 12f), UiModels.dp(activity, 10f));
        tile.setBackground(StudioDrawables.card(
            activity, palette.subtle, Color.TRANSPARENT, 12f, 0f));

        final TextView numTv = new TextView(activity);
        numTv.setText(num);
        numTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        numTv.setTypeface(Typeface.DEFAULT_BOLD);
        numTv.setTextColor(palette.accent);
        tile.addView(numTv, UiModels.rightMarginLp(activity, 8f));

        final TextView bodyTv = new TextView(activity);
        bodyTv.setText(text);
        bodyTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        bodyTv.setLineSpacing(UiModels.dp(activity, 2.5f), 1.0f);
        bodyTv.setTextColor(palette.inkSecondary);
        tile.addView(bodyTv, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return tile;
    }

    private View buildRecentHostsSection(Activity activity,
                                         StudioDrawables.Palette palette,
                                         boolean compact,
                                         boolean showHostCard,
                                         List<UiModels.HostDeviceItem> recentHosts,
                                         Callbacks callbacks) {
        final LinearLayout sec = new LinearLayout(activity);
        sec.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout hdr = new LinearLayout(activity);
        hdr.setOrientation(LinearLayout.HORIZONTAL);
        hdr.setGravity(Gravity.CENTER_VERTICAL);
        final TextView title = new TextView(activity);
        title.setText(showHostCard ? "历史设备记录" : "最近连接过的电脑");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.inkSecondary);
        hdr.addView(title, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView hint = new TextView(activity);
        hint.setText(!recentHosts.isEmpty() ? "左右滑动 · 长按可删除" : "首次连接后自动记录");
        hint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        hint.setTextColor(palette.inkMuted);
        hdr.addView(hint);
        sec.addView(hdr, UiModels.bottomMarginLp(activity, 10f));

        if (!recentHosts.isEmpty()) {
            final HorizontalScrollView hsv = new HorizontalScrollView(activity);
            hsv.setHorizontalScrollBarEnabled(false);
            final LinearLayout row = new LinearLayout(activity);
            row.setOrientation(LinearLayout.HORIZONTAL);
            for (int i = 0; i < recentHosts.size(); i++) {
                final UiModels.HostDeviceItem host = recentHosts.get(i);
                final View card = buildRecentHostCard(activity, palette, compact, host, callbacks);
                final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    UiModels.dp(activity, compact ? 228f : 256f),
                    ViewGroup.LayoutParams.WRAP_CONTENT);
                if (i + 1 < recentHosts.size()) {
                    lp.rightMargin = UiModels.dp(activity, 10f);
                }
                row.addView(card, lp);
            }
            hsv.addView(row);
            sec.addView(hsv, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        } else {
            final LinearLayout empty = new LinearLayout(activity);
            empty.setOrientation(LinearLayout.HORIZONTAL);
            empty.setGravity(Gravity.CENTER_VERTICAL);
            empty.setPadding(
                UiModels.dp(activity, 14f), UiModels.dp(activity, 14f),
                UiModels.dp(activity, 14f), UiModels.dp(activity, 14f));
            empty.setBackground(StudioDrawables.card(
                activity, palette.surface, palette.hairline, 14f, 0.8f));
            final ImageView icon = UiIcons.decorativeImage(
                activity, R.drawable.ic_quiet_display, palette.inkMuted, 16f);
            final LinearLayout.LayoutParams iconLp = new LinearLayout.LayoutParams(
                UiModels.dp(activity, 16f), UiModels.dp(activity, 16f));
            iconLp.rightMargin = UiModels.dp(activity, 8f);
            empty.addView(icon, iconLp);

            final TextView msg = new TextView(activity);
            msg.setText("暂无历史设备记录，连接过电脑后会自动保存在这里");
            msg.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            msg.setTextColor(palette.inkMuted);
            empty.addView(msg, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            sec.addView(empty);
        }
        return sec;
    }

    private View buildRecentHostCard(Activity activity,
                                     StudioDrawables.Palette palette,
                                     boolean compact,
                                     UiModels.HostDeviceItem host,
                                     Callbacks callbacks) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setMinimumHeight(UiModels.dp(activity, 92f));
        final int pad = UiModels.dp(activity, 13f);
        card.setPadding(pad, pad, pad, pad);
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 14f, 0.8f));

        final LinearLayout topRow = new LinearLayout(activity);
        topRow.setOrientation(LinearLayout.HORIZONTAL);
        topRow.setGravity(Gravity.CENTER_VERTICAL);
        final FrameLayout iconBox = new FrameLayout(activity);
        iconBox.setBackground(StudioDrawables.card(
            activity, palette.subtle, Color.TRANSPARENT, 9f, 0f));
        final ImageView icon = UiIcons.decorativeImage(
            activity, R.drawable.ic_quiet_display, palette.inkSecondary, 17f);
        final int gPx = UiModels.dp(activity, 17f);
        iconBox.addView(icon, new FrameLayout.LayoutParams(gPx, gPx, Gravity.CENTER));
        topRow.addView(iconBox, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 32f), UiModels.dp(activity, 32f)));
        topRow.addView(new View(activity), new LinearLayout.LayoutParams(0, 1, 1f));

        final TextView badge = new TextView(activity);
        badge.setText(host.channelLabel);
        badge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        badge.setTypeface(Typeface.DEFAULT_BOLD);
        badge.setTextColor(palette.inkMuted);
        badge.setPadding(
            UiModels.dp(activity, 8f), UiModels.dp(activity, 2.5f),
            UiModels.dp(activity, 8f), UiModels.dp(activity, 2.5f));
        badge.setBackground(StudioDrawables.pill(
            activity, palette.subtle, Color.TRANSPARENT, 0f));
        topRow.addView(badge);
        card.addView(topRow, UiModels.bottomMarginLp(activity, 8f));

        final TextView nameTv = new TextView(activity);
        nameTv.setText(host.name);
        nameTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        nameTv.setTypeface(Typeface.DEFAULT_BOLD);
        nameTv.setTextColor(palette.ink);
        nameTv.setMaxLines(1);
        nameTv.setEllipsize(TextUtils.TruncateAt.END);
        card.addView(nameTv, UiModels.bottomMarginLp(activity, 3f));

        final TextView metaTv = new TextView(activity);
        metaTv.setText(host.metaText);
        metaTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        metaTv.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        metaTv.setTextColor(palette.inkMuted);
        metaTv.setMaxLines(2);
        metaTv.setEllipsize(TextUtils.TruncateAt.END);
        card.addView(metaTv);

        UiModels.attachPressScale(card);
        card.setOnClickListener(v -> callbacks.onSelectRecentHost(host));
        card.setOnLongClickListener(v -> {
            callbacks.onRemoveRecentHost(host);
            return true;
        });
        return card;
    }

    private View buildLanConnectCard(Activity activity,
                                     StudioDrawables.Palette palette,
                                     boolean compact,
                                     List<LanClientPolicy.LanHostEntry> lanHosts,
                                     boolean lanScanning,
                                     int lanFecMode,
                                     String lanStatusNotice,
                                     Callbacks callbacks) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        final int pad = UiModels.dp(activity, compact ? 14f : 18f);
        card.setPadding(pad, pad, pad, pad);
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        final LinearLayout topRow = new LinearLayout(activity);
        topRow.setOrientation(LinearLayout.HORIZONTAL);
        topRow.setGravity(Gravity.CENTER_VERTICAL);

        final TextView title = new TextView(activity);
        title.setText("局域网无线连接");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.ink);
        topRow.addView(title, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        topRow.addView(makeLanActionPill(
            activity, palette, "FEC · " + LanClientPolicy.fecModeLabel(lanFecMode),
            false, callbacks::onCycleLanFecMode),
            UiModels.rightMarginLp(activity, 6f));
        topRow.addView(makeLanActionPill(
            activity, palette, lanScanning ? "扫描中…" : "刷新",
            false, callbacks::onRefreshLanHosts));
        card.addView(topRow, UiModels.bottomMarginLp(activity, 10f));

        final LinearLayout actionRow = new LinearLayout(activity);
        actionRow.setOrientation(LinearLayout.HORIZONTAL);
        actionRow.setGravity(Gravity.CENTER_VERTICAL);
        actionRow.addView(makeLanActionPill(
            activity, palette, "手动输入 IP / PIN", true, callbacks::onOpenLanManualDialog),
            UiModels.rightMarginLp(activity, 8f));
        actionRow.addView(makeLanActionPill(
            activity, palette, "粘贴配对链接", false, callbacks::onOpenLanQrUriDialog));
        card.addView(actionRow, UiModels.bottomMarginLp(activity, 10f));

        if (lanStatusNotice != null && !lanStatusNotice.isEmpty()) {
            final TextView notice = new TextView(activity);
            notice.setText(lanStatusNotice);
            notice.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            notice.setTextColor(palette.accent);
            notice.setPadding(
                UiModels.dp(activity, 10f), UiModels.dp(activity, 7f),
                UiModels.dp(activity, 10f), UiModels.dp(activity, 7f));
            notice.setBackground(StudioDrawables.card(
                activity, palette.accentSoft, Color.TRANSPARENT, 10f, 0f));
            card.addView(notice, UiModels.bottomMarginLp(activity, 10f));
        }

        if (lanHosts == null || lanHosts.isEmpty()) {
            final TextView empty = new TextView(activity);
            empty.setText("未发现局域网电脑，请确认与电脑在同一私网并开启无线服务，或点击「手动输入 IP / PIN」");
            empty.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            empty.setLineSpacing(UiModels.dp(activity, 2.5f), 1.0f);
            empty.setTextColor(palette.inkMuted);
            card.addView(empty);
        } else {
            for (int i = 0; i < lanHosts.size(); i++) {
                final LanClientPolicy.LanHostEntry host = lanHosts.get(i);
                final LinearLayout row = new LinearLayout(activity);
                row.setOrientation(LinearLayout.HORIZONTAL);
                row.setGravity(Gravity.CENTER_VERTICAL);
                row.setPadding(
                    UiModels.dp(activity, 12f), UiModels.dp(activity, 10f),
                    UiModels.dp(activity, 12f), UiModels.dp(activity, 10f));
                row.setBackground(StudioDrawables.card(
                    activity, palette.subtle, Color.TRANSPARENT, 12f, 0f));

                final LinearLayout info = new LinearLayout(activity);
                info.setOrientation(LinearLayout.VERTICAL);

                final TextView nameTv = new TextView(activity);
                nameTv.setText(host.hostName);
                nameTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
                nameTv.setTypeface(Typeface.DEFAULT_BOLD);
                nameTv.setTextColor(palette.ink);
                nameTv.setMaxLines(1);
                nameTv.setEllipsize(TextUtils.TruncateAt.END);
                info.addView(nameTv, UiModels.bottomMarginLp(activity, 2f));

                final String osPrefix = !"desktop".equals(host.osTag)
                    ? (UiModels.hostOsDisplayName(host.osTag) + " · ") : "";
                final String addrText = !host.ip.isEmpty()
                    ? (host.ip + ":" + host.port) : "等待上线";
                final TextView subTv = new TextView(activity);
                subTv.setText(osPrefix + addrText + (host.trusted ? " · 长按可遗忘" : ""));
                subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
                subTv.setTextColor(palette.inkMuted);
                subTv.setMaxLines(1);
                subTv.setEllipsize(TextUtils.TruncateAt.END);
                info.addView(subTv);
                row.addView(info, new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

                final String badgeText;
                final int badgeFg;
                final int badgeBg;
                if (host.trusted && host.online) {
                    badgeText = "已信任 · 连接";
                    badgeFg = palette.positive;
                    badgeBg = palette.positiveSoft;
                } else if (host.online) {
                    badgeText = "配对连接";
                    badgeFg = palette.accent;
                    badgeBg = palette.accentSoft;
                } else {
                    badgeText = "已信任 · 离线";
                    badgeFg = palette.inkMuted;
                    badgeBg = palette.surface;
                }
                final TextView badge = new TextView(activity);
                badge.setText(badgeText);
                badge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
                badge.setTypeface(Typeface.DEFAULT_BOLD);
                badge.setTextColor(badgeFg);
                badge.setPadding(
                    UiModels.dp(activity, 9f), UiModels.dp(activity, 4f),
                    UiModels.dp(activity, 9f), UiModels.dp(activity, 4f));
                badge.setBackground(StudioDrawables.pill(
                    activity, badgeBg, Color.TRANSPARENT, 0f));
                row.addView(badge);

                UiModels.attachPressScale(row);
                row.setOnClickListener(v -> callbacks.onSelectLanHost(host));
                if (host.trusted && !host.fingerprint.isEmpty()) {
                    row.setOnLongClickListener(v -> {
                        callbacks.onForgetLanHost(host);
                        return true;
                    });
                }
                card.addView(row, UiModels.bottomMarginLp(
                    activity, i + 1 < lanHosts.size() ? 8f : 0f));
            }
        }
        return card;
    }

    private View makeLanActionPill(Activity activity,
                                   StudioDrawables.Palette palette,
                                   String label,
                                   boolean accent,
                                   Runnable onTap) {
        final TextView btn = new TextView(activity);
        btn.setText(label);
        btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        btn.setTypeface(Typeface.DEFAULT_BOLD);
        btn.setTextColor(accent ? palette.accent : palette.inkSecondary);
        btn.setGravity(Gravity.CENTER);
        btn.setPadding(
            UiModels.dp(activity, 11f), UiModels.dp(activity, 6f),
            UiModels.dp(activity, 11f), UiModels.dp(activity, 6f));
        btn.setBackground(StudioDrawables.pill(
            activity,
            accent ? palette.accentSoft : palette.subtle,
            accent ? palette.accentBorder : Color.TRANSPARENT,
            accent ? 0.8f : 0f));
        UiModels.attachPressScale(btn);
        btn.setOnClickListener(v -> onTap.run());
        return btn;
    }
}
