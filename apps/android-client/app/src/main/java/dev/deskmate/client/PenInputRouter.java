package dev.deskmate.client;

import android.os.SystemClock;
import android.view.MotionEvent;

/**
 * Android stylus MotionEvent router with batched historical sample expansion,
 * hover + touch proximity tracking, tilt/pressure/barrel-button extraction,
 * eraser/barrel software toggles, and 150 ms palm rejection.
 */
final class PenInputRouter {
    interface FeedbackListener {
        void onFeedback(PenRoutingLogic.VisualFeedback feedback);
    }

    private final PenRoutingLogic logic = new PenRoutingLogic();

    void setSoftwareEraser(boolean enabled) {
        logic.setSoftwareEraser(enabled);
    }

    boolean isSoftwareEraserEnabled() {
        return logic.isSoftwareEraserEnabled();
    }

    void setSoftwareBarrelSecondary(boolean enabled) {
        logic.setSoftwareBarrelSecondary(enabled);
    }

    boolean isSoftwareBarrelSecondaryEnabled() {
        return logic.isSoftwareBarrelSecondaryEnabled();
    }

    boolean shouldSuppressFingerTouch(long uptimeMs) {
        return logic.shouldSuppressFingerTouch(uptimeMs);
    }

    boolean isPenActive() {
        return logic.isPenInRange() || logic.isPenDown();
    }

    void resetPalmRejectionState() {
        logic.resetState();
    }

    static boolean isStylusToolType(int toolType) {
        return toolType == MotionEvent.TOOL_TYPE_STYLUS
            || toolType == MotionEvent.TOOL_TYPE_ERASER;
    }

    static int findStylusPointerIndex(MotionEvent event) {
        if (event == null) {
            return -1;
        }
        final int count = event.getPointerCount();
        if (count <= 0) {
            return -1;
        }
        final int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_POINTER_DOWN || action == MotionEvent.ACTION_POINTER_UP) {
            final int actionIdx = event.getActionIndex();
            if (actionIdx >= 0 && actionIdx < count && isStylusToolType(event.getToolType(actionIdx))) {
                return actionIdx;
            }
        }
        for (int i = 0; i < count; ++i) {
            if (isStylusToolType(event.getToolType(i))) {
                return i;
            }
        }
        return -1;
    }

    static boolean hasStylusPointer(MotionEvent event) {
        return findStylusPointerIndex(event) >= 0;
    }

    boolean handleTouchEvent(
            long nativeHandle,
            MotionEvent event,
            PenRoutingLogic.SurfaceRect surfaceRect,
            boolean isDrawingTabletSurface,
            FeedbackListener onFeedback) {
        final int pointerIndex = findStylusPointerIndex(event);
        if (pointerIndex < 0) {
            return false;
        }
        if (surfaceRect == null || surfaceRect.width <= 0f || surfaceRect.height <= 0f) {
            return true;
        }

        final int action = event.getActionMasked();
        final int actionIndex = event.getActionIndex();
        final int phase;
        if (action == MotionEvent.ACTION_DOWN) {
            phase = PenRoutingLogic.PEN_PHASE_DOWN;
        } else if (action == MotionEvent.ACTION_POINTER_DOWN) {
            phase = (actionIndex == pointerIndex)
                ? PenRoutingLogic.PEN_PHASE_DOWN
                : PenRoutingLogic.PEN_PHASE_MOVE;
        } else if (action == MotionEvent.ACTION_MOVE) {
            phase = PenRoutingLogic.PEN_PHASE_MOVE;
        } else if (action == MotionEvent.ACTION_UP) {
            phase = PenRoutingLogic.PEN_PHASE_UP;
        } else if (action == MotionEvent.ACTION_POINTER_UP) {
            phase = (actionIndex == pointerIndex)
                ? PenRoutingLogic.PEN_PHASE_UP
                : PenRoutingLogic.PEN_PHASE_MOVE;
        } else {
            phase = PenRoutingLogic.PEN_PHASE_CANCEL;
        }

        final boolean hwEraser = event.getToolType(pointerIndex) == MotionEvent.TOOL_TYPE_ERASER;
        final int buttons = event.getButtonState();
        final boolean hwPrimary = (buttons & MotionEvent.BUTTON_STYLUS_PRIMARY) != 0;
        final boolean hwSecondary = (buttons & MotionEvent.BUTTON_STYLUS_SECONDARY) != 0;
        final boolean isInRange = (phase != PenRoutingLogic.PEN_PHASE_CANCEL);
        final boolean isTipDown =
            (phase == PenRoutingLogic.PEN_PHASE_DOWN || phase == PenRoutingLogic.PEN_PHASE_MOVE);
        final int flags = logic.buildFlags(
            isDrawingTabletSurface, isInRange, isTipDown, hwPrimary, hwSecondary, hwEraser);
        final long nowMs = SystemClock.uptimeMillis();

        if (phase == PenRoutingLogic.PEN_PHASE_MOVE) {
            final int historySize = event.getHistorySize();
            for (int h = 0; h < historySize; ++h) {
                final float hx = event.getHistoricalX(pointerIndex, h);
                final float hy = event.getHistoricalY(pointerIndex, h);
                final float nx = PenRoutingLogic.normalizeCoord(hx, surfaceRect.left, surfaceRect.width);
                final float ny = PenRoutingLogic.normalizeCoord(hy, surfaceRect.top, surfaceRect.height);
                final float pressure = PenRoutingLogic.clamp01(event.getHistoricalPressure(pointerIndex, h));
                final float tiltRad = event.getHistoricalAxisValue(MotionEvent.AXIS_TILT, pointerIndex, h);
                final float orientRad = event.getHistoricalAxisValue(MotionEvent.AXIS_ORIENTATION, pointerIndex, h);
                final PenRoutingLogic.TiltXY tilt = PenRoutingLogic.androidTiltToTiltXY(tiltRad, orientRad);
                logic.updateLastNorm(nx, ny);
                logic.onPenPhaseTransition(phase, nowMs);
                if (nativeHandle != 0L) {
                    NativeBridge.sendPenInput(
                        nativeHandle, phase, flags, nx, ny, pressure, tilt.tiltX, tilt.tiltY, 0f);
                }
            }
        }

        final float localX = event.getX(pointerIndex);
        final float localY = event.getY(pointerIndex);
        final float nx = PenRoutingLogic.normalizeCoord(localX, surfaceRect.left, surfaceRect.width);
        final float ny = PenRoutingLogic.normalizeCoord(localY, surfaceRect.top, surfaceRect.height);
        final float rawPressure = isTipDown ? PenRoutingLogic.clamp01(event.getPressure(pointerIndex)) : 0f;
        final PenRoutingLogic.TiltXY tilt = PenRoutingLogic.androidTiltToTiltXY(
            event.getAxisValue(MotionEvent.AXIS_TILT, pointerIndex),
            event.getAxisValue(MotionEvent.AXIS_ORIENTATION, pointerIndex));

        logic.updateLastNorm(nx, ny);
        logic.onPenPhaseTransition(phase, nowMs);
        if (nativeHandle != 0L) {
            NativeBridge.sendPenInput(
                nativeHandle, phase, flags, nx, ny, rawPressure, tilt.tiltX, tilt.tiltY, 0f);
        }

        if (onFeedback != null) {
            final boolean isEraser = hwEraser || logic.isSoftwareEraserEnabled();
            onFeedback.onFeedback(new PenRoutingLogic.VisualFeedback(
                logic.isPenInRange() || logic.isPenDown(),
                logic.isPenDown(),
                localX,
                localY,
                logic.isPenDown() ? rawPressure : 0f,
                isEraser));
        }
        return true;
    }

    boolean handleHoverEvent(
            long nativeHandle,
            MotionEvent event,
            PenRoutingLogic.SurfaceRect surfaceRect,
            boolean isDrawingTabletSurface,
            FeedbackListener onFeedback) {
        final int pointerIndex = findStylusPointerIndex(event);
        if (pointerIndex < 0) {
            return false;
        }
        if (surfaceRect == null || surfaceRect.width <= 0f || surfaceRect.height <= 0f) {
            return true;
        }

        final int action = event.getActionMasked();
        if (action != MotionEvent.ACTION_HOVER_ENTER
                && action != MotionEvent.ACTION_HOVER_MOVE
                && action != MotionEvent.ACTION_HOVER_EXIT) {
            return false;
        }

        final boolean hwEraser = event.getToolType(pointerIndex) == MotionEvent.TOOL_TYPE_ERASER;
        final int buttons = event.getButtonState();
        final boolean hwPrimary = (buttons & MotionEvent.BUTTON_STYLUS_PRIMARY) != 0;
        final boolean hwSecondary = (buttons & MotionEvent.BUTTON_STYLUS_SECONDARY) != 0;
        final long nowMs = SystemClock.uptimeMillis();

        if (action == MotionEvent.ACTION_HOVER_MOVE) {
            final int flags = logic.buildFlags(
                isDrawingTabletSurface, true, false, hwPrimary, hwSecondary, hwEraser);
            final int historySize = event.getHistorySize();
            for (int h = 0; h < historySize; ++h) {
                final float hx = event.getHistoricalX(pointerIndex, h);
                final float hy = event.getHistoricalY(pointerIndex, h);
                final float nx = PenRoutingLogic.normalizeCoord(hx, surfaceRect.left, surfaceRect.width);
                final float ny = PenRoutingLogic.normalizeCoord(hy, surfaceRect.top, surfaceRect.height);
                final float tiltRad = event.getHistoricalAxisValue(MotionEvent.AXIS_TILT, pointerIndex, h);
                final float orientRad = event.getHistoricalAxisValue(MotionEvent.AXIS_ORIENTATION, pointerIndex, h);
                final PenRoutingLogic.TiltXY tilt = PenRoutingLogic.androidTiltToTiltXY(tiltRad, orientRad);
                logic.updateLastNorm(nx, ny);
                logic.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_HOVER_MOVE, nowMs);
                if (nativeHandle != 0L) {
                    NativeBridge.sendPenInput(
                        nativeHandle, PenRoutingLogic.PEN_PHASE_HOVER_MOVE,
                        flags, nx, ny, 0f, tilt.tiltX, tilt.tiltY, 0f);
                }
            }
        }

        final float localX = event.getX(pointerIndex);
        final float localY = event.getY(pointerIndex);
        final float nx = PenRoutingLogic.normalizeCoord(localX, surfaceRect.left, surfaceRect.width);
        final float ny = PenRoutingLogic.normalizeCoord(localY, surfaceRect.top, surfaceRect.height);
        final PenRoutingLogic.TiltXY tilt = PenRoutingLogic.androidTiltToTiltXY(
            event.getAxisValue(MotionEvent.AXIS_TILT, pointerIndex),
            event.getAxisValue(MotionEvent.AXIS_ORIENTATION, pointerIndex));

        if (action == MotionEvent.ACTION_HOVER_EXIT) {
            if (logic.isPenDown()) {
                final int upFlags = logic.buildFlags(
                    isDrawingTabletSurface, true, false, hwPrimary, hwSecondary, hwEraser);
                if (nativeHandle != 0L) {
                    NativeBridge.sendPenInput(
                        nativeHandle, PenRoutingLogic.PEN_PHASE_UP,
                        upFlags, nx, ny, 0f, tilt.tiltX, tilt.tiltY, 0f);
                }
            }
            final int exitFlags = logic.buildFlags(
                isDrawingTabletSurface, false, false, hwPrimary, hwSecondary, hwEraser);
            logic.updateLastNorm(nx, ny);
            logic.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_HOVER_EXIT, nowMs);
            if (nativeHandle != 0L) {
                NativeBridge.sendPenInput(
                    nativeHandle, PenRoutingLogic.PEN_PHASE_HOVER_EXIT,
                    exitFlags, nx, ny, 0f, tilt.tiltX, tilt.tiltY, 0f);
            }
            if (onFeedback != null) {
                onFeedback.onFeedback(new PenRoutingLogic.VisualFeedback(
                    false, false, localX, localY, 0f, hwEraser || logic.isSoftwareEraserEnabled()));
            }
            return true;
        }

        final int phase = (action == MotionEvent.ACTION_HOVER_ENTER)
            ? PenRoutingLogic.PEN_PHASE_HOVER_ENTER
            : PenRoutingLogic.PEN_PHASE_HOVER_MOVE;
        final int flags = logic.buildFlags(
            isDrawingTabletSurface, true, false, hwPrimary, hwSecondary, hwEraser);
        logic.updateLastNorm(nx, ny);
        logic.onPenPhaseTransition(phase, nowMs);
        if (nativeHandle != 0L) {
            NativeBridge.sendPenInput(
                nativeHandle, phase, flags, nx, ny, 0f, tilt.tiltX, tilt.tiltY, 0f);
        }
        if (onFeedback != null) {
            onFeedback.onFeedback(new PenRoutingLogic.VisualFeedback(
                true, false, localX, localY, 0f, hwEraser || logic.isSoftwareEraserEnabled()));
        }
        return true;
    }

    void cancelIfActive(long nativeHandle, boolean isDrawingTabletSurface, FeedbackListener onFeedback) {
        final boolean wasDown = logic.isPenDown();
        final boolean wasInRange = logic.isPenInRange();
        if (!wasDown && !wasInRange) {
            return;
        }
        final float nx = logic.getLastNormX();
        final float ny = logic.getLastNormY();
        if (nativeHandle != 0L) {
            if (wasDown) {
                final int upFlags = logic.buildFlags(
                    isDrawingTabletSurface, true, false, false, false, false);
                NativeBridge.sendPenInput(
                    nativeHandle, PenRoutingLogic.PEN_PHASE_UP, upFlags, nx, ny, 0f, 0f, 0f, 0f);
            }
            final int cancelFlags = logic.buildFlags(
                isDrawingTabletSurface, false, false, false, false, false);
            NativeBridge.sendPenInput(
                nativeHandle, PenRoutingLogic.PEN_PHASE_CANCEL, cancelFlags, nx, ny, 0f, 0f, 0f, 0f);
        }
        logic.onPenPhaseTransition(PenRoutingLogic.PEN_PHASE_CANCEL, SystemClock.uptimeMillis());
        if (onFeedback != null) {
            onFeedback.onFeedback(new PenRoutingLogic.VisualFeedback(
                false, false, 0f, 0f, 0f, logic.isSoftwareEraserEnabled()));
        }
    }
}
