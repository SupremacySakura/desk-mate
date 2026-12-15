/**
 * Pure ArkTS state machine driving the full-screen loading fallback overlay
 * during display work-mode switches (Extended <-> Mirror), orientation switches,
 * and host-initiated stream reconfigurations.
 *
 * Kept strictly isomorphic with Android's DisplayTransitionState.java.
 */
export class DisplayTransitionState {
  public static readonly TIMEOUT_MS: number = 6000;
  public static readonly WORK_MODE_EXTENDED: number = 1;
  public static readonly WORK_MODE_MIRROR: number = 3;

  private visible: boolean = false;
  private title: string = '';
  private subtitle: string = '';
  private startedAtMs: number = 0;
  private baselineRendered: number = 0;
  private targetWorkMode: number = 0;
  private sawNonStreaming: boolean = false;
  private explicitTrigger: boolean = false;

  public isVisible(): boolean {
    return this.visible;
  }

  public getTitle(): string {
    return this.title;
  }

  public getSubtitle(): string {
    return this.subtitle;
  }

  public beginModeSwitch(targetWorkMode: number, baselineRendered: number, nowMs: number): void {
    this.visible = true;
    this.targetWorkMode = targetWorkMode;
    this.baselineRendered = baselineRendered > 0 ? baselineRendered : 0;
    this.startedAtMs = nowMs;
    this.sawNonStreaming = false;
    this.explicitTrigger = true;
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

  public beginOrientationSwitch(targetPortrait: boolean, baselineRendered: number, nowMs: number): void {
    this.visible = true;
    this.targetWorkMode = 0;
    this.baselineRendered = baselineRendered > 0 ? baselineRendered : 0;
    this.startedAtMs = nowMs;
    this.sawNonStreaming = false;
    this.explicitTrigger = true;
    this.title = targetPortrait ? '正在切换为竖屏副屏…' : '正在切换为横屏副屏…';
    this.subtitle = '正在重新协商分辨率与首帧画面';
  }

  public onWorkModeRejected(): void {
    this.clear();
  }

  public clear(): void {
    this.visible = false;
    this.title = '';
    this.subtitle = '';
    this.startedAtMs = 0;
    this.baselineRendered = 0;
    this.targetWorkMode = 0;
    this.sawNonStreaming = false;
    this.explicitTrigger = false;
  }

  public onSessionSample(
    isDisplayPage: boolean,
    connected: boolean,
    sessionStage: string,
    currentWorkMode: number,
    renderedFrames: number,
    nowMs: number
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

    const isReconfiguringStage = (stage === 'reconfiguring' || stage === 'awaiting_first_idr');

    if (!this.visible) {
      if (isReconfiguringStage) {
        this.visible = true;
        this.title = '正在重新协商画面…';
        this.subtitle = '等待桌面端下发首帧画面';
        this.startedAtMs = nowMs;
        this.baselineRendered = renderedFrames > 0 ? renderedFrames : 0;
        this.targetWorkMode = 0;
        this.sawNonStreaming = true;
        this.explicitTrigger = false;
      }
      return;
    }

    // Hard timeout guard so the overlay can never get stuck permanently.
    if (this.startedAtMs > 0 && nowMs >= this.startedAtMs &&
        (nowMs - this.startedAtMs) >= DisplayTransitionState.TIMEOUT_MS) {
      this.clear();
      return;
    }

    if (stage !== 'streaming') {
      this.sawNonStreaming = true;
      if (renderedFrames >= 0 && renderedFrames < this.baselineRendered) {
        this.baselineRendered = renderedFrames;
      }
      return;
    }

    if (renderedFrames <= 0) {
      return;
    }

    const decoderReset = renderedFrames < this.baselineRendered;
    const modeMatchedWithNewFrame =
      this.targetWorkMode > 0 &&
      currentWorkMode === this.targetWorkMode &&
      renderedFrames > this.baselineRendered;

    if (this.sawNonStreaming || decoderReset || modeMatchedWithNewFrame) {
      this.clear();
    }
  }
}
