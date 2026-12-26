import { ShortcutModifierChip } from './ShortcutModifierChip';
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
  EXPRESS_KEY_PICKER_GROUPS,
  ExpressKeyChoice,
  ExpressKeyChoiceGroup,
  HID_KEY_LALT,
  HID_KEY_LCTRL,
  HID_KEY_LMETA,
  HID_KEY_LSHIFT
} from '../deskmate/TabletExpressKeys';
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
  addSlotToScene,
  appCategoryName,
  bindAppIdToScene,
  cloneTouchBarConfig,
  createCustomScene,
  createDefaultTouchBarConfig,
  deleteScene,
  duplicateScene,
  findSceneById,
  formatSlotHint,
  moveSlotInScene,
  normalizeLabel,
  normalizeSceneName,
  removeSlotFromScene,
  resetBuiltInScene,
  systemActionLabel,
  TOUCH_BAR_ALLOWED_SYSTEM_ACTIONS,
  TOUCH_BAR_ICON_WHITELIST,
  TOUCH_BAR_MAX_LABEL_LEN,
  TOUCH_BAR_MAX_SCENES,
  TOUCH_BAR_MAX_SCENE_NAME_LEN,
  TOUCH_BAR_MAX_SLOTS,
  TOUCH_BAR_MAX_TEXT_SNIPPET_UTF8_BYTES,
  TOUCH_BAR_MIN_SLOTS,
  TouchBarAccentColor,
  TouchBarActionType,
  TouchBarConfig,
  TouchBarRecentApp,
  TouchBarScene,
  TouchBarSlot,
  truncateUtf8Bytes,
  unbindAppIdFromScene,
  utf8ByteLength
} from '../deskmate/TouchBarCustomScenes';
import { StudioGlyph } from './StudioGlyph';

type EditorTab = 'scene' | 'slot';

interface ActionTypeOption {
  type: TouchBarActionType;
  label: string;
}

interface AccentColorStyle {
  id: TouchBarAccentColor;
  label: string;
  dot: string;
}

interface ModifierHoldOption {
  id: string;
  usePrimaryMod: boolean;
  usage: number;
}

const ACTION_TYPE_OPTIONS: Array<ActionTypeOption> = [
  { type: 'shortcut', label: '快捷键' },
  { type: 'system_action', label: '系统动作' },
  { type: 'text_snippet', label: '常用文本' },
  { type: 'modifier_hold', label: '修饰键' }
];

const ACCENT_STYLES: Array<AccentColorStyle> = [
  { id: 'neutral', label: '中性', dot: '#8D96A8' },
  { id: 'cobalt', label: '钴蓝', dot: '#3D82FF' },
  { id: 'amber', label: '琥珀', dot: '#FFB020' },
  { id: 'emerald', label: '翠绿', dot: '#36CF8E' },
  { id: 'violet', label: '紫罗兰', dot: '#8C6BFF' },
  { id: 'coral', label: '珊瑚红', dot: '#FF5C77' }
];

const MODIFIER_HOLD_OPTIONS: Array<ModifierHoldOption> = [
  { id: 'primary', usePrimaryMod: true, usage: 0 },
  { id: 'shift', usePrimaryMod: false, usage: HID_KEY_LSHIFT },
  { id: 'ctrl', usePrimaryMod: false, usage: HID_KEY_LCTRL },
  { id: 'alt', usePrimaryMod: false, usage: HID_KEY_LALT },
  { id: 'meta', usePrimaryMod: false, usage: HID_KEY_LMETA }
];

const CATEGORY_INDICES: Array<number> = [0, 1, 2, 3, 4, 5, 6, 7];

function accentStyleFor(accent: TouchBarAccentColor): AccentColorStyle {
  for (let i: number = 0; i < ACCENT_STYLES.length; i++) {
    if (ACCENT_STYLES[i].id === accent) {
      return ACCENT_STYLES[i];
    }
  }
  return ACCENT_STYLES[0];
}

@Component
export struct TouchBarEditorModal {
  @Prop config: TouchBarConfig = createDefaultTouchBarConfig();
  @Prop recentApps: Array<TouchBarRecentApp> = [];
  @Prop isMac: boolean = true;
  @Prop isPhone: boolean = false;
  @Prop initialSceneId: string = '';
  @Prop foregroundAppId: string = '';
  @Prop foregroundAppName: string = '';
  @StorageProp(REDUCE_MOTION_STORAGE_KEY) private reduceMotion: boolean = false;
  @StorageProp(USER_REDUCE_MOTION_STORAGE_KEY) private userReduceMotion: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  onChangeConfig: (next: TouchBarConfig) => void = () => {};
  onClose: () => void = () => {};

  @State private tab: EditorTab = 'scene';
  @State private selectedSceneId: string = '';
  @State private selectedSlotIndex: number = 0;
  @State private labelDraft: string = '';
  @State private snippetDraft: string = '';
  @State private renamingScene: boolean = false;
  @State private sceneNameDraft: string = '';
  @State private confirmDeleteScene: boolean = false;
  @State private confirmResetMenu: boolean = false;

  private labelDirty: boolean = false;
  private snippetDirty: boolean = false;
  private labelTimerId: number = -1;
  private snippetTimerId: number = -1;

  aboutToAppear(): void {
    const startScene: TouchBarScene = findSceneById(this.config.scenes, this.initialSceneId)
      ?? findSceneById(this.config.scenes, this.config.defaultSceneId)
      ?? this.config.scenes[0];
    this.selectedSceneId = startScene.id;
    this.selectedSlotIndex = 0;
    this.tab = this.isPhone ? 'slot' : 'scene';
    this.syncDraftsFromCurrent();
  }

  aboutToDisappear(): void {
    this.flushPendingDrafts();
  }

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

  private accentBg(accent: TouchBarAccentColor, selected: boolean): string {
    const st: AccentColorStyle = accentStyleFor(accent);
    if (st.id === 'neutral') {
      return selected ? hexWithAlpha(this.theme().primary, 0x16) : this.theme().card;
    }
    return hexWithAlpha(st.dot, selected ? (this.theme().isDark ? 0x38 : 0x24) : (this.theme().isDark ? 0x1E : 0x14));
  }

  private accentBorder(accent: TouchBarAccentColor, selected: boolean): string {
    const st: AccentColorStyle = accentStyleFor(accent);
    if (st.id === 'neutral') {
      return selected ? hexWithAlpha(this.theme().primary, 0x80) : this.theme().divider;
    }
    return selected ? st.dot : hexWithAlpha(st.dot, 0x55);
  }

  private currentScene(): TouchBarScene {
    return findSceneById(this.config.scenes, this.selectedSceneId) ?? this.config.scenes[0];
  }

  private currentSlot(): TouchBarSlot {
    const scene: TouchBarScene = this.currentScene();
    const idx: number = Math.min(Math.max(0, this.selectedSlotIndex), scene.slots.length - 1);
    return scene.slots[idx];
  }

  private clearDraftTimers(): void {
    if (this.labelTimerId >= 0) {
      clearTimeout(this.labelTimerId);
      this.labelTimerId = -1;
    }
    if (this.snippetTimerId >= 0) {
      clearTimeout(this.snippetTimerId);
      this.snippetTimerId = -1;
    }
  }

  private syncDraftsFromCurrent(): void {
    this.clearDraftTimers();
    this.labelDirty = false;
    this.snippetDirty = false;
    const scene: TouchBarScene = this.currentScene();
    const idx: number = Math.min(Math.max(0, this.selectedSlotIndex), scene.slots.length - 1);
    this.selectedSlotIndex = idx;
    this.sceneNameDraft = scene.name;
    if (scene.slots.length > 0) {
      this.labelDraft = scene.slots[idx].label;
      this.snippetDraft = scene.slots[idx].textSnippet;
    }
  }

  private flushPendingDrafts(): void {
    this.clearDraftTimers();
    if (!this.labelDirty && !this.snippetDirty) {
      return;
    }
    const nextLabel: string = normalizeLabel(this.labelDraft);
    const nextSnippet: string = truncateUtf8Bytes(this.snippetDraft, TOUCH_BAR_MAX_TEXT_SNIPPET_UTF8_BYTES);
    const commitLabel: boolean = this.labelDirty;
    const commitSnippet: boolean = this.snippetDirty;
    this.labelDirty = false;
    this.snippetDirty = false;
    this.labelDraft = nextLabel;
    this.snippetDraft = nextSnippet;
    this.mutateSelectedSlot((slot: TouchBarSlot) => {
      if (commitLabel) {
        slot.label = nextLabel;
      }
      if (commitSnippet) {
        slot.textSnippet = nextSnippet;
      }
    });
  }

  private scheduleLabelCommit(): void {
    if (this.labelTimerId >= 0) {
      clearTimeout(this.labelTimerId);
    }
    this.labelTimerId = setTimeout(() => {
      this.labelTimerId = -1;
      if (!this.labelDirty) {
        return;
      }
      const trimmed: string = this.labelDraft.trim();
      if (trimmed.length === 0) {
        return;
      }
      this.labelDirty = false;
      const normalized: string = normalizeLabel(trimmed);
      this.mutateSelectedSlot((slot: TouchBarSlot) => {
        slot.label = normalized;
      });
    }, 260);
  }

  private scheduleSnippetCommit(): void {
    if (this.snippetTimerId >= 0) {
      clearTimeout(this.snippetTimerId);
    }
    this.snippetTimerId = setTimeout(() => {
      this.snippetTimerId = -1;
      if (!this.snippetDirty) {
        return;
      }
      this.snippetDirty = false;
      const safe: string = truncateUtf8Bytes(this.snippetDraft, TOUCH_BAR_MAX_TEXT_SNIPPET_UTF8_BYTES);
      this.mutateSelectedSlot((slot: TouchBarSlot) => {
        slot.textSnippet = safe;
      });
    }, 260);
  }

  private commitConfig(next: TouchBarConfig, nextSceneId?: string, nextSlotIndex?: number): void {
    this.clearDraftTimers();
    this.labelDirty = false;
    this.snippetDirty = false;
    const targetSceneId: string = nextSceneId !== undefined ? nextSceneId : this.selectedSceneId;
    const targetScene: TouchBarScene = findSceneById(next.scenes, targetSceneId) ?? next.scenes[0];
    this.selectedSceneId = targetScene.id;
    const idx: number = nextSlotIndex !== undefined
      ? Math.min(Math.max(0, nextSlotIndex), targetScene.slots.length - 1)
      : Math.min(Math.max(0, this.selectedSlotIndex), targetScene.slots.length - 1);
    this.selectedSlotIndex = idx;
    this.sceneNameDraft = targetScene.name;
    this.labelDraft = targetScene.slots[idx].label;
    this.snippetDraft = targetScene.slots[idx].textSnippet;
    this.onChangeConfig(next);
  }

  private closeModal(): void {
    this.flushPendingDrafts();
    this.onClose();
  }

  private selectScene(sceneId: string): void {
    if (sceneId === this.selectedSceneId) {
      return;
    }
    this.flushPendingDrafts();
    this.renamingScene = false;
    this.confirmDeleteScene = false;
    this.confirmResetMenu = false;
    this.selectedSceneId = sceneId;
    this.selectedSlotIndex = 0;
    this.syncDraftsFromCurrent();
  }

  private selectSlot(index: number): void {
    const scene: TouchBarScene = this.currentScene();
    if (index < 0 || index >= scene.slots.length) {
      return;
    }
    if (index !== this.selectedSlotIndex) {
      this.flushPendingDrafts();
    }
    this.selectedSlotIndex = index;
    this.syncDraftsFromCurrent();
  }

  private mutateSelectedScene(mutator: (scene: TouchBarScene, cfg: TouchBarConfig) => void): void {
    const next: TouchBarConfig = cloneTouchBarConfig(this.config);
    const scene: TouchBarScene | undefined = findSceneById(next.scenes, this.selectedSceneId);
    if (scene === undefined) {
      return;
    }
    mutator(scene, next);
    this.onChangeConfig(next);
  }

  private mutateSelectedSlot(mutator: (slot: TouchBarSlot) => void): void {
    const next: TouchBarConfig = cloneTouchBarConfig(this.config);
    const scene: TouchBarScene | undefined = findSceneById(next.scenes, this.selectedSceneId);
    if (scene === undefined || scene.slots.length === 0) {
      return;
    }
    const idx: number = Math.min(Math.max(0, this.selectedSlotIndex), scene.slots.length - 1);
    mutator(scene.slots[idx]);
    this.onChangeConfig(next);
  }

  private handleCreateScene(): void {
    this.flushPendingDrafts();
    if (this.config.scenes.length >= TOUCH_BAR_MAX_SCENES) {
      return;
    }
    const next: TouchBarConfig = createCustomScene(this.config, '');
    const created: TouchBarScene = next.scenes[next.scenes.length - 1];
    this.renamingScene = true;
    this.confirmDeleteScene = false;
    this.confirmResetMenu = false;
    this.commitConfig(next, created.id, 0);
  }

  private handleDuplicateScene(): void {
    this.flushPendingDrafts();
    if (this.config.scenes.length >= TOUCH_BAR_MAX_SCENES) {
      return;
    }
    const next: TouchBarConfig = duplicateScene(this.config, this.currentScene().id);
    const created: TouchBarScene = next.scenes[next.scenes.length - 1];
    this.renamingScene = false;
    this.confirmDeleteScene = false;
    this.confirmResetMenu = false;
    this.commitConfig(next, created.id, 0);
  }

  private handleSaveRename(): void {
    const clean: string = normalizeSceneName(this.sceneNameDraft);
    this.sceneNameDraft = clean;
    this.mutateSelectedScene((scene: TouchBarScene) => {
      scene.name = clean;
    });
    this.renamingScene = false;
  }

  private handleDeleteScene(): void {
    this.flushPendingDrafts();
    const cur: TouchBarScene = this.currentScene();
    if (cur.isBuiltIn || this.config.scenes.length <= 1) {
      this.confirmDeleteScene = false;
      return;
    }
    const next: TouchBarConfig = deleteScene(this.config, cur.id);
    this.confirmDeleteScene = false;
    this.renamingScene = false;
    this.commitConfig(next, next.scenes[0].id, 0);
  }

  private handleResetCurrentBuiltIn(): void {
    this.flushPendingDrafts();
    const cur: TouchBarScene = this.currentScene();
    if (!cur.isBuiltIn) {
      return;
    }
    const next: TouchBarConfig = resetBuiltInScene(this.config, cur.id);
    this.confirmResetMenu = false;
    this.commitConfig(next, cur.id, 0);
  }

  private handleResetAllDefaults(): void {
    this.flushPendingDrafts();
    const next: TouchBarConfig = createDefaultTouchBarConfig();
    this.confirmResetMenu = false;
    this.renamingScene = false;
    this.confirmDeleteScene = false;
    this.commitConfig(next, next.scenes[0].id, 0);
  }

  private handleAddSlot(): void {
    this.flushPendingDrafts();
    const next: TouchBarConfig = cloneTouchBarConfig(this.config);
    const scene: TouchBarScene | undefined = findSceneById(next.scenes, this.selectedSceneId);
    if (scene === undefined) {
      return;
    }
    if (addSlotToScene(scene)) {
      this.commitConfig(next, scene.id, scene.slots.length - 1);
    }
  }

  private handleRemoveSlot(): void {
    this.flushPendingDrafts();
    const next: TouchBarConfig = cloneTouchBarConfig(this.config);
    const scene: TouchBarScene | undefined = findSceneById(next.scenes, this.selectedSceneId);
    if (scene === undefined) {
      return;
    }
    if (removeSlotFromScene(scene, this.selectedSlotIndex)) {
      const nextIdx: number = Math.min(this.selectedSlotIndex, scene.slots.length - 1);
      this.commitConfig(next, scene.id, nextIdx);
    }
  }

  private handleMoveSlot(delta: number): void {
    this.flushPendingDrafts();
    const next: TouchBarConfig = cloneTouchBarConfig(this.config);
    const scene: TouchBarScene | undefined = findSceneById(next.scenes, this.selectedSceneId);
    if (scene === undefined) {
      return;
    }
    const target: number = this.selectedSlotIndex + delta;
    if (moveSlotInScene(scene, this.selectedSlotIndex, target)) {
      this.commitConfig(next, scene.id, target);
    }
  }

  private toggleCategory(cat: number): void {
    this.mutateSelectedScene((scene: TouchBarScene) => {
      const idx: number = scene.autoMatchCategories.indexOf(cat);
      if (idx >= 0) {
        scene.autoMatchCategories.splice(idx, 1);
      } else {
        scene.autoMatchCategories.push(cat);
      }
    });
  }

  private isAppBoundToCurrent(appId: string): boolean {
    const clean: string = appId.trim().toLowerCase();
    if (clean.length === 0) {
      return false;
    }
    const list: Array<string> = this.currentScene().autoMatchAppIds;
    for (let i: number = 0; i < list.length; i++) {
      if (list[i].toLowerCase() === clean) {
        return true;
      }
    }
    return false;
  }

  private recentAppsAvailable(): Array<TouchBarRecentApp> {
    const out: Array<TouchBarRecentApp> = [];
    for (let i: number = 0; i < this.recentApps.length && out.length < 12; i++) {
      const rec: TouchBarRecentApp = this.recentApps[i];
      if (!this.isAppBoundToCurrent(rec.appId)) {
        out.push(rec);
      }
    }
    return out;
  }

  private modifierOptionLabel(opt: ModifierHoldOption): string {
    if (opt.usePrimaryMod) {
      return this.isMac ? '自动主修饰 (⌘)' : '自动主修饰 (Ctrl)';
    }
    if (opt.usage === HID_KEY_LSHIFT) {
      return this.isMac ? 'Shift (⇧)' : 'Shift';
    }
    if (opt.usage === HID_KEY_LCTRL) {
      return this.isMac ? 'Control (⌃)' : 'Ctrl';
    }
    if (opt.usage === HID_KEY_LALT) {
      return this.isMac ? 'Option (⌥)' : 'Alt';
    }
    return this.isMac ? 'Command (⌘)' : 'Win';
  }

  private isModifierOptionSelected(slot: TouchBarSlot, opt: ModifierHoldOption): boolean {
    if (opt.usePrimaryMod) {
      return slot.usePrimaryMod;
    }
    return !slot.usePrimaryMod && slot.modifierUsage === opt.usage;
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

  @Builder
  private sceneSettingsTab() {
    Column({ space: 12 }) {
      // Behavior toggles card
      Column({ space: 0 }) {
        Row({ space: 10 }) {
          Column({ space: 2 }) {
            Text('钉选此场景')
              .fontSize(13)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().text)
            Text('开启后暂停前台应用自动切换，锁定当前场景')
              .fontSize(10.5)
              .fontColor(this.theme().text3)
          }
          .layoutWeight(1)
          .alignItems(HorizontalAlign.Start)

          Toggle({ type: ToggleType.Switch, isOn: this.config.pinnedSceneId === this.currentScene().id })
            .selectedColor(this.theme().primary)
            .onChange((isOn: boolean) => {
              const next: TouchBarConfig = cloneTouchBarConfig(this.config);
              next.pinnedSceneId = isOn ? this.currentScene().id : '';
              this.onChangeConfig(next);
            })
        }
        .width('100%')
        .padding({ top: 2, bottom: 10 })

        Divider().strokeWidth(0.7).color(this.theme().divider)

        Row({ space: 10 }) {
          Column({ space: 2 }) {
            Text('参与前台应用自动匹配')
              .fontSize(13)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().text)
            Text('切到已绑定应用或对应分类时自动激活此场景')
              .fontSize(10.5)
              .fontColor(this.theme().text3)
          }
          .layoutWeight(1)
          .alignItems(HorizontalAlign.Start)

          Toggle({ type: ToggleType.Switch, isOn: this.currentScene().autoSwitchEnabled })
            .selectedColor(this.theme().primary)
            .onChange((isOn: boolean) => {
              this.mutateSelectedScene((scene: TouchBarScene) => {
                scene.autoSwitchEnabled = isOn;
              });
            })
        }
        .width('100%')
        .padding({ top: 10, bottom: 10 })

        Divider().strokeWidth(0.7).color(this.theme().divider)

        Row({ space: 10 }) {
          Column({ space: 2 }) {
            Text('专属绑定应用优先于歌词胶囊')
              .fontSize(13)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().text)
            Text('命中精准应用绑定时优先显示自定义按键')
              .fontSize(10.5)
              .fontColor(this.theme().text3)
          }
          .layoutWeight(1)
          .alignItems(HorizontalAlign.Start)

          Toggle({ type: ToggleType.Switch, isOn: this.config.preferAppSceneOverLyrics })
            .selectedColor(this.theme().primary)
            .onChange((isOn: boolean) => {
              const next: TouchBarConfig = cloneTouchBarConfig(this.config);
              next.preferAppSceneOverLyrics = isOn;
              this.onChangeConfig(next);
            })
        }
        .width('100%')
        .padding({ top: 10, bottom: 2 })
      }
      .width('100%')
      .padding({ left: 14, right: 12, top: 10, bottom: 10 })
      .backgroundColor(this.theme().well)
      .border({ width: 0.7, color: this.theme().divider })
      .borderRadius(12)

      // Scene list & management
      Column({ space: 8 }) {
        Row({ space: 6 }) {
          Text(`场景列表 (${this.config.scenes.length}/${TOUCH_BAR_MAX_SCENES})`)
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text2)
            .fontFeature('"tnum" 1')
            .layoutWeight(1)

          Button({ type: ButtonType.Normal }) {
            Row({ space: 4 }) {
              StudioGlyph({ name: 'copy', glyphSize: 12, color: this.theme().text2 })
              Text('复制')
                .fontSize(11)
                .fontColor(this.theme().text2)
            }
          }
          .height(28)
          .padding({ left: 9, right: 9 })
          .backgroundColor(this.theme().well)
          .border({ width: 0.7, color: this.theme().border })
          .borderRadius(8)
          .enabled(this.config.scenes.length < TOUCH_BAR_MAX_SCENES)
          .opacity(this.config.scenes.length < TOUCH_BAR_MAX_SCENES ? 1 : 0.45)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => this.handleDuplicateScene())

          Button({ type: ButtonType.Normal }) {
            Row({ space: 4 }) {
              StudioGlyph({ name: 'plus', glyphSize: 12.5, color: this.theme().primaryDeep })
              Text('新建场景')
                .fontSize(11)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.theme().primaryDeep)
            }
          }
          .height(28)
          .padding({ left: 10, right: 10 })
          .backgroundColor(this.theme().primarySoft)
          .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x55) })
          .borderRadius(8)
          .enabled(this.config.scenes.length < TOUCH_BAR_MAX_SCENES)
          .opacity(this.config.scenes.length < TOUCH_BAR_MAX_SCENES ? 1 : 0.45)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => this.handleCreateScene())
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        ForEach(this.config.scenes, (scene: TouchBarScene) => {
          Row({ space: 10 }) {
            Column({ space: 2 }) {
              Row({ space: 6 }) {
                Text(scene.name)
                  .fontSize(13)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(scene.id === this.selectedSceneId ? this.theme().primaryDeep : this.theme().text)
                  .maxLines(1)
                  .textOverflow({ overflow: TextOverflow.Ellipsis })
                if (this.config.pinnedSceneId === scene.id) {
                  Text('已钉选')
                    .fontSize(10)
                    .fontWeight(FontWeight.Medium)
                    .fontColor(this.theme().unpaired)
                    .padding({ left: 6, right: 6, top: 1, bottom: 1 })
                    .borderRadius(5)
                    .backgroundColor(this.theme().unpairedSoft)
                } else if (this.config.defaultSceneId === scene.id) {
                  Text('默认')
                    .fontSize(10)
                    .fontWeight(FontWeight.Medium)
                    .fontColor(this.theme().primaryDeep)
                    .padding({ left: 6, right: 6, top: 1, bottom: 1 })
                    .borderRadius(5)
                    .backgroundColor(this.theme().primarySoft)
                }
              }
              Text(`${scene.slots.length} 个槽位 · ${scene.isBuiltIn ? '内置' : '自定义'}${scene.autoMatchAppIds.length > 0 ? ` · ${scene.autoMatchAppIds.length} 个应用` : ''}`)
                .fontSize(10.5)
                .fontFeature('"tnum" 1')
                .fontColor(this.theme().text3)
            }
            .layoutWeight(1)
            .alignItems(HorizontalAlign.Start)

            if (scene.id === this.selectedSceneId) {
              StudioGlyph({ name: 'check', glyphSize: 15, color: this.theme().primaryDeep })
            }
          }
          .width('100%')
          .padding({ left: 12, right: 12, top: 9, bottom: 9 })
          .backgroundColor(scene.id === this.selectedSceneId
            ? hexWithAlpha(this.theme().primary, 0x16)
            : this.theme().well)
          .border({
            width: scene.id === this.selectedSceneId ? 1.0 : 0.7,
            color: scene.id === this.selectedSceneId
              ? hexWithAlpha(this.theme().primary, 0x80)
              : this.theme().divider
          })
          .borderRadius(11)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.985 })
          .onClick(() => this.selectScene(scene.id))
        }, (scene: TouchBarScene) => `${scene.id}_${scene.name}_${scene.slots.length}_${scene.autoMatchAppIds.length}_${this.config.pinnedSceneId === scene.id ? 1 : 0}_${this.config.defaultSceneId === scene.id ? 1 : 0}_${this.selectedSceneId === scene.id ? 1 : 0}_${this.themeKey()}`)

        // Selected scene action row
        Flex({ wrap: FlexWrap.Wrap }) {
          Button({ type: ButtonType.Normal }) {
            Row({ space: 4 }) {
              StudioGlyph({ name: 'edit', glyphSize: 12, color: this.renamingScene ? this.theme().primaryDeep : this.theme().text2 })
              Text('重命名')
                .fontSize(11.5)
                .fontColor(this.renamingScene ? this.theme().primaryDeep : this.theme().text2)
            }
          }
          .height(30)
          .padding({ left: 10, right: 10 })
          .margin({ right: 6, bottom: 6 })
          .backgroundColor(this.renamingScene ? this.theme().primarySoft : this.theme().well)
          .border({ width: 0.7, color: this.renamingScene ? hexWithAlpha(this.theme().primary, 0x55) : this.theme().border })
          .borderRadius(8)
          .onClick(() => {
            this.confirmDeleteScene = false;
            this.confirmResetMenu = false;
            this.sceneNameDraft = this.currentScene().name;
            this.renamingScene = !this.renamingScene;
          })

          Button(this.config.defaultSceneId === this.currentScene().id ? '当前默认' : '设为默认', { type: ButtonType.Normal })
            .height(30)
            .padding({ left: 10, right: 10 })
            .margin({ right: 6, bottom: 6 })
            .fontSize(11.5)
            .fontColor(this.config.defaultSceneId === this.currentScene().id ? this.theme().primaryDeep : this.theme().text2)
            .backgroundColor(this.config.defaultSceneId === this.currentScene().id ? this.theme().primarySoft : this.theme().well)
            .border({ width: 0.7, color: this.theme().border })
            .borderRadius(8)
            .enabled(this.config.defaultSceneId !== this.currentScene().id)
            .onClick(() => {
              const next: TouchBarConfig = cloneTouchBarConfig(this.config);
              next.defaultSceneId = this.currentScene().id;
              this.onChangeConfig(next);
            })

          Button({ type: ButtonType.Normal }) {
            Row({ space: 4 }) {
              StudioGlyph({ name: 'refresh', glyphSize: 12, color: this.confirmResetMenu ? this.theme().unpaired : this.theme().text2 })
              Text('恢复默认')
                .fontSize(11.5)
                .fontColor(this.confirmResetMenu ? this.theme().unpaired : this.theme().text2)
            }
          }
          .height(30)
          .padding({ left: 10, right: 10 })
          .margin({ right: 6, bottom: 6 })
          .backgroundColor(this.confirmResetMenu ? this.theme().unpairedSoft : this.theme().well)
          .border({ width: 0.7, color: this.confirmResetMenu ? hexWithAlpha(this.theme().unpaired, 0x55) : this.theme().border })
          .borderRadius(8)
          .onClick(() => {
            this.renamingScene = false;
            this.confirmDeleteScene = false;
            this.confirmResetMenu = !this.confirmResetMenu;
          })

          if (!this.currentScene().isBuiltIn && this.config.scenes.length > 1) {
            Button({ type: ButtonType.Normal }) {
              Row({ space: 4 }) {
                StudioGlyph({ name: 'trash', glyphSize: 12, color: this.theme().danger })
                Text('删除')
                  .fontSize(11.5)
                  .fontColor(this.theme().danger)
              }
            }
            .height(30)
            .padding({ left: 10, right: 10 })
            .margin({ right: 6, bottom: 6 })
            .backgroundColor(this.theme().dangerSoft)
            .border({ width: 0.7, color: hexWithAlpha(this.theme().danger, 0x45) })
            .borderRadius(8)
            .onClick(() => {
              this.renamingScene = false;
              this.confirmResetMenu = false;
              this.confirmDeleteScene = !this.confirmDeleteScene;
            })
          }
        }
        .width('100%')

        // Inline rename / delete / reset panels
        if (this.renamingScene) {
          Row({ space: 8 }) {
            TextInput({ text: this.sceneNameDraft, placeholder: '输入场景名称（≤16字）' })
              .maxLength(TOUCH_BAR_MAX_SCENE_NAME_LEN)
              .height(36)
              .fontSize(13.5)
              .fontColor(this.theme().text)
              .placeholderColor(this.theme().text3)
              .backgroundColor(this.theme().card)
              .border({ width: 0.7, color: this.theme().border })
              .borderRadius(9)
              .layoutWeight(1)
              .onChange((val: string) => {
                this.sceneNameDraft = val;
              })
              .onSubmit(() => this.handleSaveRename())

            Button('保存', { type: ButtonType.Normal })
              .height(34)
              .padding({ left: 14, right: 14 })
              .fontSize(12)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().onPrimary)
              .backgroundColor(this.theme().primary)
              .borderRadius(8)
              .onClick(() => this.handleSaveRename())
          }
          .width('100%')
          .padding(10)
          .backgroundColor(this.theme().primarySoft)
          .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x55) })
          .borderRadius(11)
          .transition(panelExpandTransition(this.effectiveReduceMotion(), -4, 0.24, false))
        }

        if (this.confirmDeleteScene && !this.currentScene().isBuiltIn) {
          Row({ space: 8 }) {
            Text(`确认删除「${this.currentScene().name}」？`)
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
              .onClick(() => this.handleDeleteScene())
            Button('取消', { type: ButtonType.Normal })
              .height(28)
              .padding({ left: 10, right: 10 })
              .fontSize(11.5)
              .fontColor(this.theme().text2)
              .backgroundColor(this.theme().card)
              .border({ width: 0.7, color: this.theme().border })
              .borderRadius(8)
              .onClick(() => { this.confirmDeleteScene = false; })
          }
          .width('100%')
          .padding(10)
          .backgroundColor(this.theme().dangerSoft)
          .border({ width: 0.7, color: hexWithAlpha(this.theme().danger, 0x55) })
          .borderRadius(11)
        }

        if (this.confirmResetMenu) {
          Column({ space: 8 }) {
            Text('恢复默认预设：')
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().unpaired)
            Flex({ wrap: FlexWrap.Wrap }) {
              if (this.currentScene().isBuiltIn) {
                Button(`重置「${this.currentScene().name}」`, { type: ButtonType.Normal })
                  .height(28)
                  .padding({ left: 11, right: 11 })
                  .margin({ right: 6, bottom: 4 })
                  .fontSize(11.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.theme().onPrimary)
                  .backgroundColor(this.theme().primary)
                  .borderRadius(8)
                  .onClick(() => this.handleResetCurrentBuiltIn())
              }
              Button('全部恢复默认', { type: ButtonType.Normal })
                .height(28)
                .padding({ left: 11, right: 11 })
                .margin({ right: 6, bottom: 4 })
                .fontSize(11.5)
                .fontColor(this.theme().unpaired)
                .backgroundColor(this.theme().card)
                .border({ width: 0.7, color: hexWithAlpha(this.theme().unpaired, 0x55) })
                .borderRadius(8)
                .onClick(() => this.handleResetAllDefaults())
              Button('取消', { type: ButtonType.Normal })
                .height(28)
                .padding({ left: 10, right: 10 })
                .fontSize(11.5)
                .fontColor(this.theme().text2)
                .backgroundColor(this.theme().card)
                .border({ width: 0.7, color: this.theme().border })
                .borderRadius(8)
                .onClick(() => { this.confirmResetMenu = false; })
            }
          }
          .width('100%')
          .padding(10)
          .backgroundColor(this.theme().unpairedSoft)
          .border({ width: 0.7, color: hexWithAlpha(this.theme().unpaired, 0x55) })
          .borderRadius(11)
          .alignItems(HorizontalAlign.Start)
        }
      }
      .width('100%')

      // App binding card
      Column({ space: 10 }) {
        Text('自动切换绑定（应用优先于分类）')
          .fontSize(12)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text2)

        if (this.foregroundAppId.trim().length > 0) {
          Row({ space: 8 }) {
            Column({ space: 2 }) {
              Text(`当前前台：${this.foregroundAppName.length > 0 ? this.foregroundAppName : this.foregroundAppId}`)
                .fontSize(12)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.theme().text)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
              Text(this.foregroundAppId)
                .fontSize(10)
                .fontColor(this.theme().text3)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
            }
            .layoutWeight(1)
            .alignItems(HorizontalAlign.Start)

            Button(this.isAppBoundToCurrent(this.foregroundAppId) ? '已绑定' : '绑定到此场景', { type: ButtonType.Normal })
              .height(28)
              .padding({ left: 11, right: 11 })
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.isAppBoundToCurrent(this.foregroundAppId) ? this.theme().onlineText : this.theme().onPrimary)
              .backgroundColor(this.isAppBoundToCurrent(this.foregroundAppId) ? this.theme().onlineSoft : this.theme().primary)
              .borderRadius(8)
              .enabled(!this.isAppBoundToCurrent(this.foregroundAppId))
              .onClick(() => {
                const next: TouchBarConfig = bindAppIdToScene(this.config, this.currentScene().id, this.foregroundAppId);
                this.onChangeConfig(next);
              })
          }
          .width('100%')
          .padding(10)
          .borderRadius(10)
          .backgroundColor(this.theme().primarySoft)
          .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x45) })
        }

        if (this.currentScene().autoMatchAppIds.length > 0) {
          Flex({ wrap: FlexWrap.Wrap }) {
            ForEach(this.currentScene().autoMatchAppIds, (appId: string) => {
              Button({ type: ButtonType.Normal }) {
                Row({ space: 4 }) {
                  Text(appId)
                    .fontSize(11)
                    .fontColor(this.theme().primaryDeep)
                    .maxLines(1)
                  StudioGlyph({ name: 'close', glyphSize: 10, color: this.theme().primaryDeep })
                }
              }
              .height(26)
              .padding({ left: 9, right: 7 })
              .margin({ right: 6, bottom: 6 })
              .borderRadius(8)
              .backgroundColor(this.theme().primarySoft)
              .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x55) })
              .onClick(() => {
                const next: TouchBarConfig = unbindAppIdFromScene(this.config, this.currentScene().id, appId);
                this.onChangeConfig(next);
              })
            }, (appId: string) => `bound_${this.selectedSceneId}_${appId}_${this.themeKey()}`)
          }
          .width('100%')
        }

        if (this.recentAppsAvailable().length > 0) {
          Text('最近见过的电脑应用（点击绑定）')
            .fontSize(11)
            .fontColor(this.theme().text3)
          Flex({ wrap: FlexWrap.Wrap }) {
            ForEach(this.recentAppsAvailable(), (rec: TouchBarRecentApp) => {
              Button({ type: ButtonType.Normal }) {
                Row({ space: 3 }) {
                  StudioGlyph({ name: 'plus', glyphSize: 10, color: this.theme().text2 })
                  Text(rec.appName)
                    .fontSize(11)
                    .fontColor(this.theme().text2)
                    .maxLines(1)
                }
              }
              .height(26)
              .padding({ left: 8, right: 9 })
              .margin({ right: 6, bottom: 6 })
              .borderRadius(8)
              .backgroundColor(this.theme().card)
              .border({ width: 0.7, color: this.theme().border })
              .onClick(() => {
                const next: TouchBarConfig = bindAppIdToScene(this.config, this.currentScene().id, rec.appId);
                this.onChangeConfig(next);
              })
            }, (rec: TouchBarRecentApp) => `recent_${rec.hostOs}_${rec.appId}_${this.themeKey()}`)
          }
          .width('100%')
        }

        Text('按应用分类自动匹配')
          .fontSize(11)
          .fontColor(this.theme().text3)
        Flex({ wrap: FlexWrap.Wrap }) {
          ForEach(CATEGORY_INDICES, (cat: number) => {
            Button(appCategoryName(cat), { type: ButtonType.Normal })
              .height(28)
              .padding({ left: 10, right: 10 })
              .margin({ right: 6, bottom: 6 })
              .fontSize(11)
              .fontWeight(this.currentScene().autoMatchCategories.indexOf(cat) >= 0 ? FontWeight.Medium : FontWeight.Normal)
              .fontColor(this.currentScene().autoMatchCategories.indexOf(cat) >= 0 ? this.theme().onPrimary : this.theme().text2)
              .backgroundColor(this.currentScene().autoMatchCategories.indexOf(cat) >= 0 ? this.theme().primary : this.theme().card)
              .border({
                width: 0.7,
                color: this.currentScene().autoMatchCategories.indexOf(cat) >= 0 ? this.theme().primary : this.theme().border
              })
              .borderRadius(8)
              .onClick(() => this.toggleCategory(cat))
          }, (cat: number) => `cat_${this.selectedSceneId}_${cat}_${this.currentScene().autoMatchCategories.indexOf(cat) >= 0 ? 1 : 0}_${this.themeKey()}`)
        }
        .width('100%')
      }
      .width('100%')
      .padding(12)
      .backgroundColor(this.theme().well)
      .border({ width: 0.7, color: this.theme().divider })
      .borderRadius(12)
      .alignItems(HorizontalAlign.Start)
    }
    .width('100%')
  }

  @Builder
  private slotSettingsTab() {
    Column({ space: 12 }) {
      // Scene quick chip bar so user can switch scene while editing slots
      Scroll() {
        Row({ space: 6 }) {
          ForEach(this.config.scenes, (scene: TouchBarScene) => {
            Button(scene.name, { type: ButtonType.Normal })
              .height(30)
              .padding({ left: 12, right: 12 })
              .fontSize(11.5)
              .fontWeight(this.selectedSceneId === scene.id ? FontWeight.Medium : FontWeight.Normal)
              .fontColor(this.selectedSceneId === scene.id ? this.theme().onPrimary : this.theme().text2)
              .backgroundColor(this.selectedSceneId === scene.id ? this.theme().primary : this.theme().well)
              .border({ width: 0.7, color: this.selectedSceneId === scene.id ? this.theme().primary : this.theme().border })
              .borderRadius(8)
              .onClick(() => this.selectScene(scene.id))
          }, (scene: TouchBarScene) => `qs_${scene.id}_${scene.name}_${this.selectedSceneId === scene.id ? 1 : 0}_${this.themeKey()}`)
        }
      }
      .scrollable(ScrollDirection.Horizontal)
      .scrollBar(BarState.Off)
      .width('100%')

      // Slot Grid (matching Vibe's 2-column slot grid + Add button)
      Flex({ wrap: FlexWrap.Wrap }) {
        ForEach(this.currentScene().slots, (slot: TouchBarSlot, idx: number) => {
          Row({ space: 6 }) {
            if (slot.icon.length > 0) {
              StudioGlyph({
                name: slot.icon,
                glyphSize: 13,
                color: accentStyleFor(slot.accentColor).id === 'neutral'
                  ? (this.selectedSlotIndex === idx ? this.theme().primaryDeep : this.theme().text2)
                  : accentStyleFor(slot.accentColor).dot
              })
            }
            Column({ space: 2 }) {
              Text(slot.label)
                .fontSize(11.5)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.selectedSlotIndex === idx ? this.theme().primaryDeep : this.theme().text)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
              Text(formatSlotHint(slot, this.isMac))
                .fontSize(9.5)
                .fontColor(this.theme().text3)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
            }
            .layoutWeight(1)
            .alignItems(HorizontalAlign.Start)
          }
          .width('48%')
          .padding({ left: 10, right: 10, top: 8, bottom: 8 })
          .margin({ right: idx % 2 === 0 ? '4%' : 0, bottom: 6 })
          .alignItems(VerticalAlign.Center)
          .backgroundColor(this.selectedSlotIndex === idx
            ? hexWithAlpha(this.theme().primary, 0x16)
            : this.accentBg(slot.accentColor, false))
          .border({
            width: this.selectedSlotIndex === idx ? 1.0 : 0.7,
            color: this.selectedSlotIndex === idx
              ? hexWithAlpha(this.theme().primary, 0x80)
              : this.accentBorder(slot.accentColor, false)
          })
          .borderRadius(10)
          .onClick(() => this.selectSlot(idx))
        }, (slot: TouchBarSlot, idx: number) => `${this.selectedSceneId}_slot_${idx}_${slot.id}_${slot.label}_${slot.icon}_${slot.accentColor}_${slot.actionType}_${slot.usePrimaryMod ? 1 : 0}_${slot.modMask}_${slot.hidUsage}_${slot.systemActionKind}_${slot.autoPaste ? 1 : 0}_${slot.modifierUsage}_${this.selectedSlotIndex === idx ? 1 : 0}_${this.themeKey()}`)

        if (this.currentScene().slots.length < TOUCH_BAR_MAX_SLOTS) {
          Button({ type: ButtonType.Normal }) {
            Row({ space: 4 }) {
              StudioGlyph({ name: 'plus', glyphSize: 13, color: this.theme().primaryDeep })
              Text('新增槽位')
                .fontSize(11.5)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.theme().primaryDeep)
            }
          }
          .width('48%')
          .height(44)
          .backgroundColor(this.theme().primarySoft)
          .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x55) })
          .borderRadius(10)
          .onClick(() => this.handleAddSlot())
        }
      }
      .width('100%')

      // Selected slot detail editor card
      Column({ space: 10 }) {
        Row({ space: 6 }) {
          Text(`编辑当前槽位 (${this.selectedSlotIndex + 1}/${this.currentScene().slots.length})`)
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text2)
            .fontFeature('"tnum" 1')
          Blank()
          Button({ type: ButtonType.Normal }) {
            StudioGlyph({ name: 'arrow-left', glyphSize: 13, color: this.selectedSlotIndex > 0 ? this.theme().text2 : this.theme().text3 })
          }
          .width(28)
          .height(26)
          .backgroundColor(this.theme().card)
          .border({ width: 0.7, color: this.theme().border })
          .borderRadius(7)
          .enabled(this.selectedSlotIndex > 0)
          .opacity(this.selectedSlotIndex > 0 ? 1 : 0.4)
          .accessibilityText('前移槽位')
          .onClick(() => this.handleMoveSlot(-1))

          Button({ type: ButtonType.Normal }) {
            StudioGlyph({ name: 'arrow-right', glyphSize: 13, color: this.selectedSlotIndex < this.currentScene().slots.length - 1 ? this.theme().text2 : this.theme().text3 })
          }
          .width(28)
          .height(26)
          .backgroundColor(this.theme().card)
          .border({ width: 0.7, color: this.theme().border })
          .borderRadius(7)
          .enabled(this.selectedSlotIndex < this.currentScene().slots.length - 1)
          .opacity(this.selectedSlotIndex < this.currentScene().slots.length - 1 ? 1 : 0.4)
          .accessibilityText('后移槽位')
          .onClick(() => this.handleMoveSlot(1))

          if (this.currentScene().slots.length > TOUCH_BAR_MIN_SLOTS) {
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
            .onClick(() => this.handleRemoveSlot())
          }
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        // Label input
        TextInput({ text: this.labelDraft, placeholder: '按钮名称（1–8 字，如：命令面板、运行）' })
          .maxLength(TOUCH_BAR_MAX_LABEL_LEN)
          .enterKeyType(EnterKeyType.Done)
          .height(38)
          .fontSize(14)
          .fontColor(this.theme().text)
          .placeholderColor(this.theme().text3)
          .backgroundColor(this.theme().card)
          .border({ width: 0.7, color: this.theme().divider })
          .borderRadius(9)
          .width('100%')
          .onChange((val: string) => {
            this.labelDraft = val;
            this.labelDirty = true;
            this.scheduleLabelCommit();
          })
          .onEditChange((isEditing: boolean) => {
            if (!isEditing) {
              this.flushPendingDrafts();
            }
          })
          .onSubmit(() => this.flushPendingDrafts())

        // Accent color
        Column({ space: 6 }) {
          Text('强调色')
            .fontSize(11)
            .fontColor(this.theme().text3)
          Flex({ wrap: FlexWrap.Wrap }) {
            ForEach(ACCENT_STYLES, (st: AccentColorStyle) => {
              Button({ type: ButtonType.Normal }) {
                Row({ space: 5 }) {
                  Row()
                    .width(8)
                    .height(8)
                    .borderRadius(4)
                    .backgroundColor(st.dot)
                  Text(st.label)
                    .fontSize(11)
                    .fontWeight(this.currentSlot().accentColor === st.id ? FontWeight.Medium : FontWeight.Normal)
                    .fontColor(this.currentSlot().accentColor === st.id ? this.theme().text : this.theme().text2)
                }
              }
              .height(28)
              .padding({ left: 9, right: 10 })
              .margin({ right: 6, bottom: 6 })
              .borderRadius(8)
              .backgroundColor(this.currentSlot().accentColor === st.id
                ? this.accentBg(st.id, true)
                : this.theme().card)
              .border({
                width: this.currentSlot().accentColor === st.id ? 1.1 : 0.7,
                color: this.currentSlot().accentColor === st.id
                  ? (st.id === 'neutral' ? this.theme().primary : st.dot)
                  : this.theme().border
              })
              .onClick(() => {
                this.mutateSelectedSlot((slot: TouchBarSlot) => {
                  slot.accentColor = st.id;
                });
              })
            }, (st: AccentColorStyle) => `accent_${st.id}_${this.currentSlot().accentColor === st.id ? 1 : 0}_${this.themeKey()}`)
          }
          .width('100%')
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)

        // Icon whitelist
        Column({ space: 6 }) {
          Text('图标（可选）')
            .fontSize(11)
            .fontColor(this.theme().text3)
          Flex({ wrap: FlexWrap.Wrap }) {
            ForEach(TOUCH_BAR_ICON_WHITELIST, (iconName: string) => {
              Button({ type: ButtonType.Normal }) {
                if (iconName.length === 0) {
                  Text('无')
                    .fontSize(11)
                    .fontColor(this.currentSlot().icon === '' ? this.theme().onPrimary : this.theme().text2)
                } else {
                  StudioGlyph({
                    name: iconName,
                    glyphSize: 14,
                    color: this.currentSlot().icon === iconName ? this.theme().onPrimary : this.theme().text2
                  })
                }
              }
              .width(30)
              .height(28)
              .padding(0)
              .margin({ right: 5, bottom: 5 })
              .borderRadius(7)
              .backgroundColor(this.currentSlot().icon === iconName ? this.theme().primary : this.theme().card)
              .border({
                width: 0.7,
                color: this.currentSlot().icon === iconName ? this.theme().primary : this.theme().border
              })
              .onClick(() => {
                this.mutateSelectedSlot((slot: TouchBarSlot) => {
                  slot.icon = iconName;
                });
              })
            }, (iconName: string) => `icon_${iconName}_${this.currentSlot().icon === iconName ? 1 : 0}_${this.themeKey()}`)
          }
          .width('100%')
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)

        // Action type segmented bar
        Row({ space: 4 }) {
          ForEach(ACTION_TYPE_OPTIONS, (opt: ActionTypeOption) => {
            Button(opt.label, { type: ButtonType.Normal })
              .height(30)
              .layoutWeight(1)
              .fontSize(11.5)
              .fontWeight(this.currentSlot().actionType === opt.type ? FontWeight.Medium : FontWeight.Normal)
              .fontColor(this.currentSlot().actionType === opt.type ? this.theme().onPrimary : this.theme().text2)
              .backgroundColor(this.currentSlot().actionType === opt.type ? this.theme().primary : Color.Transparent)
              .borderRadius(8)
              .animation(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.24, 1.0))
              .onClick(() => {
                this.flushPendingDrafts();
                this.mutateSelectedSlot((slot: TouchBarSlot) => {
                  slot.actionType = opt.type;
                  if (opt.type === 'shortcut' && slot.hidUsage === 0) {
                    slot.hidUsage = 0x06;
                    slot.usePrimaryMod = true;
                  }
                });
              })
          }, (opt: ActionTypeOption) => `${opt.type}_${this.currentSlot().actionType === opt.type ? 1 : 0}_${this.themeKey()}`)
        }
        .width('100%')
        .padding(3)
        .borderRadius(10)
        .backgroundColor(this.theme().card)
        .border({ width: 0.7, color: this.theme().divider })

        // Action-specific configuration
        if (this.currentSlot().actionType === 'shortcut') {
          Column({ space: 8 }) {
            Text(`当前动作：${formatSlotHint(this.currentSlot(), this.isMac)}`)
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().primaryDeep)

            Flex({ wrap: FlexWrap.Wrap }) {
              ShortcutModifierChip({
                label: `主${this.isMac ? '⌘' : 'Ctrl'}`,
                selected: this.currentSlot().usePrimaryMod,
                useCardBackground: true,
                onToggle: () => {
                  this.mutateSelectedSlot((slot: TouchBarSlot) => {
                    slot.usePrimaryMod = !slot.usePrimaryMod;
                    slot.winOverride = undefined;
                  });
                }
              })
              ShortcutModifierChip({
                label: 'Ctrl',
                selected: (this.currentSlot().modMask & HID_MOD_CTRL) !== 0,
                useCardBackground: true,
                onToggle: () => {
                  this.mutateSelectedSlot((slot: TouchBarSlot) => {
                    slot.modMask ^= HID_MOD_CTRL;
                    slot.winOverride = undefined;
                  });
                }
              })
              ShortcutModifierChip({
                label: 'Shift',
                selected: (this.currentSlot().modMask & HID_MOD_SHIFT) !== 0,
                useCardBackground: true,
                onToggle: () => {
                  this.mutateSelectedSlot((slot: TouchBarSlot) => {
                    slot.modMask ^= HID_MOD_SHIFT;
                    slot.winOverride = undefined;
                  });
                }
              })
              ShortcutModifierChip({
                label: this.isMac ? 'Opt' : 'Alt',
                selected: (this.currentSlot().modMask & HID_MOD_ALT) !== 0,
                useCardBackground: true,
                onToggle: () => {
                  this.mutateSelectedSlot((slot: TouchBarSlot) => {
                    slot.modMask ^= HID_MOD_ALT;
                    slot.winOverride = undefined;
                  });
                }
              })
              ShortcutModifierChip({
                label: this.isMac ? 'Cmd' : 'Win',
                selected: (this.currentSlot().modMask & HID_MOD_META) !== 0,
                useCardBackground: true,
                onToggle: () => {
                  this.mutateSelectedSlot((slot: TouchBarSlot) => {
                    slot.modMask ^= HID_MOD_META;
                    slot.winOverride = undefined;
                  });
                }
              })
            }
            .width('100%')

            ForEach(EXPRESS_KEY_PICKER_GROUPS, (group: ExpressKeyChoiceGroup) => {
              Column({ space: 5 }) {
                Text(group.title)
                  .fontSize(10.5)
                  .fontColor(this.theme().text3)
                Flex({ wrap: FlexWrap.Wrap }) {
                  ForEach(group.choices, (choice: ExpressKeyChoice) => {
                    Button(this.choiceDisplayLabel(choice), { type: ButtonType.Normal })
                      .height(26)
                      .constraintSize({ minWidth: 34 })
                      .padding({ left: 8, right: 8 })
                      .margin({ right: 5, bottom: 5 })
                      .fontSize(10.5)
                      .fontWeight(this.currentSlot().hidUsage === choice.usage ? FontWeight.Medium : FontWeight.Normal)
                      .fontColor(this.currentSlot().hidUsage === choice.usage ? this.theme().onPrimary : this.theme().text2)
                      .backgroundColor(this.currentSlot().hidUsage === choice.usage ? this.theme().primary : this.theme().card)
                      .border({
                        width: 0.6,
                        color: this.currentSlot().hidUsage === choice.usage ? this.theme().primary : this.theme().border
                      })
                      .borderRadius(6)
                      .onClick(() => {
                        this.mutateSelectedSlot((slot: TouchBarSlot) => {
                          slot.hidUsage = choice.usage;
                          slot.winOverride = undefined;
                        });
                      })
                  }, (choice: ExpressKeyChoice) => `${group.id}_${choice.usage}_${this.currentSlot().hidUsage === choice.usage ? 1 : 0}_${this.themeKey()}`)
                }
                .width('100%')
              }
              .width('100%')
              .alignItems(HorizontalAlign.Start)
            }, (group: ExpressKeyChoiceGroup) => `${group.id}_${this.themeKey()}`)
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)
        } else if (this.currentSlot().actionType === 'system_action') {
          Column({ space: 6 }) {
            Text('系统语义动作（7 项安全白名单）')
              .fontSize(11)
              .fontColor(this.theme().text3)
            Flex({ wrap: FlexWrap.Wrap }) {
              ForEach(TOUCH_BAR_ALLOWED_SYSTEM_ACTIONS, (kind: number) => {
                Button(systemActionLabel(kind), { type: ButtonType.Normal })
                  .height(30)
                  .padding({ left: 11, right: 11 })
                  .margin({ right: 6, bottom: 6 })
                  .fontSize(11.5)
                  .fontWeight(this.currentSlot().systemActionKind === kind ? FontWeight.Medium : FontWeight.Normal)
                  .fontColor(this.currentSlot().systemActionKind === kind ? this.theme().onPrimary : this.theme().text2)
                  .backgroundColor(this.currentSlot().systemActionKind === kind ? this.theme().primary : this.theme().card)
                  .border({
                    width: 0.7,
                    color: this.currentSlot().systemActionKind === kind ? this.theme().primary : this.theme().border
                  })
                  .borderRadius(8)
                  .onClick(() => {
                    this.mutateSelectedSlot((slot: TouchBarSlot) => {
                      slot.systemActionKind = kind;
                    });
                  })
              }, (kind: number) => `sys_${kind}_${this.currentSlot().systemActionKind === kind ? 1 : 0}_${this.themeKey()}`)
            }
            .width('100%')
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)
        } else if (this.currentSlot().actionType === 'text_snippet') {
          Column({ space: 8 }) {
            Row() {
              Text('短文本内容（写入电脑剪贴板）')
                .fontSize(11)
                .fontColor(this.theme().text3)
              Blank()
              Text(`${utf8ByteLength(this.snippetDraft)} / ${TOUCH_BAR_MAX_TEXT_SNIPPET_UTF8_BYTES} B`)
                .fontSize(10.5)
                .fontFeature('"tnum" 1')
                .fontColor(this.theme().primaryDeep)
            }
            .width('100%')

            TextArea({ text: this.snippetDraft, placeholder: '输入要发送到电脑剪贴板的常用文本…' })
              .height(74)
              .width('100%')
              .fontSize(13)
              .fontColor(this.theme().text)
              .placeholderColor(this.theme().text3)
              .backgroundColor(this.theme().card)
              .border({ width: 0.7, color: this.theme().divider })
              .borderRadius(9)
              .onChange((val: string) => {
                const safe: string = truncateUtf8Bytes(val, TOUCH_BAR_MAX_TEXT_SNIPPET_UTF8_BYTES);
                this.snippetDraft = safe;
                this.snippetDirty = true;
                this.scheduleSnippetCommit();
              })
              .onEditChange((isEditing: boolean) => {
                if (!isEditing) {
                  this.flushPendingDrafts();
                }
              })

            Row() {
              Column({ space: 2 }) {
                Text('发送后自动粘贴')
                  .fontSize(12)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.theme().text)
                Text(`写入剪贴板约 80ms 后自动触发 ${this.isMac ? '⌘V' : 'Ctrl+V'}`)
                  .fontSize(10.5)
                  .fontColor(this.theme().text3)
              }
              .alignItems(HorizontalAlign.Start)
              .layoutWeight(1)

              Toggle({ type: ToggleType.Switch, isOn: this.currentSlot().autoPaste })
                .selectedColor(this.theme().primary)
                .onChange((isOn: boolean) => {
                  this.mutateSelectedSlot((slot: TouchBarSlot) => {
                    slot.autoPaste = isOn;
                  });
                })
            }
            .width('100%')
            .padding({ top: 2 })
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)
        } else {
          Column({ space: 8 }) {
            Text('选择按住 / 锁定的修饰键')
              .fontSize(11)
              .fontColor(this.theme().text3)

            Flex({ wrap: FlexWrap.Wrap }) {
              ForEach(MODIFIER_HOLD_OPTIONS, (opt: ModifierHoldOption) => {
                Button(this.modifierOptionLabel(opt), { type: ButtonType.Normal })
                  .height(30)
                  .padding({ left: 11, right: 11 })
                  .margin({ right: 6, bottom: 6 })
                  .fontSize(11.5)
                  .fontWeight(this.isModifierOptionSelected(this.currentSlot(), opt) ? FontWeight.Medium : FontWeight.Normal)
                  .fontColor(this.isModifierOptionSelected(this.currentSlot(), opt) ? this.theme().onPrimary : this.theme().text2)
                  .backgroundColor(this.isModifierOptionSelected(this.currentSlot(), opt) ? this.theme().primary : this.theme().card)
                  .border({
                    width: 0.7,
                    color: this.isModifierOptionSelected(this.currentSlot(), opt) ? this.theme().primary : this.theme().border
                  })
                  .borderRadius(8)
                  .onClick(() => {
                    this.mutateSelectedSlot((slot: TouchBarSlot) => {
                      slot.usePrimaryMod = opt.usePrimaryMod;
                      if (!opt.usePrimaryMod) {
                        slot.modifierUsage = opt.usage;
                      }
                    });
                  })
              }, (opt: ModifierHoldOption) => `mod_${opt.id}_${this.isModifierOptionSelected(this.currentSlot(), opt) ? 1 : 0}_${this.themeKey()}`)
            }
            .width('100%')

            Row({ space: 8 }) {
              StudioGlyph({ name: 'info', glyphSize: 14, color: this.theme().primaryDeep })
              Text('短按 (<260ms) 切换锁定态，再点释放；长按 (≥260ms) 松手即释放。断连、退后台或切场景时自动释放防卡键。')
                .fontSize(11)
                .fontColor(this.theme().text2)
                .layoutWeight(1)
            }
            .width('100%')
            .padding(10)
            .borderRadius(10)
            .backgroundColor(this.theme().primarySoft)
            .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x45) })
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)
        }
      }
      .width('100%')
      .padding(12)
      .backgroundColor(this.theme().well)
      .border({ width: 0.7, color: this.theme().divider })
      .borderRadius(12)
      .alignItems(HorizontalAlign.Start)
    }
    .width('100%')
  }

  build() {
    Stack({ alignContent: Alignment.Center }) {
      // Backdrop scrim (matches VibeCodingEditorModal)
      Column()
        .width('100%')
        .height('100%')
        .backgroundColor('#730A0C12')
        .hitTestBehavior(HitTestMode.Block)
        .transition(backdropScrimTransition(this.effectiveReduceMotion()))
        .onClick(() => this.closeModal())

      // Modal card (matches VibeCodingEditorModal)
      Column({ space: 10 }) {
        // Header
        Row({ space: 8 }) {
          Text('Touch Bar 设置')
            .fontSize(15.5)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.theme().text)

          if (!this.isPhone) {
            Text(this.isMac ? 'macOS (⌘)' : 'Windows (Ctrl)')
              .fontSize(10.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().primaryDeep)
              .padding({ left: 8, right: 8, top: 3, bottom: 3 })
              .borderRadius(6)
              .backgroundColor(this.theme().primarySoft)
          }

          Blank()

          Button({ type: ButtonType.Normal }) {
            StudioGlyph({ name: 'close', glyphSize: 16, color: this.theme().text2 })
          }
          .width(34)
          .height(34)
          .backgroundColor(this.theme().well)
          .borderRadius(10)
          .accessibilityText('关闭设置')
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
          .onClick(() => this.closeModal())
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        // Segmented tabs (matches VibeCodingEditorModal)
        Row({ space: 4 }) {
          Button('场景与绑定', { type: ButtonType.Normal })
            .height(32)
            .layoutWeight(1)
            .fontSize(12.5)
            .fontWeight(this.tab === 'scene' ? FontWeight.Medium : FontWeight.Normal)
            .fontColor(this.tab === 'scene' ? this.theme().onPrimary : this.theme().text2)
            .backgroundColor(this.tab === 'scene' ? this.theme().primary : Color.Transparent)
            .borderRadius(8)
            .onClick(() => { this.tab = 'scene'; })

          Button(`槽位与动作 (${this.currentScene().slots.length})`, { type: ButtonType.Normal })
            .height(32)
            .layoutWeight(1)
            .fontSize(12.5)
            .fontWeight(this.tab === 'slot' ? FontWeight.Medium : FontWeight.Normal)
            .fontColor(this.tab === 'slot' ? this.theme().onPrimary : this.theme().text2)
            .backgroundColor(this.tab === 'slot' ? this.theme().primary : Color.Transparent)
            .borderRadius(8)
            .onClick(() => { this.tab = 'slot'; })
        }
        .width('100%')
        .padding(3)
        .backgroundColor(this.theme().well)
        .border({ width: 0.7, color: this.theme().divider })
        .borderRadius(10)

        Scroll() {
          if (this.tab === 'scene') {
            this.sceneSettingsTab()
          } else {
            this.slotSettingsTab()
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
