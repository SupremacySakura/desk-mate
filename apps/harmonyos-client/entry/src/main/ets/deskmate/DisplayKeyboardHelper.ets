import { KeyboardOsLayout } from './KeyboardLayout';
import { HostOsType } from './UiModels';

function clampHeight(value: number, minVp: number, maxVp: number): number {
  return Math.min(maxVp, Math.max(minVp, value));
}

export function resolveDefaultDisplayKeyboardOsLayout(
  hostOs: HostOsType,
  handshakeHostOs: string
): KeyboardOsLayout {
  if (handshakeHostOs === 'windows' || hostOs === 'windows') {
    return 'windows';
  }
  return 'macos';
}

export function computeDisplayKeyboardHeightVp(
  containerHeightVp: number,
  isPhone: boolean,
  isPortrait: boolean,
  includeFunctionRow: boolean
): number {
  if (!Number.isFinite(containerHeightVp) || containerHeightVp <= 0) {
    if (isPortrait) {
      if (isPhone) {
        return includeFunctionRow ? 285 : 250;
      }
      return includeFunctionRow ? 330 : 290;
    }
    if (isPhone) {
      return includeFunctionRow ? 240 : 210;
    }
    return includeFunctionRow ? 320 : 280;
  }

  let heightVp: number = 0;
  if (isPortrait) {
    if (isPhone) {
      heightVp = includeFunctionRow
        ? clampHeight(Math.round(containerHeightVp * 0.40), 240, 325)
        : clampHeight(Math.round(containerHeightVp * 0.35), 210, 290);
    } else {
      heightVp = includeFunctionRow
        ? clampHeight(Math.round(containerHeightVp * 0.36), 275, 380)
        : clampHeight(Math.round(containerHeightVp * 0.32), 240, 340);
    }
  } else if (isPhone) {
    heightVp = includeFunctionRow
      ? clampHeight(Math.round(containerHeightVp * 0.54), 195, 295)
      : clampHeight(Math.round(containerHeightVp * 0.48), 170, 260);
  } else {
    heightVp = includeFunctionRow
      ? clampHeight(Math.round(containerHeightVp * 0.43), 250, 410)
      : clampHeight(Math.round(containerHeightVp * 0.38), 220, 360);
  }

  const maxAllowedVp: number = Math.max(160, Math.floor(containerHeightVp * 0.52));
  return Math.min(heightVp, maxAllowedVp);
}
