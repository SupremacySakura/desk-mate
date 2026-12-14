import {
  HID_MOD_ALT,
  HID_MOD_CTRL,
  HID_MOD_META,
  HID_MOD_SHIFT
} from './KeyboardLayout';
import {
  HID_KEY_LALT,
  HID_KEY_LCTRL,
  HID_KEY_LMETA,
  HID_KEY_LSHIFT,
  keyShortLabel
} from './TabletExpressKeys';

export const TOUCH_BAR_CONFIG_STORAGE_KEY = 'deskMateTouchBarCustomConfig';
export const TOUCH_BAR_RECENT_APPS_STORAGE_KEY = 'deskMateTouchBarRecentApps';

export const TOUCH_BAR_SCHEMA_VERSION = 1;
export const TOUCH_BAR_MIN_SLOTS = 4;
export const TOUCH_BAR_MAX_SLOTS = 8;
export const TOUCH_BAR_MAX_SCENES = 12;
export const TOUCH_BAR_MAX_RECENT_APPS = 24;
export const TOUCH_BAR_MAX_LABEL_LEN = 8;
export const TOUCH_BAR_MAX_SCENE_NAME_LEN = 16;
export const TOUCH_BAR_MAX_TEXT_SNIPPET_UTF8_BYTES = 256;
export const TOUCH_BAR_AUTO_SWITCH_DEBOUNCE_MS = 350;
export const TOUCH_BAR_MODIFIER_LOCK_THRESHOLD_MS = 260;
export const TOUCH_BAR_AUTO_PASTE_DELAY_MS = 80;
export const TOUCH_BAR_MAX_JSON_LENGTH = 256 * 1024;

export const SCENE_ID_GENERAL = 'general';
export const SCENE_ID_IDE = 'ide';
export const SCENE_ID_BROWSER = 'browser';
export const SCENE_ID_MEDIA_EDIT = 'media_edit';

export type TouchBarActionType = 'shortcut' | 'system_action' | 'text_snippet' | 'modifier_hold';
export type TouchBarAccentColor = 'neutral' | 'cobalt' | 'amber' | 'emerald' | 'violet' | 'coral';
export type TouchBarMatchSource = 'pinned' | 'app_id' | 'category' | 'default';

export const TOUCH_BAR_ACCENT_COLORS: TouchBarAccentColor[] = [
  'neutral', 'cobalt', 'amber', 'emerald', 'violet', 'coral'
];

export const TOUCH_BAR_ICON_WHITELIST: string[] = [
  '', 'copy', 'edit', 'refresh', 'screenshot', 'play', 'pause',
  'skip-back', 'skip-forward', 'audio', 'audio-off', 'music', 'video',
  'display', 'settings', 'performance', 'power', 'back', 'arrow-left',
  'arrow-right', 'check', 'touch', 'info'
];

export const TB_ACTION_TOGGLE_MUTE = 3;
export const TB_ACTION_MEDIA_PLAY_PAUSE = 4;
export const TB_ACTION_MEDIA_NEXT = 5;
export const TB_ACTION_MEDIA_PREV = 6;
export const TB_ACTION_COPY_TEXT = 8;
export const TB_ACTION_SWITCH_INPUT_METHOD = 9;
export const TB_ACTION_LOCK_SCREEN = 10;
export const TB_ACTION_TRIGGER_SCREENSHOT = 11;

export const TOUCH_BAR_ALLOWED_SYSTEM_ACTIONS: number[] = [
  TB_ACTION_TRIGGER_SCREENSHOT,
  TB_ACTION_LOCK_SCREEN,
  TB_ACTION_SWITCH_INPUT_METHOD,
  TB_ACTION_TOGGLE_MUTE,
  TB_ACTION_MEDIA_PLAY_PAUSE,
  TB_ACTION_MEDIA_PREV,
  TB_ACTION_MEDIA_NEXT
];

export const TOUCH_BAR_APP_CATEGORY_NAMES: string[] = [
  '通用', 'IDE', '浏览器', '终端', '媒体', '设计', '办公', '聊天'
];

const HID_MOD_ALL = HID_MOD_SHIFT | HID_MOD_CTRL | HID_MOD_ALT | HID_MOD_META;

export interface TouchBarWinOverride {
  modMask: number;
  hidUsage: number;
}

export interface TouchBarSlot {
  id: string;
  label: string;
  icon: string;
  accentColor: TouchBarAccentColor;
  actionType: TouchBarActionType;
  usePrimaryMod: boolean;
  modMask: number;
  hidUsage: number;
  winOverride?: TouchBarWinOverride;
  systemActionKind: number;
  textSnippet: string;
  autoPaste: boolean;
  modifierUsage: number;
}

export interface TouchBarScene {
  id: string;
  name: string;
  isBuiltIn: boolean;
  autoSwitchEnabled: boolean;
  autoMatchAppIds: string[];
  autoMatchCategories: number[];
  slots: TouchBarSlot[];
}

export interface TouchBarConfig {
  schemaVersion: number;
  defaultSceneId: string;
  pinnedSceneId: string;
  preferAppSceneOverLyrics: boolean;
  scenes: TouchBarScene[];
}

export interface TouchBarRecentApp {
  hostOs: string;
  appId: string;
  appName: string;
  appCategory: number;
  lastSeenAt: number;
}

export interface RecentAppUpdateResult {
  list: TouchBarRecentApp[];
  dirty: boolean;
}

export interface ResolvedShortcut {
  modMask: number;
  hidUsage: number;
}

export interface ResolvedModifier {
  modBit: number;
  hidUsage: number;
}

export interface TouchBarMatchResult {
  sceneId: string;
  matchSource: TouchBarMatchSource;
  explicitAppMatch: boolean;
}

export interface TouchBarMatcherStepResult {
  activeSceneId: string;
  matchSource: TouchBarMatchSource;
  explicitAppMatch: boolean;
  switched: boolean;
  shouldSwitchAwayFromLyrics: boolean;
}

export function isAllowedSystemActionKind(kind: number): boolean {
  for (let i = 0; i < TOUCH_BAR_ALLOWED_SYSTEM_ACTIONS.length; i++) {
    if (TOUCH_BAR_ALLOWED_SYSTEM_ACTIONS[i] === kind) {
      return true;
    }
  }
  return false;
}

export function isAllowedModifierUsage(usage: number): boolean {
  return usage === HID_KEY_LCTRL || usage === HID_KEY_LSHIFT ||
    usage === HID_KEY_LALT || usage === HID_KEY_LMETA;
}

export function modifierBitForUsage(usage: number): number {
  if (usage === HID_KEY_LCTRL) return HID_MOD_CTRL;
  if (usage === HID_KEY_LSHIFT) return HID_MOD_SHIFT;
  if (usage === HID_KEY_LALT) return HID_MOD_ALT;
  if (usage === HID_KEY_LMETA) return HID_MOD_META;
  return HID_MOD_SHIFT;
}

export function normalizeActionType(raw: string): TouchBarActionType {
  if (raw === 'system_action') return 'system_action';
  if (raw === 'text_snippet') return 'text_snippet';
  if (raw === 'modifier_hold') return 'modifier_hold';
  return 'shortcut';
}

export function normalizeAccentColor(raw: string): TouchBarAccentColor {
  if (raw === 'cobalt' || raw === 'amber' || raw === 'emerald' ||
    raw === 'violet' || raw === 'coral' || raw === 'neutral') {
    return raw;
  }
  return 'neutral';
}

export function normalizeIcon(raw: string): string {
  for (let i = 0; i < TOUCH_BAR_ICON_WHITELIST.length; i++) {
    if (TOUCH_BAR_ICON_WHITELIST[i] === raw) {
      return raw;
    }
  }
  return '';
}

export function normalizeHostOs(hostOs: string): string {
  const lower = hostOs.trim().toLowerCase();
  if (lower.startsWith('mac') || lower === 'darwin') return 'macos';
  if (lower.startsWith('win')) return 'windows';
  return 'unknown';
}

export function clampCategory(cat: number): number {
  const n = Math.floor(cat);
  if (n < 0 || n > 7 || !Number.isFinite(n)) return 0;
  return n;
}

export function appCategoryName(cat: number): string {
  return TOUCH_BAR_APP_CATEGORY_NAMES[clampCategory(cat)];
}

export function systemActionLabel(kind: number): string {
  switch (kind) {
    case TB_ACTION_TRIGGER_SCREENSHOT: return '截屏';
    case TB_ACTION_LOCK_SCREEN: return '锁屏';
    case TB_ACTION_SWITCH_INPUT_METHOD: return '切输入法';
    case TB_ACTION_TOGGLE_MUTE: return '静音';
    case TB_ACTION_MEDIA_PLAY_PAUSE: return '播放/暂停';
    case TB_ACTION_MEDIA_PREV: return '上一首';
    case TB_ACTION_MEDIA_NEXT: return '下一首';
    default: return '系统动作';
  }
}

export function systemActionShortHint(kind: number): string {
  switch (kind) {
    case TB_ACTION_TRIGGER_SCREENSHOT: return '系统截屏';
    case TB_ACTION_LOCK_SCREEN: return '锁定屏幕';
    case TB_ACTION_SWITCH_INPUT_METHOD: return '输入法';
    case TB_ACTION_TOGGLE_MUTE: return '音量静音';
    case TB_ACTION_MEDIA_PLAY_PAUSE: return '媒体播停';
    case TB_ACTION_MEDIA_PREV: return '上一曲';
    case TB_ACTION_MEDIA_NEXT: return '下一曲';
    default: return '系统';
  }
}

export function truncateCodePoints(input: string, maxCodePoints: number): string {
  if (!input || maxCodePoints <= 0) return '';
  let count = 0;
  let idx = 0;
  while (idx < input.length && count < maxCodePoints) {
    const code = input.charCodeAt(idx);
    if (code >= 0xD800 && code <= 0xDBFF && idx + 1 < input.length) {
      const next = input.charCodeAt(idx + 1);
      if (next >= 0xDC00 && next <= 0xDFFF) {
        idx += 2;
        count++;
        continue;
      }
    }
    idx += 1;
    count++;
  }
  return input.substring(0, idx);
}

export function utf8ByteLength(input: string): number {
  let bytes = 0;
  let idx = 0;
  while (idx < input.length) {
    const code = input.charCodeAt(idx);
    if (code <= 0x7F) {
      bytes += 1;
      idx += 1;
    } else if (code <= 0x7FF) {
      bytes += 2;
      idx += 1;
    } else if (code >= 0xD800 && code <= 0xDBFF && idx + 1 < input.length) {
      const next = input.charCodeAt(idx + 1);
      if (next >= 0xDC00 && next <= 0xDFFF) {
        bytes += 4;
        idx += 2;
        continue;
      }
      bytes += 3;
      idx += 1;
    } else {
      bytes += 3;
      idx += 1;
    }
  }
  return bytes;
}

export function truncateUtf8Bytes(input: string, maxBytes: number): string {
  if (!input || maxBytes <= 0) return '';
  let used = 0;
  let idx = 0;
  while (idx < input.length) {
    const code = input.charCodeAt(idx);
    let step = 1;
    let charBytes = 3;
    if (code <= 0x7F) {
      charBytes = 1;
    } else if (code <= 0x7FF) {
      charBytes = 2;
    } else if (code >= 0xD800 && code <= 0xDBFF && idx + 1 < input.length) {
      const next = input.charCodeAt(idx + 1);
      if (next >= 0xDC00 && next <= 0xDFFF) {
        charBytes = 4;
        step = 2;
      }
    }
    if (used + charBytes > maxBytes) {
      break;
    }
    used += charBytes;
    idx += step;
  }
  return input.substring(0, idx);
}

export function normalizeLabel(raw: string): string {
  const trimmed = raw.trim();
  if (!trimmed) return '快捷';
  return truncateCodePoints(trimmed, TOUCH_BAR_MAX_LABEL_LEN);
}

export function normalizeSceneName(raw: string): string {
  const trimmed = raw.trim();
  if (!trimmed) return '未命名场景';
  return truncateCodePoints(trimmed, TOUCH_BAR_MAX_SCENE_NAME_LEN);
}

function sanitizeId(raw: string, fallbackPrefix: string): string {
  const trimmed = raw.trim();
  let out = '';
  for (let i = 0; i < trimmed.length && out.length < 48; i++) {
    const c = trimmed.charAt(i);
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
      (c >= '0' && c <= '9') || c === '_' || c === '-') {
      out += c;
    }
  }
  return out.length > 0 ? out : `${fallbackPrefix}_1`;
}

function makeUniqueSceneId(base: string, existing: Set<string>): string {
  const cleanBase = sanitizeId(base, 'scene');
  if (!existing.has(cleanBase)) return cleanBase;
  for (let i = 2; i < 1000; i++) {
    const cand = `${cleanBase}_${i}`;
    if (!existing.has(cand)) return cand;
  }
  return `${cleanBase}_${Date.now()}`;
}

function cloneSlot(slot: TouchBarSlot): TouchBarSlot {
  return {
    id: sanitizeId(slot.id, 'slot'),
    label: normalizeLabel(slot.label),
    icon: normalizeIcon(slot.icon),
    accentColor: normalizeAccentColor(slot.accentColor),
    actionType: normalizeActionType(slot.actionType),
    usePrimaryMod: Boolean(slot.usePrimaryMod),
    modMask: Math.floor(slot.modMask) & HID_MOD_ALL,
    hidUsage: Math.max(0, Math.min(0xFF, Math.floor(slot.hidUsage))),
    winOverride: slot.winOverride
      ? {
          modMask: Math.floor(slot.winOverride.modMask) & HID_MOD_ALL,
          hidUsage: Math.max(0, Math.min(0xFF, Math.floor(slot.winOverride.hidUsage)))
        }
      : undefined,
    systemActionKind: isAllowedSystemActionKind(slot.systemActionKind)
      ? slot.systemActionKind : TB_ACTION_TRIGGER_SCREENSHOT,
    textSnippet: truncateUtf8Bytes(slot.textSnippet ?? '', TOUCH_BAR_MAX_TEXT_SNIPPET_UTF8_BYTES),
    autoPaste: Boolean(slot.autoPaste),
    modifierUsage: isAllowedModifierUsage(slot.modifierUsage)
      ? slot.modifierUsage : HID_KEY_LSHIFT
  };
}

function makeShortcutSlot(
  id: string, label: string, icon: string, accentColor: TouchBarAccentColor,
  usePrimaryMod: boolean, modMask: number, hidUsage: number, winOverride?: TouchBarWinOverride
): TouchBarSlot {
  return {
    id,
    label,
    icon,
    accentColor,
    actionType: 'shortcut',
    usePrimaryMod,
    modMask,
    hidUsage,
    winOverride,
    systemActionKind: TB_ACTION_TRIGGER_SCREENSHOT,
    textSnippet: '',
    autoPaste: false,
    modifierUsage: HID_KEY_LSHIFT
  };
}

function makeSystemSlot(
  id: string, label: string, icon: string, accentColor: TouchBarAccentColor,
  systemActionKind: number
): TouchBarSlot {
  return {
    id,
    label,
    icon,
    accentColor,
    actionType: 'system_action',
    usePrimaryMod: false,
    modMask: 0,
    hidUsage: 0,
    systemActionKind,
    textSnippet: '',
    autoPaste: false,
    modifierUsage: HID_KEY_LSHIFT
  };
}

function defaultFallbackSlots(sceneId: string): TouchBarSlot[] {
  return [
    makeShortcutSlot(`${sceneId}_undo`, '撤销', 'back', 'neutral', true, 0, 0x1D),
    makeShortcutSlot(`${sceneId}_copy`, '复制', 'copy', 'neutral', true, 0, 0x06),
    makeShortcutSlot(`${sceneId}_paste`, '粘贴', 'edit', 'neutral', true, 0, 0x19),
    makeSystemSlot(`${sceneId}_shot`, '截屏', 'screenshot', 'cobalt', TB_ACTION_TRIGGER_SCREENSHOT)
  ];
}

function normalizeSlots(raw: TouchBarSlot[], sceneId: string): TouchBarSlot[] {
  const out: TouchBarSlot[] = [];
  for (let i = 0; i < raw.length && out.length < TOUCH_BAR_MAX_SLOTS; i++) {
    out.push(cloneSlot(raw[i]));
  }
  if (out.length < TOUCH_BAR_MIN_SLOTS) {
    const defaults = defaultFallbackSlots(sceneId);
    let pad = 0;
    while (out.length < TOUCH_BAR_MIN_SLOTS) {
      const tpl = cloneSlot(defaults[pad % defaults.length]);
      tpl.id = `${sceneId}_pad_${out.length + 1}`;
      out.push(tpl);
      pad++;
    }
  }
  return out;
}

function normalizeAppIdList(raw: string[]): string[] {
  const out: string[] = [];
  const seen = new Set<string>();
  for (let i = 0; i < raw.length && out.length < TOUCH_BAR_MAX_RECENT_APPS; i++) {
    const trimmed = raw[i].trim();
    if (!trimmed) continue;
    const key = trimmed.toLowerCase();
    if (!seen.has(key)) {
      seen.add(key);
      out.push(trimmed);
    }
  }
  return out;
}

function normalizeCategoryList(raw: number[]): number[] {
  const out: number[] = [];
  const seen = new Set<number>();
  for (let i = 0; i < raw.length; i++) {
    const v = Math.floor(raw[i]);
    if (v >= 0 && v <= 7 && !seen.has(v)) {
      seen.add(v);
      out.push(v);
    }
  }
  return out;
}

export function cloneScene(scene: TouchBarScene): TouchBarScene {
  const id = sanitizeId(scene.id, 'scene');
  return {
    id,
    name: normalizeSceneName(scene.name),
    isBuiltIn: Boolean(scene.isBuiltIn),
    autoSwitchEnabled: Boolean(scene.autoSwitchEnabled),
    autoMatchAppIds: normalizeAppIdList(scene.autoMatchAppIds),
    autoMatchCategories: normalizeCategoryList(scene.autoMatchCategories),
    slots: normalizeSlots(scene.slots, id)
  };
}

export function findSceneById(scenes: TouchBarScene[], id: string): TouchBarScene | undefined {
  if (!id) return undefined;
  for (let i = 0; i < scenes.length; i++) {
    if (scenes[i].id === id) return scenes[i];
  }
  return undefined;
}

export function createBuiltInScene(sceneId: string): TouchBarScene | undefined {
  if (sceneId === SCENE_ID_GENERAL) {
    return {
      id: SCENE_ID_GENERAL,
      name: '通用效率',
      isBuiltIn: true,
      autoSwitchEnabled: true,
      autoMatchAppIds: [],
      autoMatchCategories: [0, 6, 7],
      slots: [
        makeShortcutSlot('gen_undo', '撤销', 'back', 'neutral', true, 0, 0x1D),
        makeShortcutSlot('gen_all', '全选', 'check', 'neutral', true, 0, 0x04),
        makeShortcutSlot('gen_copy', '复制', 'copy', 'neutral', true, 0, 0x06),
        makeShortcutSlot('gen_paste', '粘贴', 'edit', 'neutral', true, 0, 0x19),
        makeSystemSlot('gen_shot', '截屏', 'screenshot', 'cobalt', TB_ACTION_TRIGGER_SCREENSHOT),
        makeSystemSlot('gen_lock', '锁屏', 'power', 'coral', TB_ACTION_LOCK_SCREEN)
      ]
    };
  }
  if (sceneId === SCENE_ID_IDE) {
    return {
      id: SCENE_ID_IDE,
      name: 'IDE 开发',
      isBuiltIn: true,
      autoSwitchEnabled: true,
      autoMatchAppIds: [],
      autoMatchCategories: [1, 3],
      slots: [
        makeShortcutSlot('ide_cmd', '命令面板', 'settings', 'cobalt', true, HID_MOD_SHIFT, 0x13),
        makeShortcutSlot('ide_find', '页内搜索', 'info', 'neutral', true, 0, 0x09),
        makeShortcutSlot('ide_grep', '全局搜索', 'display', 'neutral', true, HID_MOD_SHIFT, 0x09),
        makeShortcutSlot('ide_run', '运行', 'play', 'emerald', false, 0, 0x3E),
        makeShortcutSlot('ide_term', '终端', 'performance', 'neutral', false, HID_MOD_CTRL, 0x35),
        makeShortcutSlot('ide_fmt', '格式化', 'edit', 'neutral', false, HID_MOD_SHIFT | HID_MOD_ALT, 0x09),
        makeShortcutSlot('ide_cmt', '注释', 'check', 'neutral', true, 0, 0x38)
      ]
    };
  }
  if (sceneId === SCENE_ID_BROWSER) {
    return {
      id: SCENE_ID_BROWSER,
      name: '浏览器',
      isBuiltIn: true,
      autoSwitchEnabled: true,
      autoMatchAppIds: [],
      autoMatchCategories: [2],
      slots: [
        makeShortcutSlot('br_back', '后退', 'arrow-left', 'neutral', true, 0, 0x2F,
          { modMask: HID_MOD_ALT, hidUsage: 0x50 }),
        makeShortcutSlot('br_fwd', '前进', 'arrow-right', 'neutral', true, 0, 0x30,
          { modMask: HID_MOD_ALT, hidUsage: 0x4F }),
        makeShortcutSlot('br_reload', '刷新', 'refresh', 'neutral', true, 0, 0x15),
        makeShortcutSlot('br_new', '新标签', 'display', 'cobalt', true, 0, 0x17),
        makeShortcutSlot('br_close', '关标签', 'power', 'neutral', true, 0, 0x1A),
        makeShortcutSlot('br_addr', '地址栏', 'edit', 'neutral', true, 0, 0x0F)
      ]
    };
  }
  if (sceneId === SCENE_ID_MEDIA_EDIT) {
    return {
      id: SCENE_ID_MEDIA_EDIT,
      name: '媒体与剪辑',
      isBuiltIn: true,
      autoSwitchEnabled: true,
      autoMatchAppIds: [],
      autoMatchCategories: [4, 5],
      slots: [
        makeSystemSlot('me_play', '播停', 'play', 'emerald', TB_ACTION_MEDIA_PLAY_PAUSE),
        makeSystemSlot('me_mute', '静音', 'audio-off', 'neutral', TB_ACTION_TOGGLE_MUTE),
        makeSystemSlot('me_prev', '上一首', 'skip-back', 'neutral', TB_ACTION_MEDIA_PREV),
        makeSystemSlot('me_next', '下一首', 'skip-forward', 'neutral', TB_ACTION_MEDIA_NEXT),
        makeShortcutSlot('me_cut', '剪切', 'edit', 'amber', true, 0, 0x1B),
        makeShortcutSlot('me_undo', '撤销', 'back', 'neutral', true, 0, 0x1D)
      ]
    };
  }
  return undefined;
}

export function createDefaultTouchBarConfig(): TouchBarConfig {
  const scenes: TouchBarScene[] = [];
  const general = createBuiltInScene(SCENE_ID_GENERAL);
  const ide = createBuiltInScene(SCENE_ID_IDE);
  const browser = createBuiltInScene(SCENE_ID_BROWSER);
  const media = createBuiltInScene(SCENE_ID_MEDIA_EDIT);
  if (general) scenes.push(general);
  if (ide) scenes.push(ide);
  if (browser) scenes.push(browser);
  if (media) scenes.push(media);
  return {
    schemaVersion: TOUCH_BAR_SCHEMA_VERSION,
    defaultSceneId: SCENE_ID_GENERAL,
    pinnedSceneId: '',
    preferAppSceneOverLyrics: true,
    scenes
  };
}

export function cloneTouchBarConfig(config: TouchBarConfig): TouchBarConfig {
  const scenes: TouchBarScene[] = [];
  const seen = new Set<string>();
  for (let i = 0; i < config.scenes.length && scenes.length < TOUCH_BAR_MAX_SCENES; i++) {
    const copy = cloneScene(config.scenes[i]);
    if (seen.has(copy.id)) {
      copy.id = makeUniqueSceneId(copy.id, seen);
    }
    seen.add(copy.id);
    scenes.push(copy);
  }
  if (scenes.length === 0) {
    return createDefaultTouchBarConfig();
  }
  const defaultId = findSceneById(scenes, config.defaultSceneId)
    ? config.defaultSceneId
    : (findSceneById(scenes, SCENE_ID_GENERAL) ? SCENE_ID_GENERAL : scenes[0].id);
  const pinnedId = config.pinnedSceneId && findSceneById(scenes, config.pinnedSceneId)
    ? config.pinnedSceneId : '';
  return {
    schemaVersion: TOUCH_BAR_SCHEMA_VERSION,
    defaultSceneId: defaultId,
    pinnedSceneId: pinnedId,
    preferAppSceneOverLyrics: Boolean(config.preferAppSceneOverLyrics),
    scenes
  };
}

export function resetBuiltInScene(config: TouchBarConfig, sceneId: string): TouchBarConfig {
  const next = cloneTouchBarConfig(config);
  const fresh = createBuiltInScene(sceneId);
  if (!fresh) return next;
  for (let i = 0; i < next.scenes.length; i++) {
    if (next.scenes[i].id === sceneId) {
      next.scenes[i] = fresh;
      return next;
    }
  }
  if (next.scenes.length < TOUCH_BAR_MAX_SCENES) {
    next.scenes.push(fresh);
  }
  return next;
}

export function createCustomScene(config: TouchBarConfig, name: string): TouchBarConfig {
  const next = cloneTouchBarConfig(config);
  if (next.scenes.length >= TOUCH_BAR_MAX_SCENES) return next;
  const used = new Set<string>();
  for (let i = 0; i < next.scenes.length; i++) used.add(next.scenes[i].id);
  const newId = makeUniqueSceneId('custom', used);
  const cleanName = normalizeSceneName(name.trim() || `自定义场景 ${next.scenes.length + 1}`);
  next.scenes.push({
    id: newId,
    name: cleanName,
    isBuiltIn: false,
    autoSwitchEnabled: true,
    autoMatchAppIds: [],
    autoMatchCategories: [],
    slots: defaultFallbackSlots(newId)
  });
  return next;
}

export function duplicateScene(config: TouchBarConfig, sourceSceneId: string): TouchBarConfig {
  const next = cloneTouchBarConfig(config);
  if (next.scenes.length >= TOUCH_BAR_MAX_SCENES) return next;
  const source = findSceneById(next.scenes, sourceSceneId);
  if (!source) return next;
  const used = new Set<string>();
  for (let i = 0; i < next.scenes.length; i++) used.add(next.scenes[i].id);
  const newId = makeUniqueSceneId(`${source.id}_copy`, used);
  const dup = cloneScene(source);
  dup.id = newId;
  dup.name = normalizeSceneName(`${source.name} 副本`);
  dup.isBuiltIn = false;
  dup.autoMatchAppIds = [];
  dup.autoMatchCategories = [];
  for (let i = 0; i < dup.slots.length; i++) {
    dup.slots[i].id = `${newId}_slot_${i + 1}`;
  }
  next.scenes.push(dup);
  return next;
}

export function deleteScene(config: TouchBarConfig, sceneId: string): TouchBarConfig {
  const next = cloneTouchBarConfig(config);
  if (next.scenes.length <= 1) return next;
  for (let i = 0; i < next.scenes.length; i++) {
    if (next.scenes[i].id === sceneId) {
      if (next.scenes[i].isBuiltIn) return next;
      next.scenes.splice(i, 1);
      if (next.pinnedSceneId === sceneId) {
        next.pinnedSceneId = '';
      }
      if (next.defaultSceneId === sceneId) {
        next.defaultSceneId = findSceneById(next.scenes, SCENE_ID_GENERAL)
          ? SCENE_ID_GENERAL : next.scenes[0].id;
      }
      break;
    }
  }
  return next;
}

export function bindAppIdToScene(config: TouchBarConfig, sceneId: string, appId: string): TouchBarConfig {
  const next = cloneTouchBarConfig(config);
  const clean = appId.trim();
  if (!clean) return next;
  const target = findSceneById(next.scenes, sceneId);
  if (!target) return next;
  const lower = clean.toLowerCase();
  for (let i = 0; i < next.scenes.length; i++) {
    if (next.scenes[i].id !== sceneId) {
      next.scenes[i].autoMatchAppIds = next.scenes[i].autoMatchAppIds.filter(
        (id: string) => id.toLowerCase() !== lower);
    }
  }
  const exists = target.autoMatchAppIds.some((id: string) => id.toLowerCase() === lower);
  if (!exists && target.autoMatchAppIds.length < TOUCH_BAR_MAX_RECENT_APPS) {
    target.autoMatchAppIds.push(clean);
  }
  return next;
}

export function unbindAppIdFromScene(config: TouchBarConfig, sceneId: string, appId: string): TouchBarConfig {
  const next = cloneTouchBarConfig(config);
  const clean = appId.trim();
  if (!clean) return next;
  const target = findSceneById(next.scenes, sceneId);
  if (target) {
    const lower = clean.toLowerCase();
    target.autoMatchAppIds = target.autoMatchAppIds.filter(
      (id: string) => id.toLowerCase() !== lower);
  }
  return next;
}

export function addSlotToScene(scene: TouchBarScene): boolean {
  if (scene.slots.length >= TOUCH_BAR_MAX_SLOTS) return false;
  const idx = scene.slots.length + 1;
  scene.slots.push(makeShortcutSlot(
    `${scene.id}_slot_${idx}_${Date.now() & 0xFFFF}`,
    `快捷 ${idx}`, '', 'neutral', true, 0, 0x06));
  return true;
}

export function removeSlotFromScene(scene: TouchBarScene, index: number): boolean {
  if (scene.slots.length <= TOUCH_BAR_MIN_SLOTS) return false;
  if (index < 0 || index >= scene.slots.length) return false;
  scene.slots.splice(index, 1);
  return true;
}

export function moveSlotInScene(scene: TouchBarScene, fromIndex: number, toIndex: number): boolean {
  if (fromIndex < 0 || fromIndex >= scene.slots.length) return false;
  if (toIndex < 0 || toIndex >= scene.slots.length) return false;
  if (fromIndex === toIndex) return false;
  const item = scene.slots.splice(fromIndex, 1)[0];
  scene.slots.splice(toIndex, 0, item);
  return true;
}

export function recordRecentApp(
  current: TouchBarRecentApp[],
  hostOs: string,
  appId: string,
  appName: string,
  appCategory: number,
  nowMs: number
): RecentAppUpdateResult {
  const cleanAppId = appId.trim();
  if (!cleanAppId) {
    return { list: current.slice(), dirty: false };
  }
  const normOs = normalizeHostOs(hostOs);
  const cleanName = appName.trim() || cleanAppId;
  const normCat = clampCategory(appCategory);

  if (current.length > 0) {
    const head = current[0];
    if (head.hostOs === normOs &&
      head.appId.toLowerCase() === cleanAppId.toLowerCase() &&
      head.appName === cleanName &&
      head.appCategory === normCat) {
      return { list: current.slice(), dirty: false };
    }
  }

  const next: TouchBarRecentApp[] = [{
    hostOs: normOs,
    appId: cleanAppId,
    appName: cleanName,
    appCategory: normCat,
    lastSeenAt: Math.max(0, Math.floor(nowMs))
  }];
  const lower = cleanAppId.toLowerCase();
  for (let i = 0; i < current.length && next.length < TOUCH_BAR_MAX_RECENT_APPS; i++) {
    const rec = current[i];
    if (!rec.appId) continue;
    if (rec.hostOs === normOs && rec.appId.toLowerCase() === lower) continue;
    next.push(rec);
  }
  return { list: next, dirty: true };
}

export function resolveShortcutForHost(slot: TouchBarSlot, isMacLayout: boolean): ResolvedShortcut {
  if (!isMacLayout && slot.winOverride && slot.winOverride.hidUsage > 0) {
    return {
      modMask: slot.winOverride.modMask & HID_MOD_ALL,
      hidUsage: slot.winOverride.hidUsage
    };
  }
  let mask = slot.modMask & HID_MOD_ALL;
  if (slot.usePrimaryMod) {
    mask |= isMacLayout ? HID_MOD_META : HID_MOD_CTRL;
  }
  return { modMask: mask, hidUsage: slot.hidUsage };
}

export function resolveModifierForHost(slot: TouchBarSlot, isMacLayout: boolean): ResolvedModifier {
  let usage: number;
  if (slot.usePrimaryMod) {
    usage = isMacLayout ? HID_KEY_LMETA : HID_KEY_LCTRL;
  } else {
    usage = isAllowedModifierUsage(slot.modifierUsage) ? slot.modifierUsage : HID_KEY_LSHIFT;
  }
  return { modBit: modifierBitForUsage(usage), hidUsage: usage };
}

export function formatModifierLabel(hidUsage: number, isMacLayout: boolean): string {
  if (hidUsage === HID_KEY_LMETA) return isMacLayout ? '⌘' : 'Win';
  if (hidUsage === HID_KEY_LCTRL) return isMacLayout ? '⌃' : 'Ctrl';
  if (hidUsage === HID_KEY_LALT) return isMacLayout ? '⌥' : 'Alt';
  return isMacLayout ? '⇧' : 'Shift';
}

export function formatSlotHint(slot: TouchBarSlot, isMacLayout: boolean): string {
  if (slot.actionType === 'system_action') {
    return systemActionShortHint(slot.systemActionKind);
  }
  if (slot.actionType === 'text_snippet') {
    return slot.autoPaste ? '发送并粘贴' : '写入剪贴板';
  }
  if (slot.actionType === 'modifier_hold') {
    const mod = resolveModifierForHost(slot, isMacLayout);
    return `按住 ${formatModifierLabel(mod.hidUsage, isMacLayout)}`;
  }
  const sc = resolveShortcutForHost(slot, isMacLayout);
  if (sc.hidUsage === 0) return '未绑定';
  const keyLabel = keyShortLabel(sc.hidUsage, isMacLayout, false);
  if (isMacLayout) {
    let prefix = '';
    if ((sc.modMask & HID_MOD_CTRL) !== 0) prefix += '⌃';
    if ((sc.modMask & HID_MOD_ALT) !== 0) prefix += '⌥';
    if ((sc.modMask & HID_MOD_SHIFT) !== 0) prefix += '⇧';
    if ((sc.modMask & HID_MOD_META) !== 0) prefix += '⌘';
    return `${prefix}${keyLabel}`;
  }
  const parts: string[] = [];
  if ((sc.modMask & HID_MOD_CTRL) !== 0) parts.push('Ctrl');
  if ((sc.modMask & HID_MOD_ALT) !== 0) parts.push('Alt');
  if ((sc.modMask & HID_MOD_SHIFT) !== 0) parts.push('Shift');
  if ((sc.modMask & HID_MOD_META) !== 0) parts.push('Win');
  parts.push(keyLabel);
  return parts.join('+');
}

export function resolveTouchBarSceneImmediate(
  config: TouchBarConfig,
  activeAppId: string,
  activeAppCategory: number
): TouchBarMatchResult {
  if (config.pinnedSceneId && findSceneById(config.scenes, config.pinnedSceneId)) {
    return {
      sceneId: config.pinnedSceneId,
      matchSource: 'pinned',
      explicitAppMatch: false
    };
  }
  const needle = activeAppId.trim().toLowerCase();
  if (needle.length > 0) {
    for (let i = 0; i < config.scenes.length; i++) {
      const s = config.scenes[i];
      if (!s.autoSwitchEnabled) continue;
      for (let j = 0; j < s.autoMatchAppIds.length; j++) {
        if (s.autoMatchAppIds[j].toLowerCase() === needle) {
          return {
            sceneId: s.id,
            matchSource: 'app_id',
            explicitAppMatch: true
          };
        }
      }
    }
  }
  if (activeAppCategory >= 0 && activeAppCategory <= 7) {
    for (let i = 0; i < config.scenes.length; i++) {
      const s = config.scenes[i];
      if (!s.autoSwitchEnabled) continue;
      if (s.autoMatchCategories.indexOf(activeAppCategory) >= 0) {
        return {
          sceneId: s.id,
          matchSource: 'category',
          explicitAppMatch: false
        };
      }
    }
  }
  const defScene = findSceneById(config.scenes, config.defaultSceneId) ??
    findSceneById(config.scenes, SCENE_ID_GENERAL) ??
    config.scenes[0];
  return {
    sceneId: defScene.id,
    matchSource: 'default',
    explicitAppMatch: false
  };
}

export class TouchBarSceneMatcher {
  private currentSceneId: string = '';
  private currentExplicitAppMatch: boolean = false;
  private pendingSceneId: string = '';
  private pendingSinceMs: number = 0;

  reset(): void {
    this.currentSceneId = '';
    this.currentExplicitAppMatch = false;
    this.pendingSceneId = '';
    this.pendingSinceMs = 0;
  }

  getCurrentSceneId(): string {
    return this.currentSceneId;
  }

  forceScene(sceneId: string, explicitAppMatch: boolean): void {
    this.currentSceneId = sceneId;
    this.currentExplicitAppMatch = explicitAppMatch;
    this.pendingSceneId = '';
    this.pendingSinceMs = 0;
  }

  update(
    config: TouchBarConfig,
    activeAppId: string,
    activeAppCategory: number,
    nowMs: number
  ): TouchBarMatcherStepResult {
    const target = resolveTouchBarSceneImmediate(config, activeAppId, activeAppCategory);

    if (!this.currentSceneId || !findSceneById(config.scenes, this.currentSceneId)) {
      const changed = target.sceneId !== this.currentSceneId;
      this.currentSceneId = target.sceneId;
      this.currentExplicitAppMatch = target.explicitAppMatch;
      this.pendingSceneId = '';
      this.pendingSinceMs = 0;
      return {
        activeSceneId: this.currentSceneId,
        matchSource: target.matchSource,
        explicitAppMatch: this.currentExplicitAppMatch,
        switched: changed,
        shouldSwitchAwayFromLyrics: changed && config.preferAppSceneOverLyrics && target.explicitAppMatch
      };
    }

    if (target.matchSource === 'pinned') {
      const changed = target.sceneId !== this.currentSceneId;
      this.currentSceneId = target.sceneId;
      this.currentExplicitAppMatch = false;
      this.pendingSceneId = '';
      this.pendingSinceMs = 0;
      return {
        activeSceneId: this.currentSceneId,
        matchSource: 'pinned',
        explicitAppMatch: false,
        switched: changed,
        shouldSwitchAwayFromLyrics: false
      };
    }

    if (target.sceneId === this.currentSceneId) {
      this.currentExplicitAppMatch = target.explicitAppMatch;
      this.pendingSceneId = '';
      this.pendingSinceMs = 0;
      return {
        activeSceneId: this.currentSceneId,
        matchSource: target.matchSource,
        explicitAppMatch: this.currentExplicitAppMatch,
        switched: false,
        shouldSwitchAwayFromLyrics: false
      };
    }

    if (target.sceneId !== this.pendingSceneId) {
      this.pendingSceneId = target.sceneId;
      this.pendingSinceMs = nowMs;
      return {
        activeSceneId: this.currentSceneId,
        matchSource: target.matchSource,
        explicitAppMatch: this.currentExplicitAppMatch,
        switched: false,
        shouldSwitchAwayFromLyrics: false
      };
    }

    if (nowMs < this.pendingSinceMs) {
      this.pendingSinceMs = nowMs;
    }
    if (nowMs - this.pendingSinceMs >= TOUCH_BAR_AUTO_SWITCH_DEBOUNCE_MS) {
      this.currentSceneId = target.sceneId;
      this.currentExplicitAppMatch = target.explicitAppMatch;
      this.pendingSceneId = '';
      this.pendingSinceMs = 0;
      return {
        activeSceneId: this.currentSceneId,
        matchSource: target.matchSource,
        explicitAppMatch: this.currentExplicitAppMatch,
        switched: true,
        shouldSwitchAwayFromLyrics: config.preferAppSceneOverLyrics && target.explicitAppMatch
      };
    }

    return {
      activeSceneId: this.currentSceneId,
      matchSource: target.matchSource,
      explicitAppMatch: this.currentExplicitAppMatch,
      switched: false,
      shouldSwitchAwayFromLyrics: false
    };
  }
}

export function serializeTouchBarConfig(config: TouchBarConfig): string {
  return JSON.stringify(cloneTouchBarConfig(config));
}

export function parseTouchBarConfigJson(json: string): TouchBarConfig {
  if (!json || json.length > TOUCH_BAR_MAX_JSON_LENGTH) {
    return createDefaultTouchBarConfig();
  }
  try {
    const raw = JSON.parse(json) as Record<string, Object>;
    if (!raw || typeof raw !== 'object') {
      return createDefaultTouchBarConfig();
    }
    const rawScenes = raw['scenes'];
    if (!Array.isArray(rawScenes) || rawScenes.length === 0) {
      return createDefaultTouchBarConfig();
    }
    const scenes: TouchBarScene[] = [];
    for (let i = 0; i < rawScenes.length && scenes.length < TOUCH_BAR_MAX_SCENES; i++) {
      const item = rawScenes[i] as Record<string, Object>;
      if (!item || typeof item !== 'object') continue;
      const id = sanitizeId(typeof item['id'] === 'string' ? item['id'] as string : `scene_${i + 1}`, 'scene');
      const name = typeof item['name'] === 'string' ? item['name'] as string : `场景 ${i + 1}`;
      const isBuiltIn = typeof item['isBuiltIn'] === 'boolean' ? item['isBuiltIn'] as boolean : false;
      const autoSwitch = typeof item['autoSwitchEnabled'] === 'boolean' ? item['autoSwitchEnabled'] as boolean : true;

      const appIds: string[] = [];
      const rawApps = item['autoMatchAppIds'];
      if (Array.isArray(rawApps)) {
        for (let j = 0; j < rawApps.length; j++) {
          if (typeof rawApps[j] === 'string') appIds.push(rawApps[j] as string);
        }
      }

      const cats: number[] = [];
      const rawCats = item['autoMatchCategories'];
      if (Array.isArray(rawCats)) {
        for (let j = 0; j < rawCats.length; j++) {
          if (typeof rawCats[j] === 'number') cats.push(rawCats[j] as number);
        }
      }

      const slots: TouchBarSlot[] = [];
      const rawSlots = item['slots'];
      if (Array.isArray(rawSlots)) {
        for (let j = 0; j < rawSlots.length && slots.length < TOUCH_BAR_MAX_SLOTS; j++) {
          const s = rawSlots[j] as Record<string, Object>;
          if (!s || typeof s !== 'object') continue;
          let winOverride: TouchBarWinOverride | undefined = undefined;
          const rawWin = s['winOverride'] as Record<string, Object> | undefined;
          if (rawWin && typeof rawWin === 'object' && typeof rawWin['hidUsage'] === 'number' &&
            (rawWin['hidUsage'] as number) > 0) {
            winOverride = {
              modMask: typeof rawWin['modMask'] === 'number' ? rawWin['modMask'] as number : 0,
              hidUsage: rawWin['hidUsage'] as number
            };
          }
          slots.push(cloneSlot({
            id: typeof s['id'] === 'string' ? s['id'] as string : `${id}_slot_${j + 1}`,
            label: typeof s['label'] === 'string' ? s['label'] as string : '快捷',
            icon: typeof s['icon'] === 'string' ? s['icon'] as string : '',
            accentColor: normalizeAccentColor(typeof s['accentColor'] === 'string' ? s['accentColor'] as string : 'neutral'),
            actionType: normalizeActionType(typeof s['actionType'] === 'string' ? s['actionType'] as string : 'shortcut'),
            usePrimaryMod: typeof s['usePrimaryMod'] === 'boolean' ? s['usePrimaryMod'] as boolean : false,
            modMask: typeof s['modMask'] === 'number' ? s['modMask'] as number : 0,
            hidUsage: typeof s['hidUsage'] === 'number' ? s['hidUsage'] as number : 0,
            winOverride,
            systemActionKind: typeof s['systemActionKind'] === 'number'
              ? s['systemActionKind'] as number : TB_ACTION_TRIGGER_SCREENSHOT,
            textSnippet: typeof s['textSnippet'] === 'string' ? s['textSnippet'] as string : '',
            autoPaste: typeof s['autoPaste'] === 'boolean' ? s['autoPaste'] as boolean : false,
            modifierUsage: typeof s['modifierUsage'] === 'number' ? s['modifierUsage'] as number : HID_KEY_LSHIFT
          }));
        }
      }

      scenes.push(cloneScene({
        id,
        name,
        isBuiltIn,
        autoSwitchEnabled: autoSwitch,
        autoMatchAppIds: appIds,
        autoMatchCategories: cats,
        slots
      }));
    }

    if (scenes.length === 0) {
      return createDefaultTouchBarConfig();
    }

    return cloneTouchBarConfig({
      schemaVersion: TOUCH_BAR_SCHEMA_VERSION,
      defaultSceneId: typeof raw['defaultSceneId'] === 'string' ? raw['defaultSceneId'] as string : SCENE_ID_GENERAL,
      pinnedSceneId: typeof raw['pinnedSceneId'] === 'string' ? raw['pinnedSceneId'] as string : '',
      preferAppSceneOverLyrics: typeof raw['preferAppSceneOverLyrics'] === 'boolean'
        ? raw['preferAppSceneOverLyrics'] as boolean : true,
      scenes
    });
  } catch (_e) {
    return createDefaultTouchBarConfig();
  }
}

export function serializeRecentApps(list: TouchBarRecentApp[]): string {
  const safe = list.slice(0, TOUCH_BAR_MAX_RECENT_APPS);
  return JSON.stringify(safe);
}

export function parseRecentAppsJson(json: string): TouchBarRecentApp[] {
  if (!json || json.length > TOUCH_BAR_MAX_JSON_LENGTH) {
    return [];
  }
  try {
    const raw = JSON.parse(json) as Object[];
    if (!Array.isArray(raw)) return [];
    const out: TouchBarRecentApp[] = [];
    const seen = new Set<string>();
    for (let i = 0; i < raw.length && out.length < TOUCH_BAR_MAX_RECENT_APPS; i++) {
      const item = raw[i] as Record<string, Object>;
      if (!item || typeof item !== 'object') continue;
      const appId = typeof item['appId'] === 'string' ? (item['appId'] as string).trim() : '';
      if (!appId) continue;
      const hostOs = normalizeHostOs(typeof item['hostOs'] === 'string' ? item['hostOs'] as string : 'unknown');
      const key = `${hostOs}|${appId.toLowerCase()}`;
      if (seen.has(key)) continue;
      seen.add(key);
      const appName = typeof item['appName'] === 'string' ? (item['appName'] as string).trim() : '';
      const appCategory = typeof item['appCategory'] === 'number' ? clampCategory(item['appCategory'] as number) : 0;
      const lastSeenAt = typeof item['lastSeenAt'] === 'number' ? Math.max(0, Math.floor(item['lastSeenAt'] as number)) : 0;
      out.push({
        hostOs,
        appId,
        appName: appName || appId,
        appCategory,
        lastSeenAt
      });
    }
    return out;
  } catch (_e) {
    return [];
  }
}
