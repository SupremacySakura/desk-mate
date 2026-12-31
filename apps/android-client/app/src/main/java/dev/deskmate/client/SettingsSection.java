package dev.deskmate.client;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Typeface;
import android.text.Editable;
import android.text.InputFilter;
import android.text.InputType;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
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
        void onSelectGroup(MobileWorkspaceModel.SettingsGroup group);
        void onJumpToSearchHit(MobileWorkspaceModel.SettingsGroup group, String itemId);
        void onOpenInputShareInfo();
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
        void onToggleExternalInput(boolean enabled);
        void onToggleExternalMouseRelative(boolean enabled);
        void onToggleExternalKeyboardSwapCtrlCmd(boolean enabled);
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
        void onCheckUpdate();
        void onStartUpdate();
        void onOpenInstallPermission();
        void onCancelUpdate();
        void onCopyUpdateDownloadUrl();
        void onOpenUpdateReleasesPage();
        void onToggleUpdateAutoCheck(boolean enabled);
        void onSelectUpdateMirrorPreset(String prefix);
        void onSaveUpdateCustomMirror(String prefix);
    }

    static final class State {
        UiModels.SettingsCategory activeCategory = UiModels.SettingsCategory.VIDEO;
        UiModels.SettingsCategory expandedPhoneCategory = UiModels.SettingsCategory.VIDEO;
        MobileWorkspaceModel.SettingsGroup activeGroup = MobileWorkspaceModel.SettingsGroup.GENERAL;
        MobileWorkspaceModel.SettingsGroup expandedPhoneGroup = MobileWorkspaceModel.SettingsGroup.GENERAL;
        String highlightedItemId = "";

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
        boolean externalInputEnabled = true;
        boolean externalMouseRelativeMode;
        boolean externalKeyboardSwapCtrlCmd;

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
        String stabilityHeadline = "等待连接";
        String stabilityDetail = "尚未连接电脑";
        boolean copiedDiagnostics;

        // 10. 关于
        String versionName = "2.6.1";
        int versionCode = 36;
        String packageName = "dev.deskmate.client";
        boolean isPhone;
        UpdatePolicy.Snapshot updateSnapshot = UpdatePolicy.Snapshot.idle();
        boolean updateAutoCheck;
        String updateMirrorPrefix = "";
    }

    static final String TAG_TABLET_NAV_SCROLL = "settings_tablet_nav_scroll";
    static final String TAG_TABLET_RIGHT_SCROLL = "settings_tablet_right_scroll";
    static final String TAG_PHONE_ACCORDION_SCROLL = "settings_phone_accordion_scroll";
    private static final String TAG_DIAG_DOT = "settings_diag_dot";
    private static final String TAG_DIAG_HEADLINE = "settings_diag_headline";
    private static final String TAG_DIAG_SUB = "settings_diag_sub";
    private static final String TAG_DIAG_COPY_BTN = "settings_diag_copy_btn";
    private static final String TAG_SEARCH_RESULT_LIST = "settings_search_result_list";

    private static final String[][] ANDROID_PRIVACY_SECTIONS = {
        {
            "1. 我们收集的信息",
            "桌伴副屏不收集、不上传、不存储您的个人信息。应用不接入广告、统计分析或第三方 SDK。"
        },
        {
            "2. 本地处理的数据与按需更新",
            "核心画面、触控、音频与剪贴板仍 100% 在本地 USB 配件或私有局域网直连通道中实时处理，不经云端、不上传公网。应用内更新仅在您主动检查或开启自动检查时，访问 GitHub Releases（或自选 HTTPS 镜像）拉取公开的 Ed25519 签名清单与安装包。"
        },
        {
            "3. 设备与权限",
            "USB 配件接口仅在您确认系统弹窗后用于本地直连；安装未知应用权限（REQUEST_INSTALL_PACKAGES）仅在应用内更新时按需引导授权；摄像头权限（CAMERA）仅在您主动点击扫码配对时按需申请用于本地离线识别二维码；麦克风权限（RECORD_AUDIO）仅在主动开启平板麦克风时前台按需申请，零后台录音。"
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
        final View dotView = settingsRoot.findViewWithTag(TAG_DIAG_DOT);
        StudioDrawables.updateCircleDotColor(
            dotView, StudioDrawables.stabilityDotColor(p, level));
        final View titleView = settingsRoot.findViewWithTag(TAG_DIAG_HEADLINE);
        if (titleView instanceof TextView) {
            final TextView tv = (TextView) titleView;
            UiModels.setTextIfChanged(tv, headline);
            tv.setTextColor(StudioDrawables.stabilityTextColor(p, level));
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
            UiModels.dp(activity, wide ? 24f : 16f), UiModels.dp(activity, 8f));
        root.addView(topBar, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // T22: Live item-level settings search bar (updates results in place without focus loss)
        final LinearLayout resultsWrap = new LinearLayout(activity);
        resultsWrap.setTag(TAG_SEARCH_RESULT_LIST);
        resultsWrap.setOrientation(LinearLayout.VERTICAL);
        resultsWrap.setVisibility(View.GONE);
        resultsWrap.setPadding(padH, 0, UiModels.dp(activity, wide ? 24f : 16f), UiModels.dp(activity, 8f));

        final View contentArea = wide
            ? buildTabletSplit(activity, palette, state, cb)
            : buildPhoneAccordion(activity, palette, state, cb);

        final View searchBar = buildSearchBar(activity, palette, resultsWrap, contentArea, cb);
        searchBar.setPadding(padH, 0, UiModels.dp(activity, wide ? 24f : 16f), UiModels.dp(activity, 10f));
        root.addView(searchBar, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        root.addView(resultsWrap, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        root.addView(contentArea,
            new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        if (!TextUtils.isEmpty(state.highlightedItemId)) {
            root.post(() -> scrollToAndHighlightItem(
                root, palette, wide, state.highlightedItemId));
        }
        return root;
    }

    private static View buildSearchBar(Activity activity,
                                       StudioDrawables.Palette p,
                                       LinearLayout resultsWrap,
                                       View contentArea,
                                       Callbacks cb) {
        final LinearLayout wrap = new LinearLayout(activity);
        wrap.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout box = new LinearLayout(activity);
        box.setOrientation(LinearLayout.HORIZONTAL);
        box.setGravity(Gravity.CENTER_VERTICAL);
        box.setPadding(
            UiModels.dp(activity, 12f), 0,
            UiModels.dp(activity, 8f), 0);
        box.setMinimumHeight(UiModels.dp(activity, 40f));
        box.setBackground(StudioDrawables.card(
            activity, p.surface, p.hairline, 12f, 0.8f));

        final ImageView icon = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.STATUS_PULSE, p.inkMuted, 16f);
        final LinearLayout.LayoutParams iLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f));
        iLp.rightMargin = UiModels.dp(activity, 8f);
        box.addView(icon, iLp);

        final EditText edit = new EditText(activity);
        edit.setHint("搜索设置（如 分辨率、有线、HDR、黑屏、没声音）");
        edit.setHintTextColor(p.inkMuted);
        edit.setTextColor(p.ink);
        edit.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        edit.setSingleLine(true);
        edit.setBackground(null);
        edit.setPadding(0, UiModels.dp(activity, 8f), 0, UiModels.dp(activity, 8f));
        edit.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_SEARCH);
        box.addView(edit, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final FrameLayout clearBtn = new FrameLayout(activity);
        clearBtn.setContentDescription("清空搜索");
        clearBtn.setVisibility(View.GONE);
        clearBtn.setClickable(true);
        clearBtn.setFocusable(true);
        final ImageView clearIcon = UiIcons.decorativeImage(
            activity, R.drawable.ic_quiet_close, p.inkSecondary, 16f);
        clearBtn.addView(clearIcon, new FrameLayout.LayoutParams(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f), Gravity.CENTER));
        box.addView(clearBtn, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 32f), UiModels.dp(activity, 32f)));

        final Runnable clearAction = () -> edit.setText("");
        clearBtn.setOnClickListener(v -> clearAction.run());

        edit.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
            @Override
            public void afterTextChanged(Editable s) {
                final String q = s != null ? s.toString().trim() : "";
                clearBtn.setVisibility(q.isEmpty() ? View.GONE : View.VISIBLE);
                renderSearchResults(activity, p, resultsWrap, contentArea, q, clearAction, cb);
            }
        });

        wrap.addView(box, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return wrap;
    }

    private static void renderSearchResults(Activity activity,
                                            StudioDrawables.Palette p,
                                            LinearLayout resultsWrap,
                                            View contentArea,
                                            String query,
                                            Runnable onClear,
                                            Callbacks cb) {
        resultsWrap.removeAllViews();
        if (TextUtils.isEmpty(query)) {
            resultsWrap.setVisibility(View.GONE);
            contentArea.setVisibility(View.VISIBLE);
            return;
        }
        resultsWrap.setVisibility(View.VISIBLE);
        contentArea.setVisibility(View.GONE);

        final java.util.List<MobileWorkspaceModel.SettingsSearchHit> hits =
            MobileWorkspaceModel.searchSettings(query);
        if (hits.isEmpty()) {
            final LinearLayout empty = new LinearLayout(activity);
            empty.setOrientation(LinearLayout.VERTICAL);
            empty.setGravity(Gravity.CENTER_HORIZONTAL);
            empty.setPadding(
                UiModels.dp(activity, 18f), UiModels.dp(activity, 28f),
                UiModels.dp(activity, 18f), UiModels.dp(activity, 28f));
            empty.setBackground(StudioDrawables.card(
                activity, p.surface, p.hairline, 16f, 0.8f));

            final TextView msg = new TextView(activity);
            msg.setText("未找到与「" + MobileWorkspaceModel.clampDisplayTitle(query, 24) + "」相关的设置");
            msg.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
            msg.setTypeface(Typeface.DEFAULT_BOLD);
            msg.setTextColor(p.ink);
            msg.setGravity(Gravity.CENTER);
            empty.addView(msg, UiModels.bottomMarginLp(activity, 12f));

            final TextView clearPill = new TextView(activity);
            clearPill.setText("清空搜索");
            clearPill.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            clearPill.setTypeface(Typeface.DEFAULT_BOLD);
            clearPill.setTextColor(p.accentFg);
            clearPill.setGravity(Gravity.CENTER);
            clearPill.setPadding(UiModels.dp(activity, 16f), 0, UiModels.dp(activity, 16f), 0);
            clearPill.setBackground(StudioDrawables.accentButton(activity, p));
            UiModels.attachPressScale(clearPill);
            clearPill.setOnClickListener(v -> onClear.run());
            empty.addView(clearPill, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 34f)));

            resultsWrap.addView(empty, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            return;
        }

        final ScrollView scroll = new ScrollView(activity);
        scroll.setVerticalScrollBarEnabled(false);
        final LinearLayout listCard = new LinearLayout(activity);
        listCard.setOrientation(LinearLayout.VERTICAL);
        listCard.setPadding(
            UiModels.dp(activity, 14f), UiModels.dp(activity, 4f),
            UiModels.dp(activity, 14f), UiModels.dp(activity, 4f));
        listCard.setBackground(StudioDrawables.card(
            activity, p.surface, p.hairline, 16f, 0.8f));

        for (int i = 0; i < hits.size(); i++) {
            final MobileWorkspaceModel.SettingsSearchHit hit = hits.get(i);
            final LinearLayout row = new LinearLayout(activity);
            row.setOrientation(LinearLayout.VERTICAL);
            row.setClickable(true);
            row.setFocusable(true);
            row.setPadding(0, UiModels.dp(activity, 12f), 0, UiModels.dp(activity, 12f));

            final LinearLayout topLine = new LinearLayout(activity);
            topLine.setOrientation(LinearLayout.HORIZONTAL);
            topLine.setGravity(Gravity.CENTER_VERTICAL);

            final TextView titleTv = new TextView(activity);
            titleTv.setText(hit.title);
            titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
            titleTv.setTypeface(Typeface.DEFAULT_BOLD);
            titleTv.setTextColor(p.ink);
            topLine.addView(titleTv, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            final ImageView chev = UiIcons.glyphImage(
                activity, VectorGlyphDrawable.Glyph.CHEVRON_RIGHT, p.inkMuted, 15f);
            topLine.addView(chev, new LinearLayout.LayoutParams(
                UiModels.dp(activity, 15f), UiModels.dp(activity, 15f)));
            row.addView(topLine, UiModels.bottomMarginLp(activity, 3f));

            final TextView pathTv = new TextView(activity);
            pathTv.setText(hit.pathLabel);
            pathTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            pathTv.setTextColor(p.accentDeep);
            row.addView(pathTv, UiModels.bottomMarginLp(activity, 5f));

            final LinearLayout metaRow = new LinearLayout(activity);
            metaRow.setOrientation(LinearLayout.HORIZONTAL);
            metaRow.setGravity(Gravity.CENTER_VERTICAL);
            metaRow.addView(makeMetaTag(activity, p, hit.scopeLabel, p.subtle, p.inkSecondary));
            metaRow.addView(makeMetaTag(activity, p, hit.applyTiming, p.accentSoft, p.accentDeep));
            row.addView(metaRow);

            if (!TextUtils.isEmpty(hit.permissionNote)) {
                final TextView permTv = new TextView(activity);
                permTv.setText(hit.permissionNote);
                permTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
                permTv.setTextColor(p.warning);
                final LinearLayout.LayoutParams pLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                pLp.topMargin = UiModels.dp(activity, 4f);
                row.addView(permTv, pLp);
            }

            UiModels.attachPressScale(row);
            row.setOnClickListener(v -> {
                onClear.run();
                cb.onJumpToSearchHit(hit.group, hit.itemId);
            });
            listCard.addView(row);
            if (i + 1 < hits.size()) {
                SettingsRows.addDivider(activity, p, listCard);
            }
        }
        scroll.addView(listCard, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        resultsWrap.addView(scroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    private static View makeMetaTag(Activity activity,
                                    StudioDrawables.Palette p,
                                    String label,
                                    int bgColor,
                                    int fgColor) {
        final TextView tv = new TextView(activity);
        tv.setText(label);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(fgColor);
        tv.setSingleLine(true);
        tv.setPadding(
            UiModels.dp(activity, 7f), UiModels.dp(activity, 2f),
            UiModels.dp(activity, 7f), UiModels.dp(activity, 2f));
        tv.setBackground(StudioDrawables.pill(activity, bgColor, Color.TRANSPARENT, 0f));
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.rightMargin = UiModels.dp(activity, 6f);
        tv.setLayoutParams(lp);
        return tv;
    }

    private static void scrollToAndHighlightItem(View root,
                                                 StudioDrawables.Palette p,
                                                 boolean wide,
                                                 String itemId) {
        final View target = root.findViewWithTag("setting_item_" + itemId);
        if (target == null) {
            return;
        }
        final View scrollView = root.findViewWithTag(
            wide ? TAG_TABLET_RIGHT_SCROLL : TAG_PHONE_ACCORDION_SCROLL);
        if (scrollView instanceof ScrollView) {
            final ScrollView sv = (ScrollView) scrollView;
            final android.graphics.Rect rect = new android.graphics.Rect();
            target.getDrawingRect(rect);
            sv.offsetDescendantRectToMyCoords(target, rect);
            sv.smoothScrollTo(0, Math.max(0, rect.top - UiModels.dp(target.getContext(), 20f)));
        }
        target.setBackground(StudioDrawables.card(
            (Activity) root.getContext(), p.accentSoft, p.accent, 10f, 1.0f));
        target.postDelayed(() -> target.setBackground(null), 1600L);
    }

    private static VectorGlyphDrawable.Glyph glyphForGroup(MobileWorkspaceModel.SettingsGroup group) {
        switch (group) {
            case GENERAL:
                return VectorGlyphDrawable.Glyph.CAT_APPEARANCE;
            case CONNECTION:
                return VectorGlyphDrawable.Glyph.CAT_CONNECT;
            case DISPLAY:
                return VectorGlyphDrawable.Glyph.CAT_DISPLAY;
            case INPUT:
                return VectorGlyphDrawable.Glyph.CAT_TOUCH;
            case AUDIO_COLLAB:
                return VectorGlyphDrawable.Glyph.CAT_AUDIO;
            case SYSTEM_DIAGNOSTICS:
            default:
                return VectorGlyphDrawable.Glyph.CAT_DIAGNOSTICS;
        }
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

        final MobileWorkspaceModel.SettingsGroup[] groups = MobileWorkspaceModel.SettingsGroup.values();
        for (int i = 0; i < groups.length; i++) {
            final MobileWorkspaceModel.SettingsGroup group = groups[i];
            final boolean active = group == state.activeGroup;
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

            final ImageView icon = UiIcons.glyphImage(
                activity, glyphForGroup(group), active ? palette.accentDeep : palette.inkSecondary, 19f);
            final int iPx = UiModels.dp(activity, 19f);
            final LinearLayout.LayoutParams iLp = new LinearLayout.LayoutParams(iPx, iPx);
            iLp.rightMargin = UiModels.dp(activity, 10f);
            item.addView(icon, iLp);

            final TextView lbl = new TextView(activity);
            lbl.setText(group.title);
            lbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15f);
            lbl.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            lbl.setTextColor(active ? palette.ink : palette.inkSecondary);
            lbl.setSingleLine(true);
            item.addView(lbl, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            UiModels.attachPressScale(item);
            item.setOnClickListener(v -> cb.onSelectGroup(group));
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

        populateGroupContent(activity, palette, card, state.activeGroup, state, cb, false);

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

        final MobileWorkspaceModel.SettingsGroup[] groups = MobileWorkspaceModel.SettingsGroup.values();
        for (int i = 0; i < groups.length; i++) {
            final MobileWorkspaceModel.SettingsGroup group = groups[i];
            final boolean expanded = group == state.expandedPhoneGroup;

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
            final ImageView icon = UiIcons.glyphImage(
                activity, glyphForGroup(group), expanded ? palette.accentDeep : palette.inkSecondary, 15f);
            final int iPx = UiModels.dp(activity, 15f);
            iconBox.addView(icon, new FrameLayout.LayoutParams(iPx, iPx, Gravity.CENTER));
            final LinearLayout.LayoutParams boxLp = new LinearLayout.LayoutParams(
                UiModels.dp(activity, 30f), UiModels.dp(activity, 30f));
            boxLp.rightMargin = UiModels.dp(activity, 10f);
            header.addView(iconBox, boxLp);

            final TextView title = new TextView(activity);
            title.setText(group.title);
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
            header.setOnClickListener(v -> cb.onSelectGroup(group));
            col.addView(header, UiModels.bottomMarginLp(activity, expanded ? 8f : 10f));

            if (expanded) {
                final LinearLayout bodyCard = new LinearLayout(activity);
                bodyCard.setOrientation(LinearLayout.VERTICAL);
                bodyCard.setPadding(
                    UiModels.dp(activity, 15f), UiModels.dp(activity, 2f),
                    UiModels.dp(activity, 15f), UiModels.dp(activity, 6f));
                bodyCard.setBackground(StudioDrawables.card(
                    activity, palette.surface, palette.hairline, 16f, 0.8f));
                populateGroupContent(activity, palette, bodyCard, group, state, cb, true);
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

    /**
     * T22: 6 canonical groups preserving ALL existing setting rows.
     */
    private static void populateGroupContent(Activity activity,
                                             StudioDrawables.Palette p,
                                             LinearLayout card,
                                             MobileWorkspaceModel.SettingsGroup group,
                                             State s,
                                             Callbacks cb,
                                             boolean compact) {
        switch (group) {
            case GENERAL:
                addTaggedSection(activity, p, card, "appearance_mode",
                    () -> buildAppearanceGroup(activity, p, card, s, cb, compact));
                SettingsRows.addDivider(activity, p, card);
                addTaggedSection(activity, p, card, "default_work_mode",
                    () -> addDefaultConnectDisclosure(activity, p, card, s, cb, compact));
                SettingsRows.addDivider(activity, p, card);
                addTaggedSection(activity, p, card, "update",
                    () -> buildAboutGroup(activity, p, card, s, cb, compact));
                break;

            case CONNECTION:
                addTaggedSection(activity, p, card, "lan_direct",
                    () -> addLanFecRow(activity, p, card, s, cb, compact));
                SettingsRows.addDivider(activity, p, card);
                addTaggedSection(activity, p, card, "usb_direct", () -> {
                    SettingsRows.addSwitchRow(activity, p, card, "有线优先", "同设备插线自动切换 USB",
                        s.wiredFirst, cb::onToggleWiredFirst);
                    SettingsRows.addDivider(activity, p, card);
                    SettingsRows.addSwitchRow(activity, p, card, "插线自动唤起", "接入电脑 USB 时自动打开桌伴",
                        s.usbAutoLaunch, cb::onToggleUsbAutoLaunch);
                });
                SettingsRows.addDivider(activity, p, card);
                addTaggedSection(activity, p, card, "auto_reconnect",
                    () -> SettingsRows.addSwitchRow(activity, p, card, "断线自动重连", "网络或线缆波动时自动恢复",
                        s.autoReconnect, cb::onToggleAutoReconnect));
                break;

            case DISPLAY:
                addTaggedSection(activity, p, card, "resolution",
                    () -> buildVideoGroup(activity, p, card, s, cb, compact));
                SettingsRows.addDivider(activity, p, card);
                addTaggedSection(activity, p, card, "orientation_safe_area",
                    () -> buildDisplayGroup(activity, p, card, s, cb, compact));
                break;

            case INPUT:
                addTaggedSection(activity, p, card, "trackpad_speed",
                    () -> buildTouchGroup(activity, p, card, s, cb, compact));
                SettingsRows.addDivider(activity, p, card);
                addTaggedSection(activity, p, card, "stylus_pressure",
                    () -> buildStylusGroup(activity, p, card, s, cb, compact));
                SettingsRows.addDivider(activity, p, card);
                addTaggedSection(activity, p, card, "input_share_consent",
                    () -> SettingsRows.addActionRow(
                        activity, p, card,
                        "键鼠共享与授权",
                        "需独立授权与验证后方可启用",
                        cb::onOpenInputShareInfo));
                break;

            case AUDIO_COLLAB:
                addTaggedSection(activity, p, card, "audio_output",
                    () -> buildAudioGroup(activity, p, card, s, cb, compact));
                SettingsRows.addDivider(activity, p, card);
                addTaggedSection(activity, p, card, "clipboard_sync",
                    () -> buildClipboardGroup(activity, p, card, s, cb, compact));
                break;

            case SYSTEM_DIAGNOSTICS:
                addTaggedSection(activity, p, card, "connection_health",
                    () -> buildDiagnosticsGroup(activity, p, card, s, cb, compact));
                break;
        }
    }

    private static void addTaggedSection(Activity activity,
                                         StudioDrawables.Palette p,
                                         LinearLayout card,
                                         String itemId,
                                         Runnable builder) {
        final int before = card.getChildCount();
        builder.run();
        if (card.getChildCount() > before) {
            final View first = card.getChildAt(before);
            first.setTag("setting_item_" + itemId);
            if ("appearance_mode".equals(itemId)) {
                tagChild(card, before, "accent_color");
                tagChild(card, before + 2, "appearance_mode");
                tagChild(card, before + 6, "reduce_motion");
            } else if ("resolution".equals(itemId)) {
                tagChild(card, before, "resolution");
                tagChild(card, before + 2, "refresh_rate");
                tagChild(card, before + 6, "stream_quality");
                tagChild(card, card.getChildCount() - 1, "hdr_color");
            } else if ("trackpad_speed".equals(itemId)) {
                tagChild(card, before, "trackpad_speed");
                tagChild(card, before + 4, "gestures");
                tagChild(card, before + 10, "external_input");
            } else if ("audio_output".equals(itemId)) {
                tagChild(card, before, "audio_output");
                tagChild(card, before + 2, "mic_uplink");
            } else if ("connection_health".equals(itemId)) {
                tagChild(card, before, "connection_health");
                tagChild(card, before + 2, "perf_monitor");
            } else if ("update".equals(itemId)) {
                tagChild(card, before + 2, "update");
            }
        }
    }

    private static void tagChild(LinearLayout card, int index, String itemId) {
        if (index >= 0 && index < card.getChildCount()) {
            card.getChildAt(index).setTag("setting_item_" + itemId);
        }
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
        SettingsRows.addDisclosureRow(
            activity, p, card,
            "输出分辨率",
            UiModels.resolutionDisplayName(s.resolutionKey, s.customWidth, s.customHeight),
            s.resolutionExpanded,
            cb::onToggleResolutionExpanded,
            s.resolutionExpanded ? buildResolutionPanel(activity, p, s, cb, compact) : null);

        SettingsRows.addDivider(activity, p, card);

        // 2. 目标刷新率 (disclosure row, collapsed by default)
        SettingsRows.addDisclosureRow(
            activity, p, card,
            "目标刷新率",
            UiModels.refreshDisplayName(s.refreshHz),
            s.refreshExpanded,
            cb::onToggleRefreshExpanded,
            s.refreshExpanded ? buildRefreshPanel(activity, p, s, cb, compact) : null);

        SettingsRows.addDivider(activity, p, card);

        // 3. 视频编码格式 (centered capsule)
        SettingsRows.addPillSegmentRow(activity, p, card, "视频编码格式", "",
            UiModels.CODEC_VALUES, UiModels.CODEC_TITLES, s.codec,
            null, compact, false, cb::onSelectCodec);

        SettingsRows.addDivider(activity, p, card);

        // 4. 画质偏好 (centered capsule)
        SettingsRows.addPillSegmentRow(activity, p, card, "画质偏好", "",
            new String[] { "0", "1" }, new String[] { "标准流畅", "文字清晰" },
            String.valueOf(s.streamQuality),
            null, compact, false,
            val -> cb.onSelectStreamQuality(Integer.parseInt(val)));

        SettingsRows.addDivider(activity, p, card);

        // 5. 码率上限 (single-row slider on right)
        SettingsRows.addBitrateSliderRow(activity, p, card, s.maxBitrateMbps, compact, cb::onChangeMaxBitrateMbps);

        SettingsRows.addDivider(activity, p, card);

        // 6. 色彩空间 (centered capsule)
        SettingsRows.addPillSegmentRow(activity, p, card, "色彩空间", "",
            new String[] { "0", "1", "2" }, UiModels.COLOR_PROFILE_TITLES,
            String.valueOf(s.colorProfile),
            null, compact, false,
            val -> cb.onSelectColorProfile(Integer.parseInt(val)));

        SettingsRows.addDivider(activity, p, card);

        // 7. 10-bit / 真 HDR (centered dense capsule)
        final boolean[] hdrEnabled = {
            true,
            s.supports10Bit && (!s.isConnected || s.hostSupportsHdr10),
            s.supports10Bit && s.supportsHdr10 && (!s.isConnected || s.hostSupportsHdr10)
        };
        SettingsRows.addPillSegmentRow(activity, p, card, "10-bit / 真 HDR", "需电脑与本机均支持 HEVC Main10",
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

            final EditText wEdit = SettingsRows.makeCompactInput(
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

            final EditText hEdit = SettingsRows.makeCompactInput(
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

    private interface GridPick {
        void onPick(int index);
    }

    private static View buildChoiceGrid(Activity activity, StudioDrawables.Palette p,
                                        int cols, float heightDp, boolean tnum,
                                        String[] labels, boolean[] selected, GridPick onPick) {
        final LinearLayout panel = new LinearLayout(activity);
        panel.setOrientation(LinearLayout.VERTICAL);
        final int total = labels.length;
        for (int i = 0; i < total; i += cols) {
            final LinearLayout line = new LinearLayout(activity);
            line.setOrientation(LinearLayout.HORIZONTAL);
            for (int c = 0; c < cols; c++) {
                final int idx = i + c;
                final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    0, UiModels.dp(activity, heightDp), 1f);
                if (c + 1 < cols) {
                    lp.rightMargin = UiModels.dp(activity, 8f);
                }
                if (idx < total) {
                    final boolean sel = selected[idx];
                    final TextView btn = new TextView(activity);
                    btn.setText(labels[idx]);
                    btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
                    btn.setTypeface(Typeface.DEFAULT_BOLD);
                    btn.setTextColor(sel ? p.accentDeep : p.ink);
                    btn.setGravity(Gravity.CENTER);
                    btn.setSingleLine(true);
                    if (tnum) {
                        btn.setFontFeatureSettings("tnum");
                    }
                    btn.setBackground(StudioDrawables.card(
                        activity,
                        sel ? p.accentSoft : p.subtle,
                        sel ? p.accent : Color.TRANSPARENT,
                        10f, sel ? 1f : 0f));
                    UiModels.attachPressScale(btn);
                    btn.setOnClickListener(v -> onPick.onPick(idx));
                    line.addView(btn, lp);
                } else {
                    line.addView(new View(activity), lp);
                }
            }
            panel.addView(line, UiModels.bottomMarginLp(activity, i + cols < total ? 8f : 0f));
        }
        return panel;
    }

    private static View buildRefreshPanel(Activity activity, StudioDrawables.Palette p,
                                          State s, Callbacks cb, boolean compact) {
        final int total = UiModels.REFRESH_VALUES.length;
        final boolean[] selected = new boolean[total];
        for (int i = 0; i < total; i++) {
            selected[i] = s.refreshHz == UiModels.REFRESH_VALUES[i];
        }
        return buildChoiceGrid(activity, p, compact ? 3 : 4, 34f, true,
            UiModels.REFRESH_TITLES, selected,
            idx -> cb.onSelectRefreshHz(UiModels.REFRESH_VALUES[idx]));
    }

    // ==================== 2. 画面 ====================
    private static void buildDisplayGroup(Activity activity, StudioDrawables.Palette p,
                                          LinearLayout card, State s, Callbacks cb, boolean compact) {
        SettingsRows.addPillSegmentRow(activity, p, card, "安全区适配", "",
            UiModels.SAFE_AREA_VALUES, new String[] { "自动", "避让刘海", "全屏铺满" },
            s.safeAreaMode, null, compact, false, cb::onSelectSafeArea);

        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addPillSegmentRow(activity, p, card, "副屏方向", "",
            UiModels.ORIENTATION_VALUES, new String[] { "横屏", "竖屏", "跟随旋转" },
            s.orientationMode, null, compact, false, cb::onSelectOrientation);

        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addSwitchRow(activity, p, card, "切模式过渡兜底画面", "新画面首帧就绪前不滞留旧帧",
            s.transitionMaskEnabled, cb::onToggleTransitionMask);
    }

    // ==================== 3. 连接 ====================
    private static void addDefaultConnectDisclosure(Activity activity, StudioDrawables.Palette p,
                                                    LinearLayout card, State s, Callbacks cb,
                                                    boolean compact) {
        SettingsRows.addDisclosureRow(
            activity, p, card,
            "连接后默认进入模式",
            DefaultConnectModePolicy.preferenceTitle(s.defaultConnectMode),
            s.defaultConnectExpanded,
            cb::onToggleDefaultConnectExpanded,
            s.defaultConnectExpanded ? buildDefaultConnectPanel(activity, p, s, cb, compact) : null);
    }

    private static void addLanFecRow(Activity activity, StudioDrawables.Palette p,
                                     LinearLayout card, State s, Callbacks cb, boolean compact) {
        SettingsRows.addPillSegmentRow(activity, p, card, "局域网抗抖动优化", "仅私网传输 · 零公网外联",
            new String[] {
                String.valueOf(LanClientPolicy.FEC_AUTO),
                String.valueOf(LanClientPolicy.FEC_HIGH),
                String.valueOf(LanClientPolicy.FEC_OFF)
            },
            new String[] { "自动", "高抗丢包", "关闭" },
            String.valueOf(LanClientPolicy.normalizeFecMode(s.lanFecLevel)),
            null, compact, false,
            val -> cb.onSelectLanFecLevel(Integer.parseInt(val)));
    }

    private static void buildConnectGroup(Activity activity, StudioDrawables.Palette p,
                                          LinearLayout card, State s, Callbacks cb, boolean compact) {
        addDefaultConnectDisclosure(activity, p, card, s, cb, compact);

        SettingsRows.addDivider(activity, p, card);
        addLanFecRow(activity, p, card, s, cb, compact);

        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addSwitchRow(activity, p, card, "有线优先", "同设备插线自动切换 USB",
            s.wiredFirst, cb::onToggleWiredFirst);

        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addSwitchRow(activity, p, card, "断线自动重连", "网络或线缆波动时自动恢复",
            s.autoReconnect, cb::onToggleAutoReconnect);

        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addSwitchRow(activity, p, card, "插线自动唤起", "接入电脑 USB 时自动打开桌伴",
            s.usbAutoLaunch, cb::onToggleUsbAutoLaunch);
    }

    private static View buildDefaultConnectPanel(Activity activity, StudioDrawables.Palette p,
                                                 State s, Callbacks cb, boolean compact) {
        final java.util.List<DefaultConnectModePolicy.Option> opts = new java.util.ArrayList<>();
        for (DefaultConnectModePolicy.Option opt : DefaultConnectModePolicy.options()) {
            if (s.isPhone && DefaultConnectModePolicy.MODE_DRAWING_TABLET.equals(opt.value)) {
                continue;
            }
            opts.add(opt);
        }
        final int cols = compact ? 2 : 3;
        final String[] labels = new String[opts.size()];
        final boolean[] selected = new boolean[opts.size()];
        final String normalizedPref = DefaultConnectModePolicy.normalizePreference(s.defaultConnectMode);
        for (int i = 0; i < opts.size(); i++) {
            labels[i] = opts.get(i).title;
            selected[i] = opts.get(i).value.equals(normalizedPref);
        }
        return buildChoiceGrid(activity, p, cols, 36f, false, labels, selected,
            idx -> cb.onSelectDefaultConnectMode(opts.get(idx).value));
    }

    // ==================== 4. 触控 ====================
    private static void buildTouchGroup(Activity activity, StudioDrawables.Palette p,
                                        LinearLayout card, State s, Callbacks cb, boolean compact) {
        SettingsRows.addFloatSliderRow(activity, p, card, "触控板指针速度", "",
            UiModels.TRACKPAD_SPEED_MIN, UiModels.TRACKPAD_SPEED_MAX,
            UiModels.TRACKPAD_SPEED_STEP, s.trackpadSpeed, compact,
            v -> String.format(Locale.US, "%.2f×", v),
            cb::onChangeTrackpadSpeed);

        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addFloatSliderRow(activity, p, card, "双指滚轮速度", "",
            UiModels.TRACKPAD_SCROLL_SPEED_MIN, UiModels.TRACKPAD_SCROLL_SPEED_MAX,
            UiModels.TRACKPAD_SCROLL_SPEED_STEP, s.scrollSpeed, compact,
            v -> String.format(Locale.US, "%.2f×", v),
            cb::onChangeScrollSpeed);

        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addSwitchRow(activity, p, card, "全模式三指手势", "轻点中键 · 拖移 · 上滑多任务/切桌面",
            s.threeFingerGesture, cb::onToggleThreeFingerGesture);

        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addSwitchRow(activity, p, card, "macOS 四指调度中心适配", "支持四指唤起全部窗口",
            s.macFourFingerGesture, cb::onToggleMacFourFingerGesture);

        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addSwitchRow(activity, p, card, "虚拟键盘触感反馈", "按键时触发轻度线性震动",
            s.hapticsEnabled, cb::onToggleHaptics);

        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addSwitchRow(activity, p, card, "外接键鼠映射", "将蓝牙或 USB 键盘鼠标直通至电脑",
            s.externalInputEnabled, cb::onToggleExternalInput);

        if (s.externalInputEnabled) {
            SettingsRows.addDivider(activity, p, card);
            SettingsRows.addSwitchRow(activity, p, card, "鼠标相对移动模式", "捕获指针并发送相对位移（适合全屏与游戏）",
                s.externalMouseRelativeMode, cb::onToggleExternalMouseRelative);

            SettingsRows.addDivider(activity, p, card);
            SettingsRows.addSwitchRow(activity, p, card, "交换 Ctrl 与 Command", "连接 Mac 时将外接键盘 Ctrl 与 ⌘ 互换",
                s.externalKeyboardSwapCtrlCmd, cb::onToggleExternalKeyboardSwapCtrlCmd);
        }
    }

    // ==================== 5. 手写笔 ====================
    private static void buildStylusGroup(Activity activity, StudioDrawables.Palette p,
                                         LinearLayout card, State s, Callbacks cb, boolean compact) {
        SettingsRows.addActionRow(activity, p, card, "压感曲线设置", s.pressureCurveSummary,
            cb::onOpenPressureCurveDialog);

        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addSwitchRow(activity, p, card, "仅手写笔模式", "绘画时彻底屏蔽手掌误触",
            s.stylusOnly, cb::onToggleStylusOnly);

        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addSwitchRow(activity, p, card, "笔手并行双指手势", "画布双指缩放、旋转与撤销",
            s.penFingerGesture, cb::onTogglePenFingerGesture);

        if (s.penFingerGesture) {
            SettingsRows.addDivider(activity, p, card);
            SettingsRows.addPillSegmentRow(activity, p, card, "画布手势激活时机", "",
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
        SettingsRows.addSwitchRow(activity, p, card, "接收电脑音频播放", "将电脑系统声音低延迟回传至本机",
            s.audioPlayback, cb::onToggleAudioPlayback);

        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addSwitchRow(activity, p, card, "前台麦克风降噪", "按需前台开启，零后台录音",
            s.micNoiseSuppression, cb::onToggleMicNoiseSuppression);
    }

    // ==================== 7. 剪贴板 ====================
    private static void buildClipboardGroup(Activity activity, StudioDrawables.Palette p,
                                            LinearLayout card, State s, Callbacks cb, boolean compact) {
        SettingsRows.addSwitchRow(activity, p, card, "接收跨端剪贴板同步", "同步电脑复制的纯文本（上限 64 KB）",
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
        final int effectiveHexColor = initColor != 0 ? initColor : p.accent;
        final View previewDot = new View(activity);
        previewDot.setBackground(StudioDrawables.circleButton(
            activity,
            effectiveHexColor,
            p.hairline, 1f));
        final LinearLayout.LayoutParams pDotLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 20f), UiModels.dp(activity, 20f));
        pDotLp.rightMargin = UiModels.dp(activity, 8f);
        customRow.addView(previewDot, pDotLp);

        final String hexText = !TextUtils.isEmpty(s.accentCustomHex)
            ? s.accentCustomHex
            : ThemeTokens.formatHexRgb(p.accent);
        final EditText hexEdit = SettingsRows.makeCompactInput(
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
        applyBtn.setTextColor(p.accentFg);
        applyBtn.setGravity(Gravity.CENTER);
        applyBtn.setPadding(UiModels.dp(activity, 12f), 0, UiModels.dp(activity, 12f), 0);
        applyBtn.setBackground(StudioDrawables.accentButton(activity, p));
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

        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addPillSegmentRow(activity, p, card, "外观风格", "",
            new String[] {
                ThemeTokens.APPEARANCE_LIGHT,
                ThemeTokens.APPEARANCE_DARK,
                ThemeTokens.APPEARANCE_SYSTEM
            },
            new String[] { "浅色", "暖灰深色", "跟随系统" },
            s.appearanceMode, null, compact, false, cb::onSelectAppearanceMode);

        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addSwitchRow(activity, p, card, "副屏内实时帧率角标", "全屏副屏右上角显示帧率与延迟",
            s.showFpsBadge, cb::onToggleFpsBadge);

        SettingsRows.addDivider(activity, p, card);
        SettingsRows.addSwitchRow(activity, p, card, "减弱界面动效", "降低切换与弹窗过渡动画幅度",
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

        final LinearLayout headlineRow = new LinearLayout(activity);
        headlineRow.setOrientation(LinearLayout.HORIZONTAL);
        headlineRow.setGravity(Gravity.CENTER_VERTICAL);

        final View dotView = new View(activity);
        dotView.setTag(TAG_DIAG_DOT);
        dotView.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        dotView.setBackground(StudioDrawables.circleDot(
            StudioDrawables.stabilityDotColor(p, s.stabilityLevel)));
        final int dotPx = UiModels.dp(activity, 7.5f);
        final LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(dotPx, dotPx);
        dotLp.rightMargin = UiModels.dp(activity, 7f);
        headlineRow.addView(dotView, dotLp);

        final TextView headlineTv = new TextView(activity);
        headlineTv.setTag(TAG_DIAG_HEADLINE);
        headlineTv.setText(s.stabilityHeadline);
        headlineTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        headlineTv.setTypeface(Typeface.DEFAULT_BOLD);
        headlineTv.setTextColor(StudioDrawables.stabilityTextColor(p, s.stabilityLevel));
        headlineRow.addView(headlineTv, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        tCol.addView(headlineRow, UiModels.bottomMarginLp(activity, 2f));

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
        copyBtn.setTextColor(p.accentFg);
        copyBtn.setGravity(Gravity.CENTER);
        copyBtn.setPadding(UiModels.dp(activity, 12f), 0, UiModels.dp(activity, 12f), 0);
        copyBtn.setBackground(StudioDrawables.accentButton(activity, p));
        UiModels.attachPressScale(copyBtn);
        copyBtn.setOnClickListener(v -> cb.onCopyDiagnostics());
        topRow.addView(copyBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 32f)));
        card.addView(topRow);

        SettingsRows.addDivider(activity, p, card);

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

        final LinearLayout viewBtn = new LinearLayout(activity);
        viewBtn.setOrientation(LinearLayout.HORIZONTAL);
        viewBtn.setGravity(Gravity.CENTER);
        viewBtn.setClickable(true);
        viewBtn.setFocusable(true);
        viewBtn.setPadding(UiModels.dp(activity, 12f), 0, UiModels.dp(activity, 9f), 0);
        viewBtn.setBackground(StudioDrawables.pill(activity, p.accentSoft, Color.TRANSPARENT, 0f));

        final TextView viewBtnText = new TextView(activity);
        viewBtnText.setText("查看");
        viewBtnText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        viewBtnText.setTypeface(Typeface.DEFAULT_BOLD);
        viewBtnText.setTextColor(p.accentDeep);
        viewBtn.addView(viewBtnText);

        final ImageView viewBtnChevron = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.CHEVRON_RIGHT, p.accentDeep, 13f);
        viewBtnChevron.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        final LinearLayout.LayoutParams chevLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 13f), UiModels.dp(activity, 13f));
        chevLp.leftMargin = UiModels.dp(activity, 2f);
        viewBtn.addView(viewBtnChevron, chevLp);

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
        name.setFontFeatureSettings("tnum");
        tCol.addView(name, UiModels.bottomMarginLp(activity, 2f));

        final TextView verSub = new TextView(activity);
        verSub.setText("核心功能本地直连 · 更新按需签名校验");
        verSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        verSub.setTextColor(p.inkMuted);
        tCol.addView(verSub);
        header.addView(tCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView badge = new TextView(activity);
        badge.setText("核心本地直连");
        badge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        badge.setTypeface(Typeface.DEFAULT_BOLD);
        badge.setTextColor(p.onlineText);
        badge.setPadding(
            UiModels.dp(activity, 8f), UiModels.dp(activity, 3f),
            UiModels.dp(activity, 8f), UiModels.dp(activity, 3f));
        badge.setBackground(StudioDrawables.pill(activity, p.positiveSoft, Color.TRANSPARENT, 0f));
        header.addView(badge);
        card.addView(header);

        SettingsRows.addDivider(activity, p, card);

        UpdateSectionCard.buildIntoCard(
            activity, p, card,
            s.versionName, s.versionCode,
            s.updateSnapshot, s.updateAutoCheck, s.updateMirrorPrefix,
            compact,
            new UpdateSectionCard.Callbacks() {
                @Override public void onCheckUpdate() { cb.onCheckUpdate(); }
                @Override public void onStartUpdate() { cb.onStartUpdate(); }
                @Override public void onOpenInstallPermission() { cb.onOpenInstallPermission(); }
                @Override public void onCancelUpdate() { cb.onCancelUpdate(); }
                @Override public void onCopyDownloadUrl() { cb.onCopyUpdateDownloadUrl(); }
                @Override public void onOpenReleasesPage() { cb.onOpenUpdateReleasesPage(); }
                @Override public void onToggleAutoCheck(boolean enabled) { cb.onToggleUpdateAutoCheck(enabled); }
                @Override public void onSelectMirrorPreset(String prefix) { cb.onSelectUpdateMirrorPreset(prefix); }
                @Override public void onSaveCustomMirror(String prefix) { cb.onSaveUpdateCustomMirror(prefix); }
            });

        SettingsRows.addDivider(activity, p, card);

        SettingsRows.addDisclosureRow(
            activity, p, card,
            "电脑端获取指引",
            "仅本地文案展示，零外链跳转",
            s.downloadGuideExpanded,
            cb::onToggleDownloadGuideExpanded,
            s.downloadGuideExpanded ? DesktopDownloadCard.build(activity, p, compact) : null);

        SettingsRows.addDivider(activity, p, card);

        SettingsRows.addDisclosureRow(
            activity, p, card,
            "隐私说明",
            "核心数据本地直连，更新仅按需拉取公开签名包",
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
}
