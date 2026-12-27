/**
 * Pure ArkTS mobile workspace model implementing DeskMate v2.5.0 PRD Tasks:
 * - T16: Merged Home Computer Card, 6 Home States, Multi-Host Switch Impact & Return-to-Origin
 * - T17: Phone vs Tablet Default Mode Order, Custom Reorder & Reset
 * - T21: Unified 5 Work Mode Dictionary & Legacy Search Aliases
 * - T22: 6 Canonical Settings Groups, Item-Level Search & Legacy Entry Mapping
 * - T30: Streamlined Full-Screen HUD Config & Mandatory Non-Hideable Safety Badges
 * - T31: Vibe Coding Quick Entry (not a 6th work mode)
 * - T33/T34: Reduced Motion & Extreme Layout Helpers
 *
 * Strictly zero HarmonyOS platform imports, no untyped dynamic escapes,
 * and zero emoji icons so it compiles cleanly in strict ArkTS and runs
 * offline in host CI tests.
 */

// ---------------------------------------------------------------------------
// T21: Unified 5 Work Mode Dictionary & T31: Vibe Coding Quick Entry
// ---------------------------------------------------------------------------

export enum WorkModeKey {
  EXTEND_DISPLAY = 'extend_display',
  MIRROR_DISPLAY = 'mirror_display',
  INPUT_SHARE = 'input_share',
  DRAWING_TABLET = 'drawing_tablet',
  KEYBOARD_TRACKPAD = 'keyboard_trackpad'
}

export const VIBE_CODING_QUICK_ENTRY_ID: string = 'vibe_coding';

export interface CanonicalWorkModeSpec {
  id: string;
  title: string;
  subtitle: string;
  directionHint: string;
  wireMode: number;
  hasVideo: boolean;
  hiddenOnPhone: boolean;
  requiresIndependentConsent: boolean;
  searchAliases: Array<string>;
  isSixthWorkMode: boolean;
}

export const CANONICAL_WORK_MODES: Array<CanonicalWorkModeSpec> = [
  {
    id: WorkModeKey.EXTEND_DISPLAY,
    title: '扩展副屏',
    subtitle: '把平板变成电脑的第二块屏幕',
    directionHint: '电脑画面输出至本机',
    wireMode: 1,
    hasVideo: true,
    hiddenOnPhone: false,
    requiresIndependentConsent: false,
    searchAliases: ['扩展副屏', '扩展', '副屏', '第二屏', 'extend', 'extended_display'],
    isSixthWorkMode: false
  },
  {
    id: WorkModeKey.MIRROR_DISPLAY,
    title: '镜像主屏',
    subtitle: '同步显示电脑屏幕',
    directionHint: '电脑屏幕同步至本机',
    wireMode: 3,
    hasVideo: true,
    hiddenOnPhone: false,
    requiresIndependentConsent: false,
    searchAliases: ['镜像主屏', '镜像', '复制屏幕', '投屏', '演示', 'mirror', 'mirror_display'],
    isSixthWorkMode: false
  },
  {
    id: WorkModeKey.INPUT_SHARE,
    title: '键鼠共享',
    subtitle: '用电脑键鼠操控平板',
    directionHint: '电脑操控本机',
    wireMode: 5,
    hasVideo: false,
    hiddenOnPhone: false,
    requiresIndependentConsent: true,
    searchAliases: ['键鼠共享', '反向控制', '电脑控制平板', 'aoa hid', 'hid', 'input_share'],
    isSixthWorkMode: false
  },
  {
    id: WorkModeKey.DRAWING_TABLET,
    title: '数位板',
    subtitle: '在平板上用笔，在电脑上看画面',
    directionHint: '本机压感笔操控电脑',
    wireMode: 4,
    hasVideo: false,
    hiddenOnPhone: true,
    requiresIndependentConsent: false,
    searchAliases: ['数位板', '数位屏画板', '画板', '手写板', '压感', '手写笔', 'drawing_tablet', 'stylus'],
    isSixthWorkMode: false
  },
  {
    id: WorkModeKey.KEYBOARD_TRACKPAD,
    title: '键盘与触控板',
    subtitle: '用手机或平板操控电脑',
    directionHint: '本机操控电脑',
    wireMode: 2,
    hasVideo: false,
    hiddenOnPhone: false,
    requiresIndependentConsent: false,
    searchAliases: ['键盘与触控板', '无线触控板', '触控板', '键盘', 'trackpad', 'keyboard_trackpad'],
    isSixthWorkMode: false
  }
];

export interface VibeQuickEntryResolution {
  id: string;
  title: string;
  subtitle: string;
  targetModeId: string;
  layout: string;
  isSixthWorkMode: boolean;
  orientation: string;
  preservesPttRules: boolean;
  autoStartRecording: boolean;
  autoSendMessage: boolean;
  hotkeysUsable: boolean;
  macrosUsable: boolean;
  voiceUsable: boolean;
  voiceNotice: string;
}

export function resolveVibeQuickEntry(
  isPhone: boolean,
  micAvailable: boolean
): VibeQuickEntryResolution {
  return {
    id: VIBE_CODING_QUICK_ENTRY_ID,
    title: 'Vibe Coding',
    subtitle: '直达语音听写与指令布局',
    targetModeId: WorkModeKey.KEYBOARD_TRACKPAD,
    layout: 'vibe',
    isSixthWorkMode: false,
    orientation: isPhone ? 'portrait' : 'landscape',
    preservesPttRules: true,
    autoStartRecording: false,
    autoSendMessage: false,
    hotkeysUsable: true,
    macrosUsable: true,
    voiceUsable: micAvailable,
    voiceNotice: micAvailable ? '' : '麦克风不可用，语音听写暂不可用，热键与指令仍可正常使用'
  };
}

export function findCanonicalWorkMode(id: string): CanonicalWorkModeSpec | undefined {
  for (let i: number = 0; i < CANONICAL_WORK_MODES.length; i++) {
    if (CANONICAL_WORK_MODES[i].id === id) {
      return CANONICAL_WORK_MODES[i];
    }
  }
  return undefined;
}

export function canonicalWorkModeTitle(id: string): string {
  if (id === VIBE_CODING_QUICK_ENTRY_ID) {
    return 'Vibe Coding';
  }
  const found: CanonicalWorkModeSpec | undefined = findCanonicalWorkMode(id);
  return found !== undefined ? found.title : '';
}

export function isModeEntryKnown(id: string): boolean {
  if (id === VIBE_CODING_QUICK_ENTRY_ID) {
    return true;
  }
  return findCanonicalWorkMode(id) !== undefined;
}

export function isModeVisibleForFormFactor(id: string, isPhone: boolean): boolean {
  if (id === VIBE_CODING_QUICK_ENTRY_ID) {
    return true;
  }
  const found: CanonicalWorkModeSpec | undefined = findCanonicalWorkMode(id);
  if (found === undefined) {
    return false;
  }
  if (isPhone && found.hiddenOnPhone) {
    return false;
  }
  return true;
}

export function isForbiddenShortModeLabel(label: string): boolean {
  const trimmed: string = label.trim();
  return trimmed === '键鼠' || trimmed === '无线触控板' || trimmed === '数位屏画板';
}

export function searchCanonicalWorkModes(
  query: string,
  isPhone: boolean
): Array<CanonicalWorkModeSpec> {
  const needle: string = query.trim().toLowerCase();
  if (needle.length === 0) {
    return [];
  }
  const results: Array<CanonicalWorkModeSpec> = [];
  for (let i: number = 0; i < CANONICAL_WORK_MODES.length; i++) {
    const spec: CanonicalWorkModeSpec = CANONICAL_WORK_MODES[i];
    if (isPhone && spec.hiddenOnPhone) {
      continue;
    }
    let matched: boolean =
      spec.title.toLowerCase().indexOf(needle) >= 0 ||
      spec.subtitle.toLowerCase().indexOf(needle) >= 0 ||
      spec.id.toLowerCase().indexOf(needle) >= 0;
    if (!matched) {
      for (let j: number = 0; j < spec.searchAliases.length; j++) {
        if (spec.searchAliases[j].toLowerCase().indexOf(needle) >= 0) {
          matched = true;
          break;
        }
      }
    }
    if (matched) {
      results.push(spec);
    }
  }
  return results;
}

// ---------------------------------------------------------------------------
// T17: Phone vs Tablet Default Order, Custom Reorder & Reset
// ---------------------------------------------------------------------------

export const TABLET_DEFAULT_MODE_ORDER: Array<string> = [
  WorkModeKey.EXTEND_DISPLAY,
  WorkModeKey.MIRROR_DISPLAY,
  WorkModeKey.INPUT_SHARE,
  WorkModeKey.DRAWING_TABLET,
  WorkModeKey.KEYBOARD_TRACKPAD
];

export const PHONE_DEFAULT_MODE_ORDER: Array<string> = [
  WorkModeKey.KEYBOARD_TRACKPAD,
  VIBE_CODING_QUICK_ENTRY_ID,
  WorkModeKey.MIRROR_DISPLAY,
  WorkModeKey.EXTEND_DISPLAY,
  WorkModeKey.INPUT_SHARE
];

export function defaultModeOrderForFormFactor(isPhone: boolean): Array<string> {
  const src: Array<string> = isPhone ? PHONE_DEFAULT_MODE_ORDER : TABLET_DEFAULT_MODE_ORDER;
  const copy: Array<string> = [];
  for (let i: number = 0; i < src.length; i++) {
    copy.push(src[i]);
  }
  return copy;
}

export interface OrderedModeSlot {
  id: string;
  available: boolean;
  position: number;
}

interface RawModeOrderDto {
  isPhone?: boolean;
  customLocked?: boolean;
  order?: Array<string>;
}

function normalizeModeOrder(rawOrder: Array<string>, isPhone: boolean): Array<string> {
  const defaults: Array<string> = defaultModeOrderForFormFactor(isPhone);
  const out: Array<string> = [];
  for (let i: number = 0; i < rawOrder.length; i++) {
    const candidate: string = typeof rawOrder[i] === 'string' ? rawOrder[i].trim() : '';
    if (candidate.length === 0 || !isModeVisibleForFormFactor(candidate, isPhone)) {
      continue;
    }
    if (out.indexOf(candidate) < 0) {
      out.push(candidate);
    }
  }
  for (let i: number = 0; i < defaults.length; i++) {
    if (out.indexOf(defaults[i]) < 0) {
      out.push(defaults[i]);
    }
  }
  return out;
}

export class ModeOrderController {
  private isPhone: boolean;
  private customLocked: boolean;
  private order: Array<string>;

  constructor(isPhone: boolean, customOrder?: Array<string>, customLocked: boolean = false) {
    this.isPhone = isPhone;
    if (customOrder !== undefined && customOrder.length > 0) {
      this.order = normalizeModeOrder(customOrder, isPhone);
      this.customLocked = customLocked;
    } else {
      this.order = defaultModeOrderForFormFactor(isPhone);
      this.customLocked = false;
    }
  }

  getIsPhone(): boolean {
    return this.isPhone;
  }

  isCustomLocked(): boolean {
    return this.customLocked;
  }

  getOrder(): Array<string> {
    const copy: Array<string> = [];
    for (let i: number = 0; i < this.order.length; i++) {
      copy.push(this.order[i]);
    }
    return copy;
  }

  getOrderedSlots(unavailableIds: Array<string>): Array<OrderedModeSlot> {
    const slots: Array<OrderedModeSlot> = [];
    for (let i: number = 0; i < this.order.length; i++) {
      const id: string = this.order[i];
      slots.push({
        id: id,
        available: unavailableIds.indexOf(id) < 0,
        position: i
      });
    }
    return slots;
  }

  moveItem(fromIndex: number, toIndex: number): boolean {
    if (fromIndex < 0 || fromIndex >= this.order.length) {
      return false;
    }
    if (toIndex < 0 || toIndex >= this.order.length) {
      return false;
    }
    if (fromIndex === toIndex) {
      return false;
    }
    const moved: string = this.order[fromIndex];
    const next: Array<string> = [];
    for (let i: number = 0; i < this.order.length; i++) {
      if (i !== fromIndex) {
        next.push(this.order[i]);
      }
    }
    next.splice(toIndex, 0, moved);
    this.order = next;
    this.customLocked = true;
    return true;
  }

  setCustomOrder(nextOrder: Array<string>): void {
    this.order = normalizeModeOrder(nextOrder, this.isPhone);
    this.customLocked = true;
  }

  /**
   * Usage frequency MUST never reshuffle mode positions (PRD 6.3).
   */
  recordModeUsage(_modeId: string): void {
    // Intentionally preserves both default and custom-locked positions.
  }

  resetToDefault(isPhone?: boolean): void {
    if (isPhone !== undefined) {
      this.isPhone = isPhone;
    }
    this.order = defaultModeOrderForFormFactor(this.isPhone);
    this.customLocked = false;
  }

  serialize(): string {
    return JSON.stringify({
      isPhone: this.isPhone,
      customLocked: this.customLocked,
      order: this.order
    });
  }

  static deserialize(raw: string, fallbackIsPhone: boolean): ModeOrderController {
    if (!raw || raw.trim().length === 0) {
      return new ModeOrderController(fallbackIsPhone);
    }
    try {
      const parsed: RawModeOrderDto = JSON.parse(raw) as RawModeOrderDto;
      if (parsed === null || typeof parsed !== 'object') {
        return new ModeOrderController(fallbackIsPhone);
      }
      const isPhone: boolean =
        typeof parsed.isPhone === 'boolean' ? parsed.isPhone : fallbackIsPhone;
      if (isPhone !== fallbackIsPhone) {
        return new ModeOrderController(fallbackIsPhone);
      }
      const customLocked: boolean = parsed.customLocked === true;
      const order: Array<string> = Array.isArray(parsed.order) ? parsed.order : [];
      if (order.length === 0) {
        return new ModeOrderController(fallbackIsPhone);
      }
      return new ModeOrderController(fallbackIsPhone, order, customLocked);
    } catch (error) {
      return new ModeOrderController(fallbackIsPhone);
    }
  }
}

// ---------------------------------------------------------------------------
// T16: Merged Home Computer Card, 6 States, Multi-Host Switch & Return Tracker
// ---------------------------------------------------------------------------

export enum HomeViewState {
  NO_HOST_FOUND = 'NO_HOST_FOUND',
  DISCOVERED_UNPAIRED = 'DISCOVERED_UNPAIRED',
  SINGLE_PAIRED_HOST = 'SINGLE_PAIRED_HOST',
  MULTI_PAIRED_HOSTS = 'MULTI_PAIRED_HOSTS',
  OFFLINE_HISTORY_ONLY = 'OFFLINE_HISTORY_ONLY',
  SETTINGS_RETURN_PENDING = 'SETTINGS_RETURN_PENDING'
}

export interface WorkspaceHostSummary {
  hostIdentityId: string;
  displayName: string;
  paired: boolean;
  online: boolean;
  activeSession: boolean;
  channelLabel: string;
  activeModeId: string;
  lastConnectedAtMs: number;
}

export interface HomePresentation {
  state: HomeViewState;
  primaryHostId: string;
  secondaryHostIds: Array<string>;
  showInstallEntry: boolean;
  showCableGuide: boolean;
  showQrAndManualEntry: boolean;
  showSwitcher: boolean;
  primaryActionLabel: string;
  visibleModes: Array<string>;
  quickOneTapModeReady: boolean;
  statusNote: string;
}

function findHostByIdentityId(
  hosts: Array<WorkspaceHostSummary>,
  hostIdentityId: string
): WorkspaceHostSummary | undefined {
  const target: string = hostIdentityId.trim();
  if (target.length === 0) {
    return undefined;
  }
  for (let i: number = 0; i < hosts.length; i++) {
    if (hosts[i].hostIdentityId.trim() === target) {
      return hosts[i];
    }
  }
  return undefined;
}

function buildContinueActionLabel(
  host: WorkspaceHostSummary,
  isPhone: boolean,
  preferredModeId: string
): string {
  const modeCandidate: string =
    host.activeModeId.length > 0 ? host.activeModeId : preferredModeId;
  if (modeCandidate.length > 0 && isModeVisibleForFormFactor(modeCandidate, isPhone)) {
    const title: string = canonicalWorkModeTitle(modeCandidate);
    if (title.length > 0) {
      return `继续${title}`;
    }
  }
  return isPhone ? '选择工作模式' : '一键扩展副屏';
}

export function resolveHomePresentation(
  hosts: Array<WorkspaceHostSummary>,
  selectedHostId: string,
  isPhone: boolean,
  preferredModeId: string = '',
  hasPendingSettingsReturn: boolean = false
): HomePresentation {
  const defaultModes: Array<string> = defaultModeOrderForFormFactor(isPhone);
  const pairedOnline: Array<WorkspaceHostSummary> = [];
  const pairedOffline: Array<WorkspaceHostSummary> = [];
  const discoveredUnpaired: Array<WorkspaceHostSummary> = [];

  for (let i: number = 0; i < hosts.length; i++) {
    const host: WorkspaceHostSummary = hosts[i];
    if (host.hostIdentityId.trim().length === 0) {
      continue;
    }
    if (host.paired && host.online) {
      pairedOnline.push(host);
    } else if (host.paired && !host.online) {
      pairedOffline.push(host);
    } else if (host.online) {
      discoveredUnpaired.push(host);
    }
  }

  if (hasPendingSettingsReturn) {
    const originHost: WorkspaceHostSummary | undefined = findHostByIdentityId(hosts, selectedHostId);
    return {
      state: HomeViewState.SETTINGS_RETURN_PENDING,
      primaryHostId: originHost !== undefined ? originHost.hostIdentityId : '',
      secondaryHostIds: [],
      showInstallEntry: false,
      showCableGuide: false,
      showQrAndManualEntry: false,
      showSwitcher: pairedOnline.length + pairedOffline.length > 1,
      primaryActionLabel: '返回刚才的位置',
      visibleModes: defaultModes,
      quickOneTapModeReady: originHost !== undefined && originHost.activeSession,
      statusNote: originHost !== undefined
        ? `已保留「${originHost.displayName}」的返回路径`
        : '已保留设置返回路径'
    };
  }

  if (pairedOnline.length >= 2) {
    let primary: WorkspaceHostSummary | undefined = findHostByIdentityId(pairedOnline, selectedHostId);
    if (primary === undefined) {
      for (let i: number = 0; i < pairedOnline.length; i++) {
        if (pairedOnline[i].activeSession) {
          primary = pairedOnline[i];
          break;
        }
      }
    }
    if (primary === undefined) {
      primary = pairedOnline[0];
    }
    const secondaryIds: Array<string> = [];
    for (let i: number = 0; i < pairedOnline.length; i++) {
      if (pairedOnline[i].hostIdentityId !== primary.hostIdentityId) {
        secondaryIds.push(pairedOnline[i].hostIdentityId);
      }
    }
    for (let i: number = 0; i < pairedOffline.length; i++) {
      secondaryIds.push(pairedOffline[i].hostIdentityId);
    }
    return {
      state: HomeViewState.MULTI_PAIRED_HOSTS,
      primaryHostId: primary.hostIdentityId,
      secondaryHostIds: secondaryIds,
      showInstallEntry: false,
      showCableGuide: false,
      showQrAndManualEntry: true,
      showSwitcher: true,
      primaryActionLabel: buildContinueActionLabel(primary, isPhone, preferredModeId),
      visibleModes: defaultModes,
      quickOneTapModeReady: primary.activeSession,
      statusNote: `当前置顶「${primary.displayName}」，可展开切换其他电脑`
    };
  }

  if (pairedOnline.length === 1) {
    const primary: WorkspaceHostSummary = pairedOnline[0];
    const secondaryIds: Array<string> = [];
    for (let i: number = 0; i < pairedOffline.length; i++) {
      secondaryIds.push(pairedOffline[i].hostIdentityId);
    }
    return {
      state: HomeViewState.SINGLE_PAIRED_HOST,
      primaryHostId: primary.hostIdentityId,
      secondaryHostIds: secondaryIds,
      showInstallEntry: false,
      showCableGuide: false,
      showQrAndManualEntry: true,
      showSwitcher: secondaryIds.length > 0,
      primaryActionLabel: buildContinueActionLabel(primary, isPhone, preferredModeId),
      visibleModes: defaultModes,
      quickOneTapModeReady: primary.activeSession,
      statusNote: primary.activeSession
        ? `已连接「${primary.displayName}」，点击即可进入工作模式`
        : `已发现已配对电脑「${primary.displayName}」`
    };
  }

  if (discoveredUnpaired.length > 0) {
    const candidate: WorkspaceHostSummary | undefined =
      findHostByIdentityId(discoveredUnpaired, selectedHostId);
    const chosen: WorkspaceHostSummary = candidate !== undefined ? candidate : discoveredUnpaired[0];
    const secondaryIds: Array<string> = [];
    for (let i: number = 0; i < discoveredUnpaired.length; i++) {
      if (discoveredUnpaired[i].hostIdentityId !== chosen.hostIdentityId) {
        secondaryIds.push(discoveredUnpaired[i].hostIdentityId);
      }
    }
    return {
      state: HomeViewState.DISCOVERED_UNPAIRED,
      primaryHostId: chosen.hostIdentityId,
      secondaryHostIds: secondaryIds,
      showInstallEntry: false,
      showCableGuide: true,
      showQrAndManualEntry: true,
      showSwitcher: discoveredUnpaired.length > 1,
      primaryActionLabel: '配对并连接',
      visibleModes: defaultModes,
      quickOneTapModeReady: false,
      statusNote: `已发现未配对电脑「${chosen.displayName}」（${chosen.channelLabel}），请完成配对`
    };
  }

  if (pairedOffline.length > 0) {
    const chosen: WorkspaceHostSummary = pairedOffline[0];
    const secondaryIds: Array<string> = [];
    for (let i: number = 1; i < pairedOffline.length; i++) {
      secondaryIds.push(pairedOffline[i].hostIdentityId);
    }
    return {
      state: HomeViewState.OFFLINE_HISTORY_ONLY,
      primaryHostId: chosen.hostIdentityId,
      secondaryHostIds: secondaryIds,
      showInstallEntry: false,
      showCableGuide: true,
      showQrAndManualEntry: true,
      showSwitcher: pairedOffline.length > 1,
      primaryActionLabel: '重连或添加电脑',
      visibleModes: [],
      quickOneTapModeReady: false,
      statusNote: '历史电脑当前离线，记录已保留，无法直接发起控制'
    };
  }

  return {
    state: HomeViewState.NO_HOST_FOUND,
    primaryHostId: '',
    secondaryHostIds: [],
    showInstallEntry: true,
    showCableGuide: true,
    showQrAndManualEntry: true,
    showSwitcher: false,
    primaryActionLabel: '添加电脑',
    visibleModes: [],
    quickOneTapModeReady: false,
    statusNote: '未发现电脑，可查看安装指引、插入数据线、扫码或手动添加'
  };
}

export interface HostSwitchImpact {
  allowed: boolean;
  requiresConfirmation: boolean;
  currentHostId: string;
  targetHostId: string;
  impactSummary: string;
  cancelKeepsCurrentState: boolean;
}

export function evaluateHostSwitchImpact(
  hosts: Array<WorkspaceHostSummary>,
  currentHostId: string,
  targetHostId: string
): HostSwitchImpact {
  const currentId: string = currentHostId.trim();
  const targetId: string = targetHostId.trim();
  // Strictly resolve by stable hostIdentityId — never match by display name alone.
  const targetHost: WorkspaceHostSummary | undefined = findHostByIdentityId(hosts, targetId);
  if (targetHost === undefined) {
    return {
      allowed: false,
      requiresConfirmation: false,
      currentHostId: currentId,
      targetHostId: targetId,
      impactSummary: '未找到指定身份的目标电脑，已保留当前状态',
      cancelKeepsCurrentState: true
    };
  }
  if (!targetHost.online) {
    return {
      allowed: false,
      requiresConfirmation: false,
      currentHostId: currentId,
      targetHostId: targetId,
      impactSummary: `「${targetHost.displayName}」当前离线，无法作为活跃目标切换`,
      cancelKeepsCurrentState: true
    };
  }
  if (currentId.length > 0 && currentId === targetId) {
    return {
      allowed: true,
      requiresConfirmation: false,
      currentHostId: currentId,
      targetHostId: targetId,
      impactSummary: '当前已位于该电脑',
      cancelKeepsCurrentState: true
    };
  }
  const currentHost: WorkspaceHostSummary | undefined = findHostByIdentityId(hosts, currentId);
  if (currentHost !== undefined && currentHost.activeSession) {
    return {
      allowed: true,
      requiresConfirmation: true,
      currentHostId: currentId,
      targetHostId: targetId,
      impactSummary: `切换到「${targetHost.displayName}」将中断与「${currentHost.displayName}」的当前会话，取消可保留当前连接与模式`,
      cancelKeepsCurrentState: true
    };
  }
  return {
    allowed: true,
    requiresConfirmation: false,
    currentHostId: currentId,
    targetHostId: targetId,
    impactSummary: `将切换至「${targetHost.displayName}」`,
    cancelKeepsCurrentState: true
  };
}

export interface SettingsOrigin {
  originPage: string;
  hostId: string;
  modeId: string;
  anchorId: string;
  sessionGeneration: number;
}

export interface SettingsReturnDecision {
  targetPage: string;
  targetHostId: string;
  targetModeId: string;
  targetAnchorId: string;
  fellBackToHomeCard: boolean;
  explanation: string;
}

function isModeSessionPage(page: string): boolean {
  return (
    page === 'display' ||
    page === 'keyboard' ||
    page === 'keyboard_trackpad' ||
    page === 'drawing_tablet' ||
    page === 'input_share'
  );
}

export class SettingsReturnTracker {
  private origin: SettingsOrigin | undefined = undefined;

  capture(origin: SettingsOrigin): void {
    this.origin = {
      originPage: origin.originPage,
      hostId: origin.hostId,
      modeId: origin.modeId,
      anchorId: origin.anchorId,
      sessionGeneration: origin.sessionGeneration
    };
  }

  hasOrigin(): boolean {
    return this.origin !== undefined;
  }

  peek(): SettingsOrigin | undefined {
    if (this.origin === undefined) {
      return undefined;
    }
    return {
      originPage: this.origin.originPage,
      hostId: this.origin.hostId,
      modeId: this.origin.modeId,
      anchorId: this.origin.anchorId,
      sessionGeneration: this.origin.sessionGeneration
    };
  }

  clear(): void {
    this.origin = undefined;
  }

  resolveReturn(
    activeHostId: string,
    sessionAlive: boolean,
    currentGeneration: number,
    fallbackPage: string = 'home'
  ): SettingsReturnDecision {
    if (this.origin === undefined) {
      return {
        targetPage: fallbackPage,
        targetHostId: activeHostId,
        targetModeId: '',
        targetAnchorId: '',
        fellBackToHomeCard: false,
        explanation: ''
      };
    }
    const saved: SettingsOrigin = this.origin;
    if (isModeSessionPage(saved.originPage)) {
      const sameHost: boolean = saved.hostId.length === 0 || saved.hostId === activeHostId;
      const sameGen: boolean =
        saved.sessionGeneration <= 0 || saved.sessionGeneration === currentGeneration;
      if (!sessionAlive || !sameHost || !sameGen) {
        return {
          targetPage: 'home',
          targetHostId: saved.hostId,
          targetModeId: '',
          targetAnchorId: saved.hostId,
          fellBackToHomeCard: true,
          explanation: '原会话已结束或已切换，已返回对应电脑卡片'
        };
      }
    }
    return {
      targetPage: saved.originPage,
      targetHostId: saved.hostId,
      targetModeId: saved.modeId,
      targetAnchorId: saved.anchorId,
      fellBackToHomeCard: false,
      explanation: ''
    };
  }
}

// ---------------------------------------------------------------------------
// T22: 6 Canonical Settings Groups & Item-Level Search
// ---------------------------------------------------------------------------

export enum SettingsGroupId {
  GENERAL = 'general',
  CONNECTION = 'connection',
  DISPLAY = 'display',
  INPUT = 'input',
  AUDIO_COLLAB = 'audio_collab',
  SYSTEM_DIAG = 'system_diag'
}

export interface SettingsGroupSpec {
  id: SettingsGroupId;
  title: string;
}

export const SETTINGS_GROUPS_V25: Array<SettingsGroupSpec> = [
  { id: SettingsGroupId.GENERAL, title: '通用' },
  { id: SettingsGroupId.CONNECTION, title: '连接' },
  { id: SettingsGroupId.DISPLAY, title: '显示' },
  { id: SettingsGroupId.INPUT, title: '输入' },
  { id: SettingsGroupId.AUDIO_COLLAB, title: '音频与协同' },
  { id: SettingsGroupId.SYSTEM_DIAG, title: '系统与诊断' }
];

export type SettingsScope =
  'local_app' | 'global_default' | 'per_host' | 'per_session' | 'independent_consent';

export type SettingsApplyTiming = 'immediate' | 'next_connect' | 'read_only';

export interface SettingsSearchItem {
  id: string;
  groupId: SettingsGroupId;
  groupTitle: string;
  title: string;
  path: string;
  scope: SettingsScope;
  scopeLabel: string;
  applyTiming: SettingsApplyTiming;
  applyTimingLabel: string;
  permissionHint: string;
  keywords: Array<string>;
  advanced: boolean;
  legacyEntryId: string;
}

export interface SettingsSearchResult {
  item: SettingsSearchItem;
  expandAdvanced: boolean;
  focusTargetId: string;
}

export const SETTINGS_SEARCH_CATALOG: Array<SettingsSearchItem> = [
  {
    id: 'general_appearance',
    groupId: SettingsGroupId.GENERAL,
    groupTitle: '通用',
    title: '外观与主题',
    path: '通用 → 外观与主题',
    scope: 'local_app',
    scopeLabel: '本机应用',
    applyTiming: 'immediate',
    applyTimingLabel: '立即生效',
    permissionHint: '无需额外权限',
    keywords: ['深色', '浅色', '主题', '强调色', '外观', '界面', '减少动态'],
    advanced: false,
    legacyEntryId: 'ui'
  },
  {
    id: 'general_default_mode',
    groupId: SettingsGroupId.GENERAL,
    groupTitle: '通用',
    title: '默认工作模式',
    path: '通用 → 默认工作模式',
    scope: 'per_host',
    scopeLabel: '每台电脑独立',
    applyTiming: 'next_connect',
    applyTimingLabel: '下次连接生效',
    permissionHint: '无需额外权限',
    keywords: ['默认模式', '恢复上次', '自动进入', '开机', '启动'],
    advanced: false,
    legacyEntryId: 'default_connect_mode'
  },
  {
    id: 'general_update',
    groupId: SettingsGroupId.GENERAL,
    groupTitle: '通用',
    title: '检查更新',
    path: '通用 → 更新',
    scope: 'local_app',
    scopeLabel: '本机应用',
    applyTiming: 'immediate',
    applyTimingLabel: '立即生效',
    permissionHint: '仅在主动检查更新时联网',
    keywords: ['更新', '版本', '新版本', '升级', 'update'],
    advanced: false,
    legacyEntryId: 'about_update'
  },
  {
    id: 'general_about_download',
    groupId: SettingsGroupId.GENERAL,
    groupTitle: '通用',
    title: '关于与电脑端下载指引',
    path: '通用 → 关于与下载指引',
    scope: 'local_app',
    scopeLabel: '本机应用',
    applyTiming: 'read_only',
    applyTimingLabel: '仅查看',
    permissionHint: '无需额外权限',
    keywords: ['关于', '下载', '安装包', '官方渠道', '版本号'],
    advanced: false,
    legacyEntryId: 'about'
  },
  {
    id: 'connection_usb_aoa',
    groupId: SettingsGroupId.CONNECTION,
    groupTitle: '连接',
    title: 'USB 直连（AOA）',
    path: '连接 → USB 直连',
    scope: 'global_default',
    scopeLabel: '全局默认',
    applyTiming: 'next_connect',
    applyTimingLabel: '下次连接生效',
    permissionHint: '首次连接需在本机确认 USB 配件授权',
    keywords: ['usb', 'aoa', '有线', '数据线', '链路偏好'],
    advanced: false,
    legacyEntryId: 'link'
  },
  {
    id: 'connection_usb_rndis',
    groupId: SettingsGroupId.CONNECTION,
    groupTitle: '连接',
    title: '高速有线（RNDIS）',
    path: '连接 → 高速有线',
    scope: 'global_default',
    scopeLabel: '全局默认',
    applyTiming: 'next_connect',
    applyTimingLabel: '下次连接生效',
    permissionHint: '需在系统设置开启 USB 网络共享',
    keywords: ['rndis', 'ip-over-usb', '高速有线', 'usb网络共享', '有线'],
    advanced: true,
    legacyEntryId: 'link_rndis'
  },
  {
    id: 'connection_wireless_pair',
    groupId: SettingsGroupId.CONNECTION,
    groupTitle: '连接',
    title: '无线与扫码配对',
    path: '连接 → 无线与配对',
    scope: 'per_host',
    scopeLabel: '每台电脑独立',
    applyTiming: 'immediate',
    applyTimingLabel: '立即生效',
    permissionHint: '点击扫码时按需请求相机权限',
    keywords: ['无线', '局域网', 'lan', 'wifi', '扫码', '配对码', '6位码', '手动连接'],
    advanced: false,
    legacyEntryId: 'link_lan'
  },
  {
    id: 'connection_auto_reconnect',
    groupId: SettingsGroupId.CONNECTION,
    groupTitle: '连接',
    title: '自动重连与仅手动连接',
    path: '连接 → 自动重连',
    scope: 'global_default',
    scopeLabel: '全局默认',
    applyTiming: 'immediate',
    applyTimingLabel: '立即生效',
    permissionHint: '无需额外权限',
    keywords: ['自动重连', '重连', '仅手动连接', '断线'],
    advanced: false,
    legacyEntryId: 'link_reconnect'
  },
  {
    id: 'display_resolution_scale',
    groupId: SettingsGroupId.DISPLAY,
    groupTitle: '显示',
    title: '分辨率与缩放',
    path: '显示 → 分辨率与缩放',
    scope: 'per_host',
    scopeLabel: '每台电脑独立',
    applyTiming: 'next_connect',
    applyTimingLabel: '下次连接生效',
    permissionHint: '无需额外权限',
    keywords: ['分辨率', '缩放', '字太小', '看不清', '清晰度', '屏幕大小'],
    advanced: false,
    legacyEntryId: 'screen_resolution'
  },
  {
    id: 'display_refresh_rate',
    groupId: SettingsGroupId.DISPLAY,
    groupTitle: '显示',
    title: '刷新率',
    path: '显示 → 刷新率',
    scope: 'per_host',
    scopeLabel: '每台电脑独立',
    applyTiming: 'next_connect',
    applyTimingLabel: '下次连接生效',
    permissionHint: '实际帧率受设备与链路能力限制',
    keywords: ['刷新率', 'hz', '60', '90', '120', '144', '流畅'],
    advanced: false,
    legacyEntryId: 'video_refresh'
  },
  {
    id: 'display_quality_bitrate',
    groupId: SettingsGroupId.DISPLAY,
    groupTitle: '显示',
    title: '编码、画质与性能偏好',
    path: '显示 → 性能偏好与画质',
    scope: 'per_host',
    scopeLabel: '每台电脑独立',
    applyTiming: 'immediate',
    applyTimingLabel: '立即生效',
    permissionHint: '无需额外权限',
    keywords: ['编码', 'hevc', 'h264', '画质', '码率', '文字清晰', '性能偏好', '补帧', '清晰'],
    advanced: false,
    legacyEntryId: 'video_quality'
  },
  {
    id: 'display_hdr_color',
    groupId: SettingsGroupId.DISPLAY,
    groupTitle: '显示',
    title: '色域与 HDR 动态范围',
    path: '显示 → HDR 与色彩',
    scope: 'per_host',
    scopeLabel: '每台电脑独立',
    applyTiming: 'next_connect',
    applyTimingLabel: '下次连接生效',
    permissionHint: '需电脑端与本机屏幕同时支持',
    keywords: ['hdr', '10-bit', 'p3', 'srgb', '色彩', '动态范围', 'hdr10'],
    advanced: true,
    legacyEntryId: 'video_hdr'
  },
  {
    id: 'input_keyboard_trackpad',
    groupId: SettingsGroupId.INPUT,
    groupTitle: '输入',
    title: '键盘与触控板',
    path: '输入 → 键盘与触控板',
    scope: 'global_default',
    scopeLabel: '全局默认',
    applyTiming: 'immediate',
    applyTimingLabel: '立即生效',
    permissionHint: '无需额外权限',
    keywords: ['键盘与触控板', '无线触控板', '触控板', '鼠标', '指针', '滚动', '手势', '三指', '四指'],
    advanced: false,
    legacyEntryId: 'touch'
  },
  {
    id: 'input_drawing_stylus',
    groupId: SettingsGroupId.INPUT,
    groupTitle: '输入',
    title: '数位板与手写笔',
    path: '输入 → 数位板与手写笔',
    scope: 'global_default',
    scopeLabel: '全局默认',
    applyTiming: 'immediate',
    applyTimingLabel: '立即生效',
    permissionHint: '手机形态隐藏纯数位板模式',
    keywords: ['数位板', '数位屏画板', '压感', '手写笔', '倾斜', '防误触', '仅笔'],
    advanced: false,
    legacyEntryId: 'stylus'
  },
  {
    id: 'input_share_consent',
    groupId: SettingsGroupId.INPUT,
    groupTitle: '输入',
    title: '键鼠共享与授权管理',
    path: '输入 → 键鼠共享与授权',
    scope: 'independent_consent',
    scopeLabel: '独立安全授权',
    applyTiming: 'immediate',
    applyTimingLabel: '立即生效',
    permissionHint: '独立于普通配对，可随时撤销长期授权',
    keywords: ['键鼠共享', '授权', '撤销', 'aoa hid', '紧急取回'],
    advanced: true,
    legacyEntryId: 'input_share'
  },
  {
    id: 'audio_output',
    groupId: SettingsGroupId.AUDIO_COLLAB,
    groupTitle: '音频与协同',
    title: '音频输出',
    path: '音频与协同 → 音频输出',
    scope: 'global_default',
    scopeLabel: '全局默认',
    applyTiming: 'immediate',
    applyTimingLabel: '立即生效',
    permissionHint: '无需额外权限',
    keywords: ['音频', '声音', '没声音', '音量', '静音', '扬声器'],
    advanced: false,
    legacyEntryId: 'audio'
  },
  {
    id: 'audio_mic_uplink',
    groupId: SettingsGroupId.AUDIO_COLLAB,
    groupTitle: '音频与协同',
    title: '虚拟麦克风与收音',
    path: '音频与协同 → 虚拟麦克风',
    scope: 'per_session',
    scopeLabel: '本次会话',
    applyTiming: 'immediate',
    applyTimingLabel: '立即生效',
    permissionHint: '启用时需请求本机麦克风权限',
    keywords: ['麦克风', '收音', '语音', 'vibe', 'ptt', '回声消除', '降噪', '没声音'],
    advanced: false,
    legacyEntryId: 'audio_mic'
  },
  {
    id: 'collab_clipboard',
    groupId: SettingsGroupId.AUDIO_COLLAB,
    groupTitle: '音频与协同',
    title: '文本剪贴板同步',
    path: '音频与协同 → 剪贴板同步',
    scope: 'global_default',
    scopeLabel: '全局默认',
    applyTiming: 'immediate',
    applyTimingLabel: '立即生效',
    permissionHint: '受系统粘贴按钮安全限制',
    keywords: ['剪贴板', '复制', '粘贴', '同步'],
    advanced: false,
    legacyEntryId: 'clipboard'
  },
  {
    id: 'diag_permissions',
    groupId: SettingsGroupId.SYSTEM_DIAG,
    groupTitle: '系统与诊断',
    title: '本机权限与驱动说明',
    path: '系统与诊断 → 权限与驱动',
    scope: 'local_app',
    scopeLabel: '本机应用',
    applyTiming: 'read_only',
    applyTimingLabel: '仅查看',
    permissionHint: '权限状态只读取系统真实返回值',
    keywords: ['权限', '驱动', '防火墙', 'winusb', 'vdd', '授权'],
    advanced: false,
    legacyEntryId: 'permissions'
  },
  {
    id: 'diag_connection_health',
    groupId: SettingsGroupId.SYSTEM_DIAG,
    groupTitle: '系统与诊断',
    title: '连接健康与黑屏卡顿排查',
    path: '系统与诊断 → 连接健康',
    scope: 'per_session',
    scopeLabel: '当前会话',
    applyTiming: 'read_only',
    applyTimingLabel: '仅查看',
    permissionHint: '无需额外权限',
    keywords: ['黑屏', '卡顿', '掉帧', '丢包', '抖动', '诊断', '性能监测', '延迟', 'rtt'],
    advanced: false,
    legacyEntryId: 'diag'
  },
  {
    id: 'diag_export_report',
    groupId: SettingsGroupId.SYSTEM_DIAG,
    groupTitle: '系统与诊断',
    title: '脱敏问题报告',
    path: '系统与诊断 → 问题报告',
    scope: 'local_app',
    scopeLabel: '本机应用',
    applyTiming: 'immediate',
    applyTimingLabel: '按需生成',
    permissionHint: '本地脱敏预览，不自动上传',
    keywords: ['报告', '日志', '导出', '反馈', '脱敏'],
    advanced: true,
    legacyEntryId: 'diag_report'
  }
];

export function searchSettingsItems(query: string): Array<SettingsSearchResult> {
  const needle: string = query.trim().toLowerCase();
  if (needle.length === 0) {
    return [];
  }
  const results: Array<SettingsSearchResult> = [];
  for (let i: number = 0; i < SETTINGS_SEARCH_CATALOG.length; i++) {
    const item: SettingsSearchItem = SETTINGS_SEARCH_CATALOG[i];
    let matched: boolean =
      item.title.toLowerCase().indexOf(needle) >= 0 ||
      item.path.toLowerCase().indexOf(needle) >= 0 ||
      item.groupTitle.toLowerCase().indexOf(needle) >= 0 ||
      item.permissionHint.toLowerCase().indexOf(needle) >= 0;
    if (!matched) {
      for (let j: number = 0; j < item.keywords.length; j++) {
        if (item.keywords[j].toLowerCase().indexOf(needle) >= 0) {
          matched = true;
          break;
        }
      }
    }
    if (matched) {
      results.push({
        item: item,
        expandAdvanced: item.advanced,
        focusTargetId: item.id
      });
    }
  }
  return results;
}

export function resolveLegacySettingsEntry(legacyId: string): SettingsSearchItem | undefined {
  const trimmed: string = legacyId.trim();
  if (trimmed.length === 0) {
    return undefined;
  }
  const normalized: string = trimmed === 'update_notice' ? 'about_update' : trimmed;
  for (let i: number = 0; i < SETTINGS_SEARCH_CATALOG.length; i++) {
    if (SETTINGS_SEARCH_CATALOG[i].legacyEntryId === normalized) {
      return SETTINGS_SEARCH_CATALOG[i];
    }
  }
  return undefined;
}

// ---------------------------------------------------------------------------
// T30: Streamlined Full-Screen HUD & Mandatory Non-Hideable Safety Badges
// ---------------------------------------------------------------------------

export enum HudActionId {
  BACK = 'back',
  WORK_MODE = 'work_mode',
  ROTATE = 'rotate',
  FLOATING_KEYBOARD = 'floating_keyboard',
  MORE = 'more',
  RESOLUTION = 'resolution',
  REFRESH_RATE = 'refresh_rate',
  QUALITY = 'quality',
  TOUCH_MODE = 'touch_mode',
  PALM_REJECTION = 'palm_rejection',
  AUDIO_OUTPUT = 'audio_output',
  MIC_CONTROL = 'mic_control',
  CLIPBOARD = 'clipboard',
  PERF_OVERLAY = 'perf_overlay',
  DIAGNOSTICS = 'diagnostics',
  RECONNECT = 'reconnect',
  DISCONNECT = 'disconnect'
}

export interface HudActionSpec {
  id: HudActionId;
  label: string;
  description: string;
  keepsVideo: boolean;
  switchesToNonVideoMode: boolean;
  disconnectsSession: boolean;
}

export const HUD_ACTION_SPECS: Array<HudActionSpec> = [
  {
    id: HudActionId.BACK,
    label: '返回',
    description: '返回首页或工作模式页，不主动断开连接',
    keepsVideo: true,
    switchesToNonVideoMode: false,
    disconnectsSession: false
  },
  {
    id: HudActionId.WORK_MODE,
    label: '工作模式',
    description: '切换兼容的工作模式',
    keepsVideo: true,
    switchesToNonVideoMode: false,
    disconnectsSession: false
  },
  {
    id: HudActionId.ROTATE,
    label: '旋转',
    description: '切换横竖屏显示方向',
    keepsVideo: true,
    switchesToNonVideoMode: false,
    disconnectsSession: false
  },
  {
    id: HudActionId.FLOATING_KEYBOARD,
    label: '悬浮键盘',
    description: '保留当前画面并展开悬浮键盘',
    keepsVideo: true,
    switchesToNonVideoMode: false,
    disconnectsSession: false
  },
  {
    id: HudActionId.MORE,
    label: '更多',
    description: '展开更多控制项',
    keepsVideo: true,
    switchesToNonVideoMode: false,
    disconnectsSession: false
  },
  {
    id: HudActionId.RESOLUTION,
    label: '分辨率',
    description: '调整显示分辨率',
    keepsVideo: true,
    switchesToNonVideoMode: false,
    disconnectsSession: false
  },
  {
    id: HudActionId.REFRESH_RATE,
    label: '刷新率',
    description: '调整目标刷新率',
    keepsVideo: true,
    switchesToNonVideoMode: false,
    disconnectsSession: false
  },
  {
    id: HudActionId.QUALITY,
    label: '画质',
    description: '调整画质预设与码率',
    keepsVideo: true,
    switchesToNonVideoMode: false,
    disconnectsSession: false
  },
  {
    id: HudActionId.TOUCH_MODE,
    label: '触控方式',
    description: '切换直接触控与触控板模式',
    keepsVideo: true,
    switchesToNonVideoMode: false,
    disconnectsSession: false
  },
  {
    id: HudActionId.PALM_REJECTION,
    label: '仅笔防误触',
    description: '用笔时屏蔽手指误触',
    keepsVideo: true,
    switchesToNonVideoMode: false,
    disconnectsSession: false
  },
  {
    id: HudActionId.AUDIO_OUTPUT,
    label: '音频',
    description: '控制电脑音频输出',
    keepsVideo: true,
    switchesToNonVideoMode: false,
    disconnectsSession: false
  },
  {
    id: HudActionId.MIC_CONTROL,
    label: '麦克风',
    description: '控制收音与静音状态',
    keepsVideo: true,
    switchesToNonVideoMode: false,
    disconnectsSession: false
  },
  {
    id: HudActionId.CLIPBOARD,
    label: '剪贴板',
    description: '发送剪贴板文本至电脑',
    keepsVideo: true,
    switchesToNonVideoMode: false,
    disconnectsSession: false
  },
  {
    id: HudActionId.PERF_OVERLAY,
    label: '性能显示',
    description: '独立开关实时性能浮窗',
    keepsVideo: true,
    switchesToNonVideoMode: false,
    disconnectsSession: false
  },
  {
    id: HudActionId.DIAGNOSTICS,
    label: '连接诊断',
    description: '查看链路健康与诊断信息',
    keepsVideo: true,
    switchesToNonVideoMode: false,
    disconnectsSession: false
  },
  {
    id: HudActionId.RECONNECT,
    label: '重连',
    description: '重新建立当前连接',
    keepsVideo: true,
    switchesToNonVideoMode: false,
    disconnectsSession: false
  },
  {
    id: HudActionId.DISCONNECT,
    label: '断开连接',
    description: '结束当前连接会话并返回首页',
    keepsVideo: false,
    switchesToNonVideoMode: false,
    disconnectsSession: true
  }
];

export const HUD_SWITCH_TO_KEYBOARD_TRACKPAD_SPEC: HudActionSpec = {
  id: HudActionId.WORK_MODE,
  label: '键盘与触控板',
  description: '切换到无视频键盘与触控板模式',
  keepsVideo: false,
  switchesToNonVideoMode: true,
  disconnectsSession: false
};

export const DEFAULT_HUD_PRIMARY_ACTIONS: Array<HudActionId> = [
  HudActionId.BACK,
  HudActionId.WORK_MODE,
  HudActionId.ROTATE,
  HudActionId.FLOATING_KEYBOARD,
  HudActionId.MORE
];

export const DEFAULT_HUD_MORE_ACTIONS: Array<HudActionId> = [
  HudActionId.RESOLUTION,
  HudActionId.REFRESH_RATE,
  HudActionId.QUALITY,
  HudActionId.TOUCH_MODE,
  HudActionId.PALM_REJECTION,
  HudActionId.AUDIO_OUTPUT,
  HudActionId.MIC_CONTROL,
  HudActionId.CLIPBOARD,
  HudActionId.PERF_OVERLAY,
  HudActionId.DIAGNOSTICS,
  HudActionId.RECONNECT,
  HudActionId.DISCONNECT
];

export function findHudActionSpec(id: HudActionId): HudActionSpec | undefined {
  for (let i: number = 0; i < HUD_ACTION_SPECS.length; i++) {
    if (HUD_ACTION_SPECS[i].id === id) {
      return HUD_ACTION_SPECS[i];
    }
  }
  return undefined;
}

export interface HudSafetyInput {
  micActive: boolean;
  micMuted: boolean;
  inputShareActive: boolean;
  penActive: boolean;
  palmRejectionEnabled: boolean;
  faultPresent: boolean;
  faultMessage: string;
}

export interface HudMandatoryBadge {
  id: string;
  label: string;
  actionId: string;
  mandatory: boolean;
  urgent: boolean;
}

export function resolveMandatoryHudBadges(input: HudSafetyInput): Array<HudMandatoryBadge> {
  const badges: Array<HudMandatoryBadge> = [];
  if (input.inputShareActive) {
    badges.push({
      id: 'stop_input_share',
      label: '停止控制',
      actionId: 'stop_input_share',
      mandatory: true,
      urgent: true
    });
  }
  if (input.micActive) {
    badges.push({
      id: 'mic_status',
      label: input.micMuted ? '麦克风已静音' : '收音中 · 静音',
      actionId: HudActionId.MIC_CONTROL,
      mandatory: true,
      urgent: false
    });
  }
  if (input.penActive) {
    badges.push({
      id: 'palm_rejection_quick',
      label: input.palmRejectionEnabled ? '仅笔防误触已开' : '仅笔防误触',
      actionId: HudActionId.PALM_REJECTION,
      mandatory: true,
      urgent: false
    });
  }
  if (input.faultPresent) {
    const prefix: string = input.faultMessage.trim().length > 0
      ? input.faultMessage.trim()
      : '连接异常';
    badges.push({
      id: 'fault_retry',
      label: `${prefix} · 重试`,
      actionId: HudActionId.RECONNECT,
      mandatory: true,
      urgent: true
    });
  }
  return badges;
}

export interface ResolvedHudBar {
  primaryActions: Array<HudActionId>;
  moreActions: Array<HudActionId>;
  mandatoryBadges: Array<HudMandatoryBadge>;
}

interface RawHudConfigDto {
  primaryActions?: Array<string>;
}

function isKnownHudActionId(value: string): boolean {
  for (let i: number = 0; i < HUD_ACTION_SPECS.length; i++) {
    if (HUD_ACTION_SPECS[i].id === value) {
      return true;
    }
  }
  return false;
}

export class HudConfigController {
  private primaryActions: Array<HudActionId>;

  constructor(customPrimary?: Array<HudActionId>) {
    if (customPrimary !== undefined && customPrimary.length > 0) {
      this.primaryActions = this.sanitizePrimary(customPrimary);
    } else {
      this.primaryActions = DEFAULT_HUD_PRIMARY_ACTIONS.slice();
    }
  }

  private sanitizePrimary(candidates: Array<HudActionId>): Array<HudActionId> {
    const out: Array<HudActionId> = [];
    for (let i: number = 0; i < candidates.length; i++) {
      const id: HudActionId = candidates[i];
      if (!isKnownHudActionId(id)) {
        continue;
      }
      if (out.indexOf(id) < 0 && out.length < 5) {
        out.push(id);
      }
    }
    if (out.indexOf(HudActionId.MORE) < 0) {
      if (out.length >= 5) {
        out[out.length - 1] = HudActionId.MORE;
      } else {
        out.push(HudActionId.MORE);
      }
    }
    return out;
  }

  getPrimaryActions(): Array<HudActionId> {
    return this.primaryActions.slice();
  }

  getMoreActions(): Array<HudActionId> {
    const out: Array<HudActionId> = [];
    for (let i: number = 0; i < DEFAULT_HUD_MORE_ACTIONS.length; i++) {
      const id: HudActionId = DEFAULT_HUD_MORE_ACTIONS[i];
      if (this.primaryActions.indexOf(id) < 0) {
        out.push(id);
      }
    }
    return out;
  }

  setPrimaryActions(nextPrimary: Array<HudActionId>): void {
    this.primaryActions = this.sanitizePrimary(nextPrimary);
  }

  resetDefaults(): void {
    this.primaryActions = DEFAULT_HUD_PRIMARY_ACTIONS.slice();
  }

  resolveBar(safety: HudSafetyInput): ResolvedHudBar {
    return {
      primaryActions: this.getPrimaryActions(),
      moreActions: this.getMoreActions(),
      mandatoryBadges: resolveMandatoryHudBadges(safety)
    };
  }

  serialize(): string {
    return JSON.stringify({ primaryActions: this.primaryActions });
  }

  static deserialize(raw: string): HudConfigController {
    if (!raw || raw.trim().length === 0) {
      return new HudConfigController();
    }
    try {
      const parsed: RawHudConfigDto = JSON.parse(raw) as RawHudConfigDto;
      if (parsed === null || typeof parsed !== 'object' || !Array.isArray(parsed.primaryActions)) {
        return new HudConfigController();
      }
      const ids: Array<HudActionId> = [];
      for (let i: number = 0; i < parsed.primaryActions.length; i++) {
        const value: string = parsed.primaryActions[i];
        if (typeof value === 'string' && isKnownHudActionId(value)) {
          ids.push(value as HudActionId);
        }
      }
      return new HudConfigController(ids);
    } catch (error) {
      return new HudConfigController();
    }
  }
}

// ---------------------------------------------------------------------------
// T33 / T34: Reduced Motion & Extreme Layout Helpers
// ---------------------------------------------------------------------------

export function clampDisplayTitle(raw: string, maxChars: number): string {
  if (maxChars <= 0) {
    return '';
  }
  const trimmed: string = raw.trim();
  if (trimmed.length === 0) {
    return '未命名设备';
  }
  const codePoints: Array<string> = [];
  let idx: number = 0;
  while (idx < trimmed.length) {
    const code: number = trimmed.charCodeAt(idx);
    if (code >= 0xD800 && code <= 0xDBFF && idx + 1 < trimmed.length) {
      const next: number = trimmed.charCodeAt(idx + 1);
      if (next >= 0xDC00 && next <= 0xDFFF) {
        codePoints.push(trimmed.substring(idx, idx + 2));
        idx += 2;
        continue;
      }
    }
    codePoints.push(trimmed.charAt(idx));
    idx += 1;
  }
  if (codePoints.length <= maxChars) {
    return trimmed;
  }
  if (maxChars === 1) {
    return '…';
  }
  return codePoints.slice(0, maxChars - 1).join('') + '…';
}

export function shouldAnimate(
  reducedMotion: boolean,
  isHighFrequencyOrEmergency: boolean
): boolean {
  if (reducedMotion || isHighFrequencyOrEmergency) {
    return false;
  }
  return true;
}

export function resolveAnimationDurationMs(
  reducedMotion: boolean,
  isHighFrequencyOrEmergency: boolean,
  normalDurationMs: number
): number {
  if (!shouldAnimate(reducedMotion, isHighFrequencyOrEmergency)) {
    return 0;
  }
  if (!Number.isFinite(normalDurationMs) || normalDurationMs <= 0) {
    return 0;
  }
  return Math.round(normalDurationMs);
}
