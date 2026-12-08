import {
  HID_MOD_ALT,
  HID_MOD_CTRL,
  HID_MOD_META,
  HID_MOD_SHIFT
} from '../deskmate/KeyboardLayout';
import {
  REDUCE_MOTION_STORAGE_KEY,
  uiSpringAnimateParam
} from '../deskmate/Motion';
import {
  cloneExpressKeysConfig,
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
  restoreSingleBuiltInProfile,
  sanitizeKeyLabel,
  sanitizeProfileName
} from '../deskmate/TabletExpressKeys';
import { StudioGlyph } from './StudioGlyph';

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

@Component
export struct ExpressKeysEditorModal {
  @Prop config: ExpressKeysConfig = createDefaultExpressKeysConfig();
  @Prop isMac: boolean = true;
  @Prop initialSlotIndex: number = 0;
  @StorageProp(REDUCE_MOTION_STORAGE_KEY) private reduceMotion: boolean = false;

  onChangeConfig: (next: ExpressKeysConfig) => void = () => {};
  onClose: () => void = () => {};

  @State private selectedSlotIndex: number = 0;
  @State private labelDraft: string = '';
  @State private renamingProfile: boolean = false;
  @State private profileNameDraft: string = '';
  @State private confirmDeleteProfile: boolean = false;
  @State private confirmResetMenu: boolean = false;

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
  }

  private activeProfile(): ExpressKeyProfile {
    return getActiveProfile(this.config);
  }

  private activeSlot(): ExpressKeySlot {
    const profile: ExpressKeyProfile = this.activeProfile();
    const idx: number = Math.min(Math.max(0, this.selectedSlotIndex), profile.keys.length - 1);
    return profile.keys[idx];
  }

  private commitConfig(next: ExpressKeysConfig, nextSlotIndex?: number): void {
    const profile: ExpressKeyProfile = getActiveProfile(next);
    const idx: number = nextSlotIndex !== undefined
      ? Math.min(Math.max(0, nextSlotIndex), profile.keys.length - 1)
      : Math.min(Math.max(0, this.selectedSlotIndex), profile.keys.length - 1);
    this.selectedSlotIndex = idx;
    if (profile.keys.length > 0) {
      this.labelDraft = profile.keys[idx].label;
    }
    this.profileNameDraft = profile.name;
    this.onChangeConfig(next);
  }

  private selectProfile(profileId: string): void {
    if (profileId === this.config.activeProfileId) {
      return;
    }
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
    this.selectedSlotIndex = index;
    this.labelDraft = profile.keys[index].label;
  }

  private mutateSelectedSlot(mutator: (slot: ExpressKeySlot) => void): void {
    const next: ExpressKeysConfig = cloneExpressKeysConfig(this.config);
    const pIdx: number = findProfileIndexById(next, next.activeProfileId);
    if (pIdx < 0) {
      return;
    }
    const keys: Array<ExpressKeySlot> = next.profiles[pIdx].keys;
    const sIdx: number = Math.min(Math.max(0, this.selectedSlotIndex), keys.length - 1);
    mutator(keys[sIdx]);
    this.onChangeConfig(next);
  }

  private addSlot(): void {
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
    const profile: ExpressKeyProfile = this.activeProfile();
    if (profile.keys.length <= MIN_EXPRESS_KEY_SLOTS || index < 0 || index >= profile.keys.length) {
      return;
    }
    const next: ExpressKeysConfig = cloneExpressKeysConfig(this.config);
    const pIdx: number = findProfileIndexById(next, next.activeProfileId);
    if (pIdx < 0) {
      return;
    }
    next.profiles[pIdx].keys.splice(index, 1);
    const nextIdx: number = Math.min(index, next.profiles[pIdx].keys.length - 1);
    this.commitConfig(next, nextIdx);
  }

  private moveSlot(index: number, delta: number): void {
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

  private duplicateCurrentProfile(): void {
    if (this.config.profiles.length >= MAX_EXPRESS_KEY_PROFILES) {
      return;
    }
    this.renamingProfile = false;
    this.confirmDeleteProfile = false;
    this.confirmResetMenu = false;
    const next: ExpressKeysConfig = duplicateProfileInConfig(this.config, this.activeProfile().id);
    this.commitConfig(next, 0);
  }

  private saveProfileRename(): void {
    const active: ExpressKeyProfile = this.activeProfile();
    if (active.isBuiltIn) {
      this.renamingProfile = false;
      return;
    }
    const next: ExpressKeysConfig = cloneExpressKeysConfig(this.config);
    const pIdx: number = findProfileIndexById(next, next.activeProfileId);
    if (pIdx >= 0) {
      next.profiles[pIdx].name = sanitizeProfileName(this.profileNameDraft, active.name);
      this.profileNameDraft = next.profiles[pIdx].name;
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
    const active: ExpressKeyProfile = this.activeProfile();
    if (!active.isBuiltIn) {
      return;
    }
    const next: ExpressKeysConfig = restoreSingleBuiltInProfile(this.config, active.id);
    this.confirmResetMenu = false;
    this.commitConfig(next, 0);
  }

  private restoreAllDefault(): void {
    const next: ExpressKeysConfig = createDefaultExpressKeysConfig();
    this.confirmResetMenu = false;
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
  private modifierChip(label: string, active: boolean, onTap: () => void) {
    Button({ type: ButtonType.Normal }) {
      Text(label)
        .fontSize(12)
        .fontWeight(FontWeight.Medium)
        .fontColor(active ? '#FFFFFF' : '#B8C0CF')
        .maxLines(1)
    }
    .height(30)
    .padding({ left: 11, right: 11 })
    .borderRadius(999)
    .backgroundColor(active ? '#2E7BFF' : '#1E222C')
    .border({ width: 0.8, color: active ? '#5C92FF' : '#2E3442' })
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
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
                    .fontColor(profile.id === this.config.activeProfileId ? '#FFFFFF' : '#B4BCCB')
                    .maxLines(1)
                    .textOverflow({ overflow: TextOverflow.Ellipsis })
                    .constraintSize({ maxWidth: 132 })
                  if (!profile.isBuiltIn) {
                    Text('自定义')
                      .fontSize(9.5)
                      .fontColor(profile.id === this.config.activeProfileId ? '#DCE8FF' : '#7C8596')
                      .padding({ left: 5, right: 5, top: 1, bottom: 1 })
                      .borderRadius(4)
                      .backgroundColor(profile.id === this.config.activeProfileId ? '#28FFFFFF' : '#252A36')
                  }
                }
              }
              .height(30)
              .padding({ left: 11, right: 11 })
              .borderRadius(999)
              .backgroundColor(profile.id === this.config.activeProfileId ? '#2E7BFF' : '#1D212B')
              .border({
                width: 0.8,
                color: profile.id === this.config.activeProfileId ? '#5C92FF' : '#2D3340'
              })
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
              .onClick(() => this.selectProfile(profile.id))
            }, (profile: ExpressKeyProfile) => `${profile.id}_${profile.name}_${profile.id === this.config.activeProfileId ? 1 : 0}`)
          }
        }
        .scrollable(ScrollDirection.Horizontal)
        .scrollBar(BarState.Off)
        .layoutWeight(1)

        Row({ space: 6 }) {
          Button({ type: ButtonType.Normal }) {
            Row({ space: 4 }) {
              StudioGlyph({ name: 'copy', glyphSize: 13, color: '#D6DBE5' })
              Text('复制新建')
                .fontSize(11.5)
                .fontColor('#D6DBE5')
                .maxLines(1)
            }
          }
          .height(30)
          .padding({ left: 10, right: 10 })
          .borderRadius(8)
          .backgroundColor('#1E222C')
          .border({ width: 0.8, color: '#2E3442' })
          .enabled(this.config.profiles.length < MAX_EXPRESS_KEY_PROFILES)
          .opacity(this.config.profiles.length < MAX_EXPRESS_KEY_PROFILES ? 1 : 0.45)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
          .onClick(() => this.duplicateCurrentProfile())

          if (!this.activeProfile().isBuiltIn) {
            Button({ type: ButtonType.Normal }) {
              Row({ space: 4 }) {
                StudioGlyph({ name: 'edit', glyphSize: 13, color: '#D6DBE5' })
                Text('重命名')
                  .fontSize(11.5)
                  .fontColor('#D6DBE5')
                  .maxLines(1)
              }
            }
            .height(30)
            .padding({ left: 10, right: 10 })
            .borderRadius(8)
            .backgroundColor(this.renamingProfile ? '#1D2B45' : '#1E222C')
            .border({ width: 0.8, color: this.renamingProfile ? '#3D82FF' : '#2E3442' })
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => {
              this.confirmDeleteProfile = false;
              this.confirmResetMenu = false;
              this.profileNameDraft = this.activeProfile().name;
              this.renamingProfile = !this.renamingProfile;
            })

            if (this.config.profiles.length > 1) {
              Button({ type: ButtonType.Normal }) {
                StudioGlyph({ name: 'trash', glyphSize: 14, color: '#F8717D' })
              }
              .width(30)
              .height(30)
              .borderRadius(8)
              .backgroundColor(this.confirmDeleteProfile ? '#30191D' : '#1E222C')
              .border({ width: 0.8, color: this.confirmDeleteProfile ? '#5C2830' : '#2E3442' })
              .accessibilityText('删除自定义方案')
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
              .onClick(() => {
                this.renamingProfile = false;
                this.confirmResetMenu = false;
                this.confirmDeleteProfile = !this.confirmDeleteProfile;
              })
            }
          }

          Button({ type: ButtonType.Normal }) {
            Row({ space: 4 }) {
              StudioGlyph({ name: 'refresh', glyphSize: 13, color: '#D6DBE5' })
              Text('恢复默认')
                .fontSize(11.5)
                .fontColor('#D6DBE5')
                .maxLines(1)
            }
          }
          .height(30)
          .padding({ left: 10, right: 10 })
          .borderRadius(8)
          .backgroundColor(this.confirmResetMenu ? '#2D2415' : '#1E222C')
          .border({ width: 0.8, color: this.confirmResetMenu ? '#54411F' : '#2E3442' })
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
          .onClick(() => {
            this.renamingProfile = false;
            this.confirmDeleteProfile = false;
            this.confirmResetMenu = !this.confirmResetMenu;
          })
        }
        .flexShrink(0)
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)

      if (this.renamingProfile && !this.activeProfile().isBuiltIn) {
        Row({ space: 8 }) {
          Text('方案名称')
            .fontSize(12)
            .fontColor('#A3A6B1')
            .flexShrink(0)
          TextInput({ text: this.profileNameDraft, placeholder: '输入方案名称' })
            .maxLength(MAX_PROFILE_NAME_LEN)
            .fontSize(12.5)
            .fontColor('#F4F4F6')
            .placeholderColor('#727580')
            .backgroundColor('#12141A')
            .border({ width: 0.8, color: '#2E3442' })
            .borderRadius(8)
            .height(32)
            .layoutWeight(1)
            .onChange((val: string) => {
              this.profileNameDraft = val;
            })
            .onSubmit(() => this.saveProfileRename())
          Button('保存', { type: ButtonType.Normal })
            .height(30)
            .padding({ left: 12, right: 12 })
            .fontSize(12)
            .fontColor('#FFFFFF')
            .backgroundColor('#2E7BFF')
            .borderRadius(8)
            .onClick(() => this.saveProfileRename())
          Button('取消', { type: ButtonType.Normal })
            .height(30)
            .padding({ left: 10, right: 10 })
            .fontSize(12)
            .fontColor('#B4BCCB')
            .backgroundColor('#1E222C')
            .borderRadius(8)
            .onClick(() => {
              this.renamingProfile = false;
            })
        }
        .width('100%')
        .padding({ left: 10, right: 10, top: 7, bottom: 7 })
        .backgroundColor('#191D26')
        .borderRadius(10)
        .border({ width: 0.8, color: '#2D4775' })
      } else if (this.confirmDeleteProfile && !this.activeProfile().isBuiltIn) {
        Row({ space: 8 }) {
          Text(`确认删除自定义方案「${this.activeProfile().name}」？`)
            .fontSize(12)
            .fontColor('#F8717D')
            .layoutWeight(1)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
          Button('确认删除', { type: ButtonType.Normal })
            .height(28)
            .padding({ left: 12, right: 12 })
            .fontSize(11.5)
            .fontColor('#FFFFFF')
            .backgroundColor('#D93B4B')
            .borderRadius(8)
            .onClick(() => this.deleteCurrentCustomProfile())
          Button('取消', { type: ButtonType.Normal })
            .height(28)
            .padding({ left: 10, right: 10 })
            .fontSize(11.5)
            .fontColor('#B4BCCB')
            .backgroundColor('#1E222C')
            .borderRadius(8)
            .onClick(() => {
              this.confirmDeleteProfile = false;
            })
        }
        .width('100%')
        .padding({ left: 10, right: 10, top: 7, bottom: 7 })
        .backgroundColor('#30191D')
        .borderRadius(10)
        .border({ width: 0.8, color: '#5C2830' })
      } else if (this.confirmResetMenu) {
        Row({ space: 8 }) {
          Text('选择恢复默认范围：')
            .fontSize(12)
            .fontColor('#F5B238')
            .layoutWeight(1)
            .maxLines(1)
          if (this.activeProfile().isBuiltIn) {
            Button(`恢复「${this.activeProfile().name}」`, { type: ButtonType.Normal })
              .height(28)
              .padding({ left: 11, right: 11 })
              .fontSize(11.5)
              .fontColor('#FFFFFF')
              .backgroundColor('#2E7BFF')
              .borderRadius(8)
              .onClick(() => this.restoreCurrentProfileDefault())
          }
          Button('全部恢复默认', { type: ButtonType.Normal })
            .height(28)
            .padding({ left: 11, right: 11 })
            .fontSize(11.5)
            .fontColor('#F5B238')
            .backgroundColor('#2D2415')
            .border({ width: 0.8, color: '#54411F' })
            .borderRadius(8)
            .onClick(() => this.restoreAllDefault())
          Button('取消', { type: ButtonType.Normal })
            .height(28)
            .padding({ left: 10, right: 10 })
            .fontSize(11.5)
            .fontColor('#B4BCCB')
            .backgroundColor('#1E222C')
            .borderRadius(8)
            .onClick(() => {
              this.confirmResetMenu = false;
            })
        }
        .width('100%')
        .padding({ left: 10, right: 10, top: 7, bottom: 7 })
        .backgroundColor('#231E15')
        .borderRadius(10)
        .border({ width: 0.8, color: '#54411F' })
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
          .fontColor('#A3A6B1')
          .fontFeature('"tnum" 1')
          .layoutWeight(1)
        Button('+ 添加', { type: ButtonType.Normal })
          .height(26)
          .padding({ left: 10, right: 10 })
          .fontSize(11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor('#FFFFFF')
          .backgroundColor('#2E7BFF')
          .borderRadius(7)
          .enabled(this.activeProfile().keys.length < MAX_EXPRESS_KEY_SLOTS)
          .opacity(this.activeProfile().keys.length < MAX_EXPRESS_KEY_SLOTS ? 1 : 0.45)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
          .onClick(() => this.addSlot())
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)

      Scroll() {
        Column({ space: 6 }) {
          ForEach(this.activeProfile().keys, (slot: ExpressKeySlot, index: number) => {
            Row({ space: 6 }) {
              Text(`${index + 1}`)
                .fontSize(10.5)
                .fontWeight(FontWeight.Medium)
                .fontFeature('"tnum" 1')
                .fontColor(index === this.selectedSlotIndex ? '#FFFFFF' : '#7E8696')
                .width(18)
                .height(18)
                .textAlign(TextAlign.Center)
                .borderRadius(5)
                .backgroundColor(index === this.selectedSlotIndex ? '#2E7BFF' : '#252935')
                .flexShrink(0)

              Column({ space: 2 }) {
                Text(slot.label)
                  .fontSize(12.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(index === this.selectedSlotIndex ? '#FFFFFF' : '#E2E6EE')
                  .maxLines(1)
                  .textOverflow({ overflow: TextOverflow.Ellipsis })
                Text(formatExpressKeyShortcut(slot, this.isMac))
                  .fontSize(10.5)
                  .fontColor(index === this.selectedSlotIndex ? '#B6D0FF' : '#858D9D')
                  .maxLines(1)
                  .textOverflow({ overflow: TextOverflow.Ellipsis })
              }
              .alignItems(HorizontalAlign.Start)
              .layoutWeight(1)

              Row({ space: 2 }) {
                Button({ type: ButtonType.Normal }) {
                  StudioGlyph({
                    name: 'chevron-up',
                    glyphSize: 13,
                    color: index > 0 ? '#B4BCCB' : '#434957'
                  })
                }
                .width(24)
                .height(26)
                .borderRadius(6)
                .backgroundColor(Color.Transparent)
                .enabled(index > 0)
                .accessibilityText('上移')
                .onClick(() => this.moveSlot(index, -1))

                Button({ type: ButtonType.Normal }) {
                  StudioGlyph({
                    name: 'chevron-down',
                    glyphSize: 13,
                    color: index < this.activeProfile().keys.length - 1 ? '#B4BCCB' : '#434957'
                  })
                }
                .width(24)
                .height(26)
                .borderRadius(6)
                .backgroundColor(Color.Transparent)
                .enabled(index < this.activeProfile().keys.length - 1)
                .accessibilityText('下移')
                .onClick(() => this.moveSlot(index, 1))

                Button({ type: ButtonType.Normal }) {
                  StudioGlyph({
                    name: 'trash',
                    glyphSize: 13,
                    color: this.activeProfile().keys.length > MIN_EXPRESS_KEY_SLOTS ? '#E47480' : '#434957'
                  })
                }
                .width(24)
                .height(26)
                .borderRadius(6)
                .backgroundColor(Color.Transparent)
                .enabled(this.activeProfile().keys.length > MIN_EXPRESS_KEY_SLOTS)
                .accessibilityText('删除按键')
                .onClick(() => this.deleteSlot(index))
              }
              .flexShrink(0)
            }
            .width('100%')
            .padding({ left: 8, right: 6, top: 8, bottom: 8 })
            .borderRadius(10)
            .backgroundColor(index === this.selectedSlotIndex ? '#1C273D' : '#1A1D26')
            .border({
              width: 0.8,
              color: index === this.selectedSlotIndex ? '#3D82FF' : '#282D3A'
            })
            .onClick(() => this.selectSlot(index))
          }, (slot: ExpressKeySlot, index: number) => `${this.config.activeProfileId}_${index}_${slot.id}_${slot.label}_${slot.actionType}_${slot.usePrimaryMod ? 1 : 0}_${slot.modMask}_${slot.hidUsage}_${slot.repeatOnHold ? 1 : 0}_${slot.winOverride !== undefined ? 1 : 0}`)
        }
        .width('100%')
      }
      .layoutWeight(1)
      .align(Alignment.Top)
      .edgeEffect(EdgeEffect.Spring)
      .scrollBar(BarState.Auto)
    }
    .width(246)
    .height('100%')
    .padding(10)
    .borderRadius(14)
    .backgroundColor('#13161D')
    .border({ width: 0.8, color: '#242936' })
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
                .fontColor('#FFFFFF')
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
              Text(formatExpressKeyShortcut(this.activeSlot(), this.isMac))
                .fontSize(9.5)
                .fontColor('#A8C4FF')
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
            }
            .width(78)
            .height(52)
            .padding({ left: 4, right: 4 })
            .justifyContent(FlexAlign.Center)
            .alignItems(HorizontalAlign.Center)
            .borderRadius(10)
            .backgroundColor('#1A202D')
            .border({ width: 0.8, color: '#3D82FF' })
            .flexShrink(0)

            Column({ space: 6 }) {
              Row({ space: 6 }) {
                Text('显示名称（1–6 字）')
                  .fontSize(12)
                  .fontWeight(FontWeight.Medium)
                  .fontColor('#D6DBE5')
                Blank()
                Text(`预览：${formatExpressKeyShortcut(this.activeSlot(), this.isMac)}`)
                  .fontSize(11.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor('#8AB4FF')
                  .maxLines(1)
                  .textOverflow({ overflow: TextOverflow.Ellipsis })
              }
              .width('100%')

              TextInput({ text: this.labelDraft, placeholder: '例如：撤销、抓手、扩笔' })
                .maxLength(MAX_EXPRESS_KEY_LABEL_LEN)
                .fontSize(13)
                .fontColor('#F4F4F6')
                .placeholderColor('#6E7485')
                .backgroundColor('#12141A')
                .border({ width: 0.8, color: '#2E3442' })
                .borderRadius(9)
                .height(34)
                .width('100%')
                .onChange((val: string) => {
                  this.labelDraft = val;
                  const trimmed: string = val.trim();
                  if (trimmed.length > 0) {
                    const sanitized: string = trimmed.slice(0, MAX_EXPRESS_KEY_LABEL_LEN);
                    if (sanitized !== this.activeSlot().label) {
                      this.mutateSelectedSlot((slot: ExpressKeySlot) => {
                        slot.label = sanitized;
                      });
                    }
                  }
                })
                .onEditChange((isEditing: boolean) => {
                  if (!isEditing) {
                    const normalized: string = sanitizeKeyLabel(this.labelDraft, this.activeSlot().label);
                    this.labelDraft = normalized;
                    if (normalized !== this.activeSlot().label) {
                      this.mutateSelectedSlot((slot: ExpressKeySlot) => {
                        slot.label = normalized;
                      });
                    }
                  }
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
              .fontColor('#D6DBE5')

            Row({ space: 4 }) {
              ForEach(ACTION_TYPE_OPTIONS, (opt: ActionTypeOption) => {
                Button({ type: ButtonType.Normal }) {
                  Text(opt.label)
                    .fontSize(12)
                    .fontWeight(this.activeSlot().actionType === opt.type ? FontWeight.Medium : FontWeight.Normal)
                    .fontColor(this.activeSlot().actionType === opt.type ? '#FFFFFF' : '#9AA2B2')
                    .maxLines(1)
                }
                .height(30)
                .layoutWeight(1)
                .borderRadius(8)
                .backgroundColor(this.activeSlot().actionType === opt.type ? '#2E7BFF' : Color.Transparent)
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.98 })
                .onClick(() => this.setSlotActionType(opt.type))
              }, (opt: ActionTypeOption) => opt.type)
            }
            .width('100%')
            .padding(3)
            .borderRadius(11)
            .backgroundColor('#101319')
            .border({ width: 0.8, color: '#242936' })
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)

          // 3. Action-specific configuration
          if (this.activeSlot().actionType === 'key_tap') {
            Column({ space: 10 }) {
              Text('修饰键（可多选）')
                .fontSize(12)
                .fontWeight(FontWeight.Medium)
                .fontColor('#D6DBE5')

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
                    .fontColor('#E2E6EE')
                  Text('按住约 320ms 后每 85ms 连续触发（适合缩笔 / 扩笔）')
                    .fontSize(11)
                    .fontColor('#828A9B')
                }
                .alignItems(HorizontalAlign.Start)
                .layoutWeight(1)

                Toggle({ type: ToggleType.Switch, isOn: this.activeSlot().repeatOnHold })
                  .selectedColor('#2E7BFF')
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
              .backgroundColor('#181C24')
              .border({ width: 0.8, color: '#272C39' })
            }
            .width('100%')
            .alignItems(HorizontalAlign.Start)
          } else if (this.activeSlot().actionType === 'key_hold') {
            Row({ space: 8 }) {
              StudioGlyph({ name: 'info', glyphSize: 15, color: '#60A5FA' })
              Text('按住期间保持按键按下，松手或离开数位板页面立即自动释放；支持多键同时按住。')
                .fontSize(11.5)
                .fontColor('#9EA7B8')
                .layoutWeight(1)
            }
            .width('100%')
            .padding({ left: 12, right: 12, top: 9, bottom: 9 })
            .borderRadius(10)
            .backgroundColor('#172033')
            .border({ width: 0.8, color: '#2A416B' })
          } else if (this.activeSlot().actionType === 'eraser_toggle') {
            Row({ space: 10 }) {
              StudioGlyph({ name: 'info', glyphSize: 16, color: '#F5B238' })
              Column({ space: 3 }) {
                Text('软件橡皮擦切换')
                  .fontSize(12.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor('#F4F4F6')
                Text('轻点切换软橡皮状态。开启后，笔尖输入将携带 PEN_FLAG_ERASER 标志，适配未映射物理橡皮擦尾端的应用。')
                  .fontSize(11.5)
                  .fontColor('#9EA7B8')
                  .lineHeight(17)
              }
              .alignItems(HorizontalAlign.Start)
              .layoutWeight(1)
            }
            .width('100%')
            .padding(12)
            .borderRadius(12)
            .backgroundColor('#1B1D24')
            .border({ width: 0.8, color: '#453821' })
          } else {
            Row({ space: 10 }) {
              StudioGlyph({ name: 'info', glyphSize: 16, color: '#60A5FA' })
              Column({ space: 3 }) {
                Text('笔侧键 / 右键按住')
                  .fontSize(12.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor('#F4F4F6')
                Text('按住该快捷键时，手写笔事件将携带 PEN_FLAG_BARREL_SECONDARY 标志，松手或离页立即复位；适合替代鼠标右键调色盘或上下文菜单。')
                  .fontSize(11.5)
                  .fontColor('#9EA7B8')
                  .lineHeight(17)
              }
              .alignItems(HorizontalAlign.Start)
              .layoutWeight(1)
            }
            .width('100%')
            .padding(12)
            .borderRadius(12)
            .backgroundColor('#172033')
            .border({ width: 0.8, color: '#2A416B' })
          }

          // 4. Grouped Visual Key Picker (for key_tap & key_hold)
          if (this.activeSlot().actionType === 'key_tap' || this.activeSlot().actionType === 'key_hold') {
            Column({ space: 10 }) {
              Text(this.activeSlot().actionType === 'key_hold' ? '选择按住的按键（点选即绑定）' : '选择主键（点选即绑定）')
                .fontSize(12)
                .fontWeight(FontWeight.Medium)
                .fontColor('#D6DBE5')

              ForEach(this.pickerGroupsForSlot(this.activeSlot()), (group: ExpressKeyChoiceGroup) => {
                Column({ space: 6 }) {
                  Text(group.title)
                    .fontSize(11)
                    .fontWeight(FontWeight.Medium)
                    .fontColor('#7D8596')

                  Flex({ wrap: FlexWrap.Wrap, justifyContent: FlexAlign.Start }) {
                    ForEach(group.choices, (choice: ExpressKeyChoice) => {
                      Button({ type: ButtonType.Normal }) {
                        Text(this.choiceDisplayLabel(choice))
                          .fontSize(11.5)
                          .fontWeight(this.isKeyChoiceSelected(this.activeSlot(), choice) ? FontWeight.Medium : FontWeight.Normal)
                          .fontColor(this.isKeyChoiceSelected(this.activeSlot(), choice) ? '#FFFFFF' : '#CBD1DD')
                          .maxLines(1)
                      }
                      .height(31)
                      .constraintSize({ minWidth: 40 })
                      .padding({ left: 10, right: 10 })
                      .margin({ right: 6, bottom: 6 })
                      .borderRadius(8)
                      .backgroundColor(this.isKeyChoiceSelected(this.activeSlot(), choice) ? '#2E7BFF' : '#1A1E28')
                      .border({
                        width: 0.8,
                        color: this.isKeyChoiceSelected(this.activeSlot(), choice) ? '#5C92FF' : '#2A303E'
                      })
                      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
                      .onClick(() => this.selectKeyChoice(choice))
                    }, (choice: ExpressKeyChoice) => `${group.id}_${choice.usage}_${choice.usePrimaryMod ? 'p' : 'u'}`)
                  }
                  .width('100%')
                }
                .width('100%')
                .alignItems(HorizontalAlign.Start)
              }, (group: ExpressKeyChoiceGroup) => group.id)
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
    .backgroundColor('#13161D')
    .border({ width: 0.8, color: '#242936' })
  }

  private modalTransition(): TransitionEffect {
    if (this.reduceMotion) {
      return TransitionEffect.asymmetric(
        TransitionEffect.OPACITY.animation({ duration: 160, curve: Curve.EaseOut }),
        TransitionEffect.OPACITY.animation({ duration: 120, curve: Curve.EaseOut })
      );
    }
    return TransitionEffect.asymmetric(
      TransitionEffect.OPACITY
        .combine(TransitionEffect.scale({ x: 0.96, y: 0.96, centerX: '50%', centerY: '50%' }))
        .animation(uiSpringAnimateParam(false, 0.28, 1.0)),
      TransitionEffect.OPACITY
        .combine(TransitionEffect.scale({ x: 0.96, y: 0.96, centerX: '50%', centerY: '50%' }))
        .animation({ duration: 150, curve: Curve.EaseOut })
    );
  }

  build() {
    Stack({ alignContent: Alignment.Center }) {
      // Scrim
      Row()
        .width('100%')
        .height('100%')
        .backgroundColor('#99000000')
        .onClick(() => this.onClose())

      // Centered Dark Modal Card
      Column({ space: 12 }) {
        // Header
        Row({ space: 10 }) {
          Text('自定义 ExpressKeys')
            .fontSize(15.5)
            .fontWeight(FontWeight.Medium)
            .fontColor('#F4F4F6')

          Text(this.isMac ? '当前主机：macOS (⌘)' : '当前主机：Windows (Ctrl)')
            .fontSize(11)
            .fontWeight(FontWeight.Medium)
            .fontColor('#8AB4FF')
            .padding({ left: 9, right: 9, top: 3, bottom: 3 })
            .borderRadius(999)
            .backgroundColor('#1D2B45')
            .border({ width: 0.8, color: '#2D4775' })

          Blank()

          Button('完成', { type: ButtonType.Normal })
            .height(30)
            .padding({ left: 16, right: 16 })
            .fontSize(12.5)
            .fontWeight(FontWeight.Medium)
            .fontColor('#FFFFFF')
            .backgroundColor('#2E7BFF')
            .borderRadius(999)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => this.onClose())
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
      .backgroundColor('#171A22')
      .border({ width: 0.8, color: '#2B313F' })
      .shadow({ radius: 28, color: '#66000000', offsetX: 0, offsetY: 12 })
      .transition(this.modalTransition())
      .onClick(() => {
        // Absorb clicks inside modal card so scrim doesn't close it
      })
    }
    .width('100%')
    .height('100%')
  }
}
