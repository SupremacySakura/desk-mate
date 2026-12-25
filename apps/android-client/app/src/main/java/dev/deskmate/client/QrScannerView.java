package dev.deskmate.client;

import android.animation.ValueAnimator;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.SurfaceTexture;
import android.graphics.Typeface;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.params.StreamConfigurationMap;
import android.media.Image;
import android.media.ImageReader;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Size;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.Surface;
import android.view.TextureView;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.LinearInterpolator;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.nio.ByteBuffer;
import java.util.Arrays;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Pure Android Framework Camera2 + TextureView + ImageReader QR scanner overlay
 * backed by the zero-dependency C++20 QR decoder (NativeBridge.decodeQrLuma).
 */
@SuppressLint("ViewConstructor")
final class QrScannerView extends FrameLayout {
    interface Callbacks {
        void onClose();
        void onSwitchToPasteUri();
        void onQrUriScanned(String rawUri, LanClientPolicy.ParsedPairingUri parsed);
    }

    private final Activity activity;
    private final StudioDrawables.Palette palette;
    private final Callbacks callbacks;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());

    private final TextureView textureView;
    private final ScannerMaskView maskView;
    private final LinearLayout topBar;
    private final LinearLayout bottomBar;
    private final LinearLayout flashBtn;
    private final TextView flashText;
    private LinearLayout statusPill;
    private final TextView statusText;

    private final Object cameraLock = new Object();
    private HandlerThread camThread;
    private Handler camHandler;
    private CameraDevice cameraDevice;
    private CameraCaptureSession captureSession;
    private ImageReader imageReader;
    private Surface previewSurface;
    private Size previewSize = new Size(1280, 720);
    private Size analysisSize = new Size(1280, 720);
    private int sensorOrientation = 90;
    private boolean hasFlashUnit;
    private boolean torchOn;

    private final AtomicBoolean closed = new AtomicBoolean(false);
    private final AtomicBoolean decoding = new AtomicBoolean(false);
    private final AtomicBoolean solved = new AtomicBoolean(false);
    private long lastDecodeAttemptMs;
    private long lastInvalidNoticeMs;
    private byte[] reusableLuma;

    private int safeLeft;
    private int safeTop;
    private int safeRight;
    private int safeBottom;

    private final Runnable hideStatusPillTask = () -> {
        if (statusPill != null) {
            statusPill.setVisibility(GONE);
        }
    };

    QrScannerView(Activity activity, StudioDrawables.Palette palette, Callbacks callbacks) {
        super(activity);
        this.activity = activity;
        this.palette = palette;
        this.callbacks = callbacks;

        setBackgroundColor(0xFF0D0D0F);
        setClickable(true);
        setFocusable(true);

        textureView = new TextureView(activity);
        textureView.setSurfaceTextureListener(new TextureView.SurfaceTextureListener() {
            @Override
            public void onSurfaceTextureAvailable(SurfaceTexture surface, int width, int height) {
                configurePreviewTransform(width, height);
                openCamera();
            }

            @Override
            public void onSurfaceTextureSizeChanged(SurfaceTexture surface, int width, int height) {
                configurePreviewTransform(width, height);
            }

            @Override
            public boolean onSurfaceTextureDestroyed(SurfaceTexture surface) {
                teardownCameraSession();
                return true;
            }

            @Override
            public void onSurfaceTextureUpdated(SurfaceTexture surface) {}
        });
        addView(textureView, new LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        maskView = new ScannerMaskView(activity, palette.accent);
        addView(maskView, new LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // Top bar: Back circle button + Title/Subtitle
        topBar = new LinearLayout(activity);
        topBar.setOrientation(LinearLayout.HORIZONTAL);
        topBar.setGravity(Gravity.CENTER_VERTICAL);

        final View backBtn = HomeSection.makeCircleIconButton(
            activity, palette, 40f, 18f,
            0x731B1C22, 0x33FFFFFF, 0.8f,
            VectorGlyphDrawable.Glyph.BACK, Color.WHITE, "关闭扫码",
            () -> {
                close();
                callbacks.onClose();
            });
        topBar.addView(backBtn);

        final LinearLayout titleCol = new LinearLayout(activity);
        titleCol.setOrientation(LinearLayout.VERTICAL);
        titleCol.setGravity(Gravity.CENTER_HORIZONTAL);
        final TextView titleTv = new TextView(activity);
        titleTv.setText("扫码配对");
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 17f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(Color.WHITE);
        titleCol.addView(titleTv);

        final TextView subTv = new TextView(activity);
        subTv.setText("对准电脑端桌伴二维码");
        subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        subTv.setTextColor(0xCCFFFFFF);
        titleCol.addView(subTv);

        topBar.addView(titleCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final View rightSpacer = new View(activity);
        topBar.addView(rightSpacer, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 40f), UiModels.dp(activity, 40f)));

        addView(topBar, new LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP));

        // Warning / feedback pill (below center)
        statusPill = new LinearLayout(activity);
        statusPill.setOrientation(LinearLayout.HORIZONTAL);
        statusPill.setGravity(Gravity.CENTER_VERTICAL);
        statusPill.setVisibility(GONE);
        statusPill.setPadding(
            UiModels.dp(activity, 14f), UiModels.dp(activity, 8f),
            UiModels.dp(activity, 14f), UiModels.dp(activity, 8f));
        statusPill.setBackground(StudioDrawables.pill(
            activity, 0xCC1B1C22, 0x33FFFFFF, 0.8f));

        final View warnDot = new View(activity);
        warnDot.setBackground(StudioDrawables.circleDot(0xFFFFC35C));
        final LinearLayout.LayoutParams wDotLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 7f), UiModels.dp(activity, 7f));
        wDotLp.rightMargin = UiModels.dp(activity, 8f);
        statusPill.addView(warnDot, wDotLp);

        statusText = new TextView(activity);
        statusText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        statusText.setTextColor(Color.WHITE);
        statusPill.addView(statusText);

        final LayoutParams pillLp = new LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        pillLp.bottomMargin = UiModels.dp(activity, 108f);
        addView(statusPill, pillLp);

        // Bottom dual capsule controls: [手电筒] + [粘贴配对链接]
        bottomBar = new LinearLayout(activity);
        bottomBar.setOrientation(LinearLayout.HORIZONTAL);
        bottomBar.setGravity(Gravity.CENTER);

        flashBtn = makeOverlayCapsule(
            activity, VectorGlyphDrawable.Glyph.FLASHLIGHT, "手电筒");
        flashText = (TextView) flashBtn.getChildAt(1);
        flashBtn.setOnClickListener(v -> toggleTorch());
        final LinearLayout.LayoutParams fLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 44f));
        fLp.rightMargin = UiModels.dp(activity, 14f);
        bottomBar.addView(flashBtn, fLp);

        final LinearLayout pasteBtn = makeOverlayCapsule(
            activity, VectorGlyphDrawable.Glyph.COPY, "粘贴配对链接");
        pasteBtn.setOnClickListener(v -> {
            close();
            callbacks.onSwitchToPasteUri();
        });
        bottomBar.addView(pasteBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 44f)));

        addView(bottomBar, new LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM));

        applyBarPadding();
    }

    private LinearLayout makeOverlayCapsule(Context ctx, VectorGlyphDrawable.Glyph glyph, String label) {
        final LinearLayout pill = new LinearLayout(ctx);
        pill.setOrientation(LinearLayout.HORIZONTAL);
        pill.setGravity(Gravity.CENTER_VERTICAL);
        pill.setClickable(true);
        pill.setFocusable(true);
        pill.setPadding(
            UiModels.dp(ctx, 18f), 0,
            UiModels.dp(ctx, 18f), 0);
        pill.setBackground(StudioDrawables.pill(ctx, 0xB31B1C22, 0x33FFFFFF, 0.8f));

        final ImageView icon = UiIcons.glyphImage(ctx, glyph, Color.WHITE, 16f);
        final int px = UiModels.dp(ctx, 16f);
        final LinearLayout.LayoutParams iLp = new LinearLayout.LayoutParams(px, px);
        iLp.rightMargin = UiModels.dp(ctx, 7f);
        pill.addView(icon, iLp);

        final TextView tv = new TextView(ctx);
        tv.setText(label);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(Color.WHITE);
        pill.addView(tv);
        UiModels.attachPressScale(pill);
        return pill;
    }

    void applySafeInsets(int left, int top, int right, int bottom) {
        this.safeLeft = left;
        this.safeTop = top;
        this.safeRight = right;
        this.safeBottom = bottom;
        applyBarPadding();
    }

    private void applyBarPadding() {
        final int hPad = UiModels.dp(activity, 18f);
        if (topBar != null) {
            topBar.setPadding(
                safeLeft + hPad,
                Math.max(safeTop + UiModels.dp(activity, 10f), UiModels.dp(activity, 18f)),
                safeRight + hPad,
                UiModels.dp(activity, 10f));
        }
        if (bottomBar != null) {
            bottomBar.setPadding(
                safeLeft + hPad,
                UiModels.dp(activity, 10f),
                safeRight + hPad,
                Math.max(safeBottom + UiModels.dp(activity, 20f), UiModels.dp(activity, 28f)));
        }
    }

    void start() {
        closed.set(false);
        solved.set(false);
        decoding.set(false);
        torchOn = false;
        if (camThread == null) {
            camThread = new HandlerThread("DeskMateQrCam");
            camThread.start();
            synchronized (cameraLock) {
                camHandler = new Handler(camThread.getLooper());
            }
        }
        maskView.startScanAnimation();
        if (textureView.isAvailable()) {
            configurePreviewTransform(textureView.getWidth(), textureView.getHeight());
            openCamera();
        }
    }

    void close() {
        if (!closed.compareAndSet(false, true)) {
            return;
        }
        mainHandler.removeCallbacks(hideStatusPillTask);
        maskView.stopScanAnimation();
        closeCameraResources();
        if (camThread != null) {
            camThread.quitSafely();
            camThread = null;
            synchronized (cameraLock) {
                camHandler = null;
            }
        }
    }

    private void teardownCameraSession() {
        final Handler h;
        synchronized (cameraLock) {
            h = camHandler;
        }
        if (h != null && Looper.myLooper() != h.getLooper()) {
            h.post(this::closeCameraResources);
        } else {
            closeCameraResources();
        }
    }

    private void closeCameraResources() {
        synchronized (cameraLock) {
            if (captureSession != null) {
                try {
                    captureSession.stopRepeating();
                } catch (Throwable ignored) {
                }
                try {
                    captureSession.close();
                } catch (Throwable ignored) {
                }
                captureSession = null;
            }
            if (cameraDevice != null) {
                try {
                    cameraDevice.close();
                } catch (Throwable ignored) {
                }
                cameraDevice = null;
            }
            if (imageReader != null) {
                try {
                    imageReader.close();
                } catch (Throwable ignored) {
                }
                imageReader = null;
            }
            if (previewSurface != null) {
                try {
                    previewSurface.release();
                } catch (Throwable ignored) {
                }
                previewSurface = null;
            }
        }
    }

    @SuppressLint("MissingPermission")
    private void openCamera() {
        if (closed.get() || cameraDevice != null || camHandler == null) {
            return;
        }
        final CameraManager cm = (CameraManager) activity.getSystemService(Context.CAMERA_SERVICE);
        if (cm == null) {
            showHint("当前设备相机不可用，可改用粘贴配对链接");
            return;
        }
        try {
            String targetId = null;
            for (String id : cm.getCameraIdList()) {
                final CameraCharacteristics ch = cm.getCameraCharacteristics(id);
                final Integer facing = ch.get(CameraCharacteristics.LENS_FACING);
                if (facing != null && facing == CameraCharacteristics.LENS_FACING_BACK) {
                    targetId = id;
                    break;
                }
                if (targetId == null) {
                    targetId = id;
                }
            }
            if (targetId == null) {
                showHint("未检测到可用摄像头，请使用粘贴配对链接");
                return;
            }
            final CameraCharacteristics ch = cm.getCameraCharacteristics(targetId);
            final Integer orient = ch.get(CameraCharacteristics.SENSOR_ORIENTATION);
            sensorOrientation = orient != null ? orient : 90;
            final Boolean flash = ch.get(CameraCharacteristics.FLASH_INFO_AVAILABLE);
            hasFlashUnit = Boolean.TRUE.equals(flash);
            mainHandler.post(() -> {
                if (flashBtn != null) {
                    flashBtn.setVisibility(hasFlashUnit ? VISIBLE : GONE);
                }
            });

            final StreamConfigurationMap map =
                ch.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            if (map != null) {
                final Size[] texSizes = map.getOutputSizes(SurfaceTexture.class);
                if (texSizes != null && texSizes.length > 0) {
                    previewSize = chooseBestSize(texSizes, 1280, 720);
                }
                final Size[] yuvSizes = map.getOutputSizes(android.graphics.ImageFormat.YUV_420_888);
                if (yuvSizes != null && yuvSizes.length > 0) {
                    analysisSize = chooseBestSize(yuvSizes, 1280, 720);
                }
            }
            mainHandler.post(() -> {
                if (textureView.isAvailable()) {
                    configurePreviewTransform(textureView.getWidth(), textureView.getHeight());
                }
            });

            cm.openCamera(targetId, new CameraDevice.StateCallback() {
                @Override
                public void onOpened(CameraDevice camera) {
                    synchronized (cameraLock) {
                        if (closed.get()) {
                            camera.close();
                            return;
                        }
                        cameraDevice = camera;
                    }
                    startPreviewSession();
                }

                @Override
                public void onDisconnected(CameraDevice camera) {
                    synchronized (cameraLock) {
                        camera.close();
                        if (cameraDevice == camera) {
                            cameraDevice = null;
                        }
                    }
                }

                @Override
                public void onError(CameraDevice camera, int error) {
                    synchronized (cameraLock) {
                        camera.close();
                        if (cameraDevice == camera) {
                            cameraDevice = null;
                        }
                    }
                    mainHandler.post(() -> showHint("相机打开失败，可改用粘贴配对链接"));
                }
            }, camHandler);
        } catch (CameraAccessException | SecurityException ex) {
            showHint("无法访问相机，可改用粘贴配对链接");
        }
    }

    private void startPreviewSession() {
        if (closed.get() || !textureView.isAvailable()) {
            return;
        }
        final Handler handlerRef;
        final CameraDevice deviceRef;
        synchronized (cameraLock) {
            handlerRef = camHandler;
            deviceRef = cameraDevice;
        }
        if (deviceRef == null || handlerRef == null) {
            return;
        }
        final SurfaceTexture st = textureView.getSurfaceTexture();
        if (st == null) {
            return;
        }
        st.setDefaultBufferSize(previewSize.getWidth(), previewSize.getHeight());
        final Surface localPreviewSurface;
        final ImageReader localReader;
        synchronized (cameraLock) {
            if (closed.get() || cameraDevice != deviceRef) {
                return;
            }
            if (previewSurface != null) {
                try {
                    previewSurface.release();
                } catch (Throwable ignored) {
                }
                previewSurface = null;
            }
            if (imageReader != null) {
                try {
                    imageReader.close();
                } catch (Throwable ignored) {
                }
                imageReader = null;
            }
            previewSurface = new Surface(st);
            localPreviewSurface = previewSurface;
            imageReader = ImageReader.newInstance(
                analysisSize.getWidth(), analysisSize.getHeight(),
                android.graphics.ImageFormat.YUV_420_888, 2);
            imageReader.setOnImageAvailableListener(this::onAnalysisImage, handlerRef);
            localReader = imageReader;
        }

        try {
            final CaptureRequest.Builder builder =
                deviceRef.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
            builder.addTarget(localPreviewSurface);
            builder.addTarget(localReader.getSurface());
            builder.set(CaptureRequest.CONTROL_AF_MODE,
                CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE);
            builder.set(CaptureRequest.CONTROL_AE_MODE,
                CaptureRequest.CONTROL_AE_MODE_ON);

            deviceRef.createCaptureSession(
                Arrays.asList(localPreviewSurface, localReader.getSurface()),
                new CameraCaptureSession.StateCallback() {
                    @Override
                    public void onConfigured(CameraCaptureSession session) {
                        synchronized (cameraLock) {
                            if (closed.get() || cameraDevice != deviceRef) {
                                session.close();
                                return;
                            }
                            captureSession = session;
                        }
                        applyRepeatingRequest(builder);
                    }

                    @Override
                    public void onConfigureFailed(CameraCaptureSession session) {
                        mainHandler.post(() -> showHint("相机预览初始化失败，可改用粘贴配对链接"));
                    }
                }, handlerRef);
        } catch (CameraAccessException ex) {
            mainHandler.post(() -> showHint("相机预览启动失败，可改用粘贴配对链接"));
        }
    }

    private void applyRepeatingRequest(CaptureRequest.Builder builder) {
        final CameraCaptureSession sessionRef;
        final Handler handlerRef;
        synchronized (cameraLock) {
            if (closed.get()) {
                return;
            }
            sessionRef = captureSession;
            handlerRef = camHandler;
        }
        if (sessionRef == null) {
            return;
        }
        try {
            if (hasFlashUnit) {
                builder.set(CaptureRequest.FLASH_MODE,
                    torchOn ? CaptureRequest.FLASH_MODE_TORCH : CaptureRequest.FLASH_MODE_OFF);
            }
            sessionRef.setRepeatingRequest(builder.build(), null, handlerRef);
        } catch (Throwable ignored) {
        }
    }

    private void toggleTorch() {
        final Handler handlerRef;
        synchronized (cameraLock) {
            if (!hasFlashUnit || cameraDevice == null || captureSession == null || camHandler == null) {
                return;
            }
            handlerRef = camHandler;
        }
        torchOn = !torchOn;
        flashText.setText(torchOn ? "关闭手电筒" : "手电筒");
        flashBtn.setBackground(StudioDrawables.pill(
            activity,
            torchOn ? palette.accent : 0xB31B1C22,
            torchOn ? palette.accent : 0x33FFFFFF,
            0.8f));
        flashText.setTextColor(torchOn ? palette.accentFg : Color.WHITE);
        final ImageView icon = (ImageView) flashBtn.getChildAt(0);
        UiIcons.tint(icon, torchOn ? palette.accentFg : Color.WHITE);

        handlerRef.post(() -> {
            final CameraDevice deviceRef;
            final ImageReader readerRef;
            final Surface surfaceRef;
            synchronized (cameraLock) {
                if (closed.get() || cameraDevice == null || imageReader == null || previewSurface == null) {
                    return;
                }
                deviceRef = cameraDevice;
                readerRef = imageReader;
                surfaceRef = previewSurface;
            }
            try {
                final CaptureRequest.Builder builder =
                    deviceRef.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
                builder.addTarget(surfaceRef);
                builder.addTarget(readerRef.getSurface());
                builder.set(CaptureRequest.CONTROL_AF_MODE,
                    CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE);
                applyRepeatingRequest(builder);
            } catch (Throwable ignored) {
            }
        });
    }

    private void onAnalysisImage(ImageReader reader) {
        Image image = null;
        try {
            image = reader.acquireLatestImage();
            if (image == null || closed.get() || solved.get()) {
                return;
            }
            final long now = SystemClock.uptimeMillis();
            if (now - lastDecodeAttemptMs < 110L || !decoding.compareAndSet(false, true)) {
                return;
            }
            lastDecodeAttemptMs = now;

            final int w = image.getWidth();
            final int h = image.getHeight();
            final Image.Plane yPlane = image.getPlanes()[0];
            final ByteBuffer buf = yPlane.getBuffer();
            final int rowStride = yPlane.getRowStride();
            final int pixelStride = yPlane.getPixelStride();

            final int targetStride;
            if (pixelStride == 1 && rowStride >= w) {
                final int needed = (h - 1) * rowStride + w;
                if (reusableLuma == null || reusableLuma.length < needed) {
                    reusableLuma = new byte[needed];
                }
                buf.rewind();
                final int avail = Math.min(needed, buf.remaining());
                buf.get(reusableLuma, 0, avail);
                targetStride = rowStride;
            } else {
                final int needed = w * h;
                if (reusableLuma == null || reusableLuma.length < needed) {
                    reusableLuma = new byte[needed];
                }
                buf.rewind();
                for (int row = 0; row < h; row++) {
                    final int rowBase = row * rowStride;
                    for (int col = 0; col < w; col++) {
                        reusableLuma[row * w + col] = buf.get(rowBase + col * pixelStride);
                    }
                }
                targetStride = w;
            }

            image.close();
            image = null;

            final String decoded = NativeBridge.decodeQrLuma(reusableLuma, w, h, targetStride);
            if (decoded != null && !decoded.isEmpty() && !closed.get()) {
                final LanClientPolicy.ParsedPairingUri parsed =
                    LanClientPolicy.parsePairingUri(decoded, false);
                if (parsed.valid) {
                    if (solved.compareAndSet(false, true)) {
                        mainHandler.post(() -> {
                            performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                            close();
                            callbacks.onQrUriScanned(decoded, parsed);
                        });
                        return;
                    }
                } else if (now - lastInvalidNoticeMs > 2000L) {
                    lastInvalidNoticeMs = now;
                    final String msg = decoded.startsWith("deskmate://pair?")
                        ? parsed.error
                        : "请扫描桌伴电脑端显示的配对二维码";
                    mainHandler.post(() -> showHint(msg));
                }
            }
            decoding.set(false);
        } catch (Throwable ignored) {
            decoding.set(false);
        } finally {
            if (image != null) {
                try {
                    image.close();
                } catch (Throwable ignored) {
                }
            }
        }
    }

    private void showHint(String message) {
        if (closed.get() || statusPill == null || statusText == null) {
            return;
        }
        statusText.setText(message);
        statusPill.setVisibility(VISIBLE);
        mainHandler.removeCallbacks(hideStatusPillTask);
        mainHandler.postDelayed(hideStatusPillTask, 2200L);
    }

    private static Size chooseBestSize(Size[] choices, int targetW, int targetH) {
        Size best = choices[0];
        int bestScore = Integer.MAX_VALUE;
        for (Size s : choices) {
            final int w = s.getWidth();
            final int h = s.getHeight();
            if (w < 640 || h < 480) {
                continue;
            }
            final int score = Math.abs(w - targetW) + Math.abs(h - targetH);
            if (score < bestScore) {
                bestScore = score;
                best = s;
            }
        }
        return best;
    }

    @SuppressWarnings("deprecation")
    private void configurePreviewTransform(int viewWidth, int viewHeight) {
        if (viewWidth <= 0 || viewHeight <= 0 || !textureView.isAvailable()) {
            return;
        }
        final int rotation = activity.getWindowManager().getDefaultDisplay().getRotation();
        final Matrix matrix = new Matrix();
        final RectF viewRect = new RectF(0f, 0f, viewWidth, viewHeight);
        final float cx = viewRect.centerX();
        final float cy = viewRect.centerY();

        final int bufW = previewSize.getWidth();
        final int bufH = previewSize.getHeight();
        // Relative rotation between display & camera sensor
        final int displayDeg;
        switch (rotation) {
            case Surface.ROTATION_90: displayDeg = 90; break;
            case Surface.ROTATION_180: displayDeg = 180; break;
            case Surface.ROTATION_270: displayDeg = 270; break;
            default: displayDeg = 0; break;
        }

        if (rotation == Surface.ROTATION_90 || rotation == Surface.ROTATION_270) {
            final RectF bufferRect = new RectF(0f, 0f, bufH, bufW);
            bufferRect.offset(cx - bufferRect.centerX(), cy - bufferRect.centerY());
            matrix.setRectToRect(viewRect, bufferRect, Matrix.ScaleToFit.FILL);
            final float scale = Math.max(
                (float) viewHeight / bufH,
                (float) viewWidth / bufW);
            matrix.postScale(scale, scale, cx, cy);
            matrix.postRotate(90f * (rotation - 2), cx, cy);
        } else {
            // Portrait or 180: sensor is typically 90deg landscape, so rotated buffer is bufH x bufW
            final boolean swap = (sensorOrientation == 90 || sensorOrientation == 270);
            final float effW = swap ? bufH : bufW;
            final float effH = swap ? bufW : bufH;
            final float scale = Math.max(viewWidth / effW, viewHeight / effH);
            matrix.setScale(scale * effW / viewWidth, scale * effH / viewHeight, cx, cy);
            if (displayDeg == 180) {
                matrix.postRotate(180f, cx, cy);
            }
        }
        textureView.setTransform(matrix);
    }

    private static final class ScannerMaskView extends View {
        private final int accentColor;
        private final Paint scrimPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint borderPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint cornerPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint laserPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path scrimPath = new Path();
        private final RectF boxRect = new RectF();
        private ValueAnimator scanAnim;
        private float scanFraction = 0.5f;

        ScannerMaskView(Context ctx, int accentColor) {
            super(ctx);
            this.accentColor = accentColor;
            scrimPaint.setColor(0x8C000000);
            scrimPaint.setStyle(Paint.Style.FILL);

            borderPaint.setColor(0x38FFFFFF);
            borderPaint.setStyle(Paint.Style.STROKE);
            borderPaint.setStrokeWidth(UiModels.dp(ctx, 1f));

            cornerPaint.setColor(accentColor);
            cornerPaint.setStyle(Paint.Style.STROKE);
            cornerPaint.setStrokeCap(Paint.Cap.ROUND);
            cornerPaint.setStrokeJoin(Paint.Join.ROUND);
            cornerPaint.setStrokeWidth(UiModels.dp(ctx, 3.5f));

            laserPaint.setStyle(Paint.Style.FILL);
        }

        void startScanAnimation() {
            stopScanAnimation();
            if (!UiModels.areAnimationsEnabled(getContext())) {
                scanFraction = 0.5f;
                invalidate();
                return;
            }
            scanAnim = ValueAnimator.ofFloat(0.08f, 0.92f);
            scanAnim.setDuration(2200L);
            scanAnim.setRepeatCount(ValueAnimator.INFINITE);
            scanAnim.setRepeatMode(ValueAnimator.REVERSE);
            scanAnim.setInterpolator(new LinearInterpolator());
            scanAnim.addUpdateListener(a -> {
                scanFraction = (float) a.getAnimatedValue();
                invalidate();
            });
            scanAnim.start();
        }

        void stopScanAnimation() {
            if (scanAnim != null) {
                scanAnim.cancel();
                scanAnim = null;
            }
        }

        @Override
        protected void onDetachedFromWindow() {
            stopScanAnimation();
            super.onDetachedFromWindow();
        }

        @Override
        protected void onDraw(Canvas canvas) {
            final int w = getWidth();
            final int h = getHeight();
            if (w <= 0 || h <= 0) {
                return;
            }
            final float minDim = Math.min(w, h);
            final float minBox = UiModels.dp(getContext(), 220f);
            final float maxBox = UiModels.dp(getContext(), 300f);
            final float boxSize = Math.max(minBox, Math.min(maxBox, minDim * 0.62f));
            final float radius = UiModels.dp(getContext(), 20f);
            final float left = (w - boxSize) * 0.5f;
            final float top = (h - boxSize) * 0.5f;
            boxRect.set(left, top, left + boxSize, top + boxSize);

            scrimPath.reset();
            scrimPath.setFillType(Path.FillType.EVEN_ODD);
            scrimPath.addRect(0f, 0f, w, h, Path.Direction.CW);
            scrimPath.addRoundRect(boxRect, radius, radius, Path.Direction.CW);
            canvas.drawPath(scrimPath, scrimPaint);

            canvas.drawRoundRect(boxRect, radius, radius, borderPaint);

            // Draw 4 rounded-corner accent brackets
            final float arm = UiModels.dp(getContext(), 24f);
            final float r = radius;
            final float right = boxRect.right;
            final float bottom = boxRect.bottom;
            // Top-left
            canvas.drawArc(left, top, left + 2f * r, top + 2f * r, 180f, 90f, false, cornerPaint);
            canvas.drawLine(left + r, top, left + arm, top, cornerPaint);
            canvas.drawLine(left, top + r, left, top + arm, cornerPaint);
            // Top-right
            canvas.drawArc(right - 2f * r, top, right, top + 2f * r, 270f, 90f, false, cornerPaint);
            canvas.drawLine(right - arm, top, right - r, top, cornerPaint);
            canvas.drawLine(right, top + r, right, top + arm, cornerPaint);
            // Bottom-right
            canvas.drawArc(right - 2f * r, bottom - 2f * r, right, bottom, 0f, 90f, false, cornerPaint);
            canvas.drawLine(right - arm, bottom, right - r, bottom, cornerPaint);
            canvas.drawLine(right, bottom - arm, right, bottom - r, cornerPaint);
            // Bottom-left
            canvas.drawArc(left, bottom - 2f * r, left + 2f * r, bottom, 90f, 90f, false, cornerPaint);
            canvas.drawLine(left + r, bottom, left + arm, bottom, cornerPaint);
            canvas.drawLine(left, bottom - arm, left, bottom - r, cornerPaint);

            // Scan line
            final float padX = UiModels.dp(getContext(), 16f);
            final float lineY = top + boxSize * scanFraction;
            final int edgeAlpha = ThemeTokens.withAlpha(accentColor, 0x00);
            final int midAlpha = ThemeTokens.withAlpha(accentColor, 0xE6);
            laserPaint.setShader(new LinearGradient(
                left + padX, lineY, right - padX, lineY,
                new int[] { edgeAlpha, midAlpha, edgeAlpha },
                new float[] { 0f, 0.5f, 1f },
                Shader.TileMode.CLAMP));
            final float lineHalfH = UiModels.dp(getContext(), 1.3f);
            canvas.drawRoundRect(
                left + padX, lineY - lineHalfH,
                right - padX, lineY + lineHalfH,
                lineHalfH, lineHalfH, laserPaint);
        }
    }
}
