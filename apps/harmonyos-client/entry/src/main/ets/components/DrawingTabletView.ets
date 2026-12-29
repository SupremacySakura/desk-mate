import { buildCanvasPointerInputs } from '../deskmate/CanvasPointerInputs';
import native from 'libdeskmate_device.so';
import {
  HID_FLAG_KEY_DOWN,
  HID_FLAG_RELEASE_ALL,
  HID_MOD_ALT,
  HID_MOD_CTRL,
  HID_MOD_META,
  HID_MOD_SHIFT,
  KEY_KIND,
  TP_FLAG_COUNT_SHIFT,
  TP_FLAG_FRAME_COMMIT,
  TP_FLAG_MULTI_TOUCH,
  TP_FLAG_SURFACE,
  TP_KIND_CANCEL
} from '../deskmate/KeyboardLayout';
import {
  anchoredPopoverTransition,
  REDUCE_MOTION_STORAGE_KEY,
  responsiveSpringAnimateParam,
  sidebarEdgeTransition,
  uiSpringAnimateParam
} from '../deskmate/Motion';
import {
  computeTabletActiveRect,
  isStylusSourceTool,
  PenInputRouter,
  PenSurfaceRect,
  PenVisualFeedback
} from '../deskmate/PenInputRouter';
import {
  CANVAS_GESTURES_STORAGE_KEY_ACTIVATION,
  CANVAS_GESTURES_STORAGE_KEY_ENABLED,
  CanvasGestureActivationMode,
  CanvasGestureListener,
  CanvasGestureRecognizer,
  CanvasPointerInput,
  CanvasShortcutSpec,
  CanvasTrackpadOutputEvent,
  normalizeCanvasGestureActivationMode
} from '../deskmate/CanvasGestureRecognizer';
import {
  createDefaultExpressKeysConfig,
  EXPRESS_KEYS_STORAGE_KEY_COLLAPSED,
  EXPRESS_KEYS_STORAGE_KEY_CONFIG,
  EXPRESS_KEYS_STORAGE_KEY_ON_RIGHT,
  EXPRESS_KEYS_STORAGE_KEY_PROPORTIONS,
  ExpressKeyProfile,
  ExpressKeysConfig,
  ExpressKeySlot,
  formatExpressKeySidebarSubLabel,
  getActiveProfile,
  HID_KEY_LALT,
  HID_KEY_LCTRL,
  HID_KEY_LMETA,
  HID_KEY_LSHIFT,
  MAX_EXPRESS_KEY_PROFILES,
  modBitForExpressUsage,
  parseExpressKeysConfigJson,
  REPEAT_ON_HOLD_INITIAL_DELAY_MS,
  REPEAT_ON_HOLD_INTERVAL_MS,
  ResolvedTapCombo,
  resolveExpressKeyEffectiveTap,
  resolveExpressKeyHoldUsage,
  serializeExpressKeysConfig
} from '../deskmate/TabletExpressKeys';
import {
  createDefaultPressureCurveConfig,
  parsePressureCurveConfigJson,
  PRESSURE_CURVE_STORAGE_KEY,
  PressureCurveConfig,
  pressureCurveModeLabel,
  serializePressureCurveConfig
} from '../deskmate/PressureCurve';
import {
  DEFAULT_TRACKPAD_SCROLL_SPEED,
  DEFAULT_TRACKPAD_SPEED,
  encodeTrackpadScrollSpeedForWire,
  HostOsType,
  normalizeTrackpadScrollSpeed,
  normalizeTrackpadSpeed
} from '../deskmate/UiModels';
import { ExpressKeysEditorModal } from './ExpressKeysEditorModal';
import { PressureCurveModal } from './PressureCurveModal';
import { StudioGlyph } from './StudioGlyph';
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

@Component
export struct DrawingTabletView {
  @Prop hostName: string = '电脑主机';
  @Prop hostOs: HostOsType = 'desktop';
  @Prop handshakeHostOs: string = 'unknown';
  @Prop targetWidthPx: number = 0;
  @Prop targetHeightPx: number = 0;
  @Prop @Watch('onPageHideTokenChanged') pageHideToken: number = 0;
  @Prop @Watch('onDismissModalTokenChanged') dismissModalToken: number = 0;
  @Prop padLeft: number = 12;
  @Prop padRight: number = 12;
  @Prop padTop: number = 10;
  @Prop padBottom: number = 10;
  onReturnHome: () => void = () => {};
  onSwitchToDisplay: () => void = () => {};
  onModalOpenChanged: (open: boolean) => void = () => {};

  @StorageLink(EXPRESS_KEYS_STORAGE_KEY_PROPORTIONS) private forceProportions: boolean = true;
  @StorageLink(EXPRESS_KEYS_STORAGE_KEY_ON_RIGHT) private expressKeysOnRight: boolean = false;
  @StorageLink(EXPRESS_KEYS_STORAGE_KEY_COLLAPSED) private expressKeysCollapsed: boolean = false;
  @StorageLink(EXPRESS_KEYS_STORAGE_KEY_CONFIG) private expressKeysConfigJson: string = '';
  @StorageLink(PRESSURE_CURVE_STORAGE_KEY) @Watch('onPressureCurveJsonChanged') private pressureCurveConfigJson: string = '';
  @StorageLink(CANVAS_GESTURES_STORAGE_KEY_ENABLED) @Watch('onCanvasGestureSettingsChanged') private canvasGesturesEnabled: boolean = true;
  @StorageLink(CANVAS_GESTURES_STORAGE_KEY_ACTIVATION) @Watch('onCanvasGestureSettingsChanged') private canvasGestureActivationRaw: string = 'stylus_window';
  @StorageLink('deskMateTrackpadSpeed') private trackpadSpeed: number = DEFAULT_TRACKPAD_SPEED;
  @StorageLink('deskMateTrackpadScrollSpeed') private trackpadScrollSpeed: number = DEFAULT_TRACKPAD_SCROLL_SPEED;
  @StorageProp(REDUCE_MOTION_STORAGE_KEY) private reduceMotion: boolean = false;
  @StorageProp(USER_REDUCE_MOTION_STORAGE_KEY) private userReduceMotion: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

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

  @State private expressKeysConfig: ExpressKeysConfig = createDefaultExpressKeysConfig();
  @State private pressureCurveConfig: PressureCurveConfig = createDefaultPressureCurveConfig();
  @State private softwareEraser: boolean = false;
  @State private canvasWidthVp: number = 800;
  @State private canvasHeightVp: number = 500;
  @State private sidebarKeysHeightVp: number = 500;
  @State private surfaceLayoutReady: boolean = false;
  @State private activeHoldKeyIds: Array<string> = [];
  @State private activeSecondaryPenIds: Array<string> = [];
  @State private activeTapSlotId: string = '';
  @State private pressedSlotId: string = '';
  @State private repeatingSlotId: string = '';
  @State private repeatPulseOn: boolean = false;
  @State private pressedToolbarId: string = '';
  @State private editMode: boolean = false;
  @State private profilePopoverOpen: boolean = false;
  @State private editorOpen: boolean = false;
  @State private pressureModalOpen: boolean = false;
  @State private editorInitialSlotIndex: number = 0;
  @State private editorInitialAction: 'none' | 'new_profile' = 'none';
  @State private gestureToastText: string = '';
  @State private gestureToastVisible: boolean = false;
  @State private penFeedback: PenVisualFeedback = {
    active: false,
    inContact: false,
    xVp: 0,
    yVp: 0,
    pressure: 0,
    eraser: false
  };

  private penRouter: PenInputRouter = new PenInputRouter();
  private gestureRecognizer: CanvasGestureRecognizer = new CanvasGestureRecognizer();
  private gestureToastTimer: number = -1;
  private readonly gestureListener: CanvasGestureListener = {
    onTriggerShortcut: (spec: CanvasShortcutSpec) => {
      this.sendShortcutSpec(spec);
      this.showGestureToast(spec.toastText);
    },
    onTrackpadFrame: (events: Array<CanvasTrackpadOutputEvent>) => {
      this.sendTrackpadGestureEvents(events);
    },
    onTrackpadCancel: () => {
      native.sendInput(TP_KIND_CANCEL, 0, TP_FLAG_SURFACE, 0, 0, 0, 0, 0);
    },
    onDisplayTouchFrame: () => {}
  };
  private heldModMask: number = 0;
  private heldSlotUsageMap: Map<string, number> = new Map<string, number>();
  private repeatInitialTimer: number = -1;
  private repeatIntervalTimer: number = -1;
  private isDisappeared: boolean = false;
  private expressTouchSlotId: string = '';
  private expressTouchStartX: number = 0;
  private expressTouchStartY: number = 0;
  private expressTouchMoved: boolean = false;
  private expressTouchDidRepeat: boolean = false;
  private readonly EXPRESS_KEY_SCROLL_SLOP_VP: number = 10;

  aboutToAppear(): void {
    this.isDisappeared = false;
    this.expressKeysConfig = parseExpressKeysConfigJson(this.expressKeysConfigJson);
    this.syncPressureCurveFromStorage();
    this.syncCanvasGestureConfig();
  }

  private syncCanvasGestureConfig(): void {
    const mode: CanvasGestureActivationMode = normalizeCanvasGestureActivationMode(this.canvasGestureActivationRaw);
    this.gestureRecognizer.setConfig(this.canvasGesturesEnabled, mode, this.isMacHost());
    if (!this.canvasGesturesEnabled) {
      this.gestureRecognizer.reset(true, this.gestureListener);
    }
  }

  private onCanvasGestureSettingsChanged(): void {
    this.syncCanvasGestureConfig();
  }

  private clearGestureToastTimer(): void {
    if (this.gestureToastTimer >= 0) {
      clearTimeout(this.gestureToastTimer);
      this.gestureToastTimer = -1;
    }
  }

  private showGestureToast(text: string): void {
    if (this.isDisappeared) {
      return;
    }
    this.clearGestureToastTimer();
    this.gestureToastText = text;
    if (this.effectiveReduceMotion()) {
      this.gestureToastVisible = true;
    } else {
      try {
        this.getUIContext().animateTo(uiSpringAnimateParam(false, 0.24, 0.94), () => {
          this.gestureToastVisible = true;
        });
      } catch (_err) {
        this.gestureToastVisible = true;
      }
    }
    this.gestureToastTimer = setTimeout(() => {
      this.gestureToastTimer = -1;
      if (this.isDisappeared) {
        return;
      }
      if (this.effectiveReduceMotion()) {
        this.gestureToastVisible = false;
      } else {
        try {
          this.getUIContext().animateTo({ duration: 200, curve: Curve.EaseOut }, () => {
            this.gestureToastVisible = false;
          });
        } catch (_err) {
          this.gestureToastVisible = false;
        }
      }
    }, 820);
  }

  private resetCanvasGestures(emitCancel: boolean): void {
    this.gestureRecognizer.reset(emitCancel, this.gestureListener);
  }

  private syncPressureCurveFromStorage(): void {
    const parsed: PressureCurveConfig = parsePressureCurveConfigJson(this.pressureCurveConfigJson);
    this.pressureCurveConfig = parsed;
    this.penRouter.setPressureCurveConfig(parsed);
  }

  private onPressureCurveJsonChanged(): void {
    this.syncPressureCurveFromStorage();
  }

  private applyPressureCurveConfig(next: PressureCurveConfig): void {
    this.pressureCurveConfig = next;
    this.penRouter.setPressureCurveConfig(next);
    this.pressureCurveConfigJson = serializePressureCurveConfig(next);
  }

  private openPressureModal(): void {
    this.releaseTransientExpressInputs();
    this.resetCanvasGestures(true);
    this.penRouter.cancelIfActive(true);
    this.penFeedback = {
      active: false,
      inContact: false,
      xVp: 0,
      yVp: 0,
      pressure: 0,
      eraser: this.softwareEraser
    };
    this.profilePopoverOpen = false;
    this.editMode = false;
    this.pressureModalOpen = true;
    this.notifyModalOpenState();
  }

  private notifyModalOpenState(): void {
    this.onModalOpenChanged(this.editorOpen || this.pressureModalOpen);
  }

  private onDismissModalTokenChanged(): void {
    if (this.pressureModalOpen) {
      this.pressureModalOpen = false;
      this.notifyModalOpenState();
    } else if (this.editorOpen) {
      this.editorOpen = false;
      this.editorInitialAction = 'none';
      this.notifyModalOpenState();
    }
  }

  aboutToDisappear(): void {
    this.isDisappeared = true;
    this.clearGestureToastTimer();
    this.gestureToastVisible = false;
    this.pressureModalOpen = false;
    this.editorOpen = false;
    this.notifyModalOpenState();
    this.releaseAllInputs();
  }

  private onPageHideTokenChanged(): void {
    this.pressureModalOpen = false;
    this.editorOpen = false;
    this.notifyModalOpenState();
    this.releaseAllInputs();
    this.penFeedback = {
      active: false,
      inContact: false,
      xVp: this.penFeedback.xVp,
      yVp: this.penFeedback.yVp,
      pressure: 0,
      eraser: this.softwareEraser
    };
  }

  private isMacHost(): boolean {
    if (this.handshakeHostOs === 'macos') {
      return true;
    }
    if (this.handshakeHostOs === 'windows') {
      return false;
    }
    return this.hostOs === 'macos';
  }

  private activeProfile(): ExpressKeyProfile {
    return getActiveProfile(this.expressKeysConfig);
  }

  private applyExpressKeysConfig(next: ExpressKeysConfig): void {
    this.expressKeysConfig = next;
    this.expressKeysConfigJson = serializeExpressKeysConfig(next);
  }

  private selectProfileById(profileId: string): void {
    this.profilePopoverOpen = false;
    this.resetCanvasGestures(true);
    if (profileId === this.expressKeysConfig.activeProfileId) {
      return;
    }
    this.releaseTransientExpressInputs();
    const next: ExpressKeysConfig = {
      schemaVersion: this.expressKeysConfig.schemaVersion,
      activeProfileId: profileId,
      profiles: this.expressKeysConfig.profiles
    };
    this.applyExpressKeysConfig(next);
  }

  private openEditor(slotIndex: number = 0, initialAction: 'none' | 'new_profile' = 'none'): void {
    this.releaseTransientExpressInputs();
    this.resetCanvasGestures(true);
    this.profilePopoverOpen = false;
    this.editMode = false;
    this.editorInitialSlotIndex = slotIndex;
    this.editorInitialAction = initialAction;
    this.editorOpen = true;
    this.notifyModalOpenState();
  }

  private activeSurfaceRect(): PenSurfaceRect {
    const effectiveW: number = this.targetWidthPx > 0 ? this.targetWidthPx : 16;
    const effectiveH: number = this.targetHeightPx > 0 ? this.targetHeightPx : 10;
    return computeTabletActiveRect(
      this.canvasWidthVp,
      this.canvasHeightVp,
      effectiveW,
      effectiveH,
      this.forceProportions,
      14
    );
  }

  private clearRepeatTimers(): void {
    if (this.repeatInitialTimer !== -1) {
      clearTimeout(this.repeatInitialTimer);
      this.repeatInitialTimer = -1;
    }
    if (this.repeatIntervalTimer !== -1) {
      clearInterval(this.repeatIntervalTimer);
      this.repeatIntervalTimer = -1;
    }
    this.repeatingSlotId = '';
    this.repeatPulseOn = false;
    this.activeTapSlotId = '';
  }

  private recomputeHeldModMask(): void {
    let mask: number = 0;
    this.heldSlotUsageMap.forEach((usage: number) => {
      mask |= modBitForExpressUsage(usage);
    });
    this.heldModMask = mask;
  }

  private releaseTransientExpressInputs(): void {
    this.clearRepeatTimers();
    this.pressedSlotId = '';
    this.pressedToolbarId = '';
    this.expressTouchSlotId = '';
    this.expressTouchMoved = false;
    this.expressTouchDidRepeat = false;
    if (this.heldSlotUsageMap.size > 0 || this.heldModMask !== 0) {
      this.heldSlotUsageMap.clear();
      this.heldModMask = 0;
      this.activeHoldKeyIds = [];
      native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);
    }
    if (this.activeSecondaryPenIds.length > 0) {
      this.activeSecondaryPenIds = [];
      this.penRouter.setSoftwareBarrelSecondary(false);
    }
  }

  private releaseAllInputs(): void {
    this.releaseTransientExpressInputs();
    this.resetCanvasGestures(true);
    this.penRouter.cancelIfActive(true);
    native.sendInput(TP_KIND_CANCEL, 0, TP_FLAG_SURFACE, 0, 0, 0, 0, 0);
    native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);
  }

  private sendShortcutSpec(spec: CanvasShortcutSpec): void {
    if (spec.hidUsage === 0) {
      return;
    }
    this.sendHidComboWithUsage(spec.modMask, spec.hidUsage);
  }

  private sendHidComboWithUsage(modMask: number, hidUsage: number): void {
    const extraModUsages: Array<number> = [];
    const extraModBits: Array<number> = [];
    if ((modMask & HID_MOD_CTRL) !== 0 && (this.heldModMask & HID_MOD_CTRL) === 0) {
      extraModUsages.push(HID_KEY_LCTRL);
      extraModBits.push(HID_MOD_CTRL);
    }
    if ((modMask & HID_MOD_ALT) !== 0 && (this.heldModMask & HID_MOD_ALT) === 0) {
      extraModUsages.push(HID_KEY_LALT);
      extraModBits.push(HID_MOD_ALT);
    }
    if ((modMask & HID_MOD_SHIFT) !== 0 && (this.heldModMask & HID_MOD_SHIFT) === 0) {
      extraModUsages.push(HID_KEY_LSHIFT);
      extraModBits.push(HID_MOD_SHIFT);
    }
    if ((modMask & HID_MOD_META) !== 0 && (this.heldModMask & HID_MOD_META) === 0) {
      extraModUsages.push(HID_KEY_LMETA);
      extraModBits.push(HID_MOD_META);
    }

    let runningMask: number = this.heldModMask;
    for (let i: number = 0; i < extraModUsages.length; i++) {
      runningMask |= extraModBits[i];
      native.sendInput(KEY_KIND, 0, runningMask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, extraModUsages[i]);
    }
    native.sendInput(KEY_KIND, 0, runningMask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, hidUsage);
    native.sendInput(KEY_KIND, 0, runningMask, 0, 0, 0, 0, hidUsage);
    for (let i: number = extraModUsages.length - 1; i >= 0; i--) {
      runningMask &= ~extraModBits[i];
      native.sendInput(KEY_KIND, 0, runningMask, 0, 0, 0, 0, extraModUsages[i]);
    }
  }

  private sendTrackpadGestureEvents(events: Array<CanvasTrackpadOutputEvent>): void {
    if (events.length === 0) {
      return;
    }
    const speedMultiplier: number = normalizeTrackpadSpeed(this.trackpadSpeed);
    const scrollWire: number = encodeTrackpadScrollSpeedForWire(this.trackpadScrollSpeed);
    for (let i: number = 0; i < events.length; i++) {
      const ev: CanvasTrackpadOutputEvent = events[i];
      const countBits: number = (Math.min(ev.activeCount, 15) & 0x0F) << TP_FLAG_COUNT_SHIFT;
      const flags: number =
        TP_FLAG_SURFACE |
        TP_FLAG_MULTI_TOUCH |
        countBits |
        (ev.commit ? TP_FLAG_FRAME_COMMIT : 0);
      native.sendInput(
        ev.kind,
        ev.pointerId,
        flags,
        ev.normX,
        ev.normY,
        ev.aspect,
        speedMultiplier,
        scrollWire
      );
    }
  }

  private sendTapExpressKey(slot: ExpressKeySlot): void {
    const resolved: ResolvedTapCombo = resolveExpressKeyEffectiveTap(slot, this.isMacHost());
    if (resolved.hidUsage === 0) {
      return;
    }
    const extraModUsages: Array<number> = [];
    const extraModBits: Array<number> = [];
    if ((resolved.modMask & HID_MOD_CTRL) !== 0 && (this.heldModMask & HID_MOD_CTRL) === 0) {
      extraModUsages.push(HID_KEY_LCTRL);
      extraModBits.push(HID_MOD_CTRL);
    }
    if ((resolved.modMask & HID_MOD_ALT) !== 0 && (this.heldModMask & HID_MOD_ALT) === 0) {
      extraModUsages.push(HID_KEY_LALT);
      extraModBits.push(HID_MOD_ALT);
    }
    if ((resolved.modMask & HID_MOD_SHIFT) !== 0 && (this.heldModMask & HID_MOD_SHIFT) === 0) {
      extraModUsages.push(HID_KEY_LSHIFT);
      extraModBits.push(HID_MOD_SHIFT);
    }
    if ((resolved.modMask & HID_MOD_META) !== 0 && (this.heldModMask & HID_MOD_META) === 0) {
      extraModUsages.push(HID_KEY_LMETA);
      extraModBits.push(HID_MOD_META);
    }

    let runningMask: number = this.heldModMask;
    for (let i: number = 0; i < extraModUsages.length; i++) {
      runningMask |= extraModBits[i];
      native.sendInput(KEY_KIND, 0, runningMask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, extraModUsages[i]);
    }
    native.sendInput(KEY_KIND, 0, runningMask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, resolved.hidUsage);
    native.sendInput(KEY_KIND, 0, runningMask, 0, 0, 0, 0, resolved.hidUsage);
    for (let i: number = extraModUsages.length - 1; i >= 0; i--) {
      runningMask &= ~extraModBits[i];
      native.sendInput(KEY_KIND, 0, runningMask, 0, 0, 0, 0, extraModUsages[i]);
    }
  }

  private setHoldExpressKey(slot: ExpressKeySlot, down: boolean): void {
    if (down && !this.heldSlotUsageMap.has(slot.id)) {
      const usage: number = resolveExpressKeyHoldUsage(slot, this.isMacHost());
      if (usage === 0) {
        return;
      }
      this.heldSlotUsageMap.set(slot.id, usage);
      this.recomputeHeldModMask();
      this.activeHoldKeyIds = [...this.activeHoldKeyIds, slot.id];
      native.sendInput(KEY_KIND, 0, this.heldModMask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, usage);
    } else if (!down && this.heldSlotUsageMap.has(slot.id)) {
      const usage: number = this.heldSlotUsageMap.get(slot.id) as number;
      this.heldSlotUsageMap.delete(slot.id);
      this.recomputeHeldModMask();
      this.activeHoldKeyIds = this.activeHoldKeyIds.filter((id: string) => id !== slot.id);
      native.sendInput(KEY_KIND, 0, this.heldModMask, 0, 0, 0, 0, usage);
    }
  }

  private setPenSecondaryHold(slot: ExpressKeySlot, down: boolean): void {
    const alreadyHeld: boolean = this.activeSecondaryPenIds.includes(slot.id);
    if (down && !alreadyHeld) {
      this.activeSecondaryPenIds = [...this.activeSecondaryPenIds, slot.id];
      this.penRouter.setSoftwareBarrelSecondary(true);
    } else if (!down && alreadyHeld) {
      this.activeSecondaryPenIds = this.activeSecondaryPenIds.filter((id: string) => id !== slot.id);
      this.penRouter.setSoftwareBarrelSecondary(this.activeSecondaryPenIds.length > 0);
    }
  }

  private touchPointForScrollSlop(event: TouchEvent): Array<number> {
    if (event.touches !== undefined && event.touches.length > 0) {
      const t: TouchObject = event.touches[0];
      const px: number = Number.isFinite(t.windowX) ? t.windowX : t.x;
      const py: number = Number.isFinite(t.windowY) ? t.windowY : t.y;
      return [px, py];
    }
    return [0, 0];
  }

  private handleExpressKeyTouch(slot: ExpressKeySlot, index: number, event: TouchEvent): void {
    if (event.type === TouchType.Down) {
      this.pressedSlotId = slot.id;
      this.expressTouchSlotId = slot.id;
      const pt: Array<number> = this.touchPointForScrollSlop(event);
      this.expressTouchStartX = pt[0];
      this.expressTouchStartY = pt[1];
      this.expressTouchMoved = false;
      this.expressTouchDidRepeat = false;
    } else if (event.type === TouchType.Move) {
      if (this.expressTouchSlotId === slot.id && !this.expressTouchMoved) {
        const pt: Array<number> = this.touchPointForScrollSlop(event);
        const dist: number = Math.hypot(pt[0] - this.expressTouchStartX, pt[1] - this.expressTouchStartY);
        if (dist >= this.EXPRESS_KEY_SCROLL_SLOP_VP) {
          this.expressTouchMoved = true;
          if (this.pressedSlotId === slot.id) {
            this.pressedSlotId = '';
          }
          if (this.activeTapSlotId === slot.id || this.repeatingSlotId === slot.id) {
            this.clearRepeatTimers();
          }
        }
      }
      return;
    } else if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
      if (this.pressedSlotId === slot.id) {
        this.pressedSlotId = '';
      }
    }

    if (this.editMode) {
      if (event.type === TouchType.Up && this.expressTouchSlotId === slot.id && !this.expressTouchMoved) {
        this.openEditor(index, 'none');
      }
      if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
        if (this.expressTouchSlotId === slot.id) {
          this.expressTouchSlotId = '';
          this.expressTouchMoved = false;
        }
      }
      return;
    }

    if (slot.actionType === 'key_hold') {
      if (event.type === TouchType.Down) {
        this.setHoldExpressKey(slot, true);
      } else if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
        this.setHoldExpressKey(slot, false);
      }
    } else if (slot.actionType === 'pen_secondary_hold') {
      if (event.type === TouchType.Down) {
        this.setPenSecondaryHold(slot, true);
      } else if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
        this.setPenSecondaryHold(slot, false);
      }
    } else if (slot.actionType === 'eraser_toggle') {
      if (event.type === TouchType.Down) {
        this.activeTapSlotId = slot.id;
      } else if (event.type === TouchType.Up) {
        if (this.expressTouchSlotId === slot.id && !this.expressTouchMoved) {
          this.softwareEraser = !this.softwareEraser;
          this.penRouter.setSoftwareEraser(this.softwareEraser);
        }
        if (this.activeTapSlotId === slot.id) {
          this.activeTapSlotId = '';
        }
      } else if (event.type === TouchType.Cancel) {
        if (this.activeTapSlotId === slot.id) {
          this.activeTapSlotId = '';
        }
      }
    } else if (slot.actionType === 'key_tap') {
      const scrollableSidebar: boolean = this.shouldScrollSidebarKeys();
      if (event.type === TouchType.Down) {
        this.clearRepeatTimers();
        this.activeTapSlotId = slot.id;
        if (!scrollableSidebar && slot.repeatOnHold) {
          // 非滚动侧栏中可连发按键按下即响，提升缩笔/扩笔即时手感；滚动侧栏或普通点按则在 Up / 延迟阈值后触发防误触。
          this.sendTapExpressKey(slot);
          this.expressTouchDidRepeat = true;
        }
        if (slot.repeatOnHold) {
          const targetSlotId: string = slot.id;
          this.repeatingSlotId = targetSlotId;
          this.repeatInitialTimer = setTimeout(() => {
            this.repeatInitialTimer = -1;
            if (this.isDisappeared || this.repeatingSlotId !== targetSlotId || this.expressTouchMoved) {
              return;
            }
            this.repeatPulseOn = true;
            this.expressTouchDidRepeat = true;
            this.sendTapExpressKey(slot);
            this.repeatIntervalTimer = setInterval(() => {
              if (this.isDisappeared || this.repeatingSlotId !== targetSlotId || this.expressTouchMoved) {
                this.clearRepeatTimers();
                return;
              }
              this.repeatPulseOn = !this.repeatPulseOn;
              this.sendTapExpressKey(slot);
            }, REPEAT_ON_HOLD_INTERVAL_MS);
          }, REPEAT_ON_HOLD_INITIAL_DELAY_MS);
        }
      } else if (event.type === TouchType.Up) {
        const shouldFireOnUp: boolean =
          this.expressTouchSlotId === slot.id &&
          !this.expressTouchMoved &&
          !this.expressTouchDidRepeat;
        if (this.activeTapSlotId === slot.id || this.repeatingSlotId === slot.id) {
          this.clearRepeatTimers();
        }
        if (shouldFireOnUp) {
          this.sendTapExpressKey(slot);
        }
      } else if (event.type === TouchType.Cancel) {
        if (this.activeTapSlotId === slot.id || this.repeatingSlotId === slot.id) {
          this.clearRepeatTimers();
        }
      }
    }

    if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
      if (this.expressTouchSlotId === slot.id) {
        this.expressTouchSlotId = '';
        this.expressTouchMoved = false;
        this.expressTouchDidRepeat = false;
      }
    }
  }

  private handleToolbarTouch(id: string, event: TouchEvent): void {
    if (event.type === TouchType.Down) {
      this.pressedToolbarId = id;
    } else if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
      if (this.pressedToolbarId === id) {
        this.pressedToolbarId = '';
      }
    }
  }

  private targetResolutionLabel(): string {
    if (this.targetWidthPx > 0 && this.targetHeightPx > 0) {
      return `${this.targetWidthPx}×${this.targetHeightPx}`;
    }
    return '主显示器';
  }

  private aspectRatioText(): string {
    if (this.targetWidthPx <= 0 || this.targetHeightPx <= 0) {
      return '16:10';
    }
    const w: number = Math.round(this.targetWidthPx);
    const h: number = Math.round(this.targetHeightPx);
    let a: number = w;
    let b: number = h;
    while (b !== 0) {
      const t: number = a % b;
      a = b;
      b = t;
    }
    const rw: number = Math.round(w / Math.max(1, a));
    const rh: number = Math.round(h / Math.max(1, a));
    if (rw <= 32 && rh <= 32) {
      return `${rw}:${rh}`;
    }
    return `${w}×${h}`;
  }

  private isExpressKeyActive(slot: ExpressKeySlot): boolean {
    if (this.editMode) {
      return false;
    }
    return (slot.actionType === 'eraser_toggle' && this.softwareEraser) ||
      (slot.actionType === 'key_hold' && this.activeHoldKeyIds.includes(slot.id)) ||
      (slot.actionType === 'pen_secondary_hold' && this.activeSecondaryPenIds.includes(slot.id)) ||
      (this.activeTapSlotId === slot.id);
  }

  private isExpressKeyPressed(slot: ExpressKeySlot): boolean {
    return this.pressedSlotId === slot.id;
  }

  private keycapScale(slot: ExpressKeySlot): number {
    if (this.isExpressKeyPressed(slot)) {
      if (this.repeatingSlotId === slot.id && !this.effectiveReduceMotion()) {
        return this.repeatPulseOn ? 0.94 : 0.965;
      }
      return 0.95;
    }
    if (this.isExpressKeyActive(slot)) {
      return 0.97;
    }
    return 1.0;
  }

  private keycapBackground(slot: ExpressKeySlot): string {
    const active: boolean = this.isExpressKeyActive(slot);
    const pressed: boolean = this.isExpressKeyPressed(slot);
    if (slot.actionType === 'eraser_toggle' && active) {
      return pressed ? '#A86214' : '#C26F14';
    }
    if (active) {
      return pressed ? hexWithAlpha(this.theme().primary, 0xCC) : this.theme().primary;
    }
    if (this.editMode) {
      return pressed ? hexWithAlpha(this.theme().primary, 0x36) : hexWithAlpha(this.theme().primary, 0x20);
    }
    return pressed ? this.theme().well : this.theme().cardSolid;
  }

  private keycapBorderColor(slot: ExpressKeySlot): string {
    const active: boolean = this.isExpressKeyActive(slot);
    if (slot.actionType === 'eraser_toggle' && active) {
      return '#99FBBF24';
    }
    if (active) {
      return hexWithAlpha(this.theme().primary, 0xCC);
    }
    if (this.editMode) {
      return hexWithAlpha(this.theme().primary, 0x66);
    }
    if (this.isExpressKeyPressed(slot)) {
      return this.theme().isDark ? '#26FFFFFF' : '#241B1C22';
    }
    return this.theme().border;
  }

  private slotSubLabel(slot: ExpressKeySlot): string {
    if (this.editMode) {
      return '轻点编辑';
    }
    const held: boolean = this.activeSecondaryPenIds.includes(slot.id);
    return formatExpressKeySidebarSubLabel(slot, this.isMacHost(), this.softwareEraser, held);
  }

  private expressKeyRenderKey(slot: ExpressKeySlot, index: number): string {
    const winSig: string = slot.winOverride !== undefined
      ? `${slot.winOverride.usePrimaryMod ? 1 : 0}_${slot.winOverride.modMask}_${slot.winOverride.hidUsage}`
      : 'none';
    return `${this.activeProfile().id}_${index}_${slot.id}_${slot.label}_${slot.actionType}_${slot.usePrimaryMod ? 1 : 0}_${slot.modMask}_${slot.hidUsage}_${slot.repeatOnHold ? 1 : 0}_${winSig}_${this.isMacHost() ? 1 : 0}_${this.appearanceMode}_${this.systemDark ? 1 : 0}_${this.accentPreset}_${this.customAccentHex}`;
  }

  private canAddMoreProfiles(): boolean {
    return this.expressKeysConfig.profiles.length < MAX_EXPRESS_KEY_PROFILES;
  }

  private shouldScrollSidebarKeys(): boolean {
    const count: number = this.activeProfile().keys.length;
    if (count <= 0) {
      return false;
    }
    const contentHeightVp: number = count * 52 + (count - 1) * 6;
    return this.sidebarKeysHeightVp > 0 && contentHeightVp > this.sidebarKeysHeightVp;
  }

  private frameCornerColor(): string {
    if (this.softwareEraser) {
      return '#99F59E0B';
    }
    if (this.editMode) {
      return hexWithAlpha(this.theme().primary, 0x99);
    }
    return this.forceProportions
      ? hexWithAlpha(this.theme().primary, 0x70)
      : (this.theme().isDark ? '#2EFFFFFF' : '#2E1B1C22');
  }

  @Builder
  private expressKeyButton(slot: ExpressKeySlot, index: number) {
    Stack({ alignContent: Alignment.TopEnd }) {
      Column({ space: 2 }) {
        Row({ space: 3 }) {
          Text(slot.label)
            .fontSize(11.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(
              this.isExpressKeyActive(slot)
                ? (slot.actionType === 'eraser_toggle' ? '#FFFFFF' : this.theme().onPrimary)
                : this.theme().text
            )
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .flexShrink(1)
          if (this.editMode) {
            StudioGlyph({ name: 'edit', glyphSize: 10, color: this.theme().primaryDeep })
          }
        }
        .justifyContent(FlexAlign.Center)
        .alignItems(VerticalAlign.Center)
        .width('100%')

        Text(this.slotSubLabel(slot))
          .fontSize(9.5)
          .fontFeature('"tnum" 1')
          .letterSpacing(0.2)
          .fontColor(
            this.editMode
              ? this.theme().primaryDeep
              : (this.isExpressKeyActive(slot)
                ? (slot.actionType === 'eraser_toggle' ? '#FEF3C7' : this.theme().onPrimary)
                : this.theme().text3)
          )
          .opacity(this.isExpressKeyActive(slot) && slot.actionType !== 'eraser_toggle' ? 0.85 : 1.0)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
      }
      .width('100%')
      .height('100%')
      .padding({ left: 5, right: 5 })
      .justifyContent(FlexAlign.Center)
      .alignItems(HorizontalAlign.Center)

      if (this.repeatingSlotId === slot.id) {
        Row()
          .width(5)
          .height(5)
          .borderRadius(99)
          .margin({ top: 5, right: 5 })
          .backgroundColor(this.repeatPulseOn ? this.theme().onPrimary : this.theme().primary)
          .opacity(this.repeatPulseOn ? 1.0 : 0.45)
          .hitTestBehavior(HitTestMode.None)
      }
    }
    .width('100%')
    .height(52)
    .borderRadius(10)
    .clip(true)
    .backgroundColor(this.keycapBackground(slot))
    .border({
      width: this.isExpressKeyActive(slot) || this.editMode ? 0.9 : 0.7,
      color: this.keycapBorderColor(slot)
    })
    .shadow(
      this.isExpressKeyActive(slot)
        ? {
            radius: 10,
            color: slot.actionType === 'eraser_toggle' ? '#40F59E0B' : hexWithAlpha(this.theme().primary, 0x40),
            offsetX: 0,
            offsetY: 2
          }
        : { radius: 0, color: Color.Transparent, offsetX: 0, offsetY: 0 }
    )
    .scale({ x: this.keycapScale(slot), y: this.keycapScale(slot) })
    .animation(responsiveSpringAnimateParam(this.effectiveReduceMotion(), 0.16, 0.90))
    .onTouch((event: TouchEvent) => {
      this.handleExpressKeyTouch(slot, index, event);
    })
  }

  @Builder
  private expressKeysSidebar() {
    Column({ space: 6 }) {
      // Top active profile capsule
      Button({ type: ButtonType.Normal }) {
        Row({ space: 3 }) {
          Text(this.activeProfile().name)
            .fontSize(10.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.profilePopoverOpen ? this.theme().primaryDeep : this.theme().text)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .layoutWeight(1)
            .textAlign(TextAlign.Center)
          StudioGlyph({
            name: 'chevron-down',
            glyphSize: 10.5,
            color: this.profilePopoverOpen ? this.theme().primaryDeep : this.theme().text3
          })
            .rotate({ angle: this.profilePopoverOpen ? 180 : 0 })
            .animation(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.24, 1.0))
        }
        .width('100%')
        .padding({ left: 7, right: 6 })
        .alignItems(VerticalAlign.Center)
      }
      .width('100%')
      .height(31)
      .borderRadius(10)
      .clip(true)
      .backgroundColor(this.profilePopoverOpen ? this.theme().primarySoft : this.theme().well)
      .border({
        width: 0.7,
        color: this.profilePopoverOpen ? hexWithAlpha(this.theme().primary, 0x66) : this.theme().border
      })
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
      .onClick(() => {
        this.releaseTransientExpressInputs();
        this.resetCanvasGestures(true);
        this.profilePopoverOpen = !this.profilePopoverOpen;
      })

      // Fixed-height (52 vp) top-aligned ExpressKeys slot list inside unified Scroll container
      Scroll() {
        Column({ space: 6 }) {
          ForEach(
            this.activeProfile().keys,
            (slot: ExpressKeySlot, index: number) => {
              this.expressKeyButton(slot, index)
            },
            (slot: ExpressKeySlot, index: number) => this.expressKeyRenderKey(slot, index)
          )
        }
        .width('100%')
      }
      .width('100%')
      .layoutWeight(1)
      .align(Alignment.Top)
      .edgeEffect(EdgeEffect.Spring)
      .scrollBar(BarState.Off)
      .onAreaChange((_oldVal: Area, newVal: Area) => {
        const h: number = Number(newVal.height);
        if (Number.isFinite(h) && h > 0) {
          this.sidebarKeysHeightVp = h;
        }
      })

      // Sidebar Footer: Edit Mode toggle + Customizer button
      Row({ space: 4 }) {
        Button({ type: ButtonType.Normal }) {
          Text(this.editMode ? '完成' : '编辑')
            .fontSize(10.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.editMode ? this.theme().onPrimary : this.theme().text2)
            .maxLines(1)
        }
        .layoutWeight(1)
        .height(29)
        .borderRadius(10)
        .clip(true)
        .backgroundColor(this.editMode ? this.theme().primary : this.theme().well)
        .border({ width: 0.7, color: this.editMode ? this.theme().primary : this.theme().border })
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => {
          this.releaseTransientExpressInputs();
          this.profilePopoverOpen = false;
          this.editMode = !this.editMode;
        })

        Button({ type: ButtonType.Normal }) {
          StudioGlyph({ name: 'settings', glyphSize: 13.5, color: this.theme().text2 })
        }
        .width(30)
        .height(29)
        .borderRadius(10)
        .clip(true)
        .backgroundColor(this.theme().well)
        .border({ width: 0.7, color: this.theme().border })
        .accessibilityText('自定义快捷键方案')
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => this.openEditor(0, 'none'))
      }
      .width('100%')
    }
    .width(88)
    .height('100%')
    .padding(6)
    .borderRadius(16)
    .clip(true)
    .backgroundColor(hexWithAlpha(this.theme().card, 0xE6))
    .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
      colorMode: this.theme().isDark ? ThemeColorMode.DARK : ThemeColorMode.LIGHT,
      adaptiveColor: AdaptiveColor.DEFAULT,
      scale: 0.85
    })
    .border({ width: 0.8, color: this.theme().border })
    .transition(sidebarEdgeTransition(this.effectiveReduceMotion(), this.expressKeysOnRight))
  }

  @Builder
  private plusIcon() {
    Stack({ alignContent: Alignment.Center }) {
      Row()
        .width(10)
        .height(1.5)
        .borderRadius(1)
        .backgroundColor(this.canAddMoreProfiles() ? this.theme().onPrimary : this.theme().text3)
      Column()
        .width(1.5)
        .height(10)
        .borderRadius(1)
        .backgroundColor(this.canAddMoreProfiles() ? this.theme().onPrimary : this.theme().text3)
    }
    .width(13)
    .height(13)
    .hitTestBehavior(HitTestMode.None)
  }

  @Builder
  private profileQuickPopover() {
    Stack({ alignContent: this.expressKeysOnRight ? Alignment.TopEnd : Alignment.TopStart }) {
      // Transparent click-away backdrop
      Row()
        .width('100%')
        .height('100%')
        .backgroundColor('#01000000')
        .hitTestBehavior(HitTestMode.Block)
        .onHover(() => {})
        .onClick(() => {
          this.profilePopoverOpen = false;
        })

      Column({ space: 4 }) {
        Row() {
          Text('快捷键场景')
            .fontSize(11)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text2)
          Blank()
          Text(`${this.expressKeysConfig.profiles.length}/${MAX_EXPRESS_KEY_PROFILES}`)
            .fontSize(10)
            .fontFeature('"tnum" 1')
            .fontColor(this.theme().text3)
        }
        .width('100%')
        .padding({ left: 8, right: 8, top: 4, bottom: 4 })

        ForEach(this.expressKeysConfig.profiles, (profile: ExpressKeyProfile) => {
          Button({ type: ButtonType.Normal }) {
            Row({ space: 8 }) {
              Text(profile.name)
                .fontSize(12.5)
                .fontWeight(profile.id === this.expressKeysConfig.activeProfileId ? FontWeight.Medium : FontWeight.Normal)
                .fontColor(profile.id === this.expressKeysConfig.activeProfileId ? this.theme().primaryDeep : this.theme().text)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
                .layoutWeight(1)
                .textAlign(TextAlign.Start)

              Text(`${profile.keys.length}键`)
                .fontSize(10)
                .fontFeature('"tnum" 1')
                .fontColor(profile.id === this.expressKeysConfig.activeProfileId ? this.theme().primaryDeep : this.theme().text3)

              if (profile.id === this.expressKeysConfig.activeProfileId) {
                StudioGlyph({ name: 'check', glyphSize: 13, color: this.theme().primaryDeep })
              }
            }
            .width('100%')
            .padding({ left: 8, right: 8 })
            .alignItems(VerticalAlign.Center)
          }
          .width('100%')
          .height(34)
          .borderRadius(9)
          .backgroundColor(profile.id === this.expressKeysConfig.activeProfileId ? this.theme().primarySoft : Color.Transparent)
          .border({
            width: profile.id === this.expressKeysConfig.activeProfileId ? 0.7 : 0,
            color: hexWithAlpha(this.theme().primary, 0x55)
          })
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
          .onClick(() => this.selectProfileById(profile.id))
        }, (profile: ExpressKeyProfile) => `${profile.id}_${profile.name}_${profile.keys.length}_${profile.id === this.expressKeysConfig.activeProfileId ? 1 : 0}_${this.appearanceMode}_${this.systemDark ? 1 : 0}_${this.accentPreset}_${this.customAccentHex}`)

        Divider().color(this.theme().divider).strokeWidth(0.6).margin({ top: 3, bottom: 3 })

        // Quick "+ 新增场景" entry
        Button({ type: ButtonType.Normal }) {
          Row({ space: 7 }) {
            this.plusIcon()
            Text(
              this.expressKeysConfig.profiles.length < MAX_EXPRESS_KEY_PROFILES
                ? '新增场景…'
                : `已达上限 (${MAX_EXPRESS_KEY_PROFILES}/${MAX_EXPRESS_KEY_PROFILES})`
            )
              .fontSize(12)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.expressKeysConfig.profiles.length < MAX_EXPRESS_KEY_PROFILES ? this.theme().onPrimary : this.theme().text3)
              .layoutWeight(1)
              .textAlign(TextAlign.Start)
          }
          .width('100%')
          .padding({ left: 8, right: 8 })
          .alignItems(VerticalAlign.Center)
        }
        .width('100%')
        .height(34)
        .borderRadius(9)
        .backgroundColor(this.expressKeysConfig.profiles.length < MAX_EXPRESS_KEY_PROFILES ? this.theme().primary : this.theme().well)
        .border({
          width: 0.7,
          color: this.expressKeysConfig.profiles.length < MAX_EXPRESS_KEY_PROFILES ? this.theme().primary : this.theme().border
        })
        .enabled(this.expressKeysConfig.profiles.length < MAX_EXPRESS_KEY_PROFILES)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
        .onClick(() => this.openEditor(0, 'new_profile'))

        Button({ type: ButtonType.Normal }) {
          Row({ space: 7 }) {
            StudioGlyph({ name: 'edit', glyphSize: 13, color: this.theme().primaryDeep })
            Text('管理与编辑按键…')
              .fontSize(12)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().primaryDeep)
              .layoutWeight(1)
              .textAlign(TextAlign.Start)
          }
          .width('100%')
          .padding({ left: 8, right: 8 })
          .alignItems(VerticalAlign.Center)
        }
        .width('100%')
        .height(34)
        .borderRadius(9)
        .backgroundColor(Color.Transparent)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
        .onClick(() => this.openEditor(0, 'none'))
      }
      .width(228)
      .padding(7)
      .margin({
        top: this.padTop + 44,
        left: this.expressKeysOnRight ? 0 : (this.padLeft + 96),
        right: this.expressKeysOnRight ? (this.padRight + 96) : 0
      })
      .borderRadius(15)
      .backgroundColor(hexWithAlpha(this.theme().cardSolid, 0xF0))
      .backgroundBlurStyle(BlurStyle.BACKGROUND_REGULAR, {
        colorMode: this.theme().isDark ? ThemeColorMode.DARK : ThemeColorMode.LIGHT,
        adaptiveColor: AdaptiveColor.DEFAULT,
        scale: 0.9
      })
      .border({ width: 0.8, color: this.theme().border })
      .shadow({ radius: 28, color: '#66000000', offsetX: 0, offsetY: 12 })
      .transition(
        anchoredPopoverTransition(
          this.effectiveReduceMotion(),
          this.expressKeysOnRight ? '100%' : '0%',
          '0%',
          this.expressKeysOnRight ? 8 : -8,
          -4
        )
      )
      .onHover(() => {})
      .onClick(() => {})
    }
    .width('100%')
    .height('100%')
  }

  @Builder
  private topToolbar() {
    Row({ space: 8 }) {
      // Left Navigation + Target Status Capsule
      Row({ space: 8 }) {
        Button({ type: ButtonType.Normal }) {
          Row({ space: 4 }) {
            StudioGlyph({ name: 'back', glyphSize: 13.5, color: this.theme().text })
            Text('退出')
              .fontSize(12)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().text)
          }
        }
        .height(28)
        .padding({ left: 8, right: 9 })
        .borderRadius(14)
        .clip(true)
        .backgroundColor(this.pressedToolbarId === 'exit' ? this.theme().well : Color.Transparent)
        .scale({
          x: this.pressedToolbarId === 'exit' ? 0.96 : 1,
          y: this.pressedToolbarId === 'exit' ? 0.96 : 1
        })
        .animation(responsiveSpringAnimateParam(this.effectiveReduceMotion(), 0.18, 0.92))
        .onTouch((event: TouchEvent) => this.handleToolbarTouch('exit', event))
        .onClick(() => {
          this.releaseAllInputs();
          this.onReturnHome();
        })

        Row()
          .width(0.8)
          .height(14)
          .backgroundColor(this.theme().divider)

        Row({ space: 6 }) {
          Row()
            .width(6)
            .height(6)
            .borderRadius(99)
            .backgroundColor(this.softwareEraser ? '#F59E0B' : this.theme().primary)
            .animation(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.28, 1.0))

          Text(this.hostName)
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .constraintSize({ maxWidth: 160 })

          Text(this.targetResolutionLabel())
            .fontSize(10.5)
            .fontFeature('"tnum" 1')
            .fontColor(this.theme().text2)
            .padding({ left: 6, right: 6, top: 2, bottom: 2 })
            .borderRadius(10)
            .clip(true)
            .backgroundColor(this.theme().well)
        }
        .alignItems(VerticalAlign.Center)
        .padding({ right: 4 })
      }
      .height(36)
      .padding({ left: 4, right: 8 })
      .borderRadius(18)
      .clip(true)
      .backgroundColor(hexWithAlpha(this.theme().card, 0xE6))
      .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
        colorMode: this.theme().isDark ? ThemeColorMode.DARK : ThemeColorMode.LIGHT,
        adaptiveColor: AdaptiveColor.DEFAULT,
        scale: 0.85
      })
      .border({ width: 0.8, color: this.theme().border })
      .flexShrink(1)
      .alignItems(VerticalAlign.Center)

      Blank()

      // Right Segmented & Action Controls Cluster (scrollable on narrow portrait tablets)
      Scroll() {
        Row({ space: 8 }) {
          // Mapping Mode Segmented Control: 等比 | 铺满
          Row({ space: 2 }) {
            Button({ type: ButtonType.Normal }) {
              Text('等比')
                .fontSize(11.5)
                .fontWeight(this.forceProportions ? FontWeight.Medium : FontWeight.Normal)
                .fontColor(this.forceProportions ? this.theme().onPrimary : this.theme().text2)
                .maxLines(1)
            }
            .height(28)
            .padding({ left: 10, right: 10 })
            .borderRadius(14)
            .clip(true)
            .backgroundColor(this.forceProportions ? this.theme().primary : Color.Transparent)
            .scale({
              x: this.pressedToolbarId === 'prop_on' ? 0.96 : 1,
              y: this.pressedToolbarId === 'prop_on' ? 0.96 : 1
            })
            .animation(responsiveSpringAnimateParam(this.effectiveReduceMotion(), 0.20, 0.92))
            .onTouch((event: TouchEvent) => this.handleToolbarTouch('prop_on', event))
            .onClick(() => {
              if (!this.forceProportions) {
                this.getUIContext().animateTo(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.32, 1.0), () => {
                  this.forceProportions = true;
                });
              }
            })

            Button({ type: ButtonType.Normal }) {
              Text('铺满')
                .fontSize(11.5)
                .fontWeight(!this.forceProportions ? FontWeight.Medium : FontWeight.Normal)
                .fontColor(!this.forceProportions ? this.theme().onPrimary : this.theme().text2)
                .maxLines(1)
            }
            .height(28)
            .padding({ left: 10, right: 10 })
            .borderRadius(14)
            .clip(true)
            .backgroundColor(!this.forceProportions ? this.theme().primary : Color.Transparent)
            .scale({
              x: this.pressedToolbarId === 'prop_off' ? 0.96 : 1,
              y: this.pressedToolbarId === 'prop_off' ? 0.96 : 1
            })
            .animation(responsiveSpringAnimateParam(this.effectiveReduceMotion(), 0.20, 0.92))
            .onTouch((event: TouchEvent) => this.handleToolbarTouch('prop_off', event))
            .onClick(() => {
              if (this.forceProportions) {
                this.getUIContext().animateTo(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.32, 1.0), () => {
                  this.forceProportions = false;
                });
              }
            })
          }
          .height(36)
          .padding(4)
          .borderRadius(18)
          .clip(true)
          .backgroundColor(hexWithAlpha(this.theme().card, 0xE6))
          .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
            colorMode: this.theme().isDark ? ThemeColorMode.DARK : ThemeColorMode.LIGHT,
            adaptiveColor: AdaptiveColor.DEFAULT,
            scale: 0.85
          })
          .border({ width: 0.8, color: this.theme().border })
          .flexShrink(0)
          .alignItems(VerticalAlign.Center)

          // Pressure Curve Button Capsule (Row container avoids Button.Normal blur radius clipping bug)
          Row({ space: 5 }) {
            Row()
              .width(6)
              .height(6)
              .borderRadius(99)
              .backgroundColor(this.pressureCurveConfig.mode === 'linear' ? this.theme().text3 : this.theme().primary)
            Text(`压感 · ${pressureCurveModeLabel(this.pressureCurveConfig.mode)}`)
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.pressureCurveConfig.mode === 'linear' ? this.theme().text2 : this.theme().primaryDeep)
              .maxLines(1)
          }
          .height(36)
          .padding({ left: 11, right: 12 })
          .borderRadius(18)
          .clip(true)
          .backgroundColor(
            this.pressedToolbarId === 'pressure'
              ? this.theme().well
              : (this.pressureCurveConfig.mode === 'linear' ? hexWithAlpha(this.theme().card, 0xE6) : this.theme().primarySoft)
          )
          .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
            colorMode: this.theme().isDark ? ThemeColorMode.DARK : ThemeColorMode.LIGHT,
            adaptiveColor: AdaptiveColor.DEFAULT,
            scale: 0.85
          })
          .border({
            width: 0.8,
            color: this.pressureCurveConfig.mode === 'linear' ? this.theme().border : hexWithAlpha(this.theme().primary, 0x66)
          })
          .alignItems(VerticalAlign.Center)
          .flexShrink(0)
          .scale({
            x: this.pressedToolbarId === 'pressure' ? 0.96 : 1,
            y: this.pressedToolbarId === 'pressure' ? 0.96 : 1
          })
          .animation(responsiveSpringAnimateParam(this.effectiveReduceMotion(), 0.18, 0.92))
          .accessibilityText(`压感曲线：${pressureCurveModeLabel(this.pressureCurveConfig.mode)}`)
          .onTouch((event: TouchEvent) => this.handleToolbarTouch('pressure', event))
          .onClick(() => this.openPressureModal())

          // Canvas Gestures Quick Toggle Capsule
          Row({ space: 5 }) {
            Row()
              .width(6)
              .height(6)
              .borderRadius(99)
              .backgroundColor(this.canvasGesturesEnabled ? this.theme().primary : this.theme().text3)
            Text(this.canvasGesturesEnabled ? '手势 · 开' : '手势 · 关')
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.canvasGesturesEnabled ? this.theme().primaryDeep : this.theme().text2)
              .maxLines(1)
          }
          .height(36)
          .padding({ left: 11, right: 12 })
          .borderRadius(18)
          .clip(true)
          .backgroundColor(
            this.pressedToolbarId === 'gesture'
              ? this.theme().well
              : (this.canvasGesturesEnabled ? this.theme().primarySoft : hexWithAlpha(this.theme().card, 0xE6))
          )
          .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
            colorMode: this.theme().isDark ? ThemeColorMode.DARK : ThemeColorMode.LIGHT,
            adaptiveColor: AdaptiveColor.DEFAULT,
            scale: 0.85
          })
          .border({
            width: 0.8,
            color: this.canvasGesturesEnabled ? hexWithAlpha(this.theme().primary, 0x66) : this.theme().border
          })
          .alignItems(VerticalAlign.Center)
          .flexShrink(0)
          .scale({
            x: this.pressedToolbarId === 'gesture' ? 0.96 : 1,
            y: this.pressedToolbarId === 'gesture' ? 0.96 : 1
          })
          .animation(responsiveSpringAnimateParam(this.effectiveReduceMotion(), 0.18, 0.92))
          .accessibilityText(this.canvasGesturesEnabled ? '关闭画布双指手势' : '开启画布双指手势')
          .onTouch((event: TouchEvent) => this.handleToolbarTouch('gesture', event))
          .onClick(() => {
            this.canvasGesturesEnabled = !this.canvasGesturesEnabled;
            this.syncCanvasGestureConfig();
            this.showGestureToast(this.canvasGesturesEnabled ? '画布双指手势已开启' : '画布双指手势已关闭');
          })

          // ExpressKeys Toolbar Capsule (Side + Collapse + Customize)
          Row({ space: 2 }) {
            Button({ type: ButtonType.Normal }) {
              Text(this.expressKeysOnRight ? '栏·右' : '栏·左')
                .fontSize(11.5)
                .fontColor(this.theme().text2)
                .maxLines(1)
            }
            .height(28)
            .padding({ left: 10, right: 10 })
            .borderRadius(14)
            .clip(true)
            .backgroundColor(this.pressedToolbarId === 'side' ? this.theme().well : Color.Transparent)
            .scale({
              x: this.pressedToolbarId === 'side' ? 0.96 : 1,
              y: this.pressedToolbarId === 'side' ? 0.96 : 1
            })
            .animation(responsiveSpringAnimateParam(this.effectiveReduceMotion(), 0.18, 0.92))
            .onTouch((event: TouchEvent) => this.handleToolbarTouch('side', event))
            .onClick(() => {
              this.releaseTransientExpressInputs();
              this.profilePopoverOpen = false;
              this.getUIContext().animateTo(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.32, 1.0), () => {
                this.expressKeysOnRight = !this.expressKeysOnRight;
              });
            })

            Button({ type: ButtonType.Normal }) {
              Text(this.expressKeysCollapsed ? '展开按键' : '收起')
                .fontSize(11.5)
                .fontColor(this.expressKeysCollapsed ? this.theme().primaryDeep : this.theme().text2)
                .maxLines(1)
            }
            .height(28)
            .padding({ left: 10, right: 10 })
            .borderRadius(14)
            .clip(true)
            .backgroundColor(
              this.pressedToolbarId === 'collapse'
                ? this.theme().well
                : (this.expressKeysCollapsed ? this.theme().primarySoft : Color.Transparent)
            )
            .scale({
              x: this.pressedToolbarId === 'collapse' ? 0.96 : 1,
              y: this.pressedToolbarId === 'collapse' ? 0.96 : 1
            })
            .animation(responsiveSpringAnimateParam(this.effectiveReduceMotion(), 0.18, 0.92))
            .onTouch((event: TouchEvent) => this.handleToolbarTouch('collapse', event))
            .onClick(() => {
              this.releaseTransientExpressInputs();
              this.profilePopoverOpen = false;
              this.getUIContext().animateTo(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.32, 1.0), () => {
                this.expressKeysCollapsed = !this.expressKeysCollapsed;
              });
            })

            Button({ type: ButtonType.Normal }) {
              Row({ space: 4 }) {
                StudioGlyph({ name: 'settings', glyphSize: 12.5, color: this.theme().primaryDeep })
                Text('自定义')
                  .fontSize(11.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.theme().primaryDeep)
                  .maxLines(1)
              }
            }
            .height(28)
            .padding({ left: 10, right: 10 })
            .borderRadius(14)
            .clip(true)
            .backgroundColor(this.pressedToolbarId === 'customize' ? this.theme().well : Color.Transparent)
            .scale({
              x: this.pressedToolbarId === 'customize' ? 0.96 : 1,
              y: this.pressedToolbarId === 'customize' ? 0.96 : 1
            })
            .animation(responsiveSpringAnimateParam(this.effectiveReduceMotion(), 0.18, 0.92))
            .onTouch((event: TouchEvent) => this.handleToolbarTouch('customize', event))
            .onClick(() => this.openEditor(0, 'none'))
          }
          .height(36)
          .padding(4)
          .borderRadius(18)
          .clip(true)
          .backgroundColor(hexWithAlpha(this.theme().card, 0xE6))
          .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
            colorMode: this.theme().isDark ? ThemeColorMode.DARK : ThemeColorMode.LIGHT,
            adaptiveColor: AdaptiveColor.DEFAULT,
            scale: 0.85
          })
          .border({ width: 0.8, color: this.theme().border })
          .flexShrink(0)
          .alignItems(VerticalAlign.Center)

          // Switch Back to Display Mode
          Row({ space: 5 }) {
            StudioGlyph({ name: 'display', glyphSize: 13.5, color: this.theme().onPrimary })
            Text('切回副屏')
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().onPrimary)
              .maxLines(1)
          }
          .height(36)
          .padding({ left: 12, right: 13 })
          .borderRadius(18)
          .clip(true)
          .backgroundColor(this.pressedToolbarId === 'display' ? hexWithAlpha(this.theme().primary, 0xCC) : this.theme().primary)
          .border({ width: 0.6, color: this.theme().primary })
          .alignItems(VerticalAlign.Center)
          .flexShrink(0)
          .scale({
            x: this.pressedToolbarId === 'display' ? 0.96 : 1,
            y: this.pressedToolbarId === 'display' ? 0.96 : 1
          })
          .animation(responsiveSpringAnimateParam(this.effectiveReduceMotion(), 0.18, 0.92))
          .accessibilityText('切回副屏')
          .onTouch((event: TouchEvent) => this.handleToolbarTouch('display', event))
          .onClick(() => {
            this.releaseAllInputs();
            this.onSwitchToDisplay();
          })
        }
        .alignItems(VerticalAlign.Center)
      }
      .scrollable(ScrollDirection.Horizontal)
      .scrollBar(BarState.Off)
      .flexShrink(1)
    }
    .width('100%')
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private cornerRegistrationBrackets() {
    Stack({ alignContent: Alignment.TopStart }) {
      // Top-left L bracket
      Row()
        .width(14)
        .height(14)
        .position({ x: 8, y: 8 })
        .border({
          width: { left: 1.5, top: 1.5, right: 0, bottom: 0 },
          color: this.frameCornerColor(),
          radius: { topLeft: 4 }
        })
        .hitTestBehavior(HitTestMode.None)

      // Top-right L bracket
      Row()
        .width(14)
        .height(14)
        .position({ x: Math.max(8, this.activeSurfaceRect().widthVp - 22), y: 8 })
        .border({
          width: { right: 1.5, top: 1.5, left: 0, bottom: 0 },
          color: this.frameCornerColor(),
          radius: { topRight: 4 }
        })
        .hitTestBehavior(HitTestMode.None)

      // Bottom-left L bracket
      Row()
        .width(14)
        .height(14)
        .position({ x: 8, y: Math.max(8, this.activeSurfaceRect().heightVp - 22) })
        .border({
          width: { left: 1.5, bottom: 1.5, right: 0, top: 0 },
          color: this.frameCornerColor(),
          radius: { bottomLeft: 4 }
        })
        .hitTestBehavior(HitTestMode.None)

      // Bottom-right L bracket
      Row()
        .width(14)
        .height(14)
        .position({
          x: Math.max(8, this.activeSurfaceRect().widthVp - 22),
          y: Math.max(8, this.activeSurfaceRect().heightVp - 22)
        })
        .border({
          width: { right: 1.5, bottom: 1.5, left: 0, top: 0 },
          color: this.frameCornerColor(),
          radius: { bottomRight: 4 }
        })
        .hitTestBehavior(HitTestMode.None)
    }
    .width('100%')
    .height('100%')
    .hitTestBehavior(HitTestMode.None)
  }

  @Builder
  private drawingSurface() {
    Stack({ alignContent: Alignment.TopStart }) {
      // Minimalist centered active mapping surface with spring interpolation
      Stack({ alignContent: Alignment.Bottom }) {
        this.cornerRegistrationBrackets()

        Text(
          this.editMode
            ? '快捷键编辑模式已开启 · 轻触侧栏按键可直接修改，点「完成」恢复绘画'
            : (this.softwareEraser
              ? '软橡皮已开启 · 再次轻触橡皮按键切回画笔'
              : (this.forceProportions
                ? `${this.aspectRatioText()} · 等比映射`
                : '铺满画布'))
        )
          .fontSize(10.5)
          .fontFeature('"tnum" 1')
          .letterSpacing(0.3)
          .fontColor(
            this.editMode
              ? this.theme().primaryDeep
              : (this.softwareEraser ? '#E5A93B' : this.theme().text3)
          )
          .margin({ bottom: 10 })
          .hitTestBehavior(HitTestMode.None)
      }
      .width(this.activeSurfaceRect().widthVp)
      .height(this.activeSurfaceRect().heightVp)
      .margin({
        left: this.activeSurfaceRect().leftVp,
        top: this.activeSurfaceRect().topVp
      })
      .borderRadius(14)
      .backgroundColor(this.softwareEraser
        ? (this.theme().isDark ? '#1A1610' : '#FFFBEB')
        : this.theme().card)
      .border({
        width: 0.8,
        color: this.softwareEraser
          ? '#66F59E0B'
          : (this.editMode ? hexWithAlpha(this.theme().primary, 0x66) : this.theme().border)
      })
      .animation(this.surfaceLayoutReady ? uiSpringAnimateParam(this.effectiveReduceMotion(), 0.32, 1.0) : undefined)

      // Zero-latency stylus hover/contact reticle (strictly no position animation)
      if (this.penFeedback.active) {
        Stack({ alignContent: Alignment.Center }) {
          Row()
            .width(this.penFeedback.inContact ? (26 + this.penFeedback.pressure * 20) : 24)
            .height(this.penFeedback.inContact ? (26 + this.penFeedback.pressure * 20) : 24)
            .borderRadius(99)
            .backgroundColor(
              this.penFeedback.inContact
                ? (this.penFeedback.eraser ? '#26F59E0B' : hexWithAlpha(this.theme().primary, 0x26))
                : (this.penFeedback.eraser ? '#12F59E0B' : hexWithAlpha(this.theme().primary, 0x14))
            )
            .border({
              width: 0.7,
              color: this.penFeedback.eraser ? '#55FBBF24' : hexWithAlpha(this.theme().primary, 0x55)
            })

          Row()
            .width(this.penFeedback.inContact ? (7 + this.penFeedback.pressure * 7) : 7)
            .height(this.penFeedback.inContact ? (7 + this.penFeedback.pressure * 7) : 7)
            .borderRadius(99)
            .backgroundColor(
              this.penFeedback.inContact
                ? (this.penFeedback.eraser ? '#FBBF24' : this.theme().primary)
                : hexWithAlpha(this.theme().primary, 0x55)
            )
            .border({
              width: 1,
              color: this.penFeedback.eraser ? '#FCD34D' : this.theme().primaryDeep
            })
        }
        .width(48)
        .height(48)
        .position({
          x: this.penFeedback.xVp - 24,
          y: this.penFeedback.yVp - 24
        })
        .hitTestBehavior(HitTestMode.None)
      }
    }
    .layoutWeight(1)
    .height('100%')
    .borderRadius(16)
    .backgroundColor(this.theme().well)
    .border({ width: 0.8, color: this.theme().border })
    .onAreaChange((_oldVal: Area, newVal: Area) => {
      const w: number = Number(newVal.width);
      const h: number = Number(newVal.height);
      if (Number.isFinite(w) && w > 0 && Number.isFinite(h) && h > 0) {
        this.canvasWidthVp = w;
        this.canvasHeightVp = h;
        if (!this.surfaceLayoutReady) {
          this.surfaceLayoutReady = true;
        }
      }
    })
    .onTouch((event: TouchEvent) => {
      if (this.pressureModalOpen || this.editorOpen || this.profilePopoverOpen) {
        if (!this.gestureRecognizer.isIdle()) {
          this.resetCanvasGestures(true);
        }
        return;
      }
      if (isStylusSourceTool(event.sourceTool)) {
        this.penRouter.handleTouchEvent(
          event,
          this.activeSurfaceRect(),
          true,
          (fb: PenVisualFeedback) => {
            this.penFeedback = fb;
          }
        );
        this.gestureRecognizer.recordStylusActivity(
          Date.now(),
          this.penRouter.getLastNormX(),
          this.penRouter.getLastNormY()
        );
        if (this.penRouter.isPenDown()) {
          this.gestureRecognizer.notifyPenTipDown(this.gestureListener);
        }
        return;
      }
      this.penRouter.noteNonStylusTouchEvent(event);
      this.syncCanvasGestureConfig();
      const pointers: Array<CanvasPointerInput> = buildCanvasPointerInputs(event, this.penRouter.getActiveStylusTouchId());
      this.gestureRecognizer.processTouchFrame(
        Date.now(),
        this.canvasWidthVp,
        this.canvasHeightVp,
        pointers,
        true,
        this.penRouter.isPenInRange(),
        this.penRouter.isPenDown(),
        this.penRouter.getLastPenInactiveAtMs(),
        event.type === TouchType.Cancel,
        this.gestureListener
      );
    })
    .onHover((isHover: boolean, event: HoverEvent) => {
      if (this.pressureModalOpen || this.editorOpen || this.profilePopoverOpen) {
        return;
      }
      this.penRouter.handleHover(
        isHover,
        event,
        this.activeSurfaceRect(),
        true,
        (fb: PenVisualFeedback) => {
          this.penFeedback = fb;
        }
      );
    })
    .onHoverMove((event: HoverEvent) => {
      if (this.pressureModalOpen || this.editorOpen || this.profilePopoverOpen) {
        return;
      }
      if (this.gestureRecognizer.isActiveTrackpadPanPinch()) {
        return;
      }
      this.penRouter.handleHoverMove(
        event,
        this.activeSurfaceRect(),
        true,
        (fb: PenVisualFeedback) => {
          this.penFeedback = fb;
        }
      );
    })
  }

  build() {
    Stack({ alignContent: Alignment.TopStart }) {
      Column({ space: 8 }) {
        this.topToolbar()

        Row({ space: 10 }) {
          if (!this.expressKeysCollapsed && !this.expressKeysOnRight) {
            this.expressKeysSidebar()
          }
          this.drawingSurface()
          if (!this.expressKeysCollapsed && this.expressKeysOnRight) {
            this.expressKeysSidebar()
          }
        }
        .width('100%')
        .layoutWeight(1)
      }
      .width('100%')
      .height('100%')
      .padding({
        left: this.padLeft,
        right: this.padRight,
        top: this.padTop,
        bottom: this.padBottom
      })
      .backgroundColor(this.theme().bg)

      if (this.profilePopoverOpen && !this.expressKeysCollapsed && !this.editorOpen && !this.pressureModalOpen) {
        this.profileQuickPopover()
      }

      if (this.gestureToastVisible && this.gestureToastText.length > 0) {
        Row({ space: 7 }) {
          Row()
            .width(6)
            .height(6)
            .borderRadius(99)
            .backgroundColor(this.theme().primary)
          Text(this.gestureToastText)
            .fontSize(12.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text)
            .maxLines(1)
        }
        .padding({ left: 13, right: 14, top: 8, bottom: 8 })
        .borderRadius(14)
        .backgroundColor(hexWithAlpha(this.theme().cardSolid, 0xEE))
        .backgroundBlurStyle(BlurStyle.BACKGROUND_THICK, {
          colorMode: this.theme().isDark ? ThemeColorMode.DARK : ThemeColorMode.LIGHT,
          adaptiveColor: AdaptiveColor.DEFAULT,
          scale: 0.9
        })
        .border({ width: 0.8, color: this.theme().border })
        .shadow({ radius: 16, color: '#40000000', offsetX: 0, offsetY: 6 })
        .position({ x: '50%', y: this.padTop + 48 })
        .markAnchor({ x: '50%', y: 0 })
        .hitTestBehavior(HitTestMode.None)
        .zIndex(8)
      }

      if (this.editorOpen) {
        ExpressKeysEditorModal({
          config: this.expressKeysConfig,
          isMac: this.isMacHost(),
          initialSlotIndex: this.editorInitialSlotIndex,
          initialAction: this.editorInitialAction,
          onChangeConfig: (next: ExpressKeysConfig) => {
            this.applyExpressKeysConfig(next);
          },
          onClose: () => {
            this.editorOpen = false;
            this.editorInitialAction = 'none';
            this.notifyModalOpenState();
          }
        })
          .width('100%')
          .height('100%')
          .zIndex(10)
      }

      if (this.pressureModalOpen) {
        PressureCurveModal({
          config: this.pressureCurveConfig,
          onChangeConfig: (next: PressureCurveConfig) => {
            this.applyPressureCurveConfig(next);
          },
          onClose: () => {
            this.pressureModalOpen = false;
            this.notifyModalOpenState();
          }
        })
          .width('100%')
          .height('100%')
          .zIndex(11)
      }
    }
    .width('100%')
    .height('100%')
  }
}
