import {
  diagnosticDefaultConnectModeLabel,
  diagnosticLastWorkModeLabel
} from './DefaultConnectModePolicy';

export type ClientFaultKind =
  | 'none'
  | 'device_auth_pending'
  | 'cable_or_host_unready'
  | 'port_occupied_or_busy'
  | 'windows_winusb'
  | 'suspected_non_aoa'
  | 'host_sleep_recovery';

export interface ClientDiagnosticSignals {
  linkState: string;
  linkMessage: string;
  frameReady: boolean;
  disconnected: boolean;
  peerDisconnected: boolean;
  userDisconnected: boolean;
  sessionStage: string;
  engineFailure: string;
  engineError: string;
  authorizingElapsedMs: number;
  searchingElapsedMs: number;
  isPhone: boolean;
  hostLabel: string;
  activeCodec: string;
  activeResolution: string;
  fps: number;
  bitrateMbps: number;
  linkRttMs: number;
  decodeAvgMs: number;
  appVersionName: string;
  deviceModel: string;
  defaultConnectMode: string;
  lastWorkMode: string;
}

export interface ClientFaultAttribution {
  kind: ClientFaultKind;
  isWarning: boolean;
  badgeText: string;
  title: string;
  detail: string;
}

export function classifyClientConnectionFault(
  signals: ClientDiagnosticSignals
): ClientFaultAttribution {
  if (signals.frameReady || signals.sessionStage === 'streaming') {
    return {
      kind: 'none',
      isWarning: false,
      badgeText: '',
      title: '',
      detail: ''
    };
  }

  const msgLower: string = signals.linkMessage.toLowerCase();
  const failLower: string = signals.engineFailure.toLowerCase();
  const errLower: string = signals.engineError.toLowerCase();

  if (
    signals.disconnected &&
    (failLower === 'system_sleep' ||
      msgLower.includes('system_sleep') ||
      errLower.includes('system_sleep'))
  ) {
    return {
      kind: 'host_sleep_recovery',
      isWarning: false,
      badgeText: '主机休眠',
      title: '电脑已进入休眠或锁屏',
      detail: '电脑唤醒后将自动重连并恢复画面，无需拔插 USB 数据线。'
    };
  }

  if (signals.linkState === 'error') {
    if (msgLower.includes('permission') || msgLower.includes('授权')) {
      return {
        kind: 'device_auth_pending',
        isWarning: true,
        badgeText: '待授权',
        title: '需要 USB 配件授权',
        detail: '请点按「重试连接」，并在系统提示弹窗中勾选允许访问 USB 配件。'
      };
    }
    if (msgLower.includes('busy') || msgLower.includes('claim') || msgLower.includes('occupied')) {
      return {
        kind: 'port_occupied_or_busy',
        isWarning: true,
        badgeText: '端口占用',
        title: 'USB 配件接口暂时被占用',
        detail:
          '请检查电脑端是否有 hdc、adb 或手机助手占用 USB 通道，关闭冲突进程后重试；Windows 端请确认已绑定 WinUSB。'
      };
    }
    return {
      kind: 'cable_or_host_unready',
      isWarning: true,
      badgeText: '连接异常',
      title: '暂未建立 USB 扩展连接',
      detail:
        '请确认电脑端已启动「桌伴副屏」（Windows 若提示缺驱动请一键绑定 WinUSB），并使用支持数据传输的 USB 数据线重试。'
    };
  }

  if (signals.linkState === 'authorizing') {
    if (signals.authorizingElapsedMs >= 8000) {
      const sec: number = Math.floor(signals.authorizingElapsedMs / 1000);
      return {
        kind: 'device_auth_pending',
        isWarning: true,
        badgeText: '待授权',
        title: '请在系统弹窗中点击「允许访问」',
        detail:
          `已等待 USB 配件权限确认 ${sec} 秒；请确认解锁设备并在系统授权框中点击「允许」。`
      };
    }
    return {
      kind: 'device_auth_pending',
      isWarning: false,
      badgeText: '待授权',
      title: '正在等待 USB 配件授权',
      detail: '请在系统提示弹窗中点击允许，建立高速 USB 配件通信通道。'
    };
  }

  if (signals.disconnected) {
    if (signals.userDisconnected) {
      return {
        kind: 'none',
        isWarning: false,
        badgeText: '已断开',
        title: '连接已断开',
        detail: '已手动断开 USB 会话。无需拔插数据线，点击「重新连接」即可恢复。'
      };
    }
    if (signals.peerDisconnected) {
      return {
        kind: 'none',
        isWarning: false,
        badgeText: '已断开',
        title: '连接已断开',
        detail: '电脑端已主动断开连接。无需拔插数据线，点击「重新连接」即可直接恢复。'
      };
    }
    if (failLower === 'hello_timeout' || errLower.includes('hello')) {
      return {
        kind: 'device_auth_pending',
        isWarning: true,
        badgeText: '握手超时',
        title: '桌面端握手响应超时',
        detail:
          'USB 配件已连接但尚未收到电脑端响应。请确认电脑端「桌伴副屏」处于监听状态；Windows 若持续卡住，请排查 adb/hdc 占用或绑定 WinUSB。'
      };
    }
    return {
      kind: 'cable_or_host_unready',
      isWarning: true,
      badgeText: '连接中断',
      title: '有线投屏会话已中断',
      detail:
        '与电脑端的 USB 会话意外中断（如电脑休眠、拔线或进程占用）。请检查线缆或点击「重新连接」恢复。'
    };
  }

  if (signals.linkState === 'searching' && signals.searchingElapsedMs >= 6000) {
    const sec: number = Math.floor(signals.searchingElapsedMs / 1000);
    return {
      kind: 'cable_or_host_unready',
      isWarning: false,
      badgeText: '待就绪',
      title: '暂未检测到电脑端数据通道',
      detail:
        `已等待 ${sec} 秒仍未收到桌面端握手。请确认：① 电脑端「桌伴副屏」已启动；② 使用非仅充电的 USB 数据线；③ 未被 hdc / adb / 手机助手独占接口（Windows 需绑定 WinUSB）。`
    };
  }

  return {
    kind: 'none',
    isWarning: false,
    badgeText: '',
    title: '',
    detail: ''
  };
}

export function buildClientDiagnosticSummary(
  signals: ClientDiagnosticSignals,
  attribution: ClientFaultAttribution
): string {
  const lines: Array<string> = [
    '[DeskMate HarmonyOS Client Diagnostics]',
    `App: DeskMate v${signals.appVersionName} (${signals.deviceModel || 'HarmonyOS'})`,
    `FaultKind: ${attribution.kind}${attribution.title.length > 0 ? ' · ' + attribution.title : ''}`,
    `LinkState: ${signals.linkState} (${signals.linkMessage})`,
    `SessionStage: ${signals.sessionStage || 'none'}, FrameReady: ${signals.frameReady}`,
    `Host: ${signals.hostLabel}`,
    `Stream: codec=${signals.activeCodec || 'none'}, res=${signals.activeResolution || 'none'}, fps=${signals.fps}, bitrate=${signals.bitrateMbps.toFixed(1)}Mbps`,
    `Latency: usbRtt=${signals.linkRttMs >= 0 ? signals.linkRttMs.toFixed(1) + 'ms' : '--'}, decode=${signals.decodeAvgMs >= 0 ? signals.decodeAvgMs.toFixed(2) + 'ms' : '--'}`,
    `AuthorizingElapsedMs: ${signals.authorizingElapsedMs}, SearchingElapsedMs: ${signals.searchingElapsedMs}`,
    `DefaultConnectMode: ${diagnosticDefaultConnectModeLabel(signals.defaultConnectMode)}, LastWorkMode: ${diagnosticLastWorkModeLabel(signals.lastWorkMode)}`,
    `Failure: ${signals.engineFailure || 'none'}`,
    `Error: ${signals.engineError || 'none'}`
  ];
  return lines.join('\n');
}
