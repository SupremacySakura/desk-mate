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
export const DEFAULT_CONNECT_MODE_INPUT_SHARE: string = 'input_share';
/**
 * Layout alias inside Keyboard & Trackpad (NOT a 6th work mode).
 */
export const DEFAULT_CONNECT_MODE_VIBE_CODING: string = 'vibe_coding';
export const DEFAULT_CONNECT_MODE_RESTORE_LAST: string = 'restore_last';

export const DEFAULT_CONNECT_NOTICE_MIRROR_UNSUPPORTED: string =
  '当前电脑端不支持镜像主屏，已停留在首页';
export const DEFAULT_CONNECT_NOTICE_DRAWING_TABLET_PHONE_UNSUPPORTED: string =
  '当前设备为手机形态，不支持数位板模式，已停留在首页';
export const DEFAULT_CONNECT_NOTICE_DRAWING_TABLET_HOST_UNSUPPORTED: string =
  '当前电脑端不支持数位板模式，已停留在首页';
export const DEFAULT_CONNECT_NOTICE_INPUT_SHARE_REQUIRES_CONSENT: string =
  '键鼠共享需要独立授权与验证后才能进入，已停留在首页';
export const DEFAULT_CONNECT_NOTICE_INPUT_SHARE_RESTART_REVIEW: string =
  '应用重启后不会自动恢复键鼠共享，请确认后重新授权进入';
export const DEFAULT_CONNECT_NOTICE_VIBE_RESTART_REVIEW: string =
  '应用重启后不会自动恢复录音或锁定对讲，请确认后继续进入 Vibe 布局';
export const DEFAULT_CONNECT_NOTICE_RESTART_PENDING_REVIEW: string =
  '应用重启后已保留待继续任务，请确认后再进入';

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
  openVibeLayout?: boolean;
  resumeRecording?: boolean;
  resumePttLock?: boolean;
  resumePendingSend?: boolean;
  requiresReview?: boolean;
}

export interface RestartRecoveryState {
  pendingIntent: PendingTaskIntent;
  reviewRequired: boolean;
  autoEnterAllowed: boolean;
  openVibeLayout: boolean;
  resumeRecording: boolean;
  resumePttLock: boolean;
  resumePendingSend: boolean;
  noticeMessage: string;
}

export class PendingTaskIntent {
  readonly hostId: string;
  readonly targetMode: string;
  readonly transportPreference: string;
  readonly explicitUserClick: boolean;
  readonly createdBeforeRestart: boolean;

  constructor(
    hostId: string,
    targetMode: string,
    transportPreference: string,
    explicitUserClick: boolean,
    createdBeforeRestart: boolean
  ) {
    this.hostId = normalizeHostId(hostId);
    this.targetMode = targetMode.trim();
    this.transportPreference = transportPreference.trim();
    this.explicitUserClick = explicitUserClick;
    this.createdBeforeRestart = createdBeforeRestart;
  }

  markCreatedBeforeRestart(): PendingTaskIntent {
    return new PendingTaskIntent(
      this.hostId,
      this.targetMode,
      this.transportPreference,
      this.explicitUserClick,
      true
    );
  }

  isVibeCodingLayout(): boolean {
    return isVibeCodingAlias(this.targetMode);
  }

  resolvedWorkMode(): string {
    return normalizeLastWorkMode(this.targetMode);
  }

  isSensitiveInput(): boolean {
    return this.resolvedWorkMode() === DEFAULT_CONNECT_MODE_INPUT_SHARE;
  }

  matchesHost(currentHostId: string): boolean {
    const normalizedCurrent: string = normalizeHostId(currentHostId);
    return this.hostId.length > 0 && this.hostId === normalizedCurrent;
  }

  consumeAfterRestart(): RestartRecoveryState {
    const resolved: string = this.resolvedWorkMode();
    const vibe: boolean = this.isVibeCodingLayout();
    if (this.createdBeforeRestart) {
      let notice: string = DEFAULT_CONNECT_NOTICE_RESTART_PENDING_REVIEW;
      if (this.isSensitiveInput()) {
        notice = DEFAULT_CONNECT_NOTICE_INPUT_SHARE_RESTART_REVIEW;
      } else if (vibe) {
        notice = DEFAULT_CONNECT_NOTICE_VIBE_RESTART_REVIEW;
      }
      const reviewMode: string =
        resolved.length === 0
          ? this.targetMode
          : vibe
            ? DEFAULT_CONNECT_MODE_VIBE_CODING
            : resolved;
      const reviewable: PendingTaskIntent = new PendingTaskIntent(
        this.hostId,
        reviewMode,
        this.transportPreference,
        false,
        true
      );
      return {
        pendingIntent: reviewable,
        reviewRequired: true,
        autoEnterAllowed: false,
        openVibeLayout: vibe,
        resumeRecording: false,
        resumePttLock: false,
        resumePendingSend: false,
        noticeMessage: notice
      };
    }
    return {
      pendingIntent: this,
      reviewRequired: false,
      autoEnterAllowed: resolved.length > 0,
      openVibeLayout: vibe,
      resumeRecording: false,
      resumePttLock: false,
      resumePendingSend: false,
      noticeMessage: ''
    };
  }
}

interface HostModeEntry {
  defaultPreference: string;
  lastSuccessfulWorkMode: string;
  lastWasVibeLayout: boolean;
}

export class PerHostModeMemory {
  private entries: Map<string, HostModeEntry> = new Map();

  private getOrCreate(normalizedHostId: string): HostModeEntry {
    const existing: HostModeEntry | undefined = this.entries.get(normalizedHostId);
    if (existing !== undefined) {
      return existing;
    }
    const created: HostModeEntry = {
      defaultPreference: '',
      lastSuccessfulWorkMode: '',
      lastWasVibeLayout: false
    };
    this.entries.set(normalizedHostId, created);
    return created;
  }

  setHostDefaultPreference(hostId: string, rawPref: string): void {
    const id: string = normalizeHostId(hostId);
    if (id.length === 0) {
      return;
    }
    const entry: HostModeEntry = this.getOrCreate(id);
    entry.defaultPreference = normalizeDefaultConnectModePreference(rawPref);
  }

  getHostDefaultPreference(hostId: string, fallbackGlobalPref: string): string {
    const fallback: string = normalizeDefaultConnectModePreference(fallbackGlobalPref);
    const id: string = normalizeHostId(hostId);
    if (id.length === 0) {
      return fallback;
    }
    const entry: HostModeEntry | undefined = this.entries.get(id);
    if (entry === undefined || entry.defaultPreference.length === 0) {
      return fallback;
    }
    return entry.defaultPreference;
  }

  recordModeOutcome(hostId: string, rawWorkMode: string, succeeded: boolean): boolean {
    if (!succeeded) {
      return false;
    }
    const id: string = normalizeHostId(hostId);
    if (id.length === 0) {
      return false;
    }
    const isVibe: boolean = isVibeCodingAlias(rawWorkMode);
    const normalized: string = normalizeLastWorkMode(rawWorkMode);
    if (normalized.length === 0) {
      return false;
    }
    const entry: HostModeEntry = this.getOrCreate(id);
    entry.lastSuccessfulWorkMode = normalized;
    entry.lastWasVibeLayout = isVibe;
    return true;
  }

  getLastSuccessfulWorkMode(hostId: string): string {
    const id: string = normalizeHostId(hostId);
    if (id.length === 0) {
      return '';
    }
    const entry: HostModeEntry | undefined = this.entries.get(id);
    return entry === undefined ? '' : entry.lastSuccessfulWorkMode;
  }

  wasLastModeVibeLayout(hostId: string): boolean {
    const id: string = normalizeHostId(hostId);
    if (id.length === 0) {
      return false;
    }
    const entry: HostModeEntry | undefined = this.entries.get(id);
    return entry !== undefined && entry.lastWasVibeLayout;
  }

  removeHost(hostId: string): boolean {
    const id: string = normalizeHostId(hostId);
    if (id.length === 0) {
      return false;
    }
    return this.entries.delete(id);
  }

  size(): number {
    return this.entries.size;
  }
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

const INPUT_SHARE_OPTION: DefaultConnectModeOption = {
  value: DEFAULT_CONNECT_MODE_INPUT_SHARE,
  title: '键鼠共享',
  subtitle: '用电脑键鼠操控本设备原生应用（需独立授权与验证）'
};

export function normalizeHostId(rawHostId: string): string {
  return rawHostId.trim();
}

export function isVibeCodingAlias(raw: string): boolean {
  return raw.trim() === DEFAULT_CONNECT_MODE_VIBE_CODING;
}

export function isWorkMode(raw: string): boolean {
  const trimmed: string = raw.trim();
  return (
    trimmed === DEFAULT_CONNECT_MODE_EXTEND_DISPLAY ||
    trimmed === DEFAULT_CONNECT_MODE_MIRROR_DISPLAY ||
    trimmed === DEFAULT_CONNECT_MODE_KEYBOARD_TRACKPAD ||
    trimmed === DEFAULT_CONNECT_MODE_DRAWING_TABLET ||
    trimmed === DEFAULT_CONNECT_MODE_INPUT_SHARE
  );
}

export function normalizeDefaultConnectModePreference(raw: string): string {
  const trimmed: string = raw.trim();
  if (trimmed === 'last_used') {
    return DEFAULT_CONNECT_MODE_RESTORE_LAST;
  }
  if (trimmed === DEFAULT_CONNECT_MODE_INPUT_SHARE) {
    return DEFAULT_CONNECT_MODE_INPUT_SHARE;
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
  if (trimmed === DEFAULT_CONNECT_MODE_VIBE_CODING) {
    return DEFAULT_CONNECT_MODE_KEYBOARD_TRACKPAD;
  }
  if (isWorkMode(trimmed)) {
    return trimmed;
  }
  return '';
}

export function findDefaultConnectModeOption(raw: string): DefaultConnectModeOption {
  const normalized: string = normalizeDefaultConnectModePreference(raw);
  if (normalized === DEFAULT_CONNECT_MODE_INPUT_SHARE) {
    return INPUT_SHARE_OPTION;
  }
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

export function recommendedQuickAction(isPhone: boolean, rawLastSuccessfulMode: string): string {
  if (isPhone) {
    return '';
  }
  const last: string = normalizeLastWorkMode(rawLastSuccessfulMode);
  return last.length === 0 ? DEFAULT_CONNECT_MODE_EXTEND_DISPLAY : last;
}

export function recommendedQuickActionTitle(
  isPhone: boolean,
  rawLastSuccessfulMode: string
): string {
  return defaultConnectModeWorkModeTitle(recommendedQuickAction(isPhone, rawLastSuccessfulMode));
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

function makeDecision(
  action: DefaultConnectModeAction,
  targetWorkMode: string,
  noticeMessage: string,
  openVibeLayout: boolean = false,
  requiresReview: boolean = false
): DefaultConnectModeDecision {
  return {
    action,
    targetWorkMode,
    noticeMessage,
    openVibeLayout,
    resumeRecording: false,
    resumePttLock: false,
    resumePendingSend: false,
    requiresReview
  };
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
    isPhone: boolean,
    inputShareConsentGranted: boolean = false,
    inputShareAoaHidVerified: boolean = false,
    lastWasVibeLayout: boolean = false,
    pendingIntent: PendingTaskIntent | null = null,
    currentHostId: string = ''
  ): DefaultConnectModeDecision {
    if (!connected) {
      this.wasConnectedFlag = false;
      this.autoEnterConsumedForSessionFlag = false;
      return makeDecision('none', '', '');
    }

    this.wasConnectedFlag = true;

    const intentMatchesHost: boolean =
      pendingIntent !== null &&
      (pendingIntent.hostId.length === 0 || pendingIntent.matchesHost(currentHostId));
    const hasExplicitClick: boolean =
      intentMatchesHost && pendingIntent !== null && pendingIntent.explicitUserClick;

    if (intentMatchesHost && pendingIntent !== null && pendingIntent.createdBeforeRestart) {
      if (!sessionReady) {
        return makeDecision('none', '', '');
      }
      const recovery: RestartRecoveryState = pendingIntent.consumeAfterRestart();
      this.autoEnterConsumedForSessionFlag = true;
      return makeDecision(
        'stay_home_with_notice',
        recovery.pendingIntent.resolvedWorkMode(),
        recovery.noticeMessage,
        recovery.openVibeLayout,
        true
      );
    }

    let target: string = '';
    let wantVibe: boolean = false;
    if (hasExplicitClick && pendingIntent !== null) {
      if (!sessionReady) {
        return makeDecision('none', '', '');
      }
      target = pendingIntent.resolvedWorkMode();
      wantVibe = pendingIntent.isVibeCodingLayout();
      if (target.length === 0) {
        return makeDecision('none', '', '');
      }
    } else {
      if (this.autoEnterConsumedForSessionFlag) {
        return makeDecision('none', '', '');
      }

      if (!sessionReady) {
        return makeDecision('none', '', '');
      }

      if (!isOnHomePage) {
        this.autoEnterConsumedForSessionFlag = true;
        return makeDecision('none', '', '');
      }

      const pref: string = normalizeDefaultConnectModePreference(rawPreference);
      if (pref === DEFAULT_CONNECT_MODE_STAY_HOME) {
        this.autoEnterConsumedForSessionFlag = true;
        return makeDecision('none', '', '');
      }

      if (pref === DEFAULT_CONNECT_MODE_RESTORE_LAST) {
        wantVibe = lastWasVibeLayout || isVibeCodingAlias(rawLastWorkMode);
        const normalizedLast: string = normalizeLastWorkMode(rawLastWorkMode);
        target =
          wantVibe && normalizedLast.length === 0
            ? DEFAULT_CONNECT_MODE_KEYBOARD_TRACKPAD
            : normalizedLast;
      } else {
        wantVibe = false;
        target = pref;
      }
      if (target.length === 0) {
        this.autoEnterConsumedForSessionFlag = true;
        return makeDecision('none', '', '');
      }
    }

    if (target === DEFAULT_CONNECT_MODE_MIRROR_DISPLAY && !hostSupportsMirrorDisplay) {
      this.autoEnterConsumedForSessionFlag = true;
      return makeDecision('stay_home_with_notice', '', DEFAULT_CONNECT_NOTICE_MIRROR_UNSUPPORTED);
    }

    if (target === DEFAULT_CONNECT_MODE_DRAWING_TABLET) {
      if (isPhone) {
        this.autoEnterConsumedForSessionFlag = true;
        return makeDecision(
          'stay_home_with_notice',
          '',
          DEFAULT_CONNECT_NOTICE_DRAWING_TABLET_PHONE_UNSUPPORTED
        );
      }
      if (!hostSupportsStylusPen) {
        this.autoEnterConsumedForSessionFlag = true;
        return makeDecision(
          'stay_home_with_notice',
          '',
          DEFAULT_CONNECT_NOTICE_DRAWING_TABLET_HOST_UNSUPPORTED
        );
      }
    }

    if (target === DEFAULT_CONNECT_MODE_INPUT_SHARE) {
      if (!hasExplicitClick || !inputShareConsentGranted || !inputShareAoaHidVerified) {
        this.autoEnterConsumedForSessionFlag = true;
        return makeDecision(
          'stay_home_with_notice',
          '',
          DEFAULT_CONNECT_NOTICE_INPUT_SHARE_REQUIRES_CONSENT
        );
      }
    }

    if (target === DEFAULT_CONNECT_MODE_EXTEND_DISPLAY && !frameReady) {
      return makeDecision('none', '', '');
    }

    this.autoEnterConsumedForSessionFlag = true;
    if (target === DEFAULT_CONNECT_MODE_KEYBOARD_TRACKPAD && wantVibe) {
      return makeDecision('enter_mode', DEFAULT_CONNECT_MODE_KEYBOARD_TRACKPAD, '', true, false);
    }
    return makeDecision('enter_mode', target, '', false, false);
  }
}
