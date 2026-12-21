package dev.deskmate.client;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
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

import java.util.List;

/**
 * Full-screen overlay modal for multi-profile ExpressKeys customization,
 * mirroring HarmonyOS ExpressKeysEditorModal.ets using pure Android Framework Views.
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

    private static final int COLOR_SCRIM = 0x8C000000;
    private static final int COLOR_CARD_BG = 0xE6151922;
    private static final int COLOR_CARD_BORDER = 0x1AFFFFFF;
    private static final int COLOR_PANE_BG = 0xFF10131A;
    private static final int COLOR_PANE_BORDER = 0x10FFFFFF;
    private static final int COLOR_INK_PRIMARY = 0xFFF4F4F6;
    private static final int COLOR_INK_SECONDARY = 0xFFD6DBE5;
    private static final int COLOR_INK_MUTED = 0xFF858D9D;
    private int accentColor() {
        return StudioDrawables.palette(getContext()).accent;
    }

    private final Callbacks callbacks;
    private final Handler handler = new Handler(Looper.getMainLooper());

    private TabletExpressKeys.Config config = TabletExpressKeys.createDefaultConfig();
    private boolean isMac = true;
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

    private final View scrimView;
    private final LinearLayout modalCard;
    private final TextView hostBadgeView;
    private final LinearLayout profileBarHost;
    private final LinearLayout slotListPaneHost;
    private final LinearLayout slotEditorPaneHost;

    // Live references inside current slot editor to update text previews without dropping EditText focus.
    private TextView previewCapLabelView;
    private TextView previewCapShortcutView;
    private TextView previewInlineView;
    private EditText labelEditText;
    private EditText profileRenameEditText;
    private ScrollView slotEditorScroll;
    private ScrollView slotListScroll;
    private LinearLayout slotListRowsContainer;

    private final Runnable debouncedLabelCommit = () -> {
        if (!labelDirty) {
            return;
        }
        final String trimmed = labelDraft != null ? labelDraft.trim() : "";
        if (trimmed.isEmpty()) {
            return;
        }
        labelDirty = false;
        final String sanitized = trimmed.length() > TabletExpressKeys.MAX_LABEL_LEN
            ? trimmed.substring(0, TabletExpressKeys.MAX_LABEL_LEN)
            : trimmed;
        if (!sanitized.equals(activeSlot().label)) {
            mutateSelectedSlotWithoutEditorRebuild(slot -> slot.label = sanitized);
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
        setLayoutParams(new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        scrimView = new View(context);
        scrimView.setBackgroundColor(COLOR_SCRIM);
        scrimView.setOnClickListener(v -> closeModal());
        addView(scrimView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        modalCard = new BoundedModalCardLayout(context);
        modalCard.setOrientation(LinearLayout.VERTICAL);
        modalCard.setPadding(dp(16f), dp(16f), dp(16f), dp(16f));
        modalCard.setBackground(StudioDrawables.card(
            context, COLOR_CARD_BG, COLOR_CARD_BORDER, 18f, 0.7f));
        modalCard.setElevation(dp(14f));
        modalCard.setClickable(true);
        modalCard.setFocusable(true);

        // Header
        final LinearLayout header = new LinearLayout(context);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);

        final TextView title = new TextView(context);
        title.setText("自定义 ExpressKeys");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(COLOR_INK_PRIMARY);
        header.addView(title, UiModels.rightMarginLp(context, 10f));

        hostBadgeView = new TextView(context);
        hostBadgeView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        hostBadgeView.setTypeface(Typeface.DEFAULT_BOLD);
        hostBadgeView.setTextColor(accentColor());
        hostBadgeView.setPadding(dp(9f), dp(3f), dp(9f), dp(3f));
        hostBadgeView.setBackground(StudioDrawables.pill(
            context, StudioDrawables.withAlpha(accentColor(), 0x26),
            StudioDrawables.withAlpha(accentColor(), 0x66), 0.6f));
        header.addView(hostBadgeView);

        header.addView(new View(context), new LinearLayout.LayoutParams(0, 1, 1f));

        final TextView doneBtn = new TextView(context);
        doneBtn.setText("完成");
        doneBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        doneBtn.setTypeface(Typeface.DEFAULT_BOLD);
        doneBtn.setTextColor(Color.WHITE);
        doneBtn.setGravity(Gravity.CENTER);
        doneBtn.setPadding(dp(16f), 0, dp(16f), 0);
        doneBtn.setBackground(StudioDrawables.pill(
            context, accentColor(), StudioDrawables.withAlpha(accentColor(), 0x99), 0.6f));
        UiModels.attachPressScale(doneBtn);
        doneBtn.setOnClickListener(v -> closeModal());
        header.addView(doneBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(30f)));
        modalCard.addView(header, UiModels.bottomMarginLp(context, 12f));

        profileBarHost = new LinearLayout(context);
        profileBarHost.setOrientation(LinearLayout.VERTICAL);
        modalCard.addView(profileBarHost, UiModels.bottomMarginLp(context, 12f));

        // Split Body
        final LinearLayout splitBody = new LinearLayout(context);
        splitBody.setOrientation(LinearLayout.HORIZONTAL);

        slotListPaneHost = new LinearLayout(context);
        slotListPaneHost.setOrientation(LinearLayout.VERTICAL);
        slotListPaneHost.setPadding(dp(10f), dp(10f), dp(10f), dp(10f));
        slotListPaneHost.setBackground(StudioDrawables.card(
            context, COLOR_PANE_BG, COLOR_PANE_BORDER, 14f, 0.6f));

        final LinearLayout.LayoutParams leftLp = new LinearLayout.LayoutParams(
            dp(248f), ViewGroup.LayoutParams.MATCH_PARENT);
        leftLp.rightMargin = dp(12f);
        splitBody.addView(slotListPaneHost, leftLp);

        slotEditorPaneHost = new LinearLayout(context);
        slotEditorPaneHost.setOrientation(LinearLayout.VERTICAL);
        slotEditorPaneHost.setPadding(dp(14f), dp(14f), dp(14f), dp(14f));
        slotEditorPaneHost.setBackground(StudioDrawables.card(
            context, COLOR_PANE_BG, COLOR_PANE_BORDER, 14f, 0.6f));
        splitBody.addView(slotEditorPaneHost, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));

        modalCard.addView(splitBody, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        final FrameLayout.LayoutParams cardLp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER);
        addView(modalCard, cardLp);
    }

    private final class BoundedModalCardLayout extends LinearLayout {
        BoundedModalCardLayout(Context context) {
            super(context);
        }

        @Override
        protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
            final int parentW = MeasureSpec.getSize(widthMeasureSpec);
            final int parentH = MeasureSpec.getSize(heightMeasureSpec);
            final int targetW = parentW > 0
                ? Math.min(Math.round(parentW * 0.92f), dp(880f))
                : dp(880f);
            final int targetH = parentH > 0
                ? Math.min(Math.round(parentH * 0.90f), dp(600f))
                : dp(600f);
            // Keep slotListPane proportional on narrower tablet windows.
            final int leftWidth = Math.min(dp(248f), Math.max(dp(188f), Math.round(targetW * 0.31f)));
            final ViewGroup.LayoutParams listLp = slotListPaneHost.getLayoutParams();
            if (listLp != null && listLp.width != leftWidth) {
                listLp.width = leftWidth;
                slotListPaneHost.setLayoutParams(listLp);
            }
            super.onMeasure(
                MeasureSpec.makeMeasureSpec(targetW, MeasureSpec.EXACTLY),
                MeasureSpec.makeMeasureSpec(targetH, MeasureSpec.EXACTLY));
        }
    }

    void open(TabletExpressKeys.Config cfg, boolean isMacHost, int initialSlotIndex, String initialAction) {
        clearPendingTimers();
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

        hostBadgeView.setText(isMac ? "当前主机：macOS (⌘)" : "当前主机：Windows (Ctrl)");
        rebuildAllSections(true);
        animateOpen();
    }

    void closeModal() {
        flushLabelDraft();
        clearPendingTimers();
        hideSoftKeyboard();
        if (callbacks != null) {
            callbacks.onClose();
        }
    }

    void dispose() {
        clearPendingTimers();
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
        scrimView.animate().alpha(1f).setDuration(200L)
            .setInterpolator(UiModels.UI_SPRING_INTERPOLATOR).start();
        modalCard.setAlpha(0f);
        modalCard.setScaleX(0.95f);
        modalCard.setScaleY(0.95f);
        modalCard.animate().alpha(1f).scaleX(1f).scaleY(1f)
            .setDuration(240L).setInterpolator(UiModels.UI_SPRING_INTERPOLATOR).start();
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
        if (!labelDirty) {
            return;
        }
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
        if (previewCapLabelView != null) {
            previewCapLabelView.setText(normalized);
        }
        if (!normalized.equals(current.label)) {
            mutateSelectedSlotWithoutEditorRebuild(slot -> slot.label = normalized);
        }
    }

    private void scheduleLabelCommit() {
        handler.removeCallbacks(debouncedLabelCommit);
        handler.postDelayed(debouncedLabelCommit, 280L);
    }

    private void commitConfig(TabletExpressKeys.Config next, Integer nextSlotIndex) {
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
        rebuildAllSections(true);
    }

    private interface SlotMutator {
        void mutate(TabletExpressKeys.KeySlot slot);
    }

    private void mutateSelectedSlotWithoutEditorRebuild(SlotMutator mutator) {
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
        refreshSlotListRowsOnly();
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
        refreshSlotListRowsOnly();
        rebuildSlotEditorPane(false);
    }

    private void selectProfile(String profileId) {
        if (profileId.equals(config.activeProfileId)) {
            return;
        }
        flushLabelDraft();
        creatingProfile = false;
        renamingProfile = false;
        confirmDeleteProfile = false;
        confirmResetMenu = false;
        final TabletExpressKeys.Config next = TabletExpressKeys.cloneConfig(config);
        next.activeProfileId = profileId;
        commitConfig(next, 0);
    }

    private void selectSlot(int index) {
        final TabletExpressKeys.Profile profile = activeProfile();
        if (index < 0 || index >= profile.keys.size()) {
            return;
        }
        flushLabelDraft();
        if (index == selectedSlotIndex) {
            return;
        }
        selectedSlotIndex = index;
        labelDraft = activeProfile().keys.get(index).label;
        rebuildSlotListPane();
        rebuildSlotEditorPane(true);
    }

    private void addSlot() {
        flushLabelDraft();
        final TabletExpressKeys.Profile profile = activeProfile();
        if (profile.keys.size() >= TabletExpressKeys.MAX_SLOTS) {
            return;
        }
        final TabletExpressKeys.Config next = TabletExpressKeys.cloneConfig(config);
        final int pIdx = TabletExpressKeys.findProfileIndexById(next, next.activeProfileId);
        if (pIdx < 0) return;
        final TabletExpressKeys.KeySlot newSlot =
            TabletExpressKeys.createNewSlot(next.profiles.get(pIdx).keys);
        next.profiles.get(pIdx).keys.add(newSlot);
        commitConfig(next, next.profiles.get(pIdx).keys.size() - 1);
    }

    private void deleteSlot(int index) {
        flushLabelDraft();
        final TabletExpressKeys.Profile profile = activeProfile();
        if (profile.keys.size() <= TabletExpressKeys.MIN_SLOTS
                || index < 0 || index >= profile.keys.size()) {
            return;
        }
        final TabletExpressKeys.Config next = TabletExpressKeys.cloneConfig(config);
        final int pIdx = TabletExpressKeys.findProfileIndexById(next, next.activeProfileId);
        if (pIdx < 0) return;
        final int prevSelected = selectedSlotIndex;
        next.profiles.get(pIdx).keys.remove(index);
        final int remaining = next.profiles.get(pIdx).keys.size();
        int nextIdx = prevSelected;
        if (index < prevSelected) {
            nextIdx = prevSelected - 1;
        } else if (index == prevSelected) {
            nextIdx = Math.min(index, remaining - 1);
        }
        nextIdx = Math.min(Math.max(0, nextIdx), remaining - 1);
        commitConfig(next, nextIdx);
    }

    private void moveSlot(int index, int delta) {
        flushLabelDraft();
        final TabletExpressKeys.Profile profile = activeProfile();
        final int target = index + delta;
        if (target < 0 || target >= profile.keys.size()) {
            return;
        }
        final TabletExpressKeys.Config next = TabletExpressKeys.cloneConfig(config);
        final int pIdx = TabletExpressKeys.findProfileIndexById(next, next.activeProfileId);
        if (pIdx < 0) return;
        final List<TabletExpressKeys.KeySlot> keys = next.profiles.get(pIdx).keys;
        final TabletExpressKeys.KeySlot temp = keys.get(index);
        keys.set(index, keys.get(target));
        keys.set(target, temp);
        int nextSelected = selectedSlotIndex;
        if (selectedSlotIndex == index) {
            nextSelected = target;
        } else if (selectedSlotIndex == target) {
            nextSelected = index;
        }
        commitConfig(next, nextSelected);
    }

    private void createBlankProfile() {
        flushLabelDraft();
        if (config.profiles.size() >= TabletExpressKeys.MAX_PROFILES) {
            return;
        }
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
        if (callbacks != null) {
            callbacks.onChangeConfig(next);
        }
        rebuildAllSections(true);
        focusRenameInput();
    }

    private void duplicateCurrentProfile() {
        flushLabelDraft();
        if (config.profiles.size() >= TabletExpressKeys.MAX_PROFILES) {
            return;
        }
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
        if (callbacks != null) {
            callbacks.onChangeConfig(next);
        }
        rebuildAllSections(true);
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
            rebuildProfileBar();
            return;
        }
        final TabletExpressKeys.Profile active = activeProfile();
        renamePlaceholderName = active.name;
        profileNameDraft = active.name;
        renamingProfile = true;
        rebuildProfileBar();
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
        if (callbacks != null) {
            callbacks.onChangeConfig(next);
        }
        rebuildProfileBar();
    }

    private void deleteCurrentCustomProfile() {
        final TabletExpressKeys.Profile active = activeProfile();
        if (active.isBuiltIn || config.profiles.size() <= 1) {
            confirmDeleteProfile = false;
            rebuildProfileBar();
            return;
        }
        final TabletExpressKeys.Config next =
            TabletExpressKeys.deleteCustomProfileInConfig(config, active.id);
        confirmDeleteProfile = false;
        renamingProfile = false;
        commitConfig(next, 0);
    }

    private void restoreCurrentProfileDefault() {
        flushLabelDraft();
        final TabletExpressKeys.Profile active = activeProfile();
        if (!active.isBuiltIn) {
            return;
        }
        final TabletExpressKeys.Config next =
            TabletExpressKeys.restoreSingleBuiltInProfile(config, active.id);
        confirmResetMenu = false;
        renamingProfile = false;
        commitConfig(next, 0);
    }

    private void restoreAllBuiltInDefaults() {
        flushLabelDraft();
        final TabletExpressKeys.Config next = TabletExpressKeys.restoreAllBuiltInProfiles(config);
        confirmResetMenu = false;
        creatingProfile = false;
        renamingProfile = false;
        confirmDeleteProfile = false;
        commitConfig(next, 0);
    }

    private void setSlotActionType(String actionType) {
        mutateSelectedSlot(slot -> TabletExpressKeys.applyActionTypeChange(slot, actionType));
    }

    private void togglePrimaryMod() {
        mutateSelectedSlot(slot -> {
            TabletExpressKeys.materializeWinOverrideIfNeeded(slot, isMac);
            slot.usePrimaryMod = !slot.usePrimaryMod;
        });
    }

    private void toggleModBit(int bit) {
        mutateSelectedSlot(slot -> {
            TabletExpressKeys.materializeWinOverrideIfNeeded(slot, isMac);
            if ((slot.modMask & bit) != 0) {
                slot.modMask &= ~bit;
            } else {
                slot.modMask |= bit;
            }
        });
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

    private void rebuildAllSections(boolean resetEditorScroll) {
        rebuildProfileBar();
        rebuildSlotListPane();
        rebuildSlotEditorPane(resetEditorScroll);
    }

    private void rebuildProfileBar() {
        final Context ctx = getContext();
        profileBarHost.removeAllViews();
        profileRenameEditText = null;

        final LinearLayout topRow = new LinearLayout(ctx);
        topRow.setOrientation(LinearLayout.HORIZONTAL);
        topRow.setGravity(Gravity.CENTER_VERTICAL);

        final HorizontalScrollView profileHsv = new HorizontalScrollView(ctx);
        profileHsv.setHorizontalScrollBarEnabled(false);
        final LinearLayout profileRow = new LinearLayout(ctx);
        profileRow.setOrientation(LinearLayout.HORIZONTAL);
        profileRow.setGravity(Gravity.CENTER_VERTICAL);

        final TabletExpressKeys.Profile active = activeProfile();
        for (int i = 0; i < config.profiles.size(); i++) {
            final TabletExpressKeys.Profile profile = config.profiles.get(i);
            final boolean isActive = profile.id.equals(config.activeProfileId);
            final LinearLayout pill = new LinearLayout(ctx);
            pill.setOrientation(LinearLayout.HORIZONTAL);
            pill.setGravity(Gravity.CENTER_VERTICAL);
            pill.setPadding(dp(11f), 0, dp(11f), 0);
            pill.setBackground(StudioDrawables.pill(
                ctx, isActive ? accentColor() : 0xFF1B202C,
                isActive ? StudioDrawables.withAlpha(accentColor(), 0x99) : 0x14FFFFFF, 0.6f));

            final TextView nameTv = new TextView(ctx);
            nameTv.setText(profile.name);
            nameTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            nameTv.setTypeface(isActive ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            nameTv.setTextColor(isActive ? Color.WHITE : 0xFFC0C8D6);
            nameTv.setMaxLines(1);
            nameTv.setEllipsize(TextUtils.TruncateAt.END);
            nameTv.setMaxWidth(dp(132f));
            pill.addView(nameTv);

            if (!profile.isBuiltIn) {
                final TextView badge = new TextView(ctx);
                badge.setText("自定义");
                badge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9.5f);
                badge.setTextColor(isActive ? 0xFFDBEAFE : 0xFF8590A3);
                badge.setPadding(dp(5f), dp(1f), dp(5f), dp(1f));
                badge.setBackground(StudioDrawables.card(
                    ctx, isActive ? 0x28FFFFFF : 0x12FFFFFF, Color.TRANSPARENT, 4f, 0f));
                final LinearLayout.LayoutParams bLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                bLp.leftMargin = dp(5f);
                pill.addView(badge, bLp);
            }

            UiModels.attachPressScale(pill);
            pill.setOnClickListener(v -> selectProfile(profile.id));

            final LinearLayout.LayoutParams pLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(30f));
            if (i + 1 < config.profiles.size()) {
                pLp.rightMargin = dp(6f);
            }
            profileRow.addView(pill, pLp);
        }
        profileHsv.addView(profileRow);
        final LinearLayout.LayoutParams hsvLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        hsvLp.rightMargin = dp(8f);
        topRow.addView(profileHsv, hsvLp);

        // Action cluster on right
        final LinearLayout actions = new LinearLayout(ctx);
        actions.setOrientation(LinearLayout.HORIZONTAL);
        actions.setGravity(Gravity.CENTER_VERTICAL);

        final boolean canAdd = config.profiles.size() < TabletExpressKeys.MAX_PROFILES;
        final LinearLayout addBtn = new LinearLayout(ctx);
        addBtn.setOrientation(LinearLayout.HORIZONTAL);
        addBtn.setGravity(Gravity.CENTER_VERTICAL);
        addBtn.setPadding(dp(10f), 0, dp(10f), 0);
        addBtn.setBackground(StudioDrawables.card(
            ctx,
            canAdd ? (creatingProfile ? accentColor() : StudioDrawables.withAlpha(accentColor(), 0x48)) : 0xFF191D26,
            canAdd ? (creatingProfile ? StudioDrawables.withAlpha(accentColor(), 0x99) : StudioDrawables.withAlpha(accentColor(), 0x66)) : 0x12FFFFFF,
            9f, 0.6f));
        addBtn.setAlpha(canAdd ? 1f : 0.6f);
        addBtn.setEnabled(canAdd);
        addBtn.addView(makePlusIcon(canAdd ? Color.WHITE : 0xFF8590A3, 12f, 9.5f),
            UiModels.rightMarginLp(ctx, 5f));

        final TextView addTv = new TextView(ctx);
        addTv.setText("新增场景");
        addTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        addTv.setTypeface(Typeface.DEFAULT_BOLD);
        addTv.setTextColor(canAdd ? Color.WHITE : 0xFF8590A3);
        addBtn.addView(addTv, UiModels.rightMarginLp(ctx, 5f));

        final TextView countTv = new TextView(ctx);
        countTv.setText(config.profiles.size() + "/" + TabletExpressKeys.MAX_PROFILES);
        countTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
        countTv.setTextColor(canAdd ? 0xFFDBEAFE : 0xFF747E91);
        countTv.setFontFeatureSettings("\"tnum\" 1");
        addBtn.addView(countTv);

        if (canAdd) {
            UiModels.attachPressScale(addBtn);
            addBtn.setOnClickListener(v -> {
                renamingProfile = false;
                confirmDeleteProfile = false;
                confirmResetMenu = false;
                creatingProfile = !creatingProfile;
                rebuildProfileBar();
            });
        }
        final LinearLayout.LayoutParams addLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(30f));
        addLp.rightMargin = dp(6f);
        actions.addView(addBtn, addLp);

        // Rename button (ALL profiles including built-in)
        final LinearLayout renameBtn = new LinearLayout(ctx);
        renameBtn.setOrientation(LinearLayout.HORIZONTAL);
        renameBtn.setGravity(Gravity.CENTER_VERTICAL);
        renameBtn.setPadding(dp(10f), 0, dp(10f), 0);
        renameBtn.setBackground(StudioDrawables.card(
            ctx, renamingProfile ? 0xFF243659 : 0xFF1B202C,
            renamingProfile ? 0x665C92FF : 0x14FFFFFF, 9f, 0.6f));
        renameBtn.addView(UiIcons.decorativeImage(
            ctx, R.drawable.ic_quiet_edit, renamingProfile ? Color.WHITE : 0xFFD6DCE7, 12.5f),
            new LinearLayout.LayoutParams(dp(12.5f), dp(12.5f)));
        final TextView renTv = new TextView(ctx);
        renTv.setText("重命名");
        renTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        renTv.setTypeface(Typeface.DEFAULT_BOLD);
        renTv.setTextColor(renamingProfile ? Color.WHITE : 0xFFD6DCE7);
        final LinearLayout.LayoutParams renTvLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        renTvLp.leftMargin = dp(4f);
        renameBtn.addView(renTv, renTvLp);
        UiModels.attachPressScale(renameBtn);
        renameBtn.setOnClickListener(v -> toggleRenameBar());
        final LinearLayout.LayoutParams renLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(30f));
        renLp.rightMargin = dp(6f);
        actions.addView(renameBtn, renLp);

        if (!active.isBuiltIn && config.profiles.size() > 1) {
            final FrameLayout delBtn = new FrameLayout(ctx);
            delBtn.setContentDescription("删除自定义方案");
            delBtn.setBackground(StudioDrawables.card(
                ctx, confirmDeleteProfile ? 0xFF331B20 : 0xFF1B202C,
                confirmDeleteProfile ? 0x66F8717D : 0x14FFFFFF, 9f, 0.6f));
            delBtn.addView(UiIcons.decorativeImage(
                ctx, R.drawable.ic_quiet_trash, 0xFFF8717D, 13.5f),
                new FrameLayout.LayoutParams(dp(13.5f), dp(13.5f), Gravity.CENTER));
            UiModels.attachPressScale(delBtn);
            delBtn.setOnClickListener(v -> {
                creatingProfile = false;
                renamingProfile = false;
                confirmResetMenu = false;
                confirmDeleteProfile = !confirmDeleteProfile;
                rebuildProfileBar();
            });
            final LinearLayout.LayoutParams delLp = new LinearLayout.LayoutParams(dp(30f), dp(30f));
            delLp.rightMargin = dp(6f);
            actions.addView(delBtn, delLp);
        }

        final LinearLayout resetBtn = new LinearLayout(ctx);
        resetBtn.setOrientation(LinearLayout.HORIZONTAL);
        resetBtn.setGravity(Gravity.CENTER_VERTICAL);
        resetBtn.setPadding(dp(10f), 0, dp(10f), 0);
        resetBtn.setBackground(StudioDrawables.card(
            ctx, confirmResetMenu ? 0xFF2D2415 : 0xFF1B202C,
            confirmResetMenu ? 0x66F5B238 : 0x14FFFFFF, 9f, 0.6f));
        resetBtn.addView(UiIcons.decorativeImage(
            ctx, R.drawable.ic_quiet_refresh, confirmResetMenu ? 0xFFFCD34D : 0xFFD6DCE7, 12.5f),
            new LinearLayout.LayoutParams(dp(12.5f), dp(12.5f)));
        final TextView rstTv = new TextView(ctx);
        rstTv.setText("恢复默认");
        rstTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        rstTv.setTextColor(confirmResetMenu ? 0xFFFCD34D : 0xFFD6DCE7);
        final LinearLayout.LayoutParams rstTvLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rstTvLp.leftMargin = dp(4f);
        resetBtn.addView(rstTv, rstTvLp);
        UiModels.attachPressScale(resetBtn);
        resetBtn.setOnClickListener(v -> {
            creatingProfile = false;
            renamingProfile = false;
            confirmDeleteProfile = false;
            confirmResetMenu = !confirmResetMenu;
            rebuildProfileBar();
        });
        actions.addView(resetBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(30f)));

        topRow.addView(actions);
        profileBarHost.addView(topRow, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // Expandable Inline Action Bars
        if (creatingProfile) {
            final LinearLayout bar = makeInlineActionBar(ctx, 0xFF161D2C, StudioDrawables.withAlpha(accentColor(), 0x66));
            final TextView lbl = new TextView(ctx);
            lbl.setText("新增场景 (" + config.profiles.size() + "/" + TabletExpressKeys.MAX_PROFILES + ")");
            lbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            lbl.setTypeface(Typeface.DEFAULT_BOLD);
            lbl.setTextColor(accentColor());
            lbl.setFontFeatureSettings("\"tnum\" 1");
            bar.addView(lbl, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            final LinearLayout blankBtn = new LinearLayout(ctx);
            blankBtn.setOrientation(LinearLayout.HORIZONTAL);
            blankBtn.setGravity(Gravity.CENTER_VERTICAL);
            blankBtn.setPadding(dp(12f), 0, dp(12f), 0);
            blankBtn.setBackground(StudioDrawables.card(
                ctx, accentColor(), StudioDrawables.withAlpha(accentColor(), 0x99), 8f, 0.6f));
            blankBtn.addView(makePlusIcon(Color.WHITE, 12f, 9.5f), UiModels.rightMarginLp(ctx, 5f));
            final TextView blankTv = new TextView(ctx);
            blankTv.setText("空白场景");
            blankTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            blankTv.setTypeface(Typeface.DEFAULT_BOLD);
            blankTv.setTextColor(Color.WHITE);
            blankBtn.addView(blankTv);
            UiModels.attachPressScale(blankBtn);
            blankBtn.setOnClickListener(v -> createBlankProfile());
            final LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(30f));
            blp.rightMargin = dp(8f);
            bar.addView(blankBtn, blp);

            final LinearLayout dupBtn = new LinearLayout(ctx);
            dupBtn.setOrientation(LinearLayout.HORIZONTAL);
            dupBtn.setGravity(Gravity.CENTER_VERTICAL);
            dupBtn.setPadding(dp(11f), 0, dp(11f), 0);
            dupBtn.setBackground(StudioDrawables.card(ctx, 0xFF1E2432, 0x24FFFFFF, 8f, 0.6f));
            dupBtn.addView(UiIcons.decorativeImage(ctx, R.drawable.ic_quiet_copy, 0xFFE2E7F0, 12.5f),
                new LinearLayout.LayoutParams(dp(12.5f), dp(12.5f)));
            final TextView dupTv = new TextView(ctx);
            dupTv.setText("基于「" + active.name + "」复制");
            dupTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            dupTv.setTypeface(Typeface.DEFAULT_BOLD);
            dupTv.setTextColor(0xFFE2E7F0);
            dupTv.setMaxLines(1);
            dupTv.setEllipsize(TextUtils.TruncateAt.END);
            dupTv.setMaxWidth(dp(190f));
            final LinearLayout.LayoutParams dtvLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            dtvLp.leftMargin = dp(5f);
            dupBtn.addView(dupTv, dtvLp);
            UiModels.attachPressScale(dupBtn);
            dupBtn.setOnClickListener(v -> duplicateCurrentProfile());
            final LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(30f));
            dlp.rightMargin = dp(8f);
            bar.addView(dupBtn, dlp);

            bar.addView(makeBarButton(ctx, "取消", false, 0xFFB4BCCB, 0xFF1B202C, 0x14FFFFFF, 30f, () -> {
                creatingProfile = false;
                rebuildProfileBar();
            }));
            profileBarHost.addView(bar, topMargin8Lp());
            UiModels.animatePanelEnter(bar, -6f, false);
        } else if (renamingProfile) {
            final LinearLayout bar = makeInlineActionBar(ctx, 0xFF161D2C, StudioDrawables.withAlpha(accentColor(), 0x66));
            final TextView lbl = new TextView(ctx);
            lbl.setText("场景名称");
            lbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            lbl.setTypeface(Typeface.DEFAULT_BOLD);
            lbl.setTextColor(0xFFB4BCCB);
            bar.addView(lbl, UiModels.rightMarginLp(ctx, 8f));

            profileRenameEditText = new EditText(ctx);
            profileRenameEditText.setSingleLine(true);
            profileRenameEditText.setImeOptions(EditorInfo.IME_ACTION_DONE);
            profileRenameEditText.setFilters(new InputFilter[] {
                new InputFilter.LengthFilter(TabletExpressKeys.MAX_PROFILE_NAME_LEN)
            });
            profileRenameEditText.setHint("输入名称，如 Blender、CSP（留空用「" + renamePlaceholderName + "」）");
            profileRenameEditText.setHintTextColor(0xFF72798A);
            profileRenameEditText.setTextColor(COLOR_INK_PRIMARY);
            profileRenameEditText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            profileRenameEditText.setPadding(dp(10f), 0, dp(10f), 0);
            profileRenameEditText.setBackground(StudioDrawables.card(
                ctx, 0xFF0F1218, 0x24FFFFFF, 8f, 0.6f));
            suppressProfileRenameWatcher = true;
            profileRenameEditText.setText(profileNameDraft);
            suppressProfileRenameWatcher = false;
            profileRenameEditText.addTextChangedListener(new TextWatcher() {
                @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
                @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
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
            final LinearLayout.LayoutParams editLp = new LinearLayout.LayoutParams(0, dp(32f), 1f);
            editLp.rightMargin = dp(8f);
            bar.addView(profileRenameEditText, editLp);

            final View saveBtn = makeBarButton(ctx, "保存", true, Color.WHITE, accentColor(), Color.TRANSPARENT, 30f, this::saveProfileRename);
            final LinearLayout.LayoutParams svLp = (LinearLayout.LayoutParams) saveBtn.getLayoutParams();
            svLp.rightMargin = dp(8f);
            bar.addView(saveBtn, svLp);

            bar.addView(makeBarButton(ctx, "取消", false, 0xFFB4BCCB, 0xFF1B202C, 0x14FFFFFF, 30f, () -> {
                renamingProfile = false;
                hideSoftKeyboard();
                rebuildProfileBar();
            }));
            profileBarHost.addView(bar, topMargin8Lp());
            UiModels.animatePanelEnter(bar, -6f, false);
        } else if (confirmDeleteProfile && !active.isBuiltIn) {
            final LinearLayout bar = makeInlineActionBar(ctx, 0xFF2D171C, 0x55F8717D);
            final TextView msg = new TextView(ctx);
            msg.setText("确认删除自定义场景「" + active.name + "」？删除后无法撤销");
            msg.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            msg.setTextColor(0xFFFCA5A5);
            msg.setMaxLines(1);
            msg.setEllipsize(TextUtils.TruncateAt.END);
            bar.addView(msg, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            final View delConfirm = makeBarButton(ctx, "确认删除", true, Color.WHITE, 0xFFD93B4B, Color.TRANSPARENT, 28f, this::deleteCurrentCustomProfile);
            final LinearLayout.LayoutParams dcLp = (LinearLayout.LayoutParams) delConfirm.getLayoutParams();
            dcLp.rightMargin = dp(8f);
            bar.addView(delConfirm, dcLp);

            bar.addView(makeBarButton(ctx, "取消", false, 0xFFB4BCCB, 0xFF1B202C, 0x14FFFFFF, 28f, () -> {
                confirmDeleteProfile = false;
                rebuildProfileBar();
            }));
            profileBarHost.addView(bar, topMargin8Lp());
            UiModels.animatePanelEnter(bar, -6f, false);
        } else if (confirmResetMenu) {
            final LinearLayout bar = new LinearLayout(ctx);
            bar.setOrientation(LinearLayout.VERTICAL);
            bar.setPadding(dp(11f), dp(9f), dp(10f), dp(9f));
            bar.setBackground(StudioDrawables.card(ctx, 0xFF231D14, 0x55F5B238, 11f, 0.6f));

            final TextView msg = new TextView(ctx);
            msg.setText("重置内置方案默认名称与按键：");
            msg.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            msg.setTextColor(0xFFF5B238);
            bar.addView(msg, UiModels.bottomMarginLp(ctx, 8f));

            final WrapFlowLayout resetFlow = new WrapFlowLayout(ctx, dp(8f), dp(6f));
            if (active.isBuiltIn) {
                resetFlow.addView(makeBarButton(
                    ctx, "恢复「" + active.name + "」", true, Color.WHITE, accentColor(),
                    Color.TRANSPARENT, 32f, this::restoreCurrentProfileDefault));
            }
            resetFlow.addView(makeBarButton(
                ctx, "重置全部内置方案（保留自定义方案）", false, 0xFFF5B238, 0xFF2D2415,
                0x55F5B238, 32f, this::restoreAllBuiltInDefaults));
            resetFlow.addView(makeBarButton(
                ctx, "取消", false, 0xFFB4BCCB, 0xFF1B202C, 0x14FFFFFF, 32f, () -> {
                    confirmResetMenu = false;
                    rebuildProfileBar();
                }));
            bar.addView(resetFlow, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

            profileBarHost.addView(bar, topMargin8Lp());
            UiModels.animatePanelEnter(bar, -6f, false);
        }
    }

    private LinearLayout makeInlineActionBar(Context ctx, int bg, int border) {
        final LinearLayout bar = new LinearLayout(ctx);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(11f), dp(8f), dp(10f), dp(8f));
        bar.setBackground(StudioDrawables.card(ctx, bg, border, 11f, 0.6f));
        return bar;
    }

    private LinearLayout.LayoutParams topMargin8Lp() {
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(8f);
        return lp;
    }

    private TextView makeBarButton(Context ctx, String text, boolean bold, int textColor,
                                   int bgColor, int borderColor, float minHeightDp, Runnable onTap) {
        final TextView btn = new TextView(ctx);
        btn.setText(text);
        btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        if (bold) {
            btn.setTypeface(Typeface.DEFAULT_BOLD);
        }
        btn.setTextColor(textColor);
        btn.setGravity(Gravity.CENTER);
        btn.setMinHeight(dp(Math.max(32f, minHeightDp)));
        btn.setPadding(dp(11f), dp(6f), dp(11f), dp(6f));
        btn.setBackground(StudioDrawables.card(
            ctx, bgColor, borderColor, 8f, borderColor != Color.TRANSPARENT ? 0.6f : 0f));
        btn.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        UiModels.attachPressScale(btn);
        btn.setOnClickListener(v -> onTap.run());
        return btn;
    }

    private void rebuildSlotListPane() {
        final Context ctx = getContext();
        final int prevScroll = slotListScroll != null ? slotListScroll.getScrollY() : 0;
        slotListPaneHost.removeAllViews();

        final TabletExpressKeys.Profile profile = activeProfile();
        final LinearLayout hdr = new LinearLayout(ctx);
        hdr.setOrientation(LinearLayout.HORIZONTAL);
        hdr.setGravity(Gravity.CENTER_VERTICAL);

        final TextView title = new TextView(ctx);
        title.setText("按键列表 (" + profile.keys.size() + "/" + TabletExpressKeys.MAX_SLOTS + ")");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(0xFFA3AAB8);
        title.setFontFeatureSettings("\"tnum\" 1");
        hdr.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final boolean canAdd = profile.keys.size() < TabletExpressKeys.MAX_SLOTS;
        final TextView addBtn = new TextView(ctx);
        addBtn.setText("+ 添加");
        addBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        addBtn.setTypeface(Typeface.DEFAULT_BOLD);
        addBtn.setTextColor(Color.WHITE);
        addBtn.setGravity(Gravity.CENTER);
        addBtn.setPadding(dp(10f), 0, dp(10f), 0);
        addBtn.setBackground(StudioDrawables.card(ctx, accentColor(), Color.TRANSPARENT, 7f, 0f));
        addBtn.setEnabled(canAdd);
        addBtn.setAlpha(canAdd ? 1f : 0.45f);
        if (canAdd) {
            UiModels.attachPressScale(addBtn);
            addBtn.setOnClickListener(v -> addSlot());
        }
        hdr.addView(addBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(26f)));
        slotListPaneHost.addView(hdr, UiModels.bottomMarginLp(ctx, 8f));

        slotListScroll = new ScrollView(ctx);
        slotListScroll.setVerticalScrollBarEnabled(true);
        slotListRowsContainer = new LinearLayout(ctx);
        slotListRowsContainer.setOrientation(LinearLayout.VERTICAL);
        slotListScroll.addView(slotListRowsContainer, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        slotListPaneHost.addView(slotListScroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        refreshSlotListRowsOnly();
        if (prevScroll > 0) {
            slotListScroll.post(() -> {
                if (slotListScroll != null) {
                    slotListScroll.scrollTo(0, prevScroll);
                }
            });
        }
    }

    private void refreshSlotListRowsOnly() {
        if (slotListRowsContainer == null) {
            return;
        }
        final Context ctx = getContext();
        slotListRowsContainer.removeAllViews();
        final TabletExpressKeys.Profile profile = activeProfile();
        final List<TabletExpressKeys.KeySlot> keys = profile.keys;
        for (int i = 0; i < keys.size(); i++) {
            final int index = i;
            final TabletExpressKeys.KeySlot slot = keys.get(i);
            final boolean selected = (i == selectedSlotIndex);

            final LinearLayout row = new LinearLayout(ctx);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(dp(8f), dp(8f), dp(6f), dp(8f));
            row.setBackground(StudioDrawables.card(
                ctx, selected ? 0xFF1E2C45 : 0xFF181C26,
                selected ? 0x665C92FF : 0x10FFFFFF, 10f, 0.6f));

            final LinearLayout selectArea = new LinearLayout(ctx);
            selectArea.setOrientation(LinearLayout.HORIZONTAL);
            selectArea.setGravity(Gravity.CENTER_VERTICAL);
            selectArea.setOnClickListener(v -> selectSlot(index));

            final TextView idxBadge = new TextView(ctx);
            idxBadge.setText(String.valueOf(index + 1));
            idxBadge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
            idxBadge.setTypeface(Typeface.DEFAULT_BOLD);
            idxBadge.setFontFeatureSettings("\"tnum\" 1");
            idxBadge.setTextColor(selected ? Color.WHITE : 0xFF858E9F);
            idxBadge.setGravity(Gravity.CENTER);
            idxBadge.setBackground(StudioDrawables.card(
                ctx, selected ? accentColor() : 0x16FFFFFF, Color.TRANSPARENT, 5f, 0f));
            final LinearLayout.LayoutParams ibLp = new LinearLayout.LayoutParams(dp(19f), dp(19f));
            ibLp.rightMargin = dp(6f);
            selectArea.addView(idxBadge, ibLp);

            final LinearLayout textCol = new LinearLayout(ctx);
            textCol.setOrientation(LinearLayout.VERTICAL);

            final TextView lblTv = new TextView(ctx);
            lblTv.setText(slot.label);
            lblTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            lblTv.setTypeface(Typeface.DEFAULT_BOLD);
            lblTv.setTextColor(selected ? Color.WHITE : 0xFFE3E7F0);
            lblTv.setMaxLines(1);
            lblTv.setEllipsize(TextUtils.TruncateAt.END);
            textCol.addView(lblTv);

            final TextView subTv = new TextView(ctx);
            subTv.setText(TabletExpressKeys.formatShortcut(slot, isMac));
            subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
            subTv.setFontFeatureSettings("\"tnum\" 1");
            subTv.setTextColor(selected ? 0xFFB8D2FF : 0xFF858D9D);
            subTv.setMaxLines(1);
            subTv.setEllipsize(TextUtils.TruncateAt.END);
            final LinearLayout.LayoutParams stLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            stLp.topMargin = dp(2f);
            textCol.addView(subTv, stLp);

            selectArea.addView(textCol, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            row.addView(selectArea, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            final LinearLayout btns = new LinearLayout(ctx);
            btns.setOrientation(LinearLayout.HORIZONTAL);
            btns.setGravity(Gravity.CENTER_VERTICAL);

            final boolean canUp = index > 0;
            btns.addView(makeListIconBtn(
                ctx, R.drawable.ic_quiet_chevron_up, canUp ? 0xFFB8C0CF : 0xFF434957,
                "上移", canUp, () -> moveSlot(index, -1)));

            final boolean canDown = index + 1 < keys.size();
            btns.addView(makeListIconBtn(
                ctx, R.drawable.ic_quiet_chevron_down, canDown ? 0xFFB8C0CF : 0xFF434957,
                "下移", canDown, () -> moveSlot(index, 1)));

            final boolean canDel = keys.size() > TabletExpressKeys.MIN_SLOTS;
            btns.addView(makeListIconBtn(
                ctx, R.drawable.ic_quiet_trash, canDel ? 0xFFE47480 : 0xFF434957,
                "删除按键", canDel, () -> deleteSlot(index)));

            row.addView(btns);
            slotListRowsContainer.addView(row, UiModels.bottomMarginLp(ctx, i + 1 < keys.size() ? 6f : 0f));
        }
    }

    private View makeListIconBtn(Context ctx, int iconRes, int tint, String desc,
                                 boolean enabled, Runnable onTap) {
        final FrameLayout btn = new FrameLayout(ctx);
        btn.setContentDescription(desc);
        btn.setEnabled(enabled);
        btn.addView(UiIcons.decorativeImage(ctx, iconRes, tint, 13f),
            new FrameLayout.LayoutParams(dp(13f), dp(13f), Gravity.CENTER));
        if (enabled) {
            btn.setOnClickListener(v -> onTap.run());
        }
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(24f), dp(26f));
        lp.leftMargin = dp(2f);
        return assignLp(btn, lp);
    }

    private static <T extends View> T assignLp(T v, ViewGroup.LayoutParams lp) {
        v.setLayoutParams(lp);
        return v;
    }

    private void rebuildSlotEditorPane(boolean resetScroll) {
        final Context ctx = getContext();
        final int prevScroll = (!resetScroll && slotEditorScroll != null)
            ? slotEditorScroll.getScrollY() : 0;
        slotEditorPaneHost.removeAllViews();
        previewCapLabelView = null;
        previewCapShortcutView = null;
        previewInlineView = null;
        labelEditText = null;

        final TabletExpressKeys.KeySlot slot = activeSlot();
        final String shortcutText = TabletExpressKeys.formatShortcut(slot, isMac);

        slotEditorScroll = new ScrollView(ctx);
        slotEditorScroll.setVerticalScrollBarEnabled(true);
        final LinearLayout body = new LinearLayout(ctx);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(0, 0, dp(6f), dp(8f));

        // 1. Live Preview Keycap + Display Label
        final LinearLayout previewRow = new LinearLayout(ctx);
        previewRow.setOrientation(LinearLayout.HORIZONTAL);
        previewRow.setGravity(Gravity.CENTER_VERTICAL);

        final LinearLayout previewCap = new LinearLayout(ctx);
        previewCap.setOrientation(LinearLayout.VERTICAL);
        previewCap.setGravity(Gravity.CENTER);
        previewCap.setPadding(dp(4f), 0, dp(4f), 0);
        previewCap.setBackground(StudioDrawables.card(
            ctx, 0xFF192235, 0x665C92FF, 10f, 0.7f));

        previewCapLabelView = new TextView(ctx);
        previewCapLabelView.setText(TabletExpressKeys.sanitizeKeyLabel(labelDraft, slot.label));
        previewCapLabelView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        previewCapLabelView.setTypeface(Typeface.DEFAULT_BOLD);
        previewCapLabelView.setTextColor(Color.WHITE);
        previewCapLabelView.setMaxLines(1);
        previewCapLabelView.setEllipsize(TextUtils.TruncateAt.END);
        previewCap.addView(previewCapLabelView);

        previewCapShortcutView = new TextView(ctx);
        previewCapShortcutView.setText(shortcutText);
        previewCapShortcutView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9.5f);
        previewCapShortcutView.setFontFeatureSettings("\"tnum\" 1");
        previewCapShortcutView.setTextColor(0xFFA8C4FF);
        previewCapShortcutView.setMaxLines(1);
        previewCapShortcutView.setEllipsize(TextUtils.TruncateAt.END);
        final LinearLayout.LayoutParams pcsLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        pcsLp.topMargin = dp(2f);
        previewCap.addView(previewCapShortcutView, pcsLp);

        final LinearLayout.LayoutParams capLp = new LinearLayout.LayoutParams(dp(80f), dp(52f));
        capLp.rightMargin = dp(12f);
        previewRow.addView(previewCap, capLp);

        final LinearLayout labelCol = new LinearLayout(ctx);
        labelCol.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout labelHdr = new LinearLayout(ctx);
        labelHdr.setOrientation(LinearLayout.HORIZONTAL);
        labelHdr.setGravity(Gravity.CENTER_VERTICAL);

        final TextView lblTitle = new TextView(ctx);
        lblTitle.setText("显示名称（1–6 字）");
        lblTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        lblTitle.setTypeface(Typeface.DEFAULT_BOLD);
        lblTitle.setTextColor(COLOR_INK_SECONDARY);
        labelHdr.addView(lblTitle, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        previewInlineView = new TextView(ctx);
        previewInlineView.setText("预览：" + shortcutText);
        previewInlineView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        previewInlineView.setTypeface(Typeface.DEFAULT_BOLD);
        previewInlineView.setFontFeatureSettings("\"tnum\" 1");
        previewInlineView.setTextColor(accentColor());
        previewInlineView.setMaxLines(1);
        previewInlineView.setEllipsize(TextUtils.TruncateAt.END);
        labelHdr.addView(previewInlineView);
        labelCol.addView(labelHdr, UiModels.bottomMarginLp(ctx, 6f));

        labelEditText = new EditText(ctx);
        labelEditText.setSingleLine(true);
        labelEditText.setImeOptions(EditorInfo.IME_ACTION_DONE);
        labelEditText.setFilters(new InputFilter[] {
            new InputFilter.LengthFilter(TabletExpressKeys.MAX_LABEL_LEN)
        });
        labelEditText.setHint("例如：撤销、抓手、扩笔");
        labelEditText.setHintTextColor(0xFF6E7485);
        labelEditText.setTextColor(COLOR_INK_PRIMARY);
        labelEditText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        labelEditText.setPadding(dp(10f), 0, dp(10f), 0);
        labelEditText.setBackground(StudioDrawables.card(ctx, 0xFF0B0E14, 0x18FFFFFF, 9f, 0.6f));
        suppressLabelWatcher = true;
        labelEditText.setText(labelDraft);
        suppressLabelWatcher = false;
        labelEditText.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
            @Override public void afterTextChanged(Editable s) {
                if (suppressLabelWatcher) return;
                labelDraft = s != null ? s.toString() : "";
                labelDirty = true;
                if (previewCapLabelView != null) {
                    previewCapLabelView.setText(
                        TabletExpressKeys.sanitizeKeyLabel(labelDraft, activeSlot().label));
                }
                scheduleLabelCommit();
            }
        });
        labelEditText.setOnFocusChangeListener((v, hasFocus) -> {
            if (!hasFocus) {
                flushLabelDraft();
            }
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
        labelCol.addView(labelEditText, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(34f)));
        previewRow.addView(labelCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        body.addView(previewRow, UiModels.bottomMarginLp(ctx, 14f));

        // 2. Action Type Segmented Control
        final TextView actionHdr = new TextView(ctx);
        actionHdr.setText("触发动作");
        actionHdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        actionHdr.setTypeface(Typeface.DEFAULT_BOLD);
        actionHdr.setTextColor(COLOR_INK_SECONDARY);
        body.addView(actionHdr, UiModels.bottomMarginLp(ctx, 6f));

        final LinearLayout actionSeg = new LinearLayout(ctx);
        actionSeg.setOrientation(LinearLayout.HORIZONTAL);
        actionSeg.setPadding(dp(3f), dp(3f), dp(3f), dp(3f));
        actionSeg.setBackground(StudioDrawables.card(ctx, 0xFF0B0E14, 0x10FFFFFF, 11f, 0.6f));
        for (int i = 0; i < ACTION_TYPE_IDS.length; i++) {
            final String actionId = ACTION_TYPE_IDS[i];
            final boolean active = actionId.equals(slot.actionType);
            final TextView opt = new TextView(ctx);
            opt.setText(ACTION_TYPE_LABELS[i]);
            opt.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            opt.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            opt.setTextColor(active ? Color.WHITE : 0xFF9AA2B2);
            opt.setGravity(Gravity.CENTER);
            opt.setMaxLines(1);
            opt.setBackground(StudioDrawables.card(
                ctx, active ? accentColor() : Color.TRANSPARENT,
                active ? StudioDrawables.withAlpha(accentColor(), 0x99) : Color.TRANSPARENT, 8f, active ? 0.6f : 0f));
            UiModels.attachPressScale(opt);
            opt.setOnClickListener(v -> setSlotActionType(actionId));
            final LinearLayout.LayoutParams oLp = new LinearLayout.LayoutParams(0, dp(30f), 1f);
            if (i + 1 < ACTION_TYPE_IDS.length) {
                oLp.rightMargin = dp(4f);
            }
            actionSeg.addView(opt, oLp);
        }
        body.addView(actionSeg, UiModels.bottomMarginLp(ctx, 14f));

        // 3. Action-Specific Config
        if (TabletExpressKeys.ACTION_KEY_TAP.equals(slot.actionType)) {
            final TextView modHdr = new TextView(ctx);
            modHdr.setText("修饰键（可多选）");
            modHdr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            modHdr.setTypeface(Typeface.DEFAULT_BOLD);
            modHdr.setTextColor(COLOR_INK_SECONDARY);
            body.addView(modHdr, UiModels.bottomMarginLp(ctx, 10f));

            final boolean effectivePrimaryMod =
                TabletExpressKeys.effectiveTapUsePrimaryMod(slot, isMac);
            final int effectiveModMask =
                TabletExpressKeys.effectiveTapModMask(slot, isMac);
            final WrapFlowLayout modFlow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
            modFlow.addView(makeModifierChip(
                ctx, "自动主修饰 (" + (isMac ? "⌘" : "Ctrl") + ")",
                effectivePrimaryMod, this::togglePrimaryMod));
            modFlow.addView(makeModifierChip(
                ctx, "Ctrl", (effectiveModMask & TabletExpressKeys.HID_MOD_CTRL) != 0,
                () -> toggleModBit(TabletExpressKeys.HID_MOD_CTRL)));
            modFlow.addView(makeModifierChip(
                ctx, "Shift", (effectiveModMask & TabletExpressKeys.HID_MOD_SHIFT) != 0,
                () -> toggleModBit(TabletExpressKeys.HID_MOD_SHIFT)));
            modFlow.addView(makeModifierChip(
                ctx, isMac ? "Opt" : "Alt", (effectiveModMask & TabletExpressKeys.HID_MOD_ALT) != 0,
                () -> toggleModBit(TabletExpressKeys.HID_MOD_ALT)));
            modFlow.addView(makeModifierChip(
                ctx, isMac ? "Cmd" : "Win", (effectiveModMask & TabletExpressKeys.HID_MOD_META) != 0,
                () -> toggleModBit(TabletExpressKeys.HID_MOD_META)));
            body.addView(modFlow, UiModels.bottomMarginLp(ctx, 10f));

            // Repeat-on-hold switch row
            final LinearLayout repeatCard = new LinearLayout(ctx);
            repeatCard.setOrientation(LinearLayout.HORIZONTAL);
            repeatCard.setGravity(Gravity.CENTER_VERTICAL);
            repeatCard.setPadding(dp(12f), dp(9f), dp(12f), dp(9f));
            repeatCard.setBackground(StudioDrawables.card(ctx, 0xFF171B25, 0x12FFFFFF, 10f, 0.6f));

            final LinearLayout repeatTextCol = new LinearLayout(ctx);
            repeatTextCol.setOrientation(LinearLayout.VERTICAL);
            final TextView repTitle = new TextView(ctx);
            repTitle.setText("长按连发");
            repTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            repTitle.setTypeface(Typeface.DEFAULT_BOLD);
            repTitle.setTextColor(0xFFE2E6EE);
            repeatTextCol.addView(repTitle);
            final TextView repSub = new TextView(ctx);
            repSub.setText("按住约 320ms 后每 85ms 连续触发（适合缩笔 / 扩笔）");
            repSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            repSub.setFontFeatureSettings("\"tnum\" 1");
            repSub.setTextColor(0xFF828A9B);
            final LinearLayout.LayoutParams rsLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            rsLp.topMargin = dp(2f);
            repeatTextCol.addView(repSub, rsLp);
            repeatCard.addView(repeatTextCol, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            final Switch sw = new Switch(ctx);
            sw.setChecked(slot.repeatOnHold);
            sw.setThumbTintList(new ColorStateList(
                new int[][] { { android.R.attr.state_checked }, {} },
                new int[] { Color.WHITE, 0xFFE2E6EE }));
            sw.setTrackTintList(new ColorStateList(
                new int[][] { { android.R.attr.state_checked }, {} },
                new int[] { accentColor(), 0xFF343B4B }));
            sw.setOnCheckedChangeListener((buttonView, isChecked) -> {
                if (isChecked != activeSlot().repeatOnHold) {
                    mutateSelectedSlot(s -> s.repeatOnHold = isChecked);
                }
            });
            repeatCard.addView(sw);
            body.addView(repeatCard, UiModels.bottomMarginLp(ctx, 14f));
        } else if (TabletExpressKeys.ACTION_KEY_HOLD.equals(slot.actionType)) {
            body.addView(makeInfoBanner(
                ctx, accentColor(), StudioDrawables.withAlpha(accentColor(), 0x1C), StudioDrawables.withAlpha(accentColor(), 0x55), null,
                "按住期间保持按键按下，松手或离开数位板页面立即自动释放；支持多键同时按住。"),
                UiModels.bottomMarginLp(ctx, 14f));
        } else if (TabletExpressKeys.ACTION_ERASER_TOGGLE.equals(slot.actionType)) {
            body.addView(makeInfoBanner(
                ctx, 0xFFF5B238, 0xFF1D1913, 0x45F5B238, "软件橡皮擦切换",
                "轻点切换软橡皮状态。开启后，笔尖输入将携带 PEN_FLAG_ERASER 标志，适配未映射物理橡皮擦尾端的应用。"),
                UiModels.bottomMarginLp(ctx, 14f));
        } else {
            body.addView(makeInfoBanner(
                ctx, accentColor(), StudioDrawables.withAlpha(accentColor(), 0x1C), StudioDrawables.withAlpha(accentColor(), 0x55), "笔侧键 / 右键按住",
                "按住该快捷键时，手写笔事件将携带 PEN_FLAG_BARREL_SECONDARY 标志，松手或离页立即复位；适合替代鼠标右键调色盘或上下文菜单。"),
                UiModels.bottomMarginLp(ctx, 14f));
        }

        // 4. Grouped Visual Key Picker
        if (TabletExpressKeys.ACTION_KEY_TAP.equals(slot.actionType)
                || TabletExpressKeys.ACTION_KEY_HOLD.equals(slot.actionType)) {
            final TextView pickerTitle = new TextView(ctx);
            pickerTitle.setText(TabletExpressKeys.ACTION_KEY_HOLD.equals(slot.actionType)
                ? "选择按住的按键（点选即绑定）" : "选择主键（点选即绑定）");
            pickerTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            pickerTitle.setTypeface(Typeface.DEFAULT_BOLD);
            pickerTitle.setTextColor(COLOR_INK_SECONDARY);
            body.addView(pickerTitle, UiModels.bottomMarginLp(ctx, 10f));

            final List<TabletExpressKeys.KeyChoiceGroup> groups =
                TabletExpressKeys.pickerGroupsForSlot(slot);
            for (int g = 0; g < groups.size(); g++) {
                final TabletExpressKeys.KeyChoiceGroup group = groups.get(g);
                final TextView gTitle = new TextView(ctx);
                gTitle.setText(group.title);
                gTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
                gTitle.setTypeface(Typeface.DEFAULT_BOLD);
                gTitle.setTextColor(0xFF7D8596);
                body.addView(gTitle, UiModels.bottomMarginLp(ctx, 6f));

                final WrapFlowLayout flow = new WrapFlowLayout(ctx, dp(6f), dp(6f));
                for (int c = 0; c < group.choices.size(); c++) {
                    final TabletExpressKeys.KeyChoice choice = group.choices.get(c);
                    final boolean chosen = isKeyChoiceSelected(slot, choice, isMac);
                    final TextView chip = new TextView(ctx);
                    chip.setText(choice.displayLabel(isMac));
                    chip.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
                    chip.setFontFeatureSettings("\"tnum\" 1");
                    chip.setTypeface(chosen ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
                    chip.setTextColor(chosen ? Color.WHITE : 0xFFCBD1DD);
                    chip.setGravity(Gravity.CENTER);
                    chip.setMaxLines(1);
                    chip.setMinWidth(dp(40f));
                    chip.setPadding(dp(10f), 0, dp(10f), 0);
                    chip.setBackground(StudioDrawables.card(
                        ctx, chosen ? accentColor() : 0xFF1B202C,
                        chosen ? StudioDrawables.withAlpha(accentColor(), 0x99) : 0x14FFFFFF, 8f, 0.6f));
                    chip.setLayoutParams(new ViewGroup.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, dp(31f)));
                    UiModels.attachPressScale(chip);
                    chip.setOnClickListener(v -> selectKeyChoice(choice));
                    flow.addView(chip);
                }
                body.addView(flow, UiModels.bottomMarginLp(ctx, g + 1 < groups.size() ? 10f : 0f));
            }
        }

        slotEditorScroll.addView(body, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        slotEditorPaneHost.addView(slotEditorScroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        if (prevScroll > 0) {
            slotEditorScroll.post(() -> {
                if (slotEditorScroll != null) {
                    slotEditorScroll.scrollTo(0, prevScroll);
                }
            });
        }
    }

    private View makeModifierChip(Context ctx, String label, boolean active, Runnable onTap) {
        final TextView chip = new TextView(ctx);
        chip.setText(label);
        chip.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        chip.setTypeface(Typeface.DEFAULT_BOLD);
        chip.setTextColor(active ? Color.WHITE : 0xFFC2CAD9);
        chip.setGravity(Gravity.CENTER);
        chip.setMaxLines(1);
        chip.setPadding(dp(11f), 0, dp(11f), 0);
        chip.setBackground(StudioDrawables.pill(
            ctx, active ? accentColor() : 0xFF1B202C,
            active ? StudioDrawables.withAlpha(accentColor(), 0x99) : 0x14FFFFFF, 0.6f));
        chip.setLayoutParams(new ViewGroup.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(30f)));
        UiModels.attachPressScale(chip);
        chip.setOnClickListener(v -> onTap.run());
        return chip;
    }

    private View makeInfoBanner(Context ctx, int iconColor, int bg, int border,
                                String title, String message) {
        final LinearLayout card = new LinearLayout(ctx);
        card.setOrientation(LinearLayout.HORIZONTAL);
        card.setGravity(title != null ? Gravity.TOP : Gravity.CENTER_VERTICAL);
        final int padV = title != null ? dp(12f) : dp(9f);
        card.setPadding(dp(12f), padV, dp(12f), padV);
        card.setBackground(StudioDrawables.card(ctx, bg, border, title != null ? 12f : 10f, 0.6f));

        final ImageView icon = UiIcons.decorativeImage(
            ctx, R.drawable.ic_quiet_info, iconColor, title != null ? 16f : 15f);
        final LinearLayout.LayoutParams iconLp = new LinearLayout.LayoutParams(
            dp(title != null ? 16f : 15f), dp(title != null ? 16f : 15f));
        iconLp.rightMargin = dp(title != null ? 10f : 8f);
        card.addView(icon, iconLp);

        final LinearLayout col = new LinearLayout(ctx);
        col.setOrientation(LinearLayout.VERTICAL);
        if (title != null) {
            final TextView titleTv = new TextView(ctx);
            titleTv.setText(title);
            titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            titleTv.setTypeface(Typeface.DEFAULT_BOLD);
            titleTv.setTextColor(COLOR_INK_PRIMARY);
            col.addView(titleTv, UiModels.bottomMarginLp(ctx, 3f));
        }
        final TextView bodyTv = new TextView(ctx);
        bodyTv.setText(message);
        bodyTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        if (title != null) {
            bodyTv.setLineSpacing(dp(2.5f), 1f);
        }
        bodyTv.setTextColor(0xFF9EA7B8);
        col.addView(bodyTv);

        card.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return card;
    }

    private FrameLayout makePlusIcon(int color, float boxDp, float armDp) {
        final FrameLayout box = new FrameLayout(getContext());
        final int armPx = dp(armDp);
        final int thickPx = Math.max(2, dp(1.5f));
        final View hBar = new View(getContext());
        hBar.setBackground(makeSolidBar(color));
        box.addView(hBar, new FrameLayout.LayoutParams(armPx, thickPx, Gravity.CENTER));

        final View vBar = new View(getContext());
        vBar.setBackground(makeSolidBar(color));
        box.addView(vBar, new FrameLayout.LayoutParams(thickPx, armPx, Gravity.CENTER));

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

    private int dp(float val) {
        return DeviceLayout.dp(getContext(), val);
    }

    /**
     * Lightweight horizontal wrapping ViewGroup for modifier chips and visual key picker.
     */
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
            int x = 0;
            int y = 0;
            int rowH = 0;
            int maxLineW = 0;

            final int count = getChildCount();
            for (int i = 0; i < count; i++) {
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
            if (x > 0) {
                maxLineW = Math.max(maxLineW, x - hGapPx);
            }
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
            int x = getPaddingLeft();
            int y = getPaddingTop();
            int rowH = 0;
            final int rightLimit = getPaddingLeft() + availW;
            final int count = getChildCount();
            for (int i = 0; i < count; i++) {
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
