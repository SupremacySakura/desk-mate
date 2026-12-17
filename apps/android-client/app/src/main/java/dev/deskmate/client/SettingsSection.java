package dev.deskmate.client;

import android.app.Activity;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;

import java.util.Locale;

/**
 * 10-group mobile-only Settings page (2-3 Chinese char titles) aligned 1:1 with
 * DeskMate v2.0.0 Oink Moonlight V+ & HarmonyOS:
 *  - Tablet / Wide (>= 600dp): Left 150dp frameless 10-category nav + Right single
 *    18dp white card showing ONLY the active category (scrolls to top on switch).
 *  - Phone Portrait: 10-group Accordion (no top horizontal strip); each header is a
 *    14dp white card bar [30dp icon square + title + chevron], expanding a 16dp card.
 */
final class SettingsSection {
    interface Callbacks {
        void onBack();
        void onSelectCategory(UiModels.SettingsCategory category);
        void onSelectResolution(String key);
        void onOpenCustomResolutionDialog();
        void onSelectRefreshHz(int encodedHz);
        void onSelectCodec(String codec);
        void onSelectStreamQuality(int preset);
        void onChangeMaxBitrateMbps(int mbps);
        void onSelectColorProfile(int mode);
        void onSelectDynamicRange(int mode);
        void onSelectSafeArea(String mode);
        void onSelectOrientation(String mode);
        void onToggleTransitionMask(boolean enabled);
        void onSelectDefaultConnectMode(String mode);
        void onSelectLanFecLevel(int level);
        void onToggleWiredFirst(boolean enabled);
        void onToggleAutoReconnect(boolean enabled);
        void onToggleUsbAutoLaunch(boolean enabled);
        void onChangeTrackpadSpeed(float speed);
        void onChangeScrollSpeed(float speed);
        void onToggleThreeFingerGesture(boolean enabled);
        void onToggleMacFourFingerGesture(boolean enabled);
        void onToggleHaptics(boolean enabled);
        void onOpenPressureCurveDialog();
        void onToggleStylusOnly(boolean enabled);
        void onTogglePenFingerGesture(boolean enabled);
        void onToggleAudioPlayback(boolean enabled);
        void onToggleMicNoiseSuppression(boolean enabled);
        void onToggleClipboardSync(boolean enabled);
        void onSelectAccentPreset(String presetKey);
        void onOpenCustomAccentDialog();
        void onSelectAppearanceMode(String mode);
        void onToggleFpsBadge(boolean enabled);
        void onToggleReduceMotion(boolean enabled);
        void onCopyDiagnostics();
        void onOpenDiagnosticsPage();
    }

    static final class State {
        UiModels.SettingsCategory activeCategory = UiModels.SettingsCategory.VIDEO;
        UiModels.SettingsCategory expandedPhoneCategory = UiModels.SettingsCategory.VIDEO;

        // 1. 视频
        String resolutionKey = "auto";
        int customWidth = 1920;
        int customHeight = 1080;
        int refreshHz;
        String codec = "auto";
        int streamQuality;
        int maxBitrateMbps;
        int colorProfile;
        int dynamicRange;
        boolean supports10Bit;
        boolean supportsHdr10;

        // 2. 画面
        String safeAreaMode = DeviceLayout.SAFE_AREA_AUTO;
        String orientationMode = DeviceLayout.ORIENTATION_LANDSCAPE;
        boolean transitionMaskEnabled = true;

        // 3. 连接
        String defaultConnectMode = DefaultConnectModePolicy.MODE_STAY_HOME;
        int lanFecLevel = LanClientPolicy.FEC_AUTO;
        boolean wiredFirst = true;
        boolean autoReconnect = true;
        boolean usbAutoLaunch = true;

        // 4. 触控
        float trackpadSpeed = UiModels.DEFAULT_TRACKPAD_SPEED;
        float scrollSpeed = UiModels.DEFAULT_TRACKPAD_SCROLL_SPEED;
        boolean threeFingerGesture = true;
        boolean macFourFingerGesture = true;
        boolean hapticsEnabled = true;

        // 5. 手写笔
        String pressureCurveSummary = "默认线性";
        boolean stylusOnly;
        boolean penFingerGesture = true;

        // 6. 音频
        boolean audioPlayback = true;
        boolean micNoiseSuppression = true;

        // 7. 剪贴板
        boolean clipboardSync = true;

        // 8. 界面
        String accentPreset = ThemeTokens.ACCENT_AMBER;
        String accentCustomHex = "";
        String appearanceMode = ThemeTokens.APPEARANCE_SYSTEM;
        boolean showFpsBadge;
        boolean reduceMotion;

        // 9. 诊断
        ThemeTokens.StabilityLevel stabilityLevel = ThemeTokens.StabilityLevel.WAITING;
        String stabilityDetail = "等待连接";

        // 10. 关于
        String versionName = "2.0.0";
        int versionCode = 1;
        String packageName = "dev.deskmate.client";
        boolean isPhone;
    }

    static final String TAG_TABLET_NAV_SCROLL = "settings_tablet_nav_scroll";
    static final String TAG_TABLET_RIGHT_SCROLL = "settings_tablet_right_scroll";
    static final String TAG_PHONE_ACCORDION_SCROLL = "settings_phone_accordion_scroll";
    private static final String TAG_DIAG_DOT = "settings_diag_dot";
    private static final String TAG_DIAG_TITLE = "settings_diag_title";
    private static final String TAG_DIAG_SUB = "settings_diag_sub";

    private SettingsSection() {}

    static void updateDiagnosticsSummary(View settingsRoot,
                                         StudioDrawables.Palette p,
                                         ThemeTokens.StabilityLevel level,
                                         String detail) {
        if (settingsRoot == null || p == null || level == null) {
            return;
        }
        final View dot = settingsRoot.findViewWithTag(TAG_DIAG_DOT);
        if (dot != null) {
            final int dotColor = (level == ThemeTokens.StabilityLevel.EXCELLENT
                || level == ThemeTokens.StabilityLevel.GOOD)
                ? p.online
                : (level == ThemeTokens.StabilityLevel.FLUCTUATING ? p.warning : p.offline);
            dot.setBackground(StudioDrawables.circleDot(dotColor));
        }
        final View titleView = settingsRoot.findViewWithTag(TAG_DIAG_TITLE);
        if (titleView instanceof TextView) {
            UiModels.setTextIfChanged((TextView) titleView, level.title);
        }
        final View subView = settingsRoot.findViewWithTag(TAG_DIAG_SUB);
        if (subView instanceof TextView) {
            UiModels.setTextIfChanged((TextView) subView, detail != null ? detail : level.subtitle);
        }
    }

    static View buildScreen(Activity activity,
                            StudioDrawables.Palette palette,
                            boolean wide,
                            State state,
                            Callbacks cb) {
        final LinearLayout root = new LinearLayout(activity);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(palette.canvas);

        final int padH = UiModels.dp(activity, wide ? 24f : 16f);
        final View topBar = buildTopBar(activity, palette, cb);
        topBar.setPadding(padH, UiModels.dp(activity, 12f), padH, UiModels.dp(activity, 12f));
        root.addView(topBar, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        if (wide) {
            root.addView(buildTabletSplit(activity, palette, state, cb),
                new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        } else {
            root.addView(buildPhoneAccordion(activity, palette, state, cb),
                new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        }
        return root;
    }

    private static View buildTopBar(Activity activity, StudioDrawables.Palette palette,
                                    Callbacks cb) {
        final LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);

        final View backBtn = HomeSection.makeCircleIconButton(
            activity, palette, 36f, 18f,
            palette.surface, palette.hairline, 0.8f,
            VectorGlyphDrawable.Glyph.BACK, palette.ink, "返回",
            cb::onBack);
        final LinearLayout.LayoutParams backLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 36f), UiModels.dp(activity, 36f));
        backLp.rightMargin = UiModels.dp(activity, 12f);
        bar.addView(backBtn, backLp);

        final LinearLayout titleCol = new LinearLayout(activity);
        titleCol.setOrientation(LinearLayout.VERTICAL);

        final TextView title = new TextView(activity);
        title.setText("设置");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.ink);
        titleCol.addView(title);

        final TextView sub = new TextView(activity);
        sub.setText("自定义副屏体验");
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        sub.setTextColor(palette.inkMuted);
        titleCol.addView(sub);

        bar.addView(titleCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return bar;
    }

    /**
     * Tablet (>= 600dp): Left 150dp frameless 10-category nav + Right single 18dp white card.
     */
    private static View buildTabletSplit(Activity activity,
                                         StudioDrawables.Palette palette,
                                         State state,
                                         Callbacks cb) {
        final LinearLayout split = new LinearLayout(activity);
        split.setOrientation(LinearLayout.HORIZONTAL);
        split.setPadding(
            UiModels.dp(activity, 20f), UiModels.dp(activity, 4f),
            UiModels.dp(activity, 24f), UiModels.dp(activity, 16f));

        // Left 150dp frameless nav
        final ScrollView navScroll = new ScrollView(activity);
        navScroll.setTag(TAG_TABLET_NAV_SCROLL);
        navScroll.setVerticalScrollBarEnabled(false);
        final LinearLayout navCol = new LinearLayout(activity);
        navCol.setOrientation(LinearLayout.VERTICAL);
        navCol.setPadding(0, 0, UiModels.dp(activity, 12f), UiModels.dp(activity, 16f));

        final UiModels.SettingsCategory[] cats = UiModels.SettingsCategory.values();
        for (int i = 0; i < cats.length; i++) {
            final UiModels.SettingsCategory cat = cats[i];
            final boolean active = cat == state.activeCategory;
            final LinearLayout item = new LinearLayout(activity);
            item.setOrientation(LinearLayout.HORIZONTAL);
            item.setGravity(Gravity.CENTER_VERTICAL);
            item.setClickable(true);
            item.setFocusable(true);
            item.setPadding(
                UiModels.dp(activity, 12f), UiModels.dp(activity, 10f),
                UiModels.dp(activity, 12f), UiModels.dp(activity, 10f));
            item.setBackground(StudioDrawables.card(
                activity,
                active ? palette.accentSoft : Color.TRANSPARENT,
                Color.TRANSPARENT, 12f, 0f));

            final SettingsCategoryIconView icon = new SettingsCategoryIconView(
                activity, cat, active ? palette.accentDeep : palette.inkSecondary);
            final int iPx = UiModels.dp(activity, 18f);
            final LinearLayout.LayoutParams iLp = new LinearLayout.LayoutParams(iPx, iPx);
            iLp.rightMargin = UiModels.dp(activity, 10f);
            item.addView(icon, iLp);

            final TextView lbl = new TextView(activity);
            lbl.setText(cat.title);
            lbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
            lbl.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            lbl.setTextColor(active ? palette.accentDeep : palette.ink);
            lbl.setSingleLine(true);
            item.addView(lbl);

            UiModels.attachPressScale(item);
            item.setOnClickListener(v -> cb.onSelectCategory(cat));
            navCol.addView(item, UiModels.bottomMarginLp(activity, 4f));
        }
        navScroll.addView(navCol, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        final LinearLayout.LayoutParams navLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 150f), ViewGroup.LayoutParams.MATCH_PARENT);
        navLp.rightMargin = UiModels.dp(activity, 16f);
        split.addView(navScroll, navLp);

        // Right: ONLY the active category in an independent 18dp rounded white card
        final ScrollView rightScroll = new ScrollView(activity);
        rightScroll.setTag(TAG_TABLET_RIGHT_SCROLL);
        rightScroll.setVerticalScrollBarEnabled(false);

        final LinearLayout rightWrap = new LinearLayout(activity);
        rightWrap.setOrientation(LinearLayout.VERTICAL);
        rightWrap.setPadding(0, 0, 0, UiModels.dp(activity, 24f));

        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        // Card header
        final LinearLayout hdr = new LinearLayout(activity);
        hdr.setOrientation(LinearLayout.HORIZONTAL);
        hdr.setGravity(Gravity.CENTER_VERTICAL);
        hdr.setPadding(
            UiModels.dp(activity, 18f), UiModels.dp(activity, 16f),
            UiModels.dp(activity, 18f), UiModels.dp(activity, 12f));
        final SettingsCategoryIconView hdrIcon = new SettingsCategoryIconView(
            activity, state.activeCategory, palette.accentDeep);
        final int hiPx = UiModels.dp(activity, 20f);
        final LinearLayout.LayoutParams hiLp = new LinearLayout.LayoutParams(hiPx, hiPx);
        hiLp.rightMargin = UiModels.dp(activity, 10f);
        hdr.addView(hdrIcon, hiLp);

        final TextView hdrTitle = new TextView(activity);
        hdrTitle.setText(state.activeCategory.title);
        hdrTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16.5f);
        hdrTitle.setTypeface(Typeface.DEFAULT_BOLD);
        hdrTitle.setTextColor(palette.ink);
        hdr.addView(hdrTitle);
        card.addView(hdr);

        card.addView(UiModels.makeHairlineDivider(activity, palette.softHairline, 0.8f));
        populateCategoryContent(activity, palette, card, state.activeCategory, state, cb, false);

        rightWrap.addView(card, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        rightScroll.addView(rightWrap, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        split.addView(rightScroll, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));

        return split;
    }

    /**
     * Phone Portrait: 10-group Accordion (no top horizontal strip).
     * Each header is a 14dp white card bar [30dp icon square + title + chevron],
     * expanding an independent 16dp white card below.
     */
    private static View buildPhoneAccordion(Activity activity,
                                            StudioDrawables.Palette palette,
                                            State state,
                                            Callbacks cb) {
        final ScrollView scroll = new ScrollView(activity);
        scroll.setTag(TAG_PHONE_ACCORDION_SCROLL);
        scroll.setVerticalScrollBarEnabled(false);

        final LinearLayout col = new LinearLayout(activity);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 4f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 28f));

        final UiModels.SettingsCategory[] cats = UiModels.SettingsCategory.values();
        for (int i = 0; i < cats.length; i++) {
            final UiModels.SettingsCategory cat = cats[i];
            final boolean expanded = cat == state.expandedPhoneCategory;

            // Independent 14dp rounded header card bar
            final LinearLayout header = new LinearLayout(activity);
            header.setOrientation(LinearLayout.HORIZONTAL);
            header.setGravity(Gravity.CENTER_VERTICAL);
            header.setClickable(true);
            header.setFocusable(true);
            header.setPadding(
                UiModels.dp(activity, 12f), UiModels.dp(activity, 11f),
                UiModels.dp(activity, 14f), UiModels.dp(activity, 11f));
            header.setBackground(StudioDrawables.card(
                activity, palette.surface,
                expanded ? palette.accentBorder : palette.hairline,
                14f, expanded ? 1.1f : 0.8f));

            // 30dp icon square (9dp radius)
            final FrameLayout iconBox = new FrameLayout(activity);
            iconBox.setBackground(StudioDrawables.card(
                activity, expanded ? palette.accentSoft : palette.subtle,
                Color.TRANSPARENT, 9f, 0f));
            final SettingsCategoryIconView icon = new SettingsCategoryIconView(
                activity, cat, expanded ? palette.accentDeep : palette.inkSecondary);
            final int iPx = UiModels.dp(activity, 16f);
            iconBox.addView(icon, new FrameLayout.LayoutParams(iPx, iPx, Gravity.CENTER));
            final LinearLayout.LayoutParams boxLp = new LinearLayout.LayoutParams(
                UiModels.dp(activity, 30f), UiModels.dp(activity, 30f));
            boxLp.rightMargin = UiModels.dp(activity, 11f);
            header.addView(iconBox, boxLp);

            final TextView title = new TextView(activity);
            title.setText(cat.title);
            title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15f);
            title.setTypeface(Typeface.DEFAULT_BOLD);
            title.setTextColor(palette.ink);
            header.addView(title, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            final ImageView chev = UiIcons.glyphImage(
                activity,
                expanded ? VectorGlyphDrawable.Glyph.CHEVRON_DOWN : VectorGlyphDrawable.Glyph.CHEVRON_RIGHT,
                expanded ? palette.accentDeep : palette.inkMuted, 17f);
            header.addView(chev, new LinearLayout.LayoutParams(
                UiModels.dp(activity, 17f), UiModels.dp(activity, 17f)));

            UiModels.attachPressScale(header);
            header.setOnClickListener(v -> cb.onSelectCategory(cat));
            col.addView(header, UiModels.bottomMarginLp(activity, expanded ? 6f : 8f));

            if (expanded) {
                final LinearLayout bodyCard = new LinearLayout(activity);
                bodyCard.setOrientation(LinearLayout.VERTICAL);
                bodyCard.setBackground(StudioDrawables.card(
                    activity, palette.surface, palette.hairline, 16f, 0.8f));
                populateCategoryContent(activity, palette, bodyCard, cat, state, cb, true);
                col.addView(bodyCard, UiModels.bottomMarginLp(activity, 10f));
            }
        }

        scroll.addView(col, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return scroll;
    }

    private static void populateCategoryContent(Activity activity,
                                                StudioDrawables.Palette palette,
                                                LinearLayout card,
                                                UiModels.SettingsCategory cat,
                                                State s,
                                                Callbacks cb,
                                                boolean compact) {
        switch (cat) {
            case VIDEO:
                buildVideoGroup(activity, palette, card, s, cb, compact);
                break;
            case DISPLAY:
                buildDisplayGroup(activity, palette, card, s, cb, compact);
                break;
            case CONNECT:
                buildConnectGroup(activity, palette, card, s, cb, compact);
                break;
            case TOUCH:
                buildTouchGroup(activity, palette, card, s, cb, compact);
                break;
            case STYLUS:
                buildStylusGroup(activity, palette, card, s, cb, compact);
                break;
            case AUDIO:
                buildAudioGroup(activity, palette, card, s, cb, compact);
                break;
            case CLIPBOARD:
                buildClipboardGroup(activity, palette, card, s, cb, compact);
                break;
            case APPEARANCE:
                buildAppearanceGroup(activity, palette, card, s, cb, compact);
                break;
            case DIAGNOSTICS:
                buildDiagnosticsGroup(activity, palette, card, s, cb, compact);
                break;
            case ABOUT:
                buildAboutGroup(activity, palette, card, s, compact);
                break;
        }
    }

    // 1. 视频
    private static void buildVideoGroup(Activity activity, StudioDrawables.Palette p,
                                        LinearLayout card, State s, Callbacks cb, boolean compact) {
        addChoiceRow(activity, p, card, "分辨率",
            UiModels.resolutionDisplayName(s.resolutionKey, s.customWidth, s.customHeight),
            UiModels.RESOLUTION_VALUES, UiModels.RESOLUTION_TITLES, s.resolutionKey,
            val -> {
                if ("custom".equals(val)) {
                    cb.onOpenCustomResolutionDialog();
                } else {
                    cb.onSelectResolution(val);
                }
            }, false);

        addDivider(activity, p, card);
        final String[] hzVals = { "0", "60", "90", "120", "144" };
        final String[] hzLabels = { "自动", "60 Hz", "90 Hz", "120 Hz", "144 Hz" };
        addSegmentedRow(activity, p, card, "目标刷新率", "",
            hzVals, hzLabels, String.valueOf(s.refreshHz == 5994 ? 60 : (s.refreshHz == 11988 ? 120 : s.refreshHz)),
            val -> cb.onSelectRefreshHz(Integer.parseInt(val)));

        addDivider(activity, p, card);
        addSegmentedRow(activity, p, card, "编码格式", "",
            UiModels.CODEC_VALUES, UiModels.CODEC_TITLES, s.codec,
            cb::onSelectCodec);

        addDivider(activity, p, card);
        addSegmentedRow(activity, p, card, "画质偏好", "",
            new String[] { "0", "1" }, UiModels.STREAM_QUALITY_TITLES,
            String.valueOf(s.streamQuality),
            val -> cb.onSelectStreamQuality(Integer.parseInt(val)));

        addDivider(activity, p, card);
        addBitrateSliderRow(activity, p, card, s.maxBitrateMbps, cb::onChangeMaxBitrateMbps);

        addDivider(activity, p, card);
        addSegmentedRow(activity, p, card, "色彩空间", "",
            new String[] { "0", "1", "2" }, new String[] { "自动", "sRGB", "P3" },
            String.valueOf(s.colorProfile),
            val -> cb.onSelectColorProfile(Integer.parseInt(val)));

        addDivider(activity, p, card);
        final String drSub = !s.supports10Bit
            ? "当前设备仅支持 8-bit"
            : (!s.supportsHdr10 ? "设备支持 10-bit SDR" : "");
        addSegmentedRow(activity, p, card, "10-bit / 真 HDR", drSub,
            new String[] { "0", "1", "2" }, new String[] { "8-bit", "10-bit", "真 HDR" },
            String.valueOf(s.dynamicRange),
            val -> cb.onSelectDynamicRange(Integer.parseInt(val)));
    }

    // 2. 画面
    private static void buildDisplayGroup(Activity activity, StudioDrawables.Palette p,
                                          LinearLayout card, State s, Callbacks cb, boolean compact) {
        addSegmentedRow(activity, p, card, "安全区适配", "",
            UiModels.SAFE_AREA_VALUES, UiModels.SAFE_AREA_TITLES, s.safeAreaMode,
            cb::onSelectSafeArea);

        addDivider(activity, p, card);
        addSegmentedRow(activity, p, card, "副屏方向", "",
            UiModels.ORIENTATION_VALUES, UiModels.ORIENTATION_TITLES, s.orientationMode,
            cb::onSelectOrientation);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "切模式过渡兜底画面", "切换模式时平滑过渡避免黑屏",
            s.transitionMaskEnabled, cb::onToggleTransitionMask);
    }

    // 3. 连接
    private static void buildConnectGroup(Activity activity, StudioDrawables.Palette p,
                                          LinearLayout card, State s, Callbacks cb, boolean compact) {
        final String[] modeVals = s.isPhone
            ? new String[] {
                DefaultConnectModePolicy.MODE_STAY_HOME,
                UiModels.WORK_MODE_EXTEND_DISPLAY,
                UiModels.WORK_MODE_MIRROR_DISPLAY,
                UiModels.WORK_MODE_KEYBOARD_TRACKPAD
            }
            : new String[] {
                DefaultConnectModePolicy.MODE_STAY_HOME,
                UiModels.WORK_MODE_EXTEND_DISPLAY,
                UiModels.WORK_MODE_MIRROR_DISPLAY,
                UiModels.WORK_MODE_DRAWING_TABLET,
                UiModels.WORK_MODE_KEYBOARD_TRACKPAD
            };
        final String[] modeLabels = s.isPhone
            ? new String[] { "停留首页", "扩展副屏", "镜像主屏", "触控板" }
            : new String[] { "停留首页", "扩展副屏", "镜像主屏", "数位板", "触控板" };
        addChoiceRow(activity, p, card, "连接后默认进入",
            DefaultConnectModePolicy.preferenceTitle(s.defaultConnectMode),
            modeVals, modeLabels, s.defaultConnectMode,
            cb::onSelectDefaultConnectMode, false);

        addDivider(activity, p, card);
        addSegmentedRow(activity, p, card, "局域网 UDP+FEC", "丢包保护与延迟权衡",
            new String[] {
                String.valueOf(LanClientPolicy.FEC_OFF),
                String.valueOf(LanClientPolicy.FEC_AUTO),
                String.valueOf(LanClientPolicy.FEC_HIGH)
            },
            new String[] { "低延迟", "均衡", "抗丢包" },
            String.valueOf(LanClientPolicy.normalizeFecMode(s.lanFecLevel)),
            val -> cb.onSelectLanFecLevel(Integer.parseInt(val)));

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "有线优先", "插入 USB 时优先切换有线直连",
            s.wiredFirst, cb::onToggleWiredFirst);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "断线自动重连", "休眠唤醒或短时抖动后自动恢复",
            s.autoReconnect, cb::onToggleAutoReconnect);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "插线自动唤起", "接入电脑 USB 时自动打开桌伴",
            s.usbAutoLaunch, cb::onToggleUsbAutoLaunch);
    }

    // 4. 触控
    private static void buildTouchGroup(Activity activity, StudioDrawables.Palette p,
                                        LinearLayout card, State s, Callbacks cb, boolean compact) {
        addFloatSliderRow(activity, p, card, "触控板指针速度",
            UiModels.TRACKPAD_SPEED_MIN, UiModels.TRACKPAD_SPEED_MAX,
            UiModels.TRACKPAD_SPEED_STEP, s.trackpadSpeed,
            v -> String.format(Locale.US, "%.2f×", v),
            cb::onChangeTrackpadSpeed);

        addDivider(activity, p, card);
        addFloatSliderRow(activity, p, card, "双指滚轮速度",
            UiModels.TRACKPAD_SCROLL_SPEED_MIN, UiModels.TRACKPAD_SCROLL_SPEED_MAX,
            UiModels.TRACKPAD_SCROLL_SPEED_STEP, s.scrollSpeed,
            v -> String.format(Locale.US, "%.2f×", v),
            cb::onChangeScrollSpeed);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "全模式三指手势", "三指滑动切桌面或调度中心",
            s.threeFingerGesture, cb::onToggleThreeFingerGesture);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "macOS 四指调度中心", "四指上滑呼出 Mission Control",
            s.macFourFingerGesture, cb::onToggleMacFourFingerGesture);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "虚拟键盘触感反馈", "",
            s.hapticsEnabled, cb::onToggleHaptics);
    }

    // 5. 手写笔
    private static void buildStylusGroup(Activity activity, StudioDrawables.Palette p,
                                         LinearLayout card, State s, Callbacks cb, boolean compact) {
        addActionRow(activity, p, card, "压感曲线设置", s.pressureCurveSummary,
            cb::onOpenPressureCurveDialog);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "仅手写笔模式", "防误触，仅响应主动手写笔笔尖",
            s.stylusOnly, cb::onToggleStylusOnly);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "笔手并行双指手势", "绘图时支持双指缩放与旋转画布",
            s.penFingerGesture, cb::onTogglePenFingerGesture);
    }

    // 6. 音频
    private static void buildAudioGroup(Activity activity, StudioDrawables.Palette p,
                                        LinearLayout card, State s, Callbacks cb, boolean compact) {
        addSwitchRow(activity, p, card, "接收电脑音频播放", "将电脑声音实时输出到本机",
            s.audioPlayback, cb::onToggleAudioPlayback);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "前台麦克风降噪", "开启平板麦克风时抑制环境噪声",
            s.micNoiseSuppression, cb::onToggleMicNoiseSuppression);
    }

    // 7. 剪贴板
    private static void buildClipboardGroup(Activity activity, StudioDrawables.Palette p,
                                            LinearLayout card, State s, Callbacks cb, boolean compact) {
        addSwitchRow(activity, p, card, "接收跨端剪贴板同步", "仅在本地直连会话内同步文本",
            s.clipboardSync, cb::onToggleClipboardSync);
    }

    // 8. 界面
    private static void buildAppearanceGroup(Activity activity, StudioDrawables.Palette p,
                                             LinearLayout card, State s, Callbacks cb, boolean compact) {
        // 6 preset accent color dots + custom #RRGGBB
        final LinearLayout colorSection = new LinearLayout(activity);
        colorSection.setOrientation(LinearLayout.VERTICAL);
        colorSection.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final LinearLayout hdrRow = new LinearLayout(activity);
        hdrRow.setOrientation(LinearLayout.HORIZONTAL);
        hdrRow.setGravity(Gravity.CENTER_VERTICAL);
        final TextView title = new TextView(activity);
        title.setText("全局主题色");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(p.ink);
        hdrRow.addView(title, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView hexBtn = new TextView(activity);
        final boolean isCustom = ThemeTokens.ACCENT_CUSTOM.equals(s.accentPreset);
        hexBtn.setText(isCustom && !s.accentCustomHex.isEmpty() ? s.accentCustomHex : "自定义色值");
        hexBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        hexBtn.setTypeface(Typeface.DEFAULT_BOLD);
        hexBtn.setTextColor(isCustom ? p.accentDeep : p.inkSecondary);
        hexBtn.setPadding(
            UiModels.dp(activity, 10f), UiModels.dp(activity, 4f),
            UiModels.dp(activity, 10f), UiModels.dp(activity, 4f));
        hexBtn.setBackground(StudioDrawables.pill(
            activity, isCustom ? p.accentSoft : p.subtle, Color.TRANSPARENT, 0f));
        UiModels.attachPressScale(hexBtn);
        hexBtn.setOnClickListener(v -> cb.onOpenCustomAccentDialog());
        hdrRow.addView(hexBtn);
        colorSection.addView(hdrRow, UiModels.bottomMarginLp(activity, 12f));

        final LinearLayout dotRow = new LinearLayout(activity);
        dotRow.setOrientation(LinearLayout.HORIZONTAL);
        dotRow.setGravity(Gravity.CENTER_VERTICAL);
        for (int i = 0; i < ThemeTokens.PRESET_ACCENTS.length; i++) {
            final ThemeTokens.AccentPreset preset = ThemeTokens.PRESET_ACCENTS[i];
            final boolean selected = preset.key.equals(s.accentPreset);

            final FrameLayout ring = new FrameLayout(activity);
            ring.setClickable(true);
            ring.setFocusable(true);
            ring.setContentDescription(preset.label);
            ring.setBackground(StudioDrawables.circleButton(
                activity, Color.TRANSPARENT,
                selected ? p.ink : Color.TRANSPARENT, selected ? 2f : 0f));

            final View dot = new View(activity);
            dot.setBackground(StudioDrawables.circleDot(preset.primary));
            final int dPx = UiModels.dp(activity, 26f);
            ring.addView(dot, new FrameLayout.LayoutParams(dPx, dPx, Gravity.CENTER));

            if (selected) {
                final ImageView chk = UiIcons.glyphImage(
                    activity, VectorGlyphDrawable.Glyph.CHECK,
                    p.dark ? preset.onPrimaryDark : preset.onPrimaryLight, 13f);
                final int cPx = UiModels.dp(activity, 13f);
                ring.addView(chk, new FrameLayout.LayoutParams(cPx, cPx, Gravity.CENTER));
            }

            final LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(
                UiModels.dp(activity, 34f), UiModels.dp(activity, 34f));
            if (i + 1 < ThemeTokens.PRESET_ACCENTS.length) {
                rLp.rightMargin = UiModels.dp(activity, compact ? 10f : 14f);
            }
            UiModels.attachPressScale(ring);
            ring.setOnClickListener(v -> cb.onSelectAccentPreset(preset.key));
            dotRow.addView(ring, rLp);
        }
        colorSection.addView(dotRow);
        card.addView(colorSection);

        addDivider(activity, p, card);
        addSegmentedRow(activity, p, card, "外观风格", "",
            new String[] {
                ThemeTokens.APPEARANCE_SYSTEM,
                ThemeTokens.APPEARANCE_LIGHT,
                ThemeTokens.APPEARANCE_DARK
            },
            new String[] { "跟随系统", "浅色", "暖灰深色" },
            s.appearanceMode,
            cb::onSelectAppearanceMode);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "副屏实时帧率角标", "",
            s.showFpsBadge, cb::onToggleFpsBadge);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "减弱界面动效", "",
            s.reduceMotion, cb::onToggleReduceMotion);
    }

    // 9. 诊断
    private static void buildDiagnosticsGroup(Activity activity, StudioDrawables.Palette p,
                                              LinearLayout card, State s, Callbacks cb, boolean compact) {
        final LinearLayout summary = new LinearLayout(activity);
        summary.setOrientation(LinearLayout.VERTICAL);
        summary.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);

        final int dotColor = (s.stabilityLevel == ThemeTokens.StabilityLevel.EXCELLENT
            || s.stabilityLevel == ThemeTokens.StabilityLevel.GOOD)
            ? p.online
            : (s.stabilityLevel == ThemeTokens.StabilityLevel.FLUCTUATING ? p.warning : p.offline);
        final View dot = new View(activity);
        dot.setTag(TAG_DIAG_DOT);
        dot.setBackground(StudioDrawables.circleDot(dotColor));
        final LinearLayout.LayoutParams dLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 9f), UiModels.dp(activity, 9f));
        dLp.rightMargin = UiModels.dp(activity, 8f);
        row.addView(dot, dLp);

        final TextView title = new TextView(activity);
        title.setTag(TAG_DIAG_TITLE);
        title.setText(s.stabilityLevel.title);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(p.ink);
        row.addView(title);
        summary.addView(row, UiModels.bottomMarginLp(activity, 4f));

        final TextView sub = new TextView(activity);
        sub.setTag(TAG_DIAG_SUB);
        sub.setText(s.stabilityDetail);
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        sub.setTextColor(p.inkSecondary);
        summary.addView(sub, UiModels.bottomMarginLp(activity, 12f));

        final LinearLayout btnRow = new LinearLayout(activity);
        btnRow.setOrientation(LinearLayout.HORIZONTAL);

        final TextView copyBtn = new TextView(activity);
        copyBtn.setText("复制完整日志");
        copyBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        copyBtn.setTypeface(Typeface.DEFAULT_BOLD);
        copyBtn.setTextColor(p.onInv);
        copyBtn.setGravity(Gravity.CENTER);
        copyBtn.setPadding(UiModels.dp(activity, 16f), 0, UiModels.dp(activity, 16f), 0);
        copyBtn.setBackground(StudioDrawables.primaryButton(activity, p));
        UiModels.attachPressScale(copyBtn);
        copyBtn.setOnClickListener(v -> cb.onCopyDiagnostics());
        final LinearLayout.LayoutParams cLp = new LinearLayout.LayoutParams(
            0, UiModels.dp(activity, 38f), 1f);
        cLp.rightMargin = UiModels.dp(activity, 8f);
        btnRow.addView(copyBtn, cLp);

        final TextView statusBtn = new TextView(activity);
        statusBtn.setText("查看连接状态页");
        statusBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        statusBtn.setTypeface(Typeface.DEFAULT_BOLD);
        statusBtn.setTextColor(p.ink);
        statusBtn.setGravity(Gravity.CENTER);
        statusBtn.setPadding(UiModels.dp(activity, 16f), 0, UiModels.dp(activity, 16f), 0);
        statusBtn.setBackground(StudioDrawables.pill(activity, p.subtle, Color.TRANSPARENT, 0f));
        UiModels.attachPressScale(statusBtn);
        statusBtn.setOnClickListener(v -> cb.onOpenDiagnosticsPage());
        btnRow.addView(statusBtn, new LinearLayout.LayoutParams(
            0, UiModels.dp(activity, 38f), 1f));

        summary.addView(btnRow);
        card.addView(summary);
    }

    // 10. 关于
    private static void buildAboutGroup(Activity activity, StudioDrawables.Palette p,
                                        LinearLayout card, State s, boolean compact) {
        final LinearLayout header = new LinearLayout(activity);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final LinearLayout tCol = new LinearLayout(activity);
        tCol.setOrientation(LinearLayout.VERTICAL);
        final TextView name = new TextView(activity);
        name.setText("桌伴副屏 v" + s.versionName);
        name.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.5f);
        name.setTypeface(Typeface.DEFAULT_BOLD);
        name.setTextColor(p.ink);
        tCol.addView(name);

        final TextView verSub = new TextView(activity);
        verSub.setText(s.packageName + " (" + s.versionCode + ")");
        verSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        verSub.setTextColor(p.inkMuted);
        tCol.addView(verSub);
        header.addView(tCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView badge = new TextView(activity);
        badge.setText("纯局域网无公网");
        badge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        badge.setTypeface(Typeface.DEFAULT_BOLD);
        badge.setTextColor(p.onlineText);
        badge.setPadding(
            UiModels.dp(activity, 9f), UiModels.dp(activity, 4f),
            UiModels.dp(activity, 9f), UiModels.dp(activity, 4f));
        badge.setBackground(StudioDrawables.pill(activity, p.positiveSoft, Color.TRANSPARENT, 0f));
        header.addView(badge);
        card.addView(header);

        addDivider(activity, p, card);

        // Local plain-text desktop host acquisition card (zero public internet)
        final LinearLayout wrap = new LinearLayout(activity);
        wrap.setOrientation(LinearLayout.VERTICAL);
        wrap.setPadding(
            UiModels.dp(activity, 14f), UiModels.dp(activity, 12f),
            UiModels.dp(activity, 14f), UiModels.dp(activity, 14f));
        wrap.addView(DesktopDownloadCard.build(activity, p, compact),
            UiModels.bottomMarginLp(activity, 10f));

        final TextView privTitle = new TextView(activity);
        privTitle.setText("隐私说明");
        privTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        privTitle.setTypeface(Typeface.DEFAULT_BOLD);
        privTitle.setTextColor(p.ink);
        wrap.addView(privTitle, UiModels.bottomMarginLp(activity, 4f));

        final TextView privBody = new TextView(activity);
        privBody.setText("画面、触控与音频仅在本地 USB 或局域网直连中实时处理，不访问公网、不上传、不收集个人信息。");
        privBody.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        privBody.setLineSpacing(UiModels.dp(activity, 2.5f), 1f);
        privBody.setTextColor(p.inkSecondary);
        wrap.addView(privBody);
        card.addView(wrap);
    }

    // ---- Shared Row Primitives (Oink + Moonlight V+) ----

    private static void addDivider(Activity activity, StudioDrawables.Palette p, LinearLayout card) {
        final View div = UiModels.makeHairlineDivider(activity, p.softHairline, 0.8f);
        final LinearLayout.LayoutParams lp = (LinearLayout.LayoutParams) div.getLayoutParams();
        lp.leftMargin = UiModels.dp(activity, 16f);
        lp.rightMargin = UiModels.dp(activity, 16f);
        card.addView(div);
    }

    private static void addSegmentedRow(Activity activity, StudioDrawables.Palette p,
                                        LinearLayout card, String title, String subtitle,
                                        String[] values, String[] labels, String selected,
                                        StringConsumer onSelect) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.VERTICAL);
        row.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 13f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 13f));

        final TextView titleTv = new TextView(activity);
        titleTv.setText(title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        row.addView(titleTv, UiModels.bottomMarginLp(activity, subtitle.isEmpty() ? 9f : 2f));

        if (!subtitle.isEmpty()) {
            final TextView subTv = new TextView(activity);
            subTv.setText(subtitle);
            subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            subTv.setTextColor(p.inkMuted);
            row.addView(subTv, UiModels.bottomMarginLp(activity, 9f));
        }

        // Centered pill segmented picker
        final LinearLayout track = new LinearLayout(activity);
        track.setOrientation(LinearLayout.HORIZONTAL);
        track.setPadding(
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f),
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f));
        track.setBackground(StudioDrawables.pill(activity, p.subtle, Color.TRANSPARENT, 0f));

        for (int i = 0; i < values.length; i++) {
            final String v = values[i];
            final boolean isSel = v.equals(selected);
            final TextView seg = new TextView(activity);
            seg.setText(labels[i]);
            seg.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            seg.setTypeface(isSel ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            seg.setTextColor(isSel ? p.ink : p.inkSecondary);
            seg.setGravity(Gravity.CENTER);
            seg.setSingleLine(true);
            seg.setBackground(isSel
                ? StudioDrawables.pill(activity, p.segThumb, p.hairline, 0.6f)
                : null);
            seg.setOnClickListener(view -> onSelect.accept(v));
            track.addView(seg, new LinearLayout.LayoutParams(
                0, UiModels.dp(activity, 32f), 1f));
        }
        row.addView(track, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(row);
    }

    private static void addChoiceRow(Activity activity, StudioDrawables.Palette p,
                                     LinearLayout card, String title, String currentLabel,
                                     String[] values, String[] labels, String selected,
                                     StringConsumer onSelect, boolean singleRow) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.VERTICAL);
        row.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 13f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 13f));

        final LinearLayout hdr = new LinearLayout(activity);
        hdr.setOrientation(LinearLayout.HORIZONTAL);
        hdr.setGravity(Gravity.CENTER_VERTICAL);
        final TextView titleTv = new TextView(activity);
        titleTv.setText(title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        hdr.addView(titleTv, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView valTv = new TextView(activity);
        valTv.setText(currentLabel);
        valTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        valTv.setTypeface(Typeface.DEFAULT_BOLD);
        valTv.setTextColor(p.accentDeep);
        valTv.setFontFeatureSettings("tnum");
        hdr.addView(valTv);
        row.addView(hdr, UiModels.bottomMarginLp(activity, 9f));

        final int cols = singleRow ? values.length : Math.min(4, values.length);
        for (int i = 0; i < values.length; i += cols) {
            final LinearLayout line = new LinearLayout(activity);
            line.setOrientation(LinearLayout.HORIZONTAL);
            for (int c = 0; c < cols; c++) {
                final int idx = i + c;
                final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    0, UiModels.dp(activity, 34f), 1f);
                if (c + 1 < cols) {
                    lp.rightMargin = UiModels.dp(activity, 6f);
                }
                if (idx < values.length) {
                    final String val = values[idx];
                    final boolean isSel = val.equals(selected);
                    final TextView chip = new TextView(activity);
                    chip.setText(labels[idx]);
                    chip.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
                    chip.setTypeface(isSel ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
                    chip.setTextColor(isSel ? p.accentDeep : p.inkSecondary);
                    chip.setGravity(Gravity.CENTER);
                    chip.setSingleLine(true);
                    chip.setBackground(StudioDrawables.pill(
                        activity,
                        isSel ? p.accentSoft : p.subtle,
                        isSel ? p.accentBorder : Color.TRANSPARENT,
                        isSel ? 1f : 0f));
                    UiModels.attachPressScale(chip);
                    chip.setOnClickListener(v -> onSelect.accept(val));
                    line.addView(chip, lp);
                } else {
                    line.addView(new View(activity), lp);
                }
            }
            row.addView(line, UiModels.bottomMarginLp(activity, i + cols < values.length ? 6f : 0f));
        }
        card.addView(row);
    }

    private static void addBitrateSliderRow(Activity activity, StudioDrawables.Palette p,
                                            LinearLayout card, int currentMbps,
                                            IntConsumer onChange) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.VERTICAL);
        row.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 13f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 13f));

        final LinearLayout hdr = new LinearLayout(activity);
        hdr.setOrientation(LinearLayout.HORIZONTAL);
        hdr.setGravity(Gravity.CENTER_VERTICAL);

        final TextView titleTv = new TextView(activity);
        titleTv.setText("码率上限");
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        hdr.addView(titleTv, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView readout = new TextView(activity);
        readout.setText(UiModels.maxBitrateDisplayName(currentMbps));
        readout.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        readout.setTypeface(Typeface.DEFAULT_BOLD);
        readout.setTextColor(p.accentDeep);
        readout.setFontFeatureSettings("tnum");
        hdr.addView(readout);
        row.addView(hdr, UiModels.bottomMarginLp(activity, 6f));

        // 0 = auto, 1..20 -> 5..100 Mbps (step 5)
        final SeekBar bar = new SeekBar(activity);
        bar.setMax(20);
        final int initProg = currentMbps <= 0 ? 0 : Math.max(1, Math.min(20, currentMbps / 5));
        bar.setProgress(initProg);
        tintSeekBar(bar, p);
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                final int mbps = progress == 0 ? 0 : progress * 5;
                readout.setText(UiModels.maxBitrateDisplayName(mbps));
            }

            @Override
            public void onStartTrackingTouch(SeekBar seekBar) {}

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {
                final int progress = seekBar.getProgress();
                onChange.accept(progress == 0 ? 0 : progress * 5);
            }
        });
        row.addView(bar, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(row);
    }

    private static void addFloatSliderRow(Activity activity, StudioDrawables.Palette p,
                                          LinearLayout card, String title,
                                          float minVal, float maxVal, float step, float current,
                                          FloatFormatter formatter, FloatConsumer onChange) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.VERTICAL);
        row.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 13f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 13f));

        final LinearLayout hdr = new LinearLayout(activity);
        hdr.setOrientation(LinearLayout.HORIZONTAL);
        hdr.setGravity(Gravity.CENTER_VERTICAL);

        final TextView titleTv = new TextView(activity);
        titleTv.setText(title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        hdr.addView(titleTv, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView readout = new TextView(activity);
        readout.setText(formatter.format(current));
        readout.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        readout.setTypeface(Typeface.DEFAULT_BOLD);
        readout.setTextColor(p.accentDeep);
        readout.setFontFeatureSettings("tnum");
        hdr.addView(readout);
        row.addView(hdr, UiModels.bottomMarginLp(activity, 6f));

        final int steps = Math.max(1, Math.round((maxVal - minVal) / step));
        final SeekBar bar = new SeekBar(activity);
        bar.setMax(steps);
        bar.setProgress(Math.max(0, Math.min(steps, Math.round((current - minVal) / step))));
        tintSeekBar(bar, p);
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                final float val = minVal + progress * step;
                readout.setText(formatter.format(val));
            }

            @Override
            public void onStartTrackingTouch(SeekBar seekBar) {}

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {
                onChange.accept(minVal + seekBar.getProgress() * step);
            }
        });
        row.addView(bar, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(row);
    }

    private static void addSwitchRow(Activity activity, StudioDrawables.Palette p,
                                     LinearLayout card, String title, String subtitle,
                                     boolean checked, BoolConsumer onToggle) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 13f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 13f));

        final LinearLayout tCol = new LinearLayout(activity);
        tCol.setOrientation(LinearLayout.VERTICAL);

        final TextView titleTv = new TextView(activity);
        titleTv.setText(title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        tCol.addView(titleTv);

        if (subtitle != null && !subtitle.isEmpty()) {
            final TextView subTv = new TextView(activity);
            subTv.setText(subtitle);
            subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            subTv.setTextColor(p.inkMuted);
            tCol.addView(subTv);
        }

        final LinearLayout.LayoutParams tLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        tLp.rightMargin = UiModels.dp(activity, 12f);
        row.addView(tCol, tLp);

        final Switch sw = new Switch(activity);
        sw.setChecked(checked);
        tintSwitch(sw, p);
        sw.setOnCheckedChangeListener((btn, isChecked) -> onToggle.accept(isChecked));
        row.addView(sw);
        card.addView(row);
    }

    private static void addActionRow(Activity activity, StudioDrawables.Palette p,
                                     LinearLayout card, String title, String valueLabel,
                                     Runnable onTap) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setClickable(true);
        row.setFocusable(true);
        row.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final TextView titleTv = new TextView(activity);
        titleTv.setText(title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        row.addView(titleTv, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        if (valueLabel != null && !valueLabel.isEmpty()) {
            final TextView valTv = new TextView(activity);
            valTv.setText(valueLabel);
            valTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            valTv.setTextColor(p.inkSecondary);
            final LinearLayout.LayoutParams vLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            vLp.rightMargin = UiModels.dp(activity, 6f);
            row.addView(valTv, vLp);
        }

        final ImageView chev = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.CHEVRON_RIGHT, p.inkMuted, 17f);
        row.addView(chev, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 17f), UiModels.dp(activity, 17f)));

        UiModels.attachPressScale(row);
        row.setOnClickListener(v -> onTap.run());
        card.addView(row);
    }

    private static void tintSeekBar(SeekBar bar, StudioDrawables.Palette p) {
        bar.setProgressTintList(ColorStateList.valueOf(p.accent));
        bar.setThumbTintList(ColorStateList.valueOf(p.accent));
        bar.setProgressBackgroundTintList(ColorStateList.valueOf(p.subtle));
    }

    private static void tintSwitch(Switch sw, StudioDrawables.Palette p) {
        final int[][] states = new int[][] {
            new int[] { android.R.attr.state_checked },
            new int[] {}
        };
        sw.setTrackTintList(new ColorStateList(states, new int[] {
            ThemeTokens.withAlpha(p.accent, 0x99),
            p.subtle
        }));
        sw.setThumbTintList(new ColorStateList(states, new int[] {
            p.accent,
            p.dark ? 0xFFAEACA8 : 0xFFFFFFFF
        }));
    }

    private interface StringConsumer { void accept(String value); }
    private interface IntConsumer { void accept(int value); }
    private interface FloatConsumer { void accept(float value); }
    private interface BoolConsumer { void accept(boolean value); }
    private interface FloatFormatter { String format(float value); }
}
