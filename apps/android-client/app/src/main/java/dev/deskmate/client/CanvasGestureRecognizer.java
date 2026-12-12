package dev.deskmate.client;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * Pure Java 17 canvas gesture & palm-rejection state machine for both pure
 * Drawing Tablet mode and Extended/Mirror Display mode (1:1 aligned with
 * HarmonyOS CanvasGestureRecognizer.ets, zero android.* dependencies for host
 * JDK unit tests).
 */
final class CanvasGestureRecognizer {
    static final String STORAGE_KEY_ENABLED = "deskMateCanvasGesturesEnabled";
    static final String STORAGE_KEY_ACTIVATION = "deskMateCanvasGestureActivation";
    static final String STORAGE_KEY_PEN_ONLY = "deskMatePenOnlyMode";

    static final String ACTIVATION_STYLUS_WINDOW = "stylus_window";
    static final String ACTIVATION_ALWAYS = "always";

    static final long STYLUS_ACTIVE_WINDOW_MS = 10_000L;
    static final long PALM_REJECTION_WINDOW_MS = PenRoutingLogic.PALM_REJECTION_WINDOW_MS;
    static final long TWO_FINGER_JOIN_WINDOW_MS = 140L;
    static final long TWO_FINGER_TAP_MAX_MS = 280L;
    static final long THREE_FINGER_TAP_MAX_MS = 320L;
    static final float TAP_MOVE_THRESHOLD_DP = 14f;
    static final float PAN_MOVE_THRESHOLD_DP = 14f;
    static final float PINCH_SPAN_THRESHOLD_DP = 14f;
    static final long SINGLE_FINGER_PROMOTE_MS = 70L;
    static final float PALM_MAJOR_THRESHOLD_DP = 36f;
    static final float PALM_SIZE_THRESHOLD = 0.35f;
    static final float PALM_CONTEXT_MAJOR_THRESHOLD_DP = 26f;
    static final float PALM_CONTEXT_SIZE_THRESHOLD = 0.22f;
    static final float PALM_EDGE_MAJOR_THRESHOLD_DP = 24f;
    static final float PALM_EDGE_SIZE_THRESHOLD = 0.18f;
    static final float PALM_EDGE_MARGIN_DP = 56f;
    static final long PALM_DWELL_MS = 120L;
    static final float PALM_DWELL_MOVE_MAX_DP = 6f;
    static final float PALM_FAR_PEN_DISTANCE_DP = 160f;

    static final int PHASE_DOWN = 1;
    static final int PHASE_MOVE = 2;
    static final int PHASE_UP = 3;
    static final int PHASE_CANCEL = 4;

    static final int TP_KIND_DOWN = 1;
    static final int TP_KIND_MOVE = 2;
    static final int TP_KIND_UP = 3;
    static final int TP_KIND_CANCEL = 4;

    static final String ACTION_UNDO = "undo";
    static final String ACTION_REDO = "redo";

    private static final int STATE_IDLE = 0;
    private static final int STATE_PENDING_CLASSIFY = 1;
    private static final int STATE_TRACKPAD_PAN_PINCH = 2;
    private static final int STATE_DISPLAY_PASS_THROUGH = 3;
    private static final int STATE_COOLDOWN_UNTIL_ZERO = 4;

    static final class ShortcutSpec {
        final String action;
        final int modMask;
        final int hidUsage;
        final String toastText;

        ShortcutSpec(String action, int modMask, int hidUsage, String toastText) {
            this.action = action;
            this.modMask = modMask;
            this.hidUsage = hidUsage;
            this.toastText = toastText;
        }
    }

    static final class PointerInput {
        final int id;
        final int phase;
        final float xDp;
        final float yDp;
        final float majorDp;
        final float normalizedSize;
        final boolean canceled;

        PointerInput(int id, int phase, float xDp, float yDp,
                     float majorDp, float normalizedSize, boolean canceled) {
            this.id = id;
            this.phase = phase;
            this.xDp = xDp;
            this.yDp = yDp;
            this.majorDp = majorDp;
            this.normalizedSize = normalizedSize;
            this.canceled = canceled;
        }
    }

    static final class TrackpadOutputEvent {
        final int kind;
        final int pointerId;
        final float normX;
        final float normY;
        final float aspect;
        boolean commit;
        final int activeCount;

        TrackpadOutputEvent(int kind, int pointerId, float normX, float normY,
                            float aspect, boolean commit, int activeCount) {
            this.kind = kind;
            this.pointerId = pointerId;
            this.normX = normX;
            this.normY = normY;
            this.aspect = aspect;
            this.commit = commit;
            this.activeCount = activeCount;
        }
    }

    static final class DisplayOutputPoint {
        final int id;
        final float normX;
        final float normY;
        final float xDp;
        final float yDp;

        DisplayOutputPoint(int id, float normX, float normY, float xDp, float yDp) {
            this.id = id;
            this.normX = normX;
            this.normY = normY;
            this.xDp = xDp;
            this.yDp = yDp;
        }
    }

    interface Listener {
        void onTriggerShortcut(ShortcutSpec spec);
        void onTrackpadFrame(List<TrackpadOutputEvent> events);
        void onTrackpadCancel();
        void onDisplayTouchFrame(boolean cancel, List<DisplayOutputPoint> points);
    }

    private static final class TrackedFinger {
        final int id;
        final float startX;
        final float startY;
        final long downTimeMs;
        float curX;
        float curY;
        boolean movedExceedsTap;

        TrackedFinger(int id, float startX, float startY, long downTimeMs) {
            this.id = id;
            this.startX = startX;
            this.startY = startY;
            this.downTimeMs = downTimeMs;
            this.curX = startX;
            this.curY = startY;
        }
    }

    private boolean enabled = true;
    private String activationMode = ACTIVATION_STYLUS_WINDOW;
    private boolean isMacHost = true;
    private boolean penOnlyMode = false;
    private long lastStylusActivityMs = -1L;
    private long lastPenHoverOrDownMs = -1L;
    private float lastPenNormX = -1f;
    private float lastPenNormY = -1f;

    private int state = STATE_IDLE;
    private final Map<Integer, TrackedFinger> fingers = new LinkedHashMap<>();
    private final Set<Integer> ignoredPalmIds = new HashSet<>();
    private long gestureStartTimeMs;
    private int maxFingerCount;
    private boolean tapEligible;
    private boolean wasSuppressedSingleOnDown;
    private float lastSurfaceW = 1f;
    private float lastSurfaceH = 1f;
    private DisplayOutputPoint lastDownDisplayPoint;

    static float clamp01(float val) {
        if (!Float.isFinite(val)) {
            return 0f;
        }
        return Math.min(1f, Math.max(0f, val));
    }

    static String normalizeActivationMode(String raw) {
        return ACTIVATION_ALWAYS.equals(raw) ? ACTIVATION_ALWAYS : ACTIVATION_STYLUS_WINDOW;
    }

    static String activationLabel(String mode) {
        return ACTIVATION_ALWAYS.equals(mode) ? "始终启用" : "用笔后 10 秒内自动激活";
    }

    static ShortcutSpec resolveShortcutSpec(String action, boolean isMacHost) {
        if (ACTION_REDO.equals(action)) {
            if (isMacHost) {
                return new ShortcutSpec(
                    ACTION_REDO,
                    TabletExpressKeys.HID_MOD_META | TabletExpressKeys.HID_MOD_SHIFT,
                    TabletExpressKeys.HID_KEY_Z,
                    "重做 \u21E7\u2318Z");
            }
            return new ShortcutSpec(
                ACTION_REDO,
                TabletExpressKeys.HID_MOD_CTRL,
                TabletExpressKeys.HID_KEY_Y,
                "重做 Ctrl+Y");
        }
        return new ShortcutSpec(
            ACTION_UNDO,
            isMacHost ? TabletExpressKeys.HID_MOD_META : TabletExpressKeys.HID_MOD_CTRL,
            TabletExpressKeys.HID_KEY_Z,
            isMacHost ? "撤销 \u2318Z" : "撤销 Ctrl+Z");
    }

    static boolean isPalmTouchSample(PointerInput p) {
        if (p == null) {
            return false;
        }
        if (p.canceled) {
            return true;
        }
        if (Float.isFinite(p.majorDp) && p.majorDp >= PALM_MAJOR_THRESHOLD_DP) {
            return true;
        }
        return Float.isFinite(p.normalizedSize)
            && p.normalizedSize >= PALM_SIZE_THRESHOLD
            && p.normalizedSize <= 1.0f;
    }

    void setConfig(boolean enabled, String activationMode, boolean isMacHost) {
        this.enabled = enabled;
        this.activationMode = normalizeActivationMode(activationMode);
        this.isMacHost = isMacHost;
    }

    void setConfig(boolean enabled, String activationMode, boolean isMacHost, boolean penOnlyMode) {
        setConfig(enabled, activationMode, isMacHost);
        this.penOnlyMode = penOnlyMode;
    }

    void setPenOnlyMode(boolean penOnlyMode) {
        this.penOnlyMode = penOnlyMode;
    }

    boolean isPenOnlyMode() {
        return penOnlyMode;
    }

    boolean isEnabled() {
        return enabled;
    }

    String getActivationMode() {
        return activationMode;
    }

    void recordStylusActivity(long nowMs) {
        this.lastStylusActivityMs = nowMs;
    }

    void recordStylusActivity(long nowMs, float normX, float normY) {
        this.lastStylusActivityMs = nowMs;
        if (normX >= 0f && normX <= 1f && normY >= 0f && normY <= 1f) {
            this.lastPenNormX = normX;
            this.lastPenNormY = normY;
        }
    }

    void clearStylusActivity() {
        this.lastStylusActivityMs = -1L;
        this.lastPenHoverOrDownMs = -1L;
        this.lastPenNormX = -1f;
        this.lastPenNormY = -1f;
    }

    long getLastStylusActivityMs() {
        return lastStylusActivityMs;
    }

    boolean isIdle() {
        return state == STATE_IDLE && fingers.isEmpty();
    }

    boolean isActiveTrackpadPanPinch() {
        return state == STATE_TRACKPAD_PAN_PINCH;
    }

    boolean isIgnoredPalmId(int pointerId) {
        return ignoredPalmIds.contains(pointerId);
    }

    boolean isDisplayShortcutGateOpen(long nowMs) {
        if (penOnlyMode) {
            return true;
        }
        if (!enabled) {
            return false;
        }
        if (ACTIVATION_ALWAYS.equals(activationMode)) {
            return true;
        }
        if (lastStylusActivityMs < 0L) {
            return false;
        }
        final long elapsed = nowMs - lastStylusActivityMs;
        return elapsed >= 0L && elapsed <= STYLUS_ACTIVE_WINDOW_MS;
    }

    void notifyPenTipDown(Listener listener) {
        if (listener != null) {
            if (state == STATE_TRACKPAD_PAN_PINCH) {
                listener.onTrackpadCancel();
            } else if (state == STATE_DISPLAY_PASS_THROUGH) {
                listener.onDisplayTouchFrame(true, new ArrayList<>());
            }
        }
        fingers.clear();
        state = STATE_IDLE;
        gestureStartTimeMs = 0L;
        maxFingerCount = 0;
        tapEligible = false;
        wasSuppressedSingleOnDown = false;
        lastDownDisplayPoint = null;
    }

    private void resetKeepingPalms() {
        fingers.clear();
        state = STATE_IDLE;
        gestureStartTimeMs = 0L;
        maxFingerCount = 0;
        tapEligible = false;
        wasSuppressedSingleOnDown = false;
        lastDownDisplayPoint = null;
    }

    void reset(boolean emitCancel, Listener listener) {
        if (emitCancel && listener != null) {
            if (state == STATE_TRACKPAD_PAN_PINCH) {
                listener.onTrackpadCancel();
            } else if (state == STATE_DISPLAY_PASS_THROUGH) {
                listener.onDisplayTouchFrame(true, new ArrayList<>());
            }
        }
        fingers.clear();
        ignoredPalmIds.clear();
        lastPenHoverOrDownMs = -1L;
        state = STATE_IDLE;
        gestureStartTimeMs = 0L;
        maxFingerCount = 0;
        tapEligible = false;
        wasSuppressedSingleOnDown = false;
        lastDownDisplayPoint = null;
    }

    private boolean shouldSuppressSingleFinger(
            long nowMs, boolean penInRange, boolean penTipDown, long penLastInactiveAtMs) {
        if (penInRange || penTipDown) {
            return true;
        }
        if (penLastInactiveAtMs >= 0L) {
            final long elapsed = nowMs - penLastInactiveAtMs;
            if (elapsed >= 0L && elapsed < PALM_REJECTION_WINDOW_MS) {
                return true;
            }
        }
        if (lastPenHoverOrDownMs >= 0L) {
            final long hoverElapsed = nowMs - lastPenHoverOrDownMs;
            if (hoverElapsed >= 0L && hoverElapsed < PALM_REJECTION_WINDOW_MS) {
                return true;
            }
        }
        return false;
    }

    private boolean isNearSurfaceEdge(float xDp, float yDp) {
        final float margin = Math.min(PALM_EDGE_MARGIN_DP, 0.15f * Math.min(lastSurfaceW, lastSurfaceH));
        return xDp <= margin || xDp >= (lastSurfaceW - margin)
            || yDp <= margin || yDp >= (lastSurfaceH - margin);
    }

    private boolean isFarFromPenTip(float xDp, float yDp) {
        if (lastPenNormX < 0f || lastPenNormY < 0f) {
            return false;
        }
        final float penX = lastPenNormX * lastSurfaceW;
        final float penY = lastPenNormY * lastSurfaceH;
        return Math.hypot(xDp - penX, yDp - penY) >= PALM_FAR_PEN_DISTANCE_DP;
    }

    private boolean isContextualPalmSample(
            PointerInput p, boolean inProtectionWindow, boolean penRecentlyUsed) {
        if (isPalmTouchSample(p)) {
            return true;
        }
        final boolean nearEdge = isNearSurfaceEdge(p.xDp, p.yDp);
        if (nearEdge) {
            if (Float.isFinite(p.majorDp) && p.majorDp >= PALM_EDGE_MAJOR_THRESHOLD_DP) {
                return true;
            }
            if (Float.isFinite(p.normalizedSize)
                    && p.normalizedSize >= PALM_EDGE_SIZE_THRESHOLD
                    && p.normalizedSize <= 1.0f) {
                return true;
            }
        }
        if (inProtectionWindow) {
            if (Float.isFinite(p.majorDp) && p.majorDp >= PALM_CONTEXT_MAJOR_THRESHOLD_DP) {
                return true;
            }
            if (Float.isFinite(p.normalizedSize)
                    && p.normalizedSize >= PALM_CONTEXT_SIZE_THRESHOLD
                    && p.normalizedSize <= 1.0f) {
                return true;
            }
        }
        if (penRecentlyUsed && nearEdge && isFarFromPenTip(p.xDp, p.yDp)) {
            return p.majorDp >= 20f || (p.normalizedSize >= 0.14f && p.normalizedSize <= 1.0f);
        }
        return false;
    }

    private void abortActiveOutputToCooldown(Listener listener) {
        if (listener != null) {
            if (state == STATE_TRACKPAD_PAN_PINCH) {
                listener.onTrackpadCancel();
            } else if (state == STATE_DISPLAY_PASS_THROUGH) {
                listener.onDisplayTouchFrame(true, new ArrayList<>());
            }
        }
        tapEligible = false;
        state = fingers.isEmpty() ? STATE_IDLE : STATE_COOLDOWN_UNTIL_ZERO;
    }

    void processTouchFrame(
            long nowMs,
            float surfaceWidthDp,
            float surfaceHeightDp,
            List<PointerInput> inputs,
            boolean isDrawingTabletSurface,
            boolean penInRange,
            boolean penTipDown,
            long penLastInactiveAtMs,
            boolean globalCancel,
            Listener listener) {
        if (!Float.isFinite(surfaceWidthDp) || !Float.isFinite(surfaceHeightDp)
                || surfaceWidthDp <= 0f || surfaceHeightDp <= 0f || listener == null) {
            return;
        }
        lastSurfaceW = surfaceWidthDp;
        lastSurfaceH = surfaceHeightDp;

        if (isDrawingTabletSurface && !enabled) {
            if (state != STATE_IDLE || !fingers.isEmpty()) {
                reset(true, listener);
            }
            return;
        }

        if (penInRange || penTipDown) {
            lastPenHoverOrDownMs = nowMs;
        }

        if (penTipDown) {
            // Preserve resting ignoredPalmIds across pen-down/lift transitions; only remove
            // pointers that explicitly lifted or cancelled in this snapshot.
            if (inputs != null) {
                for (int i = 0; i < inputs.size(); i++) {
                    final PointerInput p = inputs.get(i);
                    if (p.phase == PHASE_UP || p.phase == PHASE_CANCEL) {
                        ignoredPalmIds.remove(p.id);
                    }
                }
            }
            notifyPenTipDown(listener);
            return;
        }

        if (globalCancel) {
            reset(true, listener);
            return;
        }

        if (inputs != null && !inputs.isEmpty()) {
            final Set<Integer> presentIds = new HashSet<>();
            for (int i = 0; i < inputs.size(); i++) {
                presentIds.add(inputs.get(i).id);
            }
            ignoredPalmIds.retainAll(presentIds);
        }

        final boolean inProtectionWindow = shouldSuppressSingleFinger(
            nowMs, penInRange, penTipDown, penLastInactiveAtMs);
        final boolean penRecentlyUsed = inProtectionWindow
            || (lastStylusActivityMs >= 0L
                && (nowMs - lastStylusActivityMs) >= 0L
                && (nowMs - lastStylusActivityMs) <= STYLUS_ACTIVE_WINDOW_MS);

        final List<TrackedFinger> liftedForOutput = new ArrayList<>();
        final List<Boolean> liftedWasCancel = new ArrayList<>();
        final Set<Integer> newDownIds = new HashSet<>();
        boolean palmBloomedOnActiveFinger = false;

        if (inputs != null) {
            for (int i = 0; i < inputs.size(); i++) {
                final PointerInput p = inputs.get(i);
                final boolean isUpOrCancel = (p.phase == PHASE_UP || p.phase == PHASE_CANCEL);
                if (ignoredPalmIds.contains(p.id)) {
                    if (isUpOrCancel) {
                        ignoredPalmIds.remove(p.id);
                        continue;
                    }
                    if (p.phase == PHASE_DOWN) {
                        // Recycled pointer ID after missed UP during penTipDown: re-evaluate freshly.
                        ignoredPalmIds.remove(p.id);
                    } else {
                        continue;
                    }
                }

                if (p.phase == PHASE_DOWN) {
                    if (isContextualPalmSample(p, inProtectionWindow, penRecentlyUsed)) {
                        ignoredPalmIds.add(p.id);
                        continue;
                    }
                    if (fingers.isEmpty() && state == STATE_IDLE) {
                        gestureStartTimeMs = nowMs;
                        maxFingerCount = 0;
                        tapEligible = true;
                        wasSuppressedSingleOnDown = !isDrawingTabletSurface && inProtectionWindow;
                        state = STATE_PENDING_CLASSIFY;
                    } else if ((nowMs - gestureStartTimeMs) > TWO_FINGER_JOIN_WINDOW_MS) {
                        tapEligible = false;
                    }
                    fingers.put(p.id, new TrackedFinger(p.id, p.xDp, p.yDp, nowMs));
                    newDownIds.add(p.id);
                } else if (p.phase == PHASE_MOVE) {
                    if (isContextualPalmSample(p, inProtectionWindow, penRecentlyUsed)) {
                        ignoredPalmIds.add(p.id);
                        if (fingers.remove(p.id) != null) {
                            palmBloomedOnActiveFinger = true;
                        }
                        continue;
                    }
                    final TrackedFinger existing = fingers.get(p.id);
                    if (existing != null) {
                        existing.curX = p.xDp;
                        existing.curY = p.yDp;
                        final double disp = Math.hypot(
                            p.xDp - existing.startX, p.yDp - existing.startY);
                        final long dwellMs = nowMs - existing.downTimeMs;
                        if (fingers.size() == 1
                                && !existing.movedExceedsTap
                                && (penRecentlyUsed || isDrawingTabletSurface || penOnlyMode)
                                && dwellMs >= PALM_DWELL_MS
                                && disp <= PALM_DWELL_MOVE_MAX_DP
                                && (isNearSurfaceEdge(p.xDp, p.yDp)
                                    || p.majorDp >= 20f
                                    || isFarFromPenTip(p.xDp, p.yDp))) {
                            ignoredPalmIds.add(p.id);
                            fingers.remove(p.id);
                            palmBloomedOnActiveFinger = true;
                            continue;
                        }
                        if (disp >= TAP_MOVE_THRESHOLD_DP) {
                            existing.movedExceedsTap = true;
                            tapEligible = false;
                        }
                    }
                } else if (isUpOrCancel) {
                    final TrackedFinger existing = fingers.remove(p.id);
                    if (existing != null) {
                        existing.curX = p.xDp;
                        existing.curY = p.yDp;
                        final double disp = Math.hypot(
                            p.xDp - existing.startX, p.yDp - existing.startY);
                        if (disp >= TAP_MOVE_THRESHOLD_DP || p.phase == PHASE_CANCEL) {
                            existing.movedExceedsTap = true;
                            tapEligible = false;
                        }
                        liftedForOutput.add(existing);
                        liftedWasCancel.add(p.phase == PHASE_CANCEL || p.canceled);
                    }
                }
            }
        }

        if (palmBloomedOnActiveFinger) {
            abortActiveOutputToCooldown(listener);
            return;
        }

        maxFingerCount = Math.max(maxFingerCount, fingers.size());

        if (isDrawingTabletSurface) {
            evaluateDrawingTablet(nowMs, liftedForOutput, liftedWasCancel, newDownIds, listener);
        } else {
            evaluateDisplayScreen(
                nowMs, penInRange, penTipDown, penLastInactiveAtMs, listener);
        }
    }

    private void evaluateDrawingTablet(
            long nowMs,
            List<TrackedFinger> liftedForOutput,
            List<Boolean> liftedWasCancel,
            Set<Integer> newDownIds,
            Listener listener) {
        final int count = fingers.size();

        if (count == 0) {
            if (state == STATE_TRACKPAD_PAN_PINCH) {
                emitTrackpadBatch(liftedForOutput, liftedWasCancel, newDownIds, false, listener);
            } else if (state == STATE_PENDING_CLASSIFY && tapEligible) {
                final long durMs = nowMs - gestureStartTimeMs;
                if (maxFingerCount == 2 && durMs <= TWO_FINGER_TAP_MAX_MS) {
                    listener.onTriggerShortcut(resolveShortcutSpec(ACTION_UNDO, isMacHost));
                } else if (maxFingerCount == 3 && durMs <= THREE_FINGER_TAP_MAX_MS) {
                    listener.onTriggerShortcut(resolveShortcutSpec(ACTION_REDO, isMacHost));
                }
            }
            resetKeepingPalms();
            return;
        }

        if (state == STATE_COOLDOWN_UNTIL_ZERO) {
            return;
        }

        if (count >= 4) {
            abortActiveOutputToCooldown(listener);
            return;
        }

        if (state == STATE_TRACKPAD_PAN_PINCH) {
            if (count >= 3) {
                abortActiveOutputToCooldown(listener);
                return;
            }
            emitTrackpadBatch(liftedForOutput, liftedWasCancel, newDownIds, false, listener);
            return;
        }

        if (count == 1) {
            return;
        }

        if (count == 2 && maxFingerCount == 2) {
            final List<TrackedFinger> pair = new ArrayList<>(fingers.values());
            final TrackedFinger a = pair.get(0);
            final TrackedFinger b = pair.get(1);
            final float startMidX = 0.5f * (a.startX + b.startX);
            final float startMidY = 0.5f * (a.startY + b.startY);
            final float curMidX = 0.5f * (a.curX + b.curX);
            final float curMidY = 0.5f * (a.curY + b.curY);
            final double centroidMove = Math.hypot(curMidX - startMidX, curMidY - startMidY);
            final double startSpan = Math.hypot(a.startX - b.startX, a.startY - b.startY);
            final double curSpan = Math.hypot(a.curX - b.curX, a.curY - b.curY);
            final double spanDelta = Math.abs(curSpan - startSpan);
            final double maxDisp = Math.max(
                Math.hypot(a.curX - a.startX, a.curY - a.startY),
                Math.hypot(b.curX - b.startX, b.curY - b.startY));

            if (centroidMove >= PAN_MOVE_THRESHOLD_DP
                    || spanDelta >= PINCH_SPAN_THRESHOLD_DP
                    || maxDisp >= 18.0) {
                tapEligible = false;
                state = STATE_TRACKPAD_PAN_PINCH;
                emitTrackpadBatch(
                    new ArrayList<>(), new ArrayList<>(), new HashSet<>(), true, listener);
                emitTrackpadBatch(
                    new ArrayList<>(), new ArrayList<>(), new HashSet<>(), false, listener);
            }
            return;
        }

        if (count == 3) {
            for (TrackedFinger f : fingers.values()) {
                if (f.movedExceedsTap) {
                    tapEligible = false;
                    state = STATE_COOLDOWN_UNTIL_ZERO;
                    break;
                }
            }
        }
    }

    private void evaluateDisplayScreen(
            long nowMs,
            boolean penInRange,
            boolean penTipDown,
            long penLastInactiveAtMs,
            Listener listener) {
        final int count = fingers.size();

        if (count == 0) {
            if (state == STATE_DISPLAY_PASS_THROUGH) {
                listener.onDisplayTouchFrame(false, new ArrayList<>());
            } else if (state == STATE_PENDING_CLASSIFY) {
                final long durMs = nowMs - gestureStartTimeMs;
                if (maxFingerCount == 2 && tapEligible && durMs <= TWO_FINGER_TAP_MAX_MS) {
                    listener.onTriggerShortcut(resolveShortcutSpec(ACTION_UNDO, isMacHost));
                } else if (maxFingerCount == 3 && tapEligible && durMs <= THREE_FINGER_TAP_MAX_MS) {
                    listener.onTriggerShortcut(resolveShortcutSpec(ACTION_REDO, isMacHost));
                } else if (maxFingerCount == 1
                        && !penOnlyMode
                        && !wasSuppressedSingleOnDown
                        && !shouldSuppressSingleFinger(
                            nowMs, penInRange, penTipDown, penLastInactiveAtMs)
                        && lastDownDisplayPoint != null) {
                    final List<DisplayOutputPoint> downPts = new ArrayList<>(1);
                    downPts.add(lastDownDisplayPoint);
                    listener.onDisplayTouchFrame(false, downPts);
                    listener.onDisplayTouchFrame(false, new ArrayList<>());
                }
            }
            resetKeepingPalms();
            return;
        }

        if (state == STATE_COOLDOWN_UNTIL_ZERO) {
            return;
        }

        if (state == STATE_DISPLAY_PASS_THROUGH) {
            if (penOnlyMode && (count < 2 || count >= 3)) {
                listener.onDisplayTouchFrame(false, new ArrayList<>());
                tapEligible = false;
                state = STATE_COOLDOWN_UNTIL_ZERO;
                return;
            }
            emitDisplayCurrentFingers(listener);
            return;
        }

        if (count == 1 && maxFingerCount == 1) {
            if (penOnlyMode) {
                lastDownDisplayPoint = null;
                return;
            }
            final TrackedFinger f = fingers.values().iterator().next();
            lastDownDisplayPoint = new DisplayOutputPoint(
                f.id, clamp01(f.startX / lastSurfaceW), clamp01(f.startY / lastSurfaceH),
                f.startX, f.startY);
            if (shouldSuppressSingleFinger(nowMs, penInRange, penTipDown, penLastInactiveAtMs)) {
                return;
            }
            final double disp = Math.hypot(f.curX - f.startX, f.curY - f.startY);
            final long elapsed = nowMs - gestureStartTimeMs;
            if (disp >= PAN_MOVE_THRESHOLD_DP || elapsed >= SINGLE_FINGER_PROMOTE_MS) {
                state = STATE_DISPLAY_PASS_THROUGH;
                emitDisplayStartFingers(listener);
                emitDisplayCurrentFingers(listener);
            }
            return;
        }

        lastDownDisplayPoint = null;
        double maxDisp = 0.0;
        for (TrackedFinger f : fingers.values()) {
            maxDisp = Math.max(maxDisp, Math.hypot(f.curX - f.startX, f.curY - f.startY));
        }
        double spanDelta = 0.0;
        if (count == 2) {
            final List<TrackedFinger> pair = new ArrayList<>(fingers.values());
            final double s0 = Math.hypot(
                pair.get(0).startX - pair.get(1).startX,
                pair.get(0).startY - pair.get(1).startY);
            final double s1 = Math.hypot(
                pair.get(0).curX - pair.get(1).curX,
                pair.get(0).curY - pair.get(1).curY);
            spanDelta = Math.abs(s1 - s0);
        }
        final long elapsed = nowMs - gestureStartTimeMs;
        final long maxDur = count >= 3 ? THREE_FINGER_TAP_MAX_MS : TWO_FINGER_TAP_MAX_MS;
        if (maxDisp >= PAN_MOVE_THRESHOLD_DP
                || spanDelta >= PINCH_SPAN_THRESHOLD_DP
                || elapsed > maxDur
                || !tapEligible
                || count >= 4) {
            tapEligible = false;
            if (penOnlyMode && (count != 2 || maxFingerCount != 2)) {
                state = STATE_COOLDOWN_UNTIL_ZERO;
                return;
            }
            state = STATE_DISPLAY_PASS_THROUGH;
            emitDisplayStartFingers(listener);
            emitDisplayCurrentFingers(listener);
        }
    }

    private void emitDisplayStartFingers(Listener listener) {
        final List<DisplayOutputPoint> pts = new ArrayList<>(fingers.size());
        for (TrackedFinger f : fingers.values()) {
            pts.add(new DisplayOutputPoint(
                f.id, clamp01(f.startX / lastSurfaceW), clamp01(f.startY / lastSurfaceH),
                f.startX, f.startY));
        }
        listener.onDisplayTouchFrame(false, pts);
    }

    private void emitDisplayCurrentFingers(Listener listener) {
        final List<DisplayOutputPoint> pts = new ArrayList<>(fingers.size());
        for (TrackedFinger f : fingers.values()) {
            pts.add(new DisplayOutputPoint(
                f.id, clamp01(f.curX / lastSurfaceW), clamp01(f.curY / lastSurfaceH),
                f.curX, f.curY));
        }
        listener.onDisplayTouchFrame(false, pts);
    }

    private void emitTrackpadBatch(
            List<TrackedFinger> liftedForOutput,
            List<Boolean> liftedWasCancel,
            Set<Integer> newDownIds,
            boolean useStartDown,
            Listener listener) {
        final float aspect = lastSurfaceH > 0f ? (lastSurfaceW / lastSurfaceH) : 1.6f;
        final int activeCount = fingers.size();
        final List<TrackpadOutputEvent> out = new ArrayList<>(
            liftedForOutput.size() + activeCount);

        for (int i = 0; i < liftedForOutput.size(); i++) {
            final TrackedFinger f = liftedForOutput.get(i);
            final int kind = liftedWasCancel.get(i) ? TP_KIND_CANCEL : TP_KIND_UP;
            out.add(new TrackpadOutputEvent(
                kind, f.id,
                clamp01(f.curX / lastSurfaceW), clamp01(f.curY / lastSurfaceH),
                aspect, false, activeCount));
        }

        for (TrackedFinger f : fingers.values()) {
            final float px = useStartDown ? f.startX : f.curX;
            final float py = useStartDown ? f.startY : f.curY;
            final int kind = (useStartDown || newDownIds.contains(f.id))
                ? TP_KIND_DOWN : TP_KIND_MOVE;
            out.add(new TrackpadOutputEvent(
                kind, f.id,
                clamp01(px / lastSurfaceW), clamp01(py / lastSurfaceH),
                aspect, false, activeCount));
        }

        if (out.isEmpty()) {
            return;
        }
        out.get(out.size() - 1).commit = true;
        listener.onTrackpadFrame(out);
    }
}
