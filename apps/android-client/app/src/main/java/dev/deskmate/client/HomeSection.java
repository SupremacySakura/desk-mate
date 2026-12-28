package dev.deskmate.client;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * 1:1 HarmonyOS Home (HomeView.ets) and PC Mode Grid (ModeGridView.ets)
 * with Oink quiet-neutral + accent styling and zero bottom Tab bar.
 */
final class HomeSection {
    static final String TAG_HOME_SCROLL = "home_scroll";

    interface Callbacks {
        void onOpenDiagnostics();
        void onOpenLanManualConnect();
        void onOpenLanSheetForHost(PcCardItem pc);
        void onScanLanQr();
        void onOpenSettings();
        void onRefreshHosts();
        void onOpenPcModes(PcCardItem pc);
        void onQuickLaunchPc(PcCardItem pc);
        void onOpenPcOptions(PcCardItem pc);
        void onReconnectUsb();
        void onOpenUpdateSettings();
        void onBackFromModes();
        void onToggleModesViewStyle();
        void onSelectWorkMode(String modeId);
        void onSendClipboardFromModes();
        void onDisconnectActive();
        void onToggleModeReorder();
        void onMoveModeOrder(int fromIndex, int toIndex);
        void onResetModeOrder();
        void onToggleHostSwitcher();
        void onContinueCurrentHost(PcCardItem pc);
        void onSelectVibeCodingQuickEntry();
        void onSelectInputShareInfo();
    }

    static final class PcCardItem {
        final String id;
        final String name;
        final String os; // "macos" | "windows" | "desktop"
        final String channel; // "usb" | "lan"
        final String ip;
        final int port;
        final String fingerprint;
        final boolean online;
        final boolean paired;
        final boolean activeSession;
        final String addressLine;
        final String statusLine;
        final boolean isRecentRecord;
        final boolean isUsbIp;

        PcCardItem(String id, String name, String os, String channel,
                   String ip, int port, String fingerprint,
                   boolean online, boolean paired, boolean activeSession,
                   String addressLine, String statusLine, boolean isRecentRecord) {
            this(id, name, os, channel, ip, port, fingerprint,
                online, paired, activeSession, addressLine, statusLine, isRecentRecord, false);
        }

        PcCardItem(String id, String name, String os, String channel,
                   String ip, int port, String fingerprint,
                   boolean online, boolean paired, boolean activeSession,
                   String addressLine, String statusLine, boolean isRecentRecord,
                   boolean isUsbIp) {
            this.id = id;
            this.name = name;
            this.os = os;
            this.channel = channel;
            this.ip = ip != null ? ip : "";
            this.port = port;
            this.fingerprint = fingerprint != null ? fingerprint : "";
            this.online = online;
            this.paired = paired;
            this.activeSession = activeSession;
            this.addressLine = addressLine != null ? addressLine : "";
            this.statusLine = statusLine != null ? statusLine : "";
            this.isRecentRecord = isRecentRecord;
            this.isUsbIp = isUsbIp;
        }
    }

    static final class PcListState {
        final List<PcCardItem> pcs = new ArrayList<>();
        final List<String> orderedModeIds = new ArrayList<>();
        int onlineCount;
        int totalCount;
        boolean lanScanning;
        String lanStatusNotice = "";
        String updateBannerVersion = "";
        boolean isPhone;
        boolean modeReorderActive;
        boolean modeOrderCustomized;
        boolean hostSwitcherExpanded;
        String activeModeId = "";
        String continueActionLabel = "";
        String continueTargetHint = "";
        boolean hostSupportsMirror = true;
        boolean hostSupportsStylus = true;
        boolean hostConnected;
        boolean frameReady;
        String usbLinkState = "";
    }

    static final class ModesState {
        String pcName = "桌伴电脑主机";
        String activeModeId = "";
        String activeTransport = "none"; // "usb" | "lan" | "none"
        boolean lanIsUsbIp;
        String refreshSummary = "自动";
        boolean threeFingerEnabled = true;
        boolean macFourFingerEnabled = true;
        boolean gridLayout = true;
        boolean connected;
        boolean hostSupportsMirror = true;
        boolean hostSupportsStylus = true;
        boolean hostSupportsClipboardSync;
        boolean isPhone;
        boolean modeReorderActive;
        boolean modeOrderCustomized;
        final List<String> orderedModeIds = new ArrayList<>();
        int fps;
    }

    private static final int WINDOWS_BRAND_BLUE = 0xFF0078D4;

    private HomeSection() {}

    /**
     * Builds the full-height Home screen matching HarmonyOS HomeView.ets:
     * pinned TopBar, scrollable full-width responsive 1/2-col PC list/grid,
     * and centered 3-circle floating BottomBar.
     */
    static View buildPcListScreen(Activity activity,
                                  StudioDrawables.Palette palette,
                                  boolean wide,
                                  PcListState state,
                                  Callbacks cb) {
        final LinearLayout shell = new LinearLayout(activity);
        shell.setOrientation(LinearLayout.VERTICAL);
        shell.setBackgroundColor(palette.canvas);

        final int padH = UiModels.dp(activity, wide ? 22f : 18f);

        // 1. Pinned Topbar
        final View topBar = buildHomeTopBar(activity, palette, state, cb);
        topBar.setPadding(padH, UiModels.dp(activity, 14f), padH, UiModels.dp(activity, 12f));
        shell.addView(topBar, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // 2. Scrollable Computer Grid / List (never fillViewport-stretched!)
        final ScrollView scroll = new ScrollView(activity);
        scroll.setTag(TAG_HOME_SCROLL);
        scroll.setFillViewport(false);
        scroll.setVerticalScrollBarEnabled(false);

        final LinearLayout content = new LinearLayout(activity);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(padH, UiModels.dp(activity, 2f), padH, UiModels.dp(activity, 16f));

        if (!TextUtils.isEmpty(state.updateBannerVersion)) {
            content.addView(
                buildUpdateAvailableBanner(activity, palette, state.updateBannerVersion, cb),
                UiModels.bottomMarginLp(activity, 12f));
        }

        if (!TextUtils.isEmpty(state.lanStatusNotice)) {
            content.addView(buildStatusNoticeBanner(activity, palette, state.lanStatusNotice),
                UiModels.bottomMarginLp(activity, 12f));
        }

        if (state.pcs.isEmpty()) {
            content.addView(buildEmptyPcCard(activity, palette, state.lanScanning, cb));
        } else {
            PcCardItem pinnedHost = null;
            for (int i = 0; i < state.pcs.size(); i++) {
                final PcCardItem candidate = state.pcs.get(i);
                if (candidate.activeSession) {
                    pinnedHost = candidate;
                    break;
                }
            }
            if (pinnedHost == null) {
                for (int i = 0; i < state.pcs.size(); i++) {
                    final PcCardItem candidate = state.pcs.get(i);
                    if (candidate.online && candidate.paired) {
                        pinnedHost = candidate;
                        break;
                    }
                }
            }

            if (pinnedHost != null) {
                final List<PcCardItem> companionHosts = new ArrayList<>();
                final List<PcCardItem> otherHosts = new ArrayList<>();
                final boolean pinnedStreaming = pinnedHost.activeSession && state.frameReady;
                for (int i = 0; i < state.pcs.size(); i++) {
                    final PcCardItem item = state.pcs.get(i);
                    if (item == pinnedHost) {
                        continue;
                    }
                    if (LanClientPolicy.shouldPinCompanionHostVisible(
                            pinnedHost.channel, pinnedHost.name, pinnedStreaming,
                            item.channel, item.name, item.online, item.isRecentRecord)) {
                        companionHosts.add(item);
                    } else {
                        otherHosts.add(item);
                    }
                }

                // T16 & T32: Merged current computer card with named continue CTA
                content.addView(
                    buildMergedCurrentHostCard(
                        activity, palette, wide, pinnedHost, otherHosts.size(), state, cb),
                    UiModels.bottomMarginLp(activity, companionHosts.isEmpty() ? 14f : 10f));

                // Keep alternate transport (USB AOA <-> LAN) for the same host visible
                // so the user can always see and switch between wired and wireless links.
                if (!companionHosts.isEmpty()) {
                    final TextView compHdr = new TextView(activity);
                    compHdr.setText("其他连接方式");
                    compHdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
                    compHdr.setTypeface(Typeface.DEFAULT_BOLD);
                    compHdr.setTextColor(palette.inkSecondary);
                    compHdr.setPadding(UiModels.dp(activity, 4f), 0, 0, UiModels.dp(activity, 8f));
                    content.addView(compHdr);
                    appendPcCardList(activity, palette, wide, content, companionHosts, cb);
                }

                // T17 & T31: Direct 1-tap mode entries with reorder/reset & Vibe Coding quick entry
                content.addView(
                    buildHomeModeSection(activity, palette, wide, state, cb),
                    UiModels.bottomMarginLp(activity, 14f));

                // Switcher / other hosts list
                if (!otherHosts.isEmpty() && state.hostSwitcherExpanded) {
                    final TextView otherHdr = new TextView(activity);
                    otherHdr.setText(String.format(Locale.US, "其他电脑与历史记录 (%d)", otherHosts.size()));
                    otherHdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
                    otherHdr.setTypeface(Typeface.DEFAULT_BOLD);
                    otherHdr.setTextColor(palette.inkSecondary);
                    otherHdr.setPadding(UiModels.dp(activity, 4f), 0, 0, UiModels.dp(activity, 8f));
                    content.addView(otherHdr);
                    appendPcCardList(activity, palette, wide, content, otherHosts, cb);
                }
            } else {
                appendPcCardList(activity, palette, wide, content, state.pcs, cb);
            }
        }

        scroll.addView(content, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        shell.addView(scroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        // 3. Bottom centered 3-circle Bar (Refresh / Accent + / Status)
        final View bottomBar = buildBottomBar(activity, palette, state.lanScanning, cb);
        shell.addView(bottomBar, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        return shell;
    }

    private static View buildUpdateAvailableBanner(Activity activity,
                                                   StudioDrawables.Palette palette,
                                                   String version,
                                                   Callbacks cb) {
        final LinearLayout banner = new LinearLayout(activity);
        banner.setOrientation(LinearLayout.HORIZONTAL);
        banner.setGravity(Gravity.CENTER_VERTICAL);
        banner.setClickable(true);
        banner.setFocusable(true);
        banner.setPadding(
            UiModels.dp(activity, 12f), UiModels.dp(activity, 10f),
            UiModels.dp(activity, 10f), UiModels.dp(activity, 10f));
        banner.setBackground(StudioDrawables.card(
            activity, palette.accentSoft, palette.accentBorder, 14f, 0.8f));

        final ImageView icon = UiIcons.decorativeImage(
            activity, R.drawable.ic_quiet_update, palette.accent, 17f);
        final int iconPx = UiModels.dp(activity, 17f);
        final LinearLayout.LayoutParams iconLp = new LinearLayout.LayoutParams(iconPx, iconPx);
        iconLp.rightMargin = UiModels.dp(activity, 9f);
        banner.addView(icon, iconLp);

        final TextView tv = new TextView(activity);
        tv.setText("发现新版本 v" + version + "，点击前往更新");
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(palette.accentDeep);
        tv.setFontFeatureSettings("tnum");
        banner.addView(tv, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final ImageView chev = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.CHEVRON_RIGHT, palette.accentDeep, 15f);
        banner.addView(chev, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 15f), UiModels.dp(activity, 15f)));

        UiModels.attachPressScale(banner);
        banner.setOnClickListener(v -> cb.onOpenUpdateSettings());
        return banner;
    }

    private static View buildStatusNoticeBanner(Activity activity,
                                                StudioDrawables.Palette palette,
                                                String message) {
        final LinearLayout banner = new LinearLayout(activity);
        banner.setOrientation(LinearLayout.HORIZONTAL);
        banner.setGravity(Gravity.CENTER_VERTICAL);
        banner.setPadding(
            UiModels.dp(activity, 12f), UiModels.dp(activity, 9f),
            UiModels.dp(activity, 12f), UiModels.dp(activity, 9f));
        banner.setBackground(StudioDrawables.card(
            activity, palette.warningSoft, Color.TRANSPARENT, 12f, 0f));

        final View dot = new View(activity);
        dot.setBackground(StudioDrawables.circleDot(palette.warning));
        final LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 6f), UiModels.dp(activity, 6f));
        dotLp.rightMargin = UiModels.dp(activity, 8f);
        banner.addView(dot, dotLp);

        final TextView tv = new TextView(activity);
        tv.setText(message);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        tv.setTextColor(palette.ink);
        banner.addView(tv, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return banner;
    }

    private static View buildHomeTopBar(Activity activity,
                                        StudioDrawables.Palette palette,
                                        PcListState state,
                                        Callbacks cb) {
        final LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);

        // 44dp rounded app icon square: warm accentSoft fill + accent logo glyph
        final FrameLayout appBox = new FrameLayout(activity);
        appBox.setBackground(StudioDrawables.card(
            activity, palette.accentSoft, palette.accentBorder, 13f, 0.6f));
        final ImageView logo = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.APP_LOGO, palette.accent, 21f);
        final int logoPx = UiModels.dp(activity, 21f);
        appBox.addView(logo, new FrameLayout.LayoutParams(logoPx, logoPx, Gravity.CENTER));
        final LinearLayout.LayoutParams appLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 44f), UiModels.dp(activity, 44f));
        appLp.rightMargin = UiModels.dp(activity, 12f);
        bar.addView(appBox, appLp);

        // Title + online count
        final LinearLayout titleCol = new LinearLayout(activity);
        titleCol.setOrientation(LinearLayout.VERTICAL);

        final TextView title = new TextView(activity);
        title.setText("桌伴副屏");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setLetterSpacing(-0.02f);
        title.setTextColor(palette.ink);
        title.setSingleLine(true);
        titleCol.addView(title);

        final LinearLayout countRow = new LinearLayout(activity);
        countRow.setOrientation(LinearLayout.HORIZONTAL);
        countRow.setGravity(Gravity.CENTER_VERTICAL);
        final LinearLayout.LayoutParams countRowLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        countRowLp.topMargin = UiModels.dp(activity, 2f);

        final View dot = new View(activity);
        dot.setBackground(StudioDrawables.circleDot(
            state.onlineCount > 0 ? palette.online : palette.offline));
        final LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 6f), UiModels.dp(activity, 6f));
        dotLp.rightMargin = UiModels.dp(activity, 5f);
        countRow.addView(dot, dotLp);

        final TextView onlineTv = new TextView(activity);
        onlineTv.setText(String.format(Locale.US, "%d 在线", state.onlineCount));
        onlineTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        onlineTv.setTypeface(Typeface.DEFAULT_BOLD);
        onlineTv.setTextColor(state.onlineCount > 0 ? palette.onlineText : palette.inkSecondary);
        onlineTv.setFontFeatureSettings("tnum");
        countRow.addView(onlineTv);

        final TextView totalTv = new TextView(activity);
        totalTv.setText(String.format(Locale.US, " / %d 台电脑", state.totalCount));
        totalTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        totalTv.setTextColor(palette.inkSecondary);
        totalTv.setFontFeatureSettings("tnum");
        countRow.addView(totalTv);

        titleCol.addView(countRow, countRowLp);

        bar.addView(titleCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        // Right 3 x 42dp circle buttons: Status / Scan QR / Settings
        bar.addView(makeCircleIconButton(activity, palette, 42f, 18f,
            palette.surface, palette.hairline, 0.8f,
            VectorGlyphDrawable.Glyph.STATUS_PULSE, palette.ink, "连接状态",
            8f, cb::onOpenDiagnostics));

        bar.addView(makeCircleIconButton(activity, palette, 42f, 18f,
            palette.surface, palette.hairline, 0.8f,
            VectorGlyphDrawable.Glyph.SCAN_QR, palette.ink, "扫码直连",
            8f, cb::onScanLanQr));

        bar.addView(makeCircleIconButton(activity, palette, 42f, 18f,
            palette.surface, palette.hairline, 0.8f,
            VectorGlyphDrawable.Glyph.GEAR, palette.ink, "设置",
            0f, cb::onOpenSettings));

        return bar;
    }

    private static View buildPcCard(Activity activity,
                                    StudioDrawables.Palette palette,
                                    PcCardItem pc,
                                    Callbacks cb) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.HORIZONTAL);
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setClickable(true);
        card.setFocusable(true);
        card.setMinimumHeight(UiModels.dp(activity, 86f));
        final int pad = UiModels.dp(activity, 15f);
        card.setPadding(pad, pad, pad, pad);
        card.setBackground(StudioDrawables.card(
            activity,
            palette.surface,
            pc.activeSession ? palette.accent : palette.hairline,
            16f,
            pc.activeSession ? 1.5f : 0.8f));
        card.setAlpha(pc.online ? 1.0f : 0.66f);

        // Left: 52dp OS square (14dp radius, palette.subtle fill)
        final FrameLayout osBox = new FrameLayout(activity);
        osBox.setBackground(StudioDrawables.card(
            activity, palette.subtle, Color.TRANSPARENT, 14f, 0f));
        final VectorGlyphDrawable.Glyph osGlyph = "macos".equals(pc.os)
            ? VectorGlyphDrawable.Glyph.OS_MAC
            : ("windows".equals(pc.os)
                ? VectorGlyphDrawable.Glyph.OS_WINDOWS
                : VectorGlyphDrawable.Glyph.OS_DESKTOP);
        final int osColor = "windows".equals(pc.os) ? WINDOWS_BRAND_BLUE : palette.ink;
        final ImageView osIcon = UiIcons.glyphImage(activity, osGlyph, osColor, 22f);
        final int osPx = UiModels.dp(activity, 22f);
        osBox.addView(osIcon, new FrameLayout.LayoutParams(osPx, osPx, Gravity.CENTER));
        final LinearLayout.LayoutParams osLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 52f), UiModels.dp(activity, 52f));
        osLp.rightMargin = UiModels.dp(activity, 13f);
        card.addView(osBox, osLp);

        // Middle: line 1 = name; line 2 = [LAN/USB badge] + address/fingerprint; line 3 = status dot + text
        final LinearLayout mid = new LinearLayout(activity);
        mid.setOrientation(LinearLayout.VERTICAL);

        final TextView nameTv = new TextView(activity);
        nameTv.setText(pc.name);
        nameTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15f);
        nameTv.setTypeface(Typeface.DEFAULT_BOLD);
        nameTv.setTextColor(pc.online ? palette.ink : palette.inkSecondary);
        nameTv.setSingleLine(true);
        nameTv.setEllipsize(TextUtils.TruncateAt.END);
        mid.addView(nameTv, UiModels.bottomMarginLp(activity, 4f));

        final LinearLayout metaRow = new LinearLayout(activity);
        metaRow.setOrientation(LinearLayout.HORIZONTAL);
        metaRow.setGravity(Gravity.CENTER_VERTICAL);

        final TextView chBadge = new TextView(activity);
        chBadge.setText(pc.isUsbIp ? "USB 共享网络" : ("usb".equals(pc.channel) ? "USB" : "LAN"));
        chBadge.setSingleLine(true);
        chBadge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
        chBadge.setTypeface(Typeface.DEFAULT_BOLD);
        chBadge.setTextColor(palette.accentDeep);
        chBadge.setPadding(
            UiModels.dp(activity, 6f), UiModels.dp(activity, 1.5f),
            UiModels.dp(activity, 6f), UiModels.dp(activity, 1.5f));
        chBadge.setBackground(StudioDrawables.card(
            activity, palette.accentSoft, Color.TRANSPARENT, 5f, 0f));
        final LinearLayout.LayoutParams badgeLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        badgeLp.rightMargin = UiModels.dp(activity, 6f);
        metaRow.addView(chBadge, badgeLp);

        final TextView addrTv = new TextView(activity);
        addrTv.setText(pc.addressLine);
        addrTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        addrTv.setTextColor(palette.inkSecondary);
        addrTv.setFontFeatureSettings("tnum");
        addrTv.setSingleLine(true);
        addrTv.setEllipsize(TextUtils.TruncateAt.END);
        metaRow.addView(addrTv, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        mid.addView(metaRow, UiModels.bottomMarginLp(activity, 5f));

        final LinearLayout stRow = new LinearLayout(activity);
        stRow.setOrientation(LinearLayout.HORIZONTAL);
        stRow.setGravity(Gravity.CENTER_VERTICAL);

        final FrameLayout dotBox = new FrameLayout(activity);
        if (pc.online) {
            final View halo = new View(activity);
            halo.setBackground(StudioDrawables.circleDot(
                pc.paired ? palette.positiveSoft : palette.warningSoft));
            final int haloPx = UiModels.dp(activity, 14f);
            dotBox.addView(halo, new FrameLayout.LayoutParams(haloPx, haloPx, Gravity.CENTER));
        }
        final int dotColor = pc.online
            ? (pc.paired ? palette.online : palette.warning)
            : palette.offline;
        final View dot = new View(activity);
        dot.setBackground(StudioDrawables.circleDot(dotColor));
        final int dotPx = UiModels.dp(activity, 8f);
        dotBox.addView(dot, new FrameLayout.LayoutParams(dotPx, dotPx, Gravity.CENTER));
        final LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 14f), UiModels.dp(activity, 14f));
        dotLp.rightMargin = UiModels.dp(activity, 7f);
        stRow.addView(dotBox, dotLp);

        final TextView stTv = new TextView(activity);
        stTv.setText(pc.statusLine);
        stTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        stTv.setTypeface(Typeface.DEFAULT_BOLD);
        stTv.setTextColor(pc.online
            ? (pc.paired ? palette.onlineText : palette.warning)
            : palette.offline);
        stTv.setFontFeatureSettings("tnum");
        stTv.setSingleLine(true);
        stTv.setEllipsize(TextUtils.TruncateAt.END);
        stRow.addView(stTv, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        mid.addView(stRow);

        final LinearLayout.LayoutParams midLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        midLp.rightMargin = UiModels.dp(activity, 10f);
        card.addView(mid, midLp);

        // Right: 44dp inv circle quick-launch button for online paired, or chevron '>'
        if (pc.online && pc.paired) {
            final View playBtn = makeCircleIconButton(
                activity, palette, 44f, 16f,
                palette.accent, Color.TRANSPARENT, 0f,
                VectorGlyphDrawable.Glyph.PLAY, palette.accentFg, "快速连接 " + pc.name,
                () -> cb.onQuickLaunchPc(pc));
            card.addView(playBtn);
        } else {
            final ImageView chev = UiIcons.glyphImage(
                activity, VectorGlyphDrawable.Glyph.CHEVRON_RIGHT, palette.inkMuted, 18f);
            card.addView(chev, new LinearLayout.LayoutParams(
                UiModels.dp(activity, 18f), UiModels.dp(activity, 18f)));
        }

        UiModels.attachPressScale(card);
        card.setOnClickListener(v -> {
            if (pc.online && pc.paired) {
                cb.onOpenPcModes(pc);
            } else if (pc.online) {
                cb.onOpenLanSheetForHost(pc);
            } else if ("usb".equals(pc.channel) && pc.isRecentRecord) {
                cb.onReconnectUsb();
            } else {
                cb.onOpenPcOptions(pc);
            }
        });
        card.setOnLongClickListener(v -> {
            cb.onOpenPcOptions(pc);
            return true;
        });
        return card;
    }

    private static View buildEmptyPcCard(Activity activity,
                                         StudioDrawables.Palette palette,
                                         boolean scanning,
                                         Callbacks cb) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setGravity(Gravity.CENTER_HORIZONTAL);
        card.setPadding(
            UiModels.dp(activity, 20f), UiModels.dp(activity, 36f),
            UiModels.dp(activity, 20f), UiModels.dp(activity, 36f));
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 16f, 0.8f));

        final FrameLayout iconBox = new FrameLayout(activity);
        iconBox.setBackground(StudioDrawables.card(
            activity, palette.accentSoft, Color.TRANSPARENT, 14f, 0f));
        final ImageView icon = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.APP_LOGO, palette.accentDeep, 24f);
        final int px = UiModels.dp(activity, 24f);
        iconBox.addView(icon, new FrameLayout.LayoutParams(px, px, Gravity.CENTER));
        final LinearLayout.LayoutParams boxLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 52f), UiModels.dp(activity, 52f));
        boxLp.bottomMargin = UiModels.dp(activity, 12f);
        card.addView(iconBox, boxLp);

        final TextView title = new TextView(activity);
        title.setText(scanning ? "正在搜索局域网电脑…" : "暂无可用电脑");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.ink);
        final LinearLayout.LayoutParams tLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tLp.bottomMargin = UiModels.dp(activity, 8f);
        card.addView(title, tLp);

        final TextView sub = new TextView(activity);
        sub.setText("插入 USB-C 数据线直连，或点击下方「+」扫码 / 输入局域网 IP 配对");
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        sub.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        sub.setTextColor(palette.inkSecondary);
        sub.setGravity(Gravity.CENTER);
        sub.setMaxWidth(UiModels.dp(activity, 320f));
        final LinearLayout.LayoutParams sLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        sLp.bottomMargin = UiModels.dp(activity, 16f);
        card.addView(sub, sLp);

        final LinearLayout btnRow = new LinearLayout(activity);
        btnRow.setOrientation(LinearLayout.HORIZONTAL);
        btnRow.setGravity(Gravity.CENTER);

        final TextView scanBtn = new TextView(activity);
        scanBtn.setText("扫码直连");
        scanBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        scanBtn.setTypeface(Typeface.DEFAULT_BOLD);
        scanBtn.setTextColor(palette.accentFg);
        scanBtn.setGravity(Gravity.CENTER);
        scanBtn.setPadding(UiModels.dp(activity, 16f), 0, UiModels.dp(activity, 16f), 0);
        scanBtn.setBackground(StudioDrawables.accentButton(activity, palette));
        UiModels.attachPressScale(scanBtn);
        scanBtn.setOnClickListener(v -> cb.onScanLanQr());
        final LinearLayout.LayoutParams scanLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 36f));
        scanLp.rightMargin = UiModels.dp(activity, 10f);
        btnRow.addView(scanBtn, scanLp);

        final TextView manualBtn = new TextView(activity);
        manualBtn.setText("手动添加");
        manualBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        manualBtn.setTypeface(Typeface.DEFAULT_BOLD);
        manualBtn.setTextColor(palette.ink);
        manualBtn.setGravity(Gravity.CENTER);
        manualBtn.setPadding(UiModels.dp(activity, 16f), 0, UiModels.dp(activity, 16f), 0);
        manualBtn.setBackground(StudioDrawables.pill(
            activity, palette.subtle, Color.TRANSPARENT, 0f));
        UiModels.attachPressScale(manualBtn);
        manualBtn.setOnClickListener(v -> cb.onOpenLanManualConnect());
        btnRow.addView(manualBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 36f)));

        final LinearLayout.LayoutParams btnRowLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        btnRowLp.gravity = Gravity.CENTER_HORIZONTAL;
        card.addView(btnRow, btnRowLp);
        return card;
    }

    private static View buildBottomBar(Activity activity,
                                       StudioDrawables.Palette palette,
                                       boolean scanning,
                                       Callbacks cb) {
        final LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER);
        bar.setPadding(0, UiModels.dp(activity, 8f), 0, UiModels.dp(activity, 16f));

        // Left: 44dp refresh
        final View refreshBtn = makeCircleIconButton(
            activity, palette, 44f, 18f,
            palette.surface, palette.hairline, 0.8f,
            VectorGlyphDrawable.Glyph.REFRESH,
            scanning ? palette.accentDeep : palette.inkSecondary,
            "刷新电脑列表",
            cb::onRefreshHosts);
        refreshBtn.setElevation(UiModels.dp(activity, 3f));
        final LinearLayout.LayoutParams leftLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 44f), UiModels.dp(activity, 44f));
        leftLp.rightMargin = UiModels.dp(activity, 24f);
        bar.addView(refreshBtn, leftLp);

        // Center: 56dp accent + FAB
        final View addFab = makeCircleIconButton(
            activity, palette, 56f, 22f,
            palette.accent, Color.TRANSPARENT, 0f,
            VectorGlyphDrawable.Glyph.PLUS, palette.accentFg, "添加局域网电脑",
            cb::onOpenLanManualConnect);
        addFab.setElevation(UiModels.dp(activity, 5f));
        final LinearLayout.LayoutParams fabLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 56f), UiModels.dp(activity, 56f));
        fabLp.rightMargin = UiModels.dp(activity, 24f);
        bar.addView(addFab, fabLp);

        // Right: 44dp status
        final View statusBtn = makeCircleIconButton(
            activity, palette, 44f, 18f,
            palette.surface, palette.hairline, 0.8f,
            VectorGlyphDrawable.Glyph.STATUS_PULSE, palette.inkSecondary, "连接状态",
            cb::onOpenDiagnostics);
        statusBtn.setElevation(UiModels.dp(activity, 3f));
        bar.addView(statusBtn, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 44f), UiModels.dp(activity, 44f)));

        return bar;
    }

    /**
     * Builds the PC Mode Grid page matching HarmonyOS ModeGridView.ets:
     * Topbar (<- + PC name/count + grid/list toggle + settings),
     * 4 gradient cover mode cards (wide 4 cols / phone 2 cols, 16dp radius, running 2dp accent border),
     * and bottom transport & gesture status bar.
     */
    static View buildPcModesScreen(Activity activity,
                                   StudioDrawables.Palette palette,
                                   boolean wide,
                                   ModesState state,
                                   Callbacks cb) {
        final LinearLayout root = new LinearLayout(activity);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setGravity(Gravity.CENTER_HORIZONTAL);
        root.setBackgroundColor(palette.canvas);
        final int padH = UiModels.dp(activity, 18f);
        root.setPadding(padH, UiModels.dp(activity, 14f), padH, UiModels.dp(activity, 18f));
        final int maxContentW = UiModels.dp(activity, 960f);
        final boolean compact = state.isPhone || !wide;

        // 1. Topbar
        final LinearLayout topWrap = new LinearLayout(activity);
        topWrap.setOrientation(LinearLayout.VERTICAL);
        topWrap.addView(buildModesTopBar(activity, palette, state, cb));
        final LinearLayout.LayoutParams topLp = new LinearLayout.LayoutParams(
            wide ? maxContentW : ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT);
        topLp.bottomMargin = UiModels.dp(activity, 14f);
        root.addView(topWrap, topLp);

        // 2. Centered large mode cards ordered by ModeOrderController (T17 + T31)
        final List<ModeSpec> modes = buildOrderedModeSpecs(
            state.orderedModeIds, state.isPhone, state.hostSupportsMirror, state.hostSupportsStylus,
            true);

        final LinearLayout centerWrap = new LinearLayout(activity);
        centerWrap.setOrientation(LinearLayout.VERTICAL);
        centerWrap.setGravity(state.gridLayout && !compact && !state.modeReorderActive
            ? Gravity.CENTER_VERTICAL : Gravity.TOP);

        centerWrap.addView(
            buildModeOrderToolbar(
                activity, palette, "选择工作模式",
                state.modeReorderActive, state.modeOrderCustomized, cb),
            UiModels.bottomMarginLp(activity, 10f));

        if (!state.gridLayout || state.modeReorderActive) {
            for (int i = 0; i < modes.size(); i++) {
                final ModeSpec mode = modes.get(i);
                centerWrap.addView(
                    buildModeListRow(activity, palette, mode,
                        TextUtils.equals(state.activeModeId, mode.id),
                        state.modeReorderActive, i, modes.size(), cb),
                    UiModels.bottomMarginLp(activity, 10f));
            }
        } else {
            final int cols = 2;
            final int gapDp = compact ? 12 : 16;
            for (int i = 0; i < modes.size(); i += cols) {
                final LinearLayout row = new LinearLayout(activity);
                row.setOrientation(LinearLayout.HORIZONTAL);
                row.setGravity(Gravity.TOP);
                for (int c = 0; c < cols; c++) {
                    final int idx = i + c;
                    final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                    if (c + 1 < cols) {
                        lp.rightMargin = UiModels.dp(activity, gapDp);
                    }
                    if (idx < modes.size()) {
                        final ModeSpec mode = modes.get(idx);
                        row.addView(buildModeCoverCard(
                            activity, palette, mode, compact,
                            TextUtils.equals(state.activeModeId, mode.id), cb), lp);
                    } else {
                        row.addView(new View(activity), lp);
                    }
                }
                final LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                if (i + cols < modes.size()) {
                    rowLp.bottomMargin = UiModels.dp(activity, gapDp);
                }
                centerWrap.addView(row, rowLp);
            }
        }

        // Tablet appends Vibe Coding quick entry card when not already inside orderedModeIds
        if (!containsModeId(modes, MobileWorkspaceModel.ENTRY_VIBE_CODING)) {
            centerWrap.addView(
                buildVibeCodingQuickEntryCard(activity, palette, compact, cb),
                topMarginLp(activity, 10f));
        }

        final LinearLayout.LayoutParams centerLp = new LinearLayout.LayoutParams(
            wide ? maxContentW : ViewGroup.LayoutParams.MATCH_PARENT,
            0, 1f);
        centerLp.bottomMargin = UiModels.dp(activity, 14f);
        root.addView(centerWrap, centerLp);

        // 3. Bottom unified device status & quick actions card
        final LinearLayout.LayoutParams barLp = new LinearLayout.LayoutParams(
            wide ? maxContentW : ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT);
        root.addView(buildTransportGestureBar(activity, palette, compact, state, cb), barLp);
        return root;
    }

    private static View buildModesTopBar(Activity activity,
                                         StudioDrawables.Palette palette,
                                         ModesState state,
                                         Callbacks cb) {
        final LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);

        final View backBtn = makeCircleIconButton(
            activity, palette, 36f, 16f,
            palette.surface, palette.hairline, 0.8f,
            VectorGlyphDrawable.Glyph.BACK, palette.ink, "返回",
            cb::onBackFromModes);
        final LinearLayout.LayoutParams backLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 36f), UiModels.dp(activity, 36f));
        backLp.rightMargin = UiModels.dp(activity, 10f);
        bar.addView(backBtn, backLp);

        final LinearLayout titleCol = new LinearLayout(activity);
        titleCol.setOrientation(LinearLayout.VERTICAL);

        final TextView title = new TextView(activity);
        title.setText(state.pcName);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.ink);
        title.setSingleLine(true);
        title.setEllipsize(TextUtils.TruncateAt.END);
        titleCol.addView(title);

        final TextView sub = new TextView(activity);
        sub.setText(state.isPhone ? "3 种模式 · 含 Vibe 快捷入口" : "5 种工作模式 · 含 Vibe 快捷入口");
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        sub.setTextColor(palette.inkSecondary);
        titleCol.addView(sub);

        bar.addView(titleCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        bar.addView(makeCircleIconButton(
            activity, palette, 36f, 16f,
            palette.surface, palette.hairline, 0.8f,
            state.gridLayout ? VectorGlyphDrawable.Glyph.LIST : VectorGlyphDrawable.Glyph.GRID,
            palette.ink, "切换视图",
            8f, cb::onToggleModesViewStyle));

        bar.addView(makeCircleIconButton(
            activity, palette, 36f, 16f,
            palette.surface, palette.hairline, 0.8f,
            VectorGlyphDrawable.Glyph.GEAR, palette.ink, "设置",
            0f, cb::onOpenSettings));

        return bar;
    }

    private static GradientDrawable makeModeCoverGradient(Activity activity,
                                                          int startColor,
                                                          int endColor,
                                                          float topRadiusDp,
                                                          float bottomRadiusDp) {
        final GradientDrawable gd = new GradientDrawable(
            GradientDrawable.Orientation.TL_BR, new int[] { startColor, endColor });
        final float topPx = UiModels.dp(activity, topRadiusDp);
        final float botPx = UiModels.dp(activity, bottomRadiusDp);
        gd.setCornerRadii(new float[] { topPx, topPx, topPx, topPx, botPx, botPx, botPx, botPx });
        return gd;
    }

    private static View buildModeCoverCard(Activity activity,
                                           StudioDrawables.Palette palette,
                                           ModeSpec mode,
                                           boolean compact,
                                           boolean running,
                                           Callbacks cb) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setClickable(true);
        card.setFocusable(true);
        card.setAlpha(mode.available ? 1f : 0.56f);
        final int borderPx = UiModels.dp(activity, running ? 2f : 1.0f);
        card.setPadding(borderPx, borderPx, borderPx, borderPx);
        card.setBackground(StudioDrawables.card(
            activity,
            palette.surface,
            running ? palette.accent : palette.hairline,
            16f,
            running ? 2.0f : 1.0f));

        // Gradient cover visual block (168dp wide / 112dp compact)
        final FrameLayout cover = new FrameLayout(activity);
        cover.setBackground(makeModeCoverGradient(activity, mode.colorStart, mode.colorEnd, 14f, 0f));
        final int ringPx = UiModels.dp(activity, compact ? 54f : 74f);
        final FrameLayout iconRing = new FrameLayout(activity);
        iconRing.setBackground(StudioDrawables.circleButton(activity, 0x22FFFFFF, 0x33FFFFFF, 1f));
        final float glyphDp = compact ? 30f : 42f;
        final ImageView glyph = UiIcons.glyphImage(activity, mode.glyph, Color.WHITE, glyphDp);
        final int gPx = UiModels.dp(activity, glyphDp);
        iconRing.addView(glyph, new FrameLayout.LayoutParams(gPx, gPx, Gravity.CENTER));
        cover.addView(iconRing, new FrameLayout.LayoutParams(ringPx, ringPx, Gravity.CENTER));

        if (running) {
            final LinearLayout badge = new LinearLayout(activity);
            badge.setOrientation(LinearLayout.HORIZONTAL);
            badge.setGravity(Gravity.CENTER_VERTICAL);
            badge.setPadding(
                UiModels.dp(activity, compact ? 8f : 10f), UiModels.dp(activity, compact ? 3f : 4f),
                UiModels.dp(activity, compact ? 8f : 10f), UiModels.dp(activity, compact ? 3f : 4f));
            badge.setBackground(StudioDrawables.pill(
                activity, 0xD91B1A18, 0x26FFFFFF, 0.8f));

            final View dot = new View(activity);
            dot.setBackground(StudioDrawables.circleDot(palette.online));
            final LinearLayout.LayoutParams dLp = new LinearLayout.LayoutParams(
                UiModels.dp(activity, 6.5f), UiModels.dp(activity, 6.5f));
            dLp.rightMargin = UiModels.dp(activity, 5f);
            badge.addView(dot, dLp);

            final TextView pill = new TextView(activity);
            pill.setText("运行中");
            pill.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 10f : 11f);
            pill.setTypeface(Typeface.DEFAULT_BOLD);
            pill.setTextColor(palette.online);
            badge.addView(pill);

            final FrameLayout.LayoutParams pillLp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.TOP | Gravity.START);
            pillLp.topMargin = UiModels.dp(activity, compact ? 8f : 12f);
            pillLp.leftMargin = UiModels.dp(activity, compact ? 8f : 12f);
            cover.addView(badge, pillLp);
        } else if (!mode.available) {
            final TextView pill = new TextView(activity);
            pill.setText("需更新主机");
            pill.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 10f : 11f);
            pill.setTypeface(Typeface.DEFAULT_BOLD);
            pill.setTextColor(palette.warning);
            pill.setPadding(
                UiModels.dp(activity, compact ? 8f : 10f), UiModels.dp(activity, compact ? 3f : 4f),
                UiModels.dp(activity, compact ? 8f : 10f), UiModels.dp(activity, compact ? 3f : 4f));
            pill.setBackground(StudioDrawables.pill(
                activity, 0xD91B1A18, palette.warningBorder, 0.8f));
            final FrameLayout.LayoutParams pillLp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.TOP | Gravity.START);
            pillLp.topMargin = UiModels.dp(activity, compact ? 8f : 12f);
            pillLp.leftMargin = UiModels.dp(activity, compact ? 8f : 12f);
            cover.addView(pill, pillLp);
        }

        card.addView(cover, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, UiModels.dp(activity, compact ? 112f : 168f)));

        final LinearLayout textCol = new LinearLayout(activity);
        textCol.setOrientation(LinearLayout.VERTICAL);
        textCol.setPadding(
            UiModels.dp(activity, compact ? 12f : 16f),
            UiModels.dp(activity, compact ? 10f : 14f),
            UiModels.dp(activity, compact ? 12f : 16f),
            UiModels.dp(activity, compact ? 12f : 15f));

        final TextView title = new TextView(activity);
        title.setText(mode.title);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 14f : 16f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(mode.available ? palette.ink : palette.inkSecondary);
        title.setSingleLine(true);
        title.setEllipsize(TextUtils.TruncateAt.END);
        textCol.addView(title, UiModels.bottomMarginLp(activity, compact ? 3f : 4f));

        final TextView sub = new TextView(activity);
        sub.setText(mode.available ? mode.subtitle : "请升级电脑端桌伴至最新版本以启用该模式");
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 11.5f : 12.5f);
        sub.setTextColor(palette.inkSecondary);
        sub.setSingleLine(true);
        sub.setEllipsize(TextUtils.TruncateAt.END);
        textCol.addView(sub);

        card.addView(textCol, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        UiModels.attachPressScale(card);
        card.setOnClickListener(v -> {
            if (mode.quickEntry) {
                cb.onSelectVibeCodingQuickEntry();
            } else if (mode.gated) {
                cb.onSelectInputShareInfo();
            } else {
                cb.onSelectWorkMode(mode.id);
            }
        });
        return card;
    }

    private static View buildModeListRow(Activity activity,
                                         StudioDrawables.Palette palette,
                                         ModeSpec mode,
                                         boolean running,
                                         Callbacks cb) {
        return buildModeListRow(activity, palette, mode, running, false, 0, 1, cb);
    }

    private static View buildModeListRow(Activity activity,
                                         StudioDrawables.Palette palette,
                                         ModeSpec mode,
                                         boolean running,
                                         boolean reorderActive,
                                         int index,
                                         int totalCount,
                                         Callbacks cb) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setClickable(true);
        row.setFocusable(true);
        row.setAlpha(mode.available ? 1f : 0.62f);
        row.setPadding(
            UiModels.dp(activity, 13f), UiModels.dp(activity, 13f),
            UiModels.dp(activity, 13f), UiModels.dp(activity, 13f));
        row.setBackground(StudioDrawables.card(
            activity, palette.surface,
            running ? palette.accent : palette.hairline,
            16f, running ? 2.0f : 0.8f));

        final FrameLayout box = new FrameLayout(activity);
        box.setBackground(makeModeCoverGradient(activity, mode.colorStart, mode.colorEnd, 13f, 13f));
        final ImageView glyph = UiIcons.glyphImage(activity, mode.glyph, Color.WHITE, 22f);
        final int px = UiModels.dp(activity, 22f);
        box.addView(glyph, new FrameLayout.LayoutParams(px, px, Gravity.CENTER));
        final LinearLayout.LayoutParams bLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 48f), UiModels.dp(activity, 48f));
        bLp.rightMargin = UiModels.dp(activity, 13f);
        row.addView(box, bLp);

        final LinearLayout col = new LinearLayout(activity);
        col.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout titleRow = new LinearLayout(activity);
        titleRow.setOrientation(LinearLayout.HORIZONTAL);
        titleRow.setGravity(Gravity.CENTER_VERTICAL);

        final TextView title = new TextView(activity);
        title.setText(mode.title);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(mode.available ? palette.ink : palette.inkSecondary);
        titleRow.addView(title);

        if (mode.quickEntry) {
            titleRow.addView(makeSmallBadge(activity, palette, "快捷入口",
                palette.accentSoft, palette.accentDeep));
        } else if (mode.gated) {
            titleRow.addView(makeSmallBadge(activity, palette, "需独立授权",
                palette.warningSoft, palette.warning));
        } else if (running) {
            final LinearLayout pill = new LinearLayout(activity);
            pill.setOrientation(LinearLayout.HORIZONTAL);
            pill.setGravity(Gravity.CENTER_VERTICAL);
            pill.setPadding(
                UiModels.dp(activity, 7f), UiModels.dp(activity, 2f),
                UiModels.dp(activity, 7f), UiModels.dp(activity, 2f));
            pill.setBackground(StudioDrawables.pill(
                activity, palette.positiveSoft, Color.TRANSPARENT, 0f));
            final View dot = new View(activity);
            dot.setBackground(StudioDrawables.circleDot(palette.online));
            final LinearLayout.LayoutParams dLp = new LinearLayout.LayoutParams(
                UiModels.dp(activity, 5f), UiModels.dp(activity, 5f));
            dLp.rightMargin = UiModels.dp(activity, 4f);
            pill.addView(dot, dLp);
            final TextView pTv = new TextView(activity);
            pTv.setText("运行中");
            pTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
            pTv.setTypeface(Typeface.DEFAULT_BOLD);
            pTv.setTextColor(palette.onlineText);
            pill.addView(pTv);
            final LinearLayout.LayoutParams pLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            pLp.leftMargin = UiModels.dp(activity, 6f);
            titleRow.addView(pill, pLp);
        }
        col.addView(titleRow, UiModels.bottomMarginLp(activity, 3f));

        final TextView sub = new TextView(activity);
        sub.setText(mode.available ? mode.subtitle
            : (mode.gated ? mode.subtitle : "请升级电脑端桌伴至最新版本以启用该模式"));
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        sub.setTextColor(palette.inkSecondary);
        sub.setMaxLines(2);
        sub.setEllipsize(TextUtils.TruncateAt.END);
        col.addView(sub);
        row.addView(col, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        if (reorderActive) {
            final LinearLayout moveBox = new LinearLayout(activity);
            moveBox.setOrientation(LinearLayout.HORIZONTAL);
            moveBox.setGravity(Gravity.CENTER_VERTICAL);
            final View upBtn = makeSmallIconButton(
                activity, palette, R.drawable.ic_quiet_arrow_up,
                index > 0 ? palette.ink : palette.inkMuted,
                "上移 " + mode.title, index > 0,
                () -> cb.onMoveModeOrder(index, index - 1));
            final LinearLayout.LayoutParams upLp = new LinearLayout.LayoutParams(
                UiModels.dp(activity, 32f), UiModels.dp(activity, 32f));
            upLp.rightMargin = UiModels.dp(activity, 6f);
            moveBox.addView(upBtn, upLp);
            final View downBtn = makeSmallIconButton(
                activity, palette, R.drawable.ic_quiet_arrow_down,
                index + 1 < totalCount ? palette.ink : palette.inkMuted,
                "下移 " + mode.title, index + 1 < totalCount,
                () -> cb.onMoveModeOrder(index, index + 1));
            moveBox.addView(downBtn, new LinearLayout.LayoutParams(
                UiModels.dp(activity, 32f), UiModels.dp(activity, 32f)));
            row.addView(moveBox);
        } else {
            final ImageView chev = UiIcons.glyphImage(
                activity, VectorGlyphDrawable.Glyph.CHEVRON_RIGHT, palette.inkMuted, 18f);
            row.addView(chev, new LinearLayout.LayoutParams(
                UiModels.dp(activity, 18f), UiModels.dp(activity, 18f)));
        }

        if (!reorderActive) {
            UiModels.attachPressScale(row);
            row.setOnClickListener(v -> {
                if (mode.quickEntry) {
                    cb.onSelectVibeCodingQuickEntry();
                } else if (mode.gated) {
                    cb.onSelectInputShareInfo();
                } else {
                    cb.onSelectWorkMode(mode.id);
                }
            });
        }
        return row;
    }

    private static View buildTransportGestureBar(Activity activity,
                                                 StudioDrawables.Palette palette,
                                                 boolean compact,
                                                 ModesState state,
                                                 Callbacks cb) {
        final LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(compact ? LinearLayout.VERTICAL : LinearLayout.HORIZONTAL);
        bar.setGravity(compact ? Gravity.START : Gravity.CENTER_VERTICAL);
        bar.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 12f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 12f));
        bar.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 16f, 1.0f));

        final LinearLayout statusCol = new LinearLayout(activity);
        statusCol.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout chRow = new LinearLayout(activity);
        chRow.setOrientation(LinearLayout.HORIZONTAL);
        chRow.setGravity(Gravity.CENTER_VERTICAL);

        final TextView tag = new TextView(activity);
        tag.setText("通道");
        tag.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        tag.setTypeface(Typeface.DEFAULT_BOLD);
        tag.setTextColor(palette.accentDeep);
        final LinearLayout.LayoutParams tagLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tagLp.rightMargin = UiModels.dp(activity, 6f);
        chRow.addView(tag, tagLp);

        final String channelText = "usb".equals(state.activeTransport)
            ? "USB 直连"
            : ("lan".equals(state.activeTransport)
                ? (state.lanIsUsbIp ? "USB 共享网络" : "局域网 Wi-Fi")
                : "待连接");
        final String fpsStr = state.fps > 0 ? (" · " + state.fps + "Hz") : "";
        final String resStr = !TextUtils.isEmpty(state.refreshSummary)
            ? (" · " + state.refreshSummary) : "";

        final TextView info = new TextView(activity);
        info.setText("· " + channelText + fpsStr + resStr);
        info.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        info.setTextColor(palette.ink);
        info.setFontFeatureSettings("tnum");
        info.setSingleLine(true);
        info.setEllipsize(TextUtils.TruncateAt.END);
        chRow.addView(info, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        statusCol.addView(chRow, UiModels.bottomMarginLp(activity, 3f));

        final String gestureText = state.threeFingerEnabled && state.macFourFingerEnabled
            ? "三指 / macOS 四指已开"
            : (state.threeFingerEnabled
                ? "三指手势已开"
                : (state.macFourFingerEnabled ? "macOS 四指已开" : "多指手势已关"));
        final TextView gestureTv = new TextView(activity);
        gestureTv.setText(gestureText);
        gestureTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        gestureTv.setTypeface(Typeface.DEFAULT_BOLD);
        gestureTv.setTextColor(palette.onlineText);
        statusCol.addView(gestureTv);

        if (compact) {
            bar.addView(statusCol, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        } else {
            final LinearLayout.LayoutParams sLp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            sLp.rightMargin = UiModels.dp(activity, 14f);
            bar.addView(statusCol, sLp);
        }

        if (state.connected) {
            if (compact) {
                final View div = UiModels.makeHairlineDivider(activity, palette.softHairline, 0.8f);
                final LinearLayout.LayoutParams dLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, UiModels.dp(activity, 0.8f));
                dLp.topMargin = UiModels.dp(activity, 10f);
                dLp.bottomMargin = UiModels.dp(activity, 10f);
                bar.addView(div, dLp);
            }
            final LinearLayout actions = new LinearLayout(activity);
            actions.setOrientation(LinearLayout.HORIZONTAL);
            actions.setGravity(Gravity.CENTER_VERTICAL | Gravity.END);

            if (state.hostSupportsClipboardSync) {
                final TextView pasteBtn = new TextView(activity);
                pasteBtn.setText("粘贴");
                pasteBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
                pasteBtn.setTypeface(Typeface.DEFAULT_BOLD);
                pasteBtn.setTextColor(palette.accentFg);
                pasteBtn.setGravity(Gravity.CENTER);
                pasteBtn.setPadding(
                    UiModels.dp(activity, 13f), 0,
                    UiModels.dp(activity, 13f), 0);
                pasteBtn.setBackground(StudioDrawables.accentButton(activity, palette));
                UiIcons.setLeadingCompoundIcon(
                    pasteBtn, R.drawable.ic_quiet_copy, palette.accentFg, 13f, 5f);
                UiModels.attachPressScale(pasteBtn);
                pasteBtn.setOnClickListener(v -> cb.onSendClipboardFromModes());
                final LinearLayout.LayoutParams pLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 34f));
                pLp.rightMargin = UiModels.dp(activity, 8f);
                actions.addView(pasteBtn, pLp);
            }

            final TextView disc = new TextView(activity);
            disc.setText("断开连接");
            disc.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            disc.setTypeface(Typeface.DEFAULT_BOLD);
            disc.setTextColor(palette.danger);
            disc.setGravity(Gravity.CENTER);
            disc.setPadding(
                UiModels.dp(activity, 14f), 0,
                UiModels.dp(activity, 14f), 0);
            disc.setBackground(StudioDrawables.pill(
                activity, palette.dangerSoft,
                StudioDrawables.withAlpha(palette.danger, 0x40), 1f));
            UiModels.attachPressScale(disc);
            disc.setOnClickListener(v -> cb.onDisconnectActive());
            actions.addView(disc, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 34f)));

            bar.addView(actions, new LinearLayout.LayoutParams(
                compact ? ViewGroup.LayoutParams.MATCH_PARENT : ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        }

        return bar;
    }

    static View makeCircleIconButton(Activity activity,
                                     StudioDrawables.Palette palette,
                                     float sizeDp,
                                     float iconDp,
                                     int fillColor,
                                     int strokeColor,
                                     float strokeDp,
                                     VectorGlyphDrawable.Glyph glyph,
                                     int iconColor,
                                     String contentDesc,
                                     Runnable onTap) {
        return makeCircleIconButton(activity, palette, sizeDp, iconDp,
            fillColor, strokeColor, strokeDp, glyph, iconColor, contentDesc, 0f, onTap);
    }

    static View makeCircleIconButton(Activity activity,
                                     StudioDrawables.Palette palette,
                                     float sizeDp,
                                     float iconDp,
                                     int fillColor,
                                     int strokeColor,
                                     float strokeDp,
                                     VectorGlyphDrawable.Glyph glyph,
                                     int iconColor,
                                     String contentDesc,
                                     float rightMarginDp,
                                     Runnable onTap) {
        final FrameLayout btn = new FrameLayout(activity);
        btn.setClickable(true);
        btn.setFocusable(true);
        btn.setContentDescription(contentDesc);
        btn.setBackground(StudioDrawables.circleButton(activity, fillColor, strokeColor, strokeDp));
        final ImageView iv = UiIcons.glyphImage(activity, glyph, iconColor, iconDp);
        final int px = UiModels.dp(activity, iconDp);
        btn.addView(iv, new FrameLayout.LayoutParams(px, px, Gravity.CENTER));
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, sizeDp), UiModels.dp(activity, sizeDp));
        if (rightMarginDp > 0f) {
            lp.rightMargin = UiModels.dp(activity, rightMarginDp);
        }
        btn.setLayoutParams(lp);
        UiModels.attachPressScale(btn);
        btn.setOnClickListener(v -> onTap.run());
        return btn;
    }

    private static void appendPcCardList(Activity activity,
                                         StudioDrawables.Palette palette,
                                         boolean wide,
                                         LinearLayout content,
                                         List<PcCardItem> list,
                                         Callbacks cb) {
        if (wide) {
            for (int i = 0; i < list.size(); i += 2) {
                final LinearLayout row = new LinearLayout(activity);
                row.setOrientation(LinearLayout.HORIZONTAL);
                row.setGravity(Gravity.TOP);

                final View leftCard = buildPcCard(activity, palette, list.get(i), cb);
                final LinearLayout.LayoutParams leftLp = new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                leftLp.rightMargin = UiModels.dp(activity, 12f);
                row.addView(leftCard, leftLp);

                if (i + 1 < list.size()) {
                    final View rightCard = buildPcCard(activity, palette, list.get(i + 1), cb);
                    row.addView(rightCard, new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
                } else {
                    row.addView(new View(activity), new LinearLayout.LayoutParams(
                        0, UiModels.dp(activity, 1f), 1f));
                }
                content.addView(row, UiModels.bottomMarginLp(activity, 12f));
            }
        } else {
            for (int i = 0; i < list.size(); i++) {
                content.addView(
                    buildPcCard(activity, palette, list.get(i), cb),
                    UiModels.bottomMarginLp(activity, 11f));
            }
        }
    }

    private static View buildMergedCurrentHostCard(Activity activity,
                                                   StudioDrawables.Palette palette,
                                                   boolean wide,
                                                   PcCardItem pc,
                                                   int otherHostCount,
                                                   PcListState state,
                                                   Callbacks cb) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        final int pad = UiModels.dp(activity, wide ? 18f : 15f);
        card.setPadding(pad, pad, pad, pad);
        card.setBackground(StudioDrawables.card(
            activity,
            palette.surface,
            pc.activeSession ? palette.accent : palette.hairline,
            18f,
            pc.activeSession ? 1.5f : 0.8f));

        final LinearLayout topRow = new LinearLayout(activity);
        topRow.setOrientation(LinearLayout.HORIZONTAL);
        topRow.setGravity(Gravity.CENTER_VERTICAL);
        topRow.setClickable(true);
        topRow.setFocusable(true);
        topRow.setOnClickListener(v -> cb.onOpenPcOptions(pc));

        final FrameLayout osBox = new FrameLayout(activity);
        osBox.setBackground(StudioDrawables.card(
            activity, palette.subtle, Color.TRANSPARENT, 14f, 0f));
        final VectorGlyphDrawable.Glyph osGlyph = "macos".equals(pc.os)
            ? VectorGlyphDrawable.Glyph.OS_MAC
            : ("windows".equals(pc.os)
                ? VectorGlyphDrawable.Glyph.OS_WINDOWS
                : VectorGlyphDrawable.Glyph.OS_DESKTOP);
        final int osColor = "windows".equals(pc.os) ? WINDOWS_BRAND_BLUE : palette.ink;
        final ImageView osIcon = UiIcons.glyphImage(activity, osGlyph, osColor, 22f);
        final int osPx = UiModels.dp(activity, 22f);
        osBox.addView(osIcon, new FrameLayout.LayoutParams(osPx, osPx, Gravity.CENTER));
        final LinearLayout.LayoutParams osLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 50f), UiModels.dp(activity, 50f));
        osLp.rightMargin = UiModels.dp(activity, 13f);
        topRow.addView(osBox, osLp);

        final LinearLayout mid = new LinearLayout(activity);
        mid.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout nameRow = new LinearLayout(activity);
        nameRow.setOrientation(LinearLayout.HORIZONTAL);
        nameRow.setGravity(Gravity.CENTER_VERTICAL);

        final TextView nameTv = new TextView(activity);
        nameTv.setText(MobileWorkspaceModel.clampDisplayTitle(pc.name, 26));
        nameTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f);
        nameTv.setTypeface(Typeface.DEFAULT_BOLD);
        nameTv.setTextColor(palette.ink);
        nameTv.setSingleLine(true);
        nameTv.setEllipsize(TextUtils.TruncateAt.END);
        nameRow.addView(nameTv);

        if (pc.activeSession) {
            nameRow.addView(makeSmallBadge(activity, palette, "当前连接",
                palette.positiveSoft, palette.onlineText));
        }
        mid.addView(nameRow, UiModels.bottomMarginLp(activity, 4f));

        final LinearLayout metaRow = new LinearLayout(activity);
        metaRow.setOrientation(LinearLayout.HORIZONTAL);
        metaRow.setGravity(Gravity.CENTER_VERTICAL);

        final TextView chBadge = new TextView(activity);
        chBadge.setText(pc.isUsbIp ? "USB 共享网络" : ("usb".equals(pc.channel) ? "USB" : "LAN"));
        chBadge.setSingleLine(true);
        chBadge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
        chBadge.setTypeface(Typeface.DEFAULT_BOLD);
        chBadge.setTextColor(palette.accentDeep);
        chBadge.setPadding(
            UiModels.dp(activity, 6f), UiModels.dp(activity, 1.5f),
            UiModels.dp(activity, 6f), UiModels.dp(activity, 1.5f));
        chBadge.setBackground(StudioDrawables.card(
            activity, palette.accentSoft, Color.TRANSPARENT, 5f, 0f));
        final LinearLayout.LayoutParams badgeLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        badgeLp.rightMargin = UiModels.dp(activity, 6f);
        metaRow.addView(chBadge, badgeLp);

        final View dot = new View(activity);
        dot.setBackground(StudioDrawables.circleDot(pc.paired ? palette.online : palette.warning));
        final LinearLayout.LayoutParams dLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 6.5f), UiModels.dp(activity, 6.5f));
        dLp.rightMargin = UiModels.dp(activity, 5f);
        metaRow.addView(dot, dLp);

        final TextView statusTv = new TextView(activity);
        statusTv.setText(pc.statusLine + (!TextUtils.isEmpty(pc.addressLine) ? " · " + pc.addressLine : ""));
        statusTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        statusTv.setTextColor(palette.inkSecondary);
        statusTv.setFontFeatureSettings("tnum");
        statusTv.setSingleLine(true);
        statusTv.setEllipsize(TextUtils.TruncateAt.END);
        metaRow.addView(statusTv, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        mid.addView(metaRow);

        topRow.addView(mid, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final ImageView moreIcon = UiIcons.decorativeImage(
            activity, R.drawable.ic_quiet_more, palette.inkSecondary, 18f);
        final LinearLayout.LayoutParams mLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 18f), UiModels.dp(activity, 18f));
        mLp.leftMargin = UiModels.dp(activity, 8f);
        topRow.addView(moreIcon, mLp);
        card.addView(topRow);

        final View div = UiModels.makeHairlineDivider(activity, palette.softHairline, 0.8f);
        final LinearLayout.LayoutParams divLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, UiModels.dp(activity, 0.8f));
        divLp.topMargin = UiModels.dp(activity, 12f);
        divLp.bottomMargin = UiModels.dp(activity, 12f);
        card.addView(div, divLp);

        final LinearLayout actionRow = new LinearLayout(activity);
        actionRow.setOrientation(LinearLayout.HORIZONTAL);
        actionRow.setGravity(Gravity.CENTER_VERTICAL);

        final String ctaText = !TextUtils.isEmpty(state.continueActionLabel)
            ? state.continueActionLabel
            : (state.isPhone ? "选择工作模式" : "扩展副屏");
        final TextView continueBtn = new TextView(activity);
        continueBtn.setText(ctaText);
        continueBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        continueBtn.setTypeface(Typeface.DEFAULT_BOLD);
        continueBtn.setTextColor(palette.accentFg);
        continueBtn.setGravity(Gravity.CENTER);
        continueBtn.setSingleLine(true);
        continueBtn.setEllipsize(TextUtils.TruncateAt.END);
        continueBtn.setPadding(
            UiModels.dp(activity, 16f), 0, UiModels.dp(activity, 16f), 0);
        continueBtn.setBackground(StudioDrawables.accentButton(activity, palette));
        UiIcons.setLeadingCompoundIcon(continueBtn, R.drawable.ic_quiet_play, palette.accentFg, 13f, 6f);
        UiModels.attachPressScale(continueBtn);
        continueBtn.setOnClickListener(v -> cb.onContinueCurrentHost(pc));
        final LinearLayout.LayoutParams cLp = new LinearLayout.LayoutParams(
            0, UiModels.dp(activity, 40f), 1f);
        actionRow.addView(continueBtn, cLp);

        final boolean showDisconnect = LanClientPolicy.shouldShowHeroDisconnectAction(
            pc.channel, pc.activeSession, state.frameReady, state.usbLinkState);

        final TextView switchBtn;
        if (otherHostCount > 0) {
            switchBtn = new TextView(activity);
            switchBtn.setText(state.hostSwitcherExpanded
                ? "收起列表"
                : String.format(Locale.US, "切换电脑 (%d)", otherHostCount));
            switchBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            switchBtn.setTypeface(Typeface.DEFAULT_BOLD);
            switchBtn.setTextColor(palette.ink);
            switchBtn.setGravity(Gravity.CENTER);
            switchBtn.setSingleLine(true);
            switchBtn.setEllipsize(TextUtils.TruncateAt.END);
            switchBtn.setPadding(
                UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f), 0);
            switchBtn.setBackground(StudioDrawables.pill(
                activity, palette.subtle, Color.TRANSPARENT, 0f));
            UiModels.attachPressScale(switchBtn);
            switchBtn.setOnClickListener(v -> cb.onToggleHostSwitcher());
        } else {
            switchBtn = null;
        }

        final TextView disconnectBtn;
        if (showDisconnect) {
            disconnectBtn = new TextView(activity);
            disconnectBtn.setText("AUTHORIZING".equals(state.usbLinkState) ? "停止连接" : "断开");
            disconnectBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            disconnectBtn.setTypeface(Typeface.DEFAULT_BOLD);
            disconnectBtn.setTextColor(palette.danger);
            disconnectBtn.setGravity(Gravity.CENTER);
            disconnectBtn.setSingleLine(true);
            disconnectBtn.setPadding(
                UiModels.dp(activity, 14f), 0, UiModels.dp(activity, 14f), 0);
            disconnectBtn.setBackground(StudioDrawables.pill(
                activity, palette.dangerSoft,
                StudioDrawables.withAlpha(palette.danger, 0x40), 1f));
            UiModels.attachPressScale(disconnectBtn);
            disconnectBtn.setOnClickListener(v -> cb.onDisconnectActive());
        } else {
            disconnectBtn = null;
        }

        if (switchBtn != null && disconnectBtn != null && !wide) {
            card.addView(actionRow);
            final LinearLayout secondaryRow = new LinearLayout(activity);
            secondaryRow.setOrientation(LinearLayout.HORIZONTAL);
            secondaryRow.setGravity(Gravity.CENTER_VERTICAL);
            final LinearLayout.LayoutParams secLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            secLp.topMargin = UiModels.dp(activity, 8f);
            secondaryRow.addView(disconnectBtn, new LinearLayout.LayoutParams(
                0, UiModels.dp(activity, 38f), 1f));
            final LinearLayout.LayoutParams swLp = new LinearLayout.LayoutParams(
                0, UiModels.dp(activity, 38f), 1f);
            swLp.leftMargin = UiModels.dp(activity, 10f);
            secondaryRow.addView(switchBtn, swLp);
            card.addView(secondaryRow, secLp);
        } else {
            if (disconnectBtn != null) {
                final LinearLayout.LayoutParams discLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 40f));
                discLp.leftMargin = UiModels.dp(activity, 10f);
                actionRow.addView(disconnectBtn, discLp);
            }
            if (switchBtn != null) {
                final LinearLayout.LayoutParams sLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 40f));
                sLp.leftMargin = UiModels.dp(activity, 10f);
                actionRow.addView(switchBtn, sLp);
            }
            card.addView(actionRow);
        }
        return card;
    }

    private static View buildHomeModeSection(Activity activity,
                                             StudioDrawables.Palette palette,
                                             boolean wide,
                                             PcListState state,
                                             Callbacks cb) {
        final LinearLayout section = new LinearLayout(activity);
        section.setOrientation(LinearLayout.VERTICAL);

        section.addView(
            buildModeOrderToolbar(
                activity, palette, "直达工作模式",
                state.modeReorderActive, state.modeOrderCustomized, cb),
            UiModels.bottomMarginLp(activity, 10f));

        final List<ModeSpec> modes = buildOrderedModeSpecs(
            state.orderedModeIds, state.isPhone, state.hostSupportsMirror, state.hostSupportsStylus,
            true);

        if (state.modeReorderActive || !wide) {
            for (int i = 0; i < modes.size(); i++) {
                final ModeSpec mode = modes.get(i);
                section.addView(
                    buildModeListRow(activity, palette, mode,
                        state.hostConnected && TextUtils.equals(state.activeModeId, mode.id),
                        state.modeReorderActive, i, modes.size(), cb),
                    UiModels.bottomMarginLp(activity, 9f));
            }
        } else {
            final int cols = 2;
            for (int i = 0; i < modes.size(); i += cols) {
                final LinearLayout row = new LinearLayout(activity);
                row.setOrientation(LinearLayout.HORIZONTAL);
                for (int c = 0; c < cols; c++) {
                    final int idx = i + c;
                    final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                    if (c + 1 < cols) {
                        lp.rightMargin = UiModels.dp(activity, 10f);
                    }
                    if (idx < modes.size()) {
                        final ModeSpec mode = modes.get(idx);
                        row.addView(
                            buildModeListRow(activity, palette, mode,
                                state.hostConnected && TextUtils.equals(state.activeModeId, mode.id),
                                false, idx, modes.size(), cb), lp);
                    } else {
                        row.addView(new View(activity), lp);
                    }
                }
                section.addView(row, UiModels.bottomMarginLp(activity, 10f));
            }
        }

        // Tablet shows Vibe Coding quick entry prominently right under ordered mode cards
        if (!containsModeId(modes, MobileWorkspaceModel.ENTRY_VIBE_CODING)) {
            section.addView(buildVibeCodingQuickEntryCard(activity, palette, !wide, cb));
        }

        return section;
    }

    private static View buildModeOrderToolbar(Activity activity,
                                              StudioDrawables.Palette palette,
                                              String heading,
                                              boolean reorderActive,
                                              boolean customized,
                                              Callbacks cb) {
        final LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(UiModels.dp(activity, 2f), 0, UiModels.dp(activity, 2f), 0);

        final TextView title = new TextView(activity);
        title.setText(heading);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.inkSecondary);
        bar.addView(title, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        if (customized || reorderActive) {
            final TextView resetBtn = new TextView(activity);
            resetBtn.setText("恢复默认");
            resetBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            resetBtn.setTypeface(Typeface.DEFAULT_BOLD);
            resetBtn.setTextColor(palette.inkSecondary);
            resetBtn.setGravity(Gravity.CENTER);
            resetBtn.setPadding(UiModels.dp(activity, 10f), 0, UiModels.dp(activity, 10f), 0);
            resetBtn.setBackground(StudioDrawables.pill(
                activity, palette.subtle, Color.TRANSPARENT, 0f));
            UiModels.attachPressScale(resetBtn);
            resetBtn.setOnClickListener(v -> cb.onResetModeOrder());
            final LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 28f));
            rLp.rightMargin = UiModels.dp(activity, 8f);
            bar.addView(resetBtn, rLp);
        }

        final TextView reorderBtn = new TextView(activity);
        reorderBtn.setText(reorderActive ? "完成排序" : "调整顺序");
        reorderBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        reorderBtn.setTypeface(Typeface.DEFAULT_BOLD);
        reorderBtn.setTextColor(reorderActive ? palette.accentFg : palette.accentDeep);
        reorderBtn.setGravity(Gravity.CENTER);
        reorderBtn.setPadding(UiModels.dp(activity, 11f), 0, UiModels.dp(activity, 11f), 0);
        reorderBtn.setBackground(StudioDrawables.pill(
            activity,
            reorderActive ? palette.accent : palette.accentSoft,
            Color.TRANSPARENT, 0f));
        UiModels.attachPressScale(reorderBtn);
        reorderBtn.setOnClickListener(v -> cb.onToggleModeReorder());
        bar.addView(reorderBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 28f)));

        return bar;
    }

    private static View buildVibeCodingQuickEntryCard(Activity activity,
                                                      StudioDrawables.Palette palette,
                                                      boolean compact,
                                                      Callbacks cb) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.HORIZONTAL);
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setClickable(true);
        card.setFocusable(true);
        card.setPadding(
            UiModels.dp(activity, 14f), UiModels.dp(activity, compact ? 12f : 13f),
            UiModels.dp(activity, 14f), UiModels.dp(activity, compact ? 12f : 13f));
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.accentBorder, 16f, 1.0f));

        final FrameLayout iconBox = new FrameLayout(activity);
        iconBox.setBackground(makeModeCoverGradient(activity, 0xFF2563EB, 0xFF06B6D4, 13f, 13f));
        final ImageView icon = UiIcons.decorativeImage(
            activity, R.drawable.ic_quiet_keyboard, Color.WHITE, 21f);
        final int px = UiModels.dp(activity, 21f);
        iconBox.addView(icon, new FrameLayout.LayoutParams(px, px, Gravity.CENTER));
        final LinearLayout.LayoutParams boxLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 46f), UiModels.dp(activity, 46f));
        boxLp.rightMargin = UiModels.dp(activity, 13f);
        card.addView(iconBox, boxLp);

        final LinearLayout col = new LinearLayout(activity);
        col.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout titleRow = new LinearLayout(activity);
        titleRow.setOrientation(LinearLayout.HORIZONTAL);
        titleRow.setGravity(Gravity.CENTER_VERTICAL);

        final TextView title = new TextView(activity);
        title.setText(MobileWorkspaceModel.VIBE_CODING_TITLE);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.ink);
        titleRow.addView(title);
        titleRow.addView(makeSmallBadge(activity, palette, "快捷入口",
            palette.accentSoft, palette.accentDeep));
        col.addView(titleRow, UiModels.bottomMarginLp(activity, 3f));

        final TextView sub = new TextView(activity);
        sub.setText("语音 + AI 快捷键 + 触控板 · 直达 Vibe 布局");
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        sub.setTextColor(palette.inkSecondary);
        sub.setSingleLine(true);
        sub.setEllipsize(TextUtils.TruncateAt.END);
        col.addView(sub);
        card.addView(col, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final ImageView chev = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.CHEVRON_RIGHT, palette.accentDeep, 17f);
        card.addView(chev, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 17f), UiModels.dp(activity, 17f)));

        UiModels.attachPressScale(card);
        card.setOnClickListener(v -> cb.onSelectVibeCodingQuickEntry());
        return card;
    }

    private static List<ModeSpec> buildOrderedModeSpecs(List<String> orderedIds,
                                                        boolean isPhone,
                                                        boolean supportsMirror,
                                                        boolean supportsStylus,
                                                        boolean includeInputShareGated) {
        final List<String> ids = (orderedIds != null && !orderedIds.isEmpty())
            ? orderedIds
            : MobileWorkspaceModel.defaultModeOrder(isPhone);
        final List<ModeSpec> out = new ArrayList<>(ids.size());
        for (int i = 0; i < ids.size(); i++) {
            final String id = ids.get(i);
            if (isPhone && MobileWorkspaceModel.MODE_DRAWING_TABLET.equals(id)) {
                continue;
            }
            if (MobileWorkspaceModel.MODE_EXTEND_DISPLAY.equals(id)) {
                out.add(new ModeSpec(
                    id, "扩展副屏", "把平板变成电脑的第二块屏幕",
                    VectorGlyphDrawable.Glyph.MODE_EXTEND,
                    0xFF1D4ED8, 0xFF38BDF8, true, false, false));
            } else if (MobileWorkspaceModel.MODE_MIRROR_DISPLAY.equals(id)) {
                out.add(new ModeSpec(
                    id, "镜像主屏", "同步显示电脑屏幕",
                    VectorGlyphDrawable.Glyph.MODE_MIRROR,
                    0xFF0F766E, 0xFF2DD4BF, supportsMirror, false, false));
            } else if (MobileWorkspaceModel.MODE_DRAWING_TABLET.equals(id)) {
                out.add(new ModeSpec(
                    id, "数位板", "在平板上用笔，在电脑上看画面",
                    VectorGlyphDrawable.Glyph.MODE_TABLET,
                    0xFF7C3AED, 0xFFEC4899, supportsStylus, false, false));
            } else if (MobileWorkspaceModel.MODE_KEYBOARD_TRACKPAD.equals(id)) {
                out.add(new ModeSpec(
                    id, "键盘与触控板", "用手机或平板操控电脑",
                    VectorGlyphDrawable.Glyph.MODE_TRACKPAD,
                    0xFFB45309, 0xFFF59E0B, true, false, false));
            } else if (MobileWorkspaceModel.ENTRY_VIBE_CODING.equals(id)) {
                out.add(new ModeSpec(
                    id, MobileWorkspaceModel.VIBE_CODING_TITLE,
                    "语音 + AI 快捷键 + 触控板 · 直达 Vibe 布局",
                    VectorGlyphDrawable.Glyph.MODE_TRACKPAD,
                    0xFF2563EB, 0xFF06B6D4, true, true, false));
            } else if (MobileWorkspaceModel.MODE_INPUT_SHARE.equals(id) && includeInputShareGated) {
                out.add(new ModeSpec(
                    id, "键鼠共享", "用电脑键鼠操控平板 · 需独立授权与验证",
                    VectorGlyphDrawable.Glyph.CAT_CONNECT,
                    0xFF475569, 0xFF64748B, false, false, true));
            }
        }
        return out;
    }

    private static boolean containsModeId(List<ModeSpec> modes, String id) {
        for (int i = 0; i < modes.size(); i++) {
            if (TextUtils.equals(modes.get(i).id, id)) {
                return true;
            }
        }
        return false;
    }

    private static View makeSmallBadge(Activity activity,
                                       StudioDrawables.Palette palette,
                                       String text,
                                       int bgColor,
                                       int fgColor) {
        final TextView tv = new TextView(activity);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(fgColor);
        tv.setSingleLine(true);
        tv.setPadding(
            UiModels.dp(activity, 6.5f), UiModels.dp(activity, 1.5f),
            UiModels.dp(activity, 6.5f), UiModels.dp(activity, 1.5f));
        tv.setBackground(StudioDrawables.pill(activity, bgColor, Color.TRANSPARENT, 0f));
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.leftMargin = UiModels.dp(activity, 6f);
        tv.setLayoutParams(lp);
        return tv;
    }

    private static View makeSmallIconButton(Activity activity,
                                            StudioDrawables.Palette palette,
                                            int drawableRes,
                                            int iconColor,
                                            String contentDesc,
                                            boolean enabled,
                                            Runnable onTap) {
        final FrameLayout btn = new FrameLayout(activity);
        btn.setContentDescription(contentDesc);
        btn.setClickable(enabled);
        btn.setFocusable(enabled);
        btn.setEnabled(enabled);
        btn.setAlpha(enabled ? 1f : 0.35f);
        btn.setBackground(StudioDrawables.circleButton(
            activity, palette.subtle, palette.hairline, 0.8f));
        final ImageView iv = UiIcons.decorativeImage(activity, drawableRes, iconColor, 15f);
        final int px = UiModels.dp(activity, 15f);
        btn.addView(iv, new FrameLayout.LayoutParams(px, px, Gravity.CENTER));
        if (enabled) {
            UiModels.attachPressScale(btn);
            btn.setOnClickListener(v -> onTap.run());
        }
        return btn;
    }

    private static LinearLayout.LayoutParams topMarginLp(Activity activity, float topDp) {
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = UiModels.dp(activity, topDp);
        return lp;
    }

    private static final class ModeSpec {
        final String id;
        final String title;
        final String subtitle;
        final VectorGlyphDrawable.Glyph glyph;
        final int colorStart;
        final int colorEnd;
        final boolean available;
        final boolean quickEntry;
        final boolean gated;

        ModeSpec(String id, String title, String subtitle,
                 VectorGlyphDrawable.Glyph glyph,
                 int colorStart, int colorEnd, boolean available,
                 boolean quickEntry, boolean gated) {
            this.id = id;
            this.title = title;
            this.subtitle = subtitle;
            this.glyph = glyph;
            this.colorStart = colorStart;
            this.colorEnd = colorEnd;
            this.available = available;
            this.quickEntry = quickEntry;
            this.gated = gated;
        }
    }
}
