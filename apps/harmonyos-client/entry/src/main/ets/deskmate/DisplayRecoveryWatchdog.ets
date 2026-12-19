export const DISPLAY_RENDER_DEAD_TIMEOUT_MS: number = 4000;
export const DISPLAY_LOCAL_RECOVERY_GRACE_MS: number = 2500;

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

export class DisplayRecoveryWatchdog {
  private lastRendered: number = 0;
  private lastReceived: number = 0;
  private lastSubmitted: number = 0;
  private lastWaitingDrops: number = 0;
  private lastUnrecoverable: number = 0;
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
      if (sample.isLanTransport && sample.isStreaming && !this.localRecoveryGraceUsed) {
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

    const hasActivity: boolean =
      sample.framesReceived > this.lastReceived ||
      (sample.isLanTransport &&
        (sample.framesSubmitted > this.lastSubmitted ||
          sample.framesDroppedWaitingKeyframe > this.lastWaitingDrops ||
          sample.lanUnrecoverable > this.lastUnrecoverable));
    if (!hasActivity) {
      this.lastRenderProgressAtMs = sample.nowMs;
      return false;
    }

    const inLocalRecoveryGrace: boolean =
      sample.isLanTransport &&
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
    this.lastRenderProgressAtMs = sample.nowMs;
    if (clearGrace) {
      this.localRecoveryGraceUntilMs = 0;
      this.localRecoveryGraceUsed = false;
    }
  }
}
