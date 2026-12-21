import {
  HID_MOD_ALT,
  HID_MOD_CTRL,
  HID_MOD_META,
  HID_MOD_SHIFT
} from '../deskmate/KeyboardLayout';
import {
  backdropScrimTransition,
  modalScaleTransition,
  panelExpandTransition,
  REDUCE_MOTION_STORAGE_KEY,
  uiSpringAnimateParam
} from '../deskmate/Motion';
import {
  cloneExpressKeysConfig,
  createBlankProfileInConfig,
  createDefaultExpressKeysConfig,
  createNewExpressKeySlot,
  duplicateProfileInConfig,
  EXPRESS_KEY_HOLD_MOD_GROUP,
  EXPRESS_KEY_PICKER_GROUPS,
  ExpressKeyActionType,
  ExpressKeyChoice,
  ExpressKeyChoiceGroup,
  ExpressKeyProfile,
  ExpressKeysConfig,
  ExpressKeySlot,
  findProfileIndexById,
  formatExpressKeyShortcut,
  getActiveProfile,
  HID_KEY_SPACE,
  HID_KEY_Z,
  MAX_EXPRESS_KEY_LABEL_LEN,
  MAX_EXPRESS_KEY_PROFILES,
  MAX_EXPRESS_KEY_SLOTS,
  MAX_PROFILE_NAME_LEN,
  MIN_EXPRESS_KEY_SLOTS,
  restoreAllBuiltInProfiles,
  restoreSingleBuiltInProfile,
  sanitizeKeyLabel,
  sanitizeProfileName
} from '../deskmate/TabletExpressKeys';
import { StudioGlyph } from './StudioGlyph';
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

interface ActionTypeOption {
  type: ExpressKeyActionType;
  label: string;
}

const ACTION_TYPE_OPTIONS: Array<ActionTypeOption> = [
  { type: 'key_tap', label: '组合键点按' },
  { type: 'key_hold', label: '按住保持' },
  { type: 'eraser_toggle', label: '软橡皮' },
  { type: 'pen_secondary_hold', label: '笔右键' }
];

const PROFILE_RENAME_INPUT_ID: string = 'expressKeyProfileRenameInput';

@Component
export struct ExpressKeysEditorModal {
  @Prop config: ExpressKeysConfig = createDefaultExpressKeysConfig();
  @Prop isMac: boolean = true;
  @Prop initialSlotIndex: number = 0;
  @Prop initialAction: 'none' | 'new_profile' = 'none';
  @StorageProp(REDUCE_MOTION_STORAGE_KEY) private reduceMotion: boolean = false;
  @StorageProp(USER_REDUCE_MOTION_STORAGE_KEY) private userReduceMotion: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  private theme(): OinkPalette {
    return resolveOinkPalette(
      this.appearanceMode,
      this.systemDark,
      this.accentPreset,
      this.customAccentHex
    );
  }

  private themeKey(): string {
    return `${this.appearanceMode}:${this.systemDark ? 1 : 0}:${this.accentPreset}:${this.customAccentHex}`;
  }

  private effectiveReduceMotion(): boolean {
    return this.reduceMotion || this.userReduceMotion;
  }

  onChangeConfig: (next: ExpressKeysConfig) => void = () => {};
  onClose: () => void = () => {};

  @State private selectedSlotIndex: number = 0;
  @State private labelDraft: string = '';
  @State private creatingProfile: boolean = false;
  @State private renamingProfile: boolean = false;
  @State private renamePlaceholderName: string = '';
  @State private profileNameDraft: string = '';
  @State private confirmDeleteProfile: boolean = false;
  @State private confirmResetMenu: boolean = false;
  private focusRenameTimer: number = -1;
  private labelCommitTimer: number = -1;
  private labelDirty: boolean = false;

  aboutToAppear(): void {
    const profile: ExpressKeyProfile = getActiveProfile(this.config);
    const clampedIndex: number = Math.min(
      Math.max(0, this.initialSlotIndex),
      Math.max(0, profile.keys.length - 1)
    );
    this.selectedSlotIndex = clampedIndex;
    if (profile.keys.length > 0) {
      this.labelDraft = profile.keys[clampedIndex].label;
    }
    this.profileNameDraft = profile.name;
    this.renamePlaceholderName = profile.name;
    if (this.initialAction === 'new_profile' && this.config.profiles.length < MAX_EXPRESS_KEY_PROFILES) {
      this.creatingProfile = true;
    }
  }

  aboutToDisappear(): void {
    if (this.focusRenameTimer !== -1) {
      clearTimeout(this.focusRenameTimer);
      this.focusRenameTimer = -1;
    }
    this.flushLabelDraft();
  }

  private activeProfile(): ExpressKeyProfile {
    return getActiveProfile(this.config);
  }

  private activeSlot(): ExpressKeySlot {
    const profile: ExpressKeyProfile = this.activeProfile();
    const idx: number = Math.min(Math.max(0, this.selectedSlotIndex), profile.keys.length - 1);
    return profile.keys[idx];
  }

  private focusRenameInput(): void {
    if (this.focusRenameTimer !== -1) {
      clearTimeout(this.focusRenameTimer);
      this.focusRenameTimer = -1;
    }
    this.focusRenameTimer = setTimeout(() => {
      this.focusRenameTimer = -1;
      try {
        this.getUIContext().getFocusController().requestFocus(PROFILE_RENAME_INPUT_ID);
      } catch (_err) {
        // Ignore if input is already unmounted.
      }
    }, 80);
  }

  private clearLabelCommitTimer(): void {
    if (this.labelCommitTimer !== -1) {
      clearTimeout(this.labelCommitTimer);
      this.labelCommitTimer = -1;
    }
  }

  private flushLabelDraft(): void {
    this.clearLabelCommitTimer();
    if (!this.labelDirty) {
      return;
    }
    this.labelDirty = false;
    const currentSlot: ExpressKeySlot = this.activeSlot();
    const normalized: string = sanitizeKeyLabel(this.labelDraft, currentSlot.label);
    this.labelDraft = normalized;
    if (normalized !== currentSlot.label) {
      this.mutateSelectedSlot((slot: ExpressKeySlot) => {
        slot.label = normalized;
      });
    }
  }

  private scheduleLabelCommit(): void {
    this.clearLabelCommitTimer();
    this.labelCommitTimer = setTimeout(() => {
      this.labelCommitTimer = -1;
      if (!this.labelDirty) {
        return;
      }
      const trimmed: string = this.labelDraft.trim();
      if (trimmed.length === 0) {
        return;
      }
      this.labelDirty = false;
      const sanitized: string = trimmed.slice(0, MAX_EXPRESS_KEY_LABEL_LEN);
      if (sanitized !== this.activeSlot().label) {
        this.mutateSelectedSlot((slot: ExpressKeySlot) => {
          slot.label = sanitized;
        });
      }
    }, 280);
  }

  private closeModal(): void {
    this.flushLabelDraft();
    this.onClose();
  }

  private commitConfig(next: ExpressKeysConfig, nextSlotIndex?: number): void {
    this.clearLabelCommitTimer();
    this.labelDirty = false;
    const profile: ExpressKeyProfile = getActiveProfile(next);
    const idx: number = nextSlotIndex !== undefined
      ? Math.min(Math.max(0, nextSlotIndex), profile.keys.length - 1)
      : Math.min(Math.max(0, this.selectedSlotIndex), profile.keys.length - 1);
    this.selectedSlotIndex = idx;
    if (profile.keys.length > 0) {
      this.labelDraft = profile.keys[idx].label;
    }
    this.profileNameDraft = profile.name;
    this.renamePlaceholderName = profile.name;
    this.onChangeConfig(next);
  }

  private selectProfile(profileId: string): void {
    if (profileId === this.config.activeProfileId) {
      return;
    }
    this.flushLabelDraft();
    this.creatingProfile = false;
    this.renamingProfile = false;
    this.confirmDeleteProfile = false;
    this.confirmResetMenu = false;
    const next: ExpressKeysConfig = cloneExpressKeysConfig(this.config);
    next.activeProfileId = profileId;
    this.commitConfig(next, 0);
  }

  private selectSlot(index: number): void {
    const profile: ExpressKeyProfile = this.activeProfile();
    if (index < 0 || index >= profile.keys.length) {
      return;
    }
    if (index !== this.selectedSlotIndex) {
      this.flushLabelDraft();
    }
    this.selectedSlotIndex = index;
    this.labelDraft = this.activeProfile().keys[index].label;
  }

  private mutateSelectedSlot(mutator: (slot: ExpressKeySlot) => void): void {
    const next: ExpressKeysConfig = cloneExpressKeysConfig(this.config);
    const pIdx: number = findProfileIndexById(next, next.activeProfileId);
    if (pIdx < 0) {
      return;
    }
    const keys: Array<ExpressKeySlot> = next.profiles[pIdx].keys;
    const sIdx: number = Math.min(Math.max(0, this.selectedSlotIndex), keys.length - 1);
    if (this.labelDirty) {
      this.clearLabelCommitTimer();
      this.labelDirty = false;
      const normalized: string = sanitizeKeyLabel(this.labelDraft, keys[sIdx].label);
      this.labelDraft = normalized;
      keys[sIdx].label = normalized;
    }
    mutator(keys[sIdx]);
    this.onChangeConfig(next);
  }

  private addSlot(): void {
    this.flushLabelDraft();
    const profile: ExpressKeyProfile = this.activeProfile();
    if (profile.keys.length >= MAX_EXPRESS_KEY_SLOTS) {
      return;
    }
    const next: ExpressKeysConfig = cloneExpressKeysConfig(this.config);
    const pIdx: number = findProfileIndexById(next, next.activeProfileId);
    if (pIdx < 0) {
      return;
    }
    const newSlot: ExpressKeySlot = createNewExpressKeySlot(next.profiles[pIdx].keys);
    next.profiles[pIdx].keys.push(newSlot);
    this.commitConfig(next, next.profiles[pIdx].keys.length - 1);
  }

  private deleteSlot(index: number): void {
    this.flushLabelDraft();
    const profile: ExpressKeyProfile = this.activeProfile();
    if (profile.keys.length <= MIN_EXPRESS_KEY_SLOTS || index < 0 || index >= profile.keys.length) {
      return;
    }
    const next: ExpressKeysConfig = cloneExpressKeysConfig(this.config);
    const pIdx: number = findProfileIndexById(next, next.activeProfileId);
    if (pIdx < 0) {
      return;
    }
    const prevSelected: number = this.selectedSlotIndex;
    next.profiles[pIdx].keys.splice(index, 1);
    const remaining: number = next.profiles[pIdx].keys.length;
    let nextIdx: number = prevSelected;
    if (index < prevSelected) {
      nextIdx = prevSelected - 1;
    } else if (index === prevSelected) {
      nextIdx = Math.min(index, remaining - 1);
    }
    nextIdx = Math.min(Math.max(0, nextIdx), remaining - 1);
    this.commitConfig(next, nextIdx);
  }

  private moveSlot(index: number, delta: number): void {
    this.flushLabelDraft();
    const profile: ExpressKeyProfile = this.activeProfile();
    const target: number = index + delta;
    if (target < 0 || target >= profile.keys.length) {
      return;
    }
    const next: ExpressKeysConfig = cloneExpressKeysConfig(this.config);
    const pIdx: number = findProfileIndexById(next, next.activeProfileId);
    if (pIdx < 0) {
      return;
    }
    const keys: Array<ExpressKeySlot> = next.profiles[pIdx].keys;
    const temp: ExpressKeySlot = keys[index];
    keys[index] = keys[target];
    keys[target] = temp;
    let nextSelected: number = this.selectedSlotIndex;
    if (this.selectedSlotIndex === index) {
      nextSelected = target;
    } else if (this.selectedSlotIndex === target) {
      nextSelected = index;
    }
    this.commitConfig(next, nextSelected);
  }

  private createBlankProfile(): void {
    this.flushLabelDraft();
    if (this.config.profiles.length >= MAX_EXPRESS_KEY_PROFILES) {
      return;
    }
    this.creatingProfile = false;
    this.confirmDeleteProfile = false;
    this.confirmResetMenu = false;
    const next: ExpressKeysConfig = createBlankProfileInConfig(this.config);
    this.commitConfig(next, 0);
    const created: ExpressKeyProfile = getActiveProfile(next);
    this.renamePlaceholderName = created.name;
    this.profileNameDraft = '';
    this.renamingProfile = true;
    this.focusRenameInput();
  }

  private duplicateCurrentProfile(): void {
    this.flushLabelDraft();
    if (this.config.profiles.length >= MAX_EXPRESS_KEY_PROFILES) {
      return;
    }
    this.creatingProfile = false;
    this.confirmDeleteProfile = false;
    this.confirmResetMenu = false;
    const next: ExpressKeysConfig = duplicateProfileInConfig(this.config, this.activeProfile().id);
    this.commitConfig(next, 0);
    const created: ExpressKeyProfile = getActiveProfile(next);
    this.renamePlaceholderName = created.name;
    this.profileNameDraft = '';
    this.renamingProfile = true;
    this.focusRenameInput();
  }

  private toggleRenameBar(): void {
    this.creatingProfile = false;
    this.confirmDeleteProfile = false;
    this.confirmResetMenu = false;
    if (this.renamingProfile) {
      this.renamingProfile = false;
      return;
    }
    const active: ExpressKeyProfile = this.activeProfile();
    this.renamePlaceholderName = active.name;
    this.profileNameDraft = active.name;
    this.renamingProfile = true;
    this.focusRenameInput();
  }

  private saveProfileRename(): void {
    const active: ExpressKeyProfile = this.activeProfile();
    const next: ExpressKeysConfig = cloneExpressKeysConfig(this.config);
    const pIdx: number = findProfileIndexById(next, next.activeProfileId);
    if (pIdx >= 0) {
      next.profiles[pIdx].name = sanitizeProfileName(this.profileNameDraft, active.name);
      this.profileNameDraft = next.profiles[pIdx].name;
      this.renamePlaceholderName = next.profiles[pIdx].name;
      this.onChangeConfig(next);
    }
    this.renamingProfile = false;
  }

  private deleteCurrentCustomProfile(): void {
    const active: ExpressKeyProfile = this.activeProfile();
    if (active.isBuiltIn || this.config.profiles.length <= 1) {
      this.confirmDeleteProfile = false;
      return;
    }
    const next: ExpressKeysConfig = cloneExpressKeysConfig(this.config);
    const pIdx: number = findProfileIndexById(next, active.id);
    if (pIdx >= 0) {
      next.profiles.splice(pIdx, 1);
      const fallbackIdx: number = Math.max(0, pIdx - 1);
      next.activeProfileId = next.profiles[fallbackIdx].id;
      this.confirmDeleteProfile = false;
      this.commitConfig(next, 0);
    }
  }

  private restoreCurrentProfileDefault(): void {
    this.flushLabelDraft();
    const active: ExpressKeyProfile = this.activeProfile();
    if (!active.isBuiltIn) {
      return;
    }
    const next: ExpressKeysConfig = restoreSingleBuiltInProfile(this.config, active.id);
    this.confirmResetMenu = false;
    this.renamingProfile = false;
    this.commitConfig(next, 0);
  }

  private restoreAllBuiltInDefaults(): void {
    this.flushLabelDraft();
    const next: ExpressKeysConfig = restoreAllBuiltInProfiles(this.config);
    this.confirmResetMenu = false;
    this.creatingProfile = false;
    this.renamingProfile = false;
    this.confirmDeleteProfile = false;
    this.commitConfig(next, 0);
  }

  private setSlotActionType(actionType: ExpressKeyActionType): void {
    this.mutateSelectedSlot((slot: ExpressKeySlot) => {
      slot.actionType = actionType;
      slot.winOverride = undefined;
      if (actionType === 'eraser_toggle' || actionType === 'pen_secondary_hold') {
        slot.usePrimaryMod = false;
        slot.modMask = 0;
        slot.hidUsage = 0;
        slot.repeatOnHold = false;
      } else if (actionType === 'key_hold') {
        slot.modMask = 0;
        slot.repeatOnHold = false;
        if (!slot.usePrimaryMod && slot.hidUsage === 0) {
          slot.hidUsage = HID_KEY_SPACE;
        }
      } else {
        if (slot.hidUsage === 0) {
          slot.hidUsage = HID_KEY_Z;
        }
      }
    });
  }

  private togglePrimaryMod(): void {
    this.mutateSelectedSlot((slot: ExpressKeySlot) => {
      slot.usePrimaryMod = !slot.usePrimaryMod;
      slot.winOverride = undefined;
    });
  }

  private toggleModBit(bit: number): void {
    this.mutateSelectedSlot((slot: ExpressKeySlot) => {
      if ((slot.modMask & bit) !== 0) {
        slot.modMask &= ~bit;
      } else {
        slot.modMask |= bit;
      }
      slot.winOverride = undefined;
    });
  }

  private isModBitChecked(slot: ExpressKeySlot, bit: number): boolean {
    return (slot.modMask & bit) !== 0;
  }

  private selectKeyChoice(choice: ExpressKeyChoice): void {
    this.mutateSelectedSlot((slot: ExpressKeySlot) => {
      if (slot.actionType === 'key_hold' && choice.usePrimaryMod === true) {
        slot.usePrimaryMod = true;
        slot.hidUsage = 0;
      } else {
        if (slot.actionType === 'key_hold') {
          slot.usePrimaryMod = false;
        }
        slot.hidUsage = choice.usage;
      }
      slot.winOverride = undefined;
    });
  }

  private isKeyChoiceSelected(slot: ExpressKeySlot, choice: ExpressKeyChoice): boolean {
    if (slot.actionType === 'key_hold') {
      if (choice.usePrimaryMod === true) {
        return slot.usePrimaryMod && slot.hidUsage === 0;
      }
      return !slot.usePrimaryMod && slot.hidUsage === choice.usage;
    }
    if (!this.isMac && slot.winOverride !== undefined) {
      return slot.winOverride.hidUsage === choice.usage;
    }
    return slot.hidUsage === choice.usage;
  }

  private choiceDisplayLabel(choice: ExpressKeyChoice): string {
    if (this.isMac && choice.macLabel !== undefined) {
      return choice.macLabel;
    }
    if (!this.isMac && choice.winLabel !== undefined) {
      return choice.winLabel;
    }
    return choice.label;
  }

  private pickerGroupsForSlot(slot: ExpressKeySlot): Array<ExpressKeyChoiceGroup> {
    if (slot.actionType === 'key_hold') {
      return [EXPRESS_KEY_HOLD_MOD_GROUP, ...EXPRESS_KEY_PICKER_GROUPS];
    }
    return EXPRESS_KEY_PICKER_GROUPS;
  }

  @Builder
  private plusIcon(color: ResourceColor) {
    Stack({ alignContent: Alignment.Center }) {
      Row()
        .width(9.5)
        .height(1.5)
        .borderRadius(1)
        .backgroundColor(color)
      Column()
        .width(1.5)
        .height(9.5)
        .borderRadius(1)
        .backgroundColor(color)
    }
    .width(12)
    .height(12)
    .hitTestBehavior(HitTestMode.None)
  }

  @Builder
  private modifierChip(label: string, active: boolean, onTap: () => void) {
    Button({ type: ButtonType.Normal }) {
      Text(label)
        .fontSize(12)
        .fontWeight(FontWeight.Medium)
        .fontColor(active ? this.theme().onPrimary : this.theme().text2)
        .maxLines(1)
    }
    .height(30)
    .padding({ left: 11, right: 11 })
    .borderRadius(999)
    .backgroundColor(active ? this.theme().primary : this.theme().well)
    .border({ width: 0.7, color: active ? this.theme().primary : this.theme().border })
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .onClick(onTap)
  }

  @Builder
  private profileBar() {
    Column({ space: 8 }) {
      Row({ space: 8 }) {
        Scroll() {
          Row({ space: 6 }) {
            ForEach(this.config.profiles, (profile: ExpressKeyProfile) => {
              Button({ type: ButtonType.Normal }) {
                Row({ space: 5 }) {
                  Text(profile.name)
                    .fontSize(12)
                    .fontWeight(profile.id === this.config.activeProfileId ? FontWeight.Medium : FontWeight.Normal)
                    .fontColor(profile.id === this.config.activeProfileId ? this.theme().onPrimary : this.theme().text2)
                    .maxLines(1)
                    .textOverflow({ overflow: TextOverflow.Ellipsis })
                    .constraintSize({ maxWidth: 132 })
                  if (!profile.isBuiltIn) {
                    Text('自定义')
                      .fontSize(9.5)
                      .fontColor(profile.id === this.config.activeProfileId ? this.theme().onPrimary : this.theme().text3)
                      .opacity(profile.id === this.config.activeProfileId ? 0.85 : 1.0)
                      .padding({ left: 5, right: 5, top: 1, bottom: 1 })
                      .borderRadius(4)
                      .backgroundColor(profile.id === this.config.activeProfileId ? hexWithAlpha(this.theme().onPrimary, 0x22) : this.theme().surface)
                  }
                }
              }
              .height(30)
              .padding({ left: 11, right: 11 })
              .borderRadius(999)
              .backgroundColor(profile.id === this.config.activeProfileId ? this.theme().primary : this.theme().well)
              .border({
                width: 0.7,
                color: profile.id === this.config.activeProfileId ? this.theme().primary : this.theme().border
              })
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
              .onClick(() => this.selectProfile(profile.id))
            }, (profile: ExpressKeyProfile) => `${profile.id}_${profile.name}_${profile.id === this.config.activeProfileId ? 1 : 0}_${this.themeKey()}`)
          }
        }
        .scrollable(ScrollDirection.Horizontal)
        .scrollBar(BarState.Off)
        .layoutWeight(1)

        Row({ space: 6 }) {
          // Prominent "+ 新增场景" button
          Button({ type: ButtonType.Normal }) {
            Row({ space: 5 }) {
              this.plusIcon(this.config.profiles.length < MAX_EXPRESS_KEY_PROFILES
                ? (this.creatingProfile ? this.theme().onPrimary : this.theme().primaryDeep)
                : this.theme().text3)
              Text('新增场景')
                .fontSize(11.5)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.config.profiles.length < MAX_EXPRESS_KEY_PROFILES
                  ? (this.creatingProfile ? this.theme().onPrimary : this.theme().primaryDeep)
                  : this.theme().text3)
                .maxLines(1)
              Text(`${this.config.profiles.length}/${MAX_EXPRESS_KEY_PROFILES}`)
                .fontSize(10)
                .fontFeature('"tnum" 1')
                .fontColor(this.config.profiles.length < MAX_EXPRESS_KEY_PROFILES
                  ? (this.creatingProfile ? this.theme().onPrimary : this.theme().primaryDeep)
                  : this.theme().text3)
                .opacity(0.85)
            }
          }
          .height(30)
          .padding({ left: 10, right: 10 })
          .borderRadius(9)
          .backgroundColor(
            this.config.profiles.length < MAX_EXPRESS_KEY_PROFILES
              ? (this.creatingProfile ? this.theme().primary : this.theme().primarySoft)
              : this.theme().well
          )
          .border({
            width: 0.7,
            color: this.config.profiles.length < MAX_EXPRESS_KEY_PROFILES
              ? (this.creatingProfile ? this.theme().primary : hexWithAlpha(this.theme().primary, 0x66))
              : this.theme().border
          })
          .enabled(this.config.profiles.length < MAX_EXPRESS_KEY_PROFILES)
          .opacity(this.config.profiles.length < MAX_EXPRESS_KEY_PROFILES ? 1 : 0.6)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => {
            this.renamingProfile = false;
            this.confirmDeleteProfile = false;
            this.confirmResetMenu = false;
            this.creatingProfile = !this.creatingProfile;
          })

          // Rename button — available for ALL profiles (built-in & custom)
          Button({ type: ButtonType.Normal }) {
            Row({ space: 4 }) {
              StudioGlyph({ name: 'edit', glyphSize: 12.5, color: this.renamingProfile ? this.theme().primaryDeep : this.theme().text2 })
              Text('重命名')
                .fontSize(11.5)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.renamingProfile ? this.theme().primaryDeep : this.theme().text2)
                .maxLines(1)
            }
          }
          .height(30)
          .padding({ left: 10, right: 10 })
          .borderRadius(9)
          .backgroundColor(this.renamingProfile ? this.theme().primarySoft : this.theme().well)
          .border({ width: 0.7, color: this.renamingProfile ? hexWithAlpha(this.theme().primary, 0x66) : this.theme().border })
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => this.toggleRenameBar())

          if (!this.activeProfile().isBuiltIn && this.config.profiles.length > 1) {
            Button({ type: ButtonType.Normal }) {
              StudioGlyph({ name: 'trash', glyphSize: 13.5, color: this.theme().danger })
            }
            .width(30)
            .height(30)
            .borderRadius(9)
            .backgroundColor(this.confirmDeleteProfile ? this.theme().dangerSoft : this.theme().well)
            .border({ width: 0.7, color: this.confirmDeleteProfile ? hexWithAlpha(this.theme().danger, 0x66) : this.theme().border })
            .accessibilityText('删除自定义方案')
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
            .onClick(() => {
              this.creatingProfile = false;
              this.renamingProfile = false;
              this.confirmResetMenu = false;
              this.confirmDeleteProfile = !this.confirmDeleteProfile;
            })
          }

          Button({ type: ButtonType.Normal }) {
            Row({ space: 4 }) {
              StudioGlyph({ name: 'refresh', glyphSize: 12.5, color: this.confirmResetMenu ? this.theme().unpaired : this.theme().text2 })
              Text('恢复默认')
                .fontSize(11.5)
                .fontColor(this.confirmResetMenu ? this.theme().unpaired : this.theme().text2)
                .maxLines(1)
            }
          }
          .height(30)
          .padding({ left: 10, right: 10 })
          .borderRadius(9)
          .backgroundColor(this.confirmResetMenu ? this.theme().unpairedSoft : this.theme().well)
          .border({ width: 0.7, color: this.confirmResetMenu ? hexWithAlpha(this.theme().unpaired, 0x66) : this.theme().border })
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => {
            this.creatingProfile = false;
            this.renamingProfile = false;
            this.confirmDeleteProfile = false;
            this.confirmResetMenu = !this.confirmResetMenu;
          })
        }
        .flexShrink(0)
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)

      if (this.creatingProfile) {
        Row({ space: 8 }) {
          Text(`新增场景 (${this.config.profiles.length}/${MAX_EXPRESS_KEY_PROFILES})`)
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontFeature('"tnum" 1')
            .fontColor(this.theme().primaryDeep)
            .layoutWeight(1)
            .maxLines(1)

          Button({ type: ButtonType.Normal }) {
            Row({ space: 5 }) {
              this.plusIcon(this.theme().onPrimary)
              Text('空白场景')
                .fontSize(11.5)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.theme().onPrimary)
            }
          }
          .height(30)
          .padding({ left: 12, right: 12 })
          .backgroundColor(this.theme().primary)
          .border({ width: 0.7, color: this.theme().primary })
          .borderRadius(8)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => this.createBlankProfile())

          Button({ type: ButtonType.Normal }) {
            Row({ space: 5 }) {
              StudioGlyph({ name: 'copy', glyphSize: 12.5, color: this.theme().text })
              Text(`基于「${this.activeProfile().name}」复制`)
                .fontSize(11.5)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.theme().text)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
                .constraintSize({ maxWidth: 190 })
            }
          }
          .height(30)
          .padding({ left: 11, right: 11 })
          .backgroundColor(this.theme().cardSolid)
          .border({ width: 0.7, color: this.theme().border })
          .borderRadius(8)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => this.duplicateCurrentProfile())

          Button('取消', { type: ButtonType.Normal })
            .height(30)
            .padding({ left: 10, right: 10 })
            .fontSize(11.5)
            .fontColor(this.theme().text2)
            .backgroundColor(this.theme().well)
            .border({ width: 0.7, color: this.theme().border })
            .borderRadius(8)
            .onClick(() => {
              this.creatingProfile = false;
            })
        }
        .width('100%')
        .padding({ left: 11, right: 10, top: 8, bottom: 8 })
        .backgroundColor(this.theme().primarySoft)
        .borderRadius(11)
        .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x55) })
        .transition(panelExpandTransition(this.effectiveReduceMotion(), -6, 0.26, false))
      } else if (this.renamingProfile) {
        Row({ space: 8 }) {
          Text('场景名称')
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text2)
            .flexShrink(0)
          TextInput({
            text: this.profileNameDraft,
            placeholder: `输入名称，如 Blender、CSP（留空用「${this.renamePlaceholderName}」）`
          })
            .id(PROFILE_RENAME_INPUT_ID)
            .defaultFocus(true)
            .maxLength(MAX_PROFILE_NAME_LEN)
            .enterKeyType(EnterKeyType.Done)
            .fontSize(12.5)
            .fontColor(this.theme().text)
            .placeholderColor(this.theme().text3)
            .backgroundColor(this.theme().bg)
            .border({ width: 0.7, color: this.theme().border })
            .borderRadius(8)
            .height(32)
            .layoutWeight(1)
            .onChange((val: string) => {
              this.profileNameDraft = val;
            })
            .onSubmit(() => this.saveProfileRename())
          Button('保存', { type: ButtonType.Normal })
            .height(30)
            .padding({ left: 13, right: 13 })
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().onPrimary)
            .backgroundColor(this.theme().primary)
            .borderRadius(8)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
            .onClick(() => this.saveProfileRename())
          Button('取消', { type: ButtonType.Normal })
            .height(30)
            .padding({ left: 10, right: 10 })
            .fontSize(12)
            .fontColor(this.theme().text2)
            .backgroundColor(this.theme().well)
            .border({ width: 0.7, color: this.theme().border })
            .borderRadius(8)
            .onClick(() => {
              this.renamingProfile = false;
            })
        }
        .width('100%')
        .padding({ left: 11, right: 10, top: 8, bottom: 8 })
        .backgroundColor(this.theme().primarySoft)
        .borderRadius(11)
        .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x55) })
        .transition(panelExpandTransition(this.effectiveReduceMotion(), -6, 0.26, false))
      } else if (this.confirmDeleteProfile && !this.activeProfile().isBuiltIn) {
        Row({ space: 8 }) {
          Text(`确认删除自定义场景「${this.activeProfile().name}」？删除后无法撤销`)
            .fontSize(12)
            .fontColor(this.theme().danger)
            .layoutWeight(1)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
          Button('确认删除', { type: ButtonType.Normal })
            .height(28)
            .padding({ left: 12, right: 12 })
            .fontSize(11.5)
            .fontWeight(FontWeight.Medium)
            .fontColor('#FFFFFF')
            .backgroundColor(this.theme().danger)
            .borderRadius(8)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
            .onClick(() => this.deleteCurrentCustomProfile())
          Button('取消', { type: ButtonType.Normal })
            .height(28)
            .padding({ left: 10, right: 10 })
            .fontSize(11.5)
            .fontColor(this.theme().text2)
            .backgroundColor(this.theme().well)
            .border({ width: 0.7, color: this.theme().border })
            .borderRadius(8)
            .onClick(() => {
              this.confirmDeleteProfile = false;
            })
        }
        .width('100%')
        .padding({ left: 11, right: 10, top: 8, bottom: 8 })
        .backgroundColor(this.theme().dangerSoft)
        .borderRadius(11)
        .border({ width: 0.7, color: hexWithAlpha(this.theme().danger, 0x55) })
        .transition(panelExpandTransition(this.effectiveReduceMotion(), -6, 0.26, false))
      } else if (this.confirmResetMenu) {
        Row({ space: 8 }) {
          Text('重置内置方案默认名称与按键：')
            .fontSize(12)
            .fontColor(this.theme().unpaired)
            .layoutWeight(1)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
          if (this.activeProfile().isBuiltIn) {
            Button(`恢复「${this.activeProfile().name}」`, { type: ButtonType.Normal })
              .height(28)
              .padding({ left: 11, right: 11 })
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().onPrimary)
              .backgroundColor(this.theme().primary)
              .borderRadius(8)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
              .onClick(() => this.restoreCurrentProfileDefault())
          }
          Button('重置全部内置方案（保留自定义方案）', { type: ButtonType.Normal })
            .height(28)
            .padding({ left: 11, right: 11 })
            .fontSize(11.5)
            .fontColor(this.theme().unpaired)
            .backgroundColor(this.theme().unpairedSoft)
            .border({ width: 0.7, color: hexWithAlpha(this.theme().unpaired, 0x55) })
            .borderRadius(8)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
            .onClick(() => this.restoreAllBuiltInDefaults())
          Button('取消', { type: ButtonType.Normal })
            .height(28)
            .padding({ left: 10, right: 10 })
            .fontSize(11.5)
            .fontColor(this.theme().text2)
            .backgroundColor(this.theme().well)
            .border({ width: 0.7, color: this.theme().border })
            .borderRadius(8)
            .onClick(() => {
              this.confirmResetMenu = false;
            })
        }
        .width('100%')
        .padding({ left: 11, right: 10, top: 8, bottom: 8 })
        .backgroundColor(this.theme().unpairedSoft)
        .borderRadius(11)
        .border({ width: 0.7, color: hexWithAlpha(this.theme().unpaired, 0x55) })
        .transition(panelExpandTransition(this.effectiveReduceMotion(), -6, 0.26, false))
      }
    }
    .width('100%')
  }

  @Builder
  private slotListPane() {
    Column({ space: 8 }) {
      Row({ space: 6 }) {
        Text(`按键列表 (${this.activeProfile().keys.length}/${MAX_EXPRESS_KEY_SLOTS})`)
          .fontSize(12)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text2)
          .fontFeature('"tnum" 1')
          .layoutWeight(1)
        Button('+ 添加', { type: ButtonType.Normal })
          .height(26)
          .padding({ left: 10, right: 10 })
          .fontSize(11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().onPrimary)
          .backgroundColor(this.theme().primary)
          .borderRadius(7)
          .enabled(this.activeProfile().keys.length < MAX_EXPRESS_KEY_SLOTS)
          .opacity(this.activeProfile().keys.length < MAX_EXPRESS_KEY_SLOTS ? 1 : 0.45)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => this.addSlot())
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)

      Scroll() {
        Column({ space: 6 }) {
          ForEach(this.activeProfile().keys, (slot: ExpressKeySlot, index: number) => {
            Row({ space: 6 }) {
              Row({ space: 6 }) {
                Text(`${index + 1}`)
                  .fontSize(10.5)
                  .fontWeight(FontWeight.Medium)
                  .fontFeature('"tnum" 1')
                  .fontColor(index === this.selectedSlotIndex ? this.theme().onPrimary : this.theme().text3)
                  .width(19)
                  .height(19)
                  .textAlign(TextAlign.Center)
                  .borderRadius(5)
                  .backgroundColor(index === this.selectedSlotIndex ? this.theme().primary : this.theme().well)
                  .flexShrink(0)

                Column({ space: 2 }) {
                  Text(slot.label)
                    .fontSize(12.5)
                    .fontWeight(FontWeight.Medium)
                    .fontColor(this.theme().text)
                    .maxLines(1)
                    .textOverflow({ overflow: TextOverflow.Ellipsis })
                  Text(formatExpressKeyShortcut(slot, this.isMac))
                    .fontSize(10.5)
                    .fontFeature('"tnum" 1')
                    .fontColor(index === this.selectedSlotIndex ? this.theme().primaryDeep : this.theme().text3)
                    .maxLines(1)
                    .textOverflow({ overflow: TextOverflow.Ellipsis })
                }
                .alignItems(HorizontalAlign.Start)
                .layoutWeight(1)
              }
              .layoutWeight(1)
              .alignItems(VerticalAlign.Center)
              .onClick(() => this.selectSlot(index))

              Row({ space: 2 }) {
                Button({ type: ButtonType.Normal }) {
                  StudioGlyph({
                    name: 'chevron-up',
                    glyphSize: 13,
                    color: index > 0 ? this.theme().text2 : this.theme().text3
                  })
                }
                .width(24)
                .height(26)
                .borderRadius(6)
                .backgroundColor(Color.Transparent)
                .enabled(index > 0)
                .opacity(index > 0 ? 1 : 0.35)
                .accessibilityText('上移')
                .onClick(() => this.moveSlot(index, -1))

                Button({ type: ButtonType.Normal }) {
                  StudioGlyph({
                    name: 'chevron-down',
                    glyphSize: 13,
                    color: index < this.activeProfile().keys.length - 1 ? this.theme().text2 : this.theme().text3
                  })
                }
                .width(24)
                .height(26)
                .borderRadius(6)
                .backgroundColor(Color.Transparent)
                .enabled(index < this.activeProfile().keys.length - 1)
                .opacity(index < this.activeProfile().keys.length - 1 ? 1 : 0.35)
                .accessibilityText('下移')
                .onClick(() => this.moveSlot(index, 1))

                Button({ type: ButtonType.Normal }) {
                  StudioGlyph({
                    name: 'trash',
                    glyphSize: 13,
                    color: this.activeProfile().keys.length > MIN_EXPRESS_KEY_SLOTS ? this.theme().danger : this.theme().text3
                  })
                }
                .width(24)
                .height(26)
                .borderRadius(6)
                .backgroundColor(Color.Transparent)
                .enabled(this.activeProfile().keys.length > MIN_EXPRESS_KEY_SLOTS)
                .opacity(this.activeProfile().keys.length > MIN_EXPRESS_KEY_SLOTS ? 1 : 0.35)
                .accessibilityText('删除按键')
                .onClick(() => this.deleteSlot(index))
              }
              .flexShrink(0)
            }
            .width('100%')
            .padding({ left: 8, right: 6, top: 8, bottom: 8 })
            .borderRadius(10)
            .backgroundColor(index === this.selectedSlotIndex ? this.theme().primarySoft : this.theme().card)
            .border({
              width: index === this.selectedSlotIndex ? 0.9 : 0.7,
              color: index === this.selectedSlotIndex ? hexWithAlpha(this.theme().primary, 0x66) : this.theme().border
            })
          }, (slot: ExpressKeySlot, index: number) => `${this.config.activeProfileId}_${index}_${slot.id}_${slot.label}_${slot.actionType}_${slot.usePrimaryMod ? 1 : 0}_${slot.modMask}_${slot.hidUsage}_${slot.repeatOnHold ? 1 : 0}_${slot.winOverride !== undefined ? 1 : 0}_${this.themeKey()}`)
        }
        .width('100%')
      }
      .layoutWeight(1)
      .align(Alignment.Top)
      .edgeEffect(EdgeEffect.Spring)
      .scrollBar(BarState.Auto)
    }
    .width(248)
    .height('100%')
    .padding(10)
    .borderRadius(14)
    .backgroundColor(this.theme().well)
    .border({ width: 0.7, color: this.theme().border })
  }

  @Builder
  private slotEditorPane() {
    Column({ space: 0 }) {
      Scroll() {
        Column({ space: 14 }) {
          // 1. Live preview header + Display Label
          Row({ space: 12 }) {
            Column({ space: 2 }) {
              Text(sanitizeKeyLabel(this.labelDraft, this.activeSlot().label))
                .fontSize(12)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.theme().text)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
              Text(formatExpressKeyShortcut(this.activeSlot(), this.isMac))
                .fontSize(9.5)
                .fontFeature('"tnum" 1')
                .fontColor(this.theme().primaryDeep)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
            }
            .width(80)
            .height(52)
            .padding({ left: 4, right: 4 })
            .justifyContent(FlexAlign.Center)
            .alignItems(HorizontalAlign.Center)
            .borderRadius(10)
            .backgroundColor(this.theme().primarySoft)
            .border({ width: 0.8, color: hexWithAlpha(this.theme().primary, 0x66) })
            .flexShrink(0)

            Column({ space: 6 }) {
              Row({ space: 6 }) {
                Text('显示名称（1–6 字）')
                  .fontSize(12)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.theme().text)
                Blank()
                Text(`预览：${formatExpressKeyShortcut(this.activeSlot(), this.isMac)}`)
                  .fontSize(11.5)
                  .fontWeight(FontWeight.Medium)
                  .fontFeature('"tnum" 1')
                  .fontColor(this.theme().primaryDeep)
                  .maxLines(1)
                  .textOverflow({ overflow: TextOverflow.Ellipsis })
              }
              .width('100%')

              TextInput({ text: this.labelDraft, placeholder: '例如：撤销、抓手、扩笔' })
                .maxLength(MAX_EXPRESS_KEY_LABEL_LEN)
                .enterKeyType(EnterKeyType.Done)
                .fontSize(13)
                .fontColor(this.theme().text)
                .placeholderColor(this.theme().text3)
                .backgroundColor(this.theme().card)
                .border({ width: 0.7, color: this.theme().border })
                .borderRadius(9)
                .height(34)
                .width('100%')
                .onChange((val: string) => {
                  this.labelDraft = val;
                  this.labelDirty = true;
                  this.scheduleLabelCommit();
                })
                .onEditChange((isEditing: boolean) => {
                  if (!isEditing) {
                    this.flushLabelDraft();
                  }
                })
                .onSubmit(() => {
                  this.flushLabelDraft();
                })
            }
            .layoutWeight(1)
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)

          // 2. Action Type Segmented Control
          Column({ space: 6 }) {
            Text('触发动作')
              .fontSize(12)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().text)

            Row({ space: 4 }) {
              ForEach(ACTION_TYPE_OPTIONS, (opt: ActionTypeOption) => {
                Button({ type: ButtonType.Normal }) {
                  Text(opt.label)
                    .fontSize(12)
                    .fontWeight(this.activeSlot().actionType === opt.type ? FontWeight.Medium : FontWeight.Normal)
                    .fontColor(this.activeSlot().actionType === opt.type ? this.theme().onPrimary : this.theme().text2)
                    .maxLines(1)
                }
                .height(30)
                .layoutWeight(1)
                .borderRadius(8)
                .backgroundColor(this.activeSlot().actionType === opt.type ? this.theme().primary : Color.Transparent)
                .border({
                  width: this.activeSlot().actionType === opt.type ? 0.6 : 0,
                  color: this.theme().primary
                })
                .animation(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.24, 1.0))
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
                .onClick(() => this.setSlotActionType(opt.type))
              }, (opt: ActionTypeOption) => `${opt.type}_${this.themeKey()}`)
            }
            .width('100%')
            .padding(3)
            .borderRadius(11)
            .backgroundColor(this.theme().card)
            .border({ width: 0.7, color: this.theme().border })
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)

          // 3. Action-specific configuration
          if (this.activeSlot().actionType === 'key_tap') {
            Column({ space: 10 }) {
              Text('修饰键（可多选）')
                .fontSize(12)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.theme().text)

              Flex({ wrap: FlexWrap.Wrap, justifyContent: FlexAlign.Start }) {
                Row() {
                  this.modifierChip(
                    `自动主修饰 (${this.isMac ? '⌘' : 'Ctrl'})`,
                    this.activeSlot().usePrimaryMod,
                    () => this.togglePrimaryMod()
                  )
                }
                .margin({ right: 6, bottom: 6 })

                Row() {
                  this.modifierChip(
                    'Ctrl',
                    this.isModBitChecked(this.activeSlot(), HID_MOD_CTRL),
                    () => this.toggleModBit(HID_MOD_CTRL)
                  )
                }
                .margin({ right: 6, bottom: 6 })

                Row() {
                  this.modifierChip(
                    'Shift',
                    this.isModBitChecked(this.activeSlot(), HID_MOD_SHIFT),
                    () => this.toggleModBit(HID_MOD_SHIFT)
                  )
                }
                .margin({ right: 6, bottom: 6 })

                Row() {
                  this.modifierChip(
                    this.isMac ? 'Opt' : 'Alt',
                    this.isModBitChecked(this.activeSlot(), HID_MOD_ALT),
                    () => this.toggleModBit(HID_MOD_ALT)
                  )
                }
                .margin({ right: 6, bottom: 6 })

                Row() {
                  this.modifierChip(
                    this.isMac ? 'Cmd' : 'Win',
                    this.isModBitChecked(this.activeSlot(), HID_MOD_META),
                    () => this.toggleModBit(HID_MOD_META)
                  )
                }
                .margin({ right: 6, bottom: 6 })
              }
              .width('100%')

              Row({ space: 10 }) {
                Column({ space: 2 }) {
                  Text('长按连发')
                    .fontSize(12.5)
                    .fontWeight(FontWeight.Medium)
                    .fontColor(this.theme().text)
                  Text('按住约 320ms 后每 85ms 连续触发（适合缩笔 / 扩笔）')
                    .fontSize(11)
                    .fontFeature('"tnum" 1')
                    .fontColor(this.theme().text3)
                }
                .alignItems(HorizontalAlign.Start)
                .layoutWeight(1)

                Toggle({ type: ToggleType.Switch, isOn: this.activeSlot().repeatOnHold })
                  .selectedColor(this.theme().primary)
                  .onChange((isOn: boolean) => {
                    if (isOn !== this.activeSlot().repeatOnHold) {
                      this.mutateSelectedSlot((slot: ExpressKeySlot) => {
                        slot.repeatOnHold = isOn;
                      });
                    }
                  })
              }
              .width('100%')
              .padding({ left: 12, right: 12, top: 9, bottom: 9 })
              .borderRadius(10)
              .backgroundColor(this.theme().card)
              .border({ width: 0.7, color: this.theme().border })
            }
            .width('100%')
            .alignItems(HorizontalAlign.Start)
          } else if (this.activeSlot().actionType === 'key_hold') {
            Row({ space: 8 }) {
              StudioGlyph({ name: 'info', glyphSize: 15, color: this.theme().primaryDeep })
              Text('按住期间保持按键按下，松手或离开数位板页面立即自动释放；支持多键同时按住。')
                .fontSize(11.5)
                .fontColor(this.theme().text2)
                .layoutWeight(1)
            }
            .width('100%')
            .padding({ left: 12, right: 12, top: 9, bottom: 9 })
            .borderRadius(10)
            .backgroundColor(this.theme().primarySoft)
            .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x45) })
          } else if (this.activeSlot().actionType === 'eraser_toggle') {
            Row({ space: 10 }) {
              StudioGlyph({ name: 'info', glyphSize: 16, color: '#F5B238' })
              Column({ space: 3 }) {
                Text('软件橡皮擦切换')
                  .fontSize(12.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.theme().text)
                Text('轻点切换软橡皮状态。开启后，笔尖输入将携带 PEN_FLAG_ERASER 标志，适配未映射物理橡皮擦尾端的应用。')
                  .fontSize(11.5)
                  .fontColor(this.theme().text2)
                  .lineHeight(17)
              }
              .alignItems(HorizontalAlign.Start)
              .layoutWeight(1)
            }
            .width('100%')
            .padding(12)
            .borderRadius(12)
            .backgroundColor(this.theme().unpairedSoft)
            .border({ width: 0.7, color: '#45F5B238' })
          } else {
            Row({ space: 10 }) {
              StudioGlyph({ name: 'info', glyphSize: 16, color: this.theme().primaryDeep })
              Column({ space: 3 }) {
                Text('笔侧键 / 右键按住')
                  .fontSize(12.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.theme().text)
                Text('按住该快捷键时，手写笔事件将携带 PEN_FLAG_BARREL_SECONDARY 标志，松手或离页立即复位；适合替代鼠标右键调色盘或上下文菜单。')
                  .fontSize(11.5)
                  .fontColor(this.theme().text2)
                  .lineHeight(17)
              }
              .alignItems(HorizontalAlign.Start)
              .layoutWeight(1)
            }
            .width('100%')
            .padding(12)
            .borderRadius(12)
            .backgroundColor(this.theme().primarySoft)
            .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x45) })
          }

          // 4. Grouped Visual Key Picker (for key_tap & key_hold)
          if (this.activeSlot().actionType === 'key_tap' || this.activeSlot().actionType === 'key_hold') {
            Column({ space: 10 }) {
              Text(this.activeSlot().actionType === 'key_hold' ? '选择按住的按键（点选即绑定）' : '选择主键（点选即绑定）')
                .fontSize(12)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.theme().text)

              ForEach(this.pickerGroupsForSlot(this.activeSlot()), (group: ExpressKeyChoiceGroup) => {
                Column({ space: 6 }) {
                  Text(group.title)
                    .fontSize(11)
                    .fontWeight(FontWeight.Medium)
                    .fontColor(this.theme().text3)

                  Flex({ wrap: FlexWrap.Wrap, justifyContent: FlexAlign.Start }) {
                    ForEach(group.choices, (choice: ExpressKeyChoice) => {
                      Button({ type: ButtonType.Normal }) {
                        Text(this.choiceDisplayLabel(choice))
                          .fontSize(11.5)
                          .fontFeature('"tnum" 1')
                          .fontWeight(this.isKeyChoiceSelected(this.activeSlot(), choice) ? FontWeight.Medium : FontWeight.Normal)
                          .fontColor(this.isKeyChoiceSelected(this.activeSlot(), choice) ? this.theme().onPrimary : this.theme().text2)
                          .maxLines(1)
                      }
                      .height(31)
                      .constraintSize({ minWidth: 40 })
                      .padding({ left: 10, right: 10 })
                      .margin({ right: 6, bottom: 6 })
                      .borderRadius(8)
                      .backgroundColor(this.isKeyChoiceSelected(this.activeSlot(), choice) ? this.theme().primary : this.theme().card)
                      .border({
                        width: 0.7,
                        color: this.isKeyChoiceSelected(this.activeSlot(), choice) ? this.theme().primary : this.theme().border
                      })
                      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
                      .onClick(() => this.selectKeyChoice(choice))
                    }, (choice: ExpressKeyChoice) => `${group.id}_${choice.usage}_${choice.usePrimaryMod ? 'p' : 'u'}_${this.themeKey()}`)
                  }
                  .width('100%')
                }
                .width('100%')
                .alignItems(HorizontalAlign.Start)
              }, (group: ExpressKeyChoiceGroup) => `${group.id}_${this.themeKey()}`)
            }
            .width('100%')
            .alignItems(HorizontalAlign.Start)
          }
        }
        .width('100%')
        .padding({ right: 6, bottom: 8 })
      }
      .layoutWeight(1)
      .align(Alignment.TopStart)
      .edgeEffect(EdgeEffect.Spring)
      .scrollBar(BarState.Auto)
    }
    .layoutWeight(1)
    .height('100%')
    .padding(14)
    .borderRadius(14)
    .backgroundColor(this.theme().well)
    .border({ width: 0.7, color: this.theme().border })
  }

  build() {
    Stack({ alignContent: Alignment.Center }) {
      // Dimming Scrim
      Row()
        .width('100%')
        .height('100%')
        .backgroundColor(this.theme().isDark ? '#990A0A09' : '#661B1C22')
        .hitTestBehavior(HitTestMode.Block)
        .transition(backdropScrimTransition(this.effectiveReduceMotion()))
        .onHover(() => {})
        .onClick(() => this.closeModal())

      // Centered Oink Translucent Modal Card
      Column({ space: 12 }) {
        // Header
        Row({ space: 10 }) {
          Text('自定义 ExpressKeys')
            .fontSize(15.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text)

          Text(this.isMac ? '当前主机：macOS (⌘)' : '当前主机：Windows (Ctrl)')
            .fontSize(11)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().primaryDeep)
            .padding({ left: 9, right: 9, top: 3, bottom: 3 })
            .borderRadius(999)
            .backgroundColor(this.theme().primarySoft)
            .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x45) })

          Blank()

          Button('完成', { type: ButtonType.Normal })
            .height(30)
            .padding({ left: 16, right: 16 })
            .fontSize(12.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().onPrimary)
            .backgroundColor(this.theme().primary)
            .border({ width: 0.7, color: this.theme().primary })
            .borderRadius(999)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
            .onClick(() => this.closeModal())
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        // Profile Switcher & Manager Bar
        this.profileBar()

        // Split Body: Slot List (Left) + Key Editor (Right)
        Row({ space: 12 }) {
          this.slotListPane()
          this.slotEditorPane()
        }
        .width('100%')
        .layoutWeight(1)
      }
      .width('92%')
      .height('90%')
      .constraintSize({ maxWidth: 880, maxHeight: 600 })
      .padding(16)
      .borderRadius(18)
      .backgroundColor(hexWithAlpha(this.theme().surface, 0xF2))
      .backgroundBlurStyle(BlurStyle.BACKGROUND_REGULAR, {
        colorMode: this.theme().isDark ? ThemeColorMode.DARK : ThemeColorMode.LIGHT,
        adaptiveColor: AdaptiveColor.DEFAULT,
        scale: 0.9
      })
      .border({ width: 0.8, color: this.theme().border })
      .shadow({ radius: 32, color: '#77000000', offsetX: 0, offsetY: 14 })
      .transition(modalScaleTransition(this.effectiveReduceMotion()))
      .onHover(() => {})
      .onClick(() => {
        // Absorb clicks inside modal card so scrim doesn't close it
      })
    }
    .width('100%')
    .height('100%')
  }
}
