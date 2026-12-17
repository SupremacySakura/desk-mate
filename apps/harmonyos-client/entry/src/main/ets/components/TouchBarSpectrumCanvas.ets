export const DEFAULT_SPECTRUM: Array<number> = [18, 28, 40, 56, 72, 64, 52, 44, 36, 28, 22, 16];
const SPECTRUM_PALETTE: Array<string> = [
  '#00E5FF', '#12D6FF', '#28C0FF', '#3D9FFF',
  '#4C82FF', '#6675FF', '#806BFF', '#9B63FF',
  '#B85CFF', '#D458E0', '#EE54BD', '#FF5CA8'
];

/**
 * Isolated hardware-accelerated Canvas equalizer so 30fps bar interpolation
 * never depends on ArkUI ForEach keys and never triggers parent tree diffs.
 */
@Component
export struct TouchBarSpectrumCanvas {
  @Prop @Watch('onInputChanged') bands: Array<number> = DEFAULT_SPECTRUM;
  @Prop @Watch('onInputChanged') spectrumSeq: number = 0;
  @Prop @Watch('onInputChanged') playing: boolean = false;
  @Prop barWidth: number = 2.8;
  @Prop barGap: number = 2.0;
  @Prop canvasWidth: number = 58;
  @Prop canvasHeight: number = 32;
  @Prop @Watch('onInputChanged') reduceMotion: boolean = false;

  private readonly settings: RenderingContextSettings = new RenderingContextSettings(true);
  private readonly ctx: CanvasRenderingContext2D = new CanvasRenderingContext2D(this.settings);
  private displayLevels: Array<number> = [10, 12, 16, 20, 24, 20, 16, 14, 12, 10, 9, 8];
  private animTimerId: number = -1;
  private phase: number = 0;
  private ready: boolean = false;

  aboutToAppear(): void {
    this.syncLoop();
  }

  aboutToDisappear(): void {
    this.stopLoop();
  }

  onInputChanged(): void {
    this.syncLoop();
    if (this.reduceMotion || this.animTimerId < 0) {
      for (let i: number = 0; i < 12; i++) {
        const src: number = i < this.bands.length ? this.bands[i] : 8;
        this.displayLevels[i] = this.playing ? Math.max(10, src) : 8;
      }
      this.drawFrame();
    }
  }

  private stopLoop(): void {
    if (this.animTimerId >= 0) {
      clearInterval(this.animTimerId);
      this.animTimerId = -1;
    }
  }

  private syncLoop(): void {
    if (this.reduceMotion) {
      this.stopLoop();
      return;
    }
    if (this.animTimerId < 0) {
      this.animTimerId = setInterval(() => {
        this.stepAndDraw();
      }, 33);
    }
  }

  private stepAndDraw(): void {
    this.phase += 0.24;
    let maxDelta: number = 0;
    for (let i: number = 0; i < 12; i++) {
      let target: number = 8;
      if (this.playing) {
        const raw: number = i < this.bands.length ? this.bands[i] : 16;
        const breath: number = Math.sin(this.phase * (1.2 + i * 0.14) + i * 0.65) * 6.0;
        target = Math.max(12, Math.min(255, raw + breath));
      }
      const cur: number = this.displayLevels[i];
      const rate: number = target > cur ? 0.56 : 0.28;
      const next: number = cur + (target - cur) * rate;
      this.displayLevels[i] = next;
      maxDelta = Math.max(maxDelta, Math.abs(target - next));
    }
    this.drawFrame();
    if (!this.playing && maxDelta < 0.6) {
      this.stopLoop();
    }
  }

  private drawCapsule(x: number, y: number, w: number, h: number, r: number): void {
    const rad: number = Math.min(r, w * 0.5, h * 0.5);
    this.ctx.beginPath();
    this.ctx.moveTo(x + rad, y);
    this.ctx.lineTo(x + w - rad, y);
    this.ctx.arcTo(x + w, y, x + w, y + rad, rad);
    this.ctx.lineTo(x + w, y + h - rad);
    this.ctx.arcTo(x + w, y + h, x + w - rad, y + h, rad);
    this.ctx.lineTo(x + rad, y + h);
    this.ctx.arcTo(x, y + h, x, y + h - rad, rad);
    this.ctx.lineTo(x, y + rad);
    this.ctx.arcTo(x, y, x + rad, y, rad);
    this.ctx.closePath();
    this.ctx.fill();
  }

  private drawFrame(): void {
    if (!this.ready) {
      return;
    }
    const w: number = this.ctx.width > 0 ? this.ctx.width : this.canvasWidth;
    const h: number = this.ctx.height > 0 ? this.ctx.height : this.canvasHeight;
    this.ctx.clearRect(0, 0, w, h);

    const count: number = 12;
    const totalW: number = count * this.barWidth + (count - 1) * this.barGap;
    const startX: number = Math.max(0, (w - totalW) * 0.5);

    for (let i: number = 0; i < count; i++) {
      const level: number = Math.max(8, Math.min(255, this.displayLevels[i]));
      const barH: number = Math.max(3, (level / 255.0) * (h - 2));
      const x: number = startX + i * (this.barWidth + this.barGap);
      const y: number = h - barH;
      const color: string = SPECTRUM_PALETTE[i % SPECTRUM_PALETTE.length];

      const grad: CanvasGradient = this.ctx.createLinearGradient(x, y, x, h);
      grad.addColorStop(0.0, '#FFFFFF');
      grad.addColorStop(0.28, color);
      grad.addColorStop(1.0, color);
      this.ctx.fillStyle = grad;
      this.drawCapsule(x, y, this.barWidth, barH, this.barWidth * 0.5);
    }
  }

  build() {
    Canvas(this.ctx)
      .width(this.canvasWidth)
      .height(this.canvasHeight)
      .flexShrink(0)
      .onReady(() => {
        this.ready = true;
        this.syncLoop();
        this.drawFrame();
      })
  }
}
