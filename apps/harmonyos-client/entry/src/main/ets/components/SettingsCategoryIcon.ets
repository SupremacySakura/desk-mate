import { SettingsCategory } from '../deskmate/UiModels';

@Component
export struct SettingsCategoryIcon {
  @Prop @Watch('redraw') category: SettingsCategory = 'video';
  @Prop @Watch('redraw') active: boolean = false;
  @StorageProp('deskMateDarkMode') @Watch('redraw') darkMode: boolean = false;

  private settings: RenderingContextSettings = new RenderingContextSettings(true);
  private ctx: CanvasRenderingContext2D = new CanvasRenderingContext2D(this.settings);

  private redraw(): void {
    this.drawIcon();
  }

  private strokeRoundedRect(x: number, y: number, w: number, h: number, r: number): void {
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
    this.ctx.stroke();
  }

  private drawIcon(): void {
    const w: number = this.ctx.width;
    const h: number = this.ctx.height;
    if (w <= 4 || h <= 4) {
      return;
    }
    this.ctx.clearRect(0, 0, w, h);
    const color: string = this.active
      ? (this.darkMode ? '#4F8BFF' : '#2563EB')
      : (this.darkMode ? '#A1A1AA' : '#5A5A60');
    this.ctx.strokeStyle = color;
    this.ctx.fillStyle = color;
    this.ctx.lineWidth = 1.5;
    this.ctx.lineCap = 'round';
    this.ctx.lineJoin = 'round';

    const s: number = Math.min(w, h);
    const ox: number = (w - s) * 0.5;
    const oy: number = (h - s) * 0.5;

    if (this.category === 'video') {
      this.strokeRoundedRect(ox + s * 0.1, oy + s * 0.24, s * 0.54, s * 0.52, s * 0.12);
      this.ctx.beginPath();
      this.ctx.moveTo(ox + s * 0.64, oy + s * 0.42);
      this.ctx.lineTo(ox + s * 0.9, oy + s * 0.28);
      this.ctx.lineTo(ox + s * 0.9, oy + s * 0.72);
      this.ctx.lineTo(ox + s * 0.64, oy + s * 0.58);
      this.ctx.closePath();
      this.ctx.stroke();
    } else if (this.category === 'display') {
      this.strokeRoundedRect(ox + s * 0.1, oy + s * 0.16, s * 0.8, s * 0.54, s * 0.1);
      this.ctx.beginPath();
      this.ctx.moveTo(ox + s * 0.36, oy + s * 0.84);
      this.ctx.lineTo(ox + s * 0.64, oy + s * 0.84);
      this.ctx.moveTo(ox + s * 0.5, oy + s * 0.7);
      this.ctx.lineTo(ox + s * 0.5, oy + s * 0.84);
      this.ctx.stroke();
    } else if (this.category === 'perf') {
      this.ctx.beginPath();
      this.ctx.moveTo(ox + s * 0.14, oy + s * 0.34);
      this.ctx.lineTo(ox + s * 0.86, oy + s * 0.34);
      this.ctx.moveTo(ox + s * 0.14, oy + s * 0.66);
      this.ctx.lineTo(ox + s * 0.86, oy + s * 0.66);
      this.ctx.stroke();
      this.ctx.beginPath();
      this.ctx.arc(ox + s * 0.36, oy + s * 0.34, s * 0.1, 0, Math.PI * 2);
      this.ctx.fill();
      this.ctx.beginPath();
      this.ctx.arc(ox + s * 0.66, oy + s * 0.66, s * 0.1, 0, Math.PI * 2);
      this.ctx.fill();
    } else {
      this.ctx.beginPath();
      this.ctx.arc(ox + s * 0.5, oy + s * 0.5, s * 0.38, 0, Math.PI * 2);
      this.ctx.stroke();
      this.ctx.beginPath();
      this.ctx.arc(ox + s * 0.5, oy + s * 0.33, s * 0.055, 0, Math.PI * 2);
      this.ctx.fill();
      this.ctx.beginPath();
      this.ctx.moveTo(ox + s * 0.5, oy + s * 0.46);
      this.ctx.lineTo(ox + s * 0.5, oy + s * 0.68);
      this.ctx.stroke();
    }
  }

  build() {
    Canvas(this.ctx)
      .width(18)
      .height(18)
      .onReady(() => this.drawIcon())
      .onAreaChange(() => this.drawIcon())
  }
}
