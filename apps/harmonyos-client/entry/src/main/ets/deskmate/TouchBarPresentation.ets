import { TouchBarAccentColor } from './TouchBarCustomScenes';

export interface FKeyDef {
  label: string;
  usage: number;
}

export const F_KEYS: Array<FKeyDef> = [
  { label: 'F1', usage: 0x3A },
  { label: 'F2', usage: 0x3B },
  { label: 'F3', usage: 0x3C },
  { label: 'F4', usage: 0x3D },
  { label: 'F5', usage: 0x3E },
  { label: 'F6', usage: 0x3F },
  { label: 'F7', usage: 0x40 },
  { label: 'F8', usage: 0x41 },
  { label: 'F9', usage: 0x42 },
  { label: 'F10', usage: 0x43 },
  { label: 'F11', usage: 0x44 },
  { label: 'F12', usage: 0x45 }
];

function clampColorByte(v: number): number {
  return Math.max(0, Math.min(255, Math.round(v)));
}

export function argbHex(alpha: number, r: number, g: number, b: number): string {
  const aHex: string = clampColorByte(alpha).toString(16).padStart(2, '0');
  const rHex: string = clampColorByte(r).toString(16).padStart(2, '0');
  const gHex: string = clampColorByte(g).toString(16).padStart(2, '0');
  const bHex: string = clampColorByte(b).toString(16).padStart(2, '0');
  return `#${aHex}${rHex}${gHex}${bHex}`;
}

export function formatMs(ms: number): string {
  const totalSec: number = Math.max(0, Math.floor(ms / 1000));
  const m: number = Math.floor(totalSec / 60);
  const s: number = totalSec % 60;
  const mm: string = m < 10 ? `0${m}` : `${m}`;
  const ss: string = s < 10 ? `0${s}` : `${s}`;
  return `${mm}:${ss}`;
}

class AccentSwatch {
  readonly id: string;
  readonly normalBg: string;
  readonly activeBg: string;
  readonly normalBorder: string;
  readonly activeBorder: string;
  readonly dot: string;

  constructor(id: string, normalBg: string, activeBg: string, normalBorder: string, activeBorder: string, dot: string) {
    this.id = id;
    this.normalBg = normalBg;
    this.activeBg = activeBg;
    this.normalBorder = normalBorder;
    this.activeBorder = activeBorder;
    this.dot = dot;
  }
}

const ACCENT_SWATCHES: Array<AccentSwatch> = [
  new AccentSwatch('cobalt', '#263D82FF', '#663D82FF', '#5C3D82FF', '#CC74A8FF', '#5E9BFF'),
  new AccentSwatch('amber', '#26FFB020', '#66FFB020', '#5CFFB020', '#CCFFD166', '#FFB833'),
  new AccentSwatch('emerald', '#2636CF8E', '#6636CF8E', '#5C36CF8E', '#CC6BE5B3', '#36CF8E'),
  new AccentSwatch('violet', '#268C6BFF', '#668C6BFF', '#5C8C6BFF', '#CCB19CFF', '#A285FF'),
  new AccentSwatch('coral', '#26FF5C77', '#66FF5C77', '#5CFF5C77', '#CCFF8FA3', '#FF6B81')
];

function swatchFor(accent: TouchBarAccentColor): AccentSwatch | undefined {
  for (let i = 0; i < ACCENT_SWATCHES.length; i++) {
    if (ACCENT_SWATCHES[i].id === accent) {
      return ACCENT_SWATCHES[i];
    }
  }
  return undefined;
}

export function slotAccentBg(accent: TouchBarAccentColor, highlighted: boolean): string {
  const swatch: AccentSwatch | undefined = swatchFor(accent);
  if (swatch === undefined) {
    return highlighted ? '#5C3D82FF' : '#17FFFFFF';
  }
  return highlighted ? swatch.activeBg : swatch.normalBg;
}

export function slotAccentBorder(accent: TouchBarAccentColor, highlighted: boolean): string {
  const swatch: AccentSwatch | undefined = swatchFor(accent);
  if (swatch === undefined) {
    return highlighted ? '#CC74A8FF' : '#1EFFFFFF';
  }
  return highlighted ? swatch.activeBorder : swatch.normalBorder;
}

export function slotAccentDot(accent: TouchBarAccentColor): string {
  const swatch: AccentSwatch | undefined = swatchFor(accent);
  return swatch !== undefined ? swatch.dot : '#D4DCEB';
}
