import native from 'libdeskmate_device.so';
import {
  PressureCurve,
  PressureCurveConfig
} from './PressureCurve';

export const PEN_PHASE_HOVER_ENTER: number = 1;
export const PEN_PHASE_HOVER_MOVE: number = 2;
export const PEN_PHASE_HOVER_EXIT: number = 3;
export const PEN_PHASE_DOWN: number = 4;
export const PEN_PHASE_MOVE: number = 5;
export const PEN_PHASE_UP: number = 6;
export const PEN_PHASE_CANCEL: number = 7;

export const PEN_FLAG_IN_RANGE: number = 0x0001;
export const PEN_FLAG_TIP_DOWN: number = 0x0002;
export const PEN_FLAG_BARREL_PRIMARY: number = 0x0004;
export const PEN_FLAG_BARREL_SECONDARY: number = 0x0008;
export const PEN_FLAG_ERASER: number = 0x0010;
export const PEN_FLAG_DRAWING_TABLET_SURFACE: number = 0x0020;

// 450 ms 防误触防抖状态机在 native 层（napi_init.cpp）执行，此处提供笔触点精确筛选与路由。
export const PEN_PALM_REJECTION_WINDOW_MS: number = 450;

export interface PenSurfaceRect {
  leftVp: number;
  topVp: number;
  widthVp: number;
  heightVp: number;
}

export interface PenVisualFeedback {
  active: boolean;
  inContact: boolean;
  xVp: number;
  yVp: number;
  pressure: number;
  eraser: boolean;
}

function clamp01(value: number): number {
  if (!Number.isFinite(value)) {
    return 0;
  }
  return Math.min(1, Math.max(0, value));
}

function clampRange(value: number, minVal: number, maxVal: number): number {
  if (!Number.isFinite(value)) {
    return 0;
  }
  return Math.min(maxVal, Math.max(minVal, value));
}

// SourceTool.RUBBER 只存在于 native 头文件（OH_NATIVEXCOMPONENT_SOURCETOOL_RUBBER = 3），
// ArkTS 的 SourceTool 声明里没有该成员，只能按数值判断。
const SOURCE_TOOL_RUBBER: number = 3;

function isRubberSourceTool(tool: SourceTool | undefined): boolean {
  return tool !== undefined && (tool as number) === SOURCE_TOOL_RUBBER;
}

export function isStylusSourceTool(tool: SourceTool | undefined): boolean {
  return tool === SourceTool.Pen || isRubberSourceTool(tool);
}

export function computeTabletActiveRect(
  canvasWidthVp: number,
  canvasHeightVp: number,
  targetWidthPx: number,
  targetHeightPx: number,
  forceProportions: boolean,
  insetVp: number = 14
): PenSurfaceRect {
  const usableW: number = Math.max(1, canvasWidthVp - insetVp * 2);
  const usableH: number = Math.max(1, canvasHeightVp - insetVp * 2);
  if (!forceProportions || targetWidthPx <= 0 || targetHeightPx <= 0) {
    return {
      leftVp: insetVp,
      topVp: insetVp,
      widthVp: usableW,
      heightVp: usableH
    };
  }
  const targetAspect: number = targetWidthPx / targetHeightPx;
  const canvasAspect: number = usableW / usableH;
  let activeW: number = usableW;
  let activeH: number = usableH;
  if (canvasAspect > targetAspect) {
    activeH = usableH;
    activeW = Math.max(1, activeH * targetAspect);
  } else {
    activeW = usableW;
    activeH = Math.max(1, activeW / targetAspect);
  }
  return {
    leftVp: insetVp + (usableW - activeW) * 0.5,
    topVp: insetVp + (usableH - activeH) * 0.5,
    widthVp: activeW,
    heightVp: activeH
  };
}

export const PEN_UP_JUMP_THRESHOLD_NORM: number = 0.08;
export const PEN_UP_ORIGIN_SNAP_THRESHOLD_NORM: number = 0.02;
const PEN_ORIGIN_EPS_NORM: number = 1e-4;

export interface ResolvedPenNorm {
  nx: number;
  ny: number;
  reusedLast: boolean;
}

export function resolvePenPhaseNorm(
  phase: number,
  rawNx: number,
  rawNy: number,
  lastNormX: number,
  lastNormY: number,
  penDown: boolean,
  hasValidLastNorm: boolean
): ResolvedPenNorm {
  const safeLastX: number = clamp01(lastNormX);
  const safeLastY: number = clamp01(lastNormY);
  if (phase === PEN_PHASE_HOVER_EXIT || phase === PEN_PHASE_CANCEL) {
    return { nx: safeLastX, ny: safeLastY, reusedLast: true };
  }
  const clampedX: number = clamp01(rawNx);
  const clampedY: number = clamp01(rawNy);
  if (phase === PEN_PHASE_UP && penDown && hasValidLastNorm) {
    const dist: number = Math.hypot(clampedX - safeLastX, clampedY - safeLastY);
    const isOriginSnap: boolean =
      clampedX <= PEN_ORIGIN_EPS_NORM &&
      clampedY <= PEN_ORIGIN_EPS_NORM &&
      dist > PEN_UP_ORIGIN_SNAP_THRESHOLD_NORM;
    if (dist > PEN_UP_JUMP_THRESHOLD_NORM || isOriginSnap) {
      return { nx: safeLastX, ny: safeLastY, reusedLast: true };
    }
  }
  return { nx: clampedX, ny: clampedY, reusedLast: false };
}

/**
 * Selects the active stylus TouchObject when palm/finger and stylus points
 * coexist in the same TouchEvent. Never blindly picks touches[0] without
 * excluding known non-stylus contacts or prioritizing changedTouches.
 */
export function selectStylusTouchPoint(
  changedTouches: Array<TouchObject> | undefined,
  touches: Array<TouchObject> | undefined,
  targetType: TouchType,
  activeStylusTouchId: number,
  knownNonStylusIds: Set<number>
): TouchObject | undefined {
  if (activeStylusTouchId >= 0) {
    if (changedTouches !== undefined) {
      for (let i: number = 0; i < changedTouches.length; i++) {
        if (changedTouches[i].id === activeStylusTouchId) {
          return changedTouches[i];
        }
      }
    }
    if (touches !== undefined) {
      for (let i: number = 0; i < touches.length; i++) {
        if (touches[i].id === activeStylusTouchId) {
          return touches[i];
        }
      }
    }
  }

  if (changedTouches !== undefined && changedTouches.length > 0) {
    for (let i: number = 0; i < changedTouches.length; i++) {
      const pt: TouchObject = changedTouches[i];
      if (!knownNonStylusIds.has(pt.id) && (pt.type === targetType || pt.type === undefined)) {
        return pt;
      }
    }
    for (let i: number = 0; i < changedTouches.length; i++) {
      const pt: TouchObject = changedTouches[i];
      if (!knownNonStylusIds.has(pt.id)) {
        return pt;
      }
    }
    if (targetType === TouchType.Down) {
      return changedTouches[0];
    }
  }

  if (touches !== undefined && touches.length > 0) {
    for (let i: number = 0; i < touches.length; i++) {
      const pt: TouchObject = touches[i];
      if (!knownNonStylusIds.has(pt.id) && (pt.type === targetType || pt.type === undefined)) {
        return pt;
      }
    }
    for (let i: number = 0; i < touches.length; i++) {
      const pt: TouchObject = touches[i];
      if (!knownNonStylusIds.has(pt.id)) {
        return pt;
      }
    }
  }
  return undefined;
}

export class PenInputRouter {
  private penInRange: boolean = false;
  private penDown: boolean = false;
  private lastPenInactiveAtMs: number = -1;
  private lastStylusActivityMs: number = -1;
  private lastNormX: number = 0.5;
  private lastNormY: number = 0.5;
  private hasValidLastNorm: boolean = false;
  private activeStylusTouchId: number = -1;
  private knownNonStylusTouchIds: Set<number> = new Set<number>();
  private softwareEraser: boolean = false;
  private softwareBarrelSecondary: boolean = false;
  private pressureCurve: PressureCurve = new PressureCurve();

  setPressureCurveConfig(config: PressureCurveConfig): void {
    this.pressureCurve.setConfig(config);
  }

  setPressureCurveConfigJson(rawJson: string): void {
    this.pressureCurve.setConfigJson(rawJson);
  }

  getPressureCurveConfig(): PressureCurveConfig {
    return this.pressureCurve.getConfig();
  }

  setSoftwareEraser(enabled: boolean): void {
    this.softwareEraser = enabled;
  }

  isSoftwareEraserEnabled(): boolean {
    return this.softwareEraser;
  }

  setSoftwareBarrelSecondary(enabled: boolean): void {
    this.softwareBarrelSecondary = enabled;
  }

  isSoftwareBarrelSecondaryEnabled(): boolean {
    return this.softwareBarrelSecondary;
  }

  isPenInRange(): boolean {
    return this.penInRange;
  }

  isPenDown(): boolean {
    return this.penDown;
  }

  getLastPenInactiveAtMs(): number {
    return this.lastPenInactiveAtMs;
  }

  getLastStylusActivityMs(): number {
    return this.lastStylusActivityMs;
  }

  getActiveStylusTouchId(): number {
    return this.activeStylusTouchId;
  }

  getLastNormX(): number {
    return this.hasValidLastNorm ? this.lastNormX : -1;
  }

  getLastNormY(): number {
    return this.hasValidLastNorm ? this.lastNormY : -1;
  }

  clearStylusActivity(): void {
    this.lastPenInactiveAtMs = -1;
    this.lastStylusActivityMs = -1;
    this.activeStylusTouchId = -1;
    this.knownNonStylusTouchIds.clear();
  }

  noteNonStylusTouchEvent(event: TouchEvent): void {
    if (isStylusSourceTool(event.sourceTool)) {
      return;
    }
    if (event.type === TouchType.Cancel) {
      this.knownNonStylusTouchIds.clear();
      return;
    }
    const handleList = (list: Array<TouchObject> | undefined, allowDefaultLift: boolean) => {
      if (list === undefined) {
        return;
      }
      for (let i: number = 0; i < list.length; i++) {
        const pt: TouchObject = list[i];
        if (pt.id === this.activeStylusTouchId) {
          continue;
        }
        const ptType: TouchType = pt.type !== undefined ? pt.type : (allowDefaultLift ? event.type : TouchType.Move);
        if (ptType === TouchType.Up || ptType === TouchType.Cancel) {
          this.knownNonStylusTouchIds.delete(pt.id);
        } else {
          this.knownNonStylusTouchIds.add(pt.id);
        }
      }
    };
    handleList(event.changedTouches, true);
    handleList(event.touches, false);
  }

  handleTouchEvent(
    event: TouchEvent,
    surfaceRect: PenSurfaceRect,
    isDrawingTabletSurface: boolean,
    onFeedback?: (fb: PenVisualFeedback) => void
  ): boolean {
    if (!isStylusSourceTool(event.sourceTool)) {
      this.noteNonStylusTouchEvent(event);
      return false;
    }
    if (surfaceRect.widthVp <= 0 || surfaceRect.heightVp <= 0) {
      return true;
    }

    let phase: number = PEN_PHASE_MOVE;
    if (event.type === TouchType.Down) {
      phase = PEN_PHASE_DOWN;
    } else if (event.type === TouchType.Move) {
      phase = PEN_PHASE_MOVE;
    } else if (event.type === TouchType.Up) {
      phase = PEN_PHASE_UP;
    } else {
      phase = PEN_PHASE_CANCEL;
    }

    let rawNx: number = this.lastNormX;
    let rawNy: number = this.lastNormY;
    let matchedTouchId: number = -1;
    if (phase !== PEN_PHASE_CANCEL) {
      const primary: TouchObject | undefined = selectStylusTouchPoint(
        event.changedTouches,
        event.touches,
        event.type,
        this.activeStylusTouchId,
        this.knownNonStylusTouchIds
      );
      if (primary === undefined) {
        // Event carried no matching stylus touch point; do not misroute finger/palm coords as pen.
        return true;
      }
      matchedTouchId = primary.id;
      this.activeStylusTouchId = matchedTouchId;
      this.knownNonStylusTouchIds.delete(matchedTouchId);
      rawNx = clamp01((primary.x - surfaceRect.leftVp) / surfaceRect.widthVp);
      rawNy = clamp01((primary.y - surfaceRect.topVp) / surfaceRect.heightVp);
    } else {
      this.activeStylusTouchId = -1;
    }

    const resolved: ResolvedPenNorm = resolvePenPhaseNorm(
      phase,
      rawNx,
      rawNy,
      this.lastNormX,
      this.lastNormY,
      this.penDown,
      this.hasValidLastNorm
    );
    const nx: number = resolved.nx;
    const ny: number = resolved.ny;
    if (!resolved.reusedLast) {
      this.lastNormX = nx;
      this.lastNormY = ny;
      this.hasValidLastNorm = true;
    }
    const feedbackX: number = surfaceRect.leftVp + nx * surfaceRect.widthVp;
    const feedbackY: number = surfaceRect.topVp + ny * surfaceRect.heightVp;

    const isRubber: boolean = isRubberSourceTool(event.sourceTool) || this.softwareEraser;
    const rawPressure: number = clamp01(event.pressure !== undefined ? event.pressure : 0.5);
    const tiltX: number = clampRange(event.tiltX !== undefined ? event.tiltX : 0, -90, 90);
    const tiltY: number = clampRange(event.tiltY !== undefined ? event.tiltY : 0, -90, 90);
    const rawTwist: number = event.rollAngle !== undefined ? event.rollAngle : 0;
    const twist: number = Number.isFinite(rawTwist) ? (((rawTwist % 360) + 360) % 360) : 0;

    let flags: number = PEN_FLAG_IN_RANGE;
    if (isDrawingTabletSurface) {
      flags |= PEN_FLAG_DRAWING_TABLET_SURFACE;
    }
    if (isRubber) {
      flags |= PEN_FLAG_ERASER;
    }
    if (this.softwareBarrelSecondary) {
      flags |= PEN_FLAG_BARREL_SECONDARY;
    }

    const nowMs: number = Date.now();
    this.lastStylusActivityMs = nowMs;
    if (phase === PEN_PHASE_DOWN || phase === PEN_PHASE_MOVE) {
      flags |= PEN_FLAG_TIP_DOWN;
      this.penInRange = true;
      this.penDown = true;
    } else if (phase === PEN_PHASE_UP) {
      this.penDown = false;
      this.penInRange = false;
      this.activeStylusTouchId = -1;
      this.lastPenInactiveAtMs = nowMs;
    } else {
      flags &= ~PEN_FLAG_IN_RANGE;
      this.penDown = false;
      this.penInRange = false;
      this.activeStylusTouchId = -1;
      this.lastPenInactiveAtMs = nowMs;
    }

    const mappedPressure: number =
      (phase === PEN_PHASE_DOWN || phase === PEN_PHASE_MOVE)
        ? this.pressureCurve.evaluate(rawPressure)
        : 0;

    native.sendPenInput(
      phase,
      flags,
      nx,
      ny,
      mappedPressure,
      tiltX,
      tiltY,
      twist
    );

    if (onFeedback !== undefined) {
      onFeedback({
        active: this.penInRange || this.penDown,
        inContact: this.penDown,
        xVp: feedbackX,
        yVp: feedbackY,
        pressure: this.penDown ? mappedPressure : 0,
        eraser: isRubber
      });
    }
    return true;
  }

  handleHover(
    isHover: boolean,
    event: HoverEvent,
    surfaceRect: PenSurfaceRect,
    isDrawingTabletSurface: boolean,
    onFeedback?: (fb: PenVisualFeedback) => void
  ): boolean {
    if (!isStylusSourceTool(event.sourceTool)) {
      return false;
    }
    if (surfaceRect.widthVp <= 0 || surfaceRect.heightVp <= 0) {
      return true;
    }

    const isRubber: boolean = isRubberSourceTool(event.sourceTool) || this.softwareEraser;
    let flags: number = isDrawingTabletSurface ? PEN_FLAG_DRAWING_TABLET_SURFACE : 0;
    if (isRubber) {
      flags |= PEN_FLAG_ERASER;
    }
    if (this.softwareBarrelSecondary) {
      flags |= PEN_FLAG_BARREL_SECONDARY;
    }

    const nowMs: number = Date.now();
    this.lastStylusActivityMs = nowMs;
    let nx: number;
    let ny: number;
    if (isHover) {
      const localX: number =
        (event.x !== undefined && Number.isFinite(event.x))
          ? event.x
          : (surfaceRect.leftVp + this.lastNormX * surfaceRect.widthVp);
      const localY: number =
        (event.y !== undefined && Number.isFinite(event.y))
          ? event.y
          : (surfaceRect.topVp + this.lastNormY * surfaceRect.heightVp);
      nx = clamp01((localX - surfaceRect.leftVp) / surfaceRect.widthVp);
      ny = clamp01((localY - surfaceRect.topVp) / surfaceRect.heightVp);
      this.lastNormX = nx;
      this.lastNormY = ny;
      this.hasValidLastNorm = true;
      flags |= PEN_FLAG_IN_RANGE;
      this.penInRange = true;
      this.lastPenInactiveAtMs = nowMs;
      native.sendPenInput(PEN_PHASE_HOVER_ENTER, flags, nx, ny, 0, 0, 0, 0);
    } else {
      // HoverExit 绝不读取离屏帧可能畸变的 event.x/y，严格复用最后一次有效归一化坐标
      const resolved: ResolvedPenNorm = resolvePenPhaseNorm(
        PEN_PHASE_HOVER_EXIT,
        0,
        0,
        this.lastNormX,
        this.lastNormY,
        this.penDown,
        this.hasValidLastNorm
      );
      nx = resolved.nx;
      ny = resolved.ny;
      if (this.penDown) {
        native.sendPenInput(PEN_PHASE_UP, flags | PEN_FLAG_IN_RANGE, nx, ny, 0, 0, 0, 0);
      }
      native.sendPenInput(PEN_PHASE_HOVER_EXIT, flags, nx, ny, 0, 0, 0, 0);
      this.penDown = false;
      this.penInRange = false;
      this.lastPenInactiveAtMs = nowMs;
    }

    if (onFeedback !== undefined) {
      const feedbackX: number = surfaceRect.leftVp + nx * surfaceRect.widthVp;
      const feedbackY: number = surfaceRect.topVp + ny * surfaceRect.heightVp;
      onFeedback({
        active: isHover,
        inContact: false,
        xVp: feedbackX,
        yVp: feedbackY,
        pressure: 0,
        eraser: isRubber
      });
    }
    return true;
  }

  handleHoverMove(
    event: HoverEvent,
    surfaceRect: PenSurfaceRect,
    isDrawingTabletSurface: boolean,
    onFeedback?: (fb: PenVisualFeedback) => void
  ): boolean {
    if (!isStylusSourceTool(event.sourceTool)) {
      return false;
    }
    if (surfaceRect.widthVp <= 0 || surfaceRect.heightVp <= 0) {
      return true;
    }
    const localX: number =
      (event.x !== undefined && Number.isFinite(event.x))
        ? event.x
        : (surfaceRect.leftVp + this.lastNormX * surfaceRect.widthVp);
    const localY: number =
      (event.y !== undefined && Number.isFinite(event.y))
        ? event.y
        : (surfaceRect.topVp + this.lastNormY * surfaceRect.heightVp);
    const nx: number = clamp01((localX - surfaceRect.leftVp) / surfaceRect.widthVp);
    const ny: number = clamp01((localY - surfaceRect.topVp) / surfaceRect.heightVp);
    this.lastNormX = nx;
    this.lastNormY = ny;
    this.hasValidLastNorm = true;

    const isRubber: boolean = isRubberSourceTool(event.sourceTool) || this.softwareEraser;
    let flags: number = PEN_FLAG_IN_RANGE;
    if (isDrawingTabletSurface) {
      flags |= PEN_FLAG_DRAWING_TABLET_SURFACE;
    }
    if (isRubber) {
      flags |= PEN_FLAG_ERASER;
    }
    if (this.softwareBarrelSecondary) {
      flags |= PEN_FLAG_BARREL_SECONDARY;
    }
    this.penInRange = true;
    const hoverNowMs: number = Date.now();
    this.lastStylusActivityMs = hoverNowMs;
    this.lastPenInactiveAtMs = hoverNowMs;
    native.sendPenInput(PEN_PHASE_HOVER_MOVE, flags, nx, ny, 0, 0, 0, 0);

    if (onFeedback !== undefined) {
      onFeedback({
        active: true,
        inContact: false,
        xVp: localX,
        yVp: localY,
        pressure: 0,
        eraser: isRubber
      });
    }
    return true;
  }

  cancelIfActive(isDrawingTabletSurface: boolean): void {
    this.softwareBarrelSecondary = false;
    if (!this.penInRange && !this.penDown) {
      return;
    }
    const flags: number = isDrawingTabletSurface ? PEN_FLAG_DRAWING_TABLET_SURFACE : 0;
    if (this.penDown) {
      native.sendPenInput(PEN_PHASE_CANCEL, flags, this.lastNormX, this.lastNormY, 0, 0, 0, 0);
    } else {
      native.sendPenInput(PEN_PHASE_HOVER_EXIT, flags, this.lastNormX, this.lastNormY, 0, 0, 0, 0);
    }
    this.penDown = false;
    this.penInRange = false;
    this.activeStylusTouchId = -1;
    this.lastPenInactiveAtMs = Date.now();
  }
}
