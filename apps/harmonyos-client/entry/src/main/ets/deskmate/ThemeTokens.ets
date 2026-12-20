export type AppearanceMode = 'system' | 'light' | 'dark';
export type AccentPresetId = 'amber' | 'pink' | 'orange' | 'teal' | 'violet' | 'blue' | 'custom';

export const APPEARANCE_MODE_STORAGE_KEY: string = 'deskMateAppearanceMode';
export const ACCENT_PRESET_STORAGE_KEY: string = 'deskMateAccentPreset';
export const CUSTOM_ACCENT_HEX_STORAGE_KEY: string = 'deskMateCustomAccentHex';
export const SYSTEM_DARK_MODE_STORAGE_KEY: string = 'deskMateDarkMode';
export const USER_REDUCE_MOTION_STORAGE_KEY: string = 'deskMateUserReduceMotion';

export const RADIUS_CARD: number = 16;
export const RADIUS_SETTINGS_PANE: number = 18;
export const RADIUS_PILL: number = 999;
export const RADIUS_AVATAR: number = 14;
export const RADIUS_ACCORDION_HEADER: number = 14;

export interface AccentPresetOption {
  id: AccentPresetId;
  name: string;
  hex: string;
  deepLight: string;
  deepDark: string;
  softLight: string;
  softDark: string;
  onPrimary: string;
}

export const ACCENT_PRESETS: Array<AccentPresetOption> = [
  {
    id: 'amber',
    name: '琥珀黄',
    hex: '#F5B82E',
    deepLight: '#A66E06',
    deepDark: '#F5C85B',
    softLight: '#33F5B82E',
    softDark: '#2EF5B82E',
    onPrimary: '#1B1C22'
  },
  {
    id: 'pink',
    name: '珊瑚粉',
    hex: '#FF6B8E',
    deepLight: '#D42E62',
    deepDark: '#FF8AA5',
    softLight: '#29FF6B8E',
    softDark: '#29FF6B8E',
    onPrimary: '#FFFFFF'
  },
  {
    id: 'orange',
    name: '活力橙',
    hex: '#FF7A2F',
    deepLight: '#C2470A',
    deepDark: '#FF9B61',
    softLight: '#29FF7A2F',
    softDark: '#29FF7A2F',
    onPrimary: '#FFFFFF'
  },
  {
    id: 'teal',
    name: '鸿蒙青',
    hex: '#0D9488',
    deepLight: '#0F766E',
    deepDark: '#2DD4BF',
    softLight: '#260D9488',
    softDark: '#260D9488',
    onPrimary: '#FFFFFF'
  },
  {
    id: 'violet',
    name: '丁香紫',
    hex: '#8B5CF6',
    deepLight: '#6D28D9',
    deepDark: '#B794F6',
    softLight: '#298B5CF6',
    softDark: '#298B5CF6',
    onPrimary: '#FFFFFF'
  },
  {
    id: 'blue',
    name: '极光蓝',
    hex: '#2E7BFF',
    deepLight: '#1D5FD1',
    deepDark: '#6CA4FF',
    softLight: '#242E7BFF',
    softDark: '#242E7BFF',
    onPrimary: '#FFFFFF'
  }
];

export interface OinkPalette {
  isDark: boolean;
  primary: string;
  primaryDeep: string;
  primarySoft: string;
  onPrimary: string;
  bg: string;
  surface: string;
  card: string;
  cardSolid: string;
  well: string;
  border: string;
  divider: string;
  text: string;
  text2: string;
  text3: string;
  inv: string;
  onInv: string;
  online: string;
  onlineText: string;
  onlineSoft: string;
  unpaired: string;
  unpairedSoft: string;
  offline: string;
  danger: string;
  dangerSoft: string;
  botCircle: string;
}

const HEX_COLOR_PATTERN: RegExp = /^#[0-9A-Fa-f]{6}$/;

export function isValidHexColor(raw: string): boolean {
  return HEX_COLOR_PATTERN.test(raw.trim());
}

export function normalizeHexColor(raw: string, fallback: string = '#F5B82E'): string {
  const trimmed: string = raw.trim();
  const prefixed: string = trimmed.startsWith('#') ? trimmed : `#${trimmed}`;
  if (HEX_COLOR_PATTERN.test(prefixed)) {
    return prefixed.toUpperCase();
  }
  return fallback;
}

export function normalizeAppearanceMode(raw: string): AppearanceMode {
  if (raw === 'light' || raw === 'dark') {
    return raw;
  }
  return 'system';
}

export function normalizeAccentPreset(raw: string): AccentPresetId {
  if (
    raw === 'amber' ||
    raw === 'pink' ||
    raw === 'orange' ||
    raw === 'teal' ||
    raw === 'violet' ||
    raw === 'blue' ||
    raw === 'custom'
  ) {
    return raw;
  }
  return 'amber';
}

export function resolveIsDark(appearanceMode: string, systemDark: boolean): boolean {
  const mode: AppearanceMode = normalizeAppearanceMode(appearanceMode);
  if (mode === 'dark') {
    return true;
  }
  if (mode === 'light') {
    return false;
  }
  return systemDark;
}

function hexLuminance(hex: string): number {
  const r: number = parseInt(hex.substring(1, 3), 16) / 255;
  const g: number = parseInt(hex.substring(3, 5), 16) / 255;
  const b: number = parseInt(hex.substring(5, 7), 16) / 255;
  return 0.299 * r + 0.587 * g + 0.114 * b;
}

function scaleHexChannel(hexByte: string, factor: number, add: number): string {
  const value: number = parseInt(hexByte, 16);
  const next: number = Math.min(255, Math.max(0, Math.round(value * factor + add)));
  return next.toString(16).padStart(2, '0').toUpperCase();
}

function deriveDeepColor(hex: string, isDark: boolean): string {
  const r: string = hex.substring(1, 3);
  const g: string = hex.substring(3, 5);
  const b: string = hex.substring(5, 7);
  if (isDark) {
    return `#${scaleHexChannel(r, 0.82, 46)}${scaleHexChannel(g, 0.82, 46)}${scaleHexChannel(b, 0.82, 46)}`;
  }
  return `#${scaleHexChannel(r, 0.72, 0)}${scaleHexChannel(g, 0.72, 0)}${scaleHexChannel(b, 0.72, 0)}`;
}

export function resolveOinkPalette(
  appearanceMode: string,
  systemDark: boolean,
  accentPreset: string,
  customAccentHex: string
): OinkPalette {
  const isDark: boolean = resolveIsDark(appearanceMode, systemDark);
  const presetId: AccentPresetId = normalizeAccentPreset(accentPreset);

  let primary: string = '#F5B82E';
  let primaryDeep: string = isDark ? '#F5C85B' : '#A66E06';
  let primarySoft: string = isDark ? '#2EF5B82E' : '#33F5B82E';
  let onPrimary: string = '#1B1C22';

  if (presetId === 'custom') {
    const validHex: string = normalizeHexColor(customAccentHex, '#F5B82E');
    primary = validHex;
    primaryDeep = deriveDeepColor(validHex, isDark);
    primarySoft = `#29${validHex.substring(1)}`;
    onPrimary = hexLuminance(validHex) > 0.62 ? '#1B1C22' : '#FFFFFF';
  } else {
    const found: AccentPresetOption | undefined =
      ACCENT_PRESETS.find((item: AccentPresetOption) => item.id === presetId);
    const chosen: AccentPresetOption = found !== undefined ? found : ACCENT_PRESETS[0];
    primary = chosen.hex;
    primaryDeep = isDark ? chosen.deepDark : chosen.deepLight;
    primarySoft = isDark ? chosen.softDark : chosen.softLight;
    onPrimary = chosen.onPrimary;
  }

  if (isDark) {
    return {
      isDark: true,
      primary: primary,
      primaryDeep: primaryDeep,
      primarySoft: primarySoft,
      onPrimary: onPrimary,
      bg: '#151413',
      surface: '#242321',
      card: '#242321',
      cardSolid: '#2A2927',
      well: '#1B1A18',
      border: '#14FFFFFF',
      divider: '#13FFFFFF',
      text: '#F4F4F6',
      text2: '#AEACA8',
      text3: '#7A7875',
      inv: '#EEEEF0',
      onInv: '#1B1C22',
      online: '#5FD99A',
      onlineText: '#5FD99A',
      onlineSoft: '#245FD99A',
      unpaired: '#FFC35C',
      unpairedSoft: '#24FFC35C',
      offline: '#7A7875',
      danger: '#F8717D',
      dangerSoft: '#29F8717D',
      botCircle: '#2E2C29'
    };
  }

  return {
    isDark: false,
    primary: primary,
    primaryDeep: primaryDeep,
    primarySoft: primarySoft,
    onPrimary: onPrimary,
    bg: '#F4F4F6',
    surface: '#FFFFFF',
    card: '#FFFFFF',
    cardSolid: '#FFFFFF',
    well: '#ECECEF',
    border: '#141B1C22',
    divider: '#121B1C22',
    text: '#1B1C22',
    text2: '#5F606A',
    text3: '#9698A2',
    inv: '#1B1C22',
    onInv: '#F4F4F6',
    online: '#2FBF71',
    onlineText: '#17794D',
    onlineSoft: '#1F2FBF71',
    unpaired: '#F5A524',
    unpairedSoft: '#24F5A524',
    offline: '#9698A2',
    danger: '#F04452',
    dangerSoft: '#24F04452',
    botCircle: '#E9E9EE'
  };
}

export function hexWithAlpha(hex: string, alphaByte: number): string {
  const clamped: number = Math.min(255, Math.max(0, Math.round(alphaByte)));
  const alphaHex: string = clamped.toString(16).padStart(2, '0').toUpperCase();
  const normalized: string = normalizeHexColor(hex, '#F5B82E');
  return `#${alphaHex}${normalized.substring(1)}`;
}

export function hexToRgba(hex: string, alpha: number): string {
  const normalized: string = normalizeHexColor(hex, '#F5B82E');
  const r: number = parseInt(normalized.substring(1, 3), 16);
  const g: number = parseInt(normalized.substring(3, 5), 16);
  const b: number = parseInt(normalized.substring(5, 7), 16);
  const clampedAlpha: number = Math.min(1, Math.max(0, alpha));
  return `rgba(${r}, ${g}, ${b}, ${clampedAlpha.toFixed(2)})`;
}
