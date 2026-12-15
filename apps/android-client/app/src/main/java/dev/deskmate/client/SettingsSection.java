package dev.deskmate.client;

import android.app.Activity;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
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
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.EnumMap;
import java.util.List;
import java.util.Map;

/**
 * Builds and updates the Settings page: left-right split layout on tablets
 * (landscape & portrait) and vertical accordion layout on phones.
 * Mirrors HarmonyOS SettingsView.ets with 5 categories:
 * Video / Display / Input (Keyboard & Trackpad) / Perf / About.
 *
 * All option selections, expand/collapse panels, reconnect banners, and
 * category switches mutate views in-place with bounds-only / spring animations
 * so options never blink or vanish.
 */
final class SettingsSection {
    interface Callbacks {
        void onSelectCategory(UiModels.SettingsCategory category);
        void onToggleMobileCategory(String categoryName);
        void onToggleResolutionExpanded();
        void onToggleRefreshExpanded();
        void onToggleShowFps(boolean enabled);
        void onToggleKeyboardHaptics(boolean enabled);
        void onSelectTrackpadSpeed(float speed);
        void onSelectTrackpadScrollSpeed(float speed);
        void onSelectSafeArea(String mode);
        void onSelectDisplayOrientation(String mode);
        void onSelectCodec(String codec);
        void onSelectStreamQuality(int preset);
        void onSelectMaxBitrateMbps(int mbps);
        void onSelectColorProfile(int mode);
        void onSelectDynamicRangeMode(int mode);
        void onSelectResolution(String key);
        void onApplyCustomResolution(String rawWidth, String rawHeight);
        void onSelectRefreshHz(int encodedHz);
        void onReconnect();
        void onOpenDiagnostics();
        void onOpenPressureCurve();
        void onToggleCanvasGesturesEnabled(boolean enabled);
        void onSelectCanvasGestureActivation(String mode);
        void onTogglePenOnlyMode(boolean enabled);
        void onToggleClipboardSyncReceive(boolean enabled);
        void onToggleUsbAutoLaunch(boolean enabled);
        void onSelectDefaultConnectMode(String mode);
    }

    // Persistent structural containers for in-place updates
    private ViewGroup reconnectBannerContainer;
    private View reconnectBannerView;
    private FrameLayout splitDetailCardSlot;
    private final Map<UiModels.SettingsCategory, LinearLayout> splitSidebarItems =
        new EnumMap<>(UiModels.SettingsCategory.class);
    private final Map<UiModels.SettingsCategory, SettingsCategoryIconView> splitSidebarIcons =
        new EnumMap<>(UiModels.SettingsCategory.class);
    private final Map<UiModels.SettingsCategory, TextView> splitSidebarLabels =
        new EnumMap<>(UiModels.SettingsCategory.class);

    private LinearLayout compactRootCol;
    private final Map<UiModels.SettingsCategory, LinearLayout> compactHeaders =
        new EnumMap<>(UiModels.SettingsCategory.class);
    private final Map<UiModels.SettingsCategory, SettingsCategoryIconView> compactIcons =
        new EnumMap<>(UiModels.SettingsCategory.class);
    private final Map<UiModels.SettingsCategory, ImageView> compactChevrons =
        new EnumMap<>(UiModels.SettingsCategory.class);
    private final Map<UiModels.SettingsCategory, View> compactBodies =
        new EnumMap<>(UiModels.SettingsCategory.class);

    // Video card in-place expandable sections
    private LinearLayout videoCardView;
    private View resBodyView;
    private ImageView resChevronView;
    private View customBoxView;
    private View fpsBodyView;
    private ImageView fpsChevronView;

    private TextView settingsCodecHintView;
    private TextView settingsQualityHintView;
    private TextView settingsBitrateHintView;
    private View colorProfileDividerView;
    private View colorProfileSectionView;
    private TextView settingsColorProfileHintView;
    private View dynamicRangeDividerView;
    private View dynamicRangeSectionView;
    private TextView settingsDynamicRangeHintView;
    private TextView settingsDynamicRangeNoticeView;
    private TextView settingsResolutionHintView;
    private EditText customWidthInput;
    private EditText customHeightInput;
    private TextView customResolutionErrorView;
    private TextView settingsRefreshHintView;
    private TextView trackpadSpeedValueView;
    private TextView trackpadSpeedResetView;
    private SeekBar trackpadSpeedSeekBar;
    private TextView trackpadScrollValueView;
    private TextView trackpadScrollResetView;
    private SeekBar trackpadScrollSeekBar;
    private PressureCurve.Config pressureCurveConfig = PressureCurve.createDefaultConfig();
    private TextView pressureCurveSummaryView;
    private TextView pressureCurveModeBadgeView;
    private boolean canvasGesturesEnabled = true;
    private String canvasGestureActivation = CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW;
    private boolean penOnlyMode = false;
    private Switch canvasGesturesSwitch;
    private boolean syncingCanvasGestureSwitch;
    private Switch penOnlySwitch;
    private boolean syncingPenOnlySwitch;
    private View canvasGestureActivationContainer;
    private TextView canvasGestureActivationHintView;
    private TextView activationWindowBtn;
    private TextView activationAlwaysBtn;
    private StudioDrawables.Palette lastPalette;

    private final List<TextView> safeAreaOptionTitles = new ArrayList<>();
    private final List<TextView> orientationOptionTitles = new ArrayList<>();
    private final List<TextView> codecOptionTitles = new ArrayList<>();
    private final List<TextView> qualityOptionTitles = new ArrayList<>();
    private final List<LinearLayout> bitrateOptionCards = new ArrayList<>();
    private final List<TextView> bitrateOptionTitles = new ArrayList<>();
    private final List<TextView> bitrateOptionSubtitles = new ArrayList<>();
    private final List<TextView> colorProfileOptionTitles = new ArrayList<>();
    private final List<TextView> dynamicRangeOptionTitles = new ArrayList<>();
    private final List<LinearLayout> resolutionOptionCards = new ArrayList<>();
    private final List<TextView> resolutionOptionTitles = new ArrayList<>();
    private final List<TextView> resolutionOptionSubtitles = new ArrayList<>();
    private final List<LinearLayout> refreshOptionCards = new ArrayList<>();
    private final List<TextView> refreshOptionTitles = new ArrayList<>();
    private final List<TextView> refreshOptionSubtitles = new ArrayList<>();
    private TextView settingsDefaultConnectModeHintView;
    private final List<LinearLayout> defaultConnectModeOptionCards = new ArrayList<>();
    private final List<TextView> defaultConnectModeOptionTitles = new ArrayList<>();

    private String lastSelectedSafeAreaCard;
    private String lastSelectedOrientationCard;
    private String lastSelectedCodecCard;
    private String lastSelectedQualityCard;
    private String lastSelectedBitrateCard;
    private String lastSelectedColorProfileCard;
    private String lastSelectedDynamicRangeCard;
    private String lastSelectedResolutionCard;
    private String lastSelectedRefreshCard;
    private String lastSelectedDefaultConnectModeCard;

    void clear() {
        reconnectBannerContainer = null;
        reconnectBannerView = null;
        splitDetailCardSlot = null;
        splitSidebarItems.clear();
        splitSidebarIcons.clear();
        splitSidebarLabels.clear();
        compactRootCol = null;
        compactHeaders.clear();
        compactIcons.clear();
        compactChevrons.clear();
        compactBodies.clear();
        clearCategoryRefs();
    }

    private void clearCategoryRefs() {
        videoCardView = null;
        resBodyView = null;
        resChevronView = null;
        customBoxView = null;
        fpsBodyView = null;
        fpsChevronView = null;
        settingsCodecHintView = null;
        settingsQualityHintView = null;
        settingsBitrateHintView = null;
        colorProfileDividerView = null;
        colorProfileSectionView = null;
        settingsColorProfileHintView = null;
        dynamicRangeDividerView = null;
        dynamicRangeSectionView = null;
        settingsDynamicRangeHintView = null;
        settingsDynamicRangeNoticeView = null;
        settingsResolutionHintView = null;
        customWidthInput = null;
        customHeightInput = null;
        customResolutionErrorView = null;
        settingsRefreshHintView = null;
        trackpadSpeedValueView = null;
        trackpadSpeedResetView = null;
        trackpadSpeedSeekBar = null;
        trackpadScrollValueView = null;
        trackpadScrollResetView = null;
        trackpadScrollSeekBar = null;
        pressureCurveSummaryView = null;
        pressureCurveModeBadgeView = null;
        canvasGesturesSwitch = null;
        penOnlySwitch = null;
        canvasGestureActivationContainer = null;
        canvasGestureActivationHintView = null;
        activationWindowBtn = null;
        activationAlwaysBtn = null;
        safeAreaOptionTitles.clear();
        orientationOptionTitles.clear();
        codecOptionTitles.clear();
        qualityOptionTitles.clear();
        bitrateOptionCards.clear();
        bitrateOptionTitles.clear();
        bitrateOptionSubtitles.clear();
        colorProfileOptionTitles.clear();
        dynamicRangeOptionTitles.clear();
        resolutionOptionCards.clear();
        resolutionOptionTitles.clear();
        resolutionOptionSubtitles.clear();
        refreshOptionCards.clear();
        refreshOptionTitles.clear();
        refreshOptionSubtitles.clear();
        settingsDefaultConnectModeHintView = null;
        defaultConnectModeOptionCards.clear();
        defaultConnectModeOptionTitles.clear();
        lastSelectedSafeAreaCard = null;
        lastSelectedOrientationCard = null;
        lastSelectedCodecCard = null;
        lastSelectedQualityCard = null;
        lastSelectedBitrateCard = null;
        lastSelectedColorProfileCard = null;
        lastSelectedDynamicRangeCard = null;
        lastSelectedResolutionCard = null;
        lastSelectedRefreshCard = null;
        lastSelectedDefaultConnectModeCard = null;
    }

    void setPressureCurveConfig(PressureCurve.Config config) {
        this.pressureCurveConfig = PressureCurve.cloneConfig(config);
        if (pressureCurveSummaryView != null) {
            UiModels.setTextIfChanged(
                pressureCurveSummaryView, PressureCurve.formatSummary(this.pressureCurveConfig));
        }
        if (pressureCurveModeBadgeView != null) {
            UiModels.setTextIfChanged(
                pressureCurveModeBadgeView, PressureCurve.modeLabel(this.pressureCurveConfig.mode));
        }
    }

    void setCanvasGestureSettings(boolean enabled, String activationMode, boolean penOnlyMode) {
        this.canvasGesturesEnabled = enabled;
        this.canvasGestureActivation = CanvasGestureRecognizer.normalizeActivationMode(activationMode);
        this.penOnlyMode = penOnlyMode;
        syncCanvasGestureUi();
    }

    private void syncCanvasGestureUi() {
        final Activity ctx = canvasGesturesSwitch != null && canvasGesturesSwitch.getContext() instanceof Activity
            ? (Activity) canvasGesturesSwitch.getContext() : null;
        if (canvasGesturesSwitch != null && lastPalette != null) {
            if (canvasGesturesSwitch.isChecked() != canvasGesturesEnabled) {
                syncingCanvasGestureSwitch = true;
                canvasGesturesSwitch.setChecked(canvasGesturesEnabled);
                syncingCanvasGestureSwitch = false;
            }
            styleSwitch(canvasGesturesSwitch, lastPalette, canvasGesturesEnabled);
        }
        if (penOnlySwitch != null && lastPalette != null) {
            if (penOnlySwitch.isChecked() != penOnlyMode) {
                syncingPenOnlySwitch = true;
                penOnlySwitch.setChecked(penOnlyMode);
                syncingPenOnlySwitch = false;
            }
            styleSwitch(penOnlySwitch, lastPalette, penOnlyMode);
        }
        if (canvasGestureActivationContainer != null) {
            final int targetVis = canvasGesturesEnabled ? View.VISIBLE : View.GONE;
            if (canvasGestureActivationContainer.getVisibility() != targetVis) {
                if (canvasGestureActivationContainer.getParent() instanceof ViewGroup) {
                    UiModels.beginBoundsTransition((ViewGroup) canvasGestureActivationContainer.getParent());
                }
                canvasGestureActivationContainer.setVisibility(targetVis);
                if (canvasGesturesEnabled) {
                    UiModels.animatePanelEnter(canvasGestureActivationContainer, -6f, false);
                }
            }
        }
        final boolean isAlways = CanvasGestureRecognizer.ACTIVATION_ALWAYS.equals(canvasGestureActivation);
        if (canvasGestureActivationHintView != null) {
            UiModels.setTextIfChanged(canvasGestureActivationHintView, isAlways
                ? "始终在扩展/镜像屏拦截双指撤销与三指重做快捷键"
                : "仅在检测到用笔后 10 秒内激活撤销/重做，日常纯手指浏览网页与办公绝不误触");
        }
        if (activationWindowBtn != null && lastPalette != null && ctx != null) {
            final boolean selWin = !isAlways;
            activationWindowBtn.setTypeface(selWin ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            activationWindowBtn.setTextColor(selWin ? lastPalette.ink : lastPalette.inkSecondary);
            activationWindowBtn.setBackground(selWin
                ? StudioDrawables.pill(ctx, lastPalette.segThumb, Color.TRANSPARENT, 0f)
                : null);
        }
        if (activationAlwaysBtn != null && lastPalette != null && ctx != null) {
            activationAlwaysBtn.setTypeface(isAlways ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            activationAlwaysBtn.setTextColor(isAlways ? lastPalette.ink : lastPalette.inkSecondary);
            activationAlwaysBtn.setBackground(isAlways
                ? StudioDrawables.pill(ctx, lastPalette.segThumb, Color.TRANSPARENT, 0f)
                : null);
        }
    }

    void syncCustomInputs(int width, int height) {
        if (customWidthInput != null) {
            customWidthInput.setText(String.valueOf(width));
        }
        if (customHeightInput != null) {
            customHeightInput.setText(String.valueOf(height));
        }
    }

    void setPendingReconnect(boolean pending) {
        if (reconnectBannerView == null) return;
        final int targetVis = pending ? View.VISIBLE : View.GONE;
        if (reconnectBannerView.getVisibility() == targetVis) return;
        UiModels.beginBoundsTransition(reconnectBannerContainer);
        reconnectBannerView.setVisibility(targetVis);
        if (pending) {
            UiModels.animatePanelEnter(reconnectBannerView, -6f, false);
        }
    }

    void setResolutionExpanded(boolean expanded) {
        if (resBodyView == null) return;
        final int targetVis = expanded ? View.VISIBLE : View.GONE;
        if (resBodyView.getVisibility() == targetVis) return;
        final ViewGroup animRoot = videoCardView != null && videoCardView.getParent() instanceof ViewGroup
            ? (ViewGroup) videoCardView.getParent()
            : videoCardView;
        UiModels.beginBoundsTransition(animRoot);
        resBodyView.setVisibility(targetVis);
        if (expanded) {
            UiModels.animatePanelEnter(resBodyView, -6f, false);
        }
        UiModels.animateChevron(resChevronView, expanded, 90f);
    }

    void setRefreshExpanded(boolean expanded) {
        if (fpsBodyView == null) return;
        final int targetVis = expanded ? View.VISIBLE : View.GONE;
        if (fpsBodyView.getVisibility() == targetVis) return;
        final ViewGroup animRoot = videoCardView != null && videoCardView.getParent() instanceof ViewGroup
            ? (ViewGroup) videoCardView.getParent()
            : videoCardView;
        UiModels.beginBoundsTransition(animRoot);
        fpsBodyView.setVisibility(targetVis);
        if (expanded) {
            UiModels.animatePanelEnter(fpsBodyView, -6f, false);
        }
        UiModels.animateChevron(fpsChevronView, expanded, 90f);
    }

    void setCustomBoxVisible(boolean visible) {
        if (customBoxView == null) return;
        final int targetVis = visible ? View.VISIBLE : View.GONE;
        if (customBoxView.getVisibility() == targetVis) return;
        final ViewGroup animRoot = videoCardView != null && videoCardView.getParent() instanceof ViewGroup
            ? (ViewGroup) videoCardView.getParent()
            : videoCardView;
        UiModels.beginBoundsTransition(animRoot);
        customBoxView.setVisibility(targetVis);
        if (visible) {
            UiModels.animatePanelEnter(customBoxView, -6f, false);
        }
    }

    boolean selectSplitCategoryInPlace(Activity activity,
                                       StudioDrawables.Palette palette,
                                       UiModels.SettingsCategory settingsCategory,
                                       boolean isPhone,
                                       boolean showFps,
                                       boolean usbAutoLaunch,
                                       boolean keyboardHaptics,
                                       boolean clipboardSyncReceive,
                                       float trackpadSpeed,
                                       float trackpadScrollSpeed,
                                       String preferredResolution,
                                       int customWidth,
                                       int customHeight,
                                       boolean resolutionExpanded,
                                       boolean refreshExpanded,
                                       String appVersionName,
                                       int appVersionCode,
                                       String appPackageName,
                                       Callbacks callbacks) {
        if (splitDetailCardSlot == null) return false;
        for (final UiModels.SettingsCategory cat : UiModels.SettingsCategory.values()) {
            final boolean active = (settingsCategory == cat);
            final LinearLayout item = splitSidebarItems.get(cat);
            if (item != null) {
                item.setBackground(active
                    ? StudioDrawables.card(activity, palette.surface, palette.hairline, 12f, 0.8f)
                    : null);
            }
            final SettingsCategoryIconView icon = splitSidebarIcons.get(cat);
            if (icon != null) {
                icon.setTintColor(active ? palette.ink : palette.inkSecondary);
            }
            final TextView lbl = splitSidebarLabels.get(cat);
            if (lbl != null) {
                lbl.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
                lbl.setTextColor(active ? palette.ink : palette.inkSecondary);
            }
        }
        clearCategoryRefs();
        splitDetailCardSlot.removeAllViews();
        final View card = buildCategoryCard(
            activity, palette, settingsCategory, false, isPhone, showFps,
            usbAutoLaunch, keyboardHaptics, clipboardSyncReceive, trackpadSpeed, trackpadScrollSpeed,
            preferredResolution, customWidth, customHeight,
            resolutionExpanded, refreshExpanded,
            appVersionName, appVersionCode, appPackageName, callbacks);
        splitDetailCardSlot.addView(card, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        UiModels.animateCardSwap(card);
        return true;
    }

    boolean selectCompactCategoryInPlace(Activity activity,
                                         StudioDrawables.Palette palette,
                                         String expandedCategoryName) {
        if (compactRootCol == null || compactBodies.isEmpty()) return false;
        UiModels.beginBoundsTransition(compactRootCol);
        for (final UiModels.SettingsCategory cat : UiModels.SettingsCategory.values()) {
            final boolean expanded = cat.name().equals(expandedCategoryName);
            final LinearLayout header = compactHeaders.get(cat);
            if (header != null) {
                header.setBackground(expanded
                    ? StudioDrawables.card(activity, palette.surface, palette.hairline, 14f, 0.8f)
                    : null);
                final LinearLayout.LayoutParams hLp = (LinearLayout.LayoutParams) header.getLayoutParams();
                if (hLp != null) {
                    hLp.bottomMargin = UiModels.dp(activity, expanded ? 8f : 10f);
                    header.setLayoutParams(hLp);
                }
            }
            final SettingsCategoryIconView icon = compactIcons.get(cat);
            if (icon != null) {
                icon.setTintColor(expanded ? palette.accent : palette.inkSecondary);
            }
            UiModels.animateChevron(compactChevrons.get(cat), expanded, 90f);
            final View body = compactBodies.get(cat);
            if (body != null) {
                final boolean wasVisible = body.getVisibility() == View.VISIBLE;
                body.setVisibility(expanded ? View.VISIBLE : View.GONE);
                if (expanded && !wasVisible) {
                    UiModels.animatePanelEnter(body, -6f, false);
                }
            }
        }
        return true;
    }

    void buildSplit(Activity activity,
                    StudioDrawables.Palette palette,
                    LinearLayout splitContainer,
                    UiModels.SettingsCategory settingsCategory,
                    boolean isPhone,
                    boolean showFps,
                    boolean usbAutoLaunch,
                    boolean keyboardHaptics,
                    boolean clipboardSyncReceive,
                    float trackpadSpeed,
                    float trackpadScrollSpeed,
                    String preferredResolution,
                    int customWidth,
                    int customHeight,
                    boolean resolutionExpanded,
                    boolean refreshExpanded,
                    boolean pendingReconnect,
                    String appVersionName,
                    int appVersionCode,
                    String appPackageName,
                    Callbacks callbacks) {
        clear();
        final LinearLayout splitRow = new LinearLayout(activity);
        splitRow.setOrientation(LinearLayout.HORIZONTAL);
        splitRow.setPadding(
            UiModels.dp(activity, 24f), UiModels.dp(activity, 18f),
            UiModels.dp(activity, 24f), 0);

        final ScrollView sidebarScroll = new ScrollView(activity);
        sidebarScroll.setVerticalScrollBarEnabled(false);
        final LinearLayout sidebarCol = new LinearLayout(activity);
        sidebarCol.setOrientation(LinearLayout.VERTICAL);
        sidebarCol.setPadding(0, 0, 0, UiModels.dp(activity, 20f));

        final TextView subTv = new TextView(activity);
        subTv.setText("自定义串流与显示体验");
        subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        subTv.setTextColor(palette.inkMuted);
        subTv.setPadding(UiModels.dp(activity, 8f), 0, UiModels.dp(activity, 8f), UiModels.dp(activity, 10f));
        sidebarCol.addView(subTv);

        for (final UiModels.SettingsCategory cat : UiModels.SettingsCategory.values()) {
            final boolean active = (settingsCategory == cat);
            final LinearLayout item = new LinearLayout(activity);
            item.setOrientation(LinearLayout.HORIZONTAL);
            item.setGravity(Gravity.CENTER_VERTICAL);
            item.setPadding(
                UiModels.dp(activity, 12f), UiModels.dp(activity, 11f),
                UiModels.dp(activity, 12f), UiModels.dp(activity, 11f));
            if (active) {
                item.setBackground(StudioDrawables.card(
                    activity, palette.surface, palette.hairline, 12f, 0.8f));
            }
            final SettingsCategoryIconView icon = new SettingsCategoryIconView(
                activity, cat, active ? palette.ink : palette.inkSecondary);
            final LinearLayout.LayoutParams iconLp = new LinearLayout.LayoutParams(
                UiModels.dp(activity, 22f), UiModels.dp(activity, 22f));
            iconLp.rightMargin = UiModels.dp(activity, 10f);
            item.addView(icon, iconLp);

            final TextView lbl = new TextView(activity);
            lbl.setText(cat.title);
            lbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
            lbl.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            lbl.setTextColor(active ? palette.ink : palette.inkSecondary);
            lbl.setMaxLines(1);
            lbl.setEllipsize(TextUtils.TruncateAt.END);
            item.addView(lbl, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            UiModels.attachPressScale(item);
            item.setOnClickListener(v -> callbacks.onSelectCategory(cat));
            splitSidebarItems.put(cat, item);
            splitSidebarIcons.put(cat, icon);
            splitSidebarLabels.put(cat, lbl);
            sidebarCol.addView(item, UiModels.bottomMarginLp(activity, 6f));
        }
        sidebarScroll.addView(sidebarCol, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        final int sidebarWidthPx = DeviceLayout.windowWidthDp(activity) >= 840f
            ? UiModels.dp(activity, 196f)
            : UiModels.dp(activity, 168f);
        final LinearLayout.LayoutParams sideLp = new LinearLayout.LayoutParams(
            sidebarWidthPx, ViewGroup.LayoutParams.MATCH_PARENT);
        sideLp.rightMargin = UiModels.dp(activity, 20f);
        splitRow.addView(sidebarScroll, sideLp);

        final ScrollView detailScroll = new ScrollView(activity);
        detailScroll.setVerticalScrollBarEnabled(true);
        final LinearLayout detailCol = new LinearLayout(activity);
        detailCol.setOrientation(LinearLayout.VERTICAL);
        detailCol.setPadding(0, 0, 0, UiModels.dp(activity, 24f));

        reconnectBannerContainer = detailCol;
        reconnectBannerView = makeSettingsReconnectBanner(activity, palette, callbacks::onReconnect);
        reconnectBannerView.setVisibility(pendingReconnect ? View.VISIBLE : View.GONE);
        detailCol.addView(reconnectBannerView, UiModels.bottomMarginLp(activity, 12f));

        splitDetailCardSlot = new FrameLayout(activity);
        final View card = buildCategoryCard(
            activity, palette, settingsCategory, false, isPhone, showFps,
            usbAutoLaunch, keyboardHaptics, clipboardSyncReceive, trackpadSpeed, trackpadScrollSpeed,
            preferredResolution, customWidth, customHeight,
            resolutionExpanded, refreshExpanded,
            appVersionName, appVersionCode, appPackageName, callbacks);
        splitDetailCardSlot.addView(card, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        detailCol.addView(splitDetailCardSlot, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        detailScroll.addView(detailCol, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        splitRow.addView(detailScroll, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));

        splitContainer.addView(splitRow, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        UiModels.clampMaxWidth(activity, splitRow, 1040);
    }

    void buildCompact(Activity activity,
                      StudioDrawables.Palette palette,
                      LinearLayout contentContainer,
                      String mobileExpandedCategory,
                      boolean isPhone,
                      boolean showFps,
                      boolean usbAutoLaunch,
                      boolean keyboardHaptics,
                      boolean clipboardSyncReceive,
                      float trackpadSpeed,
                      float trackpadScrollSpeed,
                      String preferredResolution,
                      int customWidth,
                      int customHeight,
                      boolean resolutionExpanded,
                      boolean refreshExpanded,
                      boolean pendingReconnect,
                      String appVersionName,
                      int appVersionCode,
                      String appPackageName,
                      Callbacks callbacks) {
        clear();
        final LinearLayout col = new LinearLayout(activity);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 24f));
        compactRootCol = col;

        final TextView subTv = new TextView(activity);
        subTv.setText("自定义串流与显示体验");
        subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        subTv.setTextColor(palette.inkMuted);
        col.addView(subTv, UiModels.bottomMarginLp(activity, 10f));

        reconnectBannerContainer = col;
        reconnectBannerView = makeSettingsReconnectBanner(activity, palette, callbacks::onReconnect);
        reconnectBannerView.setVisibility(pendingReconnect ? View.VISIBLE : View.GONE);
        col.addView(reconnectBannerView, UiModels.bottomMarginLp(activity, 12f));

        for (final UiModels.SettingsCategory cat : UiModels.SettingsCategory.values()) {
            final boolean expanded = cat.name().equals(mobileExpandedCategory);
            final LinearLayout headerRow = new LinearLayout(activity);
            headerRow.setOrientation(LinearLayout.HORIZONTAL);
            headerRow.setGravity(Gravity.CENTER_VERTICAL);
            headerRow.setPadding(
                UiModels.dp(activity, 8f), UiModels.dp(activity, 8f),
                UiModels.dp(activity, 12f), UiModels.dp(activity, 8f));
            if (expanded) {
                headerRow.setBackground(StudioDrawables.card(
                    activity, palette.surface, palette.hairline, 14f, 0.8f));
            }

            final FrameLayout iconBox = new FrameLayout(activity);
            iconBox.setBackground(StudioDrawables.card(
                activity, palette.subtle, Color.TRANSPARENT, 11f, 0f));
            final SettingsCategoryIconView icon = new SettingsCategoryIconView(
                activity, cat, expanded ? palette.accent : palette.inkSecondary);
            iconBox.addView(icon, new FrameLayout.LayoutParams(
                UiModels.dp(activity, 22f), UiModels.dp(activity, 22f), Gravity.CENTER));
            final LinearLayout.LayoutParams boxLp = new LinearLayout.LayoutParams(
                UiModels.dp(activity, 40f), UiModels.dp(activity, 40f));
            boxLp.rightMargin = UiModels.dp(activity, 12f);
            headerRow.addView(iconBox, boxLp);

            final TextView catTitle = new TextView(activity);
            catTitle.setText(cat.title);
            catTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
            catTitle.setTypeface(Typeface.DEFAULT_BOLD);
            catTitle.setTextColor(palette.ink);
            headerRow.addView(catTitle, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            final ImageView chevron = UiModels.makeChevronView(activity, palette, expanded);
            headerRow.addView(chevron);
            UiModels.attachPressScale(headerRow);
            headerRow.setOnClickListener(v -> callbacks.onToggleMobileCategory(cat.name()));
            col.addView(headerRow, UiModels.bottomMarginLp(activity, expanded ? 8f : 10f));

            final View body = buildCategoryCard(
                activity, palette, cat, true, isPhone, showFps,
                usbAutoLaunch, keyboardHaptics, clipboardSyncReceive, trackpadSpeed, trackpadScrollSpeed,
                preferredResolution, customWidth, customHeight,
                resolutionExpanded, refreshExpanded,
                appVersionName, appVersionCode, appPackageName, callbacks);
            body.setVisibility(expanded ? View.VISIBLE : View.GONE);
            col.addView(body, UiModels.bottomMarginLp(activity, 12f));

            compactHeaders.put(cat, headerRow);
            compactIcons.put(cat, icon);
            compactChevrons.put(cat, chevron);
            compactBodies.put(cat, body);
        }

        contentContainer.addView(col, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    void updateLiveValues(Activity activity,
                          StudioDrawables.Palette palette,
                          String activeCodec,
                          String activeResolution,
                          String safeAreaMode,
                          String displayOrientation,
                          String preferredCodec,
                          int streamQualityPreset,
                          int maxBitrateMbps,
                          int colorProfileMode,
                          int activeColorProfile,
                          boolean hostSupportsColorProfile,
                          int dynamicRangeMode,
                          int activeDynamicRange,
                          String activePixelFormat,
                          boolean clientSupportsHevcMain10,
                          boolean clientSupportsHdr10Display,
                          boolean hostSupportsHdr10,
                          boolean hdrFallback8Bit,
                          boolean sessionConnected,
                          String preferredResolution,
                          int customWidth,
                          int customHeight,
                          String customResolutionError,
                          int preferredRefreshHz,
                          float trackpadSpeed,
                          float trackpadScrollSpeed,
                          String defaultConnectMode,
                          String lastWorkMode) {
        if (settingsCodecHintView != null) {
            if (!activeCodec.isEmpty()) {
                UiModels.setTextIfChanged(settingsCodecHintView, "当前协商：" + activeCodec +
                    (!activeResolution.isEmpty() ? " · " + activeResolution : ""));
            } else {
                UiModels.setTextIfChanged(settingsCodecHintView, "默认自动优先使用 HEVC 硬件解码");
            }
        }
        final String safeAreaRenderKey = palette.dark + "|" + safeAreaMode;
        if (!safeAreaRenderKey.equals(lastSelectedSafeAreaCard)) {
            lastSelectedSafeAreaCard = safeAreaRenderKey;
            for (int index = 0; index < safeAreaOptionTitles.size() && index < UiModels.SAFE_AREA_VALUES.length; index++) {
                final boolean selected = safeAreaMode.equals(UiModels.SAFE_AREA_VALUES[index]);
                final TextView seg = safeAreaOptionTitles.get(index);
                seg.setBackground(selected
                    ? StudioDrawables.pill(activity, palette.segThumb, Color.TRANSPARENT, 0f)
                    : null);
                seg.setTypeface(selected ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
                seg.setTextColor(selected ? palette.ink : palette.inkSecondary);
            }
        }
        final String orientRenderKey = palette.dark + "|" + displayOrientation;
        if (!orientRenderKey.equals(lastSelectedOrientationCard)) {
            lastSelectedOrientationCard = orientRenderKey;
            for (int index = 0; index < orientationOptionTitles.size() && index < UiModels.ORIENTATION_VALUES.length; index++) {
                final boolean selected = displayOrientation.equals(UiModels.ORIENTATION_VALUES[index]);
                final TextView seg = orientationOptionTitles.get(index);
                seg.setBackground(selected
                    ? StudioDrawables.pill(activity, palette.segThumb, Color.TRANSPARENT, 0f)
                    : null);
                seg.setTypeface(selected ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
                seg.setTextColor(selected ? palette.ink : palette.inkSecondary);
            }
        }
        final String codecRenderKey = palette.dark + "|" + preferredCodec;
        if (!codecRenderKey.equals(lastSelectedCodecCard)) {
            lastSelectedCodecCard = codecRenderKey;
            for (int index = 0; index < codecOptionTitles.size() && index < UiModels.CODEC_VALUES.length; index++) {
                final boolean selected = preferredCodec.equals(UiModels.CODEC_VALUES[index]);
                final TextView seg = codecOptionTitles.get(index);
                seg.setBackground(selected
                    ? StudioDrawables.pill(activity, palette.segThumb, Color.TRANSPARENT, 0f)
                    : null);
                seg.setTypeface(selected ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
                seg.setTextColor(selected ? palette.ink : palette.inkSecondary);
            }
        }
        final int normQuality = UiModels.normalizeStreamQualityPreset(streamQualityPreset);
        if (settingsQualityHintView != null) {
            UiModels.setTextIfChanged(settingsQualityHintView, normQuality == 1
                ? "文字清晰：提升编码画质与码率预算，代码与小字更锐利（实时生效）"
                : "标准模式：兼顾清晰度与低功耗，日常办公与视频播放推荐（实时生效）");
        }
        final String qualityRenderKey = palette.dark + "|" + normQuality;
        if (!qualityRenderKey.equals(lastSelectedQualityCard)) {
            lastSelectedQualityCard = qualityRenderKey;
            for (int index = 0; index < qualityOptionTitles.size() && index < UiModels.STREAM_QUALITY_VALUES.length; index++) {
                final boolean selected = normQuality == UiModels.STREAM_QUALITY_VALUES[index];
                final TextView seg = qualityOptionTitles.get(index);
                seg.setBackground(selected
                    ? StudioDrawables.pill(activity, palette.segThumb, Color.TRANSPARENT, 0f)
                    : null);
                seg.setTypeface(selected ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
                seg.setTextColor(selected ? palette.ink : palette.inkSecondary);
            }
        }
        final int normBitrate = UiModels.normalizeMaxBitrateMbps(maxBitrateMbps);
        if (settingsBitrateHintView != null) {
            UiModels.setTextIfChanged(settingsBitrateHintView,
                "当前上限：" + UiModels.maxBitrateDisplayName(normBitrate)
                    + "（" + UiModels.streamQualityDisplayName(normQuality) + " · 实时生效）");
        }
        final String bitrateRenderKey = palette.dark + "|" + normBitrate;
        if (!bitrateRenderKey.equals(lastSelectedBitrateCard)) {
            lastSelectedBitrateCard = bitrateRenderKey;
            for (int index = 0; index < bitrateOptionCards.size() && index < UiModels.MAX_BITRATE_VALUES.length; index++) {
                final boolean selected = normBitrate == UiModels.MAX_BITRATE_VALUES[index];
                bitrateOptionCards.get(index).setBackground(StudioDrawables.card(
                    activity,
                    selected ? palette.accentSoft : palette.subtle,
                    selected ? palette.accentBorder : Color.TRANSPARENT,
                    12f, selected ? 1.0f : 0f));
                bitrateOptionTitles.get(index).setTypeface(selected ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
                bitrateOptionTitles.get(index).setTextColor(selected ? palette.accent : palette.ink);
                bitrateOptionSubtitles.get(index).setTextColor(selected ? palette.accent : palette.inkMuted);
            }
        }
        final int visColor = hostSupportsColorProfile ? View.VISIBLE : View.GONE;
        if (colorProfileDividerView != null && colorProfileDividerView.getVisibility() != visColor) {
            colorProfileDividerView.setVisibility(visColor);
        }
        if (colorProfileSectionView != null && colorProfileSectionView.getVisibility() != visColor) {
            colorProfileSectionView.setVisibility(visColor);
        }
        final int normColorMode = UiModels.normalizeColorProfileMode(colorProfileMode);
        final int normActiveColor = UiModels.normalizeColorProfileMode(activeColorProfile);
        if (settingsColorProfileHintView != null) {
            UiModels.setTextIfChanged(settingsColorProfileHintView,
                "当前生效：" + UiModels.colorProfileDisplayName(normActiveColor)
                    + " · 自动模式优先随主机色域透传 Display P3（实时生效）");
        }
        final String colorRenderKey = palette.dark + "|" + normColorMode;
        if (!colorRenderKey.equals(lastSelectedColorProfileCard)) {
            lastSelectedColorProfileCard = colorRenderKey;
            for (int index = 0; index < colorProfileOptionTitles.size() && index < UiModels.COLOR_PROFILE_VALUES.length; index++) {
                final boolean selected = normColorMode == UiModels.COLOR_PROFILE_VALUES[index];
                final TextView seg = colorProfileOptionTitles.get(index);
                seg.setBackground(selected
                    ? StudioDrawables.pill(activity, palette.segThumb, Color.TRANSPARENT, 0f)
                    : null);
                seg.setTypeface(selected ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
                seg.setTextColor(selected ? palette.ink : palette.inkSecondary);
            }
        }
        final int normDrMode = HdrDisplayPolicy.normalizeDynamicRangeMode(dynamicRangeMode);
        final int normActiveDr = HdrDisplayPolicy.normalizeDynamicRangeMode(activeDynamicRange);
        final boolean isP010 = "p010".equalsIgnoreCase(activePixelFormat);
        if (settingsDynamicRangeHintView != null) {
            UiModels.setTextIfChanged(settingsDynamicRangeHintView,
                "当前生效：" + HdrDisplayPolicy.dynamicRangeDisplayName(normActiveDr)
                    + (isP010 ? " · 10-bit (P010)" : " · 8-bit (NV12)"));
        }
        if (settingsDynamicRangeNoticeView != null) {
            final String notice;
            final int noticeColor;
            if (hdrFallback8Bit) {
                notice = "当前主机或硬件解码条件不满足 10-bit，已自动回退 8-bit";
                noticeColor = palette.danger;
            } else if (!clientSupportsHevcMain10) {
                notice = "当前设备未检测到硬件 HEVC Main10 解码能力，保持 8-bit 输出";
                noticeColor = palette.inkMuted;
            } else if (sessionConnected && !hostSupportsHdr10) {
                notice = "当前电脑端版本暂不支持 10-bit / HDR，请升级电脑端至 v1.21+";
                noticeColor = palette.inkMuted;
            } else if (HdrDisplayPolicy.shouldShowDualSupportHint(
                    normDrMode, clientSupportsHevcMain10, hostSupportsHdr10, hdrFallback8Bit)) {
                notice = clientSupportsHdr10Display
                    ? "当前双端均支持 10-bit，可在此开启 10-bit SDR 或真 HDR（实时生效）"
                    : "当前双端均支持 10-bit，可在此开启 10-bit SDR（实时生效）";
                noticeColor = palette.accent;
            } else if (!clientSupportsHdr10Display) {
                notice = "当前屏幕支持 10-bit SDR，暂不支持 HDR10 PQ 显示";
                noticeColor = palette.inkMuted;
            } else {
                notice = "10-bit / HDR 仅通过硬件 HEVC Main10 解码，切换时实时生效";
                noticeColor = palette.inkMuted;
            }
            UiModels.setTextIfChanged(settingsDynamicRangeNoticeView, notice);
            settingsDynamicRangeNoticeView.setTextColor(noticeColor);
        }
        final String drRenderKey = palette.dark + "|" + normDrMode
            + "|" + clientSupportsHevcMain10 + "|" + clientSupportsHdr10Display
            + "|" + sessionConnected + "|" + hostSupportsHdr10;
        if (!drRenderKey.equals(lastSelectedDynamicRangeCard)) {
            lastSelectedDynamicRangeCard = drRenderKey;
            for (int index = 0; index < dynamicRangeOptionTitles.size() && index < UiModels.DYNAMIC_RANGE_VALUES.length; index++) {
                final int val = UiModels.DYNAMIC_RANGE_VALUES[index];
                final boolean selected = normDrMode == val;
                final boolean enabled = HdrDisplayPolicy.isOptionEnabled(
                    val, clientSupportsHevcMain10, clientSupportsHdr10Display,
                    sessionConnected, hostSupportsHdr10);
                final TextView seg = dynamicRangeOptionTitles.get(index);
                seg.setEnabled(enabled);
                seg.setAlpha(enabled ? 1.0f : 0.4f);
                seg.setBackground(selected
                    ? StudioDrawables.pill(activity, palette.segThumb, Color.TRANSPARENT, 0f)
                    : null);
                seg.setTypeface(selected ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
                seg.setTextColor(selected ? palette.ink : palette.inkSecondary);
            }
        }
        if (settingsResolutionHintView != null) {
            UiModels.setTextIfChanged(settingsResolutionHintView,
                UiModels.resolutionDisplayName(preferredResolution, customWidth, customHeight));
        }
        if (customResolutionErrorView != null) {
            final boolean hasErr = customResolutionError != null && !customResolutionError.isEmpty();
            UiModels.setTextIfChanged(customResolutionErrorView,
                hasErr ? customResolutionError
                       : "范围 640–3840 × 480–2160，长宽比 ≤ 3.5:1，自动按横屏偶数对齐");
            customResolutionErrorView.setTextColor(hasErr ? palette.danger : palette.inkMuted);
        }
        final String resolutionRenderKey =
            palette.dark + "|" + preferredResolution + "|" + customWidth + "x" + customHeight;
        if (!resolutionRenderKey.equals(lastSelectedResolutionCard)) {
            lastSelectedResolutionCard = resolutionRenderKey;
            for (int index = 0; index < resolutionOptionCards.size() && index < UiModels.RESOLUTION_VALUES.length; index++) {
                final boolean selected = preferredResolution.equals(UiModels.RESOLUTION_VALUES[index]);
                resolutionOptionCards.get(index).setBackground(StudioDrawables.card(
                    activity,
                    selected ? palette.accentSoft : palette.subtle,
                    selected ? palette.accentBorder : Color.TRANSPARENT,
                    12f, selected ? 1.0f : 0f));
                resolutionOptionTitles.get(index).setTypeface(selected ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
                resolutionOptionTitles.get(index).setTextColor(selected ? palette.accent : palette.ink);
                resolutionOptionSubtitles.get(index).setTextColor(selected ? palette.accent : palette.inkMuted);
                if ("custom".equals(UiModels.RESOLUTION_VALUES[index])) {
                    resolutionOptionSubtitles.get(index).setText(
                        selected ? (customWidth + "×" + customHeight) : UiModels.RESOLUTION_SUBTITLES[index]);
                }
            }
        }
        setCustomBoxVisible("custom".equals(preferredResolution));
        if (settingsRefreshHintView != null) {
            UiModels.setTextIfChanged(settingsRefreshHintView,
                UiModels.refreshDisplayName(preferredRefreshHz) + " · 支持 59.94 / 119.88 / 144 Hz");
        }
        final String refreshRenderKey = palette.dark + "|" + preferredRefreshHz;
        if (!refreshRenderKey.equals(lastSelectedRefreshCard)) {
            lastSelectedRefreshCard = refreshRenderKey;
            for (int index = 0; index < refreshOptionCards.size() && index < UiModels.REFRESH_VALUES.length; index++) {
                final boolean selected = preferredRefreshHz == UiModels.REFRESH_VALUES[index];
                refreshOptionCards.get(index).setBackground(StudioDrawables.card(
                    activity,
                    selected ? palette.accentSoft : palette.subtle,
                    selected ? palette.accentBorder : Color.TRANSPARENT,
                    12f, selected ? 1.0f : 0f));
                refreshOptionTitles.get(index).setTypeface(selected ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
                refreshOptionTitles.get(index).setTextColor(selected ? palette.accent : palette.ink);
                refreshOptionSubtitles.get(index).setTextColor(selected ? palette.accent : palette.inkMuted);
            }
        }
        final String normDefaultMode = DefaultConnectModePolicy.normalizePreference(defaultConnectMode);
        final String normLastMode = DefaultConnectModePolicy.normalizeLastWorkMode(lastWorkMode);
        if (settingsDefaultConnectModeHintView != null) {
            UiModels.setTextIfChanged(
                settingsDefaultConnectModeHintView,
                DefaultConnectModePolicy.summaryText(normDefaultMode, normLastMode));
        }
        final String defaultModeRenderKey = palette.dark + "|" + normDefaultMode;
        if (!defaultModeRenderKey.equals(lastSelectedDefaultConnectModeCard)) {
            lastSelectedDefaultConnectModeCard = defaultModeRenderKey;
            final List<DefaultConnectModePolicy.Option> opts = DefaultConnectModePolicy.options();
            for (int index = 0; index < defaultConnectModeOptionCards.size() && index < opts.size(); index++) {
                final boolean selected = normDefaultMode.equals(opts.get(index).value);
                defaultConnectModeOptionCards.get(index).setBackground(StudioDrawables.card(
                    activity,
                    selected ? palette.accentSoft : palette.subtle,
                    selected ? palette.accentBorder : Color.TRANSPARENT,
                    12f, selected ? 1.0f : 0f));
                defaultConnectModeOptionTitles.get(index).setTypeface(
                    selected ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
                defaultConnectModeOptionTitles.get(index).setTextColor(
                    selected ? palette.accent : palette.ink);
            }
        }
        updateTrackpadSpeedUi(trackpadSpeed, trackpadScrollSpeed);
    }

    private void updateTrackpadSpeedUi(float trackpadSpeed, float trackpadScrollSpeed) {
        final float normPtr = UiModels.normalizeTrackpadSpeed(trackpadSpeed);
        if (trackpadSpeedValueView != null) {
            UiModels.setTextIfChanged(trackpadSpeedValueView, UiModels.formatTrackpadSpeed(normPtr));
        }
        if (trackpadSpeedResetView != null) {
            trackpadSpeedResetView.setVisibility(
                Math.abs(normPtr - UiModels.DEFAULT_TRACKPAD_SPEED) >= 0.03f
                    ? View.VISIBLE : View.GONE);
        }
        if (trackpadSpeedSeekBar != null) {
            final int prog = Math.round((normPtr - UiModels.TRACKPAD_SPEED_MIN) / UiModels.TRACKPAD_SPEED_STEP);
            if (trackpadSpeedSeekBar.getProgress() != prog) {
                trackpadSpeedSeekBar.setProgress(prog);
            }
        }

        final float normScr = UiModels.normalizeTrackpadScrollSpeed(trackpadScrollSpeed);
        if (trackpadScrollValueView != null) {
            UiModels.setTextIfChanged(trackpadScrollValueView, UiModels.formatTrackpadScrollSpeed(normScr));
        }
        if (trackpadScrollResetView != null) {
            trackpadScrollResetView.setVisibility(
                Math.abs(normScr - UiModels.DEFAULT_TRACKPAD_SCROLL_SPEED) >= 0.03f
                    ? View.VISIBLE : View.GONE);
        }
        if (trackpadScrollSeekBar != null) {
            final int prog = Math.round((normScr - UiModels.TRACKPAD_SCROLL_SPEED_MIN) / UiModels.TRACKPAD_SCROLL_SPEED_STEP);
            if (trackpadScrollSeekBar.getProgress() != prog) {
                trackpadScrollSeekBar.setProgress(prog);
            }
        }
    }

    private View buildCategoryCard(Activity activity,
                                   StudioDrawables.Palette palette,
                                   UiModels.SettingsCategory category,
                                   boolean compact,
                                   boolean isPhone,
                                   boolean showFps,
                                   boolean usbAutoLaunch,
                                   boolean keyboardHaptics,
                                   boolean clipboardSyncReceive,
                                   float trackpadSpeed,
                                   float trackpadScrollSpeed,
                                   String preferredResolution,
                                   int customWidth,
                                   int customHeight,
                                   boolean resolutionExpanded,
                                   boolean refreshExpanded,
                                   String appVersionName,
                                   int appVersionCode,
                                   String appPackageName,
                                   Callbacks callbacks) {
        if (category == UiModels.SettingsCategory.VIDEO) {
            return buildVideoCard(activity, palette, compact, preferredResolution,
                customWidth, customHeight, resolutionExpanded, refreshExpanded, callbacks);
        }
        if (category == UiModels.SettingsCategory.DISPLAY) {
            return buildDisplayCard(activity, palette, compact, callbacks);
        }
        if (category == UiModels.SettingsCategory.INPUT) {
            return buildInputCard(activity, palette, compact, keyboardHaptics,
                clipboardSyncReceive, trackpadSpeed, trackpadScrollSpeed, callbacks);
        }
        if (category == UiModels.SettingsCategory.PERF) {
            return buildPerfCard(activity, palette, compact, showFps, usbAutoLaunch, callbacks);
        }
        return AboutSection.buildInfoPanel(
            activity, palette, compact, appVersionName, appVersionCode, appPackageName);
    }

    private View buildVideoCard(Activity activity,
                                StudioDrawables.Palette palette,
                                boolean compact,
                                String preferredResolution,
                                int customWidth,
                                int customHeight,
                                boolean resolutionExpanded,
                                boolean refreshExpanded,
                                Callbacks callbacks) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));
        videoCardView = card;

        // 1. 分辨率
        final LinearLayout resHeader = new LinearLayout(activity);
        resHeader.setOrientation(LinearLayout.HORIZONTAL);
        resHeader.setGravity(Gravity.CENTER_VERTICAL);
        resHeader.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final LinearLayout resLabels = new LinearLayout(activity);
        resLabels.setOrientation(LinearLayout.VERTICAL);
        final TextView resTitle = new TextView(activity);
        resTitle.setText("分辨率");
        resTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        resTitle.setTypeface(Typeface.DEFAULT_BOLD);
        resTitle.setTextColor(palette.ink);
        resLabels.addView(resTitle, UiModels.bottomMarginLp(activity, 3f));

        settingsResolutionHintView = new TextView(activity);
        settingsResolutionHintView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        settingsResolutionHintView.setTextColor(palette.inkSecondary);
        resLabels.addView(settingsResolutionHintView);
        resHeader.addView(resLabels, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        resChevronView = UiModels.makeChevronView(activity, palette, resolutionExpanded);
        resHeader.addView(resChevronView);
        resHeader.setOnClickListener(v -> callbacks.onToggleResolutionExpanded());
        card.addView(resHeader);

        final LinearLayout resBody = new LinearLayout(activity);
        resBody.setOrientation(LinearLayout.VERTICAL);
        resBody.setPadding(
            UiModels.dp(activity, 16f), 0,
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final int resCols = compact ? 2 : 4;
        for (int start = 0; start < UiModels.RESOLUTION_VALUES.length; start += resCols) {
            final LinearLayout row = new LinearLayout(activity);
            row.setOrientation(LinearLayout.HORIZONTAL);
            for (int col = 0; col < resCols; col++) {
                final int idx = start + col;
                if (idx < UiModels.RESOLUTION_VALUES.length) {
                    final String val = UiModels.RESOLUTION_VALUES[idx];
                    final LinearLayout chip = new LinearLayout(activity);
                    chip.setOrientation(LinearLayout.VERTICAL);
                    chip.setGravity(Gravity.CENTER_HORIZONTAL);
                    chip.setPadding(
                        UiModels.dp(activity, 8f), UiModels.dp(activity, 10f),
                        UiModels.dp(activity, 8f), UiModels.dp(activity, 10f));

                    final TextView titleTv = new TextView(activity);
                    titleTv.setText(UiModels.RESOLUTION_TITLES[idx]);
                    titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12f : 13f);
                    titleTv.setGravity(Gravity.CENTER_HORIZONTAL);
                    titleTv.setFontFeatureSettings("tnum");
                    titleTv.setMaxLines(1);
                    titleTv.setEllipsize(TextUtils.TruncateAt.END);
                    chip.addView(titleTv, UiModels.bottomMarginLp(activity, 2f));

                    final TextView subTv = new TextView(activity);
                    subTv.setText(UiModels.RESOLUTION_SUBTITLES[idx]);
                    subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 9.5f : 10.5f);
                    subTv.setGravity(Gravity.CENTER_HORIZONTAL);
                    subTv.setFontFeatureSettings("tnum");
                    subTv.setMaxLines(1);
                    subTv.setEllipsize(TextUtils.TruncateAt.END);
                    chip.addView(subTv, new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

                    UiModels.attachPressScale(chip);
                    chip.setOnClickListener(v -> callbacks.onSelectResolution(val));
                    resolutionOptionCards.add(chip);
                    resolutionOptionTitles.add(titleTv);
                    resolutionOptionSubtitles.add(subTv);

                    final LinearLayout.LayoutParams chipLp = new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                    if (col + 1 < resCols) {
                        chipLp.rightMargin = UiModels.dp(activity, 8f);
                    }
                    row.addView(chip, chipLp);
                } else {
                    final LinearLayout.LayoutParams spacerLp = new LinearLayout.LayoutParams(0, 1, 1f);
                    if (col + 1 < resCols) {
                        spacerLp.rightMargin = UiModels.dp(activity, 8f);
                    }
                    row.addView(new View(activity), spacerLp);
                }
            }
            resBody.addView(row, UiModels.bottomMarginLp(activity,
                start + resCols < UiModels.RESOLUTION_VALUES.length ? 8f : 0f));
        }

        final LinearLayout customBox = new LinearLayout(activity);
        customBox.setOrientation(LinearLayout.VERTICAL);
        customBox.setPadding(
            UiModels.dp(activity, 10f), UiModels.dp(activity, 10f),
            UiModels.dp(activity, 10f), UiModels.dp(activity, 10f));
        customBox.setBackground(StudioDrawables.card(
            activity, palette.subtle, Color.TRANSPARENT, 12f, 0f));

        final LinearLayout customRow = new LinearLayout(activity);
        customRow.setOrientation(LinearLayout.HORIZONTAL);
        customRow.setGravity(Gravity.CENTER_VERTICAL);

        customWidthInput = new EditText(activity);
        customWidthInput.setInputType(InputType.TYPE_CLASS_NUMBER);
        customWidthInput.setHint("宽 (640-3840)");
        customWidthInput.setText(String.valueOf(customWidth));
        customWidthInput.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        customWidthInput.setTextColor(palette.ink);
        customWidthInput.setHintTextColor(palette.inkMuted);
        customWidthInput.setSingleLine(true);
        customWidthInput.setPadding(
            UiModels.dp(activity, 10f), UiModels.dp(activity, 6f),
            UiModels.dp(activity, 10f), UiModels.dp(activity, 6f));
        customWidthInput.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 10f, 0.8f));
        customRow.addView(customWidthInput, new LinearLayout.LayoutParams(
            0, UiModels.dp(activity, 36f), 1f));

        final TextView mulTv = new TextView(activity);
        mulTv.setText("×");
        mulTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        mulTv.setTypeface(Typeface.DEFAULT_BOLD);
        mulTv.setTextColor(palette.inkMuted);
        mulTv.setPadding(UiModels.dp(activity, 8f), 0, UiModels.dp(activity, 8f), 0);
        customRow.addView(mulTv);

        customHeightInput = new EditText(activity);
        customHeightInput.setInputType(InputType.TYPE_CLASS_NUMBER);
        customHeightInput.setHint("高 (480-2160)");
        customHeightInput.setText(String.valueOf(customHeight));
        customHeightInput.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        customHeightInput.setTextColor(palette.ink);
        customHeightInput.setHintTextColor(palette.inkMuted);
        customHeightInput.setSingleLine(true);
        customHeightInput.setPadding(
            UiModels.dp(activity, 10f), UiModels.dp(activity, 6f),
            UiModels.dp(activity, 10f), UiModels.dp(activity, 6f));
        customHeightInput.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 10f, 0.8f));
        final LinearLayout.LayoutParams hLp = new LinearLayout.LayoutParams(
            0, UiModels.dp(activity, 36f), 1f);
        hLp.rightMargin = UiModels.dp(activity, 8f);
        customRow.addView(customHeightInput, hLp);

        final TextView applyBtn = new TextView(activity);
        applyBtn.setText("应用");
        applyBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        applyBtn.setTypeface(Typeface.DEFAULT_BOLD);
        applyBtn.setTextColor(palette.accentFg);
        applyBtn.setGravity(Gravity.CENTER);
        applyBtn.setPadding(UiModels.dp(activity, 14f), 0, UiModels.dp(activity, 14f), 0);
        applyBtn.setBackground(StudioDrawables.card(
            activity, palette.accent, Color.TRANSPARENT, 10f, 0f));
        UiModels.attachPressScale(applyBtn);
        applyBtn.setOnClickListener(v -> callbacks.onApplyCustomResolution(
            customWidthInput != null ? customWidthInput.getText().toString().trim() : "",
            customHeightInput != null ? customHeightInput.getText().toString().trim() : ""));
        customRow.addView(applyBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 36f)));

        customBox.addView(customRow, UiModels.bottomMarginLp(activity, 8f));

        customResolutionErrorView = new TextView(activity);
        customResolutionErrorView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        customBox.addView(customResolutionErrorView);

        final LinearLayout.LayoutParams cbLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        cbLp.topMargin = UiModels.dp(activity, 8f);
        customBox.setVisibility("custom".equals(preferredResolution) ? View.VISIBLE : View.GONE);
        customBoxView = customBox;
        resBody.addView(customBox, cbLp);

        resBody.setVisibility(resolutionExpanded ? View.VISIBLE : View.GONE);
        resBodyView = resBody;
        card.addView(resBody);

        card.addView(makeSettingsRowDivider(activity, palette));

        // 2. 帧率
        final LinearLayout fpsHeader = new LinearLayout(activity);
        fpsHeader.setOrientation(LinearLayout.HORIZONTAL);
        fpsHeader.setGravity(Gravity.CENTER_VERTICAL);
        fpsHeader.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final LinearLayout fpsLabels = new LinearLayout(activity);
        fpsLabels.setOrientation(LinearLayout.VERTICAL);
        final TextView fpsTitle = new TextView(activity);
        fpsTitle.setText("帧率");
        fpsTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        fpsTitle.setTypeface(Typeface.DEFAULT_BOLD);
        fpsTitle.setTextColor(palette.ink);
        fpsLabels.addView(fpsTitle, UiModels.bottomMarginLp(activity, 3f));

        settingsRefreshHintView = new TextView(activity);
        settingsRefreshHintView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        settingsRefreshHintView.setTextColor(palette.inkSecondary);
        fpsLabels.addView(settingsRefreshHintView);
        fpsHeader.addView(fpsLabels, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        fpsChevronView = UiModels.makeChevronView(activity, palette, refreshExpanded);
        fpsHeader.addView(fpsChevronView);
        fpsHeader.setOnClickListener(v -> callbacks.onToggleRefreshExpanded());
        card.addView(fpsHeader);

        final LinearLayout fpsBody = new LinearLayout(activity);
        fpsBody.setOrientation(LinearLayout.VERTICAL);
        fpsBody.setPadding(
            UiModels.dp(activity, 16f), 0,
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final int fpsCols = compact ? 3 : 4;
        for (int start = 0; start < UiModels.REFRESH_VALUES.length; start += fpsCols) {
            final LinearLayout row = new LinearLayout(activity);
            row.setOrientation(LinearLayout.HORIZONTAL);
            for (int col = 0; col < fpsCols; col++) {
                final int idx = start + col;
                if (idx < UiModels.REFRESH_VALUES.length) {
                    final int val = UiModels.REFRESH_VALUES[idx];
                    final LinearLayout chip = new LinearLayout(activity);
                    chip.setOrientation(LinearLayout.VERTICAL);
                    chip.setGravity(Gravity.CENTER_HORIZONTAL);
                    chip.setPadding(
                        UiModels.dp(activity, 8f), UiModels.dp(activity, 10f),
                        UiModels.dp(activity, 8f), UiModels.dp(activity, 10f));

                    final TextView titleTv = new TextView(activity);
                    titleTv.setText(UiModels.REFRESH_TITLES[idx]);
                    titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12f : 13f);
                    titleTv.setGravity(Gravity.CENTER_HORIZONTAL);
                    titleTv.setFontFeatureSettings("tnum");
                    titleTv.setMaxLines(1);
                    titleTv.setEllipsize(TextUtils.TruncateAt.END);
                    chip.addView(titleTv, UiModels.bottomMarginLp(activity, 2f));

                    final TextView subTv = new TextView(activity);
                    subTv.setText(UiModels.REFRESH_SUBTITLES[idx]);
                    subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 9.5f : 10.5f);
                    subTv.setGravity(Gravity.CENTER_HORIZONTAL);
                    subTv.setMaxLines(1);
                    subTv.setEllipsize(TextUtils.TruncateAt.END);
                    chip.addView(subTv, new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

                    UiModels.attachPressScale(chip);
                    chip.setOnClickListener(v -> callbacks.onSelectRefreshHz(val));
                    refreshOptionCards.add(chip);
                    refreshOptionTitles.add(titleTv);
                    refreshOptionSubtitles.add(subTv);

                    final LinearLayout.LayoutParams chipLp = new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                    if (col + 1 < fpsCols) {
                        chipLp.rightMargin = UiModels.dp(activity, 8f);
                    }
                    row.addView(chip, chipLp);
                } else {
                    final LinearLayout.LayoutParams spacerLp = new LinearLayout.LayoutParams(0, 1, 1f);
                    if (col + 1 < fpsCols) {
                        spacerLp.rightMargin = UiModels.dp(activity, 8f);
                    }
                    row.addView(new View(activity), spacerLp);
                }
            }
            fpsBody.addView(row, UiModels.bottomMarginLp(activity,
                start + fpsCols < UiModels.REFRESH_VALUES.length ? 8f : 0f));
        }
        fpsBody.setVisibility(refreshExpanded ? View.VISIBLE : View.GONE);
        fpsBodyView = fpsBody;
        card.addView(fpsBody);

        card.addView(makeSettingsRowDivider(activity, palette));

        // 3. 视频格式
        final LinearLayout codecSection = new LinearLayout(activity);
        codecSection.setOrientation(LinearLayout.VERTICAL);
        codecSection.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f));

        final TextView codecTitle = new TextView(activity);
        codecTitle.setText("视频格式");
        codecTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        codecTitle.setTypeface(Typeface.DEFAULT_BOLD);
        codecTitle.setTextColor(palette.ink);
        codecSection.addView(codecTitle, UiModels.bottomMarginLp(activity, 3f));

        settingsCodecHintView = new TextView(activity);
        settingsCodecHintView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        settingsCodecHintView.setTextColor(palette.inkSecondary);
        codecSection.addView(settingsCodecHintView, UiModels.bottomMarginLp(activity, 10f));

        final LinearLayout codecTrack = new LinearLayout(activity);
        codecTrack.setOrientation(LinearLayout.HORIZONTAL);
        codecTrack.setPadding(
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f),
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f));
        codecTrack.setBackground(StudioDrawables.pill(
            activity, palette.subtle, Color.TRANSPARENT, 0f));
        for (int index = 0; index < UiModels.CODEC_VALUES.length; index++) {
            final String val = UiModels.CODEC_VALUES[index];
            final TextView seg = new TextView(activity);
            seg.setText(UiModels.CODEC_TITLES[index]);
            seg.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12.5f : 13f);
            seg.setGravity(Gravity.CENTER);
            seg.setPadding(
                UiModels.dp(activity, 8f), UiModels.dp(activity, 7f),
                UiModels.dp(activity, 8f), UiModels.dp(activity, 7f));
            UiModels.attachPressScale(seg);
            seg.setOnClickListener(v -> callbacks.onSelectCodec(val));
            codecOptionTitles.add(seg);
            codecTrack.addView(seg, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        }
        codecSection.addView(codecTrack, new LinearLayout.LayoutParams(
            compact ? ViewGroup.LayoutParams.MATCH_PARENT : UiModels.dp(activity, 420f),
            ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(codecSection);

        card.addView(makeSettingsRowDivider(activity, palette));

        // 4. 画质模式（实时生效）
        final LinearLayout qualitySection = new LinearLayout(activity);
        qualitySection.setOrientation(LinearLayout.VERTICAL);
        qualitySection.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f));

        final TextView qualityTitle = new TextView(activity);
        qualityTitle.setText("画质模式");
        qualityTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        qualityTitle.setTypeface(Typeface.DEFAULT_BOLD);
        qualityTitle.setTextColor(palette.ink);
        qualitySection.addView(qualityTitle, UiModels.bottomMarginLp(activity, 3f));

        settingsQualityHintView = new TextView(activity);
        settingsQualityHintView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        settingsQualityHintView.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        settingsQualityHintView.setTextColor(palette.inkSecondary);
        qualitySection.addView(settingsQualityHintView, UiModels.bottomMarginLp(activity, 10f));

        final LinearLayout qualityTrack = new LinearLayout(activity);
        qualityTrack.setOrientation(LinearLayout.HORIZONTAL);
        qualityTrack.setPadding(
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f),
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f));
        qualityTrack.setBackground(StudioDrawables.pill(
            activity, palette.subtle, Color.TRANSPARENT, 0f));
        for (int index = 0; index < UiModels.STREAM_QUALITY_VALUES.length; index++) {
            final int val = UiModels.STREAM_QUALITY_VALUES[index];
            final TextView seg = new TextView(activity);
            seg.setText(UiModels.STREAM_QUALITY_TITLES[index]);
            seg.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12.5f : 13f);
            seg.setGravity(Gravity.CENTER);
            seg.setPadding(
                UiModels.dp(activity, 8f), UiModels.dp(activity, 7f),
                UiModels.dp(activity, 8f), UiModels.dp(activity, 7f));
            UiModels.attachPressScale(seg);
            seg.setOnClickListener(v -> callbacks.onSelectStreamQuality(val));
            qualityOptionTitles.add(seg);
            qualityTrack.addView(seg, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        }
        qualitySection.addView(qualityTrack, new LinearLayout.LayoutParams(
            compact ? ViewGroup.LayoutParams.MATCH_PARENT : UiModels.dp(activity, 420f),
            ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(qualitySection);

        card.addView(makeSettingsRowDivider(activity, palette));

        // 5. 最高码率上限（实时生效）
        final LinearLayout bitrateSection = new LinearLayout(activity);
        bitrateSection.setOrientation(LinearLayout.VERTICAL);
        bitrateSection.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f));

        final TextView bitrateTitle = new TextView(activity);
        bitrateTitle.setText("最高码率");
        bitrateTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        bitrateTitle.setTypeface(Typeface.DEFAULT_BOLD);
        bitrateTitle.setTextColor(palette.ink);
        bitrateSection.addView(bitrateTitle, UiModels.bottomMarginLp(activity, 3f));

        settingsBitrateHintView = new TextView(activity);
        settingsBitrateHintView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        settingsBitrateHintView.setTextColor(palette.inkSecondary);
        bitrateSection.addView(settingsBitrateHintView, UiModels.bottomMarginLp(activity, 10f));

        final LinearLayout bitrateGrid = new LinearLayout(activity);
        bitrateGrid.setOrientation(LinearLayout.VERTICAL);
        final int brCols = 3;
        for (int start = 0; start < UiModels.MAX_BITRATE_VALUES.length; start += brCols) {
            final LinearLayout row = new LinearLayout(activity);
            row.setOrientation(LinearLayout.HORIZONTAL);
            for (int col = 0; col < brCols; col++) {
                final int idx = start + col;
                if (idx < UiModels.MAX_BITRATE_VALUES.length) {
                    final int val = UiModels.MAX_BITRATE_VALUES[idx];
                    final LinearLayout chip = new LinearLayout(activity);
                    chip.setOrientation(LinearLayout.VERTICAL);
                    chip.setGravity(Gravity.CENTER_HORIZONTAL);
                    chip.setPadding(
                        UiModels.dp(activity, 6f), UiModels.dp(activity, 9f),
                        UiModels.dp(activity, 6f), UiModels.dp(activity, 9f));

                    final TextView titleTv = new TextView(activity);
                    titleTv.setText(UiModels.MAX_BITRATE_TITLES[idx]);
                    titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12f : 12.5f);
                    titleTv.setGravity(Gravity.CENTER_HORIZONTAL);
                    titleTv.setFontFeatureSettings("tnum");
                    titleTv.setMaxLines(1);
                    titleTv.setEllipsize(TextUtils.TruncateAt.END);
                    chip.addView(titleTv, UiModels.bottomMarginLp(activity, 2f));

                    final TextView subTv = new TextView(activity);
                    subTv.setText(UiModels.MAX_BITRATE_SUBTITLES[idx]);
                    subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 9.5f : 10.5f);
                    subTv.setGravity(Gravity.CENTER_HORIZONTAL);
                    subTv.setMaxLines(1);
                    subTv.setEllipsize(TextUtils.TruncateAt.END);
                    chip.addView(subTv, new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

                    UiModels.attachPressScale(chip);
                    chip.setOnClickListener(v -> callbacks.onSelectMaxBitrateMbps(val));
                    bitrateOptionCards.add(chip);
                    bitrateOptionTitles.add(titleTv);
                    bitrateOptionSubtitles.add(subTv);

                    final LinearLayout.LayoutParams chipLp = new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                    if (col + 1 < brCols) {
                        chipLp.rightMargin = UiModels.dp(activity, 8f);
                    }
                    row.addView(chip, chipLp);
                }
            }
            bitrateGrid.addView(row, UiModels.bottomMarginLp(activity,
                start + brCols < UiModels.MAX_BITRATE_VALUES.length ? 8f : 0f));
        }
        bitrateSection.addView(bitrateGrid, new LinearLayout.LayoutParams(
            compact ? ViewGroup.LayoutParams.MATCH_PARENT : UiModels.dp(activity, 460f),
            ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(bitrateSection);

        // 6. 色彩模式（实时生效，仅支持新协议主机可见）
        colorProfileDividerView = makeSettingsRowDivider(activity, palette);
        colorProfileDividerView.setVisibility(View.GONE);
        card.addView(colorProfileDividerView);

        final LinearLayout colorSection = new LinearLayout(activity);
        colorSection.setOrientation(LinearLayout.VERTICAL);
        colorSection.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f));
        colorSection.setVisibility(View.GONE);
        colorProfileSectionView = colorSection;

        final TextView colorTitle = new TextView(activity);
        colorTitle.setText("色彩模式");
        colorTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        colorTitle.setTypeface(Typeface.DEFAULT_BOLD);
        colorTitle.setTextColor(palette.ink);
        colorSection.addView(colorTitle, UiModels.bottomMarginLp(activity, 3f));

        settingsColorProfileHintView = new TextView(activity);
        settingsColorProfileHintView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        settingsColorProfileHintView.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        settingsColorProfileHintView.setTextColor(palette.inkSecondary);
        colorSection.addView(settingsColorProfileHintView, UiModels.bottomMarginLp(activity, 10f));

        final LinearLayout colorTrack = new LinearLayout(activity);
        colorTrack.setOrientation(LinearLayout.HORIZONTAL);
        colorTrack.setPadding(
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f),
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f));
        colorTrack.setBackground(StudioDrawables.pill(
            activity, palette.subtle, Color.TRANSPARENT, 0f));
        for (int index = 0; index < UiModels.COLOR_PROFILE_VALUES.length; index++) {
            final int val = UiModels.COLOR_PROFILE_VALUES[index];
            final TextView seg = new TextView(activity);
            seg.setText(UiModels.COLOR_PROFILE_TITLES[index]);
            seg.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12f : 13f);
            seg.setGravity(Gravity.CENTER);
            seg.setPadding(
                UiModels.dp(activity, 6f), UiModels.dp(activity, 7f),
                UiModels.dp(activity, 6f), UiModels.dp(activity, 7f));
            UiModels.attachPressScale(seg);
            seg.setOnClickListener(v -> callbacks.onSelectColorProfile(val));
            colorProfileOptionTitles.add(seg);
            colorTrack.addView(seg, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        }
        colorSection.addView(colorTrack, new LinearLayout.LayoutParams(
            compact ? ViewGroup.LayoutParams.MATCH_PARENT : UiModels.dp(activity, 420f),
            ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(colorSection);

        // 7. 10-bit / HDR 动态范围三档开关（默认关闭 8-bit，实时生效）
        dynamicRangeDividerView = makeSettingsRowDivider(activity, palette);
        card.addView(dynamicRangeDividerView);

        final LinearLayout drSection = new LinearLayout(activity);
        drSection.setOrientation(LinearLayout.VERTICAL);
        drSection.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f));
        dynamicRangeSectionView = drSection;

        final TextView drTitle = new TextView(activity);
        drTitle.setText("10-bit / HDR");
        drTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        drTitle.setTypeface(Typeface.DEFAULT_BOLD);
        drTitle.setTextColor(palette.ink);
        drSection.addView(drTitle, UiModels.bottomMarginLp(activity, 3f));

        settingsDynamicRangeHintView = new TextView(activity);
        settingsDynamicRangeHintView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        settingsDynamicRangeHintView.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        settingsDynamicRangeHintView.setTextColor(palette.inkSecondary);
        drSection.addView(settingsDynamicRangeHintView, UiModels.bottomMarginLp(activity, 10f));

        final LinearLayout drTrack = new LinearLayout(activity);
        drTrack.setOrientation(LinearLayout.HORIZONTAL);
        drTrack.setPadding(
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f),
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f));
        drTrack.setBackground(StudioDrawables.pill(
            activity, palette.subtle, Color.TRANSPARENT, 0f));
        for (int index = 0; index < UiModels.DYNAMIC_RANGE_VALUES.length; index++) {
            final int val = UiModels.DYNAMIC_RANGE_VALUES[index];
            final TextView seg = new TextView(activity);
            seg.setText(UiModels.DYNAMIC_RANGE_TITLES[index]);
            seg.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12f : 13f);
            seg.setGravity(Gravity.CENTER);
            seg.setPadding(
                UiModels.dp(activity, 6f), UiModels.dp(activity, 7f),
                UiModels.dp(activity, 6f), UiModels.dp(activity, 7f));
            UiModels.attachPressScale(seg);
            seg.setOnClickListener(v -> callbacks.onSelectDynamicRangeMode(val));
            dynamicRangeOptionTitles.add(seg);
            drTrack.addView(seg, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        }
        drSection.addView(drTrack, new LinearLayout.LayoutParams(
            compact ? ViewGroup.LayoutParams.MATCH_PARENT : UiModels.dp(activity, 420f),
            ViewGroup.LayoutParams.WRAP_CONTENT));

        settingsDynamicRangeNoticeView = new TextView(activity);
        settingsDynamicRangeNoticeView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        settingsDynamicRangeNoticeView.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        settingsDynamicRangeNoticeView.setTextColor(palette.inkMuted);
        final LinearLayout.LayoutParams noticeLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        noticeLp.topMargin = UiModels.dp(activity, 8f);
        drSection.addView(settingsDynamicRangeNoticeView, noticeLp);
        card.addView(drSection);

        return card;
    }

    private View buildDisplayCard(Activity activity,
                                  StudioDrawables.Palette palette,
                                  boolean compact,
                                  Callbacks callbacks) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        final LinearLayout safeSection = new LinearLayout(activity);
        safeSection.setOrientation(LinearLayout.VERTICAL);
        safeSection.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f));

        final TextView safeTitle = new TextView(activity);
        safeTitle.setText("画面安全区");
        safeTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        safeTitle.setTypeface(Typeface.DEFAULT_BOLD);
        safeTitle.setTextColor(palette.ink);
        safeSection.addView(safeTitle, UiModels.bottomMarginLp(activity, 3f));

        final TextView safeHint = new TextView(activity);
        safeHint.setText("避让屏幕四角大 R 角与前置摄像头挖孔；切换模式后重连 USB 可同步调整扩展屏比例");
        safeHint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        safeHint.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        safeHint.setTextColor(palette.inkSecondary);
        safeSection.addView(safeHint, UiModels.bottomMarginLp(activity, 10f));

        final LinearLayout safeTrack = new LinearLayout(activity);
        safeTrack.setOrientation(LinearLayout.HORIZONTAL);
        safeTrack.setPadding(
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f),
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f));
        safeTrack.setBackground(StudioDrawables.pill(
            activity, palette.subtle, Color.TRANSPARENT, 0f));
        for (int index = 0; index < UiModels.SAFE_AREA_VALUES.length; index++) {
            final String val = UiModels.SAFE_AREA_VALUES[index];
            final TextView seg = new TextView(activity);
            seg.setText(UiModels.SAFE_AREA_TITLES[index]);
            seg.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12f : 13f);
            seg.setGravity(Gravity.CENTER);
            seg.setPadding(
                UiModels.dp(activity, 6f), UiModels.dp(activity, 7f),
                UiModels.dp(activity, 6f), UiModels.dp(activity, 7f));
            UiModels.attachPressScale(seg);
            seg.setOnClickListener(v -> callbacks.onSelectSafeArea(val));
            safeAreaOptionTitles.add(seg);
            safeTrack.addView(seg, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        }
        safeSection.addView(safeTrack, new LinearLayout.LayoutParams(
            compact ? ViewGroup.LayoutParams.MATCH_PARENT : UiModels.dp(activity, 420f),
            ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(safeSection);

        card.addView(makeSettingsRowDivider(activity, palette));
        final LinearLayout oriSection = new LinearLayout(activity);
        oriSection.setOrientation(LinearLayout.VERTICAL);
        oriSection.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f));

        final TextView oriTitle = new TextView(activity);
        oriTitle.setText("副屏方向");
        oriTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        oriTitle.setTypeface(Typeface.DEFAULT_BOLD);
        oriTitle.setTextColor(palette.ink);
        oriSection.addView(oriTitle, UiModels.bottomMarginLp(activity, 3f));

        final TextView oriSub = new TextView(activity);
        oriSub.setText("设置扩展副屏默认方向；全屏画面中也可在悬浮栏一键翻转，自动旋转模式会随设备握持自动重连切换");
        oriSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        oriSub.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        oriSub.setTextColor(palette.inkSecondary);
        oriSection.addView(oriSub, UiModels.bottomMarginLp(activity, 10f));

        final LinearLayout oriTrack = new LinearLayout(activity);
        oriTrack.setOrientation(LinearLayout.HORIZONTAL);
        oriTrack.setPadding(
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f),
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f));
        oriTrack.setBackground(StudioDrawables.pill(
            activity, palette.subtle, Color.TRANSPARENT, 0f));
        for (int index = 0; index < UiModels.ORIENTATION_VALUES.length; index++) {
            final String val = UiModels.ORIENTATION_VALUES[index];
            final TextView seg = new TextView(activity);
            seg.setText(UiModels.ORIENTATION_TITLES[index]);
            seg.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12f : 13f);
            seg.setGravity(Gravity.CENTER);
            seg.setPadding(
                UiModels.dp(activity, 6f), UiModels.dp(activity, 7f),
                UiModels.dp(activity, 6f), UiModels.dp(activity, 7f));
            UiModels.attachPressScale(seg);
            seg.setOnClickListener(v -> callbacks.onSelectDisplayOrientation(val));
            orientationOptionTitles.add(seg);
            oriTrack.addView(seg, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        }
        oriSection.addView(oriTrack, new LinearLayout.LayoutParams(
            compact ? ViewGroup.LayoutParams.MATCH_PARENT : UiModels.dp(activity, 420f),
            ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(oriSection);

        return card;
    }

    private View buildInputCard(Activity activity,
                                StudioDrawables.Palette palette,
                                boolean compact,
                                boolean keyboardHaptics,
                                boolean clipboardSyncReceive,
                                float trackpadSpeed,
                                float trackpadScrollSpeed,
                                Callbacks callbacks) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        // 1. 键盘触感反馈
        final LinearLayout hapticsRow = new LinearLayout(activity);
        hapticsRow.setOrientation(LinearLayout.HORIZONTAL);
        hapticsRow.setGravity(Gravity.CENTER_VERTICAL);
        hapticsRow.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final LinearLayout hapticsLabels = new LinearLayout(activity);
        hapticsLabels.setOrientation(LinearLayout.VERTICAL);
        final TextView hapticsTitle = new TextView(activity);
        hapticsTitle.setText("键盘触感反馈");
        hapticsTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        hapticsTitle.setTypeface(Typeface.DEFAULT_BOLD);
        hapticsTitle.setTextColor(palette.ink);
        hapticsLabels.addView(hapticsTitle, UiModels.bottomMarginLp(activity, 3f));

        final TextView hapticsSub = new TextView(activity);
        hapticsSub.setText("在键盘与触控板模式下按下按键时触发轻度线性震动");
        hapticsSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        hapticsSub.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        hapticsSub.setTextColor(palette.inkSecondary);
        hapticsLabels.addView(hapticsSub);

        final LinearLayout.LayoutParams hLblLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        hLblLp.rightMargin = UiModels.dp(activity, 12f);
        hapticsRow.addView(hapticsLabels, hLblLp);

        final Switch hapticsSwitch = new Switch(activity);
        hapticsSwitch.setShowText(false);
        hapticsSwitch.setChecked(keyboardHaptics);
        styleSwitch(hapticsSwitch, palette, keyboardHaptics);
        hapticsSwitch.setOnCheckedChangeListener((btn, checked) -> {
            styleSwitch(hapticsSwitch, palette, checked);
            callbacks.onToggleKeyboardHaptics(checked);
        });
        hapticsRow.addView(hapticsSwitch);
        card.addView(hapticsRow);

        card.addView(makeSettingsRowDivider(activity, palette));

        // 2. 触控板指针速度
        final LinearLayout ptrSec = new LinearLayout(activity);
        ptrSec.setOrientation(LinearLayout.VERTICAL);
        ptrSec.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final LinearLayout ptrHdr = new LinearLayout(activity);
        ptrHdr.setOrientation(LinearLayout.HORIZONTAL);
        ptrHdr.setGravity(Gravity.CENTER_VERTICAL);
        final LinearLayout ptrLabels = new LinearLayout(activity);
        ptrLabels.setOrientation(LinearLayout.VERTICAL);
        final TextView ptrTitle = new TextView(activity);
        ptrTitle.setText("触控板指针速度");
        ptrTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        ptrTitle.setTypeface(Typeface.DEFAULT_BOLD);
        ptrTitle.setTextColor(palette.ink);
        ptrLabels.addView(ptrTitle, UiModels.bottomMarginLp(activity, 3f));
        final TextView ptrSub = new TextView(activity);
        ptrSub.setText("无级调节光标移动倍率，实时生效，同时作用于 macOS 与 Windows");
        ptrSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        ptrSub.setTextColor(palette.inkSecondary);
        ptrLabels.addView(ptrSub);
        ptrHdr.addView(ptrLabels, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        trackpadSpeedValueView = new TextView(activity);
        trackpadSpeedValueView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        trackpadSpeedValueView.setTypeface(Typeface.DEFAULT_BOLD);
        trackpadSpeedValueView.setTextColor(palette.accent);
        trackpadSpeedValueView.setFontFeatureSettings("tnum");
        ptrHdr.addView(trackpadSpeedValueView, UiModels.rightMarginLp(activity, 8f));

        trackpadSpeedResetView = makeDefaultResetChip(activity, palette,
            () -> callbacks.onSelectTrackpadSpeed(UiModels.DEFAULT_TRACKPAD_SPEED));
        ptrHdr.addView(trackpadSpeedResetView);
        ptrSec.addView(ptrHdr, UiModels.bottomMarginLp(activity, 8f));

        final LinearLayout ptrSliderRow = new LinearLayout(activity);
        ptrSliderRow.setOrientation(LinearLayout.HORIZONTAL);
        ptrSliderRow.setGravity(Gravity.CENTER_VERTICAL);
        ptrSliderRow.addView(makeSlowFastLabel(activity, palette, "慢"));
        trackpadSpeedSeekBar = new SeekBar(activity);
        trackpadSpeedSeekBar.setMax(Math.round(
            (UiModels.TRACKPAD_SPEED_MAX - UiModels.TRACKPAD_SPEED_MIN) / UiModels.TRACKPAD_SPEED_STEP));
        styleSeekBar(trackpadSpeedSeekBar, palette);
        trackpadSpeedSeekBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                if (fromUser) {
                    final float val = UiModels.TRACKPAD_SPEED_MIN + progress * UiModels.TRACKPAD_SPEED_STEP;
                    callbacks.onSelectTrackpadSpeed(val);
                }
            }
            @Override public void onStartTrackingTouch(SeekBar seekBar) {}
            @Override public void onStopTrackingTouch(SeekBar seekBar) {}
        });
        ptrSliderRow.addView(trackpadSpeedSeekBar, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        ptrSliderRow.addView(makeSlowFastLabel(activity, palette, "快"));
        ptrSec.addView(ptrSliderRow, new LinearLayout.LayoutParams(
            compact ? ViewGroup.LayoutParams.MATCH_PARENT : UiModels.dp(activity, 460f),
            ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(ptrSec);

        card.addView(makeSettingsRowDivider(activity, palette));

        // 3. 触控板滚动速度
        final LinearLayout scrSec = new LinearLayout(activity);
        scrSec.setOrientation(LinearLayout.VERTICAL);
        scrSec.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f));

        final LinearLayout scrHdr = new LinearLayout(activity);
        scrHdr.setOrientation(LinearLayout.HORIZONTAL);
        scrHdr.setGravity(Gravity.CENTER_VERTICAL);
        final LinearLayout scrLabels = new LinearLayout(activity);
        scrLabels.setOrientation(LinearLayout.VERTICAL);
        final TextView scrTitle = new TextView(activity);
        scrTitle.setText("触控板滚动速度");
        scrTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        scrTitle.setTypeface(Typeface.DEFAULT_BOLD);
        scrTitle.setTextColor(palette.ink);
        scrLabels.addView(scrTitle, UiModels.bottomMarginLp(activity, 3f));
        final TextView scrSub = new TextView(activity);
        scrSub.setText("无级调节双指滚轮与惯性滚动倍率，实时生效");
        scrSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        scrSub.setTextColor(palette.inkSecondary);
        scrLabels.addView(scrSub);
        scrHdr.addView(scrLabels, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        trackpadScrollValueView = new TextView(activity);
        trackpadScrollValueView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        trackpadScrollValueView.setTypeface(Typeface.DEFAULT_BOLD);
        trackpadScrollValueView.setTextColor(palette.accent);
        trackpadScrollValueView.setFontFeatureSettings("tnum");
        scrHdr.addView(trackpadScrollValueView, UiModels.rightMarginLp(activity, 8f));

        trackpadScrollResetView = makeDefaultResetChip(activity, palette,
            () -> callbacks.onSelectTrackpadScrollSpeed(UiModels.DEFAULT_TRACKPAD_SCROLL_SPEED));
        scrHdr.addView(trackpadScrollResetView);
        scrSec.addView(scrHdr, UiModels.bottomMarginLp(activity, 8f));

        final LinearLayout scrSliderRow = new LinearLayout(activity);
        scrSliderRow.setOrientation(LinearLayout.HORIZONTAL);
        scrSliderRow.setGravity(Gravity.CENTER_VERTICAL);
        scrSliderRow.addView(makeSlowFastLabel(activity, palette, "慢"));
        trackpadScrollSeekBar = new SeekBar(activity);
        trackpadScrollSeekBar.setMax(Math.round(
            (UiModels.TRACKPAD_SCROLL_SPEED_MAX - UiModels.TRACKPAD_SCROLL_SPEED_MIN)
                / UiModels.TRACKPAD_SCROLL_SPEED_STEP));
        styleSeekBar(trackpadScrollSeekBar, palette);
        trackpadScrollSeekBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                if (fromUser) {
                    final float val = UiModels.TRACKPAD_SCROLL_SPEED_MIN
                        + progress * UiModels.TRACKPAD_SCROLL_SPEED_STEP;
                    callbacks.onSelectTrackpadScrollSpeed(val);
                }
            }
            @Override public void onStartTrackingTouch(SeekBar seekBar) {}
            @Override public void onStopTrackingTouch(SeekBar seekBar) {}
        });
        scrSliderRow.addView(trackpadScrollSeekBar, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        scrSliderRow.addView(makeSlowFastLabel(activity, palette, "快"));
        scrSec.addView(scrSliderRow, new LinearLayout.LayoutParams(
            compact ? ViewGroup.LayoutParams.MATCH_PARENT : UiModels.dp(activity, 460f),
            ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(scrSec);

        updateTrackpadSpeedUi(trackpadSpeed, trackpadScrollSpeed);

        // 4. 跨端剪贴板同步分组（单独卡片）
        lastPalette = palette;
        final LinearLayout wrapper = new LinearLayout(activity);
        wrapper.setOrientation(LinearLayout.VERTICAL);
        wrapper.addView(card, UiModels.bottomMarginLp(activity, 12f));

        final TextView clipSectionLabel = new TextView(activity);
        clipSectionLabel.setText("跨端剪贴板");
        clipSectionLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        clipSectionLabel.setTypeface(Typeface.DEFAULT_BOLD);
        clipSectionLabel.setTextColor(palette.inkMuted);
        clipSectionLabel.setPadding(
            UiModels.dp(activity, 6f), UiModels.dp(activity, 2f), 0, UiModels.dp(activity, 6f));
        wrapper.addView(clipSectionLabel);

        final LinearLayout clipCard = new LinearLayout(activity);
        clipCard.setOrientation(LinearLayout.VERTICAL);
        clipCard.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        final LinearLayout clipRow = new LinearLayout(activity);
        clipRow.setOrientation(LinearLayout.HORIZONTAL);
        clipRow.setGravity(Gravity.CENTER_VERTICAL);
        clipRow.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final LinearLayout clipLabels = new LinearLayout(activity);
        clipLabels.setOrientation(LinearLayout.VERTICAL);
        final TextView clipTitle = new TextView(activity);
        clipTitle.setText("接收电脑剪贴板（纯 USB）");
        clipTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        clipTitle.setTypeface(Typeface.DEFAULT_BOLD);
        clipTitle.setTextColor(palette.ink);
        clipLabels.addView(clipTitle, UiModels.bottomMarginLp(activity, 3f));

        final TextView clipSub = new TextView(activity);
        clipSub.setText("仅同步 UTF-8 纯文本，上限 64 KB，纯 USB 有线直传不新增权限");
        clipSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        clipSub.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        clipSub.setTextColor(palette.inkSecondary);
        clipLabels.addView(clipSub);

        final LinearLayout.LayoutParams clipLblLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        clipLblLp.rightMargin = UiModels.dp(activity, 12f);
        clipRow.addView(clipLabels, clipLblLp);

        final Switch clipSwitch = new Switch(activity);
        clipSwitch.setShowText(false);
        clipSwitch.setChecked(clipboardSyncReceive);
        styleSwitch(clipSwitch, palette, clipboardSyncReceive);
        clipSwitch.setOnCheckedChangeListener((btn, checked) -> {
            styleSwitch(clipSwitch, palette, checked);
            callbacks.onToggleClipboardSyncReceive(checked);
        });
        clipRow.addView(clipSwitch);
        clipCard.addView(clipRow);
        wrapper.addView(clipCard, UiModels.bottomMarginLp(activity, 12f));

        // 5. 数位笔与手写笔分组（单独卡片）
        final TextView penSectionLabel = new TextView(activity);
        penSectionLabel.setText("数位笔与手写笔");
        penSectionLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        penSectionLabel.setTypeface(Typeface.DEFAULT_BOLD);
        penSectionLabel.setTextColor(palette.inkMuted);
        penSectionLabel.setPadding(
            UiModels.dp(activity, 6f), UiModels.dp(activity, 2f), 0, UiModels.dp(activity, 6f));
        wrapper.addView(penSectionLabel);

        final LinearLayout stylusCard = new LinearLayout(activity);
        stylusCard.setOrientation(LinearLayout.VERTICAL);
        stylusCard.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        final LinearLayout curveRow = new LinearLayout(activity);
        curveRow.setOrientation(LinearLayout.HORIZONTAL);
        curveRow.setGravity(Gravity.CENTER_VERTICAL);
        curveRow.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final LinearLayout curveLabels = new LinearLayout(activity);
        curveLabels.setOrientation(LinearLayout.VERTICAL);
        final TextView curveTitle = new TextView(activity);
        curveTitle.setText("压感曲线");
        curveTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        curveTitle.setTypeface(Typeface.DEFAULT_BOLD);
        curveTitle.setTextColor(palette.ink);
        curveLabels.addView(curveTitle, UiModels.bottomMarginLp(activity, 3f));

        pressureCurveSummaryView = new TextView(activity);
        pressureCurveSummaryView.setText(PressureCurve.formatSummary(pressureCurveConfig));
        pressureCurveSummaryView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        pressureCurveSummaryView.setFontFeatureSettings("\"tnum\" 1");
        pressureCurveSummaryView.setTextColor(palette.inkSecondary);
        pressureCurveSummaryView.setMaxLines(2);
        curveLabels.addView(pressureCurveSummaryView);

        final LinearLayout.LayoutParams cLblLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        cLblLp.rightMargin = UiModels.dp(activity, 10f);
        curveRow.addView(curveLabels, cLblLp);

        pressureCurveModeBadgeView = new TextView(activity);
        pressureCurveModeBadgeView.setText(PressureCurve.modeLabel(pressureCurveConfig.mode));
        pressureCurveModeBadgeView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        pressureCurveModeBadgeView.setTypeface(Typeface.DEFAULT_BOLD);
        pressureCurveModeBadgeView.setTextColor(palette.accent);
        pressureCurveModeBadgeView.setPadding(
            UiModels.dp(activity, 9f), UiModels.dp(activity, 4f),
            UiModels.dp(activity, 9f), UiModels.dp(activity, 4f));
        pressureCurveModeBadgeView.setBackground(StudioDrawables.pill(
            activity, palette.accentSoft, palette.accentBorder, 0.8f));
        curveRow.addView(pressureCurveModeBadgeView, UiModels.rightMarginLp(activity, 8f));

        final TextView tryLabel = new TextView(activity);
        tryLabel.setText("试笔");
        tryLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        tryLabel.setTextColor(palette.inkSecondary);
        curveRow.addView(tryLabel, UiModels.rightMarginLp(activity, 6f));

        curveRow.addView(UiModels.makeChevronView(activity, palette, false));
        UiModels.attachPressScale(curveRow);
        curveRow.setOnClickListener(v -> callbacks.onOpenPressureCurve());

        stylusCard.addView(curveRow, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        stylusCard.addView(makeSettingsRowDivider(activity, palette));

        // 4b. 画布双指手势主开关
        final LinearLayout gestureRow = new LinearLayout(activity);
        gestureRow.setOrientation(LinearLayout.HORIZONTAL);
        gestureRow.setGravity(Gravity.CENTER_VERTICAL);
        gestureRow.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final LinearLayout gestureLabels = new LinearLayout(activity);
        gestureLabels.setOrientation(LinearLayout.VERTICAL);
        final TextView gestureTitle = new TextView(activity);
        gestureTitle.setText("画布双指手势");
        gestureTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        gestureTitle.setTypeface(Typeface.DEFAULT_BOLD);
        gestureTitle.setTextColor(palette.ink);
        gestureLabels.addView(gestureTitle, UiModels.bottomMarginLp(activity, 3f));

        final TextView gestureSub = new TextView(activity);
        gestureSub.setText("纯数位板与数位屏直画时支持双指缩放/平移、双指轻点撤销与三指轻点重做；落笔期间自动屏蔽误触");
        gestureSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        gestureSub.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        gestureSub.setTextColor(palette.inkSecondary);
        gestureLabels.addView(gestureSub);

        final LinearLayout.LayoutParams gLblLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        gLblLp.rightMargin = UiModels.dp(activity, 12f);
        gestureRow.addView(gestureLabels, gLblLp);

        canvasGesturesSwitch = new Switch(activity);
        canvasGesturesSwitch.setShowText(false);
        canvasGesturesSwitch.setChecked(canvasGesturesEnabled);
        styleSwitch(canvasGesturesSwitch, palette, canvasGesturesEnabled);
        canvasGesturesSwitch.setOnCheckedChangeListener((btn, checked) -> {
            if (syncingCanvasGestureSwitch) {
                return;
            }
            styleSwitch(canvasGesturesSwitch, palette, checked);
            canvasGesturesEnabled = checked;
            callbacks.onToggleCanvasGesturesEnabled(checked);
            syncCanvasGestureUi();
        });
        gestureRow.addView(canvasGesturesSwitch);
        stylusCard.addView(gestureRow, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        stylusCard.addView(makeSettingsRowDivider(activity, palette));

        // 4b-2. 仅笔防误触模式开关（与全屏 HUD 双向同步持久化）
        final LinearLayout penOnlyRow = new LinearLayout(activity);
        penOnlyRow.setOrientation(LinearLayout.HORIZONTAL);
        penOnlyRow.setGravity(Gravity.CENTER_VERTICAL);
        penOnlyRow.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final LinearLayout penOnlyLabels = new LinearLayout(activity);
        penOnlyLabels.setOrientation(LinearLayout.VERTICAL);
        final TextView penOnlyTitle = new TextView(activity);
        penOnlyTitle.setText("仅笔防误触");
        penOnlyTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        penOnlyTitle.setTypeface(Typeface.DEFAULT_BOLD);
        penOnlyTitle.setTextColor(palette.ink);
        penOnlyLabels.addView(penOnlyTitle, UiModels.bottomMarginLp(activity, 3f));

        final TextView penOnlySub = new TextView(activity);
        penOnlySub.setText("扩展屏/镜像屏内彻底屏蔽单指触控，仅响应手写笔直画、双指画布手势与双/三指撤销重做；可在全屏 HUD 一键开关");
        penOnlySub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        penOnlySub.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        penOnlySub.setTextColor(palette.inkSecondary);
        penOnlyLabels.addView(penOnlySub);

        final LinearLayout.LayoutParams poLblLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        poLblLp.rightMargin = UiModels.dp(activity, 12f);
        penOnlyRow.addView(penOnlyLabels, poLblLp);

        penOnlySwitch = new Switch(activity);
        penOnlySwitch.setShowText(false);
        penOnlySwitch.setChecked(penOnlyMode);
        styleSwitch(penOnlySwitch, palette, penOnlyMode);
        penOnlySwitch.setOnCheckedChangeListener((btn, checked) -> {
            if (syncingPenOnlySwitch) {
                return;
            }
            styleSwitch(penOnlySwitch, palette, checked);
            penOnlyMode = checked;
            callbacks.onTogglePenOnlyMode(checked);
            syncCanvasGestureUi();
        });
        penOnlyRow.addView(penOnlySwitch);
        stylusCard.addView(penOnlyRow, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // 4c. 扩展/镜像屏手势激活方式（仅在主开关开启时展开）
        final LinearLayout actBox = new LinearLayout(activity);
        actBox.setOrientation(LinearLayout.VERTICAL);
        canvasGestureActivationContainer = actBox;
        actBox.addView(makeSettingsRowDivider(activity, palette));

        final LinearLayout actInner = new LinearLayout(activity);
        actInner.setOrientation(LinearLayout.VERTICAL);
        actInner.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f));

        final TextView actTitle = new TextView(activity);
        actTitle.setText("扩展/镜像屏手势激活方式");
        actTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        actTitle.setTypeface(Typeface.DEFAULT_BOLD);
        actTitle.setTextColor(palette.ink);
        actInner.addView(actTitle, UiModels.bottomMarginLp(activity, 3f));

        canvasGestureActivationHintView = new TextView(activity);
        canvasGestureActivationHintView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        canvasGestureActivationHintView.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        canvasGestureActivationHintView.setTextColor(palette.inkSecondary);
        actInner.addView(canvasGestureActivationHintView, UiModels.bottomMarginLp(activity, 10f));

        final LinearLayout actSeg = new LinearLayout(activity);
        actSeg.setOrientation(LinearLayout.HORIZONTAL);
        actSeg.setPadding(
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f),
            UiModels.dp(activity, 3f), UiModels.dp(activity, 3f));
        actSeg.setBackground(StudioDrawables.pill(activity, palette.subtle, Color.TRANSPARENT, 0f));

        activationWindowBtn = new TextView(activity);
        activationWindowBtn.setText("用笔后 10 秒");
        activationWindowBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12.5f : 13f);
        activationWindowBtn.setGravity(Gravity.CENTER);
        activationWindowBtn.setPadding(0, UiModels.dp(activity, 7f), 0, UiModels.dp(activity, 7f));
        UiModels.attachPressScale(activationWindowBtn);
        activationWindowBtn.setOnClickListener(v -> {
            canvasGestureActivation = CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW;
            callbacks.onSelectCanvasGestureActivation(CanvasGestureRecognizer.ACTIVATION_STYLUS_WINDOW);
            syncCanvasGestureUi();
        });
        actSeg.addView(activationWindowBtn, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        activationAlwaysBtn = new TextView(activity);
        activationAlwaysBtn.setText("始终启用");
        activationAlwaysBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12.5f : 13f);
        activationAlwaysBtn.setGravity(Gravity.CENTER);
        activationAlwaysBtn.setPadding(0, UiModels.dp(activity, 7f), 0, UiModels.dp(activity, 7f));
        UiModels.attachPressScale(activationAlwaysBtn);
        activationAlwaysBtn.setOnClickListener(v -> {
            canvasGestureActivation = CanvasGestureRecognizer.ACTIVATION_ALWAYS;
            callbacks.onSelectCanvasGestureActivation(CanvasGestureRecognizer.ACTIVATION_ALWAYS);
            syncCanvasGestureUi();
        });
        actSeg.addView(activationAlwaysBtn, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        actInner.addView(actSeg, new LinearLayout.LayoutParams(
            compact ? ViewGroup.LayoutParams.MATCH_PARENT : UiModels.dp(activity, 420f),
            ViewGroup.LayoutParams.WRAP_CONTENT));
        actBox.addView(actInner, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        stylusCard.addView(actBox, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        actBox.setVisibility(canvasGesturesEnabled ? View.VISIBLE : View.GONE);
        syncCanvasGestureUi();

        wrapper.addView(stylusCard, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        return wrapper;
    }

    private TextView makeDefaultResetChip(Activity activity, StudioDrawables.Palette palette,
                                          Runnable onTap) {
        final TextView chip = new TextView(activity);
        chip.setText("默认");
        chip.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        chip.setTextColor(palette.inkSecondary);
        chip.setGravity(Gravity.CENTER);
        chip.setPadding(UiModels.dp(activity, 8f), 0, UiModels.dp(activity, 8f), 0);
        chip.setBackground(StudioDrawables.pill(activity, palette.subtle, Color.TRANSPARENT, 0f));
        chip.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 24f)));
        UiModels.attachPressScale(chip);
        chip.setOnClickListener(v -> onTap.run());
        return chip;
    }

    private TextView makeSlowFastLabel(Activity activity, StudioDrawables.Palette palette, String text) {
        final TextView tv = new TextView(activity);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        tv.setTextColor(palette.inkMuted);
        tv.setPadding(UiModels.dp(activity, 4f), 0, UiModels.dp(activity, 4f), 0);
        return tv;
    }

    private static void styleSeekBar(SeekBar sb, StudioDrawables.Palette palette) {
        sb.setProgressTintList(ColorStateList.valueOf(palette.accent));
        sb.setThumbTintList(ColorStateList.valueOf(palette.accent));
        sb.setProgressBackgroundTintList(ColorStateList.valueOf(palette.hairline));
    }

    private View buildPerfCard(Activity activity,
                               StudioDrawables.Palette palette,
                               boolean compact,
                               boolean showFps,
                               boolean usbAutoLaunch,
                               Callbacks callbacks) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        final LinearLayout hudRow = new LinearLayout(activity);
        hudRow.setOrientation(LinearLayout.HORIZONTAL);
        hudRow.setGravity(Gravity.CENTER_VERTICAL);
        hudRow.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final LinearLayout hudLabels = new LinearLayout(activity);
        hudLabels.setOrientation(LinearLayout.VERTICAL);
        final TextView hudTitle = new TextView(activity);
        hudTitle.setText("性能参数浮窗");
        hudTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        hudTitle.setTypeface(Typeface.DEFAULT_BOLD);
        hudTitle.setTextColor(palette.ink);
        hudLabels.addView(hudTitle, UiModels.bottomMarginLp(activity, 3f));

        final TextView hudSub = new TextView(activity);
        hudSub.setText("全屏投屏时在右上角显示帧率、码率、链路延迟、解码耗时、丢帧与电量");
        hudSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        hudSub.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        hudSub.setTextColor(palette.inkSecondary);
        hudLabels.addView(hudSub);

        final LinearLayout.LayoutParams hudLblLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        hudLblLp.rightMargin = UiModels.dp(activity, 12f);
        hudRow.addView(hudLabels, hudLblLp);

        final Switch fpsSwitch = new Switch(activity);
        fpsSwitch.setShowText(false);
        fpsSwitch.setChecked(showFps);
        styleSwitch(fpsSwitch, palette, showFps);
        fpsSwitch.setOnCheckedChangeListener((btn, checked) -> {
            styleSwitch(fpsSwitch, palette, checked);
            callbacks.onToggleShowFps(checked);
        });
        hudRow.addView(fpsSwitch);
        card.addView(hudRow);

        card.addView(makeSettingsRowDivider(activity, palette));

        final LinearLayout autoLaunchRow = new LinearLayout(activity);
        autoLaunchRow.setOrientation(LinearLayout.HORIZONTAL);
        autoLaunchRow.setGravity(Gravity.CENTER_VERTICAL);
        autoLaunchRow.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final LinearLayout autoLaunchLabels = new LinearLayout(activity);
        autoLaunchLabels.setOrientation(LinearLayout.VERTICAL);
        final TextView autoLaunchTitle = new TextView(activity);
        autoLaunchTitle.setText("USB 连接时自动唤起应用");
        autoLaunchTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        autoLaunchTitle.setTypeface(Typeface.DEFAULT_BOLD);
        autoLaunchTitle.setTextColor(palette.ink);
        autoLaunchLabels.addView(autoLaunchTitle, UiModels.bottomMarginLp(activity, 3f));

        final TextView autoLaunchSub = new TextView(activity);
        autoLaunchSub.setText("插入电脑数据线时自动弹出本应用；关闭后仅充电或传文件不会被抢占，手动打开应用仍可正常连接");
        autoLaunchSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        autoLaunchSub.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        autoLaunchSub.setTextColor(palette.inkSecondary);
        autoLaunchLabels.addView(autoLaunchSub);

        final LinearLayout.LayoutParams alLblLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        alLblLp.rightMargin = UiModels.dp(activity, 12f);
        autoLaunchRow.addView(autoLaunchLabels, alLblLp);

        final Switch autoLaunchSwitch = new Switch(activity);
        autoLaunchSwitch.setShowText(false);
        autoLaunchSwitch.setChecked(usbAutoLaunch);
        styleSwitch(autoLaunchSwitch, palette, usbAutoLaunch);
        autoLaunchSwitch.setOnCheckedChangeListener((btn, checked) -> {
            styleSwitch(autoLaunchSwitch, palette, checked);
            callbacks.onToggleUsbAutoLaunch(checked);
        });
        autoLaunchRow.addView(autoLaunchSwitch);
        card.addView(autoLaunchRow);

        card.addView(makeSettingsRowDivider(activity, palette));

        final LinearLayout defaultModeSection = new LinearLayout(activity);
        defaultModeSection.setOrientation(LinearLayout.VERTICAL);
        defaultModeSection.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 16f));

        final TextView defaultModeTitle = new TextView(activity);
        defaultModeTitle.setText("连接后默认进入模式");
        defaultModeTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        defaultModeTitle.setTypeface(Typeface.DEFAULT_BOLD);
        defaultModeTitle.setTextColor(palette.ink);
        defaultModeSection.addView(defaultModeTitle, UiModels.bottomMarginLp(activity, 3f));

        settingsDefaultConnectModeHintView = new TextView(activity);
        settingsDefaultConnectModeHintView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        settingsDefaultConnectModeHintView.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
        settingsDefaultConnectModeHintView.setTextColor(palette.inkSecondary);
        defaultModeSection.addView(settingsDefaultConnectModeHintView, UiModels.bottomMarginLp(activity, 10f));

        defaultConnectModeOptionCards.clear();
        defaultConnectModeOptionTitles.clear();
        lastSelectedDefaultConnectModeCard = null;
        final LinearLayout defaultModeGrid = new LinearLayout(activity);
        defaultModeGrid.setOrientation(LinearLayout.VERTICAL);
        final List<DefaultConnectModePolicy.Option> modeOpts = DefaultConnectModePolicy.options();
        final int modeCols = compact ? 2 : 3;
        for (int start = 0; start < modeOpts.size(); start += modeCols) {
            final LinearLayout row = new LinearLayout(activity);
            row.setOrientation(LinearLayout.HORIZONTAL);
            for (int col = 0; col < modeCols; col++) {
                final int idx = start + col;
                if (idx < modeOpts.size()) {
                    final DefaultConnectModePolicy.Option opt = modeOpts.get(idx);
                    final LinearLayout chip = new LinearLayout(activity);
                    chip.setOrientation(LinearLayout.VERTICAL);
                    chip.setGravity(Gravity.CENTER);
                    chip.setMinimumHeight(UiModels.dp(activity, 40f));
                    chip.setPadding(
                        UiModels.dp(activity, 8f), UiModels.dp(activity, 9f),
                        UiModels.dp(activity, 8f), UiModels.dp(activity, 9f));

                    final TextView titleTv = new TextView(activity);
                    titleTv.setText(opt.title);
                    titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12.5f : 13f);
                    titleTv.setGravity(Gravity.CENTER);
                    titleTv.setMaxLines(2);
                    chip.addView(titleTv, new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

                    UiModels.attachPressScale(chip);
                    chip.setOnClickListener(v -> callbacks.onSelectDefaultConnectMode(opt.value));
                    defaultConnectModeOptionCards.add(chip);
                    defaultConnectModeOptionTitles.add(titleTv);

                    final LinearLayout.LayoutParams chipLp = new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
                    if (col + 1 < modeCols) {
                        chipLp.rightMargin = UiModels.dp(activity, 8f);
                    }
                    row.addView(chip, chipLp);
                } else {
                    final LinearLayout.LayoutParams spacerLp = new LinearLayout.LayoutParams(0, 1, 1f);
                    if (col + 1 < modeCols) {
                        spacerLp.rightMargin = UiModels.dp(activity, 8f);
                    }
                    row.addView(new View(activity), spacerLp);
                }
            }
            defaultModeGrid.addView(row, UiModels.bottomMarginLp(activity,
                start + modeCols < modeOpts.size() ? 8f : 0f));
        }
        defaultModeSection.addView(defaultModeGrid, new LinearLayout.LayoutParams(
            compact ? ViewGroup.LayoutParams.MATCH_PARENT : UiModels.dp(activity, 480f),
            ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(defaultModeSection);

        card.addView(makeSettingsRowDivider(activity, palette));

        final LinearLayout diagRow = new LinearLayout(activity);
        diagRow.setOrientation(LinearLayout.HORIZONTAL);
        diagRow.setGravity(Gravity.CENTER_VERTICAL);
        diagRow.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final LinearLayout diagLabels = new LinearLayout(activity);
        diagLabels.setOrientation(LinearLayout.VERTICAL);
        final TextView diagTitle = new TextView(activity);
        diagTitle.setText("连接与解码诊断");
        diagTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        diagTitle.setTypeface(Typeface.DEFAULT_BOLD);
        diagTitle.setTextColor(palette.ink);
        diagLabels.addView(diagTitle, UiModels.bottomMarginLp(activity, 3f));

        final TextView diagSub = new TextView(activity);
        diagSub.setText("检视 USB 状态、协商参数、码率、RTT 与解码抖动统计");
        diagSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        diagSub.setTextColor(palette.inkSecondary);
        diagLabels.addView(diagSub);
        diagRow.addView(diagLabels, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        diagRow.addView(UiModels.makeChevronView(activity, palette, false));
        diagRow.setOnClickListener(v -> callbacks.onOpenDiagnostics());
        card.addView(diagRow);

        card.addView(makeSettingsRowDivider(activity, palette));

        final LinearLayout reconnRow = new LinearLayout(activity);
        reconnRow.setOrientation(LinearLayout.HORIZONTAL);
        reconnRow.setGravity(Gravity.CENTER_VERTICAL);
        reconnRow.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

        final LinearLayout reconnLabels = new LinearLayout(activity);
        reconnLabels.setOrientation(LinearLayout.VERTICAL);
        final TextView reconnTitle = new TextView(activity);
        reconnTitle.setText("重新握手 USB 连接");
        reconnTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        reconnTitle.setTypeface(Typeface.DEFAULT_BOLD);
        reconnTitle.setTextColor(palette.ink);
        reconnLabels.addView(reconnTitle, UiModels.bottomMarginLp(activity, 3f));

        final TextView reconnSub = new TextView(activity);
        reconnSub.setText("无需拔插数据线，主动重新建立当前 USB 会话");
        reconnSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        reconnSub.setTextColor(palette.inkSecondary);
        reconnLabels.addView(reconnSub);
        reconnRow.addView(reconnLabels, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView reconnTag = new TextView(activity);
        reconnTag.setText("重连");
        reconnTag.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        reconnTag.setTypeface(Typeface.DEFAULT_BOLD);
        reconnTag.setTextColor(palette.accent);
        reconnRow.addView(reconnTag, UiModels.rightMarginLp(activity, 6f));
        reconnRow.addView(UiModels.makeChevronView(activity, palette, false));
        reconnRow.setOnClickListener(v -> callbacks.onReconnect());
        card.addView(reconnRow);

        return card;
    }

    private View makeSettingsReconnectBanner(Activity activity, StudioDrawables.Palette palette, Runnable onReconnect) {
        final LinearLayout banner = new LinearLayout(activity);
        banner.setOrientation(LinearLayout.HORIZONTAL);
        banner.setGravity(Gravity.CENTER_VERTICAL);
        banner.setPadding(
            UiModels.dp(activity, 14f), UiModels.dp(activity, 10f),
            UiModels.dp(activity, 14f), UiModels.dp(activity, 10f));
        banner.setBackground(StudioDrawables.card(
            activity, palette.accentSoft, Color.TRANSPARENT, 16f, 0f));

        final TextView msg = new TextView(activity);
        msg.setText("部分设置已更新，重新连接 USB 会话后生效");
        msg.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        msg.setTextColor(palette.accent);
        final LinearLayout.LayoutParams msgLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        msgLp.rightMargin = UiModels.dp(activity, 12f);
        banner.addView(msg, msgLp);

        final TextView reconnBtn = new TextView(activity);
        reconnBtn.setText("立即重连");
        reconnBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        reconnBtn.setTypeface(Typeface.DEFAULT_BOLD);
        reconnBtn.setTextColor(palette.accentFg);
        reconnBtn.setGravity(Gravity.CENTER);
        reconnBtn.setPadding(UiModels.dp(activity, 14f), 0, UiModels.dp(activity, 14f), 0);
        reconnBtn.setBackground(StudioDrawables.pill(
            activity, palette.accent, Color.TRANSPARENT, 0f));
        UiModels.attachPressScale(reconnBtn);
        reconnBtn.setOnClickListener(v -> onReconnect.run());
        banner.addView(reconnBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 30f)));
        return banner;
    }

    private View makeSettingsRowDivider(Activity activity, StudioDrawables.Palette palette) {
        final View divider = new View(activity);
        divider.setBackgroundColor(palette.softHairline);
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, Math.max(1, UiModels.dp(activity, 0.8f)));
        lp.leftMargin = UiModels.dp(activity, 16f);
        lp.rightMargin = UiModels.dp(activity, 16f);
        divider.setLayoutParams(lp);
        return divider;
    }

    private static void styleSwitch(Switch sw, StudioDrawables.Palette palette, boolean checked) {
        sw.setThumbTintList(ColorStateList.valueOf(Color.WHITE));
        sw.setTrackTintList(ColorStateList.valueOf(
            checked ? palette.accent : palette.hairline));
    }
}
