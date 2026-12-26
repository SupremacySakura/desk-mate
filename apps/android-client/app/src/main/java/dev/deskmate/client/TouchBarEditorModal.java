package dev.deskmate.client;

import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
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
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

/**
 * In-page themed modal editor for Touch Bar scenes, app/category auto-switch bindings,
 * and 4-8 slots with 4 safe action types. Aligned 1:1 with VibeCodingEditorModal.
 */
final class TouchBarEditorModal extends FrameLayout {
    interface Callbacks {
        void onChangeConfig(TouchBarCustomScenes.TouchBarConfig next);
        void onClose();
    }

    private static final String[] ACTION_IDS = {
        TouchBarCustomScenes.ACTION_SHORTCUT,
        TouchBarCustomScenes.ACTION_SYSTEM,
        TouchBarCustomScenes.ACTION_TEXT_SNIPPET,
        TouchBarCustomScenes.ACTION_MODIFIER_HOLD
    };
    private static final String[] ACTION_LABELS = {
        "快捷键", "系统动作", "常用文本", "修饰键"
    };
    private static final String[] ACCENT_LABELS = {
        "中性", "钴蓝", "琥珀", "翠绿", "紫罗兰", "珊瑚红"
    };

    private final boolean isPhone;
    private final Callbacks callbacks;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private StudioDrawables.Palette palette;

    private TouchBarCustomScenes.TouchBarConfig config = TouchBarCustomScenes.createDefaultConfig();
    private List<TouchBarCustomScenes.RecentAppRecord> recentApps = new ArrayList<>();
    private boolean isMac = true;
    private String foregroundAppId = "";
    private String foregroundAppName = "";
    private int foregroundAppCategory;

    private String selectedSceneId = TouchBarCustomScenes.SCENE_ID_GENERAL;
    private int selectedSlotIndex;
    private int activeTab; // 0 = scene/binding, 1 = slots/actions

    private boolean renamingScene;
    private String sceneNameDraft = "";
    private boolean confirmDeleteScene;
    private boolean confirmResetMenu;

    private String slotLabelDraft = "";
    private boolean slotLabelDirty;
    private boolean suppressLabelWatcher;
    private String snippetDraft = "";
    private boolean snippetDirty;
    private boolean suppressSnippetWatcher;

    private final LinearLayout card;
    private final TextView hostBadgeView;
    private final TextView tabSceneBtn;
    private final TextView tabSlotBtn;
    private final LinearLayout tabBar;
    private final ScrollView bodyScroll;
    private final LinearLayout body;

    private EditText sceneRenameEdit;
    private EditText slotLabelEdit;
    private EditText snippetEdit;
    private TextView snippetByteCounter;

    private final Runnable debouncedSlotLabelCommit = () -> {
        if (!slotLabelDirty) return;
        final String trimmed = slotLabelDraft != null ? slotLabelDraft.trim() : "";
        if (trimmed.isEmpty()) return;
        slotLabelDirty = false;
        final String norm = TouchBarCustomScenes.normalizeLabel(trimmed);
        final TouchBarCustomScenes.TouchBarSlot cur = activeSlot();
        if (cur != null && !norm.equals(cur.label)) {
            mutateSelectedSlot(s -> s.label = norm, false);
        }
    };

    private final Runnable debouncedSnippetCommit = () -> {
        if (!snippetDirty) return;
        snippetDirty = false;
        final String safe = TouchBarCustomScenes.truncateUtf8Bytes(
            snippetDraft != null ? snippetDraft : "",
            TouchBarCustomScenes.MAX_TEXT_SNIPPET_UTF8_BYTES);
        final TouchBarCustomScenes.TouchBarSlot cur = activeSlot();
        if (cur != null && !safe.equals(cur.textSnippet)) {
            mutateSelectedSlot(s -> s.textSnippet = safe, false);
        }
    };

    TouchBarEditorModal(Context context, boolean isPhone, Callbacks callbacks) {
        super(context);
        this.isPhone = isPhone;
        this.callbacks = callbacks;
        this.palette = StudioDrawables.palette(context);

        setLayoutParams(new LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        setBackgroundColor(0x88000000);
        setClickable(true);
        setFocusable(true);
        setOnClickListener(v -> closeModal());

        card = new BoundedCardLayout(context);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setClickable(true);
        card.setPadding(dp(16f), dp(14f), dp(16f), dp(14f));
        card.setBackground(StudioDrawables.card(
            context, palette.cardSolid, palette.hairline, 20f, 1f));

        // Header (matches VibeCodingEditorModal)
        final LinearLayout header = new LinearLayout(context);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);

        final TextView titleView = new TextView(context);
        titleView.setText("Touch Bar 设置");
        titleView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.5f);
        titleView.setTypeface(Typeface.DEFAULT_BOLD);
        titleView.setTextColor(palette.ink);
        header.addView(titleView, UiModels.rightMarginLp(context, 8f));

        hostBadgeView = new TextView(context);
        hostBadgeView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        hostBadgeView.setTypeface(Typeface.DEFAULT_BOLD);
        hostBadgeView.setTextColor(palette.accent);
        hostBadgeView.setPadding(dp(8f), dp(3f), dp(8f), dp(3f));
        hostBadgeView.setBackground(StudioDrawables.card(
            context, palette.accentSoft, Color.TRANSPARENT, 6f, 0f));
        hostBadgeView.setVisibility(isPhone ? GONE : VISIBLE);
        header.addView(hostBadgeView);

        header.addView(new View(context), new LinearLayout.LayoutParams(0, 1, 1f));

        final ImageButton closeBtn = makeIconBtn(context, R.drawable.ic_quiet_close, "关闭设置");
        closeBtn.setOnClickListener(v -> closeModal());
        header.addView(closeBtn, new LinearLayout.LayoutParams(dp(30f), dp(30f)));
        card.addView(header, UiModels.bottomMarginLp(context, 10f));

        // Segmented tab bar (matches VibeCodingEditorModal)
        tabBar = new LinearLayout(context);
        tabBar.setOrientation(LinearLayout.HORIZONTAL);
        tabBar.setPadding(dp(3f), dp(3f), dp(3f), dp(3f));
        tabBar.setBackground(StudioDrawables.card(
            context, palette.subtle, palette.softHairline, 10f, 0.7f));
        tabSceneBtn = makeTabButton(context, "场景与绑定", 0);
        tabSlotBtn = makeTabButton(context, "槽位与动作", 1);
        final LinearLayout.LayoutParams t1Lp = new LinearLayout.LayoutParams(0, dp(32f), 1f);
        t1Lp.rightMargin = dp(4f);
        tabBar.addView(tabSceneBtn, t1Lp);
        tabBar.addView(tabSlotBtn, new LinearLayout.LayoutParams(0, dp(32f), 1f));
        card.addView(tabBar, UiModels.bottomMarginLp(context, 10f));

        // Single calm scrollable body
        bodyScroll = new ScrollView(context);
        bodyScroll.setVerticalScrollBarEnabled(false);
        body = new LinearLayout(context);
        body.setOrientation(LinearLayout.VERTICAL);
        bodyScroll.addView(body, new LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(bodyScroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        final LayoutParams cardLp = new LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER);
        addView(card, cardLp);
    }

    private final class BoundedCardLayout extends LinearLayout {
        BoundedCardLayout(Context context) {
            super(context);
        }

        @Override
        protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
            final int parentW = MeasureSpec.getSize(widthMeasureSpec);
            final int parentH = MeasureSpec.getSize(heightMeasureSpec);
            final int hMargin = dp(isPhone ? 12f : 24f);
            final int vMargin = dp(isPhone ? 18f : 20f);
            final int maxW = dp(isPhone ? 360f : 620f);
            final int targetW = parentW > 0
                ? Math.min(Math.max(dp(280f), parentW - hMargin * 2), maxW)
                : maxW;
            final int targetH = parentH > 0
                ? Math.min(Math.round(parentH * (isPhone ? 0.86f : 0.84f)), parentH - vMargin * 2)
                : dp(540f);
            super.onMeasure(
                MeasureSpec.makeMeasureSpec(targetW, MeasureSpec.EXACTLY),
                MeasureSpec.makeMeasureSpec(targetH, MeasureSpec.EXACTLY));
        }
    }

    void updatePalette(StudioDrawables.Palette newPalette) {
        this.palette = newPalette;
        refreshCardChrome();
        if (getVisibility() == VISIBLE) {
            rebuild(false);
        }
    }

    private void refreshCardChrome() {
        final Context ctx = getContext();
        card.setBackground(StudioDrawables.card(ctx, palette.cardSolid, palette.hairline, 20f, 1f));
        hostBadgeView.setTextColor(palette.accent);
        hostBadgeView.setBackground(StudioDrawables.card(
            ctx, palette.accentSoft, Color.TRANSPARENT, 6f, 0f));
        tabBar.setBackground(StudioDrawables.card(
            ctx, palette.subtle, palette.softHairline, 10f, 0.7f));
    }

    private TextView makeTabButton(Context ctx, String label, int idx) {
        final TextView tv = new TextView(ctx);
        tv.setText(label);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        tv.setGravity(Gravity.CENTER);
        UiModels.attachPressScale(tv);
        tv.setOnClickListener(v -> {
            if (activeTab != idx) {
                flushPendingDrafts();
                activeTab = idx;
                rebuild(true);
            }
        });
        return tv;
    }

    private void refreshTabStyles() {
        final TouchBarCustomScenes.TouchBarScene scene = activeScene();
        tabSceneBtn.setText("场景与绑定");
        tabSlotBtn.setText("槽位与动作 (" + scene.slots.size() + ")");
        styleTabButton(tabSceneBtn, activeTab == 0);
        styleTabButton(tabSlotBtn, activeTab == 1);
    }

    private void styleTabButton(TextView tv, boolean active) {
        tv.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        tv.setTextColor(active ? palette.accentFg : palette.inkSecondary);
        tv.setBackground(active
            ? StudioDrawables.card(getContext(), palette.accent, Color.TRANSPARENT, 8f, 0f)
            : null);
    }

    void open(TouchBarCustomScenes.TouchBarConfig cfg,
              List<TouchBarCustomScenes.RecentAppRecord> recents,
              boolean isMacHost,
              String activeSceneId,
              String fgAppId,
              String fgAppName,
              int fgAppCategory) {
        clearTimers();
        this.palette = StudioDrawables.palette(getContext());
        this.config = cfg != null ? cfg.copy() : TouchBarCustomScenes.createDefaultConfig();
        this.recentApps = recents != null ? new ArrayList<>(recents) : new ArrayList<>();
        this.isMac = isMacHost;
        this.foregroundAppId = fgAppId != null ? fgAppId.trim() : "";
        this.foregroundAppName = (fgAppName != null && !fgAppName.trim().isEmpty())
            ? fgAppName.trim() : this.foregroundAppId;
        this.foregroundAppCategory = TouchBarCustomScenes.clampCategory(fgAppCategory);

        if (activeSceneId != null
                && TouchBarCustomScenes.findSceneById(this.config.scenes, activeSceneId) != null) {
            this.selectedSceneId = activeSceneId;
        } else {
            this.selectedSceneId = this.config.scenes.get(0).id;
        }
        this.selectedSlotIndex = 0;
        this.activeTab = isPhone ? 1 : 0;
        this.renamingScene = false;
        this.confirmDeleteScene = false;
        this.confirmResetMenu = false;
        syncDraftsFromSelectedSlot();

        hostBadgeView.setText(isMac ? "macOS (⌘)" : "Windows (Ctrl)");
        refreshCardChrome();
        setVisibility(VISIBLE);
        rebuild(true);
        UiModels.animatePanelEnter(card, 12f, true);
    }

    void closeModal() {
        flushPendingDrafts();
        clearTimers();
        hideSoftKeyboard();
        setVisibility(GONE);
        if (callbacks != null) {
            callbacks.onClose();
        }
    }

    void dispose() {
        clearTimers();
    }

    private void clearTimers() {
        handler.removeCallbacks(debouncedSlotLabelCommit);
        handler.removeCallbacks(debouncedSnippetCommit);
    }

    private void hideSoftKeyboard() {
        final InputMethodManager imm =
            (InputMethodManager) getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm != null && getWindowToken() != null) {
            imm.hideSoftInputFromWindow(getWindowToken(), 0);
        }
    }

    private TouchBarCustomScenes.TouchBarScene activeScene() {
        final TouchBarCustomScenes.TouchBarScene found =
            TouchBarCustomScenes.findSceneById(config.scenes, selectedSceneId);
        if (found != null) return found;
        selectedSceneId = config.scenes.get(0).id;
        return config.scenes.get(0);
    }

    private TouchBarCustomScenes.TouchBarSlot activeSlot() {
        final TouchBarCustomScenes.TouchBarScene scene = activeScene();
        if (scene.slots.isEmpty()) return null;
        if (selectedSlotIndex < 0 || selectedSlotIndex >= scene.slots.size()) {
            selectedSlotIndex = 0;
        }
        return scene.slots.get(selectedSlotIndex);
    }

    private void syncDraftsFromSelectedSlot() {
        final TouchBarCustomScenes.TouchBarSlot slot = activeSlot();
        slotLabelDraft = slot != null ? slot.label : "";
        slotLabelDirty = false;
        snippetDraft = slot != null ? slot.textSnippet : "";
        snippetDirty = false;
    }

    private void flushPendingDrafts() {
        handler.removeCallbacks(debouncedSlotLabelCommit);
        handler.removeCallbacks(debouncedSnippetCommit);
        boolean changed = false;
        final TouchBarCustomScenes.TouchBarConfig next = config.copy();
        final TouchBarCustomScenes.TouchBarScene scene =
            TouchBarCustomScenes.findSceneById(next.scenes, selectedSceneId);
        if (scene != null && selectedSlotIndex >= 0 && selectedSlotIndex < scene.slots.size()) {
            final TouchBarCustomScenes.TouchBarSlot slot = scene.slots.get(selectedSlotIndex);
            if (slotLabelDirty) {
                slotLabelDirty = false;
                final String norm = TouchBarCustomScenes.normalizeLabel(slotLabelDraft);
                slotLabelDraft = norm;
                if (!norm.equals(slot.label)) {
                    slot.label = norm;
                    changed = true;
                }
            }
            if (snippetDirty) {
                snippetDirty = false;
                final String safe = TouchBarCustomScenes.truncateUtf8Bytes(
                    snippetDraft, TouchBarCustomScenes.MAX_TEXT_SNIPPET_UTF8_BYTES);
                snippetDraft = safe;
                if (!safe.equals(slot.textSnippet)) {
                    slot.textSnippet = safe;
                    changed = true;
                }
            }
        }
        if (changed) {
            config = next;
            if (callbacks != null) {
                callbacks.onChangeConfig(next);
            }
        }
    }

    private interface SlotMutator {
        void mutate(TouchBarCustomScenes.TouchBarSlot slot);
    }

    private void mutateSelectedSlot(SlotMutator mutator, boolean rebuildUi) {
        final TouchBarCustomScenes.TouchBarConfig next = config.copy();
        final TouchBarCustomScenes.TouchBarScene scene =
            TouchBarCustomScenes.findSceneById(next.scenes, selectedSceneId);
        if (scene == null || selectedSlotIndex < 0 || selectedSlotIndex >= scene.slots.size()) return;
        mutator.mutate(scene.slots.get(selectedSlotIndex));
        config = next;
        if (callbacks != null) {
            callbacks.onChangeConfig(next);
        }
        if (rebuildUi) {
            rebuild(false);
        }
    }

    private void commitConfig(TouchBarCustomScenes.TouchBarConfig next, boolean resetScroll) {
        config = next;
        if (TouchBarCustomScenes.findSceneById(config.scenes, selectedSceneId) == null) {
            selectedSceneId = config.scenes.get(0).id;
            selectedSlotIndex = 0;
        } else {
            final TouchBarCustomScenes.TouchBarScene s = activeScene();
            if (selectedSlotIndex >= s.slots.size()) {
                selectedSlotIndex = Math.max(0, s.slots.size() - 1);
            }
        }
        syncDraftsFromSelectedSlot();
        if (callbacks != null) {
            callbacks.onChangeConfig(next);
        }
        rebuild(resetScroll);
    }

    private void rebuild(boolean resetScroll) {
        final int prevY = (!resetScroll && bodyScroll != null) ? bodyScroll.getScrollY() : 0;
        refreshTabStyles();
        body.removeAllViews();
        sceneRenameEdit = null;
        slotLabelEdit = null;
        snippetEdit = null;
        snippetByteCounter = null;

        final Context ctx = getContext();
        if (activeTab == 0) {
            buildSceneSettingsTab(ctx);
        } else {
            buildSlotSettingsTab(ctx);
        }

        if (resetScroll) {
            bodyScroll.post(() -> bodyScroll.scrollTo(0, 0));
        } else if (prevY > 0) {
            bodyScroll.post(() -> bodyScroll.scrollTo(0, prevY));
        }
    }

    // =========================================================================
    // Tab 0: Scene List, Behavior Toggles & App/Category Auto-Switch Bindings
    // =========================================================================

    private void buildSceneSettingsTab(Context ctx) {
        final TouchBarCustomScenes.TouchBarScene current = activeScene();

        // 1. Behavior toggles card
        final LinearLayout toggleCard = makeSectionCard(ctx);
        final boolean isPinned = current.id.equals(config.pinnedSceneId);
        addToggleRow(ctx, toggleCard, "钉选此场景",
            "开启后暂停前台应用自动切换，锁定当前场景",
            isPinned, () -> {
                flushPendingDrafts();
                final TouchBarCustomScenes.TouchBarConfig next = config.copy();
                next.pinnedSceneId = isPinned ? "" : current.id;
                commitConfig(next, false);
            });
        toggleCard.addView(UiModels.makeHairlineDivider(ctx, palette.softHairline, 0.7f));
        addToggleRow(ctx, toggleCard, "参与前台应用自动匹配",
            "切到已绑定应用或对应分类时自动激活此场景",
            current.autoSwitchEnabled, () -> {
                flushPendingDrafts();
                final TouchBarCustomScenes.TouchBarConfig next = config.copy();
                final TouchBarCustomScenes.TouchBarScene s =
                    TouchBarCustomScenes.findSceneById(next.scenes, current.id);
                if (s != null) s.autoSwitchEnabled = !s.autoSwitchEnabled;
                commitConfig(next, false);
            });
        toggleCard.addView(UiModels.makeHairlineDivider(ctx, palette.softHairline, 0.7f));
        addToggleRow(ctx, toggleCard, "专属绑定应用优先于歌词胶囊",
            "命中精准应用绑定时优先显示自定义按键",
            config.preferAppSceneOverLyrics, () -> {
                flushPendingDrafts();
                final TouchBarCustomScenes.TouchBarConfig next = config.copy();
                next.preferAppSceneOverLyrics = !next.preferAppSceneOverLyrics;
                commitConfig(next, false);
            });
        addSection(ctx, "切换行为", toggleCard);

        // 2. Scene list & actions
        final LinearLayout listHead = new LinearLayout(ctx);
        listHead.setOrientation(LinearLayout.HORIZONTAL);
        listHead.setGravity(Gravity.CENTER_VERTICAL);
        final TextView listLbl = makeMiniLabel(ctx,
            "场景列表 (" + config.scenes.size() + "/" + TouchBarCustomScenes.MAX_SCENES + ")");
        listLbl.setFontFeatureSettings("tnum");
        listHead.addView(listLbl, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final boolean canAdd = config.scenes.size() < TouchBarCustomScenes.MAX_SCENES;
        final View dupBtn = makeIconTextChip(ctx, R.drawable.ic_quiet_copy, "复制", false, canAdd, () -> {
            flushPendingDrafts();
            final TouchBarCustomScenes.TouchBarConfig next =
                TouchBarCustomScenes.duplicateScene(config, current.id);
            selectedSceneId = next.scenes.get(next.scenes.size() - 1).id;
            selectedSlotIndex = 0;
            commitConfig(next, false);
        });
        listHead.addView(dupBtn, UiModels.rightMarginLp(ctx, 6f));

        final View newBtn = makePlusTextChip(ctx, "新建场景", canAdd, () -> {
            flushPendingDrafts();
            final TouchBarCustomScenes.TouchBarConfig next =
                TouchBarCustomScenes.createCustomScene(config, null);
            selectedSceneId = next.scenes.get(next.scenes.size() - 1).id;
            selectedSlotIndex = 0;
            renamingScene = true;
            sceneNameDraft = next.scenes.get(next.scenes.size() - 1).name;
            confirmDeleteScene = false;
            confirmResetMenu = false;
            commitConfig(next, false);
        });
        listHead.addView(newBtn);
        body.addView(listHead, UiModels.bottomMarginLp(ctx, 6f));

        for (int i = 0; i < config.scenes.size(); i++) {
            final TouchBarCustomScenes.TouchBarScene s = config.scenes.get(i);
            final boolean sel = s.id.equals(current.id);
            final boolean pinned = s.id.equals(config.pinnedSceneId);
            final boolean isDefault = s.id.equals(config.defaultSceneId);

            final LinearLayout row = new LinearLayout(ctx);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(dp(12f), dp(9f), dp(12f), dp(9f));
            row.setBackground(StudioDrawables.card(
                ctx,
                sel ? palette.accentSoft : palette.surface,
                sel ? palette.accentBorder : palette.hairline,
                11f, sel ? 1f : 0.7f));
            UiModels.attachPressScale(row);
            row.setOnClickListener(v -> {
                if (!sel) {
                    flushPendingDrafts();
                    selectedSceneId = s.id;
                    selectedSlotIndex = 0;
                    renamingScene = false;
                    confirmDeleteScene = false;
                    confirmResetMenu = false;
                    syncDraftsFromSelectedSlot();
                    rebuild(false);
                }
            });

            final LinearLayout col = new LinearLayout(ctx);
            col.setOrientation(LinearLayout.VERTICAL);

            final LinearLayout nameRow = new LinearLayout(ctx);
            nameRow.setOrientation(LinearLayout.HORIZONTAL);
            nameRow.setGravity(Gravity.CENTER_VERTICAL);
            final TextView nameTv = new TextView(ctx);
            nameTv.setText(s.name);
            nameTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
            nameTv.setTypeface(Typeface.DEFAULT_BOLD);
            nameTv.setTextColor(sel ? palette.accent : palette.ink);
            nameTv.setMaxLines(1);
            nameTv.setEllipsize(TextUtils.TruncateAt.END);
            nameRow.addView(nameTv);

            if (pinned || isDefault) {
                final TextView badge = new TextView(ctx);
                badge.setText(pinned ? "已钉选" : "默认");
                badge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9.5f);
                badge.setTypeface(Typeface.DEFAULT_BOLD);
                badge.setTextColor(pinned ? palette.warning : palette.accent);
                badge.setPadding(dp(6f), dp(1f), dp(6f), dp(1f));
                badge.setBackground(StudioDrawables.card(
                    ctx, pinned ? palette.warningSoft : palette.accentSoft, Color.TRANSPARENT, 5f, 0f));
                final LinearLayout.LayoutParams bLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                bLp.leftMargin = dp(6f);
                nameRow.addView(badge, bLp);
            }
            col.addView(nameRow);

            final String meta = s.slots.size() + " 个槽位 · " + (s.isBuiltIn ? "内置" : "自定义")
                + (s.autoMatchAppIds.isEmpty() ? "" : (" · " + s.autoMatchAppIds.size() + " 个应用"));
            final TextView metaTv = new TextView(ctx);
            metaTv.setText(meta);
            metaTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
            metaTv.setFontFeatureSettings("tnum");
            metaTv.setTextColor(palette.inkMuted);
            col.addView(metaTv);

            row.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            if (sel) {
                row.addView(UiIcons.decorativeImage(ctx, R.drawable.ic_quiet_check, palette.accent, 15f),
                    new LinearLayout.LayoutParams(dp(15f), dp(15f)));
            }
            body.addView(row, UiModels.bottomMarginLp(ctx, 6f));
        }

        // Scene operations row
        final WrapFlowLayout actionFlow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
        actionFlow.addView(makeIconTextChip(ctx, R.drawable.ic_quiet_edit, "重命名", renamingScene, true, () -> {
            renamingScene = !renamingScene;
            sceneNameDraft = current.name;
            confirmDeleteScene = false;
            confirmResetMenu = false;
            rebuild(false);
        }));
        final boolean isDef = current.id.equals(config.defaultSceneId);
        actionFlow.addView(makePillChip(ctx, isDef ? "当前默认" : "设为默认", isDef, !isDef, () -> {
            flushPendingDrafts();
            final TouchBarCustomScenes.TouchBarConfig next = config.copy();
            next.defaultSceneId = current.id;
            commitConfig(next, false);
        }));
        actionFlow.addView(makeIconTextChip(ctx, R.drawable.ic_quiet_refresh, "恢复默认", confirmResetMenu, true, () -> {
            confirmResetMenu = !confirmResetMenu;
            renamingScene = false;
            confirmDeleteScene = false;
            rebuild(false);
        }));
        if (!current.isBuiltIn && config.scenes.size() > 1) {
            actionFlow.addView(makeDangerChip(ctx, "删除", () -> {
                confirmDeleteScene = !confirmDeleteScene;
                renamingScene = false;
                confirmResetMenu = false;
                rebuild(false);
            }));
        }
        body.addView(actionFlow, UiModels.bottomMarginLp(ctx, 8f));

        // Inline rename / delete / reset bars
        if (renamingScene) {
            final LinearLayout bar = new LinearLayout(ctx);
            bar.setOrientation(LinearLayout.HORIZONTAL);
            bar.setGravity(Gravity.CENTER_VERTICAL);
            bar.setPadding(dp(10f), dp(8f), dp(10f), dp(8f));
            bar.setBackground(StudioDrawables.card(
                ctx, palette.accentSoft, palette.accentBorder, 11f, 0.7f));

            sceneRenameEdit = makeTextInput(ctx, sceneNameDraft, "输入场景名称（≤16字）", false);
            sceneRenameEdit.setImeOptions(EditorInfo.IME_ACTION_DONE);
            sceneRenameEdit.setFilters(new InputFilter[] {
                new InputFilter.LengthFilter(TouchBarCustomScenes.MAX_SCENE_NAME_LEN)
            });
            sceneRenameEdit.addTextChangedListener(new TextWatcher() {
                @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
                @Override public void onTextChanged(CharSequence s, int a, int b, int c) {}
                @Override public void afterTextChanged(Editable s) {
                    sceneNameDraft = s != null ? s.toString() : "";
                }
            });
            final LinearLayout.LayoutParams eLp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            eLp.rightMargin = dp(8f);
            bar.addView(sceneRenameEdit, eLp);
            bar.addView(makePillChip(ctx, "保存", true, true, () -> {
                final TouchBarCustomScenes.TouchBarConfig next = config.copy();
                final TouchBarCustomScenes.TouchBarScene s =
                    TouchBarCustomScenes.findSceneById(next.scenes, current.id);
                if (s != null) s.name = TouchBarCustomScenes.normalizeSceneName(sceneNameDraft);
                renamingScene = false;
                hideSoftKeyboard();
                commitConfig(next, false);
            }));
            body.addView(bar, UiModels.bottomMarginLp(ctx, 10f));
        } else if (confirmDeleteScene && !current.isBuiltIn) {
            final LinearLayout bar = new LinearLayout(ctx);
            bar.setOrientation(LinearLayout.HORIZONTAL);
            bar.setGravity(Gravity.CENTER_VERTICAL);
            bar.setPadding(dp(10f), dp(8f), dp(10f), dp(8f));
            bar.setBackground(StudioDrawables.card(
                ctx, palette.dangerSoft, palette.dangerBorder, 11f, 0.7f));
            final TextView msg = new TextView(ctx);
            msg.setText("确认删除「" + current.name + "」？");
            msg.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            msg.setTextColor(palette.danger);
            bar.addView(msg, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            final View confirmBtn = makeSolidChip(ctx, "确认删除", Color.WHITE, palette.danger, () -> {
                confirmDeleteScene = false;
                final TouchBarCustomScenes.TouchBarConfig next =
                    TouchBarCustomScenes.deleteScene(config, current.id);
                selectedSceneId = next.scenes.get(0).id;
                selectedSlotIndex = 0;
                commitConfig(next, false);
            });
            bar.addView(confirmBtn, UiModels.rightMarginLp(ctx, 6f));
            bar.addView(makePillChip(ctx, "取消", false, true, () -> {
                confirmDeleteScene = false;
                rebuild(false);
            }));
            body.addView(bar, UiModels.bottomMarginLp(ctx, 10f));
        } else if (confirmResetMenu) {
            final LinearLayout bar = new LinearLayout(ctx);
            bar.setOrientation(LinearLayout.VERTICAL);
            bar.setPadding(dp(10f), dp(9f), dp(10f), dp(9f));
            bar.setBackground(StudioDrawables.card(
                ctx, palette.warningSoft, palette.warningBorder, 11f, 0.7f));
            final TextView msg = new TextView(ctx);
            msg.setText("恢复默认预设：");
            msg.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            msg.setTypeface(Typeface.DEFAULT_BOLD);
            msg.setTextColor(palette.warning);
            bar.addView(msg, UiModels.bottomMarginLp(ctx, 6f));

            final WrapFlowLayout resetFlow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
            if (current.isBuiltIn) {
                resetFlow.addView(makePillChip(ctx, "重置「" + current.name + "」", true, true, () -> {
                    confirmResetMenu = false;
                    commitConfig(TouchBarCustomScenes.resetBuiltInScene(config, current.id), false);
                }));
            }
            resetFlow.addView(makePillChip(ctx, "全部恢复默认", false, true, () -> {
                confirmResetMenu = false;
                selectedSceneId = TouchBarCustomScenes.SCENE_ID_GENERAL;
                selectedSlotIndex = 0;
                commitConfig(TouchBarCustomScenes.createDefaultConfig(), false);
            }));
            resetFlow.addView(makePillChip(ctx, "取消", false, true, () -> {
                confirmResetMenu = false;
                rebuild(false);
            }));
            bar.addView(resetFlow);
            body.addView(bar, UiModels.bottomMarginLp(ctx, 10f));
        }

        // 3. App binding card
        final LinearLayout bindCard = makeSectionCard(ctx);
        final boolean hasFg = !foregroundAppId.isEmpty();
        final boolean fgBound = hasFg && containsIgnoreCase(current.autoMatchAppIds, foregroundAppId);
        if (hasFg) {
            final LinearLayout fgRow = new LinearLayout(ctx);
            fgRow.setOrientation(LinearLayout.HORIZONTAL);
            fgRow.setGravity(Gravity.CENTER_VERTICAL);
            fgRow.setPadding(dp(10f), dp(8f), dp(10f), dp(8f));
            fgRow.setBackground(StudioDrawables.card(
                ctx, palette.accentSoft, palette.accentBorder, 10f, 0.7f));

            final LinearLayout fgCol = new LinearLayout(ctx);
            fgCol.setOrientation(LinearLayout.VERTICAL);
            final TextView fgTitle = new TextView(ctx);
            fgTitle.setText("当前前台：" + foregroundAppName);
            fgTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            fgTitle.setTypeface(Typeface.DEFAULT_BOLD);
            fgTitle.setTextColor(palette.ink);
            fgTitle.setMaxLines(1);
            fgTitle.setEllipsize(TextUtils.TruncateAt.END);
            fgCol.addView(fgTitle);
            final TextView fgSub = new TextView(ctx);
            fgSub.setText(foregroundAppId);
            fgSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
            fgSub.setTextColor(palette.inkMuted);
            fgSub.setMaxLines(1);
            fgSub.setEllipsize(TextUtils.TruncateAt.END);
            fgCol.addView(fgSub);
            fgRow.addView(fgCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            final View fgBtn = makeSolidChip(ctx,
                fgBound ? "已绑定" : "绑定到此场景",
                fgBound ? palette.positive : palette.accentFg,
                fgBound ? palette.positiveSoft : palette.accent,
                () -> {
                    flushPendingDrafts();
                    final TouchBarCustomScenes.TouchBarConfig next = fgBound
                        ? TouchBarCustomScenes.unbindAppIdFromScene(config, current.id, foregroundAppId)
                        : TouchBarCustomScenes.bindAppIdToScene(config, current.id, foregroundAppId);
                    commitConfig(next, false);
                });
            fgRow.addView(fgBtn);
            bindCard.addView(fgRow, UiModels.bottomMarginLp(ctx, 8f));
        }

        if (!current.autoMatchAppIds.isEmpty()) {
            final WrapFlowLayout boundFlow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
            for (final String boundId : current.autoMatchAppIds) {
                boundFlow.addView(makeRemovableAppChip(ctx, boundId, () -> {
                    flushPendingDrafts();
                    commitConfig(
                        TouchBarCustomScenes.unbindAppIdFromScene(config, current.id, boundId), false);
                }));
            }
            bindCard.addView(boundFlow, UiModels.bottomMarginLp(ctx, 8f));
        }

        if (!recentApps.isEmpty()) {
            bindCard.addView(makeMiniLabel(ctx, "最近见过的电脑应用（点击绑定/解绑）"),
                UiModels.bottomMarginLp(ctx, 5f));
            final WrapFlowLayout recFlow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
            final int showCount = Math.min(recentApps.size(), 12);
            for (int i = 0; i < showCount; i++) {
                final TouchBarCustomScenes.RecentAppRecord rec = recentApps.get(i);
                final boolean bound = containsIgnoreCase(current.autoMatchAppIds, rec.appId);
                recFlow.addView(makePillChip(ctx, rec.appName, bound, true, () -> {
                    flushPendingDrafts();
                    final TouchBarCustomScenes.TouchBarConfig next = bound
                        ? TouchBarCustomScenes.unbindAppIdFromScene(config, current.id, rec.appId)
                        : TouchBarCustomScenes.bindAppIdToScene(config, current.id, rec.appId);
                    commitConfig(next, false);
                }));
            }
            bindCard.addView(recFlow, UiModels.bottomMarginLp(ctx, 8f));
        }

        bindCard.addView(makeMiniLabel(ctx, "按应用分类自动匹配"), UiModels.bottomMarginLp(ctx, 5f));
        final WrapFlowLayout catFlow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
        for (int cat = TouchBarCustomScenes.APP_CATEGORY_MIN; cat <= TouchBarCustomScenes.APP_CATEGORY_MAX; cat++) {
            final int catVal = cat;
            final boolean active = current.autoMatchCategories.contains(catVal);
            catFlow.addView(makePillChip(ctx, TouchBarCustomScenes.appCategoryName(catVal), active, true, () -> {
                flushPendingDrafts();
                final TouchBarCustomScenes.TouchBarConfig next = config.copy();
                final TouchBarCustomScenes.TouchBarScene s =
                    TouchBarCustomScenes.findSceneById(next.scenes, current.id);
                if (s != null) {
                    if (s.autoMatchCategories.contains(catVal)) {
                        s.autoMatchCategories.remove(Integer.valueOf(catVal));
                    } else {
                        s.autoMatchCategories.add(catVal);
                    }
                }
                commitConfig(next, false);
            }));
        }
        bindCard.addView(catFlow);
        addSection(ctx, "自动切换绑定（应用优先于分类）", bindCard);
    }

    // =========================================================================
    // Tab 1: Scene Quick Bar + 2-Column Slot Grid + Slot Detail Editor Card
    // =========================================================================

    private void buildSlotSettingsTab(Context ctx) {
        final TouchBarCustomScenes.TouchBarScene scene = activeScene();
        final TouchBarCustomScenes.TouchBarSlot slot = activeSlot();
        if (slot == null) return;

        // Scene quick switcher row
        final HorizontalScrollView sceneHsv = new HorizontalScrollView(ctx);
        sceneHsv.setHorizontalScrollBarEnabled(false);
        final LinearLayout sceneRow = new LinearLayout(ctx);
        sceneRow.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < config.scenes.size(); i++) {
            final TouchBarCustomScenes.TouchBarScene s = config.scenes.get(i);
            final boolean sel = s.id.equals(scene.id);
            final TextView chip = makePillChip(ctx, s.name, sel, true, () -> {
                if (!sel) {
                    flushPendingDrafts();
                    selectedSceneId = s.id;
                    selectedSlotIndex = 0;
                    syncDraftsFromSelectedSlot();
                    rebuild(false);
                }
            });
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(30f));
            if (i + 1 < config.scenes.size()) lp.rightMargin = dp(6f);
            sceneRow.addView(chip, lp);
        }
        sceneHsv.addView(sceneRow);
        body.addView(sceneHsv, UiModels.bottomMarginLp(ctx, 10f));

        // 2-column slot grid (matches VibeCodingEditorModal)
        final boolean canAddSlot = scene.slots.size() < TouchBarCustomScenes.MAX_SLOTS;
        final int totalTiles = scene.slots.size() + (canAddSlot ? 1 : 0);
        for (int i = 0; i < totalTiles; i += 2) {
            final LinearLayout row = new LinearLayout(ctx);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.addView(makeSlotTile(ctx, scene, i), weightLp(0, 1f, dp(4f)));
            if (i + 1 < totalTiles) {
                row.addView(makeSlotTile(ctx, scene, i + 1), weightLp(dp(4f), 1f, 0));
            } else {
                row.addView(new View(ctx), weightLp(dp(4f), 1f, 0));
            }
            body.addView(row, UiModels.bottomMarginLp(ctx, 6f));
        }

        // Selected slot detail editor card
        final LinearLayout editorCard = makeSectionCard(ctx);

        final LinearLayout edHead = new LinearLayout(ctx);
        edHead.setOrientation(LinearLayout.HORIZONTAL);
        edHead.setGravity(Gravity.CENTER_VERTICAL);
        final TextView edTitle = makeMiniLabel(ctx,
            "编辑当前槽位 (" + (selectedSlotIndex + 1) + "/" + scene.slots.size() + ")");
        edTitle.setFontFeatureSettings("tnum");
        edHead.addView(edTitle, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final boolean canLeft = selectedSlotIndex > 0;
        final boolean canRight = selectedSlotIndex + 1 < scene.slots.size();
        edHead.addView(makeSmallIconBtn(ctx, R.drawable.ic_quiet_arrow_left, "前移槽位", canLeft, () -> {
            flushPendingDrafts();
            final TouchBarCustomScenes.TouchBarConfig next = config.copy();
            final TouchBarCustomScenes.TouchBarScene s =
                TouchBarCustomScenes.findSceneById(next.scenes, scene.id);
            if (TouchBarCustomScenes.moveSlotInScene(s, selectedSlotIndex, selectedSlotIndex - 1)) {
                selectedSlotIndex--;
                commitConfig(next, false);
            }
        }), UiModels.rightMarginLp(ctx, 5f));

        edHead.addView(makeSmallIconBtn(ctx, R.drawable.ic_quiet_arrow_right, "后移槽位", canRight, () -> {
            flushPendingDrafts();
            final TouchBarCustomScenes.TouchBarConfig next = config.copy();
            final TouchBarCustomScenes.TouchBarScene s =
                TouchBarCustomScenes.findSceneById(next.scenes, scene.id);
            if (TouchBarCustomScenes.moveSlotInScene(s, selectedSlotIndex, selectedSlotIndex + 1)) {
                selectedSlotIndex++;
                commitConfig(next, false);
            }
        }), UiModels.rightMarginLp(ctx, 5f));

        if (scene.slots.size() > TouchBarCustomScenes.MIN_SLOTS) {
            edHead.addView(makeDangerChip(ctx, "删除", () -> {
                flushPendingDrafts();
                final TouchBarCustomScenes.TouchBarConfig next = config.copy();
                final TouchBarCustomScenes.TouchBarScene s =
                    TouchBarCustomScenes.findSceneById(next.scenes, scene.id);
                if (TouchBarCustomScenes.removeSlotFromScene(s, selectedSlotIndex)) {
                    selectedSlotIndex = Math.min(selectedSlotIndex, s.slots.size() - 1);
                    commitConfig(next, false);
                }
            }));
        }
        editorCard.addView(edHead, UiModels.bottomMarginLp(ctx, 10f));

        // 1. Label input
        slotLabelEdit = makeTextInput(ctx, slotLabelDraft, "按钮名称（1–8 字，如：运行、截屏）", false);
        slotLabelEdit.setImeOptions(EditorInfo.IME_ACTION_DONE);
        slotLabelEdit.setFilters(new InputFilter[] {
            new InputFilter.LengthFilter(TouchBarCustomScenes.MAX_LABEL_LEN)
        });
        suppressLabelWatcher = true;
        slotLabelEdit.setText(slotLabelDraft);
        suppressLabelWatcher = false;
        slotLabelEdit.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void afterTextChanged(Editable s) {
                if (suppressLabelWatcher) return;
                slotLabelDraft = s != null ? s.toString() : "";
                slotLabelDirty = true;
                handler.removeCallbacks(debouncedSlotLabelCommit);
                handler.postDelayed(debouncedSlotLabelCommit, 260L);
            }
        });
        slotLabelEdit.setOnEditorActionListener((v, actionId, ev) -> {
            if (actionId == EditorInfo.IME_ACTION_DONE) {
                flushPendingDrafts();
                hideSoftKeyboard();
                rebuild(false);
                return true;
            }
            return false;
        });
        editorCard.addView(slotLabelEdit, UiModels.bottomMarginLp(ctx, 10f));

        // 2. Accent color picker
        editorCard.addView(makeMiniLabel(ctx, "强调色"), UiModels.bottomMarginLp(ctx, 5f));
        final WrapFlowLayout accentFlow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
        for (int i = 0; i < TouchBarCustomScenes.ACCENT_COLORS.length; i++) {
            final String accId = TouchBarCustomScenes.ACCENT_COLORS[i];
            final boolean sel = accId.equals(slot.accentColor);
            final int swatchCol = accentSolidColor(accId);
            final LinearLayout chip = new LinearLayout(ctx);
            chip.setOrientation(LinearLayout.HORIZONTAL);
            chip.setGravity(Gravity.CENTER_VERTICAL);
            chip.setPadding(dp(9f), dp(5f), dp(10f), dp(5f));
            chip.setBackground(StudioDrawables.card(
                ctx,
                sel ? accentBgColor(accId, true) : palette.subtle,
                sel ? swatchCol : palette.softHairline,
                8f, sel ? 1.1f : 0.7f));
            final View dot = new View(ctx);
            dot.setBackground(StudioDrawables.circleDot(swatchCol));
            final LinearLayout.LayoutParams dLp = new LinearLayout.LayoutParams(dp(8f), dp(8f));
            dLp.rightMargin = dp(5f);
            chip.addView(dot, dLp);
            final TextView tv = new TextView(ctx);
            tv.setText(ACCENT_LABELS[i]);
            tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            tv.setTypeface(sel ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            tv.setTextColor(sel ? palette.ink : palette.inkSecondary);
            chip.addView(tv);
            UiModels.attachPressScale(chip);
            chip.setOnClickListener(v -> {
                flushPendingDrafts();
                mutateSelectedSlot(s -> s.accentColor = accId, true);
            });
            accentFlow.addView(chip);
        }
        editorCard.addView(accentFlow, UiModels.bottomMarginLp(ctx, 10f));

        // 3. Icon picker (Quiet Glyph whitelist)
        editorCard.addView(makeMiniLabel(ctx, "图标（可选）"), UiModels.bottomMarginLp(ctx, 5f));
        final HorizontalScrollView iconHsv = new HorizontalScrollView(ctx);
        iconHsv.setHorizontalScrollBarEnabled(false);
        final LinearLayout iconRow = new LinearLayout(ctx);
        iconRow.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < TouchBarCustomScenes.ICON_WHITELIST.length; i++) {
            final String iconName = TouchBarCustomScenes.ICON_WHITELIST[i];
            final boolean sel = iconName.equals(slot.icon);
            final FrameLayout box = new FrameLayout(ctx);
            box.setBackground(StudioDrawables.card(
                ctx,
                sel ? palette.accent : palette.subtle,
                sel ? Color.TRANSPARENT : palette.softHairline,
                7f, sel ? 0f : 0.7f));
            if (iconName.isEmpty()) {
                final TextView noneTv = new TextView(ctx);
                noneTv.setText("无");
                noneTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
                noneTv.setTextColor(sel ? palette.accentFg : palette.inkSecondary);
                box.addView(noneTv, new LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
            } else {
                final int res = iconResForName(iconName);
                if (res != 0) {
                    box.addView(UiIcons.decorativeImage(ctx, res, sel ? palette.accentFg : palette.inkSecondary, 14f),
                        new LayoutParams(dp(14f), dp(14f), Gravity.CENTER));
                }
            }
            UiModels.attachPressScale(box);
            box.setOnClickListener(v -> {
                flushPendingDrafts();
                mutateSelectedSlot(s -> s.icon = iconName, true);
            });
            final LinearLayout.LayoutParams bLp = new LinearLayout.LayoutParams(dp(30f), dp(28f));
            if (i + 1 < TouchBarCustomScenes.ICON_WHITELIST.length) bLp.rightMargin = dp(5f);
            iconRow.addView(box, bLp);
        }
        iconHsv.addView(iconRow);
        editorCard.addView(iconHsv, UiModels.bottomMarginLp(ctx, 10f));

        // 4. Action Type Segmented Control
        final LinearLayout actSeg = new LinearLayout(ctx);
        actSeg.setOrientation(LinearLayout.HORIZONTAL);
        actSeg.setPadding(dp(3f), dp(3f), dp(3f), dp(3f));
        actSeg.setBackground(StudioDrawables.card(
            ctx, palette.subtle, palette.softHairline, 10f, 0.7f));
        for (int i = 0; i < ACTION_IDS.length; i++) {
            final String aid = ACTION_IDS[i];
            final boolean active = aid.equals(slot.actionType);
            final TextView opt = new TextView(ctx);
            opt.setText(ACTION_LABELS[i]);
            opt.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            opt.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            opt.setTextColor(active ? palette.accentFg : palette.inkSecondary);
            opt.setGravity(Gravity.CENTER);
            opt.setBackground(active
                ? StudioDrawables.card(ctx, palette.accent, Color.TRANSPARENT, 8f, 0f) : null);
            UiModels.attachPressScale(opt);
            opt.setOnClickListener(v -> {
                if (!aid.equals(slot.actionType)) {
                    flushPendingDrafts();
                    mutateSelectedSlot(s -> {
                        s.actionType = aid;
                        if (TouchBarCustomScenes.ACTION_SHORTCUT.equals(aid) && s.hidUsage == 0) {
                            s.hidUsage = 0x06;
                            s.usePrimaryMod = true;
                        }
                    }, true);
                }
            });
            final LinearLayout.LayoutParams oLp = new LinearLayout.LayoutParams(0, dp(30f), 1f);
            if (i + 1 < ACTION_IDS.length) oLp.rightMargin = dp(3f);
            actSeg.addView(opt, oLp);
        }
        editorCard.addView(actSeg, UiModels.bottomMarginLp(ctx, 10f));

        // 5. Action-specific controls
        if (TouchBarCustomScenes.ACTION_SHORTCUT.equals(slot.actionType)) {
            buildShortcutConfigurator(ctx, editorCard, slot);
        } else if (TouchBarCustomScenes.ACTION_SYSTEM.equals(slot.actionType)) {
            buildSystemActionConfigurator(ctx, editorCard, slot);
        } else if (TouchBarCustomScenes.ACTION_TEXT_SNIPPET.equals(slot.actionType)) {
            buildTextSnippetConfigurator(ctx, editorCard, slot);
        } else {
            buildModifierHoldConfigurator(ctx, editorCard, slot);
        }

        body.addView(editorCard, UiModels.bottomMarginLp(ctx, 4f));
    }

    private View makeSlotTile(Context ctx, TouchBarCustomScenes.TouchBarScene scene, int idx) {
        if (idx >= scene.slots.size()) {
            // "+ 新增槽位" tile matching VibeCodingEditorModal
            final LinearLayout addTile = new LinearLayout(ctx);
            addTile.setOrientation(LinearLayout.HORIZONTAL);
            addTile.setGravity(Gravity.CENTER);
            addTile.setMinimumHeight(dp(44f));
            addTile.setBackground(StudioDrawables.card(
                ctx, palette.accentSoft, palette.accentBorder, 10f, 0.7f));
            addTile.addView(makePlusIcon(palette.accent, 13f, 10f), UiModels.rightMarginLp(ctx, 5f));
            final TextView tv = new TextView(ctx);
            tv.setText("新增槽位");
            tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            tv.setTypeface(Typeface.DEFAULT_BOLD);
            tv.setTextColor(palette.accent);
            addTile.addView(tv);
            UiModels.attachPressScale(addTile);
            addTile.setOnClickListener(v -> {
                flushPendingDrafts();
                final TouchBarCustomScenes.TouchBarConfig next = config.copy();
                final TouchBarCustomScenes.TouchBarScene s =
                    TouchBarCustomScenes.findSceneById(next.scenes, scene.id);
                if (TouchBarCustomScenes.addSlotToScene(s)) {
                    selectedSlotIndex = s.slots.size() - 1;
                    commitConfig(next, false);
                }
            });
            return addTile;
        }

        final TouchBarCustomScenes.TouchBarSlot s = scene.slots.get(idx);
        final boolean sel = (idx == selectedSlotIndex);
        final LinearLayout tile = new LinearLayout(ctx);
        tile.setOrientation(LinearLayout.HORIZONTAL);
        tile.setGravity(Gravity.CENTER_VERTICAL);
        tile.setPadding(dp(10f), dp(8f), dp(10f), dp(8f));
        final boolean isNeutral = TouchBarCustomScenes.ACCENT_NEUTRAL.equals(s.accentColor)
            || s.accentColor == null || s.accentColor.isEmpty();
        final int bg = sel ? palette.accentSoft : (isNeutral ? palette.surface : accentBgColor(s.accentColor, false));
        final int border = sel ? palette.accentBorder : (isNeutral ? palette.hairline : accentBorderColor(s.accentColor));
        tile.setBackground(StudioDrawables.card(ctx, bg, border, 10f, sel ? 1f : 0.7f));
        UiModels.attachPressScale(tile);
        tile.setOnClickListener(v -> {
            if (idx != selectedSlotIndex) {
                flushPendingDrafts();
                selectedSlotIndex = idx;
                syncDraftsFromSelectedSlot();
                rebuild(false);
            }
        });

        final int iconRes = iconResForName(s.icon);
        if (iconRes != 0) {
            final int iconTint = isNeutral ? (sel ? palette.accent : palette.inkSecondary) : accentSolidColor(s.accentColor);
            final ImageView iv = UiIcons.decorativeImage(ctx, iconRes, iconTint, 13f);
            final LinearLayout.LayoutParams ivLp = new LinearLayout.LayoutParams(dp(13f), dp(13f));
            ivLp.rightMargin = dp(6f);
            tile.addView(iv, ivLp);
        }

        final LinearLayout col = new LinearLayout(ctx);
        col.setOrientation(LinearLayout.VERTICAL);
        final TextView title = new TextView(ctx);
        title.setText(s.label);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(sel ? palette.accent : palette.ink);
        title.setMaxLines(1);
        title.setEllipsize(TextUtils.TruncateAt.END);
        col.addView(title);
        final TextView hint = new TextView(ctx);
        hint.setText(TouchBarCustomScenes.formatSlotHint(s, isMac));
        hint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9.5f);
        hint.setTextColor(palette.inkMuted);
        hint.setMaxLines(1);
        hint.setEllipsize(TextUtils.TruncateAt.END);
        col.addView(hint);
        tile.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return tile;
    }

    private void buildShortcutConfigurator(Context ctx, LinearLayout parent, TouchBarCustomScenes.TouchBarSlot slot) {
        final TextView modHdr = new TextView(ctx);
        modHdr.setText("当前动作：" + TouchBarCustomScenes.formatSlotHint(slot, isMac));
        modHdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        modHdr.setTypeface(Typeface.DEFAULT_BOLD);
        modHdr.setTextColor(palette.accent);
        parent.addView(modHdr, UiModels.bottomMarginLp(ctx, 8f));

        final WrapFlowLayout modFlow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
        modFlow.addView(makePillChip(ctx, "主" + (isMac ? "⌘" : "Ctrl"),
            slot.usePrimaryMod, true, () -> mutateSelectedSlot(s -> {
                s.winOverride = null;
                s.usePrimaryMod = !s.usePrimaryMod;
            }, true)));
        modFlow.addView(makePillChip(ctx, "Ctrl", (slot.modMask & TouchBarCustomScenes.HID_MOD_CTRL) != 0,
            true, () -> toggleSlotModBit(TouchBarCustomScenes.HID_MOD_CTRL)));
        modFlow.addView(makePillChip(ctx, "Shift", (slot.modMask & TouchBarCustomScenes.HID_MOD_SHIFT) != 0,
            true, () -> toggleSlotModBit(TouchBarCustomScenes.HID_MOD_SHIFT)));
        modFlow.addView(makePillChip(ctx, isMac ? "Opt" : "Alt",
            (slot.modMask & TouchBarCustomScenes.HID_MOD_ALT) != 0,
            true, () -> toggleSlotModBit(TouchBarCustomScenes.HID_MOD_ALT)));
        modFlow.addView(makePillChip(ctx, isMac ? "Cmd" : "Win",
            (slot.modMask & TouchBarCustomScenes.HID_MOD_META) != 0,
            true, () -> toggleSlotModBit(TouchBarCustomScenes.HID_MOD_META)));
        parent.addView(modFlow, UiModels.bottomMarginLp(ctx, 10f));

        final TouchBarCustomScenes.ResolvedShortcut resolved =
            TouchBarCustomScenes.resolveShortcutForHost(slot, isMac);
        for (int g = 0; g < TabletExpressKeys.PICKER_GROUPS.size(); g++) {
            final TabletExpressKeys.KeyChoiceGroup group = TabletExpressKeys.PICKER_GROUPS.get(g);
            parent.addView(makeMiniLabel(ctx, group.title), UiModels.bottomMarginLp(ctx, 4f));
            final WrapFlowLayout flow = new WrapFlowLayout(ctx, dp(5f), dp(5f));
            for (int c = 0; c < group.choices.size(); c++) {
                final TabletExpressKeys.KeyChoice choice = group.choices.get(c);
                final boolean chosen = (resolved.hidUsage == choice.usage);
                flow.addView(makeKeyChip(ctx, choice.displayLabel(isMac), chosen, () -> {
                    flushPendingDrafts();
                    mutateSelectedSlot(s -> {
                        s.winOverride = null;
                        s.hidUsage = choice.usage;
                    }, true);
                }));
            }
            parent.addView(flow, UiModels.bottomMarginLp(ctx, g + 1 < TabletExpressKeys.PICKER_GROUPS.size() ? 8f : 0f));
        }
    }

    private void toggleSlotModBit(int bit) {
        flushPendingDrafts();
        mutateSelectedSlot(s -> {
            s.winOverride = null;
            if ((s.modMask & bit) != 0) s.modMask &= ~bit;
            else s.modMask |= bit;
        }, true);
    }

    private void buildSystemActionConfigurator(Context ctx, LinearLayout parent, TouchBarCustomScenes.TouchBarSlot slot) {
        parent.addView(makeMiniLabel(ctx, "系统语义动作（7 项安全白名单）"), UiModels.bottomMarginLp(ctx, 6f));
        final WrapFlowLayout flow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
        for (final int kind : TouchBarCustomScenes.ALLOWED_SYSTEM_ACTIONS) {
            final boolean sel = (slot.systemActionKind == kind);
            flow.addView(makePillChip(ctx, TouchBarCustomScenes.systemActionLabel(kind), sel, true, () -> {
                flushPendingDrafts();
                mutateSelectedSlot(s -> s.systemActionKind = kind, true);
            }));
        }
        parent.addView(flow);
    }

    private void buildTextSnippetConfigurator(Context ctx, LinearLayout parent, TouchBarCustomScenes.TouchBarSlot slot) {
        final LinearLayout hdrRow = new LinearLayout(ctx);
        hdrRow.setOrientation(LinearLayout.HORIZONTAL);
        hdrRow.setGravity(Gravity.CENTER_VERTICAL);
        hdrRow.addView(makeMiniLabel(ctx, "短文本内容（写入电脑剪贴板）"),
            new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        snippetByteCounter = new TextView(ctx);
        snippetByteCounter.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        snippetByteCounter.setFontFeatureSettings("tnum");
        snippetByteCounter.setTextColor(palette.accent);
        snippetByteCounter.setText(TouchBarCustomScenes.utf8ByteLength(snippetDraft)
            + " / " + TouchBarCustomScenes.MAX_TEXT_SNIPPET_UTF8_BYTES + " B");
        hdrRow.addView(snippetByteCounter);
        parent.addView(hdrRow, UiModels.bottomMarginLp(ctx, 6f));

        snippetEdit = makeTextInput(ctx, snippetDraft, "输入常用短文本、代码片段或邮箱地址…", true);
        suppressSnippetWatcher = true;
        snippetEdit.setText(snippetDraft);
        suppressSnippetWatcher = false;
        snippetEdit.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void afterTextChanged(Editable s) {
                if (suppressSnippetWatcher) return;
                final String raw = s != null ? s.toString() : "";
                final String safe = TouchBarCustomScenes.truncateUtf8Bytes(
                    raw, TouchBarCustomScenes.MAX_TEXT_SNIPPET_UTF8_BYTES);
                if (!safe.equals(raw)) {
                    suppressSnippetWatcher = true;
                    snippetEdit.setText(safe);
                    snippetEdit.setSelection(safe.length());
                    suppressSnippetWatcher = false;
                }
                snippetDraft = safe;
                snippetDirty = true;
                if (snippetByteCounter != null) {
                    snippetByteCounter.setText(TouchBarCustomScenes.utf8ByteLength(safe)
                        + " / " + TouchBarCustomScenes.MAX_TEXT_SNIPPET_UTF8_BYTES + " B");
                }
                handler.removeCallbacks(debouncedSnippetCommit);
                handler.postDelayed(debouncedSnippetCommit, 280L);
            }
        });
        parent.addView(snippetEdit, UiModels.bottomMarginLp(ctx, 8f));

        addToggleRow(ctx, parent,
            "发送后自动粘贴 (" + (isMac ? "⌘V" : "Ctrl+V") + ")",
            "写入剪贴板约 80ms 后自动触发粘贴；断连时自动取消",
            slot.autoPaste, () -> {
                flushPendingDrafts();
                mutateSelectedSlot(s -> s.autoPaste = !s.autoPaste, true);
            });
    }

    private void buildModifierHoldConfigurator(Context ctx, LinearLayout parent, TouchBarCustomScenes.TouchBarSlot slot) {
        parent.addView(makeMiniLabel(ctx, "选择按住 / 锁定的修饰键"), UiModels.bottomMarginLp(ctx, 6f));
        final WrapFlowLayout flow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
        flow.addView(makePillChip(ctx, "主" + (isMac ? "⌘" : "Ctrl"),
            slot.usePrimaryMod, true, () -> {
                flushPendingDrafts();
                mutateSelectedSlot(s -> s.usePrimaryMod = true, true);
            }));
        final int[] usages = {
            TouchBarCustomScenes.HID_KEY_LSHIFT,
            TouchBarCustomScenes.HID_KEY_LCTRL,
            TouchBarCustomScenes.HID_KEY_LALT,
            TouchBarCustomScenes.HID_KEY_LMETA
        };
        for (final int u : usages) {
            final boolean sel = !slot.usePrimaryMod && slot.modifierUsage == u;
            flow.addView(makePillChip(ctx, TouchBarCustomScenes.formatModifierLabel(u, isMac), sel, true, () -> {
                flushPendingDrafts();
                mutateSelectedSlot(s -> {
                    s.usePrimaryMod = false;
                    s.modifierUsage = u;
                }, true);
            }));
        }
        parent.addView(flow, UiModels.bottomMarginLp(ctx, 10f));

        final LinearLayout tip = new LinearLayout(ctx);
        tip.setOrientation(LinearLayout.HORIZONTAL);
        tip.setGravity(Gravity.CENTER_VERTICAL);
        tip.setPadding(dp(10f), dp(9f), dp(10f), dp(9f));
        tip.setBackground(StudioDrawables.card(
            ctx, palette.accentSoft, palette.accentBorder, 10f, 0.7f));
        tip.addView(UiIcons.decorativeImage(ctx, R.drawable.ic_quiet_info, palette.accent, 14f),
            UiModels.rightMarginLp(ctx, 8f));
        final TextView tipTv = new TextView(ctx);
        tipTv.setText("短按 (<260ms) 切换锁定态，再点释放；长按 (≥260ms) 松手即释放。断连、退后台或切场景时自动释放防卡键。");
        tipTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        tipTv.setTextColor(palette.inkSecondary);
        tip.addView(tipTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        parent.addView(tip);
    }

    // =========================================================================
    // Shared Helpers & Accent / Icon Mapping (package-private for TouchBarPanelView)
    // =========================================================================

    static int accentSolidColor(String accent) {
        if (TouchBarCustomScenes.ACCENT_COBALT.equals(accent)) return 0xFF3D82FF;
        if (TouchBarCustomScenes.ACCENT_AMBER.equals(accent)) return 0xFFFFB020;
        if (TouchBarCustomScenes.ACCENT_EMERALD.equals(accent)) return 0xFF36CF8E;
        if (TouchBarCustomScenes.ACCENT_VIOLET.equals(accent)) return 0xFF8C6BFF;
        if (TouchBarCustomScenes.ACCENT_CORAL.equals(accent)) return 0xFFFF5C77;
        return 0xFFE6EBF5;
    }

    static int accentBgColor(String accent, boolean active) {
        final int alpha = active ? 0x48 : 0x1E;
        if (TouchBarCustomScenes.ACCENT_COBALT.equals(accent)) return (alpha << 24) | 0x3D82FF;
        if (TouchBarCustomScenes.ACCENT_AMBER.equals(accent)) return (alpha << 24) | 0xFFB020;
        if (TouchBarCustomScenes.ACCENT_EMERALD.equals(accent)) return (alpha << 24) | 0x36CF8E;
        if (TouchBarCustomScenes.ACCENT_VIOLET.equals(accent)) return (alpha << 24) | 0x8C6BFF;
        if (TouchBarCustomScenes.ACCENT_CORAL.equals(accent)) return (alpha << 24) | 0xFF5C77;
        return active ? 0x38FFFFFF : 0x17FFFFFF;
    }

    static int accentBorderColor(String accent) {
        if (TouchBarCustomScenes.ACCENT_COBALT.equals(accent)) return 0x583D82FF;
        if (TouchBarCustomScenes.ACCENT_AMBER.equals(accent)) return 0x58FFB020;
        if (TouchBarCustomScenes.ACCENT_EMERALD.equals(accent)) return 0x5836CF8E;
        if (TouchBarCustomScenes.ACCENT_VIOLET.equals(accent)) return 0x588C6BFF;
        if (TouchBarCustomScenes.ACCENT_CORAL.equals(accent)) return 0x58FF5C77;
        return 0x20FFFFFF;
    }

    static int iconResForName(String icon) {
        if (icon == null || icon.isEmpty()) return 0;
        switch (icon) {
            case "copy": return R.drawable.ic_quiet_copy;
            case "edit": return R.drawable.ic_quiet_edit;
            case "refresh": return R.drawable.ic_quiet_refresh;
            case "screenshot": return R.drawable.ic_quiet_screenshot;
            case "play": return R.drawable.ic_quiet_play;
            case "pause": return R.drawable.ic_quiet_pause;
            case "skip-back": return R.drawable.ic_quiet_skip_back;
            case "skip-forward": return R.drawable.ic_quiet_skip_forward;
            case "audio": return R.drawable.ic_quiet_audio;
            case "audio-off": return R.drawable.ic_quiet_audio_off;
            case "music": return R.drawable.ic_quiet_music;
            case "video": return R.drawable.ic_quiet_video;
            case "display": return R.drawable.ic_quiet_display;
            case "settings": return R.drawable.ic_quiet_settings;
            case "performance": return R.drawable.ic_quiet_performance;
            case "power": return R.drawable.ic_quiet_power;
            case "back": return R.drawable.ic_quiet_back;
            case "arrow-left": return R.drawable.ic_quiet_arrow_left;
            case "arrow-right": return R.drawable.ic_quiet_arrow_right;
            case "check": return R.drawable.ic_quiet_check;
            case "touch": return R.drawable.ic_quiet_touch;
            case "info": return R.drawable.ic_quiet_info;
            default: return 0;
        }
    }

    private static boolean containsIgnoreCase(List<String> list, String needle) {
        if (list == null || needle == null) return false;
        for (final String item : list) {
            if (item != null && item.equalsIgnoreCase(needle)) return true;
        }
        return false;
    }

    private LinearLayout makeSectionCard(Context ctx) {
        final LinearLayout cardBox = new LinearLayout(ctx);
        cardBox.setOrientation(LinearLayout.VERTICAL);
        cardBox.setPadding(dp(12f), dp(10f), dp(12f), dp(10f));
        cardBox.setBackground(StudioDrawables.card(
            ctx, palette.surface, palette.hairline, 14f, 0.7f));
        return cardBox;
    }

    private void addSection(Context ctx, String title, View content) {
        body.addView(makeMiniLabel(ctx, title), UiModels.bottomMarginLp(ctx, 5f));
        body.addView(content, UiModels.bottomMarginLp(ctx, 12f));
    }

    private TextView makeMiniLabel(Context ctx, String text) {
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(palette.inkMuted);
        return tv;
    }

    private void addToggleRow(Context ctx, LinearLayout parent, String title, String subtitle,
                              boolean checked, Runnable onToggle) {
        final LinearLayout row = new LinearLayout(ctx);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(7f), 0, dp(7f));
        row.setOnClickListener(v -> onToggle.run());

        final LinearLayout textCol = new LinearLayout(ctx);
        textCol.setOrientation(LinearLayout.VERTICAL);
        final TextView tv = new TextView(ctx);
        tv.setText(title);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(palette.ink);
        textCol.addView(tv);
        if (subtitle != null && !subtitle.isEmpty()) {
            final TextView sv = new TextView(ctx);
            sv.setText(subtitle);
            sv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
            sv.setTextColor(palette.inkMuted);
            textCol.addView(sv);
        }
        row.addView(textCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final FrameLayout pill = new FrameLayout(ctx);
        pill.setBackground(StudioDrawables.pill(
            ctx, checked ? palette.accent : palette.subtle,
            checked ? Color.TRANSPARENT : palette.hairline, checked ? 0f : 0.7f));
        final View knob = new View(ctx);
        knob.setBackground(StudioDrawables.circleDot(checked ? palette.accentFg : palette.inkMuted));
        final LayoutParams kLp = new LayoutParams(dp(16f), dp(16f),
            (checked ? Gravity.END : Gravity.START) | Gravity.CENTER_VERTICAL);
        kLp.setMargins(dp(3f), 0, dp(3f), 0);
        pill.addView(knob, kLp);
        final LinearLayout.LayoutParams pLp = new LinearLayout.LayoutParams(dp(40f), dp(22f));
        pLp.leftMargin = dp(10f);
        row.addView(pill, pLp);

        parent.addView(row);
    }

    private EditText makeTextInput(Context ctx, String initial, String hint, boolean multiLine) {
        final EditText et = new EditText(ctx);
        et.setText(initial != null ? initial : "");
        et.setHint(hint);
        et.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        et.setTextColor(palette.ink);
        et.setHintTextColor(palette.inkMuted);
        et.setPadding(dp(11f), dp(9f), dp(11f), dp(9f));
        et.setBackground(StudioDrawables.card(
            ctx, palette.subtle, palette.hairline, 10f, 0.8f));
        if (multiLine) {
            et.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
            et.setMinLines(2);
            et.setMaxLines(4);
            et.setGravity(Gravity.TOP | Gravity.START);
        } else {
            et.setSingleLine(true);
            et.setInputType(InputType.TYPE_CLASS_TEXT);
        }
        return et;
    }

    private TextView makePillChip(Context ctx, String text, boolean active, boolean enabled, Runnable onTap) {
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        tv.setTextColor(active ? palette.accentFg : palette.inkSecondary);
        tv.setGravity(Gravity.CENTER);
        tv.setMaxLines(1);
        tv.setEllipsize(TextUtils.TruncateAt.END);
        tv.setPadding(dp(10f), dp(5f), dp(10f), dp(5f));
        tv.setMinHeight(dp(28f));
        tv.setBackground(StudioDrawables.card(
            ctx, active ? palette.accent : palette.subtle,
            active ? Color.TRANSPARENT : palette.softHairline, 8f, active ? 0f : 0.6f));
        tv.setEnabled(enabled);
        tv.setAlpha(enabled ? 1f : 0.5f);
        if (enabled) {
            UiModels.attachPressScale(tv);
            tv.setOnClickListener(v -> onTap.run());
        }
        return tv;
    }

    private TextView makeKeyChip(Context ctx, String text, boolean active, Runnable onTap) {
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        tv.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        tv.setTextColor(active ? palette.accentFg : palette.inkSecondary);
        tv.setGravity(Gravity.CENTER);
        tv.setMinWidth(dp(34f));
        tv.setMinHeight(dp(26f));
        tv.setPadding(dp(8f), dp(4f), dp(8f), dp(4f));
        tv.setBackground(StudioDrawables.card(
            ctx, active ? palette.accent : palette.subtle,
            active ? Color.TRANSPARENT : palette.softHairline, 6f, active ? 0f : 0.6f));
        UiModels.attachPressScale(tv);
        tv.setOnClickListener(v -> onTap.run());
        return tv;
    }

    private TextView makeSolidChip(Context ctx, String text, int fg, int bg, Runnable onTap) {
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(fg);
        tv.setGravity(Gravity.CENTER);
        tv.setPadding(dp(11f), dp(5f), dp(11f), dp(5f));
        tv.setMinHeight(dp(28f));
        tv.setBackground(StudioDrawables.card(ctx, bg, Color.TRANSPARENT, 8f, 0f));
        UiModels.attachPressScale(tv);
        tv.setOnClickListener(v -> onTap.run());
        return tv;
    }

    private View makeIconTextChip(Context ctx, int iconRes, String text, boolean active,
                                  boolean enabled, Runnable onTap) {
        final LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.HORIZONTAL);
        box.setGravity(Gravity.CENTER_VERTICAL);
        box.setPadding(dp(9f), dp(5f), dp(10f), dp(5f));
        box.setMinimumHeight(dp(28f));
        box.setBackground(StudioDrawables.card(
            ctx, active ? palette.accentSoft : palette.subtle,
            active ? palette.accentBorder : palette.softHairline, 8f, 0.7f));
        final int fg = active ? palette.accent : palette.inkSecondary;
        box.addView(UiIcons.decorativeImage(ctx, iconRes, fg, 12f), UiModels.rightMarginLp(ctx, 4f));
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTextColor(fg);
        box.addView(tv);
        box.setEnabled(enabled);
        box.setAlpha(enabled ? 1f : 0.45f);
        if (enabled) {
            UiModels.attachPressScale(box);
            box.setOnClickListener(v -> onTap.run());
        }
        return box;
    }

    private View makePlusTextChip(Context ctx, String text, boolean enabled, Runnable onTap) {
        final LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.HORIZONTAL);
        box.setGravity(Gravity.CENTER_VERTICAL);
        box.setPadding(dp(9f), dp(5f), dp(10f), dp(5f));
        box.setMinimumHeight(dp(28f));
        box.setBackground(StudioDrawables.card(
            ctx, palette.accentSoft, palette.accentBorder, 8f, 0.7f));
        box.addView(makePlusIcon(palette.accent, 12f, 9f), UiModels.rightMarginLp(ctx, 4f));
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(palette.accent);
        box.addView(tv);
        box.setEnabled(enabled);
        box.setAlpha(enabled ? 1f : 0.45f);
        if (enabled) {
            UiModels.attachPressScale(box);
            box.setOnClickListener(v -> onTap.run());
        }
        return box;
    }

    private View makeRemovableAppChip(Context ctx, String label, Runnable onTap) {
        final LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.HORIZONTAL);
        box.setGravity(Gravity.CENTER_VERTICAL);
        box.setPadding(dp(9f), dp(4f), dp(7f), dp(4f));
        box.setMinimumHeight(dp(26f));
        box.setBackground(StudioDrawables.card(
            ctx, palette.accentSoft, palette.accentBorder, 8f, 0.7f));
        final TextView tv = new TextView(ctx);
        tv.setText(label);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        tv.setTextColor(palette.accent);
        box.addView(tv, UiModels.rightMarginLp(ctx, 4f));
        box.addView(UiIcons.decorativeImage(ctx, R.drawable.ic_quiet_close, palette.accent, 10f),
            new LinearLayout.LayoutParams(dp(10f), dp(10f)));
        UiModels.attachPressScale(box);
        box.setOnClickListener(v -> onTap.run());
        return box;
    }

    private View makeDangerChip(Context ctx, String text, Runnable onTap) {
        final LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.HORIZONTAL);
        box.setGravity(Gravity.CENTER_VERTICAL);
        box.setPadding(dp(9f), dp(5f), dp(10f), dp(5f));
        box.setMinimumHeight(dp(28f));
        box.setBackground(StudioDrawables.card(
            ctx, palette.dangerSoft, palette.dangerBorder, 8f, 0.7f));
        box.addView(UiIcons.decorativeImage(ctx, R.drawable.ic_quiet_trash, palette.danger, 12f),
            UiModels.rightMarginLp(ctx, 4f));
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(palette.danger);
        box.addView(tv);
        UiModels.attachPressScale(box);
        box.setOnClickListener(v -> onTap.run());
        return box;
    }

    private ImageButton makeIconBtn(Context ctx, int iconRes, String desc) {
        final ImageButton btn = new ImageButton(ctx);
        btn.setImageResource(iconRes);
        btn.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        btn.setPadding(dp(6f), dp(6f), dp(6f), dp(6f));
        btn.setContentDescription(desc);
        UiIcons.tint(btn, palette.inkSecondary);
        btn.setBackground(StudioDrawables.card(ctx, palette.subtle, Color.TRANSPARENT, 9f, 0f));
        UiModels.attachPressScale(btn);
        return btn;
    }

    private View makeSmallIconBtn(Context ctx, int iconRes, String desc, boolean enabled, Runnable onTap) {
        final FrameLayout btn = new FrameLayout(ctx);
        btn.setContentDescription(desc);
        btn.setBackground(StudioDrawables.card(
            ctx, palette.subtle, palette.softHairline, 7f, 0.7f));
        btn.addView(UiIcons.decorativeImage(ctx, iconRes,
            enabled ? palette.inkSecondary : palette.inkMuted, 13f),
            new LayoutParams(dp(13f), dp(13f), Gravity.CENTER));
        btn.setEnabled(enabled);
        btn.setAlpha(enabled ? 1f : 0.4f);
        if (enabled) {
            UiModels.attachPressScale(btn);
            btn.setOnClickListener(v -> onTap.run());
        }
        btn.setLayoutParams(new LinearLayout.LayoutParams(dp(28f), dp(26f)));
        return btn;
    }

    private FrameLayout makePlusIcon(int color, float boxDp, float armDp) {
        final FrameLayout box = new FrameLayout(getContext());
        final int armPx = dp(armDp);
        final int thickPx = Math.max(2, dp(1.5f));
        final View hBar = new View(getContext());
        hBar.setBackground(makeSolidBar(color));
        box.addView(hBar, new LayoutParams(armPx, thickPx, Gravity.CENTER));
        final View vBar = new View(getContext());
        vBar.setBackground(makeSolidBar(color));
        box.addView(vBar, new LayoutParams(thickPx, armPx, Gravity.CENTER));
        final int boxPx = dp(boxDp);
        box.setLayoutParams(new LinearLayout.LayoutParams(boxPx, boxPx));
        return box;
    }

    private static GradientDrawable makeSolidBar(int color) {
        final GradientDrawable gd = new GradientDrawable();
        gd.setShape(GradientDrawable.RECTANGLE);
        gd.setColor(color);
        gd.setCornerRadius(2f);
        return gd;
    }

    private LinearLayout.LayoutParams weightLp(int leftMargin, float weight, int rightMargin) {
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, weight);
        lp.leftMargin = leftMargin;
        lp.rightMargin = rightMargin;
        return lp;
    }

    private int dp(float val) {
        return DeviceLayout.dp(getContext(), val);
    }

    private static final class WrapFlowLayout extends ViewGroup {
        private final int hGapPx;
        private final int vGapPx;

        WrapFlowLayout(Context context, int hGapPx, int vGapPx) {
            super(context);
            this.hGapPx = hGapPx;
            this.vGapPx = vGapPx;
        }

        @Override
        protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
            final int maxW = MeasureSpec.getMode(widthMeasureSpec) == MeasureSpec.UNSPECIFIED
                ? Integer.MAX_VALUE : MeasureSpec.getSize(widthMeasureSpec);
            final int availW = Math.max(1, maxW - getPaddingLeft() - getPaddingRight());
            int x = 0, y = 0, rowH = 0, maxLineW = 0;
            for (int i = 0; i < getChildCount(); i++) {
                final View child = getChildAt(i);
                if (child.getVisibility() == GONE) continue;
                measureChild(child, widthMeasureSpec, heightMeasureSpec);
                final int cw = child.getMeasuredWidth();
                final int ch = child.getMeasuredHeight();
                if (x > 0 && x + cw > availW) {
                    maxLineW = Math.max(maxLineW, x - hGapPx);
                    x = 0;
                    y += rowH + vGapPx;
                    rowH = 0;
                }
                x += cw + hGapPx;
                rowH = Math.max(rowH, ch);
            }
            if (x > 0) maxLineW = Math.max(maxLineW, x - hGapPx);
            final int totalH = (rowH > 0 ? (y + rowH) : 0) + getPaddingTop() + getPaddingBottom();
            final int desiredW = MeasureSpec.getMode(widthMeasureSpec) == MeasureSpec.EXACTLY
                ? maxW : (maxLineW + getPaddingLeft() + getPaddingRight());
            setMeasuredDimension(
                resolveSize(desiredW, widthMeasureSpec),
                resolveSize(totalH, heightMeasureSpec));
        }

        @Override
        protected void onLayout(boolean changed, int l, int t, int r, int b) {
            final int availW = Math.max(1, (r - l) - getPaddingLeft() - getPaddingRight());
            int x = getPaddingLeft(), y = getPaddingTop(), rowH = 0;
            final int rightLimit = getPaddingLeft() + availW;
            for (int i = 0; i < getChildCount(); i++) {
                final View child = getChildAt(i);
                if (child.getVisibility() == GONE) continue;
                final int cw = child.getMeasuredWidth();
                final int ch = child.getMeasuredHeight();
                if (x > getPaddingLeft() && x + cw > rightLimit) {
                    x = getPaddingLeft();
                    y += rowH + vGapPx;
                    rowH = 0;
                }
                child.layout(x, y, x + cw, y + ch);
                x += cw + hGapPx;
                rowH = Math.max(rowH, ch);
            }
        }
    }
}
