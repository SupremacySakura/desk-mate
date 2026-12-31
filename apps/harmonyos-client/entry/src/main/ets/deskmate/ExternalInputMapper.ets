import {
  HID_FLAG_KEY_DOWN,
  HID_FLAG_KEY_REPEAT,
  HID_FLAG_RELEASE_ALL,
  HID_MOD_ALT,
  HID_MOD_CTRL,
  HID_MOD_META,
  HID_MOD_SHIFT,
  KEY_KIND,
  MOUSE_ACTION_BUTTON_DOWN,
  MOUSE_ACTION_BUTTON_UP,
  MOUSE_ACTION_MOVE,
  MOUSE_ACTION_RELEASE_ALL,
  MOUSE_ACTION_SCROLL,
  MOUSE_BUTTON_BACK,
  MOUSE_BUTTON_FORWARD,
  MOUSE_BUTTON_LEFT,
  MOUSE_BUTTON_MIDDLE,
  MOUSE_BUTTON_RIGHT,
  MOUSE_FLAG_HAS_POSITION,
  MOUSE_FLAG_PRIMARY_SCREEN,
  MOUSE_FLAG_RELATIVE,
  MOUSE_FLAG_SMOOTH_SCROLL,
  MOUSE_KIND
} from './KeyboardLayout';

export type ExternalMouseAction = 'press' | 'release' | 'move' | 'hover' | 'cancel';

export interface ExternalWireInputEvent {
  kind: number;
  pointerId: number;
  flags: number;
  x: number;
  y: number;
  dx: number;
  dy: number;
  keycode: number;
}

const OHOS_MOUSE_BUTTON_LEFT: number = 1;
const OHOS_MOUSE_BUTTON_RIGHT: number = 2;
const OHOS_MOUSE_BUTTON_MIDDLE: number = 4;
const OHOS_MOUSE_BUTTON_BACK: number = 8;
const OHOS_MOUSE_BUTTON_FORWARD: number = 16;

function clamp01(value: number): number {
  if (!Number.isFinite(value)) {
    return 0;
  }
  if (value < 0) {
    return 0;
  }
  if (value > 1) {
    return 1;
  }
  return value;
}

function normalizeAxis(pos: number, extent: number): number {
  if (!Number.isFinite(pos) || !Number.isFinite(extent) || extent <= 0) {
    return 0;
  }
  return clamp01(pos / extent);
}

/**
 * Maps an official OpenHarmony `@ohos.multimodalInput.keyCode` numeric value
 * to its USB HID Keyboard/Keypad usage code (Usage Page 0x07).
 * Returns 0 for unmapped/unsupported keys.
 */
export function mapHarmonyKeyCodeToHidUsage(keyCode: number): number {
  // Letters A-Z: 2017..2042 -> 0x04..0x1D
  if (keyCode >= 2017 && keyCode <= 2042) {
    return 0x04 + (keyCode - 2017);
  }
  // Digits 1-9: 2001..2009 -> 0x1E..0x26, Digit 0: 2000 -> 0x27
  if (keyCode === 2000) {
    return 0x27;
  }
  if (keyCode >= 2001 && keyCode <= 2009) {
    return 0x1E + (keyCode - 2001);
  }
  // Function keys F1-F12: 2090..2101 -> 0x3A..0x45
  if (keyCode >= 2090 && keyCode <= 2101) {
    return 0x3A + (keyCode - 2090);
  }
  switch (keyCode) {
    // Navigation & editing
    case 2054: return 0x28; // Enter
    case 2070: return 0x29; // Escape
    case 2055: return 0x2A; // Backspace / DEL
    case 2049: return 0x2B; // Tab
    case 2050: return 0x2C; // Space
    case 2071: return 0x4C; // ForwardDelete
    case 2083: return 0x49; // Insert
    case 2081: return 0x4A; // Home / MoveHome
    case 2082: return 0x4D; // End / MoveEnd
    case 2068: return 0x4B; // PageUp
    case 2069: return 0x4E; // PageDown
    case 2012: return 0x52; // DpadUp
    case 2013: return 0x51; // DpadDown
    case 2014: return 0x50; // DpadLeft
    case 2015: return 0x4F; // DpadRight
    case 2074: return 0x39; // CapsLock
    case 2079: return 0x46; // PrintScreen / Sysrq
    case 2075: return 0x47; // ScrollLock
    case 2080: return 0x48; // Break / Pause

    // Punctuation
    case 2057: return 0x2D; // Minus
    case 2058: return 0x2E; // Equals
    case 2059: return 0x2F; // LeftBracket
    case 2060: return 0x30; // RightBracket
    case 2061: return 0x31; // Backslash
    case 2062: return 0x33; // Semicolon
    case 2063: return 0x34; // Apostrophe
    case 2056: return 0x35; // Grave
    case 2043: return 0x36; // Comma
    case 2044: return 0x37; // Period
    case 2064: return 0x38; // Slash

    // Modifiers
    case 2072: return 0xE0; // CtrlLeft
    case 2073: return 0xE4; // CtrlRight
    case 2047: return 0xE1; // ShiftLeft
    case 2048: return 0xE5; // ShiftRight
    case 2045: return 0xE2; // AltLeft
    case 2046: return 0xE6; // AltRight
    case 2076: return 0xE3; // MetaLeft
    case 2077: return 0xE7; // MetaRight

    // Numpad (OpenHarmony KeyCode 2102..2120)
    case 2102: return 0x53; // NumLock
    case 2103: return 0x62; // Numpad 0
    case 2104: return 0x59; // Numpad 1
    case 2105: return 0x5A; // Numpad 2
    case 2106: return 0x5B; // Numpad 3
    case 2107: return 0x5C; // Numpad 4
    case 2108: return 0x5D; // Numpad 5
    case 2109: return 0x5E; // Numpad 6
    case 2110: return 0x5F; // Numpad 7
    case 2111: return 0x60; // Numpad 8
    case 2112: return 0x61; // Numpad 9
    case 2113: return 0x54; // Numpad Divide
    case 2114: return 0x55; // Numpad Multiply
    case 2115: return 0x56; // Numpad Subtract
    case 2116: return 0x57; // Numpad Add
    case 2117: return 0x63; // Numpad Dot
    case 2118: return 0x85; // Numpad Comma
    case 2119: return 0x58; // Numpad Enter
    case 2120: return 0x67; // Numpad Equals

    default: return 0;
  }
}

export function applySwapCtrlMeta(hidUsage: number, swapCtrlMeta: boolean): number {
  if (!swapCtrlMeta) {
    return hidUsage;
  }
  if (hidUsage === 0xE0) {
    return 0xE3;
  }
  if (hidUsage === 0xE4) {
    return 0xE7;
  }
  if (hidUsage === 0xE3) {
    return 0xE0;
  }
  if (hidUsage === 0xE7) {
    return 0xE4;
  }
  return hidUsage;
}

export function modifierBitForHidUsage(hidUsage: number): number {
  if (hidUsage === 0xE1 || hidUsage === 0xE5) {
    return HID_MOD_SHIFT;
  }
  if (hidUsage === 0xE0 || hidUsage === 0xE4) {
    return HID_MOD_CTRL;
  }
  if (hidUsage === 0xE2 || hidUsage === 0xE6) {
    return HID_MOD_ALT;
  }
  if (hidUsage === 0xE3 || hidUsage === 0xE7) {
    return HID_MOD_META;
  }
  return 0;
}

export function mapOhosMouseButtonToWire(ohosButton: number): number {
  switch (ohosButton) {
    case OHOS_MOUSE_BUTTON_LEFT: return MOUSE_BUTTON_LEFT;
    case OHOS_MOUSE_BUTTON_RIGHT: return MOUSE_BUTTON_RIGHT;
    case OHOS_MOUSE_BUTTON_MIDDLE: return MOUSE_BUTTON_MIDDLE;
    case OHOS_MOUSE_BUTTON_BACK: return MOUSE_BUTTON_BACK;
    case OHOS_MOUSE_BUTTON_FORWARD: return MOUSE_BUTTON_FORWARD;
    default: return 0;
  }
}

function makeWireEvent(
  kind: number,
  pointerId: number,
  flags: number,
  x: number,
  y: number,
  dx: number,
  dy: number,
  keycode: number
): ExternalWireInputEvent {
  return {
    kind: kind,
    pointerId: pointerId,
    flags: flags,
    x: x,
    y: y,
    dx: dx,
    dy: dy,
    keycode: keycode
  };
}

/**
 * Stateful translator from HarmonyOS external keyboard/mouse/axis events
 * to DeskMate wire input events (`KEY_KIND = 6` and `MOUSE_KIND = 8`).
 * Zero ArkUI or `@kit.*` imports so it can be unit-tested offline.
 */
export class ExternalInputSession {
  // Maps raw HID usage -> mapped HID usage sent on key-down so toggling
  // swapCtrlMeta mid-hold still releases the exact usage that was pressed.
  private pressedKeys: Map<number, number> = new Map<number, number>();
  private heldModMask: number = 0;
  private pressedButtonMask: number = 0;
  private hasLastPos: boolean = false;
  private lastX: number = 0;
  private lastY: number = 0;

  private recomputeModifierMask(): void {
    let mask: number = 0;
    this.pressedKeys.forEach((mappedUsage: number) => {
      mask |= modifierBitForHidUsage(mappedUsage);
    });
    this.heldModMask = mask;
  }

  public getHeldModifierMask(): number {
    return this.heldModMask;
  }

  public getPressedButtonMask(): number {
    return this.pressedButtonMask;
  }

  public isKeyCodePressed(keyCode: number): boolean {
    const rawUsage: number = mapHarmonyKeyCodeToHidUsage(keyCode);
    if (rawUsage === 0) {
      return false;
    }
    return this.pressedKeys.has(rawUsage);
  }

  public hasActiveInput(): boolean {
    return this.pressedKeys.size > 0 || this.pressedButtonMask !== 0;
  }

  public resetPointerAnchor(): void {
    this.hasLastPos = false;
  }

  public handleKeyEvent(
    keyCode: number,
    isDown: boolean,
    isRepeat: boolean,
    swapCtrlMeta: boolean
  ): ExternalWireInputEvent | undefined {
    const rawUsage: number = mapHarmonyKeyCodeToHidUsage(keyCode);
    if (rawUsage === 0) {
      return undefined;
    }
    if (isDown) {
      const existing: number | undefined = this.pressedKeys.get(rawUsage);
      const mappedUsage: number = existing !== undefined
        ? existing
        : applySwapCtrlMeta(rawUsage, swapCtrlMeta);
      this.pressedKeys.set(rawUsage, mappedUsage);
      this.recomputeModifierMask();
      let flags: number = this.heldModMask | HID_FLAG_KEY_DOWN;
      if (isRepeat) {
        flags |= HID_FLAG_KEY_REPEAT;
      }
      return makeWireEvent(KEY_KIND, 0, flags, 0, 0, 0, 0, mappedUsage);
    }

    const existing: number | undefined = this.pressedKeys.get(rawUsage);
    const mappedUsage: number = existing !== undefined
      ? existing
      : applySwapCtrlMeta(rawUsage, swapCtrlMeta);
    this.pressedKeys.delete(rawUsage);
    this.recomputeModifierMask();
    return makeWireEvent(KEY_KIND, 0, this.heldModMask, 0, 0, 0, 0, mappedUsage);
  }

  public handleMouseEvent(
    action: ExternalMouseAction,
    button: number,
    xVp: number,
    yVp: number,
    viewWidthVp: number,
    viewHeightVp: number,
    relativeMode: boolean,
    primaryScreen: boolean,
    speedGain: number
  ): Array<ExternalWireInputEvent> {
    if (action === 'cancel') {
      this.pressedButtonMask = 0;
      this.hasLastPos = false;
      return [makeWireEvent(MOUSE_KIND, MOUSE_ACTION_RELEASE_ALL, 0, 0, 0, 0, 0, 0)];
    }

    const normX: number = normalizeAxis(xVp, viewWidthVp);
    const normY: number = normalizeAxis(yVp, viewHeightVp);

    if (action === 'press' || action === 'release') {
      const wireBtn: number = mapOhosMouseButtonToWire(button);
      if (wireBtn === 0) {
        return [];
      }
      const btnBit: number = 1 << (wireBtn - 1);
      if (action === 'press') {
        this.pressedButtonMask |= btnBit;
      } else {
        this.pressedButtonMask &= ~btnBit;
      }
      if (Number.isFinite(xVp) && Number.isFinite(yVp)) {
        this.lastX = xVp;
        this.lastY = yVp;
        this.hasLastPos = true;
      }
      const wireAction: number = action === 'press' ? MOUSE_ACTION_BUTTON_DOWN : MOUSE_ACTION_BUTTON_UP;
      if (relativeMode) {
        return [makeWireEvent(MOUSE_KIND, wireAction, MOUSE_FLAG_RELATIVE, 0, 0, 0, 0, wireBtn)];
      }
      let flags: number = MOUSE_FLAG_HAS_POSITION;
      if (primaryScreen) {
        flags |= MOUSE_FLAG_PRIMARY_SCREEN;
      }
      return [makeWireEvent(MOUSE_KIND, wireAction, flags, normX, normY, 0, 0, wireBtn)];
    }

    // move or hover
    if (!Number.isFinite(xVp) || !Number.isFinite(yVp)) {
      return [];
    }
    if (relativeMode) {
      if (!this.hasLastPos) {
        this.lastX = xVp;
        this.lastY = yVp;
        this.hasLastPos = true;
        return [];
      }
      const rawDx: number = xVp - this.lastX;
      const rawDy: number = yVp - this.lastY;
      this.lastX = xVp;
      this.lastY = yVp;
      const gain: number = Number.isFinite(speedGain) && speedGain > 0 ? speedGain : 1.0;
      const dx: number = rawDx * gain;
      const dy: number = rawDy * gain;
      if (dx === 0 && dy === 0) {
        return [];
      }
      return [makeWireEvent(
        MOUSE_KIND,
        MOUSE_ACTION_MOVE,
        MOUSE_FLAG_RELATIVE,
        0,
        0,
        dx,
        dy,
        this.pressedButtonMask
      )];
    }

    this.lastX = xVp;
    this.lastY = yVp;
    this.hasLastPos = true;
    const flags: number = primaryScreen ? MOUSE_FLAG_PRIMARY_SCREEN : 0;
    return [makeWireEvent(
      MOUSE_KIND,
      MOUSE_ACTION_MOVE,
      flags,
      normX,
      normY,
      0,
      0,
      this.pressedButtonMask
    )];
  }

  public handleScrollEvent(
    deltaX: number,
    deltaY: number,
    xVp: number,
    yVp: number,
    viewWidthVp: number,
    viewHeightVp: number,
    relativeMode: boolean,
    naturalScroll: boolean,
    primaryScreen: boolean,
    smoothScroll: boolean = true
  ): ExternalWireInputEvent | undefined {
    const validX: boolean = Number.isFinite(deltaX);
    const validY: boolean = Number.isFinite(deltaY);
    if (!validX && !validY) {
      return undefined;
    }
    const rawX: number = validX ? deltaX : 0;
    const rawY: number = validY ? deltaY : 0;
    const sx: number = naturalScroll ? -rawX : rawX;
    const sy: number = naturalScroll ? -rawY : rawY;
    if (sx === 0 && sy === 0) {
      return undefined;
    }
    const scrollFlag: number = smoothScroll ? MOUSE_FLAG_SMOOTH_SCROLL : 0;
    if (relativeMode) {
      return makeWireEvent(
        MOUSE_KIND,
        MOUSE_ACTION_SCROLL,
        scrollFlag | MOUSE_FLAG_RELATIVE,
        0,
        0,
        sx,
        sy,
        this.pressedButtonMask
      );
    }
    const normX: number = normalizeAxis(xVp, viewWidthVp);
    const normY: number = normalizeAxis(yVp, viewHeightVp);
    let flags: number = scrollFlag | MOUSE_FLAG_HAS_POSITION;
    if (primaryScreen) {
      flags |= MOUSE_FLAG_PRIMARY_SCREEN;
    }
    return makeWireEvent(
      MOUSE_KIND,
      MOUSE_ACTION_SCROLL,
      flags,
      normX,
      normY,
      sx,
      sy,
      this.pressedButtonMask
    );
  }

  public buildReleaseAll(): Array<ExternalWireInputEvent> {
    const events: Array<ExternalWireInputEvent> = [];
    if (this.pressedKeys.size > 0) {
      events.push(makeWireEvent(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0));
    }
    if (this.pressedButtonMask !== 0) {
      events.push(makeWireEvent(MOUSE_KIND, MOUSE_ACTION_RELEASE_ALL, 0, 0, 0, 0, 0, 0));
    }
    this.pressedKeys.clear();
    this.heldModMask = 0;
    this.pressedButtonMask = 0;
    this.hasLastPos = false;
    return events;
  }
}
