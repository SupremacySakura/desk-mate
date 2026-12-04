import { common, wantAgent, WantAgent } from '@kit.AbilityKit';
import { avSession } from '@kit.AVSessionKit';
import { backgroundTaskManager } from '@kit.BackgroundTasksKit';
import { BusinessError } from '@kit.BasicServicesKit';
import { hilog } from '@kit.PerformanceAnalysisKit';

const DOMAIN: number = 0x3210;
const TAG: string = 'DeskMateBgAudio';

/**
 * Manages HarmonyOS NEXT compliant background audio keep-alive
 * (AUDIO_PLAYBACK continuous task + AVSession media session).
 *
 * Strictly bound to active USB audio streaming from the host:
 * starts only when host audio packets are actively playing, and stops
 * immediately when audio routing stops or the USB session disconnects.
 */
export class BackgroundAudioKeeper {
  private session: avSession.AVSession | undefined = undefined;
  private running: boolean = false;
  private desiredActive: boolean = false;
  private lastTitle: string = '';
  private queue: Promise<void> = Promise.resolve();

  private enqueue(op: () => Promise<void>): void {
    this.queue = this.queue.then(op).catch((err: Error) => {
      hilog.warn(DOMAIN, TAG, 'bg audio op failed: %{public}s', err.message);
    });
  }

  sync(
    context: common.UIAbilityContext | undefined,
    active: boolean,
    hostName: string,
    bundleName: string
  ): void {
    const cleanHost: string = hostName.trim();
    const title: string = cleanHost.length > 0 ? `${cleanHost} · 音频输出` : '桌伴副屏 · 音频输出';
    if (active === this.desiredActive && (!active || title === this.lastTitle)) {
      return;
    }
    this.desiredActive = active;
    if (active) {
      this.lastTitle = title;
      if (context === undefined) {
        return;
      }
      this.enqueue(async () => {
        if (!this.desiredActive) {
          return;
        }
        await this.ensureStarted(context, title, bundleName);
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
    this.desiredActive = false;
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
          await avSession.createAVSession(context, 'DeskMateUsbAudio', 'audio');
        this.session = created;
        created.on('play', () => {
          this.updatePlaybackState(avSession.PlaybackState.PLAYBACK_STATE_PLAY);
        });
        created.on('pause', () => {
          this.updatePlaybackState(avSession.PlaybackState.PLAYBACK_STATE_PAUSE);
        });
        created.on('stop', () => {
          this.desiredActive = false;
          this.enqueue(async () => {
            await this.ensureStopped(context);
          });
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
        assetId: 'deskmate_usb_audio',
        title: title,
        artist: '桌伴副屏 · USB 有线音频'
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

  private async ensureStarted(
    context: common.UIAbilityContext,
    title: string,
    bundleName: string
  ): Promise<void> {
    await this.ensureSession(context, title);
    if (this.running) {
      return;
    }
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
      await backgroundTaskManager.startBackgroundRunning(
        context,
        backgroundTaskManager.BackgroundMode.AUDIO_PLAYBACK,
        agent
      );
      this.running = true;
      hilog.info(DOMAIN, TAG, 'AUDIO_PLAYBACK background running started');
    } catch (err) {
      const e: BusinessError = err as BusinessError;
      hilog.warn(DOMAIN, TAG, 'startBackgroundRunning failed: %{public}d %{public}s', e.code, e.message);
    }
  }

  private async ensureStopped(
    context: common.UIAbilityContext | undefined
  ): Promise<void> {
    if (this.running && context !== undefined) {
      try {
        await backgroundTaskManager.stopBackgroundRunning(context);
        hilog.info(DOMAIN, TAG, 'AUDIO_PLAYBACK background running stopped');
      } catch (err) {
        const e: BusinessError = err as BusinessError;
        hilog.warn(DOMAIN, TAG, 'stopBackgroundRunning failed: %{public}d %{public}s', e.code, e.message);
      }
    }
    this.running = false;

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
}
