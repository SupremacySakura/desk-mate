import native from 'libdeskmate_device.so';
import {
  buildLaptopKeyboardRows,
  HID_FLAG_KEY_DOWN,
  HID_MOD_ALT,
  HID_MOD_CTRL,
  HID_MOD_META,
  HID_MOD_SHIFT,
  HID_USAGE_FN,
  KEY_KIND,
  KeyboardKeyDef,
  KeyboardOsLayout,
  resolveFnComboUsage
} from '../deskmate/KeyboardLayout';
import { StudioGlyph } from './StudioGlyph';
import { TB_ACTION_SWITCH_IME, TouchBarModifierBridge } from './TouchBarPanel';
import { KeyboardPalmClock, triggerSoftKeyHaptic } from '../deskmate/KeyboardFeedback';
import {
  ACCENT_PRESET_STORAGE_KEY,
  APPEARANCE_MODE_STORAGE_KEY,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  hexWithAlpha,
  OinkPalette,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY
} from '../deskmate/ThemeTokens';

interface ActiveKeyboardTouch {
  touchId: number;
  key: KeyboardKeyDef;
  sentUsage: number;
  downAtMs: number;
  wasLockedOnDown: boolean;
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

const DOUBLE_TAP_LOCK_WINDOW_MS: number = 320;

/**
 * Pure static 5/6-row MacBook Air keyboard grid with zero pressed-key state.
 * Never re-renders during typing or trackpad motion.
 */
@Component
struct StaticKeyboardGrid {
  @Prop osLayout: KeyboardOsLayout = 'macos';
  @Prop isPhone: boolean = false;
  @Prop includeFunctionRow: boolean = false;
  @Prop translucentSurface: boolean = false;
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

  @Builder
  private keycapContent(key: KeyboardKeyDef, fontSize: number) {
    if (key.glyph !== undefined) {
      StudioGlyph({
        name: key.glyph,
        glyphSize: fontSize + 2,
        color: this.theme().text
      })
    } else {
      Text(key.label)
        .fontSize(fontSize)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.theme().text)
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
                .backgroundColor(
                  this.translucentSurface
                    ? hexWithAlpha(this.theme().well, 0xB8)
                    : this.theme().well
                )
                .border({ width: 0.8, color: this.theme().border })
                .borderRadius(this.isPhone ? 5 : 6)

                Stack({ alignContent: Alignment.Center }) {
                  this.keycapContent(key.splitBottomKey, this.isPhone ? 8.5 : 9.5)
                }
                .width('100%')
                .layoutWeight(1)
                .backgroundColor(
                  this.translucentSurface
                    ? hexWithAlpha(this.theme().well, 0xB8)
                    : this.theme().well
                )
                .border({ width: 0.8, color: this.theme().border })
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
                      .fontColor(this.theme().text3)
                    Text(key.label)
                      .fontSize(12.5)
                      .fontWeight(FontWeight.Medium)
                      .fontColor(this.theme().text)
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
                  ? (this.translucentSurface ? hexWithAlpha(this.theme().well, 0xB8) : this.theme().well)
                  : (this.translucentSurface ? hexWithAlpha(this.theme().card, 0xCC) : this.theme().card)
              )
              .border({ width: 0.8, color: this.theme().border })
              .borderRadius(this.isPhone ? 7 : 9)
              .shadow(
                key.isAction || key.isModifier || key.isFn
                  ? { radius: 0, color: Color.Transparent, offsetX: 0, offsetY: 0 }
                  : { radius: 2, color: '#14000000', offsetX: 0, offsetY: 1 }
              )
            }
          }, (key: KeyboardKeyDef) => `${this.osLayout}-${this.includeFunctionRow ? 1 : 0}-${this.translucentSurface ? 't' : 's'}-${this.theme().isDark ? 'd' : 'l'}-${key.id}`)
        }
        .width('100%')
        .layoutWeight(1)
      }, (_row: Array<KeyboardKeyDef>, index: number) => `row-${this.osLayout}-${this.includeFunctionRow ? 1 : 0}-${this.translucentSurface ? 't' : 's'}-${this.theme().isDark ? 'd' : 'l'}-${index}`)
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
export struct KeyboardPanel {
  @Prop @Watch('onLayoutChanged') osLayout: KeyboardOsLayout = 'macos';
  @Prop @Watch('onLayoutChanged') includeFunctionRow: boolean = false;
  @Prop isPhone: boolean = false;
  @Prop keyboardHaptics: boolean = true;
  @Prop translucentSurface: boolean = false;
  palmClock: KeyboardPalmClock = new KeyboardPalmClock();
  modifierBridge: TouchBarModifierBridge = new TouchBarModifierBridge();
  @Prop @Watch('onResetTokenChanged') resetToken: number = 0;
  onFnActiveChange: (active: boolean) => void = () => {};

  @State private highlights: Array<KeyHighlightRect> = [];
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

  onResetTokenChanged(): void {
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
        includeFunctionRow: this.includeFunctionRow,
        translucentSurface: this.translucentSurface
      })

      ForEach(this.highlights, (hl: KeyHighlightRect) => {
        Stack({ alignContent: Alignment.TopStart }) {
          if (hl.locked) {
            Row()
              .width(5)
              .height(5)
              .borderRadius(2.5)
              .backgroundColor(this.theme().primary)
              .margin({ left: 6, top: 5 })
          }
        }
        .position({ x: hl.x, y: hl.y })
        .width(hl.w)
        .height(hl.h)
        .backgroundColor(hl.locked
          ? hexWithAlpha(this.theme().primary, 0x4A)
          : hexWithAlpha(this.theme().primary, 0x36))
        .border({ width: hl.locked ? 1.5 : 1.15, color: this.theme().primary })
        .borderRadius(hl.isSplitArrow ? (this.isPhone ? 5 : 6) : (this.isPhone ? 7 : 9))
        .shadow({
          radius: hl.locked ? 8 : 6,
          color: hexWithAlpha(this.theme().primary, 0x44),
          offsetX: 0,
          offsetY: 0
        })
        .hitTestBehavior(HitTestMode.None)
      }, (hl: KeyHighlightRect) => hl.id)
    }
    .width('100%')
    .height('100%')
    .backgroundColor(
      this.translucentSurface
        ? hexWithAlpha(this.theme().bg, 0xB8)
        : this.theme().bg
    )
    .backgroundBlurStyle(
      this.translucentSurface ? BlurStyle.BACKGROUND_THIN : BlurStyle.NONE,
      {
        colorMode: this.theme().isDark ? ThemeColorMode.DARK : ThemeColorMode.LIGHT,
        adaptiveColor: AdaptiveColor.DEFAULT,
        scale: 0.85
      }
    )
    .border({ width: 0.8, color: this.theme().border })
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
