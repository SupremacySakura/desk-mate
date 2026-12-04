import { vibrator } from '@kit.SensorServiceKit';
import { rubberbandOffset, uiSpringAnimateParam } from '../deskmate/Motion';
import { StudioGlyph } from './StudioGlyph';

export type FluidSliderKind = 'volume' | 'brightness';

interface SliderParticle {
  active: boolean;
  x: number;
  y: number;
  vx: number;
  vy: number;
  life: number;
  maxLife: number;
  size: number;
  color: string;
  isMote: boolean;
}

const MAX_SLIDER_PARTICLES: number = 48;

function triggerFluidRatchetHaptic(enabled: boolean, strong: boolean = false): void {
  if (!enabled) {
    return;
  }
  setTimeout(() => {
    try {
      vibrator.startVibration(
        { type: 'time', duration: strong ? 10 : 5 },
        { usage: 'touch' }
      ).catch(() => {});
    } catch (_err) {
      // Ignore unsupported devices.
    }
  }, 0);
}

/**
 * Isolated Apple-design fluid Canvas + Particle slider for Touch Bar Volume and Brightness.
 * Keeps 60fps Canvas rendering strictly inside this component so parent keyboard/trackpad views never re-render.
 */
@Component
export struct TouchBarFluidSlider {
  @Prop kind: FluidSliderKind = 'volume';
  @Prop @Watch('onExternalValueChange') value: number = 65;
  @Prop isMuted: boolean = false;
  @Prop isPhone: boolean = false;
  @Prop reduceMotion: boolean = false;
  @Prop keyboardHaptics: boolean = true;

  onValueChange: (pct: number) => void = () => {};
  onToggleMute: () => void = () => {};
  onDismiss: () => void = () => {};

  @State private displayPct: number = 65;
  @State private isDragging: boolean = false;
  @State private rubberShiftVp: number = 0;

  private readonly settings: RenderingContextSettings = new RenderingContextSettings(true);
  private readonly ctx: CanvasRenderingContext2D = new CanvasRenderingContext2D(this.settings);
  private canvasW: number = 280;
  private canvasH: number = 30;
  private animTimerId: number = -1;
  private framePhase: number = 0;
  private particles: Array<SliderParticle> = [];
  private lastTouchX: number = 0;
  private lastTouchMs: number = 0;
  private lastHapticBucket: number = -1;
  private lastMilestoneBucket: number = -1;
  private pendingValue: number = 65;

  aboutToAppear(): void {
    this.displayPct = Math.max(0, Math.min(100, Math.round(this.value)));
    this.pendingValue = this.displayPct;
    this.lastHapticBucket = Math.floor(this.displayPct / 5);
    this.lastMilestoneBucket = Math.floor(this.displayPct / 25);
    for (let i: number = 0; i < MAX_SLIDER_PARTICLES; i++) {
      this.particles.push({
        active: false,
        x: 0,
        y: 0,
        vx: 0,
        vy: 0,
        life: 0,
        maxLife: 1,
        size: 2,
        color: '#FFFFFF',
        isMote: false
      });
    }
    this.startLoop();
  }

  aboutToDisappear(): void {
    this.stopLoop();
  }

  onExternalValueChange(): void {
    if (!this.isDragging) {
      this.displayPct = Math.max(0, Math.min(100, Math.round(this.value)));
      this.pendingValue = this.displayPct;
    }
  }

  private startLoop(): void {
    if (this.animTimerId >= 0) {
      return;
    }
    const intervalMs: number = this.reduceMotion ? 120 : 16;
    this.animTimerId = setInterval(() => {
      this.stepAndRender();
    }, intervalMs);
  }

  private stopLoop(): void {
    if (this.animTimerId >= 0) {
      clearInterval(this.animTimerId);
      this.animTimerId = -1;
    }
  }

  private samplePaletteColor(normPos: number): string {
    if (this.kind === 'volume') {
      if (this.isMuted) {
        return normPos < 0.5 ? '#FF4D6D' : '#FF8FA3';
      }
      if (normPos < 0.35) {
        return '#00E5FF';
      }
      if (normPos < 0.68) {
        return '#4C8DFF';
      }
      if (normPos < 0.88) {
        return '#9D6BFF';
      }
      return '#FF4D8D';
    }
    if (normPos < 0.35) {
      return '#FF7A18';
    }
    if (normPos < 0.7) {
      return '#FFB800';
    }
    if (normPos < 0.9) {
      return '#FFE46B';
    }
    return '#FFF8D6';
  }

  private spawnParticle(x: number, y: number, vx: number, vy: number, size: number, maxLife: number, color: string, isMote: boolean): void {
    if (this.reduceMotion) {
      return;
    }
    for (let i: number = 0; i < MAX_SLIDER_PARTICLES; i++) {
      const p: SliderParticle = this.particles[i];
      if (!p.active) {
        p.active = true;
        p.x = x;
        p.y = y;
        p.vx = vx;
        p.vy = vy;
        p.life = 0;
        p.maxLife = maxLife;
        p.size = size;
        p.color = color;
        p.isMote = isMote;
        return;
      }
    }
  }

  private emitDragBurst(fillX: number, velocityPxPerSec: number, count: number, isMilestone: boolean): void {
    if (this.reduceMotion) {
      return;
    }
    const norm: number = Math.max(0, Math.min(1, fillX / Math.max(1, this.canvasW)));
    const speedFactor: number = Math.min(2.4, Math.max(0.5, Math.abs(velocityPxPerSec) / 380));
    const dirSign: number = velocityPxPerSec >= 0 ? -1 : 1;
    const cy: number = this.canvasH * 0.5;
    for (let i: number = 0; i < count; i++) {
      const spreadAngle: number = (Math.random() - 0.5) * Math.PI * (isMilestone ? 1.8 : 1.15);
      const speed: number = (isMilestone ? 1.1 : 0.75) * speedFactor * (0.65 + Math.random() * 1.15);
      const vx: number = Math.cos(spreadAngle) * speed * (isMilestone ? (Math.random() > 0.5 ? 1 : -1) : dirSign);
      const vy: number = Math.sin(spreadAngle) * speed * 1.15;
      const py: number = cy + (Math.random() - 0.5) * (this.canvasH * 0.55);
      const sz: number = (isMilestone ? 2.4 : 1.7) + Math.random() * 1.9;
      const col: string = i % 3 === 0 ? '#FFFFFF' : this.samplePaletteColor(norm);
      this.spawnParticle(fillX, py, vx, vy, sz, isMilestone ? 24 : 18, col, false);
    }
  }

  private stepAndRender(): void {
    const w: number = this.canvasW;
    const h: number = this.canvasH;
    if (w <= 4 || h <= 4) {
      return;
    }

    this.framePhase += this.isDragging ? 0.16 : 0.065;
    const ctx: CanvasRenderingContext2D = this.ctx;
    ctx.clearRect(0, 0, w, h);

    const padX: number = 4;
    const trackW: number = Math.max(20, w - padX * 2);
    const trackH: number = this.isDragging ? (this.isPhone ? 12 : 14) : (this.isPhone ? 10 : 12);
    const trackY: number = (h - trackH) * 0.5;
    const radius: number = trackH * 0.5;
    const ratio: number = Math.max(0, Math.min(1, this.displayPct / 100.0));
    const fillW: number = Math.max(trackH, trackW * ratio);
    const fillEndX: number = padX + Math.min(trackW, fillW);

    // 1. Recessed translucent track groove
    ctx.save();
    this.roundRectPath(ctx, padX, trackY, trackW, trackH, radius);
    ctx.fillStyle = 'rgba(255, 255, 255, 0.13)';
    ctx.fill();
    ctx.lineWidth = 0.8;
    ctx.strokeStyle = 'rgba(255, 255, 255, 0.16)';
    ctx.stroke();
    ctx.restore();

    // 2. Ambient stardust motes inside active fill
    if (!this.reduceMotion && ratio > 0.04 && Math.random() < (this.isDragging ? 0.45 : 0.20)) {
      const mx: number = padX + 6 + Math.random() * Math.max(4, fillW - 10);
      const my: number = trackY + 2 + Math.random() * Math.max(2, trackH - 4);
      const mNorm: number = Math.max(0, Math.min(1, (mx - padX) / trackW));
      this.spawnParticle(
        mx,
        my,
        0.18 + Math.random() * 0.35,
        (Math.random() - 0.5) * 0.25,
        1.1 + Math.random() * 1.2,
        28,
        this.samplePaletteColor(mNorm),
        true
      );
    }

    // 3. Multi-stop luminous gradient fill + bloom glow
    if (this.displayPct > 0 || this.isMuted) {
      ctx.save();
      this.roundRectPath(ctx, padX, trackY, fillW, trackH, radius);
      const grad = ctx.createLinearGradient(padX, 0, padX + trackW, 0);
      if (this.kind === 'volume') {
        if (this.isMuted) {
          grad.addColorStop(0.0, '#FF4D6D');
          grad.addColorStop(0.6, '#FF758F');
          grad.addColorStop(1.0, '#FFA6B8');
        } else {
          grad.addColorStop(0.0, '#00E5FF');
          grad.addColorStop(0.38, '#3D82FF');
          grad.addColorStop(0.72, '#8B5CF6');
          grad.addColorStop(1.0, '#FF4D8D');
        }
      } else {
        grad.addColorStop(0.0, '#FF7A18');
        grad.addColorStop(0.42, '#FFB800');
        grad.addColorStop(0.78, '#FFE46B');
        grad.addColorStop(1.0, '#FFF8D6');
      }
      ctx.shadowBlur = this.isDragging ? 14 : 9;
      ctx.shadowColor = this.samplePaletteColor(ratio);
      ctx.fillStyle = grad;
      ctx.fill();

      // Clip to fill for internal shimmer wave / light-ray ribbon
      if (!this.reduceMotion && ratio > 0.05) {
        ctx.clip();
        ctx.shadowBlur = 0;
        if (this.kind === 'volume' && !this.isMuted) {
          ctx.beginPath();
          const midY: number = h * 0.5;
          const amp: number = Math.min(trackH * 0.28, 1.5 + ratio * 2.5);
          for (let x: number = padX; x <= fillEndX; x += 4) {
            const wave: number = Math.sin((x - padX) * 0.14 - this.framePhase) * amp;
            if (x === padX) {
              ctx.moveTo(x, midY + wave);
            } else {
              ctx.lineTo(x, midY + wave);
            }
          }
          ctx.strokeStyle = 'rgba(255, 255, 255, 0.55)';
          ctx.lineWidth = 1.4;
          ctx.stroke();
        } else if (this.kind === 'brightness') {
          const beamX: number = padX + ((this.framePhase * 22) % Math.max(40, fillW + 40)) - 20;
          const beamGrad = ctx.createLinearGradient(beamX - 18, 0, beamX + 18, 0);
          beamGrad.addColorStop(0, 'rgba(255, 255, 255, 0.0)');
          beamGrad.addColorStop(0.5, 'rgba(255, 255, 255, 0.45)');
          beamGrad.addColorStop(1, 'rgba(255, 255, 255, 0.0)');
          ctx.fillStyle = beamGrad;
          ctx.fillRect(padX, trackY, fillW, trackH);
        }
      }
      ctx.restore();
    }

    // 4. Update & render particles
    if (!this.reduceMotion) {
      for (let i: number = 0; i < MAX_SLIDER_PARTICLES; i++) {
        const p: SliderParticle = this.particles[i];
        if (!p.active) {
          continue;
        }
        p.life += 1;
        if (p.life >= p.maxLife) {
          p.active = false;
          continue;
        }
        p.x += p.vx;
        p.y += p.vy;
        if (!p.isMote) {
          p.vx *= 0.92;
          p.vy *= 0.92;
        }
        const t: number = p.life / p.maxLife;
        const alpha: number = p.isMote ? Math.sin(t * Math.PI) * 0.72 : (1.0 - t);
        const curSize: number = Math.max(0.4, p.size * (p.isMote ? (0.8 + 0.3 * Math.sin(t * Math.PI)) : (1.0 - t * 0.55)));
        ctx.save();
        ctx.globalAlpha = Math.max(0, Math.min(1, alpha));
        ctx.fillStyle = p.color;
        ctx.shadowBlur = p.isMote ? 4 : 8;
        ctx.shadowColor = p.color;
        ctx.beginPath();
        ctx.arc(p.x, p.y, curSize, 0, Math.PI * 2);
        ctx.fill();
        ctx.restore();
      }
    }

    // 5. Luminous glassmorphic thumb pill with specular rim
    const thumbR: number = this.isDragging ? (this.isPhone ? 7.5 : 8.5) : (this.isPhone ? 6.5 : 7.5);
    const thumbX: number = Math.max(padX + thumbR, Math.min(padX + trackW - thumbR, fillEndX));
    const thumbY: number = h * 0.5;
    ctx.save();
    ctx.shadowBlur = this.isDragging ? 14 : 8;
    ctx.shadowColor = this.samplePaletteColor(ratio);
    ctx.fillStyle = '#FFFFFF';
    ctx.beginPath();
    ctx.arc(thumbX, thumbY, thumbR, 0, Math.PI * 2);
    ctx.fill();
    ctx.shadowBlur = 0;
    ctx.fillStyle = this.samplePaletteColor(ratio);
    ctx.beginPath();
    ctx.arc(thumbX, thumbY, thumbR * 0.42, 0, Math.PI * 2);
    ctx.fill();
    ctx.restore();
  }

  private roundRectPath(
    ctx: CanvasRenderingContext2D,
    x: number,
    y: number,
    w: number,
    h: number,
    r: number
  ): void {
    const rad: number = Math.min(r, w * 0.5, h * 0.5);
    ctx.beginPath();
    ctx.moveTo(x + rad, y);
    ctx.lineTo(x + w - rad, y);
    ctx.arc(x + w - rad, y + rad, rad, -Math.PI * 0.5, 0);
    ctx.lineTo(x + w, y + h - rad);
    ctx.arc(x + w - rad, y + h - rad, rad, 0, Math.PI * 0.5);
    ctx.lineTo(x + rad, y + h);
    ctx.arc(x + rad, y + h - rad, rad, Math.PI * 0.5, Math.PI);
    ctx.lineTo(x, y + rad);
    ctx.arc(x + rad, y + rad, rad, Math.PI, Math.PI * 1.5);
    ctx.closePath();
  }

  private handleTrackTouch(event: TouchEvent): void {
    if (event.touches.length === 0) {
      return;
    }
    const touch: TouchObject = event.touches[0];
    const padX: number = 4;
    const usableW: number = Math.max(20, this.canvasW - padX * 2);
    const relX: number = touch.x - padX;
    const nowMs: number = Date.now();

    if (event.type === TouchType.Down) {
      this.isDragging = true;
      this.lastTouchX = touch.x;
      this.lastTouchMs = nowMs;
    }

    let velocity: number = 0;
    if (this.lastTouchMs > 0 && nowMs > this.lastTouchMs) {
      const dtSec: number = Math.max(0.008, (nowMs - this.lastTouchMs) / 1000.0);
      velocity = (touch.x - this.lastTouchX) / dtSec;
    }
    this.lastTouchX = touch.x;
    this.lastTouchMs = nowMs;

    // Elastic rubber-banding when dragging past 0% or 100%
    if (relX < 0) {
      this.rubberShiftVp = this.reduceMotion ? 0 : rubberbandOffset(relX, usableW, 0.35);
    } else if (relX > usableW) {
      this.rubberShiftVp = this.reduceMotion ? 0 : rubberbandOffset(relX - usableW, usableW, 0.35);
    } else {
      this.rubberShiftVp = 0;
    }

    const rawPct: number = Math.round(Math.max(0, Math.min(100, (relX / usableW) * 100.0)));
    const bucket: number = Math.floor(rawPct / 5);
    const milestone: number = Math.floor(rawPct / 25);
    const hitMilestone: boolean = (rawPct === 0 || rawPct === 100 || milestone !== this.lastMilestoneBucket) && rawPct !== this.pendingValue;

    if (rawPct !== this.pendingValue) {
      this.pendingValue = rawPct;
      this.displayPct = rawPct;
      this.onValueChange(rawPct);

      const fillX: number = padX + (rawPct / 100.0) * usableW;
      if (hitMilestone) {
        this.lastMilestoneBucket = milestone;
        this.lastHapticBucket = bucket;
        triggerFluidRatchetHaptic(this.keyboardHaptics, true);
        this.emitDragBurst(fillX, velocity, 10, true);
      } else if (bucket !== this.lastHapticBucket) {
        this.lastHapticBucket = bucket;
        triggerFluidRatchetHaptic(this.keyboardHaptics, false);
        this.emitDragBurst(fillX, velocity, 4, false);
      } else if (Math.abs(velocity) > 120) {
        this.emitDragBurst(fillX, velocity, 2, false);
      }
    } else if (event.type === TouchType.Down) {
      const fillX: number = padX + (rawPct / 100.0) * usableW;
      this.emitDragBurst(fillX, 180, 6, false);
      triggerFluidRatchetHaptic(this.keyboardHaptics, false);
    }

    if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
      this.isDragging = false;
      this.getUIContext().animateTo(uiSpringAnimateParam(this.reduceMotion, 0.30, 0.82), () => {
        this.rubberShiftVp = 0;
      });
    }
  }

  private accentTagColor(): string {
    if (this.kind === 'volume') {
      return this.isMuted ? '#FF5C7A' : '#32D2FF';
    }
    return '#FFC233';
  }

  private accentPillBg(): string {
    if (this.kind === 'volume') {
      return this.isMuted ? '#38FF4D6D' : '#2E00C2FF';
    }
    return '#2EFFB800';
  }

  private accentBorderColor(): string {
    if (this.kind === 'volume') {
      return this.isMuted ? '#78FF4D6D' : '#643D82FF';
    }
    return '#64FFB800';
  }

  private pillGlyphName(): string {
    if (this.kind === 'brightness') {
      return 'brightness';
    }
    return this.isMuted ? 'audio-off' : 'audio';
  }

  build() {
    Row({ space: this.isPhone ? 6 : 9 }) {
      Button({ type: ButtonType.Normal }) {
        Row({ space: 4 }) {
          StudioGlyph({
            name: this.pillGlyphName(),
            glyphSize: this.isPhone ? 14 : 15,
            color: this.accentTagColor()
          })
          Text(this.kind === 'volume' ? (this.isMuted ? '静音' : '音量') : '亮度')
            .fontSize(this.isPhone ? 10.5 : 11.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.accentTagColor())
        }
        .alignItems(VerticalAlign.Center)
      }
      .height(this.isPhone ? 24 : 26)
      .padding({ left: 8, right: 8 })
      .backgroundColor(this.accentPillBg())
      .border({ width: 0.7, color: this.accentBorderColor() })
      .borderRadius(8)
      .flexShrink(0)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
      .onClick(() => {
        if (this.kind === 'volume') {
          this.onToggleMute();
          triggerFluidRatchetHaptic(this.keyboardHaptics, true);
        }
      })

      Stack({ alignContent: Alignment.Center }) {
        Canvas(this.ctx)
          .width('100%')
          .height('100%')
          .onAreaChange((_oldArea: Area, newArea: Area) => {
            const w: number = Number(newArea.width);
            const h: number = Number(newArea.height);
            if (Number.isFinite(w) && w > 0) {
              this.canvasW = w;
            }
            if (Number.isFinite(h) && h > 0) {
              this.canvasH = h;
            }
          })
      }
      .layoutWeight(1)
      .height(this.isPhone ? 26 : 30)
      .translate({ x: this.rubberShiftVp })
      .hitTestBehavior(HitTestMode.Block)
      .onTouch((event: TouchEvent) => this.handleTrackTouch(event))

      Text(`${this.displayPct}%`)
        .fontSize(this.isPhone ? 11 : 12)
        .fontWeight(FontWeight.Bold)
        .fontColor(this.isDragging ? this.accentTagColor() : '#FFFFFF')
        .fontFeature('"tnum" 1')
        .width(this.isPhone ? 34 : 38)
        .textAlign(TextAlign.End)
        .scale({ x: this.isDragging ? 1.08 : 1.0, y: this.isDragging ? 1.08 : 1.0 })
        .flexShrink(0)

      Button('完成', { type: ButtonType.Normal })
        .height(this.isPhone ? 24 : 26)
        .padding({ left: 10, right: 10 })
        .fontSize(11)
        .fontWeight(FontWeight.Medium)
        .fontColor('#FFFFFF')
        .backgroundColor('#2CFFFFFF')
        .border({ width: 0.7, color: '#38FFFFFF' })
        .borderRadius(8)
        .flexShrink(0)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
        .onClick(() => this.onDismiss())
    }
    .width('100%')
    .height(this.isPhone ? 32 : 36)
    .padding({ left: 5, right: 5 })
    .backgroundColor('#F410131A')
    .linearGradient({
      direction: GradientDirection.Right,
      colors: this.kind === 'volume'
        ? [['#2800E5FF', 0.0], ['#1C8B5CF6', 0.55], ['#24FF4D8D', 1.0]]
        : [['#28FF7A18', 0.0], ['#24FFB800', 0.55], ['#1CFFE46B', 1.0]]
    })
    .border({ width: 0.8, color: this.accentBorderColor() })
    .borderRadius(10)
    .shadow({ radius: 14, color: this.kind === 'volume' ? '#333D82FF' : '#33FFB800', offsetX: 0, offsetY: 2 })
    .alignItems(VerticalAlign.Center)
  }
}
