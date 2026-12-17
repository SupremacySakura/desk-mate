import native from 'libdeskmate_device.so';
import { vibrator } from '@kit.SensorServiceKit';
import {
  panelExpandTransition,
  REDUCE_MOTION_STORAGE_KEY,
  uiSpringAnimateParam
} from '../deskmate/Motion';
import {
  ACCENT_PRESET_STORAGE_KEY,
  APPEARANCE_MODE_STORAGE_KEY,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  OinkPalette,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY,
  USER_REDUCE_MOTION_STORAGE_KEY
} from '../deskmate/ThemeTokens';
import {
  buildLaptopKeyboardRows,
  HID_FLAG_CONSUMER_PAGE,
  HID_FLAG_KEY_DOWN,
  HID_FLAG_RELEASE_ALL,
  HID_MOD_ALT,
  HID_MOD_CTRL,
  HID_MOD_META,
  HID_MOD_SHIFT,
  HID_USAGE_FN,
  KEY_KIND,
  KeyboardKeyDef,
  KeyboardOsLayout,
  resolveFnComboUsage,
  TP_FLAG_BUTTON_EVENT,
  TP_FLAG_COUNT_SHIFT,
  TP_FLAG_FRAME_COMMIT,
  TP_FLAG_MULTI_TOUCH,
  TP_FLAG_PRIMARY_BUTTON,
  TP_FLAG_SURFACE,
  TP_KIND_CANCEL,
  TP_KIND_DOWN,
  TP_KIND_MOVE,
  TP_KIND_UP,
  trackpadBackendLabel
} from '../deskmate/KeyboardLayout';
import {
  DEFAULT_TRACKPAD_SCROLL_SPEED,
  DEFAULT_TRACKPAD_SPEED,
  encodeTrackpadScrollSpeedForWire,
  formatTrackpadScrollSpeed,
  formatTrackpadSpeed,
  HostOsType,
  hostOsDisplayName,
  normalizeTrackpadSpeed,
  TRACKPAD_SCROLL_SPEED_MAX,
  TRACKPAD_SCROLL_SPEED_MIN,
  TRACKPAD_SCROLL_SPEED_STEP,
  TRACKPAD_SPEED_MAX,
  TRACKPAD_SPEED_MIN,
  TRACKPAD_SPEED_STEP
} from '../deskmate/UiModels';
import {
  createDefaultTouchBarConfig,
  parseRecentAppsJson,
  parseTouchBarConfigJson,
  SCENE_ID_GENERAL,
  serializeRecentApps,
  serializeTouchBarConfig,
  TouchBarConfig,
  TouchBarRecentApp
} from '../deskmate/TouchBarCustomScenes';
import { StudioGlyph } from './StudioGlyph';
import { TouchBarEditorModal } from './TouchBarEditorModal';
import { TB_ACTION_SWITCH_IME, TouchBarModifierBridge, TouchBarPanel } from './TouchBarPanel';

interface ActiveKeyboardTouch {
  touchId: number;
  key: KeyboardKeyDef;
  sentUsage: number;
  downAtMs: number;
  wasLockedOnDown: boolean;
}

interface PendingPalmTouch {
  id: number;
  downAtMs: number;
  startX: number;
  startY: number;
}

interface TrackpadTouchSample {
  id: number;
  normX: number;
  normY: number;
}

interface KeyHighlightRect {
  id: string;
  x: number;
  y: number;
  w: number;
  h: number;
  locked: boolean;
  isSplitArrow: boolean;
}

export class KeyboardPalmClock {
  lastKeyDownAtMs: number = 0;
}

const PALM_REJECTION_COOLDOWN_MS: number = 75;
const PALM_PROMOTE_TRAVEL_VP: number = 8;
const EDGE_DEADZONE_VP: number = 9;
const DOUBLE_TAP_LOCK_WINDOW_MS: number = 320;
const TP_SINGLE_MOVE_FLAGS: number =
  TP_FLAG_SURFACE | TP_FLAG_MULTI_TOUCH | TP_FLAG_FRAME_COMMIT | (1 << TP_FLAG_COUNT_SHIFT);

let presetHapticUnsupported: boolean = false;

function triggerSoftKeyHaptic(enabled: boolean): void {
  if (!enabled) {
    return;
  }
  setTimeout(() => {
    if (presetHapticUnsupported) {
      try {
        vibrator.startVibration(
          { type: 'time', duration: 8 },
          { usage: 'touch' }
        ).catch(() => {});
      } catch (_err) {
        // Ignore devices without vibrator support.
      }
      return;
    }
    try {
      vibrator.startVibration(
        { type: 'preset', effectId: 'haptic.effect.soft', count: 1 },
        { usage: 'touch' }
      ).catch(() => {
        presetHapticUnsupported = true;
        try {
          vibrator.startVibration(
            { type: 'time', duration: 8 },
            { usage: 'touch' }
          ).catch(() => {});
        } catch (_err) {
          // Ignore devices without vibrator support.
        }
      });
    } catch (_err) {
      presetHapticUnsupported = true;
    }
  }, 0);
}

/**
 * Pure static 5/6-row MacBook Air keyboard grid with zero pressed-key state.
 * Never re-renders during typing or trackpad motion.
 */
@Component
struct StaticKeyboardGrid {
  @Prop osLayout: KeyboardOsLayout = 'macos';
  @Prop isPhone: boolean = false;
  @Prop includeFunctionRow: boolean = false;

  @Builder
  private keycapContent(key: KeyboardKeyDef, fontSize: number) {
    if (key.glyph !== undefined) {
      StudioGlyph({
        name: key.glyph,
        glyphSize: fontSize + 2,
        color: $r('app.color.dm_ink')
      })
    } else {
      Text(key.label)
        .fontSize(fontSize)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_ink'))
        .maxLines(1)
    }
  }

  build() {
    Column({ space: this.isPhone ? 4 : 6 }) {
      ForEach(buildLaptopKeyboardRows(this.osLayout, this.includeFunctionRow), (row: Array<KeyboardKeyDef>) => {
        Row({ space: this.isPhone ? 3.5 : 5 }) {
          ForEach(row, (key: KeyboardKeyDef) => {
            if (key.splitBottomKey !== undefined) {
              Column({ space: this.isPhone ? 2 : 3 }) {
                Stack({ alignContent: Alignment.Center }) {
                  this.keycapContent(key, this.isPhone ? 8.5 : 9.5)
                }
                .width('100%')
                .layoutWeight(1)
                .backgroundColor($r('app.color.dm_subtle'))
                .border({ width: 0.8, color: $r('app.color.dm_hairline') })
                .borderRadius(this.isPhone ? 5 : 6)

                Stack({ alignContent: Alignment.Center }) {
                  this.keycapContent(key.splitBottomKey, this.isPhone ? 8.5 : 9.5)
                }
                .width('100%')
                .layoutWeight(1)
                .backgroundColor($r('app.color.dm_subtle'))
                .border({ width: 0.8, color: $r('app.color.dm_hairline') })
                .borderRadius(this.isPhone ? 5 : 6)
              }
              .height('100%')
              .layoutWeight(key.weight)
            } else {
              Stack({ alignContent: Alignment.Center }) {
                if (key.shiftLabel.length > 0 && !this.isPhone) {
                  Column({ space: 1 }) {
                    Text(key.shiftLabel)
                      .fontSize(9.5)
                      .fontColor($r('app.color.dm_ink_muted'))
                    Text(key.label)
                      .fontSize(12.5)
                      .fontWeight(FontWeight.Medium)
                      .fontColor($r('app.color.dm_ink'))
                  }
                  .alignItems(HorizontalAlign.Center)
                } else {
                  this.keycapContent(
                    key,
                    key.isAction || key.isModifier || key.isFn
                      ? (this.isPhone ? 10 : 11.5)
                      : (this.isPhone ? 12 : 13.5)
                  )
                }
              }
              .height('100%')
              .layoutWeight(key.weight)
              .backgroundColor(
                key.isAction || key.isModifier || key.isFn
                  ? $r('app.color.dm_subtle')
                  : $r('app.color.dm_surface')
              )
              .border({ width: 0.8, color: $r('app.color.dm_hairline') })
              .borderRadius(this.isPhone ? 7 : 9)
              .shadow(
                key.isAction || key.isModifier || key.isFn
                  ? { radius: 0, color: Color.Transparent, offsetX: 0, offsetY: 0 }
                  : { radius: 2, color: '#14000000', offsetX: 0, offsetY: 1 }
              )
            }
          }, (key: KeyboardKeyDef) => `${this.osLayout}-${this.includeFunctionRow ? 1 : 0}-${key.id}`)
        }
        .width('100%')
        .layoutWeight(1)
      }, (_row: Array<KeyboardKeyDef>, index: number) => `row-${this.osLayout}-${this.includeFunctionRow ? 1 : 0}-${index}`)
    }
    .width('100%')
    .height('100%')
    .padding({ left: 6, right: 6, top: 6, bottom: 6 })
    .hitTestBehavior(HitTestMode.None)
  }
}

/**
 * Isolated keyboard interaction panel: renders static MacBook Air keys + minimal highlight
 * overlay for only currently active/locked keys so keypresses update 0-3 overlay nodes.
 */
@Component
struct KeyboardPanel {
  @Prop @Watch('onLayoutChanged') osLayout: KeyboardOsLayout = 'macos';
  @Prop @Watch('onLayoutChanged') includeFunctionRow: boolean = false;
  @Prop isPhone: boolean = false;
  @Prop keyboardHaptics: boolean = true;
  palmClock: KeyboardPalmClock = new KeyboardPalmClock();
  modifierBridge: TouchBarModifierBridge = new TouchBarModifierBridge();
  resetToken: number = 0;
  onFnActiveChange: (active: boolean) => void = () => {};

  @State private highlights: Array<KeyHighlightRect> = [];

  private widthVp: number = 900;
  private heightVp: number = 340;
  private activeTouches: Map<number, ActiveKeyboardTouch> = new Map<number, ActiveKeyboardTouch>();
  private lastModTapAtMs: Map<number, number> = new Map<number, number>();
  private lockedModBits: number = 0;
  private activeHeldModBits: number = 0;
  private fnLocked: boolean = false;
  private lastFnTapAtMs: number = 0;

  aboutToDisappear(): void {
    this.clearAllState();
  }

  onLayoutChanged(): void {
    this.clearAllState();
  }

  private lastNotifiedFnActive: boolean = false;

  private notifyFnState(): void {
    const active: boolean = this.isFnActive();
    if (active !== this.lastNotifiedFnActive) {
      this.lastNotifiedFnActive = active;
      this.onFnActiveChange(active);
    }
  }

  private clearAllState(): void {
    this.activeTouches.clear();
    this.lockedModBits = 0;
    this.activeHeldModBits = 0;
    this.modifierBridge.keyboardModMask = 0;
    this.fnLocked = false;
    this.lastFnTapAtMs = 0;
    if (this.highlights.length > 0) {
      this.highlights = [];
    }
    this.notifyFnState();
  }

  private isFnActive(): boolean {
    if (this.fnLocked) {
      return true;
    }
    let held: boolean = false;
    this.activeTouches.forEach((entry: ActiveKeyboardTouch) => {
      if (entry.key.isFn) {
        held = true;
      }
    });
    return held;
  }

  private currentOwnModifierSnapshotMask(): number {
    let mask: number = this.lockedModBits | this.activeHeldModBits;
    this.activeTouches.forEach((entry: ActiveKeyboardTouch) => {
      if (entry.key.isModifier) {
        mask |= entry.key.modBit;
      }
    });
    return mask & (HID_MOD_SHIFT | HID_MOD_CTRL | HID_MOD_ALT | HID_MOD_META);
  }

  private currentModifierSnapshotMask(): number {
    const ownMask: number = this.currentOwnModifierSnapshotMask();
    this.modifierBridge.keyboardModMask = ownMask;
    return (ownMask | this.modifierBridge.touchBarModMask)
      & (HID_MOD_SHIFT | HID_MOD_CTRL | HID_MOD_ALT | HID_MOD_META);
  }

  private recomputeActiveHeldMods(): void {
    let heldMods: number = 0;
    this.activeTouches.forEach((entry: ActiveKeyboardTouch) => {
      if (entry.key.isModifier) {
        heldMods |= entry.key.modBit;
      }
    });
    this.activeHeldModBits = heldMods;
  }

  private computeKeyRect(key: KeyboardKeyDef, locked: boolean): KeyHighlightRect {
    const padX: number = 6;
    const padY: number = 6;
    const rowCount: number = buildLaptopKeyboardRows(this.osLayout, this.includeFunctionRow).length;
    const rowGap: number = this.isPhone ? 4 : 6;
    const colGap: number = this.isPhone ? 3.5 : 5;
    const innerW: number = Math.max(1, this.widthVp - padX * 2);
    const innerH: number = Math.max(1, this.heightVp - padY * 2);
    const rowH: number = (innerH - (rowCount - 1) * rowGap) / rowCount;
    const availW: number = innerW - (key.rowLength - 1) * colGap;
    const x: number = padX + key.colIndex * colGap + (key.weightBefore / key.rowTotalWeight) * availW;
    const baseY: number = padY + key.rowIndex * (rowH + rowGap);
    const w: number = (key.weight / key.rowTotalWeight) * availW;
    let y: number = baseY;
    let h: number = rowH;
    if (key.subRole === 'up' || key.subRole === 'down') {
      const splitGap: number = this.isPhone ? 2 : 3;
      const halfH: number = Math.max(1, (rowH - splitGap) / 2);
      h = halfH;
      if (key.subRole === 'down') {
        y = baseY + halfH + splitGap;
      }
    }
    return {
      id: `${key.id}-${locked ? 1 : 0}`,
      x: x,
      y: y,
      w: w,
      h: h,
      locked: locked,
      isSplitArrow: key.subRole === 'up' || key.subRole === 'down'
    };
  }

  private refreshHighlights(): void {
    this.recomputeActiveHeldMods();
    const next: Array<KeyHighlightRect> = [];
    const seenIds: Set<string> = new Set<string>();
    this.activeTouches.forEach((entry: ActiveKeyboardTouch) => {
      if (!seenIds.has(entry.key.id)) {
        seenIds.add(entry.key.id);
        const locked: boolean =
          (entry.key.isModifier && (this.lockedModBits & entry.key.modBit) !== 0) ||
          (entry.key.isFn === true && this.fnLocked);
        next.push(this.computeKeyRect(entry.key, locked));
      }
    });
    if (this.lockedModBits !== 0 || this.fnLocked) {
      const rows: Array<Array<KeyboardKeyDef>> = buildLaptopKeyboardRows(this.osLayout, this.includeFunctionRow);
      for (let r: number = 3; r < rows.length; r++) {
        const row: Array<KeyboardKeyDef> = rows[r];
        for (let c: number = 0; c < row.length; c++) {
          const def: KeyboardKeyDef = row[c];
          if (def.isModifier && (this.lockedModBits & def.modBit) !== 0 && !seenIds.has(def.id)) {
            seenIds.add(def.id);
            next.push(this.computeKeyRect(def, true));
          } else if (def.isFn === true && this.fnLocked && !seenIds.has(def.id)) {
            seenIds.add(def.id);
            next.push(this.computeKeyRect(def, true));
          }
        }
      }
    }
    this.modifierBridge.keyboardModMask = this.currentOwnModifierSnapshotMask();
    this.highlights = next;
    this.notifyFnState();
  }

  private sendStandardKey(usage: number, down: boolean): void {
    const modMask: number = this.currentModifierSnapshotMask();
    const flags: number = (down ? HID_FLAG_KEY_DOWN : 0) | modMask;
    native.sendInput(KEY_KIND, 0, flags, 0, 0, 0, 0, usage);
  }

  private hitTestKey(xVp: number, yVp: number): KeyboardKeyDef | undefined {
    if (this.widthVp <= 0 || this.heightVp <= 0) {
      return undefined;
    }
    const rows: Array<Array<KeyboardKeyDef>> = buildLaptopKeyboardRows(this.osLayout, this.includeFunctionRow);
    const padX: number = 6;
    const padY: number = 6;
    const innerW: number = Math.max(1, this.widthVp - padX * 2);
    const innerH: number = Math.max(1, this.heightVp - padY * 2);
    const relX: number = Math.min(Math.max(xVp - padX, 0), innerW - 0.01);
    const relY: number = Math.min(Math.max(yVp - padY, 0), innerH - 0.01);

    const rowFloat: number = (relY / innerH) * rows.length;
    const rowIdx: number = Math.min(rows.length - 1, Math.max(0, Math.floor(rowFloat)));
    const rowFracY: number = rowFloat - rowIdx;
    const row: Array<KeyboardKeyDef> = rows[rowIdx];
    const totalWeight: number = row.length > 0 ? row[0].rowTotalWeight : 0;
    const targetWeight: number = (relX / innerW) * totalWeight;
    for (let i: number = 0; i < row.length; i++) {
      const def: KeyboardKeyDef = row[i];
      if (targetWeight <= (def.weightBefore + def.weight) || i === row.length - 1) {
        if (def.splitBottomKey !== undefined && rowFracY >= 0.5) {
          return def.splitBottomKey;
        }
        return def;
      }
    }
    return undefined;
  }

  private releaseKeyboardTouch(touchId: number, isCancel: boolean): void {
    const entry: ActiveKeyboardTouch | undefined = this.activeTouches.get(touchId);
    if (entry === undefined) {
      return;
    }
    this.activeTouches.delete(touchId);

    const key: KeyboardKeyDef = entry.key;
    if (key.isFn) {
      const nowMs: number = Date.now();
      if (isCancel || entry.wasLockedOnDown) {
        this.fnLocked = false;
        this.sendStandardKey(HID_USAGE_FN, false);
        this.refreshHighlights();
        return;
      }
      const heldQuickly: boolean = (nowMs - entry.downAtMs) <= 220;
      if (heldQuickly && this.lastFnTapAtMs > 0 && (nowMs - this.lastFnTapAtMs) <= DOUBLE_TAP_LOCK_WINDOW_MS) {
        this.fnLocked = true;
        this.lastFnTapAtMs = 0;
        this.refreshHighlights();
        return;
      }
      this.lastFnTapAtMs = heldQuickly ? nowMs : 0;
      let fnStillHeld: boolean = false;
      this.activeTouches.forEach((other: ActiveKeyboardTouch) => {
        if (other.key.isFn) {
          fnStillHeld = true;
        }
      });
      if (!fnStillHeld && !this.fnLocked) {
        this.sendStandardKey(HID_USAGE_FN, false);
      }
      this.refreshHighlights();
      return;
    }

    if (key.isModifier) {
      const nowMs: number = Date.now();
      if (isCancel) {
        this.lockedModBits &= ~key.modBit;
        this.sendStandardKey(key.hidUsage, false);
        this.refreshHighlights();
        return;
      }
      if (entry.wasLockedOnDown) {
        this.lockedModBits &= ~key.modBit;
        this.sendStandardKey(key.hidUsage, false);
        this.refreshHighlights();
        return;
      }
      const prevTapMs: number = this.lastModTapAtMs.get(key.modBit) || 0;
      const heldQuickly: boolean = (nowMs - entry.downAtMs) <= 220;
      if (heldQuickly && prevTapMs > 0 && (nowMs - prevTapMs) <= DOUBLE_TAP_LOCK_WINDOW_MS) {
        this.lockedModBits |= key.modBit;
        this.lastModTapAtMs.delete(key.modBit);
        this.refreshHighlights();
        return;
      }
      if (heldQuickly) {
        this.lastModTapAtMs.set(key.modBit, nowMs);
      } else {
        this.lastModTapAtMs.delete(key.modBit);
      }
      let siblingHeld: boolean = false;
      this.activeTouches.forEach((other: ActiveKeyboardTouch) => {
        if (other.key.id === key.id) {
          siblingHeld = true;
        }
      });
      if (!siblingHeld && (this.lockedModBits & key.modBit) === 0) {
        this.sendStandardKey(key.hidUsage, false);
      }
      this.refreshHighlights();
      return;
    }

    if (entry.sentUsage === 0) {
      this.refreshHighlights();
      return;
    }

    let sameUsageStillHeld: boolean = false;
    this.activeTouches.forEach((other: ActiveKeyboardTouch) => {
      if (other.sentUsage === entry.sentUsage) {
        sameUsageStillHeld = true;
      }
    });
    if (!sameUsageStillHeld) {
      this.sendStandardKey(entry.sentUsage, false);
    }
    this.refreshHighlights();
  }

  private handleTouch(event: TouchEvent): void {
    const changed: Array<TouchObject> = event.changedTouches;
    if (changed.length === 0) {
      return;
    }
    const nowMs: number = Date.now();
    for (let i: number = 0; i < changed.length; i++) {
      const touch: TouchObject = changed[i];
      if (touch.type === TouchType.Down) {
        const hit: KeyboardKeyDef | undefined = this.hitTestKey(touch.x, touch.y);
        if (hit === undefined) {
          continue;
        }
        if (this.activeTouches.has(touch.id)) {
          this.releaseKeyboardTouch(touch.id, true);
        }
        const wasLocked: boolean =
          (hit.isModifier && (this.lockedModBits & hit.modBit) !== 0) ||
          (hit.isFn === true && this.fnLocked);
        const triggerImeSwitch: boolean = hit.isImeSwitch === true && !this.isFnActive();
        let resolvedUsage: number = triggerImeSwitch ? 0 : hit.hidUsage;
        if (!triggerImeSwitch && !hit.isFn && !hit.isModifier && this.isFnActive()) {
          const fnMapped: number | undefined = resolveFnComboUsage(hit.hidUsage);
          if (fnMapped !== undefined) {
            resolvedUsage = fnMapped;
          }
        }
        this.activeTouches.set(touch.id, {
          touchId: touch.id,
          key: hit,
          sentUsage: resolvedUsage,
          downAtMs: nowMs,
          wasLockedOnDown: wasLocked
        });
        this.palmClock.lastKeyDownAtMs = nowMs;
        // Send HID packet IMMEDIATELY before any UI highlight update or vibrator IPC.
        if (triggerImeSwitch) {
          native.touchBarAction(TB_ACTION_SWITCH_IME, 0, '');
        } else if ((!hit.isModifier && !hit.isFn) || !wasLocked) {
          this.sendStandardKey(resolvedUsage, true);
        }
        this.refreshHighlights();
        triggerSoftKeyHaptic(this.keyboardHaptics);
      } else if (touch.type === TouchType.Up) {
        this.releaseKeyboardTouch(touch.id, false);
      } else if (touch.type === TouchType.Cancel) {
        this.releaseKeyboardTouch(touch.id, true);
      }
    }
  }

  build() {
    Stack({ alignContent: Alignment.TopStart }) {
      StaticKeyboardGrid({
        osLayout: this.osLayout,
        isPhone: this.isPhone,
        includeFunctionRow: this.includeFunctionRow
      })

      ForEach(this.highlights, (hl: KeyHighlightRect) => {
        Stack({ alignContent: Alignment.TopStart }) {
          if (hl.locked) {
            Row()
              .width(5)
              .height(5)
              .borderRadius(2.5)
              .backgroundColor($r('app.color.dm_accent'))
              .margin({ left: 6, top: 5 })
          }
        }
        .position({ x: hl.x, y: hl.y })
        .width(hl.w)
        .height(hl.h)
        .backgroundColor(hl.locked ? '#4A2E7BFF' : '#362E7BFF')
        .border({ width: hl.locked ? 1.5 : 1.15, color: $r('app.color.dm_accent') })
        .borderRadius(hl.isSplitArrow ? (this.isPhone ? 5 : 6) : (this.isPhone ? 7 : 9))
        .shadow({ radius: hl.locked ? 8 : 6, color: '#442E7BFF', offsetX: 0, offsetY: 0 })
        .hitTestBehavior(HitTestMode.None)
      }, (hl: KeyHighlightRect) => hl.id)
    }
    .width('100%')
    .height('100%')
    .backgroundColor($r('app.color.dm_canvas'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(14)
    .hitTestBehavior(HitTestMode.Block)
    .onAreaChange((_oldArea: Area, newArea: Area) => {
      const w: number = Number(newArea.width);
      const h: number = Number(newArea.height);
      if (Number.isFinite(w) && w > 0) {
        this.widthVp = w;
      }
      if (Number.isFinite(h) && h > 0) {
        this.heightVp = h;
      }
    })
    .onTouch((event: TouchEvent) => this.handleTouch(event))
  }
}

/**
 * Isolated multitouch trackpad surface with a zero-allocation 1-finger move fast path
 * so Move frames never trigger ArkUI diffs or GC pressure.
 */
@Component
struct TrackpadPanel {
  @Prop isPhone: boolean = false;
  @Prop keyboardHaptics: boolean = true;
  @Prop trackpadSpeed: number = DEFAULT_TRACKPAD_SPEED;
  @Prop trackpadScrollSpeed: number = DEFAULT_TRACKPAD_SCROLL_SPEED;
  @Prop threeFingerGestureEnabled: boolean = true;
  @Prop fourFingerMissionControlEnabled: boolean = true;
  palmClock: KeyboardPalmClock = new KeyboardPalmClock();

  @State private activeCount: number = 0;
  @State private leftBtnPressed: boolean = false;
  @State private rightBtnPressed: boolean = false;

  private widthVp: number = 500;
  private heightVp: number = 280;
  private activeTouches: Map<number, TrackpadTouchSample> = new Map<number, TrackpadTouchSample>();
  private pendingPalmTouches: Map<number, PendingPalmTouch> = new Map<number, PendingPalmTouch>();
  private leftBtnTouchId: number = -1;
  private rightBtnTouchId: number = -1;
  private multiFingerSuppressed: boolean = false;

  // Pre-allocated scratch buffers reused on multi-touch frames.
  private readonly scratchChangedIds: Array<number> = [];
  private readonly scratchChangedKinds: Array<number> = [];
  private readonly scratchLiftedSamples: Map<number, TrackpadTouchSample> = new Map<number, TrackpadTouchSample>();
  private readonly scratchFrameIds: Array<number> = [];
  private readonly scratchFrameKinds: Array<number> = [];
  private readonly scratchFrameX: Array<number> = [];
  private readonly scratchFrameY: Array<number> = [];

  aboutToDisappear(): void {
    if (this.leftBtnPressed) { this.emitPhysicalButton(false, false); }
    if (this.rightBtnPressed) { this.emitPhysicalButton(true, false); }
    this.activeTouches.clear();
    this.pendingPalmTouches.clear();
  }

  private emitPhysicalButton(isRight: boolean, down: boolean): void {
    const pointerId: number = isRight ? 1 : 0;
    const flags: number = TP_FLAG_SURFACE | TP_FLAG_BUTTON_EVENT | (isRight ? 0 : TP_FLAG_PRIMARY_BUTTON);
    native.sendInput(down ? TP_KIND_DOWN : TP_KIND_UP, pointerId, flags, 0, 0, 0, 0, 0);
    if (isRight) {
      this.rightBtnPressed = down;
    } else {
      this.leftBtnPressed = down;
    }
    if (down) {
      triggerSoftKeyHaptic(this.keyboardHaptics);
    }
  }

  private handlePhysicalButtonTouch(isRight: boolean, event: TouchEvent): void {
    const changed: Array<TouchObject> = event.changedTouches;
    for (let i: number = 0; i < changed.length; i++) {
      const t: TouchObject = changed[i];
      if (t.type === TouchType.Down) {
        if (isRight) {
          if (!this.rightBtnPressed) {
            this.rightBtnTouchId = t.id;
            this.emitPhysicalButton(true, true);
          }
        } else {
          if (!this.leftBtnPressed) {
            this.leftBtnTouchId = t.id;
            this.emitPhysicalButton(false, true);
          }
        }
      } else if (t.type === TouchType.Up || t.type === TouchType.Cancel) {
        if (isRight) {
          if (this.rightBtnPressed && (this.rightBtnTouchId < 0 || this.rightBtnTouchId === t.id)) {
            this.rightBtnTouchId = -1;
            this.emitPhysicalButton(true, false);
          }
        } else {
          if (this.leftBtnPressed && (this.leftBtnTouchId < 0 || this.leftBtnTouchId === t.id)) {
            this.leftBtnTouchId = -1;
            this.emitPhysicalButton(false, false);
          }
        }
      }
    }
  }

  private clamp01(val: number): number {
    if (val < 0) {
      return 0;
    }
    if (val > 1) {
      return 1;
    }
    return val;
  }

  private emitAtomicFrame(): void {
    const aspect: number = this.widthVp / this.heightVp;
    const speedMultiplier: number = normalizeTrackpadSpeed(this.trackpadSpeed);
    const scrollWire: number = encodeTrackpadScrollSpeedForWire(this.trackpadScrollSpeed);
    const totalCount: number = this.activeTouches.size;
    const gatedMultiFinger: boolean =
      (totalCount === 3 && !this.threeFingerGestureEnabled) ||
      (totalCount >= 4 && !this.fourFingerMissionControlEnabled);
    if (gatedMultiFinger) {
      if (!this.multiFingerSuppressed) {
        this.multiFingerSuppressed = true;
        native.sendInput(
          TP_KIND_CANCEL,
          0,
          TP_FLAG_SURFACE | TP_FLAG_MULTI_TOUCH | TP_FLAG_FRAME_COMMIT,
          0,
          0,
          aspect,
          speedMultiplier,
          scrollWire
        );
      }
      return;
    }
    if (this.multiFingerSuppressed) {
      if (totalCount === 0) {
        this.multiFingerSuppressed = false;
      }
      return;
    }
    const countBits: number = (Math.min(totalCount, 15) & 0x0F) << TP_FLAG_COUNT_SHIFT;
    const baseFlags: number = TP_FLAG_SURFACE | TP_FLAG_MULTI_TOUCH | countBits;

    this.scratchFrameIds.length = 0;
    this.scratchFrameKinds.length = 0;
    this.scratchFrameX.length = 0;
    this.scratchFrameY.length = 0;

    for (let i: number = 0; i < this.scratchChangedIds.length; i++) {
      const id: number = this.scratchChangedIds[i];
      const kind: number = this.scratchChangedKinds[i];
      if (kind === TP_KIND_UP || kind === TP_KIND_CANCEL) {
        const lifted: TrackpadTouchSample | undefined = this.scratchLiftedSamples.get(id);
        this.scratchFrameIds.push(id);
        this.scratchFrameKinds.push(kind);
        this.scratchFrameX.push(lifted !== undefined ? lifted.normX : 0);
        this.scratchFrameY.push(lifted !== undefined ? lifted.normY : 0);
      }
    }

    this.activeTouches.forEach((sample: TrackpadTouchSample, id: number) => {
      let kind: number = TP_KIND_MOVE;
      for (let i: number = 0; i < this.scratchChangedIds.length; i++) {
        if (this.scratchChangedIds[i] === id && this.scratchChangedKinds[i] === TP_KIND_DOWN) {
          kind = TP_KIND_DOWN;
          break;
        }
      }
      this.scratchFrameIds.push(id);
      this.scratchFrameKinds.push(kind);
      this.scratchFrameX.push(sample.normX);
      this.scratchFrameY.push(sample.normY);
    });

    const len: number = this.scratchFrameIds.length;
    for (let i: number = 0; i < len; i++) {
      const flags: number = i === len - 1 ? (baseFlags | TP_FLAG_FRAME_COMMIT) : baseFlags;
      native.sendInput(
        this.scratchFrameKinds[i],
        this.scratchFrameIds[i],
        flags,
        this.scratchFrameX[i],
        this.scratchFrameY[i],
        aspect,
        speedMultiplier,
        scrollWire
      );
    }
  }

  private handleTouch(event: TouchEvent): void {
    const w: number = this.widthVp;
    const h: number = this.heightVp;
    if (w <= 0 || h <= 0) {
      return;
    }
    const changed: Array<TouchObject> = event.changedTouches;
    const changedLen: number = changed.length;
    if (changedLen === 0) {
      return;
    }

    // Zero-allocation fast path for 1-finger active movement.
    if (changedLen === 1 && changed[0].type === TouchType.Move && this.activeTouches.size === 1) {
      const touch: TouchObject = changed[0];
      const existing: TrackpadTouchSample | undefined = this.activeTouches.get(touch.id);
      if (existing !== undefined) {
        const nx: number = this.clamp01(touch.x / w);
        const ny: number = this.clamp01(touch.y / h);
        existing.normX = nx;
        existing.normY = ny;
        native.sendInput(
          TP_KIND_MOVE,
          touch.id,
          TP_SINGLE_MOVE_FLAGS,
          nx,
          ny,
          w / h,
          normalizeTrackpadSpeed(this.trackpadSpeed),
          encodeTrackpadScrollSpeedForWire(this.trackpadScrollSpeed)
        );
        return;
      }
    }

    const nowMs: number = Date.now();
    this.scratchChangedIds.length = 0;
    this.scratchChangedKinds.length = 0;
    this.scratchLiftedSamples.clear();

    for (let i: number = 0; i < changedLen; i++) {
      const touch: TouchObject = changed[i];
      const nx: number = this.clamp01(touch.x / w);
      const ny: number = this.clamp01(touch.y / h);

      if (touch.type === TouchType.Down) {
        if (this.activeTouches.size === 0 &&
            (touch.x < EDGE_DEADZONE_VP || touch.x > (w - EDGE_DEADZONE_VP))) {
          continue;
        }
        if (this.activeTouches.size === 0 &&
            this.palmClock.lastKeyDownAtMs > 0 &&
            (nowMs - this.palmClock.lastKeyDownAtMs) < PALM_REJECTION_COOLDOWN_MS) {
          // Hold temporarily during brief cooldown; promote on Move once intentional.
          this.pendingPalmTouches.set(touch.id, {
            id: touch.id,
            downAtMs: nowMs,
            startX: touch.x,
            startY: touch.y
          });
          continue;
        }
        if (this.activeTouches.size >= 10 && !this.activeTouches.has(touch.id)) {
          continue;
        }
        this.pendingPalmTouches.delete(touch.id);
        this.activeTouches.set(touch.id, { id: touch.id, normX: nx, normY: ny });
        this.scratchChangedIds.push(touch.id);
        this.scratchChangedKinds.push(TP_KIND_DOWN);
      } else if (touch.type === TouchType.Move) {
        const existing: TrackpadTouchSample | undefined = this.activeTouches.get(touch.id);
        if (existing !== undefined) {
          existing.normX = nx;
          existing.normY = ny;
          this.scratchChangedIds.push(touch.id);
          this.scratchChangedKinds.push(TP_KIND_MOVE);
          continue;
        }
        const pending: PendingPalmTouch | undefined = this.pendingPalmTouches.get(touch.id);
        if (pending !== undefined) {
          const travelVp: number = Math.hypot(touch.x - pending.startX, touch.y - pending.startY);
          const cooldownElapsed: boolean =
            (nowMs - this.palmClock.lastKeyDownAtMs) >= PALM_REJECTION_COOLDOWN_MS;
          if (cooldownElapsed || travelVp >= PALM_PROMOTE_TRAVEL_VP) {
            this.pendingPalmTouches.delete(touch.id);
            if (this.activeTouches.size < 10) {
              this.activeTouches.set(touch.id, { id: touch.id, normX: nx, normY: ny });
              this.scratchChangedIds.push(touch.id);
              this.scratchChangedKinds.push(TP_KIND_DOWN);
            }
          }
        }
      } else if (touch.type === TouchType.Up || touch.type === TouchType.Cancel) {
        const pending: PendingPalmTouch | undefined = this.pendingPalmTouches.get(touch.id);
        if (pending !== undefined) {
          this.pendingPalmTouches.delete(touch.id);
          // Quick intentional tap landing shortly after typing should still work if not canceled.
          if (touch.type === TouchType.Up &&
              (nowMs - this.palmClock.lastKeyDownAtMs) >= PALM_REJECTION_COOLDOWN_MS) {
            const speedMultiplier: number = normalizeTrackpadSpeed(this.trackpadSpeed);
            const scrollWire: number = encodeTrackpadScrollSpeedForWire(this.trackpadScrollSpeed);
            this.scratchLiftedSamples.set(touch.id, { id: touch.id, normX: nx, normY: ny });
            native.sendInput(TP_KIND_DOWN, touch.id, TP_SINGLE_MOVE_FLAGS, nx, ny, w / h, speedMultiplier, scrollWire);
            native.sendInput(TP_KIND_UP, touch.id, TP_FLAG_SURFACE | TP_FLAG_MULTI_TOUCH | TP_FLAG_FRAME_COMMIT, nx, ny, w / h, speedMultiplier, scrollWire);
          }
          continue;
        }
        const existing: TrackpadTouchSample | undefined = this.activeTouches.get(touch.id);
        if (existing === undefined) {
          continue;
        }
        existing.normX = nx;
        existing.normY = ny;
        this.scratchLiftedSamples.set(touch.id, existing);
        this.activeTouches.delete(touch.id);
        this.scratchChangedIds.push(touch.id);
        this.scratchChangedKinds.push(touch.type === TouchType.Cancel ? TP_KIND_CANCEL : TP_KIND_UP);
      }
    }

    // Reconcile full snapshot against event.touches to update all concurrent
    // 4-5 finger positions and prune any ghost contacts whose Up was missed.
    if (event.touches !== undefined && event.touches.length > 0 && event.type !== TouchType.Cancel) {
      const presentIds: Set<number> = new Set<number>();
      for (let i: number = 0; i < event.touches.length; i++) {
        const t: TouchObject = event.touches[i];
        if (t.type === TouchType.Up || t.type === TouchType.Cancel) {
          continue;
        }
        presentIds.add(t.id);
        const existing: TrackpadTouchSample | undefined = this.activeTouches.get(t.id);
        if (existing !== undefined) {
          existing.normX = this.clamp01(t.x / w);
          existing.normY = this.clamp01(t.y / h);
        }
      }
      const ghostIds: Array<number> = [];
      this.activeTouches.forEach((_sample: TrackpadTouchSample, id: number) => {
        if (!presentIds.has(id)) {
          ghostIds.push(id);
        }
      });
      for (let i: number = 0; i < ghostIds.length; i++) {
        const gid: number = ghostIds[i];
        const ghost: TrackpadTouchSample | undefined = this.activeTouches.get(gid);
        if (ghost !== undefined) {
          this.scratchLiftedSamples.set(gid, ghost);
          this.activeTouches.delete(gid);
          this.scratchChangedIds.push(gid);
          this.scratchChangedKinds.push(TP_KIND_UP);
        }
      }
    }

    if (this.activeCount !== this.activeTouches.size) {
      this.activeCount = this.activeTouches.size;
    }
    if (this.scratchChangedIds.length > 0) {
      this.emitAtomicFrame();
    }
  }

  build() {
    Column() {
      Stack({ alignContent: Alignment.Center }) {
        Column({ space: 6 }) {
          StudioGlyph({
            name: 'touch',
            glyphSize: 18,
            color: (this.activeCount > 0 || this.leftBtnPressed || this.rightBtnPressed)
              ? $r('app.color.dm_accent')
              : $r('app.color.dm_ink_muted')
          })
          if (this.leftBtnPressed) {
            Text('左键按压中 · 滑动可拖拽')
              .fontSize(this.isPhone ? 10.5 : 11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_accent'))
              .padding({ left: 10, right: 10, top: 3, bottom: 3 })
              .backgroundColor($r('app.color.dm_accent_soft'))
              .border({ width: 0.7, color: $r('app.color.dm_accent_border') })
              .borderRadius(99)
          } else if (this.activeCount > 0) {
            Text(`${this.activeCount} 指触控中`)
              .fontSize(this.isPhone ? 10.5 : 11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_accent'))
              .fontFeature('"tnum" 1')
              .padding({ left: 10, right: 10, top: 3, bottom: 3 })
              .backgroundColor($r('app.color.dm_accent_soft'))
              .border({ width: 0.7, color: $r('app.color.dm_accent_border') })
              .borderRadius(99)
          } else {
            Text(this.isPhone ? '单指移动 · 双指滚轮 · 底部按压拖拽' : '单指移动/轻点 · 双指滚轮/右键 · 底部支持物理按压拖拽')
              .fontSize(this.isPhone ? 10.5 : 11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink_muted'))
          }
        }
        .alignItems(HorizontalAlign.Center)
        .hitTestBehavior(HitTestMode.None)
      }
      .width('100%')
      .layoutWeight(1)
      .hitTestBehavior(HitTestMode.Block)
      .onAreaChange((_oldArea: Area, newArea: Area) => {
        const w: number = Number(newArea.width);
        const h: number = Number(newArea.height);
        if (Number.isFinite(w) && w > 0) {
          this.widthVp = w;
        }
        if (Number.isFinite(h) && h > 0) {
          this.heightVp = h;
        }
      })
      .onTouch((event: TouchEvent) => this.handleTouch(event))

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)

      Row() {
        Row() {
          Text(this.leftBtnPressed ? '左键已按下' : '左键按压 / 拖拽')
            .fontSize(this.isPhone ? 10.5 : 11.5)
            .fontWeight(this.leftBtnPressed ? FontWeight.Medium : FontWeight.Normal)
            .fontColor(this.leftBtnPressed ? $r('app.color.dm_accent') : $r('app.color.dm_ink_secondary'))
        }
        .layoutWeight(68)
        .height('100%')
        .justifyContent(FlexAlign.Center)
        .alignItems(VerticalAlign.Center)
        .backgroundColor(this.leftBtnPressed ? $r('app.color.dm_accent_soft') : $r('app.color.dm_subtle'))
        .hitTestBehavior(HitTestMode.Block)
        .onTouch((event: TouchEvent) => this.handlePhysicalButtonTouch(false, event))

        Divider().vertical(true).height('60%').color($r('app.color.dm_hairline'))

        Row() {
          Text('右键')
            .fontSize(this.isPhone ? 10.5 : 11.5)
            .fontWeight(this.rightBtnPressed ? FontWeight.Medium : FontWeight.Normal)
            .fontColor(this.rightBtnPressed ? $r('app.color.dm_accent') : $r('app.color.dm_ink_secondary'))
        }
        .layoutWeight(32)
        .height('100%')
        .justifyContent(FlexAlign.Center)
        .alignItems(VerticalAlign.Center)
        .backgroundColor(this.rightBtnPressed ? $r('app.color.dm_accent_soft') : $r('app.color.dm_subtle'))
        .hitTestBehavior(HitTestMode.Block)
        .onTouch((event: TouchEvent) => this.handlePhysicalButtonTouch(true, event))
      }
      .width('100%')
      .height(this.isPhone ? 32 : 38)
      .alignItems(VerticalAlign.Center)
    }
    .width('100%')
    .height('100%')
    .backgroundColor($r('app.color.dm_surface'))
    .border({
      width: (this.activeCount > 0 || this.leftBtnPressed || this.rightBtnPressed) ? 1.3 : 0.85,
      color: (this.activeCount > 0 || this.leftBtnPressed || this.rightBtnPressed)
        ? $r('app.color.dm_accent_border')
        : $r('app.color.dm_hairline')
    })
    .borderRadius(14)
    .shadow((this.activeCount > 0 || this.leftBtnPressed || this.rightBtnPressed)
      ? { radius: 14, color: '#263D82FF', offsetX: 0, offsetY: 2 }
      : { radius: 8, color: '#0D000000', offsetX: 0, offsetY: 2 })
    .clip(true)
  }
}

type PeripheralLayoutMode = 'split' | 'keyboard' | 'trackpad';

interface PeripheralLayoutOption {
  id: PeripheralLayoutMode;
  label: string;
}

const PERIPHERAL_LAYOUT_OPTIONS: Array<PeripheralLayoutOption> = [
  { id: 'split', label: '键鼠' },
  { id: 'keyboard', label: '键盘' },
  { id: 'trackpad', label: '触控' }
];

const PHONE_PERIPHERAL_LAYOUT_OPTIONS: Array<PeripheralLayoutOption> = [
  { id: 'keyboard', label: '键盘' },
  { id: 'trackpad', label: '触控' }
];

@Component
export struct KeyboardTrackpadView {
  @Prop @Watch('onDeviceFormChanged') isPhone: boolean = false;
  @Prop hostName: string = 'Mac 电脑';
  @Prop @Watch('syncDefaultOsLayout') hostOs: HostOsType = 'desktop';
  @Prop @Watch('syncDefaultOsLayout') handshakeHostOs: string = 'unknown';
  @Prop trackpadBackend: string = 'unknown';
  @Prop keyboardHaptics: boolean = true;
  @Prop trackpadSpeed: number = DEFAULT_TRACKPAD_SPEED;
  @Prop trackpadScrollSpeed: number = DEFAULT_TRACKPAD_SCROLL_SPEED;
  @Prop threeFingerGestureEnabled: boolean = true;
  @Prop fourFingerMissionControlEnabled: boolean = true;
  @Prop padLeft: number = 16;
  @Prop padRight: number = 16;
  @Prop padTop: number = 6;
  @Prop padBottom: number = 8;
  @Prop reconnectState: string = 'connected';
  @Prop reconnectAttempt: number = 0;
  @Prop reconnectMaxAttempts: number = 5;
  @Prop reconnectToken: number = 0;
  @Prop @Watch('onTouchBarConfigJsonChanged') touchBarConfigJson: string = '';
  @Prop @Watch('onTouchBarRecentAppsJsonChanged') touchBarRecentAppsJson: string = '[]';
  @Prop @Watch('onExternalReleaseModifiers') releaseModifiersToken: number = 0;
  @Prop @Watch('onDismissModalTokenChanged') dismissModalToken: number = 0;
  @StorageProp(REDUCE_MOTION_STORAGE_KEY) private reduceMotion: boolean = false;
  @StorageProp(USER_REDUCE_MOTION_STORAGE_KEY) private userReduceMotion: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  onReturnHome: () => void = () => {};
  onSwitchToDisplay: () => void = () => {};
  onRetryReconnect: () => void = () => {};
  onChangeTrackpadSpeed: (speed: number) => void = () => {};
  onChangeTrackpadScrollSpeed: (speed: number) => void = () => {};
  onTouchBarConfigChanged: (json: string) => void = () => {};
  onTouchBarRecentAppsChanged: (json: string) => void = () => {};
  onTouchBarClipboardTextSent: (text: string) => void = () => {};
  onModalOpenChanged: (open: boolean) => void = () => {};

  @State private osLayout: KeyboardOsLayout = 'macos';
  @State private osLayoutPinnedByUser: boolean = false;
  @State private layoutMode: PeripheralLayoutMode = 'split';
  @State private tuningPanelExpanded: boolean = false;
  @State private fnActive: boolean = false;
  @State private touchBarExpanded: boolean = false;
  @State private touchBarConfig: TouchBarConfig = createDefaultTouchBarConfig();
  @State private touchBarRecentApps: Array<TouchBarRecentApp> = [];
  @State private touchBarEditorOpen: boolean = false;
  @State private activeSceneId: string = SCENE_ID_GENERAL;
  @State private activeSceneName: string = '通用效率';
  @State private foregroundAppId: string = '';
  @State private foregroundAppName: string = '';
  @State private localReleaseModifiersToken: number = 0;

  private readonly palmClock: KeyboardPalmClock = new KeyboardPalmClock();
  private readonly modifierBridge: TouchBarModifierBridge = new TouchBarModifierBridge();
  private lastSyncedConfigJson: string = '';
  private lastSyncedRecentAppsJson: string = '';

  aboutToAppear(): void {
    this.syncDefaultOsLayout();
    this.onDeviceFormChanged();
    this.onTouchBarConfigJsonChanged();
    this.onTouchBarRecentAppsJsonChanged();
  }

  private onTouchBarConfigJsonChanged(): void {
    if (this.touchBarConfigJson === this.lastSyncedConfigJson && this.lastSyncedConfigJson.length > 0) {
      return;
    }
    this.touchBarConfig = parseTouchBarConfigJson(this.touchBarConfigJson);
    this.lastSyncedConfigJson = this.touchBarConfigJson;
  }

  private onTouchBarRecentAppsJsonChanged(): void {
    if (this.touchBarRecentAppsJson === this.lastSyncedRecentAppsJson && this.lastSyncedRecentAppsJson.length > 0) {
      return;
    }
    this.touchBarRecentApps = parseRecentAppsJson(this.touchBarRecentAppsJson);
    this.lastSyncedRecentAppsJson = this.touchBarRecentAppsJson;
  }

  private onExternalReleaseModifiers(): void {
    this.localReleaseModifiersToken += 1;
  }

  private onDismissModalTokenChanged(): void {
    if (this.touchBarEditorOpen) {
      this.closeTouchBarEditor();
    }
  }

  private openTouchBarEditor(initialSceneId?: string): void {
    this.emitSafetyReleaseAll();
    this.tuningPanelExpanded = false;
    if (initialSceneId !== undefined && initialSceneId.length > 0) {
      this.activeSceneId = initialSceneId;
    }
    this.touchBarEditorOpen = true;
    this.onModalOpenChanged(true);
  }

  private closeTouchBarEditor(): void {
    this.touchBarEditorOpen = false;
    this.onModalOpenChanged(false);
  }

  private handleTouchBarConfigChange(next: TouchBarConfig): void {
    this.touchBarConfig = next;
    const json: string = serializeTouchBarConfig(next);
    this.lastSyncedConfigJson = json;
    this.onTouchBarConfigChanged(json);
  }

  private handleTouchBarRecentAppsChange(next: Array<TouchBarRecentApp>): void {
    this.touchBarRecentApps = next;
    const json: string = serializeRecentApps(next);
    this.lastSyncedRecentAppsJson = json;
    this.onTouchBarRecentAppsChanged(json);
  }

  private onDeviceFormChanged(): void {
    if (this.isPhone && this.layoutMode === 'split') {
      this.layoutMode = 'keyboard';
      this.touchBarExpanded = false;
    }
  }

  aboutToDisappear(): void {
    this.emitSafetyReleaseAll();
    if (this.touchBarEditorOpen) {
      this.touchBarEditorOpen = false;
      this.onModalOpenChanged(false);
    }
  }

  private resolvedHostOs(): KeyboardOsLayout {
    if (this.handshakeHostOs === 'windows' || this.hostOs === 'windows') {
      return 'windows';
    }
    return 'macos';
  }

  private syncDefaultOsLayout(): void {
    if (!this.osLayoutPinnedByUser) {
      this.osLayout = this.resolvedHostOs();
    }
  }

  private emitSafetyReleaseAll(): void {
    this.localReleaseModifiersToken += 1;
    native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);
    native.sendInput(TP_KIND_CANCEL, 0, TP_FLAG_SURFACE, 0, 0, 0, 0, 0);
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

  private toggleTouchBarExpanded(): void {
    this.getUIContext().animateTo(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.28, 1.0), () => {
      this.touchBarExpanded = !this.touchBarExpanded;
    });
  }

  private selectOsLayout(target: KeyboardOsLayout): void {
    if (this.osLayout === target) {
      return;
    }
    this.emitSafetyReleaseAll();
    this.osLayoutPinnedByUser = true;
    this.osLayout = target;
  }

  private isSpeedAtDefault(): boolean {
    return Math.abs(this.trackpadSpeed - DEFAULT_TRACKPAD_SPEED) < 0.03 &&
      Math.abs(this.trackpadScrollSpeed - DEFAULT_TRACKPAD_SCROLL_SPEED) < 0.03;
  }

  private segThumbShadow(active: boolean): ShadowOptions {
    if (active) {
      return { radius: 3, color: '#14000000', offsetX: 0, offsetY: 1 };
    }
    return { radius: 0, color: Color.Transparent, offsetX: 0, offsetY: 0 };
  }

  private toggleTuningPanel(): void {
    this.getUIContext().animateTo(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.30, 1.0), () => {
      this.tuningPanelExpanded = !this.tuningPanelExpanded;
    });
  }

  private setLayoutMode(nextMode: PeripheralLayoutMode): void {
    if (this.isPhone && nextMode === 'split') {
      return;
    }
    if (nextMode === this.layoutMode) {
      return;
    }
    this.localReleaseModifiersToken += 1;
    native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);
    if (nextMode === 'keyboard') {
      native.sendInput(TP_KIND_CANCEL, 0, TP_FLAG_SURFACE, 0, 0, 0, 0, 0);
    }
    this.getUIContext().animateTo(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.30, 1.0), () => {
      this.layoutMode = nextMode;
      if (nextMode === 'keyboard') {
        this.touchBarExpanded = !this.isPhone;
      } else {
        this.touchBarExpanded = false;
      }
    });
  }

  @Builder
  private palmRestDeck(label: string) {
    Column() {
      if (!this.isPhone) {
        Text(label)
          .fontSize(10.5)
          .fontColor($r('app.color.dm_ink_muted'))
          .opacity(0.45)
      }
    }
    .width('100%')
    .height('100%')
    .justifyContent(FlexAlign.Center)
    .alignItems(HorizontalAlign.Center)
    .backgroundColor($r('app.color.dm_subtle'))
    .opacity(0.68)
    .border({ width: 0.7, color: $r('app.color.dm_soft_hairline') })
    .borderRadius(14)
    .shadow({ radius: 4, color: '#08000000', offsetX: 0, offsetY: 1 })
    .hitTestBehavior(HitTestMode.Block)
    .onTouch((_event: TouchEvent) => {
      // Intentionally absorb resting palm touches so typing feels natural.
    })
  }

  @Builder
  private osLayoutSegmentControl() {
    Row({ space: 2 }) {
      Button('Mac', { type: ButtonType.Normal })
        .height(this.isPhone ? 24 : 26)
        .padding({ left: this.isPhone ? 9 : 11, right: this.isPhone ? 9 : 11 })
        .fontSize(this.isPhone ? 10.5 : 11.5)
        .fontWeight(this.osLayout === 'macos' ? FontWeight.Medium : FontWeight.Normal)
        .fontColor(this.osLayout === 'macos' ? this.theme().onInv : $r('app.color.dm_ink_secondary'))
        .backgroundColor(this.osLayout === 'macos' ? this.theme().inv : Color.Transparent)
        .shadow(this.segThumbShadow(this.osLayout === 'macos'))
        .borderRadius(7)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
        .onClick(() => this.selectOsLayout('macos'))

      Button(this.isPhone ? 'Win' : 'Windows', { type: ButtonType.Normal })
        .height(this.isPhone ? 24 : 26)
        .padding({ left: this.isPhone ? 9 : 11, right: this.isPhone ? 9 : 11 })
        .fontSize(this.isPhone ? 10.5 : 11.5)
        .fontWeight(this.osLayout === 'windows' ? FontWeight.Medium : FontWeight.Normal)
        .fontColor(this.osLayout === 'windows' ? this.theme().onInv : $r('app.color.dm_ink_secondary'))
        .backgroundColor(this.osLayout === 'windows' ? this.theme().inv : Color.Transparent)
        .shadow(this.segThumbShadow(this.osLayout === 'windows'))
        .borderRadius(7)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
        .onClick(() => this.selectOsLayout('windows'))
    }
    .padding(2.5)
    .backgroundColor($r('app.color.dm_subtle'))
    .borderRadius(9)
    .flexShrink(0)
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private speedResetButton() {
    Button('重置', { type: ButtonType.Normal })
      .height(this.isPhone ? 24 : 26)
      .padding({ left: 9, right: 9 })
      .fontSize(this.isPhone ? 10.5 : 11)
      .fontWeight(FontWeight.Medium)
      .fontColor($r('app.color.dm_ink_secondary'))
      .backgroundColor($r('app.color.dm_subtle'))
      .borderRadius(8)
      .flexShrink(0)
      .enabled(!this.isSpeedAtDefault())
      .opacity(this.isSpeedAtDefault() ? 0.45 : 1)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
      .onClick(() => {
        this.onChangeTrackpadSpeed(DEFAULT_TRACKPAD_SPEED);
        this.onChangeTrackpadScrollSpeed(DEFAULT_TRACKPAD_SCROLL_SPEED);
      })
  }

  @Builder
  private closeTuningButton() {
    Button({ type: ButtonType.Normal }) {
      StudioGlyph({
        name: 'close',
        glyphSize: 13,
        color: $r('app.color.dm_ink_secondary')
      })
    }
    .width(this.isPhone ? 24 : 26)
    .height(this.isPhone ? 24 : 26)
    .backgroundColor($r('app.color.dm_subtle'))
    .borderRadius(8)
    .flexShrink(0)
    .accessibilityText('收起调校面板')
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .onClick(() => this.toggleTuningPanel())
  }

  @Builder
  private pointerSliderRow() {
    Row({ space: 6 }) {
      Text(`指针 ${formatTrackpadSpeed(this.trackpadSpeed)}`)
        .fontSize(this.isPhone ? 10.5 : 11.5)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_ink'))
        .fontFeature('"tnum" 1')
        .width(this.isPhone ? 68 : 76)
      Slider({
        value: this.trackpadSpeed,
        min: TRACKPAD_SPEED_MIN,
        max: TRACKPAD_SPEED_MAX,
        step: TRACKPAD_SPEED_STEP,
        style: SliderStyle.OutSet
      })
        .layoutWeight(1)
        .selectedColor($r('app.color.dm_accent'))
        .trackColor($r('app.color.dm_subtle'))
        .onChange((val: number) => this.onChangeTrackpadSpeed(val))
    }
    .layoutWeight(1)
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private scrollSliderRow() {
    Row({ space: 6 }) {
      Text(`滚动 ${formatTrackpadScrollSpeed(this.trackpadScrollSpeed)}`)
        .fontSize(this.isPhone ? 10.5 : 11.5)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_ink'))
        .fontFeature('"tnum" 1')
        .width(this.isPhone ? 68 : 76)
      Slider({
        value: this.trackpadScrollSpeed,
        min: TRACKPAD_SCROLL_SPEED_MIN,
        max: TRACKPAD_SCROLL_SPEED_MAX,
        step: TRACKPAD_SCROLL_SPEED_STEP,
        style: SliderStyle.OutSet
      })
        .layoutWeight(1)
        .selectedColor($r('app.color.dm_accent'))
        .trackColor($r('app.color.dm_subtle'))
        .onChange((val: number) => this.onChangeTrackpadScrollSpeed(val))
    }
    .layoutWeight(1)
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private touchBarSceneEntryButton() {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 4 }) {
        StudioGlyph({
          name: 'edit',
          glyphSize: this.isPhone ? 11.5 : 12.5,
          color: $r('app.color.dm_accent')
        })
        Text(this.isPhone ? `场景 · ${this.activeSceneName}` : `自定义 Touch Bar 场景 · ${this.activeSceneName}`)
          .fontSize(this.isPhone ? 10.5 : 11)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_accent'))
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
      }
      .alignItems(VerticalAlign.Center)
    }
    .height(this.isPhone ? 24 : 26)
    .padding({ left: 9, right: 10 })
    .backgroundColor($r('app.color.dm_accent_soft'))
    .border({ width: 0.7, color: $r('app.color.dm_accent_border') })
    .borderRadius(8)
    .constraintSize({ maxWidth: this.isPhone ? 140 : 230 })
    .flexShrink(0)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .onClick(() => this.openTouchBarEditor(this.activeSceneId))
  }

  @Builder
  private tuningDrawer() {
    if (this.isPhone) {
      Column({ space: 6 }) {
        Row({ space: 6 }) {
          Text('键位')
            .fontSize(10.5)
            .fontColor($r('app.color.dm_ink_muted'))
          this.osLayoutSegmentControl()
          this.touchBarSceneEntryButton()
          Blank()
          this.speedResetButton()
          this.closeTuningButton()
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        Row({ space: 10 }) {
          this.pointerSliderRow()
          this.scrollSliderRow()
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)
      }
      .width('100%')
      .padding({ left: 10, right: 10, top: 6, bottom: 6 })
      .backgroundColor($r('app.color.dm_surface'))
      .border({ width: 0.8, color: $r('app.color.dm_hairline') })
      .borderRadius(12)
      .transition(panelExpandTransition(this.effectiveReduceMotion(), -6, 0.28, true))
    } else {
      Row({ space: 10 }) {
        Row({ space: 6 }) {
          Text('键位')
            .fontSize(11.5)
            .fontColor($r('app.color.dm_ink_muted'))
          this.osLayoutSegmentControl()
        }
        .alignItems(VerticalAlign.Center)
        .flexShrink(0)

        Divider().vertical(true).height(18).color($r('app.color.dm_soft_hairline'))

        this.touchBarSceneEntryButton()

        Divider().vertical(true).height(18).color($r('app.color.dm_soft_hairline'))

        this.pointerSliderRow()
        this.scrollSliderRow()
        this.speedResetButton()
        this.closeTuningButton()
      }
      .width('100%')
      .padding({ left: 12, right: 10, top: 6, bottom: 6 })
      .backgroundColor($r('app.color.dm_surface'))
      .border({ width: 0.8, color: $r('app.color.dm_hairline') })
      .borderRadius(12)
      .alignItems(VerticalAlign.Center)
      .transition(panelExpandTransition(this.effectiveReduceMotion(), -6, 0.28, true))
    }
  }

  @Builder
  private topToolbar() {
    Row({ space: 6 }) {
      Button({ type: ButtonType.Normal }) {
        StudioGlyph({
          name: 'back',
          glyphSize: 15,
          color: $r('app.color.dm_ink')
        })
      }
      .width(this.isPhone ? 30 : 32)
      .height(this.isPhone ? 30 : 32)
      .backgroundColor($r('app.color.dm_surface'))
      .border({ width: 0.8, color: $r('app.color.dm_hairline') })
      .borderRadius(this.isPhone ? 9 : 10)
      .shadow({ radius: 5, color: '#0C000000', offsetX: 0, offsetY: 1 })
      .flexShrink(0)
      .accessibilityText('返回主页')
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
      .onClick(() => {
        this.emitSafetyReleaseAll();
        this.onReturnHome();
      })

      Row({ space: 6 }) {
        Row()
          .width(6.5)
          .height(6.5)
          .borderRadius(3.25)
          .backgroundColor(this.reconnectState === 'failed'
            ? $r('app.color.dm_danger')
            : (this.reconnectState === 'reconnecting'
              ? $r('app.color.dm_warning')
              : $r('app.color.dm_positive')))
          .shadow({ radius: 5, color: this.reconnectState === 'failed'
            ? '#66FF4D6D'
            : (this.reconnectState === 'reconnecting' ? '#66FFB020' : '#6636CF8E'), offsetX: 0, offsetY: 0 })
        Text(this.isPhone ? hostOsDisplayName(this.hostOs) : `${this.hostName} · ${trackpadBackendLabel(this.trackpadBackend)}`)
          .fontSize(this.isPhone ? 11 : 11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink'))
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
      }
      .height(this.isPhone ? 30 : 32)
      .padding({ left: 9, right: 10 })
      .backgroundColor($r('app.color.dm_surface'))
      .border({ width: 0.8, color: $r('app.color.dm_hairline') })
      .borderRadius(this.isPhone ? 9 : 10)
      .shadow({ radius: 5, color: '#0C000000', offsetX: 0, offsetY: 1 })
      .constraintSize({ maxWidth: this.isPhone ? 96 : 240 })
      .flexShrink(0)

      Blank()

      if (this.layoutMode === 'keyboard' && !this.isPhone) {
        Button(this.touchBarExpanded ? '收起歌词条' : '展开歌词条', { type: ButtonType.Normal })
          .height(32)
          .padding({ left: 10, right: 10 })
          .fontSize(11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.touchBarExpanded ? $r('app.color.dm_accent') : $r('app.color.dm_ink_secondary'))
          .backgroundColor(this.touchBarExpanded ? $r('app.color.dm_accent_soft') : $r('app.color.dm_surface'))
          .border({
            width: 0.8,
            color: this.touchBarExpanded ? $r('app.color.dm_accent_border') : $r('app.color.dm_hairline')
          })
          .borderRadius(10)
          .flexShrink(0)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => this.toggleTouchBarExpanded())
      }

      Row({ space: 2 }) {
        ForEach(this.isPhone ? PHONE_PERIPHERAL_LAYOUT_OPTIONS : PERIPHERAL_LAYOUT_OPTIONS, (item: PeripheralLayoutOption) => {
          Button(item.label, { type: ButtonType.Normal })
            .height(this.isPhone ? 25 : 27)
            .padding({ left: this.isPhone ? 7.5 : 10, right: this.isPhone ? 7.5 : 10 })
            .fontSize(this.isPhone ? 10.5 : 11.5)
            .fontWeight(this.layoutMode === item.id ? FontWeight.Medium : FontWeight.Normal)
            .fontColor(this.layoutMode === item.id ? this.theme().onInv : $r('app.color.dm_ink_secondary'))
            .backgroundColor(this.layoutMode === item.id ? this.theme().inv : Color.Transparent)
            .shadow(this.segThumbShadow(this.layoutMode === item.id))
            .borderRadius(this.isPhone ? 7 : 8)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => this.setLayoutMode(item.id))
        }, (item: PeripheralLayoutOption) => `layout:${item.id}`)
      }
      .height(this.isPhone ? 30 : 32)
      .padding(2.5)
      .backgroundColor($r('app.color.dm_subtle'))
      .borderRadius(this.isPhone ? 9 : 10)
      .flexShrink(0)
      .alignItems(VerticalAlign.Center)

      if (this.isPhone) {
        Button({ type: ButtonType.Normal }) {
          StudioGlyph({
            name: 'settings',
            glyphSize: 15,
            color: this.tuningPanelExpanded ? $r('app.color.dm_accent') : $r('app.color.dm_ink_secondary')
          })
        }
        .width(30)
        .height(30)
        .backgroundColor(this.tuningPanelExpanded ? $r('app.color.dm_accent_soft') : $r('app.color.dm_surface'))
        .border({
          width: 0.8,
          color: this.tuningPanelExpanded ? $r('app.color.dm_accent_border') : $r('app.color.dm_hairline')
        })
        .borderRadius(9)
        .flexShrink(0)
        .accessibilityText('键鼠调校与键位设置')
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => this.toggleTuningPanel())
      } else {
        Button({ type: ButtonType.Normal }) {
          Row({ space: 4 }) {
            StudioGlyph({
              name: 'settings',
              glyphSize: 15,
              color: this.tuningPanelExpanded ? $r('app.color.dm_accent') : $r('app.color.dm_ink_secondary')
            })
            Text('调校')
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.tuningPanelExpanded ? $r('app.color.dm_accent') : $r('app.color.dm_ink_secondary'))
          }
          .alignItems(VerticalAlign.Center)
        }
        .height(32)
        .padding({ left: 9, right: 10 })
        .backgroundColor(this.tuningPanelExpanded ? $r('app.color.dm_accent_soft') : $r('app.color.dm_surface'))
        .border({
          width: 0.8,
          color: this.tuningPanelExpanded ? $r('app.color.dm_accent_border') : $r('app.color.dm_hairline')
        })
        .borderRadius(10)
        .flexShrink(0)
        .accessibilityText('键鼠调校与键位设置')
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => this.toggleTuningPanel())
      }

      Button('切回副屏', { type: ButtonType.Normal })
        .height(this.isPhone ? 30 : 32)
        .padding({ left: this.isPhone ? 9.5 : 11, right: this.isPhone ? 9.5 : 11 })
        .fontSize(this.isPhone ? 11.5 : 12)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_accent_fg'))
        .backgroundColor($r('app.color.dm_accent'))
        .borderRadius(this.isPhone ? 9 : 10)
        .shadow({ radius: 8, color: '#382E7BFF', offsetX: 0, offsetY: 2 })
        .flexShrink(0)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => {
          this.emitSafetyReleaseAll();
          this.onSwitchToDisplay();
        })
    }
    .width('100%')
    .height(this.isPhone ? 38 : 44)
    .padding({ left: 4, right: 4 })
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private reconnectBanner() {
    Row({ space: 8 }) {
      Row()
        .width(7)
        .height(7)
        .borderRadius(3.5)
        .backgroundColor(this.reconnectState === 'failed' ? $r('app.color.dm_danger') : $r('app.color.dm_warning'))
        .flexShrink(0)
      Text(this.reconnectState === 'failed'
        ? '自动重连失败，请检查数据线或电脑端状态'
        : (this.reconnectAttempt > 0
          ? `连接已断开，正在自动重连（第 ${this.reconnectAttempt}/${this.reconnectMaxAttempts} 次）…`
          : '连接已断开，正在自动重连…'))
        .fontSize(this.isPhone ? 11 : 12)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.reconnectState === 'failed' ? $r('app.color.dm_danger') : $r('app.color.dm_warning'))
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
        .layoutWeight(1)

      Button(this.reconnectState === 'failed' ? '重新连接' : '立即重试', { type: ButtonType.Normal })
        .height(this.isPhone ? 24 : 26)
        .padding({ left: 10, right: 10 })
        .fontSize(this.isPhone ? 10.5 : 11.5)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_accent_fg'))
        .backgroundColor($r('app.color.dm_accent'))
        .borderRadius(7)
        .flexShrink(0)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => this.onRetryReconnect())

      Button('返回首页', { type: ButtonType.Normal })
        .height(this.isPhone ? 24 : 26)
        .padding({ left: 9, right: 9 })
        .fontSize(this.isPhone ? 10.5 : 11.5)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_ink_secondary'))
        .backgroundColor($r('app.color.dm_subtle'))
        .border({ width: 0.7, color: $r('app.color.dm_hairline') })
        .borderRadius(7)
        .flexShrink(0)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => {
          this.emitSafetyReleaseAll();
          this.onReturnHome();
        })
    }
    .width('100%')
    .padding({ left: 12, right: 10, top: 6, bottom: 6 })
    .backgroundColor(this.reconnectState === 'failed' ? $r('app.color.dm_danger_soft') : $r('app.color.dm_warning_soft'))
    .border({
      width: 0.8,
      color: this.reconnectState === 'failed' ? $r('app.color.dm_danger_border') : $r('app.color.dm_warning_border')
    })
    .borderRadius(11)
    .alignItems(VerticalAlign.Center)
    .flexShrink(0)
  }

  build() {
    Stack({ alignContent: Alignment.Center }) {
      Column({ space: this.isPhone ? 6 : 8 }) {
        this.topToolbar()

        if (this.reconnectState !== 'connected') {
          this.reconnectBanner()
        }

        if (this.tuningPanelExpanded) {
          this.tuningDrawer()
        }

        TouchBarPanel({
          osLayout: this.osLayout,
          isPhone: this.isPhone,
          keyboardHaptics: this.keyboardHaptics,
          fnActive: this.fnActive,
          expandedDeck: this.layoutMode === 'keyboard' && this.touchBarExpanded,
          reconnectToken: this.reconnectToken,
          config: this.touchBarConfig,
          recentApps: this.touchBarRecentApps,
          releaseModifiersToken: this.localReleaseModifiersToken,
          modifierBridge: this.modifierBridge,
          onTouchBarActivity: () => {
            this.palmClock.lastKeyDownAtMs = Date.now();
          },
          onRequestOpenEditor: (sceneId: string) => {
            this.openTouchBarEditor(sceneId);
          },
          onClipboardTextSent: (text: string) => {
            this.onTouchBarClipboardTextSent(text);
          },
          onRecentAppsChanged: (next: Array<TouchBarRecentApp>) => {
            this.handleTouchBarRecentAppsChange(next);
          },
          onActiveSceneChanged: (sceneId: string, sceneName: string) => {
            this.activeSceneId = sceneId;
            this.activeSceneName = sceneName;
          },
          onForegroundAppChanged: (appId: string, appName: string) => {
            this.foregroundAppId = appId;
            this.foregroundAppName = appName;
          }
        })

        if (this.layoutMode === 'keyboard' || (this.isPhone && this.layoutMode === 'split')) {
          if (!this.isPhone) {
            Column()
              .width('100%')
              .layoutWeight(this.touchBarExpanded ? 25 : 33)
          }

          Column() {
            KeyboardPanel({
              osLayout: this.osLayout,
              includeFunctionRow: true,
              isPhone: this.isPhone,
              keyboardHaptics: this.keyboardHaptics,
              palmClock: this.palmClock,
              modifierBridge: this.modifierBridge,
              onFnActiveChange: (active: boolean) => {
                this.fnActive = active;
              }
            })
          }
          .width('100%')
          .layoutWeight(this.isPhone ? 1 : 67)
        } else if (this.layoutMode === 'split') {
          Column() {
            KeyboardPanel({
              osLayout: this.osLayout,
              includeFunctionRow: false,
              isPhone: this.isPhone,
              keyboardHaptics: this.keyboardHaptics,
              palmClock: this.palmClock,
              modifierBridge: this.modifierBridge,
              onFnActiveChange: (active: boolean) => {
                this.fnActive = active;
              }
            })
          }
          .width('100%')
          .layoutWeight(56)

          Row({ space: this.isPhone ? 8 : 12 }) {
            Column() {
              this.palmRestDeck('掌托区')
            }
            .height('100%')
            .layoutWeight(this.isPhone ? 18 : 25)

            Column() {
              TrackpadPanel({
                isPhone: this.isPhone,
                keyboardHaptics: this.keyboardHaptics,
                trackpadSpeed: this.trackpadSpeed,
                trackpadScrollSpeed: this.trackpadScrollSpeed,
                threeFingerGestureEnabled: this.threeFingerGestureEnabled,
                fourFingerMissionControlEnabled: this.fourFingerMissionControlEnabled,
                palmClock: this.palmClock
              })
            }
            .height('100%')
            .layoutWeight(this.isPhone ? 64 : 50)

            Column() {
              this.palmRestDeck('掌托区')
            }
            .height('100%')
            .layoutWeight(this.isPhone ? 18 : 25)
          }
          .width('100%')
          .layoutWeight(44)
        } else {
          Column() {
            TrackpadPanel({
              isPhone: this.isPhone,
              keyboardHaptics: this.keyboardHaptics,
              trackpadSpeed: this.trackpadSpeed,
              trackpadScrollSpeed: this.trackpadScrollSpeed,
              threeFingerGestureEnabled: this.threeFingerGestureEnabled,
              fourFingerMissionControlEnabled: this.fourFingerMissionControlEnabled,
              palmClock: this.palmClock
            })
          }
          .width('100%')
          .layoutWeight(1)
        }
      }
      .width('100%')
      .height('100%')
      .padding({
        left: Math.max(this.isPhone ? 10 : 16, this.padLeft),
        right: Math.max(this.isPhone ? 10 : 16, this.padRight),
        top: Math.max(6, this.padTop),
        bottom: Math.max(8, this.padBottom)
      })
      .backgroundColor($r('app.color.dm_canvas'))

      if (this.touchBarEditorOpen) {
        TouchBarEditorModal({
          config: this.touchBarConfig,
          recentApps: this.touchBarRecentApps,
          isMac: this.osLayout === 'macos',
          isPhone: this.isPhone,
          initialSceneId: this.activeSceneId,
          foregroundAppId: this.foregroundAppId,
          foregroundAppName: this.foregroundAppName,
          onChangeConfig: (next: TouchBarConfig) => {
            this.handleTouchBarConfigChange(next);
          },
          onClose: () => {
            this.closeTouchBarEditor();
          }
        })
      }
    }
    .width('100%')
    .height('100%')
  }
}
