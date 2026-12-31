export const DISPLAY_RENDER_DEAD_TIMEOUT_MS: number = 4000;
export const DISPLAY_LOCAL_RECOVERY_GRACE_MS: number = 2500;
export const DISPLAY_RECENT_ACTIVITY_WINDOW_MS: number = 1500;
export const DISPLAY_MAX_AUTO_RECONNECT_ATTEMPTS: number = 1;
export const DISPLAY_HEALTHY_RESET_MIN_FRAMES: number = 30;
export const DISPLAY_HEALTHY_RESET_MIN_DURATION_MS: number = 5000;
export const DISPLAY_LAN_RECOVERY_BUDGET_MS: number = 20000;

export function isSessionRecovering(sessionState: string, activeTransport: string): boolean {
  const s: string = (sessionState || '').trim().toLowerCase();
  const t: string = (activeTransport || '').trim().toLowerCase();
  return s === 'reconnecting' ||
    s === 'connecting' ||
    s === 'handshaking' ||
    t === 'lan_connecting';
}

export function isTerminalDisplaySession(sessionState: string): boolean {
  const s: string = (sessionState || '').trim().toLowerCase();
  return s === 'disconnected' ||
    s === 'stopped' ||
    s === 'failed' ||
    s === 'error' ||
    s === 'idle';
}

export interface DisplayRecoveryWatchdogSample {
  nowMs: number;
  isLanTransport: boolean;
  isStreaming: boolean;
  inForegroundWithSurface: boolean;
  workMode: number;
  fps: number;
  framesReceived: number;
  framesDroppedWaitingKeyframe: number;
  framesSubmitted: number;
  framesRendered: number;
  lanUnrecoverable: number;
  decoderRecoveries: number;
  waitingForKeyframe: boolean;
}

export interface DisplayHealthyRenderSample {
  nowMs: number;
  isStreaming: boolean;
  inForegroundWithSurface: boolean;
  reconnectPending: boolean;
  renderDead: boolean;
  renderActive: boolean;
  framesRendered: number;
  decoderRecoveries: number;
}

export class DisplayAutoReconnectPolicy {
  private attempts: number = 0;
  private healthyActive: boolean = false;
  private healthyStartAtMs: number = 0;
  private healthyStartRendered: number = 0;
  private healthyStartRecoveries: number = 0;
  private lastRenderedSeen: number = 0;
  private lastRecoveriesSeen: number = 0;

  getAttempts(): number {
    return this.attempts;
  }

  resetForNewLinkOrManualReconnect(): void {
    this.attempts = 0;
    this.clearHealthyWindow();
  }

  clearHealthyWindow(): void {
    this.healthyActive = false;
    this.healthyStartAtMs = 0;
    this.healthyStartRendered = 0;
    this.healthyStartRecoveries = 0;
    this.lastRenderedSeen = 0;
    this.lastRecoveriesSeen = 0;
  }

  canAutoReconnect(enabled: boolean): boolean {
    return enabled && this.attempts < DISPLAY_MAX_AUTO_RECONNECT_ATTEMPTS;
  }

  consumeAutoReconnectAttempt(enabled: boolean): boolean {
    if (!this.canAutoReconnect(enabled)) {
      return false;
    }
    this.attempts += 1;
    this.clearHealthyWindow();
    return true;
  }

  observeRenderSample(sample: DisplayHealthyRenderSample): boolean {
    if (this.attempts === 0) {
      this.clearHealthyWindow();
      this.lastRenderedSeen = sample.framesRendered;
      this.lastRecoveriesSeen = sample.decoderRecoveries;
      return false;
    }

    const canCountHealthy: boolean =
      sample.isStreaming &&
      sample.inForegroundWithSurface &&
      !sample.reconnectPending &&
      !sample.renderDead &&
      sample.renderActive &&
      sample.framesRendered > 0;

    if (!canCountHealthy) {
      this.clearHealthyWindow();
      return false;
    }

    if (!this.healthyActive) {
      this.healthyActive = true;
      this.healthyStartAtMs = sample.nowMs;
      this.healthyStartRendered = sample.framesRendered;
      this.healthyStartRecoveries = sample.decoderRecoveries;
      this.lastRenderedSeen = sample.framesRendered;
      this.lastRecoveriesSeen = sample.decoderRecoveries;
      return false;
    }

    if (sample.framesRendered < this.lastRenderedSeen ||
        sample.decoderRecoveries !== this.healthyStartRecoveries ||
        sample.decoderRecoveries < this.lastRecoveriesSeen ||
        sample.nowMs < this.healthyStartAtMs) {
      this.healthyActive = true;
      this.healthyStartAtMs = sample.nowMs;
      this.healthyStartRendered = sample.framesRendered;
      this.healthyStartRecoveries = sample.decoderRecoveries;
      this.lastRenderedSeen = sample.framesRendered;
      this.lastRecoveriesSeen = sample.decoderRecoveries;
      return false;
    }

    this.lastRenderedSeen = sample.framesRendered;
    this.lastRecoveriesSeen = sample.decoderRecoveries;

    const renderedDelta: number = sample.framesRendered - this.healthyStartRendered;
    const healthyDurationMs: number = sample.nowMs - this.healthyStartAtMs;
    if (renderedDelta >= DISPLAY_HEALTHY_RESET_MIN_FRAMES &&
        healthyDurationMs >= DISPLAY_HEALTHY_RESET_MIN_DURATION_MS) {
      this.attempts = 0;
      this.clearHealthyWindow();
      return true;
    }
    return false;
  }
}

export class DisplayRecoveryWatchdog {
  private lastRendered: number = 0;
  private lastReceived: number = 0;
  private lastSubmitted: number = 0;
  private lastWaitingDrops: number = 0;
  private lastUnrecoverable: number = 0;
  private prevSampleReceived: number = 0;
  private prevSampleSubmitted: number = 0;
  private prevSampleWaitingDrops: number = 0;
  private prevSampleUnrecoverable: number = 0;
  private hasPrevSample: boolean = false;
  private lastInputActivityAtMs: number = 0;
  private lastWorkMode: number = 0;
  private lastDecoderRecoveries: number = 0;
  private lastRenderProgressAtMs: number = 0;
  private localRecoveryGraceUntilMs: number = 0;
  private localRecoveryGraceUsed: boolean = false;

  reset(nowMs: number = 0): void {
    this.lastRendered = 0;
    this.lastReceived = 0;
    this.lastSubmitted = 0;
    this.lastWaitingDrops = 0;
    this.lastUnrecoverable = 0;
    this.prevSampleReceived = 0;
    this.prevSampleSubmitted = 0;
    this.prevSampleWaitingDrops = 0;
    this.prevSampleUnrecoverable = 0;
    this.hasPrevSample = false;
    this.lastInputActivityAtMs = 0;
    this.lastWorkMode = 0;
    this.lastDecoderRecoveries = 0;
    this.lastRenderProgressAtMs = nowMs;
    this.localRecoveryGraceUntilMs = 0;
    this.localRecoveryGraceUsed = false;
  }

  getLastRenderProgressAtMs(): number {
    return this.lastRenderProgressAtMs;
  }

  getLastRenderedObserved(): number {
    return this.lastRendered;
  }

  evaluateRenderDead(sample: DisplayRecoveryWatchdogSample): boolean {
    const isVideoMode: boolean = sample.workMode !== 2 && sample.workMode !== 4;
    const modeChanged: boolean = this.lastWorkMode !== 0 && sample.workMode !== this.lastWorkMode;
    this.lastWorkMode = sample.workMode;

    if (sample.decoderRecoveries > this.lastDecoderRecoveries) {
      this.lastDecoderRecoveries = sample.decoderRecoveries;
      if (sample.isStreaming && !this.localRecoveryGraceUsed) {
        this.localRecoveryGraceUsed = true;
        this.localRecoveryGraceUntilMs = sample.nowMs + DISPLAY_LOCAL_RECOVERY_GRACE_MS;
      }
    } else if (sample.decoderRecoveries < this.lastDecoderRecoveries) {
      this.lastDecoderRecoveries = sample.decoderRecoveries;
    }

    if (sample.framesRendered > 0 && sample.framesRendered !== this.lastRendered) {
      this.syncProgress(sample, true);
      return false;
    }

    if (this.lastRenderProgressAtMs === 0 ||
        !sample.inForegroundWithSurface ||
        !sample.isStreaming ||
        !isVideoMode ||
        modeChanged) {
      this.syncProgress(sample, !sample.isStreaming);
      return false;
    }

    const prevReceived: number = this.hasPrevSample ? this.prevSampleReceived : sample.framesReceived;
    const prevSubmitted: number = this.hasPrevSample ? this.prevSampleSubmitted : sample.framesSubmitted;
    const prevWaitingDrops: number = this.hasPrevSample ? this.prevSampleWaitingDrops : sample.framesDroppedWaitingKeyframe;
    const prevUnrecoverable: number = this.hasPrevSample ? this.prevSampleUnrecoverable : sample.lanUnrecoverable;

    let stepReceivedDelta: boolean = false;
    let stepSubmittedDelta: boolean = false;
    let stepWaitingDropsDelta: boolean = false;
    let stepUnrecoverableDelta: boolean = false;
    let receivedRegressed: boolean = false;

    if (sample.framesReceived < prevReceived) {
      this.lastReceived = sample.framesReceived;
      receivedRegressed = true;
    } else if (sample.framesReceived > prevReceived) {
      stepReceivedDelta = true;
    }
    if (sample.framesSubmitted < prevSubmitted) {
      this.lastSubmitted = sample.framesSubmitted;
    } else if (sample.framesSubmitted > prevSubmitted) {
      stepSubmittedDelta = true;
    }
    if (sample.framesDroppedWaitingKeyframe < prevWaitingDrops) {
      this.lastWaitingDrops = sample.framesDroppedWaitingKeyframe;
    } else if (sample.framesDroppedWaitingKeyframe > prevWaitingDrops) {
      stepWaitingDropsDelta = true;
    }
    if (sample.lanUnrecoverable < prevUnrecoverable) {
      this.lastUnrecoverable = sample.lanUnrecoverable;
    } else if (sample.lanUnrecoverable > prevUnrecoverable) {
      stepUnrecoverableDelta = true;
    }

    this.prevSampleReceived = sample.framesReceived;
    this.prevSampleSubmitted = sample.framesSubmitted;
    this.prevSampleWaitingDrops = sample.framesDroppedWaitingKeyframe;
    this.prevSampleUnrecoverable = sample.lanUnrecoverable;
    this.hasPrevSample = true;

    const hasStepActivity: boolean =
      stepReceivedDelta ||
      (sample.isLanTransport &&
        (stepSubmittedDelta ||
          stepWaitingDropsDelta ||
          stepUnrecoverableDelta));
    if (hasStepActivity) {
      this.lastInputActivityAtMs = sample.nowMs;
    } else if (receivedRegressed) {
      this.lastInputActivityAtMs = 0;
    }

    if (sample.framesReceived < this.lastReceived) {
      this.lastReceived = sample.framesReceived;
    }
    if (sample.framesSubmitted < this.lastSubmitted) {
      this.lastSubmitted = sample.framesSubmitted;
    }
    if (sample.framesDroppedWaitingKeyframe < this.lastWaitingDrops) {
      this.lastWaitingDrops = sample.framesDroppedWaitingKeyframe;
    }
    if (sample.lanUnrecoverable < this.lastUnrecoverable) {
      this.lastUnrecoverable = sample.lanUnrecoverable;
    }

    const hasRecentActivity: boolean =
      this.lastInputActivityAtMs > 0 &&
      sample.nowMs >= this.lastInputActivityAtMs &&
      (sample.nowMs - this.lastInputActivityAtMs) <= DISPLAY_RECENT_ACTIVITY_WINDOW_MS;
    if (!hasRecentActivity) {
      this.lastRenderProgressAtMs = sample.nowMs;
      return false;
    }

    const inLocalRecoveryGrace: boolean =
      this.localRecoveryGraceUntilMs > 0 &&
      sample.nowMs < this.localRecoveryGraceUntilMs;
    return sample.fps === 0 &&
      !inLocalRecoveryGrace &&
      (sample.nowMs - this.lastRenderProgressAtMs) >= DISPLAY_RENDER_DEAD_TIMEOUT_MS;
  }

  private syncProgress(sample: DisplayRecoveryWatchdogSample, clearGrace: boolean): void {
    this.lastRendered = sample.framesRendered;
    this.lastReceived = sample.framesReceived;
    this.lastSubmitted = sample.framesSubmitted;
    this.lastWaitingDrops = sample.framesDroppedWaitingKeyframe;
    this.lastUnrecoverable = sample.lanUnrecoverable;
    this.prevSampleReceived = sample.framesReceived;
    this.prevSampleSubmitted = sample.framesSubmitted;
    this.prevSampleWaitingDrops = sample.framesDroppedWaitingKeyframe;
    this.prevSampleUnrecoverable = sample.lanUnrecoverable;
    this.hasPrevSample = true;
    this.lastInputActivityAtMs = 0;
    this.lastRenderProgressAtMs = sample.nowMs;
    if (clearGrace) {
      this.localRecoveryGraceUntilMs = 0;
      this.localRecoveryGraceUsed = false;
    }
  }
}
