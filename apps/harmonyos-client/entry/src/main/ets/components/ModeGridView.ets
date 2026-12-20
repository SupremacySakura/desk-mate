import { lanTransportDisplayName } from '../deskmate/LanConnectionManager';
import {
  ACCENT_PRESET_STORAGE_KEY,
  APPEARANCE_MODE_STORAGE_KEY,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  OinkPalette,
  RADIUS_CARD,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY
} from '../deskmate/ThemeTokens';
import { WorkModeId, WorkModeItem } from '../deskmate/UiModels';
import { StudioGlyph } from './StudioGlyph';

interface ModeCoverSpec {
  id: WorkModeId;
  title: string;
  subtitle: string;
  glyph: string;
  colorStart: string;
  colorEnd: string;
}

const MODE_COVERS: Array<ModeCoverSpec> = [
  {
    id: 'extend_display',
    title: '扩展副屏',
    subtitle: '独立扩展桌面 · 触控与音频',
    glyph: 'extend-mode',
    colorStart: '#1D4ED8',
    colorEnd: '#38BDF8'
  },
  {
    id: 'mirror_display',
    title: '镜像主屏',
    subtitle: '同步显示主屏 · 演示共享',
    glyph: 'mirror-mode',
    colorStart: '#0F766E',
    colorEnd: '#2DD4BF'
  },
  {
    id: 'drawing_tablet',
    title: '数位屏画板',
    subtitle: '压感倾斜绘板 · 侧边快捷键',
    glyph: 'pen',
    colorStart: '#7C3AED',
    colorEnd: '#EC4899'
  },
  {
    id: 'keyboard_trackpad',
    title: '无线触控板',
    subtitle: '上键盘下触控 · 多指手势',
    glyph: 'trackpad-mode',
    colorStart: '#B45309',
    colorEnd: '#F59E0B'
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

  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  @State private listMode: boolean = false;

  onBack: () => void = () => {};
  onOpenSettings: () => void = () => {};
  onSelectMode: (modeId: WorkModeId) => void = () => {};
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

  private workModeItemFor(id: WorkModeId): WorkModeItem | undefined {
    for (let i: number = 0; i < this.workModes.length; i++) {
      if (this.workModes[i].id === id) {
        return this.workModes[i];
      }
    }
    return undefined;
  }

  private visibleSpecs(): Array<ModeCoverSpec> {
    if (this.workModes.length > 0) {
      const ordered: Array<ModeCoverSpec> = [];
      for (let i: number = 0; i < this.workModes.length; i++) {
        const id: WorkModeId = this.workModes[i].id;
        for (let j: number = 0; j < MODE_COVERS.length; j++) {
          if (MODE_COVERS[j].id === id) {
            ordered.push(MODE_COVERS[j]);
            break;
          }
        }
      }
      if (ordered.length > 0) {
        return ordered;
      }
    }
    if (this.isPhone) {
      return MODE_COVERS.filter((spec: ModeCoverSpec) => spec.id !== 'drawing_tablet');
    }
    return MODE_COVERS;
  }

  private isModeAvailable(id: WorkModeId): boolean {
    const item: WorkModeItem | undefined = this.workModeItemFor(id);
    return item !== undefined ? item.available : true;
  }

  private modeUnavailableTag(id: WorkModeId): string {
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

  private isModeRunning(id: WorkModeId): boolean {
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

  private gridRows(specs: Array<ModeCoverSpec>): Array<Array<ModeCoverSpec>> {
    const cols: number = this.compact ? 2 : 4;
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

  @Builder
  private modeGridCard(spec: ModeCoverSpec) {
    Column() {
      Stack({ alignContent: Alignment.Center }) {
        StudioGlyph({
          name: spec.glyph,
          glyphSize: 32,
          color: '#FFFFFF',
          strokeWidth: 1.75
        })

        if (this.isModeRunning(spec.id)) {
          Row({ space: 4 }) {
            Row()
              .width(6)
              .height(6)
              .borderRadius(3)
              .backgroundColor(this.theme().online)
            Text('运行中')
              .fontSize(10)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().online)
          }
          .padding({ left: 8, right: 8, top: 3, bottom: 3 })
          .borderRadius(12)
          .backgroundColor('#C71B1C22')
          .position({ x: 8, y: 8 })
        } else if (!this.isModeAvailable(spec.id)) {
          Text(this.modeUnavailableTag(spec.id))
            .fontSize(10)
            .fontWeight(FontWeight.Medium)
            .fontColor('#FDE68A')
            .padding({ left: 8, right: 8, top: 3, bottom: 3 })
            .borderRadius(12)
            .backgroundColor('#C71B1C22')
            .position({ x: 8, y: 8 })
        }
      }
      .width('100%')
      .height(112)
      .linearGradient({
        angle: 135,
        colors: [
          [spec.colorStart, 0.0],
          [spec.colorEnd, 1.0]
        ]
      })

      Text(spec.title)
        .fontSize(13)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.isModeAvailable(spec.id) ? this.theme().text : this.theme().text2)
        .textAlign(TextAlign.Center)
        .padding({ top: 10, bottom: 10, left: 8, right: 8 })
        .width('100%')
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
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
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
    .onClick(() => this.onSelectMode(spec.id))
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
          } else if (!this.isModeAvailable(spec.id)) {
            Text(this.modeUnavailableTag(spec.id))
              .fontSize(10)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().unpaired)
              .padding({ left: 7, right: 7, top: 2, bottom: 2 })
              .borderRadius(999)
              .backgroundColor(this.theme().unpairedSoft)
          }
        }
        Text(this.modeSubtitle(spec))
          .fontSize(12)
          .fontColor(this.theme().text2)
      }
      .layoutWeight(1)
      .alignItems(HorizontalAlign.Start)

      StudioGlyph({
        name: 'chevron-right',
        glyphSize: 18,
        color: this.theme().text3
      })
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
    .onClick(() => this.onSelectMode(spec.id))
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
            Text(`${this.visibleSpecs().length} 种模式`)
              .fontSize(11)
              .fontColor(this.theme().text2)
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)
        }
        .layoutWeight(1)
        .alignItems(VerticalAlign.Center)

        Row({ space: 8 }) {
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
      .constraintSize({ maxWidth: 1040 })
      .padding({
        left: 18,
        right: 18,
        top: Math.max(this.safeTopVp + 8, 14),
        bottom: 10
      })

      // Mode Cards
      Scroll() {
        Column({ space: 12 }) {
          if (this.listMode) {
            Column({ space: 10 }) {
              ForEach(this.visibleSpecs(), (spec: ModeCoverSpec) => {
                this.modeListCard(spec)
              }, (spec: ModeCoverSpec) =>
                `list:${spec.id}:${this.isModeRunning(spec.id) ? 1 : 0}:${this.isModeAvailable(spec.id) ? 1 : 0}:${this.themeKey()}`)
            }
            .width('100%')
          } else {
            Column({ space: 12 }) {
              ForEach(
                this.gridRows(this.visibleSpecs()),
                (row: Array<ModeCoverSpec>, rowIndex: number) => {
                  Row({ space: 12 }) {
                    ForEach(
                      row,
                      (spec: ModeCoverSpec) => {
                        Column() {
                          this.modeGridCard(spec)
                        }
                        .layoutWeight(1)
                      },
                      (spec: ModeCoverSpec) =>
                        `grid:${spec.id}:${this.isModeRunning(spec.id) ? 1 : 0}:${this.isModeAvailable(spec.id) ? 1 : 0}:${this.themeKey()}`
                    )
                  }
                  .width('100%')
                  .alignItems(VerticalAlign.Top)
                },
                (row: Array<ModeCoverSpec>, rowIndex: number) =>
                  `mode-grid-row-${this.compact ? '2' : '4'}-${rowIndex}:${row.map((s: ModeCoverSpec) => `${s.id}:${this.isModeRunning(s.id) ? 1 : 0}:${this.isModeAvailable(s.id) ? 1 : 0}`).join('|')}:${this.themeKey()}`
              )
            }
            .width('100%')
          }

          // Active session quick utility strip (clipboard / mic / disconnect)
          if (this.linkState === 'connected' && !this.disconnected) {
            Row({ space: 10 }) {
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
                  .padding({ left: 12, right: 12, top: 7, bottom: 7 })
                  .textIconSpace(5)
                  .onClick((_event: ClickEvent, result: PasteButtonOnClickResult) => {
                    this.onSendClipboard(result);
                  })
              }

              if (this.micActive) {
                Button(this.micMuted ? '取消静音' : '麦克风静音', { type: ButtonType.Capsule })
                  .height(32)
                  .padding({ left: 12, right: 12 })
                  .fontSize(12)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.micMuted ? this.theme().primaryDeep : this.theme().text)
                  .backgroundColor(this.micMuted ? this.theme().primarySoft : this.theme().well)
                  .onClick(() => this.onToggleMicMute())
              }

              Blank()

              Button('断开连接', { type: ButtonType.Capsule })
                .height(32)
                .padding({ left: 12, right: 12 })
                .fontSize(12)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.theme().text2)
                .backgroundColor(this.theme().well)
                .onClick(() => this.onDisconnect())
            }
            .width('100%')
            .padding({ top: 4 })
            .alignItems(VerticalAlign.Center)
          }
        }
        .width('100%')
        .constraintSize({ maxWidth: 1040 })
        .padding({ left: 18, right: 18, top: 4, bottom: 16 })
      }
      .width('100%')
      .layoutWeight(1)
      .align(Alignment.Top)
      .edgeEffect(EdgeEffect.Spring)
      .scrollBar(BarState.Off)

      // Bottom channel & gesture status bar
      Row({ space: 8 }) {
        Row({ space: 6 }) {
          Text('通道')
            .fontSize(11.5)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.theme().primaryDeep)
          Text(`· ${this.channelSummary()}`)
            .fontSize(11.5)
            .fontColor(this.theme().text)
            .fontFeature('"tnum" 1')
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
        .layoutWeight(1)

        Text(this.gestureSummary())
          .fontSize(11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().onlineText)
          .flexShrink(0)
      }
      .width('100%')
      .constraintSize({ maxWidth: 1004 })
      .padding({ left: 14, right: 14, top: 10, bottom: 10 })
      .margin({
        left: 18,
        right: 18,
        bottom: Math.max(16, this.safeBottomVp + 10)
      })
      .backgroundColor(this.theme().card)
      .border({ width: 1, color: this.theme().border })
      .borderRadius(14)
      .alignItems(VerticalAlign.Center)
    }
    .width('100%')
    .height('100%')
    .backgroundColor(this.theme().bg)
    .alignItems(HorizontalAlign.Center)
  }
}
