import {
  cardSwapTransition,
  panelExpandTransition,
  REDUCE_MOTION_STORAGE_KEY,
  uiSpringAnimateParam
} from '../deskmate/Motion';
import {
  DiscoveredLanHost,
  lanTransportDisplayName,
  TrustedLanHost
} from '../deskmate/LanConnectionManager';
import {
  codecDisplayName,
  HostDeviceItem,
  hostOsDisplayName,
  HostOsType,
  LAN_FEC_OPTIONS,
  RefreshOption,
  WorkModeItem
} from '../deskmate/UiModels';
import { DesktopDownloadCard } from './DesktopDownloadCard';
import { StudioGlyph } from './StudioGlyph';

@Component
export struct HomeView {
  @Prop compact: boolean = false;
  @Prop isPhone: boolean = false;
  @Prop linkState: string = 'searching';
  @Prop frameReady: boolean = false;
  @Prop disconnected: boolean = false;
  @Prop peerDisconnected: boolean = false;
  @Prop userDisconnected: boolean = false;
  @Prop fps: number = 0;
  @Prop bitrateMbps: number = 0;
  @Prop activeCodec: string = '';
  @Prop activeResolution: string = '';
  @Prop preferredCodec: string = 'auto';
  @Prop statusTitleText: string = '';
  @Prop statusDetailText: string = '';
  @Prop activeHostName: string = '桌伴电脑主机';
  @Prop activeHostOs: HostOsType = 'desktop';
  @Prop hostSupportsClipboardSync: boolean = false;
  @Prop micActive: boolean = false;
  @Prop micMuted: boolean = false;
  @Prop workModes: Array<WorkModeItem> = [];
  @Prop recentHosts: Array<HostDeviceItem> = [];
  @Prop activeTransport: string = 'usb';
  @Prop lanDiscoveredHosts: Array<DiscoveredLanHost> = [];
  @Prop lanTrustedHosts: Array<TrustedLanHost> = [];
  @Prop lanScanning: boolean = false;
  @Prop lanFecMode: number = 0;
  @Prop lanStatusNotice: string = '';
  @StorageProp(REDUCE_MOTION_STORAGE_KEY) private reduceMotion: boolean = false;

  @State private guideExpanded: boolean = false;
  @State private lanManualExpanded: boolean = false;
  @State private lanManualIp: string = '';
  @State private lanManualPin: string = '';

  onDisconnect: () => void = () => {};
  onRetryUsb: () => void = () => {};
  onReconnect: () => void = () => {};
  onSendClipboard: (result: PasteButtonOnClickResult) => void = () => {};
  onToggleMicMute: () => void = () => {};
  onSelectWorkMode: (mode: WorkModeItem) => void = () => {};
  onSelectRecentHost: (host: HostDeviceItem) => void = () => {};
  onRemoveRecentHost: (host: HostDeviceItem) => void = () => {};
  onRefreshLanHosts: () => void = () => {};
  onScanLanQr: () => void = () => {};
  onConnectLanHost: (ip: string, port: number, pin: string, expectedFingerprint?: string) => void = () => {};
  onForgetLanHost: (fingerprint: string) => void = () => {};
  onSelectLanFecMode: (mode: number) => void = () => {};

  private deviceLabel(): string {
    return this.isPhone ? '手机' : '平板';
  }

  private showHostCard(): boolean {
    return this.linkState === 'connected' || this.disconnected || this.linkState === 'error';
  }

  private isCalmDisconnect(): boolean {
    return this.disconnected && (this.peerDisconnected || this.userDisconnected);
  }

  private hostBorderColor(): Resource {
    if (this.linkState === 'error') {
      return $r('app.color.dm_danger_border');
    }
    if (this.disconnected) {
      return this.isCalmDisconnect() ? $r('app.color.dm_hairline') : $r('app.color.dm_warning_border');
    }
    if (this.frameReady) {
      return $r('app.color.dm_accent_border');
    }
    return $r('app.color.dm_positive_border');
  }

  private hostIconBgColor(): Resource {
    if (this.linkState === 'error') {
      return $r('app.color.dm_danger_soft');
    }
    if (this.disconnected) {
      return this.isCalmDisconnect() ? $r('app.color.dm_subtle') : $r('app.color.dm_warning_soft');
    }
    return $r('app.color.dm_accent_soft');
  }

  private hostIconColor(): Resource {
    if (this.linkState === 'error') {
      return $r('app.color.dm_danger');
    }
    if (this.disconnected) {
      return this.isCalmDisconnect() ? $r('app.color.dm_ink_secondary') : $r('app.color.dm_warning');
    }
    return $r('app.color.dm_accent');
  }

  private hostPillText(): string {
    if (this.linkState === 'error') {
      return '连接异常';
    }
    if (this.disconnected) {
      return this.isCalmDisconnect() ? '已断开' : '连接中断';
    }
    return lanTransportDisplayName(this.activeTransport);
  }

  private hostPillDotColor(): Resource {
    if (this.linkState === 'error') {
      return $r('app.color.dm_danger');
    }
    if (this.disconnected) {
      return this.isCalmDisconnect() ? $r('app.color.dm_ink_muted') : $r('app.color.dm_warning');
    }
    return $r('app.color.dm_positive');
  }

  private hostPillFgColor(): Resource {
    if (this.linkState === 'error') {
      return $r('app.color.dm_danger');
    }
    if (this.disconnected) {
      return this.isCalmDisconnect() ? $r('app.color.dm_ink_secondary') : $r('app.color.dm_warning');
    }
    return $r('app.color.dm_positive');
  }

  private hostPillBgColor(): Resource {
    if (this.linkState === 'error') {
      return $r('app.color.dm_danger_soft');
    }
    if (this.disconnected) {
      return this.isCalmDisconnect() ? $r('app.color.dm_subtle') : $r('app.color.dm_warning_soft');
    }
    return $r('app.color.dm_positive_soft');
  }

  private hostSummaryText(): string {
    const osPrefix: string = this.compact && this.activeHostOs !== 'desktop'
      ? `${hostOsDisplayName(this.activeHostOs)} · `
      : '';
    if (this.linkState === 'error' || this.disconnected) {
      return `${osPrefix}${this.statusDetailText}`;
    }
    const codecLabel: string = this.activeCodec.length > 0
      ? this.activeCodec
      : codecDisplayName(this.preferredCodec);
    const resLabel: string = this.activeResolution.length > 0 ? this.activeResolution : '协商中';
    if (this.frameReady) {
      return `${osPrefix}${codecLabel} · ${resLabel} · ${this.fps} FPS · ${this.bitrateMbps.toFixed(1)} Mbps · 音频就绪`;
    }
    return `${osPrefix}${codecLabel} · ${resLabel} · 正在同步首帧 · 音频待命`;
  }

  private modeSectionHint(): string {
    if (this.linkState === 'error') {
      return '点击重试连接';
    }
    if (this.disconnected) {
      return '点击恢复连接';
    }
    if (this.frameReady) {
      return '请选择使用模式';
    }
    return '准备就绪后进入';
  }

  private modeColumnCount(): number {
    if (this.workModes.length === 4) {
      return 2;
    }
    return Math.min(3, Math.max(2, this.workModes.length));
  }

  private modeRows(): Array<Array<WorkModeItem>> {
    const columns: number = this.modeColumnCount();
    const rows: Array<Array<WorkModeItem>> = [];
    for (let i: number = 0; i < this.workModes.length; i += columns) {
      rows.push(this.workModes.slice(i, i + columns));
    }
    return rows;
  }

  private toggleGuide(): void {
    this.getUIContext().animateTo(uiSpringAnimateParam(this.reduceMotion, 0.30, 1.0), () => {
      this.guideExpanded = !this.guideExpanded;
    });
  }

  @Builder
  private hostQuickAction() {
    if (this.linkState === 'error') {
      Button('重试连接', { type: ButtonType.Normal })
        .height(this.compact ? 30 : 36)
        .padding({ left: this.compact ? 11 : 14, right: this.compact ? 11 : 14 })
        .fontSize(this.compact ? 11.5 : 12.5)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_danger'))
        .backgroundColor($r('app.color.dm_danger_soft'))
        .border({ width: 0.8, color: $r('app.color.dm_danger_border') })
        .borderRadius(this.compact ? 9 : 11)
        .flexShrink(0)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
        .onClick(() => this.onRetryUsb())
    } else if (this.disconnected) {
      Button('重新连接', { type: ButtonType.Normal })
        .height(this.compact ? 30 : 36)
        .padding({ left: this.compact ? 11 : 14, right: this.compact ? 11 : 14 })
        .fontSize(this.compact ? 11.5 : 12.5)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_accent'))
        .backgroundColor($r('app.color.dm_accent_soft'))
        .border({ width: 0.8, color: $r('app.color.dm_accent_border') })
        .borderRadius(this.compact ? 9 : 11)
        .flexShrink(0)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
        .onClick(() => this.onReconnect())
    } else {
      Button('断开连接', { type: ButtonType.Normal })
        .height(this.compact ? 30 : 36)
        .padding({ left: this.compact ? 11 : 14, right: this.compact ? 11 : 14 })
        .fontSize(this.compact ? 11.5 : 12.5)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_ink_secondary'))
        .backgroundColor($r('app.color.dm_subtle'))
        .border({ width: 0.8, color: $r('app.color.dm_hairline') })
        .borderRadius(this.compact ? 9 : 11)
        .flexShrink(0)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
        .onClick(() => this.onDisconnect())
    }
  }

  @Builder
  private tabletModeCard(mode: WorkModeItem) {
    Button({ type: ButtonType.Normal }) {
      Column({ space: 14 }) {
        Row() {
          Stack({ alignContent: Alignment.Center }) {
            StudioGlyph({
              name: mode.iconName,
              glyphSize: 23,
              color: mode.primary
                ? $r('app.color.dm_accent_fg')
                : (mode.available ? $r('app.color.dm_accent') : $r('app.color.dm_ink_secondary'))
            })
          }
          .width(46)
          .height(46)
          .borderRadius(13)
          .backgroundColor(mode.primary ? $r('app.color.dm_accent_overlay') : $r('app.color.dm_surface'))

          Blank()

          Text(mode.tag)
            .fontSize(11.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(mode.primary ? $r('app.color.dm_accent_fg') : $r('app.color.dm_ink_muted'))
            .padding({ left: 9, right: 9, top: 4, bottom: 4 })
            .borderRadius(999)
            .backgroundColor(mode.primary ? $r('app.color.dm_accent_overlay') : $r('app.color.dm_surface'))
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        Column({ space: 6 }) {
          Row({ space: 6 }) {
            Text(mode.title)
              .fontSize(16.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(mode.primary ? $r('app.color.dm_accent_fg') : $r('app.color.dm_ink'))
              .layoutWeight(1)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
            StudioGlyph({
              name: 'chevron-right',
              glyphSize: 18,
              color: mode.primary ? $r('app.color.dm_accent_fg') : $r('app.color.dm_ink_muted')
            })
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)

          Text(mode.description)
            .fontSize(13)
            .lineHeight(18.5)
            .fontColor(mode.primary ? $r('app.color.dm_accent_fg_muted') : $r('app.color.dm_ink_secondary'))
            .maxLines(2)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)
      }
      .width('100%')
      .constraintSize({ minHeight: 152 })
      .padding(20)
      .alignItems(HorizontalAlign.Start)
      .justifyContent(FlexAlign.SpaceBetween)
    }
    .layoutWeight(1)
    .backgroundColor(mode.primary ? $r('app.color.dm_accent') : $r('app.color.dm_subtle'))
    .border({
      width: mode.primary ? 0 : 0.8,
      color: mode.primary ? Color.Transparent : $r('app.color.dm_hairline')
    })
    .borderRadius(16)
    .flexShrink(0)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
    .onClick(() => this.onSelectWorkMode(mode))
  }

  @Builder
  private phoneModeCard(mode: WorkModeItem) {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 14 }) {
        Stack({ alignContent: Alignment.Center }) {
          StudioGlyph({
            name: mode.iconName,
            glyphSize: 22,
            color: mode.primary
              ? $r('app.color.dm_accent_fg')
              : (mode.available ? $r('app.color.dm_accent') : $r('app.color.dm_ink_secondary'))
          })
        }
        .width(46)
        .height(46)
        .borderRadius(13)
        .flexShrink(0)
        .backgroundColor(mode.primary ? $r('app.color.dm_accent_overlay') : $r('app.color.dm_surface'))

        Column({ space: 5 }) {
          Row({ space: 6 }) {
            Text(mode.title)
              .fontSize(15.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(mode.primary ? $r('app.color.dm_accent_fg') : $r('app.color.dm_ink'))
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .flexShrink(1)

            Text(mode.tag)
              .fontSize(10.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(mode.primary ? $r('app.color.dm_accent_fg') : $r('app.color.dm_ink_muted'))
              .padding({ left: 8, right: 8, top: 2.5, bottom: 2.5 })
              .borderRadius(999)
              .backgroundColor(mode.primary ? $r('app.color.dm_accent_overlay') : $r('app.color.dm_surface'))
              .flexShrink(0)
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)

          Text(mode.description)
            .fontSize(12.5)
            .lineHeight(18)
            .fontColor(mode.primary ? $r('app.color.dm_accent_fg_muted') : $r('app.color.dm_ink_secondary'))
            .maxLines(2)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)

        StudioGlyph({
          name: 'chevron-right',
          glyphSize: 17,
          color: mode.primary ? $r('app.color.dm_accent_fg') : $r('app.color.dm_ink_muted')
        })
      }
      .width('100%')
      .constraintSize({ minHeight: 82 })
      .padding(16)
      .alignItems(VerticalAlign.Center)
    }
    .width('100%')
    .backgroundColor(mode.primary ? $r('app.color.dm_accent') : $r('app.color.dm_subtle'))
    .border({
      width: mode.primary ? 0 : 0.8,
      color: mode.primary ? Color.Transparent : $r('app.color.dm_hairline')
    })
    .borderRadius(14)
    .flexShrink(0)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
    .onClick(() => this.onSelectWorkMode(mode))
  }

  @Builder
  private modeCardsSection() {
    Column({ space: 12 }) {
      Row() {
        Text('工作模式')
          .fontSize(12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink_muted'))
        Blank()
        Text(this.modeSectionHint())
          .fontSize(12)
          .fontColor($r('app.color.dm_ink_muted'))
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)

      if (this.compact) {
        Column({ space: 12 }) {
          ForEach(this.workModes, (mode: WorkModeItem) => {
            this.phoneModeCard(mode)
          }, (mode: WorkModeItem) => `${mode.id}:${mode.tag}:${mode.description}`)
        }
        .width('100%')
      } else {
        Column({ space: 14 }) {
          ForEach(this.modeRows(), (row: Array<WorkModeItem>, rowIndex: number) => {
            Row({ space: 14 }) {
              ForEach(row, (mode: WorkModeItem) => {
                this.tabletModeCard(mode)
              }, (mode: WorkModeItem) => `${mode.id}:${mode.tag}:${mode.description}`)

              if (row.length < this.modeColumnCount()) {
                Blank().layoutWeight(this.modeColumnCount() - row.length)
              }
            }
            .width('100%')
            .alignItems(VerticalAlign.Top)
          }, (_row: Array<WorkModeItem>, rowIndex: number) => `mode-row-${rowIndex}-${this.workModes.length}`)
        }
        .width('100%')
      }
    }
    .width('100%')
    .flexShrink(0)
  }

  @Builder
  private clipboardActionBar() {
    Row({ space: 12 }) {
      Row({ space: 10 }) {
        Stack({ alignContent: Alignment.Center }) {
          StudioGlyph({
            name: 'copy',
            glyphSize: 16,
            color: $r('app.color.dm_accent')
          })
        }
        .width(32)
        .height(32)
        .borderRadius(9)
        .backgroundColor($r('app.color.dm_accent_soft'))

        Column({ space: 2 }) {
          Text('发送剪贴板到电脑')
            .fontSize(this.compact ? 13 : 13.5)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
          Text('纯 USB · UTF-8 纯文本，上限 64 KB')
            .fontSize(11)
            .fontColor($r('app.color.dm_ink_muted'))
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)
      }
      .layoutWeight(1)
      .alignItems(VerticalAlign.Center)

      PasteButton({
        icon: PasteIconStyle.LINES,
        text: PasteDescription.PASTE,
        buttonType: ButtonType.Capsule
      })
        .iconSize(14)
        .fontSize(12.5)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_accent_fg'))
        .iconColor($r('app.color.dm_accent_fg'))
        .backgroundColor($r('app.color.dm_accent'))
        .padding({ left: 14, right: 14, top: 8, bottom: 8 })
        .textIconSpace(5)
        .onClick((_event: ClickEvent, result: PasteButtonOnClickResult) => {
          this.onSendClipboard(result);
        })
    }
    .width('100%')
    .padding({ left: 13, right: 13, top: 10, bottom: 10 })
    .backgroundColor($r('app.color.dm_subtle'))
    .borderRadius(14)
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private heroHostCard() {
    Column({ space: this.compact ? 18 : 22 }) {
      Row({ space: 14 }) {
        Stack({ alignContent: Alignment.Center }) {
          StudioGlyph({
            name: 'display',
            glyphSize: this.compact ? 23 : 26,
            color: this.hostIconColor()
          })
        }
        .width(this.compact ? 48 : 56)
        .height(this.compact ? 48 : 56)
        .borderRadius(16)
        .backgroundColor(this.hostIconBgColor())
        .flexShrink(0)

        Column({ space: this.compact ? 7 : 6 }) {
          Row({ space: 8 }) {
            Text(this.activeHostName)
              .fontSize(this.compact ? 18 : 22)
              .fontWeight(FontWeight.Medium)
              .letterSpacing(-0.3)
              .fontColor($r('app.color.dm_ink'))
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .constraintSize({ maxWidth: this.compact ? 999 : 380 })
              .layoutWeight(this.compact ? 1 : 0)

            if (!this.compact) {
              Row({ space: 5 }) {
                Row()
                  .width(6)
                  .height(6)
                  .borderRadius(3)
                  .backgroundColor(this.hostPillDotColor())
                Text(this.hostPillText())
                  .fontSize(11.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.hostPillFgColor())
              }
              .padding({ left: 9, right: 9, top: 3.5, bottom: 3.5 })
              .backgroundColor(this.hostPillBgColor())
              .borderRadius(999)
              .flexShrink(0)

              if (this.activeHostOs !== 'desktop') {
                Text(hostOsDisplayName(this.activeHostOs))
                  .fontSize(11.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor($r('app.color.dm_ink_secondary'))
                  .padding({ left: 9, right: 9, top: 3.5, bottom: 3.5 })
                  .backgroundColor($r('app.color.dm_subtle'))
                  .borderRadius(999)
                  .flexShrink(0)
              }
            }
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)

          if (this.compact) {
            Row({ space: 6 }) {
              Row({ space: 5 }) {
                Row()
                  .width(6)
                  .height(6)
                  .borderRadius(3)
                  .backgroundColor(this.hostPillDotColor())
                Text(this.hostPillText())
                  .fontSize(11)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.hostPillFgColor())
              }
              .padding({ left: 8, right: 8, top: 3, bottom: 3 })
              .backgroundColor(this.hostPillBgColor())
              .borderRadius(999)
              .flexShrink(0)

              if (this.activeHostOs !== 'desktop') {
                Text(hostOsDisplayName(this.activeHostOs))
                  .fontSize(11)
                  .fontWeight(FontWeight.Medium)
                  .fontColor($r('app.color.dm_ink_secondary'))
                  .padding({ left: 8, right: 8, top: 3, bottom: 3 })
                  .backgroundColor($r('app.color.dm_subtle'))
                  .borderRadius(999)
                  .flexShrink(0)
              }

              Blank()

              this.hostQuickAction()
            }
            .width('100%')
            .alignItems(VerticalAlign.Center)
          } else {
            Text(this.hostSummaryText())
              .fontSize(13)
              .lineHeight(19)
              .fontColor($r('app.color.dm_ink_secondary'))
              .fontFeature('"tnum" 1')
              .maxLines(2)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
          }
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)

        if (!this.compact) {
          this.hostQuickAction()
        }
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)

      if (this.compact) {
        Text(this.hostSummaryText())
          .width('100%')
          .fontSize(12.5)
          .lineHeight(18)
          .fontColor($r('app.color.dm_ink_secondary'))
          .fontFeature('"tnum" 1')
          .padding({ left: 13, right: 13, top: 10, bottom: 10 })
          .backgroundColor($r('app.color.dm_subtle'))
          .borderRadius(12)
      }

      if (this.linkState === 'connected' && !this.disconnected && this.micActive) {
        Row({ space: 10 }) {
          Row() {}
            .width(7)
            .height(7)
            .borderRadius(99)
            .backgroundColor(this.micMuted ? $r('app.color.dm_ink_muted') : $r('app.color.dm_positive'))
            .flexShrink(0)

          Column({ space: 2 }) {
            Text(this.micMuted ? '麦克风已静音' : '麦克风收音中')
              .fontSize(this.compact ? 12.5 : 13)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
            Text(this.micMuted ? '本地已暂停收音，点击即可恢复' : '纯 USB 传输至电脑 · 全模式持续可用')
              .fontSize(11)
              .fontColor($r('app.color.dm_ink_muted'))
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)

          Button(this.micMuted ? '取消静音' : '静音', { type: ButtonType.Normal })
            .height(28)
            .padding({ left: 11, right: 11 })
            .fontSize(11.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.micMuted ? $r('app.color.dm_accent') : $r('app.color.dm_ink_secondary'))
            .backgroundColor(this.micMuted ? $r('app.color.dm_accent_soft') : $r('app.color.dm_surface'))
            .border({
              width: 0.8,
              color: this.micMuted ? $r('app.color.dm_accent_border') : $r('app.color.dm_hairline')
            })
            .borderRadius(999)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => this.onToggleMicMute())
        }
        .width('100%')
        .padding({ left: 13, right: 13, top: 9, bottom: 9 })
        .backgroundColor($r('app.color.dm_subtle'))
        .borderRadius(14)
        .alignItems(VerticalAlign.Center)
      }

      if (this.linkState === 'connected' && !this.disconnected && this.hostSupportsClipboardSync) {
        this.clipboardActionBar()
      }

      this.modeCardsSection()
    }
    .width('100%')
    .padding(this.compact ? 18 : 26)
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 1.2, color: this.hostBorderColor() })
    .borderRadius(this.compact ? 20 : 24)
    .flexShrink(0)
    .transition(cardSwapTransition(this.reduceMotion))
  }

  @Builder
  private guideStepTile(stepNum: string, text: string) {
    Row({ space: 8 }) {
      Text(stepNum)
        .fontSize(12)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_accent'))
        .flexShrink(0)
      Text(text)
        .fontSize(12)
        .lineHeight(17.5)
        .fontColor($r('app.color.dm_ink_secondary'))
        .layoutWeight(1)
    }
    .width('100%')
    .padding({ left: 12, right: 12, top: 10, bottom: 10 })
    .backgroundColor($r('app.color.dm_subtle'))
    .borderRadius(12)
    .alignItems(VerticalAlign.Top)
  }

  @Builder
  private statusBannerCard() {
    Column({ space: 12 }) {
      Row({ space: 12 }) {
        Stack({ alignContent: Alignment.Center }) {
          Row()
            .width(18)
            .height(18)
            .borderRadius(9)
            .backgroundColor(this.linkState === 'authorizing'
              ? $r('app.color.dm_warning_soft')
              : $r('app.color.dm_accent_soft'))
          Row()
            .width(8)
            .height(8)
            .borderRadius(4)
            .backgroundColor(this.linkState === 'authorizing'
              ? $r('app.color.dm_warning')
              : $r('app.color.dm_accent'))
        }
        .width(20)
        .height(20)
        .flexShrink(0)

        Column({ space: 3 }) {
          Text(this.statusTitleText.length > 0
            ? this.statusTitleText
            : (this.linkState === 'authorizing' ? '正在等待 USB 授权' : '等待设备连接'))
            .fontSize(14.5)
            .fontWeight(FontWeight.Medium)
            .letterSpacing(-0.2)
            .fontColor($r('app.color.dm_ink'))

          Text(this.statusDetailText.length > 0
            ? this.statusDetailText
            : (this.linkState === 'authorizing'
              ? '请在系统弹窗中点击允许 USB 配件连接'
              : '使用高速 USB-C 数据线直连电脑即可开始'))
            .fontSize(12.5)
            .lineHeight(18)
            .fontColor($r('app.color.dm_ink_secondary'))
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)

        Button({ type: ButtonType.Normal }) {
          Row({ space: 4 }) {
            Text(this.guideExpanded ? '收起指引' : '连接指引')
              .fontSize(12)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink_secondary'))
            StudioGlyph({
              name: 'chevron-down',
              glyphSize: 14,
              color: $r('app.color.dm_ink_secondary')
            })
              .rotate({ angle: this.guideExpanded ? 180 : 0 })
          }
          .alignItems(VerticalAlign.Center)
          .padding({ left: 11, right: 10, top: 6, bottom: 6 })
        }
        .backgroundColor($r('app.color.dm_subtle'))
        .borderRadius(999)
        .flexShrink(0)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
        .onClick(() => this.toggleGuide())
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)

      if (this.guideExpanded) {
        Column({ space: 12 }) {
          Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)

          if (this.compact) {
            Column({ space: 8 }) {
              this.guideStepTile('1.', '确保电脑端的桌伴副屏已启动运行')
              this.guideStepTile('2.', `使用高速 USB-C 数据线连接电脑与${this.deviceLabel()}`)
              this.guideStepTile('3.', '系统弹出访问确认时点击允许 USB 配件连接')
            }
            .width('100%')
          } else {
            Row({ space: 10 }) {
              Column() {
                this.guideStepTile('1.', '确保电脑端的桌伴副屏已启动运行')
              }.layoutWeight(1)

              Column() {
                this.guideStepTile('2.', `使用高速 USB-C 数据线连接电脑与${this.deviceLabel()}`)
              }.layoutWeight(1)

              Column() {
                this.guideStepTile('3.', '系统弹出访问确认时点击允许 USB 配件连接')
              }.layoutWeight(1)
            }
            .width('100%')
            .alignItems(VerticalAlign.Top)
          }
        }
        .width('100%')
        .transition(panelExpandTransition(this.reduceMotion, -6, 0.30, false))
      }
    }
    .width('100%')
    .padding(this.compact ? 14 : 18)
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(18)
    .flexShrink(0)
    .transition(cardSwapTransition(this.reduceMotion))
  }

  @Builder
  private recentHostCard(host: HostDeviceItem) {
    Button({ type: ButtonType.Normal }) {
      Column({ space: 8 }) {
        Row({ space: 8 }) {
          Stack({ alignContent: Alignment.Center }) {
            StudioGlyph({
              name: 'display',
              glyphSize: 17,
              color: $r('app.color.dm_ink_secondary')
            })
          }
          .width(32)
          .height(32)
          .borderRadius(9)
          .backgroundColor($r('app.color.dm_subtle'))

          Blank()

          Text(host.channelLabel)
            .fontSize(10.5)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink_muted'))
            .padding({ left: 8, right: 8, top: 2.5, bottom: 2.5 })
            .borderRadius(999)
            .backgroundColor($r('app.color.dm_subtle'))
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        Column({ space: 3 }) {
          Text(host.name)
            .fontSize(13.5)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
          Text(host.metaText)
            .fontSize(11)
            .lineHeight(15.5)
            .fontColor($r('app.color.dm_ink_muted'))
            .maxLines(2)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)
      }
      .width('100%')
      .constraintSize({ minHeight: 92 })
      .padding(13)
      .alignItems(HorizontalAlign.Start)
      .justifyContent(FlexAlign.SpaceBetween)
    }
    .width(this.compact ? 228 : 256)
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(14)
    .flexShrink(0)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
    .onClick(() => this.onSelectRecentHost(host))
    .gesture(
      LongPressGesture({ repeat: false, duration: 420 })
        .onAction(() => {
          this.onRemoveRecentHost(host);
        })
    )
  }

  @Builder
  private recentHostsSection() {
    if (this.recentHosts.length > 0 || !this.showHostCard()) {
      Column({ space: 10 }) {
        Row({ space: 8 }) {
          Text(this.showHostCard() ? '历史设备记录' : '最近连接过的电脑')
            .fontSize(13)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink_secondary'))
          Blank()
          Text(this.recentHosts.length > 0 ? '左右滑动 · 长按可删除' : '首次连接后自动记录')
            .fontSize(11.5)
            .fontColor($r('app.color.dm_ink_muted'))
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        if (this.recentHosts.length > 0) {
          Scroll() {
            Row({ space: 10 }) {
              ForEach(this.recentHosts, (host: HostDeviceItem) => {
                this.recentHostCard(host)
              }, (host: HostDeviceItem) => `${host.id}:${host.lastConnectedAt}:${host.metaText}`)
            }
            .alignItems(VerticalAlign.Top)
          }
          .width('100%')
          .scrollable(ScrollDirection.Horizontal)
          .scrollBar(BarState.Off)
          .edgeEffect(EdgeEffect.Spring)
        } else {
          Row({ space: 8 }) {
            StudioGlyph({
              name: 'display',
              glyphSize: 16,
              color: $r('app.color.dm_ink_muted')
            })
            Text('暂无历史设备记录，连接过电脑后会自动保存在这里')
              .fontSize(12)
              .lineHeight(17.5)
              .fontColor($r('app.color.dm_ink_muted'))
              .layoutWeight(1)
          }
          .width('100%')
          .padding({ left: 14, right: 14, top: 14, bottom: 14 })
          .backgroundColor($r('app.color.dm_surface'))
          .border({ width: 0.8, color: $r('app.color.dm_hairline') })
          .borderRadius(14)
          .alignItems(VerticalAlign.Center)
        }
      }
      .width('100%')
      .flexShrink(0)
    }
  }

  @Builder
  private lanConnectCard() {
    Column({ space: 12 }) {
      Row({ space: 8 }) {
        Column({ space: 2 }) {
          Text('局域网无线连接')
            .fontSize(14.5)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
          Text('同一 Wi-Fi / 私网内加密直连，支持扫码、6 位码与已信任免密重连')
            .fontSize(11.5)
            .fontColor($r('app.color.dm_ink_muted'))
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)

        Button(this.lanScanning ? '扫描中…' : '刷新附近', { type: ButtonType.Normal })
          .height(30)
          .padding({ left: 10, right: 10 })
          .fontSize(11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink_secondary'))
          .backgroundColor($r('app.color.dm_subtle'))
          .border({ width: 0.8, color: $r('app.color.dm_hairline') })
          .borderRadius(9)
          .enabled(!this.lanScanning)
          .onClick(() => this.onRefreshLanHosts())

        Button('扫码配对', { type: ButtonType.Normal })
          .height(30)
          .padding({ left: 11, right: 11 })
          .fontSize(11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_accent_fg'))
          .backgroundColor($r('app.color.dm_accent'))
          .borderRadius(9)
          .onClick(() => this.onScanLanQr())
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)

      if (this.lanStatusNotice.length > 0) {
        Text(this.lanStatusNotice)
          .width('100%')
          .fontSize(12)
          .fontColor($r('app.color.dm_warning'))
          .padding({ left: 10, right: 10, top: 7, bottom: 7 })
          .backgroundColor($r('app.color.dm_warning_soft'))
          .borderRadius(10)
      }

      if (this.lanDiscoveredHosts.length > 0) {
        Column({ space: 8 }) {
          ForEach(this.lanDiscoveredHosts, (host: DiscoveredLanHost) => {
            Row({ space: 10 }) {
              Column({ space: 2 }) {
                Row({ space: 6 }) {
                  Text(host.hostName)
                    .fontSize(13.5)
                    .fontWeight(FontWeight.Medium)
                    .fontColor($r('app.color.dm_ink'))
                    .maxLines(1)
                    .textOverflow({ overflow: TextOverflow.Ellipsis })
                  if (host.trusted) {
                    Text('已信任')
                      .fontSize(10)
                      .fontWeight(FontWeight.Medium)
                      .fontColor($r('app.color.dm_positive'))
                      .padding({ left: 6, right: 6, top: 2, bottom: 2 })
                      .backgroundColor($r('app.color.dm_positive_soft'))
                      .borderRadius(999)
                  }
                }
                Text(`${host.ip}:${host.tcpPort}${host.osTag.length > 0 ? ' · ' + host.osTag : ''}`)
                  .fontSize(11.5)
                  .fontColor($r('app.color.dm_ink_muted'))
              }
              .alignItems(HorizontalAlign.Start)
              .layoutWeight(1)

              Button(host.trusted ? '一键重连' : '配对连接', { type: ButtonType.Normal })
                .height(30)
                .padding({ left: 11, right: 11 })
                .fontSize(11.5)
                .fontWeight(FontWeight.Medium)
                .fontColor(host.trusted ? $r('app.color.dm_accent_fg') : $r('app.color.dm_accent'))
                .backgroundColor(host.trusted ? $r('app.color.dm_accent') : $r('app.color.dm_accent_soft'))
                .borderRadius(9)
                .onClick(() => {
                  if (host.trusted) {
                    this.onConnectLanHost(host.ip, host.tcpPort, '', host.fingerprint);
                  } else {
                    this.lanManualIp = host.ip;
                    this.lanManualExpanded = true;
                  }
                })
            }
            .width('100%')
            .padding({ left: 12, right: 12, top: 9, bottom: 9 })
            .backgroundColor($r('app.color.dm_subtle'))
            .borderRadius(12)
            .alignItems(VerticalAlign.Center)
          }, (host: DiscoveredLanHost) => `${host.ip}:${host.tcpPort}:${host.fingerprint}:${host.trusted}`)
        }
        .width('100%')
      } else {
        Text('暂未发现局域网在线电脑，请确认电脑端已开启“局域网服务”，或点击下方手动输入私网 IP 与 6 位码')
          .width('100%')
          .fontSize(12)
          .lineHeight(17.5)
          .fontColor($r('app.color.dm_ink_muted'))
      }

      Row({ space: 8 }) {
        Button(this.lanManualExpanded ? '收起手动输入' : '手动 IP + 6 位码连接', { type: ButtonType.Normal })
          .height(28)
          .padding({ left: 10, right: 10 })
          .fontSize(11.5)
          .fontColor($r('app.color.dm_ink_secondary'))
          .backgroundColor($r('app.color.dm_subtle'))
          .borderRadius(8)
          .onClick(() => {
            this.lanManualExpanded = !this.lanManualExpanded;
          })

        Blank()

        Row({ space: 6 }) {
          Text('FEC:')
            .fontSize(11)
            .fontColor($r('app.color.dm_ink_muted'))
          ForEach(LAN_FEC_OPTIONS, (opt: RefreshOption) => {
            Button(opt.title, { type: ButtonType.Normal })
              .height(26)
              .padding({ left: 8, right: 8 })
              .fontSize(11)
              .fontColor(this.lanFecMode === opt.value ? $r('app.color.dm_accent_fg') : $r('app.color.dm_ink_secondary'))
              .backgroundColor(this.lanFecMode === opt.value ? $r('app.color.dm_accent') : $r('app.color.dm_subtle'))
              .borderRadius(7)
              .onClick(() => this.onSelectLanFecMode(opt.value))
          }, (opt: RefreshOption) => `fec-${opt.value}`)
        }
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)

      if (this.lanManualExpanded) {
        Column({ space: 8 }) {
          Row({ space: 8 }) {
            TextInput({ placeholder: '私网 IP（如 192.168.1.10）', text: this.lanManualIp })
              .layoutWeight(1)
              .height(36)
              .fontSize(13)
              .onChange((val: string) => {
                this.lanManualIp = val;
              })
            TextInput({ placeholder: '6 位配对码（已信任可留空）', text: this.lanManualPin })
              .width(160)
              .height(36)
              .fontSize(13)
              .maxLength(6)
              .type(InputType.Number)
              .onChange((val: string) => {
                this.lanManualPin = val;
              })
            Button('连接', { type: ButtonType.Normal })
              .height(36)
              .padding({ left: 14, right: 14 })
              .fontSize(12.5)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_accent_fg'))
              .backgroundColor($r('app.color.dm_accent'))
              .borderRadius(10)
              .onClick(() => {
                this.onConnectLanHost(this.lanManualIp.trim(), 19820, this.lanManualPin.trim(), '');
              })
          }
          .width('100%')
        }
        .width('100%')
      }

      if (this.lanTrustedHosts.length > 0) {
        Column({ space: 6 }) {
          Text(`已信任局域网主机（${this.lanTrustedHosts.length}）`)
            .fontSize(11.5)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink_muted'))
          ForEach(this.lanTrustedHosts, (th: TrustedLanHost) => {
            Row({ space: 8 }) {
              Text(th.name)
                .fontSize(12.5)
                .fontColor($r('app.color.dm_ink'))
                .layoutWeight(1)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
              Text(th.fingerprint.length > 10 ? th.fingerprint.substring(0, 10) : th.fingerprint)
                .fontSize(11)
                .fontColor($r('app.color.dm_ink_muted'))
              Button('移除', { type: ButtonType.Normal })
                .height(24)
                .padding({ left: 8, right: 8 })
                .fontSize(11)
                .fontColor($r('app.color.dm_danger'))
                .backgroundColor($r('app.color.dm_danger_soft'))
                .borderRadius(6)
                .onClick(() => this.onForgetLanHost(th.fingerprint))
            }
            .width('100%')
            .padding({ left: 10, right: 10, top: 6, bottom: 6 })
            .backgroundColor($r('app.color.dm_subtle'))
            .borderRadius(9)
            .alignItems(VerticalAlign.Center)
          }, (th: TrustedLanHost) => `trusted-${th.fingerprint}`)
        }
        .width('100%')
      }
    }
    .width('100%')
    .padding(this.compact ? 14 : 18)
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(18)
    .flexShrink(0)
  }

  build() {
    Column({ space: this.compact ? 16 : 20 }) {
      if (this.showHostCard()) {
        this.heroHostCard()
      } else {
        this.statusBannerCard()
        this.lanConnectCard()
        DesktopDownloadCard({ compact: this.compact })
      }

      this.recentHostsSection()
    }
    .width('100%')
    .constraintSize({ maxWidth: this.compact ? 1000 : 1040 })
    .padding({
      left: this.compact ? 14 : 24,
      right: this.compact ? 14 : 24,
      top: this.compact ? 12 : 18,
      bottom: this.compact ? 16 : 24
    })
    .alignItems(HorizontalAlign.Start)
  }
}
