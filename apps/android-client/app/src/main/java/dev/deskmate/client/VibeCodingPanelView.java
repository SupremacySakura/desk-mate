package dev.deskmate.client;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.DecelerateInterpolator;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import java.util.List;

/**
 * Vibe Coding Mode remote view:
 * - Phone Portrait 1-handed remote layout: top status + RMS waveform bar,
 *   profile chips, 8-slot AI action grid, core remote strip + vertical scroll
 *   rail, and dominant thumb-friendly PTT pad with directional swipe zones.
 * - Tablet Landscape 2-column studio workbench layout: left column with status
 *   + waveform, compact trackpad deck, core strip, and large PTT pad; right
 *   column with profile switcher and editable 8-slot AI action grid.
 *
 * Uses Quiet Squircle cards, Oink neutral light/dark palette, and outlined
 * vector/Canvas icons (zero emoji as UI icons).
 */
final class VibeCodingPanelView extends FrameLayout {
    interface Callbacks {
        void onSettingsChanged(VibeCodingModel.Settings settings);
        void onSetMicMuted(boolean muted);
        void onRequestOpenSettings(int slotIndex);
        void onTogglePhoneMic();
        float getLiveRmsLevel();
    }

    private static final long WAVEFORM_INTERVAL_MS = 48L;
    private static final float SWIPE_CANCEL_DP = 56f;
    private static final float SWIPE_LOCK_DP = 46f;
    private static final float SWIPE_SEND_DP = 56f;

    private final long nativeHandle;
    private final boolean isPhone;
    private final Callbacks callbacks;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final DecelerateInterpolator easeOut = new DecelerateInterpolator(2.2f);

    private StudioDrawables.Palette palette;
    private VibeCodingModel.Settings settings = VibeCodingModel.Settings.defaults();
    private final VibeCodingModel.ProfileAutoSwitcher autoSwitcher =
        new VibeCodingModel.ProfileAutoSwitcher();

    private boolean isWindowsHost;
    private boolean connected;
    private boolean micDriverUnavailable;
    private boolean micHostAck;
    private boolean micPermissionGranted;
    private boolean micStandbyActive;
    private boolean hapticsEnabled = true;
    private float trackpadSpeed = UiModels.DEFAULT_TRACKPAD_SPEED;
    private float trackpadScrollSpeed = UiModels.DEFAULT_TRACKPAD_SCROLL_SPEED;
    private boolean active;
    private Runnable pendingMacroEnter;

    private VibePttController.State pttState = VibePttController.State.IDLE;
    private VibePttController.SwipeZone swipeZone = VibePttController.SwipeZone.NORMAL;
    private final VibePttController pttController;

    // Reusable UI refs
    private LinearLayout rootLayout;
    private VibeWaveformView waveformView;
    private View micBadge;
    private MicGlyphView micBadgeIcon;
    private TextView micBadgeText;
    private TextView presetBadge;
    private TextView profileBadge;
    private LinearLayout profileChipRow;
    private LinearLayout actionGridHost;
    private FrameLayout pttDeckHost;
    private PttPadView pttPad;
    private LinearLayout lockedBar;
    private TrackpadPanelView compactTrackpad;

    private final Runnable waveformTick = new Runnable() {
        @Override
        public void run() {
            if (!active) return;
            final float level = callbacks.getLiveRmsLevel();
            final boolean live = pttState == VibePttController.State.HOLDING
                || pttState == VibePttController.State.LOCKED
                || pttState == VibePttController.State.TAIL_HOLD;
            if (waveformView != null) {
                waveformView.pushLevel(live ? level : 0f, live && isUsingPhoneMic());
            }
            handler.postDelayed(this, WAVEFORM_INTERVAL_MS);
        }
    };

    VibeCodingPanelView(Context context, long nativeHandle, boolean isPhone,
                        StudioDrawables.Palette palette, Callbacks callbacks) {
        super(context);
        this.nativeHandle = nativeHandle;
        this.isPhone = isPhone;
        this.palette = palette;
        this.callbacks = callbacks;

        this.pttController = new VibePttController(
            new VibePttController.Callback() {
                @Override
                public void onStateChanged(VibePttController.State state, VibePttController.SwipeZone zone) {
                    final boolean stateChanged = (pttState != state);
                    final boolean zoneChanged = (swipeZone != zone);
                    pttState = state;
                    swipeZone = zone;
                    if (stateChanged) {
                        if (state == VibePttController.State.HOLDING
                                || state == VibePttController.State.LOCKED) {
                            KeyboardLayout.triggerHaptic(getContext(), hapticsEnabled, true);
                        }
                    } else if (zoneChanged && zone != VibePttController.SwipeZone.NORMAL) {
                        KeyboardLayout.triggerHaptic(getContext(), hapticsEnabled, false);
                    }
                    refreshPttChrome();
                }

                @Override
                public void onSetMicMuted(boolean muted) {
                    callbacks.onSetMicMuted(muted);
                }

                @Override
                public void onKeyDown(int hidUsage, int modifiers) {
                    if (nativeHandle != 0L) {
                        NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
                            KeyboardLayout.HID_FLAG_KEY_DOWN | (modifiers & VibeCodingModel.MOD_ALL),
                            0f, 0f, 0f, 0f, hidUsage);
                    }
                }

                @Override
                public void onKeyUp(int hidUsage, int modifiers) {
                    if (nativeHandle != 0L) {
                        NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
                            (modifiers & VibeCodingModel.MOD_ALL),
                            0f, 0f, 0f, 0f, hidUsage);
                    }
                }

                @Override
                public void onReleaseAllKeys() {
                    if (nativeHandle != 0L) {
                        NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
                            KeyboardLayout.HID_FLAG_RELEASE_ALL, 0f, 0f, 0f, 0f, 0);
                    }
                }
            },
            (delayMs, task) -> {
                handler.postDelayed(task, delayMs);
                return () -> handler.removeCallbacks(task);
            });

        buildLayout();
        refreshAll();
    }

    void setSettings(VibeCodingModel.Settings next) {
        this.settings = next != null
            ? VibeCodingModel.parseSettings(VibeCodingModel.serializeSettings(next))
            : VibeCodingModel.Settings.defaults();
        refreshAll();
    }

    void updatePalette(StudioDrawables.Palette newPalette) {
        this.palette = newPalette;
        if (compactTrackpad != null) {
            compactTrackpad.updatePalette(palette);
        }
        buildLayout();
        refreshAll();
    }

    void updateSessionState(boolean connected,
                            boolean isWindowsHost,
                            boolean micDriverUnavailable,
                            boolean micHostAck,
                            boolean micPermissionGranted,
                            boolean micStandbyActive,
                            boolean hapticsEnabled,
                            float trackpadSpeed,
                            float trackpadScrollSpeed,
                            String foregroundAppId) {
        final boolean prevWin = this.isWindowsHost;
        final boolean prevUnavail = this.micDriverUnavailable;
        final boolean prevPerm = this.micPermissionGranted;
        final boolean prevStandby = this.micStandbyActive;
        final boolean prevConn = this.connected;
        final boolean prevAck = this.micHostAck;
        this.connected = connected;
        this.isWindowsHost = isWindowsHost;
        this.micDriverUnavailable = micDriverUnavailable;
        this.micHostAck = micHostAck;
        this.micPermissionGranted = micPermissionGranted;
        this.micStandbyActive = micStandbyActive;
        this.hapticsEnabled = hapticsEnabled;
        this.trackpadSpeed = trackpadSpeed;
        this.trackpadScrollSpeed = trackpadScrollSpeed;

        final String switched = autoSwitcher.update(
            foregroundAppId, settings, System.currentTimeMillis());
        if (switched != null && !switched.equals(settings.activeProfileId)) {
            settings.activeProfileId = switched;
            callbacks.onSettingsChanged(
                VibeCodingModel.parseSettings(VibeCodingModel.serializeSettings(settings)));
            refreshProfileUi();
        } else if (prevWin != isWindowsHost || prevUnavail != micDriverUnavailable
                || prevPerm != micPermissionGranted || prevStandby != micStandbyActive
                || prevConn != connected || prevAck != micHostAck) {
            refreshStatusBar();
            if (prevStandby != micStandbyActive || prevUnavail != micDriverUnavailable
                    || prevPerm != micPermissionGranted) {
                refreshPttChrome();
            }
            if (prevWin != isWindowsHost) {
                refreshActionGrid();
            }
        }
    }

    void onActivated() {
        active = true;
        handler.removeCallbacks(waveformTick);
        handler.post(waveformTick);
    }

    void onDeactivated() {
        active = false;
        handler.removeCallbacks(waveformTick);
        abortSafety();
        if (compactTrackpad != null) {
            compactTrackpad.clearAllState();
        }
    }

    @Override
    protected void onDetachedFromWindow() {
        active = false;
        handler.removeCallbacks(waveformTick);
        abortSafety();
        super.onDetachedFromWindow();
    }

    void abortSafety() {
        cancelPendingMacroEnter();
        pttController.abortSafety();
        if (waveformView != null) {
            waveformView.reset();
        }
        refreshPttChrome();
    }

    private void cancelPendingMacroEnter() {
        if (pendingMacroEnter != null) {
            handler.removeCallbacks(pendingMacroEnter);
            pendingMacroEnter = null;
        }
    }

    boolean isUsingPhoneMic() {
        return VibeCodingModel.shouldUsePhoneMic(
            settings.phoneMicEnabled, micPermissionGranted, micDriverUnavailable, micStandbyActive);
    }

    private void showBriefNotice(String msg) {
        Toast.makeText(getContext(), msg, Toast.LENGTH_SHORT).show();
    }

    private void executeSlot(VibeCodingModel.ActionSlot slot) {
        if (slot == null || nativeHandle == 0L) return;
        KeyboardLayout.triggerHaptic(getContext(), hapticsEnabled, false);
        if (slot.type == VibeCodingModel.ActionType.PROMPT_MACRO) {
            final VibeCodingModel.PromptValidationResult validation =
                VibeCodingModel.validatePromptText(slot.promptText);
            if (validation != VibeCodingModel.PromptValidationResult.VALID) {
                showBriefNotice(validation == VibeCodingModel.PromptValidationResult.TOO_LONG
                    ? "Prompt 超过 " + VibeCodingModel.MAX_PROMPT_UTF8_BYTES + " 字节上限，未发送"
                    : "Prompt 为空，请长按槽位编辑");
                return;
            }
            final boolean sent = NativeBridge.sendTextInput(nativeHandle, slot.promptText);
            if (!sent) {
                showBriefNotice(connected
                    ? "电脑端暂不支持文本注入，未发送"
                    : "未连接电脑端，Prompt 未发送");
                return;
            }
            if (slot.autoEnter) {
                cancelPendingMacroEnter();
                final Runnable enterTask = () -> {
                    pendingMacroEnter = null;
                    if (nativeHandle != 0L) {
                        sendKeyTap(VibeCodingModel.HID_ENTER, 0);
                    }
                };
                pendingMacroEnter = enterTask;
                handler.postDelayed(enterTask, 28L);
            }
        } else {
            final int mods = slot.resolveModifiers(isWindowsHost);
            sendKeyTap(slot.hidUsage, mods);
        }
    }

    private void sendKeyTap(int hidUsage, int modifiers) {
        if (nativeHandle == 0L) return;
        NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
            KeyboardLayout.HID_FLAG_KEY_DOWN | (modifiers & VibeCodingModel.MOD_ALL),
            0f, 0f, 0f, 0f, hidUsage);
        NativeBridge.sendInput(nativeHandle, KeyboardLayout.KEY_KIND, 0,
            (modifiers & VibeCodingModel.MOD_ALL),
            0f, 0f, 0f, 0f, hidUsage);
    }

    private void buildLayout() {
        removeAllViews();
        final Context ctx = getContext();
        compactTrackpad = null;

        rootLayout = new LinearLayout(ctx);
        rootLayout.setOrientation(isPhone ? LinearLayout.VERTICAL : LinearLayout.HORIZONTAL);
        addView(rootLayout, new LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        if (isPhone) {
            buildPhonePortrait(ctx);
        } else {
            buildTabletLandscape(ctx);
        }
    }

    private void buildPhonePortrait(Context ctx) {
        // 1. Status + live RMS waveform bar
        rootLayout.addView(buildStatusBar(ctx), UiModels.bottomMarginLp(ctx, 8f));

        // 2. Profile switcher chips
        profileChipRow = new LinearLayout(ctx);
        profileChipRow.setOrientation(LinearLayout.HORIZONTAL);
        rootLayout.addView(profileChipRow, UiModels.bottomMarginLp(ctx, 8f));

        // 3. 8-slot AI Action Grid (4 rows x 2 cols) + generous vertical thumb scroll rail
        final LinearLayout gridAndRail = new LinearLayout(ctx);
        gridAndRail.setOrientation(LinearLayout.HORIZONTAL);
        actionGridHost = new LinearLayout(ctx);
        actionGridHost.setOrientation(LinearLayout.VERTICAL);
        final LinearLayout.LayoutParams gridLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.MATCH_PARENT, 1.0f);
        gridLp.rightMargin = dp(8f);
        gridAndRail.addView(actionGridHost, gridLp);
        gridAndRail.addView(new VerticalScrollRailView(ctx), new LinearLayout.LayoutParams(
            dp(42f), ViewGroup.LayoutParams.MATCH_PARENT));
        final LinearLayout.LayoutParams garLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1.0f);
        garLp.bottomMargin = dp(8f);
        rootLayout.addView(gridAndRail, garLp);

        // 4. Core fixed remote strip
        final LinearLayout strip = buildCoreRemoteStrip(ctx);
        final LinearLayout.LayoutParams stripLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(44f));
        stripLp.bottomMargin = dp(8f);
        rootLayout.addView(strip, stripLp);

        // 5. Dominant thumb-friendly PTT pad
        pttDeckHost = buildPttDeck(ctx);
        rootLayout.addView(pttDeckHost, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(164f)));
    }

    private void buildTabletLandscape(Context ctx) {
        // Left column: status + waveform, compact trackpad, core strip, large PTT pad
        final LinearLayout leftCol = new LinearLayout(ctx);
        leftCol.setOrientation(LinearLayout.VERTICAL);
        final LinearLayout.LayoutParams leftLp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.MATCH_PARENT, 46f);
        leftLp.rightMargin = dp(10f);

        leftCol.addView(buildStatusBar(ctx), UiModels.bottomMarginLp(ctx, 8f));

        compactTrackpad = new TrackpadPanelView(ctx, nativeHandle, false, palette,
            new TrackpadPanelView.Input() {
                @Override public boolean hapticsEnabled() { return hapticsEnabled; }
                @Override public boolean threeFingerEnabled() { return true; }
                @Override public boolean fourFingerEnabled() { return true; }
                @Override public float pointerSpeed() { return trackpadSpeed; }
                @Override public float scrollSpeed() { return trackpadScrollSpeed; }
                @Override public long lastKeyDownAtMs() { return 0L; }
            });
        compactTrackpad.setBackground(StudioDrawables.card(
            ctx, palette.surface, palette.hairline, 16f, 0.8f));
        final LinearLayout.LayoutParams tpLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        tpLp.bottomMargin = dp(8f);
        leftCol.addView(compactTrackpad, tpLp);

        final LinearLayout strip = buildCoreRemoteStrip(ctx);
        final LinearLayout.LayoutParams sLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(44f));
        sLp.bottomMargin = dp(8f);
        leftCol.addView(strip, sLp);

        pttDeckHost = buildPttDeck(ctx);
        leftCol.addView(pttDeckHost, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(148f)));

        rootLayout.addView(leftCol, leftLp);

        // Right column: profile switcher + lock/edit header + 8-slot grid
        final LinearLayout rightCol = new LinearLayout(ctx);
        rightCol.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout rightHead = new LinearLayout(ctx);
        rightHead.setOrientation(LinearLayout.HORIZONTAL);
        rightHead.setGravity(Gravity.CENTER_VERTICAL);
        profileChipRow = new LinearLayout(ctx);
        profileChipRow.setOrientation(LinearLayout.HORIZONTAL);
        final LinearLayout.LayoutParams pcLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        pcLp.rightMargin = dp(8f);
        rightHead.addView(profileChipRow, pcLp);

        final ImageButton editBtn = new ImageButton(ctx);
        editBtn.setImageResource(R.drawable.ic_quiet_edit);
        editBtn.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        editBtn.setPadding(dp(7f), dp(7f), dp(7f), dp(7f));
        editBtn.setContentDescription("编辑动作槽位");
        UiIcons.tint(editBtn, palette.inkSecondary);
        editBtn.setBackground(StudioDrawables.card(ctx, palette.surface, palette.hairline, 10f, 0.8f));
        UiModels.attachPressScale(editBtn);
        editBtn.setOnClickListener(v -> callbacks.onRequestOpenSettings(-1));
        rightHead.addView(editBtn, new LinearLayout.LayoutParams(dp(34f), dp(34f)));
        rightCol.addView(rightHead, UiModels.bottomMarginLp(ctx, 8f));

        actionGridHost = new LinearLayout(ctx);
        actionGridHost.setOrientation(LinearLayout.VERTICAL);
        rightCol.addView(actionGridHost, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        rootLayout.addView(rightCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.MATCH_PARENT, 54f));
    }

    private View buildStatusBar(Context ctx) {
        final LinearLayout bar = new LinearLayout(ctx);
        bar.setOrientation(LinearLayout.VERTICAL);
        bar.setPadding(dp(11f), dp(9f), dp(11f), dp(9f));
        bar.setBackground(StudioDrawables.card(ctx, palette.surface, palette.hairline, 16f, 0.8f));

        final LinearLayout topRow = new LinearLayout(ctx);
        topRow.setOrientation(LinearLayout.HORIZONTAL);
        topRow.setGravity(Gravity.CENTER_VERTICAL);

        final LinearLayout micPill = new LinearLayout(ctx);
        micPill.setOrientation(LinearLayout.HORIZONTAL);
        micPill.setGravity(Gravity.CENTER_VERTICAL);
        micPill.setPadding(dp(8f), dp(4f), dp(9f), dp(4f));
        micPill.setOnClickListener(v -> callbacks.onTogglePhoneMic());
        UiModels.attachPressScale(micPill);
        micBadgeIcon = new MicGlyphView(ctx);
        final LinearLayout.LayoutParams miLp = new LinearLayout.LayoutParams(dp(13f), dp(13f));
        miLp.rightMargin = dp(5f);
        micPill.addView(micBadgeIcon, miLp);
        micBadgeText = new TextView(ctx);
        micBadgeText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        micBadgeText.setTypeface(Typeface.DEFAULT_BOLD);
        micBadgeText.setMaxLines(1);
        micPill.addView(micBadgeText);
        micBadge = micPill;
        topRow.addView(micPill);

        waveformView = new VibeWaveformView(ctx);
        final LinearLayout.LayoutParams wfLp = new LinearLayout.LayoutParams(0, dp(20f), 1f);
        wfLp.leftMargin = dp(8f);
        wfLp.rightMargin = dp(8f);
        topRow.addView(waveformView, wfLp);

        final ImageButton gearBtn = new ImageButton(ctx);
        gearBtn.setImageResource(R.drawable.ic_quiet_settings);
        gearBtn.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        gearBtn.setPadding(dp(6f), dp(6f), dp(6f), dp(6f));
        gearBtn.setContentDescription("Vibe 设置");
        UiIcons.tint(gearBtn, palette.inkSecondary);
        gearBtn.setBackground(StudioDrawables.card(ctx, palette.subtle, Color.TRANSPARENT, 9f, 0f));
        UiModels.attachPressScale(gearBtn);
        gearBtn.setOnClickListener(v -> callbacks.onRequestOpenSettings(-1));
        topRow.addView(gearBtn, new LinearLayout.LayoutParams(dp(28f), dp(28f)));
        bar.addView(topRow);

        final LinearLayout badgeRow = new LinearLayout(ctx);
        badgeRow.setOrientation(LinearLayout.HORIZONTAL);
        badgeRow.setGravity(Gravity.CENTER_VERTICAL);
        badgeRow.setPadding(0, dp(6f), 0, 0);

        presetBadge = new TextView(ctx);
        presetBadge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        presetBadge.setTypeface(Typeface.DEFAULT_BOLD);
        presetBadge.setMaxLines(1);
        presetBadge.setEllipsize(TextUtils.TruncateAt.END);
        presetBadge.setPadding(dp(8f), dp(3f), dp(8f), dp(3f));
        presetBadge.setBackground(StudioDrawables.pill(ctx, palette.subtle, Color.TRANSPARENT, 0f));
        presetBadge.setOnClickListener(v -> callbacks.onRequestOpenSettings(-1));
        badgeRow.addView(presetBadge, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        profileBadge = new TextView(ctx);
        profileBadge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        profileBadge.setTypeface(Typeface.DEFAULT_BOLD);
        profileBadge.setMaxLines(1);
        profileBadge.setPadding(dp(8f), dp(3f), dp(8f), dp(3f));
        profileBadge.setOnClickListener(v -> {
            settings.profileLocked = !settings.profileLocked;
            callbacks.onSettingsChanged(
                VibeCodingModel.parseSettings(VibeCodingModel.serializeSettings(settings)));
            refreshStatusBar();
        });
        final LinearLayout.LayoutParams pbLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        pbLp.leftMargin = dp(6f);
        badgeRow.addView(profileBadge, pbLp);
        bar.addView(badgeRow);
        return bar;
    }

    private LinearLayout buildCoreRemoteStrip(Context ctx) {
        final LinearLayout strip = new LinearLayout(ctx);
        strip.setOrientation(LinearLayout.HORIZONTAL);
        strip.setGravity(Gravity.CENTER_VERTICAL);
        strip.setPadding(dp(4f), dp(4f), dp(4f), dp(4f));
        strip.setBackground(StudioDrawables.card(ctx, palette.surface, palette.hairline, 14f, 0.8f));

        final String[] labels = new String[] { "Esc", "⌃C", "↑", "↓", "↵" };
        final int[] usages = new int[] {
            VibeCodingModel.HID_ESC, VibeCodingModel.HID_C,
            VibeCodingModel.HID_UP, VibeCodingModel.HID_DOWN, VibeCodingModel.HID_ENTER
        };
        final int[] mods = new int[] {
            0, VibeCodingModel.MOD_CTRL, 0, 0, 0
        };
        for (int i = 0; i < labels.length; i++) {
            final int u = usages[i];
            final int m = mods[i];
            final boolean isEnter = (u == VibeCodingModel.HID_ENTER);
            final TextView btn = new TextView(ctx);
            btn.setText(labels[i]);
            btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, isEnter ? 14f : 12.5f);
            btn.setTypeface(Typeface.DEFAULT_BOLD);
            btn.setTextColor(isEnter ? palette.accentFg : palette.ink);
            btn.setGravity(Gravity.CENTER);
            btn.setBackground(StudioDrawables.card(
                ctx, isEnter ? palette.accent : palette.subtle,
                Color.TRANSPARENT, 10f, 0f));
            UiModels.attachPressScale(btn);
            btn.setOnClickListener(v -> {
                KeyboardLayout.triggerHaptic(ctx, hapticsEnabled, isEnter);
                sendKeyTap(u, m);
            });
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
            if (i < labels.length - 1) lp.rightMargin = dp(5f);
            strip.addView(btn, lp);
        }
        return strip;
    }

    private FrameLayout buildPttDeck(Context ctx) {
        final FrameLayout host = new FrameLayout(ctx);

        pttPad = new PttPadView(ctx);
        host.addView(pttPad, new LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        lockedBar = new LinearLayout(ctx);
        lockedBar.setOrientation(LinearLayout.VERTICAL);
        lockedBar.setGravity(Gravity.CENTER);
        lockedBar.setPadding(dp(12f), dp(12f), dp(12f), dp(12f));
        lockedBar.setBackground(StudioDrawables.card(
            ctx, palette.accentSoft, palette.accentBorder, 20f, 1.2f));
        lockedBar.setVisibility(GONE);

        final TextView lockedTitle = new TextView(ctx);
        lockedTitle.setText("已锁定持续收音中");
        lockedTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        lockedTitle.setTypeface(Typeface.DEFAULT_BOLD);
        lockedTitle.setTextColor(palette.accent);
        lockedTitle.setGravity(Gravity.CENTER);
        lockedBar.addView(lockedTitle, UiModels.bottomMarginLp(ctx, 12f));

        final LinearLayout actions = new LinearLayout(ctx);
        actions.setOrientation(LinearLayout.HORIZONTAL);

        final TextView cancelBtn = makeLockedActionBtn(ctx, "取消", palette.dangerSoft, palette.dangerBorder, palette.danger);
        cancelBtn.setOnClickListener(v -> {
            KeyboardLayout.triggerHaptic(ctx, hapticsEnabled, true);
            pttController.cancelLocked();
        });
        actions.addView(cancelBtn, lockedBtnLp(0, 1f, dp(6f)));

        final TextView commitBtn = makeLockedActionBtn(ctx, "完成上屏", palette.surface, palette.hairline, palette.ink);
        commitBtn.setOnClickListener(v -> {
            KeyboardLayout.triggerHaptic(ctx, hapticsEnabled, false);
            pttController.finishLocked(false);
        });
        actions.addView(commitBtn, lockedBtnLp(0, 1f, dp(6f)));

        final TextView sendBtn = makeLockedActionBtn(ctx, "完成并发送 ↵", palette.accent, Color.TRANSPARENT, palette.accentFg);
        sendBtn.setOnClickListener(v -> {
            KeyboardLayout.triggerHaptic(ctx, hapticsEnabled, true);
            pttController.finishLocked(true);
        });
        actions.addView(sendBtn, lockedBtnLp(0, 1.25f, 0));

        lockedBar.addView(actions, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(48f)));

        host.addView(lockedBar, new LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        return host;
    }

    private TextView makeLockedActionBtn(Context ctx, String label, int fill, int stroke, int textColor) {
        final TextView tv = new TextView(ctx);
        tv.setText(label);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(textColor);
        tv.setGravity(Gravity.CENTER);
        tv.setBackground(StudioDrawables.card(ctx, fill, stroke, 12f, stroke == Color.TRANSPARENT ? 0f : 0.9f));
        UiModels.attachPressScale(tv);
        return tv;
    }

    private LinearLayout.LayoutParams lockedBtnLp(int left, float weight, int right) {
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.MATCH_PARENT, weight);
        lp.leftMargin = left;
        lp.rightMargin = right;
        return lp;
    }

    private void refreshAll() {
        refreshStatusBar();
        refreshProfileUi();
        refreshPttChrome();
    }

    private void refreshStatusBar() {
        if (micBadge == null || micBadgeText == null || micBadgeIcon == null) return;
        final int fill;
        final int stroke;
        final int fg;
        final String label;
        final boolean mutedVisual;
        if (!connected) {
            fill = palette.subtle;
            stroke = Color.TRANSPARENT;
            fg = palette.inkMuted;
            label = "未连接";
            mutedVisual = true;
        } else if (!settings.phoneMicEnabled) {
            fill = palette.subtle;
            stroke = Color.TRANSPARENT;
            fg = palette.inkSecondary;
            label = "仅热键";
            mutedVisual = true;
        } else if (micDriverUnavailable) {
            fill = palette.warningSoft;
            stroke = palette.warningBorder;
            fg = palette.warning;
            label = "无驱动 · 仅热键";
            mutedVisual = true;
        } else if (!micPermissionGranted) {
            fill = palette.warningSoft;
            stroke = palette.warningBorder;
            fg = palette.warning;
            label = "需录音权限";
            mutedVisual = true;
        } else if (!micStandbyActive) {
            fill = palette.warningSoft;
            stroke = palette.warningBorder;
            fg = palette.warning;
            label = "手机麦未就绪";
            mutedVisual = true;
        } else if (pttState == VibePttController.State.HOLDING || pttState == VibePttController.State.LOCKED) {
            fill = palette.accentSoft;
            stroke = palette.accentBorder;
            fg = palette.accent;
            label = "收音中";
            mutedVisual = false;
        } else {
            fill = palette.positiveSoft;
            stroke = palette.positiveBorder;
            fg = palette.positive;
            label = micHostAck ? "手机麦就绪" : "手机麦待命";
            mutedVisual = false;
        }
        micBadge.setBackground(StudioDrawables.pill(getContext(), fill, stroke, stroke == Color.TRANSPARENT ? 0f : 0.7f));
        micBadgeIcon.setStyle(fg, mutedVisual);
        micBadgeText.setTextColor(fg);
        UiModels.setTextIfChanged(micBadgeText, label);

        if (presetBadge != null) {
            final VibeCodingModel.PresetInfo info = VibeCodingModel.presetInfo(settings.activePresetId);
            final VibeCodingModel.HotkeyConfig eff = settings.resolveEffectiveHotkey(isWindowsHost);
            presetBadge.setTextColor(palette.inkSecondary);
            UiModels.setTextIfChanged(presetBadge,
                info.label + " · " + eff.displayLabel(isWindowsHost));
        }

        if (profileBadge != null) {
            final boolean locked = settings.profileLocked;
            profileBadge.setTextColor(locked ? palette.accent : palette.inkMuted);
            profileBadge.setBackground(StudioDrawables.pill(
                getContext(),
                locked ? palette.accentSoft : palette.subtle,
                locked ? palette.accentBorder : Color.TRANSPARENT,
                locked ? 0.7f : 0f));
            UiModels.setTextIfChanged(profileBadge, locked ? "已锁定" : (settings.autoSwitchProfile ? "自动切换" : "手动"));
        }
    }

    private void refreshProfileUi() {
        if (profileChipRow != null) {
            profileChipRow.removeAllViews();
            final Context ctx = getContext();
            for (int i = 0; i < settings.profiles.size(); i++) {
                final VibeCodingModel.ActionProfile p = settings.profiles.get(i);
                final boolean active = p.id.equals(settings.activeProfileId);
                final TextView chip = new TextView(ctx);
                chip.setText(p.name);
                chip.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 11.5f : 12f);
                chip.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
                chip.setTextColor(active ? palette.accentFg : palette.inkSecondary);
                chip.setGravity(Gravity.CENTER);
                chip.setMaxLines(1);
                chip.setEllipsize(TextUtils.TruncateAt.END);
                chip.setBackground(StudioDrawables.card(
                    ctx, active ? palette.accent : palette.surface,
                    active ? Color.TRANSPARENT : palette.hairline,
                    10f, active ? 0f : 0.7f));
                UiModels.attachPressScale(chip);
                chip.setOnClickListener(v -> {
                    settings.activeProfileId = p.id;
                    callbacks.onSettingsChanged(
                        VibeCodingModel.parseSettings(VibeCodingModel.serializeSettings(settings)));
                    refreshProfileUi();
                    refreshStatusBar();
                });
                final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    0, dp(isPhone ? 32f : 34f), 1f);
                if (i < settings.profiles.size() - 1) lp.rightMargin = dp(6f);
                profileChipRow.addView(chip, lp);
            }
        }
        refreshActionGrid();
    }

    private void refreshActionGrid() {
        if (actionGridHost == null) return;
        actionGridHost.removeAllViews();
        final VibeCodingModel.ActionProfile profile = settings.activeProfile();
        if (profile == null) return;
        final Context ctx = getContext();
        final List<VibeCodingModel.ActionSlot> slots = profile.slots;
        final int cols = 2;
        final int rows = (slots.size() + cols - 1) / cols;
        for (int r = 0; r < rows; r++) {
            final LinearLayout row = new LinearLayout(ctx);
            row.setOrientation(LinearLayout.HORIZONTAL);
            for (int c = 0; c < cols; c++) {
                final int idx = r * cols + c;
                if (idx < slots.size()) {
                    final VibeCodingModel.ActionSlot slot = slots.get(idx);
                    final View tile = buildActionTile(ctx, idx, slot);
                    final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
                    if (c < cols - 1) lp.rightMargin = dp(7f);
                    row.addView(tile, lp);
                } else {
                    row.addView(new View(ctx), new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
                }
            }
            final LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
            if (r < rows - 1) rLp.bottomMargin = dp(7f);
            actionGridHost.addView(row, rLp);
        }
    }

    private View buildActionTile(Context ctx, int idx, VibeCodingModel.ActionSlot slot) {
        final LinearLayout tile = new LinearLayout(ctx);
        tile.setOrientation(LinearLayout.VERTICAL);
        tile.setGravity(Gravity.CENTER_VERTICAL);
        tile.setPadding(dp(12f), dp(8f), dp(12f), dp(8f));
        final boolean isPrompt = slot.type == VibeCodingModel.ActionType.PROMPT_MACRO;
        tile.setBackground(StudioDrawables.card(
            ctx,
            isPrompt ? palette.cardSolid : palette.surface,
            palette.hairline,
            14f, 0.8f));
        UiModels.attachPressScale(tile);
        tile.setOnClickListener(v -> executeSlot(slot));
        tile.setOnLongClickListener(v -> {
            KeyboardLayout.triggerHaptic(ctx, hapticsEnabled, true);
            callbacks.onRequestOpenSettings(idx);
            return true;
        });

        final TextView title = new TextView(ctx);
        title.setText(slot.label.isEmpty() ? ("动作 " + (idx + 1)) : slot.label);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, isPhone ? 13f : 13.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(palette.ink);
        title.setMaxLines(1);
        title.setEllipsize(TextUtils.TruncateAt.END);
        tile.addView(title);

        final TextView hint = new TextView(ctx);
        hint.setText(slot.hintLabel(isWindowsHost));
        hint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        hint.setTextColor(isPrompt ? palette.accent : palette.inkMuted);
        hint.setMaxLines(1);
        hint.setEllipsize(TextUtils.TruncateAt.END);
        final LinearLayout.LayoutParams hLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        hLp.topMargin = dp(2f);
        tile.addView(hint, hLp);
        return tile;
    }

    private void refreshPttChrome() {
        refreshStatusBar();
        if (pttPad == null || lockedBar == null) return;
        final boolean isLocked = (pttState == VibePttController.State.LOCKED);
        pttPad.setVisibility(isLocked ? GONE : VISIBLE);
        lockedBar.setVisibility(isLocked ? VISIBLE : GONE);
        pttPad.invalidate();
    }

    private int dp(float v) {
        return UiModels.dp(getContext(), v);
    }

    /**
     * Outlined mic glyph drawn with Canvas strokes (zero emoji).
     */
    private static final class MicGlyphView extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private boolean muted;

        MicGlyphView(Context context) {
            super(context);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeCap(Paint.Cap.ROUND);
            paint.setStrokeJoin(Paint.Join.ROUND);
            paint.setStrokeWidth(UiModels.dp(context, 1.5f));
        }

        void setStyle(int color, boolean muted) {
            paint.setColor(color);
            this.muted = muted;
            invalidate();
        }

        @Override
        protected void onDraw(Canvas canvas) {
            final float w = getWidth();
            final float h = getHeight();
            final float cx = w * 0.5f;
            canvas.drawRoundRect(cx - w * 0.16f, h * 0.14f, cx + w * 0.16f, h * 0.58f,
                w * 0.16f, w * 0.16f, paint);
            canvas.drawArc(cx - w * 0.30f, h * 0.24f, cx + w * 0.30f, h * 0.72f,
                0f, 180f, false, paint);
            canvas.drawLine(cx, h * 0.72f, cx, h * 0.88f, paint);
            canvas.drawLine(cx - w * 0.18f, h * 0.88f, cx + w * 0.18f, h * 0.88f, paint);
            if (muted) {
                canvas.drawLine(w * 0.18f, h * 0.18f, w * 0.82f, h * 0.82f, paint);
            }
        }
    }

    /**
     * Smooth real-time RMS waveform bars.
     */
    private final class VibeWaveformView extends View {
        private static final int BAR_COUNT = 22;
        private final float[] bars = new float[BAR_COUNT];
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private boolean liveColor;

        VibeWaveformView(Context context) {
            super(context);
            paint.setStyle(Paint.Style.FILL);
        }

        void pushLevel(float level, boolean activeAudio) {
            final float clamped = Math.max(0f, Math.min(1f, level));
            System.arraycopy(bars, 1, bars, 0, BAR_COUNT - 1);
            bars[BAR_COUNT - 1] = clamped;
            liveColor = activeAudio;
            invalidate();
        }

        void reset() {
            for (int i = 0; i < BAR_COUNT; i++) bars[i] = 0f;
            liveColor = false;
            invalidate();
        }

        @Override
        protected void onDraw(Canvas canvas) {
            final float w = getWidth();
            final float h = getHeight();
            if (w <= 0f || h <= 0f) return;
            final float gap = dp(2.2f);
            final float barW = Math.max(dp(1.8f), (w - gap * (BAR_COUNT - 1)) / BAR_COUNT);
            final float cy = h * 0.5f;
            final int idleColor = StudioDrawables.withAlpha(palette.inkMuted, 90);
            paint.setColor(liveColor ? palette.accent : idleColor);
            final RectF rect = new RectF();
            for (int i = 0; i < BAR_COUNT; i++) {
                final float val = bars[i];
                final float barH = Math.max(dp(2.5f), val * (h - dp(2f)));
                final float left = i * (barW + gap);
                rect.set(left, cy - barH * 0.5f, left + barW, cy + barH * 0.5f);
                canvas.drawRoundRect(rect, barW * 0.5f, barW * 0.5f, paint);
            }
        }
    }

    /**
     * Vertical 1-finger scroll rail that emits native 2-finger trackpad scroll
     * frames so scrolling works identically on macOS and Windows hosts.
     */
    @SuppressLint("ClickableViewAccessibility")
    private final class VerticalScrollRailView extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private boolean scrolling;
        private float lastY;
        private float virtualY = 0.5f;

        VerticalScrollRailView(Context context) {
            super(context);
            setBackground(StudioDrawables.card(context, palette.surface, palette.hairline, 14f, 0.8f));
        }

        @Override
        protected void onDraw(Canvas canvas) {
            final float w = getWidth();
            final float h = getHeight();
            paint.setColor(scrolling ? palette.accent : palette.inkMuted);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(dp(1.6f));
            paint.setStrokeCap(Paint.Cap.ROUND);
            final float cx = w * 0.5f;
            final float cy = h * 0.5f;
            // Up & down chevrons
            canvas.drawLine(cx - dp(4.5f), cy - dp(5f), cx, cy - dp(9f), paint);
            canvas.drawLine(cx + dp(4.5f), cy - dp(5f), cx, cy - dp(9f), paint);
            canvas.drawLine(cx - dp(4.5f), cy + dp(5f), cx, cy + dp(9f), paint);
            canvas.drawLine(cx + dp(4.5f), cy + dp(5f), cx, cy + dp(9f), paint);
            // Center grip dot
            paint.setStyle(Paint.Style.FILL);
            canvas.drawCircle(cx, cy, dp(1.8f), paint);
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            if (nativeHandle == 0L) return true;
            final int scrollWire = UiModels.encodeTrackpadScrollSpeedForWire(trackpadScrollSpeed);
            final int twoFingerFlags = KeyboardLayout.TP_FLAG_SURFACE
                | KeyboardLayout.TP_FLAG_MULTI_TOUCH
                | KeyboardLayout.TP_FLAG_FRAME_COMMIT
                | (2 << KeyboardLayout.TP_FLAG_COUNT_SHIFT);
            final int oneFingerUpFlags = KeyboardLayout.TP_FLAG_SURFACE
                | KeyboardLayout.TP_FLAG_MULTI_TOUCH
                | KeyboardLayout.TP_FLAG_FRAME_COMMIT;
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    getParent().requestDisallowInterceptTouchEvent(true);
                    scrolling = true;
                    lastY = e.getY();
                    virtualY = 0.5f;
                    NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_DOWN, 90,
                        KeyboardLayout.TP_FLAG_SURFACE | KeyboardLayout.TP_FLAG_MULTI_TOUCH
                            | (2 << KeyboardLayout.TP_FLAG_COUNT_SHIFT),
                        0.45f, virtualY, 0f, 0f, scrollWire);
                    NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_DOWN, 91,
                        twoFingerFlags, 0.55f, virtualY, 0f, 0f, scrollWire);
                    invalidate();
                    return true;
                case MotionEvent.ACTION_MOVE:
                    if (!scrolling) return true;
                    final float dy = e.getY() - lastY;
                    lastY = e.getY();
                    virtualY += dy / Math.max(dp(120f), 1f) * 0.45f;
                    if (virtualY < 0.08f || virtualY > 0.92f) {
                        // Re-anchor virtual contacts seamlessly to allow continuous long scrolling.
                        NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_UP, 90,
                            KeyboardLayout.TP_FLAG_SURFACE | KeyboardLayout.TP_FLAG_MULTI_TOUCH
                                | (1 << KeyboardLayout.TP_FLAG_COUNT_SHIFT),
                            0.45f, Math.max(0.05f, Math.min(0.95f, virtualY)), 0f, 0f, scrollWire);
                        NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_UP, 91,
                            oneFingerUpFlags, 0.55f, Math.max(0.05f, Math.min(0.95f, virtualY)), 0f, 0f, scrollWire);
                        virtualY = 0.5f;
                        NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_DOWN, 90,
                            KeyboardLayout.TP_FLAG_SURFACE | KeyboardLayout.TP_FLAG_MULTI_TOUCH
                                | (2 << KeyboardLayout.TP_FLAG_COUNT_SHIFT),
                            0.45f, virtualY, 0f, 0f, scrollWire);
                        NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_DOWN, 91,
                            twoFingerFlags, 0.55f, virtualY, 0f, 0f, scrollWire);
                    } else {
                        NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_MOVE, 90,
                            KeyboardLayout.TP_FLAG_SURFACE | KeyboardLayout.TP_FLAG_MULTI_TOUCH
                                | (2 << KeyboardLayout.TP_FLAG_COUNT_SHIFT),
                            0.45f, virtualY, 0f, 0f, scrollWire);
                        NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_MOVE, 91,
                            twoFingerFlags, 0.55f, virtualY, 0f, 0f, scrollWire);
                    }
                    return true;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    if (scrolling) {
                        scrolling = false;
                        final float clampedY = Math.max(0.05f, Math.min(0.95f, virtualY));
                        NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_UP, 90,
                            KeyboardLayout.TP_FLAG_SURFACE | KeyboardLayout.TP_FLAG_MULTI_TOUCH
                                | (1 << KeyboardLayout.TP_FLAG_COUNT_SHIFT),
                            0.45f, clampedY, 0f, 0f, scrollWire);
                        NativeBridge.sendInput(nativeHandle, KeyboardLayout.TP_KIND_UP, 91,
                            oneFingerUpFlags, 0.55f, clampedY, 0f, 0f, scrollWire);
                        invalidate();
                    }
                    return true;
                default:
                    return true;
            }
        }
    }

    /**
     * Dominant thumb-friendly Push-To-Talk pad with 1:1 damped finger tracking,
     * directional swipe zones (left cancel, up lock, right auto-send Enter),
     * and crisp outlined Canvas mic icon.
     */
    @SuppressLint("ClickableViewAccessibility")
    private final class PttPadView extends View {
        private final Paint bgPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint iconPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF bounds = new RectF();
        private final Path micPath = new Path();

        private boolean tracking;
        private int activePointerId = -1;
        private float startX;
        private float startY;
        private float dragX;
        private float dragY;

        PttPadView(Context context) {
            super(context);
            textPaint.setTextAlign(Paint.Align.CENTER);
            textPaint.setTypeface(Typeface.DEFAULT_BOLD);
            iconPaint.setStyle(Paint.Style.STROKE);
            iconPaint.setStrokeCap(Paint.Cap.ROUND);
            iconPaint.setStrokeJoin(Paint.Join.ROUND);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            final float w = getWidth();
            final float h = getHeight();
            if (w <= 0f || h <= 0f) return;

            final boolean holding = (pttState == VibePttController.State.HOLDING);
            final boolean finishing = (pttState == VibePttController.State.TAIL_HOLD
                || pttState == VibePttController.State.AUTO_SENDING);

            final int fill;
            final int border;
            final int primaryInk;
            if (holding) {
                switch (swipeZone) {
                    case CANCEL:
                        fill = palette.dangerSoft;
                        border = palette.danger;
                        primaryInk = palette.danger;
                        break;
                    case LOCK:
                        fill = palette.warningSoft;
                        border = palette.warning;
                        primaryInk = palette.warning;
                        break;
                    case AUTO_SEND:
                        fill = palette.positiveSoft;
                        border = palette.positive;
                        primaryInk = palette.positive;
                        break;
                    default:
                        fill = palette.accentSoft;
                        border = palette.accent;
                        primaryInk = palette.accent;
                        break;
                }
            } else if (finishing) {
                fill = palette.accentSoft;
                border = palette.accentBorder;
                primaryInk = palette.accent;
            } else {
                fill = palette.surface;
                border = palette.hairline;
                primaryInk = palette.ink;
            }

            final float r = dp(20f);
            bounds.set(dp(1f), dp(1f), w - dp(1f), h - dp(1f));
            bgPaint.setStyle(Paint.Style.FILL);
            bgPaint.setColor(fill);
            canvas.drawRoundRect(bounds, r, r, bgPaint);

            strokePaint.setStyle(Paint.Style.STROKE);
            strokePaint.setStrokeWidth(dp(holding ? 1.6f : 0.9f));
            strokePaint.setColor(border);
            canvas.drawRoundRect(bounds, r, r, strokePaint);

            // Directional zone hints while holding (or subtle idle guide)
            textPaint.setTextSize(dp(11.5f));
            final int hintIdle = StudioDrawables.withAlpha(palette.inkMuted, holding ? 165 : 120);
            textPaint.setColor(swipeZone == VibePttController.SwipeZone.CANCEL ? palette.danger : hintIdle);
            canvas.drawText("← 取消", dp(34f), h * 0.5f + dp(4f), textPaint);

            textPaint.setColor(swipeZone == VibePttController.SwipeZone.LOCK ? palette.warning : hintIdle);
            canvas.drawText("↑ 锁定", w * 0.5f, dp(22f), textPaint);

            textPaint.setColor(swipeZone == VibePttController.SwipeZone.AUTO_SEND ? palette.positive : hintIdle);
            canvas.drawText("发回车 →", w - dp(38f), h * 0.5f + dp(4f), textPaint);

            // Center mic puck follows damped finger offset while holding
            final float cx = w * 0.5f + (UiModels.isReduceMotion() ? 0f : dragX * 0.35f);
            final float cy = h * 0.52f + (UiModels.isReduceMotion() ? 0f : dragY * 0.35f);
            final float puckR = dp(holding ? 31f : 28f);

            bgPaint.setColor(holding ? primaryInk : palette.accent);
            canvas.drawCircle(cx, cy, puckR, bgPaint);

            iconPaint.setColor(palette.accentFg);
            iconPaint.setStrokeWidth(dp(2f));
            final float s = dp(11f);
            micPath.reset();
            canvas.drawRoundRect(cx - s * 0.38f, cy - s * 0.78f, cx + s * 0.38f, cy + s * 0.12f,
                s * 0.38f, s * 0.38f, iconPaint);
            canvas.drawArc(cx - s * 0.72f, cy - s * 0.42f, cx + s * 0.72f, cy + s * 0.48f,
                0f, 180f, false, iconPaint);
            canvas.drawLine(cx, cy + s * 0.48f, cx, cy + s * 0.85f, iconPaint);
            canvas.drawLine(cx - s * 0.42f, cy + s * 0.85f, cx + s * 0.42f, cy + s * 0.85f, iconPaint);

            // Status caption below puck
            final String caption;
            if (holding) {
                switch (swipeZone) {
                    case CANCEL: caption = "松开取消"; break;
                    case LOCK: caption = "松开锁定"; break;
                    case AUTO_SEND: caption = "松开上屏并发送 ↵"; break;
                    default: caption = "松开上屏"; break;
                }
            } else if (pttState == VibePttController.State.TAIL_HOLD) {
                caption = "收尾中…";
            } else if (pttState == VibePttController.State.AUTO_SENDING) {
                caption = "正在发送回车…";
            } else {
                caption = isUsingPhoneMic() ? "按住说话 · 手机麦" : "按住说话 · 仅发听写热键";
            }
            textPaint.setTextSize(dp(12f));
            textPaint.setColor(holding ? primaryInk : palette.inkSecondary);
            canvas.drawText(caption, w * 0.5f, h - dp(16f), textPaint);
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            final int action = e.getActionMasked();
            switch (action) {
                case MotionEvent.ACTION_DOWN: {
                    if (tracking || pttState == VibePttController.State.LOCKED) {
                        return false;
                    }
                    getParent().requestDisallowInterceptTouchEvent(true);
                    animate().cancel();
                    if (!UiModels.isReduceMotion()) {
                        animate().scaleX(0.985f).scaleY(0.985f)
                            .setDuration(110L).setInterpolator(easeOut).start();
                    }
                    tracking = true;
                    activePointerId = e.getPointerId(0);
                    startX = e.getX(0);
                    startY = e.getY(0);
                    dragX = 0f;
                    dragY = 0f;
                    final VibeCodingModel.HotkeyConfig hk = settings.resolveEffectiveHotkey(isWindowsHost);
                    pttController.startPress(
                        hk, isUsingPhoneMic(), settings.autoSendDelayMs, settings.cancelSendsEsc);
                    invalidate();
                    return true;
                }
                case MotionEvent.ACTION_MOVE: {
                    if (!tracking) return false;
                    final int idx = e.findPointerIndex(activePointerId);
                    if (idx < 0) return true;
                    final float dx = e.getX(idx) - startX;
                    final float dy = e.getY(idx) - startY;
                    dragX = Math.max(-dp(84f), Math.min(dp(84f), dx));
                    dragY = Math.max(-dp(72f), Math.min(dp(32f), dy));

                    final VibePttController.SwipeZone next;
                    if (dx <= -dp(SWIPE_CANCEL_DP)) {
                        next = VibePttController.SwipeZone.CANCEL;
                    } else if (dx >= dp(SWIPE_SEND_DP)) {
                        next = VibePttController.SwipeZone.AUTO_SEND;
                    } else if (dy <= -dp(SWIPE_LOCK_DP)) {
                        next = VibePttController.SwipeZone.LOCK;
                    } else {
                        next = VibePttController.SwipeZone.NORMAL;
                    }
                    pttController.updateSwipeZone(next);
                    invalidate();
                    return true;
                }
                case MotionEvent.ACTION_POINTER_UP: {
                    final int liftedIdx = e.getActionIndex();
                    if (e.getPointerId(liftedIdx) != activePointerId) {
                        return true;
                    }
                    finishTouch(false);
                    return true;
                }
                case MotionEvent.ACTION_UP:
                    finishTouch(false);
                    return true;
                case MotionEvent.ACTION_CANCEL:
                    finishTouch(true);
                    return true;
                default:
                    return true;
            }
        }

        private void finishTouch(boolean cancel) {
            if (!tracking) return;
            tracking = false;
            activePointerId = -1;
            dragX = 0f;
            dragY = 0f;
            animate().cancel();
            if (!UiModels.isReduceMotion()) {
                animate().scaleX(1f).scaleY(1f)
                    .setDuration(140L).setInterpolator(easeOut).start();
            } else {
                setScaleX(1f);
                setScaleY(1f);
            }
            if (cancel) {
                pttController.abortSafety();
            } else {
                pttController.releasePress();
            }
            invalidate();
        }
    }
}
