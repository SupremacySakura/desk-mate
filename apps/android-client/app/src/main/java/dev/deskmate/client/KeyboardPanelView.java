package dev.deskmate.client;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.util.SparseArray;
import android.util.TypedValue;
import android.view.MotionEvent;
import android.view.View;

import java.util.List;

// ─────────────────────────────────────────────────────────────────────────
// Isolated Canvas-backed Keyboard Panel (zero View-tree diffs per keypress)
// ─────────────────────────────────────────────────────────────────────────
final class KeyboardPanelView extends View {
    private static final long DOUBLE_TAP_LOCK_WINDOW_MS = 320L;

    interface Input {
        boolean isMacLayout();
        boolean hapticsEnabled();
        int touchBarModifiers();
        void onKeyDown(long nowMs);
        void onFnChanged(boolean active);
    }

    private final long nativeHandle;
    private final boolean isPhone;
    private final Input input;
    private StudioDrawables.Palette palette;

    private int dp(float value) {
        return UiModels.dp(getContext(), value);
    }

    private boolean includeFunctionRow;
    private boolean translucentSurface;
    private final Paint bgPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint keyFillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint keyStrokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint shiftTextPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint hlFillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint hlStrokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();

    private final SparseArray<ActiveKeyTouch> activeTouches = new SparseArray<>();
    private final SparseArray<Long> lastModTapMs = new SparseArray<>();
    private int lockedModBits;
    private boolean fnLocked;
    private long lastFnTapMs;
    private boolean lastNotifiedFn;

    private final class ActiveKeyTouch {
        final KeyboardLayout.KeyDef key;
        final int sentUsage;
        final long downAtMs;
        final boolean wasLockedOnDown;

        ActiveKeyTouch(KeyboardLayout.KeyDef key, int sentUsage, long downAtMs, boolean wasLockedOnDown) {
            this.key = key;
            this.sentUsage = sentUsage;
            this.downAtMs = downAtMs;
            this.wasLockedOnDown = wasLockedOnDown;
        }
    }

    KeyboardPanelView(Context context, long nativeHandle, boolean isPhone,
            StudioDrawables.Palette palette, Input input, boolean includeFunctionRow) {
        super(context);
        this.nativeHandle = nativeHandle;
        this.isPhone = isPhone;
        this.input = input;
        this.palette = palette;
        this.includeFunctionRow = includeFunctionRow;
        keyStrokePaint.setStyle(Paint.Style.STROKE);
        keyStrokePaint.setStrokeWidth(Math.max(1f, dp(0.8f)));
        hlStrokePaint.setStyle(Paint.Style.STROKE);
        textPaint.setTextAlign(Paint.Align.CENTER);
        textPaint.setTypeface(Typeface.DEFAULT_BOLD);
        shiftTextPaint.setTextAlign(Paint.Align.CENTER);
        updatePalette(palette);
    }

    void updatePalette(StudioDrawables.Palette p) {
        palette = p;
        final int bgFill = translucentSurface
            ? StudioDrawables.withAlpha(p.canvas, 0xCC)
            : p.canvas;
        final int border = translucentSurface
            ? StudioDrawables.withAlpha(p.hairline, 0xCC)
            : p.hairline;
        setBackground(StudioDrawables.card(getContext(), bgFill, border, 14f, 0.8f));
        invalidate();
    }

    void setIncludeFunctionRow(boolean include) {
        if (this.includeFunctionRow == include) {
            return;
        }
        this.includeFunctionRow = include;
        clearAllState();
        invalidate();
    }

    void setTranslucentSurface(boolean translucent) {
        if (this.translucentSurface == translucent) {
            return;
        }
        this.translucentSurface = translucent;
        updatePalette(palette);
    }

    void setOsLayout(boolean mac) {
        clearAllState();
        invalidate();
    }

    void clearAllState() {
        activeTouches.clear();
        lastModTapMs.clear();
        lockedModBits = 0;
        fnLocked = false;
        lastFnTapMs = 0L;
        notifyFnIfChanged();
        invalidate();
    }

    private boolean isFnCurrentlyActive() {
        if (fnLocked) return true;
        for (int i = 0; i < activeTouches.size(); i++) {
            if (activeTouches.valueAt(i).key.isFn) return true;
        }
        return false;
    }

    private void notifyFnIfChanged() {
        final boolean active = isFnCurrentlyActive();
        if (active != lastNotifiedFn) {
            lastNotifiedFn = active;
            input.onFnChanged(active);
        }
    }

    int currentOwnModSnapshotMask() {
        int mask = lockedModBits;
        for (int i = 0; i < activeTouches.size(); i++) {
            final KeyboardLayout.KeyDef k = activeTouches.valueAt(i).key;
            if (k.isModifier) mask |= k.modBit;
        }
        return mask & (KeyboardLayout.HID_MOD_SHIFT | KeyboardLayout.HID_MOD_CTRL
            | KeyboardLayout.HID_MOD_ALT | KeyboardLayout.HID_MOD_META);
    }

    private int currentModSnapshotMask() {
        final int tbMask = input.touchBarModifiers();
        return (currentOwnModSnapshotMask() | tbMask) & (KeyboardLayout.HID_MOD_SHIFT
            | KeyboardLayout.HID_MOD_CTRL | KeyboardLayout.HID_MOD_ALT | KeyboardLayout.HID_MOD_META);
    }

    private void sendStandardKey(int usage, boolean down) {
        if (nativeHandle == 0L) return;
        final int flags = (down ? KeyboardLayout.HID_FLAG_KEY_DOWN : 0) | currentModSnapshotMask();
        NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0, flags,
            0f, 0f, 0f, 0f, usage);
    }

    private KeyboardLayout.KeyDef hitTest(float x, float y) {
        final int w = getWidth();
        final int h = getHeight();
        if (w <= 0 || h <= 0) return null;
        final List<List<KeyboardLayout.KeyDef>> rows =
            KeyboardLayout.buildLaptopKeyboardRows(input.isMacLayout(), includeFunctionRow);
        final float pad = dp(6f);
        final float innerW = Math.max(1f, w - pad * 2f);
        final float innerH = Math.max(1f, h - pad * 2f);
        final float relX = Math.max(0f, Math.min(innerW - 0.01f, x - pad));
        final float relY = Math.max(0f, Math.min(innerH - 0.01f, y - pad));
        final float rowFloat = (relY / innerH) * rows.size();
        final int rowIdx = Math.max(0, Math.min(rows.size() - 1, (int) Math.floor(rowFloat)));
        final float rowFracY = rowFloat - rowIdx;
        final List<KeyboardLayout.KeyDef> row = rows.get(rowIdx);
        final float totalW = row.get(0).rowTotalWeight;
        final float targetW = (relX / innerW) * totalW;
        for (int i = 0; i < row.size(); i++) {
            final KeyboardLayout.KeyDef def = row.get(i);
            if (targetW <= (def.weightBefore + def.weight) || i == row.size() - 1) {
                if (def.splitBottomKey != null && rowFracY >= 0.5f) {
                    return def.splitBottomKey;
                }
                return def;
            }
        }
        return null;
    }

    private void releasePointer(int pointerId, boolean isCancel) {
        final ActiveKeyTouch entry = activeTouches.get(pointerId);
        if (entry == null) return;
        activeTouches.remove(pointerId);
        final KeyboardLayout.KeyDef key = entry.key;
        final long nowMs = System.currentTimeMillis();

        if (key.isFn) {
            if (isCancel || entry.wasLockedOnDown) {
                fnLocked = false;
                sendStandardKey(KeyboardLayout.HID_USAGE_FN, false);
            } else {
                final boolean quick = (nowMs - entry.downAtMs) <= 220L;
                if (quick && lastFnTapMs > 0L && (nowMs - lastFnTapMs) <= DOUBLE_TAP_LOCK_WINDOW_MS) {
                    fnLocked = true;
                    lastFnTapMs = 0L;
                } else {
                    lastFnTapMs = quick ? nowMs : 0L;
                    if (!isFnCurrentlyActive()) {
                        sendStandardKey(KeyboardLayout.HID_USAGE_FN, false);
                    }
                }
            }
            notifyFnIfChanged();
            invalidate();
            return;
        }

        if (key.isModifier) {
            if (isCancel || entry.wasLockedOnDown) {
                lockedModBits &= ~key.modBit;
                sendStandardKey(key.hidUsage, false);
            } else {
                final Long prevTap = lastModTapMs.get(key.modBit);
                final boolean quick = (nowMs - entry.downAtMs) <= 220L;
                if (quick && prevTap != null && (nowMs - prevTap) <= DOUBLE_TAP_LOCK_WINDOW_MS) {
                    lockedModBits |= key.modBit;
                    lastModTapMs.remove(key.modBit);
                } else {
                    if (quick) lastModTapMs.put(key.modBit, nowMs);
                    else lastModTapMs.remove(key.modBit);
                    boolean siblingHeld = false;
                    for (int i = 0; i < activeTouches.size(); i++) {
                        if (activeTouches.valueAt(i).key.id.equals(key.id)) {
                            siblingHeld = true;
                            break;
                        }
                    }
                    if (!siblingHeld && (lockedModBits & key.modBit) == 0) {
                        sendStandardKey(key.hidUsage, false);
                    }
                }
            }
            notifyFnIfChanged();
            invalidate();
            return;
        }

        if (entry.sentUsage != 0) {
            boolean sameUsageHeld = false;
            for (int i = 0; i < activeTouches.size(); i++) {
                if (activeTouches.valueAt(i).sentUsage == entry.sentUsage) {
                    sameUsageHeld = true;
                    break;
                }
            }
            if (!sameUsageHeld) {
                sendStandardKey(entry.sentUsage, false);
            }
        }
        notifyFnIfChanged();
        invalidate();
    }

    @SuppressLint("ClickableViewAccessibility")
    @Override
    public boolean onTouchEvent(MotionEvent event) {
        final int action = event.getActionMasked();
        final long nowMs = System.currentTimeMillis();
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            final int idx = event.getActionIndex();
            final int pid = event.getPointerId(idx);
            final KeyboardLayout.KeyDef hit = hitTest(event.getX(idx), event.getY(idx));
            if (hit != null) {
                if (activeTouches.get(pid) != null) {
                    releasePointer(pid, true);
                }
                final boolean wasLocked = (hit.isModifier && (lockedModBits & hit.modBit) != 0)
                    || (hit.isFn && fnLocked);
                final boolean triggerIme = hit.isImeSwitch && !isFnCurrentlyActive();
                int resolvedUsage = triggerIme ? 0 : hit.hidUsage;
                if (!triggerIme && !hit.isFn && !hit.isModifier && isFnCurrentlyActive()) {
                    final int mapped = KeyboardLayout.resolveFnComboUsage(hit.hidUsage);
                    if (mapped >= 0) resolvedUsage = mapped;
                }
                activeTouches.put(pid, new ActiveKeyTouch(hit, resolvedUsage, nowMs, wasLocked));
                input.onKeyDown(nowMs);
                // Send HID immediately before UI redraw or vibrator IPC
                if (triggerIme) {
                    if (nativeHandle != 0L) {
                        NativeBridge.touchBarAction(nativeHandle, KeyboardLayout.TB_ACTION_SWITCH_IME, 0, "");
                    }
                } else if ((!hit.isModifier && !hit.isFn) || !wasLocked) {
                    sendStandardKey(resolvedUsage, true);
                }
                notifyFnIfChanged();
                invalidate();
                KeyboardLayout.triggerHaptic(getContext(), input.hapticsEnabled(), false);
            }
            return true;
        } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
            final int idx = event.getActionIndex();
            releasePointer(event.getPointerId(idx), false);
            return true;
        } else if (action == MotionEvent.ACTION_CANCEL) {
            while (activeTouches.size() > 0) {
                releasePointer(activeTouches.keyAt(0), true);
            }
            return true;
        }
        return true;
    }

    private boolean isKeyActive(String keyId) {
        for (int i = 0; i < activeTouches.size(); i++) {
            if (activeTouches.valueAt(i).key.id.equals(keyId)) return true;
        }
        return false;
    }

    private boolean isKeyLocked(KeyboardLayout.KeyDef key) {
        return (key.isModifier && (lockedModBits & key.modBit) != 0)
            || (key.isFn && fnLocked);
    }

    @Override
    protected void onDraw(Canvas canvas) {
        final int w = getWidth();
        final int h = getHeight();
        if (w <= 4 || h <= 4) return;
        final List<List<KeyboardLayout.KeyDef>> rows =
            KeyboardLayout.buildLaptopKeyboardRows(input.isMacLayout(), includeFunctionRow);
        final float pad = dp(6f);
        final float rowGap = dp(isPhone ? 4f : 6f);
        final float colGap = dp(isPhone ? 3.5f : 5f);
        final float innerW = Math.max(1f, w - pad * 2f);
        final float innerH = Math.max(1f, h - pad * 2f);
        final float rowH = (innerH - (rows.size() - 1) * rowGap) / rows.size();

        for (int r = 0; r < rows.size(); r++) {
            final List<KeyboardLayout.KeyDef> row = rows.get(r);
            final float availW = innerW - (row.size() - 1) * colGap;
            final float baseY = pad + r * (rowH + rowGap);
            for (int c = 0; c < row.size(); c++) {
                final KeyboardLayout.KeyDef key = row.get(c);
                final float kx = pad + c * colGap + (key.weightBefore / key.rowTotalWeight) * availW;
                final float kw = (key.weight / key.rowTotalWeight) * availW;
                if (key.splitBottomKey != null) {
                    final float splitGap = dp(isPhone ? 2f : 3f);
                    final float halfH = Math.max(1f, (rowH - splitGap) * 0.5f);
                    drawKeycap(canvas, key, kx, baseY, kw, halfH, dp(isPhone ? 5f : 6f));
                    drawKeycap(canvas, key.splitBottomKey, kx, baseY + halfH + splitGap, kw, halfH, dp(isPhone ? 5f : 6f));
                } else {
                    drawKeycap(canvas, key, kx, baseY, kw, rowH, dp(isPhone ? 7f : 9f));
                }
            }
        }
    }

    private void drawKeycap(Canvas canvas, KeyboardLayout.KeyDef key,
                            float x, float y, float w, float h, float radius) {
        final boolean special = key.isAction || key.isModifier || key.isFn;
        final int baseFill = special ? palette.subtle : palette.surface;
        keyFillPaint.setColor(translucentSurface
            ? StudioDrawables.withAlpha(baseFill, special ? 0xC8 : 0xD8)
            : baseFill);
        keyStrokePaint.setColor(translucentSurface
            ? StudioDrawables.withAlpha(palette.hairline, 0xD0)
            : palette.hairline);
        rect.set(x, y, x + w, y + h);
        canvas.drawRoundRect(rect, radius, radius, keyFillPaint);
        canvas.drawRoundRect(rect, radius, radius, keyStrokePaint);

        final float cx = x + w * 0.5f;
        final float cy = y + h * 0.5f;
        if (key.glyphRes != 0) {
            final Drawable d = getContext().getDrawable(key.glyphRes);
            if (d != null) {
                final int sz = dp(isPhone ? 11f : 12.5f);
                d.setTint(palette.ink);
                d.setBounds(Math.round(cx - sz * 0.5f), Math.round(cy - sz * 0.5f),
                    Math.round(cx + sz * 0.5f), Math.round(cy + sz * 0.5f));
                d.draw(canvas);
            }
        } else if (!key.shiftLabel.isEmpty() && !isPhone) {
            shiftTextPaint.setColor(palette.inkMuted);
            shiftTextPaint.setTextSize(sp(9.5f));
            textPaint.setColor(palette.ink);
            textPaint.setTextSize(sp(12.5f));
            canvas.drawText(key.shiftLabel, cx, cy - dp(4f), shiftTextPaint);
            canvas.drawText(key.label, cx, cy + dp(9f), textPaint);
        } else if (!key.label.isEmpty()) {
            textPaint.setColor(palette.ink);
            textPaint.setTextSize(sp(special ? (isPhone ? 10f : 11.5f) : (isPhone ? 12f : 13.5f)));
            final Paint.FontMetrics fm = textPaint.getFontMetrics();
            canvas.drawText(key.label, cx, cy - (fm.ascent + fm.descent) * 0.5f, textPaint);
        }

        final boolean locked = isKeyLocked(key);
        final boolean active = isKeyActive(key.id);
        if (locked || active) {
            hlFillPaint.setColor(StudioDrawables.withAlpha(palette.accent, locked ? 0x4A : 0x36));
            hlStrokePaint.setColor(palette.accent);
            hlStrokePaint.setStrokeWidth(dp(locked ? 1.5f : 1.15f));
            canvas.drawRoundRect(rect, radius, radius, hlFillPaint);
            canvas.drawRoundRect(rect, radius, radius, hlStrokePaint);
            if (locked) {
                bgPaint.setColor(palette.accent);
                canvas.drawCircle(x + dp(8f), y + dp(7.5f), dp(2.5f), bgPaint);
            }
        }
    }

    private float sp(float v) {
        return TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, v, getResources().getDisplayMetrics());
    }
}
