import { StudioGlyph } from './StudioGlyph';

@Component
export struct DisplayHudOverlay {
  @Prop isPhone: boolean = false;
  @Prop controlsExpanded: boolean = false;
  @Prop showFps: boolean = false;
  @Prop rxFps: number = 0;
  @Prop fps: number = 0;
  @Prop bitrateMbps: number = 0;
  @Prop activeCodec: string = '';
  @Prop activeResolution: string = '';
  @Prop dropRatePct: number = 0;
  @Prop linkRttMs: number = -1;
  @Prop decodeAvgMs: number = -1;
  @Prop batteryLevel: number = -1;
  @Prop padLeft: number = 14;
  @Prop padRight: number = 14;
  @Prop padTop: number = 10;

  onReturnHome: () => void = () => {};
  onToggleControls: () => void = () => {};

  build() {
    Row({ space: 8 }) {
      if (this.controlsExpanded) {
        Button({ type: ButtonType.Normal }) {
          Row({ space: 4 }) {
            StudioGlyph({
              name: 'back',
              glyphSize: 18,
              color: '#F4F4F6'
            })
            Text('返回主页')
              .fontSize(this.isPhone ? 12 : 12.5)
              .fontWeight(FontWeight.Medium)
              .fontColor('#F4F4F6')
          }
          .alignItems(VerticalAlign.Center)
        }
          .height(this.isPhone ? 34 : 38)
          .padding({ left: this.isPhone ? 12 : 14, right: this.isPhone ? 12 : 14 })
          .backgroundColor('#D916171B')
          .border({ width: 0.8, color: '#22FFFFFF' })
          .borderRadius(999)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .transition(TransitionEffect.OPACITY
            .combine(TransitionEffect.scale({ x: 0.95, y: 0.95, centerX: '100%', centerY: '50%' }))
            .animation({ duration: 180, curve: Curve.EaseOut }))
          .accessibilityText('返回主页')
          .onClick(() => this.onReturnHome())
      }
      Button({ type: ButtonType.Normal }) {
        StudioGlyph({
          name: 'chevron-down',
          glyphSize: 18,
          color: '#F4F4F6'
        })
          .rotate({ angle: this.controlsExpanded ? 180 : 0 })
      }
      .width(this.isPhone ? 34 : 38)
      .height(this.isPhone ? 34 : 38)
      .borderRadius(999)
      .backgroundColor('#D916171B')
      .border({ width: 0.8, color: '#22FFFFFF' })
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
      .accessibilityText(this.controlsExpanded ? '收起显示工具栏' : '展开显示工具栏')
      .onClick(() => this.onToggleControls())

      Blank()

      if (this.showFps) {
        Column({ space: this.isPhone ? 3 : 4 }) {
          Row({ space: this.isPhone ? 6 : 9 }) {
            Row()
              .width(6)
              .height(6)
              .borderRadius(3)
              .backgroundColor('#4C8DFF')
            Row({ space: 3 }) {
              Text(`Rx ${this.rxFps} / Rd ${this.fps}`)
                .fontSize(this.isPhone ? 11 : 12.5)
                .fontWeight(FontWeight.Bold)
                .fontColor('#F4F4F6')
              Text('FPS')
                .fontSize(this.isPhone ? 9.5 : 10.5)
                .fontColor('#9194A0')
            }
            Divider().vertical(true).height(11).color('#2E313A')
            Row({ space: 3 }) {
              Text(`${this.bitrateMbps.toFixed(1)}`)
                .fontSize(this.isPhone ? 11 : 12.5)
                .fontWeight(FontWeight.Bold)
                .fontColor('#F4F4F6')
              Text('Mbps')
                .fontSize(this.isPhone ? 9.5 : 10.5)
                .fontColor('#9194A0')
            }
            Divider().vertical(true).height(11).color('#2E313A')
            Text(this.activeCodec.length > 0 ? this.activeCodec : '--')
              .fontSize(this.isPhone ? 10.5 : 11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor('#F4F4F6')
            if (this.activeResolution.length > 0) {
              Divider().vertical(true).height(11).color('#2E313A')
              Text(this.activeResolution)
                .fontSize(this.isPhone ? 10.5 : 11.5)
                .fontColor('#9194A0')
            }
          }
          Row({ space: this.isPhone ? 6 : 9 }) {
            Text(`丢帧 ${this.dropRatePct.toFixed(2)}%`)
              .fontSize(this.isPhone ? 10 : 11)
              .fontColor(this.dropRatePct > 0 ? '#F8717D' : '#A3A6B1')
            Divider().vertical(true).height(10).color('#2E313A')
            Text(`链路 ${this.linkRttMs >= 0 ? this.linkRttMs.toFixed(1) + ' ms' : '--'}`)
              .fontSize(this.isPhone ? 10 : 11)
              .fontColor('#A3A6B1')
            Divider().vertical(true).height(10).color('#2E313A')
            Text(`解码 ${this.decodeAvgMs >= 0 ? this.decodeAvgMs.toFixed(2) + ' ms' : '--'}`)
              .fontSize(this.isPhone ? 10 : 11)
              .fontColor('#A3A6B1')
            if (this.batteryLevel >= 0) {
              Divider().vertical(true).height(10).color('#2E313A')
              Text(`电量 ${this.batteryLevel}%`)
                .fontSize(this.isPhone ? 10 : 11)
                .fontColor('#A3A6B1')
            }
          }
        }
        .alignItems(HorizontalAlign.End)
        .padding({
          left: this.isPhone ? 10 : 14,
          right: this.isPhone ? 10 : 14,
          top: this.isPhone ? 6 : 7,
          bottom: this.isPhone ? 6 : 7
        })
        .backgroundColor('#D916171B')
        .borderRadius(16)
        .border({ width: 0.8, color: '#22FFFFFF' })
        .hitTestBehavior(HitTestMode.None)
      }
    }
    .width('100%')
    .padding({
      left: this.padLeft,
      right: this.padRight,
      top: this.padTop
    })
    .hitTestBehavior(HitTestMode.Transparent)
    .zIndex(2)
  }
}
