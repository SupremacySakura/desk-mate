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
  REDUCE_MOTION_STORAGE_KEY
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
import { USER_REDUCE_MOTION_STORAGE_KEY } from '../deskmate/ThemeTokens';

interface ActionTypeOption {
  type: TouchBarActionType;
  label: string;
}

interface AccentColorStyle {
  id: TouchBarAccentColor;
  label: string;
  dot: string;
  bg: string;
  border: string;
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
  { id: 'neutral', label: '深灰', dot: '#8D96A8', bg: '#1D222D', border: '#30FFFFFF' },
  { id: 'cobalt', label: '钴蓝', dot: '#3D82FF', bg: '#263D82FF', border: '#753D82FF' },
  { id: 'amber', label: '琥珀', dot: '#FFB020', bg: '#26FFB020', border: '#75FFB020' },
  { id: 'emerald', label: '翠绿', dot: '#36CF8E', bg: '#2636CF8E', border: '#7536CF8E' },
  { id: 'violet', label: '紫罗兰', dot: '#8C6BFF', bg: '#268C6BFF', border: '#758C6BFF' },
  { id: 'coral', label: '珊瑚红', dot: '#FF5C77', bg: '#26FF5C77', border: '#75FF5C77' }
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

  private effectiveReduceMotion(): boolean {
    return this.reduceMotion || this.userReduceMotion;
  }

  onChangeConfig: (next: TouchBarConfig) => void = () => {};
  onClose: () => void = () => {};

  @State private selectedSceneId: string = '';
  @State private selectedSlotIndex: number = 0;
  @State private phoneTab: 'scene' | 'slot' = 'slot';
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
    this.syncDraftsFromCurrent();
  }

  aboutToDisappear(): void {
    this.flushPendingDrafts();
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
  private scenePane() {
    Column({ space: 10 }) {
      Row({ space: 6 }) {
        Text(`场景列表 (${this.config.scenes.length}/${TOUCH_BAR_MAX_SCENES})`)
          .fontSize(12)
          .fontWeight(FontWeight.Medium)
          .fontColor('#A8B1C2')
          .fontFeature('"tnum" 1')
          .layoutWeight(1)

        Button('+ 新建', { type: ButtonType.Normal })
          .height(26)
          .padding({ left: 9, right: 9 })
          .fontSize(11)
          .fontWeight(FontWeight.Medium)
          .fontColor('#FFFFFF')
          .backgroundColor('#2E7BFF')
          .borderRadius(7)
          .enabled(this.config.scenes.length < TOUCH_BAR_MAX_SCENES)
          .opacity(this.config.scenes.length < TOUCH_BAR_MAX_SCENES ? 1 : 0.45)
          .onClick(() => this.handleCreateScene())

        Button('复制', { type: ButtonType.Normal })
          .height(26)
          .padding({ left: 8, right: 8 })
          .fontSize(11)
          .fontColor('#D4DCEB')
          .backgroundColor('#1C2230')
          .border({ width: 0.6, color: '#18FFFFFF' })
          .borderRadius(7)
          .enabled(this.config.scenes.length < TOUCH_BAR_MAX_SCENES)
          .opacity(this.config.scenes.length < TOUCH_BAR_MAX_SCENES ? 1 : 0.45)
          .onClick(() => this.handleDuplicateScene())
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)

      Scroll() {
        Column({ space: 8 }) {
          // Scene list cards
          Column({ space: 5 }) {
            ForEach(this.config.scenes, (scene: TouchBarScene) => {
              Row({ space: 8 }) {
                Column({ space: 2 }) {
                  Row({ space: 5 }) {
                    Text(scene.name)
                      .fontSize(12.5)
                      .fontWeight(scene.id === this.selectedSceneId ? FontWeight.Medium : FontWeight.Normal)
                      .fontColor(scene.id === this.selectedSceneId ? '#FFFFFF' : '#DCE2EE')
                      .maxLines(1)
                      .textOverflow({ overflow: TextOverflow.Ellipsis })
                    if (this.config.pinnedSceneId === scene.id) {
                      Text('已钉选')
                        .fontSize(9.5)
                        .fontColor('#FCD34D')
                        .padding({ left: 5, right: 5, top: 1, bottom: 1 })
                        .borderRadius(4)
                        .backgroundColor('#28FFB020')
                    } else if (this.config.defaultSceneId === scene.id) {
                      Text('默认')
                        .fontSize(9.5)
                        .fontColor('#93C5FD')
                        .padding({ left: 5, right: 5, top: 1, bottom: 1 })
                        .borderRadius(4)
                        .backgroundColor('#243D82FF')
                    }
                  }
                  Text(`${scene.slots.length} 个槽位 · ${scene.isBuiltIn ? '内置' : '自定义'}${scene.autoMatchAppIds.length > 0 ? ` · ${scene.autoMatchAppIds.length} 应用` : ''}`)
                    .fontSize(10)
                    .fontColor('#858E9F')
                    .fontFeature('"tnum" 1')
                }
                .alignItems(HorizontalAlign.Start)
                .layoutWeight(1)
              }
              .width('100%')
              .padding({ left: 10, right: 10, top: 8, bottom: 8 })
              .borderRadius(10)
              .backgroundColor(scene.id === this.selectedSceneId ? '#1E2C45' : '#171B24')
              .border({
                width: 0.7,
                color: scene.id === this.selectedSceneId ? '#665C92FF' : '#12FFFFFF'
              })
              .onClick(() => this.selectScene(scene.id))
            }, (scene: TouchBarScene) => `${scene.id}_${scene.name}_${scene.slots.length}_${scene.autoMatchAppIds.length}_${this.config.pinnedSceneId === scene.id ? 1 : 0}_${this.config.defaultSceneId === scene.id ? 1 : 0}_${this.selectedSceneId === scene.id ? 1 : 0}`)
          }
          .width('100%')

          // Scene operations bar
          Row({ space: 6 }) {
            Button('重命名', { type: ButtonType.Normal })
              .height(26)
              .padding({ left: 9, right: 9 })
              .fontSize(11)
              .fontColor('#DCE2EE')
              .backgroundColor(this.renamingScene ? '#243659' : '#1C2230')
              .border({ width: 0.6, color: '#18FFFFFF' })
              .borderRadius(7)
              .onClick(() => {
                this.confirmDeleteScene = false;
                this.confirmResetMenu = false;
                this.sceneNameDraft = this.currentScene().name;
                this.renamingScene = !this.renamingScene;
              })

            Button(this.config.defaultSceneId === this.currentScene().id ? '当前默认' : '设为默认', { type: ButtonType.Normal })
              .height(26)
              .padding({ left: 9, right: 9 })
              .fontSize(11)
              .fontColor(this.config.defaultSceneId === this.currentScene().id ? '#93C5FD' : '#DCE2EE')
              .backgroundColor('#1C2230')
              .border({ width: 0.6, color: '#18FFFFFF' })
              .borderRadius(7)
              .enabled(this.config.defaultSceneId !== this.currentScene().id)
              .onClick(() => {
                const next: TouchBarConfig = cloneTouchBarConfig(this.config);
                next.defaultSceneId = this.currentScene().id;
                this.onChangeConfig(next);
              })

            if (!this.currentScene().isBuiltIn && this.config.scenes.length > 1) {
              Button('删除', { type: ButtonType.Normal })
                .height(26)
                .padding({ left: 9, right: 9 })
                .fontSize(11)
                .fontColor('#F8717D')
                .backgroundColor(this.confirmDeleteScene ? '#331B20' : '#1C2230')
                .border({ width: 0.6, color: '#40F8717D' })
                .borderRadius(7)
                .onClick(() => {
                  this.renamingScene = false;
                  this.confirmResetMenu = false;
                  this.confirmDeleteScene = !this.confirmDeleteScene;
                })
            }

            Button('重置', { type: ButtonType.Normal })
              .height(26)
              .padding({ left: 9, right: 9 })
              .fontSize(11)
              .fontColor('#FCD34D')
              .backgroundColor(this.confirmResetMenu ? '#2D2415' : '#1C2230')
              .border({ width: 0.6, color: '#40FFB020' })
              .borderRadius(7)
              .onClick(() => {
                this.renamingScene = false;
                this.confirmDeleteScene = false;
                this.confirmResetMenu = !this.confirmResetMenu;
              })
          }
          .width('100%')

          if (this.renamingScene) {
            Row({ space: 6 }) {
              TextInput({ text: this.sceneNameDraft, placeholder: '输入场景名称（≤16字）' })
                .maxLength(TOUCH_BAR_MAX_SCENE_NAME_LEN)
                .fontSize(12)
                .fontColor('#FFFFFF')
                .placeholderColor('#6E778A')
                .backgroundColor('#0D1017')
                .border({ width: 0.6, color: '#38FFFFFF' })
                .borderRadius(8)
                .height(30)
                .layoutWeight(1)
                .onChange((val: string) => {
                  this.sceneNameDraft = val;
                })
                .onSubmit(() => this.handleSaveRename())
              Button('保存', { type: ButtonType.Normal })
                .height(28)
                .padding({ left: 10, right: 10 })
                .fontSize(11.5)
                .fontColor('#FFFFFF')
                .backgroundColor('#2E7BFF')
                .borderRadius(7)
                .onClick(() => this.handleSaveRename())
            }
            .width('100%')
            .transition(panelExpandTransition(this.effectiveReduceMotion(), -4, 0.24, false))
          }

          if (this.confirmDeleteScene && !this.currentScene().isBuiltIn) {
            Row({ space: 6 }) {
              Text(`确认删除「${this.currentScene().name}」？`)
                .fontSize(11.5)
                .fontColor('#FCA5A5')
                .layoutWeight(1)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
              Button('确认删除', { type: ButtonType.Normal })
                .height(26)
                .padding({ left: 10, right: 10 })
                .fontSize(11)
                .fontColor('#FFFFFF')
                .backgroundColor('#D93B4B')
                .borderRadius(7)
                .onClick(() => this.handleDeleteScene())
            }
            .width('100%')
            .padding(8)
            .borderRadius(9)
            .backgroundColor('#2D171C')
            .border({ width: 0.6, color: '#55F8717D' })
          }

          if (this.confirmResetMenu) {
            Column({ space: 6 }) {
              Text('恢复默认预设：')
                .fontSize(11)
                .fontColor('#FCD34D')
              Row({ space: 6 }) {
                if (this.currentScene().isBuiltIn) {
                  Button(`重置「${this.currentScene().name}」`, { type: ButtonType.Normal })
                    .height(26)
                    .padding({ left: 9, right: 9 })
                    .fontSize(11)
                    .fontColor('#FFFFFF')
                    .backgroundColor('#2E7BFF')
                    .borderRadius(7)
                    .onClick(() => this.handleResetCurrentBuiltIn())
                }
                Button('全部恢复默认', { type: ButtonType.Normal })
                  .height(26)
                  .padding({ left: 9, right: 9 })
                  .fontSize(11)
                  .fontColor('#FCD34D')
                  .backgroundColor('#2D2415')
                  .border({ width: 0.6, color: '#55FFB020' })
                  .borderRadius(7)
                  .onClick(() => this.handleResetAllDefaults())
              }
            }
            .width('100%')
            .padding(8)
            .borderRadius(9)
            .backgroundColor('#231D14')
            .border({ width: 0.6, color: '#55FFB020' })
            .alignItems(HorizontalAlign.Start)
          }

          // Scene behavior toggles
          Column({ space: 6 }) {
            Row({ space: 8 }) {
              Text('钉选此场景（暂停自动切换）')
                .fontSize(11.5)
                .fontColor('#DCE2EE')
                .layoutWeight(1)
              Toggle({ type: ToggleType.Switch, isOn: this.config.pinnedSceneId === this.currentScene().id })
                .selectedColor('#FFB020')
                .onChange((isOn: boolean) => {
                  const next: TouchBarConfig = cloneTouchBarConfig(this.config);
                  next.pinnedSceneId = isOn ? this.currentScene().id : '';
                  this.onChangeConfig(next);
                })
            }
            .width('100%')

            Row({ space: 8 }) {
              Text('参与前台应用自动匹配')
                .fontSize(11.5)
                .fontColor('#DCE2EE')
                .layoutWeight(1)
              Toggle({ type: ToggleType.Switch, isOn: this.currentScene().autoSwitchEnabled })
                .selectedColor('#2E7BFF')
                .onChange((isOn: boolean) => {
                  this.mutateSelectedScene((scene: TouchBarScene) => {
                    scene.autoSwitchEnabled = isOn;
                  });
                })
            }
            .width('100%')

            Row({ space: 8 }) {
              Text('专属绑定应用优先于歌词胶囊')
                .fontSize(11.5)
                .fontColor('#DCE2EE')
                .layoutWeight(1)
              Toggle({ type: ToggleType.Switch, isOn: this.config.preferAppSceneOverLyrics })
                .selectedColor('#2E7BFF')
                .onChange((isOn: boolean) => {
                  const next: TouchBarConfig = cloneTouchBarConfig(this.config);
                  next.preferAppSceneOverLyrics = isOn;
                  this.onChangeConfig(next);
                })
            }
            .width('100%')
          }
          .width('100%')
          .padding(10)
          .borderRadius(10)
          .backgroundColor('#161A23')
          .border({ width: 0.6, color: '#12FFFFFF' })

          // App binding section
          Column({ space: 7 }) {
            Text('应用绑定（精确匹配优先于分类）')
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor('#A8B1C2')

            if (this.foregroundAppId.trim().length > 0) {
              Row({ space: 6 }) {
                Column({ space: 1 }) {
                  Text(`当前前台：${this.foregroundAppName.length > 0 ? this.foregroundAppName : this.foregroundAppId}`)
                    .fontSize(11.5)
                    .fontColor('#FFFFFF')
                    .maxLines(1)
                    .textOverflow({ overflow: TextOverflow.Ellipsis })
                  Text(this.foregroundAppId)
                    .fontSize(9.5)
                    .fontColor('#858E9F')
                    .maxLines(1)
                    .textOverflow({ overflow: TextOverflow.Ellipsis })
                }
                .alignItems(HorizontalAlign.Start)
                .layoutWeight(1)

                Button(this.isAppBoundToCurrent(this.foregroundAppId) ? '已绑定' : '绑定到此场景', { type: ButtonType.Normal })
                  .height(26)
                  .padding({ left: 9, right: 9 })
                  .fontSize(11)
                  .fontColor('#FFFFFF')
                  .backgroundColor(this.isAppBoundToCurrent(this.foregroundAppId) ? '#2636CF8E' : '#2E7BFF')
                  .borderRadius(7)
                  .enabled(!this.isAppBoundToCurrent(this.foregroundAppId))
                  .onClick(() => {
                    const next: TouchBarConfig = bindAppIdToScene(this.config, this.currentScene().id, this.foregroundAppId);
                    this.onChangeConfig(next);
                  })
              }
              .width('100%')
              .padding(8)
              .borderRadius(9)
              .backgroundColor('#182338')
              .border({ width: 0.6, color: '#403D82FF' })
            }

            if (this.currentScene().autoMatchAppIds.length > 0) {
              Flex({ wrap: FlexWrap.Wrap }) {
                ForEach(this.currentScene().autoMatchAppIds, (appId: string) => {
                  Button({ type: ButtonType.Normal }) {
                    Text(`${appId} ×`)
                      .fontSize(10.5)
                      .fontColor('#DBEAFE')
                      .maxLines(1)
                  }
                  .height(24)
                  .padding({ left: 8, right: 8 })
                  .margin({ right: 5, bottom: 5 })
                  .borderRadius(999)
                  .backgroundColor('#243D82FF')
                  .border({ width: 0.6, color: '#553D82FF' })
                  .onClick(() => {
                    const next: TouchBarConfig = unbindAppIdFromScene(this.config, this.currentScene().id, appId);
                    this.onChangeConfig(next);
                  })
                }, (appId: string) => `bound_${this.selectedSceneId}_${appId}`)
              }
              .width('100%')
            }

            if (this.recentAppsAvailable().length > 0) {
              Text('最近见过的电脑应用（点击绑定）')
                .fontSize(10.5)
                .fontColor('#7D8596')
              Flex({ wrap: FlexWrap.Wrap }) {
                ForEach(this.recentAppsAvailable(), (rec: TouchBarRecentApp) => {
                  Button({ type: ButtonType.Normal }) {
                    Text(`+ ${rec.appName}`)
                      .fontSize(10.5)
                      .fontColor('#C6CFDE')
                      .maxLines(1)
                  }
                  .height(24)
                  .padding({ left: 8, right: 8 })
                  .margin({ right: 5, bottom: 5 })
                  .borderRadius(999)
                  .backgroundColor('#1C212E')
                  .border({ width: 0.6, color: '#18FFFFFF' })
                  .onClick(() => {
                    const next: TouchBarConfig = bindAppIdToScene(this.config, this.currentScene().id, rec.appId);
                    this.onChangeConfig(next);
                  })
                }, (rec: TouchBarRecentApp) => `recent_${rec.hostOs}_${rec.appId}`)
              }
              .width('100%')
            }

            Text('按应用分类自动匹配')
              .fontSize(10.5)
              .fontColor('#7D8596')
            Flex({ wrap: FlexWrap.Wrap }) {
              ForEach(CATEGORY_INDICES, (cat: number) => {
                Button({ type: ButtonType.Normal }) {
                  Text(appCategoryName(cat))
                    .fontSize(10.5)
                    .fontColor(this.currentScene().autoMatchCategories.indexOf(cat) >= 0 ? '#FFFFFF' : '#AEB7C7')
                }
                .height(25)
                .padding({ left: 9, right: 9 })
                .margin({ right: 5, bottom: 5 })
                .borderRadius(999)
                .backgroundColor(this.currentScene().autoMatchCategories.indexOf(cat) >= 0 ? '#2E7BFF' : '#1C212E')
                .border({
                  width: 0.6,
                  color: this.currentScene().autoMatchCategories.indexOf(cat) >= 0 ? '#78ADFF' : '#18FFFFFF'
                })
                .onClick(() => this.toggleCategory(cat))
              }, (cat: number) => `cat_${this.selectedSceneId}_${cat}_${this.currentScene().autoMatchCategories.indexOf(cat) >= 0 ? 1 : 0}`)
            }
            .width('100%')
          }
          .width('100%')
          .padding(10)
          .borderRadius(10)
          .backgroundColor('#161A23')
          .border({ width: 0.6, color: '#12FFFFFF' })
          .alignItems(HorizontalAlign.Start)
        }
        .width('100%')
        .padding({ bottom: 8 })
      }
      .layoutWeight(1)
      .align(Alignment.Top)
      .scrollBar(BarState.Auto)
    }
    .width(this.isPhone ? '100%' : 284)
    .height('100%')
    .padding(10)
    .borderRadius(14)
    .backgroundColor('#10131A')
    .border({ width: 0.6, color: '#12FFFFFF' })
  }

  @Builder
  private slotEditorPane() {
    Column({ space: 10 }) {
      // Live Touch Bar preview strip
      Column({ space: 6 }) {
        Row({ space: 6 }) {
          Text(`槽位预览 (${this.currentScene().slots.length}/${TOUCH_BAR_MAX_SLOTS})`)
            .fontSize(11.5)
            .fontWeight(FontWeight.Medium)
            .fontColor('#A8B1C2')
            .fontFeature('"tnum" 1')
            .layoutWeight(1)

          Button('+ 添加', { type: ButtonType.Normal })
            .height(25)
            .padding({ left: 9, right: 9 })
            .fontSize(11)
            .fontColor('#FFFFFF')
            .backgroundColor('#2E7BFF')
            .borderRadius(7)
            .enabled(this.currentScene().slots.length < TOUCH_BAR_MAX_SLOTS)
            .opacity(this.currentScene().slots.length < TOUCH_BAR_MAX_SLOTS ? 1 : 0.45)
            .onClick(() => this.handleAddSlot())

          Button('←', { type: ButtonType.Normal })
            .width(26)
            .height(25)
            .padding(0)
            .fontSize(11.5)
            .fontColor('#DCE2EE')
            .backgroundColor('#1C2230')
            .borderRadius(7)
            .enabled(this.selectedSlotIndex > 0)
            .opacity(this.selectedSlotIndex > 0 ? 1 : 0.4)
            .onClick(() => this.handleMoveSlot(-1))

          Button('→', { type: ButtonType.Normal })
            .width(26)
            .height(25)
            .padding(0)
            .fontSize(11.5)
            .fontColor('#DCE2EE')
            .backgroundColor('#1C2230')
            .borderRadius(7)
            .enabled(this.selectedSlotIndex < this.currentScene().slots.length - 1)
            .opacity(this.selectedSlotIndex < this.currentScene().slots.length - 1 ? 1 : 0.4)
            .onClick(() => this.handleMoveSlot(1))

          Button('删除', { type: ButtonType.Normal })
            .height(25)
            .padding({ left: 8, right: 8 })
            .fontSize(11)
            .fontColor('#F8717D')
            .backgroundColor('#1C2230')
            .borderRadius(7)
            .enabled(this.currentScene().slots.length > TOUCH_BAR_MIN_SLOTS)
            .opacity(this.currentScene().slots.length > TOUCH_BAR_MIN_SLOTS ? 1 : 0.4)
            .onClick(() => this.handleRemoveSlot())
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        Scroll() {
          Row({ space: 6 }) {
            ForEach(this.currentScene().slots, (slot: TouchBarSlot, idx: number) => {
              Button({ type: ButtonType.Normal }) {
                Row({ space: 4 }) {
                  if (slot.icon.length > 0) {
                    StudioGlyph({
                      name: slot.icon,
                      glyphSize: 12,
                      color: accentStyleFor(slot.accentColor).dot
                    })
                  }
                  Text(slot.label)
                    .fontSize(11)
                    .fontWeight(FontWeight.Medium)
                    .fontColor('#FFFFFF')
                    .maxLines(1)
                  Text(formatSlotHint(slot, this.isMac))
                    .fontSize(9.5)
                    .fontColor('#9AA7BF')
                    .maxLines(1)
                }
                .alignItems(VerticalAlign.Center)
              }
              .height(32)
              .padding({ left: 10, right: 10 })
              .borderRadius(8)
              .backgroundColor(idx === this.selectedSlotIndex ? '#2A4270' : accentStyleFor(slot.accentColor).bg)
              .border({
                width: idx === this.selectedSlotIndex ? 1.4 : 0.7,
                color: idx === this.selectedSlotIndex ? '#84B5FF' : accentStyleFor(slot.accentColor).border
              })
              .onClick(() => this.selectSlot(idx))
            }, (slot: TouchBarSlot, idx: number) => `${this.selectedSceneId}_slot_${idx}_${slot.id}_${slot.label}_${slot.icon}_${slot.accentColor}_${slot.actionType}_${slot.usePrimaryMod ? 1 : 0}_${slot.modMask}_${slot.hidUsage}_${slot.systemActionKind}_${slot.autoPaste ? 1 : 0}_${slot.modifierUsage}_${this.selectedSlotIndex === idx ? 1 : 0}`)
          }
        }
        .scrollable(ScrollDirection.Horizontal)
        .scrollBar(BarState.Off)
        .width('100%')
        .height(36)
      }
      .width('100%')
      .padding(8)
      .borderRadius(11)
      .backgroundColor('#0B0E14')
      .border({ width: 0.6, color: '#18FFFFFF' })

      // Scrollable slot detail configurator
      Scroll() {
        Column({ space: 12 }) {
          // 1. Label
          Column({ space: 5 }) {
            Row() {
              Text('显示标签（1–8 字）')
                .fontSize(11.5)
                .fontWeight(FontWeight.Medium)
                .fontColor('#D6DBE5')
              Blank()
              Text(`当前动作：${formatSlotHint(this.currentSlot(), this.isMac)}`)
                .fontSize(11)
                .fontColor('#8AB4FF')
            }
            .width('100%')

            TextInput({ text: this.labelDraft, placeholder: '例如：命令面板、运行、签收语' })
              .maxLength(TOUCH_BAR_MAX_LABEL_LEN)
              .enterKeyType(EnterKeyType.Done)
              .fontSize(12.5)
              .fontColor('#FFFFFF')
              .placeholderColor('#6E7485')
              .backgroundColor('#0B0E14')
              .border({ width: 0.6, color: '#22FFFFFF' })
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
                  this.flushPendingDrafts();
                }
              })
              .onSubmit(() => this.flushPendingDrafts())
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)

          // 2. Accent color
          Column({ space: 6 }) {
            Text('强调色')
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor('#D6DBE5')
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
                      .fontColor(this.currentSlot().accentColor === st.id ? '#FFFFFF' : '#B9C2D2')
                  }
                }
                .height(28)
                .padding({ left: 9, right: 10 })
                .margin({ right: 6, bottom: 6 })
                .borderRadius(999)
                .backgroundColor(this.currentSlot().accentColor === st.id ? st.bg : '#181C26')
                .border({
                  width: this.currentSlot().accentColor === st.id ? 1.2 : 0.6,
                  color: this.currentSlot().accentColor === st.id ? st.dot : '#16FFFFFF'
                })
                .onClick(() => {
                  this.mutateSelectedSlot((slot: TouchBarSlot) => {
                    slot.accentColor = st.id;
                  });
                })
              }, (st: AccentColorStyle) => `accent_${st.id}_${this.currentSlot().accentColor === st.id ? 1 : 0}`)
            }
            .width('100%')
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)

          // 3. Icon whitelist
          Column({ space: 6 }) {
            Text('图标（可选）')
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor('#D6DBE5')
            Flex({ wrap: FlexWrap.Wrap }) {
              ForEach(TOUCH_BAR_ICON_WHITELIST, (iconName: string) => {
                Button({ type: ButtonType.Normal }) {
                  if (iconName.length === 0) {
                    Text('无')
                      .fontSize(11)
                      .fontColor(this.currentSlot().icon === '' ? '#FFFFFF' : '#AEB7C7')
                  } else {
                    StudioGlyph({
                      name: iconName,
                      glyphSize: 14,
                      color: this.currentSlot().icon === iconName ? '#FFFFFF' : '#B8C2D4'
                    })
                  }
                }
                .width(30)
                .height(28)
                .padding(0)
                .margin({ right: 5, bottom: 5 })
                .borderRadius(7)
                .backgroundColor(this.currentSlot().icon === iconName ? '#2E7BFF' : '#181C26')
                .border({
                  width: 0.6,
                  color: this.currentSlot().icon === iconName ? '#78ADFF' : '#16FFFFFF'
                })
                .onClick(() => {
                  this.mutateSelectedSlot((slot: TouchBarSlot) => {
                    slot.icon = iconName;
                  });
                })
              }, (iconName: string) => `icon_${iconName}_${this.currentSlot().icon === iconName ? 1 : 0}`)
            }
            .width('100%')
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)

          // 4. Action Type
          Column({ space: 6 }) {
            Text('动作类型')
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor('#D6DBE5')
            Row({ space: 4 }) {
              ForEach(ACTION_TYPE_OPTIONS, (opt: ActionTypeOption) => {
                Button({ type: ButtonType.Normal }) {
                  Text(opt.label)
                    .fontSize(11.5)
                    .fontWeight(this.currentSlot().actionType === opt.type ? FontWeight.Medium : FontWeight.Normal)
                    .fontColor(this.currentSlot().actionType === opt.type ? '#FFFFFF' : '#9AA2B2')
                }
                .height(30)
                .layoutWeight(1)
                .borderRadius(8)
                .backgroundColor(this.currentSlot().actionType === opt.type ? '#2E7BFF' : Color.Transparent)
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
              }, (opt: ActionTypeOption) => `${opt.type}_${this.currentSlot().actionType === opt.type ? 1 : 0}`)
            }
            .width('100%')
            .padding(3)
            .borderRadius(10)
            .backgroundColor('#0B0E14')
            .border({ width: 0.6, color: '#14FFFFFF' })
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)

          // 5. Action-specific configuration
          if (this.currentSlot().actionType === 'shortcut') {
            Column({ space: 8 }) {
              Text('修饰键（可多选）')
                .fontSize(11.5)
                .fontWeight(FontWeight.Medium)
                .fontColor('#D6DBE5')
              Flex({ wrap: FlexWrap.Wrap }) {
                Button(`自动主修饰 (${this.isMac ? '⌘' : 'Ctrl'})`, { type: ButtonType.Normal })
                  .height(28)
                  .padding({ left: 10, right: 10 })
                  .margin({ right: 6, bottom: 6 })
                  .fontSize(11.5)
                  .fontColor(this.currentSlot().usePrimaryMod ? '#FFFFFF' : '#C2CAD9')
                  .backgroundColor(this.currentSlot().usePrimaryMod ? '#2E7BFF' : '#1B202C')
                  .borderRadius(999)
                  .onClick(() => {
                    this.mutateSelectedSlot((slot: TouchBarSlot) => {
                      slot.usePrimaryMod = !slot.usePrimaryMod;
                      slot.winOverride = undefined;
                    });
                  })
                Button('Ctrl', { type: ButtonType.Normal })
                  .height(28)
                  .padding({ left: 10, right: 10 })
                  .margin({ right: 6, bottom: 6 })
                  .fontSize(11.5)
                  .fontColor((this.currentSlot().modMask & HID_MOD_CTRL) !== 0 ? '#FFFFFF' : '#C2CAD9')
                  .backgroundColor((this.currentSlot().modMask & HID_MOD_CTRL) !== 0 ? '#2E7BFF' : '#1B202C')
                  .borderRadius(999)
                  .onClick(() => {
                    this.mutateSelectedSlot((slot: TouchBarSlot) => {
                      slot.modMask ^= HID_MOD_CTRL;
                      slot.winOverride = undefined;
                    });
                  })
                Button('Shift', { type: ButtonType.Normal })
                  .height(28)
                  .padding({ left: 10, right: 10 })
                  .margin({ right: 6, bottom: 6 })
                  .fontSize(11.5)
                  .fontColor((this.currentSlot().modMask & HID_MOD_SHIFT) !== 0 ? '#FFFFFF' : '#C2CAD9')
                  .backgroundColor((this.currentSlot().modMask & HID_MOD_SHIFT) !== 0 ? '#2E7BFF' : '#1B202C')
                  .borderRadius(999)
                  .onClick(() => {
                    this.mutateSelectedSlot((slot: TouchBarSlot) => {
                      slot.modMask ^= HID_MOD_SHIFT;
                      slot.winOverride = undefined;
                    });
                  })
                Button(this.isMac ? 'Opt' : 'Alt', { type: ButtonType.Normal })
                  .height(28)
                  .padding({ left: 10, right: 10 })
                  .margin({ right: 6, bottom: 6 })
                  .fontSize(11.5)
                  .fontColor((this.currentSlot().modMask & HID_MOD_ALT) !== 0 ? '#FFFFFF' : '#C2CAD9')
                  .backgroundColor((this.currentSlot().modMask & HID_MOD_ALT) !== 0 ? '#2E7BFF' : '#1B202C')
                  .borderRadius(999)
                  .onClick(() => {
                    this.mutateSelectedSlot((slot: TouchBarSlot) => {
                      slot.modMask ^= HID_MOD_ALT;
                      slot.winOverride = undefined;
                    });
                  })
                Button(this.isMac ? 'Cmd' : 'Win', { type: ButtonType.Normal })
                  .height(28)
                  .padding({ left: 10, right: 10 })
                  .margin({ right: 6, bottom: 6 })
                  .fontSize(11.5)
                  .fontColor((this.currentSlot().modMask & HID_MOD_META) !== 0 ? '#FFFFFF' : '#C2CAD9')
                  .backgroundColor((this.currentSlot().modMask & HID_MOD_META) !== 0 ? '#2E7BFF' : '#1B202C')
                  .borderRadius(999)
                  .onClick(() => {
                    this.mutateSelectedSlot((slot: TouchBarSlot) => {
                      slot.modMask ^= HID_MOD_META;
                      slot.winOverride = undefined;
                    });
                  })
              }
              .width('100%')

              Text('选择主键')
                .fontSize(11.5)
                .fontWeight(FontWeight.Medium)
                .fontColor('#D6DBE5')
              ForEach(EXPRESS_KEY_PICKER_GROUPS, (group: ExpressKeyChoiceGroup) => {
                Column({ space: 5 }) {
                  Text(group.title)
                    .fontSize(10.5)
                    .fontColor('#7D8596')
                  Flex({ wrap: FlexWrap.Wrap }) {
                    ForEach(group.choices, (choice: ExpressKeyChoice) => {
                      Button(this.choiceDisplayLabel(choice), { type: ButtonType.Normal })
                        .height(28)
                        .constraintSize({ minWidth: 36 })
                        .padding({ left: 9, right: 9 })
                        .margin({ right: 5, bottom: 5 })
                        .fontSize(11)
                        .fontColor(this.currentSlot().hidUsage === choice.usage ? '#FFFFFF' : '#CBD1DD')
                        .backgroundColor(this.currentSlot().hidUsage === choice.usage ? '#2E7BFF' : '#1B202C')
                        .border({
                          width: 0.6,
                          color: this.currentSlot().hidUsage === choice.usage ? '#78ADFF' : '#14FFFFFF'
                        })
                        .borderRadius(7)
                        .onClick(() => {
                          this.mutateSelectedSlot((slot: TouchBarSlot) => {
                            slot.hidUsage = choice.usage;
                            slot.winOverride = undefined;
                          });
                        })
                    }, (choice: ExpressKeyChoice) => `${group.id}_${choice.usage}_${this.currentSlot().hidUsage === choice.usage ? 1 : 0}`)
                  }
                  .width('100%')
                }
                .width('100%')
                .alignItems(HorizontalAlign.Start)
              }, (group: ExpressKeyChoiceGroup) => group.id)
            }
            .width('100%')
            .alignItems(HorizontalAlign.Start)
          } else if (this.currentSlot().actionType === 'system_action') {
            Column({ space: 6 }) {
              Text('系统语义动作（7 项安全白名单）')
                .fontSize(11.5)
                .fontWeight(FontWeight.Medium)
                .fontColor('#D6DBE5')
              Flex({ wrap: FlexWrap.Wrap }) {
                ForEach(TOUCH_BAR_ALLOWED_SYSTEM_ACTIONS, (kind: number) => {
                  Button(systemActionLabel(kind), { type: ButtonType.Normal })
                    .height(30)
                    .padding({ left: 11, right: 11 })
                    .margin({ right: 6, bottom: 6 })
                    .fontSize(11.5)
                    .fontColor(this.currentSlot().systemActionKind === kind ? '#FFFFFF' : '#CBD1DD')
                    .backgroundColor(this.currentSlot().systemActionKind === kind ? '#2E7BFF' : '#1B202C')
                    .border({
                      width: 0.6,
                      color: this.currentSlot().systemActionKind === kind ? '#78ADFF' : '#16FFFFFF'
                    })
                    .borderRadius(8)
                    .onClick(() => {
                      this.mutateSelectedSlot((slot: TouchBarSlot) => {
                        slot.systemActionKind = kind;
                      });
                    })
                }, (kind: number) => `sys_${kind}_${this.currentSlot().systemActionKind === kind ? 1 : 0}`)
              }
              .width('100%')
            }
            .width('100%')
            .alignItems(HorizontalAlign.Start)
          } else if (this.currentSlot().actionType === 'text_snippet') {
            Column({ space: 8 }) {
              Row() {
                Text('短文本内容（写入电脑剪贴板）')
                  .fontSize(11.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor('#D6DBE5')
                Blank()
                Text(`${utf8ByteLength(this.snippetDraft)} / ${TOUCH_BAR_MAX_TEXT_SNIPPET_UTF8_BYTES} B`)
                  .fontSize(10.5)
                  .fontFeature('"tnum" 1')
                  .fontColor('#8AB4FF')
              }
              .width('100%')

              TextArea({ text: this.snippetDraft, placeholder: '例如：常用回复语、代码片段、邮箱地址…' })
                .height(74)
                .width('100%')
                .fontSize(12)
                .fontColor('#FFFFFF')
                .placeholderColor('#6E7485')
                .backgroundColor('#0B0E14')
                .border({ width: 0.6, color: '#22FFFFFF' })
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

              Row({ space: 8 }) {
                Column({ space: 2 }) {
                  Text('发送后自动粘贴')
                    .fontSize(12)
                    .fontWeight(FontWeight.Medium)
                    .fontColor('#E2E6EE')
                  Text(`写入主机剪贴板约 80ms 后自动触发 ${this.isMac ? '⌘V' : 'Ctrl+V'}`)
                    .fontSize(10.5)
                    .fontColor('#828A9B')
                }
                .alignItems(HorizontalAlign.Start)
                .layoutWeight(1)

                Toggle({ type: ToggleType.Switch, isOn: this.currentSlot().autoPaste })
                  .selectedColor('#2E7BFF')
                  .onChange((isOn: boolean) => {
                    this.mutateSelectedSlot((slot: TouchBarSlot) => {
                      slot.autoPaste = isOn;
                    });
                  })
              }
              .width('100%')
              .padding(10)
              .borderRadius(10)
              .backgroundColor('#171B25')
              .border({ width: 0.6, color: '#14FFFFFF' })
            }
            .width('100%')
            .alignItems(HorizontalAlign.Start)
          } else {
            Column({ space: 8 }) {
              Text('选择按住 / 锁定的修饰键')
                .fontSize(11.5)
                .fontWeight(FontWeight.Medium)
                .fontColor('#D6DBE5')

              Flex({ wrap: FlexWrap.Wrap }) {
                ForEach(MODIFIER_HOLD_OPTIONS, (opt: ModifierHoldOption) => {
                  Button(this.modifierOptionLabel(opt), { type: ButtonType.Normal })
                    .height(30)
                    .padding({ left: 11, right: 11 })
                    .margin({ right: 6, bottom: 6 })
                    .fontSize(11.5)
                    .fontColor(this.isModifierOptionSelected(this.currentSlot(), opt) ? '#FFFFFF' : '#CBD1DD')
                    .backgroundColor(this.isModifierOptionSelected(this.currentSlot(), opt) ? '#2E7BFF' : '#1B202C')
                    .border({
                      width: 0.6,
                      color: this.isModifierOptionSelected(this.currentSlot(), opt) ? '#78ADFF' : '#16FFFFFF'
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
                }, (opt: ModifierHoldOption) => `mod_${opt.id}_${this.isModifierOptionSelected(this.currentSlot(), opt) ? 1 : 0}`)
              }
              .width('100%')

              Row({ space: 8 }) {
                StudioGlyph({ name: 'info', glyphSize: 14, color: '#60A5FA' })
                Text('短按 (<260ms) 切换锁定态并亮起圆点，再点释放；长按 (≥260ms) 松手即释放。断连、退后台或切场景时自动释放防卡键。')
                  .fontSize(11)
                  .fontColor('#9EA7B8')
                  .layoutWeight(1)
              }
              .width('100%')
              .padding(10)
              .borderRadius(10)
              .backgroundColor('#161F31')
              .border({ width: 0.6, color: '#4060A5FA' })
            }
            .width('100%')
            .alignItems(HorizontalAlign.Start)
          }
        }
        .width('100%')
        .padding({ right: 4, bottom: 8 })
      }
      .layoutWeight(1)
      .align(Alignment.TopStart)
      .scrollBar(BarState.Auto)
    }
    .layoutWeight(1)
    .height('100%')
    .padding(12)
    .borderRadius(14)
    .backgroundColor('#10131A')
    .border({ width: 0.6, color: '#12FFFFFF' })
  }

  build() {
    Stack({ alignContent: Alignment.Center }) {
      // Dimming Scrim
      Row()
        .width('100%')
        .height('100%')
        .backgroundColor('#8C000000')
        .hitTestBehavior(HitTestMode.Block)
        .transition(backdropScrimTransition(this.effectiveReduceMotion()))
        .onClick(() => this.closeModal())

      // Dark Translucent Quiet Squircle Modal Card
      Column({ space: 10 }) {
        // Header
        Row({ space: 8 }) {
          Text('自定义 Touch Bar 场景')
            .fontSize(this.isPhone ? 14 : 15.5)
            .fontWeight(FontWeight.Medium)
            .fontColor('#F4F4F6')

          if (!this.isPhone) {
            Text(this.isMac ? '当前主机：macOS (⌘)' : '当前主机：Windows (Ctrl)')
              .fontSize(11)
              .fontWeight(FontWeight.Medium)
              .fontColor('#9DC0FF')
              .padding({ left: 9, right: 9, top: 3, bottom: 3 })
              .borderRadius(999)
              .backgroundColor('#1F2D49')
              .border({ width: 0.6, color: '#4060A5FA' })
          }

          Blank()

          Button('完成', { type: ButtonType.Normal })
            .height(29)
            .padding({ left: 15, right: 15 })
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor('#FFFFFF')
            .backgroundColor('#2E7BFF')
            .border({ width: 0.6, color: '#78ADFF' })
            .borderRadius(999)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
            .onClick(() => this.closeModal())
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        if (this.isPhone) {
          Row({ space: 4 }) {
            Button(`场景与绑定 (${this.currentScene().name})`, { type: ButtonType.Normal })
              .height(28)
              .layoutWeight(1)
              .fontSize(11.5)
              .fontColor(this.phoneTab === 'scene' ? '#FFFFFF' : '#9AA2B2')
              .backgroundColor(this.phoneTab === 'scene' ? '#2E7BFF' : Color.Transparent)
              .borderRadius(8)
              .onClick(() => {
                this.phoneTab = 'scene';
              })
            Button(`槽位编辑 (${this.currentScene().slots.length})`, { type: ButtonType.Normal })
              .height(28)
              .layoutWeight(1)
              .fontSize(11.5)
              .fontColor(this.phoneTab === 'slot' ? '#FFFFFF' : '#9AA2B2')
              .backgroundColor(this.phoneTab === 'slot' ? '#2E7BFF' : Color.Transparent)
              .borderRadius(8)
              .onClick(() => {
                this.phoneTab = 'slot';
              })
          }
          .width('100%')
          .padding(3)
          .borderRadius(10)
          .backgroundColor('#0B0E14')
          .border({ width: 0.6, color: '#14FFFFFF' })

          Column() {
            if (this.phoneTab === 'scene') {
              this.scenePane()
            } else {
              this.slotEditorPane()
            }
          }
          .width('100%')
          .layoutWeight(1)
        } else {
          Row({ space: 12 }) {
            this.scenePane()
            this.slotEditorPane()
          }
          .width('100%')
          .layoutWeight(1)
        }
      }
      .width(this.isPhone ? '95%' : '92%')
      .height(this.isPhone ? '92%' : '90%')
      .constraintSize({ maxWidth: 940, maxHeight: 620 })
      .padding(this.isPhone ? 12 : 16)
      .borderRadius(18)
      .backgroundColor('#E6151922')
      .backgroundBlurStyle(BlurStyle.BACKGROUND_REGULAR, {
        colorMode: ThemeColorMode.DARK,
        adaptiveColor: AdaptiveColor.DEFAULT,
        scale: 0.9
      })
      .border({ width: 0.7, color: '#1AFFFFFF' })
      .shadow({ radius: 32, color: '#77000000', offsetX: 0, offsetY: 14 })
      .transition(modalScaleTransition(this.effectiveReduceMotion()))
      .onClick(() => {
        // Absorb clicks inside modal card.
      })
    }
    .width('100%')
    .height('100%')
  }
}
