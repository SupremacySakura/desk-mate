package dev.deskmate.client;

import java.util.Locale;

/**
 * Pure platform-independent state machine driving the full-screen loading
 * fallback overlay during display work-mode switches (Extended <-> Mirror),
 * orientation switches, and host-initiated stream reconfigurations.
 *
 * Kept strictly isomorphic with HarmonyOS's DisplayTransitionState.ets.
 */
public final class DisplayTransitionState {
    public static final long TIMEOUT_MS = 6000L;
    public static final int WORK_MODE_EXTENDED = 1;
    public static final int WORK_MODE_MIRROR = 3;

    private boolean visible = false;
    private String title = "";
    private String subtitle = "";
    private long startedAtMs = 0L;
    private long baselineRendered = 0L;
    private int targetWorkMode = 0;
    private boolean sawNonStreaming = false;
    private boolean explicitTrigger = false;

    public boolean isVisible() {
        return visible;
    }

    public String getTitle() {
        return title;
    }

    public String getSubtitle() {
        return subtitle;
    }

    public void beginModeSwitch(int targetWorkMode, long baselineRendered, long nowMs) {
        this.visible = true;
        this.targetWorkMode = targetWorkMode;
        this.baselineRendered = Math.max(0L, baselineRendered);
        this.startedAtMs = nowMs;
        this.sawNonStreaming = false;
        this.explicitTrigger = true;
        if (targetWorkMode == WORK_MODE_MIRROR) {
            this.title = "正在切换为镜像主屏…";
            this.subtitle = "正在重新协商分辨率与首帧画面";
        } else if (targetWorkMode == WORK_MODE_EXTENDED) {
            this.title = "正在切换为扩展副屏…";
            this.subtitle = "正在重新协商分辨率与首帧画面";
        } else {
            this.title = "正在切换显示模式…";
            this.subtitle = "正在重新协商分辨率与首帧画面";
        }
    }

    public void beginOrientationSwitch(boolean targetPortrait, long baselineRendered, long nowMs) {
        this.visible = true;
        this.targetWorkMode = 0;
        this.baselineRendered = Math.max(0L, baselineRendered);
        this.startedAtMs = nowMs;
        this.sawNonStreaming = false;
        this.explicitTrigger = true;
        this.title = targetPortrait ? "正在切换为竖屏副屏…" : "正在切换为横屏副屏…";
        this.subtitle = "正在重新协商分辨率与首帧画面";
    }

    public void onWorkModeRejected() {
        clear();
    }

    public void clear() {
        this.visible = false;
        this.title = "";
        this.subtitle = "";
        this.startedAtMs = 0L;
        this.baselineRendered = 0L;
        this.targetWorkMode = 0;
        this.sawNonStreaming = false;
        this.explicitTrigger = false;
    }

    public void onSessionSample(
            boolean isDisplayPage,
            boolean connected,
            String sessionStage,
            int currentWorkMode,
            long renderedFrames,
            long nowMs) {
        if (!isDisplayPage || !connected) {
            clear();
            return;
        }

        final String stage = sessionStage == null
                ? ""
                : sessionStage.trim().toLowerCase(Locale.ROOT);
        if ("disconnected".equals(stage)
                || "stopped".equals(stage)
                || "failed".equals(stage)
                || "idle".equals(stage)) {
            clear();
            return;
        }

        final boolean isReconfiguringStage =
                "reconfiguring".equals(stage) || "awaiting_first_idr".equals(stage);

        if (!visible) {
            if (isReconfiguringStage) {
                this.visible = true;
                this.title = "正在重新协商画面…";
                this.subtitle = "等待桌面端下发首帧画面";
                this.startedAtMs = nowMs;
                this.baselineRendered = Math.max(0L, renderedFrames);
                this.targetWorkMode = 0;
                this.sawNonStreaming = true;
                this.explicitTrigger = false;
            }
            return;
        }

        // Hard timeout guard so the overlay can never get stuck permanently.
        if (startedAtMs > 0L && nowMs >= startedAtMs && (nowMs - startedAtMs) >= TIMEOUT_MS) {
            clear();
            return;
        }

        if (!"streaming".equals(stage)) {
            this.sawNonStreaming = true;
            if (renderedFrames >= 0L && renderedFrames < this.baselineRendered) {
                this.baselineRendered = renderedFrames;
            }
            return;
        }

        if (renderedFrames <= 0L) {
            return;
        }

        final boolean decoderReset = renderedFrames < this.baselineRendered;
        final boolean modeMatchedWithNewFrame =
                this.targetWorkMode > 0
                        && currentWorkMode == this.targetWorkMode
                        && renderedFrames > this.baselineRendered;

        if (this.sawNonStreaming || decoderReset || modeMatchedWithNewFrame) {
            clear();
        }
    }
}
