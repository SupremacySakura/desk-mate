import { StudioGlyph } from './StudioGlyph';
import {
  ACCENT_PRESET_STORAGE_KEY,
  APPEARANCE_MODE_STORAGE_KEY,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  OinkPalette,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY
} from '../deskmate/ThemeTokens';

@Component
export struct ShortcutModifierChip {
  @Prop label: string = '';
  @Prop selected: boolean = false;
  @Prop useCardBackground: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';
  onToggle: () => void = () => {};

  private theme(): OinkPalette {
    return resolveOinkPalette(this.appearanceMode, this.systemDark, this.accentPreset, this.customAccentHex);
  }

  private chipBackgroundColor(): string {
    if (this.selected) {
      return this.theme().primary;
    }
    return this.useCardBackground ? this.theme().card : this.theme().well;
  }

  build() {
    Button(this.label, { type: ButtonType.Normal })
      .height(30)
      .padding({ left: 10, right: 10 })
      .margin({ right: this.useCardBackground ? 6 : 0, bottom: this.useCardBackground ? 6 : 0 })
      .fontSize(11.5)
      .fontWeight(this.selected ? FontWeight.Medium : FontWeight.Normal)
      .fontColor(this.selected ? this.theme().onPrimary : this.theme().text2)
      .backgroundColor(this.chipBackgroundColor())
      .border({ width: 0.8, color: this.selected ? this.theme().primary : this.theme().border })
      .borderRadius(8)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
      .onClick(() => this.onToggle())
  }
}


export interface EditorTabOption {
  value: string;
  label: string;
}

@Component
export struct EditorTabBar {
  @Prop options: Array<EditorTabOption> = [];
  @Prop selectedValue: string = '';
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';
  onSelect: (value: string) => void = () => {};

  private theme(): OinkPalette {
    return resolveOinkPalette(this.appearanceMode, this.systemDark, this.accentPreset, this.customAccentHex);
  }

  build() {
    Row({ space: 4 }) {
      ForEach(this.options, (opt: EditorTabOption) => {
        Button(opt.label, { type: ButtonType.Normal })
          .height(32)
          .layoutWeight(1)
          .fontSize(12.5)
          .fontWeight(this.selectedValue === opt.value ? FontWeight.Medium : FontWeight.Normal)
          .fontColor(this.selectedValue === opt.value ? this.theme().onPrimary : this.theme().text2)
          .backgroundColor(this.selectedValue === opt.value ? this.theme().primary : Color.Transparent)
          .borderRadius(8)
          .onClick(() => this.onSelect(opt.value))
      }, (opt: EditorTabOption) => `etab_${opt.value}_${opt.label}_${this.selectedValue === opt.value ? 1 : 0}`)
    }
    .width('100%')
    .padding(3)
    .backgroundColor(this.theme().well)
    .border({ width: 0.7, color: this.theme().divider })
    .borderRadius(10)
  }
}

@Component
export struct EditorCloseButton {
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';
  onClose: () => void = () => {};

  private theme(): OinkPalette {
    return resolveOinkPalette(this.appearanceMode, this.systemDark, this.accentPreset, this.customAccentHex);
  }

  build() {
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
}

export interface ModifierChipItem {
  key: string;
  label: string;
  selected: boolean;
  bit: number;
  isPrimary?: boolean;
}

@Component
export struct ModifierChipStrip {
  @Prop items: Array<ModifierChipItem> = [];
  @Prop useCardBackground: boolean = false;
  onToggleItem: (item: ModifierChipItem) => void = () => {};

  build() {
    Flex({ wrap: FlexWrap.Wrap }) {
      ForEach(this.items, (item: ModifierChipItem) => {
        ShortcutModifierChip({
          label: item.label,
          selected: item.selected,
          useCardBackground: this.useCardBackground,
          onToggle: () => this.onToggleItem(item)
        })
      }, (item: ModifierChipItem) => `mcs_${item.key}_${item.label}_${item.selected ? 1 : 0}_${this.useCardBackground ? 1 : 0}`)
    }
    .width('100%')
  }
}
