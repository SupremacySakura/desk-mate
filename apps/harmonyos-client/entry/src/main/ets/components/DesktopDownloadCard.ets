import {
  copyDesktopDownloadUrl,
  DESKTOP_DOWNLOAD_BADGE,
  DESKTOP_DOWNLOAD_COPY_FAILED_TOAST,
  DESKTOP_DOWNLOAD_COPY_TOAST,
  DESKTOP_DOWNLOAD_GUIDE_NOTE,
  DESKTOP_DOWNLOAD_TITLE,
  DESKTOP_DOWNLOAD_URLS,
  DesktopDownloadUrlItem
} from '../deskmate/DesktopDownload';
import { StudioGlyph } from './StudioGlyph';

@Component
export struct DesktopDownloadCard {
  @Prop compact: boolean = false;
  @State private copiedId: string = '';
  private copyResetTimer: number = -1;

  aboutToDisappear(): void {
    this.clearCopyResetTimer();
  }

  private clearCopyResetTimer(): void {
    if (this.copyResetTimer >= 0) {
      clearTimeout(this.copyResetTimer);
      this.copyResetTimer = -1;
    }
  }

  private showFeedbackToast(message: string): void {
    try {
      this.getUIContext().getPromptAction().showToast({
        message: message,
        duration: 2200
      });
    } catch (_error) {
      // Ignore transient UIContext lookup errors during teardown.
    }
  }

  private handleCopyUrl(item: DesktopDownloadUrlItem): void {
    copyDesktopDownloadUrl(item.url).then((ok: boolean) => {
      if (!ok) {
        this.showFeedbackToast(DESKTOP_DOWNLOAD_COPY_FAILED_TOAST);
        return;
      }
      this.clearCopyResetTimer();
      this.copiedId = item.id;
      this.showFeedbackToast(DESKTOP_DOWNLOAD_COPY_TOAST);
      this.copyResetTimer = setTimeout(() => {
        this.copyResetTimer = -1;
        this.copiedId = '';
      }, 1600);
    }).catch(() => {
      this.showFeedbackToast(DESKTOP_DOWNLOAD_COPY_FAILED_TOAST);
    });
  }

  @Builder
  private urlRowTile(item: DesktopDownloadUrlItem) {
    Row({ space: 10 }) {
      Column({ space: 3 }) {
        Text(item.label)
          .fontSize(11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink_secondary'))

        Text(item.url)
          .fontSize(this.compact ? 12 : 12.5)
          .lineHeight(17.5)
          .fontColor($r('app.color.dm_ink'))
          .wordBreak(WordBreak.BREAK_ALL)
          .width('100%')
      }
      .layoutWeight(1)
      .alignItems(HorizontalAlign.Start)

      Button({ type: ButtonType.Normal }) {
        Row({ space: 4 }) {
          StudioGlyph({
            name: this.copiedId === item.id ? 'check' : 'copy',
            glyphSize: 13.5,
            color: this.copiedId === item.id
              ? $r('app.color.dm_positive')
              : $r('app.color.dm_accent')
          })
          Text(this.copiedId === item.id ? '已复制' : '复制')
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.copiedId === item.id
              ? $r('app.color.dm_positive')
              : $r('app.color.dm_accent'))
        }
        .alignItems(VerticalAlign.Center)
      }
      .height(32)
      .padding({ left: 10, right: 10 })
      .backgroundColor(this.copiedId === item.id
        ? $r('app.color.dm_positive_soft')
        : $r('app.color.dm_surface'))
      .border({
        width: 0.8,
        color: this.copiedId === item.id
          ? $r('app.color.dm_positive_border')
          : $r('app.color.dm_hairline')
      })
      .borderRadius(10)
      .clip(true)
      .flexShrink(0)
      .accessibilityText(`复制${item.label}`)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
      .onClick(() => this.handleCopyUrl(item))
    }
    .width('100%')
    .padding({ left: 12, right: 10, top: 10, bottom: 10 })
    .backgroundColor($r('app.color.dm_subtle'))
    .borderRadius(12)
    .alignItems(VerticalAlign.Center)
  }

  build() {
    Column({ space: 10 }) {
      Row({ space: 10 }) {
        Stack({ alignContent: Alignment.Center }) {
          StudioGlyph({
            name: 'display',
            glyphSize: 17,
            color: $r('app.color.dm_accent')
          })
        }
        .width(32)
        .height(32)
        .borderRadius(9)
        .backgroundColor($r('app.color.dm_accent_soft'))
        .flexShrink(0)

        Text(DESKTOP_DOWNLOAD_TITLE)
          .fontSize(this.compact ? 14 : 14.5)
          .fontWeight(FontWeight.Medium)
          .letterSpacing(-0.2)
          .fontColor($r('app.color.dm_ink'))
          .layoutWeight(1)

        Text(DESKTOP_DOWNLOAD_BADGE)
          .fontSize(11)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_accent'))
          .padding({ left: 8, right: 8, top: 3, bottom: 3 })
          .backgroundColor($r('app.color.dm_accent_soft'))
          .borderRadius(999)
          .flexShrink(0)
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)

      Column({ space: 8 }) {
        ForEach(DESKTOP_DOWNLOAD_URLS, (item: DesktopDownloadUrlItem) => {
          this.urlRowTile(item)
        }, (item: DesktopDownloadUrlItem) => item.id)
      }
      .width('100%')

      Text(DESKTOP_DOWNLOAD_GUIDE_NOTE)
        .fontSize(12)
        .lineHeight(17.5)
        .fontColor($r('app.color.dm_ink_secondary'))
        .width('100%')
    }
    .width('100%')
    .padding(this.compact ? 14 : 16)
    .backgroundColor($r('app.color.dm_surface'))
    .border({ width: 0.8, color: $r('app.color.dm_hairline') })
    .borderRadius(18)
    .alignItems(HorizontalAlign.Start)
  }
}
