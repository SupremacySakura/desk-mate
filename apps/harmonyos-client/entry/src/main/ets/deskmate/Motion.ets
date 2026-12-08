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

export function responsiveSpringAnimateParam(
  reduceMotion: boolean,
  response: number = 0.22,
  damping: number = 0.90
): AnimateParam {
  if (reduceMotion) {
    return { duration: 110, curve: Curve.EaseOut };
  }
  return { curve: curves.responsiveSpringMotion(response, damping) };
}

export function anchoredPopoverTransition(
  reduceMotion: boolean,
  anchorX: string = '0%',
  anchorY: string = '0%',
  offsetX: number = -8,
  offsetY: number = -4
): TransitionEffect {
  if (reduceMotion) {
    return TransitionEffect.asymmetric(
      TransitionEffect.OPACITY.animation({ duration: 150, curve: Curve.EaseOut }),
      TransitionEffect.OPACITY.animation({ duration: 110, curve: Curve.EaseOut })
    );
  }
  return TransitionEffect.asymmetric(
    TransitionEffect.OPACITY
      .combine(TransitionEffect.translate({ x: offsetX, y: offsetY }))
      .combine(TransitionEffect.scale({ x: 0.92, y: 0.92, centerX: anchorX, centerY: anchorY }))
      .animation({ curve: curves.springMotion(0.28, 0.88) }),
    TransitionEffect.OPACITY
      .combine(TransitionEffect.translate({ x: Math.round(offsetX * 0.75), y: Math.round(offsetY * 0.75) }))
      .combine(TransitionEffect.scale({ x: 0.94, y: 0.94, centerX: anchorX, centerY: anchorY }))
      .animation({ duration: 145, curve: Curve.EaseOut })
  );
}

export function sidebarEdgeTransition(
  reduceMotion: boolean,
  onRight: boolean
): TransitionEffect {
  if (reduceMotion) {
    return TransitionEffect.asymmetric(
      TransitionEffect.OPACITY.animation({ duration: 160, curve: Curve.EaseOut }),
      TransitionEffect.OPACITY.animation({ duration: 120, curve: Curve.EaseOut })
    );
  }
  const shiftX: number = onRight ? 24 : -24;
  const anchorX: string = onRight ? '100%' : '0%';
  return TransitionEffect.asymmetric(
    TransitionEffect.OPACITY
      .combine(TransitionEffect.translate({ x: shiftX }))
      .combine(TransitionEffect.scale({ x: 0.96, y: 0.98, centerX: anchorX, centerY: '50%' }))
      .animation({ curve: curves.springMotion(0.32, 1.0) }),
    TransitionEffect.OPACITY
      .combine(TransitionEffect.translate({ x: shiftX }))
      .combine(TransitionEffect.scale({ x: 0.96, y: 0.98, centerX: anchorX, centerY: '50%' }))
      .animation({ duration: 150, curve: Curve.EaseOut })
  );
}

export function modalScaleTransition(reduceMotion: boolean): TransitionEffect {
  if (reduceMotion) {
    return TransitionEffect.asymmetric(
      TransitionEffect.OPACITY.animation({ duration: 160, curve: Curve.EaseOut }),
      TransitionEffect.OPACITY.animation({ duration: 120, curve: Curve.EaseOut })
    );
  }
  return TransitionEffect.asymmetric(
    TransitionEffect.OPACITY
      .combine(TransitionEffect.scale({ x: 0.95, y: 0.95, centerX: '50%', centerY: '50%' }))
      .animation({ curve: curves.springMotion(0.30, 1.0) }),
    TransitionEffect.OPACITY
      .combine(TransitionEffect.scale({ x: 0.96, y: 0.96, centerX: '50%', centerY: '50%' }))
      .animation({ duration: 150, curve: Curve.EaseOut })
  );
}

export function backdropScrimTransition(reduceMotion: boolean): TransitionEffect {
  const enterMs: number = reduceMotion ? 140 : 180;
  const exitMs: number = reduceMotion ? 110 : 140;
  return TransitionEffect.asymmetric(
    TransitionEffect.OPACITY.animation({ duration: enterMs, curve: Curve.EaseOut }),
    TransitionEffect.OPACITY.animation({ duration: exitMs, curve: Curve.EaseOut })
  );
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
