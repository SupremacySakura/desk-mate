package dev.deskmate.client;

/**
 * Pure Java math, active-rect mapping, flag builder, and 450 ms palm-rejection
 * state machine for stylus routing (kept free of android.* imports so JDK unit
 * tests can verify it directly).
 */
final class PenRoutingLogic {
    static final int PEN_PHASE_HOVER_ENTER = 1;
    static final int PEN_PHASE_HOVER_MOVE = 2;
    static final int PEN_PHASE_HOVER_EXIT = 3;
    static final int PEN_PHASE_DOWN = 4;
    static final int PEN_PHASE_MOVE = 5;
    static final int PEN_PHASE_UP = 6;
    static final int PEN_PHASE_CANCEL = 7;

    static final int TOOL_TYPE_UNKNOWN = 0;
    static final int TOOL_TYPE_FINGER = 1;
    static final int TOOL_TYPE_STYLUS = 2;
    static final int TOOL_TYPE_MOUSE = 3;
    static final int TOOL_TYPE_ERASER = 4;

    static final int PEN_FLAG_IN_RANGE = 0x0001;
    static final int PEN_FLAG_TIP_DOWN = 0x0002;
    static final int PEN_FLAG_BARREL_PRIMARY = 0x0004;
    static final int PEN_FLAG_BARREL_SECONDARY = 0x0008;
    static final int PEN_FLAG_ERASER = 0x0010;
    static final int PEN_FLAG_DRAWING_TABLET_SURFACE = 0x0020;

    static final long PALM_REJECTION_WINDOW_MS = 450L;
    static final float UP_JUMP_THRESHOLD_NORM = 0.08f;
    static final float UP_ORIGIN_SNAP_THRESHOLD_NORM = 0.02f;
    static final float ORIGIN_EPS_NORM = 1e-4f;

    static final class ResolvedNorm {
        final float nx;
        final float ny;
        final boolean reusedLast;

        ResolvedNorm(float nx, float ny, boolean reusedLast) {
            this.nx = nx;
            this.ny = ny;
            this.reusedLast = reusedLast;
        }
    }

    interface PenPacketSink {
        void send(int phase, int flags, float nx, float ny,
                  float pressure, float tiltX, float tiltY, float twist);
    }

    static final class SurfaceRect {
        final float left;
        final float top;
        final float width;
        final float height;

        SurfaceRect(float left, float top, float width, float height) {
            this.left = left;
            this.top = top;
            this.width = width;
            this.height = height;
        }
    }

    static final class TiltXY {
        final float tiltX;
        final float tiltY;

        TiltXY(float tiltX, float tiltY) {
            this.tiltX = tiltX;
            this.tiltY = tiltY;
        }
    }

    static final class VisualFeedback {
        final boolean active;
        final boolean inContact;
        final float x;
        final float y;
        final float pressure;
        final boolean eraser;

        VisualFeedback(boolean active, boolean inContact, float x, float y,
                       float pressure, boolean eraser) {
            this.active = active;
            this.inContact = inContact;
            this.x = x;
            this.y = y;
            this.pressure = pressure;
            this.eraser = eraser;
        }
    }

    private boolean penInRange;
    private boolean penDown;
    private long lastPenInactiveAtMs = -1L;
    private long lastPenActivityAtMs = -1L;
    private float lastNormX = 0.5f;
    private float lastNormY = 0.5f;
    private boolean hasValidLastNorm = false;
    private boolean softwareEraser;
    private boolean softwareBarrelSecondary;
    private final PressureCurve pressureCurve = new PressureCurve();

    static boolean isStylusToolType(int toolType) {
        return toolType == TOOL_TYPE_STYLUS || toolType == TOOL_TYPE_ERASER;
    }

    /**
     * Selects the active stylus pointer index from a MotionEvent-style pointer list,
     * prioritizing actionIndex on pointer down/up transitions so co-existing palm
     * contacts never hijack pointer 0.
     */
    static int selectStylusPointerIndex(
            boolean prioritizeActionIndex, int actionIndex, int[] toolTypes) {
        if (toolTypes == null || toolTypes.length == 0) {
            return -1;
        }
        if (prioritizeActionIndex
                && actionIndex >= 0
                && actionIndex < toolTypes.length
                && isStylusToolType(toolTypes[actionIndex])) {
            return actionIndex;
        }
        for (int i = 0; i < toolTypes.length; ++i) {
            if (isStylusToolType(toolTypes[i])) {
                return i;
            }
        }
        return -1;
    }

    static float clamp01(float value) {
        if (!Float.isFinite(value)) {
            return 0f;
        }
        return Math.min(1f, Math.max(0f, value));
    }

    static float clampRange(float value, float minVal, float maxVal) {
        if (!Float.isFinite(value)) {
            return 0f;
        }
        return Math.min(maxVal, Math.max(minVal, value));
    }

    static float normalizeTwist(float rawDegrees) {
        if (!Float.isFinite(rawDegrees)) {
            return 0f;
        }
        final float mod = ((rawDegrees % 360f) + 360f) % 360f;
        return Float.isFinite(mod) ? mod : 0f;
    }

    /**
     * Converts Android MotionEvent AXIS_TILT (radians) + AXIS_ORIENTATION (radians)
     * into signed X/Y tilt angles in degrees clamped to [-90, 90]:
     *   tiltX = deg(atan2(sin(tilt) * sin(orientation), cos(tilt)))
     *   tiltY = deg(atan2(-sin(tilt) * cos(orientation), cos(tilt)))
     */
    static TiltXY androidTiltToTiltXY(float tiltRad, float orientationRad) {
        if (!Float.isFinite(tiltRad) || !Float.isFinite(orientationRad)) {
            return new TiltXY(0f, 0f);
        }
        final double clampedTilt = Math.min(Math.PI / 2.0, Math.max(0.0, (double) tiltRad));
        final double sinT = Math.sin(clampedTilt);
        final double cosT = Math.cos(clampedTilt);
        final double rawSinO = Math.sin(orientationRad);
        final double rawCosO = Math.cos(orientationRad);
        final double sinO = Math.abs(rawSinO) < 1e-6 ? 0.0 : rawSinO;
        final double cosO = Math.abs(rawCosO) < 1e-6 ? 0.0 : rawCosO;
        final float tiltX = clampRange(
            (float) Math.toDegrees(Math.atan2(sinT * sinO, cosT)),
            -90f, 90f);
        final float tiltY = clampRange(
            (float) Math.toDegrees(Math.atan2(-sinT * cosO, cosT)),
            -90f, 90f);
        return new TiltXY(tiltX, tiltY);
    }

    static boolean isValidSurfaceRect(SurfaceRect rect) {
        return rect != null
            && Float.isFinite(rect.left)
            && Float.isFinite(rect.top)
            && Float.isFinite(rect.width) && rect.width > 0f
            && Float.isFinite(rect.height) && rect.height > 0f;
    }

    static int buildSurfaceOnlyFlags(boolean isDrawingTabletSurface) {
        return isDrawingTabletSurface ? PEN_FLAG_DRAWING_TABLET_SURFACE : 0;
    }

    static SurfaceRect computeTabletActiveRect(
            float canvasWidth,
            float canvasHeight,
            int targetWidthPx,
            int targetHeightPx,
            boolean forceProportions,
            float inset) {
        final float safeInset = Float.isFinite(inset) ? Math.max(0f, inset) : 0f;
        final float usableW = Math.max(1f, (Float.isFinite(canvasWidth) ? canvasWidth : 1f) - safeInset * 2f);
        final float usableH = Math.max(1f, (Float.isFinite(canvasHeight) ? canvasHeight : 1f) - safeInset * 2f);
        if (!forceProportions || targetWidthPx <= 0 || targetHeightPx <= 0) {
            return new SurfaceRect(safeInset, safeInset, usableW, usableH);
        }
        final float targetAspect = (float) targetWidthPx / (float) targetHeightPx;
        final float canvasAspect = usableW / usableH;
        final float activeW;
        final float activeH;
        if (canvasAspect > targetAspect) {
            activeH = usableH;
            activeW = Math.max(1f, activeH * targetAspect);
        } else {
            activeW = usableW;
            activeH = Math.max(1f, activeW / targetAspect);
        }
        return new SurfaceRect(
            safeInset + (usableW - activeW) * 0.5f,
            safeInset + (usableH - activeH) * 0.5f,
            activeW,
            activeH);
    }

    static float normalizeCoord(float value, float origin, float extent) {
        if (!Float.isFinite(value) || !Float.isFinite(origin) || !Float.isFinite(extent) || extent <= 0f) {
            return 0f;
        }
        return clamp01((value - origin) / extent);
    }

    void setSoftwareEraser(boolean enabled) {
        this.softwareEraser = enabled;
    }

    boolean isSoftwareEraserEnabled() {
        return softwareEraser;
    }

    void setSoftwareBarrelSecondary(boolean enabled) {
        this.softwareBarrelSecondary = enabled;
    }

    boolean isSoftwareBarrelSecondaryEnabled() {
        return softwareBarrelSecondary;
    }

    void setPressureCurveConfig(PressureCurve.Config config) {
        pressureCurve.setConfig(config);
    }

    void setPressureCurveConfigJson(String rawJson) {
        pressureCurve.setConfigJson(rawJson);
    }

    PressureCurve.Config getPressureCurveConfig() {
        return pressureCurve.getConfig();
    }

    float evaluatePressure(float rawPressure) {
        return pressureCurve.evaluate(rawPressure);
    }

    float mapTouchPressure(int phase, float rawPressure) {
        if (phase == PEN_PHASE_DOWN || phase == PEN_PHASE_MOVE) {
            return pressureCurve.evaluate(rawPressure);
        }
        return 0f;
    }

    boolean isPenInRange() {
        return penInRange;
    }

    boolean isPenDown() {
        return penDown;
    }

    long getLastPenInactiveAtMs() {
        return lastPenInactiveAtMs;
    }

    long getLastPenActivityAtMs() {
        return lastPenActivityAtMs;
    }

    float getLastNormX() {
        return lastNormX;
    }

    float getLastNormY() {
        return lastNormY;
    }

    void updateLastNorm(float nx, float ny) {
        this.lastNormX = clamp01(nx);
        this.lastNormY = clamp01(ny);
        this.hasValidLastNorm = true;
    }

    float getLastNormXOrNegative() {
        return hasValidLastNorm ? lastNormX : -1f;
    }

    float getLastNormYOrNegative() {
        return hasValidLastNorm ? lastNormY : -1f;
    }

    static ResolvedNorm resolvePenPhaseNorm(
            int phase,
            float rawNx,
            float rawNy,
            float lastNormX,
            float lastNormY,
            boolean penDown,
            boolean hasValidLastNorm) {
        final float safeLastX = clamp01(lastNormX);
        final float safeLastY = clamp01(lastNormY);
        if (phase == PEN_PHASE_HOVER_EXIT || phase == PEN_PHASE_CANCEL) {
            return new ResolvedNorm(safeLastX, safeLastY, true);
        }
        final float clampedX = clamp01(rawNx);
        final float clampedY = clamp01(rawNy);
        if (phase == PEN_PHASE_UP && penDown && hasValidLastNorm) {
            final float dist = (float) Math.hypot(clampedX - safeLastX, clampedY - safeLastY);
            final boolean isOriginSnap = clampedX <= ORIGIN_EPS_NORM
                && clampedY <= ORIGIN_EPS_NORM
                && dist > UP_ORIGIN_SNAP_THRESHOLD_NORM;
            if (dist > UP_JUMP_THRESHOLD_NORM || isOriginSnap) {
                return new ResolvedNorm(safeLastX, safeLastY, true);
            }
        }
        return new ResolvedNorm(clampedX, clampedY, false);
    }

    ResolvedNorm resolveAndTrackNorm(int phase, float rawNx, float rawNy) {
        final ResolvedNorm resolved = resolvePenPhaseNorm(
            phase, rawNx, rawNy, lastNormX, lastNormY, penDown, hasValidLastNorm);
        if (!resolved.reusedLast) {
            lastNormX = resolved.nx;
            lastNormY = resolved.ny;
            hasValidLastNorm = true;
        }
        return resolved;
    }

    int buildFlags(
            boolean isDrawingTabletSurface,
            boolean inRange,
            boolean tipDown,
            boolean hardwareBarrelPrimary,
            boolean hardwareBarrelSecondary,
            boolean hardwareEraser) {
        int flags = 0;
        if (inRange) {
            flags |= PEN_FLAG_IN_RANGE;
        }
        if (tipDown) {
            flags |= PEN_FLAG_TIP_DOWN;
        }
        if (isDrawingTabletSurface) {
            flags |= PEN_FLAG_DRAWING_TABLET_SURFACE;
        }
        if (hardwareBarrelPrimary) {
            flags |= PEN_FLAG_BARREL_PRIMARY;
        }
        if (hardwareBarrelSecondary || softwareBarrelSecondary) {
            flags |= PEN_FLAG_BARREL_SECONDARY;
        }
        if (hardwareEraser || softwareEraser) {
            flags |= PEN_FLAG_ERASER;
        }
        return flags;
    }

    void onPenPhaseTransition(int phase, long nowMs) {
        switch (phase) {
            case PEN_PHASE_HOVER_ENTER:
            case PEN_PHASE_HOVER_MOVE:
                penInRange = true;
                penDown = false;
                // Continuously refresh post-hover protection while stylus remains in range.
                lastPenInactiveAtMs = nowMs;
                lastPenActivityAtMs = nowMs;
                break;
            case PEN_PHASE_DOWN:
            case PEN_PHASE_MOVE:
                penInRange = true;
                penDown = true;
                lastPenActivityAtMs = nowMs;
                break;
            case PEN_PHASE_UP:
                // Release penInRange on UP so fast stylus lift that skips HOVER_EXIT
                // cannot lock finger touch forever; if stylus remains hovering,
                // Android immediately emits HOVER_ENTER/HOVER_MOVE to restore it,
                // while lastPenInactiveAtMs holds palm rejection for 450 ms.
                penDown = false;
                penInRange = false;
                lastPenInactiveAtMs = nowMs;
                lastPenActivityAtMs = nowMs;
                break;
            case PEN_PHASE_HOVER_EXIT:
                penDown = false;
                penInRange = false;
                lastPenInactiveAtMs = nowMs;
                lastPenActivityAtMs = nowMs;
                break;
            case PEN_PHASE_CANCEL:
                penDown = false;
                penInRange = false;
                lastPenInactiveAtMs = nowMs;
                break;
            default:
                break;
        }
    }

    boolean shouldSuppressFingerTouch(long nowMs) {
        if (penInRange || penDown) {
            return true;
        }
        if (lastPenInactiveAtMs >= 0L) {
            final long elapsed = nowMs - lastPenInactiveAtMs;
            return elapsed >= 0L && elapsed < PALM_REJECTION_WINDOW_MS;
        }
        return false;
    }

    boolean shouldSuppressSingleFingerTouch(long nowMs) {
        return shouldSuppressFingerTouch(nowMs);
    }

    boolean shouldSuppressMultiFingerTouch() {
        return penDown;
    }

    boolean recoverStalePenDownForHover(
            boolean isDrawingTabletSurface,
            boolean hardwareBarrelPrimary,
            boolean hardwareBarrelSecondary,
            boolean hardwareEraser,
            float nx,
            float ny,
            float tiltX,
            float tiltY,
            long nowMs,
            PenPacketSink sink) {
        if (!penDown) {
            return false;
        }
        final int upFlags = buildFlags(
            isDrawingTabletSurface, true, false,
            hardwareBarrelPrimary, hardwareBarrelSecondary, hardwareEraser);
        onPenPhaseTransition(PEN_PHASE_UP, nowMs);
        if (sink != null) {
            sink.send(PEN_PHASE_UP, upFlags, nx, ny, 0f, tiltX, tiltY, 0f);
        }
        return true;
    }

    boolean cancelIfActive(boolean isDrawingTabletSurface, long nowMs, PenPacketSink sink) {
        softwareBarrelSecondary = false;
        final boolean wasDown = penDown;
        final boolean wasInRange = penInRange;
        if (!wasDown && !wasInRange) {
            return false;
        }
        final float nx = lastNormX;
        final float ny = lastNormY;
        final int surfaceOnlyFlags = buildSurfaceOnlyFlags(isDrawingTabletSurface);
        if (sink != null) {
            if (wasDown) {
                sink.send(
                    PEN_PHASE_UP,
                    surfaceOnlyFlags | PEN_FLAG_IN_RANGE,
                    nx, ny, 0f, 0f, 0f, 0f);
            }
            sink.send(PEN_PHASE_CANCEL, surfaceOnlyFlags, nx, ny, 0f, 0f, 0f, 0f);
        }
        onPenPhaseTransition(PEN_PHASE_CANCEL, nowMs);
        return true;
    }

    void resetState() {
        penInRange = false;
        penDown = false;
        lastPenInactiveAtMs = -1L;
        lastPenActivityAtMs = -1L;
        hasValidLastNorm = false;
    }
}
