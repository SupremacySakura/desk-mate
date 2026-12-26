package dev.deskmate.client;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.text.Editable;
import android.text.InputType;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

import java.util.List;

/**
 * In-page themed modal editor for Vibe Coding mode settings and 8-slot AI
 * action profiles. Mirrors TouchBarEditorModal's Quiet Squircle style.
 */
final class VibeCodingEditorModal extends FrameLayout {
    interface Callbacks {
        void onSettingsChanged(VibeCodingModel.Settings settings);
        void onClose();
    }

    private final boolean isPhone;
    private final Callbacks callbacks;
    private StudioDrawables.Palette palette;

    private VibeCodingModel.Settings workingSettings = VibeCodingModel.Settings.defaults();
    private boolean isWindowsHost;
    private int editingSlotIndex = -1;

    private LinearLayout card;
    private LinearLayout body;

    VibeCodingEditorModal(Context context, boolean isPhone, Callbacks callbacks) {
        super(context);
        this.isPhone = isPhone;
        this.callbacks = callbacks;
        this.palette = StudioDrawables.palette(context);

        setBackgroundColor(0x88000000);
        setClickable(true);
        setFocusable(true);
        setOnClickListener(v -> closeModal());

        card = new LinearLayout(context);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setClickable(true);
        card.setPadding(dp(16f), dp(14f), dp(16f), dp(14f));
        card.setBackground(StudioDrawables.card(context, palette.cardSolid, palette.hairline, 20f, 1f));

        final int maxW = dp(isPhone ? 360f : 620f);
        final LayoutParams lp = new LayoutParams(
            isPhone ? ViewGroup.LayoutParams.MATCH_PARENT : maxW,
            ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.CENTER);
        final int hMargin = dp(isPhone ? 12f : 24f);
        final int vMargin = dp(isPhone ? 18f : 20f);
        lp.setMargins(hMargin, vMargin, hMargin, vMargin);
        addView(card, lp);

        body = new LinearLayout(context);
        body.setOrientation(LinearLayout.VERTICAL);
        final ScrollView scroll = new ScrollView(context);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.addView(body, new LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(scroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    void updatePalette(StudioDrawables.Palette newPalette) {
        this.palette = newPalette;
        if (card != null) {
            card.setBackground(StudioDrawables.card(
                getContext(), palette.cardSolid, palette.hairline, 20f, 1f));
        }
        if (getVisibility() == VISIBLE) {
            rebuild();
        }
    }

    void open(VibeCodingModel.Settings settings, boolean isWindowsHost, int initialSlotIndex) {
        this.workingSettings = VibeCodingModel.parseSettings(VibeCodingModel.serializeSettings(settings));
        this.isWindowsHost = isWindowsHost;
        this.editingSlotIndex = initialSlotIndex;
        setVisibility(VISIBLE);
        UiModels.animatePanelEnter(card, 12f, true);
        rebuild();
    }

    void closeModal() {
        setVisibility(GONE);
        editingSlotIndex = -1;
        callbacks.onClose();
    }

    private void commit() {
        workingSettings.normalize();
        callbacks.onSettingsChanged(
            VibeCodingModel.parseSettings(VibeCodingModel.serializeSettings(workingSettings)));
    }

    private void rebuild() {
        body.removeAllViews();
        final Context ctx = getContext();

        if (editingSlotIndex >= 0 && editingSlotIndex < VibeCodingModel.SLOTS_PER_PROFILE) {
            buildSlotEditor(ctx, editingSlotIndex);
        } else {
            buildMainEditor(ctx);
        }
    }

    private void addHeader(Context ctx, String title, boolean showBackToMain) {
        final LinearLayout header = new LinearLayout(ctx);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);

        if (showBackToMain) {
            final ImageButton back = makeIconBtn(ctx, R.drawable.ic_quiet_back, "返回");
            back.setOnClickListener(v -> {
                editingSlotIndex = -1;
                rebuild();
            });
            final LinearLayout.LayoutParams bLp = new LinearLayout.LayoutParams(dp(30f), dp(30f));
            bLp.rightMargin = dp(8f);
            header.addView(back, bLp);
        }

        final TextView titleView = new TextView(ctx);
        titleView.setText(title);
        titleView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.5f);
        titleView.setTypeface(Typeface.DEFAULT_BOLD);
        titleView.setTextColor(palette.ink);
        header.addView(titleView, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final ImageButton close = makeIconBtn(ctx, R.drawable.ic_quiet_close, "关闭");
        close.setOnClickListener(v -> closeModal());
        header.addView(close, new LinearLayout.LayoutParams(dp(30f), dp(30f)));

        final LinearLayout.LayoutParams hLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        hLp.bottomMargin = dp(12f);
        body.addView(header, hLp);
    }

    private void buildMainEditor(Context ctx) {
        addHeader(ctx, "Vibe Coding 设置", false);

        // 1. Voice & Mic settings card
        final LinearLayout micSection = makeSectionCard(ctx);
        addToggleRow(ctx, micSection, "使用手机麦克风",
            "关闭或电脑无虚拟麦驱动时，仅发送听写热键",
            workingSettings.phoneMicEnabled, () -> {
                workingSettings.phoneMicEnabled = !workingSettings.phoneMicEnabled;
                commit();
                rebuild();
            });
        micSection.addView(UiModels.makeHairlineDivider(ctx, palette.softHairline, 0.7f));
        addToggleRow(ctx, micSection, "左滑取消同时发送 Esc",
            "取消本次听写时补发 Esc 关闭输入法候选",
            workingSettings.cancelSendsEsc, () -> {
                workingSettings.cancelSendsEsc = !workingSettings.cancelSendsEsc;
                commit();
                rebuild();
            });
        micSection.addView(UiModels.makeHairlineDivider(ctx, palette.softHairline, 0.7f));

        // Auto-send delay slider
        final LinearLayout delayRow = new LinearLayout(ctx);
        delayRow.setOrientation(LinearLayout.VERTICAL);
        delayRow.setPadding(0, dp(8f), 0, dp(2f));
        final LinearLayout delayHead = new LinearLayout(ctx);
        delayHead.setOrientation(LinearLayout.HORIZONTAL);
        delayHead.setGravity(Gravity.CENTER_VERTICAL);
        final TextView delayLbl = new TextView(ctx);
        delayLbl.setText("右滑自动发送延迟");
        delayLbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        delayLbl.setTypeface(Typeface.DEFAULT_BOLD);
        delayLbl.setTextColor(palette.ink);
        delayHead.addView(delayLbl, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        final TextView delayVal = new TextView(ctx);
        delayVal.setText(workingSettings.autoSendDelayMs + " ms");
        delayVal.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        delayVal.setTextColor(palette.accent);
        delayVal.setTypeface(Typeface.DEFAULT_BOLD);
        delayVal.setFontFeatureSettings("tnum");
        delayHead.addView(delayVal);
        delayRow.addView(delayHead);

        final SeekBar delaySeek = new SeekBar(ctx);
        final int steps = (VibeCodingModel.MAX_AUTO_SEND_DELAY_MS - VibeCodingModel.MIN_AUTO_SEND_DELAY_MS) / 25;
        delaySeek.setMax(steps);
        delaySeek.setProgress((workingSettings.autoSendDelayMs - VibeCodingModel.MIN_AUTO_SEND_DELAY_MS) / 25);
        delaySeek.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar sb, int p, boolean fromUser) {
                final int ms = VibeCodingModel.MIN_AUTO_SEND_DELAY_MS + p * 25;
                delayVal.setText(ms + " ms");
                if (fromUser) {
                    workingSettings.autoSendDelayMs = ms;
                }
            }
            @Override public void onStartTrackingTouch(SeekBar sb) {}
            @Override
            public void onStopTrackingTouch(SeekBar sb) {
                commit();
            }
        });
        delayRow.addView(delaySeek, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        micSection.addView(delayRow);
        addSection(ctx, "语音与上屏", micSection);

        // 2. Dictation hotkey presets
        final LinearLayout presetSection = makeSectionCard(ctx);
        final VibeCodingModel.HotkeyConfig eff = workingSettings.resolveEffectiveHotkey(isWindowsHost);
        final TextView effLabel = new TextView(ctx);
        effLabel.setText("当前生效：" + eff.displayLabel(isWindowsHost) + " · " + eff.triggerMode.label
            + (isWindowsHost ? "（Windows）" : "（macOS）"));
        effLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        effLabel.setTextColor(palette.accent);
        effLabel.setPadding(0, 0, 0, dp(8f));
        presetSection.addView(effLabel);

        for (int i = 0; i < VibeCodingModel.DICTATION_PRESETS.length; i += 2) {
            final LinearLayout pair = new LinearLayout(ctx);
            pair.setOrientation(LinearLayout.HORIZONTAL);
            pair.addView(makePresetChip(ctx, VibeCodingModel.DICTATION_PRESETS[i]),
                weightLp(0, 1f, dp(4f)));
            if (i + 1 < VibeCodingModel.DICTATION_PRESETS.length) {
                pair.addView(makePresetChip(ctx, VibeCodingModel.DICTATION_PRESETS[i + 1]),
                    weightLp(dp(4f), 1f, 0));
            } else {
                pair.addView(new View(ctx), weightLp(dp(4f), 1f, 0));
            }
            final LinearLayout.LayoutParams pLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            pLp.bottomMargin = dp(6f);
            presetSection.addView(pair, pLp);
        }

        if (VibeCodingModel.PRESET_CUSTOM.equals(workingSettings.activePresetId)) {
            presetSection.addView(buildCustomHotkeyControls(ctx));
        }
        addSection(ctx, "听写热键预设", presetSection);

        // 3. Profile switching & slots
        final LinearLayout profSection = makeSectionCard(ctx);
        addToggleRow(ctx, profSection, "按前台应用自动切换方案",
            "识别终端 / IDE 后 350 ms 防抖切换",
            workingSettings.autoSwitchProfile, () -> {
                workingSettings.autoSwitchProfile = !workingSettings.autoSwitchProfile;
                commit();
                rebuild();
            });
        profSection.addView(UiModels.makeHairlineDivider(ctx, palette.softHairline, 0.7f));
        addToggleRow(ctx, profSection, "锁定当前方案",
            "手动锁定后忽略前台应用变化",
            workingSettings.profileLocked, () -> {
                workingSettings.profileLocked = !workingSettings.profileLocked;
                commit();
                rebuild();
            });
        profSection.addView(UiModels.makeHairlineDivider(ctx, palette.softHairline, 0.7f));

        final LinearLayout profTabs = new LinearLayout(ctx);
        profTabs.setOrientation(LinearLayout.HORIZONTAL);
        profTabs.setPadding(0, dp(8f), 0, dp(8f));
        for (int i = 0; i < workingSettings.profiles.size(); i++) {
            final VibeCodingModel.ActionProfile p = workingSettings.profiles.get(i);
            final boolean active = p.id.equals(workingSettings.activeProfileId);
            final TextView chip = makePillChip(ctx, p.name, active);
            chip.setOnClickListener(v -> {
                workingSettings.activeProfileId = p.id;
                commit();
                rebuild();
            });
            final LinearLayout.LayoutParams cLp = new LinearLayout.LayoutParams(0, dp(30f), 1f);
            if (i < workingSettings.profiles.size() - 1) cLp.rightMargin = dp(6f);
            profTabs.addView(chip, cLp);
        }
        profSection.addView(profTabs);

        final VibeCodingModel.ActionProfile activeProfile = workingSettings.activeProfile();
        if (activeProfile != null) {
            final List<VibeCodingModel.ActionSlot> slots = activeProfile.slots;
            for (int i = 0; i < slots.size(); i += 2) {
                final LinearLayout row = new LinearLayout(ctx);
                row.setOrientation(LinearLayout.HORIZONTAL);
                row.addView(makeEditableSlotCard(ctx, i, slots.get(i)), weightLp(0, 1f, dp(4f)));
                if (i + 1 < slots.size()) {
                    row.addView(makeEditableSlotCard(ctx, i + 1, slots.get(i + 1)), weightLp(dp(4f), 1f, 0));
                } else {
                    row.addView(new View(ctx), weightLp(dp(4f), 1f, 0));
                }
                final LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                rLp.bottomMargin = dp(6f);
                profSection.addView(row, rLp);
            }

            final TextView resetBtn = new TextView(ctx);
            resetBtn.setText("恢复「" + activeProfile.name + "」默认槽位");
            resetBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            resetBtn.setTypeface(Typeface.DEFAULT_BOLD);
            resetBtn.setTextColor(palette.danger);
            resetBtn.setGravity(Gravity.CENTER);
            resetBtn.setPadding(dp(12f), dp(8f), dp(12f), dp(8f));
            resetBtn.setBackground(StudioDrawables.card(
                ctx, palette.dangerSoft, palette.dangerBorder, 10f, 0.7f));
            UiModels.attachPressScale(resetBtn);
            resetBtn.setOnClickListener(v -> {
                workingSettings.resetProfileToDefault(activeProfile.id);
                commit();
                rebuild();
            });
            final LinearLayout.LayoutParams rsLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            rsLp.topMargin = dp(4f);
            profSection.addView(resetBtn, rsLp);
        }
        addSection(ctx, "AI 动作方案（点击槽位编辑）", profSection);
    }

    private View buildCustomHotkeyControls(Context ctx) {
        final LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(0, dp(6f), 0, 0);

        final TextView keyLbl = makeMiniLabel(ctx, "自定义按键");
        box.addView(keyLbl);
        final HorizontalScrollView hsv = new HorizontalScrollView(ctx);
        hsv.setHorizontalScrollBarEnabled(false);
        final LinearLayout keyRow = new LinearLayout(ctx);
        keyRow.setOrientation(LinearLayout.HORIZONTAL);
        for (final VibeCodingModel.KeyOption opt : VibeCodingModel.CUSTOM_KEY_OPTIONS) {
            final boolean sel = workingSettings.customHotkey.hidUsage == opt.hidUsage;
            final TextView chip = makePillChip(ctx, opt.label, sel);
            chip.setPadding(dp(10f), 0, dp(10f), 0);
            chip.setOnClickListener(v -> {
                workingSettings.customHotkey.hidUsage = opt.hidUsage;
                commit();
                rebuild();
            });
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(28f));
            lp.rightMargin = dp(6f);
            keyRow.addView(chip, lp);
        }
        hsv.addView(keyRow);
        box.addView(hsv, UiModels.bottomMarginLp(ctx, 8f));

        box.addView(makeMiniLabel(ctx, "修饰键"));
        box.addView(makeModifierRow(ctx, workingSettings.customHotkey.modifiers, nextMask -> {
            workingSettings.customHotkey.modifiers = nextMask;
            commit();
            rebuild();
        }), UiModels.bottomMarginLp(ctx, 8f));

        box.addView(makeMiniLabel(ctx, "触发模式"));
        final LinearLayout trigRow = new LinearLayout(ctx);
        trigRow.setOrientation(LinearLayout.HORIZONTAL);
        final VibeCodingModel.DictationTriggerMode[] modes = VibeCodingModel.DictationTriggerMode.values();
        for (int i = 0; i < modes.length; i++) {
            final VibeCodingModel.DictationTriggerMode m = modes[i];
            final boolean sel = workingSettings.customHotkey.triggerMode == m;
            final TextView chip = makePillChip(ctx, m.label, sel);
            chip.setOnClickListener(v -> {
                workingSettings.customHotkey.triggerMode = m;
                commit();
                rebuild();
            });
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(28f), 1f);
            if (i < modes.length - 1) lp.rightMargin = dp(6f);
            trigRow.addView(chip, lp);
        }
        box.addView(trigRow);
        return box;
    }

    @SuppressLint("SetTextI18n")
    private void buildSlotEditor(Context ctx, int slotIdx) {
        final VibeCodingModel.ActionProfile profile = workingSettings.activeProfile();
        if (profile == null || slotIdx >= profile.slots.size()) {
            editingSlotIndex = -1;
            rebuild();
            return;
        }
        final VibeCodingModel.ActionSlot slot = profile.slots.get(slotIdx);
        addHeader(ctx, "编辑槽位 " + (slotIdx + 1) + " · " + profile.name, true);

        final LinearLayout cardBox = makeSectionCard(ctx);

        cardBox.addView(makeMiniLabel(ctx, "按钮名称"));
        final EditText labelInput = makeTextInput(ctx, slot.label, "例如：审查改动", false);
        cardBox.addView(labelInput, UiModels.bottomMarginLp(ctx, 10f));

        cardBox.addView(makeMiniLabel(ctx, "动作类型"));
        final LinearLayout typeRow = new LinearLayout(ctx);
        typeRow.setOrientation(LinearLayout.HORIZONTAL);
        final TextView shortcutTab = makePillChip(ctx, "快捷键组合",
            slot.type == VibeCodingModel.ActionType.HID_COMBO);
        final TextView promptTab = makePillChip(ctx, "Prompt 文本宏",
            slot.type == VibeCodingModel.ActionType.PROMPT_MACRO);
        shortcutTab.setOnClickListener(v -> {
            slot.label = labelInput.getText().toString().trim();
            slot.type = VibeCodingModel.ActionType.HID_COMBO;
            if (slot.hidUsage == 0) slot.hidUsage = VibeCodingModel.HID_K;
            rebuild();
        });
        promptTab.setOnClickListener(v -> {
            slot.label = labelInput.getText().toString().trim();
            slot.type = VibeCodingModel.ActionType.PROMPT_MACRO;
            rebuild();
        });
        typeRow.addView(shortcutTab, weightLp(0, 1f, dp(4f)));
        typeRow.addView(promptTab, weightLp(dp(4f), 1f, 0));
        cardBox.addView(typeRow, UiModels.bottomMarginLp(ctx, 10f));

        final EditText promptInput;
        final TextView promptErrorView;
        if (slot.type == VibeCodingModel.ActionType.PROMPT_MACRO) {
            cardBox.addView(makeMiniLabel(ctx, "发送文本（通过 0x1D UTF-8 注入）"));
            promptInput = makeTextInput(ctx, slot.promptText, "例如：/compact 或 运行测试", true);
            cardBox.addView(promptInput, UiModels.bottomMarginLp(ctx, 4f));

            final LinearLayout metaRow = new LinearLayout(ctx);
            metaRow.setOrientation(LinearLayout.HORIZONTAL);
            metaRow.setGravity(Gravity.CENTER_VERTICAL);

            promptErrorView = new TextView(ctx);
            promptErrorView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
            promptErrorView.setTextColor(palette.danger);
            promptErrorView.setVisibility(GONE);
            metaRow.addView(promptErrorView, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            final TextView byteCounter = new TextView(ctx);
            byteCounter.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
            byteCounter.setFontFeatureSettings("tnum");
            final Runnable updateByteCounter = () -> {
                final int bytes = VibeCodingModel.utf8ByteLength(promptInput.getText().toString());
                byteCounter.setText(bytes + " / " + VibeCodingModel.MAX_PROMPT_UTF8_BYTES + " 字节");
                byteCounter.setTextColor(bytes > VibeCodingModel.MAX_PROMPT_UTF8_BYTES
                    ? palette.danger : palette.inkMuted);
            };
            updateByteCounter.run();
            metaRow.addView(byteCounter);
            cardBox.addView(metaRow, UiModels.bottomMarginLp(ctx, 8f));

            promptInput.addTextChangedListener(new TextWatcher() {
                @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
                @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
                @Override
                public void afterTextChanged(Editable s) {
                    updateByteCounter.run();
                    if (promptErrorView.getVisibility() == VISIBLE) {
                        promptErrorView.setVisibility(GONE);
                    }
                }
            });

            addToggleRow(ctx, cardBox, "自动发送回车", "注入文本后补发 Enter",
                slot.autoEnter, () -> {
                    slot.label = labelInput.getText().toString().trim();
                    slot.promptText = promptInput.getText().toString();
                    slot.autoEnter = !slot.autoEnter;
                    rebuild();
                });
        } else {
            promptInput = null;
            promptErrorView = null;
            cardBox.addView(makeMiniLabel(ctx, "主键"));
            final int[] keyChoices = new int[] {
                VibeCodingModel.HID_TAB, VibeCodingModel.HID_ESC, VibeCodingModel.HID_ENTER,
                VibeCodingModel.HID_SPACE, VibeCodingModel.HID_UP, VibeCodingModel.HID_DOWN,
                VibeCodingModel.HID_GRAVE, VibeCodingModel.HID_C, VibeCodingModel.HID_D,
                VibeCodingModel.HID_I, VibeCodingModel.HID_K, VibeCodingModel.HID_L,
                VibeCodingModel.HID_P, VibeCodingModel.HID_T, VibeCodingModel.HID_Z,
                VibeCodingModel.HID_F13, 0x69, 0x6A, 0x6B,
            };
            final HorizontalScrollView khsv = new HorizontalScrollView(ctx);
            khsv.setHorizontalScrollBarEnabled(false);
            final LinearLayout kRow = new LinearLayout(ctx);
            kRow.setOrientation(LinearLayout.HORIZONTAL);
            for (final int usage : keyChoices) {
                final boolean sel = slot.hidUsage == usage;
                final TextView chip = makePillChip(ctx, VibeCodingModel.keyName(usage, isWindowsHost), sel);
                chip.setPadding(dp(11f), 0, dp(11f), 0);
                chip.setOnClickListener(v -> {
                    slot.label = labelInput.getText().toString().trim();
                    slot.hidUsage = usage;
                    rebuild();
                });
                final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, dp(28f));
                lp.rightMargin = dp(6f);
                kRow.addView(chip, lp);
            }
            khsv.addView(kRow);
            cardBox.addView(khsv, UiModels.bottomMarginLp(ctx, 8f));

            cardBox.addView(makeMiniLabel(ctx, "修饰键"));
            cardBox.addView(makeModifierRow(ctx, slot.modifiers, nextMask -> {
                slot.label = labelInput.getText().toString().trim();
                slot.modifiers = nextMask;
                rebuild();
            }), UiModels.bottomMarginLp(ctx, 8f));

            addToggleRow(ctx, cardBox, "Win 自动将 ⌘ 映射为 Ctrl",
                "同一套快捷键在 macOS / Windows 通用",
                slot.adaptPrimaryMod, () -> {
                    slot.label = labelInput.getText().toString().trim();
                    slot.adaptPrimaryMod = !slot.adaptPrimaryMod;
                    rebuild();
                });
        }

        body.addView(cardBox, UiModels.bottomMarginLp(ctx, 12f));

        final TextView saveBtn = new TextView(ctx);
        saveBtn.setText("保存槽位");
        saveBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        saveBtn.setTypeface(Typeface.DEFAULT_BOLD);
        saveBtn.setTextColor(palette.accentFg);
        saveBtn.setGravity(Gravity.CENTER);
        saveBtn.setBackground(StudioDrawables.card(ctx, palette.accent, Color.TRANSPARENT, 12f, 0f));
        UiModels.attachPressScale(saveBtn);
        saveBtn.setOnClickListener(v -> {
            if (promptInput != null) {
                final String candidatePrompt = promptInput.getText().toString();
                final String err = VibeCodingModel.promptValidationError(candidatePrompt);
                if (err != null) {
                    if (promptErrorView != null) {
                        promptErrorView.setText(err);
                        promptErrorView.setVisibility(VISIBLE);
                    }
                    Toast.makeText(ctx, err, Toast.LENGTH_SHORT).show();
                    promptInput.requestFocus();
                    return;
                }
                slot.promptText = candidatePrompt;
            }
            final String newLabel = labelInput.getText().toString().trim();
            slot.label = newLabel.isEmpty() ? ("动作 " + (slotIdx + 1)) : newLabel;
            commit();
            editingSlotIndex = -1;
            rebuild();
        });
        body.addView(saveBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(42f)));
    }

    private interface IntConsumer {
        void accept(int value);
    }

    private LinearLayout makeModifierRow(Context ctx, int currentMask, IntConsumer onChange) {
        final LinearLayout row = new LinearLayout(ctx);
        row.setOrientation(LinearLayout.HORIZONTAL);
        final int[] bits = new int[] {
            VibeCodingModel.MOD_CTRL,
            VibeCodingModel.MOD_ALT,
            VibeCodingModel.MOD_SHIFT,
            VibeCodingModel.MOD_META,
        };
        final String[] names = isWindowsHost
            ? new String[] { "Ctrl", "Alt", "Shift", "Win" }
            : new String[] { "⌃ Ctrl", "⌥ Opt", "⇧ Shift", "⌘ Cmd" };
        for (int i = 0; i < bits.length; i++) {
            final int bit = bits[i];
            final boolean on = (currentMask & bit) != 0;
            final TextView chip = makePillChip(ctx, names[i], on);
            chip.setOnClickListener(v -> onChange.accept(currentMask ^ bit));
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(28f), 1f);
            if (i < bits.length - 1) lp.rightMargin = dp(6f);
            row.addView(chip, lp);
        }
        return row;
    }

    private View makePresetChip(Context ctx, VibeCodingModel.PresetInfo preset) {
        final boolean active = preset.id.equals(workingSettings.activePresetId);
        final LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(10f), dp(8f), dp(10f), dp(8f));
        box.setBackground(StudioDrawables.card(
            ctx,
            active ? palette.accentSoft : palette.subtle,
            active ? palette.accentBorder : Color.TRANSPARENT,
            10f, active ? 1f : 0f));
        UiModels.attachPressScale(box);
        box.setOnClickListener(v -> {
            workingSettings.activePresetId = preset.id;
            commit();
            rebuild();
        });

        final TextView title = new TextView(ctx);
        title.setText(preset.label);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(active ? palette.accent : palette.ink);
        title.setMaxLines(1);
        title.setEllipsize(TextUtils.TruncateAt.END);
        box.addView(title);

        final TextView sub = new TextView(ctx);
        sub.setText(preset.subtitle);
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
        sub.setTextColor(palette.inkMuted);
        sub.setMaxLines(1);
        sub.setEllipsize(TextUtils.TruncateAt.END);
        box.addView(sub);
        return box;
    }

    private View makeEditableSlotCard(Context ctx, int idx, VibeCodingModel.ActionSlot slot) {
        final LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.HORIZONTAL);
        box.setGravity(Gravity.CENTER_VERTICAL);
        box.setPadding(dp(10f), dp(8f), dp(8f), dp(8f));
        box.setBackground(StudioDrawables.card(ctx, palette.subtle, palette.softHairline, 10f, 0.6f));
        UiModels.attachPressScale(box);
        box.setOnClickListener(v -> {
            editingSlotIndex = idx;
            rebuild();
        });

        final LinearLayout textCol = new LinearLayout(ctx);
        textCol.setOrientation(LinearLayout.VERTICAL);
        final TextView title = new TextView(ctx);
        title.setText(slot.label.isEmpty() ? ("动作 " + (idx + 1)) : slot.label);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.ink);
        title.setMaxLines(1);
        title.setEllipsize(TextUtils.TruncateAt.END);
        textCol.addView(title);

        final TextView hint = new TextView(ctx);
        hint.setText(slot.hintLabel(isWindowsHost));
        hint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
        hint.setTextColor(palette.inkMuted);
        hint.setMaxLines(1);
        hint.setEllipsize(TextUtils.TruncateAt.END);
        textCol.addView(hint);
        box.addView(textCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final ImageView editIcon = UiIcons.decorativeImage(ctx, R.drawable.ic_quiet_edit, palette.inkMuted, 13f);
        box.addView(editIcon, new LinearLayout.LayoutParams(dp(13f), dp(13f)));
        return box;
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

    private LinearLayout makeSectionCard(Context ctx) {
        final LinearLayout cardBox = new LinearLayout(ctx);
        cardBox.setOrientation(LinearLayout.VERTICAL);
        cardBox.setPadding(dp(12f), dp(10f), dp(12f), dp(10f));
        cardBox.setBackground(StudioDrawables.card(ctx, palette.surface, palette.hairline, 14f, 0.7f));
        return cardBox;
    }

    private void addSection(Context ctx, String title, View content) {
        final TextView lbl = makeMiniLabel(ctx, title);
        body.addView(lbl, UiModels.bottomMarginLp(ctx, 5f));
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

    private TextView makePillChip(Context ctx, String text, boolean active) {
        final TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        tv.setTextColor(active ? palette.accentFg : palette.inkSecondary);
        tv.setGravity(Gravity.CENTER);
        tv.setMaxLines(1);
        tv.setEllipsize(TextUtils.TruncateAt.END);
        tv.setBackground(StudioDrawables.card(
            ctx, active ? palette.accent : palette.subtle,
            active ? Color.TRANSPARENT : palette.softHairline, 8f, active ? 0f : 0.6f));
        UiModels.attachPressScale(tv);
        return tv;
    }

    private EditText makeTextInput(Context ctx, String initial, String hint, boolean multiLine) {
        final EditText et = new EditText(ctx);
        et.setText(initial != null ? initial : "");
        et.setHint(hint);
        et.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        et.setTextColor(palette.ink);
        et.setHintTextColor(palette.inkMuted);
        et.setPadding(dp(11f), dp(9f), dp(11f), dp(9f));
        et.setBackground(StudioDrawables.card(ctx, palette.subtle, palette.hairline, 10f, 0.8f));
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

    private LinearLayout.LayoutParams weightLp(int leftMargin, float weight, int rightMargin) {
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, weight);
        lp.leftMargin = leftMargin;
        lp.rightMargin = rightMargin;
        return lp;
    }

    private int dp(float v) {
        return UiModels.dp(getContext(), v);
    }
}
