import { CanvasPointerInput, CanvasPointerPhase } from './CanvasGestureRecognizer';

export function buildCanvasPointerInputs(event: TouchEvent, activeStylusId: number): Array<CanvasPointerInput> {
  const out: Array<CanvasPointerInput> = [];
  const seenIds: Set<number> = new Set<number>();
  const mapPhase = (touchType: TouchType): CanvasPointerPhase => {
    if (touchType === TouchType.Down) {
      return 'down';
    }
    if (touchType === TouchType.Move) {
      return 'move';
    }
    if (touchType === TouchType.Cancel) {
      return 'cancel';
    }
    return 'up';
  };
  const pushTouch = (pt: TouchObject, defaultPhase: CanvasPointerPhase) => {
    if (pt.id === activeStylusId || seenIds.has(pt.id)) {
      return;
    }
    seenIds.add(pt.id);
    const w: number = pt.width !== undefined && Number.isFinite(pt.width) ? pt.width : 0;
    const h: number = pt.height !== undefined && Number.isFinite(pt.height) ? pt.height : 0;
    const phase: CanvasPointerPhase = pt.type !== undefined ? mapPhase(pt.type) : defaultPhase;
    out.push({
      id: pt.id,
      phase: phase,
      xVp: pt.x,
      yVp: pt.y,
      majorVp: Math.max(w, h),
      normalizedSize: 0,
      canceled: phase === 'cancel' || event.type === TouchType.Cancel
    });
  };
  const fallbackPhase: CanvasPointerPhase = mapPhase(event.type);
  if (event.changedTouches !== undefined) {
    for (let i: number = 0; i < event.changedTouches.length; i++) {
      pushTouch(event.changedTouches[i], fallbackPhase);
    }
  }
  if (event.touches !== undefined) {
    for (let i: number = 0; i < event.touches.length; i++) {
      const pt: TouchObject = event.touches[i];
      const ptPhase: CanvasPointerPhase = pt.type !== undefined ? mapPhase(pt.type) : 'move';
      pushTouch(pt, ptPhase);
    }
  }
  return out;
}
