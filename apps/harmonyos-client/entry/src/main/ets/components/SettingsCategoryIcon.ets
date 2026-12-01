import { SettingsCategory } from '../deskmate/UiModels';
import { StudioGlyph } from './StudioGlyph';

@Component
export struct SettingsCategoryIcon {
  @Prop category: SettingsCategory = 'video';
  @Prop active: boolean = false;
  @StorageProp('deskMateDarkMode') darkMode: boolean = false;

  private glyphName(): string {
    if (this.category === 'display') {
      return 'display';
    }
    if (this.category === 'perf') {
      return 'performance';
    }
    if (this.category === 'about') {
      return 'info';
    }
    return 'video';
  }

  private glyphColor(): ResourceColor {
    return this.active
      ? (this.darkMode ? '#4F8BFF' : '#2563EB')
      : (this.darkMode ? '#A1A1AA' : '#5A5A60');
  }

  build() {
    StudioGlyph({
      name: this.glyphName(),
      glyphSize: 22,
      color: this.glyphColor(),
      strokeWidth: 1.64
    })
  }
}
