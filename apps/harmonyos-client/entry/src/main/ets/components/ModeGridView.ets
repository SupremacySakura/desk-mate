import { lanTransportDisplayName } from '../deskmate/LanConnectionManager';
import {
  ACCENT_PRESET_STORAGE_KEY,
  APPEARANCE_MODE_STORAGE_KEY,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  hexWithAlpha,
  OinkPalette,
  RADIUS_CARD,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY
} from '../deskmate/ThemeTokens';
import {
  defaultHarmonyModeOrder,
  isValidHarmonyModeEntry,
  ModeLaunchEntryId,
  WorkModeId,
  WorkModeItem
} from '../deskmate/UiModels';
import { StudioGlyph } from './StudioGlyph';

interface ModeCoverSpec {
  id: ModeLaunchEntryId;
  title: string;
  subtitle: string;
  tag: string;
  glyph: string;
  colorStart: string;
  colorEnd: string;
  isQuickEntry: boolean;
}

const MODE_COVERS: Array<ModeCoverSpec> = [
  {
    id: 'extend_display',
    title: '扩展副屏',
    subtitle: '把平板变成电脑的第二块屏幕',
    tag: '',
    glyph: 'extend-mode',
    colorStart: '#1D4ED8',
    colorEnd: '#38BDF8',
    isQuickEntry: false
  },
  {
    id: 'mirror_display',
    title: '镜像主屏',
    subtitle: '同步显示电脑屏幕',
    tag: '',
    glyph: 'mirror-mode',
    colorStart: '#0F766E',
    colorEnd: '#2DD4BF',
    isQuickEntry: false
  },
  {
    id: 'drawing_tablet',
    title: '数位板',
    subtitle: '在平板上用笔，在电脑上看画面',
    tag: '',
    glyph: 'pen',
    colorStart: '#7C3AED',
    colorEnd: '#EC4899',
    isQuickEntry: false
  },
  {
    id: 'keyboard_trackpad',
    title: '键盘与触控板',
    subtitle: '用手机或平板操控电脑',
    tag: '',
    glyph: 'trackpad-mode',
    colorStart: '#B45309',
    colorEnd: '#F59E0B',
    isQuickEntry: false
  },
  {
    id: 'vibe_coding',
    title: 'Vibe Coding',
    subtitle: '语音 + AI 快捷键 + 触控板 · 直达 Vibe 布局',
    tag: '快捷入口',
    glyph: 'audio',
    colorStart: '#4F46E5',
    colorEnd: '#06B6D4',
    isQuickEntry: true
  }
];

@Component
export struct ModeGridView {
  @Prop compact: boolean = false;
  @Prop isPhone: boolean = false;
  @Prop safeTopVp: number = 0;
  @Prop safeBottomVp: number = 0;
  @Prop computerName: string = '桌伴电脑主机';
  @Prop activeTransport: string = 'usb';
  @Prop fps: number = 0;
  @Prop activeResolution: string = '';
  @Prop linkState: string = 'searching';
  @Prop frameReady: boolean = false;
  @Prop disconnected: boolean = false;
  @Prop currentWorkMode: number = 1;
  @Prop hostSupportsClipboardSync: boolean = false;
  @Prop micActive: boolean = false;
  @Prop micMuted: boolean = false;
  @Prop threeFingerGestureEnabled: boolean = true;
  @Prop fourFingerMissionControlEnabled: boolean = true;
  @Prop workModes: Array<WorkModeItem> = [];
  @Prop modeOrder: Array<ModeLaunchEntryId> = [];
  @Prop modeOrderCustomized: boolean = false;
  @Prop lastHostModeId: string = '';

  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  @State private listMode: boolean = false;
  @State private reorderEditing: boolean = false;

  onBack: () => void = () => {};
  onOpenSettings: () => void = () => {};
  onSelectMode: (modeId: WorkModeId) => void = () => {};
  onSelectModeEntry: (entryId: ModeLaunchEntryId) => void = () => {};
  onMoveModeOrder: (fromIndex: number, toIndex: number) => void = () => {};
  onResetModeOrder: () => void = () => {};
  onSendClipboard: (result: PasteButtonOnClickResult) => void = () => {};
  onToggleMicMute: () => void = () => {};
  onDisconnect: () => void = () => {};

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

  private findCoverSpec(id: ModeLaunchEntryId): ModeCoverSpec | undefined {
    for (let i: number = 0; i < MODE_COVERS.length; i++) {
      if (MODE_COVERS[i].id === id) {
        return MODE_COVERS[i];
      }
    }
    return undefined;
  }

  private workModeItemFor(id: ModeLaunchEntryId): WorkModeItem | undefined {
    if (id === 'vibe_coding') {
      return undefined;
    }
    for (let i: number = 0; i < this.workModes.length; i++) {
      if (this.workModes[i].id === id) {
        return this.workModes[i];
      }
    }
    return undefined;
  }

  private visibleSpecs(): Array<ModeCoverSpec> {
    const orderSource: Array<ModeLaunchEntryId> = this.modeOrder.length > 0
      ? this.modeOrder
      : defaultHarmonyModeOrder(this.isPhone);
    const ordered: Array<ModeCoverSpec> = [];
    const seen: Array<string> = [];
    for (let i: number = 0; i < orderSource.length; i++) {
      const id: ModeLaunchEntryId = orderSource[i];
      if (!isValidHarmonyModeEntry(id, this.isPhone) || seen.indexOf(id) >= 0) {
        continue;
      }
      const spec: ModeCoverSpec | undefined = this.findCoverSpec(id);
      if (spec !== undefined) {
        ordered.push(spec);
        seen.push(id);
      }
    }
    const defaults: Array<ModeLaunchEntryId> = defaultHarmonyModeOrder(this.isPhone);
    for (let i: number = 0; i < defaults.length; i++) {
      const id: ModeLaunchEntryId = defaults[i];
      if (seen.indexOf(id) >= 0) {
        continue;
      }
      const spec: ModeCoverSpec | undefined = this.findCoverSpec(id);
      if (spec !== undefined) {
        ordered.push(spec);
        seen.push(id);
      }
    }
    return ordered;
  }

  private isModeAvailable(id: ModeLaunchEntryId): boolean {
    if (id === 'vibe_coding') {
      return true;
    }
    const item: WorkModeItem | undefined = this.workModeItemFor(id);
    return item !== undefined ? item.available : true;
  }

  private modeUnavailableTag(id: ModeLaunchEntryId): string {
    const item: WorkModeItem | undefined = this.workModeItemFor(id);
    if (item !== undefined && !item.available) {
      return item.tag.length > 0 ? item.tag : '需更新主机';
    }
    return '';
  }

  private modeSubtitle(spec: ModeCoverSpec): string {
    const item: WorkModeItem | undefined = this.workModeItemFor(spec.id);
    if (item !== undefined && !item.available && item.description.length > 0) {
      return item.description;
    }
    return spec.subtitle;
  }

  private isModeRunning(id: ModeLaunchEntryId): boolean {
    if (this.linkState !== 'connected' || this.disconnected) {
      return false;
    }
    if (id === 'extend_display') {
      return this.currentWorkMode === 1 && this.frameReady;
    }
    if (id === 'mirror_display') {
      return this.currentWorkMode === 3 && this.frameReady;
    }
    if (id === 'keyboard_trackpad') {
      return this.currentWorkMode === 2;
    }
    if (id === 'drawing_tablet') {
      return this.currentWorkMode === 4;
    }
    return false;
  }

  private handleEntryClick(entryId: ModeLaunchEntryId): void {
    if (this.reorderEditing) {
      return;
    }
    this.onSelectModeEntry(entryId);
    if (entryId !== 'vibe_coding') {
      this.onSelectMode(entryId as WorkModeId);
    }
  }

  private indexOfSpec(specs: Array<ModeCoverSpec>, id: ModeLaunchEntryId): number {
    for (let i: number = 0; i < specs.length; i++) {
      if (specs[i].id === id) {
        return i;
      }
    }
    return -1;
  }

  private isCompactLayout(): boolean {
    return this.isPhone || this.compact;
  }

  private gridRows(specs: Array<ModeCoverSpec>): Array<Array<ModeCoverSpec>> {
    const cols: number = 2;
    const rows: Array<Array<ModeCoverSpec>> = [];
    for (let i: number = 0; i < specs.length; i += cols) {
      rows.push(specs.slice(i, i + cols));
    }
    return rows;
  }

  private channelSummary(): string {
    const ch: string = lanTransportDisplayName(this.activeTransport);
    const fpsStr: string = this.fps > 0 ? ` · ${this.fps}Hz` : '';
    const resStr: string = this.activeResolution.length > 0 ? ` · ${this.activeResolution}` : '';
    return `${ch}${fpsStr}${resStr}`;
  }

  private gestureSummary(): string {
    if (this.threeFingerGestureEnabled && this.fourFingerMissionControlEnabled) {
      return '三指 / macOS 四指已开';
    }
    if (this.threeFingerGestureEnabled) {
      return '三指手势已开';
    }
    if (this.fourFingerMissionControlEnabled) {
      return 'macOS 四指已开';
    }
    return '多指手势已关';
  }

  @Builder
  private smallCircleBtn(glyphName: string, label: string, onTap: () => void) {
    Button({ type: ButtonType.Circle }) {
      StudioGlyph({
        name: glyphName,
        glyphSize: 16,
        color: this.theme().text,
        strokeWidth: 1.9
      })
    }
    .width(36)
    .height(36)
    .backgroundColor(this.theme().surface)
    .border({ width: 1, color: this.theme().border })
    .accessibilityText(label)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
    .onClick(onTap)
  }

  private modeSpecIndex(entryId: ModeLaunchEntryId): number {
    return this.indexOfSpec(this.visibleSpecs(), entryId);
  }

  private modeSpecCount(): number {
    return this.visibleSpecs().length;
  }

  private isCompactReorderStyle(): boolean {
    return this.listMode || this.isCompactLayout();
  }

  private modeItemRenderKey(prefix: string, spec: ModeCoverSpec): string {
    const specs: Array<ModeCoverSpec> = this.visibleSpecs();
    return `${prefix}:${spec.id}:${this.indexOfSpec(specs, spec.id)}:${specs.length}:${this.reorderEditing ? 1 : 0}:${this.listMode ? 1 : 0}:${this.isCompactLayout() ? 1 : 0}:${this.isModeRunning(spec.id) ? 1 : 0}:${this.isModeAvailable(spec.id) ? 1 : 0}:${this.modeUnavailableTag(spec.id)}:${this.modeSubtitle(spec)}:${this.lastHostModeId}:${this.themeKey()}`;
  }

  private modeRowRenderKey(row: Array<ModeCoverSpec>, rowIndex: number): string {
    const specs: Array<ModeCoverSpec> = this.visibleSpecs();
    const rowSig: string = row.map((s: ModeCoverSpec) =>
      `${s.id}:${this.isModeRunning(s.id) ? 1 : 0}:${this.isModeAvailable(s.id) ? 1 : 0}:${this.modeUnavailableTag(s.id)}`
    ).join('|');
    return `mode-grid-row-2-${rowIndex}:${specs.length}:${this.reorderEditing ? 1 : 0}:${this.isCompactLayout() ? 1 : 0}:${rowSig}:${this.lastHostModeId}:${this.themeKey()}`;
  }

  @Builder
  private reorderControlsRow(entryId: ModeLaunchEntryId) {
    Row({ space: 4 }) {
      Button({ type: ButtonType.Circle }) {
        StudioGlyph({
          name: 'chevron-up',
          glyphSize: this.isCompactReorderStyle() ? 13 : 14,
          color: this.modeSpecIndex(entryId) > 0 ? this.theme().text : this.theme().text3,
          strokeWidth: 2
        })
      }
      .width(this.isCompactReorderStyle() ? 26 : 28)
      .height(this.isCompactReorderStyle() ? 26 : 28)
      .backgroundColor(this.theme().surface)
      .border({ width: 0.8, color: this.theme().border })
      .enabled(this.modeSpecIndex(entryId) > 0)
      .opacity(this.modeSpecIndex(entryId) > 0 ? 1 : 0.4)
      .accessibilityText('前移')
      .onClick(() => {
        const idx: number = this.modeSpecIndex(entryId);
        if (idx > 0) {
          this.onMoveModeOrder(idx, idx - 1);
        }
      })

      Button({ type: ButtonType.Circle }) {
        StudioGlyph({
          name: 'chevron-down',
          glyphSize: this.isCompactReorderStyle() ? 13 : 14,
          color: this.modeSpecIndex(entryId) < this.modeSpecCount() - 1 ? this.theme().text : this.theme().text3,
          strokeWidth: 2
        })
      }
      .width(this.isCompactReorderStyle() ? 26 : 28)
      .height(this.isCompactReorderStyle() ? 26 : 28)
      .backgroundColor(this.theme().surface)
      .border({ width: 0.8, color: this.theme().border })
      .enabled(this.modeSpecIndex(entryId) < this.modeSpecCount() - 1)
      .opacity(this.modeSpecIndex(entryId) < this.modeSpecCount() - 1 ? 1 : 0.4)
      .accessibilityText('后移')
      .onClick(() => {
        const idx: number = this.modeSpecIndex(entryId);
        const count: number = this.modeSpecCount();
        if (idx >= 0 && idx < count - 1) {
          this.onMoveModeOrder(idx, idx + 1);
        }
      })
    }
    .alignItems(VerticalAlign.Center)
    .flexShrink(0)
  }

  @Builder
  private modeGridCard(spec: ModeCoverSpec) {
    Column() {
      Stack({ alignContent: Alignment.Center }) {
        Stack({ alignContent: Alignment.Center }) {
          StudioGlyph({
            name: spec.glyph,
            glyphSize: this.isCompactLayout() ? 30 : 42,
            color: '#FFFFFF',
            strokeWidth: this.isCompactLayout() ? 1.75 : 1.65
          })
        }
        .width(this.isCompactLayout() ? 54 : 74)
        .height(this.isCompactLayout() ? 54 : 74)
        .borderRadius(999)
        .backgroundColor('#22FFFFFF')
        .border({ width: 1, color: '#33FFFFFF' })

        if (this.isModeRunning(spec.id)) {
          Row({ space: 5 }) {
            Row()
              .width(6.5)
              .height(6.5)
              .borderRadius(4)
              .backgroundColor(this.theme().online)
            Text('运行中')
              .fontSize(this.isCompactLayout() ? 10 : 11)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().online)
          }
          .padding({
            left: this.isCompactLayout() ? 8 : 10,
            right: this.isCompactLayout() ? 8 : 10,
            top: this.isCompactLayout() ? 3 : 4,
            bottom: this.isCompactLayout() ? 3 : 4
          })
          .borderRadius(999)
          .backgroundColor('#D91B1A18')
          .border({ width: 0.8, color: '#26FFFFFF' })
          .position({ x: this.isCompactLayout() ? 8 : 12, y: this.isCompactLayout() ? 8 : 12 })
        } else if (spec.isQuickEntry) {
          Text(spec.tag)
            .fontSize(this.isCompactLayout() ? 10 : 11)
            .fontWeight(FontWeight.Medium)
            .fontColor('#E0E7FF')
            .padding({
              left: this.isCompactLayout() ? 8 : 10,
              right: this.isCompactLayout() ? 8 : 10,
              top: this.isCompactLayout() ? 3 : 4,
              bottom: this.isCompactLayout() ? 3 : 4
            })
            .borderRadius(999)
            .backgroundColor('#D91E1B4B')
            .border({ width: 0.8, color: '#44A5B4FC' })
            .position({ x: this.isCompactLayout() ? 8 : 12, y: this.isCompactLayout() ? 8 : 12 })
        } else if (!this.isModeAvailable(spec.id)) {
          Text(this.modeUnavailableTag(spec.id))
            .fontSize(this.isCompactLayout() ? 10 : 11)
            .fontWeight(FontWeight.Medium)
            .fontColor('#FDE68A')
            .padding({
              left: this.isCompactLayout() ? 8 : 10,
              right: this.isCompactLayout() ? 8 : 10,
              top: this.isCompactLayout() ? 3 : 4,
              bottom: this.isCompactLayout() ? 3 : 4
            })
            .borderRadius(999)
            .backgroundColor('#D91B1A18')
            .border({ width: 0.8, color: '#33FDE68A' })
            .position({ x: this.isCompactLayout() ? 8 : 12, y: this.isCompactLayout() ? 8 : 12 })
        } else if (this.lastHostModeId === spec.id) {
          Text('上次使用')
            .fontSize(this.isCompactLayout() ? 10 : 11)
            .fontWeight(FontWeight.Medium)
            .fontColor('#F4F4F6')
            .padding({
              left: this.isCompactLayout() ? 8 : 10,
              right: this.isCompactLayout() ? 8 : 10,
              top: this.isCompactLayout() ? 3 : 4,
              bottom: this.isCompactLayout() ? 3 : 4
            })
            .borderRadius(999)
            .backgroundColor('#C41B1A18')
            .border({ width: 0.8, color: '#33FFFFFF' })
            .position({ x: this.isCompactLayout() ? 8 : 12, y: this.isCompactLayout() ? 8 : 12 })
        }
      }
      .width('100%')
      .height(this.isCompactLayout() ? 112 : 168)
      .linearGradient({
        angle: 135,
        colors: [
          [spec.colorStart, 0.0],
          [spec.colorEnd, 1.0]
        ]
      })

      Row({ space: 8 }) {
        Column({ space: this.isCompactLayout() ? 3 : 4 }) {
          Text(spec.title)
            .fontSize(this.isCompactLayout() ? 14 : 16)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.isModeAvailable(spec.id) ? this.theme().text : this.theme().text2)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .width('100%')
          Text(this.modeSubtitle(spec))
            .fontSize(this.isCompactLayout() ? 11.5 : 12.5)
            .fontColor(this.theme().text2)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .width('100%')
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)

        if (this.reorderEditing) {
          this.reorderControlsRow(spec.id)
        }
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)
      .padding({
        top: this.isCompactLayout() ? 10 : 14,
        bottom: this.isCompactLayout() ? 12 : 15,
        left: this.isCompactLayout() ? 12 : 16,
        right: this.isCompactLayout() ? 12 : 16
      })
    }
    .width('100%')
    .backgroundColor(this.theme().card)
    .borderRadius(RADIUS_CARD)
    .border({
      width: this.isModeRunning(spec.id) ? 2 : 1,
      color: this.isModeRunning(spec.id) ? this.theme().primary : this.theme().border
    })
    .opacity(this.isModeAvailable(spec.id) ? 1.0 : 0.56)
    .clip(true)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.975 })
    .onClick(() => this.handleEntryClick(spec.id))
  }

  @Builder
  private modeListCard(spec: ModeCoverSpec) {
    Row({ space: 13 }) {
      Stack({ alignContent: Alignment.Center }) {
        StudioGlyph({
          name: spec.glyph,
          glyphSize: 22,
          color: '#FFFFFF',
          strokeWidth: 1.8
        })
      }
      .width(48)
      .height(48)
      .borderRadius(13)
      .linearGradient({
        angle: 135,
        colors: [
          [spec.colorStart, 0.0],
          [spec.colorEnd, 1.0]
        ]
      })
      .flexShrink(0)

      Column({ space: 3 }) {
        Row({ space: 6 }) {
          Text(spec.title)
            .fontSize(14.5)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.isModeAvailable(spec.id) ? this.theme().text : this.theme().text2)
          if (this.isModeRunning(spec.id)) {
            Row({ space: 4 }) {
              Row()
                .width(5)
                .height(5)
                .borderRadius(3)
                .backgroundColor(this.theme().online)
              Text('运行中')
                .fontSize(10)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.theme().onlineText)
            }
            .padding({ left: 7, right: 7, top: 2, bottom: 2 })
            .borderRadius(999)
            .backgroundColor(this.theme().onlineSoft)
          } else if (spec.isQuickEntry) {
            Text(spec.tag)
              .fontSize(10)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().primaryDeep)
              .padding({ left: 7, right: 7, top: 2, bottom: 2 })
              .borderRadius(999)
              .backgroundColor(this.theme().primarySoft)
          } else if (!this.isModeAvailable(spec.id)) {
            Text(this.modeUnavailableTag(spec.id))
              .fontSize(10)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().unpaired)
              .padding({ left: 7, right: 7, top: 2, bottom: 2 })
              .borderRadius(999)
              .backgroundColor(this.theme().unpairedSoft)
          } else if (this.lastHostModeId === spec.id) {
            Text('上次使用')
              .fontSize(10)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().text2)
              .padding({ left: 7, right: 7, top: 2, bottom: 2 })
              .borderRadius(999)
              .backgroundColor(this.theme().well)
          }
        }
        Text(this.modeSubtitle(spec))
          .fontSize(12)
          .fontColor(this.theme().text2)
      }
      .layoutWeight(1)
      .alignItems(HorizontalAlign.Start)

      if (this.reorderEditing) {
        this.reorderControlsRow(spec.id)
      } else {
        StudioGlyph({
          name: 'chevron-right',
          glyphSize: 18,
          color: this.theme().text3
        })
      }
    }
    .width('100%')
    .padding(13)
    .backgroundColor(this.theme().card)
    .borderRadius(RADIUS_CARD)
    .border({
      width: this.isModeRunning(spec.id) ? 2 : 1,
      color: this.isModeRunning(spec.id) ? this.theme().primary : this.theme().border
    })
    .opacity(this.isModeAvailable(spec.id) ? 1.0 : 0.56)
    .alignItems(VerticalAlign.Center)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.985 })
    .onClick(() => this.handleEntryClick(spec.id))
  }

  build() {
    Column() {
      // Top Bar
      Row({ space: 10 }) {
        Row({ space: 10 }) {
          this.smallCircleBtn('back', '返回', () => this.onBack())

          Column({ space: 2 }) {
            Text(this.computerName)
              .fontSize(16)
              .fontWeight(FontWeight.Bold)
              .fontColor(this.theme().text)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
            Text(this.isPhone ? '手机推荐优先 · 可自定义排序' : '工作模式与快捷入口 · 可自定义排序')
              .fontSize(11)
              .fontColor(this.theme().text2)
              .maxLines(1)
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)
        }
        .layoutWeight(1)
        .alignItems(VerticalAlign.Center)

        Row({ space: 8 }) {
          Button({ type: ButtonType.Normal }) {
            Row({ space: 4 }) {
              StudioGlyph({
                name: this.reorderEditing ? 'check' : 'drag',
                glyphSize: 14,
                color: this.reorderEditing ? this.theme().onPrimary : this.theme().text
              })
              Text(this.reorderEditing ? '完成' : '排序')
                .fontSize(12)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.reorderEditing ? this.theme().onPrimary : this.theme().text)
            }
          }
          .height(36)
          .padding({ left: 11, right: 11 })
          .borderRadius(999)
          .backgroundColor(this.reorderEditing ? this.theme().primary : this.theme().surface)
          .border({ width: 1, color: this.reorderEditing ? this.theme().primary : this.theme().border })
          .accessibilityText(this.reorderEditing ? '完成排序' : '调整模式顺序')
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
          .onClick(() => {
            this.reorderEditing = !this.reorderEditing;
          })

          Button({ type: ButtonType.Circle }) {
            StudioGlyph({
              name: this.listMode ? 'grid' : 'list',
              glyphSize: 16,
              color: this.theme().text,
              strokeWidth: 1.9
            })
          }
          .width(36)
          .height(36)
          .backgroundColor(this.theme().surface)
          .border({ width: 1, color: this.theme().border })
          .accessibilityText('切换视图')
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
          .onClick(() => {
            this.listMode = !this.listMode;
          })

          this.smallCircleBtn('settings', '设置', () => this.onOpenSettings())
        }
        .alignItems(VerticalAlign.Center)
      }
      .width('100%')
      .constraintSize({ maxWidth: 960 })
      .padding({
        left: 18,
        right: 18,
        top: Math.max(this.safeTopVp + 8, 14),
        bottom: 10
      })

      if (this.reorderEditing || this.modeOrderCustomized) {
        Row({ space: 8 }) {
          Text(this.reorderEditing ? '点击卡片上的上下箭头调整顺序，改动自动保存' : '已使用自定义顺序')
            .fontSize(11.5)
            .fontColor(this.theme().text2)
            .layoutWeight(1)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
          Button('恢复默认顺序', { type: ButtonType.Capsule })
            .height(28)
            .padding({ left: 11, right: 11 })
            .fontSize(11.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().primaryDeep)
            .backgroundColor(this.theme().primarySoft)
            .onClick(() => this.onResetModeOrder())
        }
        .width('100%')
        .constraintSize({ maxWidth: 960 })
        .padding({ left: 18, right: 18, top: 0, bottom: 8 })
        .alignItems(VerticalAlign.Center)
      }

      // Mode Cards
      Scroll() {
        Column({ space: 12 }) {
          if (this.listMode) {
            Column({ space: 10 }) {
              ForEach(this.visibleSpecs(), (spec: ModeCoverSpec) => {
                this.modeListCard(spec)
              }, (spec: ModeCoverSpec) => this.modeItemRenderKey('list', spec))
            }
            .width('100%')
          } else {
            Column({ space: this.isCompactLayout() ? 12 : 16 }) {
              ForEach(
                this.gridRows(this.visibleSpecs()),
                (row: Array<ModeCoverSpec>, _rowIndex: number) => {
                  Row({ space: this.isCompactLayout() ? 12 : 16 }) {
                    ForEach(
                      row,
                      (spec: ModeCoverSpec) => {
                        Column() {
                          this.modeGridCard(spec)
                        }
                        .layoutWeight(1)
                      },
                      (spec: ModeCoverSpec) => this.modeItemRenderKey('grid', spec)
                    )
                    if (row.length < 2) {
                      Column().layoutWeight(1)
                    }
                  }
                  .width('100%')
                  .alignItems(VerticalAlign.Top)
                },
                (row: Array<ModeCoverSpec>, rowIndex: number) => this.modeRowRenderKey(row, rowIndex)
              )
            }
            .width('100%')
          }
        }
        .width('100%')
        .constraintSize({ maxWidth: 960, minHeight: (!this.listMode && !this.isCompactLayout()) ? '100%' : 0 })
        .justifyContent((!this.listMode && !this.isCompactLayout()) ? FlexAlign.Center : FlexAlign.Start)
        .padding({ left: 18, right: 18, top: 8, bottom: 16 })
      }
      .width('100%')
      .layoutWeight(1)
      .align(Alignment.Top)
      .edgeEffect(EdgeEffect.Spring)
      .scrollBar(BarState.Off)

      // Unified bottom device status & quick actions card
      this.bottomControlCard()
    }
    .width('100%')
    .height('100%')
    .backgroundColor(this.theme().bg)
    .alignItems(HorizontalAlign.Center)
  }

  @Builder
  private bottomStatusInfo() {
    Column({ space: 3 }) {
      Row({ space: 6 }) {
        Text('通道')
          .fontSize(12)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.theme().primaryDeep)
        Text(`· ${this.channelSummary()}`)
          .fontSize(12)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
          .fontFeature('"tnum" 1')
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .layoutWeight(1)
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)

      Text(this.gestureSummary())
        .fontSize(11.5)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.theme().onlineText)
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
    }
    .alignItems(HorizontalAlign.Start)
    .layoutWeight(this.isCompactLayout() ? 0 : 1)
    .width(this.isCompactLayout() ? '100%' : undefined)
  }

  @Builder
  private bottomQuickActions() {
    Row({ space: 8 }) {
      if (this.hostSupportsClipboardSync) {
        PasteButton({
          icon: PasteIconStyle.LINES,
          text: PasteDescription.PASTE,
          buttonType: ButtonType.Capsule
        })
          .iconSize(13)
          .fontSize(12)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().onPrimary)
          .iconColor(this.theme().onPrimary)
          .backgroundColor(this.theme().primary)
          .height(34)
          .padding({ left: 13, right: 13, top: 6, bottom: 6 })
          .textIconSpace(5)
          .onClick((_event: ClickEvent, result: PasteButtonOnClickResult) => {
            this.onSendClipboard(result);
          })
      }

      if (this.micActive) {
        Button(this.micMuted ? '取消静音' : '麦克风静音', { type: ButtonType.Capsule })
          .height(34)
          .padding({ left: 13, right: 13 })
          .fontSize(12)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.micMuted ? this.theme().primaryDeep : this.theme().text)
          .backgroundColor(this.micMuted ? this.theme().primarySoft : this.theme().well)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => this.onToggleMicMute())
      }

      Button('断开连接', { type: ButtonType.Capsule })
        .height(34)
        .padding({ left: 14, right: 14 })
        .fontSize(12)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.theme().danger)
        .backgroundColor(this.theme().dangerSoft)
        .border({ width: 1, color: hexWithAlpha(this.theme().danger, 0x40) })
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => this.onDisconnect())
    }
    .alignItems(VerticalAlign.Center)
    .justifyContent(this.isCompactLayout() ? FlexAlign.End : FlexAlign.Center)
    .width(this.isCompactLayout() ? '100%' : undefined)
    .flexShrink(0)
  }

  @Builder
  private bottomControlCard() {
    Column() {
      Column() {
        if (this.isCompactLayout()) {
          Column({ space: 10 }) {
            this.bottomStatusInfo()
            if (this.linkState === 'connected' && !this.disconnected) {
              Divider().color(this.theme().divider).strokeWidth(0.8)
              this.bottomQuickActions()
            }
          }
          .width('100%')
        } else {
          Row({ space: 14 }) {
            this.bottomStatusInfo()
            if (this.linkState === 'connected' && !this.disconnected) {
              this.bottomQuickActions()
            }
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)
        }
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 12, bottom: 12 })
      .backgroundColor(this.theme().card)
      .border({ width: 1, color: this.theme().border })
      .borderRadius(RADIUS_CARD)
    }
    .width('100%')
    .constraintSize({ maxWidth: 960 })
    .padding({
      left: 18,
      right: 18,
      top: 4,
      bottom: Math.max(16, this.safeBottomVp + 10)
    })
  }
}
