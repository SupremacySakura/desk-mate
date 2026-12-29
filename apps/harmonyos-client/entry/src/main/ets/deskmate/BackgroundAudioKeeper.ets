import { common, wantAgent, WantAgent } from '@kit.AbilityKit';
import { avSession } from '@kit.AVSessionKit';
import { backgroundTaskManager } from '@kit.BackgroundTasksKit';
import { BusinessError } from '@kit.BasicServicesKit';
import { hilog } from '@kit.PerformanceAnalysisKit';

const DOMAIN: number = 0x3210;
const TAG: string = 'DeskMateBgAudio';

export interface BackgroundKeepAliveInput {
  linkConnected: boolean;
  sessionStage: string;
  page: string;
  workMode: number;
  audioActive: boolean;
  audioPlaybackEnabled: boolean;
  suppressedByUserCancel: boolean;
}

export interface BackgroundKeepAlivePlan {
  active: boolean;
  bgModes: Array<string>;
  avSessionWanted: boolean;
}

export function evaluateBackgroundKeepAlive(input: BackgroundKeepAliveInput): BackgroundKeepAlivePlan {
  if (input.suppressedByUserCancel || !input.linkConnected) {
    return {
      active: false,
      bgModes: [],
      avSessionWanted: false
    };
  }
  const stageActive: boolean =
    input.sessionStage === 'streaming' ||
    input.sessionStage === 'reconfiguring' ||
    input.sessionStage === 'awaiting_first_idr';
  if (!stageActive) {
    return {
      active: false,
      bgModes: [],
      avSessionWanted: false
    };
  }
  const inWorkModePage: boolean =
    input.page === 'display' ||
    input.page === 'keyboard' ||
    input.page === 'drawing_tablet' ||
    (input.page === 'modes' && input.workMode >= 1 && input.workMode <= 4);
  if (!inWorkModePage) {
    return {
      active: false,
      bgModes: [],
      avSessionWanted: false
    };
  }
  const bgModes: Array<string> = ['multiDeviceConnection'];
  const avSessionWanted: boolean = input.audioActive && input.audioPlaybackEnabled;
  if (avSessionWanted) {
    bgModes.push('audioPlayback');
  }
  return {
    active: true,
    bgModes: bgModes,
    avSessionWanted: avSessionWanted
  };
}

function sameBgModes(a: Array<string>, b: Array<string>): boolean {
  if (a.length !== b.length) {
    return false;
  }
  for (let i: number = 0; i < a.length; i++) {
    if (a[i] !== b[i]) {
      return false;
    }
  }
  return true;
}

/**
 * Manages HarmonyOS NEXT compliant background keep-alive across all 4 work modes:
 * - Always requests 'multiDeviceConnection' while actively connected in a work mode.
 * - Dynamically adds 'audioPlayback' + AVSession strictly while real host audio is playing
 *   and audio playback is enabled; drops 'audioPlayback' + AVSession immediately when silent
 *   or disabled while preserving 'multiDeviceConnection'.
 * - Never auto re-requests after system/user cancellation ('continuousTaskCancel').
 */
export class BackgroundAudioKeeper {
  private session: avSession.AVSession | undefined = undefined;
  private running: boolean = false;
  private activeBgModes: Array<string> = [];
  private desiredActive: boolean = false;
  private desiredBgModes: Array<string> = [];
  private desiredAvSessionWanted: boolean = false;
  private lastTitle: string = '';
  private cancelListenerRegistered: boolean = false;
  private userStoppedAvSession: boolean = false;
  private onSystemCancelled: () => void = () => {};
  private onMediaSessionStop: () => void = () => {};
  private queue: Promise<void> = Promise.resolve();

  private readonly handleTaskCancel = (info: backgroundTaskManager.ContinuousTaskCancelInfo): void => {
    hilog.info(DOMAIN, TAG, 'continuousTaskCancel received: reason=%{public}d id=%{public}d', info.reason, info.id);
    this.desiredActive = false;
    this.desiredBgModes = [];
    this.desiredAvSessionWanted = false;
    this.running = false;
    this.activeBgModes = [];
    this.lastTitle = '';
    this.enqueue(async () => {
      await this.ensureSessionStopped();
    });
    this.onSystemCancelled();
  };

  setSystemCancelCallback(cb: () => void): void {
    this.onSystemCancelled = cb;
  }

  setMediaSessionStopCallback(cb: () => void): void {
    this.onMediaSessionStop = cb;
  }

  clearMediaSessionStopSuppression(): void {
    this.userStoppedAvSession = false;
  }

  private ensureTaskCancelListener(): void {
    if (this.cancelListenerRegistered) {
      return;
    }
    try {
      backgroundTaskManager.on('continuousTaskCancel', this.handleTaskCancel);
      this.cancelListenerRegistered = true;
    } catch (err) {
      const e: BusinessError = err as BusinessError;
      hilog.warn(DOMAIN, TAG, 'register continuousTaskCancel failed: %{public}d %{public}s', e.code, e.message);
    }
  }

  private removeTaskCancelListener(): void {
    if (!this.cancelListenerRegistered) {
      return;
    }
    this.cancelListenerRegistered = false;
    try {
      backgroundTaskManager.off('continuousTaskCancel', this.handleTaskCancel);
    } catch (_err) {
      // Ignore listener teardown errors.
    }
  }

  private enqueue(op: () => Promise<void>): void {
    this.queue = this.queue.then(op).catch((err: Error) => {
      hilog.warn(DOMAIN, TAG, 'bg keep-alive op failed: %{public}s', err.message);
    });
  }

  sync(
    context: common.UIAbilityContext | undefined,
    active: boolean,
    hostName: string,
    bundleName: string
  ): void {
    const plan: BackgroundKeepAlivePlan = active
      ? { active: true, bgModes: ['multiDeviceConnection', 'audioPlayback'], avSessionWanted: true }
      : { active: false, bgModes: [], avSessionWanted: false };
    this.syncKeepAlive(context, plan, hostName, bundleName);
  }

  syncKeepAlive(
    context: common.UIAbilityContext | undefined,
    plan: BackgroundKeepAlivePlan,
    hostName: string,
    bundleName: string
  ): void {
    const cleanHost: string = hostName.trim();
    const title: string = cleanHost.length > 0 ? `${cleanHost} · 音频输出` : '桌伴副屏 · 音频输出';
    if (!plan.active) {
      this.userStoppedAvSession = false;
    }
    const suppressAv: boolean = plan.active && this.userStoppedAvSession;
    const nextModes: Array<string> = plan.active
      ? (suppressAv ? plan.bgModes.filter((m: string) => m !== 'audioPlayback') : plan.bgModes.slice())
      : [];
    const nextAvWanted: boolean = plan.active && plan.avSessionWanted && !suppressAv;

    if (
      plan.active === this.desiredActive &&
      nextAvWanted === this.desiredAvSessionWanted &&
      sameBgModes(nextModes, this.desiredBgModes) &&
      (!nextAvWanted || title === this.lastTitle)
    ) {
      return;
    }

    this.desiredActive = plan.active;
    this.desiredBgModes = nextModes;
    this.desiredAvSessionWanted = nextAvWanted;

    if (plan.active && nextModes.length > 0) {
      this.lastTitle = nextAvWanted ? title : '';
      if (context === undefined) {
        return;
      }
      this.ensureTaskCancelListener();
      const targetModes: Array<string> = nextModes.slice();
      const targetAv: boolean = nextAvWanted;
      const targetTitle: string = title;
      this.enqueue(async () => {
        if (!this.desiredActive || !sameBgModes(targetModes, this.desiredBgModes)) {
          return;
        }
        await this.ensureRunning(context, targetModes, targetAv, targetTitle, bundleName);
      });
    } else {
      this.lastTitle = '';
      this.enqueue(async () => {
        if (this.desiredActive) {
          return;
        }
        await this.ensureStopped(context);
      });
    }
  }

  dispose(context: common.UIAbilityContext | undefined): void {
    this.removeTaskCancelListener();
    this.desiredActive = false;
    this.desiredBgModes = [];
    this.desiredAvSessionWanted = false;
    this.userStoppedAvSession = false;
    this.lastTitle = '';
    this.enqueue(async () => {
      await this.ensureStopped(context);
    });
  }

  private async ensureSession(
    context: common.UIAbilityContext,
    title: string
  ): Promise<void> {
    if (this.session === undefined) {
      try {
        const created: avSession.AVSession =
          await avSession.createAVSession(context, 'DeskMateAudio', 'audio');
        this.session = created;
        created.on('play', () => {
          this.updatePlaybackState(avSession.PlaybackState.PLAYBACK_STATE_PLAY);
        });
        created.on('pause', () => {
          this.updatePlaybackState(avSession.PlaybackState.PLAYBACK_STATE_PAUSE);
        });
        created.on('stop', () => {
          this.userStoppedAvSession = true;
          this.desiredAvSessionWanted = false;
          const nextModes: Array<string> = this.desiredBgModes.filter((m: string) => m !== 'audioPlayback');
          this.desiredBgModes = nextModes;
          this.lastTitle = '';
          this.enqueue(async () => {
            await this.ensureSessionStopped();
            if (this.running && nextModes.length > 0) {
              try {
                await backgroundTaskManager.updateBackgroundRunning(context, nextModes);
                this.activeBgModes = nextModes.slice();
              } catch (_err) {
                this.running = false;
                this.activeBgModes = [];
              }
            }
          });
          this.onMediaSessionStop();
        });
      } catch (err) {
        const e: BusinessError = err as BusinessError;
        hilog.warn(DOMAIN, TAG, 'createAVSession failed: %{public}d %{public}s', e.code, e.message);
        return;
      }
    }

    if (this.session === undefined) {
      return;
    }
    try {
      const metadata: avSession.AVMetadata = {
        assetId: 'deskmate_audio_output',
        title: title,
        artist: '桌伴副屏 · 音频输出'
      };
      await this.session.setAVMetadata(metadata);
      await this.session.setAVPlaybackState({
        state: avSession.PlaybackState.PLAYBACK_STATE_PLAY,
        speed: 1.0
      });
      await this.session.activate();
    } catch (err) {
      const e: BusinessError = err as BusinessError;
      hilog.warn(DOMAIN, TAG, 'activate AVSession failed: %{public}d %{public}s', e.code, e.message);
    }
  }

  private updatePlaybackState(state: avSession.PlaybackState): void {
    if (this.session === undefined) {
      return;
    }
    this.session.setAVPlaybackState({ state: state }).catch(() => {});
  }

  private async ensureRunning(
    context: common.UIAbilityContext,
    bgModes: Array<string>,
    avSessionWanted: boolean,
    title: string,
    bundleName: string
  ): Promise<void> {
    if (avSessionWanted) {
      await this.ensureSession(context, title);
    } else {
      await this.ensureSessionStopped();
    }

    if (!this.running) {
      const resolvedBundle: string = bundleName.trim().length > 0
        ? bundleName.trim()
        : context.abilityInfo.bundleName;
      const abilityName: string = context.abilityInfo.name.length > 0
        ? context.abilityInfo.name
        : 'EntryAbility';
      const agentInfo: wantAgent.WantAgentInfo = {
        wants: [
          {
            bundleName: resolvedBundle,
            abilityName: abilityName
          }
        ],
        actionType: wantAgent.OperationType.START_ABILITY,
        requestCode: 0,
        actionFlags: [wantAgent.WantAgentFlags.UPDATE_PRESENT_FLAG]
      };
      try {
        const agent: WantAgent = await wantAgent.getWantAgent(agentInfo);
        await backgroundTaskManager.startBackgroundRunning(context, bgModes, agent);
        this.running = true;
        this.activeBgModes = bgModes.slice();
        hilog.info(DOMAIN, TAG, 'background running started: %{public}s', bgModes.join(','));
      } catch (err) {
        const e: BusinessError = err as BusinessError;
        hilog.warn(DOMAIN, TAG, 'startBackgroundRunning failed: %{public}d %{public}s', e.code, e.message);
      }
      return;
    }

    if (!sameBgModes(this.activeBgModes, bgModes)) {
      try {
        await backgroundTaskManager.updateBackgroundRunning(context, bgModes);
        this.activeBgModes = bgModes.slice();
        hilog.info(DOMAIN, TAG, 'background running updated: %{public}s', bgModes.join(','));
      } catch (err) {
        const e: BusinessError = err as BusinessError;
        hilog.warn(DOMAIN, TAG, 'updateBackgroundRunning failed: %{public}d %{public}s', e.code, e.message);
        this.running = false;
        this.activeBgModes = [];
        this.desiredActive = false;
        this.desiredBgModes = [];
        this.desiredAvSessionWanted = false;
        this.lastTitle = '';
        await this.ensureSessionStopped();
      }
    }
  }

  private async ensureSessionStopped(): Promise<void> {
    const activeSession: avSession.AVSession | undefined = this.session;
    this.session = undefined;
    if (activeSession !== undefined) {
      try {
        activeSession.off('play');
        activeSession.off('pause');
        activeSession.off('stop');
      } catch (_err) {
        // Ignore listener cleanup errors.
      }
      try {
        await activeSession.setAVPlaybackState({
          state: avSession.PlaybackState.PLAYBACK_STATE_STOP
        });
      } catch (_err) {
        // Ignore state update failure during teardown.
      }
      try {
        await activeSession.deactivate();
      } catch (_err) {
        // Ignore deactivate failure.
      }
      try {
        await activeSession.destroy();
      } catch (_err) {
        // Ignore destroy failure.
      }
    }
  }

  private async ensureStopped(
    context: common.UIAbilityContext | undefined
  ): Promise<void> {
    if (this.running && context !== undefined) {
      try {
        await backgroundTaskManager.stopBackgroundRunning(context);
        hilog.info(DOMAIN, TAG, 'background running stopped');
      } catch (err) {
        const e: BusinessError = err as BusinessError;
        hilog.warn(DOMAIN, TAG, 'stopBackgroundRunning failed: %{public}d %{public}s', e.code, e.message);
      }
    }
    this.running = false;
    this.activeBgModes = [];
    await this.ensureSessionStopped();
  }
}
