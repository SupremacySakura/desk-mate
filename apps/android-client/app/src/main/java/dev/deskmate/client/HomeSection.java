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
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * 1:1 Moonlight V+ Home (PcListPageV2) and PC Mode Grid (AppListPageV2)
 * with Oink quiet-neutral + accent styling and zero bottom Tab bar.
 */
final class HomeSection {
    interface Callbacks {
        void onOpenDiagnostics();
        void onOpenLanManualConnect();
        void onOpenSettings();
        void onRefreshHosts();
        void onOpenPcModes(PcCardItem pc);
        void onQuickLaunchPc(PcCardItem pc);
        void onOpenPcOptions(PcCardItem pc);
        void onBackFromModes();
        void onToggleModesViewStyle();
        void onSelectWorkMode(String modeId);
        void onDisconnectActive();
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

        PcCardItem(String id, String name, String os, String channel,
                   String ip, int port, String fingerprint,
                   boolean online, boolean paired, boolean activeSession,
                   String addressLine, String statusLine, boolean isRecentRecord) {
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
        }
    }

    static final class PcListState {
        final List<PcCardItem> pcs = new ArrayList<>();
        int onlineCount;
        int totalCount;
    }

    static final class ModesState {
        String pcName = "桌伴电脑主机";
        String activeModeId = "";
        String activeTransport = "none"; // "usb" | "lan" | "none"
        String refreshSummary = "自动";
        boolean threeFingerEnabled = true;
        boolean macFourFingerEnabled = true;
        boolean gridLayout = true;
        boolean connected;
        boolean hostSupportsMirror = true;
        boolean hostSupportsStylus = true;
        boolean isPhone;
    }

    private HomeSection() {}

    /**
     * Builds the full-height Home screen (PcListPageV2) with topbar, scrollable
     * responsive PC list/grid, and pinned 3-circle Moonlight V+ BottomBar.
     */
    static View buildPcListScreen(Activity activity,
                                  StudioDrawables.Palette palette,
                                  boolean wide,
                                  PcListState state,
                                  Callbacks cb) {
        final FrameLayout shell = new FrameLayout(activity);
        shell.setBackgroundColor(palette.canvas);

        final ScrollView scroll = new ScrollView(activity);
        scroll.setFillViewport(true);
        scroll.setVerticalScrollBarEnabled(false);

        final LinearLayout content = new LinearLayout(activity);
        content.setOrientation(LinearLayout.VERTICAL);
        final int padH = UiModels.dp(activity, wide ? 24f : 16f);
        content.setPadding(padH, UiModels.dp(activity, 14f), padH, UiModels.dp(activity, 108f));

        // 1. Topbar
        content.addView(buildHomeTopBar(activity, palette, state, cb),
            UiModels.bottomMarginLp(activity, 18f));

        // 2. PC Cards (wide >= 600dp: 2-col grid; phone: 1-col list)
        if (state.pcs.isEmpty()) {
            content.addView(buildEmptyPcCard(activity, palette, cb));
        } else if (wide) {
            for (int i = 0; i < state.pcs.size(); i += 2) {
                final LinearLayout row = new LinearLayout(activity);
                row.setOrientation(LinearLayout.HORIZONTAL);
                final View leftCard = buildPcCard(activity, palette, state.pcs.get(i), cb);
                final LinearLayout.LayoutParams leftLp = new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
                leftLp.rightMargin = UiModels.dp(activity, 12f);
                row.addView(leftCard, leftLp);

                if (i + 1 < state.pcs.size()) {
                    final View rightCard = buildPcCard(activity, palette, state.pcs.get(i + 1), cb);
                    row.addView(rightCard, new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
                } else {
                    row.addView(new View(activity), new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
                }
                content.addView(row, UiModels.bottomMarginLp(activity, 12f));
            }
        } else {
            for (int i = 0; i < state.pcs.size(); i++) {
                content.addView(
                    buildPcCard(activity, palette, state.pcs.get(i), cb),
                    UiModels.bottomMarginLp(activity, 10f));
            }
        }

        final FrameLayout centerWrap = new FrameLayout(activity);
        final FrameLayout.LayoutParams contentLp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.CENTER_HORIZONTAL);
        if (DeviceLayout.windowWidthDp(activity) > 960f) {
            contentLp.width = UiModels.dp(activity, 960f);
        }
        centerWrap.addView(content, contentLp);
        scroll.addView(centerWrap, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        shell.addView(scroll, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // 3. Bottom centered 3-circle BottomBar (Refresh / Accent + FAB / Status)
        final View bottomBar = buildBottomBar(activity, palette, cb);
        final FrameLayout.LayoutParams botLp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        botLp.bottomMargin = UiModels.dp(activity, 20f);
        shell.addView(bottomBar, botLp);

        return shell;
    }

    private static View buildHomeTopBar(Activity activity,
                                        StudioDrawables.Palette palette,
                                        PcListState state,
                                        Callbacks cb) {
        final LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);

        // 44dp rounded app icon square
        final FrameLayout appBox = new FrameLayout(activity);
        appBox.setBackground(StudioDrawables.card(
            activity, palette.inv, Color.TRANSPARENT, 13f, 0f));
        final ImageView logo = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.APP_LOGO, palette.onInv, 22f);
        final int logoPx = UiModels.dp(activity, 22f);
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
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 21f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setLetterSpacing(-0.02f);
        title.setTextColor(palette.ink);
        titleCol.addView(title);

        final LinearLayout countRow = new LinearLayout(activity);
        countRow.setOrientation(LinearLayout.HORIZONTAL);
        countRow.setGravity(Gravity.CENTER_VERTICAL);

        final View dot = new View(activity);
        dot.setBackground(StudioDrawables.circleDot(
            state.onlineCount > 0 ? palette.online : palette.offline));
        final LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 7f), UiModels.dp(activity, 7f));
        dotLp.rightMargin = UiModels.dp(activity, 6f);
        countRow.addView(dot, dotLp);

        final TextView countTv = new TextView(activity);
        countTv.setText(String.format(Locale.US, "%d 在线 / %d 台电脑",
            state.onlineCount, state.totalCount));
        countTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        countTv.setTextColor(palette.inkSecondary);
        countTv.setFontFeatureSettings("tnum");
        countRow.addView(countTv);
        titleCol.addView(countRow);

        bar.addView(titleCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        // Right 3 x 42dp circle buttons: Status / LAN Pair / Settings
        bar.addView(makeCircleIconButton(activity, palette, 42f, 18f,
            palette.surface, palette.hairline, 0.8f,
            VectorGlyphDrawable.Glyph.STATUS_PULSE, palette.ink, "连接状态",
            8f, cb::onOpenDiagnostics));

        bar.addView(makeCircleIconButton(activity, palette, 42f, 18f,
            palette.surface, palette.hairline, 0.8f,
            VectorGlyphDrawable.Glyph.KEY_PAIR, palette.ink, "局域网配对",
            8f, cb::onOpenLanManualConnect));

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
        final int pad = UiModels.dp(activity, 14f);
        card.setPadding(pad, pad, pad, pad);
        card.setBackground(StudioDrawables.card(
            activity,
            palette.surface,
            pc.activeSession ? palette.accent : palette.hairline,
            16f,
            pc.activeSession ? 1.8f : 0.8f));

        // Left: 52dp OS square (14dp radius)
        final FrameLayout osBox = new FrameLayout(activity);
        osBox.setBackground(StudioDrawables.card(
            activity,
            pc.activeSession ? palette.accentSoft : palette.subtle,
            Color.TRANSPARENT, 14f, 0f));
        final VectorGlyphDrawable.Glyph osGlyph = "macos".equals(pc.os)
            ? VectorGlyphDrawable.Glyph.OS_MAC
            : ("windows".equals(pc.os)
                ? VectorGlyphDrawable.Glyph.OS_WINDOWS
                : VectorGlyphDrawable.Glyph.OS_DESKTOP);
        final ImageView osIcon = UiIcons.glyphImage(
            activity, osGlyph, pc.activeSession ? palette.accentDeep : palette.ink, 24f);
        final int osPx = UiModels.dp(activity, 24f);
        osBox.addView(osIcon, new FrameLayout.LayoutParams(osPx, osPx, Gravity.CENTER));
        final LinearLayout.LayoutParams osLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 52f), UiModels.dp(activity, 52f));
        osLp.rightMargin = UiModels.dp(activity, 13f);
        card.addView(osBox, osLp);

        // Middle: name + USB/LAN badge, address/latency, pulse dot + status
        final LinearLayout mid = new LinearLayout(activity);
        mid.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout nameRow = new LinearLayout(activity);
        nameRow.setOrientation(LinearLayout.HORIZONTAL);
        nameRow.setGravity(Gravity.CENTER_VERTICAL);

        final TextView nameTv = new TextView(activity);
        nameTv.setText(pc.name);
        nameTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.5f);
        nameTv.setTypeface(Typeface.DEFAULT_BOLD);
        nameTv.setTextColor(palette.ink);
        nameTv.setSingleLine(true);
        nameTv.setEllipsize(TextUtils.TruncateAt.END);
        final LinearLayout.LayoutParams nameLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        nameLp.rightMargin = UiModels.dp(activity, 6f);
        nameRow.addView(nameTv, nameLp);

        final TextView chBadge = new TextView(activity);
        chBadge.setText("usb".equals(pc.channel) ? "USB" : "LAN");
        chBadge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        chBadge.setTypeface(Typeface.DEFAULT_BOLD);
        chBadge.setTextColor(pc.online ? palette.accentDeep : palette.inkMuted);
        chBadge.setPadding(
            UiModels.dp(activity, 7f), UiModels.dp(activity, 2f),
            UiModels.dp(activity, 7f), UiModels.dp(activity, 2f));
        chBadge.setBackground(StudioDrawables.pill(
            activity, pc.online ? palette.accentSoft : palette.subtle, Color.TRANSPARENT, 0f));
        nameRow.addView(chBadge);
        mid.addView(nameRow, UiModels.bottomMarginLp(activity, 3f));

        if (!pc.addressLine.isEmpty()) {
            final TextView addrTv = new TextView(activity);
            addrTv.setText(pc.addressLine);
            addrTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            addrTv.setTextColor(palette.inkSecondary);
            addrTv.setFontFeatureSettings("tnum");
            addrTv.setSingleLine(true);
            addrTv.setEllipsize(TextUtils.TruncateAt.END);
            mid.addView(addrTv, UiModels.bottomMarginLp(activity, 4f));
        }

        final LinearLayout stRow = new LinearLayout(activity);
        stRow.setOrientation(LinearLayout.HORIZONTAL);
        stRow.setGravity(Gravity.CENTER_VERTICAL);

        final int dotColor = pc.online
            ? (pc.paired ? palette.online : palette.warning)
            : palette.offline;
        final View dot = new View(activity);
        dot.setBackground(StudioDrawables.circleDot(dotColor));
        final LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 7f), UiModels.dp(activity, 7f));
        dotLp.rightMargin = UiModels.dp(activity, 6f);
        stRow.addView(dot, dotLp);

        final TextView stTv = new TextView(activity);
        stTv.setText(pc.statusLine);
        stTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        stTv.setTextColor(pc.online && pc.paired ? palette.onlineText : palette.inkMuted);
        stTv.setSingleLine(true);
        stTv.setEllipsize(TextUtils.TruncateAt.END);
        stRow.addView(stTv);
        mid.addView(stRow);

        final LinearLayout.LayoutParams midLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        midLp.rightMargin = UiModels.dp(activity, 10f);
        card.addView(mid, midLp);

        // Right: 44dp circle quick-launch button for online paired, or chevron '>'
        if (pc.online && pc.paired) {
            final View playBtn = makeCircleIconButton(
                activity, palette, 44f, 18f,
                palette.accent, Color.TRANSPARENT, 0f,
                VectorGlyphDrawable.Glyph.PLAY, palette.accentFg, "快速进入",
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
                                         Callbacks cb) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setGravity(Gravity.CENTER_HORIZONTAL);
        card.setPadding(
            UiModels.dp(activity, 24f), UiModels.dp(activity, 32f),
            UiModels.dp(activity, 24f), UiModels.dp(activity, 28f));
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 16f, 0.8f));

        final FrameLayout iconBox = new FrameLayout(activity);
        iconBox.setBackground(StudioDrawables.card(
            activity, palette.subtle, Color.TRANSPARENT, 14f, 0f));
        final ImageView icon = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.OS_DESKTOP, palette.inkMuted, 26f);
        final int px = UiModels.dp(activity, 26f);
        iconBox.addView(icon, new FrameLayout.LayoutParams(px, px, Gravity.CENTER));
        final LinearLayout.LayoutParams boxLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 56f), UiModels.dp(activity, 56f));
        boxLp.bottomMargin = UiModels.dp(activity, 14f);
        card.addView(iconBox, boxLp);

        final TextView title = new TextView(activity);
        title.setText("等待连接电脑");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.ink);
        final LinearLayout.LayoutParams tLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tLp.bottomMargin = UiModels.dp(activity, 6f);
        card.addView(title, tLp);

        final TextView sub = new TextView(activity);
        sub.setText("插入 USB 数据线，或点击下方 + 输入局域网 6 位配对码");
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        sub.setTextColor(palette.inkSecondary);
        sub.setGravity(Gravity.CENTER);
        final LinearLayout.LayoutParams sLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        sLp.bottomMargin = UiModels.dp(activity, 16f);
        card.addView(sub, sLp);

        final TextView addBtn = new TextView(activity);
        addBtn.setText("局域网配对电脑");
        addBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        addBtn.setTypeface(Typeface.DEFAULT_BOLD);
        addBtn.setTextColor(palette.accentFg);
        addBtn.setGravity(Gravity.CENTER);
        addBtn.setPadding(
            UiModels.dp(activity, 20f), 0,
            UiModels.dp(activity, 20f), 0);
        addBtn.setBackground(StudioDrawables.accentButton(activity, palette));
        addBtn.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 40f)));
        UiModels.attachPressScale(addBtn);
        addBtn.setOnClickListener(v -> cb.onOpenLanManualConnect());
        card.addView(addBtn);
        return card;
    }

    private static View buildBottomBar(Activity activity,
                                       StudioDrawables.Palette palette,
                                       Callbacks cb) {
        final LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(
            UiModels.dp(activity, 12f), UiModels.dp(activity, 8f),
            UiModels.dp(activity, 12f), UiModels.dp(activity, 8f));
        bar.setBackground(StudioDrawables.pill(
            activity, palette.cardSolid, palette.hairline, 0.8f));
        bar.setElevation(UiModels.dp(activity, 6f));

        // Left: 44dp refresh
        final View refreshBtn = makeCircleIconButton(
            activity, palette, 44f, 19f,
            palette.botCircle, Color.TRANSPARENT, 0f,
            VectorGlyphDrawable.Glyph.REFRESH, palette.ink, "刷新电脑列表",
            cb::onRefreshHosts);
        final LinearLayout.LayoutParams leftLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 44f), UiModels.dp(activity, 44f));
        leftLp.rightMargin = UiModels.dp(activity, 14f);
        bar.addView(refreshBtn, leftLp);

        // Center: 56dp accent + FAB
        final View addFab = makeCircleIconButton(
            activity, palette, 56f, 24f,
            palette.accent, Color.TRANSPARENT, 0f,
            VectorGlyphDrawable.Glyph.PLUS, palette.accentFg, "添加局域网电脑",
            cb::onOpenLanManualConnect);
        addFab.setElevation(UiModels.dp(activity, 4f));
        final LinearLayout.LayoutParams fabLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 56f), UiModels.dp(activity, 56f));
        fabLp.rightMargin = UiModels.dp(activity, 14f);
        bar.addView(addFab, fabLp);

        // Right: 44dp status
        final View statusBtn = makeCircleIconButton(
            activity, palette, 44f, 19f,
            palette.botCircle, Color.TRANSPARENT, 0f,
            VectorGlyphDrawable.Glyph.STATUS_PULSE, palette.ink, "连接状态",
            cb::onOpenDiagnostics);
        bar.addView(statusBtn, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 44f), UiModels.dp(activity, 44f)));

        return bar;
    }

    /**
     * Builds the PC Mode Grid page (AppListPageV2 style):
     * Topbar (<- + PC name/count + grid/list toggle + settings),
     * 4 cover mode cards (wide 4 cols / phone 2 cols, 16dp radius, running 2dp accent border),
     * and bottom transport & gesture status bar.
     */
    static View buildPcModesScreen(Activity activity,
                                   StudioDrawables.Palette palette,
                                   boolean wide,
                                   ModesState state,
                                   Callbacks cb) {
        final LinearLayout root = new LinearLayout(activity);
        root.setOrientation(LinearLayout.VERTICAL);
        final int padH = UiModels.dp(activity, wide ? 24f : 16f);
        root.setPadding(padH, UiModels.dp(activity, 12f), padH, UiModels.dp(activity, 28f));

        // 1. Topbar
        root.addView(buildModesTopBar(activity, palette, state, cb),
            UiModels.bottomMarginLp(activity, 18f));

        // 2. 4 Mode cards
        final ModeSpec[] modes = {
            new ModeSpec(UiModels.WORK_MODE_EXTEND_DISPLAY, "扩展副屏",
                "独立桌面空间", VectorGlyphDrawable.Glyph.MODE_EXTEND, true),
            new ModeSpec(UiModels.WORK_MODE_MIRROR_DISPLAY, "镜像主屏",
                "同步主屏演示", VectorGlyphDrawable.Glyph.MODE_MIRROR, state.hostSupportsMirror),
            new ModeSpec(UiModels.WORK_MODE_DRAWING_TABLET, "数位屏画板",
                "压感倾斜手写", VectorGlyphDrawable.Glyph.MODE_TABLET,
                !state.isPhone && state.hostSupportsStylus),
            new ModeSpec(UiModels.WORK_MODE_KEYBOARD_TRACKPAD, "无线触控板",
                "键鼠多指手势", VectorGlyphDrawable.Glyph.MODE_TRACKPAD, true)
        };

        if (!state.gridLayout) {
            for (int i = 0; i < modes.length; i++) {
                root.addView(
                    buildModeListRow(activity, palette, modes[i],
                        TextUtils.equals(state.activeModeId, modes[i].id), cb),
                    UiModels.bottomMarginLp(activity, 10f));
            }
        } else {
            final int cols = wide ? 4 : 2;
            for (int i = 0; i < modes.length; i += cols) {
                final LinearLayout row = new LinearLayout(activity);
                row.setOrientation(LinearLayout.HORIZONTAL);
                for (int c = 0; c < cols; c++) {
                    final int idx = i + c;
                    final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
                    if (c + 1 < cols) {
                        lp.rightMargin = UiModels.dp(activity, 10f);
                    }
                    if (idx < modes.length) {
                        row.addView(buildModeCoverCard(
                            activity, palette, modes[idx],
                            TextUtils.equals(state.activeModeId, modes[idx].id), cb), lp);
                    } else {
                        row.addView(new View(activity), lp);
                    }
                }
                root.addView(row, UiModels.bottomMarginLp(activity, 12f));
            }
        }

        // 3. Bottom transport & gesture status bar
        root.addView(buildTransportGestureBar(activity, palette, state, cb));

        final FrameLayout wrap = new FrameLayout(activity);
        final FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.CENTER_HORIZONTAL);
        if (DeviceLayout.windowWidthDp(activity) > 960f) {
            lp.width = UiModels.dp(activity, 960f);
        }
        wrap.addView(root, lp);
        return wrap;
    }

    private static View buildModesTopBar(Activity activity,
                                         StudioDrawables.Palette palette,
                                         ModesState state,
                                         Callbacks cb) {
        final LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);

        final View backBtn = makeCircleIconButton(
            activity, palette, 36f, 18f,
            palette.surface, palette.hairline, 0.8f,
            VectorGlyphDrawable.Glyph.BACK, palette.ink, "返回",
            cb::onBackFromModes);
        final LinearLayout.LayoutParams backLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 36f), UiModels.dp(activity, 36f));
        backLp.rightMargin = UiModels.dp(activity, 12f);
        bar.addView(backBtn, backLp);

        final LinearLayout titleCol = new LinearLayout(activity);
        titleCol.setOrientation(LinearLayout.VERTICAL);

        final TextView title = new TextView(activity);
        title.setText(state.pcName);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 19f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.ink);
        title.setSingleLine(true);
        title.setEllipsize(TextUtils.TruncateAt.END);
        titleCol.addView(title);

        final TextView sub = new TextView(activity);
        sub.setText("4 个副屏模式");
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        sub.setTextColor(palette.inkMuted);
        titleCol.addView(sub);

        bar.addView(titleCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        bar.addView(makeCircleIconButton(
            activity, palette, 36f, 17f,
            palette.surface, palette.hairline, 0.8f,
            state.gridLayout ? VectorGlyphDrawable.Glyph.LIST : VectorGlyphDrawable.Glyph.GRID,
            palette.ink, "切换视图",
            8f, cb::onToggleModesViewStyle));

        bar.addView(makeCircleIconButton(
            activity, palette, 36f, 17f,
            palette.surface, palette.hairline, 0.8f,
            VectorGlyphDrawable.Glyph.GEAR, palette.ink, "设置",
            0f, cb::onOpenSettings));

        return bar;
    }

    private static View buildModeCoverCard(Activity activity,
                                           StudioDrawables.Palette palette,
                                           ModeSpec mode,
                                           boolean running,
                                           Callbacks cb) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setClickable(mode.available);
        card.setFocusable(mode.available);
        card.setAlpha(mode.available ? 1f : 0.55f);
        card.setPadding(
            UiModels.dp(activity, 14f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 14f), UiModels.dp(activity, 14f));
        card.setBackground(StudioDrawables.card(
            activity,
            palette.surface,
            running ? palette.accent : palette.hairline,
            16f,
            running ? 2.0f : 0.8f));

        // Cover visual block
        final FrameLayout cover = new FrameLayout(activity);
        cover.setBackground(StudioDrawables.card(
            activity, running ? palette.accentSoft : palette.subtle,
            Color.TRANSPARENT, 12f, 0f));
        final ImageView glyph = UiIcons.glyphImage(
            activity, mode.glyph, running ? palette.accentDeep : palette.ink, 30f);
        final int gPx = UiModels.dp(activity, 30f);
        cover.addView(glyph, new FrameLayout.LayoutParams(gPx, gPx, Gravity.CENTER));

        if (running) {
            final TextView pill = new TextView(activity);
            pill.setText("● 运行中");
            pill.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
            pill.setTypeface(Typeface.DEFAULT_BOLD);
            pill.setTextColor(palette.accentFg);
            pill.setPadding(
                UiModels.dp(activity, 8f), UiModels.dp(activity, 3f),
                UiModels.dp(activity, 8f), UiModels.dp(activity, 3f));
            pill.setBackground(StudioDrawables.pill(
                activity, palette.accent, Color.TRANSPARENT, 0f));
            final FrameLayout.LayoutParams pillLp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.TOP | Gravity.END);
            pillLp.topMargin = UiModels.dp(activity, 8f);
            pillLp.rightMargin = UiModels.dp(activity, 8f);
            cover.addView(pill, pillLp);
        }

        final LinearLayout.LayoutParams coverLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, UiModels.dp(activity, 88f));
        coverLp.bottomMargin = UiModels.dp(activity, 12f);
        card.addView(cover, coverLp);

        final TextView title = new TextView(activity);
        title.setText(mode.title);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.ink);
        title.setSingleLine(true);
        card.addView(title, UiModels.bottomMarginLp(activity, 3f));

        final TextView sub = new TextView(activity);
        sub.setText(mode.available ? mode.subtitle : "当前设备暂不支持");
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        sub.setTextColor(palette.inkSecondary);
        sub.setSingleLine(true);
        card.addView(sub);

        if (mode.available) {
            UiModels.attachPressScale(card);
            card.setOnClickListener(v -> cb.onSelectWorkMode(mode.id));
        }
        return card;
    }

    private static View buildModeListRow(Activity activity,
                                         StudioDrawables.Palette palette,
                                         ModeSpec mode,
                                         boolean running,
                                         Callbacks cb) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setClickable(mode.available);
        row.setFocusable(mode.available);
        row.setAlpha(mode.available ? 1f : 0.55f);
        row.setPadding(
            UiModels.dp(activity, 14f), UiModels.dp(activity, 12f),
            UiModels.dp(activity, 14f), UiModels.dp(activity, 12f));
        row.setBackground(StudioDrawables.card(
            activity, palette.surface,
            running ? palette.accent : palette.hairline,
            16f, running ? 2.0f : 0.8f));

        final FrameLayout box = new FrameLayout(activity);
        box.setBackground(StudioDrawables.card(
            activity, running ? palette.accentSoft : palette.subtle,
            Color.TRANSPARENT, 12f, 0f));
        final ImageView glyph = UiIcons.glyphImage(
            activity, mode.glyph, running ? palette.accentDeep : palette.ink, 22f);
        final int px = UiModels.dp(activity, 22f);
        box.addView(glyph, new FrameLayout.LayoutParams(px, px, Gravity.CENTER));
        final LinearLayout.LayoutParams bLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 44f), UiModels.dp(activity, 44f));
        bLp.rightMargin = UiModels.dp(activity, 12f);
        row.addView(box, bLp);

        final LinearLayout col = new LinearLayout(activity);
        col.setOrientation(LinearLayout.VERTICAL);
        final TextView title = new TextView(activity);
        title.setText(mode.title);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.ink);
        col.addView(title);

        final TextView sub = new TextView(activity);
        sub.setText(mode.available ? mode.subtitle : "当前设备暂不支持");
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        sub.setTextColor(palette.inkSecondary);
        col.addView(sub);
        row.addView(col, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        if (running) {
            final TextView pill = new TextView(activity);
            pill.setText("● 运行中");
            pill.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            pill.setTypeface(Typeface.DEFAULT_BOLD);
            pill.setTextColor(palette.accentFg);
            pill.setPadding(
                UiModels.dp(activity, 10f), UiModels.dp(activity, 4f),
                UiModels.dp(activity, 10f), UiModels.dp(activity, 4f));
            pill.setBackground(StudioDrawables.pill(
                activity, palette.accent, Color.TRANSPARENT, 0f));
            row.addView(pill);
        } else {
            final ImageView chev = UiIcons.glyphImage(
                activity, VectorGlyphDrawable.Glyph.CHEVRON_RIGHT, palette.inkMuted, 18f);
            row.addView(chev, new LinearLayout.LayoutParams(
                UiModels.dp(activity, 18f), UiModels.dp(activity, 18f)));
        }

        if (mode.available) {
            UiModels.attachPressScale(row);
            row.setOnClickListener(v -> cb.onSelectWorkMode(mode.id));
        }
        return row;
    }

    private static View buildTransportGestureBar(Activity activity,
                                                 StudioDrawables.Palette palette,
                                                 ModesState state,
                                                 Callbacks cb) {
        final LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(
            UiModels.dp(activity, 14f), UiModels.dp(activity, 12f),
            UiModels.dp(activity, 14f), UiModels.dp(activity, 12f));
        bar.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 14f, 0.8f));

        final View dot = new View(activity);
        dot.setBackground(StudioDrawables.circleDot(
            state.connected ? palette.online : palette.offline));
        final LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 8f), UiModels.dp(activity, 8f));
        dotLp.rightMargin = UiModels.dp(activity, 8f);
        bar.addView(dot, dotLp);

        final String channelText = "usb".equals(state.activeTransport)
            ? "USB"
            : ("lan".equals(state.activeTransport) ? "LAN UDP+FEC" : "待连接");
        final String gestureText = state.threeFingerEnabled
            ? (state.macFourFingerEnabled ? "三指/四指手势" : "三指手势")
            : "标准触控";

        final TextView info = new TextView(activity);
        info.setText(channelText + " · " + state.refreshSummary + " · " + gestureText);
        info.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        info.setTextColor(palette.inkSecondary);
        info.setFontFeatureSettings("tnum");
        info.setSingleLine(true);
        info.setEllipsize(TextUtils.TruncateAt.END);
        bar.addView(info, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        if (state.connected) {
            final TextView disc = new TextView(activity);
            disc.setText("断开");
            disc.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            disc.setTypeface(Typeface.DEFAULT_BOLD);
            disc.setTextColor(palette.danger);
            disc.setPadding(
                UiModels.dp(activity, 10f), UiModels.dp(activity, 4f),
                UiModels.dp(activity, 10f), UiModels.dp(activity, 4f));
            disc.setBackground(StudioDrawables.pill(
                activity, palette.dangerSoft, Color.TRANSPARENT, 0f));
            UiModels.attachPressScale(disc);
            disc.setOnClickListener(v -> cb.onDisconnectActive());
            bar.addView(disc);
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

    private static final class ModeSpec {
        final String id;
        final String title;
        final String subtitle;
        final VectorGlyphDrawable.Glyph glyph;
        final boolean available;

        ModeSpec(String id, String title, String subtitle,
                 VectorGlyphDrawable.Glyph glyph, boolean available) {
            this.id = id;
            this.title = title;
            this.subtitle = subtitle;
            this.glyph = glyph;
            this.available = available;
        }
    }
}
