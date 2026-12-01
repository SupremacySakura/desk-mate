import { DiagnosticRow } from '../deskmate/UiModels';
import { StudioGlyph } from './StudioGlyph';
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
  @Prop rows: Array<DiagnosticRow> = [];

  onReconnectUsb: () => void = () => {};
  onBackSettings: () => void = () => {};
  onBackHome: () => void = () => {};

  @Builder
  private diagnosticsRowsCard() {
    Column() {
      ForEach(this.rows, (row: DiagnosticRow, index: number) => {
        Column() {
          if (index > 0) {
            Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)
          }
          Row({ space: 12 }) {
            Text(row.label)
              .fontSize(this.compact ? 12 : 12.5)
              .fontColor($r('app.color.dm_ink_muted'))
              .width(this.compact ? 76 : 96)
            Text(row.value)
              .fontSize(this.compact ? 12 : 12.5)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
              .layoutWeight(1)
          }.width('100%').padding({ top: 10, bottom: 10, left: 14, right: 14 })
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

  build() {
    if (this.compact) {
      Column({ space: 12 }) {
        Text('连接与解码诊断')
          .fontSize(19)
          .fontWeight(FontWeight.Medium)
          .letterSpacing(-0.3)
          .fontColor($r('app.color.dm_ink'))
          .width('100%')

        this.diagnosticsRowsCard()
        this.reconnectUsbButton(42)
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
        }
        .width('35%')
        .alignItems(HorizontalAlign.Start)

        Column({ space: 12 }) {
          Text('连接与解码诊断')
            .fontSize(20)
            .fontWeight(FontWeight.Medium)
            .letterSpacing(-0.3)
            .fontColor($r('app.color.dm_ink'))
            .width('100%')

          this.diagnosticsRowsCard()

          Row({ space: 10 }) {
            Button({ type: ButtonType.Normal }) {
              Row({ space: 4 }) {
                StudioGlyph({
                  name: 'back',
                  glyphSize: 18,
                  color: $r('app.color.dm_ink_secondary')
                })
                Text('返回系统设置')
                  .fontSize(12)
                  .fontColor($r('app.color.dm_ink_secondary'))
              }
              .alignItems(VerticalAlign.Center)
            }
              .height(38)
              .padding({ left: 16, right: 16 })
              .backgroundColor($r('app.color.dm_subtle'))
              .borderRadius(12)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
              .accessibilityText('返回系统设置')
              .onClick(() => this.onBackSettings())

            Button('返回主页', { type: ButtonType.Normal })
              .height(38)
              .padding({ left: 16, right: 16 })
              .fontSize(12)
              .fontColor($r('app.color.dm_accent'))
              .backgroundColor($r('app.color.dm_accent_soft'))
              .borderRadius(12)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
              .onClick(() => this.onBackHome())
          }
        }
        .width('65%')
        .alignItems(HorizontalAlign.Start)
      }
      .width('100%')
      .constraintSize({ maxWidth: 1000 })
      .padding({ left: 28, right: 28, top: 18, bottom: 24 })
      .alignItems(VerticalAlign.Top)
    }
  }
}
