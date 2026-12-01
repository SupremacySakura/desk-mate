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
  framesReceived: number;
  framesDropped: number;
  decoderRendered: number;
  decoderSubmitted: number;
  decoderDropped: number;
  decoderErrors?: number;
  decoderPushMaxGapMs?: number;
  decoderOutMinGapMs?: number;
  decoderOutAvgGapMs?: number;
  decoderOutMaxGapMs?: number;
  decoderFrames5s?: number;
  decodeAvgMs?: number;
  linkRttMs?: number;
  decoderOpens: number;
  inputSent: number;
  inputRejected: number;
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

export const SAFE_AREA_OPTIONS: Array<CodecOption> = [
  { value: 'auto', title: '自动避让', subtitle: '避开挖孔与四角' },
  { value: 'symmetric', title: '对称居中', subtitle: '左右对称留边' },
  { value: 'fullscreen', title: '全屏铺满', subtitle: '无安全区内缩' }
];

export interface DiagnosticRow {
  label: string;
  value: string;
}

export type Page = 'home' | 'settings' | 'diagnostics' | 'about' | 'display';
export type SettingsCategory = 'video' | 'display' | 'perf' | 'about';

export interface SettingsCategoryItem {
  id: SettingsCategory;
  title: string;
}

export const SETTINGS_CATEGORIES: Array<SettingsCategoryItem> = [
  { id: 'video', title: '视频' },
  { id: 'display', title: '显示' },
  { id: 'perf', title: '性能与调试' },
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
  customHeight: number
): Array<number> {
  const key: string = normalizeResolutionKey(preferredResolution);
  if (key === 'auto') {
    return [0, 0];
  }
  if (key === 'custom') {
    const w: number = Math.min(3840, Math.max(640, Math.round(customWidth))) & ~1;
    const h: number = Math.min(2160, Math.max(480, Math.round(customHeight))) & ~1;
    return [Math.max(w, h), Math.min(w, h)];
  }
  const found: ResolutionOption | undefined =
    RESOLUTION_OPTIONS.find((item: ResolutionOption) => item.value === key);
  return found !== undefined ? [found.width, found.height] : [0, 0];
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
