import {
  CanvasGestureActivationMode
} from '../deskmate/CanvasGestureRecognizer';
import {
  DEFAULT_CONNECT_MODE_OPTIONS,
  DEFAULT_CONNECT_MODE_STAY_HOME,
  DefaultConnectModeOption,
  defaultConnectModeSummaryText,
  normalizeDefaultConnectModePreference
} from '../deskmate/DefaultConnectModePolicy';
import {
  panelExpandTransition,
  REDUCE_MOTION_STORAGE_KEY,
  uiSpringAnimateParam
} from '../deskmate/Motion';
import {
  createDefaultPressureCurveConfig,
  formatPressureCurveSummary,
  PressureCurveConfig,
  pressureCurveModeLabel
} from '../deskmate/PressureCurve';
import {
  CODEC_OPTIONS,
  CodecOption,
  COLOR_PROFILE_OPTIONS,
  colorProfileDisplayName,
  DYNAMIC_RANGE_OPTIONS,
  dynamicRangeDisplayName,
  DEFAULT_TRACKPAD_SCROLL_SPEED,
  DEFAULT_TRACKPAD_SPEED,
  formatTrackpadScrollSpeed,
  formatTrackpadSpeed,
  MAX_BITRATE_OPTIONS,
  maxBitrateDisplayName,
  REFRESH_OPTIONS,
  RefreshOption,
  refreshDisplayName,
  DISPLAY_ORIENTATION_OPTIONS,
  RESOLUTION_OPTIONS,
  ResolutionOption,
  resolutionDisplayName,
  SAFE_AREA_OPTIONS,
  SETTINGS_CATEGORIES,
  SettingsCategory,
  SettingsCategoryItem,
  STREAM_QUALITY_OPTIONS,
  streamQualityDisplayName,
  TRACKPAD_SCROLL_SPEED_MAX,
  TRACKPAD_SCROLL_SPEED_MIN,
  TRACKPAD_SCROLL_SPEED_STEP,
  TRACKPAD_SPEED_MAX,
  TRACKPAD_SPEED_MIN,
  TRACKPAD_SPEED_STEP
} from '../deskmate/UiModels';
import { AboutInfoPanel } from './AboutView';
import { SettingsCategoryIcon } from './SettingsCategoryIcon';
import { StudioGlyph } from './StudioGlyph';

@Component
export struct SettingsView {
  @Prop compact: boolean = false;
  @Prop windowWidthVp: number = 1024;
  @Prop isPhone: boolean = false;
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
  @Prop keyboardHaptics: boolean = true;
  @Prop trackpadSpeed: number = DEFAULT_TRACKPAD_SPEED;
  @Prop trackpadScrollSpeed: number = DEFAULT_TRACKPAD_SCROLL_SPEED;
  @Prop activeCodec: string = '';
  @Prop activeResolution: string = '';
  @Prop pendingReconnect: boolean = false;
  @Prop appVersionName: string = '';
  @Prop appVersionCode: number = 0;
  @Prop appBundleName: string = '';
  @Prop pressureCurveConfig: PressureCurveConfig = createDefaultPressureCurveConfig();
  @Prop canvasGesturesEnabled: boolean = true;
  @Prop canvasGestureActivation: CanvasGestureActivationMode = 'stylus_window';
  @Prop penOnlyMode: boolean = false;
  @Prop clipboardSyncReceive: boolean = true;
  @Prop defaultConnectMode: string = DEFAULT_CONNECT_MODE_STAY_HOME;
  @Prop lastWorkMode: string = '';
  @StorageProp(REDUCE_MOTION_STORAGE_KEY) private reduceMotion: boolean = false;

  @State private settingsCategory: SettingsCategory = 'video';
  @State private mobileExpandedCategory: string = 'video';
  @State private resolutionExpanded: boolean = false;
  @State private refreshExpanded: boolean = false;

  onToggleShowFps: (enabled: boolean) => void = () => {};
  onSelectDefaultConnectMode: (mode: string) => void = () => {};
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
  onReconnectUsb: () => void = () => {};
  onOpenPressureCurve: () => void = () => {};
  onToggleCanvasGesturesEnabled: (enabled: boolean) => void = () => {};
  onSelectCanvasGestureActivation: (mode: CanvasGestureActivationMode) => void = () => {};
  onTogglePenOnlyMode: (enabled: boolean) => void = () => {};
  onToggleClipboardSyncReceive: (enabled: boolean) => void = () => {};

  private toggleMobileCategory(id: SettingsCategory): void {
    this.getUIContext().animateTo(uiSpringAnimateParam(this.reduceMotion, 0.30, 1.0), () => {
      this.mobileExpandedCategory = this.mobileExpandedCategory === id ? '' : id;
    });
  }

  private expandTransition(): TransitionEffect {
    return panelExpandTransition(this.reduceMotion, -6, 0.30, false);
  }

  private defaultChipTransition(): TransitionEffect {
    if (this.reduceMotion) {
      return TransitionEffect.OPACITY.animation({ duration: 140, curve: Curve.EaseOut });
    }
    return TransitionEffect.OPACITY
      .combine(TransitionEffect.scale({ x: 0.92, y: 0.92 }))
      .animation({ duration: 150, curve: Curve.EaseOut });
  }

  private segThumbShadow(active: boolean): ShadowOptions {
    if (active) {
      return { radius: 3, color: '#14000000', offsetX: 0, offsetY: 1 };
    }
    return { radius: 0, color: Color.Transparent, offsetX: 0, offsetY: 0 };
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

  private dynamicRangeSubtitle(): string {
    const fmtText: string = this.activePixelFormat.length > 0 ? ` · ${this.activePixelFormat.toUpperCase()}` : '';
    if (!this.clientSupportsHevcMain10) {
      return `当前生效：${dynamicRangeDisplayName(this.activeDynamicRange)}${fmtText} · 当前设备不支持硬件 HEVC Main10，已保持 8-bit`;
    }
    if (this.isConnected && !this.hostSupportsHdr10) {
      return `当前生效：${dynamicRangeDisplayName(this.activeDynamicRange)}${fmtText} · 当前电脑端版本暂不支持 10-bit / HDR`;
    }
    return `当前生效：${dynamicRangeDisplayName(this.activeDynamicRange)}${fmtText} · 10-bit SDR 消除渐变色带，真 HDR 透传 HDR10 PQ`;
  }

  private dynamicRangeHint(): string {
    if (this.hdrFallback8Bit) {
      return '已自动回退 8-bit 传输（主机或解码器当前未启用 10-bit）';
    }
    if (this.clientSupportsHevcMain10 && this.hostSupportsHdr10 && this.dynamicRangeMode === 0) {
      return '设备与电脑均支持 10-bit / HDR，可按需开启';
    }
    return '';
  }

  private defaultConnectModeGridColumns(): number {
    return this.compact ? 2 : 3;
  }

  private defaultConnectModeGridRows(): Array<Array<DefaultConnectModeOption>> {
    const cols: number = this.defaultConnectModeGridColumns();
    const rows: Array<Array<DefaultConnectModeOption>> = [];
    for (let i: number = 0; i < DEFAULT_CONNECT_MODE_OPTIONS.length; i += cols) {
      rows.push(DEFAULT_CONNECT_MODE_OPTIONS.slice(i, i + cols));
    }
    return rows;
  }

  private resolutionGridColumns(): number {
    return this.compact ? 2 : 4;
  }

  private resolutionGridRows(): Array<Array<ResolutionOption>> {
    const cols: number = this.resolutionGridColumns();
    const rows: Array<Array<ResolutionOption>> = [];
    for (let i: number = 0; i < RESOLUTION_OPTIONS.length; i += cols) {
      rows.push(RESOLUTION_OPTIONS.slice(i, i + cols));
    }
    return rows;
  }

  private refreshGridColumns(): number {
    return this.compact ? 3 : 4;
  }

  private refreshGridRows(): Array<Array<RefreshOption>> {
    const cols: number = this.refreshGridColumns();
    const rows: Array<Array<RefreshOption>> = [];
    for (let i: number = 0; i < REFRESH_OPTIONS.length; i += cols) {
      rows.push(REFRESH_OPTIONS.slice(i, i + cols));
    }
    return rows;
  }

  private bitrateGridRows(): Array<Array<RefreshOption>> {
    const cols: number = 3;
    const rows: Array<Array<RefreshOption>> = [];
    for (let i: number = 0; i < MAX_BITRATE_OPTIONS.length; i += cols) {
      rows.push(MAX_BITRATE_OPTIONS.slice(i, i + cols));
    }
    return rows;
  }

  private spacerIndexes(count: number): Array<number> {
    const out: Array<number> = [];
    for (let i: number = 0; i < count; i++) {
      out.push(i);
    }
    return out;
  }

  @Builder
  private settingsRightChevron() {
    StudioGlyph({
      name: 'chevron-right',
      glyphSize: 18,
      color: $r('app.color.dm_ink_muted')
    })
  }

  @Builder
  private settingsReconnectBanner() {
    if (this.pendingReconnect) {
      Row({ space: 12 }) {
        Text('部分设置已更新，重新连接 USB 会话后生效')
          .fontSize(12)
          .fontColor($r('app.color.dm_accent'))
          .layoutWeight(1)
        Button('立即重连', { type: ButtonType.Normal })
          .height(30)
          .padding({ left: 14, right: 14 })
          .fontSize(12)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_accent_fg'))
          .backgroundColor($r('app.color.dm_accent'))
          .borderRadius(999)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
          .onClick(() => this.onReconnect())
      }
      .width('100%')
      .padding({ left: 14, right: 14, top: 10, bottom: 10 })
      .backgroundColor($r('app.color.dm_accent_soft'))
      .borderRadius(16)
      .transition(this.expandTransition())
    }
  }

  @Builder
  private videoSettingsCard() {
    Column({ space: 0 }) {
      // 1. 输出分辨率（默认折叠，点击行内展开）
      Column({ space: 0 }) {
        Button({ type: ButtonType.Normal }) {
          Row({ space: 12 }) {
            Column({ space: 3 }) {
              Text('分辨率')
                .fontSize(14)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('app.color.dm_ink'))
              Text(resolutionDisplayName(this.preferredResolution, this.customWidth, this.customHeight))
                .fontSize(12)
                .fontColor($r('app.color.dm_ink_secondary'))
            }
            .alignItems(HorizontalAlign.Start)
            .layoutWeight(1)

            StudioGlyph({
              name: 'chevron-right',
              glyphSize: 18,
              color: $r('app.color.dm_ink_muted')
            })
              .rotate({ angle: this.resolutionExpanded ? 90 : 0 })
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)
          .padding({ left: 16, right: 16, top: 14, bottom: 14 })
        }
        .width('100%')
        .stateStyles({
          normal: {
            .backgroundColor(Color.Transparent)
          },
          pressed: {
            .backgroundColor($r('app.color.dm_subtle'))
          }
        })
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.99 })
        .onClick(() => {
          this.getUIContext().animateTo(uiSpringAnimateParam(this.reduceMotion, 0.30, 1.0), () => {
            this.resolutionExpanded = !this.resolutionExpanded;
          });
        })

        if (this.resolutionExpanded) {
          Column({ space: 10 }) {
            Column({ space: 8 }) {
              ForEach(this.resolutionGridRows(), (row: Array<ResolutionOption>, rowIndex: number) => {
                Row({ space: 8 }) {
                  ForEach(row, (option: ResolutionOption) => {
                    Button({ type: ButtonType.Normal }) {
                      Column({ space: 2 }) {
                        Text(option.title)
                          .fontSize(this.compact ? 12 : 13)
                          .fontWeight(FontWeight.Medium)
                          .fontColor(this.preferredResolution === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink'))
                          .fontFeature('"tnum" 1')
                          .maxLines(1)
                          .textOverflow({ overflow: TextOverflow.Ellipsis })
                        Text(option.value === 'custom' && this.preferredResolution === 'custom'
                          ? `${this.customWidth}×${this.customHeight}`
                          : option.subtitle)
                          .fontSize(this.compact ? 9.5 : 10.5)
                          .fontColor(this.preferredResolution === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink_muted'))
                          .fontFeature('"tnum" 1')
                          .maxLines(1)
                          .textOverflow({ overflow: TextOverflow.Ellipsis })
                      }
                      .width('100%')
                      .alignItems(HorizontalAlign.Center)
                      .padding({ top: 10, bottom: 10, left: 8, right: 8 })
                      .backgroundColor(this.preferredResolution === option.value ? $r('app.color.dm_accent_soft') : $r('app.color.dm_subtle'))
                      .border({
                        width: this.preferredResolution === option.value ? 1 : 0,
                        color: this.preferredResolution === option.value ? $r('app.color.dm_accent_border') : Color.Transparent
                      })
                      .borderRadius(12)
                    }
                    .layoutWeight(1)
                    .backgroundColor(Color.Transparent)
                    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
                    .onClick(() => this.onSelectResolution(option.value))
                  }, (option: ResolutionOption) => `res:${option.value}`)

                  ForEach(
                    this.spacerIndexes(Math.max(0, this.resolutionGridColumns() - row.length)),
                    (idx: number) => {
                      Blank().layoutWeight(1)
                    },
                    (idx: number) => `res-pad-${rowIndex}-${idx}`
                  )
                }
                .width('100%')
                .alignItems(VerticalAlign.Top)
              }, (_row: Array<ResolutionOption>, rowIndex: number) => `res-row-${this.compact ? 'c' : 'w'}-${rowIndex}`)
            }
            .width('100%')

            if (this.preferredResolution === 'custom') {
              Column({ space: 8 }) {
                Row({ space: 8 }) {
                  TextInput({ text: this.customWidthDraft, placeholder: '宽 (640-3840)' })
                    .type(InputType.Number)
                    .layoutWeight(1)
                    .height(36)
                    .fontSize(13)
                    .fontColor($r('app.color.dm_ink'))
                    .backgroundColor($r('app.color.dm_surface'))
                    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
                    .borderRadius(10)
                    .padding({ left: 10, right: 10 })
                    .onChange((val: string) => this.onCustomWidthChange(val))

                  Text('×')
                    .fontSize(14)
                    .fontWeight(FontWeight.Medium)
                    .fontColor($r('app.color.dm_ink_muted'))

                  TextInput({ text: this.customHeightDraft, placeholder: '高 (480-2160)' })
                    .type(InputType.Number)
                    .layoutWeight(1)
                    .height(36)
                    .fontSize(13)
                    .fontColor($r('app.color.dm_ink'))
                    .backgroundColor($r('app.color.dm_surface'))
                    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
                    .borderRadius(10)
                    .padding({ left: 10, right: 10 })
                    .onChange((val: string) => this.onCustomHeightChange(val))

                  Button('应用', { type: ButtonType.Normal })
                    .height(36)
                    .padding({ left: 14, right: 14 })
                    .fontSize(12.5)
                    .fontWeight(FontWeight.Medium)
                    .fontColor($r('app.color.dm_accent_fg'))
                    .backgroundColor($r('app.color.dm_accent'))
                    .borderRadius(10)
                    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
                    .onClick(() => this.onApplyCustomResolution())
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
              .padding({ left: 10, right: 10, top: 10, bottom: 10 })
              .backgroundColor($r('app.color.dm_subtle'))
              .borderRadius(12)
              .alignItems(HorizontalAlign.Start)
              .transition(this.expandTransition())
            }
          }
          .width('100%')
          .padding({ left: 16, right: 16, bottom: 14 })
          .alignItems(HorizontalAlign.Start)
          .transition(this.expandTransition())
        }
      }
      .width('100%')

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 16, right: 16 })

      // 2. 输出帧率（默认折叠，点击行内展开）
      Column({ space: 0 }) {
        Button({ type: ButtonType.Normal }) {
          Row({ space: 12 }) {
            Column({ space: 3 }) {
              Text('帧率')
                .fontSize(14)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('app.color.dm_ink'))
              Text(`${refreshDisplayName(this.preferredRefreshHz)} · 支持 59.94 / 119.88 / 144 Hz`)
                .fontSize(12)
                .fontColor($r('app.color.dm_ink_secondary'))
            }
            .alignItems(HorizontalAlign.Start)
            .layoutWeight(1)

            StudioGlyph({
              name: 'chevron-right',
              glyphSize: 18,
              color: $r('app.color.dm_ink_muted')
            })
              .rotate({ angle: this.refreshExpanded ? 90 : 0 })
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)
          .padding({ left: 16, right: 16, top: 14, bottom: 14 })
        }
        .width('100%')
        .stateStyles({
          normal: {
            .backgroundColor(Color.Transparent)
          },
          pressed: {
            .backgroundColor($r('app.color.dm_subtle'))
          }
        })
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.99 })
        .onClick(() => {
          this.getUIContext().animateTo(uiSpringAnimateParam(this.reduceMotion, 0.30, 1.0), () => {
            this.refreshExpanded = !this.refreshExpanded;
          });
        })

        if (this.refreshExpanded) {
          Column({ space: 8 }) {
            ForEach(this.refreshGridRows(), (row: Array<RefreshOption>, rowIndex: number) => {
              Row({ space: 8 }) {
                ForEach(row, (option: RefreshOption) => {
                  Button({ type: ButtonType.Normal }) {
                    Column({ space: 2 }) {
                      Text(option.title)
                        .fontSize(this.compact ? 12 : 13)
                        .fontWeight(FontWeight.Medium)
                        .fontColor(this.preferredRefreshHz === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink'))
                        .fontFeature('"tnum" 1')
                        .maxLines(1)
                        .textOverflow({ overflow: TextOverflow.Ellipsis })
                      Text(option.subtitle)
                        .fontSize(this.compact ? 9.5 : 10.5)
                        .fontColor(this.preferredRefreshHz === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink_muted'))
                        .maxLines(1)
                        .textOverflow({ overflow: TextOverflow.Ellipsis })
                    }
                    .width('100%')
                    .alignItems(HorizontalAlign.Center)
                    .padding({ top: 10, bottom: 10, left: 8, right: 8 })
                    .backgroundColor(this.preferredRefreshHz === option.value ? $r('app.color.dm_accent_soft') : $r('app.color.dm_subtle'))
                    .border({
                      width: this.preferredRefreshHz === option.value ? 1 : 0,
                      color: this.preferredRefreshHz === option.value ? $r('app.color.dm_accent_border') : Color.Transparent
                    })
                    .borderRadius(12)
                  }
                  .layoutWeight(1)
                  .backgroundColor(Color.Transparent)
                  .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
                  .onClick(() => this.onSelectRefreshHz(option.value))
                }, (option: RefreshOption) => `fps:${option.value}`)

                ForEach(
                  this.spacerIndexes(Math.max(0, this.refreshGridColumns() - row.length)),
                  (idx: number) => {
                    Blank().layoutWeight(1)
                  },
                  (idx: number) => `fps-pad-${rowIndex}-${idx}`
                )
              }
              .width('100%')
              .alignItems(VerticalAlign.Top)
            }, (_row: Array<RefreshOption>, rowIndex: number) => `fps-row-${this.compact ? 'c' : 'w'}-${rowIndex}`)
          }
          .width('100%')
          .padding({ left: 16, right: 16, bottom: 14 })
          .transition(this.expandTransition())
        }
      }
      .width('100%')

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 16, right: 16 })

      // 3. 视频编码格式（Moonlight 风格分段胶囊条）
      Column({ space: 10 }) {
        Row({ space: 8 }) {
          Column({ space: 3 }) {
            Text('视频格式')
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
            Text(this.activeCodec.length > 0
              ? `当前协商：${this.activeCodec}${this.activeResolution.length > 0 ? ' · ' + this.activeResolution : ''}`
              : '默认自动优先使用 HEVC 硬件解码')
              .fontSize(12)
              .fontColor($r('app.color.dm_ink_secondary'))
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)
        }
        .width('100%')

        Row({ space: 2 }) {
          ForEach(CODEC_OPTIONS, (option: CodecOption) => {
            Button({ type: ButtonType.Normal }) {
              Text(option.title)
                .fontSize(this.compact ? 12.5 : 13)
                .fontWeight(this.preferredCodec === option.value ? FontWeight.Medium : FontWeight.Normal)
                .fontColor(this.preferredCodec === option.value ? $r('app.color.dm_ink') : $r('app.color.dm_ink_secondary'))
                .width('100%')
                .textAlign(TextAlign.Center)
                .padding({ top: 7, bottom: 7 })
            }
            .layoutWeight(1)
            .backgroundColor(this.preferredCodec === option.value ? $r('app.color.dm_seg_thumb') : Color.Transparent)
            .shadow(this.segThumbShadow(this.preferredCodec === option.value))
            .borderRadius(999)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => this.onSelectCodec(option.value))
          }, (option: CodecOption) => `codec-seg:${option.value}`)
        }
        .width('100%')
        .constraintSize({ maxWidth: this.compact ? 999 : 420 })
        .padding(3)
        .backgroundColor($r('app.color.dm_subtle'))
        .borderRadius(999)
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 16 })
      .alignItems(HorizontalAlign.Start)

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 16, right: 16 })

      // 4. 画质模式（实时生效）
      Column({ space: 10 }) {
        Column({ space: 3 }) {
          Text('画质模式')
            .fontSize(14)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
          Text(this.streamQualityPreset === 1
            ? '文字清晰：提升编码画质与码率预算，代码与小字更锐利（实时生效）'
            : '标准模式：兼顾清晰度与低功耗，日常办公与视频播放推荐（实时生效）')
            .fontSize(12)
            .lineHeight(18)
            .fontColor($r('app.color.dm_ink_secondary'))
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)

        Row({ space: 2 }) {
          ForEach(STREAM_QUALITY_OPTIONS, (option: RefreshOption) => {
            Button({ type: ButtonType.Normal }) {
              Text(option.title)
                .fontSize(this.compact ? 12.5 : 13)
                .fontWeight(this.streamQualityPreset === option.value ? FontWeight.Medium : FontWeight.Normal)
                .fontColor(this.streamQualityPreset === option.value ? $r('app.color.dm_ink') : $r('app.color.dm_ink_secondary'))
                .width('100%')
                .textAlign(TextAlign.Center)
                .padding({ top: 7, bottom: 7 })
            }
            .layoutWeight(1)
            .backgroundColor(this.streamQualityPreset === option.value ? $r('app.color.dm_seg_thumb') : Color.Transparent)
            .shadow(this.segThumbShadow(this.streamQualityPreset === option.value))
            .borderRadius(999)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => this.onSelectStreamQuality(option.value))
          }, (option: RefreshOption) => `qual-seg:${option.value}`)
        }
        .width('100%')
        .constraintSize({ maxWidth: this.compact ? 999 : 420 })
        .padding(3)
        .backgroundColor($r('app.color.dm_subtle'))
        .borderRadius(999)
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 16 })
      .alignItems(HorizontalAlign.Start)

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 16, right: 16 })

      // 5. 最高码率上限（实时生效）
      Column({ space: 10 }) {
        Row({ space: 8 }) {
          Column({ space: 3 }) {
            Text('最高码率')
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
            Text(`当前上限：${maxBitrateDisplayName(this.maxBitrateMbps)}（${streamQualityDisplayName(this.streamQualityPreset)} · 实时生效）`)
              .fontSize(12)
              .fontColor($r('app.color.dm_ink_secondary'))
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)
        }
        .width('100%')

        Column({ space: 8 }) {
          ForEach(this.bitrateGridRows(), (row: Array<RefreshOption>, rowIndex: number) => {
            Row({ space: 8 }) {
              ForEach(row, (option: RefreshOption) => {
                Button({ type: ButtonType.Normal }) {
                  Column({ space: 2 }) {
                    Text(option.title)
                      .fontSize(this.compact ? 12 : 12.5)
                      .fontWeight(FontWeight.Medium)
                      .fontColor(this.maxBitrateMbps === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink'))
                      .fontFeature('"tnum" 1')
                      .maxLines(1)
                      .textOverflow({ overflow: TextOverflow.Ellipsis })
                    Text(option.subtitle)
                      .fontSize(this.compact ? 9.5 : 10.5)
                      .fontColor(this.maxBitrateMbps === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink_muted'))
                      .maxLines(1)
                      .textOverflow({ overflow: TextOverflow.Ellipsis })
                  }
                  .width('100%')
                  .alignItems(HorizontalAlign.Center)
                  .padding({ top: 9, bottom: 9, left: 6, right: 6 })
                  .backgroundColor(this.maxBitrateMbps === option.value ? $r('app.color.dm_accent_soft') : $r('app.color.dm_subtle'))
                  .border({
                    width: this.maxBitrateMbps === option.value ? 1 : 0,
                    color: this.maxBitrateMbps === option.value ? $r('app.color.dm_accent_border') : Color.Transparent
                  })
                  .borderRadius(12)
                }
                .layoutWeight(1)
                .backgroundColor(Color.Transparent)
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
                .onClick(() => this.onSelectMaxBitrateMbps(option.value))
              }, (option: RefreshOption) => `br:${option.value}`)
            }
            .width('100%')
          }, (_row: Array<RefreshOption>, rowIndex: number) => `br-row-${rowIndex}`)
        }
        .width('100%')
        .constraintSize({ maxWidth: this.compact ? 999 : 460 })
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 16 })
      .alignItems(HorizontalAlign.Start)

      if (this.hostSupportsColorProfile) {
        Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 16, right: 16 })

        // 6. 色彩模式（实时生效，仅新主机可见）
        Column({ space: 10 }) {
          Column({ space: 3 }) {
            Text('色彩模式')
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
            Text(`当前生效：${colorProfileDisplayName(this.activeColorProfile)} · 自动模式优先随主机色域透传 Display P3（实时生效）`)
              .fontSize(12)
              .lineHeight(18)
              .fontColor($r('app.color.dm_ink_secondary'))
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)

          Row({ space: 2 }) {
            ForEach(COLOR_PROFILE_OPTIONS, (option: RefreshOption) => {
              Button({ type: ButtonType.Normal }) {
                Text(option.title)
                  .fontSize(this.compact ? 12 : 13)
                  .fontWeight(this.colorProfileMode === option.value ? FontWeight.Medium : FontWeight.Normal)
                  .fontColor(this.colorProfileMode === option.value ? $r('app.color.dm_ink') : $r('app.color.dm_ink_secondary'))
                  .width('100%')
                  .textAlign(TextAlign.Center)
                  .padding({ top: 7, bottom: 7 })
              }
              .layoutWeight(1)
              .backgroundColor(this.colorProfileMode === option.value ? $r('app.color.dm_seg_thumb') : Color.Transparent)
              .shadow(this.segThumbShadow(this.colorProfileMode === option.value))
              .borderRadius(999)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
              .onClick(() => this.onSelectColorProfile(option.value))
            }, (option: RefreshOption) => `color-seg:${option.value}`)
          }
          .width('100%')
          .constraintSize({ maxWidth: this.compact ? 999 : 420 })
          .padding(3)
          .backgroundColor($r('app.color.dm_subtle'))
          .borderRadius(999)
        }
        .width('100%')
        .padding({ left: 16, right: 16, top: 14, bottom: 16 })
        .alignItems(HorizontalAlign.Start)
      }

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 16, right: 16 })

      // 7. 10-bit / HDR 三档开关
      Column({ space: 10 }) {
        Column({ space: 3 }) {
          Text('10-bit / HDR')
            .fontSize(14)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
          Text(this.dynamicRangeSubtitle())
            .fontSize(12)
            .lineHeight(18)
            .fontColor($r('app.color.dm_ink_secondary'))
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)

        Row({ space: 2 }) {
          ForEach(DYNAMIC_RANGE_OPTIONS, (option: RefreshOption) => {
            Button({ type: ButtonType.Normal }) {
              Text(option.title)
                .fontSize(this.compact ? 11.5 : 12.5)
                .fontWeight(this.dynamicRangeMode === option.value ? FontWeight.Medium : FontWeight.Normal)
                .fontColor(this.isDynamicRangeOptionEnabled(option.value)
                  ? (this.dynamicRangeMode === option.value ? $r('app.color.dm_ink') : $r('app.color.dm_ink_secondary'))
                  : $r('app.color.dm_ink_muted'))
                .width('100%')
                .textAlign(TextAlign.Center)
                .padding({ top: 7, bottom: 7 })
            }
            .layoutWeight(1)
            .enabled(this.isDynamicRangeOptionEnabled(option.value))
            .opacity(this.isDynamicRangeOptionEnabled(option.value) ? 1.0 : 0.45)
            .backgroundColor(this.dynamicRangeMode === option.value ? $r('app.color.dm_seg_thumb') : Color.Transparent)
            .shadow(this.segThumbShadow(this.dynamicRangeMode === option.value))
            .borderRadius(999)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => this.onSelectDynamicRangeMode(option.value))
          }, (option: RefreshOption) => `hdr-seg:${option.value}`)
        }
        .width('100%')
        .constraintSize({ maxWidth: this.compact ? 999 : 420 })
        .padding(3)
        .backgroundColor($r('app.color.dm_subtle'))
        .borderRadius(999)

        if (this.dynamicRangeHint().length > 0) {
          Text(this.dynamicRangeHint())
            .fontSize(11.5)
            .lineHeight(17)
            .fontColor(this.hdrFallback8Bit ? $r('app.color.dm_ink_secondary') : $r('app.color.dm_accent'))
            .width('100%')
        }
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 16 })
      .alignItems(HorizontalAlign.Start)
    }
    .width('100%')
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(18)
    .clip(true)
  }

  @Builder
  private displaySettingsCard() {
    Column({ space: 0 }) {
      Column({ space: 10 }) {
        Column({ space: 3 }) {
          Text('画面安全区')
            .fontSize(14)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
          Text('避让屏幕四角大 R 角与前置摄像头挖孔；切换模式后重连 USB 可同步调整扩展屏比例')
            .fontSize(12)
            .lineHeight(18)
            .fontColor($r('app.color.dm_ink_secondary'))
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)

        Row({ space: 2 }) {
          ForEach(SAFE_AREA_OPTIONS, (option: CodecOption) => {
            Button({ type: ButtonType.Normal }) {
              Text(option.title)
                .fontSize(this.compact ? 12 : 13)
                .fontWeight(this.safeAreaMode === option.value ? FontWeight.Medium : FontWeight.Normal)
                .fontColor(this.safeAreaMode === option.value ? $r('app.color.dm_ink') : $r('app.color.dm_ink_secondary'))
                .width('100%')
                .textAlign(TextAlign.Center)
                .padding({ top: 7, bottom: 7 })
            }
            .layoutWeight(1)
            .backgroundColor(this.safeAreaMode === option.value ? $r('app.color.dm_seg_thumb') : Color.Transparent)
            .shadow(this.segThumbShadow(this.safeAreaMode === option.value))
            .borderRadius(999)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => this.onSelectSafeArea(option.value))
          }, (option: CodecOption) => `safe-seg:${option.value}`)
        }
        .width('100%')
        .constraintSize({ maxWidth: this.compact ? 999 : 420 })
        .padding(3)
        .backgroundColor($r('app.color.dm_subtle'))
        .borderRadius(999)
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 16 })
      .alignItems(HorizontalAlign.Start)

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 16, right: 16 })
      Column({ space: 10 }) {
        Column({ space: 3 }) {
          Text('副屏方向')
            .fontSize(14)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
          Text('设置扩展副屏默认方向；全屏画面中也可在悬浮栏一键翻转，自动旋转模式会随设备握持自动重连切换')
            .fontSize(12)
            .lineHeight(18)
            .fontColor($r('app.color.dm_ink_secondary'))
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)

        Row({ space: 2 }) {
          ForEach(DISPLAY_ORIENTATION_OPTIONS, (option: CodecOption) => {
            Button({ type: ButtonType.Normal }) {
              Text(option.title)
                .fontSize(this.compact ? 12 : 13)
                .fontWeight(this.displayOrientation === option.value ? FontWeight.Medium : FontWeight.Normal)
                .fontColor(this.displayOrientation === option.value ? $r('app.color.dm_ink') : $r('app.color.dm_ink_secondary'))
                .width('100%')
                .textAlign(TextAlign.Center)
                .padding({ top: 7, bottom: 7 })
            }
            .layoutWeight(1)
            .backgroundColor(this.displayOrientation === option.value ? $r('app.color.dm_seg_thumb') : Color.Transparent)
            .shadow(this.segThumbShadow(this.displayOrientation === option.value))
            .borderRadius(999)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => this.onSelectDisplayOrientation(option.value))
          }, (option: CodecOption) => `orient-seg:${option.value}`)
        }
        .width('100%')
        .constraintSize({ maxWidth: this.compact ? 999 : 420 })
        .padding(3)
        .backgroundColor($r('app.color.dm_subtle'))
        .borderRadius(999)
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 16 })
      .alignItems(HorizontalAlign.Start)

    }
    .width('100%')
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(18)
    .clip(true)
  }

  @Builder
  private inputSettingsCard() {
    Column({ space: 0 }) {
      Row({ space: 12 }) {
        Column({ space: 3 }) {
          Text('键盘触感反馈')
            .fontSize(14)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
          Text('在键盘与触控板模式下按下按键时触发轻度线性震动')
            .fontSize(12)
            .lineHeight(17.5)
            .fontColor($r('app.color.dm_ink_secondary'))
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)

        Toggle({ type: ToggleType.Switch, isOn: this.keyboardHaptics })
          .selectedColor($r('app.color.dm_accent'))
          .accessibilityText('键盘触感反馈')
          .onChange((enabled: boolean) => this.onToggleKeyboardHaptics(enabled))
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 14 })

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 16, right: 16 })

      Column({ space: 8 }) {
        Row({ space: 8 }) {
          Column({ space: 3 }) {
            Text('触控板指针速度')
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
            Text('无级调节光标移动倍率，实时生效，同时作用于 macOS 与 Windows')
              .fontSize(12)
              .lineHeight(18)
              .fontColor($r('app.color.dm_ink_secondary'))
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)

          Text(formatTrackpadSpeed(this.trackpadSpeed))
            .fontSize(13)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_accent'))
            .fontFeature('"tnum" 1')

          if (Math.abs(this.trackpadSpeed - DEFAULT_TRACKPAD_SPEED) >= 0.03) {
            Button('默认', { type: ButtonType.Normal })
              .height(24)
              .padding({ left: 8, right: 8 })
              .fontSize(11)
              .fontColor($r('app.color.dm_ink_secondary'))
              .backgroundColor($r('app.color.dm_subtle'))
              .borderRadius(999)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
              .transition(this.defaultChipTransition())
              .onClick(() => this.onSelectTrackpadSpeed(DEFAULT_TRACKPAD_SPEED))
          }
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        Row({ space: 10 }) {
          Text('慢')
            .fontSize(11)
            .fontColor($r('app.color.dm_ink_muted'))
          Slider({
            value: this.trackpadSpeed,
            min: TRACKPAD_SPEED_MIN,
            max: TRACKPAD_SPEED_MAX,
            step: TRACKPAD_SPEED_STEP,
            style: SliderStyle.OutSet
          })
            .layoutWeight(1)
            .selectedColor($r('app.color.dm_accent'))
            .trackColor($r('app.color.dm_subtle'))
            .onChange((value: number) => {
              this.onSelectTrackpadSpeed(value);
            })
          Text('快')
            .fontSize(11)
            .fontColor($r('app.color.dm_ink_muted'))
        }
        .width('100%')
        .constraintSize({ maxWidth: this.compact ? 999 : 460 })
        .alignItems(VerticalAlign.Center)
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 14 })
      .alignItems(HorizontalAlign.Start)

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 16, right: 16 })

      Column({ space: 8 }) {
        Row({ space: 8 }) {
          Column({ space: 3 }) {
            Text('触控板滚动速度')
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
            Text('无级调节双指滚轮与惯性滚动倍率，实时生效')
              .fontSize(12)
              .lineHeight(18)
              .fontColor($r('app.color.dm_ink_secondary'))
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)

          Text(formatTrackpadScrollSpeed(this.trackpadScrollSpeed))
            .fontSize(13)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_accent'))
            .fontFeature('"tnum" 1')

          if (Math.abs(this.trackpadScrollSpeed - DEFAULT_TRACKPAD_SCROLL_SPEED) >= 0.03) {
            Button('默认', { type: ButtonType.Normal })
              .height(24)
              .padding({ left: 8, right: 8 })
              .fontSize(11)
              .fontColor($r('app.color.dm_ink_secondary'))
              .backgroundColor($r('app.color.dm_subtle'))
              .borderRadius(999)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
              .transition(this.defaultChipTransition())
              .onClick(() => this.onSelectTrackpadScrollSpeed(DEFAULT_TRACKPAD_SCROLL_SPEED))
          }
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        Row({ space: 10 }) {
          Text('慢')
            .fontSize(11)
            .fontColor($r('app.color.dm_ink_muted'))
          Slider({
            value: this.trackpadScrollSpeed,
            min: TRACKPAD_SCROLL_SPEED_MIN,
            max: TRACKPAD_SCROLL_SPEED_MAX,
            step: TRACKPAD_SCROLL_SPEED_STEP,
            style: SliderStyle.OutSet
          })
            .layoutWeight(1)
            .selectedColor($r('app.color.dm_accent'))
            .trackColor($r('app.color.dm_subtle'))
            .onChange((value: number) => {
              this.onSelectTrackpadScrollSpeed(value);
            })
          Text('快')
            .fontSize(11)
            .fontColor($r('app.color.dm_ink_muted'))
        }
        .width('100%')
        .constraintSize({ maxWidth: this.compact ? 999 : 460 })
        .alignItems(VerticalAlign.Center)
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 16 })
      .alignItems(HorizontalAlign.Start)
    }
    .width('100%')
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(18)
    .clip(true)
  }

  @Builder
  private clipboardSettingsCard() {
    Column({ space: 6 }) {
      Text('跨端剪贴板')
        .fontSize(12)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_ink_muted'))
        .padding({ left: 6, top: 4 })

      Column({ space: 0 }) {
        Row({ space: 12 }) {
          Column({ space: 3 }) {
            Text('接收电脑剪贴板（纯 USB）')
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
            Text('仅同步 UTF-8 纯文本，上限 64 KB，无需读取剪贴板权限')
              .fontSize(12)
              .lineHeight(17.5)
              .fontColor($r('app.color.dm_ink_secondary'))
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)

          Toggle({ type: ToggleType.Switch, isOn: this.clipboardSyncReceive })
            .selectedColor($r('app.color.dm_accent'))
            .accessibilityText('接收电脑剪贴板（纯 USB）')
            .onChange((enabled: boolean) => this.onToggleClipboardSyncReceive(enabled))
        }
        .width('100%')
        .padding({ left: 16, right: 16, top: 14, bottom: 14 })
      }
      .width('100%')
      .backgroundColor($r('app.color.dm_surface'))
      .border({ width: 0.8, color: $r('app.color.dm_hairline') })
      .borderRadius(18)
      .clip(true)
    }
    .width('100%')
    .alignItems(HorizontalAlign.Start)
  }

  @Builder
  private stylusSettingsCard() {
    Column({ space: 6 }) {
      Text('数位笔与手写笔')
        .fontSize(12)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_ink_muted'))
        .padding({ left: 6, top: 4 })

      Column({ space: 0 }) {
        Button({ type: ButtonType.Normal }) {
          Row({ space: 12 }) {
            Column({ space: 3 }) {
              Text('压感曲线')
                .fontSize(14)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('app.color.dm_ink'))
              Text(formatPressureCurveSummary(this.pressureCurveConfig))
                .fontSize(12)
                .fontFeature('"tnum" 1')
                .fontColor($r('app.color.dm_ink_secondary'))
                .maxLines(2)
            }
            .alignItems(HorizontalAlign.Start)
            .layoutWeight(1)

            Text(pressureCurveModeLabel(this.pressureCurveConfig.mode))
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_accent'))
              .padding({ left: 9, right: 9, top: 4, bottom: 4 })
              .backgroundColor($r('app.color.dm_accent_soft'))
              .border({ width: 0.8, color: $r('app.color.dm_accent_border') })
              .borderRadius(999)

            Text('试笔')
              .fontSize(12)
              .fontColor($r('app.color.dm_ink_secondary'))

            this.settingsRightChevron()
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)
          .padding({ left: 16, right: 16, top: 14, bottom: 14 })
        }
        .width('100%')
        .stateStyles({
          normal: {
            .backgroundColor(Color.Transparent)
          },
          pressed: {
            .backgroundColor($r('app.color.dm_subtle'))
          }
        })
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.99 })
        .onClick(() => this.onOpenPressureCurve())

        Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 16, right: 16 })

        Row({ space: 12 }) {
          Column({ space: 3 }) {
            Text('画布双指手势')
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
            Text('纯数位板与数位屏直画时支持双指缩放/平移、双指轻点撤销与三指轻点重做；落笔期间自动屏蔽误触')
              .fontSize(12)
              .lineHeight(17.5)
              .fontColor($r('app.color.dm_ink_secondary'))
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)

          Toggle({ type: ToggleType.Switch, isOn: this.canvasGesturesEnabled })
            .selectedColor($r('app.color.dm_accent'))
            .accessibilityText('画布双指手势')
            .onChange((enabled: boolean) => this.onToggleCanvasGesturesEnabled(enabled))
        }
        .width('100%')
        .padding({ left: 16, right: 16, top: 14, bottom: 14 })

        Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 16, right: 16 })

        Row({ space: 12 }) {
          Column({ space: 3 }) {
            Text('仅笔防误触')
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
            Text('扩展屏/镜像屏内彻底屏蔽单指触控，仅响应手写笔直画、双指画布手势与双/三指撤销重做；可在全屏 HUD 一键开关')
              .fontSize(12)
              .lineHeight(17.5)
              .fontColor($r('app.color.dm_ink_secondary'))
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)

          Toggle({ type: ToggleType.Switch, isOn: this.penOnlyMode })
            .selectedColor($r('app.color.dm_accent'))
            .accessibilityText('仅笔防误触')
            .onChange((enabled: boolean) => this.onTogglePenOnlyMode(enabled))
        }
        .width('100%')
        .padding({ left: 16, right: 16, top: 14, bottom: 14 })

        if (this.canvasGesturesEnabled) {
          Column({ space: 0 }) {
            Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 16, right: 16 })

            Column({ space: 10 }) {
              Column({ space: 3 }) {
                Text('扩展/镜像屏手势激活方式')
                  .fontSize(14)
                  .fontWeight(FontWeight.Medium)
                  .fontColor($r('app.color.dm_ink'))
                Text(this.canvasGestureActivation === 'always'
                  ? '始终在扩展/镜像屏拦截双指撤销与三指重做快捷键'
                  : '仅在检测到用笔后 10 秒内激活撤销/重做，日常纯手指浏览网页与办公绝不误触')
                  .fontSize(12)
                  .lineHeight(18)
                  .fontColor($r('app.color.dm_ink_secondary'))
              }
              .width('100%')
              .alignItems(HorizontalAlign.Start)

              Row({ space: 2 }) {
                Button({ type: ButtonType.Normal }) {
                  Text('用笔后 10 秒')
                    .fontSize(this.compact ? 12.5 : 13)
                    .fontWeight(this.canvasGestureActivation === 'stylus_window' ? FontWeight.Medium : FontWeight.Normal)
                    .fontColor(this.canvasGestureActivation === 'stylus_window'
                      ? $r('app.color.dm_ink')
                      : $r('app.color.dm_ink_secondary'))
                    .width('100%')
                    .textAlign(TextAlign.Center)
                    .padding({ top: 7, bottom: 7 })
                }
                .layoutWeight(1)
                .backgroundColor(this.canvasGestureActivation === 'stylus_window'
                  ? $r('app.color.dm_seg_thumb')
                  : Color.Transparent)
                .shadow(this.segThumbShadow(this.canvasGestureActivation === 'stylus_window'))
                .borderRadius(999)
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
                .onClick(() => this.onSelectCanvasGestureActivation('stylus_window'))

                Button({ type: ButtonType.Normal }) {
                  Text('始终启用')
                    .fontSize(this.compact ? 12.5 : 13)
                    .fontWeight(this.canvasGestureActivation === 'always' ? FontWeight.Medium : FontWeight.Normal)
                    .fontColor(this.canvasGestureActivation === 'always'
                      ? $r('app.color.dm_ink')
                      : $r('app.color.dm_ink_secondary'))
                    .width('100%')
                    .textAlign(TextAlign.Center)
                    .padding({ top: 7, bottom: 7 })
                }
                .layoutWeight(1)
                .backgroundColor(this.canvasGestureActivation === 'always'
                  ? $r('app.color.dm_seg_thumb')
                  : Color.Transparent)
                .shadow(this.segThumbShadow(this.canvasGestureActivation === 'always'))
                .borderRadius(999)
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
                .onClick(() => this.onSelectCanvasGestureActivation('always'))
              }
              .width('100%')
              .constraintSize({ maxWidth: this.compact ? 999 : 420 })
              .padding(3)
              .backgroundColor($r('app.color.dm_subtle'))
              .borderRadius(999)
            }
            .width('100%')
            .padding({ left: 16, right: 16, top: 14, bottom: 16 })
            .alignItems(HorizontalAlign.Start)
          }
          .transition(this.expandTransition())
        }
      }
      .width('100%')
      .backgroundColor($r('app.color.dm_surface'))
      .border({ width: 0.8, color: $r('app.color.dm_hairline') })
      .borderRadius(18)
      .clip(true)
    }
    .width('100%')
    .alignItems(HorizontalAlign.Start)
  }

  @Builder
  private perfSettingsCard() {
    Column({ space: 0 }) {
      Row({ space: 12 }) {
        Column({ space: 3 }) {
          Text('性能参数浮窗')
            .fontSize(14)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
          Text('全屏投屏时在右上角显示帧率、码率、链路延迟、解码耗时、丢帧与电量')
            .fontSize(12)
            .lineHeight(17.5)
            .fontColor($r('app.color.dm_ink_secondary'))
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)

        Toggle({ type: ToggleType.Switch, isOn: this.showFps })
          .selectedColor($r('app.color.dm_accent'))
          .accessibilityText('性能参数浮窗')
          .onChange((enabled: boolean) => this.onToggleShowFps(enabled))
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 14 })

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 16, right: 16 })

      Column({ space: 10 }) {
        Column({ space: 3 }) {
          Text('连接后默认进入模式')
            .fontSize(14)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_ink'))
          Text(defaultConnectModeSummaryText(this.defaultConnectMode, this.lastWorkMode))
            .fontSize(12)
            .lineHeight(17.5)
            .fontColor($r('app.color.dm_ink_secondary'))
        }
        .alignItems(HorizontalAlign.Start)
        .width('100%')

        Column({ space: 8 }) {
          ForEach(
            this.defaultConnectModeGridRows(),
            (row: Array<DefaultConnectModeOption>, rowIndex: number) => {
              Row({ space: 8 }) {
                ForEach(
                  row,
                  (option: DefaultConnectModeOption) => {
                    Button({ type: ButtonType.Normal }) {
                      Text(option.title)
                        .fontSize(this.compact ? 12.5 : 13)
                        .fontWeight(
                          normalizeDefaultConnectModePreference(this.defaultConnectMode) === option.value
                            ? FontWeight.Medium
                            : FontWeight.Normal
                        )
                        .fontColor(
                          normalizeDefaultConnectModePreference(this.defaultConnectMode) === option.value
                            ? $r('app.color.dm_accent')
                            : $r('app.color.dm_ink')
                        )
                        .textAlign(TextAlign.Center)
                        .maxLines(2)
                        .lineHeight(17)
                        .width('100%')
                    }
                    .layoutWeight(1)
                    .constraintSize({ minHeight: 38 })
                    .padding({ left: 8, right: 8, top: 8, bottom: 8 })
                    .backgroundColor(
                      normalizeDefaultConnectModePreference(this.defaultConnectMode) === option.value
                        ? $r('app.color.dm_accent_soft')
                        : $r('app.color.dm_subtle')
                    )
                    .border({
                      width: normalizeDefaultConnectModePreference(this.defaultConnectMode) === option.value ? 1.2 : 0.8,
                      color: normalizeDefaultConnectModePreference(this.defaultConnectMode) === option.value
                        ? $r('app.color.dm_accent_border')
                        : $r('app.color.dm_soft_hairline')
                    })
                    .borderRadius(12)
                    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
                    .onClick(() => this.onSelectDefaultConnectMode(option.value))
                  },
                  (option: DefaultConnectModeOption) => `dcm-opt:${option.value}`
                )
                ForEach(
                  this.spacerIndexes(Math.max(0, this.defaultConnectModeGridColumns() - row.length)),
                  (_idx: number) => {
                    Blank().layoutWeight(1)
                  },
                  (idx: number) => `dcm-pad-${rowIndex}-${idx}`
                )
              }
              .width('100%')
              .alignItems(VerticalAlign.Center)
            },
            (_row: Array<DefaultConnectModeOption>, rowIndex: number) => `dcm-row-${this.compact ? 'c' : 'w'}-${rowIndex}`
          )
        }
        .width('100%')
        .constraintSize({ maxWidth: this.compact ? 999 : 480 })
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 16 })
      .alignItems(HorizontalAlign.Start)

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 16, right: 16 })

      Button({ type: ButtonType.Normal }) {
        Row({ space: 12 }) {
          Column({ space: 3 }) {
            Text('连接与解码诊断')
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
            Text('检视 USB 状态、协商参数、码率、RTT 与解码抖动统计')
              .fontSize(12)
              .fontColor($r('app.color.dm_ink_secondary'))
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)

          this.settingsRightChevron()
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)
        .padding({ left: 16, right: 16, top: 14, bottom: 14 })
      }
      .width('100%')
      .stateStyles({
        normal: {
          .backgroundColor(Color.Transparent)
        },
        pressed: {
          .backgroundColor($r('app.color.dm_subtle'))
        }
      })
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.99 })
      .onClick(() => this.onOpenDiagnostics())

      Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 16, right: 16 })

      Button({ type: ButtonType.Normal }) {
        Row({ space: 12 }) {
          Column({ space: 3 }) {
            Text('重新握手 USB 连接')
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('app.color.dm_ink'))
            Text('无需拔插数据线，主动重新建立当前 USB 会话')
              .fontSize(12)
              .fontColor($r('app.color.dm_ink_secondary'))
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)

          Text('重连')
            .fontSize(12.5)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_accent'))
          this.settingsRightChevron()
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)
        .padding({ left: 16, right: 16, top: 14, bottom: 14 })
      }
      .width('100%')
      .stateStyles({
        normal: {
          .backgroundColor(Color.Transparent)
        },
        pressed: {
          .backgroundColor($r('app.color.dm_subtle'))
        }
      })
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.99 })
      .onClick(() => this.onReconnectUsb())
    }
    .width('100%')
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(18)
    .clip(true)
  }

  build() {
    if (!this.compact) {
      Row({ space: 20 }) {
        // Left category sidebar (tablet landscape & portrait)
        Scroll() {
          Column({ space: 6 }) {
            Text('自定义串流与显示体验')
              .fontSize(12)
              .fontColor($r('app.color.dm_ink_muted'))
              .width('100%')
              .padding({ left: 8, right: 8, bottom: 8 })

            ForEach(SETTINGS_CATEGORIES, (cat: SettingsCategoryItem) => {
              Button({ type: ButtonType.Normal }) {
                Row({ space: 10 }) {
                  SettingsCategoryIcon({ category: cat.id, active: this.settingsCategory === cat.id })
                  Text(cat.title)
                    .fontSize(13.5)
                    .fontWeight(this.settingsCategory === cat.id ? FontWeight.Medium : FontWeight.Normal)
                    .fontColor(this.settingsCategory === cat.id ? $r('app.color.dm_ink') : $r('app.color.dm_ink_secondary'))
                    .maxLines(1)
                    .textOverflow({ overflow: TextOverflow.Ellipsis })
                    .layoutWeight(1)
                }
                .width('100%')
                .alignItems(VerticalAlign.Center)
                .padding({ left: 12, right: 12, top: 11, bottom: 11 })
                .backgroundColor(this.settingsCategory === cat.id ? $r('app.color.dm_surface') : Color.Transparent)
                .border({
                  width: this.settingsCategory === cat.id ? 0.8 : 0,
                  color: this.settingsCategory === cat.id ? $r('app.color.dm_hairline') : Color.Transparent
                })
                .borderRadius(12)
              }
              .width('100%')
              .backgroundColor(Color.Transparent)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
              .onClick(() => {
                this.settingsCategory = cat.id;
              })
            }, (cat: SettingsCategoryItem) => `side:${cat.id}`)
          }
          .width('100%')
          .padding({ bottom: 20 })
          .alignItems(HorizontalAlign.Start)
        }
        .width(this.windowWidthVp >= 840 ? 196 : 168)
        .height('100%')
        .align(Alignment.Top)
        .edgeEffect(EdgeEffect.Spring)
        .scrollBar(BarState.Off)

        // Right detail panel (independently scrollable)
        Scroll() {
          Column({ space: 12 }) {
            this.settingsReconnectBanner()
            if (this.settingsCategory === 'video') {
              this.videoSettingsCard()
            } else if (this.settingsCategory === 'display') {
              this.displaySettingsCard()
            } else if (this.settingsCategory === 'input') {
              this.inputSettingsCard()
              this.clipboardSettingsCard()
              this.stylusSettingsCard()
            } else if (this.settingsCategory === 'perf') {
              this.perfSettingsCard()
            } else {
              AboutInfoPanel({
                compact: false,
                appVersionName: this.appVersionName,
                appVersionCode: this.appVersionCode,
                appBundleName: this.appBundleName
              })
            }
          }
          .width('100%')
          .padding({ bottom: 24 })
          .alignItems(HorizontalAlign.Start)
        }
        .layoutWeight(1)
        .height('100%')
        .align(Alignment.Top)
        .edgeEffect(EdgeEffect.Spring)
        .scrollBar(BarState.Auto)
      }
      .width('100%')
      .height('100%')
      .constraintSize({ maxWidth: 1040 })
      .padding({ left: 24, right: 24, top: 18, bottom: 0 })
      .alignItems(VerticalAlign.Top)
    } else {
      // Compact / Phone vertical accordion layout (video expanded by default)
      Column({ space: 10 }) {
        Text('自定义串流与显示体验')
          .fontSize(12)
          .fontColor($r('app.color.dm_ink_muted'))
          .width('100%')
          .padding({ left: 4, bottom: 2 })

        this.settingsReconnectBanner()

        ForEach(SETTINGS_CATEGORIES, (cat: SettingsCategoryItem) => {
          Column({ space: 8 }) {
            Button({ type: ButtonType.Normal }) {
              Row({ space: 12 }) {
                Row() {
                  SettingsCategoryIcon({ category: cat.id, active: this.mobileExpandedCategory === cat.id })
                }
                .width(40)
                .height(40)
                .justifyContent(FlexAlign.Center)
                .alignItems(VerticalAlign.Center)
                .backgroundColor($r('app.color.dm_subtle'))
                .borderRadius(11)

                Text(cat.title)
                  .fontSize(14.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor($r('app.color.dm_ink'))
                  .layoutWeight(1)

                StudioGlyph({
                  name: 'chevron-right',
                  glyphSize: 18,
                  color: $r('app.color.dm_ink_muted')
                })
                  .rotate({ angle: this.mobileExpandedCategory === cat.id ? 90 : 0 })
              }
              .width('100%')
              .alignItems(VerticalAlign.Center)
              .padding({ left: 8, right: 12, top: 8, bottom: 8 })
              .backgroundColor(this.mobileExpandedCategory === cat.id ? $r('app.color.dm_surface') : Color.Transparent)
              .border({
                width: this.mobileExpandedCategory === cat.id ? 0.8 : 0,
                color: this.mobileExpandedCategory === cat.id ? $r('app.color.dm_hairline') : Color.Transparent
              })
              .borderRadius(14)
            }
            .width('100%')
            .backgroundColor(Color.Transparent)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => this.toggleMobileCategory(cat.id))

            if (this.mobileExpandedCategory === cat.id) {
              Column() {
                if (cat.id === 'video') {
                  this.videoSettingsCard()
                } else if (cat.id === 'display') {
                  this.displaySettingsCard()
                } else if (cat.id === 'input') {
                  Column({ space: 10 }) {
                    this.inputSettingsCard()
                    this.clipboardSettingsCard()
                    this.stylusSettingsCard()
                  }
                  .width('100%')
                } else if (cat.id === 'perf') {
                  this.perfSettingsCard()
                } else {
                  AboutInfoPanel({
                    compact: true,
                    appVersionName: this.appVersionName,
                    appVersionCode: this.appVersionCode,
                    appBundleName: this.appBundleName
                  })
                }
              }
              .width('100%')
              .transition(this.expandTransition())
            }
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)
        }, (cat: SettingsCategoryItem) => `acc:${cat.id}`)
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 24 })
      .alignItems(HorizontalAlign.Start)
    }
  }
}
