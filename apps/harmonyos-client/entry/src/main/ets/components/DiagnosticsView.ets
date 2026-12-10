import { ClientFaultKind } from '../deskmate/ConnectionDiagnostics';
import { DiagnosticRow } from '../deskmate/UiModels';
import { WiredLinkSchematic } from './WiredLinkSchematic';

@Component
export struct DiagnosticsView {
  @Prop compact: boolean = false;
  @Prop isPhone: boolean = false;
  @Prop linkState: string = 'searching';
  @Prop frameReady: boolean = false;
  @Prop disconnected: boolean = false;
  @Prop peerDisconnected: boolean = false;
  @Prop fps: number = 0;
  @Prop activeCodec: string = '';
  @Prop activeResolution: string = '';
  @Prop faultKind: ClientFaultKind = 'none';
  @Prop faultTitle: string = '';
  @Prop faultDetail: string = '';
  @Prop faultIsWarning: boolean = false;
  @Prop copiedSummary: boolean = false;
  @Prop rows: Array<DiagnosticRow> = [];

  onReconnectUsb: () => void = () => {};
  onCopySummary: () => void = () => {};
  onBackSettings: () => void = () => {};
  onBackHome: () => void = () => {};

  @Builder
  private faultAttributionCard() {
    if (this.faultKind !== 'none' && this.faultTitle.length > 0) {
      Column({ space: 4 }) {
        Text(this.faultTitle)
          .fontSize(13)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink'))
          .width('100%')
        Text(this.faultDetail)
          .fontSize(12)
          .lineHeight(17.5)
          .fontColor($r('app.color.dm_ink_secondary'))
          .width('100%')
      }
      .width('100%')
      .padding({ left: 14, right: 14, top: 12, bottom: 12 })
      .backgroundColor(this.faultIsWarning ? $r('app.color.dm_warning_soft') : $r('app.color.dm_surface'))
      .border({
        width: 0.8,
        color: this.faultIsWarning ? $r('app.color.dm_warning_border') : $r('app.color.dm_hairline')
      })
      .borderRadius(16)
      .alignItems(HorizontalAlign.Start)
    }
  }

  @Builder
  private diagnosticsRowsCard() {
    Column() {
      ForEach(this.rows, (row: DiagnosticRow, index: number) => {
        Column() {
          if (index > 0) {
            Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 14, right: 14 })
          }
          Row({ space: 12 }) {
            Text(row.label)
              .fontSize(this.compact ? 12 : 12.5)
              .fontColor($r('app.color.dm_ink_muted'))
              .width(this.compact ? 76 : 96)
            Text(row.value)
              .fontSize(this.compact ? 12 : 12.5)
              .lineHeight(18)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
              .fontFeature('"tnum" 1')
              .layoutWeight(1)
          }.width('100%').alignItems(VerticalAlign.Top).padding({ top: 10, bottom: 10, left: 14, right: 14 })
        }.width('100%')
      }, (row: DiagnosticRow) => `${row.label}:${row.value}`)
    }
    .width('100%')
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(18)
    .clip(true)
  }

  @Builder
  private reconnectUsbButton(height: number) {
    Button('重新握手 USB 连接', { type: ButtonType.Normal })
      .width('100%')
      .height(height)
      .fontSize(12.5)
      .fontWeight(FontWeight.Medium)
      .fontColor($r('app.color.dm_accent'))
      .backgroundColor($r('app.color.dm_accent_soft'))
      .borderRadius(12)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
      .onClick(() => this.onReconnectUsb())
  }

  @Builder
  private copySummaryButton(height: number) {
    Button(this.copiedSummary ? '已复制诊断摘要' : '复制诊断摘要', { type: ButtonType.Normal })
      .width('100%')
      .height(height)
      .fontSize(12.5)
      .fontWeight(FontWeight.Medium)
      .fontColor($r('app.color.dm_ink'))
      .backgroundColor($r('app.color.dm_surface'))
      .border({ width: 0.8, color: $r('app.color.dm_hairline') })
      .borderRadius(12)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
      .onClick(() => this.onCopySummary())
  }

  build() {
    if (this.compact) {
      Column({ space: 12 }) {
        Text('实时遥测与链路快照')
          .fontSize(13)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink_secondary'))
          .width('100%')

        this.faultAttributionCard()
        this.diagnosticsRowsCard()
        this.reconnectUsbButton(42)
        this.copySummaryButton(42)
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 20 })
      .alignItems(HorizontalAlign.Start)
    } else {
      Row({ space: 24 }) {
        Column({ space: 10 }) {
          WiredLinkSchematic({
            linked: this.linkState === 'connected' || this.linkState === 'disconnected',
            streaming: this.frameReady,
            disconnected: this.disconnected,
            peerDisconnected: this.peerDisconnected,
            fps: this.fps,
            codecText: this.activeCodec,
            resolutionText: this.activeResolution,
            compact: true,
            isPhone: this.isPhone
          })

          this.reconnectUsbButton(38)
          this.copySummaryButton(38)
        }
        .width('35%')
        .alignItems(HorizontalAlign.Start)

        Column({ space: 12 }) {
          Text('实时遥测与链路快照')
            .fontSize(13)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink_secondary'))
            .width('100%')

          this.faultAttributionCard()
          this.diagnosticsRowsCard()
        }
        .width('65%')
        .alignItems(HorizontalAlign.Start)
      }
      .width('100%')
      .constraintSize({ maxWidth: 1040 })
      .padding({ left: 24, right: 24, top: 18, bottom: 24 })
      .alignItems(VerticalAlign.Top)
    }
  }
}
