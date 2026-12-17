import {
  CanvasGestureActivationMode
} from '../deskmate/CanvasGestureRecognizer';
import {
  DEFAULT_CONNECT_MODE_STAY_HOME,
  normalizeDefaultConnectModePreference
} from '../deskmate/DefaultConnectModePolicy';
import {
  copyDesktopDownloadUrl,
  DESKTOP_DOWNLOAD_URLS,
  DesktopDownloadUrlItem
} from '../deskmate/DesktopDownload';
import { lanTransportDisplayName } from '../deskmate/LanConnectionManager';
import {
  panelExpandTransition,
  REDUCE_MOTION_STORAGE_KEY,
  uiSpringAnimateParam
} from '../deskmate/Motion';
import {
  createDefaultPressureCurveConfig,
  formatPressureCurveSummary,
  PressureCurveConfig
} from '../deskmate/PressureCurve';
import {
  APP_DISPLAY_NAME,
  PRIVACY_ONE_LINE_COMMITMENT,
  PRIVACY_POLICY_SECTIONS,
  PrivacySection
} from '../deskmate/PrivacyContent';
import {
  ACCENT_PRESETS,
  ACCENT_PRESET_STORAGE_KEY,
  AccentPresetId,
  AccentPresetOption,
  APPEARANCE_MODE_STORAGE_KEY,
  AppearanceMode,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  isValidHexColor,
  normalizeHexColor,
  OinkPalette,
  RADIUS_ACCORDION_HEADER,
  RADIUS_CARD,
  RADIUS_PILL,
  RADIUS_SETTINGS_PANE,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY
} from '../deskmate/ThemeTokens';
import {
  CODEC_OPTIONS,
  CodecOption,
  COLOR_PROFILE_OPTIONS,
  DEFAULT_TRACKPAD_SCROLL_SPEED,
  DEFAULT_TRACKPAD_SPEED,
  DISPLAY_ORIENTATION_OPTIONS,
  DYNAMIC_RANGE_OPTIONS,
  formatTrackpadScrollSpeed,
  formatTrackpadSpeed,
  LAN_FEC_OPTIONS,
  maxBitrateDisplayName,
  REFRESH_OPTIONS,
  RefreshOption,
  refreshDisplayName,
  RESOLUTION_OPTIONS,
  ResolutionOption,
  resolutionDisplayName,
  SETTINGS_CATEGORIES,
  SettingsCategory,
  SettingsCategoryItem,
  TRACKPAD_SCROLL_SPEED_MAX,
  TRACKPAD_SCROLL_SPEED_MIN,
  TRACKPAD_SCROLL_SPEED_STEP,
  TRACKPAD_SPEED_MAX,
  TRACKPAD_SPEED_MIN,
  TRACKPAD_SPEED_STEP
} from '../deskmate/UiModels';
import { SettingsCategoryIcon } from './SettingsCategoryIcon';
import { StudioGlyph } from './StudioGlyph';

interface PillOption {
  value: string;
  label: string;
  enabled?: boolean;
}

@Component
struct SettingsPillSegment {
  @Prop options: Array<PillOption> = [];
  @Prop selectedValue: string = '';
  @Prop compact: boolean = false;
  @Prop dense: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  onSelect: (val: string) => void = () => {};

  private theme(): OinkPalette {
    return resolveOinkPalette(
      this.appearanceMode,
      this.systemDark,
      this.accentPreset,
      this.customAccentHex
    );
  }

  private themeKey(): string {
    return `${this.appearanceMode}:${this.systemDark ? 1 : 0}:${this.accentPreset}:${this.customAccentHex}`;
  }

  build() {
    Row({ space: 2 }) {
      ForEach(this.options, (opt: PillOption) => {
        Button({ type: ButtonType.Normal }) {
          Text(opt.label)
            .fontSize(this.compact ? (this.dense ? 11 : 11.5) : 12)
            .fontWeight(this.selectedValue === opt.value ? FontWeight.Medium : FontWeight.Normal)
            .fontColor(
              opt.enabled === false
                ? this.theme().text3
                : (this.selectedValue === opt.value ? this.theme().onInv : this.theme().text2)
            )
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
        .height(this.compact ? 30 : 32)
        .padding({
          left: this.compact ? (this.dense ? 9 : 11) : (this.dense ? 14 : 16),
          right: this.compact ? (this.dense ? 9 : 11) : (this.dense ? 14 : 16)
        })
        .enabled(opt.enabled !== false)
        .opacity(opt.enabled === false ? 0.45 : 1.0)
        .backgroundColor(this.selectedValue === opt.value ? this.theme().inv : Color.Transparent)
        .borderRadius(RADIUS_PILL)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
        .onClick(() => this.onSelect(opt.value))
      }, (opt: PillOption) =>
        `pill:${opt.value}:${opt.label}:${opt.enabled === false ? 0 : 1}:${this.selectedValue === opt.value ? 1 : 0}:${this.compact ? 1 : 0}:${this.dense ? 1 : 0}:${this.themeKey()}`)
    }
    .padding(3)
    .backgroundColor(this.theme().well)
    .borderRadius(RADIUS_PILL)
    .alignSelf(ItemAlign.Center)
  }
}

@Component
struct SettingsToggleRow {
  @Prop title: string = '';
  @Prop subtitle: string = '';
  @Prop isOn: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  onChange: (val: boolean) => void = () => {};

  private theme(): OinkPalette {
    return resolveOinkPalette(
      this.appearanceMode,
      this.systemDark,
      this.accentPreset,
      this.customAccentHex
    );
  }

  build() {
    Row({ space: 12 }) {
      Column({ space: 2 }) {
        Text(this.title)
          .fontSize(13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
        if (this.subtitle.length > 0) {
          Text(this.subtitle)
            .fontSize(11)
            .fontColor(this.theme().text3)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
      }
      .alignItems(HorizontalAlign.Start)
      .layoutWeight(1)

      Toggle({ type: ToggleType.Switch, isOn: this.isOn })
        .selectedColor(this.theme().primary)
        .switchPointColor('#FFFFFF')
        .accessibilityText(this.title)
        .onChange((enabled: boolean) => {
          if (enabled !== this.isOn) {
            this.onChange(enabled);
          }
        })
    }
    .width('100%')
    .padding({ top: 13, bottom: 13 })
    .alignItems(VerticalAlign.Center)
  }
}

const QUALITY_PILL_OPTIONS: Array<PillOption> = [
  { value: '0', label: '标准流畅' },
  { value: '1', label: '文字清晰' }
];

const SAFE_AREA_PILL_OPTIONS: Array<PillOption> = [
  { value: 'auto', label: '自动' },
  { value: 'symmetric', label: '避让刘海' },
  { value: 'fullscreen', label: '全屏铺满' }
];

const ORIENTATION_PILL_OPTIONS: Array<PillOption> = [
  { value: 'landscape', label: '横屏' },
  { value: 'portrait', label: '竖屏' },
  { value: 'auto', label: '跟随旋转' }
];

const DEFAULT_MODE_PILL_OPTIONS: Array<PillOption> = [
  { value: 'stay_home', label: '停留首页' },
  { value: 'extend_display', label: '扩展副屏' },
  { value: 'last_used', label: '上次模式' }
];

const APPEARANCE_PILL_OPTIONS: Array<PillOption> = [
  { value: 'light', label: '浅色' },
  { value: 'dark', label: '暖灰深色' },
  { value: 'system', label: '跟随系统' }
];

const CODEC_PILL_OPTIONS: Array<PillOption> =
  CODEC_OPTIONS.map((c: CodecOption): PillOption => ({ value: c.value, label: c.title }));

const COLOR_PROFILE_PILL_OPTIONS: Array<PillOption> =
  COLOR_PROFILE_OPTIONS.map((c: RefreshOption): PillOption => ({ value: `${c.value}`, label: c.title }));

const LAN_FEC_PILL_OPTIONS: Array<PillOption> =
  LAN_FEC_OPTIONS.map((o: RefreshOption): PillOption => ({ value: `${o.value}`, label: o.title }));

const CANVAS_ACTIVATION_PILL_OPTIONS: Array<PillOption> = [
  { value: 'stylus_window', label: '用笔后 10 秒' },
  { value: 'always', label: '始终启用' }
];

@Component
export struct SettingsView {
  @Prop compact: boolean = false;
  @Prop windowWidthVp: number = 1024;
  @Prop isPhone: boolean = false;
  @Prop safeTopVp: number = 0;
  @Prop safeBottomVp: number = 0;

  @Prop showFps: boolean = false;
  @Prop preferredCodec: string = 'auto';
  @Prop preferredRefreshHz: number = 0;
  @Prop preferredResolution: string = 'auto';
  @Prop streamQualityPreset: number = 0;
  @Prop maxBitrateMbps: number = 0;
  @Prop colorProfileMode: number = 0;
  @Prop activeColorProfile: number = 0;
  @Prop hostSupportsColorProfile: boolean = false;
  @Prop dynamicRangeMode: number = 0;
  @Prop activeDynamicRange: number = 0;
  @Prop activePixelFormat: string = '';
  @Prop clientSupportsHevcMain10: boolean = false;
  @Prop clientSupportsHdr10Display: boolean = false;
  @Prop hostSupportsHdr10: boolean = false;
  @Prop hdrFallback8Bit: boolean = false;
  @Prop isConnected: boolean = false;
  @Prop customWidth: number = 1920;
  @Prop customHeight: number = 1080;
  @Prop customWidthDraft: string = '1920';
  @Prop customHeightDraft: string = '1080';
  @Prop customResolutionError: string = '';
  @Prop safeAreaMode: string = 'auto';
  @Prop displayOrientation: string = 'landscape';
  @Prop transitionMaskEnabled: boolean = true;

  @Prop defaultConnectMode: string = DEFAULT_CONNECT_MODE_STAY_HOME;
  @Prop lastWorkMode: string = '';
  @Prop lanFecMode: number = 0;
  @Prop wiredFirstEnabled: boolean = true;
  @Prop autoReconnectEnabled: boolean = true;

  @Prop keyboardHaptics: boolean = true;
  @Prop trackpadSpeed: number = DEFAULT_TRACKPAD_SPEED;
  @Prop trackpadScrollSpeed: number = DEFAULT_TRACKPAD_SCROLL_SPEED;
  @Prop threeFingerGestureEnabled: boolean = true;
  @Prop fourFingerMissionControlEnabled: boolean = true;

  @Prop pressureCurveConfig: PressureCurveConfig = createDefaultPressureCurveConfig();
  @Prop canvasGesturesEnabled: boolean = true;
  @Prop canvasGestureActivation: CanvasGestureActivationMode = 'stylus_window';
  @Prop penOnlyMode: boolean = false;

  @Prop audioPlaybackEnabled: boolean = true;
  @Prop micAecEnabled: boolean = true;
  @Prop clipboardSyncReceive: boolean = true;
  @Prop userReduceMotion: boolean = false;

  @Prop activeTransport: string = 'usb';
  @Prop frameReady: boolean = false;
  @Prop fps: number = 0;
  @Prop linkRttMs: number = -1;
  @Prop lanRttMs: number = -1;
  @Prop dropRatePct: number = 0;
  @Prop copiedSummary: boolean = false;

  @Prop activeCodec: string = '';
  @Prop activeResolution: string = '';
  @Prop pendingReconnect: boolean = false;
  @Prop appVersionName: string = '';
  @Prop appVersionCode: number = 0;
  @Prop appBundleName: string = '';

  @StorageProp(REDUCE_MOTION_STORAGE_KEY) private reduceMotion: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  @State private settingsCategory: SettingsCategory = 'video';
  @State private mobileExpandedCategory: string = 'video';
  @State private resolutionExpanded: boolean = false;
  @State private refreshExpanded: boolean = false;
  @State private customColorDraft: string = '';
  @State private customColorError: string = '';
  @State private downloadGuideExpanded: boolean = false;
  @State private privacyExpanded: boolean = false;

  private tabletPaneScroller: Scroller = new Scroller();

  onBack: () => void = () => {};
  onToggleShowFps: (enabled: boolean) => void = () => {};
  onSelectDefaultConnectMode: (mode: string) => void = () => {};
  onSelectLanFecMode: (mode: number) => void = () => {};
  onToggleWiredFirst: (enabled: boolean) => void = () => {};
  onToggleAutoReconnect: (enabled: boolean) => void = () => {};
  onToggleTransitionMask: (enabled: boolean) => void = () => {};
  onToggleThreeFingerGesture: (enabled: boolean) => void = () => {};
  onToggleFourFingerMissionControl: (enabled: boolean) => void = () => {};
  onToggleKeyboardHaptics: (enabled: boolean) => void = () => {};
  onSelectTrackpadSpeed: (speed: number) => void = () => {};
  onSelectTrackpadScrollSpeed: (speed: number) => void = () => {};
  onSelectSafeArea: (mode: string) => void = () => {};
  onSelectDisplayOrientation: (mode: string) => void = () => {};
  onSelectCodec: (codec: string) => void = () => {};
  onSelectStreamQuality: (preset: number) => void = () => {};
  onSelectMaxBitrateMbps: (mbps: number) => void = () => {};
  onSelectColorProfile: (mode: number) => void = () => {};
  onSelectDynamicRangeMode: (mode: number) => void = () => {};
  onSelectResolution: (key: string) => void = () => {};
  onCustomWidthChange: (val: string) => void = () => {};
  onCustomHeightChange: (val: string) => void = () => {};
  onApplyCustomResolution: () => void = () => {};
  onSelectRefreshHz: (encodedHz: number) => void = () => {};
  onReconnect: () => void = () => {};
  onOpenDiagnostics: () => void = () => {};
  onCopyDiagnostics: () => void = () => {};
  onOpenPressureCurve: () => void = () => {};
  onToggleCanvasGesturesEnabled: (enabled: boolean) => void = () => {};
  onSelectCanvasGestureActivation: (mode: CanvasGestureActivationMode) => void = () => {};
  onTogglePenOnlyMode: (enabled: boolean) => void = () => {};
  onToggleAudioPlayback: (enabled: boolean) => void = () => {};
  onToggleMicAec: (enabled: boolean) => void = () => {};
  onToggleClipboardSyncReceive: (enabled: boolean) => void = () => {};
  onSelectAppearanceMode: (mode: AppearanceMode) => void = () => {};
  onSelectAccentPreset: (preset: AccentPresetId) => void = () => {};
  onApplyCustomAccentHex: (hex: string) => void = () => {};
  onToggleUserReduceMotion: (enabled: boolean) => void = () => {};

  aboutToAppear(): void {
    this.customColorDraft = this.customAccentHex;
  }

  private theme(): OinkPalette {
    return resolveOinkPalette(
      this.appearanceMode,
      this.systemDark,
      this.accentPreset,
      this.customAccentHex
    );
  }

  private themeKey(): string {
    return `${this.appearanceMode}:${this.systemDark ? 1 : 0}:${this.accentPreset}:${this.customAccentHex}`;
  }

  private toggleMobileCategory(id: SettingsCategory): void {
    this.getUIContext().animateTo(uiSpringAnimateParam(this.reduceMotion || this.userReduceMotion, 0.28, 1.0), () => {
      this.mobileExpandedCategory = this.mobileExpandedCategory === id ? '' : id;
    });
  }

  private selectTabletCategory(id: SettingsCategory): void {
    this.settingsCategory = id;
    this.tabletPaneScroller.scrollTo({ xOffset: 0, yOffset: 0 });
  }

  private expandTransition(): TransitionEffect {
    return panelExpandTransition(this.reduceMotion || this.userReduceMotion, -6, 0.28, false);
  }

  private isDynamicRangeOptionEnabled(value: number): boolean {
    if (value === 0) {
      return true;
    }
    if (!this.clientSupportsHevcMain10) {
      return false;
    }
    if (this.isConnected && !this.hostSupportsHdr10) {
      return false;
    }
    if (value === 2 && !this.clientSupportsHdr10Display) {
      return false;
    }
    return true;
  }

  private diagHeadline(): string {
    if (!this.isConnected) {
      return '● 等待连接';
    }
    const rtt: number = this.activeTransport.startsWith('lan') && this.lanRttMs >= 0
      ? this.lanRttMs
      : this.linkRttMs;
    if (this.frameReady && (rtt < 0 || rtt <= 15) && this.dropRatePct < 2) {
      return '● 连接非常稳定';
    }
    if (this.frameReady && (rtt < 0 || rtt <= 35)) {
      return '● 连接良好';
    }
    return '● 存在波动';
  }

  private diagSummaryLine(): string {
    if (!this.isConnected) {
      return '尚未连接电脑';
    }
    const ch: string = lanTransportDisplayName(this.activeTransport);
    const rtt: number = this.activeTransport.startsWith('lan') && this.lanRttMs >= 0
      ? this.lanRttMs
      : this.linkRttMs;
    const rttStr: string = rtt >= 0 ? ` · ${rtt.toFixed(1)} ms` : '';
    const fpsStr: string = this.fps > 0 ? ` · ${this.fps} FPS` : '';
    return `${ch}${fpsStr}${rttStr}`;
  }

  private applyCustomColor(): void {
    const trimmed: string = this.customColorDraft.trim();
    const candidate: string = trimmed.startsWith('#') ? trimmed : `#${trimmed}`;
    if (!isValidHexColor(candidate)) {
      this.customColorError = '请输入 6 位十六进制色值，如 #FF6B8E';
      return;
    }
    const normalized: string = normalizeHexColor(candidate, '#F5B82E');
    this.customColorError = '';
    this.customColorDraft = normalized;
    this.onApplyCustomAccentHex(normalized);
  }

  private showCopyToast(msg: string): void {
    try {
      this.getUIContext().getPromptAction().showToast({ message: msg, duration: 1800 });
    } catch (_err) {
      // Ignore if UIContext is unavailable.
    }
  }

  @Builder
  private rowDivider() {
    Divider()
      .color(this.theme().divider)
      .strokeWidth(0.8)
  }

  @Builder
  private resolutionButton(opt: ResolutionOption) {
    Button({ type: ButtonType.Normal }) {
      Column({ space: 2 }) {
        Text(opt.title)
          .fontSize(12)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.preferredResolution === opt.value ? this.theme().primaryDeep : this.theme().text)
          .maxLines(1)
        Text(opt.subtitle)
          .fontSize(10)
          .fontColor(this.theme().text3)
          .maxLines(1)
      }
      .width('100%')
      .padding({ top: 8, bottom: 8, left: 6, right: 6 })
    }
    .layoutWeight(1)
    .backgroundColor(this.preferredResolution === opt.value ? this.theme().primarySoft : this.theme().well)
    .border({
      width: this.preferredResolution === opt.value ? 1 : 0,
      color: this.preferredResolution === opt.value ? this.theme().primary : Color.Transparent
    })
    .borderRadius(10)
    .onClick(() => this.onSelectResolution(opt.value))
  }

  @Builder
  private refreshButton(opt: RefreshOption) {
    Button({ type: ButtonType.Normal }) {
      Text(opt.title)
        .fontSize(12)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.preferredRefreshHz === opt.value ? this.theme().primaryDeep : this.theme().text)
        .maxLines(1)
    }
    .layoutWeight(1)
    .height(34)
    .backgroundColor(this.preferredRefreshHz === opt.value ? this.theme().primarySoft : this.theme().well)
    .border({
      width: this.preferredRefreshHz === opt.value ? 1 : 0,
      color: this.preferredRefreshHz === opt.value ? this.theme().primary : Color.Transparent
    })
    .borderRadius(10)
    .onClick(() => this.onSelectRefreshHz(opt.value))
  }

  @Builder
  private accentPresetDot(preset: AccentPresetOption) {
    Button({ type: ButtonType.Circle })
      .width(22)
      .height(22)
      .backgroundColor(preset.hex)
      .border({
        width: this.accentPreset === preset.id ? 2.5 : 1,
        color: this.accentPreset === preset.id ? this.theme().text : this.theme().border
      })
      .accessibilityText(preset.name)
      .onClick(() => this.onSelectAccentPreset(preset.id))
  }

  @Builder
  private reconnectBanner() {
    if (this.pendingReconnect) {
      Row({ space: 10 }) {
        Text('部分设置需重连会话后生效')
          .fontSize(12)
          .fontColor(this.theme().primaryDeep)
          .layoutWeight(1)
        Button('立即重连', { type: ButtonType.Capsule })
          .height(28)
          .padding({ left: 12, right: 12 })
          .fontSize(11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().onPrimary)
          .backgroundColor(this.theme().primary)
          .onClick(() => this.onReconnect())
      }
      .width('100%')
      .padding({ left: 14, right: 14, top: 9, bottom: 9 })
      .backgroundColor(this.theme().primarySoft)
      .borderRadius(14)
      .margin({ bottom: 10 })
    }
  }

  // ==================== 1. 视频 ====================
  @Builder
  private videoSectionBody() {
    Column({ space: 0 }) {
      // 输出分辨率
      Column({ space: 0 }) {
        Row({ space: 10 }) {
          Column({ space: 2 }) {
            Text('输出分辨率')
              .fontSize(13.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().text)
            Text(resolutionDisplayName(this.preferredResolution, this.customWidth, this.customHeight))
              .fontSize(11)
              .fontColor(this.theme().text3)
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)

          StudioGlyph({
            name: 'chevron-right',
            glyphSize: 16,
            color: this.theme().text3
          })
            .rotate({ angle: this.resolutionExpanded ? 90 : 0 })
        }
        .width('100%')
        .padding({ top: 13, bottom: 13 })
        .onClick(() => {
          this.resolutionExpanded = !this.resolutionExpanded;
        })

        if (this.resolutionExpanded) {
          Column({ space: 8 }) {
            if (this.compact) {
              Row({ space: 8 }) {
                this.resolutionButton(RESOLUTION_OPTIONS[0])
                this.resolutionButton(RESOLUTION_OPTIONS[1])
              }.width('100%')
              Row({ space: 8 }) {
                this.resolutionButton(RESOLUTION_OPTIONS[2])
                this.resolutionButton(RESOLUTION_OPTIONS[3])
              }.width('100%')
              Row({ space: 8 }) {
                this.resolutionButton(RESOLUTION_OPTIONS[4])
                this.resolutionButton(RESOLUTION_OPTIONS[5])
              }.width('100%')
              Row({ space: 8 }) {
                this.resolutionButton(RESOLUTION_OPTIONS[6])
                this.resolutionButton(RESOLUTION_OPTIONS[7])
              }.width('100%')
            } else {
              Row({ space: 8 }) {
                this.resolutionButton(RESOLUTION_OPTIONS[0])
                this.resolutionButton(RESOLUTION_OPTIONS[1])
                this.resolutionButton(RESOLUTION_OPTIONS[2])
                this.resolutionButton(RESOLUTION_OPTIONS[3])
              }.width('100%')
              Row({ space: 8 }) {
                this.resolutionButton(RESOLUTION_OPTIONS[4])
                this.resolutionButton(RESOLUTION_OPTIONS[5])
                this.resolutionButton(RESOLUTION_OPTIONS[6])
                this.resolutionButton(RESOLUTION_OPTIONS[7])
              }.width('100%')
            }

            if (this.preferredResolution === 'custom') {
              Column({ space: 6 }) {
                Row({ space: 8 }) {
                  TextInput({ text: this.customWidthDraft, placeholder: '宽' })
                    .type(InputType.Number)
                    .layoutWeight(1)
                    .height(34)
                    .fontSize(12.5)
                    .fontColor(this.theme().text)
                    .backgroundColor(this.theme().well)
                    .borderRadius(9)
                    .onChange((v: string) => this.onCustomWidthChange(v))
                  Text('×').fontSize(13).fontColor(this.theme().text3)
                  TextInput({ text: this.customHeightDraft, placeholder: '高' })
                    .type(InputType.Number)
                    .layoutWeight(1)
                    .height(34)
                    .fontSize(12.5)
                    .fontColor(this.theme().text)
                    .backgroundColor(this.theme().well)
                    .borderRadius(9)
                    .onChange((v: string) => this.onCustomHeightChange(v))
                  Button('应用', { type: ButtonType.Normal })
                    .height(34)
                    .padding({ left: 12, right: 12 })
                    .fontSize(12)
                    .fontColor(this.theme().onPrimary)
                    .backgroundColor(this.theme().primary)
                    .borderRadius(9)
                    .onClick(() => this.onApplyCustomResolution())
                }
                .width('100%')

                if (this.customResolutionError.length > 0) {
                  Text(this.customResolutionError)
                    .fontSize(11)
                    .fontColor(this.theme().danger)
                }
              }
              .width('100%')
              .padding({ top: 4 })
            }
          }
          .width('100%')
          .padding({ bottom: 12 })
          .transition(this.expandTransition())
        }
      }
      .width('100%')

      this.rowDivider()

      // 目标刷新率
      Column({ space: 0 }) {
        Row({ space: 10 }) {
          Column({ space: 2 }) {
            Text('目标刷新率')
              .fontSize(13.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().text)
            Text(refreshDisplayName(this.preferredRefreshHz))
              .fontSize(11)
              .fontColor(this.theme().text3)
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)

          StudioGlyph({
            name: 'chevron-right',
            glyphSize: 16,
            color: this.theme().text3
          })
            .rotate({ angle: this.refreshExpanded ? 90 : 0 })
        }
        .width('100%')
        .padding({ top: 13, bottom: 13 })
        .onClick(() => {
          this.refreshExpanded = !this.refreshExpanded;
        })

        if (this.refreshExpanded) {
          Column({ space: 8 }) {
            if (this.compact) {
              Row({ space: 8 }) {
                this.refreshButton(REFRESH_OPTIONS[0])
                this.refreshButton(REFRESH_OPTIONS[1])
                this.refreshButton(REFRESH_OPTIONS[2])
              }.width('100%')
              Row({ space: 8 }) {
                this.refreshButton(REFRESH_OPTIONS[3])
                this.refreshButton(REFRESH_OPTIONS[4])
                this.refreshButton(REFRESH_OPTIONS[5])
              }.width('100%')
              Row({ space: 8 }) {
                this.refreshButton(REFRESH_OPTIONS[6])
                Blank().layoutWeight(1)
                Blank().layoutWeight(1)
              }.width('100%')
            } else {
              Row({ space: 8 }) {
                this.refreshButton(REFRESH_OPTIONS[0])
                this.refreshButton(REFRESH_OPTIONS[1])
                this.refreshButton(REFRESH_OPTIONS[2])
                this.refreshButton(REFRESH_OPTIONS[3])
              }.width('100%')
              Row({ space: 8 }) {
                this.refreshButton(REFRESH_OPTIONS[4])
                this.refreshButton(REFRESH_OPTIONS[5])
                this.refreshButton(REFRESH_OPTIONS[6])
                Blank().layoutWeight(1)
              }.width('100%')
            }
          }
          .width('100%')
          .padding({ bottom: 12 })
          .transition(this.expandTransition())
        }
      }
      .width('100%')

      this.rowDivider()

      // 视频编码格式
      Column({ space: 10 }) {
        Text('视频编码格式')
          .fontSize(13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
          .width('100%')

        SettingsPillSegment({
          options: CODEC_PILL_OPTIONS,
          selectedValue: this.preferredCodec,
          compact: this.compact,
          onSelect: (v: string) => this.onSelectCodec(v)
        })
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })

      this.rowDivider()

      // 画质偏好
      Column({ space: 10 }) {
        Text('画质偏好')
          .fontSize(13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
          .width('100%')

        SettingsPillSegment({
          options: QUALITY_PILL_OPTIONS,
          selectedValue: `${this.streamQualityPreset}`,
          compact: this.compact,
          onSelect: (v: string) => this.onSelectStreamQuality(Number(v))
        })
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })

      this.rowDivider()

      // 码率上限滑杆
      Row({ space: 10 }) {
        Column({ space: 2 }) {
          Text('码率上限')
            .fontSize(13.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text)
          Text('动态码率封顶（0 为自动）')
            .fontSize(11)
            .fontColor(this.theme().text3)
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)

        Slider({
          value: this.maxBitrateMbps,
          min: 0,
          max: 120,
          step: 5,
          style: SliderStyle.OutSet
        })
          .width(this.compact ? 92 : 180)
          .selectedColor(this.theme().primary)
          .trackColor(this.theme().well)
          .onChange((val: number) => {
            const rounded: number = val < 5 ? 0 : Math.round(val / 5) * 5;
            this.onSelectMaxBitrateMbps(rounded);
          })

        Text(maxBitrateDisplayName(this.maxBitrateMbps))
          .fontSize(12)
          .fontColor(this.theme().text2)
          .fontFeature('"tnum" 1')
          .width(56)
          .textAlign(TextAlign.End)
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })
      .alignItems(VerticalAlign.Center)

      this.rowDivider()

      // 色彩空间
      Column({ space: 10 }) {
        Text('色彩空间')
          .fontSize(13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
          .width('100%')

        SettingsPillSegment({
          options: COLOR_PROFILE_PILL_OPTIONS,
          selectedValue: `${this.colorProfileMode}`,
          compact: this.compact,
          onSelect: (v: string) => this.onSelectColorProfile(Number(v))
        })
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })

      this.rowDivider()

      // 10-bit / 真 HDR
      Column({ space: 10 }) {
        Column({ space: 2 }) {
          Text('10-bit / 真 HDR')
            .fontSize(13.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text)
          Text('需电脑与本机均支持 HEVC Main10')
            .fontSize(11)
            .fontColor(this.theme().text3)
        }
        .alignItems(HorizontalAlign.Start)
        .width('100%')

        SettingsPillSegment({
          options: DYNAMIC_RANGE_OPTIONS.map((opt: RefreshOption): PillOption => ({
            value: `${opt.value}`,
            label: opt.title,
            enabled: this.isDynamicRangeOptionEnabled(opt.value)
          })),
          selectedValue: `${this.dynamicRangeMode}`,
          compact: this.compact,
          dense: true,
          onSelect: (v: string) => this.onSelectDynamicRangeMode(Number(v))
        })
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })
    }
    .width('100%')
  }

  // ==================== 2. 画面 ====================
  @Builder
  private screenSectionBody() {
    Column({ space: 0 }) {
      Column({ space: 10 }) {
        Text('安全区适配')
          .fontSize(13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
          .width('100%')

        SettingsPillSegment({
          options: SAFE_AREA_PILL_OPTIONS,
          selectedValue: this.safeAreaMode,
          compact: this.compact,
          onSelect: (v: string) => this.onSelectSafeArea(v)
        })
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })

      this.rowDivider()

      Column({ space: 10 }) {
        Text('副屏方向')
          .fontSize(13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
          .width('100%')

        SettingsPillSegment({
          options: ORIENTATION_PILL_OPTIONS,
          selectedValue: this.displayOrientation,
          compact: this.compact,
          onSelect: (v: string) => this.onSelectDisplayOrientation(v)
        })
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })

      this.rowDivider()

      SettingsToggleRow({
        title: '切模式过渡兜底画面',
        subtitle: '新画面首帧就绪前不滞留旧帧',
        isOn: this.transitionMaskEnabled,
        onChange: (enabled: boolean) => this.onToggleTransitionMask(enabled)
      })
    }
    .width('100%')
  }

  // ==================== 3. 连接 ====================
  @Builder
  private linkSectionBody() {
    Column({ space: 0 }) {
      Column({ space: 10 }) {
        Column({ space: 2 }) {
          Text('连接后默认进入模式')
            .fontSize(13.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text)
          Text('默认停留首页，按需自选')
            .fontSize(11)
            .fontColor(this.theme().text3)
        }
        .alignItems(HorizontalAlign.Start)
        .width('100%')

        SettingsPillSegment({
          options: DEFAULT_MODE_PILL_OPTIONS,
          selectedValue: normalizeDefaultConnectModePreference(this.defaultConnectMode),
          compact: this.compact,
          onSelect: (v: string) => this.onSelectDefaultConnectMode(v)
        })
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })

      this.rowDivider()

      Column({ space: 10 }) {
        Column({ space: 2 }) {
          Text('局域网 UDP + FEC 抗抖动')
            .fontSize(13.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text)
          Text('仅私网传输 · 零公网外联')
            .fontSize(11)
            .fontColor(this.theme().text3)
        }
        .alignItems(HorizontalAlign.Start)
        .width('100%')

        SettingsPillSegment({
          options: LAN_FEC_PILL_OPTIONS,
          selectedValue: `${this.lanFecMode}`,
          compact: this.compact,
          onSelect: (v: string) => this.onSelectLanFecMode(Number(v))
        })
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })

      this.rowDivider()

      SettingsToggleRow({
        title: '有线优先',
        subtitle: '同设备插线自动切换 USB',
        isOn: this.wiredFirstEnabled,
        onChange: (enabled: boolean) => this.onToggleWiredFirst(enabled)
      })

      this.rowDivider()

      SettingsToggleRow({
        title: '断线自动重连',
        subtitle: '网络或线缆波动时自动恢复',
        isOn: this.autoReconnectEnabled,
        onChange: (enabled: boolean) => this.onToggleAutoReconnect(enabled)
      })
    }
    .width('100%')
  }

  // ==================== 4. 触控 ====================
  @Builder
  private touchSectionBody() {
    Column({ space: 0 }) {
      Row({ space: 10 }) {
        Text('触控板指针速度')
          .fontSize(13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
          .layoutWeight(1)

        Slider({
          value: this.trackpadSpeed,
          min: TRACKPAD_SPEED_MIN,
          max: TRACKPAD_SPEED_MAX,
          step: TRACKPAD_SPEED_STEP,
          style: SliderStyle.OutSet
        })
          .width(this.compact ? 92 : 180)
          .selectedColor(this.theme().primary)
          .trackColor(this.theme().well)
          .onChange((val: number) => this.onSelectTrackpadSpeed(val))

        Text(formatTrackpadSpeed(this.trackpadSpeed))
          .fontSize(12)
          .fontColor(this.theme().text2)
          .fontFeature('"tnum" 1')
          .width(44)
          .textAlign(TextAlign.End)
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })
      .alignItems(VerticalAlign.Center)

      this.rowDivider()

      Row({ space: 10 }) {
        Text('双指滚轮速度')
          .fontSize(13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
          .layoutWeight(1)

        Slider({
          value: this.trackpadScrollSpeed,
          min: TRACKPAD_SCROLL_SPEED_MIN,
          max: TRACKPAD_SCROLL_SPEED_MAX,
          step: TRACKPAD_SCROLL_SPEED_STEP,
          style: SliderStyle.OutSet
        })
          .width(this.compact ? 92 : 180)
          .selectedColor(this.theme().primary)
          .trackColor(this.theme().well)
          .onChange((val: number) => this.onSelectTrackpadScrollSpeed(val))

        Text(formatTrackpadScrollSpeed(this.trackpadScrollSpeed))
          .fontSize(12)
          .fontColor(this.theme().text2)
          .fontFeature('"tnum" 1')
          .width(44)
          .textAlign(TextAlign.End)
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })
      .alignItems(VerticalAlign.Center)

      this.rowDivider()

      SettingsToggleRow({
        title: '全模式三指手势',
        subtitle: '上滑多任务 · 左右切换桌面',
        isOn: this.threeFingerGestureEnabled,
        onChange: (enabled: boolean) => this.onToggleThreeFingerGesture(enabled)
      })

      this.rowDivider()

      SettingsToggleRow({
        title: 'macOS 四指调度中心适配',
        subtitle: '支持四指唤起全部窗口',
        isOn: this.fourFingerMissionControlEnabled,
        onChange: (enabled: boolean) => this.onToggleFourFingerMissionControl(enabled)
      })

      this.rowDivider()

      SettingsToggleRow({
        title: '虚拟键盘触感反馈',
        subtitle: '按键时触发轻度线性震动',
        isOn: this.keyboardHaptics,
        onChange: (enabled: boolean) => this.onToggleKeyboardHaptics(enabled)
      })
    }
    .width('100%')
  }

  // ==================== 5. 手写笔 ====================
  @Builder
  private stylusSectionBody() {
    Column({ space: 0 }) {
      Row({ space: 10 }) {
        Column({ space: 2 }) {
          Text('压感曲线设置')
            .fontSize(13.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text)
          Text(formatPressureCurveSummary(this.pressureCurveConfig))
            .fontSize(11)
            .fontColor(this.theme().text3)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)

        StudioGlyph({
          name: 'chevron-right',
          glyphSize: 16,
          color: this.theme().text3
        })
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })
      .onClick(() => this.onOpenPressureCurve())

      this.rowDivider()

      SettingsToggleRow({
        title: '仅手写笔模式',
        subtitle: '绘画时彻底屏蔽手掌误触',
        isOn: this.penOnlyMode,
        onChange: (enabled: boolean) => this.onTogglePenOnlyMode(enabled)
      })

      this.rowDivider()

      SettingsToggleRow({
        title: '笔手并行双指手势',
        subtitle: '画布双指缩放、旋转与撤销',
        isOn: this.canvasGesturesEnabled,
        onChange: (enabled: boolean) => this.onToggleCanvasGesturesEnabled(enabled)
      })

      if (this.canvasGesturesEnabled) {
        this.rowDivider()

        Column({ space: 10 }) {
          Text('画布手势激活时机')
            .fontSize(13.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text)
            .width('100%')

          SettingsPillSegment({
            options: CANVAS_ACTIVATION_PILL_OPTIONS,
            selectedValue: this.canvasGestureActivation,
            compact: this.compact,
            onSelect: (v: string) => this.onSelectCanvasGestureActivation(
              v === 'always' ? 'always' : 'stylus_window'
            )
          })
        }
        .width('100%')
        .padding({ top: 13, bottom: 13 })
      }
    }
    .width('100%')
  }

  // ==================== 6. 音频 ====================
  @Builder
  private audioSectionBody() {
    Column({ space: 0 }) {
      SettingsToggleRow({
        title: '接收电脑音频播放',
        subtitle: '将电脑系统声音低延迟回传至本机',
        isOn: this.audioPlaybackEnabled,
        onChange: (enabled: boolean) => this.onToggleAudioPlayback(enabled)
      })

      this.rowDivider()

      SettingsToggleRow({
        title: '前台麦克风降噪',
        subtitle: '按需前台开启，零后台录音',
        isOn: this.micAecEnabled,
        onChange: (enabled: boolean) => this.onToggleMicAec(enabled)
      })
    }
    .width('100%')
  }

  // ==================== 7. 剪贴板 ====================
  @Builder
  private clipboardSectionBody() {
    Column({ space: 0 }) {
      SettingsToggleRow({
        title: '接收跨端剪贴板同步',
        subtitle: '同步电脑复制的纯文本（上限 64 KB）',
        isOn: this.clipboardSyncReceive,
        onChange: (enabled: boolean) => this.onToggleClipboardSyncReceive(enabled)
      })
    }
    .width('100%')
  }

  // ==================== 8. 界面 ====================
  @Builder
  private uiSectionBody() {
    Column({ space: 0 }) {
      // 6 套全局主题色圆点 + 自定义色值
      Column({ space: 10 }) {
        Row({ space: 10 }) {
          Text('全局主题色')
            .fontSize(13.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text)
            .layoutWeight(1)

          Row({ space: 8 }) {
            this.accentPresetDot(ACCENT_PRESETS[0])
            this.accentPresetDot(ACCENT_PRESETS[1])
            this.accentPresetDot(ACCENT_PRESETS[2])
            this.accentPresetDot(ACCENT_PRESETS[3])
            this.accentPresetDot(ACCENT_PRESETS[4])
            this.accentPresetDot(ACCENT_PRESETS[5])
          }
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        // 自定义 #RRGGBB 输入
        Row({ space: 8 }) {
          Row()
            .width(20)
            .height(20)
            .borderRadius(10)
            .backgroundColor(normalizeHexColor(this.customColorDraft, this.theme().primary))
            .border({ width: 1, color: this.theme().border })

          TextInput({ placeholder: '自定义色值 #RRGGBB', text: this.customColorDraft })
            .layoutWeight(1)
            .height(34)
            .fontSize(12.5)
            .fontColor(this.theme().text)
            .placeholderColor(this.theme().text3)
            .backgroundColor(this.theme().well)
            .borderRadius(10)
            .padding({ left: 10, right: 10 })
            .onChange((val: string) => {
              this.customColorDraft = val;
              this.customColorError = '';
            })

          Button('应用', { type: ButtonType.Capsule })
            .height(32)
            .padding({ left: 12, right: 12 })
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().onInv)
            .backgroundColor(this.theme().inv)
            .onClick(() => this.applyCustomColor())
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        if (this.customColorError.length > 0) {
          Text(this.customColorError)
            .fontSize(11)
            .fontColor(this.theme().danger)
            .width('100%')
        }
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })

      this.rowDivider()

      // 外观风格
      Column({ space: 10 }) {
        Text('外观风格')
          .fontSize(13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
          .width('100%')

        SettingsPillSegment({
          options: APPEARANCE_PILL_OPTIONS,
          selectedValue: this.appearanceMode,
          compact: this.compact,
          onSelect: (v: string) => this.onSelectAppearanceMode(
            v === 'light' || v === 'dark' ? v : 'system'
          )
        })
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })

      this.rowDivider()

      SettingsToggleRow({
        title: '副屏内实时帧率角标',
        subtitle: '全屏副屏右上角显示帧率与延迟',
        isOn: this.showFps,
        onChange: (enabled: boolean) => this.onToggleShowFps(enabled)
      })

      this.rowDivider()

      SettingsToggleRow({
        title: '减弱界面动效',
        subtitle: '降低切换与弹窗过渡动画幅度',
        isOn: this.userReduceMotion,
        onChange: (enabled: boolean) => this.onToggleUserReduceMotion(enabled)
      })
    }
    .width('100%')
  }

  // ==================== 9. 诊断 ====================
  @Builder
  private diagSectionBody() {
    Column({ space: 0 }) {
      Row({ space: 10 }) {
        Column({ space: 2 }) {
          Text(this.diagHeadline())
            .fontSize(13.5)
            .fontWeight(FontWeight.Bold)
            .fontColor(!this.isConnected
              ? this.theme().text2
              : (this.diagHeadline().includes('波动') ? this.theme().unpaired : this.theme().onlineText))
          Text(this.diagSummaryLine())
            .fontSize(11)
            .fontColor(this.theme().text3)
            .fontFeature('"tnum" 1')
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)

        Button(this.copiedSummary ? '已复制' : '复制完整日志', { type: ButtonType.Capsule })
          .height(32)
          .padding({ left: 12, right: 12 })
          .fontSize(11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().onInv)
          .backgroundColor(this.theme().inv)
          .onClick(() => this.onCopyDiagnostics())
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })
      .alignItems(VerticalAlign.Center)

      this.rowDivider()

      Row({ space: 10 }) {
        Text('查看连接状态页')
          .fontSize(13.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
          .layoutWeight(1)

        Button('查看 ›', { type: ButtonType.Capsule })
          .height(30)
          .padding({ left: 12, right: 12 })
          .fontSize(11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().primaryDeep)
          .backgroundColor(this.theme().primarySoft)
          .onClick(() => this.onOpenDiagnostics())
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })
      .alignItems(VerticalAlign.Center)
    }
    .width('100%')
  }

  // ==================== 10. 关于 ====================
  @Builder
  private aboutSectionBody() {
    Column({ space: 0 }) {
      // 版本 + 纯局域网无公网徽标
      Row({ space: 10 }) {
        Column({ space: 2 }) {
          Text(`${APP_DISPLAY_NAME} v${this.appVersionName}`)
            .fontSize(13.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text)
          Text('纯本地与局域网直连，无公网通信')
            .fontSize(11)
            .fontColor(this.theme().text3)
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)

        Text('纯局域网无公网')
          .fontSize(11)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().onlineText)
          .padding({ left: 8, right: 8, top: 3, bottom: 3 })
          .backgroundColor(this.theme().onlineSoft)
          .borderRadius(999)
      }
      .width('100%')
      .padding({ top: 13, bottom: 13 })
      .alignItems(VerticalAlign.Center)

      this.rowDivider()

      // 电脑端获取指引（纯本地文案展示，零外链跳转）
      Column({ space: 0 }) {
        Row({ space: 10 }) {
          Column({ space: 2 }) {
            Text('电脑端获取指引')
              .fontSize(13.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().text)
            Text('仅本地文案展示，零外链跳转')
              .fontSize(11)
              .fontColor(this.theme().text3)
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)

          StudioGlyph({
            name: 'chevron-right',
            glyphSize: 16,
            color: this.theme().text3
          })
            .rotate({ angle: this.downloadGuideExpanded ? 90 : 0 })
        }
        .width('100%')
        .padding({ top: 13, bottom: 13 })
        .onClick(() => {
          this.downloadGuideExpanded = !this.downloadGuideExpanded;
        })

        if (this.downloadGuideExpanded) {
          Column({ space: 8 }) {
            ForEach(DESKTOP_DOWNLOAD_URLS, (item: DesktopDownloadUrlItem) => {
              Row({ space: 8 }) {
                Column({ space: 2 }) {
                  Text(item.label)
                    .fontSize(11)
                    .fontColor(this.theme().text2)
                  Text(item.url)
                    .fontSize(11.5)
                    .fontColor(this.theme().text)
                    .wordBreak(WordBreak.BREAK_ALL)
                }
                .alignItems(HorizontalAlign.Start)
                .layoutWeight(1)

                Button('复制', { type: ButtonType.Capsule })
                  .height(28)
                  .padding({ left: 10, right: 10 })
                  .fontSize(11.5)
                  .fontColor(this.theme().primaryDeep)
                  .backgroundColor(this.theme().primarySoft)
                  .onClick(() => {
                    copyDesktopDownloadUrl(item.url).then((ok: boolean) => {
                      this.showCopyToast(ok ? '已复制，请在电脑浏览器打开' : '复制失败');
                    }).catch(() => {});
                  })
              }
              .width('100%')
              .padding(10)
              .backgroundColor(this.theme().well)
              .borderRadius(10)
            }, (item: DesktopDownloadUrlItem) => `${item.id}:${this.themeKey()}`)
          }
          .width('100%')
          .padding({ bottom: 12 })
        }
      }
      .width('100%')

      this.rowDivider()

      // 隐私说明
      Column({ space: 0 }) {
        Row({ space: 10 }) {
          Column({ space: 2 }) {
            Text('隐私说明')
              .fontSize(13.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().text)
            Text(PRIVACY_ONE_LINE_COMMITMENT)
              .fontSize(11)
              .fontColor(this.theme().text3)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)

          StudioGlyph({
            name: 'chevron-right',
            glyphSize: 16,
            color: this.theme().text3
          })
            .rotate({ angle: this.privacyExpanded ? 90 : 0 })
        }
        .width('100%')
        .padding({ top: 13, bottom: 13 })
        .onClick(() => {
          this.privacyExpanded = !this.privacyExpanded;
        })

        if (this.privacyExpanded) {
          Column({ space: 8 }) {
            ForEach(PRIVACY_POLICY_SECTIONS, (sec: PrivacySection, idx: number) => {
              Column({ space: 3 }) {
                Text(sec.title)
                  .fontSize(12)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.theme().text)
                Text(sec.body)
                  .fontSize(11.5)
                  .lineHeight(17)
                  .fontColor(this.theme().text2)
              }
              .width('100%')
              .alignItems(HorizontalAlign.Start)
            }, (sec: PrivacySection, idx: number) => `priv:${idx}:${this.themeKey()}`)
          }
          .width('100%')
          .padding(12)
          .backgroundColor(this.theme().well)
          .borderRadius(12)
          .margin({ bottom: 12 })
        }
      }
      .width('100%')
    }
    .width('100%')
  }

  @Builder
  private tabletSectionBody() {
    if (this.settingsCategory === 'video') {
      this.videoSectionBody()
    } else if (this.settingsCategory === 'screen') {
      this.screenSectionBody()
    } else if (this.settingsCategory === 'link') {
      this.linkSectionBody()
    } else if (this.settingsCategory === 'touch') {
      this.touchSectionBody()
    } else if (this.settingsCategory === 'stylus') {
      this.stylusSectionBody()
    } else if (this.settingsCategory === 'audio') {
      this.audioSectionBody()
    } else if (this.settingsCategory === 'clipboard') {
      this.clipboardSectionBody()
    } else if (this.settingsCategory === 'ui') {
      this.uiSectionBody()
    } else if (this.settingsCategory === 'diag') {
      this.diagSectionBody()
    } else {
      this.aboutSectionBody()
    }
  }

  @Builder
  private tabletNavTab(cat: SettingsCategoryItem) {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 12 }) {
        SettingsCategoryIcon({
          category: cat.id,
          active: this.settingsCategory === cat.id,
          glyphSize: 20,
          activeColor: this.theme().primaryDeep,
          inactiveColor: this.theme().text2
        })
        Text(cat.title)
          .fontSize(15)
          .fontWeight(this.settingsCategory === cat.id ? 600 : FontWeight.Medium)
          .fontColor(this.settingsCategory === cat.id ? this.theme().text : this.theme().text2)
          .maxLines(1)
          .layoutWeight(1)
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)
      .padding({ left: 16, right: 16, top: 13, bottom: 13 })
    }
    .width('100%')
    .backgroundColor(this.settingsCategory === cat.id ? this.theme().card : Color.Transparent)
    .border({
      width: this.settingsCategory === cat.id ? 1 : 0,
      color: this.settingsCategory === cat.id ? this.theme().border : Color.Transparent
    })
    .borderRadius(14)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
    .onClick(() => this.selectTabletCategory(cat.id))
  }

  @Builder
  private sectionContentFor(category: SettingsCategory) {
    if (category === 'video') {
      this.videoSectionBody()
    } else if (category === 'screen') {
      this.screenSectionBody()
    } else if (category === 'link') {
      this.linkSectionBody()
    } else if (category === 'touch') {
      this.touchSectionBody()
    } else if (category === 'stylus') {
      this.stylusSectionBody()
    } else if (category === 'audio') {
      this.audioSectionBody()
    } else if (category === 'clipboard') {
      this.clipboardSectionBody()
    } else if (category === 'ui') {
      this.uiSectionBody()
    } else if (category === 'diag') {
      this.diagSectionBody()
    } else {
      this.aboutSectionBody()
    }
  }

  @Builder
  private mobileAccordionGroup(cat: SettingsCategoryItem) {
    Column({ space: 0 }) {
      Button({ type: ButtonType.Normal }) {
        Row({ space: 10 }) {
          Row() {
            SettingsCategoryIcon({
              category: cat.id,
              active: this.mobileExpandedCategory === cat.id,
              glyphSize: 15,
              activeColor: this.theme().primaryDeep,
              inactiveColor: this.theme().text2
            })
          }
          .width(30)
          .height(30)
          .borderRadius(9)
          .backgroundColor(
            this.mobileExpandedCategory === cat.id
              ? this.theme().primarySoft
              : this.theme().well
          )
          .justifyContent(FlexAlign.Center)
          .alignItems(VerticalAlign.Center)

          Text(cat.title)
            .fontSize(13.5)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.theme().text)
            .layoutWeight(1)

          StudioGlyph({
            name: 'chevron-down',
            glyphSize: 15,
            color: this.mobileExpandedCategory === cat.id ? this.theme().text : this.theme().text3
          })
            .rotate({ angle: this.mobileExpandedCategory === cat.id ? 180 : 0 })
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)
        .padding({ left: 10, right: 14, top: 10, bottom: 10 })
      }
      .width('100%')
      .backgroundColor(this.theme().card)
      .border({ width: 1, color: this.theme().border })
      .borderRadius(RADIUS_ACCORDION_HEADER)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.985 })
      .onClick(() => this.toggleMobileCategory(cat.id))

      if (this.mobileExpandedCategory === cat.id) {
        Column() {
          this.sectionContentFor(cat.id)
        }
        .width('100%')
        .padding({ left: 15, right: 15, top: 2, bottom: 6 })
        .margin({ top: 8 })
        .backgroundColor(this.theme().card)
        .border({ width: 1, color: this.theme().border })
        .borderRadius(RADIUS_CARD)
        .transition(this.expandTransition())
      }
    }
    .width('100%')
  }

  build() {
    Column() {
      // Moonlight V+ Settings Header
      Row({ space: this.compact ? 10 : 12 }) {
        Button({ type: ButtonType.Circle }) {
          StudioGlyph({
            name: 'back',
            glyphSize: this.compact ? 16 : 18,
            color: this.theme().text,
            strokeWidth: 1.9
          })
        }
        .width(this.compact ? 36 : 40)
        .height(this.compact ? 36 : 40)
        .backgroundColor(this.theme().surface)
        .border({ width: 1, color: this.theme().border })
        .accessibilityText('返回')
        .onClick(() => this.onBack())

        Column({ space: 1 }) {
          Text('设置')
            .fontSize(this.compact ? 17 : 20)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.theme().text)
          Text('自定义副屏体验')
            .fontSize(this.compact ? 11 : 12)
            .fontColor(this.theme().text2)
        }
        .alignItems(HorizontalAlign.Start)
      }
      .width('100%')
      .padding({
        left: this.compact ? 18 : 20,
        right: this.compact ? 18 : 24,
        top: Math.max(this.safeTopVp + 8, 14),
        bottom: this.compact ? 10 : 14
      })

      if (!this.compact) {
        // Tablet Landscape: Frameless 220vp Left Nav + Right Single Category Full-Width Card
        Row({ space: 20 }) {
          Scroll() {
            Column({ space: 7 }) {
              this.tabletNavTab(SETTINGS_CATEGORIES[0])
              this.tabletNavTab(SETTINGS_CATEGORIES[1])
              this.tabletNavTab(SETTINGS_CATEGORIES[2])
              this.tabletNavTab(SETTINGS_CATEGORIES[3])
              this.tabletNavTab(SETTINGS_CATEGORIES[4])
              this.tabletNavTab(SETTINGS_CATEGORIES[5])
              this.tabletNavTab(SETTINGS_CATEGORIES[6])
              this.tabletNavTab(SETTINGS_CATEGORIES[7])
              this.tabletNavTab(SETTINGS_CATEGORIES[8])
              this.tabletNavTab(SETTINGS_CATEGORIES[9])
            }
            .width('100%')
            .padding({ top: 2, bottom: 16 })
          }
          .width(220)
          .height('100%')
          .align(Alignment.Top)
          .scrollBar(BarState.Off)
          .edgeEffect(EdgeEffect.Spring)

          Scroll(this.tabletPaneScroller) {
            Column() {
              this.reconnectBanner()

              Column() {
                this.tabletSectionBody()
              }
              .width('100%')
              .padding({ left: 24, right: 24, top: 6, bottom: 14 })
              .backgroundColor(this.theme().card)
              .border({ width: 1, color: this.theme().border })
              .borderRadius(RADIUS_SETTINGS_PANE)
            }
            .width('100%')
            .padding({ bottom: Math.max(20, this.safeBottomVp + 12) })
          }
          .layoutWeight(1)
          .height('100%')
          .align(Alignment.Top)
          .scrollBar(BarState.Auto)
          .edgeEffect(EdgeEffect.Spring)
        }
        .width('100%')
        .layoutWeight(1)
        .padding({ left: 20, right: 24, bottom: 0 })
        .alignItems(VerticalAlign.Top)
      } else {
        // Phone Portrait: 10-Group Accordion (rendered directly without static ForEach key freeze)
        Scroll() {
          Column({ space: 10 }) {
            this.reconnectBanner()
            this.mobileAccordionGroup(SETTINGS_CATEGORIES[0])
            this.mobileAccordionGroup(SETTINGS_CATEGORIES[1])
            this.mobileAccordionGroup(SETTINGS_CATEGORIES[2])
            this.mobileAccordionGroup(SETTINGS_CATEGORIES[3])
            this.mobileAccordionGroup(SETTINGS_CATEGORIES[4])
            this.mobileAccordionGroup(SETTINGS_CATEGORIES[5])
            this.mobileAccordionGroup(SETTINGS_CATEGORIES[6])
            this.mobileAccordionGroup(SETTINGS_CATEGORIES[7])
            this.mobileAccordionGroup(SETTINGS_CATEGORIES[8])
            this.mobileAccordionGroup(SETTINGS_CATEGORIES[9])
          }
          .width('100%')
          .padding({
            left: 14,
            right: 14,
            top: 2,
            bottom: Math.max(24, this.safeBottomVp + 16)
          })
        }
        .width('100%')
        .layoutWeight(1)
        .align(Alignment.Top)
        .scrollBar(BarState.Off)
        .edgeEffect(EdgeEffect.Spring)
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor(this.theme().bg)
    .alignItems(HorizontalAlign.Center)
  }
}
