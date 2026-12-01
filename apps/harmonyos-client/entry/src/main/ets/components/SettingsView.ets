import {
  CODEC_OPTIONS,
  CodecOption,
  REFRESH_OPTIONS,
  RefreshOption,
  refreshDisplayName,
  RESOLUTION_OPTIONS,
  ResolutionOption,
  resolutionDisplayName,
  SAFE_AREA_OPTIONS,
  SETTINGS_CATEGORIES,
  SettingsCategory,
  SettingsCategoryItem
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
  @Prop customWidth: number = 1920;
  @Prop customHeight: number = 1080;
  @Prop customWidthDraft: string = '1920';
  @Prop customHeightDraft: string = '1080';
  @Prop customResolutionError: string = '';
  @Prop safeAreaMode: string = 'auto';
  @Prop activeCodec: string = '';
  @Prop activeResolution: string = '';
  @Prop pendingReconnect: boolean = false;
  @Prop appVersionName: string = '';
  @Prop appVersionCode: number = 0;
  @Prop appBundleName: string = '';

  @State private settingsCategory: SettingsCategory = 'video';
  @State private mobileExpandedCategory: string = 'video';
  @State private resolutionExpanded: boolean = false;
  @State private refreshExpanded: boolean = false;

  onToggleShowFps: (enabled: boolean) => void = () => {};
  onSelectSafeArea: (mode: string) => void = () => {};
  onSelectCodec: (codec: string) => void = () => {};
  onSelectResolution: (key: string) => void = () => {};
  onCustomWidthChange: (val: string) => void = () => {};
  onCustomHeightChange: (val: string) => void = () => {};
  onApplyCustomResolution: () => void = () => {};
  onSelectRefreshHz: (encodedHz: number) => void = () => {};
  onReconnect: () => void = () => {};
  onOpenDiagnostics: () => void = () => {};
  onReconnectUsb: () => void = () => {};

  private toggleMobileCategory(id: SettingsCategory): void {
    this.getUIContext().animateTo({ duration: 180, curve: Curve.EaseOut }, () => {
      this.mobileExpandedCategory = this.mobileExpandedCategory === id ? '' : id;
    });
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
        .backgroundColor(Color.Transparent)
        .onClick(() => {
          this.getUIContext().animateTo({ duration: 180, curve: Curve.EaseOut }, () => {
            this.resolutionExpanded = !this.resolutionExpanded;
          });
        })

        if (this.resolutionExpanded) {
          Column({ space: 10 }) {
            Flex({ wrap: FlexWrap.Wrap, justifyContent: FlexAlign.Start }) {
              ForEach(RESOLUTION_OPTIONS, (option: ResolutionOption) => {
                Button({ type: ButtonType.Normal }) {
                  Column({ space: 2 }) {
                    Text(option.title)
                      .fontSize(this.compact ? 12 : 13)
                      .fontWeight(FontWeight.Medium)
                      .fontColor(this.preferredResolution === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink'))
                    Text(option.value === 'custom' && this.preferredResolution === 'custom'
                      ? `${this.customWidth}×${this.customHeight}`
                      : option.subtitle)
                      .fontSize(this.compact ? 9.5 : 10.5)
                      .fontColor(this.preferredResolution === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink_muted'))
                  }
                  .padding({ top: 8, bottom: 8, left: 11, right: 11 })
                  .backgroundColor(this.preferredResolution === option.value ? $r('app.color.dm_accent_soft') : $r('app.color.dm_subtle'))
                  .border({
                    width: this.preferredResolution === option.value ? 1 : 0,
                    color: this.preferredResolution === option.value ? $r('app.color.dm_accent_border') : Color.Transparent
                  })
                  .borderRadius(12)
                }
                .backgroundColor(Color.Transparent)
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
                .margin({ right: 8, bottom: 8 })
                .onClick(() => this.onSelectResolution(option.value))
              }, (option: ResolutionOption) => `res:${option.value}`)
            }.width('100%')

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
            }
          }
          .width('100%')
          .padding({ left: 16, right: 16, bottom: 14 })
          .alignItems(HorizontalAlign.Start)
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
        .backgroundColor(Color.Transparent)
        .onClick(() => {
          this.getUIContext().animateTo({ duration: 180, curve: Curve.EaseOut }, () => {
            this.refreshExpanded = !this.refreshExpanded;
          });
        })

        if (this.refreshExpanded) {
          Flex({ wrap: FlexWrap.Wrap, justifyContent: FlexAlign.Start }) {
            ForEach(REFRESH_OPTIONS, (option: RefreshOption) => {
              Button({ type: ButtonType.Normal }) {
                Column({ space: 2 }) {
                  Text(option.title)
                    .fontSize(this.compact ? 12 : 13)
                    .fontWeight(FontWeight.Medium)
                    .fontColor(this.preferredRefreshHz === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink'))
                  Text(option.subtitle)
                    .fontSize(this.compact ? 9.5 : 10.5)
                    .fontColor(this.preferredRefreshHz === option.value ? $r('app.color.dm_accent') : $r('app.color.dm_ink_muted'))
                }
                .padding({ top: 8, bottom: 8, left: 11, right: 11 })
                .backgroundColor(this.preferredRefreshHz === option.value ? $r('app.color.dm_accent_soft') : $r('app.color.dm_subtle'))
                .border({
                  width: this.preferredRefreshHz === option.value ? 1 : 0,
                  color: this.preferredRefreshHz === option.value ? $r('app.color.dm_accent_border') : Color.Transparent
                })
                .borderRadius(12)
              }
              .backgroundColor(Color.Transparent)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
              .margin({ right: 8, bottom: 8 })
              .onClick(() => this.onSelectRefreshHz(option.value))
            }, (option: RefreshOption) => `fps:${option.value}`)
          }
          .width('100%')
          .padding({ left: 16, right: 16, bottom: 14 })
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

      if (this.isPhone) {
        Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 16, right: 16 })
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
        .padding({ left: 16, right: 16, top: 14, bottom: 14 })
        .alignItems(HorizontalAlign.Start)
      }
    }
    .width('100%')
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(18)
    .clip(true)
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
      .backgroundColor(Color.Transparent)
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
      .backgroundColor(Color.Transparent)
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
            Column({ space: 2 }) {
              Text('设置')
                .fontSize(20)
                .fontWeight(FontWeight.Bold)
                .letterSpacing(-0.3)
                .fontColor($r('app.color.dm_ink'))
              Text('自定义串流体验')
                .fontSize(11.5)
                .fontColor($r('app.color.dm_ink_secondary'))
            }
            .width('100%')
            .padding({ left: 8, right: 8, bottom: 10 })
            .alignItems(HorizontalAlign.Start)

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
        .scrollBar(BarState.Off)

        // Right detail panel (independently scrollable)
        Scroll() {
          Column({ space: 12 }) {
            this.settingsReconnectBanner()
            if (this.settingsCategory === 'video') {
              this.videoSettingsCard()
            } else if (this.settingsCategory === 'display') {
              this.displaySettingsCard()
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
        .scrollBar(BarState.Auto)
      }
      .width('100%')
      .height('100%')
      .constraintSize({ maxWidth: 1120 })
      .padding({ left: 24, right: 24, top: 18, bottom: 0 })
      .alignItems(VerticalAlign.Top)
    } else {
      // Compact / Phone vertical accordion layout (video expanded by default)
      Column({ space: 10 }) {
        Column({ space: 2 }) {
          Text('设置')
            .fontSize(20)
            .fontWeight(FontWeight.Bold)
            .letterSpacing(-0.3)
            .fontColor($r('app.color.dm_ink'))
          Text('自定义串流体验')
            .fontSize(12)
            .fontColor($r('app.color.dm_ink_secondary'))
        }
        .width('100%')
        .padding({ left: 4, bottom: 4 })
        .alignItems(HorizontalAlign.Start)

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
              if (cat.id === 'video') {
                this.videoSettingsCard()
              } else if (cat.id === 'display') {
                this.displaySettingsCard()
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
