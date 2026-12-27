import native from 'libdeskmate_device.so';
import {
  HID_FLAG_KEY_DOWN,
  HID_FLAG_RELEASE_ALL,
  KEY_KIND,
  TP_FLAG_COUNT_SHIFT,
  TP_FLAG_FRAME_COMMIT,
  TP_FLAG_MULTI_TOUCH,
  TP_FLAG_SURFACE,
  TP_KIND_CANCEL,
  TP_KIND_DOWN,
  TP_KIND_MOVE,
  TP_KIND_UP
} from '../deskmate/KeyboardLayout';
import { KeyboardPalmClock, triggerSoftKeyHaptic } from '../deskmate/KeyboardFeedback';
import {
  DEFAULT_TRACKPAD_SCROLL_SPEED,
  DEFAULT_TRACKPAD_SPEED
} from '../deskmate/UiModels';
import {
  REDUCE_MOTION_STORAGE_KEY,
  responsiveSpringAnimateParam,
  rubberbandOffset
} from '../deskmate/Motion';
import {
  ACCENT_PRESET_STORAGE_KEY,
  APPEARANCE_MODE_STORAGE_KEY,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  hexWithAlpha,
  OinkPalette,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY,
  USER_REDUCE_MOTION_STORAGE_KEY
} from '../deskmate/ThemeTokens';
import {
  findVibeProfileById,
  formatVibeActionHint,
  resolveActionEffectiveModMask,
  resolveEffectiveHotkey,
  resolveVibeProfileForApp,
  VIBE_KEY_C,
  VIBE_KEY_DOWN,
  VIBE_KEY_ENTER,
  VIBE_KEY_ESC,
  VIBE_KEY_UP,
  VIBE_MOD_ALT,
  VIBE_MOD_CTRL,
  VIBE_MOD_META,
  VIBE_MOD_SHIFT,
  VibeActionItem,
  VibeAgentProfile,
  VibeCodingConfig,
  VibeHotkeyBinding,
  VibeOsLayout
} from '../deskmate/VibeCodingModel';
import {
  VibePttController,
  VibePttState,
  VibePttZone
} from '../deskmate/VibePttController';
import { StudioGlyph } from './StudioGlyph';
import { TrackpadPanel } from './TrackpadPanel';

const HID_USAGE_LCTRL: number = 0xE0;
const HID_USAGE_LSHIFT: number = 0xE1;
const HID_USAGE_LALT: number = 0xE2;
const HID_USAGE_LMETA: number = 0xE3;

const WAVE_BAR_COUNT: number = 24;
const PROFILE_DEBOUNCE_MS: number = 350;
const SCROLL_RAIL_STEP_SCALE: number = 1.0 / 260.0;
const SCROLL_RAIL_ENGAGE_THRESHOLD_VP: number = 6;

function modifierUsagesFromMask(mask: number): Array<number> {
  const out: Array<number> = [];
  if ((mask & VIBE_MOD_CTRL) !== 0) {
    out.push(HID_USAGE_LCTRL);
  }
  if ((mask & VIBE_MOD_ALT) !== 0) {
    out.push(HID_USAGE_LALT);
  }
  if ((mask & VIBE_MOD_SHIFT) !== 0) {
    out.push(HID_USAGE_LSHIFT);
  }
  if ((mask & VIBE_MOD_META) !== 0) {
    out.push(HID_USAGE_LMETA);
  }
  return out;
}

@Component
export struct VibeCodingPanel {
  @Prop isPhone: boolean = false;
  @Prop osLayout: VibeOsLayout = 'macos';
  @Prop keyboardHaptics: boolean = true;
  @Prop trackpadSpeed: number = DEFAULT_TRACKPAD_SPEED;
  @Prop trackpadScrollSpeed: number = DEFAULT_TRACKPAD_SCROLL_SPEED;
  @Prop threeFingerGestureEnabled: boolean = true;
  @Prop fourFingerMissionControlEnabled: boolean = true;
  palmClock: KeyboardPalmClock = new KeyboardPalmClock();
  @Prop @Watch('onForegroundAppChanged') foregroundAppId: string = '';
  @Prop @Watch('onForegroundAppChanged') foregroundAppName: string = '';
  @Prop micDriverUnavailable: boolean = false;
  @Prop micHostAck: boolean = false;
  @Prop micActive: boolean = false;
  @Prop @Watch('onConfigChanged') config: VibeCodingConfig = {
    version: 1,
    phoneMicEnabled: true,
    dictationPresetId: 'doubao',
    customHotkey: { modMask: 0, primaryUsage: 0x6D, triggerMode: 'hold', label: 'F18 长按' },
    tailHoldMs: 200,
    autoSendDelayMs: 350,
    cancelSendsEsc: true,
    autoSwitchProfile: true,
    activeProfileId: 'cli_agent',
    profiles: []
  };
  @Prop @Watch('onExternalSafetyAbort') abortToken: number = 0;
  @Prop @Watch('onConnectedChanged') connected: boolean = true;

  @StorageProp(REDUCE_MOTION_STORAGE_KEY) private reduceMotion: boolean = false;
  @StorageProp(USER_REDUCE_MOTION_STORAGE_KEY) private userReduceMotion: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  onOpenEditor: (profileId: string) => void = () => {};
  onSelectProfileId: (profileId: string) => void = () => {};

  @State private pttState: VibePttState = 'idle';
  @State private pttZone: VibePttZone = 'normal';
  @State private dragDxVp: number = 0;
  @State private dragDyVp: number = 0;
  @State private resolvedProfileId: string = 'cli_agent';
  @State private profileLockedManual: boolean = false;
  @State private statusToastText: string = '';
  @State private phoneActionsExpanded: boolean = false;
  @State private trackpadCancelToken: number = 0;

  private pttController: VibePttController | undefined = undefined;
  private activePttTouchId: number = -1;
  private pttStartX: number = 0;
  private pttStartY: number = 0;

  private waveCanvasSettings: RenderingContextSettings = new RenderingContextSettings(true);
  private waveCtx: CanvasRenderingContext2D = new CanvasRenderingContext2D(this.waveCanvasSettings);
  private waveTimerId: number = -1;
  private waveBars: Array<number> = [];
  private wavePhase: number = 0;
  private waveWidth: number = 120;
  private waveHeight: number = 22;

  private profileDebounceTimer: number = -1;
  private toastTimer: number = -1;
  private nextTimerId: number = 1;
  private timerMap: Map<number, number> = new Map<number, number>();
  private actionSessionGen: number = 0;
  private actionTimerHandles: Array<number> = [];
  private lastAutoSwitchEnabled: boolean = true;

  // Synthetic 2-finger scroll rail state (routes cleanly through TrackpadEngine on macOS & Win)
  private scrollTouchId: number = -1;
  private scrollStartY: number = 0;
  private scrollLastY: number = 0;
  private scrollAnchorY: number = 0.5;
  private scrollEngaged: boolean = false;
  @State private scrollActive: boolean = false;

  aboutToAppear(): void {
    this.waveBars = [];
    for (let i: number = 0; i < WAVE_BAR_COUNT; i++) {
      this.waveBars.push(0.08);
    }
    this.resolvedProfileId = this.config.activeProfileId;
    this.lastAutoSwitchEnabled = this.config.autoSwitchProfile;
    this.pttController = new VibePttController({
      sendKeyDown: (modMask: number, usage: number) => this.emitKeyDown(modMask, usage),
      sendKeyUp: (modMask: number, usage: number) => this.emitKeyUp(modMask, usage),
      sendReleaseAll: () => {
        native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);
      },
      setMicMuted: (muted: boolean) => {
        try {
          native.setMicMuted(muted);
        } catch (_err) {
          // Older native binary guard.
        }
      },
      schedule: (delayMs: number, fn: () => void): number => this.scheduleTimer(delayMs, fn),
      cancelTimer: (timerId: number) => this.cancelScheduledTimer(timerId),
      onStateChange: (state: VibePttState, zone: VibePttZone) => {
        const enteringHolding: boolean = state === 'holding' && this.pttState !== 'holding';
        this.pttState = state;
        this.pttZone = zone;
        if (enteringHolding) {
          this.trackpadCancelToken += 1;
          this.endScrollRail(true);
        }
      }
    });
    this.startWaveformLoop();
  }

  aboutToDisappear(): void {
    this.phoneActionsExpanded = false;
    this.stopWaveformLoop();
    this.clearAuxTimers();
    this.abortAllPending(false);
    this.clearAllControllerTimers();
  }

  private scheduleActionTimer(delayMs: number, fn: () => void): void {
    const gen: number = this.actionSessionGen;
    const handle: number = setTimeout(() => {
      const idx: number = this.actionTimerHandles.indexOf(handle);
      if (idx >= 0) {
        this.actionTimerHandles.splice(idx, 1);
      }
      if (gen !== this.actionSessionGen) {
        return;
      }
      fn();
    }, Math.max(0, delayMs));
    this.actionTimerHandles.push(handle);
  }

  private cancelAllActionTimers(): void {
    this.actionSessionGen += 1;
    const copy: Array<number> = this.actionTimerHandles.slice();
    this.actionTimerHandles = [];
    for (let i: number = 0; i < copy.length; i++) {
      clearTimeout(copy[i]);
    }
  }

  private abortAllPending(emitToggleStop: boolean): void {
    this.cancelAllActionTimers();
    this.endScrollRail(true);
    this.trackpadCancelToken += 1;
    this.activePttTouchId = -1;
    this.dragDxVp = 0;
    this.dragDyVp = 0;
    if (this.pttController !== undefined) {
      this.pttController.abortSafety(emitToggleStop);
    }
  }

  private scheduleTimer(delayMs: number, fn: () => void): number {
    const id: number = this.nextTimerId;
    this.nextTimerId += 1;
    const handle: number = setTimeout(() => {
      this.timerMap.delete(id);
      fn();
    }, Math.max(0, delayMs));
    this.timerMap.set(id, handle);
    return id;
  }

  private cancelScheduledTimer(timerId: number): void {
    const handle: number | undefined = this.timerMap.get(timerId);
    if (handle !== undefined) {
      clearTimeout(handle);
      this.timerMap.delete(timerId);
    }
  }

  private clearAllControllerTimers(): void {
    this.timerMap.forEach((handle: number) => {
      clearTimeout(handle);
    });
    this.timerMap.clear();
  }

  private clearAuxTimers(): void {
    if (this.profileDebounceTimer >= 0) {
      clearTimeout(this.profileDebounceTimer);
      this.profileDebounceTimer = -1;
    }
    if (this.toastTimer >= 0) {
      clearTimeout(this.toastTimer);
      this.toastTimer = -1;
    }
  }

  private onExternalSafetyAbort(): void {
    this.abortAllPending(this.connected);
  }

  private onConnectedChanged(): void {
    if (!this.connected) {
      this.phoneActionsExpanded = false;
      this.abortAllPending(false);
    }
  }

  private onConfigChanged(): void {
    const nextAuto: boolean = this.config.autoSwitchProfile;
    const reEnabledAuto: boolean = !this.lastAutoSwitchEnabled && nextAuto;
    this.lastAutoSwitchEnabled = nextAuto;
    if (reEnabledAuto) {
      this.profileLockedManual = false;
      this.applyImmediateForegroundProfileMatch();
    }
  }

  private applyImmediateForegroundProfileMatch(): void {
    if (this.profileDebounceTimer >= 0) {
      clearTimeout(this.profileDebounceTimer);
      this.profileDebounceTimer = -1;
    }
    if (this.foregroundAppId.length === 0 && this.foregroundAppName.length === 0) {
      return;
    }
    const matched: VibeAgentProfile = resolveVibeProfileForApp(
      this.config,
      this.foregroundAppId,
      this.foregroundAppName
    );
    if (matched.id !== this.resolvedProfileId) {
      this.resolvedProfileId = matched.id;
    }
  }

  private unlockAutoProfile(): void {
    triggerSoftKeyHaptic(this.keyboardHaptics);
    this.profileLockedManual = false;
    this.applyImmediateForegroundProfileMatch();
    this.showBriefHint('已恢复自动切换');
  }

  private onForegroundAppChanged(): void {
    if (!this.config.autoSwitchProfile || this.profileLockedManual) {
      return;
    }
    if (this.profileDebounceTimer >= 0) {
      clearTimeout(this.profileDebounceTimer);
    }
    this.profileDebounceTimer = setTimeout(() => {
      this.profileDebounceTimer = -1;
      const matched: VibeAgentProfile = resolveVibeProfileForApp(
        this.config,
        this.foregroundAppId,
        this.foregroundAppName
      );
      if (matched.id !== this.resolvedProfileId) {
        this.resolvedProfileId = matched.id;
      }
    }, PROFILE_DEBOUNCE_MS);
  }

  private theme(): OinkPalette {
    return resolveOinkPalette(
      this.appearanceMode,
      this.systemDark,
      this.accentPreset,
      this.customAccentHex
    );
  }

  private effectiveReduceMotion(): boolean {
    return this.reduceMotion || this.userReduceMotion;
  }

  private currentProfile(): VibeAgentProfile {
    const idToUse: string = this.profileLockedManual || !this.config.autoSwitchProfile
      ? this.config.activeProfileId
      : this.resolvedProfileId;
    return findVibeProfileById(this.config, idToUse);
  }

  private effectiveHotkey(): VibeHotkeyBinding {
    return resolveEffectiveHotkey(this.config, this.osLayout);
  }

  private canUsePhoneMic(): boolean {
    return this.config.phoneMicEnabled && !this.micDriverUnavailable && this.micActive;
  }

  private showBriefHint(text: string): void {
    this.statusToastText = text;
    if (this.toastTimer >= 0) {
      clearTimeout(this.toastTimer);
    }
    this.toastTimer = setTimeout(() => {
      this.toastTimer = -1;
      this.statusToastText = '';
    }, 1500);
  }

  private emitKeyDown(modMask: number, usage: number): void {
    const modUsages: Array<number> = modifierUsagesFromMask(modMask);
    let runningMask: number = 0;
    for (let i: number = 0; i < modUsages.length; i++) {
      runningMask |= (modUsages[i] === HID_USAGE_LCTRL ? VIBE_MOD_CTRL
        : (modUsages[i] === HID_USAGE_LALT ? VIBE_MOD_ALT
          : (modUsages[i] === HID_USAGE_LSHIFT ? VIBE_MOD_SHIFT : VIBE_MOD_META)));
      native.sendInput(KEY_KIND, 0, runningMask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, modUsages[i]);
    }
    native.sendInput(KEY_KIND, 0, modMask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, usage);
  }

  private emitKeyUp(modMask: number, usage: number): void {
    native.sendInput(KEY_KIND, 0, modMask, 0, 0, 0, 0, usage);
    const modUsages: Array<number> = modifierUsagesFromMask(modMask);
    let remaining: number = modMask;
    for (let i: number = modUsages.length - 1; i >= 0; i--) {
      const bit: number = modUsages[i] === HID_USAGE_LCTRL ? VIBE_MOD_CTRL
        : (modUsages[i] === HID_USAGE_LALT ? VIBE_MOD_ALT
          : (modUsages[i] === HID_USAGE_LSHIFT ? VIBE_MOD_SHIFT : VIBE_MOD_META));
      remaining &= ~bit;
      native.sendInput(KEY_KIND, 0, remaining, 0, 0, 0, 0, modUsages[i]);
    }
  }

  private sendKeyTap(modMask: number, usage: number, repeatCount: number = 1): void {
    const times: number = Math.min(3, Math.max(1, repeatCount));
    for (let i: number = 0; i < times; i++) {
      const delay: number = i * 90;
      if (delay === 0) {
        this.emitKeyDown(modMask, usage);
        this.emitKeyUp(modMask, usage);
      } else {
        this.scheduleActionTimer(delay, () => {
          this.emitKeyDown(modMask, usage);
          this.emitKeyUp(modMask, usage);
        });
      }
    }
  }

  private executeAction(action: VibeActionItem): void {
    this.palmClock.recordKeyDown();
    triggerSoftKeyHaptic(this.keyboardHaptics);
    if (action.kind === 'prompt_macro') {
      const text: string = action.promptText;
      if (text.length === 0) {
        return;
      }
      const rc: number = native.sendTextInput(text);
      if (rc !== 0) {
        this.showBriefHint('当前电脑暂不支持文本直发');
        return;
      }
      if (action.autoEnter) {
        this.scheduleActionTimer(100, () => {
          this.sendKeyTap(0, VIBE_KEY_ENTER, 1);
        });
      }
      return;
    }
    const effectiveMask: number = resolveActionEffectiveModMask(action, this.osLayout);
    this.sendKeyTap(effectiveMask, action.primaryUsage, action.repeatCount);
  }

  private cycleProfile(): void {
    const profiles: Array<VibeAgentProfile> = this.config.profiles;
    if (profiles.length <= 1) {
      return;
    }
    triggerSoftKeyHaptic(this.keyboardHaptics);
    const curId: string = this.currentProfile().id;
    const curIdx: number = profiles.findIndex((p: VibeAgentProfile) => p.id === curId);
    const nextIdx: number = (curIdx + 1) % profiles.length;
    const nextId: string = profiles[nextIdx].id;
    this.profileLockedManual = true;
    this.resolvedProfileId = nextId;
    this.onSelectProfileId(nextId);
  }

  private micStatusText(): string {
    if (this.pttState === 'locked') {
      return '锁定收音中';
    }
    if (this.pttState === 'holding') {
      return this.canUsePhoneMic() ? '收音中' : '热键按住中';
    }
    if (this.pttState === 'tail_hold' || this.pttState === 'stopping' || this.pttState === 'auto_sending') {
      return '正在收尾';
    }
    if (!this.config.phoneMicEnabled) {
      return '纯遥控模式';
    }
    if (this.micDriverUnavailable) {
      return '纯遥控(无驱动)';
    }
    if (this.micActive) {
      return '手机麦就绪';
    }
    return '麦待连接';
  }

  private micStatusColor(): string {
    if (this.pttState === 'holding' || this.pttState === 'locked') {
      return this.pttZone === 'cancel' ? this.theme().danger : this.theme().primary;
    }
    if (!this.config.phoneMicEnabled || this.micDriverUnavailable) {
      return this.theme().unpaired;
    }
    if (this.micActive) {
      return this.theme().online;
    }
    return this.theme().text3;
  }

  private startWaveformLoop(): void {
    if (this.waveTimerId >= 0) {
      return;
    }
    this.waveTimerId = setInterval(() => {
      this.tickWaveform();
    }, 33);
  }

  private stopWaveformLoop(): void {
    if (this.waveTimerId >= 0) {
      clearInterval(this.waveTimerId);
      this.waveTimerId = -1;
    }
  }

  private tickWaveform(): void {
    const active: boolean = (this.pttState === 'holding' || this.pttState === 'locked' || this.pttState === 'tail_hold') &&
      this.canUsePhoneMic();
    let rms: number = 0;
    if (active) {
      try {
        const raw: number = native.micRmsLevel();
        rms = Number.isFinite(raw) ? Math.min(1, Math.max(0, raw)) : 0;
      } catch (_err) {
        rms = 0;
      }
      if (!this.effectiveReduceMotion()) {
        this.wavePhase += 0.42;
      }
    }
    const reduced: boolean = this.effectiveReduceMotion();
    for (let i: number = 0; i < this.waveBars.length; i++) {
      let target: number = 0.08;
      if (active) {
        const normPos: number = (i / Math.max(1, this.waveBars.length - 1)) * 2 - 1;
        const envelope: number = Math.max(0.25, 1.0 - normPos * normPos * 0.85);
        const ripple: number = reduced ? 1.0 : (0.72 + 0.28 * Math.sin(this.wavePhase + i * 0.65));
        target = Math.max(0.14, Math.min(1.0, (0.14 + rms * 0.92) * envelope * ripple));
      }
      const prev: number = this.waveBars[i];
      const coeff: number = target > prev ? 0.52 : 0.24;
      this.waveBars[i] = reduced ? target : (prev + (target - prev) * coeff);
    }
    this.drawWaveform(active);
  }

  private drawWaveform(active: boolean): void {
    const w: number = this.waveWidth;
    const h: number = this.waveHeight;
    if (w <= 0 || h <= 0) {
      return;
    }
    const ctx: CanvasRenderingContext2D = this.waveCtx;
    ctx.clearRect(0, 0, w, h);
    const count: number = this.waveBars.length;
    const gap: number = 2.2;
    const barW: number = Math.max(1.8, (w - gap * (count - 1)) / count);
    const midY: number = h * 0.5;
    const color: string = active
      ? (this.pttZone === 'cancel' ? this.theme().danger : this.theme().primary)
      : this.theme().text3;
    ctx.fillStyle = color;
    ctx.globalAlpha = active ? 0.92 : 0.32;
    for (let i: number = 0; i < count; i++) {
      const amp: number = Math.max(2, this.waveBars[i] * (h - 2));
      const x: number = i * (barW + gap);
      const y: number = midY - amp * 0.5;
      const r: number = Math.min(barW * 0.5, amp * 0.5);
      ctx.beginPath();
      ctx.moveTo(x + r, y);
      ctx.lineTo(x + barW - r, y);
      ctx.quadraticCurveTo(x + barW, y, x + barW, y + r);
      ctx.lineTo(x + barW, y + amp - r);
      ctx.quadraticCurveTo(x + barW, y + amp, x + barW - r, y + amp);
      ctx.lineTo(x + r, y + amp);
      ctx.quadraticCurveTo(x, y + amp, x, y + amp - r);
      ctx.lineTo(x, y + r);
      ctx.quadraticCurveTo(x, y, x + r, y);
      ctx.closePath();
      ctx.fill();
    }
    ctx.globalAlpha = 1.0;
  }

  private handlePttTouch(event: TouchEvent): void {
    if (this.pttController === undefined || this.pttState === 'locked') {
      return;
    }
    if (event.type === TouchType.Down) {
      if (this.activePttTouchId >= 0) {
        return;
      }
      const pt: TouchObject | undefined = event.changedTouches[0];
      if (pt === undefined) {
        return;
      }
      this.activePttTouchId = pt.id;
      this.pttStartX = pt.windowX;
      this.pttStartY = pt.windowY;
      this.dragDxVp = 0;
      this.dragDyVp = 0;
      const started: boolean = this.pttController.pressDown({
        hotkey: this.effectiveHotkey(),
        usePhoneMic: this.canUsePhoneMic(),
        tailHoldMs: this.config.tailHoldMs,
        autoSendDelayMs: this.config.autoSendDelayMs,
        cancelSendsEsc: this.config.cancelSendsEsc
      });
      if (started) {
        triggerSoftKeyHaptic(this.keyboardHaptics);
      }
      return;
    }

    if (this.activePttTouchId < 0) {
      return;
    }
    if (event.type === TouchType.Cancel) {
      this.activePttTouchId = -1;
      this.pttController.abortSafety(this.connected);
      this.getUIContext().animateTo(
        responsiveSpringAnimateParam(this.effectiveReduceMotion(), 0.24, 0.90),
        () => {
          this.dragDxVp = 0;
          this.dragDyVp = 0;
        }
      );
      return;
    }
    if (event.type === TouchType.Up) {
      const upMatch: TouchObject | undefined = event.changedTouches.find(
        (t: TouchObject) => t.id === this.activePttTouchId
      );
      if (upMatch === undefined) {
        return;
      }
      this.activePttTouchId = -1;
      this.pttController.release();
      this.getUIContext().animateTo(
        responsiveSpringAnimateParam(this.effectiveReduceMotion(), 0.24, 0.90),
        () => {
          this.dragDxVp = 0;
          this.dragDyVp = 0;
        }
      );
      return;
    }
    const matching: TouchObject | undefined = event.changedTouches.find(
      (t: TouchObject) => t.id === this.activePttTouchId
    ) ?? event.touches.find((t: TouchObject) => t.id === this.activePttTouchId);
    if (matching === undefined) {
      return;
    }

    if (event.type === TouchType.Move) {
      const rawDx: number = matching.windowX - this.pttStartX;
      const rawDy: number = matching.windowY - this.pttStartY;
      // 1:1 tracking directly inside active zone, rubber-band resistance beyond 84vp.
      this.dragDxVp = Math.abs(rawDx) > 84
        ? Math.sign(rawDx) * (84 + rubberbandOffset(Math.abs(rawDx) - 84, 70, 0.4))
        : rawDx;
      this.dragDyVp = rawDy < -84
        ? -(84 + rubberbandOffset(Math.abs(rawDy) - 84, 70, 0.4))
        : (rawDy > 18 ? rubberbandOffset(rawDy - 18, 40, 0.25) : rawDy);
      const upd = this.pttController.updateDrag(rawDx, rawDy, this.isPhone);
      if (upd.changed) {
        triggerSoftKeyHaptic(this.keyboardHaptics);
      }
    }
  }

  private emitTwoFingerFrame(kind: number, y: number): void {
    const clampedY: number = Math.min(0.92, Math.max(0.08, y));
    const baseFlags: number = TP_FLAG_SURFACE | TP_FLAG_MULTI_TOUCH | (2 << TP_FLAG_COUNT_SHIFT);
    native.sendInput(kind, 0, baseFlags, 0.45, clampedY, 0, 0, 1000);
    native.sendInput(kind, 1, baseFlags | TP_FLAG_FRAME_COMMIT, 0.55, clampedY, 0, 0, 1000);
  }

  private endScrollRail(cancel: boolean): void {
    if (this.scrollEngaged) {
      this.emitTwoFingerFrame(cancel ? TP_KIND_CANCEL : TP_KIND_UP, this.scrollAnchorY);
    }
    this.scrollEngaged = false;
    this.scrollActive = false;
    this.scrollTouchId = -1;
  }

  private handleScrollRailTouch(event: TouchEvent): void {
    if (this.pttState === 'holding') {
      return;
    }
    if (event.type === TouchType.Down) {
      if (this.scrollTouchId >= 0) {
        return;
      }
      const pt: TouchObject | undefined = event.changedTouches[0];
      if (pt === undefined) {
        return;
      }
      this.scrollTouchId = pt.id;
      this.scrollStartY = pt.y;
      this.scrollLastY = pt.y;
      this.scrollAnchorY = 0.5;
      this.scrollEngaged = false;
      this.scrollActive = false;
      return;
    }
    if (event.type === TouchType.Cancel) {
      this.endScrollRail(true);
      return;
    }
    if (this.scrollTouchId < 0) {
      return;
    }
    if (event.type === TouchType.Up) {
      const upMatch: TouchObject | undefined = event.changedTouches.find(
        (t: TouchObject) => t.id === this.scrollTouchId
      );
      if (upMatch === undefined) {
        return;
      }
      this.endScrollRail(false);
      return;
    }
    const matching: TouchObject | undefined = event.changedTouches.find(
      (t: TouchObject) => t.id === this.scrollTouchId
    ) ?? event.touches.find((t: TouchObject) => t.id === this.scrollTouchId);
    if (matching === undefined) {
      return;
    }
    if (event.type === TouchType.Move) {
      if (!this.scrollEngaged) {
        if (Math.abs(matching.y - this.scrollStartY) < SCROLL_RAIL_ENGAGE_THRESHOLD_VP) {
          return;
        }
        this.scrollEngaged = true;
        this.scrollActive = true;
        this.emitTwoFingerFrame(TP_KIND_DOWN, this.scrollAnchorY);
        const initialDyVp: number = matching.y - this.scrollStartY;
        this.scrollLastY = matching.y;
        this.scrollAnchorY = this.scrollAnchorY + initialDyVp * SCROLL_RAIL_STEP_SCALE;
        this.emitTwoFingerFrame(TP_KIND_MOVE, this.scrollAnchorY);
        return;
      }
      const dyVp: number = matching.y - this.scrollLastY;
      this.scrollLastY = matching.y;
      let nextY: number = this.scrollAnchorY + dyVp * SCROLL_RAIL_STEP_SCALE;
      if (nextY < 0.14 || nextY > 0.86) {
        // Re-anchor smoothly so continuous long diff scrolling never hits the edge.
        this.emitTwoFingerFrame(TP_KIND_UP, this.scrollAnchorY);
        this.scrollAnchorY = 0.5;
        this.emitTwoFingerFrame(TP_KIND_DOWN, this.scrollAnchorY);
        nextY = this.scrollAnchorY + dyVp * SCROLL_RAIL_STEP_SCALE;
      }
      this.scrollAnchorY = nextY;
      this.emitTwoFingerFrame(TP_KIND_MOVE, this.scrollAnchorY);
    }
  }

  private pttPadBackground(): string {
    if (this.pttState === 'holding') {
      if (this.pttZone === 'cancel') {
        return this.theme().dangerSoft;
      }
      if (this.pttZone === 'lock') {
        return this.theme().primarySoft;
      }
      if (this.pttZone === 'send') {
        return this.theme().onlineSoft;
      }
      return this.theme().primary;
    }
    return this.theme().cardSolid;
  }

  private pttPadBorderColor(): string {
    if (this.pttState === 'holding') {
      if (this.pttZone === 'cancel') {
        return this.theme().danger;
      }
      if (this.pttZone === 'lock') {
        return this.theme().primary;
      }
      if (this.pttZone === 'send') {
        return this.theme().online;
      }
      return this.theme().primary;
    }
    return this.theme().border;
  }

  private pttPadLabelColor(): string {
    if (this.pttState === 'holding') {
      if (this.pttZone === 'cancel') {
        return this.theme().danger;
      }
      if (this.pttZone === 'lock') {
        return this.theme().primaryDeep;
      }
      if (this.pttZone === 'send') {
        return this.theme().onlineText;
      }
      return this.theme().onPrimary;
    }
    return this.theme().text;
  }

  private pttCenterHeadline(): string {
    if (this.pttState === 'holding') {
      if (this.pttZone === 'cancel') {
        return '松手取消输入';
      }
      if (this.pttZone === 'lock') {
        return '松手锁定长说';
      }
      if (this.pttZone === 'send') {
        return '松手上屏并发送 ↵';
      }
      return '正在聆听 · 松手上屏';
    }
    if (this.pttState === 'tail_hold' || this.pttState === 'stopping') {
      return '尾音收尾中…';
    }
    if (this.pttState === 'auto_sending') {
      return '即将发送 ↵';
    }
    return '按住说话';
  }

  @Builder
  private statusStrip() {
    Row({ space: 6 }) {
      // Mic status dot + label
      Row({ space: 5 }) {
        Row()
          .width(6.5)
          .height(6.5)
          .borderRadius(3.25)
          .backgroundColor(this.micStatusColor())
        Text(this.micStatusText())
          .fontSize(10.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text2)
          .maxLines(1)
      }
      .padding({ left: 8, right: 8, top: 4, bottom: 4 })
      .backgroundColor(this.theme().well)
      .borderRadius(8)
      .flexShrink(0)

      // Compact real-time waveform canvas
      Canvas(this.waveCtx)
        .layoutWeight(1)
        .height(22)
        .onAreaChange((_oldVal: Area, newVal: Area) => {
          const nw: number = Number(newVal.width);
          const nh: number = Number(newVal.height);
          if (nw > 0 && nh > 0) {
            this.waveWidth = nw;
            this.waveHeight = nh;
            this.drawWaveform(this.pttState === 'holding' || this.pttState === 'locked');
          }
        })

      // Hotkey pill (tap opens editor)
      Button({ type: ButtonType.Normal }) {
        Row({ space: 4 }) {
          StudioGlyph({ name: 'settings', glyphSize: 12, color: this.theme().text2 })
          Text(this.effectiveHotkey().label)
            .fontSize(10)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text2)
            .maxLines(1)
        }
      }
      .height(26)
      .padding({ left: 8, right: 8 })
      .backgroundColor(this.theme().well)
      .border({ width: 0.7, color: this.theme().divider })
      .borderRadius(8)
      .flexShrink(0)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
      .onClick(() => this.onOpenEditor(this.currentProfile().id))
    }
    .width('100%')
    .padding({ left: 10, right: 10, top: 7, bottom: 7 })
    .backgroundColor(this.theme().card)
    .border({ width: 0.8, color: this.theme().divider })
    .borderRadius(12)
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private profileHeaderRow() {
    Row({ space: 6 }) {
      Button({ type: ButtonType.Normal }) {
        Row({ space: 4 }) {
          Text(this.currentProfile().shortName)
            .fontSize(11.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().primaryDeep)
            .maxLines(1)
          StudioGlyph({ name: 'chevron-down', glyphSize: 12, color: this.theme().primaryDeep })
        }
      }
      .height(28)
      .padding({ left: 10, right: 8 })
      .backgroundColor(this.theme().primarySoft)
      .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x55) })
      .borderRadius(8)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
      .onClick(() => this.cycleProfile())

      if (this.config.autoSwitchProfile && this.profileLockedManual) {
        Button({ type: ButtonType.Normal }) {
          Row({ space: 3 }) {
            StudioGlyph({ name: 'refresh', glyphSize: 11, color: this.theme().text2 })
            Text('自动')
              .fontSize(10)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().text2)
              .maxLines(1)
          }
        }
        .height(28)
        .padding({ left: 7, right: 8 })
        .backgroundColor(this.theme().well)
        .border({ width: 0.7, color: this.theme().divider })
        .borderRadius(8)
        .flexShrink(0)
        .accessibilityText('恢复自动切换预设')
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => this.unlockAutoProfile())
      }

      if (this.statusToastText.length > 0) {
        Text(this.statusToastText)
          .fontSize(10.5)
          .fontColor(this.theme().unpaired)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .layoutWeight(1)
      } else if (this.foregroundAppName.length > 0) {
        Text(`前台 · ${this.foregroundAppName}`)
          .fontSize(10.5)
          .fontColor(this.theme().text3)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .layoutWeight(1)
      } else {
        Blank().layoutWeight(1)
      }

      Button({ type: ButtonType.Normal }) {
        Row({ space: 3 }) {
          StudioGlyph({ name: 'edit', glyphSize: 12, color: this.theme().text2 })
          Text('编辑')
            .fontSize(10.5)
            .fontColor(this.theme().text2)
        }
      }
      .height(28)
      .padding({ left: 9, right: 9 })
      .backgroundColor(this.theme().well)
      .border({ width: 0.7, color: this.theme().divider })
      .borderRadius(8)
      .flexShrink(0)
      .onClick(() => this.onOpenEditor(this.currentProfile().id))
    }
    .width('100%')
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private actionCard(act: VibeActionItem, profileId: string) {
    Column({ space: 3 }) {
      Row({ space: 4 }) {
        Text(act.label)
          .fontSize(this.isPhone ? 13 : 13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .layoutWeight(1)

        if (act.kind === 'prompt_macro') {
          Text('宏')
            .fontSize(9)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().primaryDeep)
            .padding({ left: 4, right: 4, top: 1, bottom: 1 })
            .backgroundColor(this.theme().primarySoft)
            .borderRadius(4)
        }
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)

      Text(formatVibeActionHint(act, this.osLayout))
        .fontSize(10)
        .fontColor(this.theme().text3)
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
    }
    .width('100%')
    .height(this.isPhone ? 56 : 60)
    .padding({ left: 11, right: 11, top: 8, bottom: 8 })
    .justifyContent(FlexAlign.SpaceBetween)
    .alignItems(HorizontalAlign.Start)
    .backgroundColor(this.theme().cardSolid)
    .border({ width: 0.8, color: this.theme().divider })
    .borderRadius(14)
    .shadow({ radius: 4, color: '#08000000', offsetX: 0, offsetY: 1 })
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
    .onClick(() => {
      const profile: VibeAgentProfile = this.currentProfile();
      if (profile.id !== profileId) {
        return;
      }
      const action: VibeActionItem | undefined = profile.actions.find((item: VibeActionItem) => item.id === act.id);
      if (action !== undefined) {
        this.executeAction(action);
        if (this.isPhone && this.phoneActionsExpanded) {
          this.phoneActionsExpanded = false;
        }
      }
    })
  }

  @Builder
  private actionMatrix() {
    Grid() {
      ForEach(this.currentProfile().actions, (act: VibeActionItem) => {
        GridItem() {
          this.actionCard(act, this.currentProfile().id)
        }
      }, (act: VibeActionItem) => JSON.stringify([
        this.currentProfile().id, act.id, act.label, act.kind, formatVibeActionHint(act, this.osLayout)
      ]))
    }
    .columnsTemplate('1fr 1fr')
    .columnsGap(8)
    .rowsGap(8)
    .width('100%')
  }

  @Builder
  private phoneActionCapsule(act: VibeActionItem, profileId: string) {
    Row({ space: 4 }) {
      Text(act.label)
        .fontSize(12)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.theme().text)
        .maxLines(1)

      if (act.kind === 'prompt_macro') {
        Text('宏')
          .fontSize(9)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().primaryDeep)
          .padding({ left: 4, right: 4, top: 1, bottom: 1 })
          .backgroundColor(this.theme().primarySoft)
          .borderRadius(4)
      }
    }
    .height(36)
    .padding({ left: 10, right: 10 })
    .alignItems(VerticalAlign.Center)
    .backgroundColor(this.theme().cardSolid)
    .border({ width: 0.8, color: this.theme().divider })
    .borderRadius(10)
    .shadow({ radius: 3, color: '#06000000', offsetX: 0, offsetY: 1 })
    .flexShrink(0)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .onClick(() => {
      const profile: VibeAgentProfile = this.currentProfile();
      if (profile.id !== profileId) {
        return;
      }
      const action: VibeActionItem | undefined = profile.actions.find((item: VibeActionItem) => item.id === act.id);
      if (action !== undefined) {
        this.executeAction(action);
      }
    })
  }

  @Builder
  private phoneActionCapsuleStrip() {
    Row({ space: 6 }) {
      Scroll() {
        Row({ space: 6 }) {
          ForEach(this.currentProfile().actions, (act: VibeActionItem) => {
            this.phoneActionCapsule(act, this.currentProfile().id)
          }, (act: VibeActionItem) => JSON.stringify([
            'cap', this.currentProfile().id, act.id, act.label, act.kind
          ]))
        }
        .alignItems(VerticalAlign.Center)
      }
      .scrollable(ScrollDirection.Horizontal)
      .scrollBar(BarState.Off)
      .edgeEffect(EdgeEffect.Spring)
      .layoutWeight(1)
      .height(36)

      Button({ type: ButtonType.Normal }) {
        StudioGlyph({
          name: this.phoneActionsExpanded ? 'chevron-up' : 'chevron-down',
          glyphSize: 15,
          color: this.phoneActionsExpanded ? this.theme().primaryDeep : this.theme().text2
        })
      }
      .width(36)
      .height(36)
      .backgroundColor(this.phoneActionsExpanded ? this.theme().primarySoft : this.theme().cardSolid)
      .border({
        width: 0.8,
        color: this.phoneActionsExpanded
          ? hexWithAlpha(this.theme().primary, 0x66)
          : this.theme().divider
      })
      .borderRadius(10)
      .flexShrink(0)
      .accessibilityText(this.phoneActionsExpanded ? '收起全部快捷动作' : '展开全部快捷动作')
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
      .onClick(() => {
        triggerSoftKeyHaptic(this.keyboardHaptics);
        this.phoneActionsExpanded = !this.phoneActionsExpanded;
      })
    }
    .width('100%')
    .height(36)
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private scrollRail(widthVp: number) {
    Column({ space: 6 }) {
      StudioGlyph({ name: 'chevron-up', glyphSize: 12, color: this.theme().text3 })
      Column()
        .width(2.5)
        .layoutWeight(1)
        .borderRadius(1.25)
        .backgroundColor(this.scrollActive ? this.theme().primary : this.theme().border)
      Text('滚\n动')
        .fontSize(9)
        .fontColor(this.scrollActive ? this.theme().primaryDeep : this.theme().text3)
        .lineHeight(11)
        .textAlign(TextAlign.Center)
      Column()
        .width(2.5)
        .layoutWeight(1)
        .borderRadius(1.25)
        .backgroundColor(this.scrollActive ? this.theme().primary : this.theme().border)
      StudioGlyph({ name: 'chevron-down', glyphSize: 12, color: this.theme().text3 })
    }
    .width(widthVp)
    .height('100%')
    .padding({ top: 10, bottom: 10 })
    .alignItems(HorizontalAlign.Center)
    .justifyContent(FlexAlign.SpaceBetween)
    .backgroundColor(this.scrollActive ? this.theme().primarySoft : this.theme().well)
    .opacity(this.pttState === 'holding' ? 0.55 : 1)
    .border({
      width: 0.8,
      color: this.scrollActive ? hexWithAlpha(this.theme().primary, 0x66) : this.theme().divider
    })
    .borderRadius(12)
    .hitTestBehavior(HitTestMode.Block)
    .onTouch((event: TouchEvent) => this.handleScrollRailTouch(event))
  }

  @Builder
  private coreRemoteStrip() {
    Row({ space: 6 }) {
      Button('Esc 打断', { type: ButtonType.Normal })
        .height(44)
        .layoutWeight(1.15)
        .fontSize(11.5)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.theme().text)
        .backgroundColor(this.theme().well)
        .border({ width: 0.7, color: this.theme().divider })
        .borderRadius(10)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => {
          this.palmClock.recordKeyDown();
          triggerSoftKeyHaptic(this.keyboardHaptics);
          this.sendKeyTap(0, VIBE_KEY_ESC, 1);
        })

      Button('⌃C 强停', { type: ButtonType.Normal })
        .height(44)
        .layoutWeight(1.15)
        .fontSize(11.5)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.theme().danger)
        .backgroundColor(this.theme().dangerSoft)
        .border({ width: 0.7, color: hexWithAlpha(this.theme().danger, 0x45) })
        .borderRadius(10)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => {
          this.palmClock.recordKeyDown();
          triggerSoftKeyHaptic(this.keyboardHaptics);
          this.sendKeyTap(VIBE_MOD_CTRL, VIBE_KEY_C, 1);
        })

      Button({ type: ButtonType.Normal }) {
        StudioGlyph({ name: 'arrow-up', glyphSize: 16, color: this.theme().text })
      }
      .height(44)
      .layoutWeight(0.8)
      .backgroundColor(this.theme().well)
      .border({ width: 0.7, color: this.theme().divider })
      .borderRadius(10)
      .accessibilityText('上方向键')
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
      .onClick(() => {
        this.palmClock.recordKeyDown();
        triggerSoftKeyHaptic(this.keyboardHaptics);
        this.sendKeyTap(0, VIBE_KEY_UP, 1);
      })

      Button({ type: ButtonType.Normal }) {
        StudioGlyph({ name: 'arrow-down', glyphSize: 16, color: this.theme().text })
      }
      .height(44)
      .layoutWeight(0.8)
      .backgroundColor(this.theme().well)
      .border({ width: 0.7, color: this.theme().divider })
      .borderRadius(10)
      .accessibilityText('下方向键')
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
      .onClick(() => {
        this.palmClock.recordKeyDown();
        triggerSoftKeyHaptic(this.keyboardHaptics);
        this.sendKeyTap(0, VIBE_KEY_DOWN, 1);
      })

      Button('↵ 发送', { type: ButtonType.Normal })
        .height(44)
        .layoutWeight(1.2)
        .fontSize(12)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.theme().onPrimary)
        .backgroundColor(this.theme().primary)
        .borderRadius(10)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => {
          this.palmClock.recordKeyDown();
          triggerSoftKeyHaptic(this.keyboardHaptics);
          this.sendKeyTap(0, VIBE_KEY_ENTER, 1);
        })
    }
    .width('100%')
  }

  @Builder
  private pttDeck(padHeight: number) {
    if (this.pttState === 'locked') {
      Row({ space: 8 }) {
        Button('取消', { type: ButtonType.Normal })
          .height(padHeight)
          .layoutWeight(1)
          .fontSize(13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().danger)
          .backgroundColor(this.theme().dangerSoft)
          .border({ width: 0.9, color: hexWithAlpha(this.theme().danger, 0x60) })
          .borderRadius(18)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
          .onClick(() => {
            triggerSoftKeyHaptic(this.keyboardHaptics);
            this.pttController?.cancelLocked();
          })

        Button('完成上屏', { type: ButtonType.Normal })
          .height(padHeight)
          .layoutWeight(1.2)
          .fontSize(13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
          .backgroundColor(this.theme().cardSolid)
          .border({ width: 0.9, color: this.theme().border })
          .borderRadius(18)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
          .onClick(() => {
            triggerSoftKeyHaptic(this.keyboardHaptics);
            this.pttController?.finishLocked(false);
          })

        Button('完成并发送 ↵', { type: ButtonType.Normal })
          .height(padHeight)
          .layoutWeight(1.35)
          .fontSize(13.5)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.theme().onPrimary)
          .backgroundColor(this.theme().primary)
          .borderRadius(18)
          .shadow({ radius: 10, color: hexWithAlpha(this.theme().primary, 0x38), offsetX: 0, offsetY: 3 })
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
          .onClick(() => {
            triggerSoftKeyHaptic(this.keyboardHaptics);
            this.pttController?.finishLocked(true);
          })
      }
      .width('100%')
    } else {
      Column({ space: 6 }) {
        // Directional zone legend row
        Row() {
          Row({ space: 3 }) {
            StudioGlyph({
              name: 'arrow-left',
              glyphSize: 11,
              color: this.pttZone === 'cancel' ? this.theme().danger : this.theme().text3
            })
            Text('左滑取消')
              .fontSize(10.5)
              .fontWeight(this.pttZone === 'cancel' ? FontWeight.Bold : FontWeight.Normal)
              .fontColor(this.pttZone === 'cancel' ? this.theme().danger : this.theme().text3)
          }

          Blank()

          Row({ space: 3 }) {
            StudioGlyph({
              name: 'arrow-up',
              glyphSize: 11,
              color: this.pttZone === 'lock' ? this.theme().primaryDeep : this.theme().text3
            })
            Text('上滑锁定')
              .fontSize(10.5)
              .fontWeight(this.pttZone === 'lock' ? FontWeight.Bold : FontWeight.Normal)
              .fontColor(this.pttZone === 'lock' ? this.theme().primaryDeep : this.theme().text3)
          }

          Blank()

          Row({ space: 3 }) {
            Text('右滑直发 ↵')
              .fontSize(10.5)
              .fontWeight(this.pttZone === 'send' ? FontWeight.Bold : FontWeight.Normal)
              .fontColor(this.pttZone === 'send' ? this.theme().onlineText : this.theme().text3)
            StudioGlyph({
              name: 'arrow-right',
              glyphSize: 11,
              color: this.pttZone === 'send' ? this.theme().onlineText : this.theme().text3
            })
          }
        }
        .width('100%')
        .padding({ left: 8, right: 8 })

        // Main PTT hold surface with 1:1 finger tracking
        Stack({ alignContent: Alignment.Center }) {
          Row({ space: 10 }) {
            StudioGlyph({
              name: this.canUsePhoneMic() ? 'audio' : 'keyboard',
              glyphSize: 22,
              color: this.pttPadLabelColor()
            })
            Column({ space: 2 }) {
              Text(this.pttCenterHeadline())
                .fontSize(16)
                .fontWeight(FontWeight.Bold)
                .fontColor(this.pttPadLabelColor())
              Text(this.canUsePhoneMic()
                ? `${this.effectiveHotkey().label} · 手机麦实时上行`
                : `${this.effectiveHotkey().label} · 遥控电脑麦克风`)
                .fontSize(10.5)
                .fontColor(this.pttState === 'holding' && this.pttZone === 'normal'
                  ? hexWithAlpha(this.theme().onPrimary, 0xCC)
                  : this.theme().text3)
            }
            .alignItems(HorizontalAlign.Start)
          }
          .alignItems(VerticalAlign.Center)
          .translate({
            x: this.effectiveReduceMotion() ? 0 : this.dragDxVp * 0.45,
            y: this.effectiveReduceMotion() ? 0 : this.dragDyVp * 0.45
          })
        }
        .width('100%')
        .height(padHeight)
        .backgroundColor(this.pttPadBackground())
        .border({
          width: this.pttState === 'holding' ? 1.4 : 1.0,
          color: this.pttPadBorderColor()
        })
        .borderRadius(20)
        .shadow({
          radius: this.pttState === 'holding' ? 16 : 6,
          color: this.pttState === 'holding'
            ? hexWithAlpha(this.theme().primary, 0x35)
            : '#0D000000',
          offsetX: 0,
          offsetY: 3
        })
        .translate({
          x: this.effectiveReduceMotion() ? 0 : this.dragDxVp * 0.22,
          y: this.effectiveReduceMotion() ? 0 : this.dragDyVp * 0.22
        })
        .scale({
          x: this.pttState === 'holding' ? 0.985 : 1.0,
          y: this.pttState === 'holding' ? 0.985 : 1.0
        })
        .hitTestBehavior(HitTestMode.Block)
        .onTouch((event: TouchEvent) => this.handlePttTouch(event))
      }
      .width('100%')
    }
  }

  build() {
    if (this.isPhone) {
      // Phone portrait persistent split: action capsule strip + embedded trackpad/scroll rail + PTT deck
      Column({ space: 8 }) {
        this.statusStrip()
        this.profileHeaderRow()
        this.phoneActionCapsuleStrip()

        if (this.phoneActionsExpanded) {
          Scroll() {
            this.actionMatrix()
          }
          .width('100%')
          .layoutWeight(1)
          .scrollBar(BarState.Off)
          .edgeEffect(EdgeEffect.Spring)
        } else {
          Row({ space: 8 }) {
            Column() {
              TrackpadPanel({
                isPhone: true,
                keyboardHaptics: this.keyboardHaptics,
                showPhysicalButtons: true,
                compactHint: '单指移光标 · 多指手势 · 底部左右键',
                trackpadSpeed: this.trackpadSpeed,
                trackpadScrollSpeed: this.trackpadScrollSpeed,
                threeFingerGestureEnabled: this.threeFingerGestureEnabled,
                fourFingerMissionControlEnabled: this.fourFingerMissionControlEnabled,
                interactionLocked: this.pttState === 'holding',
                cancelToken: this.trackpadCancelToken,
                palmClock: this.palmClock
              })
            }
            .layoutWeight(1)
            .height('100%')

            this.scrollRail(34)
          }
          .width('100%')
          .layoutWeight(1)
        }

        this.coreRemoteStrip()
        this.pttDeck(86)
      }
      .width('100%')
      .height('100%')
    } else {
      // Tablet landscape 2-column studio workbench
      Row({ space: 14 }) {
        // Left column (56%): profile header + 8-slot matrix + core remote strip
        Column({ space: 10 }) {
          this.profileHeaderRow()
          Scroll() {
            this.actionMatrix()
          }
          .width('100%')
          .layoutWeight(1)
          .scrollBar(BarState.Off)
          .edgeEffect(EdgeEffect.Spring)

          this.coreRemoteStrip()
        }
        .height('100%')
        .layoutWeight(56)

        // Right column (44%): waveform/status + embedded trackpad + scroll rail + ergonomic PTT pad
        Column({ space: 10 }) {
          this.statusStrip()

          Row({ space: 10 }) {
            Column() {
              TrackpadPanel({
                isPhone: false,
                keyboardHaptics: this.keyboardHaptics,
                showPhysicalButtons: true,
                compactHint: '单指移动 · 多指手势/轻点中键 · 底部左右键',
                trackpadSpeed: this.trackpadSpeed,
                trackpadScrollSpeed: this.trackpadScrollSpeed,
                threeFingerGestureEnabled: this.threeFingerGestureEnabled,
                fourFingerMissionControlEnabled: this.fourFingerMissionControlEnabled,
                interactionLocked: this.pttState === 'holding',
                cancelToken: this.trackpadCancelToken,
                palmClock: this.palmClock
              })
            }
            .layoutWeight(1)
            .height('100%')

            this.scrollRail(42)
          }
          .width('100%')
          .layoutWeight(1)

          this.pttDeck(104)
        }
        .height('100%')
        .layoutWeight(44)
      }
      .width('100%')
      .height('100%')
    }
  }
}
