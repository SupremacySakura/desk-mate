import { AccessoryLink, LinkSnapshot } from '../deskmate/AccessoryLink';
import {
  computeDisplayViewport,
  computeLandscapeDisplayMetricsPx,
  DisplayMetricsPx,
  DisplayViewport,
  isPhoneDevice,
  normalizeSafeAreaMode,
  preferredOrientationForPage,
  readCutoutInsets,
  readRoundedCornerRadiusVp,
  readSafeAreaInsets,
  SafeAreaInsets
} from '../deskmate/DeviceLayout';
import {
  FALLBACK_BUNDLE_NAME,
  FALLBACK_VERSION_CODE,
  FALLBACK_VERSION_NAME
} from '../deskmate/PrivacyContent';
import {
  codecDisplayName,
  DiagnosticRow,
  EngineSnapshot,
  normalizeResolutionKey,
  Page,
  refreshDisplayName,
  resolutionDisplayName,
  resolveTargetResolutionDims
} from '../deskmate/UiModels';
import { AboutContentView, PrivacyConsentGate } from '../components/AboutView';
import { DiagnosticsView } from '../components/DiagnosticsView';
import { DisplayHudOverlay } from '../components/DisplayHudOverlay';
import { HomeView } from '../components/HomeView';
import { SettingsView } from '../components/SettingsView';
import { StudioGlyph } from '../components/StudioGlyph';
import native from 'libdeskmate_device.so';
import { bundleManager } from '@kit.AbilityKit';
import { batteryInfo } from '@kit.BasicServicesKit';
import { display, UIContext, window } from '@kit.ArkUI';

PersistentStorage.persistProp('deskMateShowFps', false);
PersistentStorage.persistProp('deskMateCodec', 'auto');
PersistentStorage.persistProp('deskMateRefreshHz', 0);
PersistentStorage.persistProp('deskMateResolution', 'auto');
PersistentStorage.persistProp('deskMateCustomWidth', 1920);
PersistentStorage.persistProp('deskMateCustomHeight', 1080);
PersistentStorage.persistProp('deskMateSafeAreaMode', 'auto');
PersistentStorage.persistProp('deskMatePrivacyAccepted', false);

@Entry
@Component
struct Index {
  @State private link: LinkSnapshot =
    { state: 'searching', message: 'starting', accessoryFd: -1 };
  @State private engine: string = '{}';
  @State private page: Page = 'home';
  @State private frameReady: boolean = false;
  @State private controlsExpanded: boolean = false;
  @StorageLink('deskMateShowFps') private showFps: boolean = false;
  @StorageLink('deskMateCodec') private preferredCodec: string = 'auto';
  @StorageLink('deskMateRefreshHz') private preferredRefreshHz: number = 0;
  @StorageLink('deskMateResolution') private preferredResolution: string = 'auto';
  @StorageLink('deskMateCustomWidth') private customWidth: number = 1920;
  @StorageLink('deskMateCustomHeight') private customHeight: number = 1080;
  @StorageLink('deskMateSafeAreaMode') private safeAreaMode: string = 'auto';
  @StorageLink('deskMatePrivacyAccepted') private privacyAccepted: boolean = false;
  @State private customWidthDraft: string = '1920';
  @State private customHeightDraft: string = '1080';
  @State private customResolutionError: string = '';
  @State private privacyDeclined: boolean = false;
  @State private showConsentFullPolicy: boolean = false;
  @State private appVersionName: string = FALLBACK_VERSION_NAME;
  @State private appVersionCode: number = FALLBACK_VERSION_CODE;
  @State private appBundleName: string = FALLBACK_BUNDLE_NAME;
  @State private fps: number = 0;
  @State private rxFps: number = 0;
  @State private dropRatePct: number = 0;
  @State private bitrateMbps: number = 0;
  @State private decodeAvgMs: number = -1;
  @State private linkRttMs: number = -1;
  @State private batteryLevel: number = -1;
  @State private activeCodec: string = '';
  @State private activeResolution: string = '';
  @State private droppedFrames: number = 0;
  @State private codecChangedWhileConnected: boolean = false;
  @State private refreshChangedWhileConnected: boolean = false;
  @State private resolutionChangedWhileConnected: boolean = false;
  @State private safeAreaChangedWhileConnected: boolean = false;
  private readonly isPhone: boolean = isPhoneDevice();
  @State private windowWidthVp: number = isPhoneDevice() ? 390 : 1024;
  @State private windowHeightVp: number = isPhoneDevice() ? 844 : 768;
  @State private safeTopVp: number = 0;
  @State private safeBottomVp: number = 0;
  @State private safeLeftVp: number = 0;
  @State private safeRightVp: number = 0;
  @State private cutoutTopVp: number = 0;
  @State private cutoutBottomVp: number = 0;
  @State private cutoutLeftVp: number = 0;
  @State private cutoutRightVp: number = 0;
  @State private cornerRadiusVp: number = isPhoneDevice() ? 28 : 0;
  private isDisappeared: boolean = false;
  private mainWindow: window.Window | undefined = undefined;
  private lastAppliedOrientation: window.Orientation | undefined = undefined;
  private readonly handleWindowSizeChange = (size: window.Size): void => {
    try {
      const uiContext: UIContext = this.getUIContext();
      if (size.width > 0 && size.height > 0) {
        this.windowWidthVp = uiContext.px2vp(size.width);
        this.windowHeightVp = uiContext.px2vp(size.height);
      }
    } catch (error) {
      // Ignore transient UIContext lookup errors during teardown.
    }
    if (this.mainWindow !== undefined) {
      this.refreshSafeAreas(this.mainWindow);
    }
  };
  private readonly handleAvoidAreaChange = (_options: window.AvoidAreaOptions): void => {
    if (this.mainWindow !== undefined) {
      this.refreshSafeAreas(this.mainWindow);
    }
  };

  private accessoryLink: AccessoryLink =
    new AccessoryLink((snapshot: LinkSnapshot) => {
      if (snapshot.state !== 'connected' && this.link.state === 'connected') {
        this.frameReady = false;
        this.enteredThisLink = false;
        this.fps = 0;
        this.rxFps = 0;
        this.dropRatePct = 0;
        this.bitrateMbps = 0;
        this.decodeAvgMs = -1;
        this.linkRttMs = -1;
        this.activeCodec = '';
        this.activeResolution = '';
        this.droppedFrames = 0;
        this.codecChangedWhileConnected = false;
        this.refreshChangedWhileConnected = false;
        this.resolutionChangedWhileConnected = false;
        this.safeAreaChangedWhileConnected = false;
        this.lastRendered = 0;
        this.lastReceived = 0;
        this.lastDropped = 0;
        this.lastRxBytes = 0;
        this.lastSampleAt = 0;
        this.lastRenderProgressAt = 0;
        this.lastRenderedObserved = 0;
        this.lastFramesReceivedObserved = 0;
        this.reconnectBaselineRendered = 0;
        this.reconnectSawTransition = false;
        this.nonStreamingSince = 0;
        this.displayReconnectPending = false;
        this.displayReconnectDeadline = 0;
        this.engine = '{}';
        this.syncTouchCapture();
        if (this.page === 'display') {
          this.navigate('home');
        }
      }
      this.link = snapshot;
    });
  private refreshTimer: number = -1;
  private lastRendered: number = 0;
  private lastReceived: number = 0;
  private lastDropped: number = 0;
  private lastRxBytes: number = 0;
  private lastSampleAt: number = 0;
  private lastBatterySampleAt: number = 0;
  private lastRenderProgressAt: number = 0;
  private lastRenderedObserved: number = 0;
  private lastFramesReceivedObserved: number = 0;
  private reconnectBaselineRendered: number = 0;
  private reconnectSawTransition: boolean = false;
  private nonStreamingSince: number = 0;
  private autoReconnectAttempts: number = 0;
  private displayReconnectPending: boolean = false;
  private displayReconnectDeadline: number = 0;
  private enteredThisLink: boolean = false;
  private touchCaptureActive: boolean = false;

  private syncTouchCapture(): void {
    const active: boolean =
      this.page === 'display' && this.link.state === 'connected' && this.frameReady;
    if (active !== this.touchCaptureActive) {
      this.touchCaptureActive = active;
      native.setTouchEnabled(active);
    }
  }

  private isCompactLayout(): boolean {
    return this.windowWidthVp < 600;
  }

  private isDisconnected(): boolean {
    if (this.frameReady) {
      return false;
    }
    if (this.link.state === 'disconnected') {
      return true;
    }
    if (this.link.state !== 'connected') {
      return false;
    }
    const parsed: EngineSnapshot | undefined = this.parseEngine();
    if (parsed === undefined) {
      return false;
    }
    return parsed.session === 'disconnected' ||
      parsed.session === 'stopped' ||
      parsed.session === 'failed';
  }

  private isPeerDisconnected(): boolean {
    if (!this.isDisconnected()) {
      return false;
    }
    if (this.link.state === 'disconnected' && this.link.message === 'peer_disconnected') {
      return true;
    }
    const parsed: EngineSnapshot | undefined = this.parseEngine();
    return parsed !== undefined && parsed.failure === 'peer_disconnected';
  }

  private shortStatusLabel(): string {
    if (this.frameReady) {
      return '推流中';
    }
    if (this.isDisconnected()) {
      return this.isPeerDisconnected() ? '已断开' : '连接中断';
    }
    if (this.link.state === 'connected') {
      return '协商中';
    }
    if (this.link.state === 'authorizing') {
      return '待授权';
    }
    if (this.link.state === 'error') {
      return '异常';
    }
    return '待机';
  }

  private hasPendingReconnectChange(): boolean {
    return this.link.state === 'connected' && (
      this.codecChangedWhileConnected ||
      this.refreshChangedWhileConnected ||
      this.resolutionChangedWhileConnected ||
      this.safeAreaChangedWhileConnected
    );
  }

  private refreshSafeAreas(appWindow: window.Window): void {
    try {
      const uiContext: UIContext = this.getUIContext();
      const insets: SafeAreaInsets = readSafeAreaInsets(appWindow, uiContext);
      this.safeTopVp = insets.top;
      this.safeBottomVp = insets.bottom;
      this.safeLeftVp = insets.left;
      this.safeRightVp = insets.right;

      const cutout: SafeAreaInsets = readCutoutInsets(appWindow, uiContext);
      this.cutoutTopVp = cutout.top;
      this.cutoutBottomVp = cutout.bottom;
      this.cutoutLeftVp = cutout.left;
      this.cutoutRightVp = cutout.right;

      this.cornerRadiusVp = readRoundedCornerRadiusVp(uiContext, this.isPhone);
    } catch (error) {
      // Ignore if UIContext is not attached yet.
    }
  }

  private currentDisplayViewport(): DisplayViewport {
    if (this.page !== 'display') {
      return {
        leftVp: 0,
        topVp: 0,
        widthVp: this.windowWidthVp,
        heightVp: this.windowHeightVp,
        safeLeftVp: this.safeLeftVp,
        safeRightVp: this.safeRightVp,
        safeTopVp: this.safeTopVp,
        safeBottomVp: this.safeBottomVp
      };
    }
    const cutout: SafeAreaInsets = {
      top: this.cutoutTopVp,
      bottom: this.cutoutBottomVp,
      left: this.cutoutLeftVp,
      right: this.cutoutRightVp
    };
    return computeDisplayViewport(
      this.windowWidthVp,
      this.windowHeightVp,
      cutout,
      this.cornerRadiusVp,
      this.isPhone,
      normalizeSafeAreaMode(this.safeAreaMode),
      this.activeResolution
    );
  }

  private updateWindowMetrics(appWindow: window.Window): void {
    try {
      const props: window.WindowProperties = appWindow.getWindowProperties();
      const uiContext: UIContext = this.getUIContext();
      if (props.windowRect.width > 0 && props.windowRect.height > 0) {
        this.windowWidthVp = uiContext.px2vp(props.windowRect.width);
        this.windowHeightVp = uiContext.px2vp(props.windowRect.height);
      }
    } catch (error) {
      // Keep default fallback dimensions if windowRect query fails.
    }
    this.refreshSafeAreas(appWindow);
  }

  private applyWindowPresentation(appWindow: window.Window): void {
    const bars: Array<'status' | 'navigation'> = this.page === 'display' ? [] : ['status', 'navigation'];
    appWindow.setWindowSystemBarEnable(bars).catch(() => {});
    if (this.isPhone) {
      const target: window.Orientation = preferredOrientationForPage(this.isPhone, this.page === 'display');
      if (target !== this.lastAppliedOrientation) {
        this.lastAppliedOrientation = target;
        appWindow.setPreferredOrientation(target).catch(() => {});
      }
    }
  }

  private syncWindowPresentation(): void {
    if (this.mainWindow !== undefined) {
      this.applyWindowPresentation(this.mainWindow);
      return;
    }
    window.getLastWindow(this.getUIContext().getHostContext()).then((appWindow: window.Window) => {
      this.mainWindow = appWindow;
      this.applyWindowPresentation(appWindow);
    }).catch(() => {});
  }

  private reportDisplayMetricsSync(): void {
    try {
      const info: display.Display = display.getDefaultDisplaySync();
      if (info.width > 0 && info.height > 0) {
        const metrics: DisplayMetricsPx = computeLandscapeDisplayMetricsPx(
          info,
          undefined,
          this.isPhone,
          normalizeSafeAreaMode(this.safeAreaMode)
        );
        native.setDisplayMetrics(metrics.widthPx, metrics.heightPx, metrics.refreshHz);
      }
    } catch (error) {
      // Fallback presets inside native DeviceEngine are used if display query is unavailable.
    }
  }

  private async reportDisplayMetricsAsync(): Promise<void> {
    try {
      const info: display.Display = display.getDefaultDisplaySync();
      if (info.width <= 0 || info.height <= 0) {
        return;
      }
      let cutoutInfo: display.CutoutInfo | undefined = undefined;
      try {
        cutoutInfo = await info.getCutoutInfo();
      } catch (error) {
        cutoutInfo = undefined;
      }
      const metrics: DisplayMetricsPx = computeLandscapeDisplayMetricsPx(
        info,
        cutoutInfo,
        this.isPhone,
        normalizeSafeAreaMode(this.safeAreaMode)
      );
      native.setDisplayMetrics(metrics.widthPx, metrics.heightPx, metrics.refreshHz);
    } catch (error) {
      // Keep sync metrics if async display query fails.
    }
  }

  private selectSafeAreaMode(mode: string): void {
    const normalized: string = normalizeSafeAreaMode(mode);
    if (this.safeAreaMode === normalized) {
      return;
    }
    this.safeAreaMode = normalized;
    void this.reportDisplayMetricsAsync();
    if (this.link.state === 'connected') {
      this.safeAreaChangedWhileConnected = true;
    }
  }

  private selectCodec(codec: string): void {
    if (this.preferredCodec === codec) {
      return;
    }
    this.preferredCodec = codec;
    native.setPreferredCodec(codec);
    if (this.link.state === 'connected') {
      this.codecChangedWhileConnected = true;
    }
  }

  private selectRefreshHz(encodedHz: number): void {
    if (this.preferredRefreshHz === encodedHz) {
      return;
    }
    this.preferredRefreshHz = encodedHz;
    native.setPreferredRefreshHz(encodedHz);
    if (this.link.state === 'connected') {
      this.refreshChangedWhileConnected = true;
    }
  }

  private syncPreferredResolutionToNative(): void {
    const dims: Array<number> = resolveTargetResolutionDims(
      this.preferredResolution,
      this.customWidth,
      this.customHeight
    );
    native.setPreferredResolution(dims[0], dims[1]);
  }

  private selectResolution(key: string): void {
    const normalized: string = normalizeResolutionKey(key);
    this.customResolutionError = '';
    if (normalized === 'custom') {
      this.customWidthDraft = `${this.customWidth}`;
      this.customHeightDraft = `${this.customHeight}`;
    }
    if (this.preferredResolution === normalized) {
      return;
    }
    this.preferredResolution = normalized;
    this.syncPreferredResolutionToNative();
    if (this.link.state === 'connected') {
      this.resolutionChangedWhileConnected = true;
    }
  }

  private applyCustomResolution(): void {
    const rawW: number = Number(this.customWidthDraft.trim());
    const rawH: number = Number(this.customHeightDraft.trim());
    if (!Number.isFinite(rawW) || !Number.isFinite(rawH) || rawW <= 0 || rawH <= 0) {
      this.customResolutionError = '请输入有效的正整数宽高';
      return;
    }
    const landW: number = Math.round(Math.max(rawW, rawH)) & ~1;
    const landH: number = Math.round(Math.min(rawW, rawH)) & ~1;
    if (landW < 640 || landW > 3840 || landH < 480 || landH > 2160) {
      this.customResolutionError = '范围需在 640–3840 × 480–2160 之间';
      return;
    }
    if (landW / landH > 3.5) {
      this.customResolutionError = '长宽比不能超过 3.5:1';
      return;
    }
    this.customResolutionError = '';
    const changed: boolean =
      this.preferredResolution !== 'custom' ||
      this.customWidth !== landW ||
      this.customHeight !== landH;
    this.customWidth = landW;
    this.customHeight = landH;
    this.customWidthDraft = `${landW}`;
    this.customHeightDraft = `${landH}`;
    this.preferredResolution = 'custom';
    this.syncPreferredResolutionToNative();
    if (changed && this.link.state === 'connected') {
      this.resolutionChangedWhileConnected = true;
    }
  }

  private loadBundleMetadata(): void {
    try {
      const info: bundleManager.BundleInfo =
        bundleManager.getBundleInfoForSelfSync(bundleManager.BundleFlag.GET_BUNDLE_INFO_DEFAULT);
      if (info.versionName && info.versionName.length > 0) {
        this.appVersionName = info.versionName;
      }
      if (info.versionCode > 0) {
        this.appVersionCode = info.versionCode;
      }
      if (info.name && info.name.length > 0) {
        this.appBundleName = info.name;
      }
    } catch (error) {
      // Keep fallback metadata if bundleManager query is unavailable.
    }
  }

  private triggerReconnect(forceHard: boolean = false): void {
    this.codecChangedWhileConnected = false;
    this.refreshChangedWhileConnected = false;
    this.resolutionChangedWhileConnected = false;
    this.safeAreaChangedWhileConnected = false;
    this.syncPreferredResolutionToNative();
    this.frameReady = false;
    this.fps = 0;
    this.rxFps = 0;
    this.dropRatePct = 0;
    this.bitrateMbps = 0;
    this.decodeAvgMs = -1;
    this.linkRttMs = -1;
    this.lastRendered = 0;
    this.lastReceived = 0;
    this.lastDropped = 0;
    this.lastRxBytes = 0;
    this.lastSampleAt = 0;
    this.lastRenderedObserved = 0;
    this.lastFramesReceivedObserved = 0;
    this.lastRenderProgressAt = Date.now();
    this.nonStreamingSince = 0;

    if (!forceHard && this.link.state === 'connected' && native.isRunning()) {
      if (native.reconnectSession()) {
        return;
      }
    }
    if (this.link.state === 'disconnected') {
      this.accessoryLink.retry();
      return;
    }
    this.accessoryLink.reconnect();
  }

  private handleReconnectUsbAction(): void {
    if (this.link.state === 'connected') {
      this.triggerReconnect(false);
    } else {
      this.accessoryLink.retry();
    }
  }

  private startAccessoryServices(): void {
    this.accessoryLink.start();
    if (this.refreshTimer >= 0) {
      return;
    }
    this.refreshTimer = setInterval(() => {
      const json: string = native.snapshotJson();
      if (json !== this.engine) {
        this.engine = json;
      }
      const parsed: EngineSnapshot | undefined = this.parseEngine();
      if (this.link.state !== 'connected') {
        if (this.page === 'display') {
          this.frameReady = false;
          this.enteredThisLink = false;
          this.displayReconnectPending = false;
          this.displayReconnectDeadline = 0;
          this.reconnectSawTransition = false;
          this.syncTouchCapture();
          this.navigate('home');
        }
        return;
      }
      if (parsed === undefined) {
        return;
      }
      this.updateTelemetry(parsed);
      if (parsed.session === 'disconnected' ||
          parsed.session === 'stopped' ||
          parsed.session === 'failed') {
        this.frameReady = false;
        this.fps = 0;
        this.rxFps = 0;
        this.dropRatePct = 0;
        this.bitrateMbps = 0;
        this.decodeAvgMs = -1;
        this.linkRttMs = -1;
        if (this.page === 'display') {
          this.enteredThisLink = false;
          this.displayReconnectPending = false;
          this.displayReconnectDeadline = 0;
          this.reconnectSawTransition = false;
          this.nonStreamingSince = 0;
          this.syncTouchCapture();
          this.navigate('home');
        }
        this.syncTouchCapture();
        return;
      }
      const now: number = Date.now();
      const renderedNow: number = parsed.decoderRendered || 0;
      const receivedNow: number = parsed.framesReceived || 0;
      const inForegroundWithSurface: boolean =
        parsed.lifecycle !== 'background' && parsed.surface === 'attached';
      if (renderedNow > 0 && renderedNow !== this.lastRenderedObserved) {
        this.lastRenderedObserved = renderedNow;
        this.lastFramesReceivedObserved = receivedNow;
        this.lastRenderProgressAt = now;
      } else if (this.lastRenderProgressAt === 0 || !inForegroundWithSurface ||
          receivedNow <= this.lastFramesReceivedObserved) {
        if (receivedNow < this.lastFramesReceivedObserved) {
          this.lastFramesReceivedObserved = receivedNow;
        }
        this.lastRenderProgressAt = now;
      }

      if (parsed.session === 'streaming' && inForegroundWithSurface && renderedNow > 0) {
        const renderActive: boolean = (now - this.lastRenderProgressAt) < 2000;
        this.frameReady = true;
        if (!this.displayReconnectPending && renderActive) {
          this.nonStreamingSince = 0;
          this.autoReconnectAttempts = 0;
        }
        if (!this.enteredThisLink) {
          this.enteredThisLink = true;
          this.navigate('display');
        }
      } else if (parsed.session !== 'streaming' && parsed.session !== 'paused') {
        this.frameReady = false;
      }

      if (this.page === 'display') {
        if (!inForegroundWithSurface) {
          this.nonStreamingSince = 0;
          this.lastRenderProgressAt = now;
        } else if (this.displayReconnectPending) {
          if (parsed.session !== 'streaming' || renderedNow < this.reconnectBaselineRendered) {
            this.reconnectSawTransition = true;
          }
          const recovered: boolean =
            parsed.session === 'streaming' && renderedNow > 0 &&
            (this.reconnectSawTransition || renderedNow > this.reconnectBaselineRendered) &&
            (now - this.lastRenderProgressAt) < 2000;
          if (recovered) {
            this.displayReconnectPending = false;
            this.displayReconnectDeadline = 0;
            this.reconnectSawTransition = false;
            this.autoReconnectAttempts = 0;
          } else if (now >= this.displayReconnectDeadline) {
            this.displayReconnectPending = false;
            this.displayReconnectDeadline = 0;
            this.reconnectSawTransition = false;
            this.frameReady = false;
            this.enteredThisLink = false;
            this.syncTouchCapture();
            this.navigate('home');
          }
        } else {
          const leftStreaming: boolean =
            parsed.session !== 'streaming' && parsed.session !== 'paused';
          if (leftStreaming) {
            if (this.nonStreamingSince === 0) {
              this.nonStreamingSince = now;
            }
          } else {
            this.nonStreamingSince = 0;
          }
          const renderDead: boolean =
            parsed.session === 'streaming' && this.fps === 0 &&
            (now - this.lastRenderProgressAt) >= 4000;
          const sessionDead: boolean =
            this.nonStreamingSince > 0 && (now - this.nonStreamingSince) >= 2000;

          if (sessionDead) {
            this.frameReady = false;
            this.enteredThisLink = false;
            this.displayReconnectPending = false;
            this.displayReconnectDeadline = 0;
            this.reconnectSawTransition = false;
            this.nonStreamingSince = 0;
            this.syncTouchCapture();
            this.navigate('home');
          } else if (renderDead) {
            if (this.autoReconnectAttempts < 1) {
              this.autoReconnectAttempts += 1;
              this.displayReconnectPending = true;
              this.displayReconnectDeadline = now + 5000;
              this.reconnectBaselineRendered = renderedNow;
              this.reconnectSawTransition = false;
              this.triggerReconnect(false);
            } else {
              this.frameReady = false;
              this.enteredThisLink = false;
              this.syncTouchCapture();
              this.navigate('home');
            }
          }
        }
      }
      this.syncTouchCapture();
    }, 250);
  }

  private stopAccessoryServices(): void {
    if (this.refreshTimer >= 0) {
      clearInterval(this.refreshTimer);
      this.refreshTimer = -1;
    }
    this.accessoryLink.stop();
  }

  private acceptPrivacyPolicy(): void {
    this.privacyDeclined = false;
    this.showConsentFullPolicy = false;
    this.privacyAccepted = true;
    this.startAccessoryServices();
  }

  private declinePrivacyPolicy(): void {
    this.privacyDeclined = true;
    this.stopAccessoryServices();
  }

  private refreshBatteryLevel(force: boolean = false): void {
    const now: number = Date.now();
    if (!force && this.lastBatterySampleAt > 0 && (now - this.lastBatterySampleAt) < 15000) {
      return;
    }
    this.lastBatterySampleAt = now;
    try {
      const soc: number = batteryInfo.batterySOC;
      if (Number.isFinite(soc) && soc >= 0 && soc <= 100) {
        this.batteryLevel = Math.round(soc);
      }
    } catch (error) {
      // Keep previous battery level if query fails.
    }
  }

  aboutToAppear(): void {
    this.isDisappeared = false;
    this.loadBundleMetadata();
    this.refreshBatteryLevel(true);
    this.reportDisplayMetricsSync();
    const metricsReady: Promise<void> = this.reportDisplayMetricsAsync();
    this.customWidthDraft = `${this.customWidth}`;
    this.customHeightDraft = `${this.customHeight}`;
    native.setPreferredCodec(this.preferredCodec);
    native.setPreferredRefreshHz(this.preferredRefreshHz);
    this.syncPreferredResolutionToNative();
    window.getLastWindow(this.getUIContext().getHostContext()).then((appWindow: window.Window) => {
      this.mainWindow = appWindow;
      this.updateWindowMetrics(appWindow);
      appWindow.on('windowSizeChange', this.handleWindowSizeChange);
      appWindow.on('avoidAreaChange', this.handleAvoidAreaChange);
      this.applyWindowPresentation(appWindow);
    }).catch(() => {});
    if (this.privacyAccepted) {
      const timeoutPromise: Promise<void> = new Promise<void>((resolve) => {
        setTimeout(() => resolve(), 40);
      });
      Promise.race([metricsReady, timeoutPromise]).then(() => {
        if (!this.isDisappeared && this.privacyAccepted) {
          this.startAccessoryServices();
        }
      }).catch(() => {
        if (!this.isDisappeared && this.privacyAccepted) {
          this.startAccessoryServices();
        }
      });
    }
  }

  aboutToDisappear(): void {
    this.isDisappeared = true;
    if (this.mainWindow !== undefined) {
      try {
        this.mainWindow.off('windowSizeChange', this.handleWindowSizeChange);
        this.mainWindow.off('avoidAreaChange', this.handleAvoidAreaChange);
      } catch (error) {
        // Window may already be destroyed.
      }
      this.mainWindow = undefined;
    }
    if (this.touchCaptureActive) {
      this.touchCaptureActive = false;
      native.setTouchEnabled(false);
    }
    this.stopAccessoryServices();
  }

  private parseEngine(): EngineSnapshot | undefined {
    if (this.engine === '{}') {
      return undefined;
    }
    try {
      return JSON.parse(this.engine) as EngineSnapshot;
    } catch (error) {
      return undefined;
    }
  }

  private updateTelemetry(parsed: EngineSnapshot | undefined): void {
    if (parsed === undefined) {
      this.fps = 0;
      this.rxFps = 0;
      this.dropRatePct = 0;
      this.bitrateMbps = 0;
      this.decodeAvgMs = -1;
      this.linkRttMs = -1;
      this.activeCodec = '';
      this.activeResolution = '';
      this.droppedFrames = 0;
      return;
    }
    this.activeCodec = parsed.codec || '';
    this.activeResolution = parsed.resolution || '';
    const totalDropped: number = (parsed.framesDropped || 0) + (parsed.decoderDropped || 0);
    this.droppedFrames = totalDropped;
    this.decodeAvgMs = (parsed.decodeAvgMs !== undefined && parsed.decodeAvgMs >= 0)
      ? parsed.decodeAvgMs
      : -1;
    this.linkRttMs = (parsed.linkRttMs !== undefined && parsed.linkRttMs >= 0)
      ? parsed.linkRttMs
      : -1;
    this.refreshBatteryLevel(false);

    const now: number = Date.now();
    const rendered: number = parsed.decoderRendered || 0;
    const received: number = parsed.framesReceived || 0;
    const rxBytes: number = parsed.rxBytes || 0;
    if (this.lastSampleAt === 0 || rendered < this.lastRendered ||
        received < this.lastReceived || totalDropped < this.lastDropped ||
        rxBytes < this.lastRxBytes) {
      this.lastRendered = rendered;
      this.lastReceived = received;
      this.lastDropped = totalDropped;
      this.lastRxBytes = rxBytes;
      this.lastSampleAt = now;
      return;
    }
    const elapsedMs: number = now - this.lastSampleAt;
    if (elapsedMs < 450) {
      return;
    }
    const frameDelta: number = rendered - this.lastRendered;
    const rxDelta: number = received - this.lastReceived;
    const dropDelta: number = Math.max(0, totalDropped - this.lastDropped);
    const byteDelta: number = rxBytes - this.lastRxBytes;
    this.fps = Math.round(frameDelta * 1000 / elapsedMs);
    this.rxFps = Math.round(rxDelta * 1000 / elapsedMs);
    const denom: number = rxDelta + dropDelta;
    this.dropRatePct = denom > 0 ? (dropDelta * 100 / denom) : 0;
    this.bitrateMbps = (byteDelta * 8) / (elapsedMs * 1000);
    this.lastRendered = rendered;
    this.lastReceived = received;
    this.lastDropped = totalDropped;
    this.lastRxBytes = rxBytes;
    this.lastSampleAt = now;
  }

  private navigate(page: Page): void {
    this.controlsExpanded = false;
    this.page = page;
    if (page === 'display') {
      this.refreshBatteryLevel(true);
    }
    this.syncTouchCapture();
    this.syncWindowPresentation();
  }

  onBackPress(): boolean {
    if (!this.privacyAccepted) {
      if (this.showConsentFullPolicy) {
        this.showConsentFullPolicy = false;
        return true;
      }
      return false;
    }
    if (this.page === 'diagnostics' || this.page === 'about') {
      this.navigate('settings');
      return true;
    }
    if (this.page !== 'home') {
      this.navigate('home');
      return true;
    }
    return false;
  }

  private statusTitle(): string {
    if (this.link.state === 'error') {
      return this.link.message.includes('permission') ? '需要 USB 配件授权' : '暂时无法连接';
    }
    if (this.link.state === 'authorizing') {
      return '等待 USB 配件授权';
    }
    if (this.isDisconnected()) {
      return this.isPeerDisconnected() ? '连接已断开' : '连接已意外断开';
    }
    if (this.link.state === 'connected') {
      if (this.frameReady) {
        return '扩展桌面已就绪';
      }
      return '正在准备画面';
    }
    return '连接数据线即可扩展';
  }

  private statusDetail(): string {
    if (this.link.state === 'error') {
      return this.link.message.includes('permission')
        ? '点按下方重试，并在系统提示弹窗中允许 USB 配件连接。'
        : '请检查电脑端 DeskMate 状态与 USB 数据线连接后重试。';
    }
    if (this.link.state === 'authorizing') {
      return '请在系统提示弹窗中点击允许，建立高速 USB 配件通信通道。';
    }
    if (this.isDisconnected()) {
      return this.isPeerDisconnected()
        ? '电脑端已主动断开连接。无需拔插数据线，点击下方「重新连接」即可直接恢复。'
        : '与电脑端的有线会话已中断。无需拔插数据线，点击下方「重新连接」即可重新握手。';
    }
    if (this.link.state === 'connected') {
      if (this.frameReady) {
        return '已建立低延迟有线扩展桌面，可随时进入全屏画面与反向触控。';
      }
      return 'USB 已连接，正在协商编码格式与虚拟显示器首帧画面。';
    }
    if (this.isPhone) {
      return '连接电脑后将自动匹配手机比例创建虚拟扩展屏，出画后自动切换横屏，支持低延迟画面与反向触控。';
    }
    return '连接电脑后将自动匹配平板比例创建虚拟扩展屏，支持低延迟画面与反向触控。';
  }

  private badgeFgColor(): Resource {
    if (this.frameReady) {
      return $r('app.color.dm_accent');
    }
    if (this.isDisconnected()) {
      return this.isPeerDisconnected() ? $r('app.color.dm_ink_secondary') : $r('app.color.dm_warning');
    }
    if (this.link.state === 'connected') {
      return $r('app.color.dm_positive');
    }
    if (this.link.state === 'authorizing') {
      return $r('app.color.dm_warning');
    }
    if (this.link.state === 'error') {
      return $r('app.color.dm_danger');
    }
    return $r('app.color.dm_ink_secondary');
  }

  private badgeBgColor(): Resource {
    if (this.frameReady) {
      return $r('app.color.dm_accent_soft');
    }
    if (this.isDisconnected()) {
      return this.isPeerDisconnected() ? $r('app.color.dm_subtle') : $r('app.color.dm_warning_soft');
    }
    if (this.link.state === 'connected') {
      return $r('app.color.dm_positive_soft');
    }
    if (this.link.state === 'authorizing') {
      return $r('app.color.dm_warning_soft');
    }
    if (this.link.state === 'error') {
      return $r('app.color.dm_danger_soft');
    }
    return $r('app.color.dm_subtle');
  }

  private badgeBorderColor(): Resource {
    if (this.frameReady) {
      return $r('app.color.dm_accent_border');
    }
    if (this.isDisconnected()) {
      return this.isPeerDisconnected() ? $r('app.color.dm_hairline') : $r('app.color.dm_warning_border');
    }
    if (this.link.state === 'connected') {
      return $r('app.color.dm_positive_border');
    }
    if (this.link.state === 'authorizing') {
      return $r('app.color.dm_warning_border');
    }
    if (this.link.state === 'error') {
      return $r('app.color.dm_danger_border');
    }
    return $r('app.color.dm_hairline');
  }

  private statusDotColor(): Resource {
    if (this.frameReady) {
      return $r('app.color.dm_accent');
    }
    if (this.isDisconnected()) {
      return this.isPeerDisconnected() ? $r('app.color.dm_ink_muted') : $r('app.color.dm_warning');
    }
    if (this.link.state === 'connected') {
      return $r('app.color.dm_positive');
    }
    if (this.link.state === 'authorizing') {
      return $r('app.color.dm_warning');
    }
    if (this.link.state === 'error') {
      return $r('app.color.dm_danger');
    }
    return $r('app.color.dm_ink_muted');
  }

  private diagnosticRows(): Array<DiagnosticRow> {
    const parsed: EngineSnapshot | undefined = this.parseEngine();
    const resTargetLabel: string =
      resolutionDisplayName(this.preferredResolution, this.customWidth, this.customHeight);
    if (parsed === undefined) {
      return [
        { label: '连接状态', value: this.statusTitle() },
        { label: 'USB 链路', value: this.link.message },
        { label: '偏好编码', value: codecDisplayName(this.preferredCodec) },
        { label: '目标分辨率', value: resTargetLabel },
        { label: '目标帧率', value: refreshDisplayName(this.preferredRefreshHz) },
        { label: '会话快照', value: '暂无会话数据' }
      ];
    }
    const dropped: number = (parsed.framesDropped || 0) + (parsed.decoderDropped || 0);
    const pushMax: string = (parsed.decoderPushMaxGapMs || 0).toFixed(2);
    const outMin: string = (parsed.decoderOutMinGapMs || 0).toFixed(2);
    const outAvg: string = (parsed.decoderOutAvgGapMs || 0).toFixed(2);
    const outMax: string = (parsed.decoderOutMaxGapMs || 0).toFixed(2);
    const refreshLabel: string = parsed.preferredRefreshLabel || refreshDisplayName(this.preferredRefreshHz);
    return [
      { label: '连接状态', value: this.statusTitle() },
      { label: 'USB 链路', value: this.link.message },
      { label: '会话阶段', value: parsed.session },
      { label: '协商编码', value: `${parsed.codec || '未协商'}（偏好：${codecDisplayName(parsed.preferredCodec || this.preferredCodec)}）` },
      { label: '输出规格', value: `${parsed.resolution || parsed.profile || '未协商'}（目标：${resTargetLabel} · ${refreshLabel} / 屏幕 ${parsed.displayResolution || ''}@${parsed.displayRefreshHz || 0}Hz）` },
      { label: '实时性能', value: `Rx ${this.rxFps} / Rd ${this.fps} FPS · ${this.bitrateMbps.toFixed(1)} Mbps · 丢帧 ${this.dropRatePct.toFixed(2)}%` },
      { label: '链路与解码延迟', value: `USB RTT ${this.linkRttMs >= 0 ? this.linkRttMs.toFixed(1) + ' ms' : '--'} · 解码 ${this.decodeAvgMs >= 0 ? this.decodeAvgMs.toFixed(2) + ' ms' : '--'}` },
      { label: '解码抖动(5s)', value: `pushMax ${pushMax}ms · out ${outMin}/${outAvg}/${outMax}ms (${parsed.decoderFrames5s || 0}帧)` },
      { label: '帧统计', value: `收 ${parsed.framesReceived} · 交 ${parsed.decoderSubmitted} · 渲 ${parsed.decoderRendered} · 丢 ${dropped} · 错 ${parsed.decoderErrors || 0}` },
      { label: '触控转发', value: `已发送 ${parsed.inputSent} · 丢弃 ${parsed.inputRejected}` },
      { label: '失败原因', value: parsed.failure.length > 0 ? parsed.failure : '无' },
      { label: '错误详情', value: parsed.error.length > 0 ? parsed.error : '无' }
    ];
  }

  @Builder
  private headerTab(target: Page, label: string) {
    Button({ type: ButtonType.Normal }) {
      Text(label)
        .fontSize(12)
        .fontWeight(this.page === target ? FontWeight.Medium : FontWeight.Normal)
        .fontColor(this.page === target ? $r('app.color.dm_ink') : $r('app.color.dm_ink_secondary'))
        .padding({ left: 14, right: 14, top: 6, bottom: 6 })
    }
    .backgroundColor(this.page === target ? $r('app.color.dm_seg_thumb') : Color.Transparent)
    .borderRadius(999)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
    .onClick(() => this.navigate(target))
  }

  @Builder
  private bottomTab(target: Page, label: string) {
    Button({ type: ButtonType.Normal }) {
      Text(label)
        .fontSize(12)
        .fontWeight(this.page === target ? FontWeight.Medium : FontWeight.Normal)
        .fontColor(this.page === target ? $r('app.color.dm_ink') : $r('app.color.dm_ink_secondary'))
        .width('100%')
        .textAlign(TextAlign.Center)
        .padding({ top: 7, bottom: 7 })
    }
    .layoutWeight(1)
    .backgroundColor(this.page === target ? $r('app.color.dm_seg_thumb') : Color.Transparent)
    .borderRadius(999)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
    .onClick(() => this.navigate(target))
  }

  @Builder
  private settingsViewNode(compact: boolean) {
    SettingsView({
      compact: compact,
      windowWidthVp: this.windowWidthVp,
      isPhone: this.isPhone,
      showFps: this.showFps,
      preferredCodec: this.preferredCodec,
      preferredRefreshHz: this.preferredRefreshHz,
      preferredResolution: this.preferredResolution,
      customWidth: this.customWidth,
      customHeight: this.customHeight,
      customWidthDraft: this.customWidthDraft,
      customHeightDraft: this.customHeightDraft,
      customResolutionError: this.customResolutionError,
      safeAreaMode: this.safeAreaMode,
      activeCodec: this.activeCodec,
      activeResolution: this.activeResolution,
      pendingReconnect: this.hasPendingReconnectChange(),
      appVersionName: this.appVersionName,
      appVersionCode: this.appVersionCode,
      appBundleName: this.appBundleName,
      onToggleShowFps: (enabled: boolean) => {
        this.showFps = enabled;
      },
      onSelectSafeArea: (mode: string) => this.selectSafeAreaMode(mode),
      onSelectCodec: (codec: string) => this.selectCodec(codec),
      onSelectResolution: (key: string) => this.selectResolution(key),
      onCustomWidthChange: (val: string) => {
        this.customWidthDraft = val;
        this.customResolutionError = '';
      },
      onCustomHeightChange: (val: string) => {
        this.customHeightDraft = val;
        this.customResolutionError = '';
      },
      onApplyCustomResolution: () => this.applyCustomResolution(),
      onSelectRefreshHz: (encodedHz: number) => this.selectRefreshHz(encodedHz),
      onReconnect: () => this.triggerReconnect(false),
      onOpenDiagnostics: () => this.navigate('diagnostics'),
      onReconnectUsb: () => this.handleReconnectUsbAction()
    })
  }

  @Builder
  private shell() {
    Column() {
      // Top navigation header
      if (this.isCompactLayout()) {
        Row({ space: 12 }) {
          if (this.page !== 'home') {
            Button({ type: ButtonType.Normal }) {
              Row({ space: 4 }) {
                StudioGlyph({
                  name: 'back',
                  glyphSize: 18,
                  color: $r('app.color.dm_ink_secondary')
                })
                Text('返回')
                  .fontSize(12.5)
                  .fontColor($r('app.color.dm_ink'))
              }
              .alignItems(VerticalAlign.Center)
            }
            .height(32)
            .padding({ left: 12, right: 12 })
            .backgroundColor($r('app.color.dm_subtle'))
            .borderRadius(999)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => this.onBackPress())
          } else {
            Text('DeskMate')
              .fontSize(15.5)
              .fontWeight(FontWeight.Medium)
              .letterSpacing(-0.2)
              .fontColor($r('app.color.dm_ink'))
          }

          Blank()

          Row({ space: 6 }) {
            Row()
              .width(6)
              .height(6)
              .borderRadius(3)
              .backgroundColor(this.statusDotColor())
            Text(this.shortStatusLabel())
              .fontSize(11)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.badgeFgColor())
          }
          .padding({ left: 10, right: 10, top: 4, bottom: 4 })
          .backgroundColor(this.badgeBgColor())
          .borderRadius(999)
        }
        .width('100%')
        .padding({ left: 16, right: 16, top: Math.max(this.safeTopVp + 6, 14), bottom: 10 })
        .backgroundColor($r('app.color.dm_canvas'))
      } else {
        Row({ space: 16 }) {
          if (this.page !== 'home') {
            Button({ type: ButtonType.Normal }) {
              Row({ space: 4 }) {
                StudioGlyph({
                  name: 'back',
                  glyphSize: 18,
                  color: $r('app.color.dm_ink_secondary')
                })
                Text('返回')
                  .fontSize(12.5)
                  .fontColor($r('app.color.dm_ink'))
              }
              .alignItems(VerticalAlign.Center)
            }
            .height(34)
            .padding({ left: 13, right: 13 })
            .backgroundColor($r('app.color.dm_subtle'))
            .borderRadius(999)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => this.onBackPress())
          } else {
            Row({ space: 10 }) {
              Text('DeskMate')
                .fontSize(15.5)
                .fontWeight(FontWeight.Medium)
                .letterSpacing(-0.2)
                .fontColor($r('app.color.dm_ink'))

              Row({ space: 6 }) {
                Row()
                  .width(6)
                  .height(6)
                  .borderRadius(3)
                  .backgroundColor(this.statusDotColor())
                Text(this.shortStatusLabel())
                  .fontSize(11)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.badgeFgColor())
              }
              .padding({ left: 10, right: 10, top: 4, bottom: 4 })
              .backgroundColor(this.badgeBgColor())
              .borderRadius(999)
            }
          }

          Blank()

          Row({ space: 2 }) {
            this.headerTab('home', '连接')
            this.headerTab('settings', '设置')
            this.headerTab('diagnostics', '诊断')
          }
          .padding(3)
          .backgroundColor($r('app.color.dm_subtle'))
          .borderRadius(999)
        }
        .width('100%')
        .padding({ left: 28, right: 28, top: Math.max(this.safeTopVp + 8, 22), bottom: 10 })
        .backgroundColor($r('app.color.dm_canvas'))
      }

      if (!this.isCompactLayout() && this.page === 'settings') {
        Column() {
          this.settingsViewNode(false)
        }
        .width('100%')
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Center)
      } else {
        Scroll() {
          Column() {
            if (this.page === 'home') {
              HomeView({
                compact: this.isCompactLayout(),
                isPhone: this.isPhone,
                linkState: this.link.state,
                frameReady: this.frameReady,
                disconnected: this.isDisconnected(),
                peerDisconnected: this.isPeerDisconnected(),
                fps: this.fps,
                bitrateMbps: this.bitrateMbps,
                activeCodec: this.activeCodec,
                activeResolution: this.activeResolution,
                preferredCodec: this.preferredCodec,
                statusTitleText: this.statusTitle(),
                statusDetailText: this.statusDetail(),
                onRetryUsb: () => this.accessoryLink.retry(),
                onReconnect: () => this.triggerReconnect(false),
                onEnterDisplay: () => this.navigate('display'),
                onOpenSettings: () => this.navigate('settings'),
                onOpenDiagnostics: () => this.navigate('diagnostics')
              })
            } else if (this.page === 'settings') {
              this.settingsViewNode(true)
            } else if (this.page === 'about') {
              AboutContentView({
                compact: this.isCompactLayout(),
                appVersionName: this.appVersionName,
                appVersionCode: this.appVersionCode,
                appBundleName: this.appBundleName,
                onNavigateSettings: () => this.navigate('settings'),
                onNavigateHome: () => this.navigate('home')
              })
            } else {
              DiagnosticsView({
                compact: this.isCompactLayout(),
                isPhone: this.isPhone,
                linkState: this.link.state,
                frameReady: this.frameReady,
                disconnected: this.isDisconnected(),
                peerDisconnected: this.isPeerDisconnected(),
                fps: this.fps,
                activeCodec: this.activeCodec,
                activeResolution: this.activeResolution,
                rows: this.diagnosticRows(),
                onReconnectUsb: () => this.handleReconnectUsbAction(),
                onBackSettings: () => this.navigate('settings'),
                onBackHome: () => this.navigate('home')
              })
            }
          }
          .width('100%')
        }
        .width('100%')
        .layoutWeight(1)
        .align(!this.isCompactLayout() && this.page === 'home' ? Alignment.Center : Alignment.Top)
      }

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)

      if (this.isCompactLayout()) {
        Row() {
          Row({ space: 2 }) {
            this.bottomTab('home', '连接')
            this.bottomTab('settings', '设置')
            this.bottomTab('diagnostics', '诊断')
          }
          .width('100%')
          .padding(3)
          .backgroundColor($r('app.color.dm_subtle'))
          .borderRadius(999)
        }
        .width('100%')
        .padding({ left: 14, right: 14, top: 8, bottom: Math.max(10, this.safeBottomVp) })
        .backgroundColor($r('app.color.dm_surface'))
      } else {
        Row() {
          Text('USB-C AOA 硬件直连 · 自动 HiDPI 虚拟屏 · 多点与双指触控')
            .fontSize(11)
            .fontColor($r('app.color.dm_ink_muted'))
          Blank()
          Row({ space: 6 }) {
            Row()
              .width(6)
              .height(6)
              .borderRadius(3)
              .backgroundColor(this.statusDotColor())
            Text(`${this.activeCodec.length > 0 ? this.activeCodec : this.preferredCodec.toUpperCase()} · ${this.activeResolution.length > 0 ? this.activeResolution : '待机'}`)
              .fontSize(11)
              .fontColor($r('app.color.dm_ink_secondary'))
          }
        }
        .width('100%')
        .constraintSize({ minHeight: 32 + this.safeBottomVp })
        .padding({ left: 28, right: 28, top: 6, bottom: Math.max(6, this.safeBottomVp) })
        .backgroundColor($r('app.color.dm_surface'))
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor($r('app.color.dm_canvas'))
    .zIndex(1)
  }

  private xComponentWidth(): string {
    if (this.page !== 'display') {
      return '100%';
    }
    return `${this.currentDisplayViewport().widthVp}vp`;
  }

  private xComponentHeight(): string {
    if (this.page !== 'display') {
      return '100%';
    }
    return `${this.currentDisplayViewport().heightVp}vp`;
  }

  private xComponentMarginLeft(): number {
    return this.page === 'display' ? this.currentDisplayViewport().leftVp : 0;
  }

  private xComponentMarginTop(): number {
    return this.page === 'display' ? this.currentDisplayViewport().topVp : 0;
  }

  build() {
    Stack({ alignContent: Alignment.TopStart }) {
      XComponent({
        id: 'deskmate_surface',
        type: XComponentType.SURFACE,
        libraryname: 'deskmate_device'
      })
        .width(this.xComponentWidth())
        .height(this.xComponentHeight())
        .margin({
          left: this.xComponentMarginLeft(),
          top: this.xComponentMarginTop()
        })
        .backgroundColor('#000000')

      if (!this.privacyAccepted) {
        PrivacyConsentGate({
          windowHeightVp: this.windowHeightVp,
          safeTopVp: this.safeTopVp,
          safeBottomVp: this.safeBottomVp,
          privacyDeclined: this.privacyDeclined,
          showConsentFullPolicy: this.showConsentFullPolicy,
          onToggleFullPolicy: () => {
            this.showConsentFullPolicy = !this.showConsentFullPolicy;
          },
          onAccept: () => this.acceptPrivacyPolicy(),
          onDecline: () => this.declinePrivacyPolicy()
        })
      } else if (this.page !== 'display') {
        this.shell()
      } else {
        DisplayHudOverlay({
          isPhone: this.isPhone,
          controlsExpanded: this.controlsExpanded,
          showFps: this.showFps,
          rxFps: this.rxFps,
          fps: this.fps,
          bitrateMbps: this.bitrateMbps,
          activeCodec: this.activeCodec,
          activeResolution: this.activeResolution,
          dropRatePct: this.dropRatePct,
          linkRttMs: this.linkRttMs,
          decodeAvgMs: this.decodeAvgMs,
          batteryLevel: this.batteryLevel,
          padLeft: Math.max(14, this.currentDisplayViewport().safeLeftVp + 6),
          padRight: Math.max(14, this.currentDisplayViewport().safeRightVp + 6),
          padTop: Math.max(10, this.currentDisplayViewport().safeTopVp + 8),
          onReturnHome: () => this.navigate('home'),
          onToggleControls: () => {
            this.getUIContext().animateTo({ duration: 180, curve: Curve.EaseOut }, () => {
              this.controlsExpanded = !this.controlsExpanded;
            });
          }
        })
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor('#000000')
  }
}
