import { pasteboard } from '@kit.BasicServicesKit';

export interface DesktopDownloadUrlItem {
  id: string;
  label: string;
  url: string;
}

export const DESKTOP_DOWNLOAD_TITLE: string = '电脑端下载';
export const DESKTOP_DOWNLOAD_BADGE: string = 'macOS / Windows';
export const DESKTOP_DOWNLOAD_ENTRY_PROMPT: string = '电脑还没安装？';
export const DESKTOP_DOWNLOAD_OFFICIAL_URL: string = 'https://supremacysakura.github.io/desk-mate/';
export const DESKTOP_DOWNLOAD_RELEASES_URL: string =
  'https://github.com/SupremacySakura/desk-mate/releases';
export const DESKTOP_DOWNLOAD_COPY_ACTION_TEXT: string = '复制下载链接';
export const DESKTOP_DOWNLOAD_GUIDE_NOTE: string =
  '需在 macOS / Windows 电脑安装「桌伴副屏」桌面端，用 USB 线连接后即可使用；请在电脑浏览器输入或复制上述地址下载。';
export const DESKTOP_DOWNLOAD_OFFLINE_INSTALL_GUIDE: string =
  '离线环境可使用已提前下载的桌面端安装包完成安装，再用 USB 数据线直连，无需联网即可使用。';
export const DESKTOP_DOWNLOAD_QR_BADGE: string = '下载码 · macOS / Windows';
export const DESKTOP_DOWNLOAD_QR_HINT: string = '用系统相机打开下载页';
export const DESKTOP_PAIRING_QR_BADGE: string = '配对码 · 本地直连';
export const DESKTOP_PAIRING_QR_HINT: string = '用桌伴扫码连接这台电脑';
export const DESKTOP_SCAN_FALLBACK_DENIED: string =
  '未授予相机权限，已停止重复请求。请改用 6 位配对码或手动输入电脑 IP 连接。';
export const DESKTOP_SCAN_FALLBACK_CANCELLED: string =
  '已取消扫码，请改用 6 位配对码或手动输入电脑 IP 连接。';
export const DESKTOP_SCAN_FALLBACK_UNAVAILABLE: string =
  '当前设备无法启动扫码，请改用 6 位配对码或手动输入电脑 IP 连接。';
export const DESKTOP_DOWNLOAD_COPY_TOAST: string = '已复制，请在电脑浏览器中打开';
export const DESKTOP_DOWNLOAD_COPY_FAILED_TOAST: string = '复制失败，请手动输入网址';

export type QrPurpose = 'download' | 'pairing';
export type ScanFallbackReason = 'permission_denied' | 'cancelled' | 'unavailable';

export interface ScanFallbackGuidance {
  reason: ScanFallbackReason;
  message: string;
  suggestPinPairing: boolean;
  suggestManualIp: boolean;
  retryPermissionAutomatically: boolean;
}

export const DESKTOP_DOWNLOAD_URLS: Array<DesktopDownloadUrlItem> = [
  {
    id: 'website',
    label: '官网与下载指引',
    url: DESKTOP_DOWNLOAD_OFFICIAL_URL
  },
  {
    id: 'releases',
    label: 'GitHub Releases',
    url: DESKTOP_DOWNLOAD_RELEASES_URL
  }
];

export function isOfficialDesktopDownloadUrl(url: string): boolean {
  const trimmed: string = url.trim();
  return (
    trimmed === DESKTOP_DOWNLOAD_OFFICIAL_URL ||
    trimmed === DESKTOP_DOWNLOAD_RELEASES_URL
  );
}

export function qrPurposeHint(purpose: QrPurpose): string {
  return purpose === 'download' ? DESKTOP_DOWNLOAD_QR_HINT : DESKTOP_PAIRING_QR_HINT;
}

export function qrPurposeBadge(purpose: QrPurpose): string {
  return purpose === 'download' ? DESKTOP_DOWNLOAD_QR_BADGE : DESKTOP_PAIRING_QR_BADGE;
}

export function scanFallbackGuidance(reason: ScanFallbackReason): ScanFallbackGuidance {
  if (reason === 'permission_denied') {
    return {
      reason,
      message: DESKTOP_SCAN_FALLBACK_DENIED,
      suggestPinPairing: true,
      suggestManualIp: true,
      retryPermissionAutomatically: false
    };
  }
  if (reason === 'cancelled') {
    return {
      reason,
      message: DESKTOP_SCAN_FALLBACK_CANCELLED,
      suggestPinPairing: true,
      suggestManualIp: true,
      retryPermissionAutomatically: false
    };
  }
  return {
    reason,
    message: DESKTOP_SCAN_FALLBACK_UNAVAILABLE,
    suggestPinPairing: true,
    suggestManualIp: true,
    retryPermissionAutomatically: false
  };
}

export function desktopInstallGuideSummary(offline: boolean): string {
  return `${DESKTOP_DOWNLOAD_ENTRY_PROMPT} ${
    offline ? DESKTOP_DOWNLOAD_OFFLINE_INSTALL_GUIDE : DESKTOP_DOWNLOAD_GUIDE_NOTE
  }`;
}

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
