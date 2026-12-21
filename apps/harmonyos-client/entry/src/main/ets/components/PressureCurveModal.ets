import {
  backdropScrimTransition,
  modalScaleTransition,
  REDUCE_MOTION_STORAGE_KEY,
  responsiveSpringAnimateParam
} from '../deskmate/Motion';
import { isStylusSourceTool } from '../deskmate/PenInputRouter';
import {
  clampControlX,
  clampControlY,
  clonePressureCurveConfig,
  createCustomPressureCurveConfig,
  createDefaultPressureCurveConfig,
  createPresetPressureCurveConfig,
  isSamePressureCurveConfig,
  PRESSURE_CURVE_PRESET_OPTIONS,
  PressureCurve,
  PressureCurveConfig,
  PressureCurveMode,
  PressureCurvePresetOption,
  pressureCurveModeDescription,
  pressureCurveModeLabel
} from '../deskmate/PressureCurve';
import { StudioGlyph } from './StudioGlyph';
import {
  ACCENT_PRESET_STORAGE_KEY,
  APPEARANCE_MODE_STORAGE_KEY,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  hexToRgba,
  hexWithAlpha,
  OinkPalette,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY,
  USER_REDUCE_MOTION_STORAGE_KEY
} from '../deskmate/ThemeTokens';

interface CurvePlotRect {
  left: number;
  top: number;
  size: number;
}

interface SketchPoint {
  x: number;
  y: number;
  rawPressure: number;
}

interface SketchStroke {
  isEraser: boolean;
  points: Array<SketchPoint>;
}

const SOURCE_TOOL_RUBBER: number = 3;
const MAX_SKETCH_POINTS: number = 4000;
const HANDLE_HIT_RADIUS_VP: number = 34;

function clamp01(value: number): number {
  if (!Number.isFinite(value)) {
    return 0;
  }
  return Math.min(1, Math.max(0, value));
}

function strokeWidthForMappedPressure(mapped: number): number {
  return 1.6 + clamp01(mapped) * 16.4;
}

@Component
export struct PressureCurveModal {
  @Prop @Watch('onConfigPropChanged') config: PressureCurveConfig = createDefaultPressureCurveConfig();
  @StorageProp(REDUCE_MOTION_STORAGE_KEY) private reduceMotion: boolean = false;
  @StorageProp(USER_REDUCE_MOTION_STORAGE_KEY) private userReduceMotion: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) @Watch('onThemeChanged') private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) @Watch('onThemeChanged') private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) @Watch('onThemeChanged') private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) @Watch('onThemeChanged') private customAccentHex: string = '#F5B82E';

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

  private onThemeChanged(): void {
    this.drawCurveCanvas();
    this.drawSketchCanvas();
  }

  private effectiveReduceMotion(): boolean {
    return this.reduceMotion || this.userReduceMotion;
  }

  onChangeConfig: (next: PressureCurveConfig) => void = () => {};
  onClose: () => void = () => {};

  @State private draftConfig: PressureCurveConfig = createDefaultPressureCurveConfig();
  @State private draggingHandle: number = 0; // 0: none, 1: P1, 2: P2
  @State private scrollLocked: boolean = false;
  @State private liveActive: boolean = false;
  @State private liveIsStylus: boolean = false;
  @State private liveUsedFinger: boolean = false;
  @State private liveRawPressure: number = 0;
  @State private liveMappedPressure: number = 0;
  @State private strokeCount: number = 0;
  @State private modalWidthVp: number = 820;
  @State private pressedId: string = '';

  private previewCurve: PressureCurve = new PressureCurve();
  private curveSettings: RenderingContextSettings = new RenderingContextSettings(true);
  private curveCtx: CanvasRenderingContext2D = new CanvasRenderingContext2D(this.curveSettings);
  private sketchSettings: RenderingContextSettings = new RenderingContextSettings(true);
  private sketchCtx: CanvasRenderingContext2D = new CanvasRenderingContext2D(this.sketchSettings);

  private curveCanvasW: number = 320;
  private curveCanvasH: number = 280;
  private sketchCanvasW: number = 320;
  private sketchCanvasH: number = 280;
  private grabOffsetX: number = 0;
  private grabOffsetY: number = 0;
  private hasUncommittedDrag: boolean = false;

  private strokes: Array<SketchStroke> = [];
  private activeStroke: SketchStroke | null = null;
  private totalSketchPoints: number = 0;
  private hoverActive: boolean = false;
  private hoverX: number = 0;
  private hoverY: number = 0;

  aboutToAppear(): void {
    this.draftConfig = clonePressureCurveConfig(this.config);
    this.previewCurve.setConfig(this.draftConfig);
  }

  aboutToDisappear(): void {
    this.scrollLocked = false;
    this.draggingHandle = 0;
    this.hoverActive = false;
    this.flushDragCommit();
  }

  private onConfigPropChanged(): void {
    if (this.draggingHandle !== 0) {
      return;
    }
    if (!isSamePressureCurveConfig(this.config, this.draftConfig)) {
      this.draftConfig = clonePressureCurveConfig(this.config);
      this.previewCurve.setConfig(this.draftConfig);
      this.drawCurveCanvas();
      this.drawSketchCanvas();
    }
  }

  private flushDragCommit(): void {
    if (this.hasUncommittedDrag) {
      this.hasUncommittedDrag = false;
      this.onChangeConfig(clonePressureCurveConfig(this.draftConfig));
    }
  }

  private closeModal(): void {
    this.scrollLocked = false;
    this.draggingHandle = 0;
    this.hoverActive = false;
    this.liveActive = false;
    this.flushDragCommit();
    this.onClose();
  }

  private isStackedLayout(): boolean {
    return this.modalWidthVp < 600;
  }

  private isLinearDefault(): boolean {
    return this.draftConfig.mode === 'linear';
  }

  private selectPreset(mode: PressureCurveMode): void {
    this.hasUncommittedDrag = false;
    this.draggingHandle = 0;
    let next: PressureCurveConfig;
    if (mode === 'custom') {
      next = createCustomPressureCurveConfig(
        this.draftConfig.x1,
        this.draftConfig.y1,
        this.draftConfig.x2,
        this.draftConfig.y2
      );
    } else {
      next = createPresetPressureCurveConfig(mode);
    }
    this.draftConfig = next;
    this.previewCurve.setConfig(next);
    if (this.liveRawPressure > 0) {
      this.liveMappedPressure = this.previewCurve.evaluate(this.liveRawPressure);
    }
    this.onChangeConfig(clonePressureCurveConfig(next));
    this.drawCurveCanvas();
    this.drawSketchCanvas();
  }

  private resetToLinear(): void {
    this.selectPreset('linear');
  }

  private clearSketch(): void {
    this.strokes = [];
    this.activeStroke = null;
    this.totalSketchPoints = 0;
    this.strokeCount = 0;
    this.scrollLocked = false;
    this.hoverActive = false;
    this.liveActive = false;
    this.liveIsStylus = false;
    this.liveRawPressure = 0;
    this.liveMappedPressure = 0;
    this.liveUsedFinger = false;
    this.drawCurveCanvas();
    this.drawSketchCanvas();
  }

  private computePlotRect(w: number, h: number): CurvePlotRect {
    const padX: number = 26;
    const padY: number = 22;
    const availW: number = Math.max(1, w - padX * 2);
    const availH: number = Math.max(1, h - padY * 2);
    const size: number = Math.min(availW, availH);
    return {
      left: (w - size) * 0.5,
      top: (h - size) * 0.5,
      size: size
    };
  }

  private normXToCanvas(rect: CurvePlotRect, nx: number): number {
    return rect.left + clamp01(nx) * rect.size;
  }

  private normYToCanvas(rect: CurvePlotRect, ny: number): number {
    return rect.top + (1 - clamp01(ny)) * rect.size;
  }

  private canvasToNormX(rect: CurvePlotRect, px: number): number {
    if (rect.size <= 0) {
      return 0.5;
    }
    return (px - rect.left) / rect.size;
  }

  private canvasToNormY(rect: CurvePlotRect, py: number): number {
    if (rect.size <= 0) {
      return 0.5;
    }
    return 1 - (py - rect.top) / rect.size;
  }

  private drawCurveCanvas(): void {
    const w: number = this.curveCanvasW;
    const h: number = this.curveCanvasH;
    if (w <= 0 || h <= 0) {
      return;
    }
    const ctx: CanvasRenderingContext2D = this.curveCtx;
    ctx.clearRect(0, 0, w, h);

    const rect: CurvePlotRect = this.computePlotRect(w, h);
    const left: number = rect.left;
    const top: number = rect.top;
    const size: number = rect.size;
    const bottom: number = top + size;
    const right: number = left + size;

    const palette: OinkPalette = this.theme();
    const isDark: boolean = palette.isDark;

    // Plot surface backdrop
    ctx.fillStyle = palette.bg;
    ctx.fillRect(left, top, size, size);

    // 4x4 grid lines
    ctx.strokeStyle = isDark ? 'rgba(255, 255, 255, 0.08)' : 'rgba(27, 28, 34, 0.08)';
    ctx.lineWidth = 0.8;
    ctx.beginPath();
    for (let i: number = 1; i <= 3; i++) {
      const f: number = i * 0.25;
      const gx: number = left + size * f;
      const gy: number = top + size * f;
      ctx.moveTo(gx, top);
      ctx.lineTo(gx, bottom);
      ctx.moveTo(left, gy);
      ctx.lineTo(right, gy);
    }
    ctx.stroke();

    // Plot outer frame
    ctx.strokeStyle = isDark ? 'rgba(255, 255, 255, 0.16)' : 'rgba(27, 28, 34, 0.16)';
    ctx.lineWidth = 1.0;
    ctx.strokeRect(left, top, size, size);

    // 45-degree linear reference dashed diagonal
    ctx.save();
    ctx.setLineDash([4, 4]);
    ctx.strokeStyle = isDark ? 'rgba(255, 255, 255, 0.22)' : 'rgba(27, 28, 34, 0.22)';
    ctx.lineWidth = 1.1;
    ctx.beginPath();
    ctx.moveTo(left, bottom);
    ctx.lineTo(right, top);
    ctx.stroke();
    ctx.restore();

    // Subtle shaded area beneath curve (sampled via LUT so area matches evaluate(x))
    ctx.beginPath();
    ctx.moveTo(left, bottom);
    const steps: number = 64;
    for (let i: number = 0; i <= steps; i++) {
      const nx: number = i / steps;
      const ny: number = this.previewCurve.evaluate(nx);
      ctx.lineTo(this.normXToCanvas(rect, nx), this.normYToCanvas(rect, ny));
    }
    ctx.lineTo(right, bottom);
    ctx.closePath();
    ctx.fillStyle = hexToRgba(palette.primary, 0.13);
    ctx.fill();

    // Tangent lines P0->P1 and P3->P2
    const p1x: number = this.normXToCanvas(rect, this.draftConfig.x1);
    const p1y: number = this.normYToCanvas(rect, this.draftConfig.y1);
    const p2x: number = this.normXToCanvas(rect, this.draftConfig.x2);
    const p2y: number = this.normYToCanvas(rect, this.draftConfig.y2);

    ctx.strokeStyle = hexToRgba(palette.primary, 0.45);
    ctx.lineWidth = 1.2;
    ctx.beginPath();
    ctx.moveTo(left, bottom);
    ctx.lineTo(p1x, p1y);
    ctx.moveTo(right, top);
    ctx.lineTo(p2x, p2y);
    ctx.stroke();

    // Curve glow + main stroke
    ctx.lineCap = 'round';
    ctx.lineJoin = 'round';
    ctx.beginPath();
    for (let i: number = 0; i <= steps; i++) {
      const nx: number = i / steps;
      const ny: number = this.previewCurve.evaluate(nx);
      const cx: number = this.normXToCanvas(rect, nx);
      const cy: number = this.normYToCanvas(rect, ny);
      if (i === 0) {
        ctx.moveTo(cx, cy);
      } else {
        ctx.lineTo(cx, cy);
      }
    }
    ctx.strokeStyle = hexToRgba(palette.primary, 0.28);
    ctx.lineWidth = 6.0;
    ctx.stroke();

    ctx.strokeStyle = palette.primary;
    ctx.lineWidth = 2.4;
    ctx.stroke();

    // Live operating point from test sketch area
    if (this.liveActive) {
      const opX: number = this.normXToCanvas(rect, this.liveRawPressure);
      const opY: number = this.normYToCanvas(rect, this.liveMappedPressure);
      ctx.save();
      ctx.setLineDash([3, 3]);
      ctx.strokeStyle = hexToRgba(palette.primary, 0.50);
      ctx.lineWidth = 1.0;
      ctx.beginPath();
      ctx.moveTo(opX, bottom);
      ctx.lineTo(opX, opY);
      ctx.lineTo(left, opY);
      ctx.stroke();
      ctx.restore();

      ctx.beginPath();
      ctx.arc(opX, opY, 10, 0, Math.PI * 2);
      ctx.fillStyle = hexToRgba(palette.primary, 0.28);
      ctx.fill();

      ctx.beginPath();
      ctx.arc(opX, opY, 4.5, 0, Math.PI * 2);
      ctx.fillStyle = palette.onPrimary;
      ctx.fill();
      ctx.strokeStyle = palette.primary;
      ctx.lineWidth = 1.8;
      ctx.stroke();
    }

    // Endpoints P0 & P3
    ctx.fillStyle = palette.text3;
    ctx.beginPath();
    ctx.arc(left, bottom, 3.2, 0, Math.PI * 2);
    ctx.arc(right, top, 3.2, 0, Math.PI * 2);
    ctx.fill();

    // Draggable control points P1 & P2
    this.drawControlHandle(ctx, p1x, p1y, 'P1', this.draggingHandle === 1, rect, palette);
    this.drawControlHandle(ctx, p2x, p2y, 'P2', this.draggingHandle === 2, rect, palette);

    // Axis legends
    ctx.fillStyle = palette.text3;
    ctx.font = '10vp sans-serif';
    ctx.textAlign = 'left';
    ctx.fillText('0', left, bottom + 13);
    ctx.textAlign = 'right';
    ctx.fillText('1.0', right, bottom + 13);
    ctx.textAlign = 'center';
    ctx.fillText('输入压感', left + size * 0.5, bottom + 13);
    ctx.textAlign = 'right';
    ctx.fillText('1.0', left - 5, top + 8);
  }

  private drawControlHandle(
    ctx: CanvasRenderingContext2D,
    hx: number,
    hy: number,
    tag: string,
    active: boolean,
    rect: CurvePlotRect,
    palette: OinkPalette
  ): void {
    if (active) {
      ctx.beginPath();
      ctx.arc(hx, hy, 17, 0, Math.PI * 2);
      ctx.fillStyle = hexToRgba(palette.primary, 0.28);
      ctx.fill();
    }
    const r: number = active ? 9 : 7.5;
    ctx.beginPath();
    ctx.arc(hx, hy, r, 0, Math.PI * 2);
    ctx.fillStyle = palette.card;
    ctx.fill();
    ctx.strokeStyle = active ? palette.text : palette.primary;
    ctx.lineWidth = 2.2;
    ctx.stroke();

    ctx.beginPath();
    ctx.arc(hx, hy, 2.4, 0, Math.PI * 2);
    ctx.fillStyle = active ? palette.primary : palette.primaryDeep;
    ctx.fill();

    const labelY: number = hy - rect.top < 22 ? hy + 18 : hy - 12;
    ctx.fillStyle = active ? palette.text : palette.text2;
    ctx.font = '10vp sans-serif';
    ctx.textAlign = 'center';
    ctx.fillText(tag, hx, labelY);
  }

  private handleCurveTouch(event: TouchEvent): void {
    event.stopPropagation();
    if (event.touches === undefined || event.touches.length === 0) {
      return;
    }
    const touch: TouchObject = event.touches[0];
    const rect: CurvePlotRect = this.computePlotRect(this.curveCanvasW, this.curveCanvasH);
    const p1x: number = this.normXToCanvas(rect, this.draftConfig.x1);
    const p1y: number = this.normYToCanvas(rect, this.draftConfig.y1);
    const p2x: number = this.normXToCanvas(rect, this.draftConfig.x2);
    const p2y: number = this.normYToCanvas(rect, this.draftConfig.y2);

    if (event.type === TouchType.Down) {
      const d1: number = Math.hypot(touch.x - p1x, touch.y - p1y);
      const d2: number = Math.hypot(touch.x - p2x, touch.y - p2y);
      let chosen: number = 0;
      if (d1 <= HANDLE_HIT_RADIUS_VP && (d1 <= d2 || d2 > HANDLE_HIT_RADIUS_VP)) {
        chosen = 1;
        this.grabOffsetX = touch.x - p1x;
        this.grabOffsetY = touch.y - p1y;
      } else if (d2 <= HANDLE_HIT_RADIUS_VP) {
        chosen = 2;
        this.grabOffsetX = touch.x - p2x;
        this.grabOffsetY = touch.y - p2y;
      }
      this.draggingHandle = chosen;
      this.scrollLocked = chosen !== 0;
      this.drawCurveCanvas();
      return;
    }

    if (event.type === TouchType.Move) {
      if (this.draggingHandle === 0) {
        return;
      }
      const targetX: number = touch.x - this.grabOffsetX;
      const targetY: number = touch.y - this.grabOffsetY;
      const nx: number = clampControlX(this.canvasToNormX(rect, targetX));
      const ny: number = clampControlY(this.canvasToNormY(rect, targetY));

      const next: PressureCurveConfig = this.draggingHandle === 1
        ? createCustomPressureCurveConfig(nx, ny, this.draftConfig.x2, this.draftConfig.y2)
        : createCustomPressureCurveConfig(this.draftConfig.x1, this.draftConfig.y1, nx, ny);
      this.draftConfig = next;
      this.previewCurve.setConfig(next);
      this.hasUncommittedDrag = true;
      if (this.liveRawPressure > 0) {
        this.liveMappedPressure = this.previewCurve.evaluate(this.liveRawPressure);
      }
      this.drawCurveCanvas();
      this.drawSketchCanvas();
      return;
    }

    if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
      this.scrollLocked = false;
      if (this.draggingHandle !== 0) {
        this.draggingHandle = 0;
        this.flushDragCommit();
        this.drawCurveCanvas();
      }
    }
  }

  private drawSketchCanvas(): void {
    const w: number = this.sketchCanvasW;
    const h: number = this.sketchCanvasH;
    if (w <= 0 || h <= 0) {
      return;
    }
    const ctx: CanvasRenderingContext2D = this.sketchCtx;
    ctx.clearRect(0, 0, w, h);

    const palette: OinkPalette = this.theme();
    const isDark: boolean = palette.isDark;

    ctx.fillStyle = palette.bg;
    ctx.fillRect(0, 0, w, h);

    // Subtle sketchbook dot grid
    ctx.fillStyle = isDark ? 'rgba(255, 255, 255, 0.08)' : 'rgba(27, 28, 34, 0.09)';
    for (let gx: number = 18; gx < w - 8; gx += 20) {
      for (let gy: number = 18; gy < h - 8; gy += 20) {
        ctx.fillRect(gx, gy, 1.2, 1.2);
      }
    }

    if (this.strokes.length === 0) {
      ctx.fillStyle = palette.text2;
      ctx.font = '11.5vp sans-serif';
      ctx.textAlign = 'center';
      ctx.fillText('直接在此试画（仅本地预览，不发送到主机）', w * 0.5, h * 0.5 - 6);
      ctx.fillStyle = palette.text3;
      ctx.font = '10vp sans-serif';
      ctx.fillText('线条粗细随映射压感实时变化', w * 0.5, h * 0.5 + 14);
    } else {
      ctx.lineCap = 'round';
      ctx.lineJoin = 'round';
      for (let s: number = 0; s < this.strokes.length; s++) {
        const stroke: SketchStroke = this.strokes[s];
        const pts: Array<SketchPoint> = stroke.points;
        if (pts.length === 0) {
          continue;
        }
        const color: string = stroke.isEraser ? '#F59E0B' : palette.text;
        if (pts.length === 1) {
          const p0: SketchPoint = pts[0];
          const mapped: number = this.previewCurve.evaluate(p0.rawPressure);
          const rad: number = strokeWidthForMappedPressure(mapped) * 0.5;
          ctx.beginPath();
          ctx.arc(p0.x, p0.y, rad, 0, Math.PI * 2);
          ctx.fillStyle = color;
          ctx.fill();
          continue;
        }
        ctx.strokeStyle = color;
        for (let i: number = 1; i < pts.length; i++) {
          const prev: SketchPoint = pts[i - 1];
          const curr: SketchPoint = pts[i];
          const mapped: number = this.previewCurve.evaluate(curr.rawPressure);
          ctx.beginPath();
          ctx.moveTo(prev.x, prev.y);
          ctx.lineTo(curr.x, curr.y);
          ctx.lineWidth = strokeWidthForMappedPressure(mapped);
          ctx.stroke();
        }
      }
    }

    // Local-only hover reticle
    if (this.hoverActive && !this.liveActive) {
      ctx.beginPath();
      ctx.arc(this.hoverX, this.hoverY, 6, 0, Math.PI * 2);
      ctx.strokeStyle = hexToRgba(palette.primary, 0.65);
      ctx.lineWidth = 1.2;
      ctx.stroke();
    }
  }

  private trimSketchCapacityIfNeeded(): void {
    while (this.totalSketchPoints > MAX_SKETCH_POINTS && this.strokes.length > 1) {
      const removed: SketchStroke | undefined = this.strokes.shift();
      if (removed !== undefined) {
        this.totalSketchPoints -= removed.points.length;
      }
    }
  }

  private handleSketchTouch(event: TouchEvent): void {
    // Bypass preview strictly stays local — never sends PenInputEvent to host.
    event.stopPropagation();
    if (event.touches === undefined || event.touches.length === 0) {
      return;
    }
    const touch: TouchObject = event.touches[0];
    const isStylus: boolean = isStylusSourceTool(event.sourceTool);
    const isEraser: boolean = event.sourceTool !== undefined &&
      (event.sourceTool as number) === SOURCE_TOOL_RUBBER;

    let rawPressure: number;
    if (isStylus) {
      rawPressure = clamp01(event.pressure !== undefined ? event.pressure : 0.5);
    } else {
      const p: number = event.pressure !== undefined ? event.pressure : 0.48;
      rawPressure = (p > 0.01 && p < 0.99) ? clamp01(p) : 0.48;
    }
    const mappedPressure: number = this.previewCurve.evaluate(rawPressure);

    if (event.type === TouchType.Down) {
      this.scrollLocked = true;
      const stroke: SketchStroke = {
        isEraser: isEraser,
        points: [{ x: touch.x, y: touch.y, rawPressure: rawPressure }]
      };
      this.activeStroke = stroke;
      this.strokes.push(stroke);
      this.totalSketchPoints += 1;
      this.trimSketchCapacityIfNeeded();
      this.strokeCount = this.strokes.length;

      this.liveActive = true;
      this.liveIsStylus = isStylus;
      this.liveUsedFinger = !isStylus;
      this.liveRawPressure = rawPressure;
      this.liveMappedPressure = mappedPressure;
      this.drawSketchCanvas();
      this.drawCurveCanvas();
      return;
    }

    if (event.type === TouchType.Move) {
      if (this.activeStroke !== null) {
        this.activeStroke.points.push({
          x: touch.x,
          y: touch.y,
          rawPressure: rawPressure
        });
        this.totalSketchPoints += 1;
        this.trimSketchCapacityIfNeeded();
      }
      this.liveActive = true;
      this.liveIsStylus = isStylus;
      this.liveUsedFinger = !isStylus;
      this.liveRawPressure = rawPressure;
      this.liveMappedPressure = mappedPressure;
      this.drawSketchCanvas();
      this.drawCurveCanvas();
      return;
    }

    if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
      this.scrollLocked = false;
      this.activeStroke = null;
      this.liveActive = false;
      this.drawCurveCanvas();
      this.drawSketchCanvas();
    }
  }

  private handleSketchHover(isHover: boolean, event: HoverEvent): void {
    this.hoverActive = isHover;
    if (event.x !== undefined && event.y !== undefined) {
      this.hoverX = event.x;
      this.hoverY = event.y;
    }
    this.drawSketchCanvas();
  }

  private handleSketchHoverMove(event: HoverEvent): void {
    this.hoverActive = true;
    if (event.x !== undefined && event.y !== undefined) {
      this.hoverX = event.x;
      this.hoverY = event.y;
    }
    this.drawSketchCanvas();
  }

  private handleButtonPress(id: string, event: TouchEvent): void {
    if (event.type === TouchType.Down) {
      this.pressedId = id;
    } else if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
      if (this.pressedId === id) {
        this.pressedId = '';
      }
    }
  }

  @Builder
  private curveEditorPane() {
    Column({ space: 8 }) {
      Row({ space: 8 }) {
        Text('响应曲线')
          .fontSize(12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
        Blank()
        Text(`P1(${this.draftConfig.x1.toFixed(2)}, ${this.draftConfig.y1.toFixed(2)})  P2(${this.draftConfig.x2.toFixed(2)}, ${this.draftConfig.y2.toFixed(2)})`)
          .fontSize(10.5)
          .fontFeature('"tnum" 1')
          .fontColor(this.theme().text3)
      }
      .width('100%')

      Canvas(this.curveCtx)
        .width('100%')
        .height(this.isStackedLayout() ? 228 : undefined)
        .layoutWeight(this.isStackedLayout() ? 0 : 1)
        .borderRadius(10)
        .onReady(() => this.drawCurveCanvas())
        .onAreaChange((_oldVal: Area, newVal: Area) => {
          const w: number = Number(newVal.width);
          const h: number = Number(newVal.height);
          if (Number.isFinite(w) && w > 0 && Number.isFinite(h) && h > 0) {
            this.curveCanvasW = w;
            this.curveCanvasH = h;
            this.drawCurveCanvas();
          }
        })
        .onTouch((event: TouchEvent) => this.handleCurveTouch(event))

      Text(pressureCurveModeDescription(this.draftConfig.mode))
        .fontSize(11)
        .fontColor(this.theme().text3)
        .maxLines(2)
        .width('100%')
    }
    .layoutWeight(this.isStackedLayout() ? 0 : 1)
    .width(this.isStackedLayout() ? '100%' : undefined)
    .height(this.isStackedLayout() ? undefined : '100%')
    .padding(12)
    .borderRadius(14)
    .backgroundColor(this.theme().well)
    .border({ width: 0.7, color: this.theme().border })
  }

  @Builder
  private sketchPreviewPane() {
    Column({ space: 8 }) {
      Row({ space: 8 }) {
        Text('旁路实时试笔预览')
          .fontSize(12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)

        Blank()

        Button({ type: ButtonType.Normal }) {
          Row({ space: 4 }) {
            StudioGlyph({
              name: 'trash',
              glyphSize: 12,
              color: this.strokeCount > 0 ? this.theme().text : this.theme().text3
            })
            Text('清空')
              .fontSize(11)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.strokeCount > 0 ? this.theme().text : this.theme().text3)
          }
        }
        .height(26)
        .padding({ left: 9, right: 10 })
        .borderRadius(999)
        .backgroundColor(this.strokeCount > 0 ? this.theme().card : this.theme().well)
        .border({ width: 0.7, color: this.theme().border })
        .enabled(this.strokeCount > 0)
        .opacity(this.strokeCount > 0 ? 1 : 0.6)
        .scale({
          x: this.pressedId === 'clear' ? 0.96 : 1,
          y: this.pressedId === 'clear' ? 0.96 : 1
        })
        .animation(responsiveSpringAnimateParam(this.effectiveReduceMotion(), 0.16, 0.92))
        .onTouch((event: TouchEvent) => this.handleButtonPress('clear', event))
        .onClick(() => this.clearSketch())
      }
      .width('100%')

      // Tabular live telemetry strip
      Column({ space: 5 }) {
        Row({ space: 8 }) {
          Text(`原始 ${this.liveRawPressure.toFixed(2)}  →  映射 ${this.liveMappedPressure.toFixed(2)}`)
            .fontSize(12.5)
            .fontWeight(FontWeight.Medium)
            .fontFeature('"tnum" 1')
            .fontColor(this.liveActive ? this.theme().text : this.theme().text2)

          Blank()

          Text(
            this.liveUsedFinger
              ? '手指模拟 · 请用笔实测'
              : (this.liveIsStylus ? '手写笔实测' : '就绪')
          )
            .fontSize(10.5)
            .fontColor(this.liveUsedFinger ? this.theme().unpaired : (this.liveIsStylus ? this.theme().primaryDeep : this.theme().text3))
            .padding({ left: 7, right: 7, top: 2, bottom: 2 })
            .borderRadius(999)
            .backgroundColor(this.liveUsedFinger ? this.theme().unpairedSoft : (this.liveIsStylus ? this.theme().primarySoft : this.theme().well))
        }
        .width('100%')

        // Live mapped pressure meter bar
        Stack({ alignContent: Alignment.Start }) {
          Row()
            .width('100%')
            .height(4)
            .borderRadius(99)
            .backgroundColor(this.theme().well)
          Row()
            .width(`${Math.round(clamp01(this.liveMappedPressure) * 100)}%`)
            .height(4)
            .borderRadius(99)
            .backgroundColor(this.theme().primary)
        }
        .width('100%')
      }
      .width('100%')
      .padding({ left: 10, right: 10, top: 8, bottom: 8 })
      .borderRadius(10)
      .backgroundColor(this.theme().card)
      .border({ width: 0.7, color: this.theme().border })

      // Local-only sketch canvas
      Canvas(this.sketchCtx)
        .width('100%')
        .height(this.isStackedLayout() ? 204 : undefined)
        .layoutWeight(this.isStackedLayout() ? 0 : 1)
        .borderRadius(10)
        .border({ width: 0.7, color: this.theme().border })
        .onReady(() => this.drawSketchCanvas())
        .onAreaChange((_oldVal: Area, newVal: Area) => {
          const w: number = Number(newVal.width);
          const h: number = Number(newVal.height);
          if (Number.isFinite(w) && w > 0 && Number.isFinite(h) && h > 0) {
            this.sketchCanvasW = w;
            this.sketchCanvasH = h;
            this.drawSketchCanvas();
          }
        })
        .onTouch((event: TouchEvent) => this.handleSketchTouch(event))
        .onHover((isHover: boolean, event: HoverEvent) => this.handleSketchHover(isHover, event))
        .onHoverMove((event: HoverEvent) => this.handleSketchHoverMove(event))
    }
    .layoutWeight(this.isStackedLayout() ? 0 : 1)
    .width(this.isStackedLayout() ? '100%' : undefined)
    .height(this.isStackedLayout() ? undefined : '100%')
    .padding(12)
    .borderRadius(14)
    .backgroundColor(this.theme().well)
    .border({ width: 0.7, color: this.theme().border })
  }

  build() {
    Stack({ alignContent: Alignment.Center }) {
      // Backdrop Scrim
      Row()
        .width('100%')
        .height('100%')
        .backgroundColor(this.theme().isDark ? '#990A0A09' : '#661B1C22')
        .hitTestBehavior(HitTestMode.Block)
        .transition(backdropScrimTransition(this.effectiveReduceMotion()))
        .onHover(() => {})
        .onClick(() => this.closeModal())

      // Centered Oink Studio Modal Card
      Column({ space: 12 }) {
        // Header
        Row({ space: this.isStackedLayout() ? 6 : 10 }) {
          Row({ space: 6 }) {
            Text('压感曲线与试笔')
              .fontSize(this.isStackedLayout() ? 14 : 15.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().text)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .flexShrink(1)

            Text(pressureCurveModeLabel(this.draftConfig.mode))
              .fontSize(11)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().primaryDeep)
              .maxLines(1)
              .padding({ left: 8, right: 8, top: 3, bottom: 3 })
              .borderRadius(999)
              .backgroundColor(this.theme().primarySoft)
              .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x45) })
              .flexShrink(0)
          }
          .layoutWeight(1)
          .alignItems(VerticalAlign.Center)

          Button({ type: ButtonType.Normal }) {
            Row({ space: 4 }) {
              StudioGlyph({
                name: 'refresh',
                glyphSize: 12,
                color: this.isLinearDefault() ? this.theme().text3 : this.theme().text
              })
              Text('恢复线性')
                .fontSize(this.isStackedLayout() ? 11 : 12)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.isLinearDefault() ? this.theme().text3 : this.theme().text)
                .maxLines(1)
            }
          }
          .height(30)
          .padding({ left: this.isStackedLayout() ? 8 : 11, right: this.isStackedLayout() ? 9 : 12 })
          .borderRadius(999)
          .backgroundColor(this.theme().well)
          .border({ width: 0.7, color: this.theme().border })
          .enabled(!this.isLinearDefault())
          .opacity(this.isLinearDefault() ? 0.55 : 1)
          .flexShrink(0)
          .scale({
            x: this.pressedId === 'reset' ? 0.96 : 1,
            y: this.pressedId === 'reset' ? 0.96 : 1
          })
          .animation(responsiveSpringAnimateParam(this.effectiveReduceMotion(), 0.16, 0.92))
          .onTouch((event: TouchEvent) => this.handleButtonPress('reset', event))
          .onClick(() => this.resetToLinear())

          Button({ type: ButtonType.Normal }) {
            Text('完成')
              .fontSize(this.isStackedLayout() ? 11.5 : 12.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().onPrimary)
              .maxLines(1)
          }
          .height(30)
          .padding({ left: this.isStackedLayout() ? 12 : 16, right: this.isStackedLayout() ? 12 : 16 })
          .borderRadius(999)
          .backgroundColor(this.theme().primary)
          .border({ width: 0.7, color: this.theme().primary })
          .flexShrink(0)
          .scale({
            x: this.pressedId === 'done' ? 0.96 : 1,
            y: this.pressedId === 'done' ? 0.96 : 1
          })
          .animation(responsiveSpringAnimateParam(this.effectiveReduceMotion(), 0.16, 0.92))
          .onTouch((event: TouchEvent) => this.handleButtonPress('done', event))
          .onClick(() => this.closeModal())
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        // Preset Segmented Control
        Row({ space: 3 }) {
          ForEach(PRESSURE_CURVE_PRESET_OPTIONS, (opt: PressureCurvePresetOption) => {
            Button({ type: ButtonType.Normal }) {
              Text(opt.label)
                .fontSize(12)
                .fontWeight(this.draftConfig.mode === opt.mode ? FontWeight.Medium : FontWeight.Normal)
                .fontColor(this.draftConfig.mode === opt.mode ? this.theme().onPrimary : this.theme().text2)
                .maxLines(1)
            }
            .layoutWeight(1)
            .height(30)
            .borderRadius(999)
            .backgroundColor(this.draftConfig.mode === opt.mode ? this.theme().primary : Color.Transparent)
            .border({
              width: this.draftConfig.mode === opt.mode ? 0.6 : 0,
              color: this.theme().primary
            })
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => this.selectPreset(opt.mode))
          }, (opt: PressureCurvePresetOption) => `pc-seg:${opt.mode}:${this.themeKey()}`)
        }
        .width('100%')
        .padding(3)
        .borderRadius(999)
        .backgroundColor(this.theme().well)
        .border({ width: 0.7, color: this.theme().border })

        // Responsive Split Body (Side-by-side on tablet/landscape, vertical scroll on narrow)
        if (this.isStackedLayout()) {
          Scroll() {
            Column({ space: 12 }) {
              this.curveEditorPane()
              this.sketchPreviewPane()
            }
            .width('100%')
          }
          .width('100%')
          .layoutWeight(1)
          .enableScrollInteraction(!this.scrollLocked)
          .edgeEffect(EdgeEffect.Spring)
          .scrollBar(BarState.Off)
        } else {
          Row({ space: 12 }) {
            this.curveEditorPane()
            this.sketchPreviewPane()
          }
          .width('100%')
          .layoutWeight(1)
        }
      }
      .width('92%')
      .height('90%')
      .constraintSize({ maxWidth: 860, maxHeight: 590 })
      .padding(16)
      .borderRadius(18)
      .backgroundColor(hexWithAlpha(this.theme().surface, 0xF2))
      .backgroundBlurStyle(BlurStyle.BACKGROUND_REGULAR, {
        colorMode: this.theme().isDark ? ThemeColorMode.DARK : ThemeColorMode.LIGHT,
        adaptiveColor: AdaptiveColor.DEFAULT,
        scale: 0.95
      })
      .border({ width: 0.8, color: this.theme().border })
      .shadow({ radius: 28, color: '#66000000', offsetX: 0, offsetY: 12 })
      .transition(modalScaleTransition(this.effectiveReduceMotion()))
      .onAreaChange((_oldVal: Area, newVal: Area) => {
        const w: number = Number(newVal.width);
        if (Number.isFinite(w) && w > 0) {
          this.modalWidthVp = w;
        }
      })
      .onHover(() => {})
      .onClick(() => {
        // Consume clicks on modal card so scrim does not close it.
      })
    }
    .width('100%')
    .height('100%')
  }
}
