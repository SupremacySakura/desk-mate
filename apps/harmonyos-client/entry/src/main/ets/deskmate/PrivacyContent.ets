export interface PrivacySection {
  title: string;
  body: string;
}

export const APP_DISPLAY_NAME: string = '桌伴副屏';
export const FALLBACK_BUNDLE_NAME: string = 'com.supremacy.deskmate';
export const FALLBACK_VERSION_NAME: string = '2.2.0';
export const FALLBACK_VERSION_CODE: number = 1024000;
export const DEVELOPER_NAME: string = 'SupremacySakura';
export const CONTACT_EMAIL: string = '3118654731@qq.com';
export const PRIVACY_UPDATED_DATE: string = '2026-12-22';

export const PRIVACY_ONE_LINE_COMMITMENT: string =
  '画面、触控与音频仅在设备与您自己的电脑之间经 USB 或私有局域网（含 Tailscale 私网地址）点对点实时传输，不经过云端、不上传公网、不存储。';

export const PRIVACY_POLICY_SECTIONS: Array<PrivacySection> = [
  {
    title: '1. 我们收集的信息',
    body: '桌伴副屏不收集、不上传、不存储您的个人信息。应用不接入广告、统计分析或第三方 SDK。网络权限仅用于通过私有局域网（含 Tailscale 私网地址）与您自己的电脑直连，完成设备发现、配对、加密控制与视频传输，不访问公网服务。'
  },
  {
    title: '2. 本地处理的数据',
    body: '设备通过 USB 或私有局域网与您自己的电脑直连，接收画面与电脑音频，回传触控、手写笔输入和您主动开启的麦克风音频。局域网连接使用加密 TCP 控制通道，视频通过 UDP 传输，可启用 FEC 纠错或回退到 TCP。上述数据仅在两端的本地内存中实时处理，不写入外部存储，不上传公网，也不向第三方上传或共享。'
  },
  {
    title: '3. 设备与权限',
    body: '应用声明以下五项权限。\n' +
      '网络（ohos.permission.INTERNET）用于通过私有局域网或 Tailscale 私网地址与您的电脑直连。\n' +
      '获取网络信息（ohos.permission.GET_NETWORK_INFO）仅用于检测本机局域网 / USB 共享网络接口，以支持私有局域网发现与直连。\n' +
      '振动（ohos.permission.VIBRATE）用于提供触控反馈。\n' +
      '后台运行（ohos.permission.KEEP_BACKGROUND_RUNNING）用于切到后台时保持设备连接和继续播放已开启的电脑音频。\n' +
      '麦克风（ohos.permission.MICROPHONE）仅在您主动开启「平板变电脑麦克风」时按需申请。应用仅在前台采集声音，切到后台即停止，不做后台录音。音频仅经 USB 或私有局域网直连传至您自己的电脑，不存储、不上传公网。\n' +
      '您确认平台隐私声明后，应用才会访问 USB 配件列表。USB 配件访问由系统弹窗单独授权，您可以拒绝。应用不申请位置、通讯录、相册、摄像头权限。'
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
    body: `您可以随时断开 USB 或退出局域网连接，也可以卸载应用以停止数据处理。如有疑问，请联系 ${CONTACT_EMAIL}。`
  },
  {
    title: '7. 政策更新',
    body: '如本政策发生变更，我们会在应用内或应用市场页面同步更新。'
  }
];
