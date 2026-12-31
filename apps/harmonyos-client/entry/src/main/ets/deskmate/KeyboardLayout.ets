export const HID_FLAG_KEY_DOWN: number = 0x0001;
export const HID_FLAG_KEY_REPEAT: number = 0x0002;
export const HID_FLAG_CONSUMER_PAGE: number = 0x0004;
export const HID_FLAG_RELEASE_ALL: number = 0x0008;
export const HID_MOD_SHIFT: number = 0x0010;
export const HID_MOD_CTRL: number = 0x0020;
export const HID_MOD_ALT: number = 0x0040;
export const HID_MOD_META: number = 0x0080;

export const HID_USAGE_FN: number = 0xFF;

export const TP_KIND_DOWN: number = 1;
export const TP_KIND_MOVE: number = 2;
export const TP_KIND_UP: number = 3;
export const TP_KIND_CANCEL: number = 4;
export const KEY_KIND: number = 6;
export const MOUSE_KIND: number = 8;

export const MOUSE_ACTION_MOVE: number = 1;
export const MOUSE_ACTION_BUTTON_DOWN: number = 2;
export const MOUSE_ACTION_BUTTON_UP: number = 3;
export const MOUSE_ACTION_SCROLL: number = 4;
export const MOUSE_ACTION_RELEASE_ALL: number = 5;

export const MOUSE_FLAG_RELATIVE: number = 0x0001;
export const MOUSE_FLAG_HAS_POSITION: number = 0x0002;
export const MOUSE_FLAG_SMOOTH_SCROLL: number = 0x0004;
export const MOUSE_FLAG_PRIMARY_SCREEN: number = 0x0010;

export const MOUSE_BUTTON_LEFT: number = 1;
export const MOUSE_BUTTON_RIGHT: number = 2;
export const MOUSE_BUTTON_MIDDLE: number = 3;
export const MOUSE_BUTTON_BACK: number = 4;
export const MOUSE_BUTTON_FORWARD: number = 5;

export const TP_FLAG_PRIMARY_BUTTON: number = 0x0001;
export const TP_FLAG_MULTI_TOUCH: number = 0x0002;
export const TP_FLAG_FRAME_COMMIT: number = 0x0004;
export const TP_FLAG_SURFACE: number = 0x0008;
export const TP_FLAG_BUTTON_EVENT: number = 0x0010;
export const TP_FLAG_CANVAS_TOUCH: number = 0x0020;
export const TP_FLAG_COUNT_SHIFT: number = 8;

export type KeyboardOsLayout = 'macos' | 'windows';

export interface KeyboardKeyDef {
  id: string;
  label: string;
  shiftLabel: string;
  hidUsage: number;
  weight: number;
  isModifier: boolean;
  modBit: number;
  isFn?: boolean;
  isAction?: boolean;
  isImeSwitch?: boolean;
  subRole?: 'up' | 'down' | 'left' | 'right';
  glyph?: string;
  splitBottomKey?: KeyboardKeyDef;
  rowIndex: number;
  colIndex: number;
  rowLength: number;
  weightBefore: number;
  rowTotalWeight: number;
}

export interface ToolbarActionKey {
  id: string;
  label: string;
  hidUsage: number;
  consumerPage: boolean;
}

export const TOOLBAR_FUNCTION_KEYS: Array<ToolbarActionKey> = [
  { id: 'tb_esc', label: 'Esc', hidUsage: 0x29, consumerPage: false },
  { id: 'tb_bri_down', label: '亮度-', hidUsage: 0x70, consumerPage: true },
  { id: 'tb_bri_up', label: '亮度+', hidUsage: 0x6F, consumerPage: true },
  { id: 'tb_vol_down', label: '音量-', hidUsage: 0xEA, consumerPage: true },
  { id: 'tb_vol_up', label: '音量+', hidUsage: 0xE9, consumerPage: true },
  { id: 'tb_mute', label: '静音', hidUsage: 0xE2, consumerPage: true },
  { id: 'tb_shot', label: '截屏', hidUsage: 0x20A, consumerPage: true }
];

/**
 * Maps a directional key role to its Quiet Glyph name so arrow keycaps render
 * as outlined monochrome glyphs instead of Unicode geometric shapes.
 */
function arrowGlyphForSubRole(subRole?: 'up' | 'down' | 'left' | 'right'): string | undefined {
  if (subRole === 'up') {
    return 'arrow-up';
  }
  if (subRole === 'down') {
    return 'arrow-down';
  }
  if (subRole === 'left') {
    return 'arrow-left';
  }
  if (subRole === 'right') {
    return 'arrow-right';
  }
  return undefined;
}

function k(
  id: string,
  label: string,
  hidUsage: number,
  weight: number = 1.0,
  shiftLabel: string = '',
  isModifier: boolean = false,
  modBit: number = 0,
  isAction: boolean = false,
  isFn: boolean = false,
  subRole?: 'up' | 'down' | 'left' | 'right',
  splitBottomKey?: KeyboardKeyDef,
  isImeSwitch: boolean = false
): KeyboardKeyDef {
  return {
    id: id,
    label: label,
    shiftLabel: shiftLabel,
    hidUsage: hidUsage,
    weight: weight,
    isModifier: isModifier,
    modBit: modBit,
    isFn: isFn,
    isAction: isAction,
    isImeSwitch: isImeSwitch,
    subRole: subRole,
    glyph: arrowGlyphForSubRole(subRole),
    splitBottomKey: splitBottomKey,
    rowIndex: 0,
    colIndex: 0,
    rowLength: 0,
    weightBefore: 0,
    rowTotalWeight: 0
  };
}

function finalizeRows(rows: Array<Array<KeyboardKeyDef>>): Array<Array<KeyboardKeyDef>> {
  for (let r: number = 0; r < rows.length; r++) {
    const row: Array<KeyboardKeyDef> = rows[r];
    let totalW: number = 0;
    for (let c: number = 0; c < row.length; c++) {
      totalW += row[c].weight;
    }
    let accum: number = 0;
    for (let c: number = 0; c < row.length; c++) {
      const def: KeyboardKeyDef = row[c];
      def.rowIndex = r;
      def.colIndex = c;
      def.rowLength = row.length;
      def.weightBefore = accum;
      def.rowTotalWeight = totalW;
      if (def.splitBottomKey !== undefined) {
        def.splitBottomKey.rowIndex = r;
        def.splitBottomKey.colIndex = c;
        def.splitBottomKey.rowLength = row.length;
        def.splitBottomKey.weightBefore = accum;
        def.splitBottomKey.rowTotalWeight = totalW;
      }
      accum += def.weight;
    }
  }
  return rows;
}

/**
 * MacBook Air ANSI 14.5u proportions across all rows:
 * Row 0 (optional F-row): esc(1.5) + F1..F12(12 * 13/12) = 14.5
 * Row 1: 1.0*13 + 1.5 = 14.5
 * Row 2: 1.5 + 1.0*13 = 14.5
 * Row 3: 1.75 + 1.0*11 + 1.75 = 14.5
 * Row 4: 2.25 + 1.0*10 + 2.25 = 14.5
 * Row 5: fn(1.0) + ctrl(1.0) + opt(1.0) + cmd(1.25) + space(5.0) + cmd(1.25) + opt(1.0) + arrows(1.0+1.0+1.0) = 14.5
 */
function createKeyboardRows(
  osLayout: KeyboardOsLayout,
  includeFunctionRow: boolean
): Array<Array<KeyboardKeyDef>> {
  const isMac: boolean = osLayout === 'macos';
  const fKeyWeight: number = 13.0 / 12.0;
  const row0: Array<KeyboardKeyDef> = [
    k('esc', isMac ? 'esc' : 'Esc', 0x29, 1.5, '', false, 0, true),
    k('f1', 'F1', 0x3A, fKeyWeight, '', false, 0, true),
    k('f2', 'F2', 0x3B, fKeyWeight, '', false, 0, true),
    k('f3', 'F3', 0x3C, fKeyWeight, '', false, 0, true),
    k('f4', 'F4', 0x3D, fKeyWeight, '', false, 0, true),
    k('f5', 'F5', 0x3E, fKeyWeight, '', false, 0, true),
    k('f6', 'F6', 0x3F, fKeyWeight, '', false, 0, true),
    k('f7', 'F7', 0x40, fKeyWeight, '', false, 0, true),
    k('f8', 'F8', 0x41, fKeyWeight, '', false, 0, true),
    k('f9', 'F9', 0x42, fKeyWeight, '', false, 0, true),
    k('f10', 'F10', 0x43, fKeyWeight, '', false, 0, true),
    k('f11', 'F11', 0x44, fKeyWeight, '', false, 0, true),
    k('f12', 'F12', 0x45, fKeyWeight, '', false, 0, true)
  ];

  const row1: Array<KeyboardKeyDef> = [
    k('grave', '`', 0x35, 1.0, '~'),
    k('n1', '1', 0x1E, 1.0, '!'),
    k('n2', '2', 0x1F, 1.0, '@'),
    k('n3', '3', 0x20, 1.0, '#'),
    k('n4', '4', 0x21, 1.0, '$'),
    k('n5', '5', 0x22, 1.0, '%'),
    k('n6', '6', 0x23, 1.0, '^'),
    k('n7', '7', 0x24, 1.0, '&'),
    k('n8', '8', 0x25, 1.0, '*'),
    k('n9', '9', 0x26, 1.0, '('),
    k('n0', '0', 0x27, 1.0, ')'),
    k('minus', '-', 0x2D, 1.0, '_'),
    k('equal', '=', 0x2E, 1.0, '+'),
    k('bksp', isMac ? 'delete' : '⌫', 0x2A, 1.5, '', false, 0, true)
  ];

  const row2: Array<KeyboardKeyDef> = [
    k('tab', isMac ? 'tab' : 'Tab', 0x2B, 1.5, '', false, 0, true),
    k('q', 'Q', 0x14, 1.0),
    k('w', 'W', 0x1A, 1.0),
    k('e', 'E', 0x08, 1.0),
    k('r', 'R', 0x15, 1.0),
    k('t', 'T', 0x17, 1.0),
    k('y', 'Y', 0x1C, 1.0),
    k('u', 'U', 0x18, 1.0),
    k('i', 'I', 0x0C, 1.0),
    k('o', 'O', 0x12, 1.0),
    k('p', 'P', 0x13, 1.0),
    k('lbr', '[', 0x2F, 1.0, '{'),
    k('rbr', ']', 0x30, 1.0, '}'),
    k('bslash', '\\', 0x31, 1.0, '|')
  ];

  const row3: Array<KeyboardKeyDef> = [
    k('caps', isMac ? '中/英' : 'Caps', 0x39, 1.75, '', false, 0, true, false, undefined, undefined, isMac),
    k('a', 'A', 0x04, 1.0),
    k('s', 'S', 0x16, 1.0),
    k('d', 'D', 0x07, 1.0),
    k('f', 'F', 0x09, 1.0),
    k('g', 'G', 0x0A, 1.0),
    k('h', 'H', 0x0B, 1.0),
    k('j', 'J', 0x0D, 1.0),
    k('k', 'K', 0x0E, 1.0),
    k('l', 'L', 0x0F, 1.0),
    k('semi', ';', 0x33, 1.0, ':'),
    k('quote', "'", 0x34, 1.0, '"'),
    k('enter', isMac ? 'return' : 'Enter', 0x28, 1.75, '', false, 0, true)
  ];

  const row4: Array<KeyboardKeyDef> = [
    k('lshift', isMac ? '⇧ shift' : 'Shift', 0xE1, 2.25, '', true, HID_MOD_SHIFT, true),
    k('z', 'Z', 0x1D, 1.0),
    k('x', 'X', 0x1B, 1.0),
    k('c', 'C', 0x06, 1.0),
    k('v', 'V', 0x19, 1.0),
    k('b', 'B', 0x05, 1.0),
    k('n', 'N', 0x11, 1.0),
    k('m', 'M', 0x10, 1.0),
    k('comma', ',', 0x36, 1.0, '<'),
    k('dot', '.', 0x37, 1.0, '>'),
    k('slash', '/', 0x38, 1.0, '?'),
    k('rshift', isMac ? 'shift ⇧' : 'Shift', 0xE5, 2.25, '', true, HID_MOD_SHIFT, true)
  ];

  const downArrow: KeyboardKeyDef = k('down', '下', 0x51, 1.0, '', false, 0, true, false, 'down');
  const upDownCluster: KeyboardKeyDef = k('up', '上', 0x52, 1.0, '', false, 0, true, false, 'up', downArrow);

  const row5: Array<KeyboardKeyDef> = isMac
    ? [
        k('fn', 'fn', HID_USAGE_FN, 1.0, '', false, 0, true, true),
        k('lctrl', '⌃', 0xE0, 1.0, '', true, HID_MOD_CTRL, true),
        k('lopt', '⌥', 0xE2, 1.0, '', true, HID_MOD_ALT, true),
        k('lcmd', '⌘', 0xE3, 1.25, '', true, HID_MOD_META, true),
        k('space', '', 0x2C, 5.0),
        k('rcmd', '⌘', 0xE7, 1.25, '', true, HID_MOD_META, true),
        k('ropt', '⌥', 0xE6, 1.0, '', true, HID_MOD_ALT, true),
        k('left', '左', 0x50, 1.0, '', false, 0, true, false, 'left'),
        upDownCluster,
        k('right', '右', 0x4F, 1.0, '', false, 0, true, false, 'right')
      ]
    : [
        k('fn', 'Fn', HID_USAGE_FN, 1.0, '', false, 0, true, true),
        k('lctrl', 'Ctrl', 0xE0, 1.0, '', true, HID_MOD_CTRL, true),
        k('lwin', '⊞', 0xE3, 1.0, '', true, HID_MOD_META, true),
        k('lalt', 'Alt', 0xE2, 1.25, '', true, HID_MOD_ALT, true),
        k('space', '', 0x2C, 5.0),
        k('ralt', 'Alt', 0xE6, 1.25, '', true, HID_MOD_ALT, true),
        k('rctrl', 'Ctrl', 0xE4, 1.0, '', true, HID_MOD_CTRL, true),
        k('left', '左', 0x50, 1.0, '', false, 0, true, false, 'left'),
        upDownCluster,
        k('right', '右', 0x4F, 1.0, '', false, 0, true, false, 'right')
      ];

  return finalizeRows(
    includeFunctionRow ? [row0, row1, row2, row3, row4, row5] : [row1, row2, row3, row4, row5]
  );
}

/**
 * Resolves MacBook-style Fn combo usages when Fn is held:
 * - 1..0, -, = -> F1..F12
 * - Backspace -> Forward Delete (0x4C)
 * - Left/Right/Up/Down -> Home/End/PageUp/PageDown
 */
export function resolveFnComboUsage(hidUsage: number): number | undefined {
  if (hidUsage >= 0x1E && hidUsage <= 0x27) {
    // 1..0 -> F1..F10 (0x3A..0x43)
    return 0x3A + (hidUsage - 0x1E);
  }
  if (hidUsage === 0x2D) {
    return 0x44; // - -> F11
  }
  if (hidUsage === 0x2E) {
    return 0x45; // = -> F12
  }
  if (hidUsage === 0x2A) {
    return 0x4C; // Backspace -> Forward Delete
  }
  if (hidUsage === 0x50) {
    return 0x4A; // Left -> Home
  }
  if (hidUsage === 0x4F) {
    return 0x4D; // Right -> End
  }
  if (hidUsage === 0x52) {
    return 0x4B; // Up -> PageUp
  }
  if (hidUsage === 0x51) {
    return 0x4E; // Down -> PageDown
  }
  return undefined;
}

const MAC_KEYBOARD_ROWS: Array<Array<KeyboardKeyDef>> = createKeyboardRows('macos', false);
const WIN_KEYBOARD_ROWS: Array<Array<KeyboardKeyDef>> = createKeyboardRows('windows', false);
const MAC_KEYBOARD_ROWS_WITH_FN: Array<Array<KeyboardKeyDef>> = createKeyboardRows('macos', true);
const WIN_KEYBOARD_ROWS_WITH_FN: Array<Array<KeyboardKeyDef>> = createKeyboardRows('windows', true);

export function buildLaptopKeyboardRows(
  osLayout: KeyboardOsLayout,
  includeFunctionRow: boolean = false
): Array<Array<KeyboardKeyDef>> {
  if (includeFunctionRow) {
    return osLayout === 'macos' ? MAC_KEYBOARD_ROWS_WITH_FN : WIN_KEYBOARD_ROWS_WITH_FN;
  }
  return osLayout === 'macos' ? MAC_KEYBOARD_ROWS : WIN_KEYBOARD_ROWS;
}

export function trackpadBackendLabel(backend: string | undefined): string {
  if (backend === 'native_virtual_hid') {
    return '原生妙控板 HID';
  }
  if (backend === 'quartz_compatible') {
    return 'Quartz 兼容触控';
  }
  if (backend === 'simulated_physics') {
    return '物理引擎模拟';
  }
  return '触控板已就绪';
}
