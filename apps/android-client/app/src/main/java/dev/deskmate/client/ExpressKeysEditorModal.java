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

import java.util.List;

/**
 * In-page themed modal editor for multi-profile ExpressKeys customization.
 * Aligned 1:1 with VibeCodingEditorModal using pure Android Framework Views.
 */
final class ExpressKeysEditorModal extends FrameLayout {
    interface Callbacks {
        void onChangeConfig(TabletExpressKeys.Config next);
        void onClose();
    }

    private static final String[] ACTION_TYPE_IDS = {
        TabletExpressKeys.ACTION_KEY_TAP,
        TabletExpressKeys.ACTION_KEY_HOLD,
        TabletExpressKeys.ACTION_ERASER_TOGGLE,
        TabletExpressKeys.ACTION_PEN_SECONDARY_HOLD
    };
    private static final String[] ACTION_TYPE_LABELS = {
        "组合键点按", "按住保持", "软橡皮", "笔右键"
    };

    private final Callbacks callbacks;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private StudioDrawables.Palette palette;

    private TabletExpressKeys.Config config = TabletExpressKeys.createDefaultConfig();
    private boolean isMac = true;
    private int activeTab = 1; // 0 = profiles & list, 1 = key editor
    private int selectedSlotIndex;
    private String labelDraft = "";
    private boolean creatingProfile;
    private boolean renamingProfile;
    private String renamePlaceholderName = "";
    private String profileNameDraft = "";
    private boolean confirmDeleteProfile;
    private boolean confirmResetMenu;

    private boolean labelDirty;
    private boolean suppressLabelWatcher;
    private boolean suppressProfileRenameWatcher;

    private final LinearLayout card;
    private final TextView hostBadgeView;
    private final LinearLayout tabBar;
    private final TextView tabProfilesBtn;
    private final TextView tabEditorBtn;
    private final ScrollView bodyScroll;
    private final LinearLayout body;

    private EditText labelEditText;
    private EditText profileRenameEditText;
    private TextView previewInlineView;

    private final Runnable debouncedLabelCommit = () -> {
        if (!labelDirty) return;
        final String trimmed = labelDraft != null ? labelDraft.trim() : "";
        if (trimmed.isEmpty()) return;
        labelDirty = false;
        final String sanitized = trimmed.length() > TabletExpressKeys.MAX_LABEL_LEN
            ? trimmed.substring(0, TabletExpressKeys.MAX_LABEL_LEN)
            : trimmed;
        if (!sanitized.equals(activeSlot().label)) {
            mutateSelectedSlotWithoutRebuild(slot -> slot.label = sanitized);
        }
    };

    private final Runnable focusRenameInputTask = () -> {
        if (profileRenameEditText != null && profileRenameEditText.isAttachedToWindow()) {
            profileRenameEditText.requestFocus();
            profileRenameEditText.setSelection(
                profileRenameEditText.getText() != null ? profileRenameEditText.getText().length() : 0);
            final InputMethodManager imm =
                (InputMethodManager) getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
            if (imm != null) {
                imm.showSoftInput(profileRenameEditText, InputMethodManager.SHOW_IMPLICIT);
            }
        }
    };

    ExpressKeysEditorModal(Context context, Callbacks callbacks) {
        super(context);
        this.callbacks = callbacks;
        this.palette = StudioDrawables.palette(context);

        setLayoutParams(new LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        setBackgroundColor(0x88000000);
        setClickable(true);
        setFocusable(true);
        setOnClickListener(v -> closeModal());

        card = new BoundedModalCardLayout(context);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setClickable(true);
        card.setPadding(dp(16f), dp(14f), dp(16f), dp(14f));
        card.setBackground(StudioDrawables.card(
            context, palette.cardSolid, palette.hairline, 20f, 1f));

        // Header (matches VibeCodingEditorModal)
        final LinearLayout header = new LinearLayout(context);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);

        final TextView title = new TextView(context);
        title.setText("ExpressKeys 设置");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.ink);
        header.addView(title, UiModels.rightMarginLp(context, 8f));

        hostBadgeView = new TextView(context);
        hostBadgeView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        hostBadgeView.setTypeface(Typeface.DEFAULT_BOLD);
        hostBadgeView.setTextColor(palette.accent);
        hostBadgeView.setPadding(dp(8f), dp(3f), dp(8f), dp(3f));
        hostBadgeView.setBackground(StudioDrawables.card(
            context, palette.accentSoft, Color.TRANSPARENT, 6f, 0f));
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
        tabProfilesBtn = makeTabButton(context, "方案与列表", 0);
        tabEditorBtn = makeTabButton(context, "按键编辑", 1);
        final LinearLayout.LayoutParams t1Lp = new LinearLayout.LayoutParams(0, dp(32f), 1f);
        t1Lp.rightMargin = dp(4f);
        tabBar.addView(tabProfilesBtn, t1Lp);
        tabBar.addView(tabEditorBtn, new LinearLayout.LayoutParams(0, dp(32f), 1f));
        card.addView(tabBar, UiModels.bottomMarginLp(context, 10f));

        // Scrollable content body
        bodyScroll = new ScrollView(context);
        bodyScroll.setVerticalScrollBarEnabled(false);
        body = new LinearLayout(context);
        body.setOrientation(LinearLayout.VERTICAL);
        bodyScroll.addView(body, new LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(bodyScroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        addView(card, new LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
    }

    private final class BoundedModalCardLayout extends LinearLayout {
        BoundedModalCardLayout(Context context) {
            super(context);
        }

        @Override
        protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
            final int parentW = MeasureSpec.getSize(widthMeasureSpec);
            final int parentH = MeasureSpec.getSize(heightMeasureSpec);
            final int hMargin = dp(24f);
            final int vMargin = dp(20f);
            final int maxW = dp(620f);
            final int targetW = parentW > 0
                ? Math.min(Math.max(dp(300f), parentW - hMargin * 2), maxW)
                : maxW;
            final int targetH = parentH > 0
                ? Math.min(Math.round(parentH * 0.84f), parentH - vMargin * 2)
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
                flushLabelDraft();
                activeTab = idx;
                rebuild(true);
            }
        });
        return tv;
    }

    private void refreshTabStyles() {
        final TabletExpressKeys.Profile active = activeProfile();
        tabProfilesBtn.setText("方案与列表");
        tabEditorBtn.setText("按键编辑 (" + active.keys.size() + ")");
        styleTabButton(tabProfilesBtn, activeTab == 0);
        styleTabButton(tabEditorBtn, activeTab == 1);
    }

    private void styleTabButton(TextView tv, boolean active) {
        tv.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        tv.setTextColor(active ? palette.accentFg : palette.inkSecondary);
        tv.setBackground(active
            ? StudioDrawables.card(getContext(), palette.accent, Color.TRANSPARENT, 8f, 0f)
            : null);
    }

    void open(TabletExpressKeys.Config cfg, boolean isMacHost, int initialSlotIndex, String initialAction) {
        clearPendingTimers();
        this.palette = StudioDrawables.palette(getContext());
        this.config = TabletExpressKeys.cloneConfig(cfg);
        this.isMac = isMacHost;
        final TabletExpressKeys.Profile active = activeProfile();
        this.selectedSlotIndex = Math.min(
            Math.max(0, initialSlotIndex),
            Math.max(0, active.keys.size() - 1));
        this.labelDraft = active.keys.isEmpty() ? "" : active.keys.get(selectedSlotIndex).label;
        this.labelDirty = false;
        this.profileNameDraft = active.name;
        this.renamePlaceholderName = active.name;
        this.renamingProfile = false;
        this.confirmDeleteProfile = false;
        this.confirmResetMenu = false;
        this.creatingProfile = "new_profile".equals(initialAction)
            && this.config.profiles.size() < TabletExpressKeys.MAX_PROFILES;
        this.activeTab = this.creatingProfile ? 0 : 1;

        hostBadgeView.setText(isMac ? "macOS (⌘)" : "Windows (Ctrl)");
        refreshCardChrome();
        setVisibility(VISIBLE);
        rebuild(true);
        UiModels.animatePanelEnter(card, 12f, true);
    }

    void closeModal() {
        flushLabelDraft();
        clearPendingTimers();
        hideSoftKeyboard();
        setVisibility(GONE);
        if (callbacks != null) {
            callbacks.onClose();
        }
    }

    void dispose() {
        clearPendingTimers();
    }

    private void clearPendingTimers() {
        handler.removeCallbacks(debouncedLabelCommit);
        handler.removeCallbacks(focusRenameInputTask);
    }

    private void hideSoftKeyboard() {
        final InputMethodManager imm =
            (InputMethodManager) getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm != null && getWindowToken() != null) {
            imm.hideSoftInputFromWindow(getWindowToken(), 0);
        }
    }

    private TabletExpressKeys.Profile activeProfile() {
        return TabletExpressKeys.getActiveProfile(config);
    }

    private TabletExpressKeys.KeySlot activeSlot() {
        final TabletExpressKeys.Profile profile = activeProfile();
        final int idx = Math.min(Math.max(0, selectedSlotIndex), Math.max(0, profile.keys.size() - 1));
        return profile.keys.get(idx);
    }

    private void flushLabelDraft() {
        handler.removeCallbacks(debouncedLabelCommit);
        if (!labelDirty) return;
        labelDirty = false;
        final TabletExpressKeys.KeySlot current = activeSlot();
        final String normalized = TabletExpressKeys.sanitizeKeyLabel(labelDraft, current.label);
        labelDraft = normalized;
        if (labelEditText != null) {
            final String visibleText =
                labelEditText.getText() != null ? labelEditText.getText().toString() : "";
            if (!normalized.equals(visibleText)) {
                suppressLabelWatcher = true;
                labelEditText.setText(normalized);
                labelEditText.setSelection(normalized.length());
                suppressLabelWatcher = false;
            }
        }
        if (!normalized.equals(current.label)) {
            mutateSelectedSlotWithoutRebuild(slot -> slot.label = normalized);
        }
    }

    private void scheduleLabelCommit() {
        handler.removeCallbacks(debouncedLabelCommit);
        handler.postDelayed(debouncedLabelCommit, 280L);
    }

    private void commitConfig(TabletExpressKeys.Config next, Integer nextSlotIndex, boolean resetScroll) {
        handler.removeCallbacks(debouncedLabelCommit);
        labelDirty = false;
        this.config = next;
        final TabletExpressKeys.Profile profile = TabletExpressKeys.getActiveProfile(next);
        final int idx = nextSlotIndex != null
            ? Math.min(Math.max(0, nextSlotIndex), profile.keys.size() - 1)
            : Math.min(Math.max(0, selectedSlotIndex), profile.keys.size() - 1);
        this.selectedSlotIndex = idx;
        if (!profile.keys.isEmpty()) {
            this.labelDraft = profile.keys.get(idx).label;
        }
        if (!renamingProfile) {
            this.profileNameDraft = profile.name;
            this.renamePlaceholderName = profile.name;
        }
        if (callbacks != null) {
            callbacks.onChangeConfig(next);
        }
        rebuild(resetScroll);
    }

    private interface SlotMutator {
        void mutate(TabletExpressKeys.KeySlot slot);
    }

    private void mutateSelectedSlotWithoutRebuild(SlotMutator mutator) {
        final TabletExpressKeys.Config next = TabletExpressKeys.cloneConfig(config);
        final int pIdx = TabletExpressKeys.findProfileIndexById(next, next.activeProfileId);
        if (pIdx < 0) return;
        final List<TabletExpressKeys.KeySlot> keys = next.profiles.get(pIdx).keys;
        final int sIdx = Math.min(Math.max(0, selectedSlotIndex), keys.size() - 1);
        mutator.mutate(keys.get(sIdx));
        this.config = next;
        if (callbacks != null) {
            callbacks.onChangeConfig(next);
        }
        if (previewInlineView != null) {
            previewInlineView.setText("预览：" + TabletExpressKeys.formatShortcut(keys.get(sIdx), isMac));
        }
    }

    private void mutateSelectedSlot(SlotMutator mutator) {
        final TabletExpressKeys.Config next = TabletExpressKeys.cloneConfig(config);
        final int pIdx = TabletExpressKeys.findProfileIndexById(next, next.activeProfileId);
        if (pIdx < 0) return;
        final List<TabletExpressKeys.KeySlot> keys = next.profiles.get(pIdx).keys;
        final int sIdx = Math.min(Math.max(0, selectedSlotIndex), keys.size() - 1);
        if (labelDirty) {
            handler.removeCallbacks(debouncedLabelCommit);
            labelDirty = false;
            final String normalized = TabletExpressKeys.sanitizeKeyLabel(labelDraft, keys.get(sIdx).label);
            labelDraft = normalized;
            keys.get(sIdx).label = normalized;
        }
        mutator.mutate(keys.get(sIdx));
        this.config = next;
        if (callbacks != null) {
            callbacks.onChangeConfig(next);
        }
        rebuild(false);
    }

    private void selectProfile(String profileId) {
        if (profileId.equals(config.activeProfileId)) return;
        flushLabelDraft();
        creatingProfile = false;
        renamingProfile = false;
        confirmDeleteProfile = false;
        confirmResetMenu = false;
        final TabletExpressKeys.Config next = TabletExpressKeys.cloneConfig(config);
        next.activeProfileId = profileId;
        commitConfig(next, 0, false);
    }

    private void selectSlot(int index) {
        final TabletExpressKeys.Profile profile = activeProfile();
        if (index < 0 || index >= profile.keys.size()) return;
        flushLabelDraft();
        if (index == selectedSlotIndex) return;
        selectedSlotIndex = index;
        labelDraft = activeProfile().keys.get(index).label;
        rebuild(false);
    }

    private void addSlot() {
        flushLabelDraft();
        final TabletExpressKeys.Profile profile = activeProfile();
        if (profile.keys.size() >= TabletExpressKeys.MAX_SLOTS) return;
        final TabletExpressKeys.Config next = TabletExpressKeys.cloneConfig(config);
        final int pIdx = TabletExpressKeys.findProfileIndexById(next, next.activeProfileId);
        if (pIdx < 0) return;
        next.profiles.get(pIdx).keys.add(
            TabletExpressKeys.createNewSlot(next.profiles.get(pIdx).keys));
        commitConfig(next, next.profiles.get(pIdx).keys.size() - 1, false);
    }

    private void deleteSlot(int index) {
        flushLabelDraft();
        final TabletExpressKeys.Profile profile = activeProfile();
        if (profile.keys.size() <= TabletExpressKeys.MIN_SLOTS
                || index < 0 || index >= profile.keys.size()) return;
        final TabletExpressKeys.Config next = TabletExpressKeys.cloneConfig(config);
        final int pIdx = TabletExpressKeys.findProfileIndexById(next, next.activeProfileId);
        if (pIdx < 0) return;
        final int prevSelected = selectedSlotIndex;
        next.profiles.get(pIdx).keys.remove(index);
        final int remaining = next.profiles.get(pIdx).keys.size();
        int nextIdx = prevSelected;
        if (index < prevSelected) nextIdx = prevSelected - 1;
        else if (index == prevSelected) nextIdx = Math.min(index, remaining - 1);
        nextIdx = Math.min(Math.max(0, nextIdx), remaining - 1);
        commitConfig(next, nextIdx, false);
    }

    private void moveSlot(int index, int delta) {
        flushLabelDraft();
        final TabletExpressKeys.Profile profile = activeProfile();
        final int target = index + delta;
        if (target < 0 || target >= profile.keys.size()) return;
        final TabletExpressKeys.Config next = TabletExpressKeys.cloneConfig(config);
        final int pIdx = TabletExpressKeys.findProfileIndexById(next, next.activeProfileId);
        if (pIdx < 0) return;
        final List<TabletExpressKeys.KeySlot> keys = next.profiles.get(pIdx).keys;
        final TabletExpressKeys.KeySlot temp = keys.get(index);
        keys.set(index, keys.get(target));
        keys.set(target, temp);
        int nextSelected = selectedSlotIndex;
        if (selectedSlotIndex == index) nextSelected = target;
        else if (selectedSlotIndex == target) nextSelected = index;
        commitConfig(next, nextSelected, false);
    }

    private void createBlankProfile() {
        flushLabelDraft();
        if (config.profiles.size() >= TabletExpressKeys.MAX_PROFILES) return;
        creatingProfile = false;
        confirmDeleteProfile = false;
        confirmResetMenu = false;
        final TabletExpressKeys.Config next =
            TabletExpressKeys.createBlankProfileInConfig(config, null);
        this.config = next;
        final TabletExpressKeys.Profile created = TabletExpressKeys.getActiveProfile(next);
        this.selectedSlotIndex = 0;
        this.labelDraft = created.keys.isEmpty() ? "" : created.keys.get(0).label;
        this.renamePlaceholderName = created.name;
        this.profileNameDraft = "";
        this.renamingProfile = true;
        if (callbacks != null) callbacks.onChangeConfig(next);
        rebuild(false);
        focusRenameInput();
    }

    private void duplicateCurrentProfile() {
        flushLabelDraft();
        if (config.profiles.size() >= TabletExpressKeys.MAX_PROFILES) return;
        creatingProfile = false;
        confirmDeleteProfile = false;
        confirmResetMenu = false;
        final TabletExpressKeys.Config next =
            TabletExpressKeys.duplicateProfileInConfig(config, activeProfile().id, null);
        this.config = next;
        final TabletExpressKeys.Profile created = TabletExpressKeys.getActiveProfile(next);
        this.selectedSlotIndex = 0;
        this.labelDraft = created.keys.isEmpty() ? "" : created.keys.get(0).label;
        this.renamePlaceholderName = created.name;
        this.profileNameDraft = "";
        this.renamingProfile = true;
        if (callbacks != null) callbacks.onChangeConfig(next);
        rebuild(false);
        focusRenameInput();
    }

    private void focusRenameInput() {
        handler.removeCallbacks(focusRenameInputTask);
        handler.postDelayed(focusRenameInputTask, 80L);
    }

    private void toggleRenameBar() {
        creatingProfile = false;
        confirmDeleteProfile = false;
        confirmResetMenu = false;
        if (renamingProfile) {
            renamingProfile = false;
            hideSoftKeyboard();
            rebuild(false);
            return;
        }
        final TabletExpressKeys.Profile active = activeProfile();
        renamePlaceholderName = active.name;
        profileNameDraft = active.name;
        renamingProfile = true;
        rebuild(false);
        focusRenameInput();
    }

    private void saveProfileRename() {
        final TabletExpressKeys.Profile active = activeProfile();
        final TabletExpressKeys.Config next = TabletExpressKeys.renameProfileInConfig(
            config, active.id, profileNameDraft);
        final TabletExpressKeys.Profile renamed = TabletExpressKeys.getActiveProfile(next);
        this.config = next;
        this.profileNameDraft = renamed.name;
        this.renamePlaceholderName = renamed.name;
        this.renamingProfile = false;
        hideSoftKeyboard();
        if (callbacks != null) callbacks.onChangeConfig(next);
        rebuild(false);
    }

    private void deleteCurrentCustomProfile() {
        final TabletExpressKeys.Profile active = activeProfile();
        if (active.isBuiltIn || config.profiles.size() <= 1) {
            confirmDeleteProfile = false;
            rebuild(false);
            return;
        }
        final TabletExpressKeys.Config next =
            TabletExpressKeys.deleteCustomProfileInConfig(config, active.id);
        confirmDeleteProfile = false;
        renamingProfile = false;
        commitConfig(next, 0, false);
    }

    private void restoreCurrentProfileDefault() {
        flushLabelDraft();
        final TabletExpressKeys.Profile active = activeProfile();
        if (!active.isBuiltIn) return;
        final TabletExpressKeys.Config next =
            TabletExpressKeys.restoreSingleBuiltInProfile(config, active.id);
        confirmResetMenu = false;
        renamingProfile = false;
        commitConfig(next, 0, false);
    }

    private void restoreAllBuiltInDefaults() {
        flushLabelDraft();
        final TabletExpressKeys.Config next = TabletExpressKeys.restoreAllBuiltInProfiles(config);
        confirmResetMenu = false;
        creatingProfile = false;
        renamingProfile = false;
        confirmDeleteProfile = false;
        commitConfig(next, 0, false);
    }

    private void selectKeyChoice(TabletExpressKeys.KeyChoice choice) {
        mutateSelectedSlot(slot -> {
            TabletExpressKeys.materializeWinOverrideIfNeeded(slot, isMac);
            if (TabletExpressKeys.ACTION_KEY_HOLD.equals(slot.actionType) && choice.usePrimaryMod) {
                slot.usePrimaryMod = true;
                slot.hidUsage = 0;
            } else {
                if (TabletExpressKeys.ACTION_KEY_HOLD.equals(slot.actionType)) {
                    slot.usePrimaryMod = false;
                }
                slot.hidUsage = choice.usage;
            }
        });
    }

    private static boolean isKeyChoiceSelected(TabletExpressKeys.KeySlot slot,
                                               TabletExpressKeys.KeyChoice choice,
                                               boolean isMacHost) {
        if (TabletExpressKeys.ACTION_KEY_HOLD.equals(slot.actionType)) {
            if (choice.usePrimaryMod) {
                return slot.usePrimaryMod && slot.hidUsage == 0;
            }
            return !slot.usePrimaryMod && slot.hidUsage == choice.usage;
        }
        return TabletExpressKeys.effectiveTapHidUsage(slot, isMacHost) == choice.usage;
    }

    private void rebuild(boolean resetScroll) {
        final int prevY = (!resetScroll && bodyScroll != null) ? bodyScroll.getScrollY() : 0;
        refreshTabStyles();
        body.removeAllViews();
        labelEditText = null;
        profileRenameEditText = null;
        previewInlineView = null;

        final Context ctx = getContext();
        if (activeTab == 0) {
            buildProfilesTab(ctx);
        } else {
            buildEditorTab(ctx);
        }

        if (resetScroll) {
            bodyScroll.post(() -> bodyScroll.scrollTo(0, 0));
        } else if (prevY > 0) {
            bodyScroll.post(() -> bodyScroll.scrollTo(0, prevY));
        }
    }

    private View buildProfileStrip(Context ctx) {
        final HorizontalScrollView hsv = new HorizontalScrollView(ctx);
        hsv.setHorizontalScrollBarEnabled(false);
        final LinearLayout row = new LinearLayout(ctx);
        row.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < config.profiles.size(); i++) {
            final TabletExpressKeys.Profile p = config.profiles.get(i);
            final boolean isActive = p.id.equals(config.activeProfileId);
            final LinearLayout chip = new LinearLayout(ctx);
            chip.setOrientation(LinearLayout.HORIZONTAL);
            chip.setGravity(Gravity.CENTER_VERTICAL);
            chip.setPadding(dp(11f), 0, dp(11f), 0);
            chip.setBackground(StudioDrawables.card(
                ctx,
                isActive ? palette.accent : palette.subtle,
                isActive ? Color.TRANSPARENT : palette.softHairline,
                8f, isActive ? 0f : 0.7f));
            final TextView nameTv = new TextView(ctx);
            nameTv.setText(p.name);
            nameTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            nameTv.setTypeface(isActive ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            nameTv.setTextColor(isActive ? palette.accentFg : palette.inkSecondary);
            nameTv.setMaxLines(1);
            nameTv.setEllipsize(TextUtils.TruncateAt.END);
            nameTv.setMaxWidth(dp(132f));
            chip.addView(nameTv);
            if (!p.isBuiltIn) {
                final TextView badge = new TextView(ctx);
                badge.setText("自定义");
                badge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9.5f);
                badge.setTextColor(isActive ? palette.accentFg : palette.inkMuted);
                badge.setPadding(dp(4f), dp(1f), dp(4f), dp(1f));
                badge.setBackground(StudioDrawables.card(
                    ctx, isActive ? 0x26FFFFFF : palette.surface, Color.TRANSPARENT, 4f, 0f));
                final LinearLayout.LayoutParams bLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                bLp.leftMargin = dp(4f);
                chip.addView(badge, bLp);
            }
            UiModels.attachPressScale(chip);
            chip.setOnClickListener(v -> selectProfile(p.id));
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(30f));
            if (i + 1 < config.profiles.size()) lp.rightMargin = dp(6f);
            row.addView(chip, lp);
        }
        hsv.addView(row);
        return hsv;
    }

    // =========================================================================
    // Tab 0: Profile Manager + Ordered Slot List
    // =========================================================================

    private void buildProfilesTab(Context ctx) {
        final TabletExpressKeys.Profile active = activeProfile();

        final LinearLayout profCard = makeSectionCard(ctx);
        final LinearLayout pHead = new LinearLayout(ctx);
        pHead.setOrientation(LinearLayout.HORIZONTAL);
        pHead.setGravity(Gravity.CENTER_VERTICAL);
        final TextView pLbl = makeMiniLabel(ctx,
            "场景方案 (" + config.profiles.size() + "/" + TabletExpressKeys.MAX_PROFILES + ")");
        pLbl.setFontFeatureSettings("tnum");
        pHead.addView(pLbl, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final boolean canAdd = config.profiles.size() < TabletExpressKeys.MAX_PROFILES;
        pHead.addView(makePlusTextChip(ctx, "新增场景", canAdd, () -> {
            renamingProfile = false;
            confirmDeleteProfile = false;
            confirmResetMenu = false;
            creatingProfile = !creatingProfile;
            rebuild(false);
        }));
        profCard.addView(pHead, UiModels.bottomMarginLp(ctx, 8f));
        profCard.addView(buildProfileStrip(ctx), UiModels.bottomMarginLp(ctx, 8f));

        final WrapFlowLayout actionFlow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
        actionFlow.addView(makeIconTextChip(ctx, R.drawable.ic_quiet_edit, "重命名", renamingProfile, true, this::toggleRenameBar));
        actionFlow.addView(makeIconTextChip(ctx, R.drawable.ic_quiet_refresh, "恢复默认", confirmResetMenu, true, () -> {
            creatingProfile = false;
            renamingProfile = false;
            confirmDeleteProfile = false;
            confirmResetMenu = !confirmResetMenu;
            rebuild(false);
        }));
        if (!active.isBuiltIn && config.profiles.size() > 1) {
            actionFlow.addView(makeDangerChip(ctx, "删除方案", () -> {
                creatingProfile = false;
                renamingProfile = false;
                confirmResetMenu = false;
                confirmDeleteProfile = !confirmDeleteProfile;
                rebuild(false);
            }));
        }
        profCard.addView(actionFlow);

        // Expandable inline action bar
        if (creatingProfile) {
            final LinearLayout bar = new LinearLayout(ctx);
            bar.setOrientation(LinearLayout.VERTICAL);
            bar.setPadding(dp(10f), dp(9f), dp(10f), dp(9f));
            bar.setBackground(StudioDrawables.card(
                ctx, palette.accentSoft, palette.accentBorder, 10f, 0.7f));
            final WrapFlowLayout flow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
            flow.addView(makePlusSolidChip(ctx, "空白场景", this::createBlankProfile));
            flow.addView(makeIconTextChip(ctx, R.drawable.ic_quiet_copy,
                "基于「" + active.name + "」复制", false, true, this::duplicateCurrentProfile));
            flow.addView(makePillChip(ctx, "取消", false, true, () -> {
                creatingProfile = false;
                rebuild(false);
            }));
            bar.addView(flow);
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.topMargin = dp(8f);
            profCard.addView(bar, lp);
        } else if (renamingProfile) {
            final LinearLayout bar = new LinearLayout(ctx);
            bar.setOrientation(LinearLayout.HORIZONTAL);
            bar.setGravity(Gravity.CENTER_VERTICAL);
            bar.setPadding(dp(10f), dp(8f), dp(10f), dp(8f));
            bar.setBackground(StudioDrawables.card(
                ctx, palette.accentSoft, palette.accentBorder, 10f, 0.7f));

            profileRenameEditText = makeTextInput(ctx, profileNameDraft,
                "输入名称（留空用「" + renamePlaceholderName + "」）", false);
            profileRenameEditText.setImeOptions(EditorInfo.IME_ACTION_DONE);
            profileRenameEditText.setFilters(new InputFilter[] {
                new InputFilter.LengthFilter(TabletExpressKeys.MAX_PROFILE_NAME_LEN)
            });
            suppressProfileRenameWatcher = true;
            profileRenameEditText.setText(profileNameDraft);
            suppressProfileRenameWatcher = false;
            profileRenameEditText.addTextChangedListener(new TextWatcher() {
                @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
                @Override public void onTextChanged(CharSequence s, int a, int b, int c) {}
                @Override public void afterTextChanged(Editable s) {
                    if (!suppressProfileRenameWatcher) {
                        profileNameDraft = s != null ? s.toString() : "";
                    }
                }
            });
            profileRenameEditText.setOnEditorActionListener((v, actionId, event) -> {
                if (actionId == EditorInfo.IME_ACTION_DONE) {
                    saveProfileRename();
                    return true;
                }
                return false;
            });
            final LinearLayout.LayoutParams eLp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            eLp.rightMargin = dp(6f);
            bar.addView(profileRenameEditText, eLp);
            bar.addView(makeSolidChip(ctx, "保存", palette.accentFg, palette.accent, this::saveProfileRename),
                UiModels.rightMarginLp(ctx, 6f));
            bar.addView(makePillChip(ctx, "取消", false, true, () -> {
                renamingProfile = false;
                hideSoftKeyboard();
                rebuild(false);
            }));
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.topMargin = dp(8f);
            profCard.addView(bar, lp);
        } else if (confirmDeleteProfile && !active.isBuiltIn) {
            final LinearLayout bar = new LinearLayout(ctx);
            bar.setOrientation(LinearLayout.HORIZONTAL);
            bar.setGravity(Gravity.CENTER_VERTICAL);
            bar.setPadding(dp(10f), dp(8f), dp(10f), dp(8f));
            bar.setBackground(StudioDrawables.card(
                ctx, palette.dangerSoft, palette.dangerBorder, 10f, 0.7f));
            final TextView msg = new TextView(ctx);
            msg.setText("确认删除「" + active.name + "」？删除后无法撤销");
            msg.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            msg.setTextColor(palette.danger);
            msg.setMaxLines(1);
            msg.setEllipsize(TextUtils.TruncateAt.END);
            bar.addView(msg, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            bar.addView(makeSolidChip(ctx, "确认删除", Color.WHITE, palette.danger, this::deleteCurrentCustomProfile),
                UiModels.rightMarginLp(ctx, 6f));
            bar.addView(makePillChip(ctx, "取消", false, true, () -> {
                confirmDeleteProfile = false;
                rebuild(false);
            }));
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.topMargin = dp(8f);
            profCard.addView(bar, lp);
        } else if (confirmResetMenu) {
            final LinearLayout bar = new LinearLayout(ctx);
            bar.setOrientation(LinearLayout.VERTICAL);
            bar.setPadding(dp(10f), dp(9f), dp(10f), dp(9f));
            bar.setBackground(StudioDrawables.card(
                ctx, palette.warningSoft, palette.warningBorder, 10f, 0.7f));
            final TextView msg = new TextView(ctx);
            msg.setText("重置内置方案默认名称与按键：");
            msg.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            msg.setTypeface(Typeface.DEFAULT_BOLD);
            msg.setTextColor(palette.warning);
            bar.addView(msg, UiModels.bottomMarginLp(ctx, 6f));
            final WrapFlowLayout flow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
            if (active.isBuiltIn) {
                flow.addView(makeSolidChip(ctx, "恢复「" + active.name + "」",
                    palette.accentFg, palette.accent, this::restoreCurrentProfileDefault));
            }
            flow.addView(makePillChip(ctx, "重置全部内置方案", false, true, this::restoreAllBuiltInDefaults));
            flow.addView(makePillChip(ctx, "取消", false, true, () -> {
                confirmResetMenu = false;
                rebuild(false);
            }));
            bar.addView(flow);
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.topMargin = dp(8f);
            profCard.addView(bar, lp);
        }
        addSection(ctx, "场景管理", profCard);

        // Slot list card
        final LinearLayout listCard = makeSectionCard(ctx);
        final LinearLayout lHead = new LinearLayout(ctx);
        lHead.setOrientation(LinearLayout.HORIZONTAL);
        lHead.setGravity(Gravity.CENTER_VERTICAL);
        final TextView lLbl = makeMiniLabel(ctx,
            "按键列表 (" + active.keys.size() + "/" + TabletExpressKeys.MAX_SLOTS + ")");
        lLbl.setFontFeatureSettings("tnum");
        lHead.addView(lLbl, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        lHead.addView(makePlusTextChip(ctx, "新增按键",
            active.keys.size() < TabletExpressKeys.MAX_SLOTS, this::addSlot));
        listCard.addView(lHead, UiModels.bottomMarginLp(ctx, 8f));

        final List<TabletExpressKeys.KeySlot> keys = active.keys;
        for (int i = 0; i < keys.size(); i++) {
            final int idx = i;
            final TabletExpressKeys.KeySlot slot = keys.get(i);
            final boolean sel = (i == selectedSlotIndex);

            final LinearLayout row = new LinearLayout(ctx);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(dp(10f), dp(8f), dp(6f), dp(8f));
            row.setBackground(StudioDrawables.card(
                ctx,
                sel ? palette.accentSoft : palette.subtle,
                sel ? palette.accentBorder : palette.softHairline,
                10f, sel ? 1f : 0.7f));

            final LinearLayout selArea = new LinearLayout(ctx);
            selArea.setOrientation(LinearLayout.HORIZONTAL);
            selArea.setGravity(Gravity.CENTER_VERTICAL);
            selArea.setOnClickListener(v -> {
                flushLabelDraft();
                selectedSlotIndex = idx;
                labelDraft = activeProfile().keys.get(idx).label;
                activeTab = 1;
                rebuild(true);
            });

            final TextView idxTv = new TextView(ctx);
            idxTv.setText(String.valueOf(idx + 1));
            idxTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
            idxTv.setTypeface(Typeface.DEFAULT_BOLD);
            idxTv.setFontFeatureSettings("tnum");
            idxTv.setTextColor(sel ? palette.accentFg : palette.inkMuted);
            idxTv.setGravity(Gravity.CENTER);
            idxTv.setBackground(StudioDrawables.card(
                ctx, sel ? palette.accent : palette.surface, Color.TRANSPARENT, 6f, 0f));
            final LinearLayout.LayoutParams ibLp = new LinearLayout.LayoutParams(dp(20f), dp(20f));
            ibLp.rightMargin = dp(8f);
            selArea.addView(idxTv, ibLp);

            final LinearLayout col = new LinearLayout(ctx);
            col.setOrientation(LinearLayout.VERTICAL);
            final TextView nameTv = new TextView(ctx);
            nameTv.setText(slot.label);
            nameTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            nameTv.setTypeface(Typeface.DEFAULT_BOLD);
            nameTv.setTextColor(sel ? palette.accent : palette.ink);
            nameTv.setMaxLines(1);
            nameTv.setEllipsize(TextUtils.TruncateAt.END);
            col.addView(nameTv);
            final TextView subTv = new TextView(ctx);
            subTv.setText(TabletExpressKeys.formatShortcut(slot, isMac));
            subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
            subTv.setFontFeatureSettings("tnum");
            subTv.setTextColor(palette.inkMuted);
            subTv.setMaxLines(1);
            subTv.setEllipsize(TextUtils.TruncateAt.END);
            col.addView(subTv);
            selArea.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            row.addView(selArea, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            row.addView(makeListIconBtn(ctx, R.drawable.ic_quiet_chevron_up, palette.inkSecondary,
                "上移", idx > 0, () -> moveSlot(idx, -1)));
            row.addView(makeListIconBtn(ctx, R.drawable.ic_quiet_chevron_down, palette.inkSecondary,
                "下移", idx + 1 < keys.size(), () -> moveSlot(idx, 1)));
            row.addView(makeListIconBtn(ctx, R.drawable.ic_quiet_trash, palette.danger,
                "删除按键", keys.size() > TabletExpressKeys.MIN_SLOTS, () -> deleteSlot(idx)));

            listCard.addView(row, UiModels.bottomMarginLp(ctx, i + 1 < keys.size() ? 6f : 0f));
        }
        addSection(ctx, "排序与管理（点击编辑）", listCard);
    }

    // =========================================================================
    // Tab 1: Profile Strip + 2-Column Slot Grid + Key Editor Card
    // =========================================================================

    private void buildEditorTab(Context ctx) {
        final TabletExpressKeys.Profile active = activeProfile();
        final TabletExpressKeys.KeySlot slot = activeSlot();

        body.addView(buildProfileStrip(ctx), UiModels.bottomMarginLp(ctx, 10f));

        // 2-column slot grid (matches VibeCodingEditorModal)
        final boolean canAddSlot = active.keys.size() < TabletExpressKeys.MAX_SLOTS;
        final int totalTiles = active.keys.size() + (canAddSlot ? 1 : 0);
        for (int i = 0; i < totalTiles; i += 2) {
            final LinearLayout row = new LinearLayout(ctx);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.addView(makeSlotTile(ctx, active, i), weightLp(0, 1f, dp(4f)));
            if (i + 1 < totalTiles) {
                row.addView(makeSlotTile(ctx, active, i + 1), weightLp(dp(4f), 1f, 0));
            } else {
                row.addView(new View(ctx), weightLp(dp(4f), 1f, 0));
            }
            body.addView(row, UiModels.bottomMarginLp(ctx, 6f));
        }

        // Selected key detail editor card
        final LinearLayout editorCard = makeSectionCard(ctx);

        final LinearLayout headRow = new LinearLayout(ctx);
        headRow.setOrientation(LinearLayout.HORIZONTAL);
        headRow.setGravity(Gravity.CENTER_VERTICAL);
        final TextView edLbl = makeMiniLabel(ctx,
            "编辑当前按键 (" + (selectedSlotIndex + 1) + "/" + active.keys.size() + ")");
        edLbl.setFontFeatureSettings("tnum");
        headRow.addView(edLbl, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        previewInlineView = new TextView(ctx);
        previewInlineView.setText("预览：" + TabletExpressKeys.formatShortcut(slot, isMac));
        previewInlineView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        previewInlineView.setTypeface(Typeface.DEFAULT_BOLD);
        previewInlineView.setFontFeatureSettings("tnum");
        previewInlineView.setTextColor(palette.accent);
        headRow.addView(previewInlineView, UiModels.rightMarginLp(ctx, 8f));

        if (active.keys.size() > TabletExpressKeys.MIN_SLOTS) {
            headRow.addView(makeDangerChip(ctx, "删除", () -> deleteSlot(selectedSlotIndex)));
        }
        editorCard.addView(headRow, UiModels.bottomMarginLp(ctx, 10f));

        // Label input
        labelEditText = makeTextInput(ctx, labelDraft, "显示名称（1–6 字，如：撤销、抓手）", false);
        labelEditText.setImeOptions(EditorInfo.IME_ACTION_DONE);
        labelEditText.setFilters(new InputFilter[] {
            new InputFilter.LengthFilter(TabletExpressKeys.MAX_LABEL_LEN)
        });
        suppressLabelWatcher = true;
        labelEditText.setText(labelDraft);
        suppressLabelWatcher = false;
        labelEditText.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void afterTextChanged(Editable s) {
                if (suppressLabelWatcher) return;
                labelDraft = s != null ? s.toString() : "";
                labelDirty = true;
                handler.removeCallbacks(debouncedLabelCommit);
                handler.postDelayed(debouncedLabelCommit, 280L);
            }
        });
        labelEditText.setOnFocusChangeListener((v, hasFocus) -> {
            if (!hasFocus) flushLabelDraft();
        });
        labelEditText.setOnEditorActionListener((v, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_DONE) {
                flushLabelDraft();
                hideSoftKeyboard();
                labelEditText.clearFocus();
                return true;
            }
            return false;
        });
        editorCard.addView(labelEditText, UiModels.bottomMarginLp(ctx, 10f));

        // Action type segmented bar
        final LinearLayout actionSeg = new LinearLayout(ctx);
        actionSeg.setOrientation(LinearLayout.HORIZONTAL);
        actionSeg.setPadding(dp(3f), dp(3f), dp(3f), dp(3f));
        actionSeg.setBackground(StudioDrawables.card(
            ctx, palette.subtle, palette.softHairline, 10f, 0.7f));
        for (int i = 0; i < ACTION_TYPE_IDS.length; i++) {
            final String aid = ACTION_TYPE_IDS[i];
            final boolean isSel = aid.equals(slot.actionType);
            final TextView opt = new TextView(ctx);
            opt.setText(ACTION_TYPE_LABELS[i]);
            opt.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            opt.setTypeface(isSel ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            opt.setTextColor(isSel ? palette.accentFg : palette.inkSecondary);
            opt.setGravity(Gravity.CENTER);
            opt.setMaxLines(1);
            opt.setBackground(isSel
                ? StudioDrawables.card(ctx, palette.accent, Color.TRANSPARENT, 8f, 0f) : null);
            UiModels.attachPressScale(opt);
            opt.setOnClickListener(v -> mutateSelectedSlot(
                s -> TabletExpressKeys.applyActionTypeChange(s, aid)));
            final LinearLayout.LayoutParams oLp = new LinearLayout.LayoutParams(0, dp(30f), 1f);
            if (i + 1 < ACTION_TYPE_IDS.length) oLp.rightMargin = dp(3f);
            actionSeg.addView(opt, oLp);
        }
        editorCard.addView(actionSeg, UiModels.bottomMarginLp(ctx, 10f));

        // Action-specific configuration
        if (TabletExpressKeys.ACTION_KEY_TAP.equals(slot.actionType)) {
            final boolean effPrimary = TabletExpressKeys.effectiveTapUsePrimaryMod(slot, isMac);
            final int effMask = TabletExpressKeys.effectiveTapModMask(slot, isMac);
            final WrapFlowLayout modFlow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
            modFlow.addView(makePillChip(ctx, "主" + (isMac ? "⌘" : "Ctrl"), effPrimary, true,
                () -> mutateSelectedSlot(s -> {
                    TabletExpressKeys.materializeWinOverrideIfNeeded(s, isMac);
                    s.usePrimaryMod = !s.usePrimaryMod;
                })));
            modFlow.addView(makePillChip(ctx, "Ctrl", (effMask & TabletExpressKeys.HID_MOD_CTRL) != 0,
                true, () -> toggleModBit(TabletExpressKeys.HID_MOD_CTRL)));
            modFlow.addView(makePillChip(ctx, "Shift", (effMask & TabletExpressKeys.HID_MOD_SHIFT) != 0,
                true, () -> toggleModBit(TabletExpressKeys.HID_MOD_SHIFT)));
            modFlow.addView(makePillChip(ctx, isMac ? "Opt" : "Alt",
                (effMask & TabletExpressKeys.HID_MOD_ALT) != 0,
                true, () -> toggleModBit(TabletExpressKeys.HID_MOD_ALT)));
            modFlow.addView(makePillChip(ctx, isMac ? "Cmd" : "Win",
                (effMask & TabletExpressKeys.HID_MOD_META) != 0,
                true, () -> toggleModBit(TabletExpressKeys.HID_MOD_META)));
            editorCard.addView(modFlow, UiModels.bottomMarginLp(ctx, 8f));

            addToggleRow(ctx, editorCard, "长按连发",
                "按住约 320ms 后每 85ms 连续触发（适合缩笔 / 扩笔）",
                slot.repeatOnHold, () -> mutateSelectedSlot(s -> s.repeatOnHold = !s.repeatOnHold));
        } else if (TabletExpressKeys.ACTION_KEY_HOLD.equals(slot.actionType)) {
            editorCard.addView(makeInfoBanner(ctx, palette.accent, palette.accentSoft, palette.accentBorder,
                null, "按住期间保持按键按下，松手或离开数位板页面立即自动释放；支持多键同时按住。"),
                UiModels.bottomMarginLp(ctx, 10f));
        } else if (TabletExpressKeys.ACTION_ERASER_TOGGLE.equals(slot.actionType)) {
            editorCard.addView(makeInfoBanner(ctx, palette.warning, palette.warningSoft, palette.warningBorder,
                "软件橡皮擦切换", "轻点切换软橡皮状态。开启后笔尖输入携带 PEN_FLAG_ERASER 标志。"));
        } else {
            editorCard.addView(makeInfoBanner(ctx, palette.accent, palette.accentSoft, palette.accentBorder,
                "笔侧键 / 右键按住", "按住时携带 PEN_FLAG_BARREL_SECONDARY 标志，松手或离页立即复位。"));
        }

        // Grouped visual key picker
        if (TabletExpressKeys.ACTION_KEY_TAP.equals(slot.actionType)
                || TabletExpressKeys.ACTION_KEY_HOLD.equals(slot.actionType)) {
            final LinearLayout spacer = new LinearLayout(ctx);
            spacer.setOrientation(LinearLayout.VERTICAL);
            final LinearLayout.LayoutParams spLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            spLp.topMargin = dp(8f);
            spacer.addView(makeMiniLabel(ctx,
                TabletExpressKeys.ACTION_KEY_HOLD.equals(slot.actionType) ? "选择按住的按键" : "选择主键"),
                UiModels.bottomMarginLp(ctx, 6f));

            final List<TabletExpressKeys.KeyChoiceGroup> groups =
                TabletExpressKeys.pickerGroupsForSlot(slot);
            for (int g = 0; g < groups.size(); g++) {
                final TabletExpressKeys.KeyChoiceGroup group = groups.get(g);
                spacer.addView(makeMiniLabel(ctx, group.title), UiModels.bottomMarginLp(ctx, 4f));
                final WrapFlowLayout flow = new WrapFlowLayout(ctx, dp(5f), dp(5f));
                for (int c = 0; c < group.choices.size(); c++) {
                    final TabletExpressKeys.KeyChoice choice = group.choices.get(c);
                    final boolean chosen = isKeyChoiceSelected(slot, choice, isMac);
                    flow.addView(makeKeyChip(ctx, choice.displayLabel(isMac), chosen,
                        () -> selectKeyChoice(choice)));
                }
                spacer.addView(flow, UiModels.bottomMarginLp(ctx, g + 1 < groups.size() ? 8f : 0f));
            }
            editorCard.addView(spacer, spLp);
        }

        body.addView(editorCard, UiModels.bottomMarginLp(ctx, 4f));
    }

    private void toggleModBit(int bit) {
        mutateSelectedSlot(slot -> {
            TabletExpressKeys.materializeWinOverrideIfNeeded(slot, isMac);
            if ((slot.modMask & bit) != 0) slot.modMask &= ~bit;
            else slot.modMask |= bit;
        });
    }

    private View makeSlotTile(Context ctx, TabletExpressKeys.Profile profile, int idx) {
        if (idx >= profile.keys.size()) {
            final LinearLayout addTile = new LinearLayout(ctx);
            addTile.setOrientation(LinearLayout.HORIZONTAL);
            addTile.setGravity(Gravity.CENTER);
            addTile.setMinimumHeight(dp(44f));
            addTile.setBackground(StudioDrawables.card(
                ctx, palette.accentSoft, palette.accentBorder, 10f, 0.7f));
            addTile.addView(makePlusIcon(palette.accent, 13f, 10f), UiModels.rightMarginLp(ctx, 5f));
            final TextView tv = new TextView(ctx);
            tv.setText("新增按键");
            tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            tv.setTypeface(Typeface.DEFAULT_BOLD);
            tv.setTextColor(palette.accent);
            addTile.addView(tv);
            UiModels.attachPressScale(addTile);
            addTile.setOnClickListener(v -> addSlot());
            return addTile;
        }

        final TabletExpressKeys.KeySlot slot = profile.keys.get(idx);
        final boolean sel = (idx == selectedSlotIndex);
        final LinearLayout tile = new LinearLayout(ctx);
        tile.setOrientation(LinearLayout.VERTICAL);
        tile.setPadding(dp(10f), dp(8f), dp(10f), dp(8f));
        tile.setBackground(StudioDrawables.card(
            ctx,
            sel ? palette.accentSoft : palette.surface,
            sel ? palette.accentBorder : palette.hairline,
            10f, sel ? 1f : 0.7f));
        UiModels.attachPressScale(tile);
        tile.setOnClickListener(v -> selectSlot(idx));

        final TextView title = new TextView(ctx);
        title.setText(slot.label);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(sel ? palette.accent : palette.ink);
        title.setMaxLines(1);
        title.setEllipsize(TextUtils.TruncateAt.END);
        tile.addView(title);

        final TextView hint = new TextView(ctx);
        hint.setText(TabletExpressKeys.formatShortcut(slot, isMac));
        hint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9.5f);
        hint.setFontFeatureSettings("tnum");
        hint.setTextColor(palette.inkMuted);
        hint.setMaxLines(1);
        hint.setEllipsize(TextUtils.TruncateAt.END);
        tile.addView(hint);
        return tile;
    }

    // =========================================================================
    // Shared Vibe-style UI Builders
    // =========================================================================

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
        tv.setFontFeatureSettings("tnum");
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

    private View makePlusSolidChip(Context ctx, String text, Runnable onTap) {
        final LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.HORIZONTAL);
        box.setGravity(Gravity.CENTER_VERTICAL);
        box.setPadding(dp(10f), dp(5f), dp(11f), dp(5f));
        box.setMinimumHeight(dp(28f));
        box.setBackground(StudioDrawables.card(ctx, palette.accent, Color.TRANSPARENT, 8f, 0f));
        box.addView(makePlusIcon(palette.accentFg, 12f, 9f), UiModels.rightMarginLp(ctx, 4f));
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(palette.accentFg);
        box.addView(tv);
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

    private View makeListIconBtn(Context ctx, int iconRes, int tint, String desc,
                                 boolean enabled, Runnable onTap) {
        final FrameLayout btn = new FrameLayout(ctx);
        btn.setContentDescription(desc);
        btn.setEnabled(enabled);
        btn.setAlpha(enabled ? 1f : 0.35f);
        btn.addView(UiIcons.decorativeImage(ctx, iconRes, enabled ? tint : palette.inkMuted, 13f),
            new LayoutParams(dp(13f), dp(13f), Gravity.CENTER));
        if (enabled) {
            UiModels.attachPressScale(btn);
            btn.setOnClickListener(v -> onTap.run());
        }
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(26f), dp(26f));
        lp.leftMargin = dp(2f);
        btn.setLayoutParams(lp);
        return btn;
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

    private View makeInfoBanner(Context ctx, int iconColor, int bg, int border,
                                String title, String message) {
        final LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.HORIZONTAL);
        box.setGravity(title != null ? Gravity.TOP : Gravity.CENTER_VERTICAL);
        box.setPadding(dp(10f), dp(10f), dp(10f), dp(10f));
        box.setBackground(StudioDrawables.card(ctx, bg, border, 10f, 0.7f));
        box.addView(UiIcons.decorativeImage(ctx, R.drawable.ic_quiet_info, iconColor, 15f),
            UiModels.rightMarginLp(ctx, 8f));
        final LinearLayout col = new LinearLayout(ctx);
        col.setOrientation(LinearLayout.VERTICAL);
        if (title != null) {
            final TextView t = new TextView(ctx);
            t.setText(title);
            t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            t.setTypeface(Typeface.DEFAULT_BOLD);
            t.setTextColor(palette.ink);
            col.addView(t, UiModels.bottomMarginLp(ctx, 2f));
        }
        final TextView m = new TextView(ctx);
        m.setText(message);
        m.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        m.setTextColor(palette.inkSecondary);
        col.addView(m);
        box.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return box;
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
