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
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

/**
 * Builds and updates the Settings page: left-right split layout on tablets
 * (landscape & portrait) and vertical accordion layout on phones.
 */
final class SettingsSection {
    interface Callbacks {
        void onSelectCategory(UiModels.SettingsCategory category);
        void onToggleMobileCategory(String categoryName);
        void onToggleResolutionExpanded();
        void onToggleRefreshExpanded();
        void onToggleShowFps(boolean enabled);
        void onSelectSafeArea(String mode);
        void onSelectDisplayOrientation(String mode);
        void onSelectCodec(String codec);
        void onSelectResolution(String key);
        void onApplyCustomResolution(String rawWidth, String rawHeight);
        void onSelectRefreshHz(int encodedHz);
        void onReconnect();
        void onOpenDiagnostics();
    }

    private TextView settingsCodecHintView;
    private TextView settingsResolutionHintView;
    private EditText customWidthInput;
    private EditText customHeightInput;
    private TextView customResolutionErrorView;
    private TextView settingsRefreshHintView;

    private final List<TextView> safeAreaOptionTitles = new ArrayList<>();
    private final List<TextView> orientationOptionTitles = new ArrayList<>();
    private final List<TextView> codecOptionTitles = new ArrayList<>();
    private final List<LinearLayout> resolutionOptionCards = new ArrayList<>();
    private final List<TextView> resolutionOptionTitles = new ArrayList<>();
    private final List<TextView> resolutionOptionSubtitles = new ArrayList<>();
    private final List<LinearLayout> refreshOptionCards = new ArrayList<>();
    private final List<TextView> refreshOptionTitles = new ArrayList<>();
    private final List<TextView> refreshOptionSubtitles = new ArrayList<>();

    private String lastSelectedSafeAreaCard;
    private String lastSelectedOrientationCard;
    private String lastSelectedCodecCard;
    private String lastSelectedResolutionCard;
    private String lastSelectedRefreshCard;

    void clear() {
        settingsCodecHintView = null;
        settingsResolutionHintView = null;
        customWidthInput = null;
        customHeightInput = null;
        customResolutionErrorView = null;
        settingsRefreshHintView = null;
        safeAreaOptionTitles.clear();
        orientationOptionTitles.clear();
        codecOptionTitles.clear();
        resolutionOptionCards.clear();
        resolutionOptionTitles.clear();
        resolutionOptionSubtitles.clear();
        refreshOptionCards.clear();
        refreshOptionTitles.clear();
        refreshOptionSubtitles.clear();
        lastSelectedSafeAreaCard = null;
        lastSelectedOrientationCard = null;
        lastSelectedCodecCard = null;
        lastSelectedResolutionCard = null;
        lastSelectedRefreshCard = null;
    }

    void syncCustomInputs(int width, int height) {
        if (customWidthInput != null) {
            customWidthInput.setText(String.valueOf(width));
        }
        if (customHeightInput != null) {
            customHeightInput.setText(String.valueOf(height));
        }
    }

    void buildSplit(Activity activity,
                    StudioDrawables.Palette palette,
                    LinearLayout splitContainer,
                    UiModels.SettingsCategory settingsCategory,
                    boolean isPhone,
                    boolean showFps,
                    String preferredResolution,
                    int customWidth,
                    int customHeight,
                    boolean resolutionExpanded,
                    boolean refreshExpanded,
                    boolean pendingReconnect,
                    Callbacks callbacks) {
        clear();
        final LinearLayout splitRow = new LinearLayout(activity);
        splitRow.setOrientation(LinearLayout.HORIZONTAL);
        splitRow.setPadding(
            UiModels.dp(activity, 24f), UiModels.dp(activity, 18f),
            UiModels.dp(activity, 24f), 0);

        // Left category sidebar (tablet landscape & portrait)
        final ScrollView sidebarScroll = new ScrollView(activity);
        sidebarScroll.setVerticalScrollBarEnabled(false);
        final LinearLayout sidebarCol = new LinearLayout(activity);
        sidebarCol.setOrientation(LinearLayout.VERTICAL);
        sidebarCol.setPadding(0, 0, 0, UiModels.dp(activity, 20f));

        final LinearLayout titleBlock = new LinearLayout(activity);
        titleBlock.setOrientation(LinearLayout.VERTICAL);
        titleBlock.setPadding(
            UiModels.dp(activity, 8f), 0,
            UiModels.dp(activity, 8f), UiModels.dp(activity, 12f));
        final TextView titleTv = new TextView(activity);
        titleTv.setText("设置");
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setLetterSpacing(-0.02f);
        titleTv.setTextColor(palette.ink);
        titleBlock.addView(titleTv, UiModels.bottomMarginLp(activity, 2f));
        final TextView subTv = new TextView(activity);
        subTv.setText("自定义串流体验");
        subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        subTv.setTextColor(palette.inkSecondary);
        titleBlock.addView(subTv);
        sidebarCol.addView(titleBlock);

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

        // Right detail panel (independently scrollable)
        final ScrollView detailScroll = new ScrollView(activity);
        detailScroll.setVerticalScrollBarEnabled(true);
        final LinearLayout detailCol = new LinearLayout(activity);
        detailCol.setOrientation(LinearLayout.VERTICAL);
        detailCol.setPadding(0, 0, 0, UiModels.dp(activity, 24f));

        if (pendingReconnect) {
            detailCol.addView(makeSettingsReconnectBanner(activity, palette, callbacks::onReconnect),
                UiModels.bottomMarginLp(activity, 12f));
        }
        detailCol.addView(buildCategoryCard(
            activity, palette, settingsCategory, false, isPhone, showFps,
            preferredResolution, customWidth, customHeight,
            resolutionExpanded, refreshExpanded, callbacks));
        detailScroll.addView(detailCol, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        splitRow.addView(detailScroll, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));

        splitContainer.addView(splitRow, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        UiModels.clampMaxWidth(activity, splitRow, 1120);
    }

    void buildCompact(Activity activity,
                      StudioDrawables.Palette palette,
                      LinearLayout contentContainer,
                      String mobileExpandedCategory,
                      boolean isPhone,
                      boolean showFps,
                      String preferredResolution,
                      int customWidth,
                      int customHeight,
                      boolean resolutionExpanded,
                      boolean refreshExpanded,
                      boolean pendingReconnect,
                      Callbacks callbacks) {
        clear();
        final LinearLayout col = new LinearLayout(activity);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(
            UiModels.dp(activity, 16f), UiModels.dp(activity, 14f),
            UiModels.dp(activity, 16f), UiModels.dp(activity, 24f));

        final TextView titleTv = new TextView(activity);
        titleTv.setText("设置");
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setLetterSpacing(-0.02f);
        titleTv.setTextColor(palette.ink);
        col.addView(titleTv, UiModels.bottomMarginLp(activity, 2f));

        final TextView subTv = new TextView(activity);
        subTv.setText("自定义串流体验");
        subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        subTv.setTextColor(palette.inkSecondary);
        col.addView(subTv, UiModels.bottomMarginLp(activity, 12f));

        if (pendingReconnect) {
            col.addView(makeSettingsReconnectBanner(activity, palette, callbacks::onReconnect),
                UiModels.bottomMarginLp(activity, 12f));
        }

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

            headerRow.addView(UiModels.makeChevronView(activity, palette, expanded));
            UiModels.attachPressScale(headerRow);
            headerRow.setOnClickListener(v -> callbacks.onToggleMobileCategory(cat.name()));
            col.addView(headerRow, UiModels.bottomMarginLp(activity, expanded ? 8f : 10f));

            if (expanded) {
                col.addView(buildCategoryCard(
                    activity, palette, cat, true, isPhone, showFps,
                    preferredResolution, customWidth, customHeight,
                    resolutionExpanded, refreshExpanded, callbacks),
                    UiModels.bottomMarginLp(activity, 12f));
            }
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
                          String preferredResolution,
                          int customWidth,
                          int customHeight,
                          String customResolutionError,
                          int preferredRefreshHz) {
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
    }

    private View buildCategoryCard(Activity activity,
                                   StudioDrawables.Palette palette,
                                   UiModels.SettingsCategory category,
                                   boolean compact,
                                   boolean isPhone,
                                   boolean showFps,
                                   String preferredResolution,
                                   int customWidth,
                                   int customHeight,
                                   boolean resolutionExpanded,
                                   boolean refreshExpanded,
                                   Callbacks callbacks) {
        if (category == UiModels.SettingsCategory.VIDEO) {
            return buildVideoCard(activity, palette, compact, preferredResolution,
                customWidth, customHeight, resolutionExpanded, refreshExpanded, callbacks);
        }
        if (category == UiModels.SettingsCategory.DISPLAY) {
            return buildDisplayCard(activity, palette, compact, isPhone, callbacks);
        }
        return buildPerfCard(activity, palette, showFps, callbacks);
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

        // 1. 分辨率（默认折叠，点击行内展开）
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
        resHeader.addView(UiModels.makeChevronView(activity, palette, resolutionExpanded));
        resHeader.setOnClickListener(v -> callbacks.onToggleResolutionExpanded());
        card.addView(resHeader);

        if (resolutionExpanded) {
            final LinearLayout resBody = new LinearLayout(activity);
            resBody.setOrientation(LinearLayout.VERTICAL);
            resBody.setPadding(
                UiModels.dp(activity, 16f), 0,
                UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

            final int[][] resolutionRows = { { 0, 1, 2, 3 }, { 4, 5, 6, 7 } };
            for (int rowIdx = 0; rowIdx < resolutionRows.length; rowIdx++) {
                final int[] indices = resolutionRows[rowIdx];
                final LinearLayout row = new LinearLayout(activity);
                row.setOrientation(LinearLayout.HORIZONTAL);
                for (int col = 0; col < indices.length; col++) {
                    final int idx = indices[col];
                    final String val = UiModels.RESOLUTION_VALUES[idx];
                    final LinearLayout chip = new LinearLayout(activity);
                    chip.setOrientation(LinearLayout.VERTICAL);
                    chip.setGravity(Gravity.CENTER_HORIZONTAL);
                    chip.setPadding(
                        UiModels.dp(activity, compact ? 4f : 8f), UiModels.dp(activity, 8f),
                        UiModels.dp(activity, compact ? 4f : 8f), UiModels.dp(activity, 8f));

                    final TextView titleTv = new TextView(activity);
                    titleTv.setText(UiModels.RESOLUTION_TITLES[idx]);
                    titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 11.5f : 12.5f);
                    titleTv.setGravity(Gravity.CENTER_HORIZONTAL);
                    chip.addView(titleTv, UiModels.bottomMarginLp(activity, 2f));

                    final TextView subTv = new TextView(activity);
                    subTv.setText(UiModels.RESOLUTION_SUBTITLES[idx]);
                    subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 9.5f : 10.5f);
                    subTv.setGravity(Gravity.CENTER_HORIZONTAL);
                    chip.addView(subTv, new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

                    UiModels.attachPressScale(chip);
                    chip.setOnClickListener(v -> callbacks.onSelectResolution(val));
                    resolutionOptionCards.add(chip);
                    resolutionOptionTitles.add(titleTv);
                    resolutionOptionSubtitles.add(subTv);

                    final LinearLayout.LayoutParams chipLp = new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                    if (col + 1 < indices.length) {
                        chipLp.rightMargin = UiModels.dp(activity, compact ? 6f : 8f);
                    }
                    row.addView(chip, chipLp);
                }
                resBody.addView(row, UiModels.bottomMarginLp(activity,
                    (rowIdx + 1 < resolutionRows.length || "custom".equals(preferredResolution)) ? 8f : 0f));
            }

            if ("custom".equals(preferredResolution)) {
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
                resBody.addView(customBox);
            }
            card.addView(resBody);
        }

        card.addView(makeSettingsRowDivider(activity, palette));

        // 2. 帧率（默认折叠，点击行内展开）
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
        fpsHeader.addView(UiModels.makeChevronView(activity, palette, refreshExpanded));
        fpsHeader.setOnClickListener(v -> callbacks.onToggleRefreshExpanded());
        card.addView(fpsHeader);

        if (refreshExpanded) {
            final LinearLayout fpsBody = new LinearLayout(activity);
            fpsBody.setOrientation(LinearLayout.VERTICAL);
            fpsBody.setPadding(
                UiModels.dp(activity, 16f), 0,
                UiModels.dp(activity, 16f), UiModels.dp(activity, 14f));

            final int[][] refreshRows = { { 0, 1, 2, 3 }, { 4, 5, 6 } };
            for (int rowIdx = 0; rowIdx < refreshRows.length; rowIdx++) {
                final int[] indices = refreshRows[rowIdx];
                final LinearLayout row = new LinearLayout(activity);
                row.setOrientation(LinearLayout.HORIZONTAL);
                for (int col = 0; col < indices.length; col++) {
                    final int idx = indices[col];
                    final int val = UiModels.REFRESH_VALUES[idx];
                    final LinearLayout chip = new LinearLayout(activity);
                    chip.setOrientation(LinearLayout.VERTICAL);
                    chip.setGravity(Gravity.CENTER_HORIZONTAL);
                    chip.setPadding(
                        UiModels.dp(activity, compact ? 4f : 8f), UiModels.dp(activity, 8f),
                        UiModels.dp(activity, compact ? 4f : 8f), UiModels.dp(activity, 8f));

                    final TextView titleTv = new TextView(activity);
                    titleTv.setText(UiModels.REFRESH_TITLES[idx]);
                    titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 12f : 13f);
                    titleTv.setGravity(Gravity.CENTER_HORIZONTAL);
                    chip.addView(titleTv, UiModels.bottomMarginLp(activity, 2f));

                    final TextView subTv = new TextView(activity);
                    subTv.setText(UiModels.REFRESH_SUBTITLES[idx]);
                    subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, compact ? 9.5f : 10.5f);
                    subTv.setGravity(Gravity.CENTER_HORIZONTAL);
                    chip.addView(subTv, new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

                    UiModels.attachPressScale(chip);
                    chip.setOnClickListener(v -> callbacks.onSelectRefreshHz(val));
                    refreshOptionCards.add(chip);
                    refreshOptionTitles.add(titleTv);
                    refreshOptionSubtitles.add(subTv);

                    final LinearLayout.LayoutParams chipLp = new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                    if (col + 1 < indices.length) {
                        chipLp.rightMargin = UiModels.dp(activity, compact ? 6f : 8f);
                    }
                    row.addView(chip, chipLp);
                }
                fpsBody.addView(row, UiModels.bottomMarginLp(activity,
                    rowIdx + 1 < refreshRows.length ? 8f : 0f));
            }
            card.addView(fpsBody);
        }

        card.addView(makeSettingsRowDivider(activity, palette));

        // 3. 视频格式（Moonlight 风格分段胶囊条）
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
            compact ? ViewGroup.LayoutParams.MATCH_PARENT : UiModels.dp(activity, 380f),
            ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(codecSection);

        return card;
    }

    private View buildDisplayCard(Activity activity,
                                  StudioDrawables.Palette palette,
                                  boolean compact,
                                  boolean isPhone,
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
            compact ? ViewGroup.LayoutParams.MATCH_PARENT : UiModels.dp(activity, 380f),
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
            compact ? ViewGroup.LayoutParams.MATCH_PARENT : UiModels.dp(activity, 380f),
            ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(oriSection);

        return card;
    }

    private View buildPerfCard(Activity activity,
                               StudioDrawables.Palette palette,
                               boolean showFps,
                               Callbacks callbacks) {
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 18f, 0.8f));

        // 1. 性能参数浮窗开关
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

        // 2. 连接与解码诊断入口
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

        // 3. 重新握手 USB 连接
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
