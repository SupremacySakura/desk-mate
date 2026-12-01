/**
 * Quiet Squircle wired dual-display schematic (Host + USB-C AOA + HarmonyOS tablet/phone).
 */
@Component
export struct WiredLinkSchematic {
  @Prop @Watch('redraw') linked: boolean = false;
  @Prop @Watch('redraw') streaming: boolean = false;
  @Prop @Watch('redraw') disconnected: boolean = false;
  @Prop @Watch('redraw') peerDisconnected: boolean = false;
  @Prop @Watch('redraw') fps: number = 0;
  @Prop @Watch('redraw') codecText: string = '';
  @Prop @Watch('redraw') resolutionText: string = '';
  @Prop compact: boolean = false;
  @Prop @Watch('redraw') isPhone: boolean = false;
  @StorageProp('deskMateDarkMode') @Watch('redraw') darkMode: boolean = false;

  private settings: RenderingContextSettings = new RenderingContextSettings(true);
  private ctx: CanvasRenderingContext2D = new CanvasRenderingContext2D(this.settings);

  private redraw(): void {
    this.drawDiagram();
  }

  private drawRoundedRect(
    x: number,
    y: number,
    w: number,
    h: number,
    r: number
  ): void {
    this.ctx.beginPath();
    this.ctx.moveTo(x + r, y);
    this.ctx.lineTo(x + w - r, y);
    this.ctx.arcTo(x + w, y, x + w, y + r, r);
    this.ctx.lineTo(x + w, y + h - r);
    this.ctx.arcTo(x + w, y + h, x + w - r, y + h, r);
    this.ctx.lineTo(x + r, y + h);
    this.ctx.arcTo(x, y + h, x, y + h - r, r);
    this.ctx.lineTo(x, y + r);
    this.ctx.arcTo(x, y, x + r, y, r);
    this.ctx.closePath();
  }

  private drawDiagram(): void {
    const w: number = this.ctx.width;
    const h: number = this.ctx.height;
    if (w <= 10 || h <= 10) {
      return;
    }

    this.ctx.clearRect(0, 0, w, h);

    const accentColor: string = this.darkMode ? '#4F8BFF' : '#2563EB';
    const accentSoft: string = this.darkMode ? '#18253D' : '#EFF6FF';
    const positiveColor: string = this.darkMode ? '#34D399' : '#15803D';
    const warningColor: string = this.darkMode ? '#FBBF24' : '#B45309';
    const warningSoft: string = this.darkMode ? '#2C2412' : '#FFFBEB';
    const inkColor: string = this.darkMode ? '#F4F4F5' : '#18181B';
    const inkSecondary: string = this.darkMode ? '#A1A1AA' : '#5A5A60';
    const inkMuted: string = this.darkMode ? '#71717A' : '#8B8B92';
    const surfaceColor: string = this.darkMode ? '#181A1E' : '#FFFFFF';
    const subtleColor: string = this.darkMode ? '#212429' : '#ECECE8';
    const hairlineColor: string = this.darkMode ? '#2A2D33' : '#E2E1DC';
    const activeColor: string = this.streaming
      ? accentColor
      : (this.disconnected
        ? (this.peerDisconnected ? inkMuted : warningColor)
        : (this.linked ? positiveColor : inkMuted));

    // Subtle dot grid inside schematic canvas
    const step: number = 16;
    this.ctx.fillStyle = hairlineColor;
    for (let gx: number = 14; gx < w - 10; gx += step) {
      for (let gy: number = 14; gy < h - 10; gy += step) {
        this.ctx.beginPath();
        this.ctx.arc(gx, gy, 0.9, 0, Math.PI * 2);
        this.ctx.fill();
      }
    }

    const cy: number = h * 0.5;
    const macW: number = Math.min(w * (this.compact ? 0.34 : 0.33), this.compact ? 98 : 122);
    const macH: number = macW * 0.64;
    const macX: number = w * (this.compact ? 0.08 : 0.12);
    const macY: number = cy - macH * 0.54;

    const padW: number = Math.min(w * (this.compact ? 0.36 : 0.35), this.compact ? 106 : 132);
    const padH: number = this.isPhone ? padW * 0.58 : padW * 0.68;
    const padX: number = w * (this.compact ? 0.92 : 0.88) - padW;
    const padY: number = cy - padH * 0.46;

    // Smooth USB-C link connector
    const busStartX: number = macX + macW;
    const busStartY: number = cy;
    const busEndX: number = padX;
    const busEndY: number = cy;
    const busMidX: number = (busStartX + busEndX) * 0.5;

    this.ctx.strokeStyle = this.disconnected
      ? (this.peerDisconnected ? hairlineColor : warningColor)
      : (this.linked ? activeColor : hairlineColor);
    this.ctx.lineWidth = this.linked && !this.disconnected ? 1.8 : 1.3;
    if (this.disconnected) {
      this.ctx.setLineDash([4, 4]);
    }
    this.ctx.beginPath();
    this.ctx.moveTo(busStartX, busStartY);
    this.ctx.lineTo(busEndX, busEndY);
    this.ctx.stroke();
    if (this.disconnected) {
      this.ctx.setLineDash([]);
    }

    // Central USB-C pill badge
    const pillW: number = 42;
    const pillH: number = 18;
    this.drawRoundedRect(busMidX - pillW * 0.5, cy - pillH * 0.5, pillW, pillH, 9);
    this.ctx.fillStyle = this.disconnected
      ? (this.peerDisconnected ? subtleColor : warningSoft)
      : (this.linked ? accentSoft : subtleColor);
    this.ctx.fill();
    this.ctx.strokeStyle = this.disconnected
      ? (this.peerDisconnected ? hairlineColor : warningColor)
      : (this.linked ? activeColor : hairlineColor);
    this.ctx.lineWidth = 1.0;
    this.ctx.stroke();

    this.ctx.fillStyle = this.disconnected
      ? (this.peerDisconnected ? inkMuted : warningColor)
      : (this.linked ? activeColor : inkMuted);
    this.ctx.font = '600 9px monospace';
    this.ctx.textAlign = 'center';
    this.ctx.fillText('USB-C', busMidX, cy + 3.2);

    // 1. Primary Mac display tile
    this.drawRoundedRect(macX, macY, macW, macH, 10);
    this.ctx.fillStyle = surfaceColor;
    this.ctx.fill();
    this.ctx.strokeStyle = hairlineColor;
    this.ctx.lineWidth = 1.2;
    this.ctx.stroke();

    const macCenterX: number = macX + macW * 0.5;
    const standBottom: number = macY + macH + 9;
    this.ctx.strokeStyle = inkMuted;
    this.ctx.lineWidth = 1.2;
    this.ctx.beginPath();
    this.ctx.moveTo(macCenterX, macY + macH);
    this.ctx.lineTo(macCenterX, standBottom);
    this.ctx.moveTo(macCenterX - macW * 0.16, standBottom);
    this.ctx.lineTo(macCenterX + macW * 0.16, standBottom);
    this.ctx.stroke();

    this.ctx.fillStyle = inkColor;
    this.ctx.font = this.compact ? '500 10.5px sans-serif' : '600 11.5px sans-serif';
    this.ctx.textAlign = 'center';
    this.ctx.fillText('电脑主屏', macCenterX, macY + macH * 0.48);

    this.ctx.fillStyle = inkMuted;
    this.ctx.font = '400 9.5px monospace';
    this.ctx.fillText('HOST', macCenterX, macY + macH * 0.72);

    // 2. HarmonyOS Tablet / Phone extended display tile
    const cornerRadius: number = this.isPhone ? 12 : 10;
    this.drawRoundedRect(padX, padY, padW, padH, cornerRadius);
    this.ctx.fillStyle = this.streaming ? accentSoft : surfaceColor;
    this.ctx.fill();
    this.ctx.strokeStyle = this.linked ? activeColor : hairlineColor;
    this.ctx.lineWidth = this.linked ? 1.5 : 1.2;
    this.ctx.stroke();

    // Active status dot in top-right of device screen
    this.ctx.fillStyle = activeColor;
    this.ctx.beginPath();
    this.ctx.arc(padX + padW - 10, padY + 10, 2.8, 0, Math.PI * 2);
    this.ctx.fill();

    const padCenterX: number = padX + padW * 0.5;
    this.ctx.fillStyle = this.streaming ? accentColor : inkColor;
    this.ctx.font = this.compact ? '600 10.5px sans-serif' : '600 11.5px sans-serif';
    this.ctx.textAlign = 'center';
    this.ctx.fillText(
      this.streaming && this.fps > 0 ? `${this.fps} FPS` : (this.isPhone ? '手机副屏' : '扩展副屏'),
      padCenterX,
      padY + padH * 0.48
    );

    this.ctx.fillStyle = this.disconnected
      ? (this.peerDisconnected ? inkMuted : warningColor)
      : (this.linked ? inkSecondary : inkMuted);
    this.ctx.font = '400 9.5px monospace';
    const subText: string = this.streaming
      ? (this.codecText.length > 0 ? this.codecText : 'LIVE')
      : (this.disconnected ? 'DISCONNECTED' : (this.linked ? 'USB READY' : 'STANDBY'));
    this.ctx.fillText(subText, padCenterX, padY + padH * 0.72);
  }

  build() {
    Column({ space: 0 }) {
      Row({ space: 8 }) {
        Text('有线链路拓扑')
          .fontSize(12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink'))
          .layoutWeight(1)

        Row({ space: 5 }) {
          Row()
            .width(6)
            .height(6)
            .borderRadius(3)
            .backgroundColor(this.streaming
              ? $r('app.color.dm_accent')
              : (this.disconnected
                ? (this.peerDisconnected ? $r('app.color.dm_ink_muted') : $r('app.color.dm_warning'))
                : (this.linked ? $r('app.color.dm_positive') : $r('app.color.dm_ink_muted'))))
          Text(this.streaming
            ? '推流中'
            : (this.disconnected
              ? (this.peerDisconnected ? '已断开' : '连接中断')
              : (this.linked ? 'USB 已连接' : '待连接')))
            .fontSize(11)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.streaming
              ? $r('app.color.dm_accent')
              : (this.disconnected
                ? (this.peerDisconnected ? $r('app.color.dm_ink_secondary') : $r('app.color.dm_warning'))
                : (this.linked ? $r('app.color.dm_positive') : $r('app.color.dm_ink_secondary'))))
        }
        .padding({ left: 8, right: 8, top: 3, bottom: 3 })
        .backgroundColor(this.streaming
          ? $r('app.color.dm_accent_soft')
          : (this.disconnected
            ? (this.peerDisconnected ? $r('app.color.dm_subtle') : $r('app.color.dm_warning_soft'))
            : (this.linked ? $r('app.color.dm_positive_soft') : $r('app.color.dm_subtle'))))
        .border({
          width: 0.8,
          color: this.streaming
            ? $r('app.color.dm_accent_border')
            : (this.disconnected
              ? (this.peerDisconnected ? $r('app.color.dm_hairline') : $r('app.color.dm_warning_border'))
              : (this.linked ? $r('app.color.dm_positive_border') : $r('app.color.dm_hairline')))
        })
        .borderRadius(999)
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 11, bottom: 10 })

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)

      Canvas(this.ctx)
        .width('100%')
        .height(this.compact ? (this.isPhone ? 152 : 172) : 210)
        .backgroundColor($r('app.color.dm_canvas'))
        .onReady(() => this.drawDiagram())
        .onAreaChange(() => this.drawDiagram())

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)

      Row({ space: 8 }) {
        Text('USB-C AOA 直连')
          .fontSize(11)
          .fontColor($r('app.color.dm_ink_muted'))
        Text(this.disconnected
          ? (this.peerDisconnected ? '电脑端已主动断开' : '会话已意外中断')
          : (this.resolutionText.length > 0
            ? `${this.codecText || 'HEVC'} · ${this.resolutionText}`
            : (this.linked ? '正在同步分辨率' : '等待数据线握手')))
          .fontSize(11)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink_secondary'))
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .layoutWeight(1)
          .textAlign(TextAlign.End)
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 10, bottom: 10 })
      .backgroundColor($r('app.color.dm_surface'))
    }
    .width('100%')
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(16)
    .clip(true)
  }
}
