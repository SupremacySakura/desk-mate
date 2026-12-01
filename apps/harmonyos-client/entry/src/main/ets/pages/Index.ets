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
  APP_DISPLAY_NAME,
  CONTACT_EMAIL,
  DEVELOPER_NAME,
  FALLBACK_BUNDLE_NAME,
  FALLBACK_VERSION_CODE,
  FALLBACK_VERSION_NAME,
  PRIVACY_CONSENT_HIGHLIGHTS,
  PRIVACY_ONE_LINE_COMMITMENT,
  PRIVACY_POLICY_SECTIONS,
  PRIVACY_UPDATED_DATE,
  PrivacySection
} from '../deskmate/PrivacyContent';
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

interface EngineSnapshot {
  session: string;
  failure: string;
  profile: string;
  codec: string;
  resolution: string;
  preferredCodec: string;
  preferredRefreshHz?: number;
  preferredRefreshLabel?: string;
  preferredResolution?: string;
  displayResolution?: string;
  displayRefreshHz?: number;
  rxBytes: number;
  lifecycle: string;
  surface: string;
  framesReceived: number;
  framesDropped: number;
  decoderRendered: number;
  decoderSubmitted: number;
  decoderDropped: number;
  decoderErrors?: number;
  decoderPushMaxGapMs?: number;
  decoderOutMinGapMs?: number;
  decoderOutAvgGapMs?: number;
  decoderOutMaxGapMs?: number;
  decoderFrames5s?: number;
  decodeAvgMs?: number;
  linkRttMs?: number;
  decoderOpens: number;
  inputSent: number;
  inputRejected: number;
  error: string;
}

interface CodecOption {
  value: string;
  title: string;
  subtitle: string;
}

interface RefreshOption {
  value: number;
  title: string;
  subtitle: string;
}

interface ResolutionOption {
  value: string;
  width: number;
  height: number;
  title: string;
  subtitle: string;
}

const RESOLUTION_OPTIONS: Array<ResolutionOption> = [
  { value: 'auto', width: 0, height: 0, title: '自适应', subtitle: '跟随屏幕' },
  { value: '1280x720', width: 1280, height: 720, title: '1280×720', subtitle: '720p · 16:9' },
  { value: '1920x1080', width: 1920, height: 1080, title: '1920×1080', subtitle: '1080p · 16:9' },
  { value: '1920x1200', width: 1920, height: 1200, title: '1920×1200', subtitle: '1200p · 16:10' },
  { value: '2560x1440', width: 2560, height: 1440, title: '2560×1440', subtitle: '2K · 16:9' },
  { value: '2560x1600', width: 2560, height: 1600, title: '2560×1600', subtitle: '2.5K · 16:10' },
  { value: '2160x1440', width: 2160, height: 1440, title: '2160×1440', subtitle: '3:2 高清' },
  { value: 'custom', width: 0, height: 0, title: '自定义', subtitle: '手动输入' }
];

const REFRESH_OPTIONS: Array<RefreshOption> = [
  { value: 0, title: '自动', subtitle: '跟随屏幕' },
  { value: 60, title: '60 Hz', subtitle: '标准' },
  { value: 5994, title: '59.94 Hz', subtitle: 'NTSC' },
  { value: 90, title: '90 Hz', subtitle: '流畅' },
  { value: 120, title: '120 Hz', subtitle: '高刷' },
  { value: 11988, title: '119.88 Hz', subtitle: '高刷 NTSC' },
  { value: 144, title: '144 Hz', subtitle: '极速' }
];

const CODEC_OPTIONS: Array<CodecOption> = [
  { value: 'auto', title: '自动', subtitle: '优先 HEVC' },
  { value: 'hevc', title: 'HEVC', subtitle: 'H.265' },
  { value: 'h264', title: 'H.264', subtitle: 'AVC' }
];

const SAFE_AREA_OPTIONS: Array<CodecOption> = [
  { value: 'auto', title: '自动避让', subtitle: '避开挖孔与四角' },
  { value: 'symmetric', title: '对称居中', subtitle: '左右对称留边' },
  { value: 'fullscreen', title: '全屏铺满', subtitle: '无安全区内缩' }
];

interface DiagnosticRow {
  label: string;
  value: string;
}

type Page = 'home' | 'settings' | 'diagnostics' | 'about' | 'display';

/**
 * Quiet Squircle wired dual-display schematic (Host + USB-C AOA + HarmonyOS tablet/phone).
 */
@Component
struct WiredLinkSchematic {
  @Prop @Watch('redraw') linked: boolean = false;
  @Prop @Watch('redraw') streaming: boolean = false;
  @Prop @Watch('redraw') disconnected: boolean = false;
  @Prop @Watch('redraw') peerDisconnected: boolean = false;
  @Prop @Watch('redraw') fps: number = 0;
  @Prop @Watch('redraw') codecText: string = '';
  @Prop @Watch('redraw') resolutionText: string = '';
  @Prop compact: boolean = false;
  @Prop @Watch('redraw') isPhone: boolean = false;
  @StorageProp('deskMateDarkMode') @Watch('redraw') darkMode: boolean = false;

  private settings: RenderingContextSettings = new RenderingContextSettings(true);
  private ctx: CanvasRenderingContext2D = new CanvasRenderingContext2D(this.settings);

  private redraw(): void {
    this.drawDiagram();
  }

  private drawRoundedRect(
    x: number,
    y: number,
    w: number,
    h: number,
    r: number
  ): void {
    this.ctx.beginPath();
    this.ctx.moveTo(x + r, y);
    this.ctx.lineTo(x + w - r, y);
    this.ctx.arcTo(x + w, y, x + w, y + r, r);
    this.ctx.lineTo(x + w, y + h - r);
    this.ctx.arcTo(x + w, y + h, x + w - r, y + h, r);
    this.ctx.lineTo(x + r, y + h);
    this.ctx.arcTo(x, y + h, x, y + h - r, r);
    this.ctx.lineTo(x, y + r);
    this.ctx.arcTo(x, y, x + r, y, r);
    this.ctx.closePath();
  }

  private drawDiagram(): void {
    const w: number = this.ctx.width;
    const h: number = this.ctx.height;
    if (w <= 10 || h <= 10) {
      return;
    }

    this.ctx.clearRect(0, 0, w, h);

    const accentColor: string = this.darkMode ? '#4F8BFF' : '#2563EB';
    const accentSoft: string = this.darkMode ? '#18253D' : '#EFF6FF';
    const positiveColor: string = this.darkMode ? '#34D399' : '#15803D';
    const warningColor: string = this.darkMode ? '#FBBF24' : '#B45309';
    const warningSoft: string = this.darkMode ? '#2C2412' : '#FFFBEB';
    const inkColor: string = this.darkMode ? '#F4F4F5' : '#18181B';
    const inkSecondary: string = this.darkMode ? '#A1A1AA' : '#5A5A60';
    const inkMuted: string = this.darkMode ? '#71717A' : '#8B8B92';
    const surfaceColor: string = this.darkMode ? '#181A1E' : '#FFFFFF';
    const subtleColor: string = this.darkMode ? '#212429' : '#ECECE8';
    const hairlineColor: string = this.darkMode ? '#2A2D33' : '#E2E1DC';
    const activeColor: string = this.streaming
      ? accentColor
      : (this.disconnected
        ? (this.peerDisconnected ? inkMuted : warningColor)
        : (this.linked ? positiveColor : inkMuted));

    // Subtle dot grid inside schematic canvas
    const step: number = 16;
    this.ctx.fillStyle = hairlineColor;
    for (let gx: number = 14; gx < w - 10; gx += step) {
      for (let gy: number = 14; gy < h - 10; gy += step) {
        this.ctx.beginPath();
        this.ctx.arc(gx, gy, 0.9, 0, Math.PI * 2);
        this.ctx.fill();
      }
    }

    const cy: number = h * 0.5;
    const macW: number = Math.min(w * (this.compact ? 0.34 : 0.33), this.compact ? 98 : 122);
    const macH: number = macW * 0.64;
    const macX: number = w * (this.compact ? 0.08 : 0.12);
    const macY: number = cy - macH * 0.54;

    const padW: number = Math.min(w * (this.compact ? 0.36 : 0.35), this.compact ? 106 : 132);
    const padH: number = this.isPhone ? padW * 0.58 : padW * 0.68;
    const padX: number = w * (this.compact ? 0.92 : 0.88) - padW;
    const padY: number = cy - padH * 0.46;

    // Smooth USB-C link connector
    const busStartX: number = macX + macW;
    const busStartY: number = cy;
    const busEndX: number = padX;
    const busEndY: number = cy;
    const busMidX: number = (busStartX + busEndX) * 0.5;

    this.ctx.strokeStyle = this.disconnected
      ? (this.peerDisconnected ? hairlineColor : warningColor)
      : (this.linked ? activeColor : hairlineColor);
    this.ctx.lineWidth = this.linked && !this.disconnected ? 1.8 : 1.3;
    if (this.disconnected) {
      this.ctx.setLineDash([4, 4]);
    }
    this.ctx.beginPath();
    this.ctx.moveTo(busStartX, busStartY);
    this.ctx.lineTo(busEndX, busEndY);
    this.ctx.stroke();
    if (this.disconnected) {
      this.ctx.setLineDash([]);
    }

    // Central USB-C pill badge
    const pillW: number = 42;
    const pillH: number = 18;
    this.drawRoundedRect(busMidX - pillW * 0.5, cy - pillH * 0.5, pillW, pillH, 9);
    this.ctx.fillStyle = this.disconnected
      ? (this.peerDisconnected ? subtleColor : warningSoft)
      : (this.linked ? accentSoft : subtleColor);
    this.ctx.fill();
    this.ctx.strokeStyle = this.disconnected
      ? (this.peerDisconnected ? hairlineColor : warningColor)
      : (this.linked ? activeColor : hairlineColor);
    this.ctx.lineWidth = 1.0;
    this.ctx.stroke();

    this.ctx.fillStyle = this.disconnected
      ? (this.peerDisconnected ? inkMuted : warningColor)
      : (this.linked ? activeColor : inkMuted);
    this.ctx.font = '600 9px monospace';
    this.ctx.textAlign = 'center';
    this.ctx.fillText('USB-C', busMidX, cy + 3.2);

    // 1. Primary Mac display tile
    this.drawRoundedRect(macX, macY, macW, macH, 10);
    this.ctx.fillStyle = surfaceColor;
    this.ctx.fill();
    this.ctx.strokeStyle = hairlineColor;
    this.ctx.lineWidth = 1.2;
    this.ctx.stroke();

    const macCenterX: number = macX + macW * 0.5;
    const standBottom: number = macY + macH + 9;
    this.ctx.strokeStyle = inkMuted;
    this.ctx.lineWidth = 1.2;
    this.ctx.beginPath();
    this.ctx.moveTo(macCenterX, macY + macH);
    this.ctx.lineTo(macCenterX, standBottom);
    this.ctx.moveTo(macCenterX - macW * 0.16, standBottom);
    this.ctx.lineTo(macCenterX + macW * 0.16, standBottom);
    this.ctx.stroke();

    this.ctx.fillStyle = inkColor;
    this.ctx.font = this.compact ? '500 10.5px sans-serif' : '600 11.5px sans-serif';
    this.ctx.textAlign = 'center';
    this.ctx.fillText('电脑主屏', macCenterX, macY + macH * 0.48);

    this.ctx.fillStyle = inkMuted;
    this.ctx.font = '400 9.5px monospace';
    this.ctx.fillText('HOST', macCenterX, macY + macH * 0.72);

    // 2. HarmonyOS Tablet / Phone extended display tile
    const cornerRadius: number = this.isPhone ? 12 : 10;
    this.drawRoundedRect(padX, padY, padW, padH, cornerRadius);
    this.ctx.fillStyle = this.streaming ? accentSoft : surfaceColor;
    this.ctx.fill();
    this.ctx.strokeStyle = this.linked ? activeColor : hairlineColor;
    this.ctx.lineWidth = this.linked ? 1.5 : 1.2;
    this.ctx.stroke();

    // Active status dot in top-right of device screen
    this.ctx.fillStyle = activeColor;
    this.ctx.beginPath();
    this.ctx.arc(padX + padW - 10, padY + 10, 2.8, 0, Math.PI * 2);
    this.ctx.fill();

    const padCenterX: number = padX + padW * 0.5;
    this.ctx.fillStyle = this.streaming ? accentColor : inkColor;
    this.ctx.font = this.compact ? '600 10.5px sans-serif' : '600 11.5px sans-serif';
    this.ctx.textAlign = 'center';
    this.ctx.fillText(
      this.streaming && this.fps > 0 ? `${this.fps} FPS` : (this.isPhone ? '手机副屏' : '扩展副屏'),
      padCenterX,
      padY + padH * 0.48
    );

    this.ctx.fillStyle = this.disconnected
      ? (this.peerDisconnected ? inkMuted : warningColor)
      : (this.linked ? inkSecondary : inkMuted);
    this.ctx.font = '400 9.5px monospace';
    const subText: string = this.streaming
      ? (this.codecText.length > 0 ? this.codecText : 'LIVE')
      : (this.disconnected ? 'DISCONNECTED' : (this.linked ? 'USB READY' : 'STANDBY'));
    this.ctx.fillText(subText, padCenterX, padY + padH * 0.72);
  }

  build() {
    Column({ space: 0 }) {
      Row({ space: 8 }) {
        Text('有线链路拓扑')
          .fontSize(12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink'))
          .layoutWeight(1)

        Row({ space: 5 }) {
          Row()
            .width(6)
            .height(6)
            .borderRadius(3)
            .backgroundColor(this.streaming
              ? $r('app.color.dm_accent')
              : (this.disconnected
                ? (this.peerDisconnected ? $r('app.color.dm_ink_muted') : $r('app.color.dm_warning'))
                : (this.linked ? $r('app.color.dm_positive') : $r('app.color.dm_ink_muted'))))
          Text(this.streaming
            ? '推流中'
            : (this.disconnected
              ? (this.peerDisconnected ? '已断开' : '连接中断')
              : (this.linked ? 'USB 已连接' : '待连接')))
            .fontSize(11)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.streaming
              ? $r('app.color.dm_accent')
              : (this.disconnected
                ? (this.peerDisconnected ? $r('app.color.dm_ink_secondary') : $r('app.color.dm_warning'))
                : (this.linked ? $r('app.color.dm_positive') : $r('app.color.dm_ink_secondary'))))
        }
        .padding({ left: 8, right: 8, top: 3, bottom: 3 })
        .backgroundColor(this.streaming
          ? $r('app.color.dm_accent_soft')
          : (this.disconnected
            ? (this.peerDisconnected ? $r('app.color.dm_subtle') : $r('app.color.dm_warning_soft'))
            : (this.linked ? $r('app.color.dm_positive_soft') : $r('app.color.dm_subtle'))))
        .border({
          width: 0.8,
          color: this.streaming
            ? $r('app.color.dm_accent_border')
            : (this.disconnected
              ? (this.peerDisconnected ? $r('app.color.dm_hairline') : $r('app.color.dm_warning_border'))
              : (this.linked ? $r('app.color.dm_positive_border') : $r('app.color.dm_hairline')))
        })
        .borderRadius(999)
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 11, bottom: 10 })

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)

      Canvas(this.ctx)
        .width('100%')
        .height(this.compact ? (this.isPhone ? 152 : 172) : 210)
        .backgroundColor($r('app.color.dm_canvas'))
        .onReady(() => this.drawDiagram())
        .onAreaChange(() => this.drawDiagram())

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)

      Row({ space: 8 }) {
        Text('USB-C AOA 直连')
          .fontSize(11)
          .fontColor($r('app.color.dm_ink_muted'))
        Text(this.disconnected
          ? (this.peerDisconnected ? '电脑端已主动断开' : '会话已意外中断')
          : (this.resolutionText.length > 0
            ? `${this.codecText || 'HEVC'} · ${this.resolutionText}`
            : (this.linked ? '正在同步分辨率' : '等待数据线握手')))
          .fontSize(11)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink_secondary'))
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .layoutWeight(1)
          .textAlign(TextAlign.End)
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 10, bottom: 10 })
      .backgroundColor($r('app.color.dm_surface'))
    }
    .width('100%')
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(16)
    .clip(true)
  }
}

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

  private deviceLabel(): string {
    return this.isPhone ? '手机' : '平板';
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

  private refreshDisplayName(encodedHz: number): string {
    const found: RefreshOption | undefined = REFRESH_OPTIONS.find((item: RefreshOption) => item.value === encodedHz);
    return found !== undefined ? found.title : '自动';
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

  private normalizeResolutionKey(value: string): string {
    const found: ResolutionOption | undefined =
      RESOLUTION_OPTIONS.find((item: ResolutionOption) => item.value === value);
    return found !== undefined ? found.value : 'auto';
  }

  private resolveTargetResolutionDims(): Array<number> {
    const key: string = this.normalizeResolutionKey(this.preferredResolution);
    if (key === 'auto') {
      return [0, 0];
    }
    if (key === 'custom') {
      const w: number = Math.min(3840, Math.max(640, Math.round(this.customWidth))) & ~1;
      const h: number = Math.min(2160, Math.max(480, Math.round(this.customHeight))) & ~1;
      return [Math.max(w, h), Math.min(w, h)];
    }
    const found: ResolutionOption | undefined =
      RESOLUTION_OPTIONS.find((item: ResolutionOption) => item.value === key);
    return found !== undefined ? [found.width, found.height] : [0, 0];
  }

  private resolutionDisplayName(): string {
    const key: string = this.normalizeResolutionKey(this.preferredResolution);
    if (key === 'auto') {
      return '自适应（跟随屏幕）';
    }
    if (key === 'custom') {
      const dims: Array<number> = this.resolveTargetResolutionDims();
      return `自定义（${dims[0]}×${dims[1]}）`;
    }
    const found: ResolutionOption | undefined =
      RESOLUTION_OPTIONS.find((item: ResolutionOption) => item.value === key);
    return found !== undefined ? found.title : '自适应';
  }

  private syncPreferredResolutionToNative(): void {
    const dims: Array<number> = this.resolveTargetResolutionDims();
    native.setPreferredResolution(dims[0], dims[1]);
  }

  private selectResolution(key: string): void {
    const normalized: string = this.normalizeResolutionKey(key);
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

  private codecDisplayName(value: string): string {
    if (value === 'hevc') {
      return 'HEVC (H.265)';
    }
    if (value === 'h264') {
      return 'H.264 (AVC)';
    }
    return '自动（优先 HEVC）';
  }

  private diagnosticRows(): Array<DiagnosticRow> {
    const parsed: EngineSnapshot | undefined = this.parseEngine();
    if (parsed === undefined) {
      return [
        { label: '连接状态', value: this.statusTitle() },
        { label: 'USB 链路', value: this.link.message },
        { label: '偏好编码', value: this.codecDisplayName(this.preferredCodec) },
        { label: '目标分辨率', value: this.resolutionDisplayName() },
        { label: '目标帧率', value: this.refreshDisplayName(this.preferredRefreshHz) },
        { label: '会话快照', value: '暂无会话数据' }
      ];
    }
    const dropped: number = (parsed.framesDropped || 0) + (parsed.decoderDropped || 0);
    const pushMax: string = (parsed.decoderPushMaxGapMs || 0).toFixed(2);
    const outMin: string = (parsed.decoderOutMinGapMs || 0).toFixed(2);
    const outAvg: string = (parsed.decoderOutAvgGapMs || 0).toFixed(2);
    const outMax: string = (parsed.decoderOutMaxGapMs || 0).toFixed(2);
    const refreshLabel: string = parsed.preferredRefreshLabel || this.refreshDisplayName(this.preferredRefreshHz);
    const resTargetLabel: string = this.resolutionDisplayName();
    return [
      { label: '连接状态', value: this.statusTitle() },
      { label: 'USB 链路', value: this.link.message },
      { label: '会话阶段', value: parsed.session },
      { label: '协商编码', value: `${parsed.codec || '未协商'}（偏好：${this.codecDisplayName(parsed.preferredCodec || this.preferredCodec)}）` },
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
  private sectionHeader(title: string) {
    Text(title)
      .fontSize(13)
      .fontWeight(FontWeight.Medium)
      .fontColor($r('app.color.dm_ink'))
      .width('100%')
      .margin({ top: 4, bottom: 2 })
  }

  @Builder
  private primaryButton(label: string, onTap: () => void, fullWidth: boolean) {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 8 }) {
        Text(label)
          .fontSize(13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_accent_fg'))
        Text('→')
          .fontSize(13.5)
          .fontColor($r('app.color.dm_accent_fg'))
      }
      .width(fullWidth ? '100%' : 'auto')
      .justifyContent(FlexAlign.Center)
      .padding({
        left: fullWidth ? 18 : 22,
        right: fullWidth ? 18 : 22,
        top: fullWidth ? 12 : 10,
        bottom: fullWidth ? 12 : 10
      })
    }
    .width(fullWidth ? '100%' : 'auto')
    .backgroundColor($r('app.color.dm_accent'))
    .borderRadius(999)
    .onClick(onTap)
  }

  @Builder
  private stepRow(num: string, text: string) {
    Row({ space: 12 }) {
      Text(num)
        .fontSize(12)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_accent'))
        .width(18)
      Text(text)
        .fontSize(13)
        .fontColor($r('app.color.dm_ink_secondary'))
        .layoutWeight(1)
    }
    .width('100%')
    .padding({ top: 10, bottom: 10, left: 14, right: 14 })
  }

  @Builder
  private headerTab(target: Page, label: string) {
    Button({ type: ButtonType.Normal }) {
      Text(label)
        .fontSize(12)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.page === target ? $r('app.color.dm_ink') : $r('app.color.dm_ink_secondary'))
        .padding({ left: 14, right: 14, top: 6, bottom: 6 })
    }
    .backgroundColor(this.page === target ? $r('app.color.dm_surface') : Color.Transparent)
    .borderRadius(999)
    .onClick(() => this.navigate(target))
  }

  @Builder
  private bottomTab(target: Page, label: string) {
    Button({ type: ButtonType.Normal }) {
      Text(label)
        .fontSize(12)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.page === target ? $r('app.color.dm_accent') : $r('app.color.dm_ink_secondary'))
        .width('100%')
        .textAlign(TextAlign.Center)
        .padding({ top: 8, bottom: 8 })
    }
    .layoutWeight(1)
    .backgroundColor(this.page === target ? $r('app.color.dm_accent_soft') : Color.Transparent)
    .borderRadius(999)
    .onClick(() => this.navigate(target))
  }

  @Builder
  private connectionGuideCard() {
    Column() {
      this.stepRow('1', '确保电脑端的 DeskMate 已启动运行')
      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)
      this.stepRow('2', `使用高速 USB-C 数据线连接电脑与${this.deviceLabel()}`)
      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)
      this.stepRow('3', '系统弹出访问确认时点击允许 USB 配件连接')
    }
    .width('100%')
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(16)
    .clip(true)
  }

  @Builder
  private liveSpecCard() {
    Column({ space: 0 }) {
      Row({ space: 12 }) {
        Text('显示规格')
          .fontSize(12)
          .fontColor($r('app.color.dm_ink_muted'))
          .width(68)
        Text(`${this.activeCodec || this.codecDisplayName(this.preferredCodec)} · ${this.activeResolution || '协商中'}`)
          .fontSize(13)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink'))
          .layoutWeight(1)
      }
      .width('100%')
      .padding({ left: 14, right: 14, top: 11, bottom: 11 })

      if (this.frameReady) {
        Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)
        Row({ space: 12 }) {
          Text('实时性能')
            .fontSize(12)
            .fontColor($r('app.color.dm_accent'))
            .width(68)
          Text(`${this.fps} FPS · ${this.bitrateMbps.toFixed(1)} Mbps · 触控就绪`)
            .fontSize(13)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
            .layoutWeight(1)
        }
        .width('100%')
        .padding({ left: 14, right: 14, top: 11, bottom: 11 })
      }
    }
    .width('100%')
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(16)
    .clip(true)
  }

  @Builder
  private homeContent() {
    if (this.isCompactLayout()) {
      Column({ space: 14 }) {
        WiredLinkSchematic({
          linked: this.link.state === 'connected' || this.link.state === 'disconnected',
          streaming: this.frameReady,
          disconnected: this.isDisconnected(),
          peerDisconnected: this.isPeerDisconnected(),
          fps: this.fps,
          codecText: this.activeCodec,
          resolutionText: this.activeResolution,
          compact: true,
          isPhone: this.isPhone
        })

        Column({ space: 6 }) {
          Text(this.statusTitle())
            .fontSize(20)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))

          Text(this.statusDetail())
            .fontSize(13)
            .lineHeight(19.5)
            .fontColor($r('app.color.dm_ink_secondary'))
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)

        if (this.link.state === 'error') {
          this.primaryButton('重试 USB 连接', () => this.accessoryLink.retry(), true)
        } else if (this.isDisconnected()) {
          this.primaryButton('重新连接', () => this.triggerReconnect(false), true)
        } else if (this.frameReady) {
          this.primaryButton(this.isPhone ? '进入横屏扩展桌面' : '进入扩展桌面', () => this.navigate('display'), true)
        }

        if (this.link.state === 'searching' || this.link.state === 'authorizing') {
          this.connectionGuideCard()
        } else if (this.link.state === 'connected' && !this.isDisconnected()) {
          this.liveSpecCard()
        }
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 20 })
      .alignItems(HorizontalAlign.Start)
    } else {
      Row({ space: 24 }) {
        Column({ space: 12 }) {
          WiredLinkSchematic({
            linked: this.link.state === 'connected' || this.link.state === 'disconnected',
            streaming: this.frameReady,
            disconnected: this.isDisconnected(),
            peerDisconnected: this.isPeerDisconnected(),
            fps: this.fps,
            codecText: this.activeCodec,
            resolutionText: this.activeResolution,
            compact: false,
            isPhone: this.isPhone
          })
        }
        .width('44%')
        .alignItems(HorizontalAlign.Start)

        Column({ space: 14 }) {
          Text(this.statusTitle())
            .fontSize(24)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))

          Text(this.statusDetail())
            .fontSize(13.5)
            .lineHeight(20)
            .fontColor($r('app.color.dm_ink_secondary'))

          if (this.link.state === 'searching' || this.link.state === 'authorizing') {
            this.connectionGuideCard()
          } else if (this.link.state === 'connected' && !this.isDisconnected()) {
            this.liveSpecCard()
          }

          if (this.link.state === 'error') {
            Row() {
              this.primaryButton('重试 USB 连接', () => this.accessoryLink.retry(), false)
            }.margin({ top: 2 })
          } else if (this.isDisconnected()) {
            Row() {
              this.primaryButton('重新连接', () => this.triggerReconnect(false), false)
            }.margin({ top: 2 })
          } else if (this.frameReady) {
            Row() {
              this.primaryButton('进入扩展桌面', () => this.navigate('display'), false)
            }.margin({ top: 2 })
          }

          Row({ space: 10 }) {
            Button('编码与浮窗设置', { type: ButtonType.Normal })
              .height(36)
              .padding({ left: 14, right: 14 })
              .fontSize(12.5)
              .fontColor($r('app.color.dm_ink'))
              .backgroundColor($r('app.color.dm_surface'))
              .border({ width: 0.8, color: $r('app.color.dm_hairline') })
              .borderRadius(11)
              .onClick(() => this.navigate('settings'))

            Button('查看连接诊断', { type: ButtonType.Normal })
              .height(36)
              .padding({ left: 14, right: 14 })
              .fontSize(12.5)
              .fontColor($r('app.color.dm_accent'))
              .backgroundColor($r('app.color.dm_accent_soft'))
              .border({ width: 0.8, color: $r('app.color.dm_accent_border') })
              .borderRadius(11)
              .onClick(() => this.navigate('diagnostics'))
          }.margin({ top: 2 })
        }
        .width('56%')
        .alignItems(HorizontalAlign.Start)
      }
      .width('100%')
      .constraintSize({ maxWidth: 1000 })
      .padding({ left: 28, right: 28, top: 20, bottom: 20 })
      .alignItems(VerticalAlign.Center)
    }
  }

  @Builder
  private settingsFields(compact: boolean) {
    Column({ space: 14 }) {
      Text('系统设置')
        .fontSize(compact ? 19 : 20)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_ink'))
        .width('100%')

      if (compact) {
        Row({ space: 10 }) {
          Text('当前编码与规格')
            .fontSize(12)
            .fontColor($r('app.color.dm_ink_muted'))
          Blank()
          Text(this.activeCodec.length > 0
            ? `${this.activeCodec}${this.activeResolution.length > 0 ? ' · ' + this.activeResolution : ''}`
            : this.codecDisplayName(this.preferredCodec))
            .fontSize(12.5)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
        }
        .width('100%')
        .padding({ left: 14, right: 14, top: 12, bottom: 12 })
        .backgroundColor($r('app.color.dm_surface'))
        .border({ width: 0.8, color: $r('app.color.dm_hairline') })
        .borderRadius(16)
      }

      this.sectionHeader('画面与性能浮窗')

      Row({ space: 12 }) {
        Column({ space: 3 }) {
          Text('性能参数浮窗')
            .fontSize(14)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
          Text('全屏投屏时在右上角显示帧率、码率、编码格式与丢帧统计')
            .fontSize(12)
            .fontColor($r('app.color.dm_ink_secondary'))
        }.alignItems(HorizontalAlign.Start).layoutWeight(1)

        Toggle({ type: ToggleType.Switch, isOn: this.showFps })
          .selectedColor($r('app.color.dm_accent'))
          .accessibilityText('性能参数浮窗')
          .onChange((enabled: boolean) => {
            this.showFps = enabled;
          })
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 12, bottom: 12 })
      .backgroundColor($r('app.color.dm_surface'))
      .border({ width: 0.8, color: $r('app.color.dm_hairline') })
      .borderRadius(16)

      if (this.isPhone) {
        Column({ space: 3 }) {
          Text('横竖屏自动切换')
            .fontSize(14)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
          Text('连接前保持竖屏便于配置，进入扩展画面后自动切换横屏并支持左右翻转')
            .fontSize(12)
            .lineHeight(18)
            .fontColor($r('app.color.dm_ink_secondary'))
        }
        .width('100%')
        .padding({ left: 16, right: 16, top: 12, bottom: 12 })
        .backgroundColor($r('app.color.dm_surface'))
        .border({ width: 0.8, color: $r('app.color.dm_hairline') })
        .borderRadius(16)
        .alignItems(HorizontalAlign.Start)
      }

      this.sectionHeader('画面安全区')

      Text('避让屏幕四角大 R 角与前置摄像头挖孔；切换模式后重连 USB 可同步调整扩展屏比例')
        .fontSize(12)
        .lineHeight(18)
        .fontColor($r('app.color.dm_ink_secondary'))
        .width('100%')

      Row({ space: compact ? 8 : 10 }) {
        ForEach(SAFE_AREA_OPTIONS, (option: CodecOption) => {
          Button({ type: ButtonType.Normal }) {
            Column({ space: 4 }) {
              Text(option.title)
                .fontSize(compact ? 12.5 : 13.5)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.safeAreaMode === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink'))
              Text(option.subtitle)
                .fontSize(compact ? 10 : 11)
                .fontColor(this.safeAreaMode === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink_muted'))
            }
            .width('100%')
            .padding({ top: 11, bottom: 11, left: compact ? 4 : 8, right: compact ? 4 : 8 })
            .backgroundColor(this.safeAreaMode === option.value ? $r('app.color.dm_accent_soft') : $r('app.color.dm_surface'))
            .border({
              width: 0.8,
              color: this.safeAreaMode === option.value ? $r('app.color.dm_accent_border') : $r('app.color.dm_hairline')
            })
            .borderRadius(11)
          }
          .layoutWeight(1)
          .backgroundColor(Color.Transparent)
          .onClick(() => this.selectSafeAreaMode(option.value))
        }, (option: CodecOption) => `safe:${option.value}:${this.safeAreaMode === option.value}`)
      }.width('100%')

      if (this.safeAreaChangedWhileConnected && this.link.state === 'connected') {
        Row({ space: 12 }) {
          Text('安全区显示已生效；重连 USB 会话可同步调整扩展屏分辨率')
            .fontSize(12)
            .fontColor($r('app.color.dm_accent'))
            .layoutWeight(1)
          Button('立即重连', { type: ButtonType.Normal })
            .height(32)
            .padding({ left: 14, right: 14 })
            .fontSize(12)
            .fontColor($r('app.color.dm_accent_fg'))
            .backgroundColor($r('app.color.dm_accent'))
            .borderRadius(999)
            .onClick(() => {
              this.triggerReconnect(false);
            })
        }
        .width('100%')
        .padding({ left: 14, right: 14, top: 10, bottom: 10 })
        .backgroundColor($r('app.color.dm_accent_soft'))
        .border({ width: 0.8, color: $r('app.color.dm_accent_border') })
        .borderRadius(14)
      }

      this.sectionHeader('视频编码格式')

      Text(this.activeCodec.length > 0
        ? `当前协商：${this.activeCodec}${this.activeResolution.length > 0 ? ' · ' + this.activeResolution : ''}`
        : '选择传输编码偏好，默认自动优先使用 HEVC 硬件解码')
        .fontSize(12)
        .fontColor($r('app.color.dm_ink_secondary'))
        .width('100%')

      Row({ space: compact ? 8 : 10 }) {
        ForEach(CODEC_OPTIONS, (option: CodecOption) => {
          Button({ type: ButtonType.Normal }) {
            Column({ space: 4 }) {
              Text(option.title)
                .fontSize(compact ? 13 : 14)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.preferredCodec === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink'))
              Text(option.subtitle)
                .fontSize(compact ? 10.5 : 11)
                .fontColor(this.preferredCodec === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink_muted'))
            }
            .width('100%')
            .padding({ top: 11, bottom: 11, left: compact ? 6 : 10, right: compact ? 6 : 10 })
            .backgroundColor(this.preferredCodec === option.value ? $r('app.color.dm_accent_soft') : $r('app.color.dm_surface'))
            .border({
              width: 0.8,
              color: this.preferredCodec === option.value ? $r('app.color.dm_accent_border') : $r('app.color.dm_hairline')
            })
            .borderRadius(11)
          }
          .layoutWeight(1)
          .backgroundColor(Color.Transparent)
          .onClick(() => this.selectCodec(option.value))
        }, (option: CodecOption) => `${option.value}:${this.preferredCodec === option.value}`)
      }.width('100%')

      if (this.codecChangedWhileConnected && this.link.state === 'connected') {
        Row({ space: 12 }) {
          Text('编码偏好已更新，重新连接 USB 会话后生效')
            .fontSize(12)
            .fontColor($r('app.color.dm_accent'))
            .layoutWeight(1)
          Button('立即重连', { type: ButtonType.Normal })
            .height(32)
            .padding({ left: 14, right: 14 })
            .fontSize(12)
            .fontColor($r('app.color.dm_accent_fg'))
            .backgroundColor($r('app.color.dm_accent'))
            .borderRadius(999)
            .onClick(() => {
              this.triggerReconnect(false);
            })
        }
      }

      this.sectionHeader('输出分辨率')

      Text(`当前目标：${this.resolutionDisplayName()}（默认自适应屏幕，支持常用比例与自定义尺寸）`)
        .fontSize(12)
        .fontColor($r('app.color.dm_ink_secondary'))
        .width('100%')

      Flex({ wrap: FlexWrap.Wrap, justifyContent: FlexAlign.Start }) {
        ForEach(RESOLUTION_OPTIONS, (option: ResolutionOption) => {
          Button({ type: ButtonType.Normal }) {
            Column({ space: 2 }) {
              Text(option.title)
                .fontSize(compact ? 12.5 : 13.5)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.preferredResolution === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink'))
              Text(option.value === 'custom' && this.preferredResolution === 'custom'
                ? `${this.customWidth}×${this.customHeight}`
                : option.subtitle)
                .fontSize(compact ? 10 : 10.5)
                .fontColor(this.preferredResolution === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink_muted'))
            }
            .padding({ top: 9, bottom: 9, left: 12, right: 12 })
            .backgroundColor(this.preferredResolution === option.value ? $r('app.color.dm_accent_soft') : $r('app.color.dm_surface'))
            .border({
              width: 0.8,
              color: this.preferredResolution === option.value ? $r('app.color.dm_accent_border') : $r('app.color.dm_hairline')
            })
            .borderRadius(11)
          }
          .backgroundColor(Color.Transparent)
          .margin({ right: 8, bottom: 8 })
          .onClick(() => this.selectResolution(option.value))
        }, (option: ResolutionOption) => `res:${option.value}:${this.preferredResolution === option.value}:${this.customWidth}x${this.customHeight}`)
      }.width('100%')

      if (this.preferredResolution === 'custom') {
        Column({ space: 8 }) {
          Row({ space: 8 }) {
            TextInput({ text: this.customWidthDraft, placeholder: '宽 (640-3840)' })
              .type(InputType.Number)
              .layoutWeight(1)
              .height(38)
              .fontSize(13)
              .fontColor($r('app.color.dm_ink'))
              .backgroundColor($r('app.color.dm_canvas'))
              .border({ width: 0.8, color: $r('app.color.dm_hairline') })
              .borderRadius(10)
              .padding({ left: 10, right: 10 })
              .onChange((val: string) => {
                this.customWidthDraft = val;
                this.customResolutionError = '';
              })

            Text('×')
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink_muted'))

            TextInput({ text: this.customHeightDraft, placeholder: '高 (480-2160)' })
              .type(InputType.Number)
              .layoutWeight(1)
              .height(38)
              .fontSize(13)
              .fontColor($r('app.color.dm_ink'))
              .backgroundColor($r('app.color.dm_canvas'))
              .border({ width: 0.8, color: $r('app.color.dm_hairline') })
              .borderRadius(10)
              .padding({ left: 10, right: 10 })
              .onChange((val: string) => {
                this.customHeightDraft = val;
                this.customResolutionError = '';
              })

            Button('应用', { type: ButtonType.Normal })
              .height(38)
              .padding({ left: 16, right: 16 })
              .fontSize(12.5)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_accent_fg'))
              .backgroundColor($r('app.color.dm_accent'))
              .borderRadius(10)
              .onClick(() => this.applyCustomResolution())
          }
          .width('100%')

          Text(this.customResolutionError.length > 0
            ? this.customResolutionError
            : '范围 640–3840 × 480–2160，长宽比 ≤ 3.5:1，自动按横屏偶数对齐')
            .fontSize(11)
            .fontColor(this.customResolutionError.length > 0
              ? $r('app.color.dm_danger')
              : $r('app.color.dm_ink_muted'))
        }
        .width('100%')
        .padding({ left: 12, right: 12, top: 10, bottom: 10 })
        .backgroundColor($r('app.color.dm_surface'))
        .border({ width: 0.8, color: $r('app.color.dm_hairline') })
        .borderRadius(14)
        .alignItems(HorizontalAlign.Start)
      }

      if (this.resolutionChangedWhileConnected && this.link.state === 'connected') {
        Row({ space: 12 }) {
          Text('分辨率设置已更新，重新连接 USB 会话后生效')
            .fontSize(12)
            .fontColor($r('app.color.dm_accent'))
            .layoutWeight(1)
          Button('立即重连', { type: ButtonType.Normal })
            .height(32)
            .padding({ left: 14, right: 14 })
            .fontSize(12)
            .fontColor($r('app.color.dm_accent_fg'))
            .backgroundColor($r('app.color.dm_accent'))
            .borderRadius(999)
            .onClick(() => {
              this.triggerReconnect(false);
            })
        }
        .width('100%')
        .padding({ left: 14, right: 14, top: 10, bottom: 10 })
        .backgroundColor($r('app.color.dm_accent_soft'))
        .border({ width: 0.8, color: $r('app.color.dm_accent_border') })
        .borderRadius(14)
      }

      this.sectionHeader('输出帧率')

      Text(`当前目标：${this.refreshDisplayName(this.preferredRefreshHz)}（支持 59.94 / 119.88 / 144 Hz，由设备端主导协商）`)
        .fontSize(12)
        .fontColor($r('app.color.dm_ink_secondary'))
        .width('100%')

      Flex({ wrap: FlexWrap.Wrap, justifyContent: FlexAlign.Start }) {
        ForEach(REFRESH_OPTIONS, (option: RefreshOption) => {
          Button({ type: ButtonType.Normal }) {
            Column({ space: 2 }) {
              Text(option.title)
                .fontSize(compact ? 12.5 : 13.5)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.preferredRefreshHz === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink'))
              Text(option.subtitle)
                .fontSize(compact ? 10 : 10.5)
                .fontColor(this.preferredRefreshHz === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink_muted'))
            }
            .padding({ top: 9, bottom: 9, left: 12, right: 12 })
            .backgroundColor(this.preferredRefreshHz === option.value ? $r('app.color.dm_accent_soft') : $r('app.color.dm_surface'))
            .border({
              width: 0.8,
              color: this.preferredRefreshHz === option.value ? $r('app.color.dm_accent_border') : $r('app.color.dm_hairline')
            })
            .borderRadius(11)
          }
          .backgroundColor(Color.Transparent)
          .margin({ right: 8, bottom: 8 })
          .onClick(() => this.selectRefreshHz(option.value))
        }, (option: RefreshOption) => `${option.value}:${this.preferredRefreshHz === option.value}`)
      }.width('100%')

      if (this.refreshChangedWhileConnected && this.link.state === 'connected') {
        Row({ space: 12 }) {
          Text('帧率设置已更新，重新连接 USB 会话后生效')
            .fontSize(12)
            .fontColor($r('app.color.dm_accent'))
            .layoutWeight(1)
          Button('立即重连', { type: ButtonType.Normal })
            .height(32)
            .padding({ left: 14, right: 14 })
            .fontSize(12)
            .fontColor($r('app.color.dm_accent_fg'))
            .backgroundColor($r('app.color.dm_accent'))
            .borderRadius(999)
            .onClick(() => {
              this.triggerReconnect(false);
            })
        }
        .width('100%')
        .padding({ left: 14, right: 14, top: 10, bottom: 10 })
        .backgroundColor($r('app.color.dm_accent_soft'))
        .border({ width: 0.8, color: $r('app.color.dm_accent_border') })
        .borderRadius(14)
      }

      this.sectionHeader('连接诊断')

      Button({ type: ButtonType.Normal }) {
        Row({ space: 12 }) {
          Column({ space: 2 }) {
            Text('查看连接与解码统计')
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
            Text('检视 USB 状态、协商参数、码率与帧率统计')
              .fontSize(12)
              .fontColor($r('app.color.dm_ink_secondary'))
          }.alignItems(HorizontalAlign.Start).layoutWeight(1)

          Text('查看 →')
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_accent'))
        }
        .width('100%')
        .padding({ top: 12, bottom: 12, left: 16, right: 16 })
        .backgroundColor($r('app.color.dm_surface'))
        .border({ width: 0.8, color: $r('app.color.dm_hairline') })
        .borderRadius(16)
      }
      .width('100%')
      .backgroundColor(Color.Transparent)
      .onClick(() => this.navigate('diagnostics'))

      this.sectionHeader('关于与隐私')

      Button({ type: ButtonType.Normal }) {
        Row({ space: 12 }) {
          Column({ space: 2 }) {
            Text('关于 DeskMate 与隐私说明')
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
            Text(`版本 v${this.appVersionName} · 本地 USB 传输，不联网、不收集个人信息`)
              .fontSize(12)
              .fontColor($r('app.color.dm_ink_secondary'))
          }.alignItems(HorizontalAlign.Start).layoutWeight(1)

          Text('查看 →')
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_accent'))
        }
        .width('100%')
        .padding({ top: 12, bottom: 12, left: 16, right: 16 })
        .backgroundColor($r('app.color.dm_surface'))
        .border({ width: 0.8, color: $r('app.color.dm_hairline') })
        .borderRadius(16)
      }
      .width('100%')
      .backgroundColor(Color.Transparent)
      .onClick(() => this.navigate('about'))
    }
    .width('100%')
    .alignItems(HorizontalAlign.Start)
  }

  @Builder
  private settingsContent() {
    if (this.isCompactLayout()) {
      Column() {
        this.settingsFields(true)
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 20 })
      .alignItems(HorizontalAlign.Start)
    } else {
      Row({ space: 24 }) {
        Column({ space: 10 }) {
          WiredLinkSchematic({
            linked: this.link.state === 'connected' || this.link.state === 'disconnected',
            streaming: this.frameReady,
            disconnected: this.isDisconnected(),
            peerDisconnected: this.isPeerDisconnected(),
            fps: this.fps,
            codecText: this.activeCodec,
            resolutionText: this.activeResolution,
            compact: true,
            isPhone: this.isPhone
          })

          Column({ space: 4 }) {
            Text('当前编码偏好')
              .fontSize(11)
              .fontColor($r('app.color.dm_ink_muted'))
            Text(this.activeCodec.length > 0
              ? `${this.activeCodec}${this.activeResolution.length > 0 ? ' · ' + this.activeResolution : ''}`
              : this.codecDisplayName(this.preferredCodec))
              .fontSize(13)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
          }
          .width('100%')
          .padding(14)
          .backgroundColor($r('app.color.dm_surface'))
          .border({ width: 0.8, color: $r('app.color.dm_hairline') })
          .borderRadius(16)
          .alignItems(HorizontalAlign.Start)
        }
        .width('35%')
        .alignItems(HorizontalAlign.Start)

        Column() {
          this.settingsFields(false)
        }
        .width('65%')
        .alignItems(HorizontalAlign.Start)
      }
      .width('100%')
      .constraintSize({ maxWidth: 1000 })
      .padding({ left: 28, right: 28, top: 18, bottom: 24 })
      .alignItems(VerticalAlign.Top)
    }
  }

  @Builder
  private diagnosticsRowsCard(compact: boolean) {
    Column() {
      ForEach(this.diagnosticRows(), (row: DiagnosticRow, index: number) => {
        Column() {
          if (index > 0) {
            Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)
          }
          Row({ space: 12 }) {
            Text(row.label)
              .fontSize(compact ? 12 : 12.5)
              .fontColor($r('app.color.dm_ink_muted'))
              .width(compact ? 76 : 96)
            Text(row.value)
              .fontSize(compact ? 12 : 12.5)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
              .layoutWeight(1)
          }.width('100%').padding({ top: 10, bottom: 10, left: 14, right: 14 })
        }.width('100%')
      }, (row: DiagnosticRow) => `${row.label}:${row.value}`)
    }
    .width('100%')
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(16)
    .clip(true)
  }

  @Builder
  private reconnectUsbButton(height: number) {
    Button('重新握手 USB 连接', { type: ButtonType.Normal })
      .width('100%')
      .height(height)
      .fontSize(12.5)
      .fontWeight(FontWeight.Medium)
      .fontColor($r('app.color.dm_accent'))
      .backgroundColor($r('app.color.dm_accent_soft'))
      .border({ width: 0.8, color: $r('app.color.dm_accent_border') })
      .borderRadius(11)
      .onClick(() => {
        if (this.link.state === 'connected') {
          this.triggerReconnect(false);
        } else {
          this.accessoryLink.retry();
        }
      })
  }

  @Builder
  private diagnosticsContent() {
    if (this.isCompactLayout()) {
      Column({ space: 12 }) {
        Text('连接与解码诊断')
          .fontSize(19)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink'))
          .width('100%')

        this.diagnosticsRowsCard(true)

        this.reconnectUsbButton(42)
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 20 })
      .alignItems(HorizontalAlign.Start)
    } else {
      Row({ space: 24 }) {
        Column({ space: 10 }) {
          WiredLinkSchematic({
            linked: this.link.state === 'connected' || this.link.state === 'disconnected',
            streaming: this.frameReady,
            disconnected: this.isDisconnected(),
            peerDisconnected: this.isPeerDisconnected(),
            fps: this.fps,
            codecText: this.activeCodec,
            resolutionText: this.activeResolution,
            compact: true,
            isPhone: this.isPhone
          })

          this.reconnectUsbButton(38)
        }
        .width('35%')
        .alignItems(HorizontalAlign.Start)

        Column({ space: 12 }) {
          Text('连接与解码诊断')
            .fontSize(20)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
            .width('100%')

          this.diagnosticsRowsCard(false)

          Row({ space: 10 }) {
            Button('← 返回系统设置', { type: ButtonType.Normal })
              .height(36)
              .padding({ left: 14, right: 14 })
              .fontSize(12)
              .fontColor($r('app.color.dm_ink_secondary'))
              .backgroundColor($r('app.color.dm_surface'))
              .border({ width: 0.8, color: $r('app.color.dm_hairline') })
              .borderRadius(11)
              .onClick(() => this.navigate('settings'))

            Button('返回主页', { type: ButtonType.Normal })
              .height(36)
              .padding({ left: 14, right: 14 })
              .fontSize(12)
              .fontColor($r('app.color.dm_accent'))
              .backgroundColor($r('app.color.dm_accent_soft'))
              .border({ width: 0.8, color: $r('app.color.dm_accent_border') })
              .borderRadius(11)
              .onClick(() => this.navigate('home'))
          }
        }
        .width('65%')
        .alignItems(HorizontalAlign.Start)
      }
      .width('100%')
      .constraintSize({ maxWidth: 1000 })
      .padding({ left: 28, right: 28, top: 18, bottom: 24 })
      .alignItems(VerticalAlign.Top)
    }
  }

  private aboutInfoRows(): Array<DiagnosticRow> {
    return [
      { label: '应用名称', value: APP_DISPLAY_NAME },
      { label: '当前版本', value: `v${this.appVersionName} (${this.appVersionCode})` },
      { label: '应用包名', value: this.appBundleName },
      { label: '支持设备', value: 'HarmonyOS 手机 / 平板' },
      { label: '开发者', value: DEVELOPER_NAME },
      { label: '联系邮箱', value: CONTACT_EMAIL },
      { label: '联网与权限', value: '无网络权限 · 仅使用本地 USB 配件接口' }
    ];
  }

  @Builder
  private aboutIdentityCard() {
    Row({ space: 14 }) {
      Image($r('app.media.app_icon'))
        .width(48)
        .height(48)
        .borderRadius(12)
        .objectFit(ImageFit.Cover)

      Column({ space: 3 }) {
        Text(APP_DISPLAY_NAME)
          .fontSize(16)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink'))
        Text(`版本 v${this.appVersionName} (${this.appVersionCode})`)
          .fontSize(12)
          .fontColor($r('app.color.dm_ink_secondary'))
        Text(this.appBundleName)
          .fontSize(11)
          .fontColor($r('app.color.dm_ink_muted'))
      }
      .alignItems(HorizontalAlign.Start)
      .layoutWeight(1)
    }
    .width('100%')
    .padding(14)
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(16)
  }

  @Builder
  private aboutMetadataCard(compact: boolean) {
    Column() {
      ForEach(this.aboutInfoRows(), (row: DiagnosticRow, index: number) => {
        Column() {
          if (index > 0) {
            Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)
          }
          Row({ space: 12 }) {
            Text(row.label)
              .fontSize(compact ? 12 : 12.5)
              .fontColor($r('app.color.dm_ink_muted'))
              .width(compact ? 74 : 84)
            Text(row.value)
              .fontSize(compact ? 12 : 12.5)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
              .layoutWeight(1)
          }
          .width('100%')
          .padding({ top: 10, bottom: 10, left: 14, right: 14 })
        }.width('100%')
      }, (row: DiagnosticRow) => `${row.label}:${row.value}`)
    }
    .width('100%')
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(16)
    .clip(true)
  }

  @Builder
  private aboutCommitmentCard() {
    Column({ space: 6 }) {
      Text('本地隐私承诺')
        .fontSize(12.5)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_positive'))
      Text(PRIVACY_ONE_LINE_COMMITMENT)
        .fontSize(13)
        .lineHeight(19.5)
        .fontColor($r('app.color.dm_ink'))
    }
    .width('100%')
    .padding(14)
    .backgroundColor($r('app.color.dm_positive_soft'))
    .border({ width: 0.8, color: $r('app.color.dm_positive_border') })
    .borderRadius(16)
    .alignItems(HorizontalAlign.Start)
  }

  @Builder
  private aboutPrivacyPolicyCard() {
    Column({ space: 10 }) {
      Row({ space: 8 }) {
        Text('隐私政策全文')
          .fontSize(14)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink'))
          .layoutWeight(1)
        Text(`更新：${PRIVACY_UPDATED_DATE}`)
          .fontSize(11)
          .fontColor($r('app.color.dm_ink_muted'))
      }
      .width('100%')

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)

      ForEach(PRIVACY_POLICY_SECTIONS, (section: PrivacySection, index: number) => {
        Column({ space: 4 }) {
          if (index > 0) {
            Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ bottom: 6 })
          }
          Text(section.title)
            .fontSize(12.5)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
          Text(section.body)
            .fontSize(12)
            .lineHeight(18)
            .fontColor($r('app.color.dm_ink_secondary'))
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)
      }, (section: PrivacySection, index: number) => `${index}:${section.title}`)
    }
    .width('100%')
    .padding(16)
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(16)
    .alignItems(HorizontalAlign.Start)
  }

  @Builder
  private aboutContent() {
    if (this.isCompactLayout()) {
      Column({ space: 12 }) {
        Text('关于与隐私')
          .fontSize(19)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink'))
          .width('100%')

        this.aboutIdentityCard()
        this.aboutCommitmentCard()
        this.aboutMetadataCard(true)
        this.aboutPrivacyPolicyCard()
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 20 })
      .alignItems(HorizontalAlign.Start)
    } else {
      Row({ space: 24 }) {
        Column({ space: 12 }) {
          this.aboutIdentityCard()
          this.aboutMetadataCard(false)

          Row({ space: 10 }) {
            Button('← 返回系统设置', { type: ButtonType.Normal })
              .height(36)
              .padding({ left: 14, right: 14 })
              .fontSize(12)
              .fontColor($r('app.color.dm_ink_secondary'))
              .backgroundColor($r('app.color.dm_surface'))
              .border({ width: 0.8, color: $r('app.color.dm_hairline') })
              .borderRadius(11)
              .onClick(() => this.navigate('settings'))

            Button('返回主页', { type: ButtonType.Normal })
              .height(36)
              .padding({ left: 14, right: 14 })
              .fontSize(12)
              .fontColor($r('app.color.dm_accent'))
              .backgroundColor($r('app.color.dm_accent_soft'))
              .border({ width: 0.8, color: $r('app.color.dm_accent_border') })
              .borderRadius(11)
              .onClick(() => this.navigate('home'))
          }
        }
        .width('36%')
        .alignItems(HorizontalAlign.Start)

        Column({ space: 12 }) {
          Text('关于与隐私')
            .fontSize(20)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
            .width('100%')

          this.aboutCommitmentCard()
          this.aboutPrivacyPolicyCard()
        }
        .width('64%')
        .alignItems(HorizontalAlign.Start)
      }
      .width('100%')
      .constraintSize({ maxWidth: 1000 })
      .padding({ left: 28, right: 28, top: 18, bottom: 24 })
      .alignItems(VerticalAlign.Top)
    }
  }

  @Builder
  private privacyConsentGate() {
    Column() {
      Column({ space: 0 }) {
        Row({ space: 12 }) {
          Image($r('app.media.app_icon'))
            .width(44)
            .height(44)
            .borderRadius(10)
            .objectFit(ImageFit.Cover)

          Column({ space: 2 }) {
            Text('欢迎使用 DeskMate')
              .fontSize(17)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
            Text('隐私保护提示')
              .fontSize(12)
              .fontColor($r('app.color.dm_ink_secondary'))
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)
        }
        .width('100%')
        .padding({ left: 20, right: 20, top: 18, bottom: 14 })

        Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)

        Scroll() {
          Column({ space: 12 }) {
            Row({ space: 6 }) {
              Row()
                .width(6)
                .height(6)
                .borderRadius(3)
                .backgroundColor($r('app.color.dm_positive'))
              Text('不联网 · 不收集个人信息 · 本地 USB 直连')
                .fontSize(11.5)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('app.color.dm_positive'))
            }
            .padding({ left: 10, right: 10, top: 5, bottom: 5 })
            .backgroundColor($r('app.color.dm_positive_soft'))
            .border({ width: 0.8, color: $r('app.color.dm_positive_border') })
            .borderRadius(999)

            Text('DeskMate 需配合电脑端主机通过 USB-C 数据线建立本地扩展屏会话。在您点击“同意并继续”之前，应用不会枚举 USB 配件或请求 USB 配件授权。')
              .fontSize(13)
              .lineHeight(19.5)
              .fontColor($r('app.color.dm_ink_secondary'))

            Column({ space: 8 }) {
              ForEach(PRIVACY_CONSENT_HIGHLIGHTS, (item: PrivacySection, index: number) => {
                Column({ space: 3 }) {
                  Text(item.title)
                    .fontSize(12.5)
                    .fontWeight(FontWeight.Medium)
                    .fontColor($r('app.color.dm_ink'))
                  Text(item.body)
                    .fontSize(12)
                    .lineHeight(17.5)
                    .fontColor($r('app.color.dm_ink_secondary'))
                }
                .width('100%')
                .padding(11)
                .backgroundColor($r('app.color.dm_canvas'))
                .border({ width: 0.8, color: $r('app.color.dm_soft_hairline') })
                .borderRadius(12)
                .alignItems(HorizontalAlign.Start)
              }, (item: PrivacySection, index: number) => `${index}:${item.title}`)
            }
            .width('100%')

            Button(this.showConsentFullPolicy ? '收起完整隐私政策' : '查看完整隐私政策', { type: ButtonType.Normal })
              .height(34)
              .padding({ left: 12, right: 12 })
              .fontSize(12)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_accent'))
              .backgroundColor($r('app.color.dm_accent_soft'))
              .border({ width: 0.8, color: $r('app.color.dm_accent_border') })
              .borderRadius(999)
              .onClick(() => {
                this.showConsentFullPolicy = !this.showConsentFullPolicy;
              })

            if (this.showConsentFullPolicy) {
              this.aboutPrivacyPolicyCard()
            }

            if (this.privacyDeclined) {
              Column({ space: 4 }) {
                Text('未同意隐私保护提示')
                  .fontSize(12.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor($r('app.color.dm_warning'))
                Text('当前不会枚举 USB 配件，也无法建立有线扩展屏连接。您可以随时点击下方“同意并继续”启用，或退出本应用。')
                  .fontSize(12)
                  .lineHeight(17.5)
                  .fontColor($r('app.color.dm_ink_secondary'))
              }
              .width('100%')
              .padding(12)
              .backgroundColor($r('app.color.dm_warning_soft'))
              .border({ width: 0.8, color: $r('app.color.dm_warning_border') })
              .borderRadius(12)
              .alignItems(HorizontalAlign.Start)
            }
          }
          .width('100%')
          .padding({ left: 20, right: 20, top: 14, bottom: 14 })
          .alignItems(HorizontalAlign.Start)
        }
        .width('100%')
        .constraintSize({ maxHeight: Math.max(220, this.windowHeightVp - this.safeTopVp - this.safeBottomVp - 240) })

        Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)

        Row({ space: 10 }) {
          Button('不同意', { type: ButtonType.Normal })
            .layoutWeight(1)
            .height(42)
            .fontSize(13.5)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink_secondary'))
            .backgroundColor($r('app.color.dm_subtle'))
            .border({ width: 0.8, color: $r('app.color.dm_hairline') })
            .borderRadius(999)
            .onClick(() => this.declinePrivacyPolicy())

          Button('同意并继续', { type: ButtonType.Normal })
            .layoutWeight(1.4)
            .height(42)
            .fontSize(13.5)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_accent_fg'))
            .backgroundColor($r('app.color.dm_accent'))
            .borderRadius(999)
            .onClick(() => this.acceptPrivacyPolicy())
        }
        .width('100%')
        .padding({ left: 20, right: 20, top: 14, bottom: 16 })
      }
      .width('100%')
      .constraintSize({ maxWidth: 540 })
      .backgroundColor($r('app.color.dm_surface'))
      .border({ width: 0.8, color: $r('app.color.dm_hairline') })
      .borderRadius(20)
      .clip(true)
    }
    .width('100%')
    .height('100%')
    .justifyContent(FlexAlign.Center)
    .alignItems(HorizontalAlign.Center)
    .padding({
      left: 16,
      right: 16,
      top: Math.max(16, this.safeTopVp + 8),
      bottom: Math.max(16, this.safeBottomVp + 8)
    })
    .backgroundColor($r('app.color.dm_canvas'))
    .zIndex(2)
  }

  @Builder
  private shell() {
    Column() {
      // Top navigation header
      if (this.isCompactLayout()) {
        Row({ space: 12 }) {
          if (this.page !== 'home') {
            Button({ type: ButtonType.Normal }) {
              Row({ space: 5 }) {
                Text('←')
                  .fontSize(13)
                  .fontColor($r('app.color.dm_accent'))
                Text('返回')
                  .fontSize(12.5)
                  .fontColor($r('app.color.dm_ink'))
              }
            }
            .height(32)
            .padding({ left: 12, right: 12 })
            .backgroundColor($r('app.color.dm_subtle'))
            .border({ width: 0.8, color: $r('app.color.dm_hairline') })
            .borderRadius(999)
            .onClick(() => this.onBackPress())
          } else {
            Text('DeskMate')
              .fontSize(15)
              .fontWeight(FontWeight.Medium)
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
          .border({ width: 0.8, color: this.badgeBorderColor() })
          .borderRadius(999)
        }
        .width('100%')
        .padding({ left: 16, right: 16, top: Math.max(this.safeTopVp + 6, 14), bottom: 10 })
        .backgroundColor($r('app.color.dm_surface'))
      } else {
        Row({ space: 16 }) {
          if (this.page !== 'home') {
            Button({ type: ButtonType.Normal }) {
              Row({ space: 5 }) {
                Text('←')
                  .fontSize(13)
                  .fontColor($r('app.color.dm_accent'))
                Text('返回')
                  .fontSize(12.5)
                  .fontColor($r('app.color.dm_ink'))
              }
            }
            .height(34)
            .padding({ left: 13, right: 13 })
            .backgroundColor($r('app.color.dm_subtle'))
            .border({ width: 0.8, color: $r('app.color.dm_hairline') })
            .borderRadius(999)
            .onClick(() => this.onBackPress())
          } else {
            Row({ space: 10 }) {
              Text('DeskMate')
                .fontSize(15)
                .fontWeight(FontWeight.Medium)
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
              .border({ width: 0.8, color: this.badgeBorderColor() })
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
          .border({ width: 0.8, color: $r('app.color.dm_soft_hairline') })
          .borderRadius(999)
        }
        .width('100%')
        .padding({ left: 28, right: 28, top: Math.max(this.safeTopVp + 8, 22), bottom: 10 })
        .backgroundColor($r('app.color.dm_surface'))
      }

      Divider().color($r('app.color.dm_hairline')).strokeWidth(0.8)

      Scroll() {
        Column() {
          if (this.page === 'home') {
            this.homeContent()
          } else if (this.page === 'settings') {
            this.settingsContent()
          } else if (this.page === 'about') {
            this.aboutContent()
          } else {
            this.diagnosticsContent()
          }
        }
        .width('100%')
      }
      .width('100%')
      .layoutWeight(1)
      .align(!this.isCompactLayout() && this.page === 'home' ? Alignment.Center : Alignment.Top)

      Divider().color($r('app.color.dm_hairline')).strokeWidth(0.8)

      if (this.isCompactLayout()) {
        Row({ space: 6 }) {
          this.bottomTab('home', '连接')
          this.bottomTab('settings', '设置')
          this.bottomTab('diagnostics', '诊断')
        }
        .width('100%')
        .padding({ left: 12, right: 12, top: 6, bottom: Math.max(8, this.safeBottomVp) })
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

  private displayHudPadding(): Padding {
    const viewport: DisplayViewport = this.currentDisplayViewport();
    return {
      left: Math.max(14, viewport.safeLeftVp + 6),
      right: Math.max(14, viewport.safeRightVp + 6),
      top: Math.max(10, viewport.safeTopVp + 8)
    };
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
        this.privacyConsentGate()
      } else if (this.page !== 'display') {
        this.shell()
      } else {
        Row({ space: 8 }) {
          if (this.controlsExpanded) {
            Button('← 返回主页', { type: ButtonType.Normal })
              .height(this.isPhone ? 34 : 38)
              .padding({ left: this.isPhone ? 12 : 14, right: this.isPhone ? 12 : 14 })
              .fontSize(this.isPhone ? 12 : 12.5)
              .fontWeight(FontWeight.Medium)
              .fontColor('#F4F4F5')
              .backgroundColor('#DB181A1E')
              .border({ width: 0.8, color: '#26FFFFFF' })
              .borderRadius(999)
              .onClick(() => this.navigate('home'))
          }
          Button({ type: ButtonType.Normal }) {
            SymbolGlyph(this.controlsExpanded ? $r('sys.symbol.chevron_up') : $r('sys.symbol.chevron_down'))
              .fontSize(this.isPhone ? 16 : 17).fontColor(['#F4F4F5'])
          }
          .width(this.isPhone ? 34 : 38)
          .height(this.isPhone ? 34 : 38)
          .borderRadius(999)
          .backgroundColor('#DB181A1E')
          .border({ width: 0.8, color: '#26FFFFFF' })
          .accessibilityText(this.controlsExpanded ? '收起显示工具栏' : '展开显示工具栏')
          .onClick(() => { this.controlsExpanded = !this.controlsExpanded; })

          Blank()

          if (this.showFps) {
            Column({ space: this.isPhone ? 3 : 4 }) {
              Row({ space: this.isPhone ? 6 : 9 }) {
                Row()
                  .width(6)
                  .height(6)
                  .borderRadius(3)
                  .backgroundColor('#4F8BFF')
                Row({ space: 3 }) {
                  Text(`Rx ${this.rxFps} / Rd ${this.fps}`)
                    .fontSize(this.isPhone ? 11 : 12.5)
                    .fontWeight(FontWeight.Bold)
                    .fontColor('#4F8BFF')
                  Text('FPS')
                    .fontSize(this.isPhone ? 9.5 : 10.5)
                    .fontColor('#A1A1AA')
                }
                Divider().vertical(true).height(11).color('#3F3F46')
                Row({ space: 3 }) {
                  Text(`${this.bitrateMbps.toFixed(1)}`)
                    .fontSize(this.isPhone ? 11 : 12.5)
                    .fontWeight(FontWeight.Bold)
                    .fontColor('#F4F4F5')
                  Text('Mbps')
                    .fontSize(this.isPhone ? 9.5 : 10.5)
                    .fontColor('#A1A1AA')
                }
                Divider().vertical(true).height(11).color('#3F3F46')
                Text(this.activeCodec.length > 0 ? this.activeCodec : '--')
                  .fontSize(this.isPhone ? 10.5 : 11.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor('#F4F4F5')
                if (this.activeResolution.length > 0) {
                  Divider().vertical(true).height(11).color('#3F3F46')
                  Text(this.activeResolution)
                    .fontSize(this.isPhone ? 10.5 : 11.5)
                    .fontColor('#A1A1AA')
                }
              }
              Row({ space: this.isPhone ? 6 : 9 }) {
                Text(`丢帧 ${this.dropRatePct.toFixed(2)}%`)
                  .fontSize(this.isPhone ? 10 : 11)
                  .fontColor(this.dropRatePct > 0 ? '#F87171' : '#A1A1AA')
                Divider().vertical(true).height(10).color('#3F3F46')
                Text(`链路 ${this.linkRttMs >= 0 ? this.linkRttMs.toFixed(1) + ' ms' : '--'}`)
                  .fontSize(this.isPhone ? 10 : 11)
                  .fontColor('#34D399')
                Divider().vertical(true).height(10).color('#3F3F46')
                Text(`解码 ${this.decodeAvgMs >= 0 ? this.decodeAvgMs.toFixed(2) + ' ms' : '--'}`)
                  .fontSize(this.isPhone ? 10 : 11)
                  .fontColor('#C084FC')
                if (this.batteryLevel >= 0) {
                  Divider().vertical(true).height(10).color('#3F3F46')
                  Text(`电量 ${this.batteryLevel}%`)
                    .fontSize(this.isPhone ? 10 : 11)
                    .fontColor('#86EFAC')
                }
              }
            }
            .alignItems(HorizontalAlign.End)
            .padding({
              left: this.isPhone ? 10 : 14,
              right: this.isPhone ? 10 : 14,
              top: this.isPhone ? 6 : 7,
              bottom: this.isPhone ? 6 : 7
            })
            .backgroundColor('#DB181A1E')
            .borderRadius(14)
            .border({ width: 0.8, color: '#26FFFFFF' })
            .hitTestBehavior(HitTestMode.None)
          }
        }
        .width('100%')
        .padding(this.displayHudPadding())
        .hitTestBehavior(HitTestMode.Transparent)
        .zIndex(2)
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor('#000000')
  }
}
