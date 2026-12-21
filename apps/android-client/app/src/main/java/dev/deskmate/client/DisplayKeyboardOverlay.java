package dev.deskmate.client;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Bottom-docked custom floating computer keyboard overlay for Display mode,
 * aligned 1:1 with HarmonyOS {@code DisplayKeyboardOverlay.ets}.
 *
 * - Overlays the display surface without squeezing or rescaling the canvas.
 * - Reuses {@link KeyboardPanelView} (multi-touch, modifier double-tap lock,
 *   Fn layer, IME switch key, haptics).
 * - Consumes all touches inside the deck (works even when canvas pen-only mode
 *   is active) while letting touches on the exposed canvas above pass through
 *   without auto-dismissing the keyboard.
 */
final class DisplayKeyboardOverlay extends FrameLayout {
    private static final int HID_USAGE_ESC = 0x29;

    interface Host {
        boolean isPortrait();
        boolean hapticsEnabled();
        void onClose();
    }

    private final long nativeHandle;
    private final boolean isPhone;
    private final Host host;

    private StudioDrawables.Palette palette;
    private boolean osLayoutIsMac = true;
    private boolean osLayoutPinnedByUser;
    private boolean includeFunctionRow;
    private boolean translucent = true;
    private boolean escPressed;

    private final LinearLayout deckContainer;
    private final LinearLayout toolbarRow;
    private final TextView escBtn;
    private final TextView fnRowBtn;
    private final TextView osLayoutBtn;
    private final TextView translucentBtn;
    private final TextView closeBtn;
    private final KeyboardPanelView keyboardPanel;

    private int padLeftPx;
    private int padRightPx;
    private int padBottomPx;

    @SuppressLint("ClickableViewAccessibility")
    DisplayKeyboardOverlay(Context context, long nativeHandle, boolean isPhone,
                           StudioDrawables.Palette palette, Host host) {
        super(context);
        this.nativeHandle = nativeHandle;
        this.isPhone = isPhone;
        this.palette = palette;
        this.host = host;

        this.padLeftPx = dp(14f);
        this.padRightPx = dp(14f);
        this.padBottomPx = dp(10f);

        setVisibility(GONE);
        setClipChildren(false);
        setClipToPadding(false);

        deckContainer = new LinearLayout(context);
        deckContainer.setOrientation(LinearLayout.VERTICAL);
        deckContainer.setPadding(padLeftPx, 0, padRightPx, padBottomPx);
        deckContainer.setClickable(true);
        deckContainer.setFocusable(false);
        deckContainer.setOnTouchListener((v, event) -> true);

        // Toolbar row (phone 34dp / tablet 38dp)
        toolbarRow = new LinearLayout(context);
        toolbarRow.setOrientation(LinearLayout.HORIZONTAL);
        toolbarRow.setGravity(Gravity.CENTER_VERTICAL);
        final int barPadH = dp(isPhone ? 6f : 8f);
        toolbarRow.setPadding(barPadH, 0, barPadH, 0);

        final int chipGap = dp(isPhone ? 5f : 7f);
        final int chipH = dp(isPhone ? 26f : 28f);

        escBtn = makeChip("Esc", isPhone ? 9f : 11f);
        escBtn.setContentDescription("发送 Esc 按键");
        escBtn.setOnTouchListener((v, event) -> handleEscTouch(event));
        toolbarRow.addView(escBtn, rightMarginLp(ViewGroup.LayoutParams.WRAP_CONTENT, chipH, chipGap));

        fnRowBtn = makeChip("F 键行", isPhone ? 8f : 10f);
        fnRowBtn.setOnClickListener(v -> toggleFunctionRow());
        toolbarRow.addView(fnRowBtn, rightMarginLp(ViewGroup.LayoutParams.WRAP_CONTENT, chipH, chipGap));

        osLayoutBtn = makeChip("Mac", isPhone ? 8f : 10f);
        osLayoutBtn.setOnClickListener(v -> toggleOsLayout());
        toolbarRow.addView(osLayoutBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, chipH));

        toolbarRow.addView(new View(context), new LinearLayout.LayoutParams(0, 1, 1f));

        translucentBtn = makeChip("半透明", isPhone ? 8f : 10f);
        translucentBtn.setOnClickListener(v -> toggleTranslucent());
        toolbarRow.addView(translucentBtn, rightMarginLp(ViewGroup.LayoutParams.WRAP_CONTENT, chipH, chipGap));

        closeBtn = makeChip("收起", isPhone ? 10f : 12f);
        closeBtn.setContentDescription("收起悬浮键盘");
        closeBtn.setOnClickListener(v -> host.onClose());
        toolbarRow.addView(closeBtn, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, chipH));

        final LinearLayout.LayoutParams barLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(isPhone ? 34f : 38f));
        barLp.bottomMargin = dp(isPhone ? 4f : 6f);
        deckContainer.addView(toolbarRow, barLp);

        // Embedded reusable Canvas keyboard panel
        keyboardPanel = new KeyboardPanelView(
            context, nativeHandle, isPhone, palette,
            new KeyboardPanelView.Input() {
                @Override public boolean isMacLayout() { return osLayoutIsMac; }
                @Override public boolean hapticsEnabled() { return host.hapticsEnabled(); }
                @Override public int touchBarModifiers() { return 0; }
                @Override public void onKeyDown(long nowMs) {}
                @Override public void onFnChanged(boolean active) {}
            },
            includeFunctionRow);
        keyboardPanel.setTranslucentSurface(translucent);
        deckContainer.addView(keyboardPanel, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(isPhone ? 210f : 280f)));

        addView(deckContainer, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM));

        addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or_, ob) -> {
            if ((b - t) != (ob - ot)) {
                applyKeyboardHeight();
            }
        });

        applyThemeAndLabels();
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        // Never consume touches outside deckContainer so the exposed canvas
        // above stays fully interactive and never auto-dismisses the keyboard.
        return false;
    }

    void syncHostOs(String hostOs, String handshakeHostOs) {
        if (osLayoutPinnedByUser) {
            return;
        }
        final boolean nextMac = DisplayKeyboardHelper.resolveDefaultOsLayoutIsMac(hostOs, handshakeHostOs);
        if (nextMac != osLayoutIsMac) {
            osLayoutIsMac = nextMac;
            keyboardPanel.setOsLayout(nextMac);
            applyThemeAndLabels();
        }
    }

    void setSafePadding(int leftPx, int rightPx, int bottomPx) {
        padLeftPx = Math.max(dp(14f), leftPx);
        padRightPx = Math.max(dp(14f), rightPx);
        padBottomPx = Math.max(dp(10f), bottomPx);
        deckContainer.setPadding(padLeftPx, 0, padRightPx, padBottomPx);
    }

    void updatePalette(StudioDrawables.Palette newPalette) {
        if (newPalette == null) {
            return;
        }
        palette = newPalette;
        keyboardPanel.updatePalette(newPalette);
        applyThemeAndLabels();
    }

    void applyKeyboardHeight() {
        final float density = getResources().getDisplayMetrics().density;
        final float containerHeightDp = (getHeight() > 0 && density > 0f)
            ? (getHeight() / density)
            : 0f;
        final int targetDp = DisplayKeyboardHelper.computeDisplayKeyboardHeightDp(
            containerHeightDp, isPhone, host.isPortrait(), includeFunctionRow);
        final ViewGroup.LayoutParams lp = keyboardPanel.getLayoutParams();
        final int targetPx = dp(targetDp);
        if (lp != null && lp.height != targetPx) {
            lp.height = targetPx;
            keyboardPanel.setLayoutParams(lp);
        }
    }

    void resetKeys() {
        escPressed = false;
        keyboardPanel.clearAllState();
        applyThemeAndLabels();
    }

    private void releaseAllKeysSafely() {
        escPressed = false;
        keyboardPanel.clearAllState();
        if (nativeHandle != 0L) {
            NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
                KeyboardLayout.HID_FLAG_RELEASE_ALL, 0f, 0f, 0f, 0f, 0);
        }
        applyThemeAndLabels();
    }

    private void sendEscKey(boolean down) {
        if (nativeHandle == 0L) {
            return;
        }
        final int flags = down ? KeyboardLayout.HID_FLAG_KEY_DOWN : 0;
        NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0, flags,
            0f, 0f, 0f, 0f, HID_USAGE_ESC);
    }

    private boolean handleEscTouch(MotionEvent event) {
        final int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) {
            if (!escPressed) {
                escPressed = true;
                sendEscKey(true);
                KeyboardLayout.triggerHaptic(getContext(), host.hapticsEnabled(), false);
                applyThemeAndLabels();
            }
            return true;
        }
        if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
            if (escPressed) {
                escPressed = false;
                sendEscKey(false);
                applyThemeAndLabels();
            }
            return true;
        }
        return true;
    }

    private void toggleFunctionRow() {
        releaseAllKeysSafely();
        includeFunctionRow = !includeFunctionRow;
        keyboardPanel.setIncludeFunctionRow(includeFunctionRow);
        applyKeyboardHeight();
        applyThemeAndLabels();
    }

    private void toggleOsLayout() {
        releaseAllKeysSafely();
        osLayoutPinnedByUser = true;
        osLayoutIsMac = !osLayoutIsMac;
        keyboardPanel.setOsLayout(osLayoutIsMac);
        applyThemeAndLabels();
    }

    private void toggleTranslucent() {
        translucent = !translucent;
        keyboardPanel.setTranslucentSurface(translucent);
        applyThemeAndLabels();
    }

    private void applyThemeAndLabels() {
        final int barFill = translucent
            ? StudioDrawables.withAlpha(palette.canvas, 0xB8)
            : palette.canvas;
        toolbarRow.setBackground(StudioDrawables.card(
            getContext(), barFill, palette.hairline, 12f, 0.8f));

        styleChip(escBtn, escPressed,
            translucent ? StudioDrawables.withAlpha(palette.surface, 0xCC) : palette.surface);

        fnRowBtn.setContentDescription(includeFunctionRow ? "隐藏 F 键行" : "显示 F 键行");
        styleChip(fnRowBtn, includeFunctionRow,
            translucent ? StudioDrawables.withAlpha(palette.subtle, 0xB8) : palette.subtle);

        osLayoutBtn.setText(osLayoutIsMac ? "Mac" : "Win");
        osLayoutBtn.setContentDescription(osLayoutIsMac
            ? "当前为 Mac 布局，点击切换为 Windows"
            : "当前为 Windows 布局，点击切换为 Mac");
        styleChip(osLayoutBtn, false,
            translucent ? StudioDrawables.withAlpha(palette.subtle, 0xB8) : palette.subtle);

        translucentBtn.setText(translucent ? "半透明" : "实色");
        translucentBtn.setContentDescription(translucent ? "切换为实色背景" : "切换为半透明背景");
        styleChip(translucentBtn, false,
            translucent ? StudioDrawables.withAlpha(palette.subtle, 0xB8) : palette.subtle);

        closeBtn.setTextColor(palette.accentFg);
        closeBtn.setBackground(StudioDrawables.card(
            getContext(), palette.accent, Color.TRANSPARENT, 8f, 0f));
    }

    private void styleChip(TextView chip, boolean active, int idleFill) {
        chip.setTextColor(active ? palette.accentFg : palette.ink);
        chip.setBackground(StudioDrawables.card(
            getContext(),
            active ? palette.accent : idleFill,
            active ? palette.accent : palette.hairline,
            8f, 0.8f));
    }

    private TextView makeChip(String text, float padHDp) {
        final TextView tv = new TextView(getContext());
        tv.setText(text);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 11f : 12f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setGravity(Gravity.CENTER);
        tv.setSingleLine(true);
        tv.setPadding(dp(padHDp), 0, dp(padHDp), 0);
        UiModels.attachPressScale(tv);
        return tv;
    }

    private LinearLayout.LayoutParams rightMarginLp(int w, int h, int marginPx) {
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(w, h);
        lp.rightMargin = marginPx;
        return lp;
    }

    private int dp(float value) {
        return UiModels.dp(getContext(), value);
    }
}
