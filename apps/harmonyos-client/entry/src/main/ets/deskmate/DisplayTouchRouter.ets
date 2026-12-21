import { normalizeTrackpadScrollSpeed, normalizeTrackpadSpeed } from './UiModels';
import { CanvasDisplayOutputPoint, CanvasShortcutSpec } from './CanvasGestureRecognizer';
import {
  HID_FLAG_KEY_DOWN,
  HID_MOD_ALT,
  HID_MOD_CTRL,
  HID_MOD_META,
  HID_MOD_SHIFT,
  KEY_KIND,
  TP_FLAG_COUNT_SHIFT,
  TP_FLAG_FRAME_COMMIT,
  TP_FLAG_MULTI_TOUCH,
  TP_FLAG_PRIMARY_BUTTON,
  TP_FLAG_CANVAS_TOUCH,
  TP_KIND_CANCEL,
  TP_KIND_DOWN,
  TP_KIND_MOVE,
  TP_KIND_UP
} from './KeyboardLayout';
import { HID_KEY_LALT, HID_KEY_LCTRL, HID_KEY_LMETA, HID_KEY_LSHIFT } from './TabletExpressKeys';
import native from 'libdeskmate_device.so';

interface DisplayTouchSettings {
  threeFingerEnabled: () => boolean;
  fourFingerEnabled: () => boolean;
  supportsCanvasTouch: () => boolean;
  shortcutGateOpen: (nowMs: number) => boolean;
  pointerSpeed: () => number;
  scrollSpeed: () => number;
}

// Each display owns its contact slots. Read settings at dispatch time, including on cancellation.
export class DisplayTouchRouter {
  private readonly settings: DisplayTouchSettings;
  private displayMultiFingerSuppressed: boolean = false;
  private displayTouchSlots: Map<number, number> = new Map<number, number>();
  private displayTouchPositions: Map<number, CanvasDisplayOutputPoint> = new Map<number, CanvasDisplayOutputPoint>();
  private displayPrimarySlot: number = -1;
  private displayCanvasTouchActive: boolean = false;

  constructor(settings: DisplayTouchSettings) {
    this.settings = settings;
  }

  clearCanvasTouch(): void {
    this.displayCanvasTouchActive = false;
  }

  private encodeDisplayTrackpadTuningKeycode(): number {
    const ptr: number = Math.min(4.0, Math.max(0.4, normalizeTrackpadSpeed(this.settings.pointerSpeed())));
    const scroll: number = Math.min(4.0, Math.max(0.25, normalizeTrackpadScrollSpeed(this.settings.scrollSpeed())));
    const ptrU16: number = Math.round(ptr * 1000.0);
    const scrollU16: number = Math.round(scroll * 1000.0);
    return ((ptrU16 << 16) | (scrollU16 & 0xFFFF)) >>> 0;
  }

  sendDisplayShortcutSpec(spec: CanvasShortcutSpec): void {
    if (spec.hidUsage === 0) {
      return;
    }
    const extraModUsages: Array<number> = [];
    const extraModBits: Array<number> = [];
    if ((spec.modMask & HID_MOD_CTRL) !== 0) {
      extraModUsages.push(HID_KEY_LCTRL);
      extraModBits.push(HID_MOD_CTRL);
    }
    if ((spec.modMask & HID_MOD_ALT) !== 0) {
      extraModUsages.push(HID_KEY_LALT);
      extraModBits.push(HID_MOD_ALT);
    }
    if ((spec.modMask & HID_MOD_SHIFT) !== 0) {
      extraModUsages.push(HID_KEY_LSHIFT);
      extraModBits.push(HID_MOD_SHIFT);
    }
    if ((spec.modMask & HID_MOD_META) !== 0) {
      extraModUsages.push(HID_KEY_LMETA);
      extraModBits.push(HID_MOD_META);
    }
    let runningMask: number = 0;
    for (let i: number = 0; i < extraModUsages.length; i++) {
      runningMask |= extraModBits[i];
      native.sendInput(KEY_KIND, 0, runningMask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, extraModUsages[i]);
    }
    native.sendInput(KEY_KIND, 0, runningMask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, spec.hidUsage);
    native.sendInput(KEY_KIND, 0, runningMask, 0, 0, 0, 0, spec.hidUsage);
    for (let i: number = extraModUsages.length - 1; i >= 0; i--) {
      runningMask &= ~extraModBits[i];
      native.sendInput(KEY_KIND, 0, runningMask, 0, 0, 0, 0, extraModUsages[i]);
    }
  }

  private allocateDisplayTouchSlot(pointerId: number): number {
    const existing: number | undefined = this.displayTouchSlots.get(pointerId);
    if (existing !== undefined) {
      return existing;
    }
    const used: Set<number> = new Set<number>(this.displayTouchSlots.values());
    for (let slot: number = 0; slot < 10; slot++) {
      if (!used.has(slot)) {
        this.displayTouchSlots.set(pointerId, slot);
        return slot;
      }
    }
    return -1;
  }

  emitDisplayTouchSnapshot(cancel: boolean, points: Array<CanvasDisplayOutputPoint>): void {
    const gatedDisplayMultiFinger: boolean =
      !cancel &&
      ((points.length === 3 && !this.settings.threeFingerEnabled()) ||
        (points.length >= 4 && !this.settings.fourFingerEnabled()));
    if (gatedDisplayMultiFinger) {
      if (!this.displayMultiFingerSuppressed) {
        this.displayMultiFingerSuppressed = true;
        this.emitDisplayTouchSnapshot(true, []);
      }
      return;
    }
    if (!cancel && this.displayMultiFingerSuppressed) {
      if (points.length === 0) {
        this.displayMultiFingerSuppressed = false;
      }
      return;
    }
    interface QueuedDisplayTouch {
      kind: number;
      slot: number;
      normX: number;
      normY: number;
      dx: number;
      dy: number;
    }
    const tuningKeycode: number = this.encodeDisplayTrackpadTuningKeycode();
    const nowMs: number = Date.now();
    if (!cancel && points.length === 2 && this.settings.supportsCanvasTouch()
      && this.settings.shortcutGateOpen(nowMs)) {
      this.displayCanvasTouchActive = true;
    } else if (!cancel && points.length >= 3) {
      this.displayCanvasTouchActive = false;
    }
    const attachCanvasTouch: boolean = this.settings.supportsCanvasTouch() && this.displayCanvasTouchActive;
    const queue: Array<QueuedDisplayTouch> = [];
    if (cancel) {
      this.displayTouchSlots.forEach((slot: number) => {
        const pos: CanvasDisplayOutputPoint | undefined = this.displayTouchPositions.get(slot);
        queue.push({
          kind: TP_KIND_CANCEL,
          slot: slot,
          normX: pos !== undefined ? pos.normX : 0.5,
          normY: pos !== undefined ? pos.normY : 0.5,
          dx: 0,
          dy: 0
        });
      });
      this.displayTouchSlots.clear();
      this.displayTouchPositions.clear();
      this.displayPrimarySlot = -1;
      this.displayCanvasTouchActive = false;
      for (let i: number = 0; i < queue.length; i++) {
        let flags: number = TP_FLAG_MULTI_TOUCH | (i === queue.length - 1 ? TP_FLAG_FRAME_COMMIT : 0);
        if (attachCanvasTouch) {
          flags |= TP_FLAG_CANVAS_TOUCH;
        }
        native.sendInput(queue[i].kind, queue[i].slot, flags, queue[i].normX, queue[i].normY, 0, 0, tuningKeycode);
      }
      return;
    }

    const presentIds: Set<number> = new Set<number>();
    for (let i: number = 0; i < points.length; i++) {
      presentIds.add(points[i].id);
    }
    const toRemoveIds: Array<number> = [];
    this.displayTouchSlots.forEach((slot: number, id: number) => {
      if (!presentIds.has(id)) {
        toRemoveIds.push(id);
        const prev: CanvasDisplayOutputPoint | undefined = this.displayTouchPositions.get(slot);
        queue.push({
          kind: TP_KIND_UP,
          slot: slot,
          normX: prev !== undefined ? prev.normX : 0.5,
          normY: prev !== undefined ? prev.normY : 0.5,
          dx: 0,
          dy: 0
        });
      }
    });
    for (let i: number = 0; i < toRemoveIds.length; i++) {
      const removedId: number = toRemoveIds[i];
      const removedSlot: number | undefined = this.displayTouchSlots.get(removedId);
      this.displayTouchSlots.delete(removedId);
      if (removedSlot !== undefined) {
        this.displayTouchPositions.delete(removedSlot);
        if (this.displayPrimarySlot === removedSlot) {
          this.displayPrimarySlot = -1;
        }
      }
    }
    if (this.displayPrimarySlot < 0) {
      let nextPrimary: number = -1;
      this.displayTouchPositions.forEach((_pt: CanvasDisplayOutputPoint, slot: number) => {
        if (nextPrimary < 0 || slot < nextPrimary) {
          nextPrimary = slot;
        }
      });
      this.displayPrimarySlot = nextPrimary;
    }

    for (let i: number = 0; i < points.length; i++) {
      const pt: CanvasDisplayOutputPoint = points[i];
      const slot: number = this.allocateDisplayTouchSlot(pt.id);
      if (slot < 0) {
        continue;
      }
      const prev: CanvasDisplayOutputPoint | undefined = this.displayTouchPositions.get(slot);
      if (prev === undefined) {
        this.displayTouchPositions.set(slot, pt);
        if (this.displayPrimarySlot < 0) {
          this.displayPrimarySlot = slot;
        }
        queue.push({
          kind: TP_KIND_DOWN,
          slot: slot,
          normX: pt.normX,
          normY: pt.normY,
          dx: 0,
          dy: 0
        });
      } else {
        const dx: number = pt.normX - prev.normX;
        const dy: number = pt.normY - prev.normY;
        this.displayTouchPositions.set(slot, pt);
        queue.push({
          kind: TP_KIND_MOVE,
          slot: slot,
          normX: pt.normX,
          normY: pt.normY,
          dx: dx,
          dy: dy
        });
      }
    }

    const activeCount: number = Math.min(10, this.displayTouchPositions.size);
    const countBits: number = (activeCount & 0x0F) << TP_FLAG_COUNT_SHIFT;
    for (let i: number = 0; i < queue.length; i++) {
      const q: QueuedDisplayTouch = queue[i];
      const isUp: boolean = q.kind === TP_KIND_UP || q.kind === TP_KIND_CANCEL;
      let flags: number = TP_FLAG_MULTI_TOUCH | countBits;
      if (!isUp && q.slot === this.displayPrimarySlot) {
        flags |= TP_FLAG_PRIMARY_BUTTON;
      }
      if (attachCanvasTouch) {
        flags |= TP_FLAG_CANVAS_TOUCH;
      }
      if (i === queue.length - 1) {
        flags |= TP_FLAG_FRAME_COMMIT;
      }
      native.sendInput(q.kind, q.slot, flags, q.normX, q.normY, q.dx, q.dy, tuningKeycode);
    }
    if (points.length === 0 || this.displayTouchPositions.size === 0) {
      this.displayCanvasTouchActive = false;
    }
  }
}
