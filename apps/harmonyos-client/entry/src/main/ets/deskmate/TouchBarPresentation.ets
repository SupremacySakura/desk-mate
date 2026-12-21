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

export function slotAccentBg(accent: TouchBarAccentColor, highlighted: boolean): string {
  if (highlighted) {
    switch (accent) {
      case 'cobalt': return '#663D82FF';
      case 'amber': return '#66FFB020';
      case 'emerald': return '#6636CF8E';
      case 'violet': return '#668C6BFF';
      case 'coral': return '#66FF5C77';
      default: return '#5C3D82FF';
    }
  }
  switch (accent) {
    case 'cobalt': return '#263D82FF';
    case 'amber': return '#26FFB020';
    case 'emerald': return '#2636CF8E';
    case 'violet': return '#268C6BFF';
    case 'coral': return '#26FF5C77';
    default: return '#17FFFFFF';
  }
}

export function slotAccentBorder(accent: TouchBarAccentColor, highlighted: boolean): string {
  if (highlighted) {
    switch (accent) {
      case 'cobalt': return '#CC74A8FF';
      case 'amber': return '#CCFFD166';
      case 'emerald': return '#CC6BE5B3';
      case 'violet': return '#CCB19CFF';
      case 'coral': return '#CCFF8FA3';
      default: return '#CC74A8FF';
    }
  }
  switch (accent) {
    case 'cobalt': return '#5C3D82FF';
    case 'amber': return '#5CFFB020';
    case 'emerald': return '#5C36CF8E';
    case 'violet': return '#5C8C6BFF';
    case 'coral': return '#5CFF5C77';
    default: return '#1EFFFFFF';
  }
}

export function slotAccentDot(accent: TouchBarAccentColor): string {
  switch (accent) {
    case 'cobalt': return '#5E9BFF';
    case 'amber': return '#FFB833';
    case 'emerald': return '#36CF8E';
    case 'violet': return '#A285FF';
    case 'coral': return '#FF6B81';
    default: return '#D4DCEB';
  }
}
