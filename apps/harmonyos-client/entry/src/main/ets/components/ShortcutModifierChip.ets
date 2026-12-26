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
