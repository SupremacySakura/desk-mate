import {
  clampVibeAutoSendDelayMs,
  clampVibeTailHoldMs,
  VIBE_KEY_ENTER,
  VIBE_KEY_ESC,
  VibeHotkeyBinding
} from './VibeCodingModel';

export type VibePttState = 'idle' | 'holding' | 'locked' | 'tail_hold' | 'auto_sending';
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
    this.setState('holding', 'normal');

    if (this.activeOptions.usePhoneMic) {
      this.deps.setMicMuted(false);
    }

    const opts: VibePttSessionOptions = this.activeOptions;
    this.enqueueTimer(VIBE_START_KEY_DELAY_MS, () => {
      if (this.state !== 'holding' && this.state !== 'locked') {
        return;
      }
      this.emitDictationStart(opts.hotkey);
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

  public abortSafety(): void {
    const hadSession: boolean = this.activeOptions !== undefined;
    const useMic: boolean = this.activeOptions !== undefined && this.activeOptions.usePhoneMic;
    this.clearTimers();
    if (this.holdKeyDown && this.activeOptions !== undefined) {
      this.deps.sendKeyUp(
        this.activeOptions.hotkey.modMask,
        this.activeOptions.hotkey.primaryUsage
      );
      this.holdKeyDown = false;
    }
    this.deps.sendReleaseAll();
    if (useMic || !hadSession) {
      this.deps.setMicMuted(true);
    }
    this.startEmitted = false;
    this.activeOptions = undefined;
    if (this.state !== 'idle' || this.zone !== 'normal') {
      this.setState('idle', 'normal');
    }
  }

  private performCancel(): void {
    const opts: VibePttSessionOptions | undefined = this.activeOptions;
    this.clearTimers();
    if (opts !== undefined && opts.usePhoneMic) {
      this.deps.setMicMuted(true);
    }
    if (opts !== undefined && this.startEmitted) {
      this.emitDictationStop(opts.hotkey);
    } else if (this.holdKeyDown && opts !== undefined) {
      this.deps.sendKeyUp(opts.hotkey.modMask, opts.hotkey.primaryUsage);
      this.holdKeyDown = false;
    }
    if (opts !== undefined && opts.cancelSendsEsc) {
      this.deps.sendKeyDown(0, VIBE_KEY_ESC);
      this.deps.sendKeyUp(0, VIBE_KEY_ESC);
    }
    this.startEmitted = false;
    this.activeOptions = undefined;
    this.setState('idle', 'normal');
  }

  private beginTailHoldAndFinish(autoSend: boolean): void {
    const opts: VibePttSessionOptions | undefined = this.activeOptions;
    if (opts === undefined) {
      this.setState('idle', 'normal');
      return;
    }
    const targetZone: VibePttZone = autoSend ? 'send' : 'normal';
    this.setState('tail_hold', targetZone);
    this.enqueueTimer(opts.tailHoldMs, () => {
      if (this.state !== 'tail_hold') {
        return;
      }
      if (this.startEmitted) {
        this.emitDictationStop(opts.hotkey);
      }
      if (opts.usePhoneMic) {
        this.deps.setMicMuted(true);
      }
      this.startEmitted = false;
      if (autoSend) {
        this.setState('auto_sending', 'send');
        this.enqueueTimer(opts.autoSendDelayMs, () => {
          if (this.state !== 'auto_sending') {
            return;
          }
          this.deps.sendKeyDown(0, VIBE_KEY_ENTER);
          this.deps.sendKeyUp(0, VIBE_KEY_ENTER);
          this.activeOptions = undefined;
          this.setState('idle', 'normal');
        });
      } else {
        this.activeOptions = undefined;
        this.setState('idle', 'normal');
      }
    });
  }

  private emitDictationStart(hotkey: VibeHotkeyBinding): void {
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
    this.deps.sendKeyDown(hotkey.modMask, hotkey.primaryUsage);
    this.deps.sendKeyUp(hotkey.modMask, hotkey.primaryUsage);
    this.enqueueTimer(VIBE_DOUBLE_TAP_GAP_MS, () => {
      if (this.state === 'idle') {
        return;
      }
      this.deps.sendKeyDown(hotkey.modMask, hotkey.primaryUsage);
      this.deps.sendKeyUp(hotkey.modMask, hotkey.primaryUsage);
    });
  }

  private emitDictationStop(hotkey: VibeHotkeyBinding): void {
    if (hotkey.triggerMode === 'hold') {
      this.deps.sendKeyUp(hotkey.modMask, hotkey.primaryUsage);
      this.holdKeyDown = false;
      return;
    }
    if (hotkey.triggerMode === 'tap_toggle') {
      this.deps.sendKeyDown(hotkey.modMask, hotkey.primaryUsage);
      this.deps.sendKeyUp(hotkey.modMask, hotkey.primaryUsage);
      return;
    }
    // double_tap_toggle
    this.deps.sendKeyDown(hotkey.modMask, hotkey.primaryUsage);
    this.deps.sendKeyUp(hotkey.modMask, hotkey.primaryUsage);
    this.enqueueTimer(VIBE_DOUBLE_TAP_GAP_MS, () => {
      this.deps.sendKeyDown(hotkey.modMask, hotkey.primaryUsage);
      this.deps.sendKeyUp(hotkey.modMask, hotkey.primaryUsage);
    });
  }

  private enqueueTimer(delayMs: number, fn: () => void): void {
    const id: number = this.deps.schedule(delayMs, () => {
      const idx: number = this.pendingTimers.indexOf(id);
      if (idx >= 0) {
        this.pendingTimers.splice(idx, 1);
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
