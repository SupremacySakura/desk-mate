package dev.deskmate.client;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Typeface;
import android.text.TextUtils;
import android.util.SparseArray;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

// ─────────────────────────────────────────────────────────────────────────
// Isolated Multitouch Trackpad Panel + Bottom Physical Left/Right Buttons
// ─────────────────────────────────────────────────────────────────────────
final class TrackpadPanelView extends LinearLayout {
    private static final long PALM_REJECTION_COOLDOWN_MS = 75L;
    private static final float PALM_PROMOTE_TRAVEL_DP = 8f;
    private static final float EDGE_DEADZONE_DP = 9f;
    private static final int TP_SINGLE_MOVE_FLAGS =
        KeyboardLayout.TP_FLAG_SURFACE
        | KeyboardLayout.TP_FLAG_MULTI_TOUCH
        | KeyboardLayout.TP_FLAG_FRAME_COMMIT
        | (1 << KeyboardLayout.TP_FLAG_COUNT_SHIFT);

    interface Input {
        boolean hapticsEnabled();
        boolean threeFingerEnabled();
        boolean fourFingerEnabled();
        float pointerSpeed();
        float scrollSpeed();
        long lastKeyDownAtMs();
    }

    private final long nativeHandle;
    private final boolean isPhone;
    private final Input input;
    private StudioDrawables.Palette palette;

    private int dp(float value) {
        return UiModels.dp(getContext(), value);
    }

    private final class TouchSample {
        final int id;
        float normX;
        float normY;
        TouchSample(int id, float nx, float ny) { this.id = id; this.normX = nx; this.normY = ny; }
    }

    private final class PendingPalm {
        final float startX;
        final float startY;
        PendingPalm(float sx, float sy) { this.startX = sx; this.startY = sy; }
    }

    private final FrameLayout surfaceArea;
    private final ImageView centerIcon;
    private final TextView centerHint;
    private final View buttonDivider;
    private final LinearLayout btnRow;
    private final TextView leftBtn;
    private final TextView rightBtn;

    private final SparseArray<TouchSample> activeTouches = new SparseArray<>();
    private final SparseArray<PendingPalm> pendingPalms = new SparseArray<>();
    private boolean showPhysicalButtons = true;
    private String compactHint;
    private boolean interactionLocked;
    private boolean multiFingerBlocked;
    private boolean leftPressed;
    private boolean rightPressed;
    private int leftBtnPointerId = -1;
    private int rightBtnPointerId = -1;

    @SuppressLint("ClickableViewAccessibility")
    TrackpadPanelView(Context context, long nativeHandle, boolean isPhone,
            StudioDrawables.Palette palette, Input input) {
        super(context);
        this.nativeHandle = nativeHandle;
        this.isPhone = isPhone;
        this.input = input;
        this.palette = palette;
        setOrientation(VERTICAL);
        setClipToOutline(true);

        surfaceArea = new FrameLayout(context);
        final LinearLayout hintCol = new LinearLayout(context);
        hintCol.setOrientation(VERTICAL);
        hintCol.setGravity(Gravity.CENTER_HORIZONTAL);
        hintCol.setPadding(dp(16f), 0, dp(16f), 0);
        centerIcon = UiIcons.decorativeImage(context, R.drawable.ic_quiet_touch, palette.inkMuted, 18f);
        final LayoutParams iLp = new LayoutParams(dp(18f), dp(18f));
        iLp.bottomMargin = dp(6f);
        hintCol.addView(centerIcon, iLp);
        centerHint = new TextView(context);
        centerHint.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11.5f);
        centerHint.setFontFeatureSettings("tnum");
        centerHint.setGravity(Gravity.CENTER);
        centerHint.setMaxLines(2);
        centerHint.setEllipsize(TextUtils.TruncateAt.END);
        hintCol.addView(centerHint, new LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        surfaceArea.addView(hintCol, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
        surfaceArea.setOnTouchListener((v, e) -> handleSurfaceTouch(e));
        addView(surfaceArea, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        buttonDivider = UiModels.makeHairlineDivider(context, palette.softHairline, 0.8f);
        addView(buttonDivider);

        btnRow = new LinearLayout(context);
        btnRow.setOrientation(HORIZONTAL);
        btnRow.setGravity(Gravity.CENTER_VERTICAL);

        leftBtn = new TextView(context);
        leftBtn.setGravity(Gravity.CENTER);
        leftBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11.5f);
        leftBtn.setOnTouchListener((v, e) -> handlePhysicalButtonTouch(false, e));
        btnRow.addView(leftBtn, new LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 68f));

        final View vDiv = new View(context);
        vDiv.setBackgroundColor(palette.hairline);
        btnRow.addView(vDiv, new LayoutParams(Math.max(1, dp(0.8f)), dp(isPhone ? 20f : 24f)));

        rightBtn = new TextView(context);
        rightBtn.setText("右键");
        rightBtn.setGravity(Gravity.CENTER);
        rightBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11.5f);
        rightBtn.setOnTouchListener((v, e) -> handlePhysicalButtonTouch(true, e));
        btnRow.addView(rightBtn, new LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 32f));

        addView(btnRow, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(isPhone ? 32f : 38f)));
        refreshVisualState();
    }

    void updatePalette(StudioDrawables.Palette p) {
        palette = p;
        refreshVisualState();
    }

    void setShowPhysicalButtons(boolean show) {
        if (showPhysicalButtons == show) return;
        showPhysicalButtons = show;
        buttonDivider.setVisibility(show ? VISIBLE : GONE);
        btnRow.setVisibility(show ? VISIBLE : GONE);
        if (!show) {
            if (leftPressed) {
                leftBtnPointerId = -1;
                emitPhysicalButton(false, false);
            }
            if (rightPressed) {
                rightBtnPointerId = -1;
                emitPhysicalButton(true, false);
            }
        }
        refreshVisualState();
    }

    void setCompactHint(String hint) {
        compactHint = (hint != null && !hint.trim().isEmpty()) ? hint.trim() : null;
        refreshVisualState();
    }

    void setInteractionLocked(boolean locked) {
        if (interactionLocked == locked) return;
        interactionLocked = locked;
        if (locked) {
            clearAllState();
        } else {
            refreshVisualState();
        }
    }

    void clearAllState() {
        final boolean hadActiveTouches = activeTouches.size() > 0 || multiFingerBlocked;
        leftBtnPointerId = -1;
        rightBtnPointerId = -1;
        if (leftPressed) emitPhysicalButton(false, false);
        if (rightPressed) emitPhysicalButton(true, false);
        activeTouches.clear();
        pendingPalms.clear();
        multiFingerBlocked = false;
        if (hadActiveTouches && nativeHandle != 0L) {
            NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_CANCEL, 0,
                KeyboardLayout.TP_FLAG_SURFACE, 0f, 0f, 0f, 0f, 0);
        }
        refreshVisualState();
    }

    private void emitPhysicalButton(boolean isRight, boolean down) {
        final int pointerId = isRight ? 1 : 0;
        final int flags = KeyboardLayout.TP_FLAG_SURFACE | KeyboardLayout.TP_FLAG_BUTTON_EVENT
            | (isRight ? 0 : KeyboardLayout.TP_FLAG_PRIMARY_BUTTON);
        if (nativeHandle != 0L) {
            NativeBridge.sendInput(nativeHandle,
                down ? KeyboardLayout.TP_KIND_DOWN : KeyboardLayout.TP_KIND_UP,
                pointerId, flags, 0f, 0f, 0f, 0f, 0);
        }
        if (isRight) rightPressed = down;
        else leftPressed = down;
        if (down) KeyboardLayout.triggerHaptic(getContext(), input.hapticsEnabled(), false);
        refreshVisualState();
    }

    private boolean handlePhysicalButtonTouch(boolean isRight, MotionEvent event) {
        if (interactionLocked) {
            return true;
        }
        final int action = event.getActionMasked();
        final int pid = event.getPointerId(event.getActionIndex());
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            if (isRight && !rightPressed) {
                rightBtnPointerId = pid;
                emitPhysicalButton(true, true);
            } else if (!isRight && !leftPressed) {
                leftBtnPointerId = pid;
                emitPhysicalButton(false, true);
            }
        } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP
                || action == MotionEvent.ACTION_CANCEL) {
            if (isRight && rightPressed && (rightBtnPointerId < 0 || rightBtnPointerId == pid)) {
                rightBtnPointerId = -1;
                emitPhysicalButton(true, false);
            } else if (!isRight && leftPressed && (leftBtnPointerId < 0 || leftBtnPointerId == pid)) {
                leftBtnPointerId = -1;
                emitPhysicalButton(false, false);
            }
        }
        return true;
    }

    private float clamp01(float v) {
        return Math.max(0f, Math.min(1f, v));
    }

    private void emitAtomicFrame(int liftedId, int liftedKind, TouchSample liftedSample, int downId) {
        if (nativeHandle == 0L) return;
        final int totalCount = activeTouches.size();
        final int gestureFingerCount = totalCount + (liftedSample != null ? 1 : 0);
        if (ThemeTokens.shouldBlockMultiFingerGesture(
                totalCount, input.threeFingerEnabled(), input.fourFingerEnabled())
                || ThemeTokens.shouldBlockMultiFingerGesture(
                    gestureFingerCount, input.threeFingerEnabled(), input.fourFingerEnabled())) {
            if (!multiFingerBlocked) {
                multiFingerBlocked = true;
                NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_CANCEL, 0,
                    KeyboardLayout.TP_FLAG_SURFACE, 0f, 0f, 0f, 0f, 0);
            }
            if (totalCount == 0) {
                multiFingerBlocked = false;
            }
            return;
        }
        if (multiFingerBlocked) {
            if (totalCount == 0) {
                multiFingerBlocked = false;
            }
            return;
        }
        final float w = Math.max(1f, surfaceArea.getWidth());
        final float h = Math.max(1f, surfaceArea.getHeight());
        final float aspect = w / h;
        final float speedMul = UiModels.normalizeTrackpadSpeed(input.pointerSpeed());
        final int scrollWire = UiModels.encodeTrackpadScrollSpeedForWire(input.scrollSpeed());
        final int baseFlags = KeyboardLayout.TP_FLAG_SURFACE | KeyboardLayout.TP_FLAG_MULTI_TOUCH
            | ((Math.min(totalCount, 15) & 0x0F) << KeyboardLayout.TP_FLAG_COUNT_SHIFT);

        final int frameLen = (liftedSample != null ? 1 : 0) + totalCount;
        int emitted = 0;
        if (liftedSample != null) {
            final int flags = (++emitted == frameLen)
                ? (baseFlags | KeyboardLayout.TP_FLAG_FRAME_COMMIT) : baseFlags;
            NativeBridge.sendInput(nativeHandle, liftedKind, liftedId, flags,
                liftedSample.normX, liftedSample.normY, aspect, speedMul, scrollWire);
        }
        for (int i = 0; i < totalCount; i++) {
            final TouchSample s = activeTouches.valueAt(i);
            final int kind = (s.id == downId) ? KeyboardLayout.TP_KIND_DOWN : KeyboardLayout.TP_KIND_MOVE;
            final int flags = (++emitted == frameLen)
                ? (baseFlags | KeyboardLayout.TP_FLAG_FRAME_COMMIT) : baseFlags;
            NativeBridge.sendInput(nativeHandle, kind, s.id, flags,
                s.normX, s.normY, aspect, speedMul, scrollWire);
        }
    }

    private boolean handleSurfaceTouch(MotionEvent event) {
        if (interactionLocked) {
            return true;
        }
        final float w = surfaceArea.getWidth();
        final float h = surfaceArea.getHeight();
        if (w <= 0f || h <= 0f) return true;
        final int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN && getParent() != null) {
            getParent().requestDisallowInterceptTouchEvent(true);
        }

        // Zero-allocation fast path for 1-finger active movement
        if (!multiFingerBlocked && action == MotionEvent.ACTION_MOVE && event.getPointerCount() == 1 && activeTouches.size() == 1) {
            final int pid = event.getPointerId(0);
            final TouchSample existing = activeTouches.get(pid);
            if (existing != null) {
                existing.normX = clamp01(event.getX(0) / w);
                existing.normY = clamp01(event.getY(0) / h);
                if (nativeHandle != 0L) {
                    NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_MOVE, pid,
                        TP_SINGLE_MOVE_FLAGS, existing.normX, existing.normY,
                        w / h, UiModels.normalizeTrackpadSpeed(input.pointerSpeed()),
                        UiModels.encodeTrackpadScrollSpeedForWire(input.scrollSpeed()));
                }
                return true;
            }
        }

        final long nowMs = System.currentTimeMillis();
        final float edgePx = dp(EDGE_DEADZONE_DP);
        final float promotePx = dp(PALM_PROMOTE_TRAVEL_DP);

        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            final int idx = event.getActionIndex();
            final int pid = event.getPointerId(idx);
            final float tx = event.getX(idx);
            final float ty = event.getY(idx);
            if (activeTouches.size() == 0 && (tx < edgePx || tx > (w - edgePx))) return true;
            if (activeTouches.size() == 0 && input.lastKeyDownAtMs() > 0L
                    && (nowMs - input.lastKeyDownAtMs()) < PALM_REJECTION_COOLDOWN_MS) {
                pendingPalms.put(pid, new PendingPalm(tx, ty));
                return true;
            }
            if (activeTouches.size() >= 10 && activeTouches.get(pid) == null) return true;
            pendingPalms.remove(pid);
            activeTouches.put(pid, new TouchSample(pid, clamp01(tx / w), clamp01(ty / h)));
            emitAtomicFrame(-1, 0, null, pid);
            refreshVisualState();
        } else if (action == MotionEvent.ACTION_MOVE) {
            int promotedDownId = -1;
            boolean anyChanged = false;
            final int pCount = event.getPointerCount();
            for (int i = 0; i < pCount; i++) {
                final int pid = event.getPointerId(i);
                final float tx = event.getX(i);
                final float ty = event.getY(i);
                final float nx = clamp01(tx / w);
                final float ny = clamp01(ty / h);
                final TouchSample existing = activeTouches.get(pid);
                if (existing != null) {
                    existing.normX = nx;
                    existing.normY = ny;
                    anyChanged = true;
                } else {
                    final PendingPalm palm = pendingPalms.get(pid);
                    if (palm != null) {
                        final double travel = Math.hypot(tx - palm.startX, ty - palm.startY);
                        if ((nowMs - input.lastKeyDownAtMs()) >= PALM_REJECTION_COOLDOWN_MS || travel >= promotePx) {
                            pendingPalms.remove(pid);
                            if (activeTouches.size() < 10) {
                                activeTouches.put(pid, new TouchSample(pid, nx, ny));
                                promotedDownId = pid;
                                anyChanged = true;
                            }
                        }
                    }
                }
            }
            // Prune any stale activeTouches whose POINTER_UP was missed.
            for (int i = activeTouches.size() - 1; i >= 0; i--) {
                final int trackedId = activeTouches.keyAt(i);
                if (event.findPointerIndex(trackedId) < 0) {
                    final TouchSample ghost = activeTouches.valueAt(i);
                    activeTouches.removeAt(i);
                    emitAtomicFrame(trackedId, KeyboardLayout.TP_KIND_UP, ghost, -1);
                    refreshVisualState();
                }
            }
            if (anyChanged) {
                emitAtomicFrame(-1, 0, null, promotedDownId);
                if (promotedDownId >= 0) refreshVisualState();
            }
        } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
            final int idx = event.getActionIndex();
            final int pid = event.getPointerId(idx);
            final float nx = clamp01(event.getX(idx) / w);
            final float ny = clamp01(event.getY(idx) / h);
            final PendingPalm palm = pendingPalms.get(pid);
            if (palm != null) {
                pendingPalms.remove(pid);
                if ((nowMs - input.lastKeyDownAtMs()) >= PALM_REJECTION_COOLDOWN_MS && nativeHandle != 0L) {
                    final float aspect = w / h;
                    final float speedMul = UiModels.normalizeTrackpadSpeed(input.pointerSpeed());
                    final int scrollWire = UiModels.encodeTrackpadScrollSpeedForWire(input.scrollSpeed());
                    NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_DOWN, pid,
                        TP_SINGLE_MOVE_FLAGS, nx, ny, aspect, speedMul, scrollWire);
                    NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_UP, pid,
                        KeyboardLayout.TP_FLAG_SURFACE | KeyboardLayout.TP_FLAG_MULTI_TOUCH
                            | KeyboardLayout.TP_FLAG_FRAME_COMMIT,
                        nx, ny, aspect, speedMul, scrollWire);
                }
                return true;
            }
            final TouchSample existing = activeTouches.get(pid);
            if (existing != null) {
                existing.normX = nx;
                existing.normY = ny;
                activeTouches.remove(pid);
                emitAtomicFrame(pid, KeyboardLayout.TP_KIND_UP, existing, -1);
                refreshVisualState();
            }
        } else if (action == MotionEvent.ACTION_CANCEL) {
            pendingPalms.clear();
            activeTouches.clear();
            multiFingerBlocked = false;
            if (nativeHandle != 0L) {
                NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_CANCEL, 0,
                    KeyboardLayout.TP_FLAG_SURFACE, 0f, 0f, 0f, 0f, 0);
            }
            refreshVisualState();
        }
        return true;
    }

    private void refreshVisualState() {
        final boolean active = !interactionLocked
            && (activeTouches.size() > 0 || leftPressed || rightPressed);
        setBackground(StudioDrawables.card(
            getContext(),
            interactionLocked ? palette.subtle : palette.surface,
            interactionLocked
                ? palette.softHairline
                : (active ? palette.accentBorder : palette.hairline),
            14f, active ? 1.3f : 0.85f));
        UiIcons.tint(centerIcon, active ? palette.accent : palette.inkMuted);

        if (interactionLocked) {
            centerHint.setText(compactHint != null ? "语音按住中 · 触控板暂锁" : "触控板已暂锁");
            centerHint.setTextColor(palette.inkSecondary);
            centerHint.setPadding(dp(10f), dp(3f), dp(10f), dp(3f));
            centerHint.setBackground(StudioDrawables.pill(
                getContext(), palette.surface, palette.hairline, 0.7f));
        } else if (leftPressed) {
            centerHint.setText("左键按压中 · 滑动可拖拽");
            centerHint.setTextColor(palette.accent);
            centerHint.setPadding(dp(10f), dp(3f), dp(10f), dp(3f));
            centerHint.setBackground(StudioDrawables.pill(
                getContext(), palette.accentSoft, palette.accentBorder, 0.7f));
        } else if (activeTouches.size() > 0) {
            centerHint.setText(activeTouches.size() + " 指触控中");
            centerHint.setTextColor(palette.accent);
            centerHint.setPadding(dp(10f), dp(3f), dp(10f), dp(3f));
            centerHint.setBackground(StudioDrawables.pill(
                getContext(), palette.accentSoft, palette.accentBorder, 0.7f));
        } else {
            centerHint.setText(compactHint != null
                ? compactHint
                : (isPhone
                    ? "单指移动 · 双指滚轮 · 底部按压拖拽"
                    : "单指移动/轻点 · 双指滚轮/右键 · 底部支持物理按压拖拽"));
            centerHint.setTextColor(palette.inkMuted);
            centerHint.setPadding(0, 0, 0, 0);
            centerHint.setBackground(null);
        }

        leftBtn.setText(leftPressed ? "左键已按下" : "左键按压 / 拖拽");
        leftBtn.setTypeface(leftPressed ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        leftBtn.setTextColor(interactionLocked
            ? palette.inkMuted
            : (leftPressed ? palette.accent : palette.inkSecondary));
        leftBtn.setBackgroundColor(leftPressed ? palette.accentSoft : palette.subtle);

        rightBtn.setTypeface(rightPressed ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        rightBtn.setTextColor(interactionLocked
            ? palette.inkMuted
            : (rightPressed ? palette.accent : palette.inkSecondary));
        rightBtn.setBackgroundColor(rightPressed ? palette.accentSoft : palette.subtle);
    }
}
