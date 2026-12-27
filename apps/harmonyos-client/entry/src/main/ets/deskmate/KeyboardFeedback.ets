import { vibrator } from '@kit.SensorServiceKit';

export class KeyboardPalmClock {
  lastKeyDownAtMs: number = 0;

  recordKeyDown(): void {
    this.lastKeyDownAtMs = Date.now();
  }
}

let presetHapticUnsupported: boolean = false;

export function triggerSoftKeyHaptic(enabled: boolean): void {
  if (!enabled) {
    return;
  }
  setTimeout(() => {
    if (presetHapticUnsupported) {
      try {
        vibrator.startVibration(
          { type: 'time', duration: 8 },
          { usage: 'touch' }
        ).catch(() => {});
      } catch (_err) {
        // Ignore devices without vibrator support.
      }
      return;
    }
    try {
      vibrator.startVibration(
        { type: 'preset', effectId: 'haptic.effect.soft', count: 1 },
        { usage: 'touch' }
      ).catch(() => {
        presetHapticUnsupported = true;
        try {
          vibrator.startVibration(
            { type: 'time', duration: 8 },
            { usage: 'touch' }
          ).catch(() => {});
        } catch (_err) {
          // Ignore devices without vibrator support.
        }
      });
    } catch (_err) {
      presetHapticUnsupported = true;
    }
  }, 0);
}
