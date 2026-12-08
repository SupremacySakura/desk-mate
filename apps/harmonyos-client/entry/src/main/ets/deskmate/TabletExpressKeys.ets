import {
  HID_MOD_ALT,
  HID_MOD_CTRL,
  HID_MOD_META,
  HID_MOD_SHIFT
} from './KeyboardLayout';

export const EXPRESS_KEYS_STORAGE_KEY_CONFIG: string = 'deskMateTabletExpressKeysConfig';
export const EXPRESS_KEYS_STORAGE_KEY_PROPORTIONS: string = 'deskMateTabletForceProportions';
export const EXPRESS_KEYS_STORAGE_KEY_ON_RIGHT: string = 'deskMateTabletExpressKeysOnRight';
export const EXPRESS_KEYS_STORAGE_KEY_COLLAPSED: string = 'deskMateTabletExpressKeysCollapsed';

export const EXPRESS_KEYS_SCHEMA_VERSION: number = 1;
export const MIN_EXPRESS_KEY_SLOTS: number = 1;
export const MAX_EXPRESS_KEY_SLOTS: number = 10;
export const MAX_EXPRESS_KEY_PROFILES: number = 12;
export const MAX_EXPRESS_KEY_LABEL_LEN: number = 6;
export const MAX_PROFILE_NAME_LEN: number = 14;

export const REPEAT_ON_HOLD_INITIAL_DELAY_MS: number = 320;
export const REPEAT_ON_HOLD_INTERVAL_MS: number = 85;

export const HID_KEY_LCTRL: number = 0xE0;
export const HID_KEY_LSHIFT: number = 0xE1;
export const HID_KEY_LALT: number = 0xE2;
export const HID_KEY_LMETA: number = 0xE3;

export const HID_KEY_A: number = 0x04;
export const HID_KEY_C: number = 0x06;
export const HID_KEY_E: number = 0x08;
export const HID_KEY_V: number = 0x19;
export const HID_KEY_Y: number = 0x1C;
export const HID_KEY_Z: number = 0x1D;
export const HID_KEY_SPACE: number = 0x2C;
export const HID_KEY_MINUS: number = 0x2D;
export const HID_KEY_EQUAL: number = 0x2E;
export const HID_KEY_LBRACKET: number = 0x2F;
export const HID_KEY_RBRACKET: number = 0x30;

const ALL_MOD_MASK: number = HID_MOD_SHIFT | HID_MOD_CTRL | HID_MOD_ALT | HID_MOD_META;

export type ExpressKeyActionType = 'key_tap' | 'key_hold' | 'eraser_toggle' | 'pen_secondary_hold';

export interface ExpressKeyWinOverride {
  usePrimaryMod: boolean;
  modMask: number;
  hidUsage: number;
}

export interface ExpressKeySlot {
  id: string;
  label: string;
  actionType: ExpressKeyActionType;
  usePrimaryMod: boolean;
  modMask: number;
  hidUsage: number;
  repeatOnHold: boolean;
  winOverride?: ExpressKeyWinOverride;
}

export interface ExpressKeyProfile {
  id: string;
  name: string;
  isBuiltIn: boolean;
  keys: Array<ExpressKeySlot>;
}

export interface ExpressKeysConfig {
  schemaVersion: number;
  activeProfileId: string;
  profiles: Array<ExpressKeyProfile>;
}

export interface ExpressKeyChoice {
  usage: number;
  label: string;
  macLabel?: string;
  winLabel?: string;
  usePrimaryMod?: boolean;
  isModifier?: boolean;
}

export interface ExpressKeyChoiceGroup {
  id: string;
  title: string;
  choices: Array<ExpressKeyChoice>;
}

export interface ResolvedTapCombo {
  modMask: number;
  hidUsage: number;
}

export const EXPRESS_KEY_HOLD_MOD_GROUP: ExpressKeyChoiceGroup = {
  id: 'modifiers',
  title: '修饰键',
  choices: [
    { usage: 0, label: '主修饰键', macLabel: '⌘ (自动)', winLabel: 'Ctrl (自动)', usePrimaryMod: true, isModifier: true },
    { usage: HID_KEY_LSHIFT, label: 'Shift', macLabel: '⇧ Shift', winLabel: 'Shift', isModifier: true },
    { usage: HID_KEY_LALT, label: 'Alt/Opt', macLabel: '⌥ Opt', winLabel: 'Alt', isModifier: true },
    { usage: HID_KEY_LCTRL, label: 'Ctrl', macLabel: '⌃ Ctrl', winLabel: 'Ctrl', isModifier: true },
    { usage: HID_KEY_LMETA, label: 'Cmd/Win', macLabel: '⌘ Cmd', winLabel: '⊞ Win', isModifier: true }
  ]
};

export const EXPRESS_KEY_PICKER_GROUPS: Array<ExpressKeyChoiceGroup> = [
  {
    id: 'common',
    title: '常用与导航',
    choices: [
      { usage: HID_KEY_SPACE, label: 'Space' },
      { usage: 0x29, label: 'Esc' },
      { usage: 0x2B, label: 'Tab' },
      { usage: 0x28, label: 'Enter', macLabel: 'Return', winLabel: 'Enter' },
      { usage: 0x2A, label: '⌫ 退格', macLabel: '⌫ Delete', winLabel: '⌫ Backspace' },
      { usage: 0x4C, label: 'Del' },
      { usage: 0x52, label: '↑ 上' },
      { usage: 0x51, label: '↓ 下' },
      { usage: 0x50, label: '← 左' },
      { usage: 0x4F, label: '→ 右' },
      { usage: 0x4A, label: 'Home' },
      { usage: 0x4D, label: 'End' },
      { usage: 0x4B, label: 'PgUp' },
      { usage: 0x4E, label: 'PgDn' }
    ]
  },
  {
    id: 'symbols',
    title: '常用符号',
    choices: [
      { usage: HID_KEY_LBRACKET, label: '[' },
      { usage: HID_KEY_RBRACKET, label: ']' },
      { usage: HID_KEY_MINUS, label: '-' },
      { usage: HID_KEY_EQUAL, label: '=' },
      { usage: 0x38, label: '/' },
      { usage: 0x31, label: '\\' },
      { usage: 0x33, label: ';' },
      { usage: 0x34, label: '\'' },
      { usage: 0x36, label: ',' },
      { usage: 0x37, label: '.' },
      { usage: 0x35, label: '`' }
    ]
  },
  {
    id: 'letters',
    title: '字母 A–Z',
    choices: [
      { usage: 0x04, label: 'A' }, { usage: 0x05, label: 'B' }, { usage: 0x06, label: 'C' },
      { usage: 0x07, label: 'D' }, { usage: 0x08, label: 'E' }, { usage: 0x09, label: 'F' },
      { usage: 0x0A, label: 'G' }, { usage: 0x0B, label: 'H' }, { usage: 0x0C, label: 'I' },
      { usage: 0x0D, label: 'J' }, { usage: 0x0E, label: 'K' }, { usage: 0x0F, label: 'L' },
      { usage: 0x10, label: 'M' }, { usage: 0x11, label: 'N' }, { usage: 0x12, label: 'O' },
      { usage: 0x13, label: 'P' }, { usage: 0x14, label: 'Q' }, { usage: 0x15, label: 'R' },
      { usage: 0x16, label: 'S' }, { usage: 0x17, label: 'T' }, { usage: 0x18, label: 'U' },
      { usage: 0x19, label: 'V' }, { usage: 0x1A, label: 'W' }, { usage: 0x1B, label: 'X' },
      { usage: 0x1C, label: 'Y' }, { usage: 0x1D, label: 'Z' }
    ]
  },
  {
    id: 'digits',
    title: '数字 0–9',
    choices: [
      { usage: 0x1E, label: '1' }, { usage: 0x1F, label: '2' }, { usage: 0x20, label: '3' },
      { usage: 0x21, label: '4' }, { usage: 0x22, label: '5' }, { usage: 0x23, label: '6' },
      { usage: 0x24, label: '7' }, { usage: 0x25, label: '8' }, { usage: 0x26, label: '9' },
      { usage: 0x27, label: '0' }
    ]
  },
  {
    id: 'function',
    title: '功能键 F1–F12',
    choices: [
      { usage: 0x3A, label: 'F1' }, { usage: 0x3B, label: 'F2' }, { usage: 0x3C, label: 'F3' },
      { usage: 0x3D, label: 'F4' }, { usage: 0x3E, label: 'F5' }, { usage: 0x3F, label: 'F6' },
      { usage: 0x40, label: 'F7' }, { usage: 0x41, label: 'F8' }, { usage: 0x42, label: 'F9' },
      { usage: 0x43, label: 'F10' }, { usage: 0x44, label: 'F11' }, { usage: 0x45, label: 'F12' }
    ]
  }
];

function findKeyChoiceByUsage(usage: number, includeModifiers: boolean): ExpressKeyChoice | undefined {
  if (includeModifiers) {
    for (let i: number = 0; i < EXPRESS_KEY_HOLD_MOD_GROUP.choices.length; i++) {
      const ch: ExpressKeyChoice = EXPRESS_KEY_HOLD_MOD_GROUP.choices[i];
      if (!ch.usePrimaryMod && ch.usage === usage) {
        return ch;
      }
    }
  }
  for (let g: number = 0; g < EXPRESS_KEY_PICKER_GROUPS.length; g++) {
    const group: ExpressKeyChoiceGroup = EXPRESS_KEY_PICKER_GROUPS[g];
    for (let c: number = 0; c < group.choices.length; c++) {
      if (group.choices[c].usage === usage) {
        return group.choices[c];
      }
    }
  }
  return undefined;
}

export function isSupportedExpressKeyUsage(
  usage: number,
  actionType: ExpressKeyActionType,
  usePrimaryMod: boolean
): boolean {
  if (actionType === 'eraser_toggle' || actionType === 'pen_secondary_hold') {
    return true;
  }
  if (actionType === 'key_hold' && usePrimaryMod && usage === 0) {
    return true;
  }
  return findKeyChoiceByUsage(usage, actionType === 'key_hold') !== undefined;
}

export function modBitForExpressUsage(usage: number): number {
  if (usage === HID_KEY_LSHIFT || usage === 0xE5) {
    return HID_MOD_SHIFT;
  }
  if (usage === HID_KEY_LCTRL || usage === 0xE4) {
    return HID_MOD_CTRL;
  }
  if (usage === HID_KEY_LALT || usage === 0xE6) {
    return HID_MOD_ALT;
  }
  if (usage === HID_KEY_LMETA || usage === 0xE7) {
    return HID_MOD_META;
  }
  return 0;
}

export function sanitizeKeyLabel(raw: string, fallback: string = '按键'): string {
  const trimmed: string = raw.trim();
  if (trimmed.length === 0) {
    return fallback;
  }
  return trimmed.slice(0, MAX_EXPRESS_KEY_LABEL_LEN);
}

export function sanitizeProfileName(raw: string, fallback: string = '自定义方案'): string {
  const trimmed: string = raw.trim();
  if (trimmed.length === 0) {
    return fallback;
  }
  return trimmed.slice(0, MAX_PROFILE_NAME_LEN);
}

export function keyShortLabel(usage: number, isMac: boolean, usePrimaryMod: boolean = false): string {
  if (usePrimaryMod && usage === 0) {
    return isMac ? '⌘' : 'Ctrl';
  }
  if (usage === HID_KEY_LSHIFT) {
    return 'Shift';
  }
  if (usage === HID_KEY_LALT) {
    return isMac ? 'Opt' : 'Alt';
  }
  if (usage === HID_KEY_LCTRL) {
    return isMac ? '⌃' : 'Ctrl';
  }
  if (usage === HID_KEY_LMETA) {
    return isMac ? '⌘' : 'Win';
  }
  if (usage === 0x28) {
    return isMac ? 'Return' : 'Enter';
  }
  if (usage === 0x2A) {
    return isMac ? '⌫' : 'Bksp';
  }
  if (usage === 0x52) {
    return '↑';
  }
  if (usage === 0x51) {
    return '↓';
  }
  if (usage === 0x50) {
    return '←';
  }
  if (usage === 0x4F) {
    return '→';
  }
  const found: ExpressKeyChoice | undefined = findKeyChoiceByUsage(usage, true);
  if (found !== undefined) {
    return found.label;
  }
  return 'Key';
}

export function resolveExpressKeyEffectiveTap(slot: ExpressKeySlot, isMac: boolean): ResolvedTapCombo {
  let usePrimary: boolean = slot.usePrimaryMod;
  let mask: number = slot.modMask & ALL_MOD_MASK;
  let usage: number = slot.hidUsage;
  if (!isMac && slot.winOverride !== undefined) {
    usePrimary = slot.winOverride.usePrimaryMod;
    mask = slot.winOverride.modMask & ALL_MOD_MASK;
    usage = slot.winOverride.hidUsage;
  }
  if (usePrimary) {
    mask |= isMac ? HID_MOD_META : HID_MOD_CTRL;
  }
  return {
    modMask: mask,
    hidUsage: usage
  };
}

export function resolveExpressKeyHoldUsage(slot: ExpressKeySlot, isMac: boolean): number {
  if (slot.usePrimaryMod && slot.hidUsage === 0) {
    return isMac ? HID_KEY_LMETA : HID_KEY_LCTRL;
  }
  return slot.hidUsage;
}

export function formatExpressKeyShortcut(slot: ExpressKeySlot, isMac: boolean): string {
  if (slot.actionType === 'eraser_toggle') {
    return '切换';
  }
  if (slot.actionType === 'pen_secondary_hold') {
    return '笔右键';
  }
  if (slot.actionType === 'key_hold') {
    return keyShortLabel(slot.hidUsage, isMac, slot.usePrimaryMod);
  }
  const resolved: ResolvedTapCombo = resolveExpressKeyEffectiveTap(slot, isMac);
  const keyText: string = keyShortLabel(resolved.hidUsage, isMac, false);
  if (isMac) {
    let prefix: string = '';
    if ((resolved.modMask & HID_MOD_CTRL) !== 0) {
      prefix += '⌃';
    }
    if ((resolved.modMask & HID_MOD_ALT) !== 0) {
      prefix += '⌥';
    }
    if ((resolved.modMask & HID_MOD_SHIFT) !== 0) {
      prefix += '⇧';
    }
    if ((resolved.modMask & HID_MOD_META) !== 0) {
      prefix += '⌘';
    }
    return `${prefix}${keyText}`;
  }
  const parts: Array<string> = [];
  if ((resolved.modMask & HID_MOD_CTRL) !== 0) {
    parts.push('Ctrl');
  }
  if ((resolved.modMask & HID_MOD_ALT) !== 0) {
    parts.push('Alt');
  }
  if ((resolved.modMask & HID_MOD_SHIFT) !== 0) {
    parts.push('Shift');
  }
  if ((resolved.modMask & HID_MOD_META) !== 0) {
    parts.push('Win');
  }
  parts.push(keyText);
  return parts.join('+');
}

export function formatExpressKeySidebarSubLabel(
  slot: ExpressKeySlot,
  isMac: boolean,
  softwareEraser: boolean,
  isHeld: boolean
): string {
  if (slot.actionType === 'eraser_toggle') {
    return softwareEraser ? '已开启' : '切换';
  }
  if (slot.actionType === 'pen_secondary_hold') {
    return isHeld ? '按住中' : '笔右键';
  }
  return formatExpressKeyShortcut(slot, isMac);
}

export function actionTypeDisplayName(actionType: ExpressKeyActionType): string {
  if (actionType === 'key_tap') {
    return '组合键';
  }
  if (actionType === 'key_hold') {
    return '按住';
  }
  if (actionType === 'eraser_toggle') {
    return '软橡皮';
  }
  return '笔右键';
}

function makeRedoSlot(id: string): ExpressKeySlot {
  return {
    id: id,
    label: '重做',
    actionType: 'key_tap',
    usePrimaryMod: true,
    modMask: HID_MOD_SHIFT,
    hidUsage: HID_KEY_Z,
    repeatOnHold: false,
    winOverride: {
      usePrimaryMod: false,
      modMask: HID_MOD_CTRL,
      hidUsage: HID_KEY_Y
    }
  };
}

function makeUndoSlot(id: string): ExpressKeySlot {
  return {
    id: id,
    label: '撤销',
    actionType: 'key_tap',
    usePrimaryMod: true,
    modMask: 0,
    hidUsage: HID_KEY_Z,
    repeatOnHold: false
  };
}

export function createBuiltInProfileById(profileId: string): ExpressKeyProfile | undefined {
  if (profileId === 'general_drawing') {
    return {
      id: 'general_drawing',
      name: '通用绘画',
      isBuiltIn: true,
      keys: [
        makeUndoSlot('undo'),
        makeRedoSlot('redo'),
        {
          id: 'space',
          label: '抓手',
          actionType: 'key_hold',
          usePrimaryMod: false,
          modMask: 0,
          hidUsage: HID_KEY_SPACE,
          repeatOnHold: false
        },
        {
          id: 'brush_dec',
          label: '缩笔',
          actionType: 'key_tap',
          usePrimaryMod: false,
          modMask: 0,
          hidUsage: HID_KEY_LBRACKET,
          repeatOnHold: true
        },
        {
          id: 'brush_inc',
          label: '扩笔',
          actionType: 'key_tap',
          usePrimaryMod: false,
          modMask: 0,
          hidUsage: HID_KEY_RBRACKET,
          repeatOnHold: true
        },
        {
          id: 'eraser',
          label: '橡皮',
          actionType: 'eraser_toggle',
          usePrimaryMod: false,
          modMask: 0,
          hidUsage: 0,
          repeatOnHold: false
        },
        {
          id: 'shift',
          label: 'Shift',
          actionType: 'key_hold',
          usePrimaryMod: false,
          modMask: 0,
          hidUsage: HID_KEY_LSHIFT,
          repeatOnHold: false
        },
        {
          id: 'alt',
          label: '吸色',
          actionType: 'key_hold',
          usePrimaryMod: false,
          modMask: 0,
          hidUsage: HID_KEY_LALT,
          repeatOnHold: false
        },
        {
          id: 'pen_secondary',
          label: '笔右键',
          actionType: 'pen_secondary_hold',
          usePrimaryMod: false,
          modMask: 0,
          hidUsage: 0,
          repeatOnHold: false
        }
      ]
    };
  }
  if (profileId === 'notes_annotation') {
    return {
      id: 'notes_annotation',
      name: '笔记批注',
      isBuiltIn: true,
      keys: [
        makeUndoSlot('undo'),
        makeRedoSlot('redo'),
        {
          id: 'eraser',
          label: '橡皮',
          actionType: 'eraser_toggle',
          usePrimaryMod: false,
          modMask: 0,
          hidUsage: 0,
          repeatOnHold: false
        },
        {
          id: 'pen_secondary',
          label: '笔右键',
          actionType: 'pen_secondary_hold',
          usePrimaryMod: false,
          modMask: 0,
          hidUsage: 0,
          repeatOnHold: false
        },
        {
          id: 'zoom_out',
          label: '缩小',
          actionType: 'key_tap',
          usePrimaryMod: true,
          modMask: 0,
          hidUsage: HID_KEY_MINUS,
          repeatOnHold: false
        },
        {
          id: 'zoom_in',
          label: '放大',
          actionType: 'key_tap',
          usePrimaryMod: true,
          modMask: 0,
          hidUsage: HID_KEY_EQUAL,
          repeatOnHold: false
        },
        {
          id: 'space',
          label: '抓手',
          actionType: 'key_hold',
          usePrimaryMod: false,
          modMask: 0,
          hidUsage: HID_KEY_SPACE,
          repeatOnHold: false
        }
      ]
    };
  }
  if (profileId === 'design_general') {
    return {
      id: 'design_general',
      name: '设计 / 通用',
      isBuiltIn: true,
      keys: [
        makeUndoSlot('undo'),
        makeRedoSlot('redo'),
        {
          id: 'copy',
          label: '复制',
          actionType: 'key_tap',
          usePrimaryMod: true,
          modMask: 0,
          hidUsage: HID_KEY_C,
          repeatOnHold: false
        },
        {
          id: 'paste',
          label: '粘贴',
          actionType: 'key_tap',
          usePrimaryMod: true,
          modMask: 0,
          hidUsage: HID_KEY_V,
          repeatOnHold: false
        },
        {
          id: 'space',
          label: '抓手',
          actionType: 'key_hold',
          usePrimaryMod: false,
          modMask: 0,
          hidUsage: HID_KEY_SPACE,
          repeatOnHold: false
        },
        {
          id: 'shift',
          label: 'Shift',
          actionType: 'key_hold',
          usePrimaryMod: false,
          modMask: 0,
          hidUsage: HID_KEY_LSHIFT,
          repeatOnHold: false
        },
        {
          id: 'alt',
          label: 'Alt',
          actionType: 'key_hold',
          usePrimaryMod: false,
          modMask: 0,
          hidUsage: HID_KEY_LALT,
          repeatOnHold: false
        },
        {
          id: 'primary',
          label: '主修饰',
          actionType: 'key_hold',
          usePrimaryMod: true,
          modMask: 0,
          hidUsage: 0,
          repeatOnHold: false
        }
      ]
    };
  }
  return undefined;
}

export function createDefaultExpressKeysConfig(): ExpressKeysConfig {
  const p1: ExpressKeyProfile = createBuiltInProfileById('general_drawing') as ExpressKeyProfile;
  const p2: ExpressKeyProfile = createBuiltInProfileById('notes_annotation') as ExpressKeyProfile;
  const p3: ExpressKeyProfile = createBuiltInProfileById('design_general') as ExpressKeyProfile;
  return {
    schemaVersion: EXPRESS_KEYS_SCHEMA_VERSION,
    activeProfileId: p1.id,
    profiles: [p1, p2, p3]
  };
}

export function cloneExpressKeyWinOverride(
  src: ExpressKeyWinOverride | undefined
): ExpressKeyWinOverride | undefined {
  if (src === undefined) {
    return undefined;
  }
  return {
    usePrimaryMod: src.usePrimaryMod,
    modMask: src.modMask,
    hidUsage: src.hidUsage
  };
}

export function cloneExpressKeySlot(slot: ExpressKeySlot): ExpressKeySlot {
  return {
    id: slot.id,
    label: slot.label,
    actionType: slot.actionType,
    usePrimaryMod: slot.usePrimaryMod,
    modMask: slot.modMask,
    hidUsage: slot.hidUsage,
    repeatOnHold: slot.repeatOnHold,
    winOverride: cloneExpressKeyWinOverride(slot.winOverride)
  };
}

export function cloneExpressKeyProfile(profile: ExpressKeyProfile): ExpressKeyProfile {
  const keysCopy: Array<ExpressKeySlot> = [];
  for (let i: number = 0; i < profile.keys.length; i++) {
    keysCopy.push(cloneExpressKeySlot(profile.keys[i]));
  }
  return {
    id: profile.id,
    name: profile.name,
    isBuiltIn: profile.isBuiltIn,
    keys: keysCopy
  };
}

export function cloneExpressKeysConfig(config: ExpressKeysConfig): ExpressKeysConfig {
  const profilesCopy: Array<ExpressKeyProfile> = [];
  for (let i: number = 0; i < config.profiles.length; i++) {
    profilesCopy.push(cloneExpressKeyProfile(config.profiles[i]));
  }
  return {
    schemaVersion: config.schemaVersion,
    activeProfileId: config.activeProfileId,
    profiles: profilesCopy
  };
}

export function findProfileIndexById(config: ExpressKeysConfig, profileId: string): number {
  for (let i: number = 0; i < config.profiles.length; i++) {
    if (config.profiles[i].id === profileId) {
      return i;
    }
  }
  return -1;
}

export function getActiveProfile(config: ExpressKeysConfig): ExpressKeyProfile {
  const idx: number = findProfileIndexById(config, config.activeProfileId);
  if (idx >= 0) {
    return config.profiles[idx];
  }
  return config.profiles[0];
}

export function createNewExpressKeySlot(existingSlots: Array<ExpressKeySlot>): ExpressKeySlot {
  let seq: number = existingSlots.length + 1;
  let candidateId: string = `key_${Date.now()}_${seq}`;
  while (existingSlots.some((item: ExpressKeySlot) => item.id === candidateId)) {
    seq += 1;
    candidateId = `key_${Date.now()}_${seq}`;
  }
  return {
    id: candidateId,
    label: '新按键',
    actionType: 'key_tap',
    usePrimaryMod: false,
    modMask: 0,
    hidUsage: HID_KEY_E,
    repeatOnHold: false
  };
}

function allocateUniqueCustomProfileId(config: ExpressKeysConfig): string {
  const baseMs: number = Date.now();
  let newId: string = `custom_${baseMs}`;
  let suffix: number = 1;
  while (findProfileIndexById(config, newId) >= 0) {
    suffix += 1;
    newId = `custom_${baseMs}_${suffix}`;
  }
  return newId;
}

export function generateUniqueProfileName(config: ExpressKeysConfig, baseName: string): string {
  const cleanBase: string = sanitizeProfileName(baseName, '新场景');
  const hasName = (candidate: string): boolean =>
    config.profiles.some((p: ExpressKeyProfile) => p.name === candidate);
  if (!hasName(cleanBase)) {
    return cleanBase;
  }
  for (let i: number = 2; i <= MAX_EXPRESS_KEY_PROFILES + 2; i++) {
    const suffix: string = ` ${i}`;
    const trimmedBase: string = cleanBase.slice(0, Math.max(1, MAX_PROFILE_NAME_LEN - suffix.length)).trim();
    const candidate: string = sanitizeProfileName(`${trimmedBase}${suffix}`, cleanBase);
    if (!hasName(candidate)) {
      return candidate;
    }
  }
  return cleanBase;
}

export function createBlankProfileInConfig(
  config: ExpressKeysConfig,
  customName?: string
): ExpressKeysConfig {
  if (config.profiles.length >= MAX_EXPRESS_KEY_PROFILES) {
    return config;
  }
  const newId: string = allocateUniqueCustomProfileId(config);
  const name: string = customName !== undefined && customName.trim().length > 0
    ? sanitizeProfileName(customName, '新场景')
    : generateUniqueProfileName(config, '新场景');
  const created: ExpressKeyProfile = {
    id: newId,
    name: name,
    isBuiltIn: false,
    keys: [makeUndoSlot('undo')]
  };
  const next: ExpressKeysConfig = cloneExpressKeysConfig(config);
  next.profiles.push(created);
  next.activeProfileId = created.id;
  return next;
}

export function duplicateProfileInConfig(
  config: ExpressKeysConfig,
  sourceProfileId: string,
  customName?: string
): ExpressKeysConfig {
  if (config.profiles.length >= MAX_EXPRESS_KEY_PROFILES) {
    return config;
  }
  const srcIdx: number = findProfileIndexById(config, sourceProfileId);
  const src: ExpressKeyProfile = srcIdx >= 0 ? config.profiles[srcIdx] : config.profiles[0];
  const newId: string = allocateUniqueCustomProfileId(config);
  const copied: ExpressKeyProfile = cloneExpressKeyProfile(src);
  copied.id = newId;
  copied.isBuiltIn = false;
  copied.name = customName !== undefined && customName.trim().length > 0
    ? sanitizeProfileName(customName, '自定义方案')
    : generateUniqueProfileName(config, `${src.name} 副本`);
  const next: ExpressKeysConfig = cloneExpressKeysConfig(config);
  next.profiles.push(copied);
  next.activeProfileId = copied.id;
  return next;
}

export function restoreSingleBuiltInProfile(
  config: ExpressKeysConfig,
  profileId: string
): ExpressKeysConfig {
  const factory: ExpressKeyProfile | undefined = createBuiltInProfileById(profileId);
  if (factory === undefined) {
    return config;
  }
  const next: ExpressKeysConfig = cloneExpressKeysConfig(config);
  const idx: number = findProfileIndexById(next, profileId);
  if (idx >= 0) {
    next.profiles[idx] = factory;
  } else {
    next.profiles.push(factory);
  }
  return next;
}

export function restoreAllBuiltInProfiles(config: ExpressKeysConfig): ExpressKeysConfig {
  const builtInIds: Array<string> = ['general_drawing', 'notes_annotation', 'design_general'];
  const restored: Array<ExpressKeyProfile> = [];
  for (let i: number = 0; i < builtInIds.length; i++) {
    const factory: ExpressKeyProfile | undefined = createBuiltInProfileById(builtInIds[i]);
    if (factory !== undefined) {
      restored.push(factory);
    }
  }
  for (let i: number = 0; i < config.profiles.length && restored.length < MAX_EXPRESS_KEY_PROFILES; i++) {
    const profile: ExpressKeyProfile = config.profiles[i];
    if (!profile.isBuiltIn && !builtInIds.includes(profile.id)) {
      restored.push(cloneExpressKeyProfile(profile));
    }
  }
  const hasActive: boolean = restored.some((p: ExpressKeyProfile) => p.id === config.activeProfileId);
  return {
    schemaVersion: EXPRESS_KEYS_SCHEMA_VERSION,
    activeProfileId: hasActive ? config.activeProfileId : restored[0].id,
    profiles: restored
  };
}

export function serializeExpressKeysConfig(config: ExpressKeysConfig): string {
  return JSON.stringify(config);
}

interface RawWinOverride {
  usePrimaryMod?: boolean;
  modMask?: number;
  hidUsage?: number;
}

interface RawKeySlot {
  id?: string;
  label?: string;
  actionType?: string;
  usePrimaryMod?: boolean;
  modMask?: number;
  hidUsage?: number;
  repeatOnHold?: boolean;
  winOverride?: RawWinOverride;
}

interface RawProfile {
  id?: string;
  name?: string;
  isBuiltIn?: boolean;
  keys?: Array<RawKeySlot>;
}

interface RawConfig {
  schemaVersion?: number;
  activeProfileId?: string;
  profiles?: Array<RawProfile>;
}

function normalizeActionType(raw: string | undefined): ExpressKeyActionType | undefined {
  if (raw === 'key_tap' || raw === 'key_hold' || raw === 'eraser_toggle' || raw === 'pen_secondary_hold') {
    return raw;
  }
  return undefined;
}

function parseWinOverride(raw: RawWinOverride | undefined): ExpressKeyWinOverride | undefined {
  if (raw === undefined || raw === null) {
    return undefined;
  }
  const usage: number = typeof raw.hidUsage === 'number' && Number.isFinite(raw.hidUsage)
    ? Math.round(raw.hidUsage)
    : -1;
  if (!isSupportedExpressKeyUsage(usage, 'key_tap', false)) {
    return undefined;
  }
  const modMask: number = typeof raw.modMask === 'number' && Number.isFinite(raw.modMask)
    ? (Math.round(raw.modMask) & ALL_MOD_MASK)
    : 0;
  return {
    usePrimaryMod: raw.usePrimaryMod === true,
    modMask: modMask,
    hidUsage: usage
  };
}

function parseKeySlot(raw: RawKeySlot, seenIds: Set<string>, fallbackIndex: number): ExpressKeySlot | undefined {
  if (raw === undefined || raw === null) {
    return undefined;
  }
  const actionType: ExpressKeyActionType | undefined = normalizeActionType(raw.actionType);
  if (actionType === undefined) {
    return undefined;
  }
  const usePrimaryMod: boolean = raw.usePrimaryMod === true;
  let hidUsage: number = typeof raw.hidUsage === 'number' && Number.isFinite(raw.hidUsage)
    ? Math.round(raw.hidUsage)
    : 0;
  if (actionType === 'eraser_toggle' || actionType === 'pen_secondary_hold') {
    hidUsage = 0;
  } else if (!isSupportedExpressKeyUsage(hidUsage, actionType, usePrimaryMod)) {
    hidUsage = actionType === 'key_hold' ? HID_KEY_SPACE : HID_KEY_Z;
  }
  const modMask: number = actionType === 'key_tap' &&
    typeof raw.modMask === 'number' && Number.isFinite(raw.modMask)
    ? (Math.round(raw.modMask) & ALL_MOD_MASK)
    : 0;
  const repeatOnHold: boolean = actionType === 'key_tap' && raw.repeatOnHold === true;

  let slotId: string = typeof raw.id === 'string' ? raw.id.trim() : '';
  if (slotId.length === 0 || seenIds.has(slotId)) {
    slotId = `slot_${fallbackIndex}_${seenIds.size}`;
  }
  seenIds.add(slotId);

  const fallbackLabel: string = actionType === 'eraser_toggle'
    ? '橡皮'
    : (actionType === 'pen_secondary_hold' ? '笔右键' : keyShortLabel(hidUsage, true, usePrimaryMod));
  const label: string = sanitizeKeyLabel(typeof raw.label === 'string' ? raw.label : '', fallbackLabel);
  const winOverride: ExpressKeyWinOverride | undefined = actionType === 'key_tap'
    ? parseWinOverride(raw.winOverride)
    : undefined;

  return {
    id: slotId,
    label: label,
    actionType: actionType,
    usePrimaryMod: usePrimaryMod,
    modMask: modMask,
    hidUsage: hidUsage,
    repeatOnHold: repeatOnHold,
    winOverride: winOverride
  };
}

export function parseExpressKeysConfigJson(raw: string): ExpressKeysConfig {
  if (!raw || raw.trim().length === 0) {
    return createDefaultExpressKeysConfig();
  }
  try {
    const parsedObj: Object = JSON.parse(raw) as Object;
    if (parsedObj === null || typeof parsedObj !== 'object') {
      return createDefaultExpressKeysConfig();
    }
    const rawCfg: RawConfig = parsedObj as RawConfig;
    if (rawCfg.schemaVersion !== EXPRESS_KEYS_SCHEMA_VERSION || !Array.isArray(rawCfg.profiles)) {
      return createDefaultExpressKeysConfig();
    }
    const profiles: Array<ExpressKeyProfile> = [];
    const seenProfileIds: Set<string> = new Set<string>();
    const builtInIds: Array<string> = ['general_drawing', 'notes_annotation', 'design_general'];

    for (let i: number = 0; i < rawCfg.profiles.length && profiles.length < MAX_EXPRESS_KEY_PROFILES; i++) {
      const rp: RawProfile = rawCfg.profiles[i];
      if (rp === undefined || rp === null) {
        continue;
      }
      const pid: string = typeof rp.id === 'string' ? rp.id.trim() : '';
      if (pid.length === 0 || seenProfileIds.has(pid)) {
        continue;
      }
      const isBuiltIn: boolean = builtInIds.includes(pid);
      const factoryProfile: ExpressKeyProfile | undefined = createBuiltInProfileById(pid);
      const defaultName: string = factoryProfile !== undefined ? factoryProfile.name : '自定义方案';
      const name: string = sanitizeProfileName(typeof rp.name === 'string' ? rp.name : '', defaultName);

      const slots: Array<ExpressKeySlot> = [];
      const seenSlotIds: Set<string> = new Set<string>();
      if (Array.isArray(rp.keys)) {
        for (let k: number = 0; k < rp.keys.length && slots.length < MAX_EXPRESS_KEY_SLOTS; k++) {
          const parsedSlot: ExpressKeySlot | undefined = parseKeySlot(rp.keys[k], seenSlotIds, k + 1);
          if (parsedSlot !== undefined) {
            slots.push(parsedSlot);
          }
        }
      }
      if (slots.length < MIN_EXPRESS_KEY_SLOTS) {
        if (factoryProfile !== undefined) {
          for (let f: number = 0; f < factoryProfile.keys.length; f++) {
            slots.push(cloneExpressKeySlot(factoryProfile.keys[f]));
          }
        } else {
          slots.push(makeUndoSlot('undo'));
        }
      }
      seenProfileIds.add(pid);
      profiles.push({
        id: pid,
        name: name,
        isBuiltIn: isBuiltIn,
        keys: slots
      });
    }

    // Ensure all 3 built-in profiles exist even if partially missing in stored payload
    for (let b: number = 0; b < builtInIds.length; b++) {
      const bid: string = builtInIds[b];
      if (!seenProfileIds.has(bid)) {
        const factory: ExpressKeyProfile | undefined = createBuiltInProfileById(bid);
        if (factory !== undefined && profiles.length < MAX_EXPRESS_KEY_PROFILES) {
          profiles.splice(Math.min(b, profiles.length), 0, factory);
          seenProfileIds.add(bid);
        }
      }
    }

    if (profiles.length === 0) {
      return createDefaultExpressKeysConfig();
    }

    const activeId: string = typeof rawCfg.activeProfileId === 'string' ? rawCfg.activeProfileId.trim() : '';
    const hasActive: boolean = profiles.some((p: ExpressKeyProfile) => p.id === activeId);
    return {
      schemaVersion: EXPRESS_KEYS_SCHEMA_VERSION,
      activeProfileId: hasActive ? activeId : profiles[0].id,
      profiles: profiles
    };
  } catch (_err) {
    return createDefaultExpressKeysConfig();
  }
}
