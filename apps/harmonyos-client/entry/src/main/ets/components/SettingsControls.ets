import {
  ACCENT_PRESET_STORAGE_KEY,
  APPEARANCE_MODE_STORAGE_KEY,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  OinkPalette,
  RADIUS_PILL,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY
} from '../deskmate/ThemeTokens';

export interface PillOption {
  value: string;
  label: string;
  enabled?: boolean;
}

@Component
export struct SettingsPillSegment {
  @Prop options: Array<PillOption> = [];
  @Prop selectedValue: string = '';
  @Prop compact: boolean = false;
  @Prop dense: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  onSelect: (val: string) => void = () => {};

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

  build() {
    Row({ space: 2 }) {
      ForEach(this.options, (opt: PillOption) => {
        Button({ type: ButtonType.Normal }) {
          Text(opt.label)
            .fontSize(this.compact ? (this.dense ? 11 : 11.5) : 12)
            .fontWeight(this.selectedValue === opt.value ? FontWeight.Medium : FontWeight.Normal)
            .fontColor(
              opt.enabled === false
                ? this.theme().text3
                : (this.selectedValue === opt.value ? this.theme().onPrimary : this.theme().text2)
            )
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
        .height(this.compact ? 30 : 32)
        .padding({
          left: this.compact ? (this.dense ? 9 : 11) : (this.dense ? 14 : 16),
          right: this.compact ? (this.dense ? 9 : 11) : (this.dense ? 14 : 16)
        })
        .enabled(opt.enabled !== false)
        .opacity(opt.enabled === false ? 0.45 : 1.0)
        .backgroundColor(this.selectedValue === opt.value ? this.theme().primary : Color.Transparent)
        .borderRadius(RADIUS_PILL)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
        .onClick(() => this.onSelect(opt.value))
      }, (opt: PillOption) =>
        `pill:${opt.value}:${opt.label}:${opt.enabled === false ? 0 : 1}:${this.selectedValue === opt.value ? 1 : 0}:${this.compact ? 1 : 0}:${this.dense ? 1 : 0}:${this.themeKey()}`)
    }
    .padding(3)
    .backgroundColor(this.theme().well)
    .borderRadius(RADIUS_PILL)
    .alignSelf(ItemAlign.Center)
  }
}

@Component
export struct SettingsToggleRow {
  @Prop title: string = '';
  @Prop subtitle: string = '';
  @Prop isOn: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  onChange: (val: boolean) => void = () => {};

  private theme(): OinkPalette {
    return resolveOinkPalette(
      this.appearanceMode,
      this.systemDark,
      this.accentPreset,
      this.customAccentHex
    );
  }

  build() {
    Row({ space: 12 }) {
      Column({ space: 2 }) {
        Text(this.title)
          .fontSize(13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
        if (this.subtitle.length > 0) {
          Text(this.subtitle)
            .fontSize(11)
            .fontColor(this.theme().text3)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
      }
      .alignItems(HorizontalAlign.Start)
      .layoutWeight(1)

      Toggle({ type: ToggleType.Switch, isOn: this.isOn })
        .selectedColor(this.theme().primary)
        .switchPointColor('#FFFFFF')
        .accessibilityText(this.title)
        .onChange((enabled: boolean) => {
          if (enabled !== this.isOn) {
            this.onChange(enabled);
          }
        })
    }
    .width('100%')
    .padding({ top: 13, bottom: 13 })
    .alignItems(VerticalAlign.Center)
  }
}

@Component
export struct SettingsPillRow {
  @Prop title: string = '';
  @Prop subtitle: string = '';
  @Prop options: Array<PillOption> = [];
  @Prop selectedValue: string = '';
  @Prop compact: boolean = false;
  @Prop dense: boolean = false;
  @Prop padTop: number = 13;
  @Prop padBottom: number = 13;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  onSelect: (val: string) => void = () => {};

  private theme(): OinkPalette {
    return resolveOinkPalette(
      this.appearanceMode,
      this.systemDark,
      this.accentPreset,
      this.customAccentHex
    );
  }

  build() {
    Column({ space: 10 }) {
      if (this.subtitle.length > 0) {
        Column({ space: 2 }) {
          Text(this.title)
            .fontSize(13.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text)
          Text(this.subtitle)
            .fontSize(11)
            .fontColor(this.theme().text3)
        }
        .alignItems(HorizontalAlign.Start)
        .width('100%')
      } else {
        Text(this.title)
          .fontSize(13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
          .width('100%')
      }

      SettingsPillSegment({
        options: this.options,
        selectedValue: this.selectedValue,
        compact: this.compact,
        dense: this.dense,
        onSelect: (v: string) => this.onSelect(v)
      })
    }
    .width('100%')
    .padding({ top: this.padTop, bottom: this.padBottom })
  }
}
