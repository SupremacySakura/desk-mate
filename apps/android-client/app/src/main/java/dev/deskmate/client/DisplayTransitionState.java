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
    public static final int WORK_MODE_KEYBOARD = 2;
    public static final int WORK_MODE_MIRROR = 3;
    public static final int WORK_MODE_DRAWING = 4;
    public static final int WORK_MODE_INPUT_SHARE = 5;

    public static final int READINESS_WAITING = 0;
    public static final int READINESS_PACKETS_RECEIVED = 1;
    public static final int READINESS_DECODED_OUTPUT = 2;
    public static final int READINESS_RENDER_COMMITTED = 3;
    public static final int READINESS_SYSTEM_PRESENTED = 4;
    public static final int READINESS_INPUT_CHANNEL_READY = 5;

    private boolean visible = false;
    private String title = "";
    private String subtitle = "";
    private long startedAtMs = 0L;
    private long baselineKeyframesRendered = 0L;
    private long baselineDecoderOpens = 0L;
    private long baselineWorkModeAckRevision = 0L;
    private int targetWorkMode = 0;
    private boolean sawNonStreaming = false;

    private int readinessStage = READINESS_WAITING;
    private long surfaceGeneration = 0L;
    private boolean surfaceChangedAwaitingEvidence = false;
    private long lastKeyframesRendered = 0L;
    private long lastDecoderOpens = 0L;
    private long surfaceBaselineKeyframes = 0L;
    private long surfaceBaselineDecoderOpens = 0L;

    public static boolean isVideoMode(int workMode) {
        return workMode != WORK_MODE_KEYBOARD
                && workMode != WORK_MODE_DRAWING
                && workMode != WORK_MODE_INPUT_SHARE;
    }

    public boolean isVisible() {
        return visible;
    }

    public String getTitle() {
        return title;
    }

    public String getSubtitle() {
        return subtitle;
    }

    public int getReadinessStage() {
        return readinessStage;
    }

    public String getReadinessLabel() {
        switch (readinessStage) {
            case READINESS_PACKETS_RECEIVED:
                return "已收到视频数据，等待解码";
            case READINESS_DECODED_OUTPUT:
                return "已完成解码，等待提交渲染";
            case READINESS_RENDER_COMMITTED:
                return "画面已提交，等待显示确认";
            case READINESS_SYSTEM_PRESENTED:
                return "画面已呈现";
            case READINESS_INPUT_CHANNEL_READY:
                return "输入通道已就绪";
            default:
                return "等待首帧画面";
        }
    }

    public long getSurfaceGeneration() {
        return surfaceGeneration;
    }

    public void onSurfaceGenerationChanged(long generation, long nowMs) {
        final long normalized = Math.max(0L, generation);
        if (normalized == this.surfaceGeneration) {
            return;
        }
        this.surfaceGeneration = normalized;
        this.readinessStage = READINESS_WAITING;
        this.surfaceChangedAwaitingEvidence = true;
        this.surfaceBaselineKeyframes = this.lastKeyframesRendered;
        this.surfaceBaselineDecoderOpens = this.lastDecoderOpens;
        if (this.visible && nowMs > 0L) {
            this.startedAtMs = nowMs;
            this.sawNonStreaming = true;
            this.baselineKeyframesRendered = this.lastKeyframesRendered;
            this.baselineDecoderOpens = this.lastDecoderOpens;
        }
    }

    public void onPacketsReceived(long surfaceGen) {
        if (surfaceGen != this.surfaceGeneration) {
            return;
        }
        if (this.readinessStage < READINESS_PACKETS_RECEIVED) {
            this.readinessStage = READINESS_PACKETS_RECEIVED;
        }
    }

    public void onDecodedOutput(long surfaceGen) {
        if (surfaceGen != this.surfaceGeneration) {
            return;
        }
        if (this.readinessStage < READINESS_DECODED_OUTPUT) {
            this.readinessStage = READINESS_DECODED_OUTPUT;
        }
    }

    public void onFrameRenderCommitted(long surfaceGen) {
        if (surfaceGen != this.surfaceGeneration) {
            return;
        }
        this.surfaceChangedAwaitingEvidence = false;
        if (this.readinessStage < READINESS_RENDER_COMMITTED) {
            this.readinessStage = READINESS_RENDER_COMMITTED;
        }
        if (this.visible && this.targetWorkMode == 0) {
            clearOverlayOnly();
        }
    }

    public void onSystemPresented(long surfaceGen) {
        if (surfaceGen != this.surfaceGeneration) {
            return;
        }
        this.surfaceChangedAwaitingEvidence = false;
        if (this.readinessStage < READINESS_SYSTEM_PRESENTED) {
            this.readinessStage = READINESS_SYSTEM_PRESENTED;
        }
        if (this.visible && this.targetWorkMode == 0) {
            clearOverlayOnly();
        }
    }

    public void beginModeSwitch(
            int targetWorkMode,
            long baselineKeyframesRendered,
            long baselineDecoderOpens,
            long baselineWorkModeAckRevision,
            long nowMs) {
        if (!isVideoMode(targetWorkMode)) {
            clearOverlayOnly();
            this.readinessStage = READINESS_WAITING;
            this.surfaceChangedAwaitingEvidence = false;
            return;
        }
        this.visible = true;
        this.targetWorkMode = targetWorkMode;
        this.baselineKeyframesRendered = Math.max(0L, baselineKeyframesRendered);
        this.baselineDecoderOpens = Math.max(0L, baselineDecoderOpens);
        this.baselineWorkModeAckRevision = Math.max(0L, baselineWorkModeAckRevision);
        this.startedAtMs = nowMs;
        this.sawNonStreaming = false;
        this.readinessStage = READINESS_WAITING;
        this.surfaceChangedAwaitingEvidence = false;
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
        this.readinessStage = READINESS_WAITING;
        this.surfaceChangedAwaitingEvidence = false;
        this.title = targetPortrait ? "正在切换为竖屏副屏…" : "正在切换为横屏副屏…";
        this.subtitle = "正在重新协商分辨率与首帧画面";
    }

    public void onWorkModeRejected() {
        clearOverlayOnly();
    }

    public void clear() {
        clearOverlayOnly();
        this.readinessStage = READINESS_WAITING;
        this.surfaceChangedAwaitingEvidence = false;
        this.lastKeyframesRendered = 0L;
        this.lastDecoderOpens = 0L;
        this.surfaceBaselineKeyframes = 0L;
        this.surfaceBaselineDecoderOpens = 0L;
    }

    private void clearOverlayOnly() {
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
        onSessionSampleInternal(
                isDisplayPage,
                connected,
                sessionStage,
                currentWorkMode,
                keyframesRendered,
                decoderOpens,
                workModeAckRevision,
                nowMs,
                false,
                this.surfaceGeneration);
    }

    public void onSessionSample(
            boolean isDisplayPage,
            boolean connected,
            String sessionStage,
            int currentWorkMode,
            long keyframesRendered,
            long decoderOpens,
            long workModeAckRevision,
            long nowMs,
            long sampleSurfaceGeneration) {
        onSessionSampleInternal(
                isDisplayPage,
                connected,
                sessionStage,
                currentWorkMode,
                keyframesRendered,
                decoderOpens,
                workModeAckRevision,
                nowMs,
                true,
                sampleSurfaceGeneration);
    }

    private void onSessionSampleInternal(
            boolean isDisplayPage,
            boolean connected,
            String sessionStage,
            int currentWorkMode,
            long keyframesRendered,
            long decoderOpens,
            long workModeAckRevision,
            long nowMs,
            boolean hasSurfaceGeneration,
            long sampleSurfaceGeneration) {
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

        if (!isVideoMode(currentWorkMode)) {
            clearOverlayOnly();
            this.surfaceChangedAwaitingEvidence = false;
            this.readinessStage = READINESS_INPUT_CHANNEL_READY;
            return;
        }

        if (hasSurfaceGeneration && sampleSurfaceGeneration != this.surfaceGeneration) {
            return;
        }

        final long safeKeyframes = Math.max(0L, keyframesRendered);
        final long safeDecoderOpens = Math.max(0L, decoderOpens);
        this.lastKeyframesRendered = safeKeyframes;
        this.lastDecoderOpens = safeDecoderOpens;

        final boolean isReconfiguringStage =
                "reconfiguring".equals(stage) || "awaiting_first_idr".equals(stage);

        if (!visible) {
            if (isReconfiguringStage) {
                this.visible = true;
                this.title = "正在重新协商画面…";
                this.subtitle = "等待桌面端下发首帧画面";
                this.startedAtMs = nowMs;
                this.baselineKeyframesRendered = safeKeyframes;
                this.baselineDecoderOpens = safeDecoderOpens;
                this.baselineWorkModeAckRevision = Math.max(0L, workModeAckRevision);
                this.targetWorkMode = 0;
                this.sawNonStreaming = true;
                this.readinessStage = READINESS_WAITING;
                this.surfaceChangedAwaitingEvidence = false;
            } else if ("streaming".equals(stage)
                    && !this.surfaceChangedAwaitingEvidence
                    && safeKeyframes > 0L
                    && this.readinessStage < READINESS_RENDER_COMMITTED) {
                this.readinessStage = READINESS_RENDER_COMMITTED;
            }
            return;
        }

        // Hard timeout guard so the overlay can never get stuck permanently.
        if (startedAtMs > 0L && nowMs >= startedAtMs && (nowMs - startedAtMs) >= TIMEOUT_MS) {
            clearOverlayOnly();
            return;
        }

        if (!"streaming".equals(stage)) {
            this.sawNonStreaming = true;
            if (safeDecoderOpens == this.baselineDecoderOpens
                    && safeKeyframes < this.baselineKeyframesRendered) {
                this.baselineKeyframesRendered = safeKeyframes;
            }
            return;
        }

        if (this.surfaceChangedAwaitingEvidence) {
            final boolean decoderReopenedAfterSurface =
                    safeDecoderOpens > this.surfaceBaselineDecoderOpens;
            final boolean newFrameAfterSurface =
                    safeKeyframes > this.surfaceBaselineKeyframes
                            || (decoderReopenedAfterSurface && safeKeyframes > 0L);
            if (!newFrameAfterSurface) {
                return;
            }
            this.surfaceChangedAwaitingEvidence = false;
        }

        final boolean decoderReopened = safeDecoderOpens > this.baselineDecoderOpens;
        final boolean newDecoderKeyframeRendered = decoderReopened && safeKeyframes > 0L;
        final boolean sameDecoderKeyframeRendered =
                !decoderReopened && safeKeyframes > this.baselineKeyframesRendered;

        if (this.targetWorkMode > 0) {
            final boolean ackOrTransitionObserved =
                    workModeAckRevision > this.baselineWorkModeAckRevision
                            || this.sawNonStreaming
                            || decoderReopened;
            if (currentWorkMode == this.targetWorkMode
                    && ackOrTransitionObserved
                    && (newDecoderKeyframeRendered || sameDecoderKeyframeRendered)) {
                if (this.readinessStage < READINESS_RENDER_COMMITTED) {
                    this.readinessStage = READINESS_RENDER_COMMITTED;
                }
                clearOverlayOnly();
            }
            return;
        }

        if (newDecoderKeyframeRendered
                || (this.sawNonStreaming && sameDecoderKeyframeRendered)) {
            if (this.readinessStage < READINESS_RENDER_COMMITTED) {
                this.readinessStage = READINESS_RENDER_COMMITTED;
            }
            clearOverlayOnly();
        }
    }
}
