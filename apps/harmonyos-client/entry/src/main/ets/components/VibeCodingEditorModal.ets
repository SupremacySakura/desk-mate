import { ShortcutModifierChip } from './ShortcutModifierChip';
import {
  backdropScrimTransition,
  modalScaleTransition,
  REDUCE_MOTION_STORAGE_KEY
} from '../deskmate/Motion';
import {
  ACCENT_PRESET_STORAGE_KEY,
  APPEARANCE_MODE_STORAGE_KEY,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  hexWithAlpha,
  OinkPalette,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY,
  USER_REDUCE_MOTION_STORAGE_KEY
} from '../deskmate/ThemeTokens';
import {
  clampVibeAutoSendDelayMs,
  clampVibeTailHoldMs,
  cloneVibeCodingConfig,
  findVibeProfileById,
  formatVibeActionHint,
  formatVibeHotkeyLabel,
  resetBuiltInVibeProfile,
  VIBE_AUTO_SEND_MAX_MS,
  VIBE_AUTO_SEND_MIN_MS,
  VIBE_DICTATION_PRESETS,
  VIBE_KEY_CHOICES,
  VIBE_MAX_ACTIONS_PER_PROFILE,
  VIBE_MOD_ALT,
  VIBE_MOD_CTRL,
  VIBE_MOD_META,
  VIBE_MOD_SHIFT,
  VIBE_TAIL_HOLD_MAX_MS,
  VIBE_TAIL_HOLD_MIN_MS,
  VibeActionItem,
  VibeActionKind,
  VibeAgentProfile,
  VibeCodingConfig,
  VibeDictationPreset,
  VibeDictationPresetId,
  VibeKeyChoice,
  VibeOsLayout,
  VibeTriggerMode
} from '../deskmate/VibeCodingModel';
import { StudioGlyph } from './StudioGlyph';

type EditorTab = 'voice' | 'actions';

interface TriggerOption {
  id: VibeTriggerMode;
  label: string;
}

const TRIGGER_OPTIONS: Array<TriggerOption> = [
  { id: 'hold', label: '长按' },
  { id: 'tap_toggle', label: '单击切换' },
  { id: 'double_tap_toggle', label: '双击切换' }
];

@Component
export struct VibeCodingEditorModal {
  @Prop config: VibeCodingConfig = cloneVibeCodingConfig({
    version: 1,
    phoneMicEnabled: true,
    dictationPresetId: 'doubao',
    customHotkey: { modMask: 0, primaryUsage: 0x6D, triggerMode: 'hold', label: 'F18 长按' },
    tailHoldMs: 200,
    autoSendDelayMs: 350,
    cancelSendsEsc: true,
    autoSwitchProfile: true,
    activeProfileId: 'cli_agent',
    profiles: []
  });
  @Prop osLayout: VibeOsLayout = 'macos';
  @Prop isPhone: boolean = false;
  @Prop initialProfileId: string = 'cli_agent';
  @Prop foregroundAppId: string = '';
  @Prop foregroundAppName: string = '';

  @StorageProp(REDUCE_MOTION_STORAGE_KEY) private reduceMotion: boolean = false;
  @StorageProp(USER_REDUCE_MOTION_STORAGE_KEY) private userReduceMotion: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  onChangeConfig: (next: VibeCodingConfig) => void = () => {};
  onClose: () => void = () => {};

  @State private tab: EditorTab = 'voice';
  @State private draft: VibeCodingConfig = cloneVibeCodingConfig({
    version: 1,
    phoneMicEnabled: true,
    dictationPresetId: 'doubao',
    customHotkey: { modMask: 0, primaryUsage: 0x6D, triggerMode: 'hold', label: 'F18 长按' },
    tailHoldMs: 200,
    autoSendDelayMs: 350,
    cancelSendsEsc: true,
    autoSwitchProfile: true,
    activeProfileId: 'cli_agent',
    profiles: []
  });
  @State private selectedProfileId: string = 'cli_agent';
  @State private selectedSlotIdx: number = 0;

  aboutToAppear(): void {
    this.draft = cloneVibeCodingConfig(this.config);
    if (this.initialProfileId.length > 0 &&
        this.draft.profiles.some((p: VibeAgentProfile) => p.id === this.initialProfileId)) {
      this.selectedProfileId = this.initialProfileId;
    } else if (this.draft.profiles.length > 0) {
      this.selectedProfileId = this.draft.profiles[0].id;
    }
    this.selectedSlotIdx = 0;
  }

  private theme(): OinkPalette {
    return resolveOinkPalette(
      this.appearanceMode,
      this.systemDark,
      this.accentPreset,
      this.customAccentHex
    );
  }

  private effectiveReduceMotion(): boolean {
    return this.reduceMotion || this.userReduceMotion;
  }

  private commitDraft(mutator: (next: VibeCodingConfig) => void): void {
    const next: VibeCodingConfig = cloneVibeCodingConfig(this.draft);
    mutator(next);
    this.draft = next;
    this.onChangeConfig(next);
  }

  private activeProfile(): VibeAgentProfile {
    return findVibeProfileById(this.draft, this.selectedProfileId);
  }

  private activeAction(): VibeActionItem | undefined {
    const profile: VibeAgentProfile = this.activeProfile();
    if (profile.actions.length === 0) {
      return undefined;
    }
    const idx: number = Math.min(Math.max(0, this.selectedSlotIdx), profile.actions.length - 1);
    return profile.actions[idx];
  }

  private toggleCustomMod(bit: number): void {
    this.commitDraft((next: VibeCodingConfig) => {
      next.dictationPresetId = 'custom';
      const toggled: number = (next.customHotkey.modMask & bit) !== 0
        ? (next.customHotkey.modMask & ~bit)
        : (next.customHotkey.modMask | bit);
      next.customHotkey.modMask = toggled;
      next.customHotkey.label = formatVibeHotkeyLabel(next.customHotkey, this.osLayout);
    });
  }

  private toggleActionMod(bit: number): void {
    const profileId: string = this.selectedProfileId;
    const slotIdx: number = this.selectedSlotIdx;
    this.commitDraft((next: VibeCodingConfig) => {
      const profile: VibeAgentProfile | undefined =
        next.profiles.find((p: VibeAgentProfile) => p.id === profileId);
      if (profile === undefined || slotIdx < 0 || slotIdx >= profile.actions.length) {
        return;
      }
      const act: VibeActionItem = profile.actions[slotIdx];
      act.modMask = (act.modMask & bit) !== 0 ? (act.modMask & ~bit) : (act.modMask | bit);
    });
  }

  private updateSelectedAction(mutator: (act: VibeActionItem) => void): void {
    const profileId: string = this.selectedProfileId;
    const slotIdx: number = this.selectedSlotIdx;
    this.commitDraft((next: VibeCodingConfig) => {
      const profile: VibeAgentProfile | undefined =
        next.profiles.find((p: VibeAgentProfile) => p.id === profileId);
      if (profile === undefined || slotIdx < 0 || slotIdx >= profile.actions.length) {
        return;
      }
      mutator(profile.actions[slotIdx]);
    });
  }

  private addActionSlot(): void {
    const profileId: string = this.selectedProfileId;
    let nextIdx: number = 0;
    this.commitDraft((next: VibeCodingConfig) => {
      const profile: VibeAgentProfile | undefined =
        next.profiles.find((p: VibeAgentProfile) => p.id === profileId);
      if (profile === undefined || profile.actions.length >= VIBE_MAX_ACTIONS_PER_PROFILE) {
        return;
      }
      profile.actions.push({
        id: `${profile.id}_slot_${Date.now()}`,
        label: `动作 ${profile.actions.length + 1}`,
        kind: 'prompt_macro',
        modMask: 0,
        usePrimaryMod: false,
        primaryUsage: 0x28,
        repeatCount: 1,
        promptText: '继续',
        autoEnter: true
      });
      nextIdx = profile.actions.length - 1;
    });
    this.selectedSlotIdx = nextIdx;
  }

  private deleteSelectedAction(): void {
    const profileId: string = this.selectedProfileId;
    const slotIdx: number = this.selectedSlotIdx;
    let remaining: number = 0;
    this.commitDraft((next: VibeCodingConfig) => {
      const profile: VibeAgentProfile | undefined =
        next.profiles.find((p: VibeAgentProfile) => p.id === profileId);
      if (profile === undefined || profile.actions.length <= 1 ||
          slotIdx < 0 || slotIdx >= profile.actions.length) {
        return;
      }
      profile.actions.splice(slotIdx, 1);
      remaining = profile.actions.length;
    });
    if (remaining > 0) {
      this.selectedSlotIdx = Math.min(this.selectedSlotIdx, remaining - 1);
    }
  }

  @Builder
  private voiceSettingsTab() {
    Column({ space: 12 }) {
      // Phone mic toggle card
      Row({ space: 10 }) {
        Column({ space: 3 }) {
          Text('使用手机麦克风收音')
            .fontSize(13.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text)
          Text(this.draft.phoneMicEnabled
            ? '进入 Vibe 自动热待机（默认静音），按住说话即刻上行'
            : '已关闭：仅遥控电脑热键，使用电脑自带麦克风')
            .fontSize(11)
            .fontColor(this.theme().text3)
            .maxLines(2)
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)

        Toggle({ type: ToggleType.Switch, isOn: this.draft.phoneMicEnabled })
          .selectedColor(this.theme().primary)
          .onChange((isOn: boolean) => {
            this.commitDraft((next: VibeCodingConfig) => {
              next.phoneMicEnabled = isOn;
            });
          })
      }
      .width('100%')
      .padding({ left: 14, right: 12, top: 12, bottom: 12 })
      .backgroundColor(this.theme().well)
      .border({ width: 0.7, color: this.theme().divider })
      .borderRadius(12)

      // Dictation tool presets
      Column({ space: 8 }) {
        Text('听写工具热键预设')
          .fontSize(12)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text2)
          .alignSelf(ItemAlign.Start)

        ForEach(VIBE_DICTATION_PRESETS, (preset: VibeDictationPreset) => {
          Row({ space: 10 }) {
            Column({ space: 2 }) {
              Text(preset.name)
                .fontSize(13)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.draft.dictationPresetId === preset.id ? this.theme().primaryDeep : this.theme().text)
              Text(preset.subtitle)
                .fontSize(10.5)
                .fontColor(this.theme().text3)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
            }
            .layoutWeight(1)
            .alignItems(HorizontalAlign.Start)

            Text(this.osLayout === 'windows' ? preset.windows.label : preset.macos.label)
              .fontSize(10.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.draft.dictationPresetId === preset.id ? this.theme().primaryDeep : this.theme().text2)
              .padding({ left: 8, right: 8, top: 3, bottom: 3 })
              .backgroundColor(this.draft.dictationPresetId === preset.id
                ? this.theme().primarySoft
                : this.theme().card)
              .borderRadius(6)

            if (this.draft.dictationPresetId === preset.id) {
              StudioGlyph({ name: 'check', glyphSize: 15, color: this.theme().primaryDeep })
            }
          }
          .width('100%')
          .padding({ left: 12, right: 12, top: 9, bottom: 9 })
          .backgroundColor(this.draft.dictationPresetId === preset.id
            ? hexWithAlpha(this.theme().primary, 0x16)
            : this.theme().well)
          .border({
            width: this.draft.dictationPresetId === preset.id ? 1.0 : 0.7,
            color: this.draft.dictationPresetId === preset.id
              ? hexWithAlpha(this.theme().primary, 0x80)
              : this.theme().divider
          })
          .borderRadius(11)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.985 })
          .onClick(() => {
            this.commitDraft((next: VibeCodingConfig) => {
              next.dictationPresetId = preset.id as VibeDictationPresetId;
            });
          })
        }, (preset: VibeDictationPreset) => `preset:${preset.id}:${this.draft.dictationPresetId === preset.id}`)
      }
      .width('100%')

      // Custom hotkey details
      if (this.draft.dictationPresetId === 'custom') {
        Column({ space: 10 }) {
          Text(`当前自定义：${formatVibeHotkeyLabel(this.draft.customHotkey, this.osLayout)}`)
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().primaryDeep)
            .alignSelf(ItemAlign.Start)

          Row({ space: 6 }) {
            ShortcutModifierChip({
              label: this.osLayout === 'macos' ? '⌃ Ctrl' : 'Ctrl',
              selected: (this.draft.customHotkey.modMask & VIBE_MOD_CTRL) !== 0,
              onToggle: () => this.toggleCustomMod(VIBE_MOD_CTRL)
            })
            ShortcutModifierChip({
              label: this.osLayout === 'macos' ? '⌥ Opt' : 'Alt',
              selected: (this.draft.customHotkey.modMask & VIBE_MOD_ALT) !== 0,
              onToggle: () => this.toggleCustomMod(VIBE_MOD_ALT)
            })
            ShortcutModifierChip({
              label: this.osLayout === 'macos' ? '⇧ Shift' : 'Shift',
              selected: (this.draft.customHotkey.modMask & VIBE_MOD_SHIFT) !== 0,
              onToggle: () => this.toggleCustomMod(VIBE_MOD_SHIFT)
            })
            ShortcutModifierChip({
              label: this.osLayout === 'macos' ? '⌘ Cmd' : 'Win',
              selected: (this.draft.customHotkey.modMask & VIBE_MOD_META) !== 0,
              onToggle: () => this.toggleCustomMod(VIBE_MOD_META)
            })
          }
          .width('100%')

          Row({ space: 6 }) {
            ForEach(TRIGGER_OPTIONS, (opt: TriggerOption) => {
              Button(opt.label, { type: ButtonType.Normal })
                .height(30)
                .layoutWeight(1)
                .fontSize(11.5)
                .fontWeight(this.draft.customHotkey.triggerMode === opt.id ? FontWeight.Medium : FontWeight.Normal)
                .fontColor(this.draft.customHotkey.triggerMode === opt.id ? this.theme().onPrimary : this.theme().text2)
                .backgroundColor(this.draft.customHotkey.triggerMode === opt.id ? this.theme().primary : this.theme().card)
                .border({ width: 0.7, color: this.theme().border })
                .borderRadius(8)
                .onClick(() => {
                  this.commitDraft((next: VibeCodingConfig) => {
                    next.customHotkey.triggerMode = opt.id;
                    next.customHotkey.label = formatVibeHotkeyLabel(next.customHotkey, this.osLayout);
                  });
                })
            }, (opt: TriggerOption) => `trig:${opt.id}:${this.draft.customHotkey.triggerMode === opt.id}`)
          }
          .width('100%')

          Text('主键选择')
            .fontSize(11)
            .fontColor(this.theme().text3)
            .alignSelf(ItemAlign.Start)

          Flex({ wrap: FlexWrap.Wrap }) {
            ForEach(VIBE_KEY_CHOICES.slice(0, 18), (choice: VibeKeyChoice) => {
              Button(choice.shortLabel, { type: ButtonType.Normal })
                .height(28)
                .padding({ left: 9, right: 9 })
                .margin({ right: 6, bottom: 6 })
                .fontSize(11)
                .fontWeight(this.draft.customHotkey.primaryUsage === choice.usage ? FontWeight.Medium : FontWeight.Normal)
                .fontColor(this.draft.customHotkey.primaryUsage === choice.usage ? this.theme().onPrimary : this.theme().text2)
                .backgroundColor(this.draft.customHotkey.primaryUsage === choice.usage ? this.theme().primary : this.theme().card)
                .border({ width: 0.7, color: this.theme().border })
                .borderRadius(7)
                .onClick(() => {
                  this.commitDraft((next: VibeCodingConfig) => {
                    next.customHotkey.primaryUsage = choice.usage;
                    next.customHotkey.label = formatVibeHotkeyLabel(next.customHotkey, this.osLayout);
                  });
                })
            }, (choice: VibeKeyChoice) => `ck:${choice.usage}:${this.draft.customHotkey.primaryUsage === choice.usage}`)
          }
          .width('100%')
        }
        .width('100%')
        .padding(12)
        .backgroundColor(this.theme().well)
        .border({ width: 0.7, color: this.theme().divider })
        .borderRadius(12)
      }

      // Timing & cancel behavior
      Column({ space: 10 }) {
        Row() {
          Text('尾音保护延迟')
            .fontSize(12.5)
            .fontColor(this.theme().text)
          Blank()
          Text(`${this.draft.tailHoldMs} ms`)
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().primaryDeep)
        }
        .width('100%')

        Slider({
          value: this.draft.tailHoldMs,
          min: VIBE_TAIL_HOLD_MIN_MS,
          max: VIBE_TAIL_HOLD_MAX_MS,
          step: 20,
          style: SliderStyle.OutSet
        })
          .selectedColor(this.theme().primary)
          .trackColor(this.theme().divider)
          .onChange((val: number) => {
            this.commitDraft((next: VibeCodingConfig) => {
              next.tailHoldMs = clampVibeTailHoldMs(val);
            });
          })

        Row() {
          Text('右滑直发回车延迟')
            .fontSize(12.5)
            .fontColor(this.theme().text)
          Blank()
          Text(`${this.draft.autoSendDelayMs} ms`)
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().primaryDeep)
        }
        .width('100%')

        Slider({
          value: this.draft.autoSendDelayMs,
          min: VIBE_AUTO_SEND_MIN_MS,
          max: VIBE_AUTO_SEND_MAX_MS,
          step: 25,
          style: SliderStyle.OutSet
        })
          .selectedColor(this.theme().primary)
          .trackColor(this.theme().divider)
          .onChange((val: number) => {
            this.commitDraft((next: VibeCodingConfig) => {
              next.autoSendDelayMs = clampVibeAutoSendDelayMs(val);
            });
          })

        Row() {
          Column({ space: 2 }) {
            Text('左滑取消时补发 Esc')
              .fontSize(12.5)
              .fontColor(this.theme().text)
            Text('自动中断听写框或取消未完成语音')
              .fontSize(10.5)
              .fontColor(this.theme().text3)
          }
          .alignItems(HorizontalAlign.Start)
          Blank()
          Toggle({ type: ToggleType.Switch, isOn: this.draft.cancelSendsEsc })
            .selectedColor(this.theme().primary)
            .onChange((isOn: boolean) => {
              this.commitDraft((next: VibeCodingConfig) => {
                next.cancelSendsEsc = isOn;
              });
            })
        }
        .width('100%')
        .padding({ top: 4 })
      }
      .width('100%')
      .padding(14)
      .backgroundColor(this.theme().well)
      .border({ width: 0.7, color: this.theme().divider })
      .borderRadius(12)
    }
    .width('100%')
  }

  @Builder
  private actionsSettingsTab() {
    Column({ space: 12 }) {
      // Auto switch toggle
      Row({ space: 8 }) {
        Column({ space: 2 }) {
          Text('跟随电脑前台应用自动切换')
            .fontSize(13)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text)
          Text(this.draft.autoSwitchProfile
            ? (this.foregroundAppName.length > 0
              ? `当前前台：${this.foregroundAppName}（重新开启可解除手动锁定）`
              : (this.foregroundAppId.length > 0
                ? `当前前台：${this.foregroundAppId}（重新开启可解除手动锁定）`
                : '未收到前台应用信息，使用当前选中预设'))
            : '已关闭自动切换，使用当前手动选中的预设')
            .fontSize(10.5)
            .fontColor(this.theme().text3)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)

        Toggle({ type: ToggleType.Switch, isOn: this.draft.autoSwitchProfile })
          .selectedColor(this.theme().primary)
          .onChange((isOn: boolean) => {
            this.commitDraft((next: VibeCodingConfig) => {
              next.autoSwitchProfile = isOn;
            });
          })
      }
      .width('100%')
      .padding({ left: 12, right: 12, top: 10, bottom: 10 })
      .backgroundColor(this.theme().well)
      .border({ width: 0.7, color: this.theme().divider })
      .borderRadius(12)

      // Profile selector row
      Scroll() {
        Row({ space: 6 }) {
          ForEach(this.draft.profiles, (profile: VibeAgentProfile) => {
            Button(profile.shortName, { type: ButtonType.Normal })
              .height(30)
              .padding({ left: 12, right: 12 })
              .fontSize(11.5)
              .fontWeight(this.selectedProfileId === profile.id ? FontWeight.Medium : FontWeight.Normal)
              .fontColor(this.selectedProfileId === profile.id ? this.theme().onPrimary : this.theme().text2)
              .backgroundColor(this.selectedProfileId === profile.id ? this.theme().primary : this.theme().well)
              .border({ width: 0.7, color: this.theme().border })
              .borderRadius(8)
              .onClick(() => {
                this.selectedProfileId = profile.id;
                this.selectedSlotIdx = 0;
              })
          }, (profile: VibeAgentProfile) => `ep:${profile.id}:${this.selectedProfileId === profile.id}`)

          if (this.activeProfile().builtIn) {
            Button('恢复默认', { type: ButtonType.Normal })
              .height(30)
              .padding({ left: 10, right: 10 })
              .fontSize(11)
              .fontColor(this.theme().text2)
              .backgroundColor(this.theme().card)
              .border({ width: 0.7, color: this.theme().border })
              .borderRadius(8)
              .onClick(() => {
                const next: VibeCodingConfig = resetBuiltInVibeProfile(this.draft, this.selectedProfileId);
                this.draft = next;
                this.selectedSlotIdx = 0;
                this.onChangeConfig(next);
              })
          }
        }
      }
      .scrollable(ScrollDirection.Horizontal)
      .scrollBar(BarState.Off)
      .width('100%')

      // Slot grid selector
      Flex({ wrap: FlexWrap.Wrap }) {
        ForEach(this.activeProfile().actions, (act: VibeActionItem, idx: number) => {
          Column({ space: 2 }) {
            Text(act.label)
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.selectedSlotIdx === idx ? this.theme().primaryDeep : this.theme().text)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
            Text(formatVibeActionHint(act, this.osLayout))
              .fontSize(9.5)
              .fontColor(this.theme().text3)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
          }
          .width('48%')
          .padding({ left: 10, right: 10, top: 8, bottom: 8 })
          .margin({ right: idx % 2 === 0 ? '4%' : 0, bottom: 6 })
          .alignItems(HorizontalAlign.Start)
          .backgroundColor(this.selectedSlotIdx === idx
            ? hexWithAlpha(this.theme().primary, 0x16)
            : this.theme().well)
          .border({
            width: this.selectedSlotIdx === idx ? 1.0 : 0.7,
            color: this.selectedSlotIdx === idx
              ? hexWithAlpha(this.theme().primary, 0x80)
              : this.theme().divider
          })
          .borderRadius(10)
          .onClick(() => {
            this.selectedSlotIdx = idx;
          })
        }, (act: VibeActionItem, idx: number) => JSON.stringify([
          this.selectedProfileId, idx, act.id, this.selectedSlotIdx === idx, act.label,
          formatVibeActionHint(act, this.osLayout)
        ]))

        if (this.activeProfile().actions.length < VIBE_MAX_ACTIONS_PER_PROFILE) {
          Button({ type: ButtonType.Normal }) {
            Row({ space: 4 }) {
              StudioGlyph({ name: 'plus', glyphSize: 13, color: this.theme().primaryDeep })
              Text('新增槽位')
                .fontSize(11.5)
                .fontColor(this.theme().primaryDeep)
            }
          }
          .width('48%')
          .height(44)
          .backgroundColor(this.theme().primarySoft)
          .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x55) })
          .borderRadius(10)
          .onClick(() => this.addActionSlot())
        }
      }
      .width('100%')

      // Selected action editor
      if (this.activeAction() !== undefined) {
        Column({ space: 10 }) {
          Row() {
            Text('编辑当前槽位')
              .fontSize(12)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().text2)
            Blank()
            if (this.activeProfile().actions.length > 1) {
              Button({ type: ButtonType.Normal }) {
                Row({ space: 3 }) {
                  StudioGlyph({ name: 'trash', glyphSize: 13, color: this.theme().danger })
                  Text('删除')
                    .fontSize(11)
                    .fontColor(this.theme().danger)
                }
              }
              .height(26)
              .padding({ left: 8, right: 8 })
              .backgroundColor(this.theme().dangerSoft)
              .borderRadius(7)
              .onClick(() => this.deleteSelectedAction())
            }
          }
          .width('100%')

          TextInput({ text: this.activeAction()!.label, placeholder: '按钮名称' })
            .height(38)
            .fontSize(14)
            .fontColor(this.theme().text)
            .backgroundColor(this.theme().card)
            .borderRadius(9)
            .onChange((val: string) => {
              this.updateSelectedAction((act: VibeActionItem) => {
                act.label = val.slice(0, 20);
              });
            })

          Row({ space: 6 }) {
            Button('快捷键', { type: ButtonType.Normal })
              .height(30)
              .layoutWeight(1)
              .fontSize(11.5)
              .fontWeight(this.activeAction()!.kind === 'key_combo' ? FontWeight.Medium : FontWeight.Normal)
              .fontColor(this.activeAction()!.kind === 'key_combo' ? this.theme().onPrimary : this.theme().text2)
              .backgroundColor(this.activeAction()!.kind === 'key_combo' ? this.theme().primary : this.theme().card)
              .border({ width: 0.7, color: this.theme().border })
              .borderRadius(8)
              .onClick(() => {
                this.updateSelectedAction((act: VibeActionItem) => {
                  act.kind = 'key_combo';
                  if (act.primaryUsage <= 0) {
                    act.primaryUsage = 0x28;
                  }
                });
              })

            Button('Prompt 宏', { type: ButtonType.Normal })
              .height(30)
              .layoutWeight(1)
              .fontSize(11.5)
              .fontWeight(this.activeAction()!.kind === 'prompt_macro' ? FontWeight.Medium : FontWeight.Normal)
              .fontColor(this.activeAction()!.kind === 'prompt_macro' ? this.theme().onPrimary : this.theme().text2)
              .backgroundColor(this.activeAction()!.kind === 'prompt_macro' ? this.theme().primary : this.theme().card)
              .border({ width: 0.7, color: this.theme().border })
              .borderRadius(8)
              .onClick(() => {
                this.updateSelectedAction((act: VibeActionItem) => {
                  act.kind = 'prompt_macro';
                });
              })
          }
          .width('100%')

          if (this.activeAction()!.kind === 'key_combo') {
            Column({ space: 8 }) {
              Row({ space: 5 }) {
                ShortcutModifierChip({
                  label: this.osLayout === 'macos' ? '主⌘' : '主Ctrl',
                  selected: this.activeAction()!.usePrimaryMod,
                  onToggle: () => {
                    this.updateSelectedAction((act: VibeActionItem) => {
                      act.usePrimaryMod = !act.usePrimaryMod;
                    });
                  }
                })
                ShortcutModifierChip({
                  label: 'Ctrl',
                  selected: (this.activeAction()!.modMask & VIBE_MOD_CTRL) !== 0,
                  onToggle: () => this.toggleActionMod(VIBE_MOD_CTRL)
                })
                ShortcutModifierChip({
                  label: this.osLayout === 'macos' ? '⌥' : 'Alt',
                  selected: (this.activeAction()!.modMask & VIBE_MOD_ALT) !== 0,
                  onToggle: () => this.toggleActionMod(VIBE_MOD_ALT)
                })
                ShortcutModifierChip({
                  label: '⇧',
                  selected: (this.activeAction()!.modMask & VIBE_MOD_SHIFT) !== 0,
                  onToggle: () => this.toggleActionMod(VIBE_MOD_SHIFT)
                })
              }
              .width('100%')

              Flex({ wrap: FlexWrap.Wrap }) {
                ForEach(VIBE_KEY_CHOICES.slice(12), (choice: VibeKeyChoice) => {
                  Button(choice.shortLabel, { type: ButtonType.Normal })
                    .height(26)
                    .padding({ left: 8, right: 8 })
                    .margin({ right: 5, bottom: 5 })
                    .fontSize(10.5)
                    .fontColor(this.activeAction()!.primaryUsage === choice.usage ? this.theme().onPrimary : this.theme().text2)
                    .backgroundColor(this.activeAction()!.primaryUsage === choice.usage ? this.theme().primary : this.theme().card)
                    .border({ width: 0.6, color: this.theme().border })
                    .borderRadius(6)
                    .onClick(() => {
                      this.updateSelectedAction((act: VibeActionItem) => {
                        act.primaryUsage = choice.usage;
                      });
                    })
                }, (choice: VibeKeyChoice) => `ak:${choice.usage}:${this.activeAction()?.primaryUsage === choice.usage}`)
              }
              .width('100%')

              Row({ space: 6 }) {
                Text('连按次数')
                  .fontSize(11.5)
                  .fontColor(this.theme().text2)
                ForEach([1, 2], (cnt: number) => {
                  Button(cnt === 1 ? '单击' : '双击 ×2', { type: ButtonType.Normal })
                    .height(26)
                    .padding({ left: 10, right: 10 })
                    .fontSize(11)
                    .fontColor(this.activeAction()!.repeatCount === cnt ? this.theme().onPrimary : this.theme().text2)
                    .backgroundColor(this.activeAction()!.repeatCount === cnt ? this.theme().primary : this.theme().card)
                    .border({ width: 0.6, color: this.theme().border })
                    .borderRadius(7)
                    .onClick(() => {
                      this.updateSelectedAction((act: VibeActionItem) => {
                        act.repeatCount = cnt;
                      });
                    })
                }, (cnt: number) => `rep:${cnt}:${this.activeAction()?.repeatCount === cnt}`)
              }
              .width('100%')
            }
            .width('100%')
          } else {
            Column({ space: 8 }) {
              TextArea({ text: this.activeAction()!.promptText, placeholder: '输入要发送到电脑光标处的 Prompt 文本' })
                .height(74)
                .fontSize(13)
                .fontColor(this.theme().text)
                .backgroundColor(this.theme().card)
                .borderRadius(9)
                .onChange((val: string) => {
                  this.updateSelectedAction((act: VibeActionItem) => {
                    act.promptText = val.slice(0, 240);
                  });
                })

              Row() {
                Text('发送文本后自动补发回车 ↵')
                  .fontSize(12)
                  .fontColor(this.theme().text)
                Blank()
                Toggle({ type: ToggleType.Switch, isOn: this.activeAction()!.autoEnter })
                  .selectedColor(this.theme().primary)
                  .onChange((isOn: boolean) => {
                    this.updateSelectedAction((act: VibeActionItem) => {
                      act.autoEnter = isOn;
                    });
                  })
              }
              .width('100%')
            }
            .width('100%')
          }
        }
        .width('100%')
        .padding(12)
        .backgroundColor(this.theme().well)
        .border({ width: 0.7, color: this.theme().divider })
        .borderRadius(12)
      }
    }
    .width('100%')
  }

  build() {
    Stack({ alignContent: Alignment.Center }) {
      // Backdrop scrim
      Column()
        .width('100%')
        .height('100%')
        .backgroundColor('#730A0C12')
        .transition(backdropScrimTransition(this.effectiveReduceMotion()))
        .onClick(() => this.onClose())

      // Modal card
      Column({ space: 10 }) {
        // Header
        Row({ space: 8 }) {
          Text('Vibe Coding 设置')
            .fontSize(15.5)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.theme().text)
            .layoutWeight(1)

          Button({ type: ButtonType.Normal }) {
            StudioGlyph({ name: 'close', glyphSize: 16, color: this.theme().text2 })
          }
          .width(34)
          .height(34)
          .backgroundColor(this.theme().well)
          .borderRadius(10)
          .accessibilityText('关闭设置')
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
          .onClick(() => this.onClose())
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        // Segmented tabs
        Row({ space: 4 }) {
          Button('语音与热键', { type: ButtonType.Normal })
            .height(32)
            .layoutWeight(1)
            .fontSize(12.5)
            .fontWeight(this.tab === 'voice' ? FontWeight.Medium : FontWeight.Normal)
            .fontColor(this.tab === 'voice' ? this.theme().onPrimary : this.theme().text2)
            .backgroundColor(this.tab === 'voice' ? this.theme().primary : Color.Transparent)
            .borderRadius(8)
            .onClick(() => { this.tab = 'voice'; })

          Button('预设与快捷动作', { type: ButtonType.Normal })
            .height(32)
            .layoutWeight(1)
            .fontSize(12.5)
            .fontWeight(this.tab === 'actions' ? FontWeight.Medium : FontWeight.Normal)
            .fontColor(this.tab === 'actions' ? this.theme().onPrimary : this.theme().text2)
            .backgroundColor(this.tab === 'actions' ? this.theme().primary : Color.Transparent)
            .borderRadius(8)
            .onClick(() => { this.tab = 'actions'; })
        }
        .width('100%')
        .padding(3)
        .backgroundColor(this.theme().well)
        .border({ width: 0.7, color: this.theme().divider })
        .borderRadius(10)

        Scroll() {
          if (this.tab === 'voice') {
            this.voiceSettingsTab()
          } else {
            this.actionsSettingsTab()
          }
        }
        .layoutWeight(1)
        .width('100%')
        .scrollBar(BarState.Off)
        .edgeEffect(EdgeEffect.Spring)
      }
      .width(this.isPhone ? '94%' : '76%')
      .constraintSize({ maxWidth: 680, maxHeight: '88%' })
      .height(this.isPhone ? '84%' : '82%')
      .padding(16)
      .backgroundColor(this.theme().cardSolid)
      .border({ width: 0.9, color: this.theme().border })
      .borderRadius(18)
      .shadow({ radius: 28, color: '#38000000', offsetX: 0, offsetY: 12 })
      .transition(modalScaleTransition(this.effectiveReduceMotion()))
    }
    .width('100%')
    .height('100%')
    .zIndex(50)
  }
}
