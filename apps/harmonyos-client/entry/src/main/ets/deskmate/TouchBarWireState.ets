export interface TouchBarSystemJson {
  appCategory: number;
  stateFlags: number;
  volumePct: number;
  brightnessPct: number;
  cpuPct: number;
  memPct: number;
  batteryPct: number;
  imeMode: number;
  hostEpochMs: number;
  appId: string;
  appName: string;
  imeLabel: string;
}

export interface TouchBarMediaJson {
  version?: number;
  playbackState: number;
  mediaFlags: number;
  trackId: number;
  durationMs: number;
  positionMs: number;
  playbackRateX1000: number;
  anchorHostUs: number;
  rxDeviceUs?: number;
  title: string;
  artist: string;
  album: string;
  sourceApp: string;
}

interface TouchBarLyricJson {
  flags: number;
  trackId: number;
  lineIndex: number;
  startMs: number;
  endMs: number;
  text: string;
  sub: string;
  next: string;
}

interface TouchBarArtJson {
  version?: number;
  trackId: number;
  r: number;
  g: number;
  b: number;
  dataUri: string;
}

interface TouchBarSpectrumJson {
  version?: number;
  seq?: number;
  peak: number;
  silent: boolean;
  bands: Array<number>;
}

export interface TouchBarWireState {
  version: number;
  mediaVersion?: number;
  artVersion?: number;
  spectrumVersion?: number;
  supported: boolean;
  grantedMask: number;
  deviceNowUs: number;
  clockOffsetUs: number;
  system: TouchBarSystemJson | null;
  media: TouchBarMediaJson | null;
  lyric: TouchBarLyricJson | null;
  art: TouchBarArtJson | null;
  spectrum: TouchBarSpectrumJson | null;
}
