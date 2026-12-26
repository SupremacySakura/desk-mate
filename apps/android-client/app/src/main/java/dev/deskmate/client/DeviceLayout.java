package dev.deskmate.client;

import android.app.Activity;
import android.content.Context;
import android.content.pm.ActivityInfo;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.Rect;
import android.os.Build;
import android.util.DisplayMetrics;
import android.view.Display;
import android.view.DisplayCutout;
import android.view.RoundedCorner;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowMetrics;

import java.util.List;

/**
 * Responsive device classification, orientation policy, and safe-area helpers
 * mirroring HarmonyOS DeviceLayout.ets.
 */
final class DeviceLayout {
    static final String SAFE_AREA_AUTO = "auto";
    static final String SAFE_AREA_SYMMETRIC = "symmetric";
    static final String SAFE_AREA_FULLSCREEN = "fullscreen";

    static final String ORIENTATION_LANDSCAPE = "landscape";
    static final String ORIENTATION_PORTRAIT = "portrait";
    static final String ORIENTATION_AUTO = "auto";

    private static final float DEFAULT_PHONE_CORNER_RADIUS_DP = 28f;
    private static final float MIN_PHONE_CORNER_RADIUS_DP = 24f;
    private static final float MAX_PHONE_CORNER_RADIUS_DP = 56f;

    static final class SafeInsets {
        final int top;
        final int bottom;
        final int left;
        final int right;

        SafeInsets(int top, int bottom, int left, int right) {
            this.top = top;
            this.bottom = bottom;
            this.left = left;
            this.right = right;
        }
    }

    static final class DisplayViewport {
        final int leftPx;
        final int topPx;
        final int widthPx;
        final int heightPx;
        final int safeLeftPx;
        final int safeRightPx;
        final int safeTopPx;
        final int safeBottomPx;

        DisplayViewport(int leftPx, int topPx, int widthPx, int heightPx,
                        int safeLeftPx, int safeRightPx, int safeTopPx, int safeBottomPx) {
            this.leftPx = leftPx;
            this.topPx = topPx;
            this.widthPx = widthPx;
            this.heightPx = heightPx;
            this.safeLeftPx = safeLeftPx;
            this.safeRightPx = safeRightPx;
            this.safeTopPx = safeTopPx;
            this.safeBottomPx = safeBottomPx;
        }
    }

    static final class DisplayMetricsPx {
        final int widthPx;
        final int heightPx;
        final int refreshHz;

        DisplayMetricsPx(int widthPx, int heightPx, int refreshHz) {
            this.widthPx = widthPx;
            this.heightPx = heightPx;
            this.refreshHz = refreshHz;
        }
    }

    private DeviceLayout() {}

    static String normalizeSafeAreaMode(String value) {
        if (SAFE_AREA_SYMMETRIC.equals(value) || SAFE_AREA_FULLSCREEN.equals(value)) {
            return value;
        }
        return SAFE_AREA_AUTO;
    }

    static String normalizeOrientationMode(String value) {
        if (ORIENTATION_PORTRAIT.equals(value) || ORIENTATION_AUTO.equals(value)) {
            return value;
        }
        return ORIENTATION_LANDSCAPE;
    }

    static boolean isDarkMode(Context context) {
        final int nightMode = context.getResources().getConfiguration().uiMode
            & Configuration.UI_MODE_NIGHT_MASK;
        return nightMode == Configuration.UI_MODE_NIGHT_YES;
    }

    static boolean isPhoneDevice(Context context) {
        final Configuration config = context.getResources().getConfiguration();
        return config.smallestScreenWidthDp < 600;
    }

    static boolean isCompactLayout(Activity activity) {
        return windowWidthDp(activity) < 600f;
    }

    static float safeDensity(Context context) {
        final float d = context.getResources().getDisplayMetrics().density;
        return d > 0f ? d : 3f;
    }

    static float windowWidthDp(Activity activity) {
        final float density = activity.getResources().getDisplayMetrics().density;
        if (density <= 0f) {
            return activity.getResources().getConfiguration().screenWidthDp;
        }
        if (Build.VERSION.SDK_INT >= 30) {
            final WindowMetrics metrics = activity.getWindowManager().getCurrentWindowMetrics();
            final Rect bounds = metrics.getBounds();
            if (bounds.width() > 0) {
                return bounds.width() / density;
            }
        }
        final DisplayMetrics dm = new DisplayMetrics();
        @SuppressWarnings("deprecation")
        final Display display = activity.getWindowManager().getDefaultDisplay();
        if (display != null) {
            @SuppressWarnings("deprecation")
            final Runnable ignore = () -> display.getMetrics(dm);
            ignore.run();
            if (dm.widthPixels > 0) {
                return dm.widthPixels / density;
            }
        }
        return activity.getResources().getConfiguration().screenWidthDp;
    }

    static int preferredOrientationForPage(boolean isPhone, boolean inDisplay, String orientationMode) {
        return preferredOrientationForPage(isPhone, inDisplay, orientationMode, false);
    }

    static int preferredOrientationForPage(boolean isPhone, boolean inDisplay,
                                           String orientationMode, boolean inKeyboard) {
        return preferredOrientationForPage(isPhone, inDisplay, orientationMode, inKeyboard, false);
    }

    static int preferredOrientationForPage(boolean isPhone, boolean inDisplay,
                                           String orientationMode, boolean inKeyboard,
                                           boolean inDrawingTablet) {
        return preferredOrientationForPage(isPhone, inDisplay, orientationMode, inKeyboard,
            inDrawingTablet, false);
    }

    static int preferredOrientationForPage(boolean isPhone, boolean inDisplay,
                                           String orientationMode, boolean inKeyboard,
                                           boolean inDrawingTablet, boolean inVibeMode) {
        if (inKeyboard) {
            return (isPhone && inVibeMode)
                ? ActivityInfo.SCREEN_ORIENTATION_SENSOR_PORTRAIT
                : ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE;
        }
        if (inDrawingTablet) {
            return isPhone
                ? ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
                : ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED;
        }
        if (!inDisplay) {
            return isPhone
                ? ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
                : ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED;
        }
        final String normalized = normalizeOrientationMode(orientationMode);
        if (ORIENTATION_PORTRAIT.equals(normalized)) {
            return ActivityInfo.SCREEN_ORIENTATION_SENSOR_PORTRAIT;
        }
        if (ORIENTATION_AUTO.equals(normalized)) {
            return ActivityInfo.SCREEN_ORIENTATION_FULL_USER;
        }
        return ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE;
    }

    static int preferredOrientationForPage(boolean isPhone, boolean inDisplay) {
        return preferredOrientationForPage(isPhone, inDisplay, ORIENTATION_LANDSCAPE, false);
    }

    static SafeInsets readSafeInsets(WindowInsets insets) {
        if (insets == null) {
            return new SafeInsets(0, 0, 0, 0);
        }
        if (Build.VERSION.SDK_INT >= 30) {
            final Insets sys = insets.getInsetsIgnoringVisibility(
                WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            return new SafeInsets(
                Math.max(0, sys.top),
                Math.max(0, sys.bottom),
                Math.max(0, sys.left),
                Math.max(0, sys.right));
        }
        @SuppressWarnings("deprecation")
        int top = Math.max(0, insets.getSystemWindowInsetTop());
        @SuppressWarnings("deprecation")
        int bottom = Math.max(0, insets.getSystemWindowInsetBottom());
        @SuppressWarnings("deprecation")
        int left = Math.max(0, insets.getSystemWindowInsetLeft());
        @SuppressWarnings("deprecation")
        int right = Math.max(0, insets.getSystemWindowInsetRight());
        if (Build.VERSION.SDK_INT >= 28) {
            final DisplayCutout cutout = insets.getDisplayCutout();
            if (cutout != null) {
                top = Math.max(top, cutout.getSafeInsetTop());
                bottom = Math.max(bottom, cutout.getSafeInsetBottom());
                left = Math.max(left, cutout.getSafeInsetLeft());
                right = Math.max(right, cutout.getSafeInsetRight());
            }
        }
        return new SafeInsets(top, bottom, left, right);
    }

    static SafeInsets readCutoutInsets(WindowInsets insets) {
        if (insets == null) {
            return new SafeInsets(0, 0, 0, 0);
        }
        if (Build.VERSION.SDK_INT >= 30) {
            final Insets cut = insets.getInsetsIgnoringVisibility(WindowInsets.Type.displayCutout());
            return new SafeInsets(
                Math.max(0, cut.top),
                Math.max(0, cut.bottom),
                Math.max(0, cut.left),
                Math.max(0, cut.right));
        }
        if (Build.VERSION.SDK_INT >= 28) {
            final DisplayCutout cutout = insets.getDisplayCutout();
            if (cutout != null) {
                return new SafeInsets(
                    Math.max(0, cutout.getSafeInsetTop()),
                    Math.max(0, cutout.getSafeInsetBottom()),
                    Math.max(0, cutout.getSafeInsetLeft()),
                    Math.max(0, cutout.getSafeInsetRight()));
            }
        }
        return new SafeInsets(0, 0, 0, 0);
    }

    static int readRoundedCornerRadiusPx(Activity activity, WindowInsets insets, boolean isPhone) {
        if (!isPhone) {
            return 0;
        }
        final float density = safeDensity(activity);
        int maxRadiusPx = 0;
        if (Build.VERSION.SDK_INT >= 31) {
            final int[] positions = {
                RoundedCorner.POSITION_TOP_LEFT,
                RoundedCorner.POSITION_TOP_RIGHT,
                RoundedCorner.POSITION_BOTTOM_RIGHT,
                RoundedCorner.POSITION_BOTTOM_LEFT
            };
            if (insets != null) {
                for (int pos : positions) {
                    final RoundedCorner corner = insets.getRoundedCorner(pos);
                    if (corner != null && corner.getRadius() > maxRadiusPx) {
                        maxRadiusPx = corner.getRadius();
                    }
                }
            }
            if (maxRadiusPx <= 0) {
                final Display display = activity.getDisplay();
                if (display != null) {
                    for (int pos : positions) {
                        final RoundedCorner corner = display.getRoundedCorner(pos);
                        if (corner != null && corner.getRadius() > maxRadiusPx) {
                            maxRadiusPx = corner.getRadius();
                        }
                    }
                }
            }
        }
        if (maxRadiusPx > 0) {
            final int minPx = Math.round(MIN_PHONE_CORNER_RADIUS_DP * density);
            final int maxPx = Math.round(MAX_PHONE_CORNER_RADIUS_DP * density);
            return Math.min(maxPx, Math.max(minPx, maxRadiusPx));
        }
        return Math.round(DEFAULT_PHONE_CORNER_RADIUS_DP * density);
    }

    private static int[] parseResolutionDimensions(String resolution) {
        if (resolution == null || resolution.isEmpty()) {
            return new int[] { 0, 0 };
        }
        final int atIndex = resolution.indexOf('@');
        final String dimsPart = atIndex >= 0 ? resolution.substring(0, atIndex) : resolution;
        final int xIndex = dimsPart.indexOf('x');
        if (xIndex <= 0 || xIndex + 1 >= dimsPart.length()) {
            return new int[] { 0, 0 };
        }
        try {
            final int w = Integer.parseInt(dimsPart.substring(0, xIndex).trim());
            final int h = Integer.parseInt(dimsPart.substring(xIndex + 1).trim());
            if (w > 0 && h > 0) {
                return new int[] { w, h };
            }
        } catch (NumberFormatException ignored) {
            // Ignore malformed resolution strings.
        }
        return new int[] { 0, 0 };
    }

    static DisplayViewport computeDisplayViewport(
        int windowWidthPx,
        int windowHeightPx,
        SafeInsets cutoutPx,
        int cornerRadiusPx,
        float density,
        boolean isPhone,
        String mode,
        String activeResolution
    ) {
        final int safeWinW = Math.max(1, windowWidthPx);
        final int safeWinH = Math.max(1, windowHeightPx);
        final float safeDens = density > 0f ? density : 3f;
        final SafeInsets cut = cutoutPx != null ? cutoutPx : new SafeInsets(0, 0, 0, 0);
        final String normalizedMode = normalizeSafeAreaMode(mode);

        final boolean isPortraitViewport = safeWinH > safeWinW;
        final int pad4Px = Math.round(4f * safeDens);
        final int pad2Px = Math.round(2f * safeDens);
        final int cornerSafePx = isPhone ? Math.round(cornerRadiusPx * 1.05f) + pad2Px : 0;

        int safeLeft = Math.max(
            cut.left > 0 ? cut.left + (isPortraitViewport ? pad2Px : pad4Px) : 0,
            isPortraitViewport ? 0 : cornerSafePx);
        int safeRight = Math.max(
            cut.right > 0 ? cut.right + (isPortraitViewport ? pad2Px : pad4Px) : 0,
            isPortraitViewport ? 0 : cornerSafePx);
        int safeTop = Math.max(
            cut.top > 0 ? cut.top + (isPortraitViewport ? pad4Px : pad2Px) : 0,
            isPortraitViewport ? cornerSafePx : 0);
        int safeBottom = Math.max(
            cut.bottom > 0 ? cut.bottom + (isPortraitViewport ? pad4Px : pad2Px) : 0,
            isPortraitViewport ? cornerSafePx : 0);

        if (SAFE_AREA_SYMMETRIC.equals(normalizedMode)) {
            final int horiz = Math.max(safeLeft, safeRight);
            final int vert = Math.max(safeTop, safeBottom);
            safeLeft = horiz;
            safeRight = horiz;
            safeTop = vert;
            safeBottom = vert;
        }

        final int hudSafeLeft = safeLeft;
        final int hudSafeRight = safeRight;
        final int hudSafeTop = safeTop;
        final int hudSafeBottom = safeBottom;

        if (SAFE_AREA_FULLSCREEN.equals(normalizedMode)) {
            safeLeft = 0;
            safeRight = 0;
            safeTop = 0;
            safeBottom = 0;
        }

        // Clamp total insets so we never invert or collapse the viewport on tiny split windows.
        final int minViewportPx = Math.round(120f * safeDens);
        final int maxHoriz = Math.max(0, safeWinW - minViewportPx);
        if (safeLeft + safeRight > maxHoriz && safeLeft + safeRight > 0) {
            final double scale = (double) maxHoriz / (double) (safeLeft + safeRight);
            safeLeft = (int) Math.floor(safeLeft * scale);
            safeRight = (int) Math.floor(safeRight * scale);
        }
        final int maxVert = Math.max(0, safeWinH - minViewportPx);
        if (safeTop + safeBottom > maxVert && safeTop + safeBottom > 0) {
            final double scale = (double) maxVert / (double) (safeTop + safeBottom);
            safeTop = (int) Math.floor(safeTop * scale);
            safeBottom = (int) Math.floor(safeBottom * scale);
        }

        final int availW = Math.max(1, safeWinW - safeLeft - safeRight);
        final int availH = Math.max(1, safeWinH - safeTop - safeBottom);

        final int[] parsedDims = parseResolutionDimensions(activeResolution);
        final int streamW = parsedDims[0];
        final int streamH = parsedDims[1];

        int viewW = availW;
        int viewH = availH;
        int leftPx = safeLeft;
        int topPx = safeTop;

        if (streamW > 0 && streamH > 0) {
            final double streamAspect = (double) streamW / (double) streamH;
            final double availAspect = (double) availW / (double) availH;
            final double aspectDiffRatio = Math.abs(availAspect - streamAspect) / streamAspect;
            if (aspectDiffRatio > 0.018) {
                if (streamAspect > availAspect) {
                    viewW = availW;
                    viewH = Math.max(1, (int) Math.round(availW / streamAspect));
                    leftPx = safeLeft;
                    topPx = safeTop + (availH - viewH) / 2;
                } else {
                    viewH = availH;
                    viewW = Math.max(1, (int) Math.round(availH * streamAspect));
                    leftPx = safeLeft + (availW - viewW) / 2;
                    topPx = safeTop;
                }
            }
        }

        return new DisplayViewport(
            leftPx,
            topPx,
            Math.max(1, viewW),
            Math.max(1, viewH),
            hudSafeLeft,
            hudSafeRight,
            hudSafeTop,
            hudSafeBottom);
    }

    @SuppressWarnings("deprecation")
    static DisplayMetricsPx computeDisplayMetricsPx(
        Activity activity,
        WindowInsets insets,
        boolean isPhone,
        String mode,
        int refreshHz,
        boolean targetPortrait
    ) {
        int rawW = 0;
        int rawH = 0;
        if (Build.VERSION.SDK_INT >= 30) {
            final Rect bounds = activity.getWindowManager().getMaximumWindowMetrics().getBounds();
            rawW = bounds.width();
            rawH = bounds.height();
        } else {
            final Display display = activity.getWindowManager().getDefaultDisplay();
            if (display != null) {
                final DisplayMetrics dm = new DisplayMetrics();
                display.getRealMetrics(dm);
                rawW = dm.widthPixels;
                rawH = dm.heightPixels;
            }
        }
        if (rawW <= 0 || rawH <= 0) {
            final DisplayMetrics dm = activity.getResources().getDisplayMetrics();
            rawW = Math.max(640, dm.widthPixels);
            rawH = Math.max(480, dm.heightPixels);
        }

        final int longEdge = Math.max(rawW, rawH);
        final int shortEdge = Math.min(rawW, rawH);
        final int targetW = targetPortrait ? shortEdge : longEdge;
        final int targetH = targetPortrait ? longEdge : shortEdge;
        final int minW = targetPortrait ? 480 : 640;
        final int minH = targetPortrait ? 640 : 480;
        final int safeRefreshHz = refreshHz > 0 ? refreshHz : 60;
        final String normalizedMode = normalizeSafeAreaMode(mode);

        if (SAFE_AREA_FULLSCREEN.equals(normalizedMode)) {
            return new DisplayMetricsPx(
                Math.max(minW, targetW & ~1),
                Math.max(minH, targetH & ~1),
                safeRefreshHz);
        }

        final float density = safeDensity(activity);
        final int cornerRadiusPx = isPhone ? readRoundedCornerRadiusPx(activity, insets, true) : 0;
        final int cornerSafePx = isPhone ? Math.round(cornerRadiusPx * 1.05f + 2f * density) : 0;

        int curLeft = 0;
        int curRight = 0;
        int curTop = 0;
        int curBottom = 0;

        if (Build.VERSION.SDK_INT >= 28) {
            DisplayCutout cutout = insets != null ? insets.getDisplayCutout() : null;
            if (cutout == null && Build.VERSION.SDK_INT >= 29) {
                final Display display = Build.VERSION.SDK_INT >= 30
                    ? activity.getDisplay()
                    : activity.getWindowManager().getDefaultDisplay();
                if (display != null) {
                    cutout = display.getCutout();
                }
            }
            if (cutout != null) {
                final List<Rect> rects = cutout.getBoundingRects();
                if (rects != null && !rects.isEmpty()) {
                    for (final Rect r : rects) {
                        if (r.width() <= 0 || r.height() <= 0) {
                            continue;
                        }
                        final int distTop = Math.max(0, r.top);
                        final int distBottom = Math.max(0, rawH - r.bottom);
                        final int distLeft = Math.max(0, r.left);
                        final int distRight = Math.max(0, rawW - r.right);
                        final int minDist = Math.min(
                            Math.min(distTop, distBottom),
                            Math.min(distLeft, distRight));
                        if (minDist == distTop) {
                            curTop = Math.max(curTop, r.bottom);
                        } else if (minDist == distBottom) {
                            curBottom = Math.max(curBottom, rawH - r.top);
                        } else if (minDist == distLeft) {
                            curLeft = Math.max(curLeft, r.right);
                        } else {
                            curRight = Math.max(curRight, rawW - r.left);
                        }
                    }
                } else {
                    curTop = Math.max(curTop, cutout.getSafeInsetTop());
                    curBottom = Math.max(curBottom, cutout.getSafeInsetBottom());
                    curLeft = Math.max(curLeft, cutout.getSafeInsetLeft());
                    curRight = Math.max(curRight, cutout.getSafeInsetRight());
                }
                if (Build.VERSION.SDK_INT >= 30) {
                    final Insets wf = cutout.getWaterfallInsets();
                    curLeft = Math.max(curLeft, wf.left);
                    curRight = Math.max(curRight, wf.right);
                    curTop = Math.max(curTop, wf.top);
                    curBottom = Math.max(curBottom, wf.bottom);
                }
            }
        }

        final boolean isCurrentlyPortrait = rawW < rawH;
        final int pad4Px = Math.round(4f * density);
        final int pad2Px = Math.round(2f * density);
        int leftPx;
        int rightPx;
        int topPx;
        int bottomPx;
        if (targetPortrait) {
            final int cutLeftPx = isCurrentlyPortrait ? curLeft : curBottom;
            final int cutRightPx = isCurrentlyPortrait ? curRight : curTop;
            final int cutTopPx = isCurrentlyPortrait ? curTop : curLeft;
            final int cutBottomPx = isCurrentlyPortrait ? curBottom : curRight;
            leftPx = cutLeftPx > 0 ? cutLeftPx + pad2Px : 0;
            rightPx = cutRightPx > 0 ? cutRightPx + pad2Px : 0;
            topPx = Math.max(cutTopPx > 0 ? cutTopPx + pad4Px : 0, cornerSafePx);
            bottomPx = Math.max(cutBottomPx > 0 ? cutBottomPx + pad4Px : 0, cornerSafePx);
        } else {
            final int cutLeftPx = isCurrentlyPortrait ? curTop : curLeft;
            final int cutRightPx = isCurrentlyPortrait ? curBottom : curRight;
            final int cutTopPx = isCurrentlyPortrait ? curLeft : curTop;
            final int cutBottomPx = isCurrentlyPortrait ? curRight : curBottom;
            leftPx = Math.max(cutLeftPx > 0 ? cutLeftPx + pad4Px : 0, cornerSafePx);
            rightPx = Math.max(cutRightPx > 0 ? cutRightPx + pad4Px : 0, cornerSafePx);
            topPx = cutTopPx > 0 ? cutTopPx + pad2Px : 0;
            bottomPx = cutBottomPx > 0 ? cutBottomPx + pad2Px : 0;
        }

        if (SAFE_AREA_SYMMETRIC.equals(normalizedMode)) {
            final int horizPx = Math.max(leftPx, rightPx);
            final int vertPx = Math.max(topPx, bottomPx);
            leftPx = horizPx;
            rightPx = horizPx;
            topPx = vertPx;
            bottomPx = vertPx;
        }

        final int widthPx = Math.max(minW, (targetW - leftPx - rightPx) & ~7);
        final int heightPx = Math.max(minH, (targetH - topPx - bottomPx) & ~7);
        return new DisplayMetricsPx(widthPx, heightPx, safeRefreshHz);
    }

    static DisplayMetricsPx computeLandscapeDisplayMetricsPx(
        Activity activity,
        WindowInsets insets,
        boolean isPhone,
        String mode,
        int refreshHz
    ) {
        return computeDisplayMetricsPx(activity, insets, isPhone, mode, refreshHz, false);
    }

    static void applyWindowPresentation(Activity activity, boolean isPhone, boolean inDisplay) {
        applyWindowPresentation(activity, isPhone, inDisplay, ORIENTATION_LANDSCAPE, false);
    }

    static void applyWindowPresentation(Activity activity, boolean isPhone,
                                        boolean inDisplay, String orientationMode) {
        applyWindowPresentation(activity, isPhone, inDisplay, orientationMode, false);
    }

    static void applyWindowPresentation(Activity activity, boolean isPhone,
                                        boolean inDisplay, String orientationMode,
                                        boolean inKeyboard) {
        applyWindowPresentation(activity, isPhone, inDisplay, orientationMode, inKeyboard, false);
    }

    @SuppressWarnings("deprecation")
    static void applyWindowPresentation(Activity activity, boolean isPhone,
                                        boolean inDisplay, String orientationMode,
                                        boolean inKeyboard, boolean inDrawingTablet) {
        applyWindowPresentation(activity, isPhone, inDisplay, orientationMode,
            inKeyboard, inDrawingTablet, false);
    }

    static void applyWindowPresentation(Activity activity, boolean isPhone,
                                        boolean inDisplay, String orientationMode,
                                        boolean inKeyboard, boolean inDrawingTablet,
                                        boolean inVibeMode) {
        final Window window = activity.getWindow();
        if (window == null) {
            return;
        }
        final boolean immersive = inDisplay || inKeyboard || inDrawingTablet;
        final int immersiveBarColor = inDrawingTablet
            ? 0xFF07090D
            : (inKeyboard ? StudioDrawables.palette(activity).canvas : Color.BLACK);
        final StudioDrawables.Palette p = StudioDrawables.palette(activity);
        if (Build.VERSION.SDK_INT >= 30) {
            window.setDecorFitsSystemWindows(false);
            final WindowInsetsController controller = window.getInsetsController();
            if (controller != null) {
                if (immersive) {
                    controller.hide(WindowInsets.Type.systemBars());
                    controller.setSystemBarsBehavior(
                        WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                    controller.setSystemBarsAppearance(0,
                        WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS
                            | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS);
                    window.setStatusBarColor(immersiveBarColor);
                    window.setNavigationBarColor(immersiveBarColor);
                } else {
                    controller.show(WindowInsets.Type.systemBars());
                    final int lightAppearance = p.dark
                        ? 0
                        : (WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS
                            | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS);
                    controller.setSystemBarsAppearance(
                        lightAppearance,
                        WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS
                            | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS);
                    window.setStatusBarColor(p.canvas);
                    window.setNavigationBarColor(p.canvas);
                }
            }
        } else {
            final View decor = window.getDecorView();
            if (immersive) {
                decor.setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
                window.setStatusBarColor(immersiveBarColor);
                window.setNavigationBarColor(immersiveBarColor);
            } else {
                int flags = View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                    | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION;
                if (!p.dark) {
                    flags |= View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR;
                    if (Build.VERSION.SDK_INT >= 26) {
                        flags |= View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR;
                    }
                }
                decor.setSystemUiVisibility(flags);
                window.setStatusBarColor(p.canvas);
                window.setNavigationBarColor(p.canvas);
            }
        }

        final int targetOrientation = preferredOrientationForPage(
            isPhone, inDisplay, orientationMode, inKeyboard, inDrawingTablet, inVibeMode);
        if (activity.getRequestedOrientation() != targetOrientation) {
            activity.setRequestedOrientation(targetOrientation);
        }
    }

    static int dp(Context context, float value) {
        final float density = context.getResources().getDisplayMetrics().density;
        return Math.round(value * (density > 0f ? density : 1f));
    }
}
