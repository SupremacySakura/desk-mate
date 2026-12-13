export interface PrivacySection {
  title: string;
  body: string;
}

export const APP_DISPLAY_NAME: string = '桌伴副屏';
export const FALLBACK_BUNDLE_NAME: string = 'com.supremacy.deskmate';
export const FALLBACK_VERSION_NAME: string = '1.20.0';
export const FALLBACK_VERSION_CODE: number = 1020000;
export const DEVELOPER_NAME: string = 'SupremacySakura';
export const CONTACT_EMAIL: string = '3118654731@qq.com';
export const PRIVACY_UPDATED_DATE: string = '2026-12-13';

export const PRIVACY_ONE_LINE_COMMITMENT: string =
  '画面与触控仅在本地 USB 连接中实时处理，不联网、不上传、不存储。';

export const PRIVACY_POLICY_SECTIONS: Array<PrivacySection> = [
  {
    title: '1. 我们收集的信息',
    body: '桌伴副屏不收集、不上传、不存储您的个人信息。应用不申请网络权限，不接入广告、统计分析或第三方 SDK。'
  },
  {
    title: '2. 本地处理的数据',
    body: '为实现有线扩展屏功能，应用会通过 USB 配件连接接收电脑端传输的画面，并将您在手机或平板上的触控坐标回传给电脑端。上述数据仅在本地内存中实时处理，不写入本地存储，不通过互联网传输，不与我们或任何第三方共享。'
  },
  {
    title: '3. 设备与权限',
    body: '应用会在您通过平台隐私声明确认后访问 USB 配件列表并请求 USB 配件授权，用于建立本地有线连接。授权由系统弹窗完成，您可以随时拒绝或断开 USB 数据线。麦克风权限仅在您主动开启「平板变电脑麦克风」功能时按需动态申请，仅限应用前台活跃会话期间使用（不做后台录音），采集的音频仅通过本地 USB 直连实时传输至电脑，不存储、不联网上传。应用不申请位置、通讯录、相册、摄像头等权限。'
  },
  {
    title: '4. 数据共享与跨境传输',
    body: '我们不共享、不转让、不公开披露您的数据，也不进行数据跨境传输。'
  },
  {
    title: '5. 未成年人保护',
    body: '应用不面向未成年人单独收集信息。'
  },
  {
    title: '6. 您的权利',
    body: `您可以随时断开 USB 或卸载应用以停止数据处理；如有疑问，请联系 ${CONTACT_EMAIL}。`
  },
  {
    title: '7. 政策更新',
    body: '如本政策发生变更，我们会在应用内或应用市场页面同步更新。'
  }
];
