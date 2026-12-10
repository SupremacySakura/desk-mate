import { pasteboard } from '@kit.BasicServicesKit';

export interface DesktopDownloadUrlItem {
  id: string;
  label: string;
  url: string;
}

export const DESKTOP_DOWNLOAD_TITLE: string = '电脑端下载';
export const DESKTOP_DOWNLOAD_BADGE: string = 'macOS / Windows';
export const DESKTOP_DOWNLOAD_GUIDE_NOTE: string =
  '需在 macOS / Windows 电脑安装「桌伴副屏」桌面端，用 USB 线连接后即可使用；请在电脑浏览器输入或复制上述地址下载。';
export const DESKTOP_DOWNLOAD_COPY_TOAST: string = '已复制，请在电脑浏览器中打开';
export const DESKTOP_DOWNLOAD_COPY_FAILED_TOAST: string = '复制失败，请手动输入网址';

export const DESKTOP_DOWNLOAD_URLS: Array<DesktopDownloadUrlItem> = [
  {
    id: 'website',
    label: '官网与下载指引',
    url: 'https://supremacysakura.github.io/desk-mate/'
  },
  {
    id: 'releases',
    label: 'GitHub Releases',
    url: 'https://github.com/SupremacySakura/desk-mate/releases'
  }
];

/**
 * Pure write to the system pasteboard. Requires no permissions on HarmonyOS
 * and never reads clipboard contents or opens external links.
 */
export async function copyDesktopDownloadUrl(url: string): Promise<boolean> {
  try {
    const data: pasteboard.PasteData =
      pasteboard.createData(pasteboard.MIMETYPE_TEXT_PLAIN, url);
    await pasteboard.getSystemPasteboard().setData(data);
    return true;
  } catch (_error) {
    return false;
  }
}
