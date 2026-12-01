import { codecDisplayName } from '../deskmate/UiModels';
import { StudioGlyph } from './StudioGlyph';
import { WiredLinkSchematic } from './WiredLinkSchematic';

@Component
export struct HomeView {
  @Prop compact: boolean = false;
  @Prop isPhone: boolean = false;
  @Prop linkState: string = 'searching';
  @Prop frameReady: boolean = false;
  @Prop disconnected: boolean = false;
  @Prop peerDisconnected: boolean = false;
  @Prop fps: number = 0;
  @Prop bitrateMbps: number = 0;
  @Prop activeCodec: string = '';
  @Prop activeResolution: string = '';
  @Prop preferredCodec: string = 'auto';
  @Prop statusTitleText: string = '';
  @Prop statusDetailText: string = '';

  onRetryUsb: () => void = () => {};
  onReconnect: () => void = () => {};
  onEnterDisplay: () => void = () => {};
  onOpenSettings: () => void = () => {};
  onOpenDiagnostics: () => void = () => {};

  private deviceLabel(): string {
    return this.isPhone ? '手机' : '平板';
  }

  @Builder
  private primaryButton(label: string, onTap: () => void, fullWidth: boolean) {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 4 }) {
        Text(label)
          .fontSize(13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_accent_fg'))
        StudioGlyph({
          name: 'chevron-right',
          glyphSize: 18,
          color: $r('app.color.dm_accent_fg')
        })
      }
      .width(fullWidth ? '100%' : 'auto')
      .justifyContent(FlexAlign.Center)
      .alignItems(VerticalAlign.Center)
      .padding({
        left: fullWidth ? 18 : 22,
        right: fullWidth ? 18 : 22,
        top: fullWidth ? 12 : 10,
        bottom: fullWidth ? 12 : 10
      })
    }
    .width(fullWidth ? '100%' : 'auto')
    .backgroundColor($r('app.color.dm_accent'))
    .borderRadius(999)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
    .onClick(onTap)
  }

  @Builder
  private stepRow(num: string, text: string) {
    Row({ space: 12 }) {
      Text(num)
        .fontSize(12)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_accent'))
        .width(18)
      Text(text)
        .fontSize(13)
        .fontColor($r('app.color.dm_ink_secondary'))
        .layoutWeight(1)
    }
    .width('100%')
    .padding({ top: 10, bottom: 10, left: 14, right: 14 })
  }

  @Builder
  private connectionGuideCard() {
    Column() {
      this.stepRow('1', '确保电脑端的 DeskMate 已启动运行')
      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)
      this.stepRow('2', `使用高速 USB-C 数据线连接电脑与${this.deviceLabel()}`)
      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)
      this.stepRow('3', '系统弹出访问确认时点击允许 USB 配件连接')
    }
    .width('100%')
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(18)
    .clip(true)
  }

  @Builder
  private liveSpecCard() {
    Column({ space: 0 }) {
      Row({ space: 12 }) {
        Text('显示规格')
          .fontSize(12)
          .fontColor($r('app.color.dm_ink_muted'))
          .width(68)
        Text(`${this.activeCodec || codecDisplayName(this.preferredCodec)} · ${this.activeResolution || '协商中'}`)
          .fontSize(13)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink'))
          .layoutWeight(1)
      }
      .width('100%')
      .padding({ left: 14, right: 14, top: 11, bottom: 11 })

      if (this.frameReady) {
        Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)
        Row({ space: 12 }) {
          Text('实时性能')
            .fontSize(12)
            .fontColor($r('app.color.dm_accent'))
            .width(68)
          Text(`${this.fps} FPS · ${this.bitrateMbps.toFixed(1)} Mbps · 触控就绪`)
            .fontSize(13)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
            .layoutWeight(1)
        }
        .width('100%')
        .padding({ left: 14, right: 14, top: 11, bottom: 11 })
      }
    }
    .width('100%')
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(18)
    .clip(true)
  }

  build() {
    if (this.compact) {
      Column({ space: 14 }) {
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

        Column({ space: 6 }) {
          Text(this.statusTitleText)
            .fontSize(20)
            .fontWeight(FontWeight.Medium)
            .letterSpacing(-0.3)
            .fontColor($r('app.color.dm_ink'))

          Text(this.statusDetailText)
            .fontSize(13)
            .lineHeight(19.5)
            .fontColor($r('app.color.dm_ink_secondary'))
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)

        if (this.linkState === 'error') {
          this.primaryButton('重试 USB 连接', () => this.onRetryUsb(), true)
        } else if (this.disconnected) {
          this.primaryButton('重新连接', () => this.onReconnect(), true)
        } else if (this.frameReady) {
          this.primaryButton(this.isPhone ? '进入横屏扩展桌面' : '进入扩展桌面', () => this.onEnterDisplay(), true)
        }

        if (this.linkState === 'searching' || this.linkState === 'authorizing') {
          this.connectionGuideCard()
        } else if (this.linkState === 'connected' && !this.disconnected) {
          this.liveSpecCard()
        }
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 20 })
      .alignItems(HorizontalAlign.Start)
    } else {
      Row({ space: 24 }) {
        Column({ space: 12 }) {
          WiredLinkSchematic({
            linked: this.linkState === 'connected' || this.linkState === 'disconnected',
            streaming: this.frameReady,
            disconnected: this.disconnected,
            peerDisconnected: this.peerDisconnected,
            fps: this.fps,
            codecText: this.activeCodec,
            resolutionText: this.activeResolution,
            compact: false,
            isPhone: this.isPhone
          })
        }
        .width('44%')
        .alignItems(HorizontalAlign.Start)

        Column({ space: 14 }) {
          Text(this.statusTitleText)
            .fontSize(24)
            .fontWeight(FontWeight.Medium)
            .letterSpacing(-0.3)
            .fontColor($r('app.color.dm_ink'))

          Text(this.statusDetailText)
            .fontSize(13.5)
            .lineHeight(20)
            .fontColor($r('app.color.dm_ink_secondary'))

          if (this.linkState === 'searching' || this.linkState === 'authorizing') {
            this.connectionGuideCard()
          } else if (this.linkState === 'connected' && !this.disconnected) {
            this.liveSpecCard()
          }

          if (this.linkState === 'error') {
            Row() {
              this.primaryButton('重试 USB 连接', () => this.onRetryUsb(), false)
            }.margin({ top: 2 })
          } else if (this.disconnected) {
            Row() {
              this.primaryButton('重新连接', () => this.onReconnect(), false)
            }.margin({ top: 2 })
          } else if (this.frameReady) {
            Row() {
              this.primaryButton('进入扩展桌面', () => this.onEnterDisplay(), false)
            }.margin({ top: 2 })
          }

          Row({ space: 10 }) {
            Button('编码与浮窗设置', { type: ButtonType.Normal })
              .height(38)
              .padding({ left: 16, right: 16 })
              .fontSize(12.5)
              .fontColor($r('app.color.dm_ink'))
              .backgroundColor($r('app.color.dm_subtle'))
              .borderRadius(12)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
              .onClick(() => this.onOpenSettings())

            Button('查看连接诊断', { type: ButtonType.Normal })
              .height(38)
              .padding({ left: 16, right: 16 })
              .fontSize(12.5)
              .fontColor($r('app.color.dm_accent'))
              .backgroundColor($r('app.color.dm_accent_soft'))
              .borderRadius(12)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
              .onClick(() => this.onOpenDiagnostics())
          }.margin({ top: 2 })
        }
        .width('56%')
        .alignItems(HorizontalAlign.Start)
      }
      .width('100%')
      .constraintSize({ maxWidth: 1000 })
      .padding({ left: 28, right: 28, top: 20, bottom: 20 })
      .alignItems(VerticalAlign.Center)
    }
  }
}
