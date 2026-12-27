import { SettingsGroupId } from '../deskmate/MobileWorkspaceModel';
import { SettingsCategory } from '../deskmate/UiModels';
import { StudioGlyph } from './StudioGlyph';

@Component
export struct SettingsCategoryIcon {
  @Prop category: SettingsCategory = 'video';
  @Prop active: boolean = false;
  @Prop glyphSize: number = 16;
  @Prop activeColor: ResourceColor = '#A66E06';
  @Prop inactiveColor: ResourceColor = '#5F606A';

  private glyphName(): string {
    if (this.category === 'screen') {
      return 'display';
    }
    if (this.category === 'link') {
      return 'wifi';
    }
    if (this.category === 'touch') {
      return 'touch';
    }
    if (this.category === 'stylus') {
      return 'pen';
    }
    if (this.category === 'audio') {
      return 'audio';
    }
    if (this.category === 'clipboard') {
      return 'clipboard';
    }
    if (this.category === 'ui') {
      return 'palette';
    }
    if (this.category === 'diag') {
      return 'diagnostics';
    }
    if (this.category === 'about') {
      return 'info';
    }
    return 'video';
  }

  build() {
    StudioGlyph({
      name: this.glyphName(),
      glyphSize: this.glyphSize,
      color: this.active ? this.activeColor : this.inactiveColor,
      strokeWidth: 1.85
    })
  }
}

@Component
export struct SettingsGroupIcon {
  @Prop groupId: SettingsGroupId = SettingsGroupId.GENERAL;
  @Prop active: boolean = false;
  @Prop glyphSize: number = 16;
  @Prop activeColor: ResourceColor = '#A66E06';
  @Prop inactiveColor: ResourceColor = '#5F606A';

  private glyphName(): string {
    if (this.groupId === SettingsGroupId.CONNECTION) {
      return 'wifi';
    }
    if (this.groupId === SettingsGroupId.DISPLAY) {
      return 'display';
    }
    if (this.groupId === SettingsGroupId.INPUT) {
      return 'touch';
    }
    if (this.groupId === SettingsGroupId.AUDIO_COLLAB) {
      return 'audio';
    }
    if (this.groupId === SettingsGroupId.SYSTEM_DIAG) {
      return 'diagnostics';
    }
    return 'settings';
  }

  build() {
    StudioGlyph({
      name: this.glyphName(),
      glyphSize: this.glyphSize,
      color: this.active ? this.activeColor : this.inactiveColor,
      strokeWidth: 1.85
    })
  }
}
