import { curves } from '@kit.ArkUI';

export const REDUCE_MOTION_STORAGE_KEY: string = 'deskMateReduceMotion';

export function uiSpringAnimateParam(
  reduceMotion: boolean,
  response: number = 0.30,
  damping: number = 1.0
): AnimateParam {
  if (reduceMotion) {
    return { duration: 160, curve: Curve.EaseOut };
  }
  return { curve: curves.springMotion(response, damping) };
}

export function panelExpandTransition(
  reduceMotion: boolean,
  offsetY: number = -6,
  response: number = 0.30,
  withScale: boolean = false
): TransitionEffect {
  if (reduceMotion) {
    return TransitionEffect.asymmetric(
      TransitionEffect.OPACITY.animation({ duration: 160, curve: Curve.EaseOut }),
      TransitionEffect.OPACITY.animation({ duration: 120, curve: Curve.EaseOut })
    );
  }
  let appear: TransitionEffect = TransitionEffect.OPACITY
    .combine(TransitionEffect.translate({ y: offsetY }));
  let disappear: TransitionEffect = TransitionEffect.OPACITY
    .combine(TransitionEffect.translate({ y: Math.round(offsetY * 0.65) }));
  if (withScale) {
    appear = appear.combine(TransitionEffect.scale({ x: 0.98, y: 0.98, centerX: '50%', centerY: '0%' }));
    disappear = disappear.combine(TransitionEffect.scale({ x: 0.98, y: 0.98, centerX: '50%', centerY: '0%' }));
  }
  return TransitionEffect.asymmetric(
    appear.animation({ curve: curves.springMotion(response, 1.0) }),
    disappear.animation({ duration: 135, curve: Curve.EaseOut })
  );
}

export function cardSwapTransition(reduceMotion: boolean): TransitionEffect {
  if (reduceMotion) {
    return TransitionEffect.asymmetric(
      TransitionEffect.OPACITY.animation({ duration: 180, curve: Curve.EaseOut }),
      TransitionEffect.OPACITY.animation({ duration: 140, curve: Curve.EaseOut })
    );
  }
  return TransitionEffect.asymmetric(
    TransitionEffect.OPACITY
      .combine(TransitionEffect.scale({ x: 0.98, y: 0.98, centerX: '50%', centerY: '0%' }))
      .animation({ curve: curves.springMotion(0.32, 1.0) }),
    TransitionEffect.OPACITY
      .combine(TransitionEffect.scale({ x: 0.98, y: 0.98, centerX: '50%', centerY: '0%' }))
      .animation({ duration: 150, curve: Curve.EaseOut })
  );
}

export function projectMomentum(velocityVpPerSec: number, decelerationRate: number = 0.992): number {
  if (!Number.isFinite(velocityVpPerSec)) {
    return 0;
  }
  const projected: number = (velocityVpPerSec / 1000) * decelerationRate / (1 - decelerationRate);
  return Math.min(600, Math.max(-600, projected));
}

export function rubberbandOffset(
  overshoot: number,
  dimension: number = 120,
  constant: number = 0.45
): number {
  if (!Number.isFinite(overshoot) || overshoot === 0) {
    return 0;
  }
  return (overshoot * dimension * constant) / (dimension + constant * Math.abs(overshoot));
}
