package dev.deskmate.client;

import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.SurfaceView;

import java.util.List;

/** Per-display pen and finger routing. Session capabilities are read at event time. */
final class DisplayInputController {
    interface Host {
        long nativeHandle();
        boolean supportsStylus();
        boolean supportsCanvasTouch();
        boolean threeFingerEnabled();
        boolean fourFingerEnabled();
        float density();
        void refreshGestureConfig();
        void showShortcutToast(String text);
    }

    private final Host host;
    private final PenInputRouter displayPenInputRouter = new PenInputRouter();
    private final CanvasGestureRecognizer displayGestureRecognizer = new CanvasGestureRecognizer();
    private boolean hadActiveFingerContacts;
    private boolean hadLegacyDirectFingerContacts;
    private boolean displayCanvasTouchActive;
    private boolean displayMultiFingerBlocked;
    private int[] pointerIds = new int[10];
    private float[] pointerXs = new float[10];
    private float[] pointerYs = new float[10];

    DisplayInputController(Host host) {
        this.host = host;
    }

    void setPressureCurveConfig(PressureCurve.Config config) {
        displayPenInputRouter.setPressureCurveConfig(config);
    }

    void configureGestures(boolean canvasGesturesEnabled, String canvasGestureActivation,
                           boolean macHost, boolean penOnlyMode) {
        displayGestureRecognizer.setConfig(
            canvasGesturesEnabled, canvasGestureActivation, macHost, penOnlyMode);
        if (!canvasGesturesEnabled && !penOnlyMode && !displayGestureRecognizer.isIdle()) {
            displayGestureRecognizer.reset(true, displayGestureListener);
        }
    }

    void resetGestures() {
        displayGestureRecognizer.reset(true, displayGestureListener);
    }

    void cancelPen() {
        displayPenInputRouter.cancelIfActive(host.nativeHandle(), false, null);
    }

    void resetSession() {
        cancelPen();
        displayPenInputRouter.resetPalmRejectionState();
        resetGestures();
        displayGestureRecognizer.clearStylusActivity();
        clearFingerContacts();
        clearCanvasTouch();
    }

    void clearFingerContacts() {
        hadActiveFingerContacts = false;
        hadLegacyDirectFingerContacts = false;
        displayMultiFingerBlocked = false;
    }

    void clearCanvasTouch() {
        displayCanvasTouchActive = false;
    }

    void cancelActiveFingers() {
        if (hadActiveFingerContacts && host.nativeHandle() != 0L) {
            NativeBridge.touchFrameWithOptions(
                host.nativeHandle(), true, displayCanvasTouchActive && host.supportsCanvasTouch(),
                0, null, null, null);
        }
        clearFingerContacts();
        displayCanvasTouchActive = false;
    }

    private void sendDisplayShortcutSpec(CanvasGestureRecognizer.ShortcutSpec spec) {
        if (host.nativeHandle() == 0L || spec == null || spec.hidUsage == 0) return;
        final int[] modUsages = new int[4];
        final int[] modBits = new int[4];
        int count = 0;
        if ((spec.modMask & TabletExpressKeys.HID_MOD_CTRL) != 0) {
            modUsages[count] = TabletExpressKeys.HID_KEY_LCTRL;
            modBits[count++] = TabletExpressKeys.HID_MOD_CTRL;
        }
        if ((spec.modMask & TabletExpressKeys.HID_MOD_ALT) != 0) {
            modUsages[count] = TabletExpressKeys.HID_KEY_LALT;
            modBits[count++] = TabletExpressKeys.HID_MOD_ALT;
        }
        if ((spec.modMask & TabletExpressKeys.HID_MOD_SHIFT) != 0) {
            modUsages[count] = TabletExpressKeys.HID_KEY_LSHIFT;
            modBits[count++] = TabletExpressKeys.HID_MOD_SHIFT;
        }
        if ((spec.modMask & TabletExpressKeys.HID_MOD_META) != 0) {
            modUsages[count] = TabletExpressKeys.HID_KEY_LMETA;
            modBits[count++] = TabletExpressKeys.HID_MOD_META;
        }
        int runningMask = 0;
        for (int i = 0; i < count; i++) {
            runningMask |= modBits[i];
            NativeBridge.sendInput(host.nativeHandle(), TabletExpressKeys.KEY_KIND, 0,
                runningMask | TabletExpressKeys.HID_FLAG_KEY_DOWN, 0f, 0f, 0f, 0f, modUsages[i]);
        }
        NativeBridge.sendInput(host.nativeHandle(), TabletExpressKeys.KEY_KIND, 0,
            runningMask | TabletExpressKeys.HID_FLAG_KEY_DOWN, 0f, 0f, 0f, 0f, spec.hidUsage);
        NativeBridge.sendInput(host.nativeHandle(), TabletExpressKeys.KEY_KIND, 0,
            runningMask, 0f, 0f, 0f, 0f, spec.hidUsage);
        for (int i = count - 1; i >= 0; i--) {
            runningMask &= ~modBits[i];
            NativeBridge.sendInput(host.nativeHandle(), TabletExpressKeys.KEY_KIND, 0,
                runningMask, 0f, 0f, 0f, 0f, modUsages[i]);
        }
    }

    private final CanvasGestureRecognizer.Listener displayGestureListener =
        new CanvasGestureRecognizer.Listener() {
            @Override
            public void onTriggerShortcut(CanvasGestureRecognizer.ShortcutSpec spec) {
                sendDisplayShortcutSpec(spec);
                host.showShortcutToast(spec.toastText);
            }

            @Override
            public void onTrackpadFrame(List<CanvasGestureRecognizer.TrackpadOutputEvent> events) {
            }

            @Override
            public void onTrackpadCancel() {
            }

            @Override
            public void onDisplayTouchFrame(boolean cancel, List<CanvasGestureRecognizer.DisplayOutputPoint> points) {
                if (host.nativeHandle() == 0L) return;
                final long nowMs = SystemClock.uptimeMillis();
                if (!cancel && points != null && points.size() == 2
                        && host.supportsCanvasTouch()
                        && displayGestureRecognizer.isDisplayShortcutGateOpen(nowMs)) {
                    displayCanvasTouchActive = true;
                } else if (!cancel && points != null && points.size() >= 3) {
                    displayCanvasTouchActive = false;
                }
                final boolean sendCanvasTouch =
                    host.supportsCanvasTouch() && displayCanvasTouchActive;
                if (cancel || points == null) {
                    hadActiveFingerContacts = false;
                    displayCanvasTouchActive = false;
                    displayMultiFingerBlocked = false;
                    NativeBridge.touchFrameWithOptions(
                        host.nativeHandle(), true, sendCanvasTouch, 0, null, null, null);
                    return;
                }
                final int count = points.size();
                if (count == 0) {
                    displayCanvasTouchActive = false;
                    if (displayMultiFingerBlocked) {
                        displayMultiFingerBlocked = false;
                        hadActiveFingerContacts = false;
                        return;
                    }
                } else if (ThemeTokens.shouldBlockMultiFingerGesture(
                        count, host.threeFingerEnabled(), host.fourFingerEnabled())) {
                    if (!displayMultiFingerBlocked) {
                        displayMultiFingerBlocked = true;
                        hadActiveFingerContacts = false;
                        displayCanvasTouchActive = false;
                        NativeBridge.touchFrameWithOptions(
                            host.nativeHandle(), true, sendCanvasTouch, 0, null, null, null);
                    }
                    return;
                } else if (displayMultiFingerBlocked) {
                    return;
                }
                final float density = Math.max(1f, host.density());
                ensureCapacity(count);
                for (int i = 0; i < count; i++) {
                    final CanvasGestureRecognizer.DisplayOutputPoint pt = points.get(i);
                    pointerIds[i] = pt.id;
                    pointerXs[i] = pt.xDp * density;
                    pointerYs[i] = pt.yDp * density;
                }
                hadActiveFingerContacts = count > 0;
                NativeBridge.touchFrameWithOptions(
                    host.nativeHandle(), false, sendCanvasTouch, count, pointerIds, pointerXs, pointerYs);
                if (count == 0) {
                    displayCanvasTouchActive = false;
                }
            }
        };

    private PenRoutingLogic.SurfaceRect surfaceViewRect(SurfaceView surfaceView) {
        final int w = surfaceView != null ? surfaceView.getWidth() : 0;
        final int h = surfaceView != null ? surfaceView.getHeight() : 0;
        return new PenRoutingLogic.SurfaceRect(
            0f, 0f, Math.max(1f, (float) w), Math.max(1f, (float) h));
    }

    boolean handleSurfaceHover(SurfaceView surfaceView, MotionEvent event) {
        if (host.nativeHandle() == 0L) {
            return false;
        }
        if (PenInputRouter.hasStylusPointer(event)) {
            if (!host.supportsStylus()) {
                displayGestureRecognizer.recordStylusActivity(SystemClock.uptimeMillis());
                return false;
            }
            final boolean handled = displayPenInputRouter.handleHoverEvent(
                host.nativeHandle(), event, surfaceViewRect(surfaceView), false, null);
            displayGestureRecognizer.recordStylusActivity(
                SystemClock.uptimeMillis(),
                displayPenInputRouter.getLastNormXOrNegative(),
                displayPenInputRouter.getLastNormYOrNegative());
            return handled;
        }
        return false;
    }

    boolean handleTouch(SurfaceView surfaceView, MotionEvent event) {
        if (host.nativeHandle() == 0L) {
            return false;
        }
        final long nowMs = SystemClock.uptimeMillis();
        if (PenInputRouter.hasStylusPointer(event)) {
            if (!host.supportsStylus()) {
                displayGestureRecognizer.recordStylusActivity(nowMs);
                return false;
            }
            if (hadActiveFingerContacts) {
                NativeBridge.touchFrameWithOptions(
                    host.nativeHandle(), true, displayCanvasTouchActive && host.supportsCanvasTouch(),
                    0, null, null, null);
                hadActiveFingerContacts = false;
                hadLegacyDirectFingerContacts = false;
                displayCanvasTouchActive = false;
            }
            final boolean handled = displayPenInputRouter.handleTouchEvent(
                host.nativeHandle(), event, surfaceViewRect(surfaceView), false, null);
            displayGestureRecognizer.recordStylusActivity(
                nowMs,
                displayPenInputRouter.getLastNormXOrNegative(),
                displayPenInputRouter.getLastNormYOrNegative());
            if (displayPenInputRouter.isPenDown()) {
                displayGestureRecognizer.notifyPenTipDown(displayGestureListener);
            }
            return handled;
        }

        host.refreshGestureConfig();
        if (displayGestureRecognizer.isDisplayShortcutGateOpen(nowMs)
                || !displayGestureRecognizer.isIdle()) {
            if (hadLegacyDirectFingerContacts) {
                NativeBridge.touchFrame(host.nativeHandle(), true, 0, null, null, null);
                hadLegacyDirectFingerContacts = false;
                hadActiveFingerContacts = false;
            }
            final float density = Math.max(1f, host.density());
            final PenRoutingLogic.SurfaceRect rect = surfaceViewRect(surfaceView);
            final List<CanvasGestureRecognizer.PointerInput> pointers =
                CanvasPointerInputs.fromEvent(event, density);
            displayGestureRecognizer.processTouchFrame(
                nowMs,
                rect.width / density,
                rect.height / density,
                pointers,
                false,
                host.supportsStylus() && displayPenInputRouter.isPenInRange(),
                host.supportsStylus() && displayPenInputRouter.isPenDown(),
                host.supportsStylus() ? displayPenInputRouter.getLastPenInactiveAtMs() : -1L,
                event.getActionMasked() == MotionEvent.ACTION_CANCEL,
                displayGestureListener);
            return true;
        }

        if (host.supportsStylus()) {
            final boolean blocked = displayPenInputRouter.shouldSuppressMultiFingerTouch()
                || (event.getPointerCount() <= 1
                    && displayPenInputRouter.shouldSuppressSingleFingerTouch(nowMs));
            if (blocked) {
                if (hadActiveFingerContacts) {
                    NativeBridge.touchFrame(host.nativeHandle(), true, 0, null, null, null);
                    hadActiveFingerContacts = false;
                    hadLegacyDirectFingerContacts = false;
                }
                return true;
            }
        }
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
            case MotionEvent.ACTION_MOVE:
                hadActiveFingerContacts = event.getPointerCount() > 0;
                hadLegacyDirectFingerContacts = hadActiveFingerContacts;
                sendPointerFrame(event);
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                hadActiveFingerContacts = (event.getPointerCount() - 1) > 0;
                hadLegacyDirectFingerContacts = hadActiveFingerContacts;
                sendPointerFrameExcluding(event, event.getActionIndex());
                break;
            case MotionEvent.ACTION_CANCEL:
                hadActiveFingerContacts = false;
                hadLegacyDirectFingerContacts = false;
                displayMultiFingerBlocked = false;
                NativeBridge.touchFrame(host.nativeHandle(), true, 0, null, null, null);
                break;
            default:
                break;
        }
        return true;
    }

    private void sendPointerFrame(MotionEvent event) {
        final int count = event.getPointerCount();
        if (ThemeTokens.shouldBlockMultiFingerGesture(
                count, host.threeFingerEnabled(), host.fourFingerEnabled())) {
            if (!displayMultiFingerBlocked) {
                displayMultiFingerBlocked = true;
                hadActiveFingerContacts = false;
                hadLegacyDirectFingerContacts = false;
                NativeBridge.touchFrame(host.nativeHandle(), true, 0, null, null, null);
            }
            return;
        }
        if (displayMultiFingerBlocked) {
            return;
        }
        ensureCapacity(count);
        for (int index = 0; index < count; ++index) {
            pointerIds[index] = event.getPointerId(index);
            pointerXs[index] = event.getX(index);
            pointerYs[index] = event.getY(index);
        }
        NativeBridge.touchFrame(host.nativeHandle(), false, count, pointerIds, pointerXs, pointerYs);
    }

    private void sendPointerFrameExcluding(MotionEvent event, int skipIndex) {
        final int count = event.getPointerCount();
        ensureCapacity(count);
        int written = 0;
        for (int index = 0; index < count; ++index) {
            if (index == skipIndex) continue;
            pointerIds[written] = event.getPointerId(index);
            pointerXs[written] = event.getX(index);
            pointerYs[written] = event.getY(index);
            ++written;
        }
        if (displayMultiFingerBlocked) {
            if (written == 0) {
                displayMultiFingerBlocked = false;
                hadActiveFingerContacts = false;
                hadLegacyDirectFingerContacts = false;
            }
            return;
        }
        NativeBridge.touchFrame(host.nativeHandle(), false, written, pointerIds, pointerXs, pointerYs);
    }

    private void ensureCapacity(int count) {
        if (pointerIds.length >= count) return;
        pointerIds = new int[count];
        pointerXs = new float[count];
        pointerYs = new float[count];
    }
}
