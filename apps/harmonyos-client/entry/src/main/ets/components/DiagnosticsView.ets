import { lanTransportDisplayName } from '../deskmate/LanConnectionManager';
import {
  ACCENT_PRESET_STORAGE_KEY,
  APPEARANCE_MODE_STORAGE_KEY,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  OinkPalette,
  RADIUS_CARD,
  RADIUS_SETTINGS_PANE,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY
} from '../deskmate/ThemeTokens';
import { DiagnosticRow } from '../deskmate/UiModels';
import { StudioGlyph } from './StudioGlyph';

@Component
struct DiagnosticsMetricCard {
  @Prop label: string = '';
  @Prop value: string = '';
  @Prop highlightGreen: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  private theme(): OinkPalette {
    return resolveOinkPalette(
      this.appearanceMode,
      this.systemDark,
      this.accentPreset,
      this.customAccentHex
    );
  }

  build() {
    Column({ space: 6 }) {
      Text(this.label)
        .fontSize(11.5)
        .fontColor(this.theme().text2)
      Text(this.value)
        .fontSize(16)
        .fontWeight(FontWeight.Bold)
        .fontColor(this.highlightGreen ? this.theme().onlineText : this.theme().text)
        .fontFeature('"tnum" 1')
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
    }
    .width('100%')
    .padding(16)
    .backgroundColor(this.theme().card)
    .border({ width: 1, color: this.theme().border })
    .borderRadius(RADIUS_CARD)
    .alignItems(HorizontalAlign.Start)
  }
}

@Component
export struct DiagnosticsView {
  @Prop compact: boolean = false;
  @Prop isPhone: boolean = false;
  @Prop safeTopVp: number = 0;
  @Prop safeBottomVp: number = 0;
  @Prop linkState: string = 'searching';
  @Prop frameReady: boolean = false;
  @Prop disconnected: boolean = false;
  @Prop lanSessionActive: boolean = false;
  @Prop activeTransport: string = 'usb';
  @Prop fps: number = 0;
  @Prop linkRttMs: number = -1;
  @Prop lanRttMs: number = -1;
  @Prop dropRatePct: number = 0;
  @Prop lanLossPct: number = 0;
  @Prop copiedSummary: boolean = false;
  @Prop rows: Array<DiagnosticRow> = [];

  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  @State private technicalExpanded: boolean = false;

  onReconnect: () => void = () => {};
  onCopySummary: () => void = () => {};
  onBack: () => void = () => {};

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

  private isLanChannel(): boolean {
    return this.lanSessionActive || this.activeTransport.startsWith('lan');
  }

  private isConnectedActive(): boolean {
    return this.linkState === 'connected' && !this.disconnected;
  }

  private effectiveRttMs(): number {
    if (this.isLanChannel()) {
      return this.lanRttMs >= 0 ? this.lanRttMs : this.linkRttMs;
    }
    return this.linkRttMs;
  }

  private effectiveLossPct(): number {
    if (this.isLanChannel()) {
      return Math.max(this.lanLossPct, this.dropRatePct);
    }
    return this.dropRatePct;
  }

  private stabilityPct(): number {
    if (!this.isConnectedActive()) {
      return -1;
    }
    const loss: number = this.effectiveLossPct();
    return Math.max(0, Math.min(100, Math.round(100 - loss)));
  }

  private healthTitle(): string {
    if (!this.isConnectedActive()) {
      return '● 等待连接';
    }
    const rtt: number = this.effectiveRttMs();
    const stab: number = this.stabilityPct();
    if (this.frameReady && (rtt < 0 || rtt <= 15) && stab >= 98) {
      return '● 连接非常稳定';
    }
    if (this.frameReady && (rtt < 0 || rtt <= 35) && stab >= 92) {
      return '● 连接良好';
    }
    return '● 存在波动';
  }

  private healthColor(): string {
    if (!this.isConnectedActive()) {
      return this.theme().text2;
    }
    const title: string = this.healthTitle();
    if (title.includes('波动')) {
      return this.theme().unpaired;
    }
    return this.theme().onlineText;
  }

  private healthSubtitle(): string {
    if (!this.isConnectedActive()) {
      return '请使用 USB 数据线直连，或在首页通过局域网配对电脑';
    }
    const ch: string = lanTransportDisplayName(this.activeTransport);
    if (this.frameReady && this.fps > 0) {
      return `${ch} · ${this.fps} FPS 流畅运行`;
    }
    return `${ch} · 正在同步画面参数`;
  }

  private channelValueText(): string {
    if (!this.isConnectedActive()) {
      return '未连接';
    }
    return lanTransportDisplayName(this.activeTransport);
  }

  private fpsValueText(): string {
    if (!this.isConnectedActive() || !this.frameReady || this.fps <= 0) {
      return '--';
    }
    return `${this.fps} FPS`;
  }

  private latencyValueText(): string {
    if (!this.isConnectedActive()) {
      return '--';
    }
    const rtt: number = this.effectiveRttMs();
    if (rtt < 0) {
      return '--';
    }
    return `${rtt.toFixed(1)} ms`;
  }

  private stabilityValueText(): string {
    const stab: number = this.stabilityPct();
    if (stab < 0) {
      return '--';
    }
    return `${stab}%`;
  }

  build() {
    Column() {
      // Top Bar
      Row({ space: 10 }) {
        Button({ type: ButtonType.Circle }) {
          StudioGlyph({
            name: 'back',
            glyphSize: 16,
            color: this.theme().text,
            strokeWidth: 1.9
          })
        }
        .width(36)
        .height(36)
        .backgroundColor(this.theme().surface)
        .border({ width: 1, color: this.theme().border })
        .accessibilityText('返回')
        .onClick(() => this.onBack())

        Text('连接状态')
          .fontSize(17)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.theme().text)
      }
      .width('100%')
      .constraintSize({ maxWidth: 1040 })
      .padding({
        left: 18,
        right: 18,
        top: Math.max(this.safeTopVp + 8, 14),
        bottom: 10
      })

      Scroll() {
        Column({ space: 12 }) {
          // 1. Health Conclusion Card
          Row({ space: 12 }) {
            Column({ space: 4 }) {
              Text(this.healthTitle())
                .fontSize(16.5)
                .fontWeight(FontWeight.Bold)
                .fontColor(this.healthColor())
              Text(this.healthSubtitle())
                .fontSize(12)
                .fontColor(this.theme().text2)
            }
            .alignItems(HorizontalAlign.Start)
            .layoutWeight(1)

            Button(this.copiedSummary ? '已复制诊断' : '复制完整诊断信息', { type: ButtonType.Capsule })
              .height(36)
              .padding({ left: 14, right: 14 })
              .fontSize(12)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().onInv)
              .backgroundColor(this.theme().inv)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
              .onClick(() => this.onCopySummary())
          }
          .width('100%')
          .padding(16)
          .backgroundColor(this.theme().card)
          .border({ width: 1, color: this.theme().border })
          .borderRadius(RADIUS_CARD)
          .alignItems(VerticalAlign.Center)

          // 2. 4-Card Mass-Market Grid (2x2)
          Row({ space: 10 }) {
            Column() {
              DiagnosticsMetricCard({
                label: '连接方式',
                value: this.channelValueText(),
                highlightGreen: false
              })
            }.layoutWeight(1)

            Column() {
              DiagnosticsMetricCard({
                label: '画面流畅度',
                value: this.fpsValueText(),
                highlightGreen: false
              })
            }.layoutWeight(1)
          }
          .width('100%')

          Row({ space: 10 }) {
            Column() {
              DiagnosticsMetricCard({
                label: '操作延迟',
                value: this.latencyValueText(),
                highlightGreen: false
              })
            }.layoutWeight(1)

            Column() {
              DiagnosticsMetricCard({
                label: '传输稳定度',
                value: this.stabilityValueText(),
                highlightGreen: this.stabilityPct() >= 95
              })
            }.layoutWeight(1)
          }
          .width('100%')

          // Optional Reconnect Action when disconnected or error
          if (!this.isConnectedActive() && !this.isLanChannel()) {
            Button('重新握手 USB 连接', { type: ButtonType.Normal })
              .width('100%')
              .height(42)
              .fontSize(13)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().primaryDeep)
              .backgroundColor(this.theme().primarySoft)
              .borderRadius(12)
              .onClick(() => this.onReconnect())
          }

          // 3. Collapsible Engineering Details (Hidden by default!)
          Column({ space: 0 }) {
            Button({ type: ButtonType.Normal }) {
              Row() {
                Text(this.technicalExpanded ? '收起底层专业日志' : '展开底层专业日志')
                  .fontSize(13)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.theme().text2)
                Blank()
                StudioGlyph({
                  name: 'chevron-down',
                  glyphSize: 16,
                  color: this.theme().text3
                })
                  .rotate({ angle: this.technicalExpanded ? 180 : 0 })
              }
              .width('100%')
              .padding({ left: 16, right: 16, top: 13, bottom: 13 })
            }
            .width('100%')
            .backgroundColor(Color.Transparent)
            .onClick(() => {
              this.technicalExpanded = !this.technicalExpanded;
            })

            if (this.technicalExpanded) {
              Column() {
                ForEach(this.rows, (row: DiagnosticRow, index: number) => {
                  Column() {
                    Divider().color(this.theme().divider).strokeWidth(0.8).margin({ left: 16, right: 16 })
                    Row({ space: 12 }) {
                      Text(row.label)
                        .fontSize(12)
                        .fontColor(this.theme().text3)
                        .width(this.compact ? 84 : 104)
                      Text(row.value)
                        .fontSize(12)
                        .lineHeight(17)
                        .fontColor(this.theme().text)
                        .fontFeature('"tnum" 1')
                        .layoutWeight(1)
                    }
                    .width('100%')
                    .padding({ left: 16, right: 16, top: 9, bottom: 9 })
                    .alignItems(VerticalAlign.Top)
                  }
                  .width('100%')
                }, (row: DiagnosticRow) => `${row.label}:${row.value}:${this.themeKey()}`)
              }
              .width('100%')
              .padding({ bottom: 6 })
            }
          }
          .width('100%')
          .backgroundColor(this.theme().card)
          .border({ width: 1, color: this.theme().border })
          .borderRadius(RADIUS_SETTINGS_PANE)
          .clip(true)
        }
        .width('100%')
        .constraintSize({ maxWidth: 820 })
        .padding({
          left: 18,
          right: 18,
          top: 4,
          bottom: Math.max(24, this.safeBottomVp + 16)
        })
      }
      .width('100%')
      .layoutWeight(1)
      .align(Alignment.Top)
      .edgeEffect(EdgeEffect.Spring)
      .scrollBar(BarState.Off)
    }
    .width('100%')
    .height('100%')
    .backgroundColor(this.theme().bg)
    .alignItems(HorizontalAlign.Center)
  }
}
