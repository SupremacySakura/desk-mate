import {
  HID_MOD_CTRL,
  HID_MOD_META,
  HID_MOD_SHIFT,
  TP_KIND_CANCEL,
  TP_KIND_DOWN,
  TP_KIND_MOVE,
  TP_KIND_UP
} from './KeyboardLayout';
import {
  HID_KEY_Y,
  HID_KEY_Z
} from './TabletExpressKeys';

export const CANVAS_GESTURES_STORAGE_KEY_ENABLED: string = 'deskMateCanvasGesturesEnabled';
export const CANVAS_GESTURES_STORAGE_KEY_ACTIVATION: string = 'deskMateCanvasGestureActivation';

export type CanvasGestureActivationMode = 'stylus_window' | 'always';
export type CanvasShortcutAction = 'undo' | 'redo';
export type CanvasPointerPhase = 'down' | 'move' | 'up' | 'cancel';

export const CANVAS_GESTURE_STYLUS_WINDOW_MS: number = 10000;
export const CANVAS_GESTURE_PALM_WINDOW_MS: number = 150;
export const CANVAS_TWO_FINGER_JOIN_WINDOW_MS: number = 140;
export const CANVAS_TWO_FINGER_TAP_MAX_MS: number = 280;
export const CANVAS_THREE_FINGER_TAP_MAX_MS: number = 320;
export const CANVAS_TAP_MOVE_THRESHOLD_VP: number = 14;
export const CANVAS_PAN_MOVE_THRESHOLD_VP: number = 14;
export const CANVAS_PINCH_SPAN_THRESHOLD_VP: number = 14;
export const CANVAS_SINGLE_FINGER_PROMOTE_MS: number = 70;
export const CANVAS_PALM_MAJOR_THRESHOLD_VP: number = 48;
export const CANVAS_PALM_SIZE_THRESHOLD: number = 0.45;

export interface CanvasShortcutSpec {
  action: CanvasShortcutAction;
  modMask: number;
  hidUsage: number;
  toastText: string;
}

export interface CanvasPointerInput {
  id: number;
  phase: CanvasPointerPhase;
  xVp: number;
  yVp: number;
  majorVp: number;
  normalizedSize: number;
  canceled: boolean;
}

export interface CanvasTrackpadOutputEvent {
  kind: number;
  pointerId: number;
  normX: number;
  normY: number;
  aspect: number;
  commit: boolean;
  activeCount: number;
}

export interface CanvasDisplayOutputPoint {
  id: number;
  normX: number;
  normY: number;
  xVp: number;
  yVp: number;
}

export interface CanvasGestureListener {
  onTriggerShortcut: (spec: CanvasShortcutSpec) => void;
  onTrackpadFrame: (events: Array<CanvasTrackpadOutputEvent>) => void;
  onTrackpadCancel: () => void;
  onDisplayTouchFrame: (cancel: boolean, points: Array<CanvasDisplayOutputPoint>) => void;
}

interface TrackedFinger {
  id: number;
  startX: number;
  startY: number;
  curX: number;
  curY: number;
  downTimeMs: number;
  movedExceedsTap: boolean;
}

type RecognizerState =
  | 'idle'
  | 'pending_classify'
  | 'trackpad_pan_pinch'
  | 'display_pass_through'
  | 'cooldown_until_zero';

function clamp01(val: number): number {
  if (!Number.isFinite(val)) {
    return 0;
  }
  return Math.min(1, Math.max(0, val));
}

export function normalizeCanvasGestureActivationMode(raw: string): CanvasGestureActivationMode {
  return raw === 'always' ? 'always' : 'stylus_window';
}

export function canvasGestureActivationLabel(mode: CanvasGestureActivationMode): string {
  return mode === 'always' ? '始终启用' : '用笔后 10 秒内自动激活';
}

export function resolveCanvasShortcutSpec(
  action: CanvasShortcutAction,
  isMacHost: boolean
): CanvasShortcutSpec {
  if (action === 'redo') {
    if (isMacHost) {
      return {
        action: 'redo',
        modMask: HID_MOD_META | HID_MOD_SHIFT,
        hidUsage: HID_KEY_Z,
        toastText: '重做 ⇧⌘Z'
      };
    }
    return {
      action: 'redo',
      modMask: HID_MOD_CTRL,
      hidUsage: HID_KEY_Y,
      toastText: '重做 Ctrl+Y'
    };
  }
  return {
    action: 'undo',
    modMask: isMacHost ? HID_MOD_META : HID_MOD_CTRL,
    hidUsage: HID_KEY_Z,
    toastText: isMacHost ? '撤销 ⌘Z' : '撤销 Ctrl+Z'
  };
}

export function isPalmTouchSample(pointer: CanvasPointerInput): boolean {
  if (pointer.canceled) {
    return true;
  }
  if (Number.isFinite(pointer.majorVp) && pointer.majorVp >= CANVAS_PALM_MAJOR_THRESHOLD_VP) {
    return true;
  }
  if (Number.isFinite(pointer.normalizedSize)
    && pointer.normalizedSize >= CANVAS_PALM_SIZE_THRESHOLD
    && pointer.normalizedSize <= 1.0) {
    return true;
  }
  return false;
}

export class CanvasGestureRecognizer {
  private enabled: boolean = true;
  private activationMode: CanvasGestureActivationMode = 'stylus_window';
  private isMacHost: boolean = true;
  private lastStylusActivityMs: number = -1;

  private state: RecognizerState = 'idle';
  private fingers: Map<number, TrackedFinger> = new Map<number, TrackedFinger>();
  private ignoredPalmIds: Set<number> = new Set<number>();
  private gestureStartTimeMs: number = 0;
  private maxFingerCount: number = 0;
  private tapEligible: boolean = false;
  private wasSuppressedSingleOnDown: boolean = false;
  private lastSurfaceW: number = 1;
  private lastSurfaceH: number = 1;

  setConfig(enabled: boolean, activationMode: CanvasGestureActivationMode, isMacHost: boolean): void {
    this.enabled = enabled;
    this.activationMode = activationMode;
    this.isMacHost = isMacHost;
  }

  isEnabled(): boolean {
    return this.enabled;
  }

  getActivationMode(): CanvasGestureActivationMode {
    return this.activationMode;
  }

  recordStylusActivity(nowMs: number): void {
    this.lastStylusActivityMs = nowMs;
  }

  clearStylusActivity(): void {
    this.lastStylusActivityMs = -1;
  }

  getLastStylusActivityMs(): number {
    return this.lastStylusActivityMs;
  }

  isIdle(): boolean {
    return this.state === 'idle' && this.fingers.size === 0;
  }

  isActiveTrackpadPanPinch(): boolean {
    return this.state === 'trackpad_pan_pinch';
  }

  isDisplayShortcutGateOpen(nowMs: number): boolean {
    if (!this.enabled) {
      return false;
    }
    if (this.activationMode === 'always') {
      return true;
    }
    if (this.lastStylusActivityMs < 0) {
      return false;
    }
    const elapsed: number = nowMs - this.lastStylusActivityMs;
    return elapsed >= 0 && elapsed <= CANVAS_GESTURE_STYLUS_WINDOW_MS;
  }

  reset(emitCancel: boolean, listener?: CanvasGestureListener): void {
    if (emitCancel && listener !== undefined) {
      if (this.state === 'trackpad_pan_pinch') {
        listener.onTrackpadCancel();
      } else if (this.state === 'display_pass_through') {
        listener.onDisplayTouchFrame(true, []);
      }
    }
    this.fingers.clear();
    this.ignoredPalmIds.clear();
    this.state = 'idle';
    this.gestureStartTimeMs = 0;
    this.maxFingerCount = 0;
    this.tapEligible = false;
    this.wasSuppressedSingleOnDown = false;
  }

  private shouldSuppressSingleFinger(
    nowMs: number,
    penInRange: boolean,
    penTipDown: boolean,
    penLastInactiveAtMs: number
  ): boolean {
    if (penInRange || penTipDown) {
      return true;
    }
    if (penLastInactiveAtMs >= 0) {
      const elapsed: number = nowMs - penLastInactiveAtMs;
      return elapsed >= 0 && elapsed < CANVAS_GESTURE_PALM_WINDOW_MS;
    }
    return false;
  }

  private abortActiveOutputToCooldown(listener: CanvasGestureListener): void {
    if (this.state === 'trackpad_pan_pinch') {
      listener.onTrackpadCancel();
    } else if (this.state === 'display_pass_through') {
      listener.onDisplayTouchFrame(true, []);
    }
    this.tapEligible = false;
    this.state = this.fingers.size > 0 ? 'cooldown_until_zero' : 'idle';
  }

  processTouchFrame(
    nowMs: number,
    surfaceWidthVp: number,
    surfaceHeightVp: number,
    inputs: Array<CanvasPointerInput>,
    isDrawingTabletSurface: boolean,
    penInRange: boolean,
    penTipDown: boolean,
    penLastInactiveAtMs: number,
    globalCancel: boolean,
    listener: CanvasGestureListener
  ): void {
    if (!Number.isFinite(surfaceWidthVp) || !Number.isFinite(surfaceHeightVp)
      || surfaceWidthVp <= 0 || surfaceHeightVp <= 0) {
      return;
    }
    this.lastSurfaceW = surfaceWidthVp;
    this.lastSurfaceH = surfaceHeightVp;

    if (isDrawingTabletSurface && !this.enabled) {
      if (this.state !== 'idle' || this.fingers.size > 0) {
        this.reset(true, listener);
      }
      return;
    }

    if (penTipDown) {
      if (this.state === 'trackpad_pan_pinch') {
        listener.onTrackpadCancel();
      } else if (this.state === 'display_pass_through') {
        listener.onDisplayTouchFrame(true, []);
      }
      this.fingers.clear();
      this.ignoredPalmIds.clear();
      this.tapEligible = false;
      this.maxFingerCount = 0;
      this.state = 'idle';
      return;
    }

    if (globalCancel) {
      this.reset(true, listener);
      return;
    }

    const liftedForOutput: Array<TrackedFinger> = [];
    const liftedWasCancel: Array<boolean> = [];
    const newDownIds: Set<number> = new Set<number>();
    let palmBloomedOnActiveFinger: boolean = false;

    for (let i: number = 0; i < inputs.length; i++) {
      const p: CanvasPointerInput = inputs[i];
      const isUpOrCancel: boolean = p.phase === 'up' || p.phase === 'cancel';
      if (this.ignoredPalmIds.has(p.id)) {
        if (isUpOrCancel) {
          this.ignoredPalmIds.delete(p.id);
        }
        continue;
      }

      if (p.phase === 'down') {
        if (isPalmTouchSample(p)) {
          this.ignoredPalmIds.add(p.id);
          continue;
        }
        if (this.fingers.size === 0 && this.state === 'idle') {
          this.gestureStartTimeMs = nowMs;
          this.maxFingerCount = 0;
          this.tapEligible = true;
          this.wasSuppressedSingleOnDown =
            !isDrawingTabletSurface
            && this.shouldSuppressSingleFinger(nowMs, penInRange, penTipDown, penLastInactiveAtMs);
          this.state = 'pending_classify';
        } else if ((nowMs - this.gestureStartTimeMs) > CANVAS_TWO_FINGER_JOIN_WINDOW_MS) {
          this.tapEligible = false;
        }
        this.fingers.set(p.id, {
          id: p.id,
          startX: p.xVp,
          startY: p.yVp,
          curX: p.xVp,
          curY: p.yVp,
          downTimeMs: nowMs,
          movedExceedsTap: false
        });
        newDownIds.add(p.id);
      } else if (p.phase === 'move') {
        if (isPalmTouchSample(p)) {
          this.ignoredPalmIds.add(p.id);
          if (this.fingers.has(p.id)) {
            this.fingers.delete(p.id);
            palmBloomedOnActiveFinger = true;
          }
          continue;
        }
        const existing: TrackedFinger | undefined = this.fingers.get(p.id);
        if (existing !== undefined) {
          existing.curX = p.xVp;
          existing.curY = p.yVp;
          const disp: number = Math.hypot(p.xVp - existing.startX, p.yVp - existing.startY);
          if (disp >= CANVAS_TAP_MOVE_THRESHOLD_VP) {
            existing.movedExceedsTap = true;
            this.tapEligible = false;
          }
        } else if (!this.ignoredPalmIds.has(p.id)) {
          if (this.fingers.size === 0 && this.state === 'idle') {
            this.gestureStartTimeMs = nowMs;
            this.maxFingerCount = 0;
            this.tapEligible = true;
            this.wasSuppressedSingleOnDown =
              !isDrawingTabletSurface
              && this.shouldSuppressSingleFinger(nowMs, penInRange, penTipDown, penLastInactiveAtMs);
            this.state = 'pending_classify';
          } else if ((nowMs - this.gestureStartTimeMs) > CANVAS_TWO_FINGER_JOIN_WINDOW_MS) {
            this.tapEligible = false;
          }
          this.fingers.set(p.id, {
            id: p.id,
            startX: p.xVp,
            startY: p.yVp,
            curX: p.xVp,
            curY: p.yVp,
            downTimeMs: nowMs,
            movedExceedsTap: false
          });
          newDownIds.add(p.id);
        }
      } else if (isUpOrCancel) {
        const existing: TrackedFinger | undefined = this.fingers.get(p.id);
        if (existing !== undefined) {
          existing.curX = p.xVp;
          existing.curY = p.yVp;
          const disp: number = Math.hypot(p.xVp - existing.startX, p.yVp - existing.startY);
          if (disp >= CANVAS_TAP_MOVE_THRESHOLD_VP || p.phase === 'cancel') {
            existing.movedExceedsTap = true;
            this.tapEligible = false;
          }
          liftedForOutput.push(existing);
          liftedWasCancel.push(p.phase === 'cancel' || p.canceled);
          this.fingers.delete(p.id);
        }
      }
    }

    if (palmBloomedOnActiveFinger) {
      this.abortActiveOutputToCooldown(listener);
      return;
    }

    this.maxFingerCount = Math.max(this.maxFingerCount, this.fingers.size);

    if (isDrawingTabletSurface) {
      this.evaluateDrawingTablet(nowMs, liftedForOutput, liftedWasCancel, newDownIds, listener);
    } else {
      this.evaluateDisplayScreen(
        nowMs, penInRange, penTipDown, penLastInactiveAtMs, listener);
    }
  }

  private evaluateDrawingTablet(
    nowMs: number,
    liftedForOutput: Array<TrackedFinger>,
    liftedWasCancel: Array<boolean>,
    newDownIds: Set<number>,
    listener: CanvasGestureListener
  ): void {
    const count: number = this.fingers.size;

    if (count === 0) {
      if (this.state === 'trackpad_pan_pinch') {
        this.emitTrackpadBatch(liftedForOutput, liftedWasCancel, newDownIds, false, listener);
      } else if (this.state === 'pending_classify' && this.tapEligible) {
        const durMs: number = nowMs - this.gestureStartTimeMs;
        if (this.maxFingerCount === 2 && durMs <= CANVAS_TWO_FINGER_TAP_MAX_MS) {
          listener.onTriggerShortcut(resolveCanvasShortcutSpec('undo', this.isMacHost));
        } else if (this.maxFingerCount === 3 && durMs <= CANVAS_THREE_FINGER_TAP_MAX_MS) {
          listener.onTriggerShortcut(resolveCanvasShortcutSpec('redo', this.isMacHost));
        }
      }
      this.reset(false);
      return;
    }

    if (this.state === 'cooldown_until_zero') {
      return;
    }

    if (count >= 4) {
      this.abortActiveOutputToCooldown(listener);
      return;
    }

    if (this.state === 'trackpad_pan_pinch') {
      if (count >= 3) {
        this.abortActiveOutputToCooldown(listener);
        return;
      }
      this.emitTrackpadBatch(liftedForOutput, liftedWasCancel, newDownIds, false, listener);
      return;
    }

    // state === 'pending_classify'
    if (count === 1) {
      // Single finger in pure DrawingTablet mode is always discarded.
      return;
    }

    if (count === 2 && this.maxFingerCount === 2) {
      const pair: Array<TrackedFinger> = Array.from(this.fingers.values());
      const a: TrackedFinger = pair[0];
      const b: TrackedFinger = pair[1];
      const startMidX: number = 0.5 * (a.startX + b.startX);
      const startMidY: number = 0.5 * (a.startY + b.startY);
      const curMidX: number = 0.5 * (a.curX + b.curX);
      const curMidY: number = 0.5 * (a.curY + b.curY);
      const centroidMove: number = Math.hypot(curMidX - startMidX, curMidY - startMidY);
      const startSpan: number = Math.hypot(a.startX - b.startX, a.startY - b.startY);
      const curSpan: number = Math.hypot(a.curX - b.curX, a.curY - b.curY);
      const spanDelta: number = Math.abs(curSpan - startSpan);
      const maxDisp: number = Math.max(
        Math.hypot(a.curX - a.startX, a.curY - a.startY),
        Math.hypot(b.curX - b.startX, b.curY - b.startY)
      );

      if (centroidMove >= CANVAS_PAN_MOVE_THRESHOLD_VP
        || spanDelta >= CANVAS_PINCH_SPAN_THRESHOLD_VP
        || maxDisp >= 18) {
        this.tapEligible = false;
        this.state = 'trackpad_pan_pinch';
        this.emitTrackpadBatch([], [], new Set<number>(), true, listener);
        this.emitTrackpadBatch([], [], new Set<number>(), false, listener);
      }
      return;
    }

    if (count === 3) {
      let anyMoved: boolean = false;
      this.fingers.forEach((f: TrackedFinger) => {
        if (f.movedExceedsTap) {
          anyMoved = true;
        }
      });
      if (anyMoved) {
        this.tapEligible = false;
        this.state = 'cooldown_until_zero';
      }
    }
  }

  private evaluateDisplayScreen(
    nowMs: number,
    penInRange: boolean,
    penTipDown: boolean,
    penLastInactiveAtMs: number,
    listener: CanvasGestureListener
  ): void {
    const count: number = this.fingers.size;

    if (count === 0) {
      if (this.state === 'display_pass_through') {
        listener.onDisplayTouchFrame(false, []);
      } else if (this.state === 'pending_classify') {
        const durMs: number = nowMs - this.gestureStartTimeMs;
        if (this.maxFingerCount === 2 && this.tapEligible && durMs <= CANVAS_TWO_FINGER_TAP_MAX_MS) {
          listener.onTriggerShortcut(resolveCanvasShortcutSpec('undo', this.isMacHost));
        } else if (this.maxFingerCount === 3 && this.tapEligible && durMs <= CANVAS_THREE_FINGER_TAP_MAX_MS) {
          listener.onTriggerShortcut(resolveCanvasShortcutSpec('redo', this.isMacHost));
        } else if (this.maxFingerCount === 1
          && !this.wasSuppressedSingleOnDown
          && !this.shouldSuppressSingleFinger(nowMs, penInRange, penTipDown, penLastInactiveAtMs)) {
          // Replay quick single-finger tap to display touch path.
          // Note: finger already lifted, so replay start point press + lift.
          // (We only get here when single finger lifted within 70ms.)
          if (this.lastDownDisplayPoint !== undefined) {
            listener.onDisplayTouchFrame(false, [this.lastDownDisplayPoint]);
            listener.onDisplayTouchFrame(false, []);
          }
        }
      }
      this.lastDownDisplayPoint = undefined;
      this.reset(false);
      return;
    }

    if (this.state === 'cooldown_until_zero') {
      return;
    }

    if (this.state === 'display_pass_through') {
      this.emitDisplayCurrentFingers(false, listener);
      return;
    }

    // state === 'pending_classify'
    if (count === 1 && this.maxFingerCount === 1) {
      const f: TrackedFinger = this.fingers.values().next().value as TrackedFinger;
      this.lastDownDisplayPoint = {
        id: f.id,
        normX: clamp01(f.startX / this.lastSurfaceW),
        normY: clamp01(f.startY / this.lastSurfaceH),
        xVp: f.startX,
        yVp: f.startY
      };
      if (this.shouldSuppressSingleFinger(nowMs, penInRange, penTipDown, penLastInactiveAtMs)) {
        return;
      }
      const disp: number = Math.hypot(f.curX - f.startX, f.curY - f.startY);
      const elapsed: number = nowMs - this.gestureStartTimeMs;
      if (disp >= CANVAS_PAN_MOVE_THRESHOLD_VP || elapsed >= CANVAS_SINGLE_FINGER_PROMOTE_MS) {
        this.state = 'display_pass_through';
        this.emitDisplayStartFingers(listener);
        this.emitDisplayCurrentFingers(false, listener);
      }
      return;
    }

    // count >= 2 in display mode
    this.lastDownDisplayPoint = undefined;
    let maxDisp: number = 0;
    this.fingers.forEach((f: TrackedFinger) => {
      const d: number = Math.hypot(f.curX - f.startX, f.curY - f.startY);
      if (d > maxDisp) {
        maxDisp = d;
      }
    });
    let spanDelta: number = 0;
    if (count === 2) {
      const pair: Array<TrackedFinger> = Array.from(this.fingers.values());
      const s0: number = Math.hypot(pair[0].startX - pair[1].startX, pair[0].startY - pair[1].startY);
      const s1: number = Math.hypot(pair[0].curX - pair[1].curX, pair[0].curY - pair[1].curY);
      spanDelta = Math.abs(s1 - s0);
    }
    const elapsed: number = nowMs - this.gestureStartTimeMs;
    const maxDur: number = count >= 3 ? CANVAS_THREE_FINGER_TAP_MAX_MS : CANVAS_TWO_FINGER_TAP_MAX_MS;
    if (maxDisp >= CANVAS_PAN_MOVE_THRESHOLD_VP
      || spanDelta >= CANVAS_PINCH_SPAN_THRESHOLD_VP
      || elapsed > maxDur
      || !this.tapEligible
      || count >= 4) {
      this.tapEligible = false;
      this.state = 'display_pass_through';
      this.emitDisplayStartFingers(listener);
      this.emitDisplayCurrentFingers(false, listener);
    }
  }

  private lastDownDisplayPoint: CanvasDisplayOutputPoint | undefined = undefined;

  private emitDisplayStartFingers(listener: CanvasGestureListener): void {
    const pts: Array<CanvasDisplayOutputPoint> = [];
    this.fingers.forEach((f: TrackedFinger) => {
      pts.push({
        id: f.id,
        normX: clamp01(f.startX / this.lastSurfaceW),
        normY: clamp01(f.startY / this.lastSurfaceH),
        xVp: f.startX,
        yVp: f.startY
      });
    });
    listener.onDisplayTouchFrame(false, pts);
  }

  private emitDisplayCurrentFingers(useStart: boolean, listener: CanvasGestureListener): void {
    const pts: Array<CanvasDisplayOutputPoint> = [];
    this.fingers.forEach((f: TrackedFinger) => {
      const px: number = useStart ? f.startX : f.curX;
      const py: number = useStart ? f.startY : f.curY;
      pts.push({
        id: f.id,
        normX: clamp01(px / this.lastSurfaceW),
        normY: clamp01(py / this.lastSurfaceH),
        xVp: px,
        yVp: py
      });
    });
    listener.onDisplayTouchFrame(false, pts);
  }

  private emitTrackpadBatch(
    liftedForOutput: Array<TrackedFinger>,
    liftedWasCancel: Array<boolean>,
    newDownIds: Set<number>,
    useStartDown: boolean,
    listener: CanvasGestureListener
  ): void {
    const aspect: number = this.lastSurfaceH > 0 ? (this.lastSurfaceW / this.lastSurfaceH) : 1.6;
    const activeCount: number = this.fingers.size;
    const out: Array<CanvasTrackpadOutputEvent> = [];

    for (let i: number = 0; i < liftedForOutput.length; i++) {
      const f: TrackedFinger = liftedForOutput[i];
      const kind: number = liftedWasCancel[i] ? TP_KIND_CANCEL : TP_KIND_UP;
      out.push({
        kind: kind,
        pointerId: f.id,
        normX: clamp01(f.curX / this.lastSurfaceW),
        normY: clamp01(f.curY / this.lastSurfaceH),
        aspect: aspect,
        commit: false,
        activeCount: activeCount
      });
    }

    this.fingers.forEach((f: TrackedFinger) => {
      const px: number = useStartDown ? f.startX : f.curX;
      const py: number = useStartDown ? f.startY : f.curY;
      const kind: number = (useStartDown || newDownIds.has(f.id)) ? TP_KIND_DOWN : TP_KIND_MOVE;
      out.push({
        kind: kind,
        pointerId: f.id,
        normX: clamp01(px / this.lastSurfaceW),
        normY: clamp01(py / this.lastSurfaceH),
        aspect: aspect,
        commit: false,
        activeCount: activeCount
      });
    });

    if (out.length === 0) {
      return;
    }
    out[out.length - 1].commit = true;
    listener.onTrackpadFrame(out);
  }
}
