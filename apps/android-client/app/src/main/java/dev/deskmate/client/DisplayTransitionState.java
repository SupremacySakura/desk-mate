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
    public static final long TIMEOUT_MS = 10000L;
    public static final int WORK_MODE_EXTENDED = 1;
    public static final int WORK_MODE_MIRROR = 3;

    private boolean visible = false;
    private String title = "";
    private String subtitle = "";
    private long startedAtMs = 0L;
    private long baselineKeyframesRendered = 0L;
    private long baselineDecoderOpens = 0L;
    private long baselineWorkModeAckRevision = 0L;
    private int targetWorkMode = 0;
    private boolean sawNonStreaming = false;

    public boolean isVisible() {
        return visible;
    }

    public String getTitle() {
        return title;
    }

    public String getSubtitle() {
        return subtitle;
    }

    public void beginModeSwitch(
            int targetWorkMode,
            long baselineKeyframesRendered,
            long baselineDecoderOpens,
            long baselineWorkModeAckRevision,
            long nowMs) {
        this.visible = true;
        this.targetWorkMode = targetWorkMode;
        this.baselineKeyframesRendered = Math.max(0L, baselineKeyframesRendered);
        this.baselineDecoderOpens = Math.max(0L, baselineDecoderOpens);
        this.baselineWorkModeAckRevision = Math.max(0L, baselineWorkModeAckRevision);
        this.startedAtMs = nowMs;
        this.sawNonStreaming = false;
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

    public void beginOrientationSwitch(
            boolean targetPortrait,
            long baselineKeyframesRendered,
            long baselineDecoderOpens,
            long nowMs) {
        this.visible = true;
        this.targetWorkMode = 0;
        this.baselineKeyframesRendered = Math.max(0L, baselineKeyframesRendered);
        this.baselineDecoderOpens = Math.max(0L, baselineDecoderOpens);
        this.baselineWorkModeAckRevision = 0L;
        this.startedAtMs = nowMs;
        this.sawNonStreaming = false;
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
        this.baselineKeyframesRendered = 0L;
        this.baselineDecoderOpens = 0L;
        this.baselineWorkModeAckRevision = 0L;
        this.targetWorkMode = 0;
        this.sawNonStreaming = false;
    }

    public void onSessionSample(
            boolean isDisplayPage,
            boolean connected,
            String sessionStage,
            int currentWorkMode,
            long keyframesRendered,
            long decoderOpens,
            long workModeAckRevision,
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
                this.baselineKeyframesRendered = Math.max(0L, keyframesRendered);
                this.baselineDecoderOpens = Math.max(0L, decoderOpens);
                this.baselineWorkModeAckRevision = Math.max(0L, workModeAckRevision);
                this.targetWorkMode = 0;
                this.sawNonStreaming = true;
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
            if (decoderOpens == this.baselineDecoderOpens
                    && keyframesRendered >= 0L
                    && keyframesRendered < this.baselineKeyframesRendered) {
                this.baselineKeyframesRendered = keyframesRendered;
            }
            return;
        }

        final boolean decoderReopened = decoderOpens > this.baselineDecoderOpens;
        final boolean newDecoderKeyframeRendered = decoderReopened && keyframesRendered > 0L;
        final boolean sameDecoderKeyframeRendered =
                !decoderReopened && keyframesRendered > this.baselineKeyframesRendered;

        if (this.targetWorkMode > 0) {
            final boolean ackOrTransitionObserved =
                    workModeAckRevision > this.baselineWorkModeAckRevision
                            || this.sawNonStreaming
                            || decoderReopened;
            if (currentWorkMode == this.targetWorkMode
                    && ackOrTransitionObserved
                    && (newDecoderKeyframeRendered || sameDecoderKeyframeRendered)) {
                clear();
            }
            return;
        }

        if (newDecoderKeyframeRendered
                || (this.sawNonStreaming && sameDecoderKeyframeRendered)) {
            clear();
        }
    }
}
