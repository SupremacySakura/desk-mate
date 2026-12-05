package dev.deskmate.client;

import android.animation.ValueAnimator;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Build;
import android.provider.Settings;
import android.text.TextUtils;
import android.transition.AutoTransition;
import android.transition.TransitionManager;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.DecelerateInterpolator;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.json.JSONObject;

/**
 * Shared UI models, option tables, snapshot parser, and lightweight layout
 * helpers used by MainActivity and its section controllers.
 */
final class UiModels {
    enum Page {
        HOME,
        SETTINGS,
        DIAGNOSTICS,
        DISPLAY
    }

    enum SettingsCategory {
        VIDEO("视频"),
        DISPLAY("显示"),
        PERF("性能与调试");

        final String title;

        SettingsCategory(String title) {
            this.title = title;
        }
    }

    static final String[] SAFE_AREA_VALUES = {
        DeviceLayout.SAFE_AREA_AUTO,
        DeviceLayout.SAFE_AREA_SYMMETRIC,
        DeviceLayout.SAFE_AREA_FULLSCREEN
    };
    static final String[] SAFE_AREA_TITLES = { "自动避让", "对称居中", "全屏铺满" };
    static final String[] SAFE_AREA_SUBTITLES = { "避开挖孔与四角", "左右对称留边", "无安全区内缩" };

    static final String[] ORIENTATION_VALUES = {
        DeviceLayout.ORIENTATION_LANDSCAPE,
        DeviceLayout.ORIENTATION_PORTRAIT,
        DeviceLayout.ORIENTATION_AUTO
    };
    static final String[] ORIENTATION_TITLES = { "横屏", "竖屏", "自动旋转" };

    static final String[] CODEC_VALUES = { "auto", "hevc", "h264" };
    static final String[] CODEC_TITLES = { "自动", "HEVC", "H.264" };
    static final String[] CODEC_SUBTITLES = { "优先 HEVC", "H.265", "AVC" };

    static final String[] RESOLUTION_VALUES = {
        "auto", "1280x720", "1920x1080", "1920x1200",
        "2560x1440", "2560x1600", "2160x1440", "custom"
    };
    static final int[] RESOLUTION_WIDTHS = {
        0, 1280, 1920, 1920, 2560, 2560, 2160, 0
    };
    static final int[] RESOLUTION_HEIGHTS = {
        0, 720, 1080, 1200, 1440, 1600, 1440, 0
    };
    static final String[] RESOLUTION_TITLES = {
        "自适应", "1280×720", "1920×1080", "1920×1200",
        "2560×1440", "2560×1600", "2160×1440", "自定义"
    };
    static final String[] RESOLUTION_SUBTITLES = {
        "跟随屏幕", "720p · 16:9", "1080p · 16:9", "1200p · 16:10",
        "2K · 16:9", "2.5K · 16:10", "3:2 高清", "手动输入"
    };

    static final int[] REFRESH_VALUES = { 0, 60, 5994, 90, 120, 11988, 144 };
    static final String[] REFRESH_TITLES = {
        "自动", "60 Hz", "59.94 Hz", "90 Hz", "120 Hz", "119.88 Hz", "144 Hz"
    };
    static final String[] REFRESH_SUBTITLES = {
        "跟随屏幕", "标准", "NTSC", "流畅", "高刷", "高刷 NTSC", "极速"
    };

    static final class EngineSnapshot {
        String session = "idle";
        String failure = "";
        String profile = "";
        String codec = "";
        String resolution = "";
        String preferredCodec = "auto";
        int preferredRefreshHz;
        String preferredRefreshLabel = "自动";
        String preferredResolution = "auto";
        String displayResolution = "";
        int displayRefreshHz;
        long rxBytes;
        String surface = "none";
        long framesReceived;
        long framesDropped;
        long decoderRendered;
        long decoderSubmitted;
        long decoderDropped;
        long decoderErrors;
        double decoderPushMaxGapMs;
        double decoderOutMinGapMs;
        double decoderOutAvgGapMs;
        double decoderOutMaxGapMs;
        long decoderFrames5s;
        double decodeAvgMs = -1.0;
        double linkRttMs = -1.0;
        long inputSent;
        long inputRejected;
        String error = "";
    }

    private UiModels() {}

    static EngineSnapshot parseEngine(String json) {
        if (json == null || json.isEmpty() || "{}".equals(json)) {
            return null;
        }
        try {
            final JSONObject obj = new JSONObject(json);
            final EngineSnapshot snap = new EngineSnapshot();
            snap.session = obj.optString("session", obj.optString("state", "idle"));
            snap.failure = obj.optString("failure", "");
            snap.profile = obj.optString("profile", "");
            snap.codec = obj.optString("codec", "");
            snap.resolution = obj.optString("resolution", "");
            snap.preferredCodec = obj.optString("preferredCodec", "auto");
            snap.preferredRefreshHz = obj.optInt("preferredRefreshHz", 0);
            snap.preferredRefreshLabel = obj.optString("preferredRefreshLabel", "自动");
            snap.preferredResolution = obj.optString("preferredResolution", "auto");
            snap.displayResolution = obj.optString("displayResolution", "");
            snap.displayRefreshHz = obj.optInt("displayRefreshHz", 0);
            snap.rxBytes = obj.optLong("rxBytes", obj.optLong("rx", 0L));
            snap.surface = obj.optString("surface", "none");
            snap.framesReceived = obj.optLong("framesReceived", 0L);
            snap.framesDropped = obj.optLong("framesDropped", 0L);
            snap.decoderRendered = obj.optLong("decoderRendered", 0L);
            snap.decoderSubmitted = obj.optLong("decoderSubmitted", 0L);
            snap.decoderDropped = obj.optLong("decoderDropped", 0L);
            snap.decoderErrors = obj.optLong("decoderErrors", 0L);
            snap.decoderPushMaxGapMs = obj.optDouble("decoderPushMaxGapMs", 0.0);
            snap.decoderOutMinGapMs = obj.optDouble("decoderOutMinGapMs", 0.0);
            snap.decoderOutAvgGapMs = obj.optDouble("decoderOutAvgGapMs", 0.0);
            snap.decoderOutMaxGapMs = obj.optDouble("decoderOutMaxGapMs", 0.0);
            snap.decoderFrames5s = obj.optLong("decoderFrames5s", 0L);
            snap.decodeAvgMs = obj.optDouble("decodeAvgMs", -1.0);
            snap.linkRttMs = obj.optDouble("linkRttMs", -1.0);
            snap.inputSent = obj.optLong("inputSent", obj.optLong("input", 0L));
            snap.inputRejected = obj.optLong("inputRejected", 0L);
            snap.error = obj.optString("error", "");
            return snap;
        } catch (Exception ignored) {
            return null;
        }
    }

    static String normalizeCodec(String value) {
        if ("hevc".equals(value) || "h264".equals(value)) {
            return value;
        }
        return "auto";
    }

    static String codecDisplayName(String value) {
        if ("hevc".equals(value)) {
            return "HEVC (H.265)";
        }
        if ("h264".equals(value)) {
            return "H.264 (AVC)";
        }
        return "自动（优先 HEVC）";
    }

    static int normalizeRefreshHz(int encodedHz) {
        for (int candidate : REFRESH_VALUES) {
            if (candidate == encodedHz) {
                return encodedHz;
            }
        }
        return 0;
    }

    static String refreshDisplayName(int encodedHz) {
        for (int i = 0; i < REFRESH_VALUES.length; i++) {
            if (REFRESH_VALUES[i] == encodedHz) {
                return REFRESH_TITLES[i];
            }
        }
        return "自动";
    }

    static String normalizeResolutionKey(String value) {
        if (value != null) {
            for (String candidate : RESOLUTION_VALUES) {
                if (candidate.equals(value)) {
                    return candidate;
                }
            }
        }
        return "auto";
    }

    static int clampCustomWidth(int value) {
        final int clamped = Math.min(3840, Math.max(640, value));
        return clamped & ~1;
    }

    static int clampCustomHeight(int value) {
        final int clamped = Math.min(2160, Math.max(480, value));
        return clamped & ~1;
    }

    static int[] resolveTargetResolutionDims(String preferredResolution, int customWidth, int customHeight) {
        return resolveTargetResolutionDims(preferredResolution, customWidth, customHeight, false);
    }

    static int[] resolveTargetResolutionDims(String preferredResolution, int customWidth, int customHeight, boolean portrait) {
        final String key = normalizeResolutionKey(preferredResolution);
        if ("auto".equals(key)) {
            return new int[] { 0, 0 };
        }
        int landW = 0;
        int landH = 0;
        if ("custom".equals(key)) {
            landW = clampCustomWidth(Math.max(customWidth, customHeight));
            landH = clampCustomHeight(Math.min(customWidth, customHeight));
        } else {
            for (int i = 0; i < RESOLUTION_VALUES.length; i++) {
                if (RESOLUTION_VALUES[i].equals(key)) {
                    landW = RESOLUTION_WIDTHS[i];
                    landH = RESOLUTION_HEIGHTS[i];
                    break;
                }
            }
        }
        if (landW <= 0 || landH <= 0) {
            return new int[] { 0, 0 };
        }
        return portrait ? new int[] { landH, landW } : new int[] { landW, landH };
    }

    static String resolutionDisplayName(String preferredResolution, int customWidth, int customHeight) {
        final String key = normalizeResolutionKey(preferredResolution);
        if ("auto".equals(key)) {
            return "自适应（跟随屏幕）";
        }
        if ("custom".equals(key)) {
            final int[] dims = resolveTargetResolutionDims(preferredResolution, customWidth, customHeight);
            return "自定义（" + dims[0] + "×" + dims[1] + "）";
        }
        for (int i = 0; i < RESOLUTION_VALUES.length; i++) {
            if (RESOLUTION_VALUES[i].equals(key)) {
                return RESOLUTION_TITLES[i];
            }
        }
        return "自适应";
    }

    static float parseNegotiatedRefreshHz(String resolution) {
        if (resolution == null) {
            return 0.0f;
        }
        final int at = resolution.lastIndexOf('@');
        if (at < 0 || at + 1 >= resolution.length()) {
            return 0.0f;
        }
        try {
            final float hz = Float.parseFloat(resolution.substring(at + 1).trim());
            return hz > 0.0f ? hz : 0.0f;
        } catch (NumberFormatException ignored) {
            return 0.0f;
        }
    }

    static void setTextIfChanged(TextView view, String text) {
        if (view != null && !TextUtils.equals(view.getText(), text)) {
            view.setText(text);
        }
    }

    static int dp(Context context, float value) {
        return DeviceLayout.dp(context, value);
    }

    static LinearLayout.LayoutParams bottomMarginLp(Context context, float dpVal) {
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(context, dpVal);
        return lp;
    }

    static LinearLayout.LayoutParams rightMarginLp(Context context, float dpVal) {
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.rightMargin = dp(context, dpVal);
        return lp;
    }

    static View makeHairlineDivider(Context context, int color, float strokeDp) {
        final View divider = new View(context);
        divider.setBackgroundColor(color);
        divider.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, Math.max(1, dp(context, strokeDp))));
        return divider;
    }

    static boolean areAnimationsEnabled(Context context) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            return ValueAnimator.areAnimatorsEnabled();
        }
        try {
            return Settings.Global.getFloat(
                context.getContentResolver(), Settings.Global.ANIMATOR_DURATION_SCALE, 1f) > 0f;
        } catch (Throwable ignored) {
            return true;
        }
    }

    @SuppressLint("ClickableViewAccessibility")
    static void attachPressScale(View view) {
        view.setOnTouchListener((v, event) -> {
            if (!areAnimationsEnabled(v.getContext())) {
                return false;
            }
            final int action = event.getActionMasked();
            if (action == MotionEvent.ACTION_DOWN) {
                v.animate().scaleX(0.97f).scaleY(0.97f)
                    .setDuration(90L)
                    .setInterpolator(new DecelerateInterpolator())
                    .start();
            } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                v.animate().scaleX(1f).scaleY(1f)
                    .setDuration(140L)
                    .setInterpolator(new DecelerateInterpolator())
                    .start();
            }
            return false;
        });
    }

    static void beginGentleTransition(ViewGroup container) {
        if (container == null || !areAnimationsEnabled(container.getContext())) {
            return;
        }
        final AutoTransition transition = new AutoTransition();
        transition.setDuration(180L);
        transition.setInterpolator(new DecelerateInterpolator());
        TransitionManager.beginDelayedTransition(container, transition);
    }

    static TextView makePageHeader(Context context, StudioDrawables.Palette palette,
                                   String titleText, float titleSp) {
        final TextView title = new TextView(context);
        title.setText(titleText);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, titleSp);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setLetterSpacing(-0.02f);
        title.setTextColor(palette.ink);
        return title;
    }

    static View makePrimaryButton(Context context, StudioDrawables.Palette palette,
                                  String label, boolean fullWidth, Runnable onTap) {
        final LinearLayout btn = new LinearLayout(context);
        btn.setOrientation(LinearLayout.HORIZONTAL);
        btn.setGravity(Gravity.CENTER);
        btn.setBackground(StudioDrawables.primaryButton(context, palette));
        btn.setPadding(
            dp(context, fullWidth ? 18f : 22f), dp(context, fullWidth ? 12f : 10f),
            dp(context, fullWidth ? 18f : 22f), dp(context, fullWidth ? 12f : 10f));
        btn.setLayoutParams(new LinearLayout.LayoutParams(
            fullWidth ? ViewGroup.LayoutParams.MATCH_PARENT : ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT));

        final TextView tv = new TextView(context);
        tv.setText(label);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(palette.accentFg);
        btn.addView(tv, rightMarginLp(context, 8f));

        final ImageView arrow = UiIcons.decorativeImage(
            context, R.drawable.ic_quiet_chevron_right, palette.accentFg, 18f);
        arrow.setLayoutParams(new LinearLayout.LayoutParams(dp(context, 18f), dp(context, 18f)));
        btn.addView(arrow);

        attachPressScale(btn);
        btn.setOnClickListener(v -> onTap.run());
        return btn;
    }

    static View makeSmallActionButton(Context context, StudioDrawables.Palette palette,
                                      String label, boolean accentTone, Runnable onTap) {
        return makeSmallActionButton(context, palette, label, accentTone, 0, onTap);
    }

    static View makeSmallActionButton(Context context, StudioDrawables.Palette palette,
                                      String label, boolean accentTone, int leadingIconRes,
                                      Runnable onTap) {
        final TextView btn = new TextView(context);
        btn.setText(label);
        btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        btn.setTypeface(accentTone ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        btn.setTextColor(accentTone ? palette.accent : palette.ink);
        btn.setGravity(Gravity.CENTER);
        btn.setPadding(dp(context, 16f), 0, dp(context, 16f), 0);
        if (leadingIconRes != 0) {
            UiIcons.setLeadingCompoundIcon(
                btn, leadingIconRes, accentTone ? palette.accent : palette.ink, 18f, 6f);
        }
        btn.setBackground(StudioDrawables.card(
            context,
            accentTone ? palette.accentSoft : palette.subtle,
            Color.TRANSPARENT,
            12f, 0f));
        btn.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(context, 38f)));
        attachPressScale(btn);
        btn.setOnClickListener(v -> onTap.run());
        return btn;
    }

    static ImageView makeChevronView(Context context, StudioDrawables.Palette palette,
                                     boolean expanded) {
        final ImageView icon = UiIcons.decorativeImage(
            context,
            R.drawable.ic_quiet_chevron_right,
            palette.inkMuted,
            18f);
        icon.setRotation(expanded ? 90f : 0f);
        icon.setLayoutParams(new LinearLayout.LayoutParams(dp(context, 18f), dp(context, 18f)));
        return icon;
    }

    static void clampMaxWidth(Activity activity, LinearLayout view, int maxWidthDp) {
        final float widthDp = DeviceLayout.windowWidthDp(activity);
        if (widthDp > maxWidthDp) {
            final ViewGroup.LayoutParams lp = view.getLayoutParams();
            lp.width = dp(activity, maxWidthDp);
            view.setLayoutParams(lp);
        }
    }
}
