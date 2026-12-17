package dev.deskmate.client;

import android.app.Activity;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ClipDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.LayerDrawable;
import android.text.Editable;
import android.text.InputFilter;
import android.text.InputType;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;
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
 * HarmonyOS SettingsView.ets:
 *  - Tablet / Wide (>= 600dp): Full-width split with left 220dp 10-category nav
 *    (48dp rows, active = white 14dp card + accent icon + ink bold text) and
 *    right 18dp white card starting directly with the first setting row.
 *  - Phone Portrait: 10-group Accordion with 14dp header bars and 16dp body cards.
 */
final class SettingsSection {
    interface Callbacks {
        void onBack();
        void onSelectCategory(UiModels.SettingsCategory category);
        void onToggleResolutionExpanded();
        void onToggleRefreshExpanded();
        void onToggleDefaultConnectExpanded();
        void onToggleDownloadGuideExpanded();
        void onTogglePrivacyExpanded();
        void onSelectResolution(String key);
        void onApplyCustomResolution(String widthText, String heightText);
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
        void onSelectCanvasGestureActivation(String mode);
        void onToggleAudioPlayback(boolean enabled);
        void onToggleMicNoiseSuppression(boolean enabled);
        void onToggleClipboardSync(boolean enabled);
        void onSelectAccentPreset(String presetKey);
        void onApplyCustomAccentHex(String hex);
        void onSelectAppearanceMode(String mode);
        void onToggleFpsBadge(boolean enabled);
        void onToggleReduceMotion(boolean enabled);
        void onCopyDiagnostics();
        void onOpenDiagnosticsPage();
        void onReconnectSession();
    }

    static final class State {
        UiModels.SettingsCategory activeCategory = UiModels.SettingsCategory.VIDEO;
        UiModels.SettingsCategory expandedPhoneCategory = UiModels.SettingsCategory.VIDEO;

        boolean resolutionExpanded;
        boolean refreshExpanded;
        boolean defaultConnectExpanded;
        boolean downloadGuideExpanded;
        boolean privacyExpanded;
        boolean pendingReconnect;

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
        boolean isConnected;
        boolean hostSupportsHdr10 = true;

        // 2. 画面
        String safeAreaMode = DeviceLayout.SAFE_AREA_AUTO;
        String orientationMode = DeviceLayout.ORIENTATION_LANDSCAPE;
        boolean transitionMaskEnabled = true;

        // 3. 连接
        String defaultConnectMode = DefaultConnectModePolicy.MODE_STAY_HOME;
        String lastWorkMode = "";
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
        String canvasGestureActivation = CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW;

        // 6. 音频
        boolean audioPlayback = true;
        boolean micNoiseSuppression = true;

        // 7. 剪贴板
        boolean clipboardSync = true;

        // 8. 界面
        String accentPreset = ThemeTokens.ACCENT_AMBER;
        String accentCustomHex = "#F5B82E";
        String appearanceMode = ThemeTokens.APPEARANCE_SYSTEM;
        boolean showFpsBadge;
        boolean reduceMotion;

        // 9. 诊断
        ThemeTokens.StabilityLevel stabilityLevel = ThemeTokens.StabilityLevel.WAITING;
        String stabilityHeadline = "● 等待连接";
        String stabilityDetail = "尚未连接电脑";
        boolean copiedDiagnostics;

        // 10. 关于
        String versionName = "2.0.0";
        int versionCode = 1;
        String packageName = "dev.deskmate.client";
        boolean isPhone;
    }

    static final String TAG_TABLET_NAV_SCROLL = "settings_tablet_nav_scroll";
    static final String TAG_TABLET_RIGHT_SCROLL = "settings_tablet_right_scroll";
    static final String TAG_PHONE_ACCORDION_SCROLL = "settings_phone_accordion_scroll";
    private static final String TAG_DIAG_HEADLINE = "settings_diag_headline";
    private static final String TAG_DIAG_SUB = "settings_diag_sub";
    private static final String TAG_DIAG_COPY_BTN = "settings_diag_copy_btn";

    private static final String[][] ANDROID_PRIVACY_SECTIONS = {
        {
            "1. 我们收集的信息",
            "桌伴副屏不收集、不上传、不存储您的个人信息。应用不接入广告、统计分析或第三方 SDK。"
        },
        {
            "2. 本地处理的数据",
            "为实现有线或局域网扩展屏、键鼠触控与音频同步功能，应用仅在本地 USB 配件或局域网私网直连通道中实时处理画面与输入，不联网上传、不写入外部存储。"
        },
        {
            "3. 设备与权限",
            "USB 配件接口仅在您确认系统弹窗后用于本地直连；摄像头权限（CAMERA）仅在您主动点击扫码配对时按需申请用于本地离线识别二维码；麦克风权限（RECORD_AUDIO）仅在主动开启平板麦克风时前台按需申请，零后台录音。"
        },
        {
            "4. 联系我们",
            "如有隐私疑问，请联系 " + AboutSection.CONTACT_EMAIL + "。"
        }
    };

    private SettingsSection() {}

    static void updateDiagnosticsSummary(View settingsRoot,
                                         StudioDrawables.Palette p,
                                         ThemeTokens.StabilityLevel level,
                                         String headline,
                                         String detail,
                                         boolean copied) {
        if (settingsRoot == null || p == null || level == null) {
            return;
        }
        final View titleView = settingsRoot.findViewWithTag(TAG_DIAG_HEADLINE);
        if (titleView instanceof TextView) {
            final TextView tv = (TextView) titleView;
            UiModels.setTextIfChanged(tv, headline);
            final int color = (level == ThemeTokens.StabilityLevel.EXCELLENT
                || level == ThemeTokens.StabilityLevel.GOOD)
                ? p.onlineText
                : (level == ThemeTokens.StabilityLevel.FLUCTUATING ? p.warning : p.inkSecondary);
            tv.setTextColor(color);
        }
        final View subView = settingsRoot.findViewWithTag(TAG_DIAG_SUB);
        if (subView instanceof TextView) {
            UiModels.setTextIfChanged((TextView) subView, detail != null ? detail : level.subtitle);
        }
        final View copyView = settingsRoot.findViewWithTag(TAG_DIAG_COPY_BTN);
        if (copyView instanceof TextView) {
            UiModels.setTextIfChanged((TextView) copyView, copied ? "已复制" : "复制完整日志");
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

        final int padH = UiModels.dp(activity, wide ? 20f : 16f);
        final View topBar = buildTopBar(activity, palette, cb);
        topBar.setPadding(padH, UiModels.dp(activity, 14f),
            UiModels.dp(activity, wide ? 24f : 16f), UiModels.dp(activity, 10f));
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
            activity, palette, 36f, 16f,
            palette.surface, palette.hairline, 0.8f,
            VectorGlyphDrawable.Glyph.BACK, palette.ink, "返回",
            cb::onBack);
        final LinearLayout.LayoutParams backLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 36f), UiModels.dp(activity, 36f));
        backLp.rightMargin = UiModels.dp(activity, 10f);
        bar.addView(backBtn, backLp);

        final LinearLayout titleCol = new LinearLayout(activity);
        titleCol.setOrientation(LinearLayout.VERTICAL);

        final TextView title = new TextView(activity);
        title.setText("设置");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 17f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.ink);
        titleCol.addView(title);

        final TextView sub = new TextView(activity);
        sub.setText("自定义副屏体验");
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        sub.setTextColor(palette.inkSecondary);
        titleCol.addView(sub);

        bar.addView(titleCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return bar;
    }

    /**
     * Tablet (>= 600dp): Full-width split with 220dp left nav (48dp rows, white
     * active card) and right 18dp white card starting directly with settings rows.
     */
    private static View buildTabletSplit(Activity activity,
                                         StudioDrawables.Palette palette,
                                         State state,
                                         Callbacks cb) {
        final LinearLayout split = new LinearLayout(activity);
        split.setOrientation(LinearLayout.HORIZONTAL);
        split.setPadding(
            UiModels.dp(activity, 20f), UiModels.dp(activity, 4f),
            UiModels.dp(activity, 24f), 0);

        // Left 220dp nav
        final ScrollView navScroll = new ScrollView(activity);
        navScroll.setTag(TAG_TABLET_NAV_SCROLL);
        navScroll.setVerticalScrollBarEnabled(false);
        final LinearLayout navCol = new LinearLayout(activity);
        navCol.setOrientation(LinearLayout.VERTICAL);
        navCol.setPadding(0, UiModels.dp(activity, 2f), 0, UiModels.dp(activity, 16f));

        final UiModels.SettingsCategory[] cats = UiModels.SettingsCategory.values();
        for (int i = 0; i < cats.length; i++) {
            final UiModels.SettingsCategory cat = cats[i];
            final boolean active = cat == state.activeCategory;
            final LinearLayout item = new LinearLayout(activity);
            item.setOrientation(LinearLayout.HORIZONTAL);
            item.setGravity(Gravity.CENTER_VERTICAL);
            item.setClickable(true);
            item.setFocusable(true);
            item.setMinimumHeight(UiModels.dp(activity, 48f));
            item.setPadding(
                UiModels.dp(activity, 14f), UiModels.dp(activity, 10f),
                UiModels.dp(activity, 14f), UiModels.dp(activity, 10f));
            item.setBackground(StudioDrawables.card(
                activity,
                active ? palette.surface : Color.TRANSPARENT,
                active ? palette.hairline : Color.TRANSPARENT,
                14f,
                active ? 0.8f : 0f));
            if (active && !palette.dark) {
                item.setElevation(UiModels.dp(activity, 1f));
            }

            final SettingsCategoryIconView icon = new SettingsCategoryIconView(
                activity, cat, active ? palette.accentDeep : palette.inkSecondary);
            final int iPx = UiModels.dp(activity, 19f);
            final LinearLayout.LayoutParams iLp = new LinearLayout.LayoutParams(iPx, iPx);
            iLp.rightMargin = UiModels.dp(activity, 10f);
            item.addView(icon, iLp);

            final TextView lbl = new TextView(activity);
            lbl.setText(cat.title);
            lbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15f);
            lbl.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            lbl.setTextColor(active ? palette.ink : palette.inkSecondary);
            lbl.setSingleLine(true);
            item.addView(lbl, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            UiModels.attachPressScale(item);
            item.setOnClickListener(v -> cb.onSelectCategory(cat));
            navCol.addView(item, UiModels.bottomMarginLp(activity, 6f));
        }
        navScroll.addView(navCol, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        final LinearLayout.LayoutParams navLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 220f), ViewGroup.LayoutParams.MATCH_PARENT);
        navLp.rightMargin = UiModels.dp(activity, 16f);
        split.addView(navScroll, navLp);

        // Right: Single 18dp white card starting directly with settings rows
        final ScrollView rightScroll = new ScrollView(activity);
        rightScroll.setTag(TAG_TABLET_RIGHT_SCROLL);
        rightScroll.setVerticalScrollBarEnabled(false);

        final LinearLayout rightWrap = new LinearLayout(activity);
        rightWrap.setOrientation(LinearLayout.VERTICAL);
        rightWrap.setPadding(0, UiModels.dp(activity, 2f), 0, UiModels.dp(activity, 24f));

        if (state.pendingReconnect) {
            rightWrap.addView(buildReconnectBanner(activity, palette, cb),
                UiModels.bottomMarginLp(activity, 10f));
        }

        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(
            UiModels.dp(activity, 20f), UiModels.dp(activity, 4f),
            UiModels.dp(activity, 20f), UiModels.dp(activity, 12f));
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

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
     * Phone Portrait: 10-group Accordion with 14dp header bars and 16dp cards.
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
            UiModels.dp(activity, 14f), UiModels.dp(activity, 2f),
            UiModels.dp(activity, 14f), UiModels.dp(activity, 24f));

        if (state.pendingReconnect) {
            col.addView(buildReconnectBanner(activity, palette, cb),
                UiModels.bottomMarginLp(activity, 10f));
        }

        final UiModels.SettingsCategory[] cats = UiModels.SettingsCategory.values();
        for (int i = 0; i < cats.length; i++) {
            final UiModels.SettingsCategory cat = cats[i];
            final boolean expanded = cat == state.expandedPhoneCategory;

            final LinearLayout header = new LinearLayout(activity);
            header.setOrientation(LinearLayout.HORIZONTAL);
            header.setGravity(Gravity.CENTER_VERTICAL);
            header.setClickable(true);
            header.setFocusable(true);
            header.setPadding(
                UiModels.dp(activity, 10f), UiModels.dp(activity, 10f),
                UiModels.dp(activity, 14f), UiModels.dp(activity, 10f));
            header.setBackground(StudioDrawables.card(
                activity, palette.surface, palette.hairline, 14f, 0.8f));

            final FrameLayout iconBox = new FrameLayout(activity);
            iconBox.setBackground(StudioDrawables.card(
                activity, expanded ? palette.accentSoft : palette.subtle,
                Color.TRANSPARENT, 9f, 0f));
            final SettingsCategoryIconView icon = new SettingsCategoryIconView(
                activity, cat, expanded ? palette.accentDeep : palette.inkSecondary);
            final int iPx = UiModels.dp(activity, 15f);
            iconBox.addView(icon, new FrameLayout.LayoutParams(iPx, iPx, Gravity.CENTER));
            final LinearLayout.LayoutParams boxLp = new LinearLayout.LayoutParams(
                UiModels.dp(activity, 30f), UiModels.dp(activity, 30f));
            boxLp.rightMargin = UiModels.dp(activity, 10f);
            header.addView(iconBox, boxLp);

            final TextView title = new TextView(activity);
            title.setText(cat.title);
            title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
            title.setTypeface(Typeface.DEFAULT_BOLD);
            title.setTextColor(palette.ink);
            header.addView(title, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            final ImageView chev = UiIcons.glyphImage(
                activity,
                expanded ? VectorGlyphDrawable.Glyph.CHEVRON_DOWN : VectorGlyphDrawable.Glyph.CHEVRON_RIGHT,
                expanded ? palette.ink : palette.inkMuted, 15f);
            header.addView(chev, new LinearLayout.LayoutParams(
                UiModels.dp(activity, 15f), UiModels.dp(activity, 15f)));

            UiModels.attachPressScale(header);
            header.setOnClickListener(v -> cb.onSelectCategory(cat));
            col.addView(header, UiModels.bottomMarginLp(activity, expanded ? 8f : 10f));

            if (expanded) {
                final LinearLayout bodyCard = new LinearLayout(activity);
                bodyCard.setOrientation(LinearLayout.VERTICAL);
                bodyCard.setPadding(
                    UiModels.dp(activity, 15f), UiModels.dp(activity, 2f),
                    UiModels.dp(activity, 15f), UiModels.dp(activity, 6f));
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

    private static View buildReconnectBanner(Activity activity, StudioDrawables.Palette p, Callbacks cb) {
        final LinearLayout banner = new LinearLayout(activity);
        banner.setOrientation(LinearLayout.HORIZONTAL);
        banner.setGravity(Gravity.CENTER_VERTICAL);
        banner.setPadding(
            UiModels.dp(activity, 14f), UiModels.dp(activity, 9f),
            UiModels.dp(activity, 14f), UiModels.dp(activity, 9f));
        banner.setBackground(StudioDrawables.card(
            activity, p.accentSoft, Color.TRANSPARENT, 14f, 0f));

        final TextView msg = new TextView(activity);
        msg.setText("部分设置需重连会话后生效");
        msg.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        msg.setTextColor(p.accentDeep);
        banner.addView(msg, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView btn = new TextView(activity);
        btn.setText("立即重连");
        btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        btn.setTypeface(Typeface.DEFAULT_BOLD);
        btn.setTextColor(p.accentFg);
        btn.setGravity(Gravity.CENTER);
        btn.setPadding(UiModels.dp(activity, 12f), 0, UiModels.dp(activity, 12f), 0);
        btn.setBackground(StudioDrawables.accentButton(activity, p));
        UiModels.attachPressScale(btn);
        btn.setOnClickListener(v -> cb.onReconnectSession());
        banner.addView(btn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 28f)));
        return banner;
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
                buildAboutGroup(activity, palette, card, s, cb, compact);
                break;
        }
    }

    // ==================== 1. 视频 ====================
    private static void buildVideoGroup(Activity activity, StudioDrawables.Palette p,
                                        LinearLayout card, State s, Callbacks cb, boolean compact) {
        // 1. 输出分辨率 (disclosure row, collapsed by default)
        addDisclosureRow(
            activity, p, card,
            "输出分辨率",
            UiModels.resolutionDisplayName(s.resolutionKey, s.customWidth, s.customHeight),
            s.resolutionExpanded,
            cb::onToggleResolutionExpanded,
            s.resolutionExpanded ? buildResolutionPanel(activity, p, s, cb, compact) : null);

        addDivider(activity, p, card);

        // 2. 目标刷新率 (disclosure row, collapsed by default)
        addDisclosureRow(
            activity, p, card,
            "目标刷新率",
            UiModels.refreshDisplayName(s.refreshHz),
            s.refreshExpanded,
            cb::onToggleRefreshExpanded,
            s.refreshExpanded ? buildRefreshPanel(activity, p, s, cb, compact) : null);

        addDivider(activity, p, card);

        // 3. 视频编码格式 (centered capsule)
        addPillSegmentRow(activity, p, card, "视频编码格式", "",
            UiModels.CODEC_VALUES, UiModels.CODEC_TITLES, s.codec,
            null, compact, false, cb::onSelectCodec);

        addDivider(activity, p, card);

        // 4. 画质偏好 (centered capsule)
        addPillSegmentRow(activity, p, card, "画质偏好", "",
            new String[] { "0", "1" }, new String[] { "标准流畅", "文字清晰" },
            String.valueOf(s.streamQuality),
            null, compact, false,
            val -> cb.onSelectStreamQuality(Integer.parseInt(val)));

        addDivider(activity, p, card);

        // 5. 码率上限 (single-row slider on right)
        addBitrateSliderRow(activity, p, card, s.maxBitrateMbps, compact, cb::onChangeMaxBitrateMbps);

        addDivider(activity, p, card);

        // 6. 色彩空间 (centered capsule)
        addPillSegmentRow(activity, p, card, "色彩空间", "",
            new String[] { "0", "1", "2" }, UiModels.COLOR_PROFILE_TITLES,
            String.valueOf(s.colorProfile),
            null, compact, false,
            val -> cb.onSelectColorProfile(Integer.parseInt(val)));

        addDivider(activity, p, card);

        // 7. 10-bit / 真 HDR (centered dense capsule)
        final boolean[] hdrEnabled = {
            true,
            s.supports10Bit && (!s.isConnected || s.hostSupportsHdr10),
            s.supports10Bit && s.supportsHdr10 && (!s.isConnected || s.hostSupportsHdr10)
        };
        addPillSegmentRow(activity, p, card, "10-bit / 真 HDR", "需电脑与本机均支持 HEVC Main10",
            new String[] { "0", "1", "2" }, UiModels.DYNAMIC_RANGE_TITLES,
            String.valueOf(s.dynamicRange),
            hdrEnabled, compact, true,
            val -> cb.onSelectDynamicRange(Integer.parseInt(val)));
    }

    private static View buildResolutionPanel(Activity activity, StudioDrawables.Palette p,
                                             State s, Callbacks cb, boolean compact) {
        final LinearLayout panel = new LinearLayout(activity);
        panel.setOrientation(LinearLayout.VERTICAL);

        final int cols = compact ? 2 : 4;
        final int total = UiModels.RESOLUTION_VALUES.length;
        for (int i = 0; i < total; i += cols) {
            final LinearLayout line = new LinearLayout(activity);
            line.setOrientation(LinearLayout.HORIZONTAL);
            for (int c = 0; c < cols; c++) {
                final int idx = i + c;
                final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                if (c + 1 < cols) {
                    lp.rightMargin = UiModels.dp(activity, 8f);
                }
                if (idx < total) {
                    final String val = UiModels.RESOLUTION_VALUES[idx];
                    final boolean sel = val.equals(s.resolutionKey);
                    final LinearLayout btn = new LinearLayout(activity);
                    btn.setOrientation(LinearLayout.VERTICAL);
                    btn.setGravity(Gravity.CENTER);
                    btn.setClickable(true);
                    btn.setFocusable(true);
                    btn.setPadding(
                        UiModels.dp(activity, 6f), UiModels.dp(activity, 8f),
                        UiModels.dp(activity, 6f), UiModels.dp(activity, 8f));
                    btn.setBackground(StudioDrawables.card(
                        activity,
                        sel ? p.accentSoft : p.subtle,
                        sel ? p.accent : Color.TRANSPARENT,
                        10f, sel ? 1f : 0f));

                    final TextView t = new TextView(activity);
                    t.setText(UiModels.RESOLUTION_TITLES[idx]);
                    t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
                    t.setTypeface(Typeface.DEFAULT_BOLD);
                    t.setTextColor(sel ? p.accentDeep : p.ink);
                    t.setSingleLine(true);
                    t.setGravity(Gravity.CENTER);
                    btn.addView(t);

                    final TextView sub = new TextView(activity);
                    sub.setText(UiModels.RESOLUTION_SUBTITLES[idx]);
                    sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
                    sub.setTextColor(p.inkMuted);
                    sub.setSingleLine(true);
                    sub.setGravity(Gravity.CENTER);
                    btn.addView(sub);

                    UiModels.attachPressScale(btn);
                    btn.setOnClickListener(v -> cb.onSelectResolution(val));
                    line.addView(btn, lp);
                } else {
                    line.addView(new View(activity), lp);
                }
            }
            panel.addView(line, UiModels.bottomMarginLp(activity, 8f));
        }

        if ("custom".equals(s.resolutionKey)) {
            final LinearLayout customRow = new LinearLayout(activity);
            customRow.setOrientation(LinearLayout.HORIZONTAL);
            customRow.setGravity(Gravity.CENTER_VERTICAL);
            final LinearLayout.LayoutParams cRowLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            cRowLp.topMargin = UiModels.dp(activity, 4f);

            final EditText wEdit = makeCompactInput(
                activity, p, "宽", String.valueOf(s.customWidth), InputType.TYPE_CLASS_NUMBER);
            customRow.addView(wEdit, new LinearLayout.LayoutParams(0, UiModels.dp(activity, 34f), 1f));

            final TextView cross = new TextView(activity);
            cross.setText("×");
            cross.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
            cross.setTextColor(p.inkMuted);
            cross.setGravity(Gravity.CENTER);
            final LinearLayout.LayoutParams xLp = new LinearLayout.LayoutParams(
                UiModels.dp(activity, 24f), ViewGroup.LayoutParams.WRAP_CONTENT);
            customRow.addView(cross, xLp);

            final EditText hEdit = makeCompactInput(
                activity, p, "高", String.valueOf(s.customHeight), InputType.TYPE_CLASS_NUMBER);
            final LinearLayout.LayoutParams hLp = new LinearLayout.LayoutParams(
                0, UiModels.dp(activity, 34f), 1f);
            hLp.rightMargin = UiModels.dp(activity, 8f);
            customRow.addView(hEdit, hLp);

            final TextView applyBtn = new TextView(activity);
            applyBtn.setText("应用");
            applyBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            applyBtn.setTypeface(Typeface.DEFAULT_BOLD);
            applyBtn.setTextColor(p.accentFg);
            applyBtn.setGravity(Gravity.CENTER);
            applyBtn.setPadding(UiModels.dp(activity, 12f), 0, UiModels.dp(activity, 12f), 0);
            applyBtn.setBackground(StudioDrawables.card(
                activity, p.accent, Color.TRANSPARENT, 9f, 0f));
            UiModels.attachPressScale(applyBtn);
            applyBtn.setOnClickListener(v -> cb.onApplyCustomResolution(
                wEdit.getText() != null ? wEdit.getText().toString().trim() : "",
                hEdit.getText() != null ? hEdit.getText().toString().trim() : ""));
            customRow.addView(applyBtn, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 34f)));

            panel.addView(customRow, cRowLp);
        }

        return panel;
    }

    private static View buildRefreshPanel(Activity activity, StudioDrawables.Palette p,
                                          State s, Callbacks cb, boolean compact) {
        final LinearLayout panel = new LinearLayout(activity);
        panel.setOrientation(LinearLayout.VERTICAL);

        final int cols = compact ? 3 : 4;
        final int total = UiModels.REFRESH_VALUES.length;
        for (int i = 0; i < total; i += cols) {
            final LinearLayout line = new LinearLayout(activity);
            line.setOrientation(LinearLayout.HORIZONTAL);
            for (int c = 0; c < cols; c++) {
                final int idx = i + c;
                final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    0, UiModels.dp(activity, 34f), 1f);
                if (c + 1 < cols) {
                    lp.rightMargin = UiModels.dp(activity, 8f);
                }
                if (idx < total) {
                    final int hzVal = UiModels.REFRESH_VALUES[idx];
                    final boolean sel = (s.refreshHz == hzVal);
                    final TextView btn = new TextView(activity);
                    btn.setText(UiModels.REFRESH_TITLES[idx]);
                    btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
                    btn.setTypeface(Typeface.DEFAULT_BOLD);
                    btn.setTextColor(sel ? p.accentDeep : p.ink);
                    btn.setGravity(Gravity.CENTER);
                    btn.setSingleLine(true);
                    btn.setFontFeatureSettings("tnum");
                    btn.setBackground(StudioDrawables.card(
                        activity,
                        sel ? p.accentSoft : p.subtle,
                        sel ? p.accent : Color.TRANSPARENT,
                        10f, sel ? 1f : 0f));
                    UiModels.attachPressScale(btn);
                    btn.setOnClickListener(v -> cb.onSelectRefreshHz(hzVal));
                    line.addView(btn, lp);
                } else {
                    line.addView(new View(activity), lp);
                }
            }
            panel.addView(line, UiModels.bottomMarginLp(activity, i + cols < total ? 8f : 0f));
        }
        return panel;
    }

    // ==================== 2. 画面 ====================
    private static void buildDisplayGroup(Activity activity, StudioDrawables.Palette p,
                                          LinearLayout card, State s, Callbacks cb, boolean compact) {
        addPillSegmentRow(activity, p, card, "安全区适配", "",
            UiModels.SAFE_AREA_VALUES, new String[] { "自动", "避让刘海", "全屏铺满" },
            s.safeAreaMode, null, compact, false, cb::onSelectSafeArea);

        addDivider(activity, p, card);
        addPillSegmentRow(activity, p, card, "副屏方向", "",
            UiModels.ORIENTATION_VALUES, new String[] { "横屏", "竖屏", "跟随旋转" },
            s.orientationMode, null, compact, false, cb::onSelectOrientation);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "切模式过渡兜底画面", "新画面首帧就绪前不滞留旧帧",
            s.transitionMaskEnabled, cb::onToggleTransitionMask);
    }

    // ==================== 3. 连接 ====================
    private static void buildConnectGroup(Activity activity, StudioDrawables.Palette p,
                                          LinearLayout card, State s, Callbacks cb, boolean compact) {
        addDisclosureRow(
            activity, p, card,
            "连接后默认进入模式",
            DefaultConnectModePolicy.preferenceTitle(s.defaultConnectMode),
            s.defaultConnectExpanded,
            cb::onToggleDefaultConnectExpanded,
            s.defaultConnectExpanded ? buildDefaultConnectPanel(activity, p, s, cb, compact) : null);

        addDivider(activity, p, card);
        addPillSegmentRow(activity, p, card, "局域网 UDP + FEC 抗抖动", "仅私网传输 · 零公网外联",
            new String[] {
                String.valueOf(LanClientPolicy.FEC_AUTO),
                String.valueOf(LanClientPolicy.FEC_HIGH),
                String.valueOf(LanClientPolicy.FEC_OFF)
            },
            new String[] { "自动", "高抗丢包", "关闭" },
            String.valueOf(LanClientPolicy.normalizeFecMode(s.lanFecLevel)),
            null, compact, false,
            val -> cb.onSelectLanFecLevel(Integer.parseInt(val)));

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "有线优先", "同设备插线自动切换 USB",
            s.wiredFirst, cb::onToggleWiredFirst);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "断线自动重连", "网络或线缆波动时自动恢复",
            s.autoReconnect, cb::onToggleAutoReconnect);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "插线自动唤起", "接入电脑 USB 时自动打开桌伴",
            s.usbAutoLaunch, cb::onToggleUsbAutoLaunch);
    }

    private static View buildDefaultConnectPanel(Activity activity, StudioDrawables.Palette p,
                                                 State s, Callbacks cb, boolean compact) {
        final LinearLayout panel = new LinearLayout(activity);
        panel.setOrientation(LinearLayout.VERTICAL);

        final java.util.List<DefaultConnectModePolicy.Option> opts = new java.util.ArrayList<>();
        for (DefaultConnectModePolicy.Option opt : DefaultConnectModePolicy.options()) {
            if (s.isPhone && DefaultConnectModePolicy.MODE_DRAWING_TABLET.equals(opt.value)) {
                continue;
            }
            opts.add(opt);
        }
        final int cols = compact ? 2 : 3;
        for (int i = 0; i < opts.size(); i += cols) {
            final LinearLayout line = new LinearLayout(activity);
            line.setOrientation(LinearLayout.HORIZONTAL);
            for (int c = 0; c < cols; c++) {
                final int idx = i + c;
                final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    0, UiModels.dp(activity, 36f), 1f);
                if (c + 1 < cols) {
                    lp.rightMargin = UiModels.dp(activity, 8f);
                }
                if (idx < opts.size()) {
                    final DefaultConnectModePolicy.Option opt = opts.get(idx);
                    final boolean sel = opt.value.equals(
                        DefaultConnectModePolicy.normalizePreference(s.defaultConnectMode));
                    final TextView btn = new TextView(activity);
                    btn.setText(opt.title);
                    btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
                    btn.setTypeface(Typeface.DEFAULT_BOLD);
                    btn.setTextColor(sel ? p.accentDeep : p.ink);
                    btn.setGravity(Gravity.CENTER);
                    btn.setSingleLine(true);
                    btn.setBackground(StudioDrawables.card(
                        activity,
                        sel ? p.accentSoft : p.subtle,
                        sel ? p.accent : Color.TRANSPARENT,
                        10f, sel ? 1f : 0f));
                    UiModels.attachPressScale(btn);
                    btn.setOnClickListener(v -> cb.onSelectDefaultConnectMode(opt.value));
                    line.addView(btn, lp);
                } else {
                    line.addView(new View(activity), lp);
                }
            }
            panel.addView(line, UiModels.bottomMarginLp(activity, i + cols < opts.size() ? 8f : 0f));
        }
        return panel;
    }

    // ==================== 4. 触控 ====================
    private static void buildTouchGroup(Activity activity, StudioDrawables.Palette p,
                                        LinearLayout card, State s, Callbacks cb, boolean compact) {
        addFloatSliderRow(activity, p, card, "触控板指针速度", "",
            UiModels.TRACKPAD_SPEED_MIN, UiModels.TRACKPAD_SPEED_MAX,
            UiModels.TRACKPAD_SPEED_STEP, s.trackpadSpeed, compact,
            v -> String.format(Locale.US, "%.2f×", v),
            cb::onChangeTrackpadSpeed);

        addDivider(activity, p, card);
        addFloatSliderRow(activity, p, card, "双指滚轮速度", "",
            UiModels.TRACKPAD_SCROLL_SPEED_MIN, UiModels.TRACKPAD_SCROLL_SPEED_MAX,
            UiModels.TRACKPAD_SCROLL_SPEED_STEP, s.scrollSpeed, compact,
            v -> String.format(Locale.US, "%.2f×", v),
            cb::onChangeScrollSpeed);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "全模式三指手势", "上滑多任务 · 左右切换桌面",
            s.threeFingerGesture, cb::onToggleThreeFingerGesture);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "macOS 四指调度中心适配", "支持四指唤起全部窗口",
            s.macFourFingerGesture, cb::onToggleMacFourFingerGesture);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "虚拟键盘触感反馈", "按键时触发轻度线性震动",
            s.hapticsEnabled, cb::onToggleHaptics);
    }

    // ==================== 5. 手写笔 ====================
    private static void buildStylusGroup(Activity activity, StudioDrawables.Palette p,
                                         LinearLayout card, State s, Callbacks cb, boolean compact) {
        addActionRow(activity, p, card, "压感曲线设置", s.pressureCurveSummary,
            cb::onOpenPressureCurveDialog);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "仅手写笔模式", "绘画时彻底屏蔽手掌误触",
            s.stylusOnly, cb::onToggleStylusOnly);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "笔手并行双指手势", "画布双指缩放、旋转与撤销",
            s.penFingerGesture, cb::onTogglePenFingerGesture);

        if (s.penFingerGesture) {
            addDivider(activity, p, card);
            addPillSegmentRow(activity, p, card, "画布手势激活时机", "",
                new String[] {
                    CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW,
                    CanvasGestureRecognizer.ACTIVATION_ALWAYS
                },
                new String[] { "用笔后 10 秒", "始终启用" },
                s.canvasGestureActivation, null, compact, false,
                cb::onSelectCanvasGestureActivation);
        }
    }

    // ==================== 6. 音频 ====================
    private static void buildAudioGroup(Activity activity, StudioDrawables.Palette p,
                                        LinearLayout card, State s, Callbacks cb, boolean compact) {
        addSwitchRow(activity, p, card, "接收电脑音频播放", "将电脑系统声音低延迟回传至本机",
            s.audioPlayback, cb::onToggleAudioPlayback);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "前台麦克风降噪", "按需前台开启，零后台录音",
            s.micNoiseSuppression, cb::onToggleMicNoiseSuppression);
    }

    // ==================== 7. 剪贴板 ====================
    private static void buildClipboardGroup(Activity activity, StudioDrawables.Palette p,
                                            LinearLayout card, State s, Callbacks cb, boolean compact) {
        addSwitchRow(activity, p, card, "接收跨端剪贴板同步", "同步电脑复制的纯文本（上限 64 KB）",
            s.clipboardSync, cb::onToggleClipboardSync);
    }

    // ==================== 8. 界面 ====================
    private static void buildAppearanceGroup(Activity activity, StudioDrawables.Palette p,
                                             LinearLayout card, State s, Callbacks cb, boolean compact) {
        final LinearLayout colorSection = new LinearLayout(activity);
        colorSection.setOrientation(LinearLayout.VERTICAL);
        colorSection.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f));

        // Title + 6 preset dots on same row (matching SettingsView.ets:1221-1239)
        final LinearLayout hdrRow = new LinearLayout(activity);
        hdrRow.setOrientation(LinearLayout.HORIZONTAL);
        hdrRow.setGravity(Gravity.CENTER_VERTICAL);

        final TextView title = new TextView(activity);
        title.setText("全局主题色");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(p.ink);
        hdrRow.addView(title, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final LinearLayout dotRow = new LinearLayout(activity);
        dotRow.setOrientation(LinearLayout.HORIZONTAL);
        dotRow.setGravity(Gravity.CENTER_VERTICAL);
        for (int i = 0; i < ThemeTokens.PRESET_ACCENTS.length; i++) {
            final ThemeTokens.AccentPreset preset = ThemeTokens.PRESET_ACCENTS[i];
            final boolean selected = preset.key.equals(s.accentPreset);
            final View dot = new View(activity);
            dot.setClickable(true);
            dot.setFocusable(true);
            dot.setContentDescription(preset.label);
            dot.setBackground(StudioDrawables.circleButton(
                activity,
                preset.primary,
                selected ? p.ink : p.hairline,
                selected ? 2.5f : 1.0f));
            final LinearLayout.LayoutParams dLp = new LinearLayout.LayoutParams(
                UiModels.dp(activity, 22f), UiModels.dp(activity, 22f));
            if (i + 1 < ThemeTokens.PRESET_ACCENTS.length) {
                dLp.rightMargin = UiModels.dp(activity, 8f);
            }
            UiModels.attachPressScale(dot);
            dot.setOnClickListener(v -> cb.onSelectAccentPreset(preset.key));
            dotRow.addView(dot, dLp);
        }
        hdrRow.addView(dotRow);
        colorSection.addView(hdrRow, UiModels.bottomMarginLp(activity, 10f));

        // Inline custom #RRGGBB input row (matching SettingsView.ets:1242-1281)
        final LinearLayout customRow = new LinearLayout(activity);
        customRow.setOrientation(LinearLayout.HORIZONTAL);
        customRow.setGravity(Gravity.CENTER_VERTICAL);

        final int initColor = ThemeTokens.parseHexRgb(s.accentCustomHex);
        final View previewDot = new View(activity);
        previewDot.setBackground(StudioDrawables.circleButton(
            activity,
            initColor != 0 ? initColor : p.accent,
            p.hairline, 1f));
        final LinearLayout.LayoutParams pDotLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 20f), UiModels.dp(activity, 20f));
        pDotLp.rightMargin = UiModels.dp(activity, 8f);
        customRow.addView(previewDot, pDotLp);

        final String hexText = !TextUtils.isEmpty(s.accentCustomHex) ? s.accentCustomHex : "#F5B82E";
        final EditText hexEdit = makeCompactInput(
            activity, p, "自定义色值 #RRGGBB", hexText,
            InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_CHARACTERS);
        hexEdit.setTypeface(Typeface.MONOSPACE);
        hexEdit.setFilters(new InputFilter[] { new InputFilter.LengthFilter(7) });

        final TextView errorTv = new TextView(activity);
        errorTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        errorTv.setTextColor(p.danger);
        errorTv.setVisibility(View.GONE);

        hexEdit.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s1, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s1, int a, int b, int c) {}
            @Override
            public void afterTextChanged(Editable e) {
                errorTv.setVisibility(View.GONE);
                final int parsed = ThemeTokens.parseHexRgb(e != null ? e.toString() : "");
                previewDot.setBackground(StudioDrawables.circleButton(
                    activity, parsed != 0 ? parsed : p.accent, p.hairline, 1f));
            }
        });
        final LinearLayout.LayoutParams hexLp = new LinearLayout.LayoutParams(
            0, UiModels.dp(activity, 34f), 1f);
        hexLp.rightMargin = UiModels.dp(activity, 8f);
        customRow.addView(hexEdit, hexLp);

        final TextView applyBtn = new TextView(activity);
        applyBtn.setText("应用");
        applyBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        applyBtn.setTypeface(Typeface.DEFAULT_BOLD);
        applyBtn.setTextColor(p.onInv);
        applyBtn.setGravity(Gravity.CENTER);
        applyBtn.setPadding(UiModels.dp(activity, 12f), 0, UiModels.dp(activity, 12f), 0);
        applyBtn.setBackground(StudioDrawables.primaryButton(activity, p));
        UiModels.attachPressScale(applyBtn);
        applyBtn.setOnClickListener(v -> {
            final String raw = hexEdit.getText() != null ? hexEdit.getText().toString().trim() : "";
            final int parsed = ThemeTokens.parseHexRgb(raw);
            if (parsed == 0) {
                errorTv.setText("请输入 6 位十六进制色值，如 #FF6B8E");
                errorTv.setVisibility(View.VISIBLE);
                return;
            }
            cb.onApplyCustomAccentHex(ThemeTokens.formatHexRgb(parsed));
        });
        customRow.addView(applyBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 32f)));

        colorSection.addView(customRow);
        colorSection.addView(errorTv, UiModels.bottomMarginLp(activity, 0f));
        card.addView(colorSection);

        addDivider(activity, p, card);
        addPillSegmentRow(activity, p, card, "外观风格", "",
            new String[] {
                ThemeTokens.APPEARANCE_LIGHT,
                ThemeTokens.APPEARANCE_DARK,
                ThemeTokens.APPEARANCE_SYSTEM
            },
            new String[] { "浅色", "暖灰深色", "跟随系统" },
            s.appearanceMode, null, compact, false, cb::onSelectAppearanceMode);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "副屏内实时帧率角标", "全屏副屏右上角显示帧率与延迟",
            s.showFpsBadge, cb::onToggleFpsBadge);

        addDivider(activity, p, card);
        addSwitchRow(activity, p, card, "减弱界面动效", "降低切换与弹窗过渡动画幅度",
            s.reduceMotion, cb::onToggleReduceMotion);
    }

    // ==================== 9. 诊断 ====================
    private static void buildDiagnosticsGroup(Activity activity, StudioDrawables.Palette p,
                                              LinearLayout card, State s, Callbacks cb, boolean compact) {
        final LinearLayout topRow = new LinearLayout(activity);
        topRow.setOrientation(LinearLayout.HORIZONTAL);
        topRow.setGravity(Gravity.CENTER_VERTICAL);
        topRow.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f));

        final LinearLayout tCol = new LinearLayout(activity);
        tCol.setOrientation(LinearLayout.VERTICAL);

        final TextView headlineTv = new TextView(activity);
        headlineTv.setTag(TAG_DIAG_HEADLINE);
        headlineTv.setText(s.stabilityHeadline);
        headlineTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        headlineTv.setTypeface(Typeface.DEFAULT_BOLD);
        final int headlineColor = (s.stabilityLevel == ThemeTokens.StabilityLevel.EXCELLENT
            || s.stabilityLevel == ThemeTokens.StabilityLevel.GOOD)
            ? p.onlineText
            : (s.stabilityLevel == ThemeTokens.StabilityLevel.FLUCTUATING ? p.warning : p.inkSecondary);
        headlineTv.setTextColor(headlineColor);
        tCol.addView(headlineTv, UiModels.bottomMarginLp(activity, 2f));

        final TextView subTv = new TextView(activity);
        subTv.setTag(TAG_DIAG_SUB);
        subTv.setText(s.stabilityDetail);
        subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        subTv.setTextColor(p.inkMuted);
        subTv.setFontFeatureSettings("tnum");
        tCol.addView(subTv);

        final LinearLayout.LayoutParams tLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        tLp.rightMargin = UiModels.dp(activity, 10f);
        topRow.addView(tCol, tLp);

        final TextView copyBtn = new TextView(activity);
        copyBtn.setTag(TAG_DIAG_COPY_BTN);
        copyBtn.setText(s.copiedDiagnostics ? "已复制" : "复制完整日志");
        copyBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        copyBtn.setTypeface(Typeface.DEFAULT_BOLD);
        copyBtn.setTextColor(p.onInv);
        copyBtn.setGravity(Gravity.CENTER);
        copyBtn.setPadding(UiModels.dp(activity, 12f), 0, UiModels.dp(activity, 12f), 0);
        copyBtn.setBackground(StudioDrawables.primaryButton(activity, p));
        UiModels.attachPressScale(copyBtn);
        copyBtn.setOnClickListener(v -> cb.onCopyDiagnostics());
        topRow.addView(copyBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 32f)));
        card.addView(topRow);

        addDivider(activity, p, card);

        final LinearLayout viewRow = new LinearLayout(activity);
        viewRow.setOrientation(LinearLayout.HORIZONTAL);
        viewRow.setGravity(Gravity.CENTER_VERTICAL);
        viewRow.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f));

        final TextView viewLbl = new TextView(activity);
        viewLbl.setText("查看连接状态页");
        viewLbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        viewLbl.setTypeface(Typeface.DEFAULT_BOLD);
        viewLbl.setTextColor(p.ink);
        viewRow.addView(viewLbl, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView viewBtn = new TextView(activity);
        viewBtn.setText("查看 ›");
        viewBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        viewBtn.setTypeface(Typeface.DEFAULT_BOLD);
        viewBtn.setTextColor(p.accentDeep);
        viewBtn.setGravity(Gravity.CENTER);
        viewBtn.setPadding(UiModels.dp(activity, 12f), 0, UiModels.dp(activity, 12f), 0);
        viewBtn.setBackground(StudioDrawables.pill(activity, p.accentSoft, Color.TRANSPARENT, 0f));
        UiModels.attachPressScale(viewBtn);
        viewBtn.setOnClickListener(v -> cb.onOpenDiagnosticsPage());
        viewRow.addView(viewBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 30f)));
        card.addView(viewRow);
    }

    // ==================== 10. 关于 ====================
    private static void buildAboutGroup(Activity activity, StudioDrawables.Palette p,
                                        LinearLayout card, State s, Callbacks cb, boolean compact) {
        final LinearLayout header = new LinearLayout(activity);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f));

        final LinearLayout tCol = new LinearLayout(activity);
        tCol.setOrientation(LinearLayout.VERTICAL);
        final TextView name = new TextView(activity);
        name.setText("桌伴副屏 v" + s.versionName);
        name.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        name.setTypeface(Typeface.DEFAULT_BOLD);
        name.setTextColor(p.ink);
        tCol.addView(name, UiModels.bottomMarginLp(activity, 2f));

        final TextView verSub = new TextView(activity);
        verSub.setText("纯本地与局域网直连，无公网通信");
        verSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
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
            UiModels.dp(activity, 8f), UiModels.dp(activity, 3f),
            UiModels.dp(activity, 8f), UiModels.dp(activity, 3f));
        badge.setBackground(StudioDrawables.pill(activity, p.positiveSoft, Color.TRANSPARENT, 0f));
        header.addView(badge);
        card.addView(header);

        addDivider(activity, p, card);

        addDisclosureRow(
            activity, p, card,
            "电脑端获取指引",
            "仅本地文案展示，零外链跳转",
            s.downloadGuideExpanded,
            cb::onToggleDownloadGuideExpanded,
            s.downloadGuideExpanded ? DesktopDownloadCard.build(activity, p, compact) : null);

        addDivider(activity, p, card);

        addDisclosureRow(
            activity, p, card,
            "隐私说明",
            "画面、触控与音频仅在本地直连中实时处理，零公网上传",
            s.privacyExpanded,
            cb::onTogglePrivacyExpanded,
            s.privacyExpanded ? buildPrivacyPanel(activity, p) : null);
    }

    private static View buildPrivacyPanel(Activity activity, StudioDrawables.Palette p) {
        final LinearLayout box = new LinearLayout(activity);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(
            UiModels.dp(activity, 12f), UiModels.dp(activity, 12f),
            UiModels.dp(activity, 12f), UiModels.dp(activity, 12f));
        box.setBackground(StudioDrawables.card(
            activity, p.subtle, Color.TRANSPARENT, 12f, 0f));
        for (int i = 0; i < ANDROID_PRIVACY_SECTIONS.length; i++) {
            final TextView t = new TextView(activity);
            t.setText(ANDROID_PRIVACY_SECTIONS[i][0]);
            t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            t.setTypeface(Typeface.DEFAULT_BOLD);
            t.setTextColor(p.ink);
            box.addView(t, UiModels.bottomMarginLp(activity, 3f));

            final TextView b = new TextView(activity);
            b.setText(ANDROID_PRIVACY_SECTIONS[i][1]);
            b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            b.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
            b.setTextColor(p.inkSecondary);
            box.addView(b, UiModels.bottomMarginLp(activity,
                i + 1 < ANDROID_PRIVACY_SECTIONS.length ? 8f : 0f));
        }
        return box;
    }

    // ==================== Shared Row Primitives (1:1 SettingsView.ets) ====================

    private static void addDivider(Activity activity, StudioDrawables.Palette p, LinearLayout card) {
        card.addView(UiModels.makeHairlineDivider(activity, p.softHairline, 0.8f));
    }

    private static void addDisclosureRow(Activity activity, StudioDrawables.Palette p,
                                         LinearLayout card, String title, String subtitle,
                                         boolean expanded, Runnable onToggle, View expandedBody) {
        final LinearLayout wrap = new LinearLayout(activity);
        wrap.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setClickable(true);
        row.setFocusable(true);
        row.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f));

        final LinearLayout tCol = new LinearLayout(activity);
        tCol.setOrientation(LinearLayout.VERTICAL);
        final TextView titleTv = new TextView(activity);
        titleTv.setText(title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        tCol.addView(titleTv);

        if (!TextUtils.isEmpty(subtitle)) {
            final TextView subTv = new TextView(activity);
            subTv.setText(subtitle);
            subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            subTv.setTextColor(p.inkMuted);
            subTv.setSingleLine(true);
            subTv.setEllipsize(TextUtils.TruncateAt.END);
            subTv.setFontFeatureSettings("tnum");
            final LinearLayout.LayoutParams sLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            sLp.topMargin = UiModels.dp(activity, 2f);
            tCol.addView(subTv, sLp);
        }
        final LinearLayout.LayoutParams tLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        tLp.rightMargin = UiModels.dp(activity, 10f);
        row.addView(tCol, tLp);

        final ImageView chev = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.CHEVRON_RIGHT, p.inkMuted, 16f);
        chev.setRotation(expanded ? 90f : 0f);
        row.addView(chev, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f)));

        row.setOnClickListener(v -> onToggle.run());
        wrap.addView(row);

        if (expanded && expandedBody != null) {
            final LinearLayout bodyWrap = new LinearLayout(activity);
            bodyWrap.setOrientation(LinearLayout.VERTICAL);
            bodyWrap.setPadding(0, 0, 0, UiModels.dp(activity, 12f));
            bodyWrap.addView(expandedBody);
            wrap.addView(bodyWrap);
        }
        card.addView(wrap);
    }

    /**
     * Centered WRAP_CONTENT capsule segmented picker matching SettingsView.ets
     * SettingsPillSegment: surfaceAlt outer track, inv dark capsule + onInv text
     * for the selected item.
     */
    private static void addPillSegmentRow(Activity activity, StudioDrawables.Palette p,
                                          LinearLayout card, String title, String subtitle,
                                          String[] values, String[] labels, String selected,
                                          boolean[] enabledFlags, boolean compact, boolean dense,
                                          StringConsumer onSelect) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.VERTICAL);
        row.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f));

        final TextView titleTv = new TextView(activity);
        titleTv.setText(title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        row.addView(titleTv, UiModels.bottomMarginLp(activity, TextUtils.isEmpty(subtitle) ? 10f : 2f));

        if (!TextUtils.isEmpty(subtitle)) {
            final TextView subTv = new TextView(activity);
            subTv.setText(subtitle);
            subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            subTv.setTextColor(p.inkMuted);
            row.addView(subTv, UiModels.bottomMarginLp(activity, 10f));
        }

        final LinearLayout track = new LinearLayout(activity);
        track.setOrientation(LinearLayout.HORIZONTAL);
        track.setGravity(Gravity.CENTER_VERTICAL);
        track.setPadding(
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f),
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f));
        track.setBackground(StudioDrawables.pill(activity, p.subtle, Color.TRANSPARENT, 0f));

        final int segH = UiModels.dp(activity, compact ? 30f : 32f);
        final int segPadH = UiModels.dp(activity,
            compact ? (dense ? 9f : 11f) : (dense ? 14f : 16f));
        final float fontSizeSp = compact ? (dense ? 11f : 11.5f) : 12f;

        for (int i = 0; i < values.length; i++) {
            final String v = values[i];
            final boolean isSel = v.equals(selected);
            final boolean isEnabled = (enabledFlags == null || i >= enabledFlags.length || enabledFlags[i]);
            final TextView seg = new TextView(activity);
            seg.setText(labels[i]);
            seg.setTextSize(TypedValue.COMPLEX_UNIT_SP, fontSizeSp);
            seg.setTypeface(isSel ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            seg.setTextColor(!isEnabled ? p.inkMuted : (isSel ? p.onInv : p.inkSecondary));
            seg.setAlpha(isEnabled ? 1.0f : 0.45f);
            seg.setGravity(Gravity.CENTER);
            seg.setSingleLine(true);
            seg.setPadding(segPadH, 0, segPadH, 0);
            seg.setBackground(isSel
                ? StudioDrawables.pill(activity, p.inv, Color.TRANSPARENT, 0f)
                : null);
            UiModels.attachPressScale(seg);
            seg.setOnClickListener(view -> onSelect.accept(v));
            track.addView(seg, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, segH));
        }

        final LinearLayout.LayoutParams trackLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        trackLp.gravity = Gravity.CENTER_HORIZONTAL;
        row.addView(track, trackLp);
        card.addView(row);
    }

    /**
     * Same-row horizontal slider matching HarmonyOS Picture 2:
     * Title+subtitle on left (weight=1), compact slider in middle, tabular readout on right.
     */
    private static void addBitrateSliderRow(Activity activity, StudioDrawables.Palette p,
                                            LinearLayout card, int currentMbps, boolean compact,
                                            IntConsumer onChange) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f));

        final LinearLayout tCol = new LinearLayout(activity);
        tCol.setOrientation(LinearLayout.VERTICAL);
        final TextView titleTv = new TextView(activity);
        titleTv.setText("码率上限");
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        tCol.addView(titleTv);

        final TextView subTv = new TextView(activity);
        subTv.setText("动态码率封顶（0 为自动）");
        subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        subTv.setTextColor(p.inkMuted);
        tCol.addView(subTv);

        final LinearLayout.LayoutParams tLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        tLp.rightMargin = UiModels.dp(activity, 10f);
        row.addView(tCol, tLp);

        final SeekBar bar = new SeekBar(activity);
        bar.setMax(24);  // 0..120 Mbps step 5
        final int initProg = currentMbps <= 0 ? 0 : Math.max(1, Math.min(24, currentMbps / 5));
        bar.setProgress(initProg);
        styleOutSetSeekBar(activity, bar, p);
        row.addView(bar, new LinearLayout.LayoutParams(
            UiModels.dp(activity, compact ? 92f : 132f), ViewGroup.LayoutParams.WRAP_CONTENT));

        final TextView readout = new TextView(activity);
        readout.setText(UiModels.maxBitrateDisplayName(currentMbps));
        readout.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        readout.setTextColor(p.inkSecondary);
        readout.setFontFeatureSettings("tnum");
        readout.setGravity(Gravity.END);
        final LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 56f), ViewGroup.LayoutParams.WRAP_CONTENT);
        rLp.leftMargin = UiModels.dp(activity, 8f);
        row.addView(readout, rLp);

        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                final int mbps = progress == 0 ? 0 : progress * 5;
                readout.setText(UiModels.maxBitrateDisplayName(mbps));
            }

            @Override public void onStartTrackingTouch(SeekBar seekBar) {}

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {
                final int progress = seekBar.getProgress();
                onChange.accept(progress == 0 ? 0 : progress * 5);
            }
        });
        card.addView(row);
    }

    private static void addFloatSliderRow(Activity activity, StudioDrawables.Palette p,
                                          LinearLayout card, String title, String subtitle,
                                          float minVal, float maxVal, float step, float current,
                                          boolean compact, FloatFormatter formatter, FloatConsumer onChange) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f));

        final LinearLayout tCol = new LinearLayout(activity);
        tCol.setOrientation(LinearLayout.VERTICAL);
        final TextView titleTv = new TextView(activity);
        titleTv.setText(title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        tCol.addView(titleTv);

        if (!TextUtils.isEmpty(subtitle)) {
            final TextView subTv = new TextView(activity);
            subTv.setText(subtitle);
            subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            subTv.setTextColor(p.inkMuted);
            tCol.addView(subTv);
        }
        final LinearLayout.LayoutParams tLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        tLp.rightMargin = UiModels.dp(activity, 10f);
        row.addView(tCol, tLp);

        final int steps = Math.max(1, Math.round((maxVal - minVal) / step));
        final SeekBar bar = new SeekBar(activity);
        bar.setMax(steps);
        bar.setProgress(Math.max(0, Math.min(steps, Math.round((current - minVal) / step))));
        styleOutSetSeekBar(activity, bar, p);
        row.addView(bar, new LinearLayout.LayoutParams(
            UiModels.dp(activity, compact ? 92f : 132f), ViewGroup.LayoutParams.WRAP_CONTENT));

        final TextView readout = new TextView(activity);
        readout.setText(formatter.format(current));
        readout.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        readout.setTextColor(p.inkSecondary);
        readout.setFontFeatureSettings("tnum");
        readout.setGravity(Gravity.END);
        final LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 46f), ViewGroup.LayoutParams.WRAP_CONTENT);
        rLp.leftMargin = UiModels.dp(activity, 8f);
        row.addView(readout, rLp);

        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                readout.setText(formatter.format(minVal + progress * step));
            }

            @Override public void onStartTrackingTouch(SeekBar seekBar) {}

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {
                onChange.accept(minVal + seekBar.getProgress() * step);
            }
        });
        card.addView(row);
    }

    private static void addSwitchRow(Activity activity, StudioDrawables.Palette p,
                                     LinearLayout card, String title, String subtitle,
                                     boolean checked, BoolConsumer onToggle) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f));

        final LinearLayout tCol = new LinearLayout(activity);
        tCol.setOrientation(LinearLayout.VERTICAL);

        final TextView titleTv = new TextView(activity);
        titleTv.setText(title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        tCol.addView(titleTv);

        if (!TextUtils.isEmpty(subtitle)) {
            final TextView subTv = new TextView(activity);
            subTv.setText(subtitle);
            subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            subTv.setTextColor(p.inkMuted);
            subTv.setSingleLine(true);
            subTv.setEllipsize(TextUtils.TruncateAt.END);
            final LinearLayout.LayoutParams sLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            sLp.topMargin = UiModels.dp(activity, 2f);
            tCol.addView(subTv, sLp);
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
                                     LinearLayout card, String title, String subtitle,
                                     Runnable onTap) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setClickable(true);
        row.setFocusable(true);
        row.setPadding(0, UiModels.dp(activity, 13f), 0, UiModels.dp(activity, 13f));

        final LinearLayout tCol = new LinearLayout(activity);
        tCol.setOrientation(LinearLayout.VERTICAL);

        final TextView titleTv = new TextView(activity);
        titleTv.setText(title);
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(p.ink);
        tCol.addView(titleTv);

        if (!TextUtils.isEmpty(subtitle)) {
            final TextView subTv = new TextView(activity);
            subTv.setText(subtitle);
            subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            subTv.setTextColor(p.inkMuted);
            subTv.setSingleLine(true);
            subTv.setEllipsize(TextUtils.TruncateAt.END);
            final LinearLayout.LayoutParams sLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            sLp.topMargin = UiModels.dp(activity, 2f);
            tCol.addView(subTv, sLp);
        }

        final LinearLayout.LayoutParams tLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        tLp.rightMargin = UiModels.dp(activity, 10f);
        row.addView(tCol, tLp);

        final ImageView chev = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.CHEVRON_RIGHT, p.inkMuted, 16f);
        row.addView(chev, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f)));

        UiModels.attachPressScale(row);
        row.setOnClickListener(v -> onTap.run());
        card.addView(row);
    }

    private static EditText makeCompactInput(Activity activity, StudioDrawables.Palette p,
                                             String hint, String value, int inputType) {
        final EditText edit = new EditText(activity);
        edit.setHint(hint);
        edit.setHintTextColor(p.inkMuted);
        edit.setTextColor(p.ink);
        edit.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        edit.setSingleLine(true);
        edit.setInputType(inputType);
        edit.setImeOptions(EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        edit.setPadding(UiModels.dp(activity, 10f), 0, UiModels.dp(activity, 10f), 0);
        edit.setGravity(Gravity.CENTER_VERTICAL);
        edit.setBackground(StudioDrawables.card(
            activity, p.subtle, Color.TRANSPARENT, 9f, 0f));
        if (!TextUtils.isEmpty(value)) {
            edit.setText(value);
            edit.setSelection(value.length());
        }
        return edit;
    }

    private static void styleOutSetSeekBar(Activity activity, SeekBar bar, StudioDrawables.Palette p) {
        final int trackH = UiModels.dp(activity, 4f);
        final int radius = UiModels.dp(activity, 2f);
        final GradientDrawable bg = new GradientDrawable();
        bg.setShape(GradientDrawable.RECTANGLE);
        bg.setColor(p.subtle);
        bg.setCornerRadius(radius);
        bg.setSize(-1, trackH);

        final GradientDrawable fg = new GradientDrawable();
        fg.setShape(GradientDrawable.RECTANGLE);
        fg.setColor(p.accent);
        fg.setCornerRadius(radius);
        fg.setSize(-1, trackH);

        final LayerDrawable layers = new LayerDrawable(new Drawable[] {
            bg,
            new ClipDrawable(fg, Gravity.START, ClipDrawable.HORIZONTAL)
        });
        layers.setId(0, android.R.id.background);
        layers.setId(1, android.R.id.progress);
        bar.setProgressDrawable(layers);

        final int thumbSize = UiModels.dp(activity, 18f);
        final GradientDrawable thumb = new GradientDrawable();
        thumb.setShape(GradientDrawable.OVAL);
        thumb.setColor(Color.WHITE);
        thumb.setStroke(Math.max(1, UiModels.dp(activity, 0.8f)),
            p.dark ? 0x33FFFFFF : 0x221B1C22);
        thumb.setSize(thumbSize, thumbSize);
        bar.setThumb(thumb);
        bar.setThumbOffset(thumbSize / 2);
        bar.setSplitTrack(false);
    }

    private static void tintSwitch(Switch sw, StudioDrawables.Palette p) {
        final int[][] states = new int[][] {
            new int[] { android.R.attr.state_checked },
            new int[] {}
        };
        sw.setTrackTintList(new ColorStateList(states, new int[] {
            p.accent,
            p.subtle
        }));
        sw.setThumbTintList(new ColorStateList(states, new int[] {
            Color.WHITE,
            Color.WHITE
        }));
    }

    private interface StringConsumer { void accept(String value); }
    private interface IntConsumer { void accept(int value); }
    private interface FloatConsumer { void accept(float value); }
    private interface BoolConsumer { void accept(boolean value); }
    private interface FloatFormatter { String format(float value); }
}
