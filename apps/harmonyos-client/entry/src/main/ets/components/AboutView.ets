import {
  APP_DISPLAY_NAME,
  CONTACT_EMAIL,
  DEVELOPER_NAME,
  PRIVACY_ONE_LINE_COMMITMENT,
  PRIVACY_POLICY_SECTIONS,
  PRIVACY_UPDATED_DATE,
  PrivacySection
} from '../deskmate/PrivacyContent';
import { DiagnosticRow } from '../deskmate/UiModels';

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
    .borderRadius(18)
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
            .letterSpacing(-0.2)
            .fontColor($r('app.color.dm_ink'))
          Text(`版本 v${this.appVersionName} (${this.appVersionCode})`)
            .fontSize(12)
            .fontColor($r('app.color.dm_ink_secondary'))
            .fontFeature('"tnum" 1')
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
      .borderRadius(18)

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
      .borderRadius(18)
      .alignItems(HorizontalAlign.Start)

      Column() {
        ForEach(
          buildAboutInfoRows(this.appVersionName, this.appVersionCode, this.appBundleName),
          (row: DiagnosticRow, index: number) => {
            Column() {
              if (index > 0) {
                Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 14, right: 14 })
              }
              Row({ space: 12 }) {
                Text(row.label)
                  .fontSize(this.compact ? 12 : 12.5)
                  .fontColor($r('app.color.dm_ink_muted'))
                  .width(this.compact ? 74 : 84)
                Text(row.value)
                  .fontSize(this.compact ? 12 : 12.5)
                  .lineHeight(18)
                  .fontWeight(FontWeight.Medium)
                  .fontColor($r('app.color.dm_ink'))
                  .fontFeature('"tnum" 1')
                  .layoutWeight(1)
              }
              .width('100%')
              .alignItems(VerticalAlign.Top)
              .padding({ top: 10, bottom: 10, left: 14, right: 14 })
            }.width('100%')
          },
          (row: DiagnosticRow) => `${row.label}:${row.value}`
        )
      }
      .width('100%')
      .backgroundColor($r('app.color.dm_surface'))
      .border({ width: 0.8, color: $r('app.color.dm_hairline') })
      .borderRadius(18)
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
                .letterSpacing(-0.2)
                .fontColor($r('app.color.dm_ink'))
              Text(`版本 v${this.appVersionName} (${this.appVersionCode})`)
                .fontSize(12)
                .fontColor($r('app.color.dm_ink_secondary'))
                .fontFeature('"tnum" 1')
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
          .borderRadius(18)

          Column() {
            ForEach(
              buildAboutInfoRows(this.appVersionName, this.appVersionCode, this.appBundleName),
              (row: DiagnosticRow, index: number) => {
                Column() {
                  if (index > 0) {
                    Divider().color($r('app.color.dm_soft_hairline')).strokeWidth(0.8).margin({ left: 14, right: 14 })
                  }
                  Row({ space: 12 }) {
                    Text(row.label)
                      .fontSize(12.5)
                      .fontColor($r('app.color.dm_ink_muted'))
                      .width(84)
                    Text(row.value)
                      .fontSize(12.5)
                      .lineHeight(18)
                      .fontWeight(FontWeight.Medium)
                      .fontColor($r('app.color.dm_ink'))
                      .fontFeature('"tnum" 1')
                      .layoutWeight(1)
                  }
                  .width('100%')
                  .alignItems(VerticalAlign.Top)
                  .padding({ top: 10, bottom: 10, left: 14, right: 14 })
                }.width('100%')
              },
              (row: DiagnosticRow) => `${row.label}:${row.value}`
            )
          }
          .width('100%')
          .backgroundColor($r('app.color.dm_surface'))
          .border({ width: 0.8, color: $r('app.color.dm_hairline') })
          .borderRadius(18)
          .clip(true)
        }
        .width('36%')
        .alignItems(HorizontalAlign.Start)

        Column({ space: 12 }) {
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
          .borderRadius(18)
          .alignItems(HorizontalAlign.Start)

          AboutPrivacyPolicyCard()
        }
        .width('64%')
        .alignItems(HorizontalAlign.Start)
      }
      .width('100%')
      .constraintSize({ maxWidth: 1040 })
      .padding({ left: 24, right: 24, top: 18, bottom: 24 })
      .alignItems(VerticalAlign.Top)
    }
  }
}
