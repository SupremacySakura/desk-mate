package dev.deskmate.client;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.text.Editable;
import android.text.InputFilter;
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
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

/**
 * Quiet Squircle modal for customizing Touch Bar scenes, app/category auto-switch bindings,
 * and 4-8 slots with 4 safe action types (shortcut, system_action, text_snippet, modifier_hold).
 */
final class TouchBarEditorModal extends FrameLayout {
    interface Callbacks {
        void onChangeConfig(TouchBarCustomScenes.TouchBarConfig next);
        void onClose();
    }

    private static final int COLOR_SCRIM = 0x8C000000;
    private static final int COLOR_CARD_BG = 0xEB141822;
    private static final int COLOR_CARD_BORDER = 0x1EFFFFFF;
    private static final int COLOR_PANE_BG = 0xFF0F1219;
    private static final int COLOR_PANE_BORDER = 0x14FFFFFF;
    private static final int COLOR_INK_PRIMARY = 0xFFF4F6FA;
    private static final int COLOR_INK_SECONDARY = 0xFFD2D8E4;
    private static final int COLOR_INK_MUTED = 0xFF848D9E;
    private int accentColor() {
        return StudioDrawables.palette(getContext()).accent;
    }

    private static final String[] ACTION_IDS = {
        TouchBarCustomScenes.ACTION_SHORTCUT,
        TouchBarCustomScenes.ACTION_SYSTEM,
        TouchBarCustomScenes.ACTION_TEXT_SNIPPET,
        TouchBarCustomScenes.ACTION_MODIFIER_HOLD
    };
    private static final String[] ACTION_LABELS = {
        "快捷键", "系统动作", "短文本", "按住修饰键"
    };

    private static final String[] ACCENT_LABELS = {
        "中性", "钴蓝", "琥珀", "翠绿", "紫罗兰", "珊瑚红"
    };

    private final boolean isPhone;
    private final Callbacks callbacks;
    private final Handler handler = new Handler(Looper.getMainLooper());

    private TouchBarCustomScenes.TouchBarConfig config = TouchBarCustomScenes.createDefaultConfig();
    private List<TouchBarCustomScenes.RecentAppRecord> recentApps = new ArrayList<>();
    private boolean isMac = true;
    private String foregroundAppId = "";
    private String foregroundAppName = "";
    private int foregroundAppCategory;

    private String selectedSceneId = TouchBarCustomScenes.SCENE_ID_GENERAL;
    private int selectedSlotIndex;
    private int phoneTab; // 0 = scenes/binding, 1 = slots/editor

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

    private final View scrimView;
    private final LinearLayout modalCard;
    private final TextView hostBadgeView;
    private final TextView preferLyricsChip;
    private final LinearLayout phoneTabBar;
    private final TextView phoneTabScenesBtn;
    private final TextView phoneTabSlotsBtn;
    private final LinearLayout leftPaneHost;
    private final LinearLayout rightPaneHost;

    private ScrollView leftScroll;
    private ScrollView rightScroll;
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
        setLayoutParams(new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        scrimView = new View(context);
        scrimView.setBackgroundColor(COLOR_SCRIM);
        scrimView.setOnClickListener(v -> closeModal());
        addView(scrimView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        modalCard = new BoundedCardLayout(context);
        modalCard.setOrientation(LinearLayout.VERTICAL);
        modalCard.setPadding(dp(isPhone ? 12f : 16f), dp(isPhone ? 10f : 14f),
            dp(isPhone ? 12f : 16f), dp(isPhone ? 10f : 14f));
        modalCard.setBackground(StudioDrawables.card(
            context, COLOR_CARD_BG, COLOR_CARD_BORDER, 18f, 0.8f));
        modalCard.setElevation(dp(16f));
        modalCard.setClickable(true);
        modalCard.setFocusable(true);

        // Header
        final LinearLayout header = new LinearLayout(context);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);

        final TextView title = new TextView(context);
        title.setText("自定义 Touch Bar 场景");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 14f : 15.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(COLOR_INK_PRIMARY);
        header.addView(title, UiModels.rightMarginLp(context, 8f));

        hostBadgeView = new TextView(context);
        hostBadgeView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        hostBadgeView.setTypeface(Typeface.DEFAULT_BOLD);
        hostBadgeView.setTextColor(accentColor());
        hostBadgeView.setPadding(dp(8f), dp(3f), dp(8f), dp(3f));
        hostBadgeView.setBackground(StudioDrawables.pill(
            context, StudioDrawables.withAlpha(accentColor(), 0x26),
            StudioDrawables.withAlpha(accentColor(), 0x66), 0.6f));
        header.addView(hostBadgeView, UiModels.rightMarginLp(context, 8f));

        header.addView(new View(context), new LinearLayout.LayoutParams(0, 1, 1f));

        preferLyricsChip = new TextView(context);
        preferLyricsChip.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        preferLyricsChip.setTypeface(Typeface.DEFAULT_BOLD);
        preferLyricsChip.setGravity(Gravity.CENTER);
        preferLyricsChip.setPadding(dp(9f), dp(4f), dp(9f), dp(4f));
        UiModels.attachPressScale(preferLyricsChip);
        preferLyricsChip.setOnClickListener(v -> {
            flushPendingDrafts();
            final TouchBarCustomScenes.TouchBarConfig next = config.copy();
            next.preferAppSceneOverLyrics = !next.preferAppSceneOverLyrics;
            commitConfig(next, false);
        });
        final LinearLayout.LayoutParams plLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(28f));
        plLp.rightMargin = dp(8f);
        header.addView(preferLyricsChip, plLp);

        final TextView doneBtn = new TextView(context);
        doneBtn.setText("完成");
        doneBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        doneBtn.setTypeface(Typeface.DEFAULT_BOLD);
        doneBtn.setTextColor(Color.WHITE);
        doneBtn.setGravity(Gravity.CENTER);
        doneBtn.setPadding(dp(15f), 0, dp(15f), 0);
        doneBtn.setBackground(StudioDrawables.pill(
            context, accentColor(), StudioDrawables.withAlpha(accentColor(), 0x99), 0.6f));
        UiModels.attachPressScale(doneBtn);
        doneBtn.setOnClickListener(v -> closeModal());
        header.addView(doneBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(29f)));

        modalCard.addView(header, UiModels.bottomMarginLp(context, isPhone ? 8f : 12f));

        // Phone tab bar
        phoneTabBar = new LinearLayout(context);
        phoneTabBar.setOrientation(LinearLayout.HORIZONTAL);
        phoneTabBar.setPadding(dp(3f), dp(3f), dp(3f), dp(3f));
        phoneTabBar.setBackground(StudioDrawables.card(context, 0xFF0A0D13, 0x14FFFFFF, 10f, 0.6f));
        phoneTabScenesBtn = makeTabButton(context, "场景与自动切换", 0);
        phoneTabSlotsBtn = makeTabButton(context, "槽位与动作编辑", 1);
        final LinearLayout.LayoutParams t1Lp = new LinearLayout.LayoutParams(0, dp(28f), 1f);
        t1Lp.rightMargin = dp(4f);
        phoneTabBar.addView(phoneTabScenesBtn, t1Lp);
        phoneTabBar.addView(phoneTabSlotsBtn, new LinearLayout.LayoutParams(0, dp(28f), 1f));
        phoneTabBar.setVisibility(isPhone ? VISIBLE : GONE);
        if (isPhone) {
            modalCard.addView(phoneTabBar, UiModels.bottomMarginLp(context, 8f));
        }

        // Body panes
        final LinearLayout splitBody = new LinearLayout(context);
        splitBody.setOrientation(LinearLayout.HORIZONTAL);

        leftPaneHost = new LinearLayout(context);
        leftPaneHost.setOrientation(LinearLayout.VERTICAL);
        leftPaneHost.setPadding(dp(10f), dp(10f), dp(10f), dp(10f));
        leftPaneHost.setBackground(StudioDrawables.card(
            context, COLOR_PANE_BG, COLOR_PANE_BORDER, 14f, 0.6f));

        rightPaneHost = new LinearLayout(context);
        rightPaneHost.setOrientation(LinearLayout.VERTICAL);
        rightPaneHost.setPadding(dp(12f), dp(10f), dp(12f), dp(10f));
        rightPaneHost.setBackground(StudioDrawables.card(
            context, COLOR_PANE_BG, COLOR_PANE_BORDER, 14f, 0.6f));

        if (isPhone) {
            splitBody.addView(leftPaneHost, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
            splitBody.addView(rightPaneHost, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
        } else {
            final LinearLayout.LayoutParams lLp = new LinearLayout.LayoutParams(
                dp(272f), ViewGroup.LayoutParams.MATCH_PARENT);
            lLp.rightMargin = dp(12f);
            splitBody.addView(leftPaneHost, lLp);
            splitBody.addView(rightPaneHost, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
        }

        modalCard.addView(splitBody, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        addView(modalCard, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
    }

    private final class BoundedCardLayout extends LinearLayout {
        BoundedCardLayout(Context context) {
            super(context);
        }

        @Override
        protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
            final int parentW = MeasureSpec.getSize(widthMeasureSpec);
            final int parentH = MeasureSpec.getSize(heightMeasureSpec);
            final int targetW = parentW > 0
                ? Math.min(Math.round(parentW * (isPhone ? 0.96f : 0.93f)), dp(940f))
                : dp(900f);
            final int targetH = parentH > 0
                ? Math.min(Math.round(parentH * (isPhone ? 0.94f : 0.90f)), dp(630f))
                : dp(580f);
            if (!isPhone) {
                final int leftW = Math.min(dp(280f), Math.max(dp(220f), Math.round(targetW * 0.32f)));
                final ViewGroup.LayoutParams lp = leftPaneHost.getLayoutParams();
                if (lp != null && lp.width != leftW) {
                    lp.width = leftW;
                    leftPaneHost.setLayoutParams(lp);
                }
            }
            super.onMeasure(
                MeasureSpec.makeMeasureSpec(targetW, MeasureSpec.EXACTLY),
                MeasureSpec.makeMeasureSpec(targetH, MeasureSpec.EXACTLY));
        }
    }

    private TextView makeTabButton(Context ctx, String label, int idx) {
        final TextView tv = new TextView(ctx);
        tv.setText(label);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setGravity(Gravity.CENTER);
        UiModels.attachPressScale(tv);
        tv.setOnClickListener(v -> {
            if (phoneTab != idx) {
                flushPendingDrafts();
                phoneTab = idx;
                updatePhoneTabVisibility();
            }
        });
        return tv;
    }

    void open(TouchBarCustomScenes.TouchBarConfig cfg,
              List<TouchBarCustomScenes.RecentAppRecord> recents,
              boolean isMacHost,
              String activeSceneId,
              String fgAppId,
              String fgAppName,
              int fgAppCategory) {
        clearTimers();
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
        this.phoneTab = 0;
        this.renamingScene = false;
        this.confirmDeleteScene = false;
        this.confirmResetMenu = false;
        syncDraftsFromSelectedSlot();

        hostBadgeView.setText(isMac ? "macOS (⌘)" : "Windows (Ctrl)");
        setVisibility(VISIBLE);
        refreshHeaderControls();
        updatePhoneTabVisibility();
        rebuildLeftPane(true);
        rebuildRightPane(true);
        animateOpen();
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

    private void animateOpen() {
        scrimView.animate().cancel();
        modalCard.animate().cancel();
        if (!UiModels.areAnimationsEnabled(getContext())) {
            scrimView.setAlpha(1f);
            modalCard.setAlpha(1f);
            modalCard.setScaleX(1f);
            modalCard.setScaleY(1f);
            return;
        }
        scrimView.setAlpha(0f);
        scrimView.animate().alpha(1f).setDuration(180L).start();
        modalCard.setAlpha(0f);
        modalCard.setScaleX(0.96f);
        modalCard.setScaleY(0.96f);
        modalCard.animate().alpha(1f).scaleX(1f).scaleY(1f)
            .setDuration(220L).setInterpolator(UiModels.UI_SPRING_INTERPOLATOR).start();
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

    private void mutateSelectedSlot(SlotMutator mutator, boolean rebuildRight) {
        final TouchBarCustomScenes.TouchBarConfig next = config.copy();
        final TouchBarCustomScenes.TouchBarScene scene =
            TouchBarCustomScenes.findSceneById(next.scenes, selectedSceneId);
        if (scene == null || selectedSlotIndex < 0 || selectedSlotIndex >= scene.slots.size()) return;
        mutator.mutate(scene.slots.get(selectedSlotIndex));
        config = next;
        if (callbacks != null) {
            callbacks.onChangeConfig(next);
        }
        if (rebuildRight) {
            rebuildRightPane(false);
        }
    }

    private void commitConfig(TouchBarCustomScenes.TouchBarConfig next, boolean rebuildBoth) {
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
        refreshHeaderControls();
        if (rebuildBoth) {
            rebuildLeftPane(false);
            rebuildRightPane(false);
        }
    }

    private void refreshHeaderControls() {
        final boolean on = config.preferAppSceneOverLyrics;
        preferLyricsChip.setText(on ? "专属应用优先于歌词：开" : "专属应用优先于歌词：关");
        preferLyricsChip.setTextColor(on ? 0xFFB8D4FF : COLOR_INK_MUTED);
        preferLyricsChip.setBackground(StudioDrawables.pill(
            getContext(),
            on ? StudioDrawables.withAlpha(accentColor(), 0x26) : 0xFF1A1F2B,
            on ? StudioDrawables.withAlpha(accentColor(), 0x55) : 0x18FFFFFF, 0.6f));
    }

    private void updatePhoneTabVisibility() {
        if (!isPhone) {
            leftPaneHost.setVisibility(VISIBLE);
            rightPaneHost.setVisibility(VISIBLE);
            return;
        }
        leftPaneHost.setVisibility(phoneTab == 0 ? VISIBLE : GONE);
        rightPaneHost.setVisibility(phoneTab == 1 ? VISIBLE : GONE);
        styleTabButton(phoneTabScenesBtn, phoneTab == 0);
        styleTabButton(phoneTabSlotsBtn, phoneTab == 1);
    }

    private void styleTabButton(TextView tv, boolean active) {
        tv.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        tv.setTextColor(active ? Color.WHITE : COLOR_INK_MUTED);
        tv.setBackground(active
            ? StudioDrawables.card(getContext(), accentColor(), StudioDrawables.withAlpha(accentColor(), 0x99), 7f, 0.6f)
            : null);
    }

    // =========================================================================
    // Left Pane: Scenes List + Scene Operations + App/Category Binding
    // =========================================================================

    private void rebuildLeftPane(boolean resetScroll) {
        final Context ctx = getContext();
        final int prevY = (!resetScroll && leftScroll != null) ? leftScroll.getScrollY() : 0;
        leftPaneHost.removeAllViews();
        sceneRenameEdit = null;

        final TouchBarCustomScenes.TouchBarScene current = activeScene();

        // Top header: Scene list count + "+ 新建"
        final LinearLayout hdr = new LinearLayout(ctx);
        hdr.setOrientation(LinearLayout.HORIZONTAL);
        hdr.setGravity(Gravity.CENTER_VERTICAL);

        final TextView title = new TextView(ctx);
        title.setText("场景列表 (" + config.scenes.size() + "/" + TouchBarCustomScenes.MAX_SCENES + ")");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(COLOR_INK_SECONDARY);
        title.setFontFeatureSettings("tnum");
        hdr.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final boolean canAdd = config.scenes.size() < TouchBarCustomScenes.MAX_SCENES;
        final TextView addBtn = new TextView(ctx);
        addBtn.setText("+ 新建");
        addBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        addBtn.setTypeface(Typeface.DEFAULT_BOLD);
        addBtn.setTextColor(Color.WHITE);
        addBtn.setGravity(Gravity.CENTER);
        addBtn.setPadding(dp(10f), 0, dp(10f), 0);
        addBtn.setBackground(StudioDrawables.card(ctx, accentColor(), Color.TRANSPARENT, 7f, 0f));
        addBtn.setEnabled(canAdd);
        addBtn.setAlpha(canAdd ? 1f : 0.45f);
        if (canAdd) {
            UiModels.attachPressScale(addBtn);
            addBtn.setOnClickListener(v -> {
                flushPendingDrafts();
                final TouchBarCustomScenes.TouchBarConfig next =
                    TouchBarCustomScenes.createCustomScene(config, null);
                selectedSceneId = next.scenes.get(next.scenes.size() - 1).id;
                selectedSlotIndex = 0;
                renamingScene = true;
                sceneNameDraft = next.scenes.get(next.scenes.size() - 1).name;
                confirmDeleteScene = false;
                confirmResetMenu = false;
                commitConfig(next, true);
            });
        }
        hdr.addView(addBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(26f)));
        leftPaneHost.addView(hdr, UiModels.bottomMarginLp(ctx, 8f));

        leftScroll = new ScrollView(ctx);
        leftScroll.setVerticalScrollBarEnabled(true);
        final LinearLayout body = new LinearLayout(ctx);
        body.setOrientation(LinearLayout.VERTICAL);

        // Scene cards
        for (int i = 0; i < config.scenes.size(); i++) {
            final TouchBarCustomScenes.TouchBarScene s = config.scenes.get(i);
            final boolean sel = s.id.equals(current.id);
            final boolean pinned = s.id.equals(config.pinnedSceneId);

            final LinearLayout row = new LinearLayout(ctx);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(dp(9f), dp(8f), dp(9f), dp(8f));
            row.setBackground(StudioDrawables.card(
                ctx, sel ? 0xFF1D2C47 : 0xFF171B25,
                sel ? 0x705C92FF : 0x12FFFFFF, 10f, 0.6f));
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
                    rebuildLeftPane(false);
                    rebuildRightPane(true);
                }
            });

            final LinearLayout col = new LinearLayout(ctx);
            col.setOrientation(LinearLayout.VERTICAL);
            final TextView nameTv = new TextView(ctx);
            nameTv.setText(s.name + (pinned ? " · 已钉选" : ""));
            nameTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            nameTv.setTypeface(Typeface.DEFAULT_BOLD);
            nameTv.setTextColor(sel ? Color.WHITE : COLOR_INK_SECONDARY);
            nameTv.setMaxLines(1);
            nameTv.setEllipsize(TextUtils.TruncateAt.END);
            col.addView(nameTv);

            final String meta = (s.isBuiltIn ? "内置" : "自定义")
                + " · " + s.slots.size() + " 键"
                + (s.autoMatchAppIds.isEmpty() ? "" : (" · " + s.autoMatchAppIds.size() + " 应用"));
            final TextView metaTv = new TextView(ctx);
            metaTv.setText(meta);
            metaTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
            metaTv.setTextColor(sel ? 0xFFA8C6FF : COLOR_INK_MUTED);
            metaTv.setMaxLines(1);
            metaTv.setEllipsize(TextUtils.TruncateAt.END);
            col.addView(metaTv);

            row.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            body.addView(row, UiModels.bottomMarginLp(ctx, 6f));
        }

        // Selected scene action chips
        final WrapFlowLayout actionFlow = new WrapFlowLayout(ctx, dp(5f), dp(5f));
        actionFlow.addView(makeSmallChip(ctx, "重命名", renamingScene, () -> {
            renamingScene = !renamingScene;
            sceneNameDraft = current.name;
            confirmDeleteScene = false;
            confirmResetMenu = false;
            rebuildLeftPane(false);
        }));
        final boolean canDup = config.scenes.size() < TouchBarCustomScenes.MAX_SCENES;
        if (canDup) {
            actionFlow.addView(makeSmallChip(ctx, "复制", false, () -> {
                flushPendingDrafts();
                final TouchBarCustomScenes.TouchBarConfig next =
                    TouchBarCustomScenes.duplicateScene(config, current.id);
                selectedSceneId = next.scenes.get(next.scenes.size() - 1).id;
                selectedSlotIndex = 0;
                commitConfig(next, true);
            }));
        }
        final boolean isPinned = current.id.equals(config.pinnedSceneId);
        actionFlow.addView(makeSmallChip(ctx, isPinned ? "取消钉选" : "钉选场景", isPinned, () -> {
            flushPendingDrafts();
            final TouchBarCustomScenes.TouchBarConfig next = config.copy();
            next.pinnedSceneId = isPinned ? "" : current.id;
            commitConfig(next, true);
        }));
        actionFlow.addView(makeSmallChip(ctx, current.autoSwitchEnabled ? "自动切换：开" : "自动切换：关",
            current.autoSwitchEnabled, () -> {
                flushPendingDrafts();
                final TouchBarCustomScenes.TouchBarConfig next = config.copy();
                final TouchBarCustomScenes.TouchBarScene s =
                    TouchBarCustomScenes.findSceneById(next.scenes, current.id);
                if (s != null) s.autoSwitchEnabled = !s.autoSwitchEnabled;
                commitConfig(next, true);
            }));
        if (current.isBuiltIn) {
            actionFlow.addView(makeSmallChip(ctx, "恢复默认", confirmResetMenu, () -> {
                confirmResetMenu = !confirmResetMenu;
                renamingScene = false;
                confirmDeleteScene = false;
                rebuildLeftPane(false);
            }));
        } else if (config.scenes.size() > 1) {
            actionFlow.addView(makeDangerChip(ctx, "删除", () -> {
                confirmDeleteScene = !confirmDeleteScene;
                renamingScene = false;
                confirmResetMenu = false;
                rebuildLeftPane(false);
            }));
        }
        body.addView(actionFlow, UiModels.bottomMarginLp(ctx, 8f));

        // Inline rename / delete / reset bars
        if (renamingScene) {
            final LinearLayout bar = new LinearLayout(ctx);
            bar.setOrientation(LinearLayout.HORIZONTAL);
            bar.setGravity(Gravity.CENTER_VERTICAL);
            bar.setPadding(dp(8f), dp(6f), dp(8f), dp(6f));
            bar.setBackground(StudioDrawables.card(
                ctx, StudioDrawables.withAlpha(accentColor(), 0x1E),
                StudioDrawables.withAlpha(accentColor(), 0x55), 9f, 0.6f));

            sceneRenameEdit = new EditText(ctx);
            sceneRenameEdit.setSingleLine(true);
            sceneRenameEdit.setImeOptions(EditorInfo.IME_ACTION_DONE);
            sceneRenameEdit.setFilters(new InputFilter[] {
                new InputFilter.LengthFilter(TouchBarCustomScenes.MAX_SCENE_NAME_LEN)
            });
            sceneRenameEdit.setText(sceneNameDraft);
            sceneRenameEdit.setTextColor(COLOR_INK_PRIMARY);
            sceneRenameEdit.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            sceneRenameEdit.setPadding(dp(8f), dp(4f), dp(8f), dp(4f));
            sceneRenameEdit.setBackground(StudioDrawables.card(ctx, 0xFF0C0F16, 0x22FFFFFF, 7f, 0.6f));
            sceneRenameEdit.addTextChangedListener(new TextWatcher() {
                @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
                @Override public void onTextChanged(CharSequence s, int a, int b, int c) {}
                @Override public void afterTextChanged(Editable s) {
                    sceneNameDraft = s != null ? s.toString() : "";
                }
            });
            final LinearLayout.LayoutParams eLp = new LinearLayout.LayoutParams(0, dp(30f), 1f);
            eLp.rightMargin = dp(6f);
            bar.addView(sceneRenameEdit, eLp);
            bar.addView(makeSmallChip(ctx, "保存", true, () -> {
                final TouchBarCustomScenes.TouchBarConfig next = config.copy();
                final TouchBarCustomScenes.TouchBarScene s =
                    TouchBarCustomScenes.findSceneById(next.scenes, current.id);
                if (s != null) s.name = TouchBarCustomScenes.normalizeSceneName(sceneNameDraft);
                renamingScene = false;
                hideSoftKeyboard();
                commitConfig(next, true);
            }));
            body.addView(bar, UiModels.bottomMarginLp(ctx, 8f));
        } else if (confirmDeleteScene && !current.isBuiltIn) {
            final LinearLayout bar = new LinearLayout(ctx);
            bar.setOrientation(LinearLayout.HORIZONTAL);
            bar.setGravity(Gravity.CENTER_VERTICAL);
            bar.setPadding(dp(8f), dp(6f), dp(8f), dp(6f));
            bar.setBackground(StudioDrawables.card(ctx, 0xFF2C161B, 0x55FF5C77, 9f, 0.6f));
            final TextView msg = new TextView(ctx);
            msg.setText("确认删除「" + current.name + "」？");
            msg.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            msg.setTextColor(0xFFFFA8B8);
            bar.addView(msg, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            bar.addView(makeDangerChip(ctx, "确认", () -> {
                confirmDeleteScene = false;
                final TouchBarCustomScenes.TouchBarConfig next =
                    TouchBarCustomScenes.deleteScene(config, current.id);
                selectedSceneId = next.scenes.get(0).id;
                selectedSlotIndex = 0;
                commitConfig(next, true);
            }));
            body.addView(bar, UiModels.bottomMarginLp(ctx, 8f));
        } else if (confirmResetMenu && current.isBuiltIn) {
            final WrapFlowLayout resetFlow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
            resetFlow.addView(makeSmallChip(ctx, "重置当前场景", true, () -> {
                confirmResetMenu = false;
                commitConfig(TouchBarCustomScenes.resetBuiltInScene(config, current.id), true);
            }));
            resetFlow.addView(makeDangerChip(ctx, "重置全部默认", () -> {
                confirmResetMenu = false;
                selectedSceneId = TouchBarCustomScenes.SCENE_ID_GENERAL;
                selectedSlotIndex = 0;
                commitConfig(TouchBarCustomScenes.createDefaultConfig(), true);
            }));
            body.addView(resetFlow, UiModels.bottomMarginLp(ctx, 8f));
        }

        // Divider + App Binding Section
        body.addView(UiModels.makeHairlineDivider(ctx, 0x16FFFFFF, 0.8f), UiModels.bottomMarginLp(ctx, 8f));

        final TextView bindHdr = new TextView(ctx);
        bindHdr.setText("自动切换绑定（应用优先于分类）");
        bindHdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        bindHdr.setTypeface(Typeface.DEFAULT_BOLD);
        bindHdr.setTextColor(COLOR_INK_SECONDARY);
        body.addView(bindHdr, UiModels.bottomMarginLp(ctx, 6f));

        // One-click bind foreground app
        final boolean hasFg = !foregroundAppId.isEmpty();
        final boolean fgBound = hasFg && containsIgnoreCase(current.autoMatchAppIds, foregroundAppId);
        final TextView bindFgBtn = new TextView(ctx);
        bindFgBtn.setText(hasFg
            ? (fgBound ? ("已绑定前台：" + foregroundAppName) : ("+ 绑定当前前台应用：" + foregroundAppName))
            : "暂无电脑前台应用（切到目标应用后自动检测）");
        bindFgBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        bindFgBtn.setTypeface(Typeface.DEFAULT_BOLD);
        bindFgBtn.setTextColor(hasFg ? (fgBound ? 0xFF36CF8E : Color.WHITE) : COLOR_INK_MUTED);
        bindFgBtn.setMaxLines(1);
        bindFgBtn.setEllipsize(TextUtils.TruncateAt.END);
        bindFgBtn.setPadding(dp(10f), dp(7f), dp(10f), dp(7f));
        bindFgBtn.setBackground(StudioDrawables.card(
            ctx,
            hasFg ? (fgBound ? 0x2236CF8E : 0xFF22427A) : 0xFF151923,
            hasFg ? (fgBound ? 0x5536CF8E : 0x665C92FF) : 0x12FFFFFF,
            9f, 0.6f));
        if (hasFg) {
            UiModels.attachPressScale(bindFgBtn);
            bindFgBtn.setOnClickListener(v -> {
                flushPendingDrafts();
                final TouchBarCustomScenes.TouchBarConfig next = fgBound
                    ? TouchBarCustomScenes.unbindAppIdFromScene(config, current.id, foregroundAppId)
                    : TouchBarCustomScenes.bindAppIdToScene(config, current.id, foregroundAppId);
                commitConfig(next, true);
            });
        }
        body.addView(bindFgBtn, UiModels.bottomMarginLp(ctx, 7f));

        // Bound appIds chips
        if (!current.autoMatchAppIds.isEmpty()) {
            final WrapFlowLayout boundFlow = new WrapFlowLayout(ctx, dp(5f), dp(5f));
            for (final String boundId : current.autoMatchAppIds) {
                boundFlow.addView(makeSmallChip(ctx, boundId + " ×", true, () -> {
                    flushPendingDrafts();
                    commitConfig(
                        TouchBarCustomScenes.unbindAppIdFromScene(config, current.id, boundId), true);
                }));
            }
            body.addView(boundFlow, UiModels.bottomMarginLp(ctx, 7f));
        }

        // Recent seen apps
        if (!recentApps.isEmpty()) {
            final TextView recHdr = new TextView(ctx);
            recHdr.setText("最近见过的电脑应用（点击绑定/解绑）");
            recHdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
            recHdr.setTextColor(COLOR_INK_MUTED);
            body.addView(recHdr, UiModels.bottomMarginLp(ctx, 4f));

            final WrapFlowLayout recFlow = new WrapFlowLayout(ctx, dp(5f), dp(5f));
            final int showCount = Math.min(recentApps.size(), 12);
            for (int i = 0; i < showCount; i++) {
                final TouchBarCustomScenes.RecentAppRecord rec = recentApps.get(i);
                final boolean bound = containsIgnoreCase(current.autoMatchAppIds, rec.appId);
                recFlow.addView(makeSmallChip(ctx, rec.appName, bound, () -> {
                    flushPendingDrafts();
                    final TouchBarCustomScenes.TouchBarConfig next = bound
                        ? TouchBarCustomScenes.unbindAppIdFromScene(config, current.id, rec.appId)
                        : TouchBarCustomScenes.bindAppIdToScene(config, current.id, rec.appId);
                    commitConfig(next, true);
                }));
            }
            body.addView(recFlow, UiModels.bottomMarginLp(ctx, 8f));
        }

        // 8 Category chips
        final TextView catHdr = new TextView(ctx);
        catHdr.setText("按应用分类自动匹配");
        catHdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        catHdr.setTextColor(COLOR_INK_MUTED);
        body.addView(catHdr, UiModels.bottomMarginLp(ctx, 5f));

        final WrapFlowLayout catFlow = new WrapFlowLayout(ctx, dp(5f), dp(5f));
        for (int cat = TouchBarCustomScenes.APP_CATEGORY_MIN; cat <= TouchBarCustomScenes.APP_CATEGORY_MAX; cat++) {
            final int catVal = cat;
            final boolean active = current.autoMatchCategories.contains(catVal);
            catFlow.addView(makeSmallChip(ctx, TouchBarCustomScenes.appCategoryName(catVal), active, () -> {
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
                commitConfig(next, true);
            }));
        }
        body.addView(catFlow);

        leftScroll.addView(body, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        leftPaneHost.addView(leftScroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        if (prevY > 0) {
            leftScroll.post(() -> {
                if (leftScroll != null) leftScroll.scrollTo(0, prevY);
            });
        }
    }

    // =========================================================================
    // Right Pane: Live Touch Bar Preview (4-8 slots) + Slot Action Editor
    // =========================================================================

    private void rebuildRightPane(boolean resetScroll) {
        final Context ctx = getContext();
        final int prevY = (!resetScroll && rightScroll != null) ? rightScroll.getScrollY() : 0;
        rightPaneHost.removeAllViews();
        slotLabelEdit = null;
        snippetEdit = null;
        snippetByteCounter = null;

        final TouchBarCustomScenes.TouchBarScene scene = activeScene();
        final TouchBarCustomScenes.TouchBarSlot slot = activeSlot();
        if (slot == null) return;

        // Top: Preview bar header + slot add/reorder/delete controls
        final LinearLayout previewHdr = new LinearLayout(ctx);
        previewHdr.setOrientation(LinearLayout.HORIZONTAL);
        previewHdr.setGravity(Gravity.CENTER_VERTICAL);

        final TextView pTitle = new TextView(ctx);
        pTitle.setText("Touch Bar 实时预览（" + scene.slots.size() + "/" + TouchBarCustomScenes.MAX_SLOTS + "）");
        pTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        pTitle.setTypeface(Typeface.DEFAULT_BOLD);
        pTitle.setTextColor(COLOR_INK_SECONDARY);
        pTitle.setFontFeatureSettings("tnum");
        previewHdr.addView(pTitle, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final boolean canLeft = selectedSlotIndex > 0;
        final boolean canRight = selectedSlotIndex + 1 < scene.slots.size();
        final boolean canAddSlot = scene.slots.size() < TouchBarCustomScenes.MAX_SLOTS;
        final boolean canDelSlot = scene.slots.size() > TouchBarCustomScenes.MIN_SLOTS;

        previewHdr.addView(makeControlBtn(ctx, "←", canLeft, () -> {
            flushPendingDrafts();
            final TouchBarCustomScenes.TouchBarConfig next = config.copy();
            final TouchBarCustomScenes.TouchBarScene s =
                TouchBarCustomScenes.findSceneById(next.scenes, scene.id);
            if (TouchBarCustomScenes.moveSlotInScene(s, selectedSlotIndex, selectedSlotIndex - 1)) {
                selectedSlotIndex--;
                commitConfig(next, true);
            }
        }), UiModels.rightMarginLp(ctx, 4f));

        previewHdr.addView(makeControlBtn(ctx, "→", canRight, () -> {
            flushPendingDrafts();
            final TouchBarCustomScenes.TouchBarConfig next = config.copy();
            final TouchBarCustomScenes.TouchBarScene s =
                TouchBarCustomScenes.findSceneById(next.scenes, scene.id);
            if (TouchBarCustomScenes.moveSlotInScene(s, selectedSlotIndex, selectedSlotIndex + 1)) {
                selectedSlotIndex++;
                commitConfig(next, true);
            }
        }), UiModels.rightMarginLp(ctx, 4f));

        previewHdr.addView(makeControlBtn(ctx, "+ 槽位", canAddSlot, () -> {
            flushPendingDrafts();
            final TouchBarCustomScenes.TouchBarConfig next = config.copy();
            final TouchBarCustomScenes.TouchBarScene s =
                TouchBarCustomScenes.findSceneById(next.scenes, scene.id);
            if (TouchBarCustomScenes.addSlotToScene(s)) {
                selectedSlotIndex = s.slots.size() - 1;
                commitConfig(next, true);
            }
        }), UiModels.rightMarginLp(ctx, 4f));

        previewHdr.addView(makeControlBtn(ctx, "删除", canDelSlot, () -> {
            flushPendingDrafts();
            final TouchBarCustomScenes.TouchBarConfig next = config.copy();
            final TouchBarCustomScenes.TouchBarScene s =
                TouchBarCustomScenes.findSceneById(next.scenes, scene.id);
            if (TouchBarCustomScenes.removeSlotFromScene(s, selectedSlotIndex)) {
                selectedSlotIndex = Math.min(selectedSlotIndex, s.slots.size() - 1);
                commitConfig(next, true);
            }
        }));
        rightPaneHost.addView(previewHdr, UiModels.bottomMarginLp(ctx, 6f));

        // Live Touch Bar preview strip
        final HorizontalScrollView previewHsv = new HorizontalScrollView(ctx);
        previewHsv.setHorizontalScrollBarEnabled(false);
        previewHsv.setPadding(dp(6f), dp(6f), dp(6f), dp(6f));
        previewHsv.setBackground(StudioDrawables.card(ctx, 0xFF0A0D13, 0x24FFFFFF, 12f, 0.8f));

        final LinearLayout previewRow = new LinearLayout(ctx);
        previewRow.setOrientation(LinearLayout.HORIZONTAL);
        previewRow.setGravity(Gravity.CENTER_VERTICAL);
        for (int i = 0; i < scene.slots.size(); i++) {
            final int idx = i;
            final TouchBarCustomScenes.TouchBarSlot s = scene.slots.get(i);
            final boolean sel = (i == selectedSlotIndex);
            final int accentSolid = accentSolidColor(s.accentColor);
            final int bg = sel ? accentBgColor(s.accentColor, true) : accentBgColor(s.accentColor, false);
            final int border = sel ? accentSolid : accentBorderColor(s.accentColor);

            final LinearLayout cap = new LinearLayout(ctx);
            cap.setOrientation(LinearLayout.HORIZONTAL);
            cap.setGravity(Gravity.CENTER_VERTICAL);
            cap.setPadding(dp(9f), dp(5f), dp(9f), dp(5f));
            cap.setBackground(StudioDrawables.card(ctx, bg, border, 8f, sel ? 1.4f : 0.7f));
            UiModels.attachPressScale(cap);
            cap.setOnClickListener(v -> {
                if (idx != selectedSlotIndex) {
                    flushPendingDrafts();
                    selectedSlotIndex = idx;
                    syncDraftsFromSelectedSlot();
                    rebuildRightPane(true);
                }
            });

            final int iconRes = iconResForName(s.icon);
            if (iconRes != 0) {
                final ImageView iv = UiIcons.decorativeImage(ctx, iconRes, accentSolid, 12.5f);
                final LinearLayout.LayoutParams ivLp = new LinearLayout.LayoutParams(dp(12.5f), dp(12.5f));
                ivLp.rightMargin = dp(4f);
                cap.addView(iv, ivLp);
            }

            final LinearLayout tCol = new LinearLayout(ctx);
            tCol.setOrientation(LinearLayout.VERTICAL);
            final TextView lTv = new TextView(ctx);
            lTv.setText(s.label);
            lTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            lTv.setTypeface(Typeface.DEFAULT_BOLD);
            lTv.setTextColor(Color.WHITE);
            lTv.setMaxLines(1);
            tCol.addView(lTv);

            final TextView hTv = new TextView(ctx);
            hTv.setText(TouchBarCustomScenes.formatSlotHint(s, isMac));
            hTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9f);
            hTv.setTextColor(0x9AFFFFFF);
            hTv.setMaxLines(1);
            tCol.addView(hTv);
            cap.addView(tCol);

            final LinearLayout.LayoutParams cLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(36f));
            if (i + 1 < scene.slots.size()) cLp.rightMargin = dp(6f);
            previewRow.addView(cap, cLp);
        }
        previewHsv.addView(previewRow);
        rightPaneHost.addView(previewHsv, UiModels.bottomMarginLp(ctx, 10f));

        // Scrollable slot editor
        rightScroll = new ScrollView(ctx);
        rightScroll.setVerticalScrollBarEnabled(true);
        final LinearLayout editorBody = new LinearLayout(ctx);
        editorBody.setOrientation(LinearLayout.VERTICAL);
        editorBody.setPadding(0, 0, dp(4f), dp(6f));

        // 1. Label input (1-8 chars)
        final LinearLayout labelRow = new LinearLayout(ctx);
        labelRow.setOrientation(LinearLayout.HORIZONTAL);
        labelRow.setGravity(Gravity.CENTER_VERTICAL);

        final TextView lTitle = new TextView(ctx);
        lTitle.setText("名称（1–8 字）");
        lTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        lTitle.setTypeface(Typeface.DEFAULT_BOLD);
        lTitle.setTextColor(COLOR_INK_SECONDARY);
        labelRow.addView(lTitle, UiModels.rightMarginLp(ctx, 8f));

        slotLabelEdit = new EditText(ctx);
        slotLabelEdit.setSingleLine(true);
        slotLabelEdit.setImeOptions(EditorInfo.IME_ACTION_DONE);
        slotLabelEdit.setFilters(new InputFilter[] {
            new InputFilter.LengthFilter(TouchBarCustomScenes.MAX_LABEL_LEN)
        });
        slotLabelEdit.setTextColor(COLOR_INK_PRIMARY);
        slotLabelEdit.setHintTextColor(COLOR_INK_MUTED);
        slotLabelEdit.setHint("如：运行、截屏、常用语");
        slotLabelEdit.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        slotLabelEdit.setPadding(dp(10f), 0, dp(10f), 0);
        slotLabelEdit.setBackground(StudioDrawables.card(ctx, 0xFF0A0D13, 0x1EFFFFFF, 8f, 0.6f));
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
                rebuildRightPane(false);
                return true;
            }
            return false;
        });
        labelRow.addView(slotLabelEdit, new LinearLayout.LayoutParams(0, dp(32f), 1f));
        editorBody.addView(labelRow, UiModels.bottomMarginLp(ctx, 10f));

        // 2. Accent color picker (6 colors)
        final TextView accHdr = new TextView(ctx);
        accHdr.setText("强调色");
        accHdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        accHdr.setTypeface(Typeface.DEFAULT_BOLD);
        accHdr.setTextColor(COLOR_INK_SECONDARY);
        editorBody.addView(accHdr, UiModels.bottomMarginLp(ctx, 5f));

        final WrapFlowLayout accentFlow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
        for (int i = 0; i < TouchBarCustomScenes.ACCENT_COLORS.length; i++) {
            final String accId = TouchBarCustomScenes.ACCENT_COLORS[i];
            final boolean sel = accId.equals(slot.accentColor);
            final int swatchCol = accentSolidColor(accId);
            final LinearLayout chip = new LinearLayout(ctx);
            chip.setOrientation(LinearLayout.HORIZONTAL);
            chip.setGravity(Gravity.CENTER_VERTICAL);
            chip.setPadding(dp(9f), dp(4f), dp(9f), dp(4f));
            chip.setBackground(StudioDrawables.pill(
                ctx, sel ? accentBgColor(accId, true) : 0xFF171B25,
                sel ? swatchCol : 0x18FFFFFF, sel ? 1.2f : 0.6f));
            final View dot = new View(ctx);
            dot.setBackground(StudioDrawables.circleDot(swatchCol));
            final LinearLayout.LayoutParams dLp = new LinearLayout.LayoutParams(dp(8f), dp(8f));
            dLp.rightMargin = dp(5f);
            chip.addView(dot, dLp);
            final TextView tv = new TextView(ctx);
            tv.setText(ACCENT_LABELS[i]);
            tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            tv.setTextColor(sel ? Color.WHITE : COLOR_INK_SECONDARY);
            chip.addView(tv);
            UiModels.attachPressScale(chip);
            chip.setOnClickListener(v -> {
                flushPendingDrafts();
                mutateSelectedSlot(s -> s.accentColor = accId, true);
            });
            accentFlow.addView(chip);
        }
        editorBody.addView(accentFlow, UiModels.bottomMarginLp(ctx, 10f));

        // 3. Icon picker (23-item Quiet Glyph whitelist)
        final TextView iconHdr = new TextView(ctx);
        iconHdr.setText("图标（可选）");
        iconHdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        iconHdr.setTypeface(Typeface.DEFAULT_BOLD);
        iconHdr.setTextColor(COLOR_INK_SECONDARY);
        editorBody.addView(iconHdr, UiModels.bottomMarginLp(ctx, 5f));

        final HorizontalScrollView iconHsv = new HorizontalScrollView(ctx);
        iconHsv.setHorizontalScrollBarEnabled(false);
        final LinearLayout iconRow = new LinearLayout(ctx);
        iconRow.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < TouchBarCustomScenes.ICON_WHITELIST.length; i++) {
            final String iconName = TouchBarCustomScenes.ICON_WHITELIST[i];
            final boolean sel = iconName.equals(slot.icon);
            final FrameLayout box = new FrameLayout(ctx);
            box.setBackground(StudioDrawables.card(
                ctx, sel ? StudioDrawables.withAlpha(accentColor(), 0x38) : 0xFF171B25,
                sel ? accentColor() : 0x16FFFFFF, 8f, sel ? 1.1f : 0.6f));
            if (iconName.isEmpty()) {
                final TextView noneTv = new TextView(ctx);
                noneTv.setText("无");
                noneTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
                noneTv.setTextColor(sel ? Color.WHITE : COLOR_INK_MUTED);
                box.addView(noneTv, new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
            } else {
                final int res = iconResForName(iconName);
                if (res != 0) {
                    box.addView(UiIcons.decorativeImage(ctx, res, sel ? Color.WHITE : COLOR_INK_SECONDARY, 14f),
                        new FrameLayout.LayoutParams(dp(14f), dp(14f), Gravity.CENTER));
                }
            }
            UiModels.attachPressScale(box);
            box.setOnClickListener(v -> {
                flushPendingDrafts();
                mutateSelectedSlot(s -> s.icon = iconName, true);
            });
            final LinearLayout.LayoutParams bLp = new LinearLayout.LayoutParams(dp(30f), dp(30f));
            if (i + 1 < TouchBarCustomScenes.ICON_WHITELIST.length) bLp.rightMargin = dp(5f);
            iconRow.addView(box, bLp);
        }
        iconHsv.addView(iconRow);
        editorBody.addView(iconHsv, UiModels.bottomMarginLp(ctx, 10f));

        // 4. Action Type Segmented Control
        final TextView actHdr = new TextView(ctx);
        actHdr.setText("动作类型");
        actHdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        actHdr.setTypeface(Typeface.DEFAULT_BOLD);
        actHdr.setTextColor(COLOR_INK_SECONDARY);
        editorBody.addView(actHdr, UiModels.bottomMarginLp(ctx, 5f));

        final LinearLayout actSeg = new LinearLayout(ctx);
        actSeg.setOrientation(LinearLayout.HORIZONTAL);
        actSeg.setPadding(dp(3f), dp(3f), dp(3f), dp(3f));
        actSeg.setBackground(StudioDrawables.card(ctx, 0xFF0A0D13, 0x14FFFFFF, 10f, 0.6f));
        for (int i = 0; i < ACTION_IDS.length; i++) {
            final String aid = ACTION_IDS[i];
            final boolean active = aid.equals(slot.actionType);
            final TextView opt = new TextView(ctx);
            opt.setText(ACTION_LABELS[i]);
            opt.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            opt.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            opt.setTextColor(active ? Color.WHITE : COLOR_INK_MUTED);
            opt.setGravity(Gravity.CENTER);
            opt.setBackground(active
                ? StudioDrawables.card(ctx, accentColor(), StudioDrawables.withAlpha(accentColor(), 0x99), 7f, 0.6f) : null);
            UiModels.attachPressScale(opt);
            opt.setOnClickListener(v -> {
                if (!aid.equals(slot.actionType)) {
                    flushPendingDrafts();
                    mutateSelectedSlot(s -> {
                        s.actionType = aid;
                        if (TouchBarCustomScenes.ACTION_SHORTCUT.equals(aid) && s.hidUsage == 0) {
                            s.hidUsage = 0x06; // C
                            s.usePrimaryMod = true;
                        }
                    }, true);
                }
            });
            final LinearLayout.LayoutParams oLp = new LinearLayout.LayoutParams(0, dp(28f), 1f);
            if (i + 1 < ACTION_IDS.length) oLp.rightMargin = dp(3f);
            actSeg.addView(opt, oLp);
        }
        editorBody.addView(actSeg, UiModels.bottomMarginLp(ctx, 10f));

        // 5. Action-Specific Configurator
        if (TouchBarCustomScenes.ACTION_SHORTCUT.equals(slot.actionType)) {
            buildShortcutConfigurator(ctx, editorBody, slot);
        } else if (TouchBarCustomScenes.ACTION_SYSTEM.equals(slot.actionType)) {
            buildSystemActionConfigurator(ctx, editorBody, slot);
        } else if (TouchBarCustomScenes.ACTION_TEXT_SNIPPET.equals(slot.actionType)) {
            buildTextSnippetConfigurator(ctx, editorBody, slot);
        } else {
            buildModifierHoldConfigurator(ctx, editorBody, slot);
        }

        rightScroll.addView(editorBody, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        rightPaneHost.addView(rightScroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        if (prevY > 0) {
            rightScroll.post(() -> {
                if (rightScroll != null) rightScroll.scrollTo(0, prevY);
            });
        }
    }

    private void buildShortcutConfigurator(Context ctx, LinearLayout parent, TouchBarCustomScenes.TouchBarSlot slot) {
        final TextView modHdr = new TextView(ctx);
        modHdr.setText("修饰键（" + TouchBarCustomScenes.formatSlotHint(slot, isMac) + "）");
        modHdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        modHdr.setTypeface(Typeface.DEFAULT_BOLD);
        modHdr.setTextColor(COLOR_INK_SECONDARY);
        parent.addView(modHdr, UiModels.bottomMarginLp(ctx, 6f));

        final WrapFlowLayout modFlow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
        modFlow.addView(makeSmallChip(ctx, "自动主修饰 (" + (isMac ? "⌘" : "Ctrl") + ")",
            slot.usePrimaryMod, () -> mutateSelectedSlot(s -> {
                s.winOverride = null;
                s.usePrimaryMod = !s.usePrimaryMod;
            }, true)));
        modFlow.addView(makeSmallChip(ctx, "Ctrl", (slot.modMask & TouchBarCustomScenes.HID_MOD_CTRL) != 0,
            () -> toggleSlotModBit(TouchBarCustomScenes.HID_MOD_CTRL)));
        modFlow.addView(makeSmallChip(ctx, "Shift", (slot.modMask & TouchBarCustomScenes.HID_MOD_SHIFT) != 0,
            () -> toggleSlotModBit(TouchBarCustomScenes.HID_MOD_SHIFT)));
        modFlow.addView(makeSmallChip(ctx, isMac ? "Opt" : "Alt",
            (slot.modMask & TouchBarCustomScenes.HID_MOD_ALT) != 0,
            () -> toggleSlotModBit(TouchBarCustomScenes.HID_MOD_ALT)));
        modFlow.addView(makeSmallChip(ctx, isMac ? "Cmd" : "Win",
            (slot.modMask & TouchBarCustomScenes.HID_MOD_META) != 0,
            () -> toggleSlotModBit(TouchBarCustomScenes.HID_MOD_META)));
        parent.addView(modFlow, UiModels.bottomMarginLp(ctx, 10f));

        final TouchBarCustomScenes.ResolvedShortcut resolved =
            TouchBarCustomScenes.resolveShortcutForHost(slot, isMac);
        for (int g = 0; g < TabletExpressKeys.PICKER_GROUPS.size(); g++) {
            final TabletExpressKeys.KeyChoiceGroup group = TabletExpressKeys.PICKER_GROUPS.get(g);
            final TextView gTitle = new TextView(ctx);
            gTitle.setText(group.title);
            gTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
            gTitle.setTypeface(Typeface.DEFAULT_BOLD);
            gTitle.setTextColor(COLOR_INK_MUTED);
            parent.addView(gTitle, UiModels.bottomMarginLp(ctx, 5f));

            final WrapFlowLayout flow = new WrapFlowLayout(ctx, dp(5f), dp(5f));
            for (int c = 0; c < group.choices.size(); c++) {
                final TabletExpressKeys.KeyChoice choice = group.choices.get(c);
                final boolean chosen = (resolved.hidUsage == choice.usage);
                flow.addView(makeSmallChip(ctx, choice.displayLabel(isMac), chosen, () -> {
                    flushPendingDrafts();
                    mutateSelectedSlot(s -> {
                        s.winOverride = null;
                        s.hidUsage = choice.usage;
                    }, true);
                }));
            }
            parent.addView(flow, UiModels.bottomMarginLp(ctx, 8f));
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
        final TextView hdr = new TextView(ctx);
        hdr.setText("选择系统动作（直调 Touch Bar 语义动作）");
        hdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        hdr.setTypeface(Typeface.DEFAULT_BOLD);
        hdr.setTextColor(COLOR_INK_SECONDARY);
        parent.addView(hdr, UiModels.bottomMarginLp(ctx, 8f));

        final WrapFlowLayout flow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
        for (final int kind : TouchBarCustomScenes.ALLOWED_SYSTEM_ACTIONS) {
            final boolean sel = (slot.systemActionKind == kind);
            flow.addView(makeSmallChip(ctx, TouchBarCustomScenes.systemActionLabel(kind), sel, () -> {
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
        final TextView hdr = new TextView(ctx);
        hdr.setText("短文本内容（写入电脑剪贴板）");
        hdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        hdr.setTypeface(Typeface.DEFAULT_BOLD);
        hdr.setTextColor(COLOR_INK_SECONDARY);
        hdrRow.addView(hdr, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        snippetByteCounter = new TextView(ctx);
        snippetByteCounter.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        snippetByteCounter.setFontFeatureSettings("tnum");
        snippetByteCounter.setTextColor(COLOR_INK_MUTED);
        snippetByteCounter.setText(TouchBarCustomScenes.utf8ByteLength(snippetDraft)
            + " / " + TouchBarCustomScenes.MAX_TEXT_SNIPPET_UTF8_BYTES + " B");
        hdrRow.addView(snippetByteCounter);
        parent.addView(hdrRow, UiModels.bottomMarginLp(ctx, 6f));

        snippetEdit = new EditText(ctx);
        snippetEdit.setMinLines(3);
        snippetEdit.setMaxLines(4);
        snippetEdit.setGravity(Gravity.TOP | Gravity.START);
        snippetEdit.setHint("输入常用短文本、代码片段或邮箱地址（最多 256 字节 UTF-8）");
        snippetEdit.setHintTextColor(COLOR_INK_MUTED);
        snippetEdit.setTextColor(COLOR_INK_PRIMARY);
        snippetEdit.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        snippetEdit.setPadding(dp(10f), dp(8f), dp(10f), dp(8f));
        snippetEdit.setBackground(StudioDrawables.card(ctx, 0xFF0A0D13, 0x1EFFFFFF, 9f, 0.6f));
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
        parent.addView(snippetEdit, UiModels.bottomMarginLp(ctx, 10f));

        final LinearLayout pasteCard = new LinearLayout(ctx);
        pasteCard.setOrientation(LinearLayout.HORIZONTAL);
        pasteCard.setGravity(Gravity.CENTER_VERTICAL);
        pasteCard.setPadding(dp(11f), dp(8f), dp(11f), dp(8f));
        pasteCard.setBackground(StudioDrawables.card(ctx, 0xFF171B25, 0x14FFFFFF, 10f, 0.6f));

        final LinearLayout col = new LinearLayout(ctx);
        col.setOrientation(LinearLayout.VERTICAL);
        final TextView t1 = new TextView(ctx);
        t1.setText("发送后自动粘贴 (" + (isMac ? "⌘V" : "Ctrl+V") + ")");
        t1.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        t1.setTypeface(Typeface.DEFAULT_BOLD);
        t1.setTextColor(COLOR_INK_PRIMARY);
        col.addView(t1);
        final TextView t2 = new TextView(ctx);
        t2.setText("写入剪贴板约 80ms 后自动发送粘贴键；断连时自动取消防误发");
        t2.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        t2.setTextColor(COLOR_INK_MUTED);
        col.addView(t2);
        pasteCard.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final Switch sw = new Switch(ctx);
        sw.setChecked(slot.autoPaste);
        sw.setThumbTintList(new ColorStateList(
            new int[][] { { android.R.attr.state_checked }, {} },
            new int[] { Color.WHITE, 0xFFE2E6EE }));
        sw.setTrackTintList(new ColorStateList(
            new int[][] { { android.R.attr.state_checked }, {} },
            new int[] { accentColor(), 0xFF343B4B }));
        sw.setOnCheckedChangeListener((b, checked) -> {
            flushPendingDrafts();
            mutateSelectedSlot(s -> s.autoPaste = checked, true);
        });
        pasteCard.addView(sw);
        parent.addView(pasteCard);
    }

    private void buildModifierHoldConfigurator(Context ctx, LinearLayout parent, TouchBarCustomScenes.TouchBarSlot slot) {
        final TextView hdr = new TextView(ctx);
        hdr.setText("选择按住 / 锁定修饰键");
        hdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        hdr.setTypeface(Typeface.DEFAULT_BOLD);
        hdr.setTextColor(COLOR_INK_SECONDARY);
        parent.addView(hdr, UiModels.bottomMarginLp(ctx, 6f));

        final WrapFlowLayout flow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
        flow.addView(makeSmallChip(ctx, "自动主修饰 (" + (isMac ? "⌘" : "Ctrl") + ")",
            slot.usePrimaryMod, () -> {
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
            flow.addView(makeSmallChip(ctx, TouchBarCustomScenes.formatModifierLabel(u, isMac), sel, () -> {
                flushPendingDrafts();
                mutateSelectedSlot(s -> {
                    s.usePrimaryMod = false;
                    s.modifierUsage = u;
                }, true);
            }));
        }
        parent.addView(flow, UiModels.bottomMarginLp(ctx, 10f));

        final TextView tip = new TextView(ctx);
        tip.setText("短按（< 260ms）切换锁定状态，再次点击释放；长按（≥ 260ms）松手即释放。断连、退后台或切换场景时自动释放，防止卡键。");
        tip.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        tip.setLineSpacing(dp(2f), 1f);
        tip.setTextColor(COLOR_INK_MUTED);
        tip.setPadding(dp(10f), dp(8f), dp(10f), dp(8f));
        tip.setBackground(StudioDrawables.card(
            ctx, StudioDrawables.withAlpha(accentColor(), 0x1C),
            StudioDrawables.withAlpha(accentColor(), 0x38), 9f, 0.6f));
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

    private TextView makeSmallChip(Context ctx, String text, boolean active, Runnable onTap) {
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        tv.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        tv.setTextColor(active ? Color.WHITE : COLOR_INK_SECONDARY);
        tv.setGravity(Gravity.CENTER);
        tv.setPadding(dp(9f), dp(5f), dp(9f), dp(5f));
        tv.setBackground(StudioDrawables.card(
            ctx, active ? accentColor() : 0xFF1A1F2B,
            active ? StudioDrawables.withAlpha(accentColor(), 0x99) : 0x16FFFFFF, 8f, 0.6f));
        tv.setLayoutParams(new ViewGroup.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        UiModels.attachPressScale(tv);
        tv.setOnClickListener(v -> onTap.run());
        return tv;
    }

    private TextView makeDangerChip(Context ctx, String text, Runnable onTap) {
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(0xFFFF8A9D);
        tv.setGravity(Gravity.CENTER);
        tv.setPadding(dp(9f), dp(5f), dp(9f), dp(5f));
        tv.setBackground(StudioDrawables.card(ctx, 0xFF2D171D, 0x55FF5C77, 8f, 0.6f));
        tv.setLayoutParams(new ViewGroup.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        UiModels.attachPressScale(tv);
        tv.setOnClickListener(v -> onTap.run());
        return tv;
    }

    private TextView makeControlBtn(Context ctx, String text, boolean enabled, Runnable onTap) {
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(enabled ? COLOR_INK_PRIMARY : COLOR_INK_MUTED);
        tv.setGravity(Gravity.CENTER);
        tv.setPadding(dp(8f), dp(4f), dp(8f), dp(4f));
        tv.setBackground(StudioDrawables.card(ctx, 0xFF1A202D, 0x1CFFFFFF, 7f, 0.6f));
        tv.setEnabled(enabled);
        tv.setAlpha(enabled ? 1f : 0.4f);
        if (enabled) {
            UiModels.attachPressScale(tv);
            tv.setOnClickListener(v -> onTap.run());
        }
        return tv;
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
