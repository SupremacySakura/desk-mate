package dev.deskmate.client;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.DecelerateInterpolator;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Isolated fluid Canvas + Particle slider for Touch Bar Volume and Brightness.
 * Mirrors HarmonyOS TouchBarFluidSlider.ets: 60fps animation loop, luminous
 * multi-stop gradient, shimmer wave / light beam, 48-particle burst pool,
 * milestone haptics, rubberband overscroll, and reduce-motion fallback.
 */
final class TouchBarFluidSliderView extends LinearLayout {
    interface Callbacks {
        void onValueChange(int pct);
        void onToggleMute();
        void onDismiss();
    }

    private static final int MAX_PARTICLES = 48;

    private static final class Particle {
        boolean active;
        float x;
        float y;
        float vx;
        float vy;
        int life;
        int maxLife;
        float size;
        int color;
        boolean isMote;
    }

    private final boolean isPhone;
    private final Callbacks callbacks;

    private boolean isBrightness;
    private boolean isMuted;
    private boolean keyboardHaptics = true;
    private int displayPct = 65;
    private int pendingValue = 65;
    private boolean isDragging;

    private LinearLayout kindPill;
    private ImageView kindIcon;
    private TextView kindLabel;
    private FluidCanvasView canvasView;
    private TextView pctText;

    TouchBarFluidSliderView(Context context, boolean isPhone, Callbacks callbacks) {
        super(context);
        this.isPhone = isPhone;
        this.callbacks = callbacks;
        setOrientation(HORIZONTAL);
        setGravity(Gravity.CENTER_VERTICAL);
        final int padH = dp(5f);
        setPadding(padH, 0, padH, 0);
        setClickable(true);
        setFocusable(true);

        kindPill = new LinearLayout(context);
        kindPill.setOrientation(HORIZONTAL);
        kindPill.setGravity(Gravity.CENTER_VERTICAL);
        kindPill.setPadding(dp(8f), 0, dp(8f), 0);
        kindIcon = new ImageView(context);
        kindIcon.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        final int iconPx = dp(isPhone ? 14f : 15f);
        final LayoutParams iconLp = new LayoutParams(iconPx, iconPx);
        iconLp.rightMargin = dp(4f);
        kindPill.addView(kindIcon, iconLp);

        kindLabel = new TextView(context);
        kindLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 10.5f : 11.5f);
        kindLabel.setTypeface(Typeface.DEFAULT_BOLD);
        kindPill.addView(kindLabel);
        UiModels.attachPressScale(kindPill);
        kindPill.setOnClickListener(v -> {
            if (!isBrightness) {
                callbacks.onToggleMute();
                KeyboardLayout.triggerHaptic(context, keyboardHaptics, true);
            }
        });
        final LayoutParams pillLp = new LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(isPhone ? 24f : 26f));
        pillLp.rightMargin = dp(isPhone ? 6f : 9f);
        addView(kindPill, pillLp);

        canvasView = new FluidCanvasView(context);
        final LayoutParams canvasLp = new LayoutParams(0, dp(isPhone ? 26f : 30f), 1f);
        canvasLp.rightMargin = dp(isPhone ? 6f : 9f);
        addView(canvasView, canvasLp);

        pctText = new TextView(context);
        pctText.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 11f : 12f);
        pctText.setTypeface(Typeface.DEFAULT_BOLD);
        pctText.setFontFeatureSettings("tnum");
        pctText.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        final LayoutParams pctLp = new LayoutParams(dp(isPhone ? 34f : 38f), ViewGroup.LayoutParams.WRAP_CONTENT);
        pctLp.rightMargin = dp(isPhone ? 6f : 9f);
        addView(pctText, pctLp);

        final TextView doneBtn = new TextView(context);
        doneBtn.setText("完成");
        doneBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        doneBtn.setTypeface(Typeface.DEFAULT_BOLD);
        doneBtn.setTextColor(Color.WHITE);
        doneBtn.setGravity(Gravity.CENTER);
        doneBtn.setPadding(dp(10f), 0, dp(10f), 0);
        doneBtn.setBackground(StudioDrawables.card(context, 0x2CFFFFFF, 0x38FFFFFF, 8f, 0.7f));
        UiModels.attachPressScale(doneBtn);
        doneBtn.setOnClickListener(v -> callbacks.onDismiss());
        addView(doneBtn, new LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(isPhone ? 24f : 26f)));

        refreshChrome();
    }

    void configure(boolean brightness, int value, boolean muted, boolean haptics) {
        this.isBrightness = brightness;
        this.isMuted = muted;
        this.keyboardHaptics = haptics;
        if (!isDragging) {
            final int clamped = Math.max(0, Math.min(100, value));
            this.displayPct = clamped;
            this.pendingValue = clamped;
        }
        refreshChrome();
        canvasView.syncExternalValue(displayPct);
    }

    void startAnimation() {
        canvasView.startLoop();
    }

    void stopAnimation() {
        canvasView.stopLoop();
    }

    private int accentColor() {
        if (isBrightness) {
            return 0xFFFFC233;
        }
        return isMuted ? 0xFFFF5C7A : 0xFF32D2FF;
    }

    private void refreshChrome() {
        final int tagColor = accentColor();
        final int pillBg = isBrightness ? 0x2EFFB800 : (isMuted ? 0x38FF4D6D : 0x2E00C2FF);
        final int pillBorder = isBrightness ? 0x64FFB800 : (isMuted ? 0x78FF4D6D : 0x643D82FF);

        kindPill.setBackground(StudioDrawables.card(getContext(), pillBg, pillBorder, 8f, 0.7f));
        kindIcon.setImageResource(isBrightness
            ? R.drawable.ic_quiet_brightness
            : (isMuted ? R.drawable.ic_quiet_audio_off : R.drawable.ic_quiet_audio));
        UiIcons.tint(kindIcon, tagColor);
        kindLabel.setText(isBrightness ? "亮度" : (isMuted ? "静音" : "音量"));
        kindLabel.setTextColor(tagColor);

        pctText.setText(displayPct + "%");
        pctText.setTextColor(isDragging ? tagColor : Color.WHITE);

        final GradientDrawable bg = new GradientDrawable(
            GradientDrawable.Orientation.LEFT_RIGHT,
            isBrightness
                ? new int[] { 0xF4261B0D, 0xF4221C10, 0xF41E1C14 }
                : new int[] { 0xF40E1A26, 0xF4161428, 0xF4221220 });
        bg.setCornerRadius(dp(10f));
        bg.setStroke(Math.max(1, dp(0.8f)), pillBorder);
        setBackground(bg);
    }

    private int samplePaletteColor(float normPos) {
        if (!isBrightness) {
            if (isMuted) {
                return normPos < 0.5f ? 0xFFFF4D6D : 0xFFFF8FA3;
            }
            if (normPos < 0.35f) return 0xFF00E5FF;
            if (normPos < 0.68f) return 0xFF4C8DFF;
            if (normPos < 0.88f) return 0xFF9D6BFF;
            return 0xFFFF4D8D;
        }
        if (normPos < 0.35f) return 0xFFFF7A18;
        if (normPos < 0.70f) return 0xFFFFB800;
        if (normPos < 0.90f) return 0xFFFFE46B;
        return 0xFFFFF8D6;
    }

    private int dp(float value) {
        return UiModels.dp(getContext(), value);
    }

    private final class FluidCanvasView extends View {
        private final Paint trackFillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint trackStrokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint wavePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint particlePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint thumbPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF trackRect = new RectF();
        private final RectF fillRect = new RectF();
        private final Path clipPath = new Path();
        private final Path wavePath = new Path();
        private final Particle[] particles = new Particle[MAX_PARTICLES];

        private boolean running;
        private float framePhase;
        private float lastTouchX;
        private long lastTouchMs;
        private int lastHapticBucket = -1;
        private int lastMilestoneBucket = -1;

        private final Runnable tick = new Runnable() {
            @Override
            public void run() {
                if (!running) {
                    return;
                }
                stepSimulation();
                invalidate();
                if (UiModels.areAnimationsEnabled(getContext())) {
                    postOnAnimation(this);
                } else {
                    postDelayed(this, 120L);
                }
            }
        };

        FluidCanvasView(Context context) {
            super(context);
            trackFillPaint.setColor(0x22FFFFFF);
            trackStrokePaint.setStyle(Paint.Style.STROKE);
            trackStrokePaint.setStrokeWidth(Math.max(1f, dp(0.8f)));
            trackStrokePaint.setColor(0x29FFFFFF);
            wavePaint.setStyle(Paint.Style.STROKE);
            wavePaint.setStrokeWidth(dp(1.4f));
            wavePaint.setColor(0x8CFFFFFF);
            for (int i = 0; i < MAX_PARTICLES; i++) {
                particles[i] = new Particle();
            }
        }

        void syncExternalValue(int pct) {
            lastHapticBucket = pct / 5;
            lastMilestoneBucket = pct / 25;
            invalidate();
        }

        void startLoop() {
            if (running) {
                return;
            }
            running = true;
            removeCallbacks(tick);
            postOnAnimation(tick);
        }

        void stopLoop() {
            running = false;
            removeCallbacks(tick);
        }

        @Override
        protected void onDetachedFromWindow() {
            stopLoop();
            super.onDetachedFromWindow();
        }

        private void spawnParticle(float x, float y, float vx, float vy,
                                   float size, int maxLife, int color, boolean isMote) {
            if (!UiModels.areAnimationsEnabled(getContext())) {
                return;
            }
            for (final Particle p : particles) {
                if (!p.active) {
                    p.active = true;
                    p.x = x;
                    p.y = y;
                    p.vx = vx;
                    p.vy = vy;
                    p.life = 0;
                    p.maxLife = maxLife;
                    p.size = size;
                    p.color = color;
                    p.isMote = isMote;
                    return;
                }
            }
        }

        private void emitDragBurst(float fillX, float velocityPxPerSec, int count, boolean milestone) {
            if (!UiModels.areAnimationsEnabled(getContext()) || getWidth() <= 0) {
                return;
            }
            final float norm = Math.max(0f, Math.min(1f, fillX / Math.max(1f, getWidth())));
            final float speedFactor = Math.min(2.4f, Math.max(0.5f, Math.abs(velocityPxPerSec) / dp(380f)));
            final float dirSign = velocityPxPerSec >= 0f ? -1f : 1f;
            final float cy = getHeight() * 0.5f;
            final float d = DeviceLayout.safeDensity(getContext());
            for (int i = 0; i < count; i++) {
                final double spread = (Math.random() - 0.5) * Math.PI * (milestone ? 1.8 : 1.15);
                final float speed = (float) ((milestone ? 1.1 : 0.75) * speedFactor * (0.65 + Math.random() * 1.15)) * d;
                final float vx = (float) Math.cos(spread) * speed * (milestone ? (Math.random() > 0.5 ? 1f : -1f) : dirSign);
                final float vy = (float) Math.sin(spread) * speed * 1.15f;
                final float py = cy + (float) ((Math.random() - 0.5) * getHeight() * 0.55);
                final float sz = (float) ((milestone ? 2.4 : 1.7) + Math.random() * 1.9) * d;
                final int col = (i % 3 == 0) ? Color.WHITE : samplePaletteColor(norm);
                spawnParticle(fillX, py, vx, vy, sz, milestone ? 24 : 18, col, false);
            }
        }

        private void stepSimulation() {
            framePhase += isDragging ? 0.16f : 0.065f;
            final boolean animate = UiModels.areAnimationsEnabled(getContext());
            final int w = getWidth();
            final int h = getHeight();
            if (!animate || w <= 4 || h <= 4) {
                return;
            }
            final float padX = dp(4f);
            final float trackW = Math.max(dp(20f), w - padX * 2f);
            final float trackH = dp(isDragging ? (isPhone ? 12f : 14f) : (isPhone ? 10f : 12f));
            final float trackY = (h - trackH) * 0.5f;
            final float ratio = Math.max(0f, Math.min(1f, displayPct / 100f));
            final float fillW = Math.max(trackH, trackW * ratio);
            final float d = DeviceLayout.safeDensity(getContext());

            if (ratio > 0.04f && Math.random() < (isDragging ? 0.45 : 0.20)) {
                final float mx = padX + dp(6f) + (float) (Math.random() * Math.max(dp(4f), fillW - dp(10f)));
                final float my = trackY + dp(2f) + (float) (Math.random() * Math.max(dp(2f), trackH - dp(4f)));
                final float mNorm = Math.max(0f, Math.min(1f, (mx - padX) / trackW));
                spawnParticle(mx, my, (float) (0.18 + Math.random() * 0.35) * d,
                    (float) ((Math.random() - 0.5) * 0.25) * d,
                    (float) (1.1 + Math.random() * 1.2) * d, 28, samplePaletteColor(mNorm), true);
            }

            for (final Particle p : particles) {
                if (!p.active) {
                    continue;
                }
                p.life += 1;
                if (p.life >= p.maxLife) {
                    p.active = false;
                    continue;
                }
                p.x += p.vx;
                p.y += p.vy;
                if (!p.isMote) {
                    p.vx *= 0.92f;
                    p.vy *= 0.92f;
                }
            }
        }

        @Override
        protected void onDraw(Canvas canvas) {
            final int w = getWidth();
            final int h = getHeight();
            if (w <= 4 || h <= 4) {
                return;
            }
            final float padX = dp(4f);
            final float trackW = Math.max(dp(20f), w - padX * 2f);
            final float trackH = dp(isDragging ? (isPhone ? 12f : 14f) : (isPhone ? 10f : 12f));
            final float trackY = (h - trackH) * 0.5f;
            final float radius = trackH * 0.5f;
            final float ratio = Math.max(0f, Math.min(1f, displayPct / 100f));
            final float fillW = Math.max(trackH, trackW * ratio);
            final float fillEndX = padX + Math.min(trackW, fillW);

            // 1. Track groove
            trackRect.set(padX, trackY, padX + trackW, trackY + trackH);
            canvas.drawRoundRect(trackRect, radius, radius, trackFillPaint);
            canvas.drawRoundRect(trackRect, radius, radius, trackStrokePaint);

            // 2. Gradient fill
            if (displayPct > 0 || isMuted) {
                final int[] colors;
                final float[] stops;
                if (!isBrightness) {
                    if (isMuted) {
                        colors = new int[] { 0xFFFF4D6D, 0xFFFF758F, 0xFFFFA6B8 };
                        stops = new float[] { 0f, 0.6f, 1f };
                    } else {
                        colors = new int[] { 0xFF00E5FF, 0xFF3D82FF, 0xFF8B5CF6, 0xFFFF4D8D };
                        stops = new float[] { 0f, 0.38f, 0.72f, 1f };
                    }
                } else {
                    colors = new int[] { 0xFFFF7A18, 0xFFFFB800, 0xFFFFE46B, 0xFFFFF8D6 };
                    stops = new float[] { 0f, 0.42f, 0.78f, 1f };
                }
                fillPaint.setShader(new LinearGradient(padX, 0f, padX + trackW, 0f,
                    colors, stops, Shader.TileMode.CLAMP));
                fillRect.set(padX, trackY, fillEndX, trackY + trackH);
                canvas.drawRoundRect(fillRect, radius, radius, fillPaint);

                if (UiModels.areAnimationsEnabled(getContext()) && ratio > 0.05f) {
                    canvas.save();
                    clipPath.reset();
                    clipPath.addRoundRect(fillRect, radius, radius, Path.Direction.CW);
                    canvas.clipPath(clipPath);
                    if (!isBrightness && !isMuted) {
                        wavePath.reset();
                        final float midY = h * 0.5f;
                        final float amp = Math.min(trackH * 0.28f, dp(1.5f) + ratio * dp(2.5f));
                        final float step = Math.max(2f, dp(4f));
                        boolean first = true;
                        for (float x = padX; x <= fillEndX; x += step) {
                            final float wave = (float) Math.sin((x - padX) * 0.05f - framePhase) * amp;
                            if (first) {
                                wavePath.moveTo(x, midY + wave);
                                first = false;
                            } else {
                                wavePath.lineTo(x, midY + wave);
                            }
                        }
                        canvas.drawPath(wavePath, wavePaint);
                    } else if (isBrightness) {
                        final float beamX = padX + ((framePhase * dp(22f)) % Math.max(dp(40f), fillW + dp(40f))) - dp(20f);
                        final Paint beamPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
                        beamPaint.setShader(new LinearGradient(
                            beamX - dp(18f), 0f, beamX + dp(18f), 0f,
                            new int[] { 0x00FFFFFF, 0x73FFFFFF, 0x00FFFFFF },
                            new float[] { 0f, 0.5f, 1f }, Shader.TileMode.CLAMP));
                        canvas.drawRect(fillRect, beamPaint);
                    }
                    canvas.restore();
                }
            }

            // 3. Particles
            if (UiModels.areAnimationsEnabled(getContext())) {
                for (final Particle p : particles) {
                    if (!p.active) {
                        continue;
                    }
                    final float t = (float) p.life / (float) Math.max(1, p.maxLife);
                    final float alpha = p.isMote ? (float) Math.sin(t * Math.PI) * 0.72f : (1f - t);
                    final float curSize = Math.max(0.5f, p.size * (p.isMote
                        ? (0.8f + 0.3f * (float) Math.sin(t * Math.PI))
                        : (1f - t * 0.55f)));
                    particlePaint.setColor(p.color);
                    particlePaint.setAlpha(Math.max(0, Math.min(255, Math.round(alpha * 255f))));
                    canvas.drawCircle(p.x, p.y, curSize, particlePaint);
                }
            }

            // 4. Thumb pill
            final float thumbR = dp(isDragging ? (isPhone ? 7.5f : 8.5f) : (isPhone ? 6.5f : 7.5f));
            final float thumbX = Math.max(padX + thumbR, Math.min(padX + trackW - thumbR, fillEndX));
            final float thumbY = h * 0.5f;
            thumbPaint.setColor(Color.WHITE);
            canvas.drawCircle(thumbX, thumbY, thumbR, thumbPaint);
            thumbPaint.setColor(samplePaletteColor(ratio));
            canvas.drawCircle(thumbX, thumbY, thumbR * 0.42f, thumbPaint);
        }

        @SuppressLint("ClickableViewAccessibility")
        @Override
        public boolean onTouchEvent(MotionEvent event) {
            final int w = getWidth();
            if (w <= 0) {
                return false;
            }
            final float padX = dp(4f);
            final float usableW = Math.max(dp(20f), w - padX * 2f);
            final float tx = event.getX();
            final float relX = tx - padX;
            final long nowMs = System.currentTimeMillis();
            final int action = event.getActionMasked();

            if (action == MotionEvent.ACTION_DOWN) {
                isDragging = true;
                lastTouchX = tx;
                lastTouchMs = nowMs;
                getParent().requestDisallowInterceptTouchEvent(true);
            }

            float velocity = 0f;
            if (lastTouchMs > 0L && nowMs > lastTouchMs) {
                final float dtSec = Math.max(0.008f, (nowMs - lastTouchMs) / 1000f);
                velocity = (tx - lastTouchX) / dtSec;
            }
            lastTouchX = tx;
            lastTouchMs = nowMs;

            final boolean animate = UiModels.areAnimationsEnabled(getContext());
            if (relX < 0f) {
                setTranslationX(animate ? UiModels.rubberbandOffset(relX, usableW, 0.35f) : 0f);
            } else if (relX > usableW) {
                setTranslationX(animate ? UiModels.rubberbandOffset(relX - usableW, usableW, 0.35f) : 0f);
            } else {
                setTranslationX(0f);
            }

            final int rawPct = Math.round(Math.max(0f, Math.min(100f, (relX / usableW) * 100f)));
            final int bucket = rawPct / 5;
            final int milestone = rawPct / 25;
            final boolean hitMilestone = (rawPct == 0 || rawPct == 100 || milestone != lastMilestoneBucket)
                && rawPct != pendingValue;

            if (rawPct != pendingValue) {
                pendingValue = rawPct;
                displayPct = rawPct;
                refreshChrome();
                callbacks.onValueChange(rawPct);

                final float fillX = padX + (rawPct / 100f) * usableW;
                if (hitMilestone) {
                    lastMilestoneBucket = milestone;
                    lastHapticBucket = bucket;
                    KeyboardLayout.triggerHaptic(getContext(), keyboardHaptics, true);
                    emitDragBurst(fillX, velocity, 10, true);
                } else if (bucket != lastHapticBucket) {
                    lastHapticBucket = bucket;
                    KeyboardLayout.triggerHaptic(getContext(), keyboardHaptics, false);
                    emitDragBurst(fillX, velocity, 4, false);
                } else if (Math.abs(velocity) > dp(120f)) {
                    emitDragBurst(fillX, velocity, 2, false);
                }
            } else if (action == MotionEvent.ACTION_DOWN) {
                final float fillX = padX + (rawPct / 100f) * usableW;
                emitDragBurst(fillX, dp(180f), 6, false);
                KeyboardLayout.triggerHaptic(getContext(), keyboardHaptics, false);
                refreshChrome();
            }

            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                isDragging = false;
                refreshChrome();
                if (animate) {
                    animate().translationX(0f).setDuration(220L)
                        .setInterpolator(new DecelerateInterpolator(1.5f)).start();
                } else {
                    setTranslationX(0f);
                }
            }
            invalidate();
            return true;
        }
    }
}
