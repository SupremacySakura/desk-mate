import { AbilityConstant, Configuration, ConfigurationConstant, UIAbility, Want } from '@kit.AbilityKit';
import { accessibility } from '@kit.AccessibilityKit';
import { backgroundTaskManager } from '@kit.BackgroundTasksKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { window } from '@kit.ArkUI';
import { isPhoneDevice, preferredOrientationForPage } from '../deskmate/DeviceLayout';
import { REDUCE_MOTION_STORAGE_KEY } from '../deskmate/Motion';
import native from 'libdeskmate_device.so';

const DOMAIN: number = 0x3210;
const TAG: string = 'DeskMateAbility';

export default class EntryAbility extends UIAbility {
  private readonly handleReduceMotionChange = (enabled: boolean): void => {
    AppStorage.setOrCreate(REDUCE_MOTION_STORAGE_KEY, enabled);
  };

  private syncColorMode(colorMode: ConfigurationConstant.ColorMode | undefined): void {
    const isDark: boolean = colorMode === ConfigurationConstant.ColorMode.COLOR_MODE_DARK;
    AppStorage.setOrCreate('deskMateDarkMode', isDark);
  }

  onCreate(_want: Want, _launchParam: AbilityConstant.LaunchParam): void {
    hilog.info(DOMAIN, TAG, 'onCreate');
    AppStorage.setOrCreate('deskMateAppInForeground', true);
    this.context.getApplicationContext().setColorMode(
      ConfigurationConstant.ColorMode.COLOR_MODE_NOT_SET);
    this.syncColorMode(this.context.config.colorMode);
    try {
      const initial: boolean = accessibility.isAnimationReduceEnabledSync();
      AppStorage.setOrCreate(REDUCE_MOTION_STORAGE_KEY, initial);
      accessibility.onAnimationReduceStateChange(this.handleReduceMotionChange);
    } catch (error) {
      AppStorage.setOrCreate(REDUCE_MOTION_STORAGE_KEY, false);
    }
  }

  onConfigurationUpdate(newConfig: Configuration): void {
    this.syncColorMode(newConfig.colorMode);
  }

  onWindowStageCreate(windowStage: window.WindowStage): void {
    windowStage.loadContent('pages/Index', (error) => {
      if (error.code !== 0) {
        hilog.error(DOMAIN, TAG, 'loadContent failed: %{public}s',
          JSON.stringify(error));
        return;
      }
      // Keep the decoder surface the same size across page changes.
      windowStage.getMainWindow().then((mainWindow: window.Window) => {
        mainWindow.setWindowLayoutFullScreen(true);
        mainWindow.setWindowKeepScreenOn(true);
        if (isPhoneDevice()) {
          mainWindow.setPreferredOrientation(preferredOrientationForPage(true, false)).catch((err: Error) => {
            hilog.warn(DOMAIN, TAG, 'initial portrait orientation failed: %{public}s', err.message);
          });
        }
      }).catch((error: Error) => {
        hilog.error(DOMAIN, TAG, 'window setup failed: %{public}s',
          error.message);
      });
    });
  }

  onForeground(): void {
    native.noteLifecycle('foreground');
    AppStorage.setOrCreate('deskMateAppInForeground', true);
  }

  // AOA re-enumeration moves the Ability to the background. The native worker
  // keeps the USB session alive, while native NoteLifecycle explicitly stops
  // microphone capture and flushes pending uplink PCM.
  onBackground(): void {
    AppStorage.setOrCreate('deskMateAppInForeground', false);
    native.noteLifecycle('background');
  }

  onDestroy(): void {
    try {
      accessibility.offAnimationReduceStateChange(this.handleReduceMotionChange);
    } catch (error) {
      // Ignore if listener was not registered.
    }
    try {
      backgroundTaskManager.stopBackgroundRunning(this.context).catch(() => {});
    } catch (error) {
      // Ignore if no continuous task is running.
    }
    native.noteLifecycle('destroy');
    native.stopSession();
  }
}
