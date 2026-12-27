import { validatePromptTextViaRust } from './RustCoreBridge';

export const VIBE_CODING_CONFIG_STORAGE_KEY: string = 'deskMateVibeCodingConfigJson';

export const VIBE_MOD_SHIFT: number = 0x0010;
export const VIBE_MOD_CTRL: number = 0x0020;
export const VIBE_MOD_ALT: number = 0x0040;
export const VIBE_MOD_META: number = 0x0080;

export const VIBE_KEY_ENTER: number = 0x28;
export const VIBE_KEY_ESC: number = 0x29;
export const VIBE_KEY_BACKSPACE: number = 0x2A;
export const VIBE_KEY_TAB: number = 0x2B;
export const VIBE_KEY_SPACE: number = 0x2C;
export const VIBE_KEY_GRAVE: number = 0x35;
export const VIBE_KEY_RIGHT: number = 0x4F;
export const VIBE_KEY_LEFT: number = 0x50;
export const VIBE_KEY_DOWN: number = 0x51;
export const VIBE_KEY_UP: number = 0x52;
export const VIBE_KEY_F13: number = 0x68;
export const VIBE_KEY_F14: number = 0x69;
export const VIBE_KEY_F15: number = 0x6A;
export const VIBE_KEY_F16: number = 0x6B;
export const VIBE_KEY_F17: number = 0x6C;
export const VIBE_KEY_F18: number = 0x6D;
export const VIBE_KEY_F19: number = 0x6E;
export const VIBE_KEY_F20: number = 0x6F;
export const VIBE_KEY_RCTRL: number = 0xE4;
export const VIBE_KEY_RALT: number = 0xE6;
export const VIBE_KEY_RMETA: number = 0xE7;
export const VIBE_KEY_FN: number = 0xFF;

export const VIBE_KEY_A: number = 0x04;
export const VIBE_KEY_C: number = 0x06;
export const VIBE_KEY_H: number = 0x0B;
export const VIBE_KEY_K: number = 0x0E;
export const VIBE_KEY_L: number = 0x0F;
export const VIBE_KEY_P: number = 0x13;
export const VIBE_KEY_V: number = 0x19;

export const VIBE_TAIL_HOLD_MIN_MS: number = 80;
export const VIBE_TAIL_HOLD_MAX_MS: number = 500;
export const VIBE_TAIL_HOLD_DEFAULT_MS: number = 200;

export const VIBE_AUTO_SEND_MIN_MS: number = 150;
export const VIBE_AUTO_SEND_MAX_MS: number = 900;
export const VIBE_AUTO_SEND_DEFAULT_MS: number = 350;

export const VIBE_PROFILE_CLI: string = 'cli_agent';
export const VIBE_PROFILE_IDE: string = 'ide_agent';
export const VIBE_PROFILE_SHELL: string = 'general_shell';

export const VIBE_MAX_ACTIONS_PER_PROFILE: number = 8;
export const VIBE_MAX_PROMPT_UTF8_BYTES: number = 4000;

export type VibeTriggerMode = 'hold' | 'tap_toggle' | 'double_tap_toggle';
export type VibeActionKind = 'key_combo' | 'prompt_macro';
export type VibeOsLayout = 'macos' | 'windows';
export type VibeDictationPresetId =
  'doubao' | 'typeless' | 'macos_dictation' | 'win_voice' | 'claude_voice' | 'custom';

export interface VibeHotkeyBinding {
  modMask: number;
  primaryUsage: number;
  triggerMode: VibeTriggerMode;
  label: string;
}

export interface VibeDictationPreset {
  id: VibeDictationPresetId;
  name: string;
  subtitle: string;
  macos: VibeHotkeyBinding;
  windows: VibeHotkeyBinding;
}

export interface VibeActionItem {
  id: string;
  label: string;
  kind: VibeActionKind;
  modMask: number;
  usePrimaryMod: boolean;
  primaryUsage: number;
  repeatCount: number;
  promptText: string;
  autoEnter: boolean;
}

export interface VibeAgentProfile {
  id: string;
  name: string;
  shortName: string;
  builtIn: boolean;
  appPatterns: Array<string>;
  actions: Array<VibeActionItem>;
}

export interface VibeCodingConfig {
  version: number;
  phoneMicEnabled: boolean;
  dictationPresetId: VibeDictationPresetId;
  customHotkey: VibeHotkeyBinding;
  tailHoldMs: number;
  autoSendDelayMs: number;
  cancelSendsEsc: boolean;
  autoSwitchProfile: boolean;
  activeProfileId: string;
  profiles: Array<VibeAgentProfile>;
}

export interface VibeKeyChoice {
  usage: number;
  label: string;
  shortLabel: string;
}

export const VIBE_KEY_CHOICES: Array<VibeKeyChoice> = [
  { usage: VIBE_KEY_FN, label: 'Fn', shortLabel: 'Fn' },
  { usage: VIBE_KEY_RALT, label: '右 Option / Alt', shortLabel: 'R-Opt/Alt' },
  { usage: VIBE_KEY_RCTRL, label: '右 Ctrl', shortLabel: 'R-Ctrl' },
  { usage: VIBE_KEY_RMETA, label: '右 Cmd / Win', shortLabel: 'R-Cmd/Win' },
  { usage: VIBE_KEY_F13, label: 'F13', shortLabel: 'F13' },
  { usage: VIBE_KEY_F14, label: 'F14', shortLabel: 'F14' },
  { usage: VIBE_KEY_F15, label: 'F15', shortLabel: 'F15' },
  { usage: VIBE_KEY_F16, label: 'F16', shortLabel: 'F16' },
  { usage: VIBE_KEY_F17, label: 'F17', shortLabel: 'F17' },
  { usage: VIBE_KEY_F18, label: 'F18', shortLabel: 'F18' },
  { usage: VIBE_KEY_F19, label: 'F19', shortLabel: 'F19' },
  { usage: VIBE_KEY_F20, label: 'F20', shortLabel: 'F20' },
  { usage: VIBE_KEY_SPACE, label: 'Space', shortLabel: 'Space' },
  { usage: VIBE_KEY_ENTER, label: 'Enter', shortLabel: '↵' },
  { usage: VIBE_KEY_ESC, label: 'Esc', shortLabel: 'Esc' },
  { usage: VIBE_KEY_TAB, label: 'Tab', shortLabel: 'Tab' },
  { usage: VIBE_KEY_BACKSPACE, label: 'Backspace', shortLabel: '⌫' },
  { usage: VIBE_KEY_GRAVE, label: '` (反引号)', shortLabel: '`' },
  { usage: 0x04, label: 'A', shortLabel: 'A' },
  { usage: 0x05, label: 'B', shortLabel: 'B' },
  { usage: 0x06, label: 'C', shortLabel: 'C' },
  { usage: 0x07, label: 'D', shortLabel: 'D' },
  { usage: 0x08, label: 'E', shortLabel: 'E' },
  { usage: 0x09, label: 'F', shortLabel: 'F' },
  { usage: 0x0A, label: 'G', shortLabel: 'G' },
  { usage: 0x0B, label: 'H', shortLabel: 'H' },
  { usage: 0x0C, label: 'I', shortLabel: 'I' },
  { usage: 0x0D, label: 'J', shortLabel: 'J' },
  { usage: 0x0E, label: 'K', shortLabel: 'K' },
  { usage: 0x0F, label: 'L', shortLabel: 'L' },
  { usage: 0x10, label: 'M', shortLabel: 'M' },
  { usage: 0x11, label: 'N', shortLabel: 'N' },
  { usage: 0x12, label: 'O', shortLabel: 'O' },
  { usage: 0x13, label: 'P', shortLabel: 'P' },
  { usage: 0x14, label: 'Q', shortLabel: 'Q' },
  { usage: 0x15, label: 'R', shortLabel: 'R' },
  { usage: 0x16, label: 'S', shortLabel: 'S' },
  { usage: 0x17, label: 'T', shortLabel: 'T' },
  { usage: 0x18, label: 'U', shortLabel: 'U' },
  { usage: 0x19, label: 'V', shortLabel: 'V' },
  { usage: 0x1A, label: 'W', shortLabel: 'W' },
  { usage: 0x1B, label: 'X', shortLabel: 'X' },
  { usage: 0x1C, label: 'Y', shortLabel: 'Y' },
  { usage: 0x1D, label: 'Z', shortLabel: 'Z' }
];

export const VIBE_DICTATION_PRESETS: Array<VibeDictationPreset> = [
  {
    id: 'doubao',
    name: '豆包输入法',
    subtitle: 'Mac Fn 长按（也可改右 ⌥）· Win 右 Alt 长按',
    macos: { modMask: 0, primaryUsage: VIBE_KEY_FN, triggerMode: 'hold', label: 'Fn 长按' },
    windows: { modMask: 0, primaryUsage: VIBE_KEY_RALT, triggerMode: 'hold', label: '右 Alt 长按' }
  },
  {
    id: 'typeless',
    name: 'Typeless / VoiceInk',
    subtitle: 'Mac 右 Option 长按 · Win F20 长按',
    macos: { modMask: 0, primaryUsage: VIBE_KEY_RALT, triggerMode: 'hold', label: '右 ⌥ 长按' },
    windows: { modMask: 0, primaryUsage: VIBE_KEY_F20, triggerMode: 'hold', label: 'F20 长按' }
  },
  {
    id: 'macos_dictation',
    name: 'macOS 听写',
    subtitle: '双击 Fn 切换系统听写',
    macos: { modMask: 0, primaryUsage: VIBE_KEY_FN, triggerMode: 'double_tap_toggle', label: 'Fn 双击' },
    windows: { modMask: 0, primaryUsage: VIBE_KEY_FN, triggerMode: 'double_tap_toggle', label: 'Fn 双击' }
  },
  {
    id: 'win_voice',
    name: 'Windows 语音输入',
    subtitle: '单击 Win+H 切换听写',
    macos: { modMask: VIBE_MOD_META, primaryUsage: VIBE_KEY_H, triggerMode: 'tap_toggle', label: 'Win+H 单击' },
    windows: { modMask: VIBE_MOD_META, primaryUsage: VIBE_KEY_H, triggerMode: 'tap_toggle', label: 'Win+H 单击' }
  },
  {
    id: 'claude_voice',
    name: 'Claude Code /voice',
    subtitle: '长按 Space 语音输入',
    macos: { modMask: 0, primaryUsage: VIBE_KEY_SPACE, triggerMode: 'hold', label: 'Space 长按' },
    windows: { modMask: 0, primaryUsage: VIBE_KEY_SPACE, triggerMode: 'hold', label: 'Space 长按' }
  },
  {
    id: 'custom',
    name: '自定义热键',
    subtitle: '自选修饰键、主键与触发方式',
    macos: { modMask: 0, primaryUsage: VIBE_KEY_F18, triggerMode: 'hold', label: 'F18 长按' },
    windows: { modMask: 0, primaryUsage: VIBE_KEY_F18, triggerMode: 'hold', label: 'F18 长按' }
  }
];

function createAction(
  id: string,
  label: string,
  kind: VibeActionKind,
  modMask: number,
  usePrimaryMod: boolean,
  primaryUsage: number,
  repeatCount: number,
  promptText: string,
  autoEnter: boolean
): VibeActionItem {
  return {
    id: id,
    label: label,
    kind: kind,
    modMask: modMask,
    usePrimaryMod: usePrimaryMod,
    primaryUsage: primaryUsage,
    repeatCount: repeatCount,
    promptText: promptText,
    autoEnter: autoEnter
  };
}

export function createBuiltInVibeProfiles(): Array<VibeAgentProfile> {
  return [
    {
      id: VIBE_PROFILE_CLI,
      name: 'CLI Agent · Claude / Codex',
      shortName: 'CLI Agent',
      builtIn: true,
      appPatterns: [
        'terminal', 'iterm', 'warp', 'ghostty', 'alacritty', 'kitty',
        'wezterm', 'wt', 'windowsterminal', 'powershell', 'cmd', 'claude', 'codex'
      ],
      actions: [
        createAction('cli_allow', '允许执行', 'key_combo', 0, false, VIBE_KEY_ENTER, 1, '', false),
        createAction('cli_mode', '切换模式', 'key_combo', VIBE_MOD_SHIFT, false, VIBE_KEY_TAB, 1, '', false),
        createAction('cli_undo', '撤销回滚', 'key_combo', 0, false, VIBE_KEY_ESC, 2, '', false),
        createAction('cli_clear', '新建会话', 'prompt_macro', 0, false, 0, 1, '/clear', true),
        createAction('cli_paste', '粘贴', 'key_combo', 0, true, VIBE_KEY_V, 1, '', false),
        createAction('cli_switch', '切窗口', 'key_combo', 0, true, VIBE_KEY_TAB, 1, '', false),
        createAction('cli_test_fix', '运行测试并修复', 'prompt_macro', 0, false, 0, 1, '运行测试并修复失败用例', true),
        createAction('cli_plan', '先给方案不改代码', 'prompt_macro', 0, false, 0, 1, '先给出实现方案，暂不修改代码', true)
      ]
    },
    {
      id: VIBE_PROFILE_IDE,
      name: 'IDE Agent · Cursor / VS Code',
      shortName: 'IDE Agent',
      builtIn: true,
      appPatterns: [
        'cursor', 'code', 'vscode', 'antigravity', 'orca', 'zed',
        'windsurf', 'idea', 'xcode', 'deveco'
      ],
      actions: [
        createAction('ide_chat', '唤起对话', 'key_combo', 0, true, VIBE_KEY_L, 1, '', false),
        createAction('ide_inline', '行内编辑', 'key_combo', 0, true, VIBE_KEY_K, 1, '', false),
        createAction('ide_accept', '接受更改', 'key_combo', 0, true, VIBE_KEY_ENTER, 1, '', false),
        createAction('ide_reject', '拒绝更改', 'key_combo', 0, true, VIBE_KEY_BACKSPACE, 1, '', false),
        createAction('ide_term', '切换终端', 'key_combo', VIBE_MOD_CTRL, false, VIBE_KEY_GRAVE, 1, '', false),
        createAction('ide_open', '快速打开', 'key_combo', 0, true, VIBE_KEY_P, 1, '', false),
        createAction('ide_cont', '继续执行', 'prompt_macro', 0, false, 0, 1, '继续', true),
        createAction('ide_commit', '总结准备提交', 'prompt_macro', 0, false, 0, 1, '总结当前改动并生成提交说明', true)
      ]
    },
    {
      id: VIBE_PROFILE_SHELL,
      name: '通用终端 / 自由模式',
      shortName: '通用终端',
      builtIn: true,
      appPatterns: [],
      actions: [
        createAction('sh_enter', '发送', 'key_combo', 0, false, VIBE_KEY_ENTER, 1, '', false),
        createAction('sh_ctrl_c', '中断', 'key_combo', VIBE_MOD_CTRL, false, VIBE_KEY_C, 1, '', false),
        createAction('sh_clear', '清屏', 'key_combo', VIBE_MOD_CTRL, false, VIBE_KEY_L, 1, '', false),
        createAction('sh_copy', '复制', 'key_combo', 0, true, VIBE_KEY_C, 1, '', false),
        createAction('sh_paste', '粘贴', 'key_combo', 0, true, VIBE_KEY_V, 1, '', false),
        createAction('sh_switch', '切窗口', 'key_combo', 0, true, VIBE_KEY_TAB, 1, '', false),
        createAction('sh_macro1', '自定义宏 1', 'prompt_macro', 0, false, 0, 1, '请解释当前代码逻辑', true),
        createAction('sh_macro2', '自定义宏 2', 'prompt_macro', 0, false, 0, 1, '检查是否有潜在边界问题', true)
      ]
    }
  ];
}

export function clampVibeTailHoldMs(value: number): number {
  if (!Number.isFinite(value)) {
    return VIBE_TAIL_HOLD_DEFAULT_MS;
  }
  return Math.min(VIBE_TAIL_HOLD_MAX_MS, Math.max(VIBE_TAIL_HOLD_MIN_MS, Math.round(value)));
}

export function clampVibeAutoSendDelayMs(value: number): number {
  if (!Number.isFinite(value)) {
    return VIBE_AUTO_SEND_DEFAULT_MS;
  }
  return Math.min(VIBE_AUTO_SEND_MAX_MS, Math.max(VIBE_AUTO_SEND_MIN_MS, Math.round(value)));
}

export function triggerModeLabel(mode: VibeTriggerMode): string {
  if (mode === 'tap_toggle') {
    return '单击切换';
  }
  if (mode === 'double_tap_toggle') {
    return '双击切换';
  }
  return '长按';
}

export function keyLabelForUsage(usage: number, osLayout: VibeOsLayout): string {
  if (usage === VIBE_KEY_RALT) {
    return osLayout === 'macos' ? '右 ⌥' : '右 Alt';
  }
  if (usage === VIBE_KEY_RMETA) {
    return osLayout === 'macos' ? '右 ⌘' : '右 Win';
  }
  const found: VibeKeyChoice | undefined =
    VIBE_KEY_CHOICES.find((c: VibeKeyChoice) => c.usage === usage);
  return found !== undefined ? found.shortLabel : `0x${usage.toString(16).toUpperCase()}`;
}

export function formatVibeModMask(modMask: number, osLayout: VibeOsLayout): string {
  const parts: Array<string> = [];
  if ((modMask & VIBE_MOD_CTRL) !== 0) {
    parts.push(osLayout === 'macos' ? '⌃' : 'Ctrl+');
  }
  if ((modMask & VIBE_MOD_ALT) !== 0) {
    parts.push(osLayout === 'macos' ? '⌥' : 'Alt+');
  }
  if ((modMask & VIBE_MOD_SHIFT) !== 0) {
    parts.push(osLayout === 'macos' ? '⇧' : 'Shift+');
  }
  if ((modMask & VIBE_MOD_META) !== 0) {
    parts.push(osLayout === 'macos' ? '⌘' : 'Win+');
  }
  return parts.join('');
}

export function formatVibeHotkeyLabel(binding: VibeHotkeyBinding, osLayout: VibeOsLayout): string {
  const mods: string = formatVibeModMask(binding.modMask, osLayout);
  const key: string = keyLabelForUsage(binding.primaryUsage, osLayout);
  const modeSuffix: string = triggerModeLabel(binding.triggerMode);
  return `${mods}${key} ${modeSuffix}`;
}

export function resolveActionEffectiveModMask(action: VibeActionItem, osLayout: VibeOsLayout): number {
  let mask: number = action.modMask & (VIBE_MOD_SHIFT | VIBE_MOD_CTRL | VIBE_MOD_ALT | VIBE_MOD_META);
  if (action.usePrimaryMod) {
    mask |= osLayout === 'macos' ? VIBE_MOD_META : VIBE_MOD_CTRL;
  }
  return mask;
}

export function formatVibeActionHint(action: VibeActionItem, osLayout: VibeOsLayout): string {
  if (action.kind === 'prompt_macro') {
    const trimmed: string = action.promptText.trim();
    if (trimmed.length === 0) {
      return action.autoEnter ? '空宏 ↵' : '空宏';
    }
    const shortText: string = trimmed.length > 10 ? `${trimmed.slice(0, 10)}…` : trimmed;
    return action.autoEnter ? `${shortText} ↵` : shortText;
  }
  const mods: string = formatVibeModMask(resolveActionEffectiveModMask(action, osLayout), osLayout);
  const key: string = keyLabelForUsage(action.primaryUsage, osLayout);
  const repeat: string = action.repeatCount >= 2 ? ` ×${action.repeatCount}` : '';
  return `${mods}${key}${repeat}`;
}

export function createDefaultVibeCodingConfig(): VibeCodingConfig {
  return {
    version: 1,
    phoneMicEnabled: true,
    dictationPresetId: 'doubao',
    customHotkey: {
      modMask: 0,
      primaryUsage: VIBE_KEY_F18,
      triggerMode: 'hold',
      label: 'F18 长按'
    },
    tailHoldMs: VIBE_TAIL_HOLD_DEFAULT_MS,
    autoSendDelayMs: VIBE_AUTO_SEND_DEFAULT_MS,
    cancelSendsEsc: true,
    autoSwitchProfile: true,
    activeProfileId: VIBE_PROFILE_CLI,
    profiles: createBuiltInVibeProfiles()
  };
}

export function cloneVibeHotkey(b: VibeHotkeyBinding): VibeHotkeyBinding {
  return {
    modMask: b.modMask,
    primaryUsage: b.primaryUsage,
    triggerMode: b.triggerMode,
    label: b.label
  };
}

export function cloneVibeAction(a: VibeActionItem): VibeActionItem {
  return {
    id: a.id,
    label: a.label,
    kind: a.kind,
    modMask: a.modMask,
    usePrimaryMod: a.usePrimaryMod,
    primaryUsage: a.primaryUsage,
    repeatCount: a.repeatCount,
    promptText: a.promptText,
    autoEnter: a.autoEnter
  };
}

export function cloneVibeProfile(p: VibeAgentProfile): VibeAgentProfile {
  return {
    id: p.id,
    name: p.name,
    shortName: p.shortName,
    builtIn: p.builtIn,
    appPatterns: p.appPatterns.slice(),
    actions: p.actions.map((a: VibeActionItem) => cloneVibeAction(a))
  };
}

export function cloneVibeCodingConfig(cfg: VibeCodingConfig): VibeCodingConfig {
  return {
    version: cfg.version,
    phoneMicEnabled: cfg.phoneMicEnabled,
    dictationPresetId: cfg.dictationPresetId,
    customHotkey: cloneVibeHotkey(cfg.customHotkey),
    tailHoldMs: cfg.tailHoldMs,
    autoSendDelayMs: cfg.autoSendDelayMs,
    cancelSendsEsc: cfg.cancelSendsEsc,
    autoSwitchProfile: cfg.autoSwitchProfile,
    activeProfileId: cfg.activeProfileId,
    profiles: cfg.profiles.map((p: VibeAgentProfile) => cloneVibeProfile(p))
  };
}

interface RawVibeHotkeyDto {
  modMask?: number;
  primaryUsage?: number;
  triggerMode?: string;
  label?: string;
}

interface RawVibeActionDto {
  id?: string;
  label?: string;
  kind?: string;
  modMask?: number;
  usePrimaryMod?: boolean;
  primaryUsage?: number;
  repeatCount?: number;
  promptText?: string;
  autoEnter?: boolean;
}

interface RawVibeProfileDto {
  id?: string;
  name?: string;
  shortName?: string;
  builtIn?: boolean;
  appPatterns?: Array<string>;
  actions?: Array<RawVibeActionDto>;
}

interface RawVibeCodingConfigDto {
  version?: number;
  phoneMicEnabled?: boolean;
  dictationPresetId?: string;
  customHotkey?: RawVibeHotkeyDto;
  tailHoldMs?: number;
  autoSendDelayMs?: number;
  cancelSendsEsc?: boolean;
  autoSwitchProfile?: boolean;
  activeProfileId?: string;
  profiles?: Array<RawVibeProfileDto>;
}

function normalizeTriggerMode(value: string | undefined): VibeTriggerMode {
  if (value === 'tap_toggle' || value === 'double_tap_toggle') {
    return value;
  }
  return 'hold';
}

function normalizePresetId(value: string | undefined): VibeDictationPresetId {
  if (value === 'doubao' || value === 'typeless' || value === 'macos_dictation' ||
      value === 'win_voice' || value === 'claude_voice' || value === 'custom') {
    return value;
  }
  return 'doubao';
}

function sanitizeHotkey(raw: RawVibeHotkeyDto | undefined, fallback: VibeHotkeyBinding): VibeHotkeyBinding {
  if (raw === undefined || raw === null) {
    return cloneVibeHotkey(fallback);
  }
  const modRaw: number = typeof raw.modMask === 'number' && Number.isFinite(raw.modMask)
    ? Math.floor(raw.modMask) & (VIBE_MOD_SHIFT | VIBE_MOD_CTRL | VIBE_MOD_ALT | VIBE_MOD_META)
    : fallback.modMask;
  const usageRaw: number = typeof raw.primaryUsage === 'number' && Number.isFinite(raw.primaryUsage) &&
    raw.primaryUsage > 0 && raw.primaryUsage <= 0xFF
    ? Math.floor(raw.primaryUsage)
    : fallback.primaryUsage;
  const mode: VibeTriggerMode = normalizeTriggerMode(raw.triggerMode);
  const label: string = typeof raw.label === 'string' && raw.label.trim().length > 0
    ? raw.label.trim().slice(0, 32)
    : formatVibeHotkeyLabel({ modMask: modRaw, primaryUsage: usageRaw, triggerMode: mode, label: '' }, 'macos');
  return {
    modMask: modRaw,
    primaryUsage: usageRaw,
    triggerMode: mode,
    label: label
  };
}

function sanitizeAction(raw: RawVibeActionDto, fallbackId: string): VibeActionItem | undefined {
  const labelRaw: string = typeof raw.label === 'string' ? raw.label.trim() : '';
  if (labelRaw.length === 0) {
    return undefined;
  }
  const id: string = typeof raw.id === 'string' && raw.id.trim().length > 0
    ? raw.id.trim().slice(0, 48)
    : fallbackId;
  const kind: VibeActionKind = raw.kind === 'prompt_macro' ? 'prompt_macro' : 'key_combo';
  const modMask: number = typeof raw.modMask === 'number' && Number.isFinite(raw.modMask)
    ? Math.floor(raw.modMask) & (VIBE_MOD_SHIFT | VIBE_MOD_CTRL | VIBE_MOD_ALT | VIBE_MOD_META)
    : 0;
  const usePrimaryMod: boolean = raw.usePrimaryMod === true;
  const primaryUsage: number = typeof raw.primaryUsage === 'number' && Number.isFinite(raw.primaryUsage) &&
    raw.primaryUsage >= 0 && raw.primaryUsage <= 0xFF
    ? Math.floor(raw.primaryUsage)
    : 0;
  const repeatRaw: number = typeof raw.repeatCount === 'number' && Number.isFinite(raw.repeatCount)
    ? Math.floor(raw.repeatCount)
    : 1;
  const repeatCount: number = Math.min(3, Math.max(1, repeatRaw));
  const promptText: string = typeof raw.promptText === 'string'
    ? raw.promptText.slice(0, 240)
    : '';
  const autoEnter: boolean = raw.autoEnter !== false;
  return {
    id: id,
    label: labelRaw.slice(0, 20),
    kind: kind,
    modMask: modMask,
    usePrimaryMod: usePrimaryMod,
    primaryUsage: primaryUsage,
    repeatCount: repeatCount,
    promptText: promptText,
    autoEnter: autoEnter
  };
}

function sanitizeProfile(raw: RawVibeProfileDto, idx: number): VibeAgentProfile | undefined {
  const id: string = typeof raw.id === 'string' && raw.id.trim().length > 0
    ? raw.id.trim().slice(0, 48)
    : `custom_profile_${idx + 1}`;
  const name: string = typeof raw.name === 'string' && raw.name.trim().length > 0
    ? raw.name.trim().slice(0, 40)
    : `预设 ${idx + 1}`;
  const shortName: string = typeof raw.shortName === 'string' && raw.shortName.trim().length > 0
    ? raw.shortName.trim().slice(0, 14)
    : name.slice(0, 10);
  const builtIn: boolean = raw.builtIn === true;
  const patterns: Array<string> = [];
  if (Array.isArray(raw.appPatterns)) {
    for (let i: number = 0; i < raw.appPatterns.length; i++) {
      const item: string = raw.appPatterns[i];
      if (typeof item === 'string' && item.trim().length > 0) {
        patterns.push(item.trim().toLowerCase().slice(0, 48));
      }
    }
  }
  const actions: Array<VibeActionItem> = [];
  if (Array.isArray(raw.actions)) {
    for (let i: number = 0; i < raw.actions.length && actions.length < VIBE_MAX_ACTIONS_PER_PROFILE; i++) {
      const item: RawVibeActionDto = raw.actions[i];
      if (item !== undefined && item !== null && typeof item === 'object') {
        const sanitized: VibeActionItem | undefined = sanitizeAction(
          item,
          `${id}_act_${i + 1}`
        );
        if (sanitized !== undefined) {
          actions.push(sanitized);
        }
      }
    }
  }
  if (actions.length === 0) {
    return undefined;
  }
  return {
    id: id,
    name: name,
    shortName: shortName,
    builtIn: builtIn,
    appPatterns: patterns,
    actions: actions
  };
}

export function parseVibeCodingConfigJson(rawJson: string): VibeCodingConfig {
  const defaults: VibeCodingConfig = createDefaultVibeCodingConfig();
  if (!rawJson || rawJson.trim().length === 0) {
    return defaults;
  }
  try {
    const parsedObj: Object = JSON.parse(rawJson) as Object;
    if (parsedObj === null || typeof parsedObj !== 'object') {
      return defaults;
    }
    const obj: RawVibeCodingConfigDto = parsedObj as RawVibeCodingConfigDto;
    const profiles: Array<VibeAgentProfile> = [];
    if (Array.isArray(obj.profiles)) {
      for (let i: number = 0; i < obj.profiles.length && profiles.length < 10; i++) {
        const p: RawVibeProfileDto = obj.profiles[i];
        if (p !== undefined && p !== null && typeof p === 'object') {
          const sanitized: VibeAgentProfile | undefined = sanitizeProfile(p, i);
          if (sanitized !== undefined) {
            profiles.push(sanitized);
          }
        }
      }
    }
    // Ensure built-in profiles are always present in fallback order if none survived parsing.
    const finalProfiles: Array<VibeAgentProfile> = profiles.length > 0 ? profiles : defaults.profiles;
    const activeIdCandidate: string = typeof obj.activeProfileId === 'string' ? obj.activeProfileId : defaults.activeProfileId;
    const activeExists: boolean = finalProfiles.some((p: VibeAgentProfile) => p.id === activeIdCandidate);
    const activeProfileId: string = activeExists ? activeIdCandidate : finalProfiles[0].id;
    const rawCustomHotkey: RawVibeHotkeyDto | undefined =
      obj.customHotkey !== undefined && obj.customHotkey !== null && typeof obj.customHotkey === 'object'
        ? obj.customHotkey
        : undefined;
    return {
      version: 1,
      phoneMicEnabled: obj.phoneMicEnabled !== false,
      dictationPresetId: normalizePresetId(obj.dictationPresetId),
      customHotkey: sanitizeHotkey(rawCustomHotkey, defaults.customHotkey),
      tailHoldMs: clampVibeTailHoldMs(
        typeof obj.tailHoldMs === 'number' ? obj.tailHoldMs : defaults.tailHoldMs
      ),
      autoSendDelayMs: clampVibeAutoSendDelayMs(
        typeof obj.autoSendDelayMs === 'number' ? obj.autoSendDelayMs : defaults.autoSendDelayMs
      ),
      cancelSendsEsc: obj.cancelSendsEsc !== false,
      autoSwitchProfile: obj.autoSwitchProfile !== false,
      activeProfileId: activeProfileId,
      profiles: finalProfiles
    };
  } catch (_err) {
    return defaults;
  }
}

export function serializeVibeCodingConfig(config: VibeCodingConfig): string {
  return JSON.stringify(config);
}

export function findVibeProfileById(config: VibeCodingConfig, profileId: string): VibeAgentProfile {
  const found: VibeAgentProfile | undefined =
    config.profiles.find((p: VibeAgentProfile) => p.id === profileId);
  if (found !== undefined) {
    return found;
  }
  return config.profiles.length > 0 ? config.profiles[0] : createBuiltInVibeProfiles()[0];
}

export function resolveVibeProfileForApp(
  config: VibeCodingConfig,
  foregroundAppId: string,
  foregroundAppName: string
): VibeAgentProfile {
  const haystack: string = `${foregroundAppId} ${foregroundAppName}`.trim().toLowerCase();
  if (haystack.length > 0) {
    for (let i: number = 0; i < config.profiles.length; i++) {
      const profile: VibeAgentProfile = config.profiles[i];
      for (let j: number = 0; j < profile.appPatterns.length; j++) {
        const pattern: string = profile.appPatterns[j].trim().toLowerCase();
        if (pattern.length > 0 && haystack.indexOf(pattern) >= 0) {
          return profile;
        }
      }
    }
  }
  const fallbackShell: VibeAgentProfile | undefined =
    config.profiles.find((p: VibeAgentProfile) => p.id === VIBE_PROFILE_SHELL);
  return fallbackShell !== undefined ? fallbackShell : findVibeProfileById(config, config.activeProfileId);
}

export function resolveEffectiveHotkey(
  config: VibeCodingConfig,
  osLayout: VibeOsLayout
): VibeHotkeyBinding {
  if (config.dictationPresetId === 'custom') {
    return {
      modMask: config.customHotkey.modMask,
      primaryUsage: config.customHotkey.primaryUsage,
      triggerMode: config.customHotkey.triggerMode,
      label: formatVibeHotkeyLabel(config.customHotkey, osLayout)
    };
  }
  const preset: VibeDictationPreset | undefined =
    VIBE_DICTATION_PRESETS.find((p: VibeDictationPreset) => p.id === config.dictationPresetId);
  const chosenPreset: VibeDictationPreset = preset !== undefined ? preset : VIBE_DICTATION_PRESETS[0];
  const base: VibeHotkeyBinding = osLayout === 'windows' ? chosenPreset.windows : chosenPreset.macos;
  return {
    modMask: base.modMask,
    primaryUsage: base.primaryUsage,
    triggerMode: base.triggerMode,
    label: formatVibeHotkeyLabel(base, osLayout)
  };
}

export function resetBuiltInVibeProfile(config: VibeCodingConfig, profileId: string): VibeCodingConfig {
  const next: VibeCodingConfig = cloneVibeCodingConfig(config);
  const builtIns: Array<VibeAgentProfile> = createBuiltInVibeProfiles();
  const template: VibeAgentProfile | undefined =
    builtIns.find((p: VibeAgentProfile) => p.id === profileId);
  if (template === undefined) {
    return next;
  }
  const idx: number = next.profiles.findIndex((p: VibeAgentProfile) => p.id === profileId);
  if (idx >= 0) {
    next.profiles[idx] = cloneVibeProfile(template);
  } else {
    next.profiles.push(cloneVibeProfile(template));
  }
  return next;
}

export function utf8ByteLength(text: string): number {
  let bytes: number = 0;
  for (let i: number = 0; i < text.length; i++) {
    const code: number = text.charCodeAt(i);
    if (code < 0x80) {
      bytes += 1;
    } else if (code < 0x800) {
      bytes += 2;
    } else if (code >= 0xD800 && code <= 0xDBFF && i + 1 < text.length) {
      const next: number = text.charCodeAt(i + 1);
      if (next >= 0xDC00 && next <= 0xDFFF) {
        bytes += 4;
        i += 1;
      } else {
        bytes += 3;
      }
    } else {
      bytes += 3;
    }
  }
  return bytes;
}

export function validatePromptTextLocal(text: string): string {
  if (text.trim().length === 0) {
    return 'empty';
  }
  if (utf8ByteLength(text) > VIBE_MAX_PROMPT_UTF8_BYTES) {
    return 'too_long';
  }
  return 'valid';
}

export function validatePromptText(text: string): string {
  try {
    const delegated: string = validatePromptTextViaRust(text);
    if (delegated === 'valid' || delegated === 'empty' || delegated === 'too_long') {
      return delegated;
    }
  } catch (_err) {
    // Non-device / offline test fallback.
  }
  return validatePromptTextLocal(text);
}
