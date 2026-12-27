/**
 * Pure ArkTS state machine and independent trusted-host allow-list for
 * Mode 5 (Input Share / 键鼠共享) consent, revocation, background persistent
 * stop banner, and capability gating (PRD v2.5.0 Sections 5.1, 5.2, H02-H04).
 *
 * Strictly isomorphic to Android's InputShareConsentState.java with zero
 * HarmonyOS runtime imports so it compiles and tests offline on host CI.
 */

export enum Phase {
  IDLE = 'IDLE',
  UNSUPPORTED_COMBINATION = 'UNSUPPORTED_COMBINATION',
  PROMPTING_CONSENT = 'PROMPTING_CONSENT',
  STANDBY_READY = 'STANDBY_READY',
  ACTIVELY_CONTROLLING = 'ACTIVELY_CONTROLLING',
  REVOKED_OR_STOPPED = 'REVOKED_OR_STOPPED'
}

export enum ConsentChoice {
  DENY = 'DENY',
  ALLOW_ONCE = 'ALLOW_ONCE',
  ALLOW_ALWAYS = 'ALLOW_ALWAYS'
}

export enum StopReason {
  NONE = 'NONE',
  USER_TAPPED_STOP = 'USER_TAPPED_STOP',
  USER_REVOKED_TRUST = 'USER_REVOKED_TRUST',
  SCREEN_LOCKED = 'SCREEN_LOCKED',
  MODE_EXITED = 'MODE_EXITED',
  TRANSPORT_DISCONNECTED = 'TRANSPORT_DISCONNECTED',
  CONSENT_TIMED_OUT = 'CONSENT_TIMED_OUT',
  CONSENT_CANCELLED = 'CONSENT_CANCELLED',
  HOST_UNVERIFIED_COMBINATION = 'HOST_UNVERIFIED_COMBINATION'
}

// Exact PRD 5.2 user-facing Chinese labels.
export const SCOPE_EXPLANATION: string =
  '允许此电脑使用键盘和鼠标操控本设备上的第三方应用';
export const STOP_EXPLANATION: string =
  '退到后台仍可通过常驻状态栏或桌伴随时停止，也可在电脑端按紧急快捷键取回';

export const CHOICE_LABEL_ALLOW_ONCE: string = '仅本次允许';
export const CHOICE_LABEL_ALLOW_ALWAYS: string = '始终允许这台电脑';
export const CHOICE_LABEL_DENY: string = '拒绝控制';

export const STATUS_STANDBY_READY: string = '已就绪，按快捷键控制此平板';
export const STATUS_ACTIVELY_CONTROLLING: string = '正在被电脑控制 · 点击停止';
export const STOP_BUTTON_LABEL: string = '停止键鼠共享';

export const UNSUPPORTED_COMBINATION_EXPLANATION: string =
  '当前设备与电脑组合尚未验证支持 AOA HID 键鼠共享，已保留扩展副屏、镜像主屏、键盘与触控板、数位板四项原有模式';
export const WEAK_IDENTITY_EXPLANATION: string =
  '无法核验稳定可信电脑身份（仅有名称、序列号或临时 USB 标识），仅支持「仅本次允许」';

export const DEFAULT_PROMPT_CHOICE: ConsentChoice = ConsentChoice.ALLOW_ONCE;

export function normalizeText(raw: string): string {
  return raw.trim();
}

export function choiceLabel(choice: ConsentChoice): string {
  if (choice === ConsentChoice.ALLOW_ONCE) {
    return CHOICE_LABEL_ALLOW_ONCE;
  }
  if (choice === ConsentChoice.ALLOW_ALWAYS) {
    return CHOICE_LABEL_ALLOW_ALWAYS;
  }
  return CHOICE_LABEL_DENY;
}

/**
 * Independent trusted host allow-list strictly separate from regular pairing
 * storage and per-host mode preferences.
 *
 * Bound ONLY to a non-empty verified `hostIdentityHash`. Two hosts with the
 * exact same display name but different identity hashes never share trust.
 */
export class TrustedHostAllowList {
  private trustedDisplayNamesByHash: Map<string, string> = new Map();

  grantAlways(
    hostIdentityHash: string,
    hostDisplayName: string,
    verifiedStable: boolean
  ): boolean {
    if (!verifiedStable) {
      return false;
    }
    const hash: string = normalizeText(hostIdentityHash);
    if (hash.length === 0) {
      return false;
    }
    this.trustedDisplayNamesByHash.set(hash, normalizeText(hostDisplayName));
    return true;
  }

  isTrusted(hostIdentityHash: string, verifiedStable: boolean): boolean {
    if (!verifiedStable) {
      return false;
    }
    const hash: string = normalizeText(hostIdentityHash);
    if (hash.length === 0) {
      return false;
    }
    return this.trustedDisplayNamesByHash.has(hash);
  }

  revoke(hostIdentityHash: string): boolean {
    const hash: string = normalizeText(hostIdentityHash);
    if (hash.length === 0) {
      return false;
    }
    return this.trustedDisplayNamesByHash.delete(hash);
  }

  getHostDisplayName(hostIdentityHash: string): string {
    const hash: string = normalizeText(hostIdentityHash);
    if (hash.length === 0) {
      return '';
    }
    const name: string | undefined = this.trustedDisplayNamesByHash.get(hash);
    return name === undefined ? '' : name;
  }

  size(): number {
    return this.trustedDisplayNamesByHash.size;
  }

  clear(): void {
    this.trustedDisplayNamesByHash.clear();
  }
}

/**
 * Per-client lifecycle controller enforcing explicit consent, independent trust
 * allow-list checks, monotonic authGeneration fencing, background persistent
 * stop banner requirement, and immediate revocation/stop.
 */
export class InputShareConsentController {
  private allowList: TrustedHostAllowList;
  private phase: Phase = Phase.IDLE;
  private stopReason: StopReason = StopReason.NONE;

  private hostDisplayName: string = '';
  private hostIdentityHash: string = '';
  private hostIdentityVerifiedStable: boolean = false;
  private aoaHidVerified: boolean = false;
  private sessionGen: number = 0;

  private nextAuthGeneration: number = 0;
  private activeAuthGeneration: number = 0;

  private allowAlwaysOptionEnabled: boolean = false;
  private defaultChoice: ConsentChoice = DEFAULT_PROMPT_CHOICE;
  private lastEffectiveChoice: ConsentChoice = ConsentChoice.DENY;
  private persistedLongTerm: boolean = false;
  private trustedHostRecognized: boolean = false;
  private preservesOtherFourModesFlag: boolean = true;
  private mustSendStopControl: boolean = false;
  private appInBackground: boolean = false;

  private lastEventAtMs: number = 0;
  private promptOpenedAtMs: number = 0;
  private explanation: string = '';

  constructor(allowList: TrustedHostAllowList = new TrustedHostAllowList()) {
    this.allowList = allowList;
  }

  getAllowList(): TrustedHostAllowList {
    return this.allowList;
  }

  getPhase(): Phase {
    return this.phase;
  }

  getStopReason(): StopReason {
    return this.stopReason;
  }

  getHostDisplayName(): string {
    return this.hostDisplayName;
  }

  getHostIdentityHash(): string {
    return this.hostIdentityHash;
  }

  isHostIdentityVerifiedStable(): boolean {
    return this.hostIdentityVerifiedStable;
  }

  isAoaHidVerified(): boolean {
    return this.aoaHidVerified;
  }

  getSessionGen(): number {
    return this.sessionGen;
  }

  getAuthGeneration(): number {
    return this.activeAuthGeneration;
  }

  getIssuedAuthCount(): number {
    return this.nextAuthGeneration;
  }

  isAllowAlwaysOptionEnabled(): boolean {
    return this.allowAlwaysOptionEnabled;
  }

  getDefaultChoice(): ConsentChoice {
    return this.defaultChoice;
  }

  getLastEffectiveChoice(): ConsentChoice {
    return this.lastEffectiveChoice;
  }

  wasPersistedLongTerm(): boolean {
    return this.persistedLongTerm;
  }

  isTrustedHostRecognized(): boolean {
    return this.trustedHostRecognized;
  }

  preservesOtherFourModes(): boolean {
    return this.preservesOtherFourModesFlag;
  }

  isMustSendStopControl(): boolean {
    return this.mustSendStopControl;
  }

  isAppInBackground(): boolean {
    return this.appInBackground;
  }

  getLastEventAtMs(): number {
    return this.lastEventAtMs;
  }

  getPromptOpenedAtMs(): number {
    return this.promptOpenedAtMs;
  }

  getExplanation(): string {
    return this.explanation;
  }

  isAuthorized(): boolean {
    return (
      this.activeAuthGeneration > 0 &&
      (this.phase === Phase.STANDBY_READY || this.phase === Phase.ACTIVELY_CONTROLLING)
    );
  }

  isActivelyControlling(): boolean {
    return this.activeAuthGeneration > 0 && this.phase === Phase.ACTIVELY_CONTROLLING;
  }

  isPersistentStopBannerRequired(): boolean {
    return this.phase === Phase.STANDBY_READY || this.phase === Phase.ACTIVELY_CONTROLLING;
  }

  statusLabel(): string {
    if (this.phase === Phase.STANDBY_READY) {
      return STATUS_STANDBY_READY;
    }
    if (this.phase === Phase.ACTIVELY_CONTROLLING) {
      return STATUS_ACTIVELY_CONTROLLING;
    }
    if (this.phase === Phase.PROMPTING_CONSENT) {
      return SCOPE_EXPLANATION;
    }
    if (this.phase === Phase.UNSUPPORTED_COMBINATION) {
      return UNSUPPORTED_COMBINATION_EXPLANATION;
    }
    if (this.phase === Phase.REVOKED_OR_STOPPED) {
      return this.explanation.length === 0 ? STOP_BUTTON_LABEL : this.explanation;
    }
    return '';
  }

  requestEntry(
    hostDisplayName: string,
    hostIdentityHash: string,
    hostIdentityVerifiedStable: boolean,
    aoaHidVerified: boolean,
    sessionGen: number,
    nowMs: number
  ): Phase {
    this.hostDisplayName = normalizeText(hostDisplayName);
    this.hostIdentityHash = normalizeText(hostIdentityHash);
    this.hostIdentityVerifiedStable = hostIdentityVerifiedStable;
    this.aoaHidVerified = aoaHidVerified;
    this.sessionGen = sessionGen;
    this.lastEventAtMs = nowMs;

    // Any new entry request invalidates prior authGeneration and never auto-activates.
    this.activeAuthGeneration = 0;
    this.persistedLongTerm = false;
    this.lastEffectiveChoice = ConsentChoice.DENY;
    this.preservesOtherFourModesFlag = true;
    this.mustSendStopControl = false;

    if (!aoaHidVerified) {
      this.phase = Phase.UNSUPPORTED_COMBINATION;
      this.stopReason = StopReason.HOST_UNVERIFIED_COMBINATION;
      this.allowAlwaysOptionEnabled = false;
      this.defaultChoice = DEFAULT_PROMPT_CHOICE;
      this.trustedHostRecognized = false;
      this.explanation = UNSUPPORTED_COMBINATION_EXPLANATION;
      return this.phase;
    }

    const stableIdentity: boolean =
      hostIdentityVerifiedStable && this.hostIdentityHash.length > 0;
    this.trustedHostRecognized =
      this.allowList.isTrusted(this.hostIdentityHash, stableIdentity);
    this.phase = Phase.PROMPTING_CONSENT;
    this.stopReason = StopReason.NONE;
    this.allowAlwaysOptionEnabled = stableIdentity;
    this.defaultChoice = DEFAULT_PROMPT_CHOICE;
    this.promptOpenedAtMs = nowMs;
    this.explanation = stableIdentity ? SCOPE_EXPLANATION : WEAK_IDENTITY_EXPLANATION;
    return this.phase;
  }

  respondToPrompt(choice: ConsentChoice, nowMs: number): Phase {
    if (this.phase !== Phase.PROMPTING_CONSENT) {
      return this.phase;
    }
    this.lastEventAtMs = nowMs;

    if (choice === ConsentChoice.DENY) {
      this.activeAuthGeneration = 0;
      this.persistedLongTerm = false;
      this.lastEffectiveChoice = ConsentChoice.DENY;
      this.phase = Phase.REVOKED_OR_STOPPED;
      this.stopReason = StopReason.CONSENT_CANCELLED;
      this.mustSendStopControl = false;
      this.explanation = '已拒绝控制请求';
      return this.phase;
    }

    if (choice === ConsentChoice.ALLOW_ONCE) {
      this.nextAuthGeneration += 1;
      this.activeAuthGeneration = this.nextAuthGeneration;
      this.persistedLongTerm = false;
      this.lastEffectiveChoice = ConsentChoice.ALLOW_ONCE;
      this.phase = Phase.STANDBY_READY;
      this.stopReason = StopReason.NONE;
      this.mustSendStopControl = false;
      this.explanation = STATUS_STANDBY_READY;
      return this.phase;
    }

    // ALLOW_ALWAYS: persist ONLY when identity is verified stable and hash non-empty.
    const persisted: boolean = this.allowList.grantAlways(
      this.hostIdentityHash,
      this.hostDisplayName,
      this.hostIdentityVerifiedStable
    );
    this.nextAuthGeneration += 1;
    this.activeAuthGeneration = this.nextAuthGeneration;
    this.phase = Phase.STANDBY_READY;
    this.stopReason = StopReason.NONE;
    this.mustSendStopControl = false;
    if (persisted) {
      this.persistedLongTerm = true;
      this.trustedHostRecognized = true;
      this.lastEffectiveChoice = ConsentChoice.ALLOW_ALWAYS;
      this.explanation = STATUS_STANDBY_READY;
    } else {
      // Safe downgrade to ALLOW_ONCE for unverified/weak host identity.
      this.persistedLongTerm = false;
      this.trustedHostRecognized = false;
      this.lastEffectiveChoice = ConsentChoice.ALLOW_ONCE;
      this.explanation = WEAK_IDENTITY_EXPLANATION;
    }
    return this.phase;
  }

  onPromptTimeout(nowMs: number): Phase {
    if (this.phase !== Phase.PROMPTING_CONSENT) {
      return this.phase;
    }
    this.lastEventAtMs = nowMs;
    this.activeAuthGeneration = 0;
    this.persistedLongTerm = false;
    this.lastEffectiveChoice = ConsentChoice.DENY;
    this.phase = Phase.REVOKED_OR_STOPPED;
    this.stopReason = StopReason.CONSENT_TIMED_OUT;
    this.mustSendStopControl = false;
    this.explanation = '授权请求已超时，未授予控制权';
    return this.phase;
  }

  onPromptDismissed(): Phase {
    if (this.phase !== Phase.PROMPTING_CONSENT) {
      return this.phase;
    }
    this.activeAuthGeneration = 0;
    this.persistedLongTerm = false;
    this.lastEffectiveChoice = ConsentChoice.DENY;
    this.phase = Phase.REVOKED_OR_STOPPED;
    this.stopReason = StopReason.CONSENT_CANCELLED;
    this.mustSendStopControl = false;
    this.explanation = '已取消授权请求，未授予控制权';
    return this.phase;
  }

  onHostFocusEntered(authGeneration: number): boolean {
    if (this.phase !== Phase.STANDBY_READY && this.phase !== Phase.ACTIVELY_CONTROLLING) {
      return false;
    }
    if (authGeneration <= 0 || authGeneration !== this.activeAuthGeneration) {
      return false;
    }
    this.phase = Phase.ACTIVELY_CONTROLLING;
    this.explanation = STATUS_ACTIVELY_CONTROLLING;
    return true;
  }

  onHostFocusLeft(authGeneration: number): boolean {
    if (this.phase !== Phase.STANDBY_READY && this.phase !== Phase.ACTIVELY_CONTROLLING) {
      return false;
    }
    if (authGeneration <= 0 || authGeneration !== this.activeAuthGeneration) {
      return false;
    }
    this.phase = Phase.STANDBY_READY;
    this.explanation = STATUS_STANDBY_READY;
    return true;
  }

  onUserTapStop(): void {
    this.invalidateAndStop(StopReason.USER_TAPPED_STOP, '已停止键鼠共享，控制权已归还电脑');
  }

  onRevokeHost(targetHostIdentityHash: string): boolean {
    const hash: string = normalizeText(targetHostIdentityHash);
    const removed: boolean = this.allowList.revoke(hash);
    const matchesCurrent: boolean =
      hash.length > 0 && hash === this.hostIdentityHash;
    if (matchesCurrent) {
      this.trustedHostRecognized = false;
      this.invalidateAndStop(
        StopReason.USER_REVOKED_TRUST,
        '已撤销该电脑的长期授权并停止键鼠共享'
      );
    }
    return removed || matchesCurrent;
  }

  onScreenLocked(): void {
    this.invalidateAndStop(StopReason.SCREEN_LOCKED, '屏幕已锁定，已立即停止键鼠共享');
  }

  onExitMode(): void {
    this.invalidateAndStop(StopReason.MODE_EXITED, '已退出键鼠共享模式');
  }

  onTransportDisconnected(): void {
    this.invalidateAndStop(StopReason.TRANSPORT_DISCONNECTED, '连接已断开，键鼠共享已自动失效');
  }

  onAppMovedToBackground(): void {
    this.appInBackground = true;
  }

  onAppReturnedToForeground(): void {
    this.appInBackground = false;
  }

  acknowledgeStopControlSent(): void {
    this.mustSendStopControl = false;
  }

  private invalidateAndStop(reason: StopReason, reasonText: string): void {
    this.activeAuthGeneration = 0;
    this.persistedLongTerm = false;
    this.phase = Phase.REVOKED_OR_STOPPED;
    this.stopReason = reason;
    this.mustSendStopControl = true;
    this.explanation = reasonText;
  }
}
