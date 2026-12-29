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
import {
  ConnectionHealthResult,
  DiagnosticRow,
  evaluateConnectionHealth
} from '../deskmate/UiModels';
import { ComputerCardModel, EMPTY_COMPUTER_CARD } from './HomeView';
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
  @Prop targetRefreshHz: number = 60;
  @Prop decoderOutMaxGapMs: number = 0;
  @Prop decoderPushMaxGapMs: number = 0;
  @Prop decoderOutJitter3x: number = 0;
  @Prop decoderPushJitter3x: number = 0;
  @Prop waitingForKeyframe: boolean = false;
  @Prop recovering: boolean = false;
  @Prop copiedSummary: boolean = false;
  @Prop rows: Array<DiagnosticRow> = [];
  @Prop hasInspectedCard: boolean = false;
  @Prop inspectedCard: ComputerCardModel = EMPTY_COMPUTER_CARD;
  @Prop activeHostName: string = '';

  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  @State private technicalExpanded: boolean = false;

  onReconnect: () => void = () => {};
  onConnectInspectedLan: (card: ComputerCardModel) => void = () => {};
  onPairInspectedLan: (card: ComputerCardModel) => void = () => {};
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

  private isInspectingOtherDevice(): boolean {
    return this.hasInspectedCard && !this.inspectedCard.isActiveSession;
  }

  private targetHostLabel(): string {
    if (this.hasInspectedCard && this.inspectedCard.name.length > 0) {
      return this.inspectedCard.name;
    }
    if (this.isConnectedActive() && this.activeHostName.length > 0) {
      return this.activeHostName;
    }
    return '';
  }

  private isLanChannel(): boolean {
    if (this.isInspectingOtherDevice()) {
      return this.inspectedCard.channelTag === 'LAN';
    }
    return this.lanSessionActive || this.activeTransport.startsWith('lan');
  }

  private isConnectedActive(): boolean {
    return this.linkState === 'connected' && !this.disconnected;
  }

  private effectiveRttMs(): number {
    if (this.isInspectingOtherDevice()) {
      return -1;
    }
    if (this.isLanChannel()) {
      return this.lanRttMs >= 0 ? this.lanRttMs : this.linkRttMs;
    }
    return this.linkRttMs;
  }

  private effectiveLossPct(): number {
    if (this.isInspectingOtherDevice()) {
      return 0;
    }
    if (this.isLanChannel()) {
      return Math.max(this.lanLossPct, this.dropRatePct);
    }
    return this.dropRatePct;
  }

  private connectionHealth(): ConnectionHealthResult {
    return evaluateConnectionHealth({
      connected: this.isConnectedActive() && !this.isInspectingOtherDevice(),
      frameReady: this.frameReady,
      channelLabel: lanTransportDisplayName(this.activeTransport),
      rttMs: this.effectiveRttMs(),
      lossPct: this.effectiveLossPct(),
      fps: this.fps,
      targetRefreshHz: this.targetRefreshHz,
      decoderOutMaxGapMs: this.decoderOutMaxGapMs,
      decoderPushMaxGapMs: this.decoderPushMaxGapMs,
      decoderOutJitter3x: this.decoderOutJitter3x,
      decoderPushJitter3x: this.decoderPushJitter3x,
      waitingForKeyframe: this.waitingForKeyframe,
      recovering: this.recovering
    });
  }

  private stabilityPct(): number {
    if (this.isInspectingOtherDevice() || !this.isConnectedActive()) {
      return -1;
    }
    return this.connectionHealth().stabilityPct;
  }

  private healthTitle(): string {
    if (this.isInspectingOtherDevice()) {
      if (!this.inspectedCard.paired || this.inspectedCard.state === 'unpaired') {
        return '在线 · 待配对';
      }
      if (this.inspectedCard.state === 'online') {
        return '在线 · 未连接';
      }
      if (this.inspectedCard.statusText.includes('已断开')) {
        return '未连接 · 已断开';
      }
      return '未连接 · 离线';
    }
    return this.connectionHealth().title;
  }

  private healthDotColor(): string {
    if (this.isInspectingOtherDevice()) {
      if (!this.inspectedCard.paired || this.inspectedCard.state === 'unpaired') {
        return this.theme().unpaired;
      }
      if (this.inspectedCard.state === 'online') {
        return this.theme().online;
      }
      return this.theme().offline;
    }
    if (!this.isConnectedActive()) {
      return this.theme().offline;
    }
    if (this.connectionHealth().isUnstable) {
      return this.theme().unpaired;
    }
    return this.theme().online;
  }

  private healthColor(): string {
    if (this.isInspectingOtherDevice()) {
      if (!this.inspectedCard.paired || this.inspectedCard.state === 'unpaired') {
        return this.theme().unpaired;
      }
      return this.theme().offline;
    }
    if (!this.isConnectedActive()) {
      return this.theme().text2;
    }
    if (this.connectionHealth().isUnstable) {
      return this.theme().unpaired;
    }
    return this.theme().onlineText;
  }

  private healthSubtitle(): string {
    if (this.isInspectingOtherDevice()) {
      if (!this.inspectedCard.paired || this.inspectedCard.state === 'unpaired') {
        return '当前未与该设备建立连接 · 请先完成 6 位码或扫码配对';
      }
      if (this.inspectedCard.state === 'online') {
        return '当前未与该设备建立连接 · 点击下方按钮可发起连接';
      }
      if (this.inspectedCard.channelTag === 'USB') {
        return '当前未与该设备建立连接 · 请使用 USB-C 数据线连接后重试';
      }
      return '当前未与该设备建立连接 · 请确认电脑端已开启且处于同一局域网';
    }
    return this.connectionHealth().subtitle;
  }

  private channelValueText(): string {
    if (this.isInspectingOtherDevice()) {
      if (this.inspectedCard.channelTag === 'LAN') {
        return this.inspectedCard.addressText.length > 0
          ? `局域网 LAN · ${this.inspectedCard.addressText}`
          : '局域网 LAN';
      }
      return 'USB-C';
    }
    if (!this.isConnectedActive()) {
      return '未连接';
    }
    return lanTransportDisplayName(this.activeTransport);
  }

  private fpsValueText(): string {
    if (this.isInspectingOtherDevice() || !this.isConnectedActive() || !this.frameReady || this.fps <= 0) {
      return '--';
    }
    return `${this.fps} FPS`;
  }

  private latencyValueText(): string {
    if (this.isInspectingOtherDevice() || !this.isConnectedActive()) {
      return '--';
    }
    const rtt: number = this.effectiveRttMs();
    if (rtt < 0) {
      return '--';
    }
    return `${rtt.toFixed(1)} ms`;
  }

  private stabilityValueText(): string {
    if (this.isInspectingOtherDevice()) {
      return '未连接';
    }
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
              if (this.targetHostLabel().length > 0) {
                Text(this.targetHostLabel())
                  .fontSize(13)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.theme().text)
                  .maxLines(1)
                  .textOverflow({ overflow: TextOverflow.Ellipsis })
              }
              Row({ space: 7 }) {
                Column()
                  .width(7.5)
                  .height(7.5)
                  .borderRadius(999)
                  .backgroundColor(this.healthDotColor())
                  .flexShrink(0)
                Text(this.healthTitle())
                  .fontSize(16.5)
                  .fontWeight(FontWeight.Bold)
                  .fontColor(this.healthColor())
              }
              .alignItems(VerticalAlign.Center)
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

          // Optional Device-Specific Action when inspecting another device or disconnected
          if (this.isInspectingOtherDevice()) {
            if (this.inspectedCard.channelTag === 'USB') {
              Button('重连 USB', { type: ButtonType.Normal })
                .width('100%')
                .height(42)
                .fontSize(13)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.theme().primaryDeep)
                .backgroundColor(this.theme().primarySoft)
                .borderRadius(12)
                .onClick(() => this.onReconnect())
            } else if (!this.inspectedCard.paired || this.inspectedCard.state === 'unpaired') {
              Button('前往配对', { type: ButtonType.Normal })
                .width('100%')
                .height(42)
                .fontSize(13)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.theme().onPrimary)
                .backgroundColor(this.theme().primary)
                .borderRadius(12)
                .onClick(() => this.onPairInspectedLan(this.inspectedCard))
            } else if (this.inspectedCard.state === 'online' && this.inspectedCard.lanIp.length > 0) {
              Button('连接此电脑', { type: ButtonType.Normal })
                .width('100%')
                .height(42)
                .fontSize(13)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.theme().onPrimary)
                .backgroundColor(this.theme().primary)
                .borderRadius(12)
                .onClick(() => this.onConnectInspectedLan(this.inspectedCard))
            }
          } else if (!this.isConnectedActive() && !this.isLanChannel()) {
            Button('重新连接 USB', { type: ButtonType.Normal })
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
                Text(this.technicalExpanded ? '收起技术详情' : '展开技术详情')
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
