export interface EnginePerformanceStage {
  stage?: string;
  frames?: number;
  windowFrames?: number;
  windowElapsedNs?: number;
  windowFps?: number;
  epoch?: number;
  rollbackCount?: number;
  rollbackDetected?: boolean;
}

export interface EnginePerformanceCounter {
  cumulative?: number;
  window?: number;
  lastCompletedWindow?: number;
  epoch?: number;
  rollbackCount?: number;
  rollbackDetected?: boolean;
}

export interface EnginePerformanceRecovery {
  requests?: number;
  peerRequests?: number;
  congestionRequests?: number;
  clientRequests?: number;
  completed?: number;
  superseded?: number;
  pending?: number;
  lastWaitNs?: number;
  maxWaitNs?: number;
  epoch?: number;
  lastSource?: string;
}

export interface EnginePerformanceDisconnect {
  valid?: boolean;
  reason?: string;
  generation?: number;
  linkId?: number;
  atUnixMs?: number;
}

export interface EnginePerformanceReconnect {
  attempts?: number;
  completed?: number;
  lastDurationMs?: number;
  maxDurationMs?: number;
  lastSource?: string;
}

export interface EnginePerformanceDecoderJitter {
  pushAvgGapMs?: number;
  pushMaxGapMs?: number;
  outMinGapMs?: number;
  outAvgGapMs?: number;
  outMaxGapMs?: number;
  frames5s?: number;
  pushJitter2x?: number;
  pushJitter3x?: number;
  outJitter2x?: number;
  outJitter3x?: number;
  queueWaitAvgMs?: number;
  queueWaitMaxMs?: number;
  queueDepthMax?: number;
  winPushMaxGapMs?: number;
  winOutMinGapMs?: number;
  winOutAvgGapMs?: number;
  winOutMaxGapMs?: number;
  winFrames?: number;
  winPushJitter2x?: number;
  winPushJitter3x?: number;
  winOutJitter2x?: number;
  winOutJitter3x?: number;
  winQueueWaitMaxMs?: number;
}

export interface EnginePerformance {
  streamId?: number;
  generation?: number;
  capture?: EnginePerformanceStage;
  encode?: EnginePerformanceStage;
  hostSend?: EnginePerformanceStage;
  clientReceive?: EnginePerformanceStage;
  clientSubmit?: EnginePerformanceStage;
  clientRender?: EnginePerformanceStage;
  kf?: EnginePerformanceCounter;
  mftCong?: EnginePerformanceCounter;
  idrReject?: EnginePerformanceCounter;
  unrec?: EnginePerformanceCounter;
  udpBytes?: number;
  udpDataBytes?: number;
  udpFecBytes?: number;
  udpBytesWindow?: number;
  udpDataBytesWindow?: number;
  udpFecBytesWindow?: number;
  udpDatagramsReceived?: number;
  udpDatagramsAccepted?: number;
  tcpVideoBytes?: number;
  tcpVideoBytesWindow?: number;
  tcpTotalBytes?: number;
  tcpTotalBytesWindow?: number;
  tcpFallbackFrames?: number;
  tcpFallbackFramesWindow?: number;
  configuredMaxBitrateKbps?: number;
  targetBitrateKbps?: number;
  targetBitrateSource?: string;
  measuredRxBitrateKbps?: number;
  lanBitrateKbps?: number;
  recovery?: EnginePerformanceRecovery;
  lastDisconnect?: EnginePerformanceDisconnect;
  reconnect?: EnginePerformanceReconnect;
  mftCongApplicable?: boolean;
  decoderQueueOverflow?: number;
  decoderKeyframeSuperseded?: number;
  decoderIdrWaitRejects?: number;
  decoderJitter?: EnginePerformanceDecoderJitter;
}

export interface EngineSnapshot {
  session: string;
  failure: string;
  profile: string;
  codec: string;
  resolution: string;
  preferredCodec: string;
  preferredRefreshHz?: number;
  preferredRefreshLabel?: string;
  preferredResolution?: string;
  displayResolution?: string;
  displayRefreshHz?: number;
  rxBytes: number;
  lifecycle: string;
  surface: string;
  surface_generation?: number;
  framesReceived: number;
  framesDropped: number;
  decoderRendered: number;
  decoderKeyframesRendered?: number;
  decoderSubmitted: number;
  decoderDropped: number;
  decoderWaitingKeyframeDrops?: number;
  decoderWaitingForKeyframe?: boolean;
  decoderDeferredIdrPending?: boolean;
  decoderErrors?: number;
  decoderPushMaxGapMs?: number;
  decoderPushAvgGapMs?: number;
  decoderOutMinGapMs?: number;
  decoderOutAvgGapMs?: number;
  decoderOutMaxGapMs?: number;
  decoderFrames5s?: number;
  decoderPushJitter2x?: number;
  decoderPushJitter3x?: number;
  decoderOutJitter2x?: number;
  decoderOutJitter3x?: number;
  decoderQueueWaitAvgMs?: number;
  decoderQueueWaitMaxMs?: number;
  decoderQueueDepthMax?: number;
  decoderWinPushMaxGapMs?: number;
  decoderWinOutMinGapMs?: number;
  decoderWinOutAvgGapMs?: number;
  decoderWinOutMaxGapMs?: number;
  decoderWinFrames?: number;
  decodeAvgMs?: number;
  linkRttMs?: number;
  decoderOpens: number;
  decoderRecoveries?: number;
  inputSent: number;
  inputRejected: number;
  workMode?: number;
  workModeRejectionCount?: number;
  workModeAckRevision?: number;
  streamQualityPreset?: number;
  maxBitrateMbps?: number;
  colorProfileMode?: number;
  activeColorProfile?: number;
  clientSupportsHevcMain10?: boolean;
  clientSupportsHdr10Display?: boolean;
  dynamicRangeMode?: number;
  activeDynamicRange?: number;
  activePixelFormat?: string;
  hdrFallback8Bit?: boolean;
  hostSupportsMirrorDisplay?: boolean;
  hostSupportsStreamQuality?: boolean;
  hostSupportsStylusPen?: boolean;
  hostSupportsCanvasNativeTouch?: boolean;
  hostSupportsColorProfile?: boolean;
  hostSupportsHdr10?: boolean;
  hostSupportsMicUplink?: boolean;
  hostSupportsClipboardSync?: boolean;
  hostSupportsTextInput?: boolean;
  tabletTargetWidth?: number;
  tabletTargetHeight?: number;
  hostOs?: string;
  trackpadBackend?: string;
  inputCapabilities?: number;
  audioActive?: boolean;
  audioFillMs?: number;
  audioTargetMs?: number;
  audioRatePpm?: number;
  audioUnderruns?: number;
  audioTrims?: number;
  audioMode?: string;
  micRequested?: boolean;
  micActive?: boolean;
  micMuted?: boolean;
  micAecNsEnabled?: boolean;
  micDriverUnavailable?: boolean;
  micHostAck?: boolean;
  micRms?: number;
  micControlSeq?: number;
  micSessionGen?: number;
  micRequestGen?: number;
  transport?: string;
  lanIsUsbIp?: boolean;
  lanIp?: string;
  lanHostName?: string;
  lanFingerprint?: string;
  lanRttMs?: number;
  lanLossPct?: number;
  lanFecRecovered?: number;
  lanUnrecoverable?: number;
  lanBitrateKbps?: number;
  lanError?: string;
  performance?: EnginePerformance;
  error: string;
}

export interface CodecOption {
  value: string;
  title: string;
  subtitle: string;
}

export interface RefreshOption {
  value: number;
  title: string;
  subtitle: string;
}

export interface ResolutionOption {
  value: string;
  width: number;
  height: number;
  title: string;
  subtitle: string;
}

export const RESOLUTION_OPTIONS: Array<ResolutionOption> = [
  { value: 'auto', width: 0, height: 0, title: '自适应', subtitle: '跟随屏幕' },
  { value: '1280x720', width: 1280, height: 720, title: '1280×720', subtitle: '720p · 16:9' },
  { value: '1920x1080', width: 1920, height: 1080, title: '1920×1080', subtitle: '1080p · 16:9' },
  { value: '1920x1200', width: 1920, height: 1200, title: '1920×1200', subtitle: '1200p · 16:10' },
  { value: '2560x1440', width: 2560, height: 1440, title: '2560×1440', subtitle: '2K · 16:9' },
  { value: '2560x1600', width: 2560, height: 1600, title: '2560×1600', subtitle: '2.5K · 16:10' },
  { value: '2160x1440', width: 2160, height: 1440, title: '2160×1440', subtitle: '3:2 高清' },
  { value: 'custom', width: 0, height: 0, title: '自定义', subtitle: '手动输入' }
];

export const REFRESH_OPTIONS: Array<RefreshOption> = [
  { value: 0, title: '自动', subtitle: '跟随屏幕' },
  { value: 60, title: '60 Hz', subtitle: '标准' },
  { value: 5994, title: '59.94 Hz', subtitle: 'NTSC' },
  { value: 90, title: '90 Hz', subtitle: '流畅' },
  { value: 120, title: '120 Hz', subtitle: '高刷' },
  { value: 11988, title: '119.88 Hz', subtitle: '高刷 NTSC' },
  { value: 144, title: '144 Hz', subtitle: '极速' }
];

export const CODEC_OPTIONS: Array<CodecOption> = [
  { value: 'auto', title: '自动', subtitle: '优先 HEVC' },
  { value: 'hevc', title: 'HEVC', subtitle: 'H.265' },
  { value: 'h264', title: 'H.264', subtitle: 'AVC' }
];

export const LAN_FEC_OPTIONS: Array<RefreshOption> = [
  { value: 0, title: '自动', subtitle: '按丢包动态调整' },
  { value: 1, title: '高抗丢包', subtitle: '更强冗余保护' },
  { value: 2, title: '关闭', subtitle: '仅原始分片' }
];

export const STREAM_QUALITY_OPTIONS: Array<RefreshOption> = [
  { value: 0, title: '标准', subtitle: '低负载流畅' },
  { value: 1, title: '文字清晰', subtitle: '高码率锐利' }
];

export const MAX_BITRATE_OPTIONS: Array<RefreshOption> = [
  { value: 0, title: '自动', subtitle: '按画质自适应' },
  { value: 15, title: '15 Mbps', subtitle: '省流' },
  { value: 25, title: '25 Mbps', subtitle: '均衡' },
  { value: 45, title: '45 Mbps', subtitle: '高清' },
  { value: 60, title: '60 Mbps', subtitle: '超清' },
  { value: 80, title: '80 Mbps', subtitle: '极清' }
];

export function normalizeStreamQualityPreset(value: number): number {
  return value === 1 ? 1 : 0;
}

export function streamQualityDisplayName(preset: number): string {
  return normalizeStreamQualityPreset(preset) === 1 ? '文字清晰' : '标准';
}

export interface ConnectionHealthInput {
  connected: boolean;
  frameReady: boolean;
  channelLabel: string;
  rttMs: number;
  lossPct: number;
  fps: number;
  targetRefreshHz: number;
  decoderOutMaxGapMs: number;
  decoderPushMaxGapMs: number;
  decoderOutJitter3x?: number;
  decoderPushJitter3x?: number;
  waitingForKeyframe: boolean;
  recovering: boolean;
}

export interface ConnectionHealthResult {
  stabilityPct: number;
  title: string;
  subtitle: string;
  isUnstable: boolean;
  hasSevereJitter: boolean;
  hasModerateJitter: boolean;
  worstGapMs: number;
}

export function evaluateConnectionHealth(input: ConnectionHealthInput): ConnectionHealthResult {
  if (!input.connected) {
    return {
      stabilityPct: -1,
      title: '● 等待连接',
      subtitle: '请使用 USB 数据线直连，或在首页通过局域网配对电脑',
      isUnstable: false,
      hasSevereJitter: false,
      hasModerateJitter: false,
      worstGapMs: 0
    };
  }

  const rawHz: number = input.targetRefreshHz > 0 ? input.targetRefreshHz : 60;
  const effectiveHz: number = Math.max(24, Math.min(240, rawHz >= 1000 ? rawHz / 100 : rawHz));
  const idealIntervalMs: number = 1000 / effectiveHz;
  const outMax: number = input.decoderOutMaxGapMs > 0 ? input.decoderOutMaxGapMs : 0;
  const pushMax: number = input.decoderPushMaxGapMs > 0 ? input.decoderPushMaxGapMs : 0;
  const worstGapMs: number = Math.max(outMax, pushMax);
  const outJitter3x: number =
    input.decoderOutJitter3x !== undefined && input.decoderOutJitter3x > 0
      ? input.decoderOutJitter3x
      : 0;
  const pushJitter3x: number =
    input.decoderPushJitter3x !== undefined && input.decoderPushJitter3x > 0
      ? input.decoderPushJitter3x
      : 0;
  const maxJitter3x: number = Math.max(outJitter3x, pushJitter3x);
  const loss: number = input.lossPct > 0 ? input.lossPct : 0;
  const activeDynamicStream: boolean = input.frameReady && input.fps >= 15;
  const singleIdleWakeSpike: boolean =
    worstGapMs >= 500 && loss < 0.5 && maxJitter3x <= 1;
  const severeJitter: boolean =
    activeDynamicStream &&
    worstGapMs >= Math.max(35, idealIntervalMs * 3.0) &&
    !singleIdleWakeSpike;
  const moderateJitter: boolean =
    activeDynamicStream &&
    !severeJitter &&
    !singleIdleWakeSpike &&
    worstGapMs >= Math.max(26, idealIntervalMs * 2.2);

  let stabilityPct: number = Math.max(0, Math.min(100, Math.round(100 - loss)));
  if (input.recovering || input.waitingForKeyframe) {
    stabilityPct = Math.min(stabilityPct, 70);
  } else if (severeJitter) {
    const excessPenalty: number = Math.min(25, Math.round((worstGapMs / idealIntervalMs - 2) * 5));
    stabilityPct = Math.min(stabilityPct, Math.max(40, 85 - excessPenalty));
  } else if (moderateJitter) {
    stabilityPct = Math.min(stabilityPct, 91);
  }

  const ch: string = input.channelLabel;
  if (input.waitingForKeyframe || input.recovering) {
    return {
      stabilityPct: stabilityPct,
      title: '● 存在波动',
      subtitle: input.waitingForKeyframe
        ? `${ch} · 正在等待关键帧恢复画面`
        : `${ch} · 正在恢复画面连接`,
      isUnstable: true,
      hasSevereJitter: severeJitter,
      hasModerateJitter: moderateJitter,
      worstGapMs: worstGapMs
    };
  }

  if (severeJitter) {
    return {
      stabilityPct: stabilityPct,
      title: '● 存在波动',
      subtitle: `${ch} · 帧间隔波动较大（峰值 ${worstGapMs.toFixed(1)} ms）`,
      isUnstable: true,
      hasSevereJitter: true,
      hasModerateJitter: false,
      worstGapMs: worstGapMs
    };
  }

  if (input.frameReady && !moderateJitter &&
      (input.rttMs < 0 || input.rttMs <= 15) && stabilityPct >= 98) {
    return {
      stabilityPct: stabilityPct,
      title: '● 连接非常稳定',
      subtitle: input.fps > 0 ? `${ch} · ${input.fps} FPS 流畅运行` : `${ch} · 正在同步画面参数`,
      isUnstable: false,
      hasSevereJitter: false,
      hasModerateJitter: false,
      worstGapMs: worstGapMs
    };
  }

  if (input.frameReady && (input.rttMs < 0 || input.rttMs <= 35) && stabilityPct >= 91) {
    return {
      stabilityPct: stabilityPct,
      title: '● 连接良好',
      subtitle: moderateJitter
        ? `${ch} · ${input.fps > 0 ? `${input.fps} FPS · ` : ''}帧间隔偶有波动（峰值 ${worstGapMs.toFixed(1)} ms）`
        : (input.fps > 0 ? `${ch} · ${input.fps} FPS 稳定运行` : `${ch} · 正在同步画面参数`),
      isUnstable: false,
      hasSevereJitter: false,
      hasModerateJitter: moderateJitter,
      worstGapMs: worstGapMs
    };
  }

  return {
    stabilityPct: stabilityPct,
    title: '● 存在波动',
    subtitle: input.frameReady && input.fps > 0
      ? `${ch} · ${input.fps} FPS · 链路存在波动`
      : `${ch} · 正在同步画面参数`,
    isUnstable: true,
    hasSevereJitter: false,
    hasModerateJitter: moderateJitter,
    worstGapMs: worstGapMs
  };
}

export function normalizeMaxBitrateMbps(value: number): number {
  if (!Number.isFinite(value) || value <= 0) {
    return 0;
  }
  return Math.min(120, Math.max(5, Math.round(value)));
}

export function maxBitrateDisplayName(mbps: number): string {
  const normalized: number = normalizeMaxBitrateMbps(mbps);
  return normalized === 0 ? '自动' : `${normalized} Mbps`;
}

export const COLOR_PROFILE_OPTIONS: Array<RefreshOption> = [
  { value: 0, title: '自动', subtitle: '按源自适应' },
  { value: 1, title: '标准 sRGB', subtitle: 'BT.709' },
  { value: 2, title: '广色域 P3', subtitle: 'Display P3' }
];

function normalizeMode12(value: number): number {
  return value === 1 || value === 2 ? value : 0;
}

function refreshOptionTitle(options: Array<RefreshOption>, value: number): string {
  const found: RefreshOption | undefined =
    options.find((item: RefreshOption) => item.value === value);
  return found !== undefined ? found.title : options[0].title;
}

export function normalizeColorProfileMode(value: number): number {
  return normalizeMode12(value);
}

export function colorProfileDisplayName(mode: number): string {
  return refreshOptionTitle(COLOR_PROFILE_OPTIONS, normalizeMode12(mode));
}

export const DYNAMIC_RANGE_OPTIONS: Array<RefreshOption> = [
  { value: 0, title: '关闭（8-bit）', subtitle: '默认低功耗' },
  { value: 1, title: '10-bit SDR', subtitle: '消除色带' },
  { value: 2, title: '真 HDR', subtitle: 'HDR10 PQ' }
];

export function normalizeDynamicRangeMode(value: number): number {
  return normalizeMode12(value);
}

export function dynamicRangeDisplayName(mode: number): string {
  return refreshOptionTitle(DYNAMIC_RANGE_OPTIONS, normalizeMode12(mode));
}

export function formatCodecWithBitDepth(
  codec: string,
  pixelFormat: string,
  activeDynamicRange: number
): string {
  const base: string = codec.length > 0 ? codec : '--';
  if (pixelFormat === 'p010' && codec.length > 0) {
    return activeDynamicRange === 2 ? `${base} 10-bit HDR` : `${base} 10-bit`;
  }
  return base;
}

export const SAFE_AREA_OPTIONS: Array<CodecOption> = [
  { value: 'auto', title: '自动避让', subtitle: '避开挖孔与四角' },
  { value: 'symmetric', title: '对称居中', subtitle: '左右对称留边' },
  { value: 'fullscreen', title: '全屏铺满', subtitle: '无安全区内缩' }
];

export const DISPLAY_ORIENTATION_OPTIONS: Array<CodecOption> = [
  { value: 'landscape', title: '横屏', subtitle: '默认横向扩展' },
  { value: 'portrait', title: '竖屏', subtitle: '纵向阅读与代码' },
  { value: 'auto', title: '自动旋转', subtitle: '跟随设备方向' }
];

export function orientationDisplayName(value: string): string {
  if (value === 'portrait') {
    return '竖屏';
  }
  if (value === 'auto') {
    return '自动旋转';
  }
  return '横屏';
}

export const TRACKPAD_SPEED_MIN: number = 0.4;
export const TRACKPAD_SPEED_MAX: number = 3.5;
export const TRACKPAD_SPEED_STEP: number = 0.05;
export const DEFAULT_TRACKPAD_SPEED: number = 1.8;

export const TRACKPAD_SCROLL_SPEED_MIN: number = 0.3;
export const TRACKPAD_SCROLL_SPEED_MAX: number = 3.0;
export const TRACKPAD_SCROLL_SPEED_STEP: number = 0.05;
export const DEFAULT_TRACKPAD_SCROLL_SPEED: number = 1.0;

function normalizeSpeedStep(value: number, min: number, max: number, fallback: number): number {
  if (!Number.isFinite(value)) {
    return fallback;
  }
  const clamped: number = Math.min(max, Math.max(min, value));
  return Math.round(clamped * 20) / 20;
}

export function normalizeTrackpadSpeed(value: number): number {
  return normalizeSpeedStep(value, TRACKPAD_SPEED_MIN, TRACKPAD_SPEED_MAX, DEFAULT_TRACKPAD_SPEED);
}

export function formatTrackpadSpeed(value: number): string {
  return `${normalizeTrackpadSpeed(value).toFixed(2)}×`;
}

export function normalizeTrackpadScrollSpeed(value: number): number {
  return normalizeSpeedStep(
    value, TRACKPAD_SCROLL_SPEED_MIN, TRACKPAD_SCROLL_SPEED_MAX, DEFAULT_TRACKPAD_SCROLL_SPEED
  );
}

export function formatTrackpadScrollSpeed(value: number): string {
  return `${normalizeTrackpadScrollSpeed(value).toFixed(2)}×`;
}

export function encodeTrackpadScrollSpeedForWire(value: number): number {
  return Math.round(normalizeTrackpadScrollSpeed(value) * 1000);
}

export interface DiagnosticRow {
  label: string;
  value: string;
}

export type Page = 'home' | 'modes' | 'settings' | 'diagnostics' | 'about' | 'display' | 'keyboard' | 'drawing_tablet';

export function shouldReturnHomeOnDisconnect(
  page: string,
  linkConnected: boolean,
  disconnected: boolean,
  lanSessionActive: boolean,
  displayReconnectPending: boolean
): boolean {
  const isDevicePage: boolean =
    page === 'modes' ||
    page === 'mode_grid' ||
    page === 'display' ||
    page === 'keyboard' ||
    page === 'keyboard_trackpad' ||
    page === 'drawing_tablet';
  if (!isDevicePage || displayReconnectPending) {
    return false;
  }
  return disconnected || (!linkConnected && !lanSessionActive);
}
export type SettingsCategory =
  'video' | 'screen' | 'link' | 'touch' | 'stylus' | 'audio' | 'clipboard' | 'ui' | 'diag' | 'about';

export interface SettingsCategoryItem {
  id: SettingsCategory;
  title: string;
}

export const SETTINGS_CATEGORIES: Array<SettingsCategoryItem> = [
  { id: 'video', title: '视频' },
  { id: 'screen', title: '画面' },
  { id: 'link', title: '连接' },
  { id: 'touch', title: '触控' },
  { id: 'stylus', title: '手写笔' },
  { id: 'audio', title: '音频' },
  { id: 'clipboard', title: '剪贴板' },
  { id: 'ui', title: '界面' },
  { id: 'diag', title: '诊断' },
  { id: 'about', title: '关于' }
];

export function codecDisplayName(value: string): string {
  if (value === 'hevc') {
    return 'HEVC (H.265)';
  }
  if (value === 'h264') {
    return 'H.264 (AVC)';
  }
  return '自动（优先 HEVC）';
}

export function refreshDisplayName(encodedHz: number): string {
  const found: RefreshOption | undefined =
    REFRESH_OPTIONS.find((item: RefreshOption) => item.value === encodedHz);
  return found !== undefined ? found.title : '自动';
}

export function normalizeResolutionKey(value: string): string {
  const found: ResolutionOption | undefined =
    RESOLUTION_OPTIONS.find((item: ResolutionOption) => item.value === value);
  return found !== undefined ? found.value : 'auto';
}

export function resolveTargetResolutionDims(
  preferredResolution: string,
  customWidth: number,
  customHeight: number,
  portrait: boolean = false
): Array<number> {
  const key: string = normalizeResolutionKey(preferredResolution);
  if (key === 'auto') {
    return [0, 0];
  }
  let landW: number = 0;
  let landH: number = 0;
  if (key === 'custom') {
    const w: number = Math.min(3840, Math.max(640, Math.round(customWidth))) & ~1;
    const h: number = Math.min(2160, Math.max(480, Math.round(customHeight))) & ~1;
    landW = Math.max(w, h);
    landH = Math.min(w, h);
  } else {
    const found: ResolutionOption | undefined =
      RESOLUTION_OPTIONS.find((item: ResolutionOption) => item.value === key);
    if (found !== undefined) {
      landW = found.width;
      landH = found.height;
    }
  }
  if (landW <= 0 || landH <= 0) {
    return [0, 0];
  }
  return portrait ? [landH, landW] : [landW, landH];
}

export function resolutionDisplayName(
  preferredResolution: string,
  customWidth: number,
  customHeight: number
): string {
  const key: string = normalizeResolutionKey(preferredResolution);
  if (key === 'auto') {
    return '自适应（跟随屏幕）';
  }
  if (key === 'custom') {
    const dims: Array<number> = resolveTargetResolutionDims(preferredResolution, customWidth, customHeight);
    return `自定义（${dims[0]}×${dims[1]}）`;
  }
  const found: ResolutionOption | undefined =
    RESOLUTION_OPTIONS.find((item: ResolutionOption) => item.value === key);
  return found !== undefined ? found.title : '自适应';
}

export type WorkModeId = 'extend_display' | 'mirror_display' | 'keyboard_trackpad' | 'drawing_tablet';

export type ModeLaunchEntryId = WorkModeId | 'vibe_coding';

export const MODE_ORDER_STORAGE_KEY_TABLET: string = 'deskMateModeOrderTablet';
export const MODE_ORDER_STORAGE_KEY_PHONE: string = 'deskMateModeOrderPhone';
export const PER_HOST_MODE_MEMORY_STORAGE_KEY: string = 'deskMatePerHostModeMemory';
export const HUD_PRIMARY_ACTIONS_STORAGE_KEY: string = 'deskMateHudPrimaryActions';

export const HARMONY_TABLET_DEFAULT_MODE_ORDER: Array<ModeLaunchEntryId> = [
  'extend_display',
  'mirror_display',
  'drawing_tablet',
  'keyboard_trackpad',
  'vibe_coding'
];

export const HARMONY_PHONE_DEFAULT_MODE_ORDER: Array<ModeLaunchEntryId> = [
  'keyboard_trackpad',
  'vibe_coding',
  'mirror_display',
  'extend_display'
];

export function defaultHarmonyModeOrder(isPhone: boolean): Array<ModeLaunchEntryId> {
  return (isPhone ? HARMONY_PHONE_DEFAULT_MODE_ORDER : HARMONY_TABLET_DEFAULT_MODE_ORDER).slice();
}

export function isValidHarmonyModeEntry(id: string, isPhone: boolean): boolean {
  if (id === 'extend_display' || id === 'mirror_display' || id === 'keyboard_trackpad' || id === 'vibe_coding') {
    return true;
  }
  if (id === 'drawing_tablet') {
    return !isPhone;
  }
  return false;
}

export function normalizeHarmonyModeOrder(raw: Array<string>, isPhone: boolean): Array<ModeLaunchEntryId> {
  const defaults: Array<ModeLaunchEntryId> = defaultHarmonyModeOrder(isPhone);
  const out: Array<ModeLaunchEntryId> = [];
  for (let i: number = 0; i < raw.length; i++) {
    const candidate: string = typeof raw[i] === 'string' ? raw[i].trim() : '';
    if (!isValidHarmonyModeEntry(candidate, isPhone)) {
      continue;
    }
    const typed: ModeLaunchEntryId = candidate as ModeLaunchEntryId;
    if (out.indexOf(typed) < 0) {
      out.push(typed);
    }
  }
  for (let i: number = 0; i < defaults.length; i++) {
    if (out.indexOf(defaults[i]) < 0) {
      out.push(defaults[i]);
    }
  }
  return out;
}

interface RawHarmonyModeOrderDto {
  order?: Array<string>;
}

export function parseHarmonyModeOrderJson(rawJson: string, isPhone: boolean): Array<ModeLaunchEntryId> {
  if (!rawJson || rawJson.trim().length === 0) {
    return defaultHarmonyModeOrder(isPhone);
  }
  try {
    const parsed: RawHarmonyModeOrderDto = JSON.parse(rawJson) as RawHarmonyModeOrderDto;
    if (parsed !== null && typeof parsed === 'object' && Array.isArray(parsed.order)) {
      return normalizeHarmonyModeOrder(parsed.order, isPhone);
    }
  } catch (_err) {
    // Fallback to default form-factor order.
  }
  return defaultHarmonyModeOrder(isPhone);
}

export function serializeHarmonyModeOrder(order: Array<ModeLaunchEntryId>): string {
  return JSON.stringify({ order: order });
}

export function isHarmonyModeOrderCustomized(order: Array<ModeLaunchEntryId>, isPhone: boolean): boolean {
  const defaults: Array<ModeLaunchEntryId> = defaultHarmonyModeOrder(isPhone);
  if (order.length !== defaults.length) {
    return true;
  }
  for (let i: number = 0; i < defaults.length; i++) {
    if (order[i] !== defaults[i]) {
      return true;
    }
  }
  return false;
}

export function moveHarmonyModeOrderItem(
  order: Array<ModeLaunchEntryId>,
  fromIndex: number,
  toIndex: number
): Array<ModeLaunchEntryId> {
  if (fromIndex < 0 || fromIndex >= order.length || toIndex < 0 || toIndex >= order.length || fromIndex === toIndex) {
    return order.slice();
  }
  const next: Array<ModeLaunchEntryId> = order.slice();
  const moved: ModeLaunchEntryId = next[fromIndex];
  next.splice(fromIndex, 1);
  next.splice(toIndex, 0, moved);
  return next;
}

export function harmonyModeLaunchTitle(entryId: string): string {
  if (entryId === 'extend_display') {
    return '扩展副屏';
  }
  if (entryId === 'mirror_display') {
    return '镜像主屏';
  }
  if (entryId === 'drawing_tablet') {
    return '数位板';
  }
  if (entryId === 'keyboard_trackpad') {
    return '键盘与触控板';
  }
  if (entryId === 'vibe_coding') {
    return 'Vibe Coding';
  }
  return '';
}

export interface PerHostModeMemoryRecord {
  hostId: string;
  modeId: string;
}

export function parsePerHostModeMemoryJson(rawJson: string): Array<PerHostModeMemoryRecord> {
  if (!rawJson || rawJson.trim().length === 0) {
    return [];
  }
  try {
    const parsed: Object = JSON.parse(rawJson) as Object;
    if (!Array.isArray(parsed)) {
      return [];
    }
    const items: Array<PerHostModeMemoryRecord> = parsed as Array<PerHostModeMemoryRecord>;
    const out: Array<PerHostModeMemoryRecord> = [];
    for (let i: number = 0; i < items.length; i++) {
      const entry: PerHostModeMemoryRecord = items[i];
      if (entry === null || entry === undefined) {
        continue;
      }
      const hostId: string = typeof entry.hostId === 'string' ? entry.hostId.trim() : '';
      const modeId: string = typeof entry.modeId === 'string' ? entry.modeId.trim() : '';
      if (hostId.length > 0 && modeId.length > 0 && isValidHarmonyModeEntry(modeId, false)) {
        out.push({ hostId: hostId, modeId: modeId });
      }
    }
    return out;
  } catch (_err) {
    return [];
  }
}

export function lookupPerHostLastMode(rawJson: string, hostId: string, isPhone: boolean): string {
  const key: string = hostId.trim();
  if (key.length === 0) {
    return '';
  }
  const records: Array<PerHostModeMemoryRecord> = parsePerHostModeMemoryJson(rawJson);
  for (let i: number = 0; i < records.length; i++) {
    if (records[i].hostId === key) {
      return isValidHarmonyModeEntry(records[i].modeId, isPhone) ? records[i].modeId : '';
    }
  }
  return '';
}

export function upsertPerHostLastModeJson(rawJson: string, hostId: string, modeId: string): string {
  const key: string = hostId.trim();
  const mode: string = modeId.trim();
  if (key.length === 0 || !isValidHarmonyModeEntry(mode, false)) {
    return rawJson;
  }
  const records: Array<PerHostModeMemoryRecord> = parsePerHostModeMemoryJson(rawJson);
  const next: Array<PerHostModeMemoryRecord> = [{ hostId: key, modeId: mode }];
  for (let i: number = 0; i < records.length && next.length < 24; i++) {
    if (records[i].hostId !== key) {
      next.push(records[i]);
    }
  }
  return JSON.stringify(next);
}

export interface WorkModeItem {
  id: WorkModeId;
  title: string;
  description: string;
  tag: string;
  iconName: string;
  primary: boolean;
  available: boolean;
  requiresLandscape: boolean;
}

export type HostOsType = 'macos' | 'windows' | 'desktop';
export type HostChannelType = 'usb' | 'lan';
export type HostConnectionStatus = 'online' | 'authorizing' | 'disconnected' | 'error' | 'offline';

export interface HostDeviceItem {
  id: string;
  name: string;
  os: HostOsType;
  channel: HostChannelType;
  channelLabel: string;
  status: HostConnectionStatus;
  metaText: string;
  lastConnectedAt: number;
  lastResolution: string;
  lastCodec: string;
}

export interface RecentHostRecord {
  id: string;
  name: string;
  os: HostOsType;
  channel: HostChannelType;
  lastConnectedAt: number;
  lastResolution: string;
  lastCodec: string;
}

export const PRIMARY_USB_HOST_ID: string = 'usb-host-primary';
export const PRIMARY_USB_HOST_NAME: string = '桌伴电脑主机';

export const WORK_MODE_CATALOG: Array<WorkModeItem> = [
  {
    id: 'extend_display',
    title: '扩展副屏',
    description: '把平板变成电脑的第二块屏幕',
    tag: '默认推荐',
    iconName: 'display',
    primary: true,
    available: true,
    requiresLandscape: true
  },
  {
    id: 'mirror_display',
    title: '镜像主屏',
    description: '同步显示电脑屏幕',
    tag: '镜像模式',
    iconName: 'display',
    primary: false,
    available: true,
    requiresLandscape: true
  },
  {
    id: 'drawing_tablet',
    title: '数位板',
    description: '在平板上用笔，在电脑上看画面',
    tag: '绘画模式',
    iconName: 'touch',
    primary: false,
    available: true,
    requiresLandscape: true
  },
  {
    id: 'keyboard_trackpad',
    title: '键盘与触控板',
    description: '用手机或平板操控电脑',
    tag: '外设模式',
    iconName: 'touch',
    primary: false,
    available: true,
    requiresLandscape: true
  }
];

export const LEGACY_WORK_MODE_SEARCH_ALIASES: Array<string> = [
  '无线触控板',
  '数位屏画板'
];

export function findWorkModeById(id: string): WorkModeItem | undefined {
  return WORK_MODE_CATALOG.find((item: WorkModeItem) => item.id === id);
}

export function buildWorkModesForState(
  linkState: string,
  frameReady: boolean,
  disconnected: boolean,
  isPhone: boolean,
  hostSupportsMirrorDisplay: boolean = true,
  hostSupportsStylusPen: boolean = true
): Array<WorkModeItem> {
  const result: Array<WorkModeItem> = [];
  for (let i: number = 0; i < WORK_MODE_CATALOG.length; i++) {
    const item: WorkModeItem = WORK_MODE_CATALOG[i];
    if (item.id === 'drawing_tablet' && isPhone) {
      continue;
    }
    let tag: string = item.tag;
    let description: string = item.description;
    let available: boolean = item.available;
    if (item.id === 'extend_display') {
      if (linkState === 'error') {
        tag = '需重试';
        description = '点击重试 USB 连接并恢复扩展桌面';
      } else if (disconnected) {
        tag = '可重连';
        description = '无需拔插数据线 · 点击重新连接扩展桌面';
      } else if (frameReady) {
        tag = isPhone ? '自动横屏' : '默认推荐';
        description = '独立扩展桌面 · 支持触控与音频同步';
      } else if (linkState === 'connected') {
        tag = '准备中';
        description = '正在同步虚拟屏分辨率与首帧画面';
      }
    } else if (item.id === 'mirror_display') {
      if (linkState === 'error') {
        tag = '需重试';
      } else if (disconnected) {
        tag = '重连可用';
      } else if (linkState === 'connected' && !hostSupportsMirrorDisplay) {
        tag = '需更新主机';
        description = '请升级电脑端桌伴至最新版本以启用镜像主屏';
        available = false;
      } else if (frameReady) {
        tag = isPhone ? '自动横屏' : '镜像模式';
      } else if (linkState === 'connected') {
        tag = '准备中';
      } else {
        tag = '待连接';
      }
    } else if (item.id === 'keyboard_trackpad') {
      if (linkState === 'error') {
        tag = '需重试';
      } else if (disconnected) {
        tag = '重连可用';
      } else if (linkState === 'connected') {
        tag = isPhone ? '自动横屏' : '外设模式';
      } else {
        tag = '待连接';
      }
    } else if (item.id === 'drawing_tablet') {
      if (linkState === 'error') {
        tag = '需重试';
      } else if (disconnected) {
        tag = '重连可用';
      } else if (linkState === 'connected' && !hostSupportsStylusPen) {
        tag = '需更新主机';
        description = '请升级电脑端桌伴至最新版本以启用数位板模式';
        available = false;
      } else if (linkState === 'connected') {
        tag = '绘画模式';
      } else {
        tag = '待连接';
      }
    }
    result.push({
      id: item.id,
      title: item.title,
      description: description,
      tag: tag,
      iconName: item.iconName,
      primary: item.primary,
      available: available,
      requiresLandscape: item.requiresLandscape
    });
  }
  return result;
}

interface RawRecentHost {
  id?: string;
  name?: string;
  os?: string;
  channel?: string;
  lastConnectedAt?: number;
  lastResolution?: string;
  lastCodec?: string;
}

function normalizeHostOs(value: string | undefined): HostOsType {
  if (value === 'macos' || value === 'windows') {
    return value;
  }
  return 'desktop';
}

function normalizeHostChannel(value: string | undefined): HostChannelType {
  if (value === 'lan') {
    return 'lan';
  }
  return 'usb';
}

function isCanonicalUsbHostId(id: string): boolean {
  return id.startsWith('usb:macos:') || id.startsWith('usb:windows:') || id.startsWith('usb:desktop:');
}

function isGenericHostDisplayName(name: string): boolean {
  const trimmed: string = name.trim();
  return trimmed.length === 0 ||
    trimmed === PRIMARY_USB_HOST_NAME ||
    trimmed === 'Mac 电脑' ||
    trimmed === 'Windows 电脑' ||
    trimmed === 'DeskMate' ||
    trimmed === 'DeskMate Extended Display';
}

function normalizeHostNameKey(name: string): string {
  return name.trim().toLowerCase();
}

function areCompatibleHostOs(a: HostOsType, b: HostOsType): boolean {
  return a === b || a === 'desktop' || b === 'desktop';
}

export function isSameRecentHost(a: RecentHostRecord, b: RecentHostRecord): boolean {
  if (a.id === b.id) {
    return true;
  }
  if (a.channel !== b.channel) {
    return false;
  }
  if (!areCompatibleHostOs(a.os, b.os)) {
    return false;
  }
  const aGenericName: boolean = isGenericHostDisplayName(a.name);
  const bGenericName: boolean = isGenericHostDisplayName(b.name);
  if (!aGenericName && !bGenericName &&
      normalizeHostNameKey(a.name) === normalizeHostNameKey(b.name)) {
    return true;
  }
  if ((a.id === PRIMARY_USB_HOST_ID && aGenericName) ||
      (b.id === PRIMARY_USB_HOST_ID && bGenericName)) {
    return true;
  }
  return false;
}

function mergeRecentHostRecords(preferred: RecentHostRecord, fallback: RecentHostRecord): RecentHostRecord {
  const usePreferredId: boolean = isCanonicalUsbHostId(preferred.id) || !isCanonicalUsbHostId(fallback.id);
  const usePreferredName: boolean = !isGenericHostDisplayName(preferred.name) || isGenericHostDisplayName(fallback.name);
  return {
    id: usePreferredId ? preferred.id : fallback.id,
    name: usePreferredName ? preferred.name : fallback.name,
    os: preferred.os !== 'desktop' ? preferred.os : fallback.os,
    channel: preferred.channel,
    lastConnectedAt: Math.max(preferred.lastConnectedAt, fallback.lastConnectedAt),
    lastResolution: preferred.lastResolution.length > 0 ? preferred.lastResolution : fallback.lastResolution,
    lastCodec: preferred.lastCodec.length > 0 ? preferred.lastCodec : fallback.lastCodec
  };
}

export function parseRecentHostsJson(raw: string): Array<RecentHostRecord> {
  if (!raw || raw.trim().length === 0) {
    return [];
  }
  try {
    const parsed: Object = JSON.parse(raw) as Object;
    if (!Array.isArray(parsed)) {
      return [];
    }
    const items: Array<RawRecentHost> = parsed as Array<RawRecentHost>;
    const out: Array<RecentHostRecord> = [];
    for (let i: number = 0; i < items.length; i++) {
      const entry: RawRecentHost = items[i];
      if (entry === undefined || entry === null) {
        continue;
      }
      const id: string = typeof entry.id === 'string' ? entry.id.trim() : '';
      const name: string = typeof entry.name === 'string' ? entry.name.trim() : '';
      if (id.length === 0 || name.length === 0) {
        continue;
      }
      const ts: number =
        typeof entry.lastConnectedAt === 'number' && Number.isFinite(entry.lastConnectedAt) && entry.lastConnectedAt > 0
          ? Math.round(entry.lastConnectedAt)
          : 0;
      const lastResolution: string = typeof entry.lastResolution === 'string' ? entry.lastResolution.trim() : '';
      const lastCodec: string = typeof entry.lastCodec === 'string' ? entry.lastCodec.trim() : '';
      const candidate: RecentHostRecord = {
        id: id,
        name: name,
        os: normalizeHostOs(entry.os),
        channel: normalizeHostChannel(entry.channel),
        lastConnectedAt: ts,
        lastResolution: lastResolution,
        lastCodec: lastCodec
      };
      let merged: boolean = false;
      for (let j: number = 0; j < out.length; j++) {
        if (isSameRecentHost(out[j], candidate)) {
          out[j] = candidate.lastConnectedAt > out[j].lastConnectedAt
            ? mergeRecentHostRecords(candidate, out[j])
            : mergeRecentHostRecords(out[j], candidate);
          merged = true;
          break;
        }
      }
      if (!merged && out.length < 6) {
        out.push(candidate);
      }
    }
    return out;
  } catch (error) {
    return [];
  }
}

export function serializeRecentHosts(records: Array<RecentHostRecord>): string {
  return JSON.stringify(records);
}

export function upsertRecentHost(
  records: Array<RecentHostRecord>,
  next: RecentHostRecord,
  maxCount: number = 6
): Array<RecentHostRecord> {
  const limit: number = maxCount > 0 ? maxCount : 6;
  let mergedNext: RecentHostRecord = next;
  const rest: Array<RecentHostRecord> = [];
  for (let i: number = 0; i < records.length; i++) {
    const item: RecentHostRecord = records[i];
    if (isSameRecentHost(item, mergedNext)) {
      mergedNext = mergeRecentHostRecords(mergedNext, item);
    } else {
      rest.push(item);
    }
  }
  const out: Array<RecentHostRecord> = [mergedNext];
  for (let i: number = 0; i < rest.length && out.length < limit; i++) {
    out.push(rest[i]);
  }
  return out;
}

export function removeRecentHost(
  records: Array<RecentHostRecord>,
  targetId: string
): Array<RecentHostRecord> {
  const out: Array<RecentHostRecord> = [];
  for (let i: number = 0; i < records.length; i++) {
    if (records[i].id !== targetId) {
      out.push(records[i]);
    }
  }
  return out;
}

export function hostOsDisplayName(os: HostOsType): string {
  if (os === 'macos') {
    return 'macOS';
  }
  if (os === 'windows') {
    return 'Windows';
  }
  return '桌面主机';
}

export function hostChannelDisplayName(channel: HostChannelType): string {
  return channel === 'lan' ? '局域网' : 'USB 直连';
}

function padTwoDigits(value: number): string {
  return value < 10 ? `0${value}` : `${value}`;
}

export function formatRelativeConnectedTime(timestampMs: number, nowMs: number): string {
  if (!Number.isFinite(timestampMs) || timestampMs <= 0) {
    return '最近';
  }
  const diffMs: number = Math.max(0, nowMs - timestampMs);
  if (diffMs < 60 * 1000) {
    return '刚刚';
  }
  if (diffMs < 60 * 60 * 1000) {
    const minutes: number = Math.max(1, Math.floor(diffMs / (60 * 1000)));
    return `${minutes} 分钟前`;
  }
  const target: Date = new Date(timestampMs);
  const nowDate: Date = new Date(nowMs);
  const hhmm: string = `${padTwoDigits(target.getHours())}:${padTwoDigits(target.getMinutes())}`;
  const startOfToday: number = new Date(nowDate.getFullYear(), nowDate.getMonth(), nowDate.getDate()).getTime();
  const startOfTarget: number = new Date(target.getFullYear(), target.getMonth(), target.getDate()).getTime();
  const dayDiff: number = Math.round((startOfToday - startOfTarget) / (24 * 60 * 60 * 1000));
  if (dayDiff === 0) {
    return `今天 ${hhmm}`;
  }
  if (dayDiff === 1) {
    return `昨天 ${hhmm}`;
  }
  if (dayDiff > 1 && dayDiff <= 6) {
    return `${dayDiff} 天前`;
  }
  return `${target.getMonth() + 1}月${target.getDate()}日 ${hhmm}`;
}

export interface ResolvedUsbHostIdentity {
  id: string;
  name: string;
  os: HostOsType;
}

function fnv1a32Hex(input: string): string {
  let hash: number = 0x811c9dc5;
  for (let i: number = 0; i < input.length; i++) {
    hash ^= input.charCodeAt(i) & 0xff;
    hash = Math.imul(hash, 0x01000193) >>> 0;
  }
  return hash.toString(16).padStart(8, '0');
}

function isGenericHostSerial(serial: string): boolean {
  const lower: string = serial.toLowerCase();
  return lower.length === 0 ||
    lower === '1.0' ||
    lower === '0' ||
    lower === 'unknown' ||
    lower === 'deskmate';
}

function isGenericHostDescription(desc: string): boolean {
  return desc.length === 0 ||
    desc === 'Wired extended display for HarmonyOS devices' ||
    desc === 'DeskMate Extended Display' ||
    desc === 'DeskMate';
}

export function resolveUsbHostIdentity(
  serial: string | undefined,
  description: string | undefined,
  fallbackOs?: string
): ResolvedUsbHostIdentity {
  const trimmedSerial: string = serial !== undefined ? serial.trim() : '';
  const trimmedDesc: string = description !== undefined ? description.trim() : '';

  let os: HostOsType = 'desktop';
  let id: string = '';

  if (trimmedSerial.startsWith('dm:v1:')) {
    const parts: Array<string> = trimmedSerial.split(':');
    if (parts.length >= 4 && parts[3].length > 0) {
      const osPart: string = parts[2];
      if (osPart === 'macos') {
        os = 'macos';
      } else if (osPart === 'windows') {
        os = 'windows';
      }
      id = `usb:${os}:${parts[3]}`;
    }
  } else if (!isGenericHostSerial(trimmedSerial)) {
    id = `usb:${trimmedSerial}`;
  }

  if (os === 'desktop' && fallbackOs !== undefined) {
    if (fallbackOs === 'macos') {
      os = 'macos';
    } else if (fallbackOs === 'windows') {
      os = 'windows';
    }
  }

  let parsedName: string = '';
  if (trimmedDesc.startsWith('DeskMate · ')) {
    parsedName = trimmedDesc.substring('DeskMate · '.length).trim();
  } else if (trimmedDesc.startsWith('DeskMate - ')) {
    parsedName = trimmedDesc.substring('DeskMate - '.length).trim();
  } else if (!isGenericHostDescription(trimmedDesc)) {
    parsedName = trimmedDesc;
  }

  if (id.length === 0 && parsedName.length > 0) {
    id = `usb:name:${fnv1a32Hex(parsedName.toLowerCase())}`;
  }
  if (id.length === 0) {
    id = PRIMARY_USB_HOST_ID;
  }

  let name: string = parsedName;
  if (name.length === 0) {
    if (os === 'macos') {
      name = 'Mac 电脑';
    } else if (os === 'windows') {
      name = 'Windows 电脑';
    } else {
      name = PRIMARY_USB_HOST_NAME;
    }
  }

  return { id, name, os };
}

export function buildRecentHostMeta(record: RecentHostRecord, nowMs: number): string {
  const timeText: string = formatRelativeConnectedTime(record.lastConnectedAt, nowMs);
  const channelText: string = hostChannelDisplayName(record.channel);
  const osPrefix: string = record.os !== 'desktop' ? `${hostOsDisplayName(record.os)} · ` : '';
  if (record.lastResolution.length > 0) {
    return `${osPrefix}上次连接：${timeText} · ${channelText} · ${record.lastResolution}`;
  }
  return `${osPrefix}上次连接：${timeText} · ${channelText}`;
}

export function recentRecordToOfflineItem(record: RecentHostRecord, nowMs: number): HostDeviceItem {
  return {
    id: record.id,
    name: record.name,
    os: record.os,
    channel: record.channel,
    channelLabel: '离线',
    status: 'offline',
    metaText: buildRecentHostMeta(record, nowMs),
    lastConnectedAt: record.lastConnectedAt,
    lastResolution: record.lastResolution,
    lastCodec: record.lastCodec
  };
}
