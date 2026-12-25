/**
 * Pure ArkTS policy and one-shot per-session state machine for user-selectable
 * default mode after connecting to a DeskMate host.
 *
 * Strictly isomorphic to Android's DefaultConnectModePolicy.java.
 */

export const DEFAULT_CONNECT_MODE_STAY_HOME: string = 'stay_home';
export const DEFAULT_CONNECT_MODE_EXTEND_DISPLAY: string = 'extend_display';
export const DEFAULT_CONNECT_MODE_MIRROR_DISPLAY: string = 'mirror_display';
export const DEFAULT_CONNECT_MODE_KEYBOARD_TRACKPAD: string = 'keyboard_trackpad';
export const DEFAULT_CONNECT_MODE_DRAWING_TABLET: string = 'drawing_tablet';
export const DEFAULT_CONNECT_MODE_RESTORE_LAST: string = 'restore_last';

export const DEFAULT_CONNECT_NOTICE_MIRROR_UNSUPPORTED: string =
  '当前电脑端不支持镜像主屏，已停留在首页';
export const DEFAULT_CONNECT_NOTICE_DRAWING_TABLET_PHONE_UNSUPPORTED: string =
  '当前设备为手机形态，不支持数位板模式，已停留在首页';
export const DEFAULT_CONNECT_NOTICE_DRAWING_TABLET_HOST_UNSUPPORTED: string =
  '当前电脑端不支持数位板模式，已停留在首页';

export interface DefaultConnectModeOption {
  value: string;
  title: string;
  subtitle: string;
}

export type DefaultConnectModeAction = 'none' | 'enter_mode' | 'stay_home_with_notice';

export interface DefaultConnectModeDecision {
  action: DefaultConnectModeAction;
  targetWorkMode: string;
  noticeMessage: string;
}

export const DEFAULT_CONNECT_MODE_OPTIONS: Array<DefaultConnectModeOption> = [
  {
    value: DEFAULT_CONNECT_MODE_STAY_HOME,
    title: '停留在首页',
    subtitle: '连接后停留在首页，手动选择模式'
  },
  {
    value: DEFAULT_CONNECT_MODE_EXTEND_DISPLAY,
    title: '扩展副屏',
    subtitle: '连接后自动进入扩展副屏'
  },
  {
    value: DEFAULT_CONNECT_MODE_MIRROR_DISPLAY,
    title: '镜像主屏',
    subtitle: '连接后自动进入镜像主屏'
  },
  {
    value: DEFAULT_CONNECT_MODE_KEYBOARD_TRACKPAD,
    title: '键盘与触控板',
    subtitle: '连接后自动进入键盘与触控板'
  },
  {
    value: DEFAULT_CONNECT_MODE_DRAWING_TABLET,
    title: '数位板',
    subtitle: '连接后自动进入数位板'
  },
  {
    value: DEFAULT_CONNECT_MODE_RESTORE_LAST,
    title: '恢复上次模式',
    subtitle: '自动进入上一次实际进入过的工作模式；若尚无有效记录则停留在首页'
  }
];

export function normalizeDefaultConnectModePreference(raw: string): string {
  const trimmed: string = raw.trim();
  if (trimmed === 'last_used') {
    return DEFAULT_CONNECT_MODE_RESTORE_LAST;
  }
  for (let i = 0; i < DEFAULT_CONNECT_MODE_OPTIONS.length; i++) {
    if (DEFAULT_CONNECT_MODE_OPTIONS[i].value === trimmed) {
      return DEFAULT_CONNECT_MODE_OPTIONS[i].value;
    }
  }
  return DEFAULT_CONNECT_MODE_STAY_HOME;
}

export function normalizeLastWorkMode(raw: string): string {
  const trimmed: string = raw.trim();
  if (
    trimmed === DEFAULT_CONNECT_MODE_EXTEND_DISPLAY ||
    trimmed === DEFAULT_CONNECT_MODE_MIRROR_DISPLAY ||
    trimmed === DEFAULT_CONNECT_MODE_KEYBOARD_TRACKPAD ||
    trimmed === DEFAULT_CONNECT_MODE_DRAWING_TABLET
  ) {
    return trimmed;
  }
  return '';
}

export function findDefaultConnectModeOption(raw: string): DefaultConnectModeOption {
  const normalized: string = normalizeDefaultConnectModePreference(raw);
  for (let i = 0; i < DEFAULT_CONNECT_MODE_OPTIONS.length; i++) {
    if (DEFAULT_CONNECT_MODE_OPTIONS[i].value === normalized) {
      return DEFAULT_CONNECT_MODE_OPTIONS[i];
    }
  }
  return DEFAULT_CONNECT_MODE_OPTIONS[0];
}

export function defaultConnectModeWorkModeTitle(rawWorkMode: string): string {
  const normalized: string = normalizeLastWorkMode(rawWorkMode);
  if (normalized.length === 0) {
    return '';
  }
  return findDefaultConnectModeOption(normalized).title;
}

export function defaultConnectModeSummaryText(
  rawPreference: string,
  rawLastWorkMode: string
): string {
  const opt: DefaultConnectModeOption = findDefaultConnectModeOption(rawPreference);
  if (opt.value === DEFAULT_CONNECT_MODE_RESTORE_LAST) {
    const lastTitle: string = defaultConnectModeWorkModeTitle(rawLastWorkMode);
    if (lastTitle.length > 0) {
      return `恢复上次模式 · 当前记忆：${lastTitle}`;
    }
    return '恢复上次模式 · 暂无记录，将停留在首页';
  }
  return opt.subtitle;
}

export function diagnosticDefaultConnectModeLabel(rawPreference: string): string {
  const opt: DefaultConnectModeOption = findDefaultConnectModeOption(rawPreference);
  return `${opt.title} (${opt.value})`;
}

export function diagnosticLastWorkModeLabel(rawLastWorkMode: string): string {
  const normalized: string = normalizeLastWorkMode(rawLastWorkMode);
  if (normalized.length === 0) {
    return '暂无记录';
  }
  return `${defaultConnectModeWorkModeTitle(normalized)} (${normalized})`;
}

export class DefaultConnectModeSessionController {
  private wasConnectedFlag: boolean = false;
  private autoEnterConsumedForSessionFlag: boolean = false;

  wasConnected(): boolean {
    return this.wasConnectedFlag;
  }

  isAutoEnterConsumedForSession(): boolean {
    return this.autoEnterConsumedForSessionFlag;
  }

  resetSession(): void {
    this.wasConnectedFlag = false;
    this.autoEnterConsumedForSessionFlag = false;
  }

  markActiveSessionConsumed(): void {
    this.wasConnectedFlag = true;
    this.autoEnterConsumedForSessionFlag = true;
  }

  markConsumedForCurrentSession(): void {
    this.markActiveSessionConsumed();
  }

  evaluate(
    connected: boolean,
    sessionReady: boolean,
    frameReady: boolean,
    isOnHomePage: boolean,
    rawPreference: string,
    rawLastWorkMode: string,
    hostSupportsMirrorDisplay: boolean,
    hostSupportsStylusPen: boolean,
    isPhone: boolean
  ): DefaultConnectModeDecision {
    if (!connected) {
      this.wasConnectedFlag = false;
      this.autoEnterConsumedForSessionFlag = false;
      return { action: 'none', targetWorkMode: '', noticeMessage: '' };
    }

    this.wasConnectedFlag = true;
    if (this.autoEnterConsumedForSessionFlag) {
      return { action: 'none', targetWorkMode: '', noticeMessage: '' };
    }

    if (!sessionReady) {
      return { action: 'none', targetWorkMode: '', noticeMessage: '' };
    }

    if (!isOnHomePage) {
      this.autoEnterConsumedForSessionFlag = true;
      return { action: 'none', targetWorkMode: '', noticeMessage: '' };
    }

    const pref: string = normalizeDefaultConnectModePreference(rawPreference);
    if (pref === DEFAULT_CONNECT_MODE_STAY_HOME) {
      this.autoEnterConsumedForSessionFlag = true;
      return { action: 'none', targetWorkMode: '', noticeMessage: '' };
    }

    const target: string =
      pref === DEFAULT_CONNECT_MODE_RESTORE_LAST ? normalizeLastWorkMode(rawLastWorkMode) : pref;
    if (target.length === 0) {
      this.autoEnterConsumedForSessionFlag = true;
      return { action: 'none', targetWorkMode: '', noticeMessage: '' };
    }

    if (target === DEFAULT_CONNECT_MODE_MIRROR_DISPLAY && !hostSupportsMirrorDisplay) {
      this.autoEnterConsumedForSessionFlag = true;
      return {
        action: 'stay_home_with_notice',
        targetWorkMode: '',
        noticeMessage: DEFAULT_CONNECT_NOTICE_MIRROR_UNSUPPORTED
      };
    }

    if (target === DEFAULT_CONNECT_MODE_DRAWING_TABLET) {
      if (isPhone) {
        this.autoEnterConsumedForSessionFlag = true;
        return {
          action: 'stay_home_with_notice',
          targetWorkMode: '',
          noticeMessage: DEFAULT_CONNECT_NOTICE_DRAWING_TABLET_PHONE_UNSUPPORTED
        };
      }
      if (!hostSupportsStylusPen) {
        this.autoEnterConsumedForSessionFlag = true;
        return {
          action: 'stay_home_with_notice',
          targetWorkMode: '',
          noticeMessage: DEFAULT_CONNECT_NOTICE_DRAWING_TABLET_HOST_UNSUPPORTED
        };
      }
    }

    if (target === DEFAULT_CONNECT_MODE_EXTEND_DISPLAY && !frameReady) {
      return { action: 'none', targetWorkMode: '', noticeMessage: '' };
    }

    this.autoEnterConsumedForSessionFlag = true;
    return { action: 'enter_mode', targetWorkMode: target, noticeMessage: '' };
  }
}
