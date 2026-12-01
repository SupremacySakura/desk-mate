import {
  APP_DISPLAY_NAME,
  CONTACT_EMAIL,
  DEVELOPER_NAME,
  PRIVACY_CONSENT_HIGHLIGHTS,
  PRIVACY_ONE_LINE_COMMITMENT,
  PRIVACY_POLICY_SECTIONS,
  PRIVACY_UPDATED_DATE,
  PrivacySection
} from '../deskmate/PrivacyContent';
import { DiagnosticRow } from '../deskmate/UiModels';
import { StudioGlyph } from './StudioGlyph';

function buildAboutInfoRows(
  appVersionName: string,
  appVersionCode: number,
  appBundleName: string
): Array<DiagnosticRow> {
  return [
    { label: '应用名称', value: APP_DISPLAY_NAME },
    { label: '当前版本', value: `v${appVersionName} (${appVersionCode})` },
    { label: '应用包名', value: appBundleName },
    { label: '支持设备', value: 'HarmonyOS 手机 / 平板' },
    { label: '开发者', value: DEVELOPER_NAME },
    { label: '联系邮箱', value: CONTACT_EMAIL },
    { label: '联网与权限', value: '无网络权限 · 仅使用本地 USB 配件接口' }
  ];
}

@Component
export struct AboutPrivacyPolicyCard {
  build() {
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
}

@Component
export struct AboutInfoPanel {
  @Prop compact: boolean = false;
  @Prop appVersionName: string = '';
  @Prop appVersionCode: number = 0;
  @Prop appBundleName: string = '';

  build() {
    Column({ space: 12 }) {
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

      Column() {
        ForEach(
          buildAboutInfoRows(this.appVersionName, this.appVersionCode, this.appBundleName),
          (row: DiagnosticRow, index: number) => {
            Column() {
              if (index > 0) {
                Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)
              }
              Row({ space: 12 }) {
                Text(row.label)
                  .fontSize(this.compact ? 12 : 12.5)
                  .fontColor($r('app.color.dm_ink_muted'))
                  .width(this.compact ? 74 : 84)
                Text(row.value)
                  .fontSize(this.compact ? 12 : 12.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor($r('app.color.dm_ink'))
                  .layoutWeight(1)
              }
              .width('100%')
              .padding({ top: 10, bottom: 10, left: 14, right: 14 })
            }.width('100%')
          },
          (row: DiagnosticRow) => `${row.label}:${row.value}`
        )
      }
      .width('100%')
      .backgroundColor($r('app.color.dm_surface'))
      .border({ width: 0.8, color: $r('app.color.dm_hairline') })
      .borderRadius(16)
      .clip(true)

      AboutPrivacyPolicyCard()
    }
    .width('100%')
    .alignItems(HorizontalAlign.Start)
  }
}

@Component
export struct AboutContentView {
  @Prop compact: boolean = false;
  @Prop appVersionName: string = '';
  @Prop appVersionCode: number = 0;
  @Prop appBundleName: string = '';

  onNavigateSettings: () => void = () => {};
  onNavigateHome: () => void = () => {};

  build() {
    if (this.compact) {
      Column({ space: 12 }) {
        Text('关于与隐私')
          .fontSize(19)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink'))
          .width('100%')

        AboutInfoPanel({
          compact: true,
          appVersionName: this.appVersionName,
          appVersionCode: this.appVersionCode,
          appBundleName: this.appBundleName
        })
      }
      .width('100%')
      .padding({ left: 16, right: 16, top: 14, bottom: 20 })
      .alignItems(HorizontalAlign.Start)
    } else {
      Row({ space: 24 }) {
        Column({ space: 12 }) {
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

          Column() {
            ForEach(
              buildAboutInfoRows(this.appVersionName, this.appVersionCode, this.appBundleName),
              (row: DiagnosticRow, index: number) => {
                Column() {
                  if (index > 0) {
                    Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8)
                  }
                  Row({ space: 12 }) {
                    Text(row.label)
                      .fontSize(12.5)
                      .fontColor($r('app.color.dm_ink_muted'))
                      .width(84)
                    Text(row.value)
                      .fontSize(12.5)
                      .fontWeight(FontWeight.Medium)
                      .fontColor($r('app.color.dm_ink'))
                      .layoutWeight(1)
                  }
                  .width('100%')
                  .padding({ top: 10, bottom: 10, left: 14, right: 14 })
                }.width('100%')
              },
              (row: DiagnosticRow) => `${row.label}:${row.value}`
            )
          }
          .width('100%')
          .backgroundColor($r('app.color.dm_surface'))
          .border({ width: 0.8, color: $r('app.color.dm_hairline') })
          .borderRadius(16)
          .clip(true)

          Row({ space: 10 }) {
            Button({ type: ButtonType.Normal }) {
              Row({ space: 4 }) {
                StudioGlyph({
                  name: 'back',
                  glyphSize: 18,
                  color: $r('app.color.dm_ink_secondary')
                })
                Text('返回系统设置')
                  .fontSize(12)
                  .fontColor($r('app.color.dm_ink_secondary'))
              }
              .alignItems(VerticalAlign.Center)
            }
              .height(36)
              .padding({ left: 14, right: 14 })
              .backgroundColor($r('app.color.dm_surface'))
              .border({ width: 0.8, color: $r('app.color.dm_hairline') })
              .borderRadius(11)
              .accessibilityText('返回系统设置')
              .onClick(() => this.onNavigateSettings())

            Button('返回主页', { type: ButtonType.Normal })
              .height(36)
              .padding({ left: 14, right: 14 })
              .fontSize(12)
              .fontColor($r('app.color.dm_accent'))
              .backgroundColor($r('app.color.dm_accent_soft'))
              .border({ width: 0.8, color: $r('app.color.dm_accent_border') })
              .borderRadius(11)
              .onClick(() => this.onNavigateHome())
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

          AboutPrivacyPolicyCard()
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
}

@Component
export struct PrivacyConsentGate {
  @Prop windowHeightVp: number = 768;
  @Prop safeTopVp: number = 0;
  @Prop safeBottomVp: number = 0;
  @Prop privacyDeclined: boolean = false;
  @Prop showConsentFullPolicy: boolean = false;

  onToggleFullPolicy: () => void = () => {};
  onAccept: () => void = () => {};
  onDecline: () => void = () => {};

  build() {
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
              .onClick(() => this.onToggleFullPolicy())

            if (this.showConsentFullPolicy) {
              AboutPrivacyPolicyCard()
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
            .onClick(() => this.onDecline())

          Button('同意并继续', { type: ButtonType.Normal })
            .layoutWeight(1.4)
            .height(42)
            .fontSize(13.5)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('app.color.dm_accent_fg'))
            .backgroundColor($r('app.color.dm_accent'))
            .borderRadius(999)
            .onClick(() => this.onAccept())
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
}
