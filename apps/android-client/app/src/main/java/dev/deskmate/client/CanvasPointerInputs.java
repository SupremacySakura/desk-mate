package dev.deskmate.client;

import android.view.MotionEvent;

import java.util.ArrayList;
import java.util.List;

/** MotionEvent conversion shared by display and tablet gesture recognition. */
final class CanvasPointerInputs {
    private CanvasPointerInputs() {}

    static List<CanvasGestureRecognizer.PointerInput> fromEvent(
            MotionEvent event, float density) {
        final float safeDensity = Math.max(1f, density);
        final int action = event.getActionMasked();
        final int actionIdx = event.getActionIndex();
        final boolean isFlagCanceled = (event.getFlags() & 0x2000) != 0;
        final int count = event.getPointerCount();
        final List<CanvasGestureRecognizer.PointerInput> out = new ArrayList<>(count);
        for (int i = 0; i < count; i++) {
            final int id = event.getPointerId(i);
            final int phase;
            final boolean canceled;
            if (action == MotionEvent.ACTION_CANCEL) {
                phase = CanvasGestureRecognizer.PHASE_CANCEL;
                canceled = true;
            } else if ((action == MotionEvent.ACTION_UP && i == 0)
                    || (action == MotionEvent.ACTION_POINTER_UP && i == actionIdx)) {
                phase = isFlagCanceled
                    ? CanvasGestureRecognizer.PHASE_CANCEL
                    : CanvasGestureRecognizer.PHASE_UP;
                canceled = isFlagCanceled;
            } else if ((action == MotionEvent.ACTION_DOWN && i == 0)
                    || (action == MotionEvent.ACTION_POINTER_DOWN && i == actionIdx)) {
                phase = CanvasGestureRecognizer.PHASE_DOWN;
                canceled = false;
            } else {
                phase = CanvasGestureRecognizer.PHASE_MOVE;
                canceled = false;
            }
            final float xDp = event.getX(i) / safeDensity;
            final float yDp = event.getY(i) / safeDensity;
            final float majorDp = Math.max(event.getTouchMajor(i), event.getToolMajor(i)) / safeDensity;
            final float sizeNorm = event.getSize(i);
            out.add(new CanvasGestureRecognizer.PointerInput(
                id, phase, xDp, yDp, majorDp, sizeNorm, canceled));
        }
        return out;
    }
}
