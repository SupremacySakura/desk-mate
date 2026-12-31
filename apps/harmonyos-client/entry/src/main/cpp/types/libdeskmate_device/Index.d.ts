export const startSession: (accessoryFd: number) => boolean;
export const stopSession: () => boolean;
export const requestStop: () => boolean;
export const reconnectSession: () => boolean;
export const isRunning: () => boolean;
export const surfaceCreated: (surfaceId: string) => boolean;
export const surfaceDestroyed: (surfaceId: string) => boolean;
export const sendInput: (
  kind: number,
  pointerId: number,
  flags: number,
  x: number,
  y: number,
  dx: number,
  dy: number,
  keycode: number
) => boolean;
export const sendPenInput: (
  phase: number,
  flags: number,
  x: number,
  y: number,
  pressure: number,
  tiltX: number,
  tiltY: number,
  twist: number
) => boolean;
export const noteLifecycle: (event: string) => boolean;
export const setWorkMode: (mode: number) => boolean;
export const setStreamQuality: (preset: number, maxBitrateMbps: number) => boolean;
export const setColorProfile: (colorMode: number) => boolean;
export const setDynamicRangeMode: (dynamicRangeMode: number) => boolean;
export const setAudioPlaybackEnabled: (enabled: boolean) => void;
export const setAutoReconnect: (enabled: boolean) => void;
export const setMicAecEnabled: (enabled: boolean) => boolean;
export const startMicCapture: (
  expectedSessionGen?: number,
  expectedRequestGen?: number,
  aecEnabled?: boolean
) => boolean;
export const stopMicCapture: () => boolean;
export const setMicLocalMuted: (muted: boolean) => boolean;
export const setMicMuted: (muted: boolean) => boolean;
export const requestMicHotStandby: (enabled: boolean) => boolean;
export const micRmsLevel: () => number;
export const reportMicPermissionDenied: (sessionGen?: number, requestGen?: number) => boolean;
export const setPreferredCodec: (codec: string) => boolean;
export const setPreferredRefreshHz: (refreshHz: number) => boolean;
export const setPreferredResolution: (width: number, height: number) => boolean;
export const setDisplayMetrics: (width: number, height: number, refreshHz: number) => boolean;
export const setTouchEnabled: (enabled: boolean) => boolean;
export const setDisplayGestureGate: (enabled: boolean) => boolean;
export const setDisplayMultiFingerConfig: (threeFingerEnabled: boolean, fourFingerEnabled: boolean) => boolean;
export const setDisplayTrackpadTuning: (pointerSpeed: number, scrollSpeed: number) => boolean;
export const snapshotJson: () => string;
export const touchBarSubscribe: (
  featureMask: number,
  flags: number,
  spectrumHz: number,
  spectrumBands: number
) => boolean;
export const touchBarAction: (
  actionKind: number,
  paramI32: number,
  payload: string
) => boolean;
export const touchBarStateJson: () => string;
export const sendClipboardText: (text: string) => number;
export const sendTextInput: (text: string) => number;
export const setClipboardCallback: (cb: ((text: string) => void) | null) => boolean;
export const takeClipboardText: () => string;
export const startLan: (configJson: string) => boolean;
export const stopLan: () => boolean;
export const discoverLanHosts: (timeoutMs: number, extraIfacesJson?: string) => string;
export const discoverLanHostsAsync: (timeoutMs: number, extraIfacesJson?: string) => Promise<string>;
export const probeLanHostAsync: (targetIp: string, timeoutMs: number) => Promise<string>;
export const getLanTrustedHosts: (trustStorePath: string) => string;
export const forgetLanHost: (trustStorePath: string, fingerprint: string) => boolean;
export const parseLanPairingUri: (uri: string) => string;
export const isRustCoreAvailable: () => boolean;
export const evalPressureCurveRust: (
  mode: number,
  gamma: number,
  p0: number,
  p1: number,
  p2: number,
  p3: number,
  raw: number
) => number;
export const invokeMobileCoreJson: (op: string, reqJson: string) => string;
