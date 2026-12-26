import {
  clampVibeAutoSendDelayMs,
  clampVibeTailHoldMs,
  VIBE_KEY_ENTER,
  VIBE_KEY_ESC,
  VibeHotkeyBinding
} from './VibeCodingModel';

export type VibePttState = 'idle' | 'holding' | 'locked' | 'tail_hold' | 'stopping' | 'auto_sending';
export type VibePttZone = 'normal' | 'cancel' | 'lock' | 'send';

export const VIBE_HOLD_ZONE_THRESHOLD_VP: number = 56;
export const VIBE_START_KEY_DELAY_MS: number = 40;
export const VIBE_DOUBLE_TAP_GAP_MS: number = 90;

export interface VibePttSessionOptions {
  hotkey: VibeHotkeyBinding;
  usePhoneMic: boolean;
  tailHoldMs: number;
  autoSendDelayMs: number;
  cancelSendsEsc: boolean;
}

export interface VibePttDragUpdate {
  zone: VibePttZone;
  changed: boolean;
}

export interface VibePttDeps {
  sendKeyDown: (modMask: number, usage: number) => void;
  sendKeyUp: (modMask: number, usage: number) => void;
  sendReleaseAll: () => void;
  setMicMuted: (muted: boolean) => void;
  schedule: (delayMs: number, fn: () => void) => number;
  cancelTimer: (timerId: number) => void;
  onStateChange?: (state: VibePttState, zone: VibePttZone) => void;
}

export function resolveHoldZone(dxVp: number, dyVp: number, _isPortrait: boolean): VibePttZone {
  const dx: number = Number.isFinite(dxVp) ? dxVp : 0;
  const dy: number = Number.isFinite(dyVp) ? dyVp : 0;
  const absX: number = Math.abs(dx);
  const absY: number = Math.abs(dy);
  if (dy <= -VIBE_HOLD_ZONE_THRESHOLD_VP && absY >= absX) {
    return 'lock';
  }
  if (dx <= -VIBE_HOLD_ZONE_THRESHOLD_VP) {
    return 'cancel';
  }
  if (dx >= VIBE_HOLD_ZONE_THRESHOLD_VP) {
    return 'send';
  }
  return 'normal';
}

export class VibePttController {
  private readonly deps: VibePttDeps;
  private state: VibePttState = 'idle';
  private zone: VibePttZone = 'normal';
  private activeOptions: VibePttSessionOptions | undefined = undefined;
  private startEmitted: boolean = false;
  private holdKeyDown: boolean = false;
  private micUnmuted: boolean = false;
  private startDoubleTapPending: boolean = false;
  private stopDoubleTapPending: boolean = false;
  private pendingAutoSend: boolean = false;
  private pendingTailHoldAfterStart: boolean = false;
  private pendingCancelAfterStart: boolean = false;
  private sessionGen: number = 0;
  private pendingTimers: Array<number> = [];

  constructor(deps: VibePttDeps) {
    this.deps = deps;
  }

  public getState(): VibePttState {
    return this.state;
  }

  public getZone(): VibePttZone {
    return this.zone;
  }

  public isActive(): boolean {
    return this.state !== 'idle';
  }

  public pressDown(options: VibePttSessionOptions): boolean {
    if (this.state !== 'idle') {
      return false;
    }
    this.sessionGen += 1;
    this.clearTimers();
    this.activeOptions = {
      hotkey: {
        modMask: options.hotkey.modMask,
        primaryUsage: options.hotkey.primaryUsage,
        triggerMode: options.hotkey.triggerMode,
        label: options.hotkey.label
      },
      usePhoneMic: options.usePhoneMic,
      tailHoldMs: clampVibeTailHoldMs(options.tailHoldMs),
      autoSendDelayMs: clampVibeAutoSendDelayMs(options.autoSendDelayMs),
      cancelSendsEsc: options.cancelSendsEsc
    };
    this.startEmitted = false;
    this.holdKeyDown = false;
    this.micUnmuted = false;
    this.startDoubleTapPending = false;
    this.stopDoubleTapPending = false;
    this.pendingAutoSend = false;
    this.pendingTailHoldAfterStart = false;
    this.pendingCancelAfterStart = false;
    this.setState('holding', 'normal');

    if (this.activeOptions.usePhoneMic) {
      this.micUnmuted = true;
      this.deps.setMicMuted(false);
    }

    const opts: VibePttSessionOptions = this.activeOptions;
    this.enqueueTimer(VIBE_START_KEY_DELAY_MS, () => {
      if (this.state !== 'holding' && this.state !== 'locked') {
        return;
      }
      this.emitDictationStart(opts);
    });
    return true;
  }

  public updateDrag(dxVp: number, dyVp: number, isPortrait: boolean): VibePttDragUpdate {
    if (this.state !== 'holding') {
      return { zone: this.zone, changed: false };
    }
    const nextZone: VibePttZone = resolveHoldZone(dxVp, dyVp, isPortrait);
    const changed: boolean = nextZone !== this.zone;
    if (changed) {
      this.setState('holding', nextZone);
    }
    return { zone: nextZone, changed: changed };
  }

  public release(): void {
    if (this.state !== 'holding' || this.activeOptions === undefined) {
      return;
    }
    const currentZone: VibePttZone = this.zone;
    if (currentZone === 'lock') {
      this.setState('locked', 'lock');
      return;
    }
    if (currentZone === 'cancel') {
      this.performCancel();
      return;
    }
    this.beginTailHoldAndFinish(currentZone === 'send');
  }

  public finishLocked(autoSend: boolean): void {
    if (this.state !== 'locked' || this.activeOptions === undefined) {
      return;
    }
    this.beginTailHoldAndFinish(autoSend);
  }

  public cancelLocked(): void {
    if (this.state !== 'locked' || this.activeOptions === undefined) {
      return;
    }
    this.performCancel();
  }

  public abortSafety(emitToggleStop: boolean = true): void {
    const opts: VibePttSessionOptions | undefined = this.activeOptions;
    const hadSession: boolean = opts !== undefined;
    const wasMicUnmuted: boolean = this.micUnmuted;
    const wasStartEmitted: boolean = this.startEmitted;
    const wasStartDoubleTapPending: boolean = this.startDoubleTapPending;
    const wasStopDoubleTapPending: boolean = this.stopDoubleTapPending;

    this.sessionGen += 1;
    this.clearTimers();
    this.pendingAutoSend = false;
    this.pendingTailHoldAfterStart = false;
    this.pendingCancelAfterStart = false;
    this.startDoubleTapPending = false;
    this.stopDoubleTapPending = false;

    if (this.holdKeyDown && opts !== undefined) {
      this.deps.sendKeyUp(opts.hotkey.modMask, opts.hotkey.primaryUsage);
      this.holdKeyDown = false;
    }
    this.deps.sendReleaseAll();
    if (wasMicUnmuted || !hadSession) {
      this.micUnmuted = false;
      this.deps.setMicMuted(true);
    }

    if (emitToggleStop && opts !== undefined) {
      if (wasStopDoubleTapPending && opts.hotkey.triggerMode === 'double_tap_toggle') {
        this.startEmitted = false;
        this.stopDoubleTapPending = true;
        this.setState('stopping', 'normal');
        this.enqueueTimer(VIBE_DOUBLE_TAP_GAP_MS, () => {
          this.stopDoubleTapPending = false;
          this.deps.sendKeyDown(opts.hotkey.modMask, opts.hotkey.primaryUsage);
          this.deps.sendKeyUp(opts.hotkey.modMask, opts.hotkey.primaryUsage);
          this.finishToIdle();
        });
        return;
      }
      if (wasStartEmitted && !wasStartDoubleTapPending) {
        if (opts.hotkey.triggerMode === 'tap_toggle') {
          this.startEmitted = false;
          this.deps.sendKeyDown(opts.hotkey.modMask, opts.hotkey.primaryUsage);
          this.deps.sendKeyUp(opts.hotkey.modMask, opts.hotkey.primaryUsage);
          this.finishToIdle();
          return;
        }
        if (opts.hotkey.triggerMode === 'double_tap_toggle') {
          this.startEmitted = false;
          this.emitDictationStop(opts.hotkey, () => {
            this.finishToIdle();
          });
          return;
        }
      }
    }

    this.finishToIdle();
  }

  private performCancel(): void {
    const opts: VibePttSessionOptions | undefined = this.activeOptions;
    if (opts === undefined) {
      this.finishToIdle();
      return;
    }
    if (this.startDoubleTapPending) {
      if (this.micUnmuted) {
        this.micUnmuted = false;
        this.deps.setMicMuted(true);
      }
      this.pendingCancelAfterStart = true;
      this.pendingTailHoldAfterStart = false;
      this.pendingAutoSend = false;
      this.setState('stopping', 'cancel');
      return;
    }
    this.sessionGen += 1;
    this.clearTimers();
    if (this.micUnmuted) {
      this.micUnmuted = false;
      this.deps.setMicMuted(true);
    }
    if (this.startEmitted) {
      this.startEmitted = false;
      this.emitDictationStop(opts.hotkey, () => {
        this.emitCancelEscIfNeeded(opts);
        this.finishToIdle();
      });
      return;
    }
    if (this.holdKeyDown) {
      this.deps.sendKeyUp(opts.hotkey.modMask, opts.hotkey.primaryUsage);
      this.holdKeyDown = false;
    }
    this.emitCancelEscIfNeeded(opts);
    this.finishToIdle();
  }

  private beginTailHoldAndFinish(autoSend: boolean): void {
    const opts: VibePttSessionOptions | undefined = this.activeOptions;
    if (opts === undefined) {
      this.finishToIdle();
      return;
    }
    // Pre-key start timer has not fired yet: cancel cleanly without emitting stop or Enter.
    if (!this.startEmitted) {
      this.sessionGen += 1;
      this.clearTimers();
      if (this.micUnmuted) {
        this.micUnmuted = false;
        this.deps.setMicMuted(true);
      }
      this.finishToIdle();
      return;
    }
    const targetZone: VibePttZone = autoSend ? 'send' : 'normal';
    if (this.startDoubleTapPending) {
      this.pendingTailHoldAfterStart = true;
      this.pendingCancelAfterStart = false;
      this.pendingAutoSend = autoSend;
      this.setState('tail_hold', targetZone);
      return;
    }
    this.setState('tail_hold', targetZone);
    this.scheduleTailHoldStop(opts, autoSend);
  }

  private scheduleTailHoldStop(opts: VibePttSessionOptions, autoSend: boolean): void {
    this.enqueueTimer(opts.tailHoldMs, () => {
      if (this.state !== 'tail_hold') {
        return;
      }
      this.pendingTailHoldAfterStart = false;
      const shouldStop: boolean = this.startEmitted;
      this.startEmitted = false;
      const afterStop = (): void => {
        if (this.micUnmuted) {
          this.micUnmuted = false;
          this.deps.setMicMuted(true);
        }
        if (autoSend) {
          this.setState('auto_sending', 'send');
          this.enqueueTimer(opts.autoSendDelayMs, () => {
            if (this.state !== 'auto_sending') {
              return;
            }
            this.deps.sendKeyDown(0, VIBE_KEY_ENTER);
            this.deps.sendKeyUp(0, VIBE_KEY_ENTER);
            this.finishToIdle();
          });
        } else {
          this.finishToIdle();
        }
      };
      if (shouldStop) {
        this.emitDictationStop(opts.hotkey, afterStop);
      } else {
        afterStop();
      }
    });
  }

  private emitDictationStart(opts: VibePttSessionOptions): void {
    const hotkey: VibeHotkeyBinding = opts.hotkey;
    this.startEmitted = true;
    if (hotkey.triggerMode === 'hold') {
      this.holdKeyDown = true;
      this.deps.sendKeyDown(hotkey.modMask, hotkey.primaryUsage);
      return;
    }
    if (hotkey.triggerMode === 'tap_toggle') {
      this.deps.sendKeyDown(hotkey.modMask, hotkey.primaryUsage);
      this.deps.sendKeyUp(hotkey.modMask, hotkey.primaryUsage);
      return;
    }
    // double_tap_toggle
    this.startDoubleTapPending = true;
    this.deps.sendKeyDown(hotkey.modMask, hotkey.primaryUsage);
    this.deps.sendKeyUp(hotkey.modMask, hotkey.primaryUsage);
    this.enqueueTimer(VIBE_DOUBLE_TAP_GAP_MS, () => {
      this.startDoubleTapPending = false;
      if (this.state === 'idle') {
        return;
      }
      this.deps.sendKeyDown(hotkey.modMask, hotkey.primaryUsage);
      this.deps.sendKeyUp(hotkey.modMask, hotkey.primaryUsage);
      if (this.pendingCancelAfterStart) {
        this.pendingCancelAfterStart = false;
        this.startEmitted = false;
        this.emitDictationStop(hotkey, () => {
          this.emitCancelEscIfNeeded(opts);
          this.finishToIdle();
        });
        return;
      }
      if (this.pendingTailHoldAfterStart) {
        const autoSend: boolean = this.pendingAutoSend;
        this.pendingAutoSend = false;
        this.scheduleTailHoldStop(opts, autoSend);
      }
    });
  }

  private emitDictationStop(hotkey: VibeHotkeyBinding, onComplete: () => void): void {
    if (hotkey.triggerMode === 'hold') {
      if (this.holdKeyDown) {
        this.deps.sendKeyUp(hotkey.modMask, hotkey.primaryUsage);
        this.holdKeyDown = false;
      }
      onComplete();
      return;
    }
    if (hotkey.triggerMode === 'tap_toggle') {
      this.deps.sendKeyDown(hotkey.modMask, hotkey.primaryUsage);
      this.deps.sendKeyUp(hotkey.modMask, hotkey.primaryUsage);
      onComplete();
      return;
    }
    // double_tap_toggle: stay in 'stopping' until the 2nd stop tap completes
    this.stopDoubleTapPending = true;
    this.setState('stopping', this.zone);
    this.deps.sendKeyDown(hotkey.modMask, hotkey.primaryUsage);
    this.deps.sendKeyUp(hotkey.modMask, hotkey.primaryUsage);
    this.enqueueTimer(VIBE_DOUBLE_TAP_GAP_MS, () => {
      this.stopDoubleTapPending = false;
      this.deps.sendKeyDown(hotkey.modMask, hotkey.primaryUsage);
      this.deps.sendKeyUp(hotkey.modMask, hotkey.primaryUsage);
      onComplete();
    });
  }

  private emitCancelEscIfNeeded(opts: VibePttSessionOptions): void {
    if (opts.cancelSendsEsc) {
      this.deps.sendKeyDown(0, VIBE_KEY_ESC);
      this.deps.sendKeyUp(0, VIBE_KEY_ESC);
    }
  }

  private finishToIdle(): void {
    this.startEmitted = false;
    this.holdKeyDown = false;
    this.micUnmuted = false;
    this.startDoubleTapPending = false;
    this.stopDoubleTapPending = false;
    this.pendingAutoSend = false;
    this.pendingTailHoldAfterStart = false;
    this.pendingCancelAfterStart = false;
    this.activeOptions = undefined;
    if (this.state !== 'idle' || this.zone !== 'normal') {
      this.setState('idle', 'normal');
    }
  }

  private enqueueTimer(delayMs: number, fn: () => void): void {
    const gen: number = this.sessionGen;
    const id: number = this.deps.schedule(delayMs, () => {
      const idx: number = this.pendingTimers.indexOf(id);
      if (idx >= 0) {
        this.pendingTimers.splice(idx, 1);
      }
      if (gen !== this.sessionGen) {
        return;
      }
      fn();
    });
    this.pendingTimers.push(id);
  }

  private clearTimers(): void {
    const copy: Array<number> = this.pendingTimers.slice();
    this.pendingTimers = [];
    for (let i: number = 0; i < copy.length; i++) {
      this.deps.cancelTimer(copy[i]);
    }
  }

  private setState(state: VibePttState, zone: VibePttZone): void {
    this.state = state;
    this.zone = zone;
    if (this.deps.onStateChange !== undefined) {
      this.deps.onStateChange(state, zone);
    }
  }
}
