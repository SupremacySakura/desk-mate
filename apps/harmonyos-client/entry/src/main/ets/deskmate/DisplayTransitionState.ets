/**
 * Pure ArkTS state machine driving the full-screen loading fallback overlay
 * during first-frame negotiation, display work-mode switches (Extended <-> Mirror),
 * orientation switches, host-initiated stream reconfigurations, and mid-stream
 * abnormal render stalls.
 *
 * Kept strictly pure ArkTS (no platform imports) for offline host testing.
 */
export interface DisplayTransitionHealthSample {
  inForegroundWithSurface: boolean;
  workMode: number;
  framesReceived: number;
  framesRendered: number;
  framesDroppedWaitingKeyframe: number;
  lanUnrecoverable: number;
  decoderRecoveries: number;
  waitingForKeyframe: boolean;
  reconnectPending: boolean;
}

export interface SurfaceGenerationResolution {
  generation: number;
  changed: boolean;
  nextNativeSurfaceGen: number;
  nextSurfaceAttached: boolean;
}

/**
 * Resolves the effective surface generation from native monotonic snapshot data,
 * falling back to local boolean attach/detach tracking only for legacy or
 * synthetic snapshots that omit `surface_generation`.
 */
export function resolveSurfaceGeneration(
  nativeSurfaceGeneration: number | undefined,
  surfaceAttached: boolean,
  prevNativeSurfaceGen: number,
  prevSurfaceAttached: boolean,
  fallbackLocalGen: number
): SurfaceGenerationResolution {
  if (
    nativeSurfaceGeneration !== undefined &&
    Number.isFinite(nativeSurfaceGeneration) &&
    nativeSurfaceGeneration >= 0
  ) {
    const normalizedNative: number = Math.floor(nativeSurfaceGeneration);
    return {
      generation: normalizedNative,
      changed: normalizedNative !== prevNativeSurfaceGen,
      nextNativeSurfaceGen: normalizedNative,
      nextSurfaceAttached: surfaceAttached
    };
  }
  const safeFallback: number =
    Number.isFinite(fallbackLocalGen) && fallbackLocalGen >= 0
      ? Math.floor(fallbackLocalGen)
      : 0;
  if (surfaceAttached !== prevSurfaceAttached) {
    return {
      generation: safeFallback + 1,
      changed: true,
      nextNativeSurfaceGen: prevNativeSurfaceGen,
      nextSurfaceAttached: surfaceAttached
    };
  }
  return {
    generation: safeFallback,
    changed: false,
    nextNativeSurfaceGen: prevNativeSurfaceGen,
    nextSurfaceAttached: surfaceAttached
  };
}

export class DisplayTransitionState {
  public static readonly TIMEOUT_MS: number = 10000;
  public static readonly STALL_SHOW_DELAY_MS: number = 1200;
  public static readonly WORK_MODE_EXTENDED: number = 1;
  public static readonly WORK_MODE_KEYBOARD: number = 2;
  public static readonly WORK_MODE_MIRROR: number = 3;
  public static readonly WORK_MODE_DRAWING: number = 4;
  public static readonly WORK_MODE_INPUT_SHARE: number = 5;

  public static readonly READINESS_WAITING: number = 0;
  public static readonly READINESS_PACKETS_RECEIVED: number = 1;
  public static readonly READINESS_DECODED_OUTPUT: number = 2;
  public static readonly READINESS_RENDER_COMMITTED: number = 3;
  public static readonly READINESS_SYSTEM_PRESENTED: number = 4;
  public static readonly READINESS_INPUT_CHANNEL_READY: number = 5;

  private visible: boolean = false;
  private title: string = '';
  private subtitle: string = '';
  private reason: string = 'none';
  private startedAtMs: number = 0;
  private baselineKeyframesRendered: number = 0;
  private baselineFramesRendered: number = 0;
  private baselineDecoderOpens: number = 0;
  private baselineWorkModeAckRevision: number = 0;
  private targetWorkMode: number = 0;
  private sawNonStreaming: boolean = false;

  // Readiness stage and surface generation tracking.
  private readinessStage: number = 0;
  private surfaceGeneration: number = 0;
  private surfaceChangedAwaitingEvidence: boolean = false;
  private lastKeyframesRendered: number = 0;
  private lastDecoderOpens: number = 0;
  private surfaceBaselineKeyframes: number = 0;
  private surfaceBaselineFrames: number = 0;
  private surfaceBaselineDecoderOpens: number = 0;

  // Health tracking for first-frame wait and abnormal stall recovery.
  private lastRenderedCount: number = 0;
  private lastReceivedCount: number = 0;
  private lastWaitingDropsCount: number = 0;
  private lastUnrecoverableCount: number = 0;
  private lastDecoderRecoveriesCount: number = 0;
  private lastRenderProgressAtMs: number = 0;
  private lastWorkModeObserved: number = 0;
  private firstFrameTimedOut: boolean = false;
  private stallTimedOutAtRendered: number = -1;

  public static isVideoMode(workMode: number): boolean {
    return workMode !== DisplayTransitionState.WORK_MODE_KEYBOARD &&
      workMode !== DisplayTransitionState.WORK_MODE_DRAWING &&
      workMode !== DisplayTransitionState.WORK_MODE_INPUT_SHARE;
  }

  /**
   * Returns true once a rendered/keyframe counter advances after a decoder reopen.
   * Works for both cumulative OHOS counters (baseline=5 -> 5 [false] -> 6 [true])
   * and decoders that reset counters to 0 on reopen (baseline=5 -> 0 [false] -> 1 [true]).
   */
  private static hasNewCounterAfterReopen(current: number, baseline: number): boolean {
    return current > baseline || (current > 0 && current < baseline);
  }

  public isVisible(): boolean {
    return this.visible;
  }

  public getTitle(): string {
    return this.title;
  }

  public getSubtitle(): string {
    return this.subtitle;
  }

  public getReason(): string {
    return this.reason;
  }

  public getReadinessStage(): number {
    return this.readinessStage;
  }

  public getReadinessLabel(): string {
    if (this.readinessStage === DisplayTransitionState.READINESS_PACKETS_RECEIVED) {
      return '已收到视频数据，等待解码';
    }
    if (this.readinessStage === DisplayTransitionState.READINESS_DECODED_OUTPUT) {
      return '已完成解码，等待提交渲染';
    }
    if (this.readinessStage === DisplayTransitionState.READINESS_RENDER_COMMITTED) {
      return '画面已提交，等待显示确认';
    }
    if (this.readinessStage === DisplayTransitionState.READINESS_SYSTEM_PRESENTED) {
      return '画面已呈现';
    }
    if (this.readinessStage === DisplayTransitionState.READINESS_INPUT_CHANNEL_READY) {
      return '输入通道已就绪';
    }
    return '等待首帧画面';
  }

  public getSurfaceGeneration(): number {
    return this.surfaceGeneration;
  }

  public onSurfaceGenerationChanged(generation: number, nowMs: number): void {
    const normalized: number = generation > 0 ? generation : 0;
    if (normalized === this.surfaceGeneration) {
      return;
    }
    this.surfaceGeneration = normalized;
    this.readinessStage = DisplayTransitionState.READINESS_WAITING;
    this.surfaceChangedAwaitingEvidence = true;
    this.surfaceBaselineKeyframes = this.lastKeyframesRendered;
    this.surfaceBaselineFrames = this.lastRenderedCount;
    this.surfaceBaselineDecoderOpens = this.lastDecoderOpens;
    this.firstFrameTimedOut = false;
    this.stallTimedOutAtRendered = -1;
    if (this.visible && nowMs > 0) {
      this.startedAtMs = nowMs;
      this.sawNonStreaming = true;
      this.baselineKeyframesRendered = this.lastKeyframesRendered;
      this.baselineFramesRendered = this.lastRenderedCount;
      this.baselineDecoderOpens = this.lastDecoderOpens;
    }
  }

  public onPacketsReceived(surfaceGen: number): void {
    if (surfaceGen !== this.surfaceGeneration) {
      return;
    }
    if (this.readinessStage < DisplayTransitionState.READINESS_PACKETS_RECEIVED) {
      this.readinessStage = DisplayTransitionState.READINESS_PACKETS_RECEIVED;
    }
  }

  public onDecodedOutput(surfaceGen: number): void {
    if (surfaceGen !== this.surfaceGeneration) {
      return;
    }
    if (this.readinessStage < DisplayTransitionState.READINESS_DECODED_OUTPUT) {
      this.readinessStage = DisplayTransitionState.READINESS_DECODED_OUTPUT;
    }
  }

  public onFrameRenderCommitted(surfaceGen: number): void {
    if (surfaceGen !== this.surfaceGeneration) {
      return;
    }
    this.surfaceChangedAwaitingEvidence = false;
    this.firstFrameTimedOut = false;
    this.stallTimedOutAtRendered = -1;
    if (this.readinessStage < DisplayTransitionState.READINESS_RENDER_COMMITTED) {
      this.readinessStage = DisplayTransitionState.READINESS_RENDER_COMMITTED;
    }
    if (this.visible && this.targetWorkMode === 0) {
      this.clearOverlayOnly();
    }
  }

  public onSystemPresented(surfaceGen: number): void {
    if (surfaceGen !== this.surfaceGeneration) {
      return;
    }
    this.surfaceChangedAwaitingEvidence = false;
    this.firstFrameTimedOut = false;
    this.stallTimedOutAtRendered = -1;
    if (this.readinessStage < DisplayTransitionState.READINESS_SYSTEM_PRESENTED) {
      this.readinessStage = DisplayTransitionState.READINESS_SYSTEM_PRESENTED;
    }
    if (this.visible && this.targetWorkMode === 0) {
      this.clearOverlayOnly();
    }
  }

  public beginModeSwitch(
    targetWorkMode: number,
    baselineKeyframesRendered: number,
    baselineDecoderOpens: number,
    baselineWorkModeAckRevision: number,
    nowMs: number
  ): void {
    if (!DisplayTransitionState.isVideoMode(targetWorkMode)) {
      this.clearOverlayOnly();
      this.readinessStage = DisplayTransitionState.READINESS_WAITING;
      this.surfaceChangedAwaitingEvidence = false;
      this.firstFrameTimedOut = false;
      this.stallTimedOutAtRendered = -1;
      return;
    }
    this.visible = true;
    this.reason = 'mode_switch';
    this.targetWorkMode = targetWorkMode;
    this.baselineKeyframesRendered = baselineKeyframesRendered > 0 ? baselineKeyframesRendered : 0;
    this.baselineFramesRendered = this.lastRenderedCount;
    this.baselineDecoderOpens = baselineDecoderOpens > 0 ? baselineDecoderOpens : 0;
    this.baselineWorkModeAckRevision = baselineWorkModeAckRevision > 0 ? baselineWorkModeAckRevision : 0;
    this.startedAtMs = nowMs;
    this.sawNonStreaming = false;
    this.readinessStage = DisplayTransitionState.READINESS_WAITING;
    this.surfaceChangedAwaitingEvidence = false;
    this.firstFrameTimedOut = false;
    this.stallTimedOutAtRendered = -1;
    if (targetWorkMode === DisplayTransitionState.WORK_MODE_MIRROR) {
      this.title = '正在切换为镜像主屏…';
      this.subtitle = '正在重新协商分辨率与首帧画面';
    } else if (targetWorkMode === DisplayTransitionState.WORK_MODE_EXTENDED) {
      this.title = '正在切换为扩展副屏…';
      this.subtitle = '正在重新协商分辨率与首帧画面';
    } else {
      this.title = '正在切换显示模式…';
      this.subtitle = '正在重新协商分辨率与首帧画面';
    }
  }

  public beginOrientationSwitch(
    targetPortrait: boolean,
    baselineKeyframesRendered: number,
    baselineDecoderOpens: number,
    nowMs: number
  ): void {
    this.visible = true;
    this.reason = 'orientation_switch';
    this.targetWorkMode = 0;
    this.baselineKeyframesRendered = baselineKeyframesRendered > 0 ? baselineKeyframesRendered : 0;
    this.baselineFramesRendered = this.lastRenderedCount;
    this.baselineDecoderOpens = baselineDecoderOpens > 0 ? baselineDecoderOpens : 0;
    this.baselineWorkModeAckRevision = 0;
    this.startedAtMs = nowMs;
    this.sawNonStreaming = false;
    this.readinessStage = DisplayTransitionState.READINESS_WAITING;
    this.surfaceChangedAwaitingEvidence = false;
    this.firstFrameTimedOut = false;
    this.stallTimedOutAtRendered = -1;
    this.title = targetPortrait ? '正在切换为竖屏副屏…' : '正在切换为横屏副屏…';
    this.subtitle = '正在重新协商分辨率与首帧画面';
  }

  public onWorkModeRejected(): void {
    this.clearOverlayOnly();
  }

  public clear(): void {
    this.clearOverlayOnly();
    this.readinessStage = DisplayTransitionState.READINESS_WAITING;
    this.surfaceChangedAwaitingEvidence = false;
    this.lastKeyframesRendered = 0;
    this.lastDecoderOpens = 0;
    this.surfaceBaselineKeyframes = 0;
    this.surfaceBaselineFrames = 0;
    this.surfaceBaselineDecoderOpens = 0;
    this.lastRenderedCount = 0;
    this.lastReceivedCount = 0;
    this.lastWaitingDropsCount = 0;
    this.lastUnrecoverableCount = 0;
    this.lastDecoderRecoveriesCount = 0;
    this.lastRenderProgressAtMs = 0;
    this.lastWorkModeObserved = 0;
    this.firstFrameTimedOut = false;
    this.stallTimedOutAtRendered = -1;
  }

  private clearOverlayOnly(): void {
    this.visible = false;
    this.title = '';
    this.subtitle = '';
    this.reason = 'none';
    this.startedAtMs = 0;
    this.baselineKeyframesRendered = 0;
    this.baselineFramesRendered = 0;
    this.baselineDecoderOpens = 0;
    this.baselineWorkModeAckRevision = 0;
    this.targetWorkMode = 0;
    this.sawNonStreaming = false;
  }

  private syncHealthBaselines(health: DisplayTransitionHealthSample, nowMs: number): void {
    this.lastRenderedCount = health.framesRendered > 0 ? health.framesRendered : 0;
    this.lastReceivedCount = health.framesReceived > 0 ? health.framesReceived : 0;
    this.lastWaitingDropsCount =
      health.framesDroppedWaitingKeyframe > 0 ? health.framesDroppedWaitingKeyframe : 0;
    this.lastUnrecoverableCount =
      health.lanUnrecoverable > 0 ? health.lanUnrecoverable : 0;
    this.lastDecoderRecoveriesCount =
      health.decoderRecoveries > 0 ? health.decoderRecoveries : 0;
    this.lastRenderProgressAtMs = nowMs;
  }

  private stallSubtitle(health: DisplayTransitionHealthSample): string {
    if (health.waitingForKeyframe) {
      return '等待关键帧以恢复画面';
    }
    if (health.reconnectPending) {
      return '正在重连并等待画面恢复';
    }
    return '等待桌面端恢复画面下发';
  }

  public onSessionSample(
    isDisplayPage: boolean,
    connected: boolean,
    sessionStage: string,
    currentWorkMode: number,
    keyframesRendered: number,
    decoderOpens: number,
    workModeAckRevision: number,
    nowMs: number,
    health?: DisplayTransitionHealthSample,
    surfaceGeneration?: number
  ): void {
    if (!isDisplayPage || !connected) {
      this.clear();
      return;
    }

    const stage = (sessionStage || '').trim().toLowerCase();
    if (stage === 'disconnected' || stage === 'stopped' || stage === 'failed' || stage === 'idle') {
      this.clear();
      return;
    }

    const effectiveWorkMode: number =
      health !== undefined && health.workMode > 0 ? health.workMode : currentWorkMode;
    const isVideoMode: boolean = DisplayTransitionState.isVideoMode(effectiveWorkMode);
    const modeChanged: boolean =
      this.lastWorkModeObserved !== 0 && effectiveWorkMode !== this.lastWorkModeObserved;
    this.lastWorkModeObserved = effectiveWorkMode;
    const isReconfiguringStage = (stage === 'reconfiguring' || stage === 'awaiting_first_idr');

    if (!isVideoMode) {
      if (health !== undefined) {
        this.syncHealthBaselines(health, nowMs);
      }
      this.clearOverlayOnly();
      this.surfaceChangedAwaitingEvidence = false;
      this.readinessStage = DisplayTransitionState.READINESS_INPUT_CHANNEL_READY;
      this.firstFrameTimedOut = false;
      this.stallTimedOutAtRendered = -1;
      return;
    }

    if (surfaceGeneration !== undefined && surfaceGeneration !== this.surfaceGeneration) {
      return;
    }

    const safeKeyframes: number = keyframesRendered > 0 ? keyframesRendered : 0;
    const safeDecoderOpens: number = decoderOpens > 0 ? decoderOpens : 0;
    this.lastKeyframesRendered = safeKeyframes;
    this.lastDecoderOpens = safeDecoderOpens;

    // Update render progress tracking whenever a full health sample is supplied.
    let renderAdvanced: boolean = false;
    let abnormalActivity: boolean = false;
    let stallElapsedMs: number = 0;

    if (health !== undefined) {
      const renderedNow: number = health.framesRendered > 0 ? health.framesRendered : 0;
      const receivedNow: number = health.framesReceived > 0 ? health.framesReceived : 0;
      const waitingDropsNow: number =
        health.framesDroppedWaitingKeyframe > 0 ? health.framesDroppedWaitingKeyframe : 0;
      const unrecoverableNow: number =
        health.lanUnrecoverable > 0 ? health.lanUnrecoverable : 0;
      const recoveriesNow: number =
        health.decoderRecoveries > 0 ? health.decoderRecoveries : 0;

      if (!isVideoMode || !health.inForegroundWithSurface || modeChanged) {
        this.syncHealthBaselines(health, nowMs);
        if (!isVideoMode) {
          this.clearOverlayOnly();
          this.firstFrameTimedOut = false;
          this.stallTimedOutAtRendered = -1;
          return;
        }
        if (this.reason === 'stall_recovery') {
          this.clearOverlayOnly();
        }
      } else if (renderedNow > 0 && renderedNow !== this.lastRenderedCount) {
        if (renderedNow > this.lastRenderedCount) {
          renderAdvanced = true;
        }
        this.syncHealthBaselines(health, nowMs);
        this.firstFrameTimedOut = false;
        this.stallTimedOutAtRendered = -1;
      } else if (renderedNow === 0) {
        this.syncHealthBaselines(health, nowMs);
      } else {
        // Same positive rendered count: detect abnormal activity vs static desktop.
        if (this.lastRenderProgressAtMs === 0) {
          this.lastRenderProgressAtMs = nowMs;
        }
        if (receivedNow < this.lastReceivedCount) {
          this.lastReceivedCount = receivedNow;
        }
        if (waitingDropsNow < this.lastWaitingDropsCount) {
          this.lastWaitingDropsCount = waitingDropsNow;
        }
        if (unrecoverableNow < this.lastUnrecoverableCount) {
          this.lastUnrecoverableCount = unrecoverableNow;
        }
        if (recoveriesNow < this.lastDecoderRecoveriesCount) {
          this.lastDecoderRecoveriesCount = recoveriesNow;
        }
        const hasCounterActivity: boolean =
          receivedNow > this.lastReceivedCount ||
          waitingDropsNow > this.lastWaitingDropsCount ||
          unrecoverableNow > this.lastUnrecoverableCount ||
          recoveriesNow > this.lastDecoderRecoveriesCount;
        abnormalActivity =
          health.waitingForKeyframe ||
          health.reconnectPending ||
          isReconfiguringStage ||
          hasCounterActivity;
        if (!abnormalActivity || stage === 'paused') {
          // Normal static desktop or explicit pause: never show stall overlay.
          this.lastRenderProgressAtMs = nowMs;
          abnormalActivity = false;
        } else {
          stallElapsedMs = nowMs >= this.lastRenderProgressAtMs
            ? (nowMs - this.lastRenderProgressAtMs)
            : 0;
        }
      }
    }

    if (!this.visible) {
      if (health !== undefined && isVideoMode && health.inForegroundWithSurface) {
        const renderedNow: number = health.framesRendered > 0 ? health.framesRendered : 0;
        if (renderedNow <= 0 || this.surfaceChangedAwaitingEvidence) {
          if (this.surfaceChangedAwaitingEvidence) {
            const newEvidenceAfterSurface: boolean =
              renderedNow > this.surfaceBaselineFrames ||
              (safeKeyframes > this.surfaceBaselineKeyframes && renderedNow > 0) ||
              (safeDecoderOpens > this.surfaceBaselineDecoderOpens &&
                (DisplayTransitionState.hasNewCounterAfterReopen(
                  renderedNow,
                  this.surfaceBaselineFrames
                ) ||
                  (DisplayTransitionState.hasNewCounterAfterReopen(
                    safeKeyframes,
                    this.surfaceBaselineKeyframes
                  ) &&
                    renderedNow > 0)));
            if (newEvidenceAfterSurface) {
              this.surfaceChangedAwaitingEvidence = false;
              if (this.readinessStage < DisplayTransitionState.READINESS_RENDER_COMMITTED) {
                this.readinessStage = DisplayTransitionState.READINESS_RENDER_COMMITTED;
              }
              return;
            }
          }
          if (!this.firstFrameTimedOut) {
            this.visible = true;
            this.reason = 'first_frame';
            this.title = '正在协商画面…';
            this.subtitle = '等待桌面端下发首帧画面';
            this.startedAtMs = nowMs;
            this.baselineKeyframesRendered = safeKeyframes;
            this.baselineFramesRendered = this.surfaceChangedAwaitingEvidence ? this.surfaceBaselineFrames : 0;
            this.baselineDecoderOpens = safeDecoderOpens;
            this.baselineWorkModeAckRevision = workModeAckRevision > 0 ? workModeAckRevision : 0;
            this.targetWorkMode = 0;
            this.sawNonStreaming = stage !== 'streaming';
          }
          return;
        }
        if (stage === 'streaming' && !isReconfiguringStage &&
            this.readinessStage < DisplayTransitionState.READINESS_RENDER_COMMITTED) {
          this.readinessStage = DisplayTransitionState.READINESS_RENDER_COMMITTED;
        }
        if (isReconfiguringStage) {
          this.visible = true;
          this.reason = 'reconfigure';
          this.title = '正在重新协商画面…';
          this.subtitle = '等待桌面端下发首帧画面';
          this.startedAtMs = nowMs;
          this.baselineKeyframesRendered = keyframesRendered > 0 ? keyframesRendered : 0;
          this.baselineFramesRendered = renderedNow;
          this.baselineDecoderOpens = decoderOpens > 0 ? decoderOpens : 0;
          this.baselineWorkModeAckRevision = workModeAckRevision > 0 ? workModeAckRevision : 0;
          this.targetWorkMode = 0;
          this.sawNonStreaming = true;
          this.readinessStage = DisplayTransitionState.READINESS_WAITING;
          this.surfaceChangedAwaitingEvidence = false;
          return;
        }
        const shouldShowStall: boolean =
          abnormalActivity &&
          this.stallTimedOutAtRendered !== renderedNow &&
          (health.reconnectPending ||
            stallElapsedMs >= DisplayTransitionState.STALL_SHOW_DELAY_MS);
        if (shouldShowStall) {
          this.visible = true;
          this.reason = 'stall_recovery';
          this.title = '正在恢复画面…';
          this.subtitle = this.stallSubtitle(health);
          this.startedAtMs = nowMs;
          this.baselineKeyframesRendered = keyframesRendered > 0 ? keyframesRendered : 0;
          this.baselineFramesRendered = renderedNow;
          this.baselineDecoderOpens = decoderOpens > 0 ? decoderOpens : 0;
          this.baselineWorkModeAckRevision = workModeAckRevision > 0 ? workModeAckRevision : 0;
          this.targetWorkMode = 0;
          this.sawNonStreaming = stage !== 'streaming';
          return;
        }
      }
      if (isReconfiguringStage) {
        this.visible = true;
        this.reason = 'reconfigure';
        this.title = '正在重新协商画面…';
        this.subtitle = '等待桌面端下发首帧画面';
        this.startedAtMs = nowMs;
        this.baselineKeyframesRendered = keyframesRendered > 0 ? keyframesRendered : 0;
        this.baselineFramesRendered = health !== undefined && health.framesRendered > 0 ? health.framesRendered : 0;
        this.baselineDecoderOpens = decoderOpens > 0 ? decoderOpens : 0;
        this.baselineWorkModeAckRevision = workModeAckRevision > 0 ? workModeAckRevision : 0;
        this.targetWorkMode = 0;
        this.sawNonStreaming = true;
        this.readinessStage = DisplayTransitionState.READINESS_WAITING;
        this.surfaceChangedAwaitingEvidence = false;
      }
      return;
    }

    // Hard timeout guard so the overlay can never get stuck permanently.
    if (this.startedAtMs > 0 && nowMs >= this.startedAtMs &&
        (nowMs - this.startedAtMs) >= DisplayTransitionState.TIMEOUT_MS) {
      if (this.reason === 'first_frame') {
        this.firstFrameTimedOut = true;
      } else if (this.reason === 'stall_recovery') {
        this.stallTimedOutAtRendered = this.baselineFramesRendered;
      }
      this.clearOverlayOnly();
      return;
    }

    // Keep recovery subtitle fresh while waiting.
    if (this.reason === 'stall_recovery' && health !== undefined && abnormalActivity) {
      this.subtitle = this.stallSubtitle(health);
    }

    if (stage !== 'streaming') {
      this.sawNonStreaming = true;
      if (decoderOpens === this.baselineDecoderOpens &&
          keyframesRendered >= 0 &&
          keyframesRendered < this.baselineKeyframesRendered) {
        this.baselineKeyframesRendered = keyframesRendered;
      }
      return;
    }

    const decoderReopened = decoderOpens > this.baselineDecoderOpens;
    const renderedNowForClear: number =
      health !== undefined && health.framesRendered > 0 ? health.framesRendered : 0;

    if (this.surfaceChangedAwaitingEvidence) {
      const decoderReopenedAfterSurface: boolean =
        safeDecoderOpens > this.surfaceBaselineDecoderOpens;
      const newFrameAfterSurface: boolean =
        renderedNowForClear > this.surfaceBaselineFrames ||
        safeKeyframes > this.surfaceBaselineKeyframes ||
        (decoderReopenedAfterSurface &&
          (DisplayTransitionState.hasNewCounterAfterReopen(
            renderedNowForClear,
            this.surfaceBaselineFrames
          ) ||
            DisplayTransitionState.hasNewCounterAfterReopen(
              safeKeyframes,
              this.surfaceBaselineKeyframes
            )));
      if (!newFrameAfterSurface) {
        return;
      }
      this.surfaceChangedAwaitingEvidence = false;
    }

    if (this.reason === 'first_frame') {
      if (renderedNowForClear > this.baselineFramesRendered ||
          (decoderReopened &&
            DisplayTransitionState.hasNewCounterAfterReopen(
              renderedNowForClear,
              this.baselineFramesRendered
            ))) {
        if (this.readinessStage < DisplayTransitionState.READINESS_RENDER_COMMITTED) {
          this.readinessStage = DisplayTransitionState.READINESS_RENDER_COMMITTED;
        }
        this.clearOverlayOnly();
      }
      return;
    }

    if (this.reason === 'stall_recovery') {
      if (renderAdvanced ||
          renderedNowForClear > this.baselineFramesRendered ||
          (decoderReopened &&
            DisplayTransitionState.hasNewCounterAfterReopen(
              renderedNowForClear,
              this.baselineFramesRendered
            ))) {
        if (this.readinessStage < DisplayTransitionState.READINESS_RENDER_COMMITTED) {
          this.readinessStage = DisplayTransitionState.READINESS_RENDER_COMMITTED;
        }
        this.clearOverlayOnly();
      }
      return;
    }

    const newDecoderKeyframeRendered =
      decoderReopened &&
      DisplayTransitionState.hasNewCounterAfterReopen(
        safeKeyframes,
        this.baselineKeyframesRendered
      );
    const sameDecoderKeyframeRendered =
      !decoderReopened && safeKeyframes > this.baselineKeyframesRendered;

    if (this.targetWorkMode > 0) {
      const ackOrTransitionObserved =
        workModeAckRevision > this.baselineWorkModeAckRevision ||
        this.sawNonStreaming ||
        decoderReopened;
      if (effectiveWorkMode === this.targetWorkMode &&
          ackOrTransitionObserved &&
          (newDecoderKeyframeRendered || sameDecoderKeyframeRendered)) {
        if (this.readinessStage < DisplayTransitionState.READINESS_RENDER_COMMITTED) {
          this.readinessStage = DisplayTransitionState.READINESS_RENDER_COMMITTED;
        }
        this.clearOverlayOnly();
      }
      return;
    }

    if (newDecoderKeyframeRendered || (this.sawNonStreaming && sameDecoderKeyframeRendered)) {
      if (this.readinessStage < DisplayTransitionState.READINESS_RENDER_COMMITTED) {
        this.readinessStage = DisplayTransitionState.READINESS_RENDER_COMMITTED;
      }
      this.clearOverlayOnly();
    }
  }
}
