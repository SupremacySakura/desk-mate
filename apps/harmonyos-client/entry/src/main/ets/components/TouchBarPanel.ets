import native from 'libdeskmate_device.so';
import { vibrator } from '@kit.SensorServiceKit';
import { curves } from '@kit.ArkUI';
import { image } from '@kit.ImageKit';
import { util } from '@kit.ArkTS';
import {
  HID_FLAG_CONSUMER_PAGE,
  HID_FLAG_KEY_DOWN,
  HID_FLAG_RELEASE_ALL,
  HID_MOD_ALT,
  HID_MOD_CTRL,
  HID_MOD_META,
  HID_MOD_SHIFT,
  KEY_KIND,
  KeyboardOsLayout
} from '../deskmate/KeyboardLayout';
import { REDUCE_MOTION_STORAGE_KEY, uiSpringAnimateParam } from '../deskmate/Motion';
import { USER_REDUCE_MOTION_STORAGE_KEY } from '../deskmate/ThemeTokens';
import {
  createDefaultTouchBarConfig,
  findSceneById,
  formatSlotHint,
  recordRecentApp,
  resolveModifierForHost,
  resolveShortcutForHost,
  resolveTouchBarSceneImmediate,
  SCENE_ID_GENERAL,
  TOUCH_BAR_AUTO_PASTE_DELAY_MS,
  TOUCH_BAR_MODIFIER_LOCK_THRESHOLD_MS,
  TouchBarAccentColor,
  TouchBarConfig,
  TouchBarMatcherStepResult,
  TouchBarRecentApp,
  TouchBarScene,
  TouchBarSceneMatcher,
  TouchBarSlot
} from '../deskmate/TouchBarCustomScenes';
import { StudioGlyph } from './StudioGlyph';
import { TouchBarFluidSlider } from './TouchBarFluidSlider';

export const TB_FEAT_ALL_DEFAULT: number = 0x001F;
export const TB_SUB_FLAGS_DEFAULT: number = 0x06; // preferSub | preferWords

export const TB_ACTION_SET_VOLUME: number = 1;
export const TB_ACTION_SET_BRIGHTNESS: number = 2;
export const TB_ACTION_TOGGLE_MUTE: number = 3;
export const TB_ACTION_MEDIA_PLAY_PAUSE: number = 4;
export const TB_ACTION_MEDIA_NEXT: number = 5;
export const TB_ACTION_MEDIA_PREV: number = 6;
export const TB_ACTION_MEDIA_SEEK_MS: number = 7;
export const TB_ACTION_COPY_TEXT: number = 8;
export const TB_ACTION_SWITCH_IME: number = 9;
export const TB_ACTION_LOCK_SCREEN: number = 10;
export const TB_ACTION_SCREENSHOT: number = 11;

export class TouchBarModifierBridge {
  touchBarModMask: number = 0;
  keyboardModMask: number = 0;
}

type TouchBarCenterMode = 'lyrics' | 'scene' | 'stats';
type TouchBarSliderKind = 'none' | 'volume' | 'brightness';

interface HeldModifierEntry {
  slotId: string;
  modBit: number;
  hidUsage: number;
  downAtMs: number;
  wasLockedOnDown: boolean;
  locked: boolean;
  pressed: boolean;
}

interface TouchBarSystemJson {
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

interface TouchBarMediaJson {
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

interface TouchBarWireState {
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

interface FKeyDef {
  label: string;
  usage: number;
}

const F_KEYS: Array<FKeyDef> = [
  { label: 'F1', usage: 0x3A },
  { label: 'F2', usage: 0x3B },
  { label: 'F3', usage: 0x3C },
  { label: 'F4', usage: 0x3D },
  { label: 'F5', usage: 0x3E },
  { label: 'F6', usage: 0x3F },
  { label: 'F7', usage: 0x40 },
  { label: 'F8', usage: 0x41 },
  { label: 'F9', usage: 0x42 },
  { label: 'F10', usage: 0x43 },
  { label: 'F11', usage: 0x44 },
  { label: 'F12', usage: 0x45 }
];

const DEFAULT_SPECTRUM: Array<number> = [18, 28, 40, 56, 72, 64, 52, 44, 36, 28, 22, 16];
const SPECTRUM_PALETTE: Array<string> = [
  '#00E5FF', '#12D6FF', '#28C0FF', '#3D9FFF',
  '#4C82FF', '#6675FF', '#806BFF', '#9B63FF',
  '#B85CFF', '#D458E0', '#EE54BD', '#FF5CA8'
];

function clampColorByte(v: number): number {
  return Math.max(0, Math.min(255, Math.round(v)));
}

function argbHex(alpha: number, r: number, g: number, b: number): string {
  const aHex: string = clampColorByte(alpha).toString(16).padStart(2, '0');
  const rHex: string = clampColorByte(r).toString(16).padStart(2, '0');
  const gHex: string = clampColorByte(g).toString(16).padStart(2, '0');
  const bHex: string = clampColorByte(b).toString(16).padStart(2, '0');
  return `#${aHex}${rHex}${gHex}${bHex}`;
}

function triggerTouchBarHaptic(enabled: boolean, strong: boolean = false): void {
  if (!enabled) {
    return;
  }
  setTimeout(() => {
    try {
      vibrator.startVibration(
        { type: 'time', duration: strong ? 14 : 8 },
        { usage: 'touch' }
      ).catch(() => {});
    } catch (_err) {
      // Ignore unsupported devices.
    }
  }, 0);
}

function formatMs(ms: number): string {
  const totalSec: number = Math.max(0, Math.floor(ms / 1000));
  const m: number = Math.floor(totalSec / 60);
  const s: number = totalSec % 60;
  const mm: string = m < 10 ? `0${m}` : `${m}`;
  const ss: string = s < 10 ? `0${s}` : `${s}`;
  return `${mm}:${ss}`;
}

function slotAccentBg(accent: TouchBarAccentColor, highlighted: boolean): string {
  if (highlighted) {
    switch (accent) {
      case 'cobalt': return '#663D82FF';
      case 'amber': return '#66FFB020';
      case 'emerald': return '#6636CF8E';
      case 'violet': return '#668C6BFF';
      case 'coral': return '#66FF5C77';
      default: return '#5C3D82FF';
    }
  }
  switch (accent) {
    case 'cobalt': return '#263D82FF';
    case 'amber': return '#26FFB020';
    case 'emerald': return '#2636CF8E';
    case 'violet': return '#268C6BFF';
    case 'coral': return '#26FF5C77';
    default: return '#17FFFFFF';
  }
}

function slotAccentBorder(accent: TouchBarAccentColor, highlighted: boolean): string {
  if (highlighted) {
    switch (accent) {
      case 'cobalt': return '#CC74A8FF';
      case 'amber': return '#CCFFD166';
      case 'emerald': return '#CC6BE5B3';
      case 'violet': return '#CCB19CFF';
      case 'coral': return '#CCFF8FA3';
      default: return '#CC74A8FF';
    }
  }
  switch (accent) {
    case 'cobalt': return '#5C3D82FF';
    case 'amber': return '#5CFFB020';
    case 'emerald': return '#5C36CF8E';
    case 'violet': return '#5C8C6BFF';
    case 'coral': return '#5CFF5C77';
    default: return '#1EFFFFFF';
  }
}

function slotAccentDot(accent: TouchBarAccentColor): string {
  switch (accent) {
    case 'cobalt': return '#5E9BFF';
    case 'amber': return '#FFB833';
    case 'emerald': return '#36CF8E';
    case 'violet': return '#A285FF';
    case 'coral': return '#FF6B81';
    default: return '#D4DCEB';
  }
}

/**
 * Isolated hardware-accelerated Canvas equalizer so 30fps bar interpolation
 * never depends on ArkUI ForEach keys and never triggers parent tree diffs.
 */
@Component
struct TouchBarSpectrumCanvas {
  @Prop @Watch('onInputChanged') bands: Array<number> = DEFAULT_SPECTRUM;
  @Prop @Watch('onInputChanged') spectrumSeq: number = 0;
  @Prop @Watch('onInputChanged') playing: boolean = false;
  @Prop barWidth: number = 2.8;
  @Prop barGap: number = 2.0;
  @Prop canvasWidth: number = 58;
  @Prop canvasHeight: number = 32;
  @Prop @Watch('onInputChanged') reduceMotion: boolean = false;

  private readonly settings: RenderingContextSettings = new RenderingContextSettings(true);
  private readonly ctx: CanvasRenderingContext2D = new CanvasRenderingContext2D(this.settings);
  private displayLevels: Array<number> = [10, 12, 16, 20, 24, 20, 16, 14, 12, 10, 9, 8];
  private animTimerId: number = -1;
  private phase: number = 0;
  private ready: boolean = false;

  aboutToAppear(): void {
    this.syncLoop();
  }

  aboutToDisappear(): void {
    this.stopLoop();
  }

  onInputChanged(): void {
    this.syncLoop();
    if (this.reduceMotion || this.animTimerId < 0) {
      for (let i: number = 0; i < 12; i++) {
        const src: number = i < this.bands.length ? this.bands[i] : 8;
        this.displayLevels[i] = this.playing ? Math.max(10, src) : 8;
      }
      this.drawFrame();
    }
  }

  private stopLoop(): void {
    if (this.animTimerId >= 0) {
      clearInterval(this.animTimerId);
      this.animTimerId = -1;
    }
  }

  private syncLoop(): void {
    if (this.reduceMotion) {
      this.stopLoop();
      return;
    }
    if (this.animTimerId < 0) {
      this.animTimerId = setInterval(() => {
        this.stepAndDraw();
      }, 33);
    }
  }

  private stepAndDraw(): void {
    this.phase += 0.24;
    let maxDelta: number = 0;
    for (let i: number = 0; i < 12; i++) {
      let target: number = 8;
      if (this.playing) {
        const raw: number = i < this.bands.length ? this.bands[i] : 16;
        const breath: number = Math.sin(this.phase * (1.2 + i * 0.14) + i * 0.65) * 6.0;
        target = Math.max(12, Math.min(255, raw + breath));
      }
      const cur: number = this.displayLevels[i];
      const rate: number = target > cur ? 0.56 : 0.28;
      const next: number = cur + (target - cur) * rate;
      this.displayLevels[i] = next;
      maxDelta = Math.max(maxDelta, Math.abs(target - next));
    }
    this.drawFrame();
    if (!this.playing && maxDelta < 0.6) {
      this.stopLoop();
    }
  }

  private drawCapsule(x: number, y: number, w: number, h: number, r: number): void {
    const rad: number = Math.min(r, w * 0.5, h * 0.5);
    this.ctx.beginPath();
    this.ctx.moveTo(x + rad, y);
    this.ctx.lineTo(x + w - rad, y);
    this.ctx.arcTo(x + w, y, x + w, y + rad, rad);
    this.ctx.lineTo(x + w, y + h - rad);
    this.ctx.arcTo(x + w, y + h, x + w - rad, y + h, rad);
    this.ctx.lineTo(x + rad, y + h);
    this.ctx.arcTo(x, y + h, x, y + h - rad, rad);
    this.ctx.lineTo(x, y + rad);
    this.ctx.arcTo(x, y, x + rad, y, rad);
    this.ctx.closePath();
    this.ctx.fill();
  }

  private drawFrame(): void {
    if (!this.ready) {
      return;
    }
    const w: number = this.ctx.width > 0 ? this.ctx.width : this.canvasWidth;
    const h: number = this.ctx.height > 0 ? this.ctx.height : this.canvasHeight;
    this.ctx.clearRect(0, 0, w, h);

    const count: number = 12;
    const totalW: number = count * this.barWidth + (count - 1) * this.barGap;
    const startX: number = Math.max(0, (w - totalW) * 0.5);

    for (let i: number = 0; i < count; i++) {
      const level: number = Math.max(8, Math.min(255, this.displayLevels[i]));
      const barH: number = Math.max(3, (level / 255.0) * (h - 2));
      const x: number = startX + i * (this.barWidth + this.barGap);
      const y: number = h - barH;
      const color: string = SPECTRUM_PALETTE[i % SPECTRUM_PALETTE.length];

      const grad: CanvasGradient = this.ctx.createLinearGradient(x, y, x, h);
      grad.addColorStop(0.0, '#FFFFFF');
      grad.addColorStop(0.28, color);
      grad.addColorStop(1.0, color);
      this.ctx.fillStyle = grad;
      this.drawCapsule(x, y, this.barWidth, barH, this.barWidth * 0.5);
    }
  }

  build() {
    Canvas(this.ctx)
      .width(this.canvasWidth)
      .height(this.canvasHeight)
      .flexShrink(0)
      .onReady(() => {
        this.ready = true;
        this.syncLoop();
        this.drawFrame();
      })
  }
}

@Component
export struct TouchBarPanel {
  @Prop osLayout: KeyboardOsLayout = 'macos';
  @Prop isPhone: boolean = false;
  @Prop keyboardHaptics: boolean = true;
  @Prop fnActive: boolean = false;
  @Prop expandedDeck: boolean = false;
  @Prop @Watch('onReconnectTokenChanged') reconnectToken: number = 0;
  @Prop @Watch('onConfigChanged') config: TouchBarConfig = createDefaultTouchBarConfig();
  @Prop recentApps: Array<TouchBarRecentApp> = [];
  @Prop @Watch('onReleaseModifiersTokenChanged') releaseModifiersToken: number = 0;
  modifierBridge: TouchBarModifierBridge = new TouchBarModifierBridge();

  onTouchBarActivity: () => void = () => {};
  onRequestOpenEditor: (activeSceneId: string) => void = () => {};
  onClipboardTextSent: (text: string) => void = () => {};
  onRecentAppsChanged: (next: Array<TouchBarRecentApp>) => void = () => {};
  onActiveSceneChanged: (sceneId: string, sceneName: string) => void = () => {};
  onForegroundAppChanged: (appId: string, appName: string) => void = () => {};

  @StorageProp(REDUCE_MOTION_STORAGE_KEY) private reduceMotion: boolean = false;
  @StorageProp(USER_REDUCE_MOTION_STORAGE_KEY) private userReduceMotion: boolean = false;

  private effectiveReduceMotion(): boolean {
    return this.reduceMotion || this.userReduceMotion;
  }

  @State private hostSupported: boolean = false;
  @State private centerMode: TouchBarCenterMode = 'scene';
  @State private modePinnedByUser: boolean = false;
  @State private activeSceneId: string = SCENE_ID_GENERAL;
  @State private sliderKind: TouchBarSliderKind = 'none';
  @State private volumePct: number = 65;
  @State private brightnessPct: number = 80;
  @State private isMuted: boolean = false;
  @State private imeLabel: string = '中';
  @State private cpuPct: number = 0;
  @State private memPct: number = 0;
  @State private batteryPct: number = 255;
  @State private hostClockLabel: string = '--:--';

  @State private mediaPlaying: boolean = false;
  @State private mediaTrackId: number = 0;
  @State private mediaTitle: string = '';
  @State private mediaArtist: string = '';
  @State private mediaSource: string = '';
  @State private mediaDurationMs: number = 0;
  @State private mediaPositionMs: number = 0;
  @State private lyricText: string = '';
  @State private lyricSub: string = '';
  @State private lyricNext: string = '';
  @State private lyricStartMs: number = 0;
  @State private lyricEndMs: number = 0;
  @State private lyricAnimOpacity: number = 1.0;
  @State private lyricAnimOffsetY: number = 0;
  @State private artDataUri: string = '';
  @State private artPixelMap: image.PixelMap | null = null;
  @State private artRenderKeys: Array<string> = [];
  @State private accentPrimaryGlow: string = '#383D82FF';
  @State private accentSecondaryGlow: string = '#2E9B63FF';
  @State private accentSolidHex: string = '#4C82FF';
  @State private spectrumBars: Array<number> = DEFAULT_SPECTRUM;
  @State private spectrumSeq: number = 0;
  @State private spectrumPeak: number = 0;
  @State private copiedBanner: boolean = false;
  @State private isScrubbingMedia: boolean = false;
  @State private scrubPreviewMs: number = 0;
  @State private activeMacroId: string = '';
  @State private lockedModifierSlotIds: Array<string> = [];
  @State private pressedModifierSlotIds: Array<string> = [];
  @State private configRevision: number = 0;

  private readonly sceneMatcher: TouchBarSceneMatcher = new TouchBarSceneMatcher();
  private pollTimerId: number = -1;
  private lastWireVersion: number = -1;
  private lastMediaVersion: number = -1;
  private lastSpectrumVersion: number = -1;
  private lastArtKey: string = '';
  private artDecodeSeq: number = 0;
  private pendingSeekUntilMs: number = 0;
  private lastMediaRxDeviceUs: number = 0;
  private lastDeviceNowUs: number = 0;
  private lastAnchorPosMs: number = 0;
  private lastPlaybackRate: number = 0;
  private mediaScrubWidthVp: number = 240;
  private copiedTimerId: number = -1;
  private macroFlashTimerId: number = -1;
  private pendingMacroTimers: Array<number> = [];
  private pendingAutoPasteTimers: Array<number> = [];
  private heldMacroMainUsage: number = 0;
  private heldMacroModBits: Array<number> = [];
  private heldMacroModUsages: Array<number> = [];
  private heldModifiers: Map<string, HeldModifierEntry> = new Map<string, HeldModifierEntry>();
  private lastForegroundAppId: string = '';
  private lastForegroundAppName: string = '';
  private lastForegroundAppCategory: number = 0;
  private lastExplicitAppMatch: boolean = false;
  private lastNotifiedSceneId: string = '';
  private lastNotifiedSceneName: string = '';
  private lyricSwipeStartX: number = -1;
  private lyricSwipeTriggered: boolean = false;

  aboutToAppear(): void {
    this.syncMatcherImmediate();
    native.touchBarSubscribe(TB_FEAT_ALL_DEFAULT, TB_SUB_FLAGS_DEFAULT, 24, 16);
    this.pollState();
    this.pollTimerId = setInterval(() => {
      this.pollState();
    }, 45);
  }

  onConfigChanged(): void {
    this.configRevision += 1;
    const prevId: string = this.activeSceneId;
    const immediate = resolveTouchBarSceneImmediate(
      this.config,
      this.lastForegroundAppId,
      this.lastForegroundAppCategory
    );
    this.activeSceneId = immediate.sceneId;
    this.lastExplicitAppMatch = immediate.explicitAppMatch;
    this.sceneMatcher.forceScene(immediate.sceneId, immediate.explicitAppMatch);
    this.notifyActiveSceneIfChanged();
    if (this.activeSceneId !== prevId) {
      this.releaseAllTouchBarModifiers();
    }
  }

  onReleaseModifiersTokenChanged(): void {
    this.releaseAllTouchBarModifiers();
  }

  onReconnectTokenChanged(): void {
    this.releaseAllTouchBarModifiers();
    this.lastWireVersion = -1;
    this.lastMediaVersion = -1;
    this.lastSpectrumVersion = -1;
    native.touchBarSubscribe(TB_FEAT_ALL_DEFAULT, TB_SUB_FLAGS_DEFAULT, 24, 16);
    this.pollState();
  }

  aboutToDisappear(): void {
    if (this.pollTimerId >= 0) {
      clearInterval(this.pollTimerId);
      this.pollTimerId = -1;
    }
    if (this.copiedTimerId >= 0) {
      clearTimeout(this.copiedTimerId);
      this.copiedTimerId = -1;
    }
    if (this.macroFlashTimerId >= 0) {
      clearTimeout(this.macroFlashTimerId);
      this.macroFlashTimerId = -1;
    }
    this.releaseAllTouchBarModifiers();
    this.clearArtwork();
    native.touchBarSubscribe(0, 0, 0, 0);
  }

  private currentScene(): TouchBarScene {
    return findSceneById(this.config.scenes, this.activeSceneId)
      ?? findSceneById(this.config.scenes, this.config.defaultSceneId)
      ?? this.config.scenes[0];
  }

  private notifyActiveSceneIfChanged(): void {
    const scene: TouchBarScene = this.currentScene();
    if (scene.id !== this.lastNotifiedSceneId || scene.name !== this.lastNotifiedSceneName) {
      this.lastNotifiedSceneId = scene.id;
      this.lastNotifiedSceneName = scene.name;
      this.onActiveSceneChanged(scene.id, scene.name);
    }
  }

  private syncMatcherImmediate(): void {
    const step: TouchBarMatcherStepResult = this.sceneMatcher.update(
      this.config,
      this.lastForegroundAppId,
      this.lastForegroundAppCategory,
      Date.now()
    );
    this.activeSceneId = step.activeSceneId;
    this.lastExplicitAppMatch = step.explicitAppMatch;
    this.notifyActiveSceneIfChanged();
  }

  private cancelPendingAutoPasteTimers(): void {
    for (let i: number = 0; i < this.pendingAutoPasteTimers.length; i++) {
      clearTimeout(this.pendingAutoPasteTimers[i]);
    }
    this.pendingAutoPasteTimers = [];
  }

  private syncModifierBadges(): void {
    const locked: Array<string> = [];
    const pressed: Array<string> = [];
    this.heldModifiers.forEach((entry: HeldModifierEntry) => {
      if (entry.locked) {
        locked.push(entry.slotId);
      }
      if (entry.pressed) {
        pressed.push(entry.slotId);
      }
    });
    this.modifierBridge.touchBarModMask = this.currentTouchBarOwnModifierMask();
    this.lockedModifierSlotIds = locked;
    this.pressedModifierSlotIds = pressed;
  }

  private currentTouchBarOwnModifierMask(): number {
    let mask: number = 0;
    this.heldModifiers.forEach((entry: HeldModifierEntry) => {
      if (entry.pressed || entry.locked) {
        mask |= entry.modBit;
      }
    });
    return mask & (HID_MOD_SHIFT | HID_MOD_CTRL | HID_MOD_ALT | HID_MOD_META);
  }

  private currentTouchBarModifierMask(): number {
    return (this.currentTouchBarOwnModifierMask() | this.modifierBridge.keyboardModMask)
      & (HID_MOD_SHIFT | HID_MOD_CTRL | HID_MOD_ALT | HID_MOD_META);
  }

  private findCurrentSlotById(slotId: string): TouchBarSlot | undefined {
    const slots: Array<TouchBarSlot> = this.currentScene().slots;
    for (let i: number = 0; i < slots.length; i++) {
      if (slots[i].id === slotId) {
        return slots[i];
      }
    }
    return undefined;
  }

  private releaseAllTouchBarModifiers(): void {
    this.cancelPendingAutoPasteTimers();
    this.flushPendingMacroTap();

    const hadHeld: boolean = this.heldModifiers.size > 0;
    if (hadHeld) {
      let remainingMask: number = this.currentTouchBarModifierMask();
      const entries: Array<HeldModifierEntry> = [];
      this.heldModifiers.forEach((entry: HeldModifierEntry) => {
        entries.push(entry);
      });
      this.heldModifiers.clear();
      for (let i: number = entries.length - 1; i >= 0; i--) {
        const e: HeldModifierEntry = entries[i];
        remainingMask &= ~e.modBit;
        try {
          native.sendInput(KEY_KIND, 0, remainingMask, 0, 0, 0, 0, e.hidUsage);
        } catch (_err) {
          // Ignore send failures during disconnect/teardown.
        }
      }
      try {
        native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);
      } catch (_err) {
        // Ignore send failures during disconnect/teardown.
      }
      this.syncModifierBadges();
    }
  }

  private clearArtwork(): void {
    this.artDecodeSeq += 1;
    const oldPm: image.PixelMap | null = this.artPixelMap;
    this.artPixelMap = null;
    if (oldPm !== null) {
      oldPm.release().catch(() => {});
    }
    this.artDataUri = '';
    if (this.artRenderKeys.length > 0) {
      this.artRenderKeys = [];
    }
    this.lastArtKey = '';
  }

  private updateArtwork(trackId: number, artVersion: number, dataUri: string): void {
    if (dataUri.length === 0) {
      this.clearArtwork();
      return;
    }
    const nextKey: string = `${trackId}-${artVersion}-${dataUri.length}`;
    if (nextKey === this.lastArtKey) {
      return;
    }
    this.lastArtKey = nextKey;
    this.artDataUri = dataUri;
    this.artRenderKeys = [nextKey];
    const decodeSeq: number = ++this.artDecodeSeq;
    const marker: string = 'base64,';
    const idx: number = dataUri.indexOf(marker);
    if (idx < 0) {
      return;
    }
    const rawB64: string = dataUri.substring(idx + marker.length);
    if (rawB64.length === 0) {
      return;
    }
    try {
      const helper: util.Base64Helper = new util.Base64Helper();
      const bytes: Uint8Array = helper.decodeSync(rawB64);
      const ab: ArrayBuffer = bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength);
      const imgSource: image.ImageSource = image.createImageSource(ab);
      imgSource.createPixelMap().then((pm: image.PixelMap) => {
        imgSource.release().catch(() => {});
        if (decodeSeq !== this.artDecodeSeq) {
          pm.release().catch(() => {});
          return;
        }
        const prevPm: image.PixelMap | null = this.artPixelMap;
        this.artPixelMap = pm;
        this.artRenderKeys = [`${nextKey}-pm`];
        if (prevPm !== null) {
          prevPm.release().catch(() => {});
        }
      }).catch(() => {
        imgSource.release().catch(() => {});
      });
    } catch (_err) {
      // Fall back to recreated Image(artDataUri) node.
    }
  }

  private animateLyricLineTransition(): void {
    if (this.effectiveReduceMotion()) {
      this.lyricAnimOpacity = 1.0;
      this.lyricAnimOffsetY = 0;
      return;
    }
    this.lyricAnimOpacity = 0.35;
    this.lyricAnimOffsetY = 5;
    this.getUIContext().animateTo(uiSpringAnimateParam(false, 0.24, 1.0), () => {
      this.lyricAnimOpacity = 1.0;
      this.lyricAnimOffsetY = 0;
    });
  }

  private pollState(): void {
    let raw: string = '';
    try {
      raw = native.touchBarStateJson();
    } catch (_err) {
      return;
    }
    if (raw.length === 0) {
      return;
    }
    let parsed: TouchBarWireState | null = null;
    try {
      parsed = JSON.parse(raw) as TouchBarWireState;
    } catch (_err) {
      return;
    }
    if (parsed === null) {
      return;
    }

    const nowMs: number = Date.now();
    const versionChanged: boolean = parsed.version !== this.lastWireVersion;
    this.lastDeviceNowUs = parsed.deviceNowUs;

    if (versionChanged) {
      this.lastWireVersion = parsed.version;
      this.hostSupported = parsed.supported;

      if (parsed.system !== null) {
        const s: TouchBarSystemJson = parsed.system;
        if (s.volumePct <= 100 && this.sliderKind !== 'volume') {
          this.volumePct = s.volumePct;
        }
        if (s.brightnessPct <= 100 && this.sliderKind !== 'brightness') {
          this.brightnessPct = s.brightnessPct;
        }
        this.isMuted = (s.stateFlags & 0x0001) !== 0;
        this.cpuPct = s.cpuPct;
        this.memPct = s.memPct;
        this.batteryPct = s.batteryPct;
        if (s.imeLabel.length > 0) {
          this.imeLabel = s.imeLabel;
        }
        if (s.hostEpochMs > 0) {
          const d: Date = new Date(s.hostEpochMs);
          const hh: string = d.getHours() < 10 ? `0${d.getHours()}` : `${d.getHours()}`;
          const mm: string = d.getMinutes() < 10 ? `0${d.getMinutes()}` : `${d.getMinutes()}`;
          this.hostClockLabel = `${hh}:${mm}`;
        }

        const appId: string = s.appId !== undefined ? s.appId.trim() : '';
        const appName: string = s.appName !== undefined ? s.appName.trim() : '';
        this.lastForegroundAppCategory = s.appCategory;
        if (appId !== this.lastForegroundAppId || appName !== this.lastForegroundAppName) {
          this.lastForegroundAppId = appId;
          this.lastForegroundAppName = appName;
          this.onForegroundAppChanged(appId, appName);
        }
        if (appId.length > 0) {
          const recResult = recordRecentApp(
            this.recentApps,
            this.osLayout,
            appId,
            appName,
            s.appCategory,
            nowMs
          );
          if (recResult.dirty) {
            this.onRecentAppsChanged(recResult.list);
          }
        }
      }

      if (parsed.media !== null) {
        const m: TouchBarMediaJson = parsed.media;
        const mediaVer: number = m.version !== undefined ? m.version : (parsed.mediaVersion !== undefined ? parsed.mediaVersion : parsed.version);
        const trackSwitched: boolean = m.trackId !== this.mediaTrackId;
        const mediaUpdated: boolean = trackSwitched || mediaVer !== this.lastMediaVersion;
        if (mediaUpdated) {
          this.lastMediaVersion = mediaVer;
          this.mediaPlaying = m.playbackState === 1;
          this.mediaTrackId = m.trackId;
          this.mediaTitle = m.title;
          this.mediaArtist = m.artist;
          this.mediaSource = m.sourceApp;
          this.mediaDurationMs = m.durationMs;
          const rawRate: number = m.playbackRateX1000 / 1000.0;
          this.lastPlaybackRate = m.playbackState === 1 ? (rawRate > 0.01 ? rawRate : 1.0) : 0.0;
          if (trackSwitched) {
            this.isScrubbingMedia = false;
            this.pendingSeekUntilMs = 0;
            this.clearArtwork();
          }
          const inSeekGrace: boolean = !trackSwitched && this.pendingSeekUntilMs > 0 && nowMs < this.pendingSeekUntilMs;
          if (!this.isScrubbingMedia && !inSeekGrace) {
            this.lastAnchorPosMs = m.positionMs;
            this.lastMediaRxDeviceUs = (m.rxDeviceUs !== undefined && m.rxDeviceUs > 0) ? m.rxDeviceUs : parsed.deviceNowUs;
            this.mediaPositionMs = m.positionMs;
          }
          if (!this.modePinnedByUser && this.mediaPlaying && m.title.length > 0) {
            if (!(this.config.preferAppSceneOverLyrics && this.lastExplicitAppMatch)) {
              this.centerMode = 'lyrics';
            }
          }
        }
      } else {
        this.lastMediaVersion = -1;
        this.mediaPlaying = false;
        this.mediaTrackId = 0;
        this.mediaTitle = '';
        this.mediaArtist = '';
        this.mediaSource = '';
        this.mediaDurationMs = 0;
        this.mediaPositionMs = 0;
        this.lastMediaRxDeviceUs = 0;
        this.lastAnchorPosMs = 0;
        this.lastPlaybackRate = 0;
        this.isScrubbingMedia = false;
        this.pendingSeekUntilMs = 0;
      }

      if (parsed.lyric !== null && parsed.media !== null && parsed.lyric.trackId === parsed.media.trackId) {
        const nextText: string = parsed.lyric.text;
        const textChanged: boolean = nextText !== this.lyricText && nextText.length > 0;
        this.lyricText = nextText;
        this.lyricSub = parsed.lyric.sub;
        this.lyricNext = parsed.lyric.next;
        this.lyricStartMs = parsed.lyric.startMs;
        this.lyricEndMs = parsed.lyric.endMs;
        if (textChanged) {
          this.animateLyricLineTransition();
        }
      } else {
        this.lyricText = '';
        this.lyricSub = '';
        this.lyricNext = '';
        this.lyricStartMs = 0;
        this.lyricEndMs = 0;
      }

      if (parsed.art !== null && parsed.media !== null && parsed.art.trackId === parsed.media.trackId && parsed.art.dataUri.length > 0) {
        const artVer: number = parsed.art.version !== undefined ? parsed.art.version : (parsed.artVersion !== undefined ? parsed.artVersion : 0);
        this.updateArtwork(parsed.art.trackId, artVer, parsed.art.dataUri);
        const r: number = parsed.art.r;
        const g: number = parsed.art.g;
        const b: number = parsed.art.b;
        this.accentPrimaryGlow = argbHex(0x46, r, g, b);
        this.accentSecondaryGlow = argbHex(0x2C, Math.min(255, b + 55), Math.min(255, r + 35), Math.min(255, g + 70));
        this.accentSolidHex = argbHex(0xFF, Math.max(85, r), Math.max(85, g), Math.max(105, b));
      } else {
        this.clearArtwork();
        this.accentPrimaryGlow = '#383D82FF';
        this.accentSecondaryGlow = '#2E9B63FF';
        this.accentSolidHex = '#4C82FF';
      }

      if (parsed.spectrum !== null && parsed.spectrum.bands.length > 0) {
        const spVer: number = parsed.spectrum.version !== undefined
          ? parsed.spectrum.version
          : (parsed.spectrumVersion !== undefined ? parsed.spectrumVersion : parsed.version);
        if (spVer !== this.lastSpectrumVersion) {
          this.lastSpectrumVersion = spVer;
          this.spectrumPeak = parsed.spectrum.silent ? 0 : parsed.spectrum.peak;
          if (parsed.spectrum.silent) {
            this.spectrumBars = [8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8];
          } else {
            const srcBands: Array<number> = parsed.spectrum.bands;
            const srcLen: number = srcBands.length;
            const nextBars: Array<number> = [];
            for (let i: number = 0; i < 12; i++) {
              const srcIdx: number = Math.min(srcLen - 1, Math.floor((i * srcLen) / 12));
              nextBars.push(Math.max(8, srcBands[srcIdx]));
            }
            this.spectrumBars = nextBars;
          }
          this.spectrumSeq += 1;
        }
      }
    }

    // Advance debounced scene matcher on every tick so 350ms window fires cleanly.
    const step: TouchBarMatcherStepResult = this.sceneMatcher.update(
      this.config,
      this.lastForegroundAppId,
      this.lastForegroundAppCategory,
      nowMs
    );
    this.lastExplicitAppMatch = step.explicitAppMatch;
    if (step.switched || step.activeSceneId !== this.activeSceneId) {
      if (step.activeSceneId !== this.activeSceneId) {
        this.releaseAllTouchBarModifiers();
      }
      this.activeSceneId = step.activeSceneId;
      this.notifyActiveSceneIfChanged();
      if (step.shouldSwitchAwayFromLyrics && !this.modePinnedByUser && this.centerMode === 'lyrics') {
        this.centerMode = 'scene';
      }
    }

    if (this.mediaPlaying && !this.isScrubbingMedia && this.lastMediaRxDeviceUs > 0) {
      const rate: number = this.lastPlaybackRate > 0.01 ? this.lastPlaybackRate : 1.0;
      const elapsedMs: number = Math.max(0, (parsed.deviceNowUs - this.lastMediaRxDeviceUs) / 1000.0) * rate;
      const nextPos: number = Math.round(this.lastAnchorPosMs + elapsedMs);
      this.mediaPositionMs = this.mediaDurationMs > 0 ? Math.min(this.mediaDurationMs, nextPos) : nextPos;
    }
  }

  private flushPendingMacroTap(): void {
    for (let i: number = 0; i < this.pendingMacroTimers.length; i++) {
      clearTimeout(this.pendingMacroTimers[i]);
    }
    this.pendingMacroTimers = [];

    const persistedMask: number = this.currentTouchBarModifierMask();
    let activeMask: number = persistedMask;
    for (let i: number = 0; i < this.heldMacroModBits.length; i++) {
      activeMask |= this.heldMacroModBits[i];
    }
    if (this.heldMacroMainUsage !== 0) {
      native.sendInput(KEY_KIND, 0, activeMask, 0, 0, 0, 0, this.heldMacroMainUsage);
      this.heldMacroMainUsage = 0;
    }
    for (let i: number = this.heldMacroModUsages.length - 1; i >= 0; i--) {
      const bit: number = this.heldMacroModBits[i];
      if ((persistedMask & bit) === 0) {
        activeMask &= ~bit;
        native.sendInput(KEY_KIND, 0, activeMask | persistedMask, 0, 0, 0, 0, this.heldMacroModUsages[i]);
      }
    }
    this.heldMacroModBits = [];
    this.heldMacroModUsages = [];
  }

  private flashMacroFeedback(macroId: string): void {
    this.activeMacroId = macroId;
    if (this.macroFlashTimerId >= 0) {
      clearTimeout(this.macroFlashTimerId);
    }
    this.macroFlashTimerId = setTimeout(() => {
      this.activeMacroId = '';
      this.macroFlashTimerId = -1;
    }, 180);
  }

  private sendHidTap(usage: number, modMask: number = 0, consumerPage: boolean = false): void {
    this.onTouchBarActivity();
    this.flushPendingMacroTap();

    const persistedModMask: number = this.currentTouchBarModifierMask();
    const modBits: Array<number> = [];
    const modUsages: Array<number> = [];
    if (!consumerPage && modMask !== 0) {
      if ((modMask & HID_MOD_CTRL) !== 0 && (persistedModMask & HID_MOD_CTRL) === 0) {
        modBits.push(HID_MOD_CTRL);
        modUsages.push(0xE0);
      }
      if ((modMask & HID_MOD_SHIFT) !== 0 && (persistedModMask & HID_MOD_SHIFT) === 0) {
        modBits.push(HID_MOD_SHIFT);
        modUsages.push(0xE1);
      }
      if ((modMask & HID_MOD_ALT) !== 0 && (persistedModMask & HID_MOD_ALT) === 0) {
        modBits.push(HID_MOD_ALT);
        modUsages.push(0xE2);
      }
      if ((modMask & HID_MOD_META) !== 0 && (persistedModMask & HID_MOD_META) === 0) {
        modBits.push(HID_MOD_META);
        modUsages.push(0xE3);
      }
    }

    if (modUsages.length === 0) {
      const baseFlags: number = (consumerPage ? HID_FLAG_CONSUMER_PAGE : 0) | persistedModMask;
      native.sendInput(KEY_KIND, 0, baseFlags | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, usage);
      this.heldMacroMainUsage = consumerPage ? 0 : usage;
      const tUp: number = setTimeout(() => {
        const upFlags: number = (consumerPage ? HID_FLAG_CONSUMER_PAGE : 0) | this.currentTouchBarModifierMask();
        native.sendInput(KEY_KIND, 0, upFlags, 0, 0, 0, 0, usage);
        this.heldMacroMainUsage = 0;
      }, 28);
      this.pendingMacroTimers.push(tUp);
      triggerTouchBarHaptic(this.keyboardHaptics, true);
      return;
    }

    let fullMask: number = persistedModMask;
    for (let i: number = 0; i < modUsages.length; i++) {
      fullMask |= modBits[i];
      native.sendInput(KEY_KIND, 0, fullMask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, modUsages[i]);
    }
    this.heldMacroModBits = modBits;
    this.heldMacroModUsages = modUsages;

    const tKeyDown: number = setTimeout(() => {
      native.sendInput(KEY_KIND, 0, (fullMask | this.currentTouchBarModifierMask()) | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, usage);
      this.heldMacroMainUsage = usage;
    }, 22);

    const tKeyUp: number = setTimeout(() => {
      native.sendInput(KEY_KIND, 0, fullMask | this.currentTouchBarModifierMask(), 0, 0, 0, 0, usage);
      this.heldMacroMainUsage = 0;
    }, 58);

    const tModUp: number = setTimeout(() => {
      const currentPersisted: number = this.currentTouchBarModifierMask();
      let releaseMask: number = fullMask | currentPersisted;
      for (let i: number = modUsages.length - 1; i >= 0; i--) {
        const bit: number = modBits[i];
        if ((currentPersisted & bit) === 0) {
          releaseMask &= ~bit;
          native.sendInput(KEY_KIND, 0, releaseMask | currentPersisted, 0, 0, 0, 0, modUsages[i]);
        }
      }
      this.heldMacroModBits = [];
      this.heldMacroModUsages = [];
      this.pendingMacroTimers = [];
    }, 82);

    this.pendingMacroTimers.push(tKeyDown, tKeyUp, tModUp);
    triggerTouchBarHaptic(this.keyboardHaptics, true);
  }

  private triggerSlotTap(slot: TouchBarSlot): void {
    const activeSlot: TouchBarSlot = this.findCurrentSlotById(slot.id) ?? slot;
    this.flashMacroFeedback(activeSlot.id);
    const isMac: boolean = this.osLayout === 'macos';
    if (activeSlot.actionType === 'shortcut') {
      const sc = resolveShortcutForHost(activeSlot, isMac);
      if (sc.hidUsage > 0) {
        this.sendHidTap(sc.hidUsage, sc.modMask, false);
      }
      return;
    }
    if (activeSlot.actionType === 'system_action') {
      this.sendAction(activeSlot.systemActionKind, 0, '');
      return;
    }
    if (activeSlot.actionType === 'text_snippet') {
      if (activeSlot.textSnippet.length === 0) {
        return;
      }
      this.onClipboardTextSent(activeSlot.textSnippet);
      this.sendAction(TB_ACTION_COPY_TEXT, 0, activeSlot.textSnippet);
      if (activeSlot.autoPaste) {
        const pasteMod: number = isMac ? HID_MOD_META : HID_MOD_CTRL;
        const timerId: number = setTimeout(() => {
          const idx: number = this.pendingAutoPasteTimers.indexOf(timerId);
          if (idx >= 0) {
            this.pendingAutoPasteTimers.splice(idx, 1);
          }
          this.sendHidTap(0x19, pasteMod, false);
        }, TOUCH_BAR_AUTO_PASTE_DELAY_MS);
        this.pendingAutoPasteTimers.push(timerId);
      }
    }
  }

  private handleModifierHoldTouch(slot: TouchBarSlot, event: TouchEvent): void {
    const activeSlot: TouchBarSlot = this.findCurrentSlotById(slot.id) ?? slot;
    const isMac: boolean = this.osLayout === 'macos';
    const resolved = resolveModifierForHost(activeSlot, isMac);
    const nowMs: number = Date.now();

    if (event.type === TouchType.Down) {
      this.onTouchBarActivity();
      const existing: HeldModifierEntry | undefined = this.heldModifiers.get(activeSlot.id);
      if (existing !== undefined && existing.locked) {
        existing.wasLockedOnDown = true;
        existing.pressed = true;
        existing.downAtMs = nowMs;
      } else {
        const entry: HeldModifierEntry = {
          slotId: activeSlot.id,
          modBit: resolved.modBit,
          hidUsage: resolved.hidUsage,
          downAtMs: nowMs,
          wasLockedOnDown: false,
          locked: false,
          pressed: true
        };
        this.heldModifiers.set(activeSlot.id, entry);
        const nextMask: number = this.currentTouchBarModifierMask();
        native.sendInput(KEY_KIND, 0, nextMask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, resolved.hidUsage);
      }
      this.syncModifierBadges();
      triggerTouchBarHaptic(this.keyboardHaptics, false);
    } else if (event.type === TouchType.Up) {
      const existing: HeldModifierEntry | undefined = this.heldModifiers.get(activeSlot.id);
      if (existing === undefined) {
        return;
      }
      existing.pressed = false;
      const heldDurationMs: number = nowMs - existing.downAtMs;
      if (existing.wasLockedOnDown) {
        this.heldModifiers.delete(activeSlot.id);
        const nextMask: number = this.currentTouchBarModifierMask();
        native.sendInput(KEY_KIND, 0, nextMask, 0, 0, 0, 0, existing.hidUsage);
      } else if (heldDurationMs < TOUCH_BAR_MODIFIER_LOCK_THRESHOLD_MS) {
        existing.locked = true;
      } else {
        this.heldModifiers.delete(activeSlot.id);
        const nextMask: number = this.currentTouchBarModifierMask();
        native.sendInput(KEY_KIND, 0, nextMask, 0, 0, 0, 0, existing.hidUsage);
      }
      this.syncModifierBadges();
    } else if (event.type === TouchType.Cancel) {
      const existing: HeldModifierEntry | undefined = this.heldModifiers.get(activeSlot.id);
      if (existing !== undefined) {
        this.heldModifiers.delete(activeSlot.id);
        const nextMask: number = this.currentTouchBarModifierMask();
        native.sendInput(KEY_KIND, 0, nextMask, 0, 0, 0, 0, existing.hidUsage);
        this.syncModifierBadges();
      }
    }
  }

  private sendAction(kind: number, param: number = 0, payload: string = ''): void {
    this.onTouchBarActivity();
    if (this.hostSupported) {
      native.touchBarAction(kind, param, payload);
    } else {
      if (kind === TB_ACTION_TOGGLE_MUTE) {
        this.sendHidTap(0xE2, 0, true);
        return;
      }
      if (kind === TB_ACTION_SCREENSHOT) {
        this.sendHidTap(0x20A, 0, true);
        return;
      }
      if (kind === TB_ACTION_MEDIA_PLAY_PAUSE) {
        this.sendHidTap(0xCD, 0, true);
        return;
      }
      if (kind === TB_ACTION_MEDIA_NEXT) {
        this.sendHidTap(0xB5, 0, true);
        return;
      }
      if (kind === TB_ACTION_MEDIA_PREV) {
        this.sendHidTap(0xB6, 0, true);
        return;
      }
    }
    triggerTouchBarHaptic(this.keyboardHaptics);
  }

  private applyFluidSliderValue(kind: TouchBarSliderKind, pct: number): void {
    const clamped: number = Math.max(0, Math.min(100, Math.round(pct)));
    if (kind === 'volume') {
      const prev: number = this.volumePct;
      this.volumePct = clamped;
      if (this.hostSupported) {
        native.touchBarAction(TB_ACTION_SET_VOLUME, clamped, '');
      } else if (clamped !== prev) {
        this.sendHidTap(clamped > prev ? 0xE9 : 0xEA, 0, true);
      }
    } else if (kind === 'brightness') {
      const prev: number = this.brightnessPct;
      this.brightnessPct = clamped;
      if (this.hostSupported) {
        native.touchBarAction(TB_ACTION_SET_BRIGHTNESS, clamped, '');
      } else if (clamped !== prev) {
        this.sendHidTap(clamped > prev ? 0x6F : 0x70, 0, true);
      }
    }
  }

  private openSlider(kind: TouchBarSliderKind): void {
    this.getUIContext().animateTo(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.28, 0.88), () => {
      this.sliderKind = kind;
    });
    triggerTouchBarHaptic(this.keyboardHaptics);
  }

  private closeSlider(): void {
    this.getUIContext().animateTo(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.24, 1.0), () => {
      this.sliderKind = 'none';
    });
  }

  private centerModeDotColor(): string {
    if (this.centerMode === 'lyrics') {
      return '#FF5CA8';
    }
    if (this.centerMode === 'stats') {
      return '#36CF8E';
    }
    if (this.config.pinnedSceneId.length > 0 && this.config.pinnedSceneId === this.activeSceneId) {
      return '#FFB020';
    }
    return '#3D82FF';
  }

  private centerModeBgTint(): string {
    if (this.centerMode === 'lyrics') {
      return '#22FF5CA8';
    }
    if (this.centerMode === 'stats') {
      return '#2236CF8E';
    }
    if (this.config.pinnedSceneId.length > 0 && this.config.pinnedSceneId === this.activeSceneId) {
      return '#22FFB020';
    }
    return '#223D82FF';
  }

  private centerModeBorderTint(): string {
    if (this.centerMode === 'lyrics') {
      return '#48FF5CA8';
    }
    if (this.centerMode === 'stats') {
      return '#4836CF8E';
    }
    if (this.config.pinnedSceneId.length > 0 && this.config.pinnedSceneId === this.activeSceneId) {
      return '#48FFB020';
    }
    return '#483D82FF';
  }

  private lyricLineProgressPct(): string {
    if (this.lyricEndMs > this.lyricStartMs && this.mediaPositionMs >= this.lyricStartMs) {
      const ratio: number = Math.max(0, Math.min(1,
        (this.mediaPositionMs - this.lyricStartMs) / Math.max(1, this.lyricEndMs - this.lyricStartMs)));
      return `${Math.round(ratio * 1000) / 10}%`;
    }
    if (this.mediaDurationMs > 0) {
      const ratio: number = Math.max(0, Math.min(1, this.mediaPositionMs / this.mediaDurationMs));
      return `${Math.round(ratio * 1000) / 10}%`;
    }
    return '0%';
  }

  private cpuBadgeColor(): string {
    if (this.cpuPct >= 80) {
      return '#FF6B7A';
    }
    if (this.cpuPct >= 50) {
      return '#FFB833';
    }
    return '#4CE0FF';
  }

  private sliderTransitionEffect(): TransitionEffect {
    if (this.effectiveReduceMotion()) {
      return TransitionEffect.OPACITY.animation({ duration: 150, curve: Curve.EaseOut });
    }
    return TransitionEffect.asymmetric(
      TransitionEffect.OPACITY
        .combine(TransitionEffect.scale({ x: 0.94, y: 0.96, centerX: '100%', centerY: '50%' }))
        .animation({ curve: curves.springMotion(0.28, 0.88) }),
      TransitionEffect.OPACITY
        .combine(TransitionEffect.scale({ x: 0.95, y: 0.96, centerX: '100%', centerY: '50%' }))
        .animation({ duration: 140, curve: Curve.EaseOut })
    );
  }

  private cycleCenterMode(): void {
    this.modePinnedByUser = true;
    const order: Array<TouchBarCenterMode> = ['lyrics', 'scene', 'stats'];
    const idx: number = order.indexOf(this.centerMode);
    const nextMode: TouchBarCenterMode = order[(idx + 1) % order.length];
    if (this.centerMode === 'scene' && nextMode !== 'scene') {
      this.releaseAllTouchBarModifiers();
    }
    this.centerMode = nextMode;
    triggerTouchBarHaptic(this.keyboardHaptics);
  }

  private centerModeLabel(): string {
    if (this.centerMode === 'lyrics') {
      return '歌词';
    }
    if (this.centerMode === 'stats') {
      return '监控';
    }
    const name: string = this.currentScene().name;
    return name.length > 6 ? `${name.substring(0, 6)}…` : name;
  }

  private copyLyricToHost(): void {
    const text: string = this.lyricText.length > 0 ? this.lyricText : this.mediaTitle;
    if (text.length === 0) {
      return;
    }
    this.onClipboardTextSent(text);
    this.sendAction(TB_ACTION_COPY_TEXT, 0, text);
    this.copiedBanner = true;
    if (this.copiedTimerId >= 0) {
      clearTimeout(this.copiedTimerId);
    }
    this.copiedTimerId = setTimeout(() => {
      this.copiedBanner = false;
      this.copiedTimerId = -1;
    }, 1200);
  }

  private displayLyricPrimary(): string {
    if (this.copiedBanner) {
      return '已复制歌词到电脑剪贴板';
    }
    if (this.lyricText.length > 0) {
      return this.lyricText;
    }
    if (this.mediaTitle.length > 0) {
      return this.mediaArtist.length > 0
        ? `${this.mediaTitle} · ${this.mediaArtist}`
        : this.mediaTitle;
    }
    return '等待电脑播放音乐…';
  }

  private displayLyricSecondary(): string {
    if (this.lyricSub.length > 0) {
      return this.lyricSub;
    }
    if (this.lyricNext.length > 0) {
      return `下一句：${this.lyricNext}`;
    }
    if (this.mediaSource.length > 0) {
      return this.mediaSource;
    }
    return '支持汽水音乐 / 网易云 / QQ音乐 / Apple Music / Spotify';
  }

  private shownMediaPosMs(): number {
    const raw: number = this.isScrubbingMedia ? this.scrubPreviewMs : this.mediaPositionMs;
    if (this.mediaDurationMs > 0) {
      return Math.max(0, Math.min(this.mediaDurationMs, raw));
    }
    return Math.max(0, raw);
  }

  private mediaProgressRatio(): number {
    if (this.mediaDurationMs <= 0) {
      return 0;
    }
    return Math.max(0, Math.min(1, this.shownMediaPosMs() / this.mediaDurationMs));
  }

  private mediaProgressPct(): string {
    return `${Math.round(this.mediaProgressRatio() * 1000) / 10}%`;
  }

  private handleMediaScrubTouch(event: TouchEvent): void {
    if (this.mediaDurationMs <= 0 || event.touches.length === 0) {
      return;
    }
    const w: number = Math.max(40, this.mediaScrubWidthVp);
    const tx: number = event.touches[0].x;
    const ratio: number = Math.max(0, Math.min(1, tx / w));
    const targetMs: number = Math.round(ratio * this.mediaDurationMs);

    if (event.type === TouchType.Down) {
      this.isScrubbingMedia = true;
      this.scrubPreviewMs = targetMs;
      triggerTouchBarHaptic(this.keyboardHaptics);
    } else if (event.type === TouchType.Move && this.isScrubbingMedia) {
      this.scrubPreviewMs = targetMs;
    } else if (event.type === TouchType.Up) {
      if (this.isScrubbingMedia) {
        this.isScrubbingMedia = false;
        this.mediaPositionMs = targetMs;
        this.lastAnchorPosMs = targetMs;
        this.pendingSeekUntilMs = Date.now() + 800;
        if (this.lastDeviceNowUs > 0) {
          this.lastMediaRxDeviceUs = this.lastDeviceNowUs;
        }
        this.sendAction(TB_ACTION_MEDIA_SEEK_MS, targetMs, '');
      }
    } else if (event.type === TouchType.Cancel) {
      this.isScrubbingMedia = false;
    }
  }

  private displayCompactCapsulePrimary(): string {
    if (this.copiedBanner) {
      return '已复制歌词到电脑剪贴板';
    }
    if (this.expandedDeck && !this.isPhone && this.mediaTitle.length > 0) {
      return this.mediaArtist.length > 0
        ? `${this.mediaTitle} · ${this.mediaArtist}`
        : this.mediaTitle;
    }
    return this.displayLyricPrimary();
  }

  private displayCompactCapsuleSecondary(): string {
    if (this.expandedDeck && !this.isPhone && this.mediaTitle.length > 0) {
      if (this.mediaSource.length > 0 && this.mediaDurationMs > 0) {
        return `${this.mediaSource} · ${formatMs(this.shownMediaPosMs())} / ${formatMs(this.mediaDurationMs)}`;
      }
      if (this.mediaSource.length > 0) {
        return this.mediaSource;
      }
    }
    return this.displayLyricSecondary();
  }

  private isSlotHighlighted(slot: TouchBarSlot): boolean {
    if (this.activeMacroId === slot.id) {
      return true;
    }
    if (slot.actionType === 'modifier_hold') {
      return this.lockedModifierSlotIds.indexOf(slot.id) >= 0 ||
        this.pressedModifierSlotIds.indexOf(slot.id) >= 0;
    }
    return false;
  }

  private isSlotModifierLocked(slot: TouchBarSlot): boolean {
    return slot.actionType === 'modifier_hold' && this.lockedModifierSlotIds.indexOf(slot.id) >= 0;
  }

  @Builder
  private expandedLyricsHeader() {
    Row({ space: 12 }) {
      Stack({ alignContent: Alignment.Center }) {
        if (this.artRenderKeys.length > 0) {
          ForEach(this.artRenderKeys, (_artKey: string) => {
            Image(this.artPixelMap !== null ? this.artPixelMap : this.artDataUri)
              .width(44)
              .height(44)
              .borderRadius(9)
              .objectFit(ImageFit.Cover)
          }, (artKey: string) => `exp-${artKey}`)
        } else {
          StudioGlyph({
            name: 'music',
            glyphSize: 20,
            color: '#E8F0FF'
          })
        }
      }
      .width(44)
      .height(44)
      .borderRadius(9)
      .backgroundColor('#24FFFFFF')
      .border({ width: 0.7, color: '#38FFFFFF' })
      .shadow(this.mediaPlaying && !this.effectiveReduceMotion()
        ? { radius: 8 + Math.round((this.spectrumPeak / 255.0) * 10), color: this.accentSolidHex, offsetX: 0, offsetY: 0 }
        : { radius: 6, color: '#26000000', offsetX: 0, offsetY: 2 })
      .flexShrink(0)

      Column({ space: 3 }) {
        Text(this.displayLyricPrimary())
          .fontSize(14.5)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.copiedBanner ? '#36CF8E' : '#FFFFFF')
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .opacity(this.lyricAnimOpacity)
          .translate({ y: this.lyricAnimOffsetY })
        Text(this.displayLyricSecondary())
          .fontSize(10.5)
          .fontColor('#94FFFFFF')
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
        if (this.mediaDurationMs > 0 || this.mediaPlaying) {
          Row({ space: 8 }) {
            Text(formatMs(this.shownMediaPosMs()))
              .fontSize(10)
              .fontColor(this.isScrubbingMedia ? '#FFFFFF' : '#96FFFFFF')
              .fontFeature('"tnum" 1')
              .width(32)
              .textAlign(TextAlign.Start)

            Stack({ alignContent: Alignment.Start }) {
              Row()
                .width('100%')
                .height(this.isScrubbingMedia ? 6 : 4)
                .borderRadius(3)
                .backgroundColor('#24FFFFFF')

              Row()
                .width(this.mediaDurationMs > 0 ? this.mediaProgressPct() : '0%')
                .height(this.isScrubbingMedia ? 6 : 4)
                .borderRadius(3)
                .linearGradient({
                  direction: GradientDirection.Right,
                  colors: [
                    ['#00E5FF', 0.0],
                    [this.accentSolidHex, 0.55],
                    ['#FF5CA8', 1.0]
                  ]
                })

              if (this.mediaDurationMs > 0) {
                Row()
                  .width(this.isScrubbingMedia ? 12 : 8)
                  .height(this.isScrubbingMedia ? 12 : 8)
                  .borderRadius(this.isScrubbingMedia ? 6 : 4)
                  .backgroundColor('#FFFFFF')
                  .shadow({ radius: this.isScrubbingMedia ? 8 : 4, color: this.accentSolidHex, offsetX: 0, offsetY: 0 })
                  .offset({
                    x: Math.max(0, Math.min(Math.max(0, this.mediaScrubWidthVp - (this.isScrubbingMedia ? 12 : 8)),
                      this.mediaProgressRatio() * this.mediaScrubWidthVp - (this.isScrubbingMedia ? 6 : 4))),
                    y: 0
                  })
              }
            }
            .layoutWeight(1)
            .height(18)
            .onAreaChange((_oldArea: Area, newArea: Area) => {
              const w: number = Number(newArea.width);
              if (Number.isFinite(w) && w > 20) {
                this.mediaScrubWidthVp = w;
              }
            })
            .hitTestBehavior(HitTestMode.Block)
            .onTouch((event: TouchEvent) => this.handleMediaScrubTouch(event))

            Text(this.mediaDurationMs > 0 ? formatMs(this.mediaDurationMs) : '--:--')
              .fontSize(10)
              .fontColor('#96FFFFFF')
              .fontFeature('"tnum" 1')
              .width(32)
              .textAlign(TextAlign.End)
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)
        }
      }
      .layoutWeight(1)
      .alignItems(HorizontalAlign.Start)

      TouchBarSpectrumCanvas({
        bands: this.spectrumBars,
        spectrumSeq: this.spectrumSeq,
        playing: this.mediaPlaying,
        barWidth: 3.0,
        barGap: 2.2,
        canvasWidth: 62,
        canvasHeight: 32,
        reduceMotion: this.effectiveReduceMotion()
      })
    }
    .width('100%')
    .padding({ left: 6, right: 6, top: 2, bottom: 6 })
    .border({ width: { bottom: 0.6 }, color: '#1EFFFFFF' })
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private lyricsCapsule() {
    Stack({ alignContent: Alignment.BottomStart }) {
      Row({ space: 8 }) {
        Stack({ alignContent: Alignment.Center }) {
          if (this.artRenderKeys.length > 0) {
            ForEach(this.artRenderKeys, (_artKey: string) => {
              Image(this.artPixelMap !== null ? this.artPixelMap : this.artDataUri)
                .width(24)
                .height(24)
                .borderRadius(6)
                .objectFit(ImageFit.Cover)
            }, (artKey: string) => `cap-${artKey}`)
          } else {
            StudioGlyph({
              name: 'music',
              glyphSize: 14,
              color: '#E8F0FF'
            })
          }
        }
        .width(24)
        .height(24)
        .borderRadius(6)
        .backgroundColor('#24FFFFFF')
        .border({ width: 0.6, color: '#30FFFFFF' })
        .shadow(this.mediaPlaying && !this.effectiveReduceMotion()
          ? { radius: 5 + Math.round((this.spectrumPeak / 255.0) * 7), color: this.accentSolidHex, offsetX: 0, offsetY: 0 }
          : { radius: 0, color: Color.Transparent, offsetX: 0, offsetY: 0 })
        .flexShrink(0)

        Column({ space: 1 }) {
          Text(this.displayCompactCapsulePrimary())
            .fontSize(this.isPhone ? 11 : 12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.copiedBanner ? '#36CF8E' : '#FFFFFF')
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .opacity(this.expandedDeck && !this.isPhone ? 1.0 : this.lyricAnimOpacity)
            .translate({ y: this.expandedDeck && !this.isPhone ? 0 : this.lyricAnimOffsetY })
          if (!this.isPhone) {
            Text(this.displayCompactCapsuleSecondary())
              .fontSize(9.5)
              .fontColor('#8AFFFFFF')
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .fontFeature('"tnum" 1')
          }
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)
        .onTouch((event: TouchEvent) => {
          if (event.touches.length === 0) {
            return;
          }
          const tx: number = event.touches[0].x;
          if (event.type === TouchType.Down) {
            this.lyricSwipeStartX = tx;
            this.lyricSwipeTriggered = false;
          } else if (event.type === TouchType.Move && this.lyricSwipeStartX >= 0 && !this.lyricSwipeTriggered) {
            const dx: number = tx - this.lyricSwipeStartX;
            if (Math.abs(dx) >= 36) {
              this.lyricSwipeTriggered = true;
              this.sendAction(dx < 0 ? TB_ACTION_MEDIA_NEXT : TB_ACTION_MEDIA_PREV);
            }
          } else if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
            this.lyricSwipeStartX = -1;
          }
        })
        .onClick(() => {
          if (!this.lyricSwipeTriggered) {
            this.copyLyricToHost();
          }
          this.lyricSwipeTriggered = false;
        })

        if (!this.isPhone) {
          TouchBarSpectrumCanvas({
            bands: this.spectrumBars,
            spectrumSeq: this.spectrumSeq,
            playing: this.mediaPlaying,
            barWidth: 2.2,
            barGap: 1.8,
            canvasWidth: 48,
            canvasHeight: 16,
            reduceMotion: this.effectiveReduceMotion()
          })
        }

        Row({ space: 2 }) {
          Button({ type: ButtonType.Normal }) {
            StudioGlyph({
              name: 'skip-back',
              glyphSize: 14,
              color: '#D9FFFFFF'
            })
          }
            .width(24)
            .height(24)
            .padding(0)
            .backgroundColor(Color.Transparent)
            .borderRadius(6)
            .accessibilityText('上一首')
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
            .onClick(() => this.sendAction(TB_ACTION_MEDIA_PREV))
          Button({ type: ButtonType.Normal }) {
            StudioGlyph({
              name: this.mediaPlaying ? 'pause' : 'play',
              glyphSize: 14,
              color: '#FFFFFF'
            })
          }
            .width(24)
            .height(24)
            .padding(0)
            .backgroundColor(this.mediaPlaying ? '#3A3D82FF' : '#22FFFFFF')
            .border({ width: 0.6, color: this.mediaPlaying ? '#666EA8FF' : '#24FFFFFF' })
            .borderRadius(6)
            .accessibilityText(this.mediaPlaying ? '暂停' : '播放')
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
            .onClick(() => this.sendAction(TB_ACTION_MEDIA_PLAY_PAUSE))
          Button({ type: ButtonType.Normal }) {
            StudioGlyph({
              name: 'skip-forward',
              glyphSize: 14,
              color: '#D9FFFFFF'
            })
          }
            .width(24)
            .height(24)
            .padding(0)
            .backgroundColor(Color.Transparent)
            .borderRadius(6)
            .accessibilityText('下一首')
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
            .onClick(() => this.sendAction(TB_ACTION_MEDIA_NEXT))
        }
        .flexShrink(0)
      }
      .width('100%')
      .height('100%')
      .padding({ left: 4, right: 6 })
      .alignItems(VerticalAlign.Center)

      if (this.mediaTitle.length > 0 && (this.mediaDurationMs > 0 || this.lyricEndMs > this.lyricStartMs)) {
        Row()
          .width(this.mediaDurationMs > 0 ? this.mediaProgressPct() : this.lyricLineProgressPct())
          .height(2)
          .borderRadius(1)
          .linearGradient({
            direction: GradientDirection.Right,
            colors: [['#00E5FF', 0.0], [this.accentSolidHex, 0.55], ['#FF5CA8', 1.0]]
          })
      }
    }
    .layoutWeight(1)
    .height(this.isPhone ? 28 : 32)
    .backgroundColor('#18FFFFFF')
    .border({ width: 0.7, color: '#26FFFFFF' })
    .borderRadius(9)
    .clip(true)
  }

  @Builder
  private sceneSlotStrip() {
    Scroll() {
      Row({ space: 5 }) {
        ForEach(this.currentScene().slots, (slot: TouchBarSlot) => {
          if (slot.actionType === 'modifier_hold') {
            Row({ space: 4 }) {
              if (this.isSlotModifierLocked(slot)) {
                Row()
                  .width(5)
                  .height(5)
                  .borderRadius(2.5)
                  .backgroundColor('#FFB833')
              }
              if (slot.icon.length > 0) {
                StudioGlyph({
                  name: slot.icon,
                  glyphSize: this.isPhone ? 11.5 : 12.5,
                  color: this.isSlotHighlighted(slot) ? '#FFFFFF' : slotAccentDot(slot.accentColor)
                })
              }
              Text(slot.label)
                .fontSize(this.isPhone ? 10.5 : 11)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.isSlotHighlighted(slot) ? '#FFFFFF' : '#F4F5F9')
                .maxLines(1)
              if (!this.isPhone) {
                Text(formatSlotHint(slot, this.osLayout === 'macos'))
                  .fontSize(9.5)
                  .fontColor(this.isSlotHighlighted(slot) ? '#D8FFFFFF' : '#78FFFFFF')
                  .maxLines(1)
              }
            }
            .height(this.isPhone ? 26 : 30)
            .padding({ left: 9, right: 9 })
            .backgroundColor(slotAccentBg(slot.accentColor, this.isSlotHighlighted(slot)))
            .border({
              width: this.isSlotHighlighted(slot) ? 1.2 : 0.7,
              color: slotAccentBorder(slot.accentColor, this.isSlotHighlighted(slot))
            })
            .borderRadius(8)
            .flexShrink(0)
            .alignItems(VerticalAlign.Center)
            .hitTestBehavior(HitTestMode.Block)
            .onTouch((event: TouchEvent) => this.handleModifierHoldTouch(slot, event))
          } else {
            Button({ type: ButtonType.Normal }) {
              Row({ space: 4 }) {
                if (slot.icon.length > 0) {
                  StudioGlyph({
                    name: slot.icon,
                    glyphSize: this.isPhone ? 11.5 : 12.5,
                    color: this.isSlotHighlighted(slot) ? '#FFFFFF' : slotAccentDot(slot.accentColor)
                  })
                }
                Text(slot.label)
                  .fontSize(this.isPhone ? 10.5 : 11)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.isSlotHighlighted(slot) ? '#FFFFFF' : '#F4F5F9')
                  .maxLines(1)
                if (!this.isPhone) {
                  Text(formatSlotHint(slot, this.osLayout === 'macos'))
                    .fontSize(9.5)
                    .fontColor(this.isSlotHighlighted(slot) ? '#D8FFFFFF' : '#78FFFFFF')
                    .maxLines(1)
                }
              }
              .alignItems(VerticalAlign.Center)
            }
            .height(this.isPhone ? 26 : 30)
            .padding({ left: 9, right: 9 })
            .backgroundColor(slotAccentBg(slot.accentColor, this.isSlotHighlighted(slot)))
            .border({
              width: this.isSlotHighlighted(slot) ? 1.1 : 0.7,
              color: slotAccentBorder(slot.accentColor, this.isSlotHighlighted(slot))
            })
            .shadow(this.isSlotHighlighted(slot)
              ? { radius: 10, color: '#663D82FF', offsetX: 0, offsetY: 0 }
              : { radius: 0, color: Color.Transparent, offsetX: 0, offsetY: 0 })
            .scale(this.isSlotHighlighted(slot) ? { x: 0.93, y: 0.93 } : { x: 1, y: 1 })
            .borderRadius(8)
            .flexShrink(0)
            .clickEffect({ level: ClickEffectLevel.MIDDLE, scale: 0.92 })
            .onClick(() => this.triggerSlotTap(slot))
          }
        }, (slot: TouchBarSlot) => `${this.activeSceneId}_${slot.id}_${slot.actionType}_${this.configRevision}_${this.osLayout}`)
      }
      .alignItems(VerticalAlign.Center)
    }
    .scrollable(ScrollDirection.Horizontal)
    .scrollBar(BarState.Off)
    .edgeEffect(EdgeEffect.Spring)
    .layoutWeight(1)
    .height(this.isPhone ? 28 : 32)
  }

  @Builder
  private statsStrip() {
    Row({ space: 6 }) {
      Row({ space: 4 }) {
        Row().width(5).height(5).borderRadius(2.5).backgroundColor(this.cpuBadgeColor())
        Text(`CPU ${this.cpuPct}%`)
          .fontSize(11)
          .fontWeight(FontWeight.Medium)
          .fontColor('#F4F5F9')
          .fontFeature('"tnum" 1')
      }
      .padding({ left: 8, right: 9, top: 5, bottom: 5 })
      .backgroundColor('#1E3D82FF')
      .border({ width: 0.6, color: '#383D82FF' })
      .borderRadius(8)

      Row({ space: 4 }) {
        Row().width(5).height(5).borderRadius(2.5).backgroundColor('#A78BFA')
        Text(`RAM ${this.memPct}%`)
          .fontSize(11)
          .fontWeight(FontWeight.Medium)
          .fontColor('#F4F5F9')
          .fontFeature('"tnum" 1')
      }
      .padding({ left: 8, right: 9, top: 5, bottom: 5 })
      .backgroundColor('#1E8B5CF6')
      .border({ width: 0.6, color: '#388B5CF6' })
      .borderRadius(8)

      if (this.batteryPct <= 100) {
        Row({ space: 4 }) {
          Row().width(5).height(5).borderRadius(2.5).backgroundColor('#36CF8E')
          Text(`电量 ${this.batteryPct}%`)
            .fontSize(11)
            .fontWeight(FontWeight.Medium)
            .fontColor('#36CF8E')
            .fontFeature('"tnum" 1')
        }
        .padding({ left: 8, right: 9, top: 5, bottom: 5 })
        .backgroundColor('#1E36CF8E')
        .border({ width: 0.6, color: '#3836CF8E' })
        .borderRadius(8)
      }
      Text(this.hostClockLabel)
        .fontSize(11)
        .fontWeight(FontWeight.Medium)
        .fontColor('#E8ECF6')
        .fontFeature('"tnum" 1')
        .padding({ left: 9, right: 9, top: 5, bottom: 5 })
        .backgroundColor('#18FFFFFF')
        .border({ width: 0.6, color: '#24FFFFFF' })
        .borderRadius(8)
    }
    .layoutWeight(1)
    .alignItems(VerticalAlign.Center)
  }

  build() {
    Column({ space: 6 }) {
      if (this.expandedDeck && !this.isPhone) {
        this.expandedLyricsHeader()
      }

      Stack({ alignContent: Alignment.Center }) {
        Row({ space: this.isPhone ? 5 : 7 }) {
          Button(this.osLayout === 'macos' ? 'esc' : 'Esc', { type: ButtonType.Normal })
            .height(this.isPhone ? 28 : 32)
            .padding({ left: this.isPhone ? 9 : 12, right: this.isPhone ? 9 : 12 })
            .fontSize(this.isPhone ? 10.5 : 11.5)
            .fontWeight(FontWeight.Medium)
            .fontColor('#F5F6FA')
            .backgroundColor('#22FFFFFF')
            .border({ width: 0.7, color: '#2CFFFFFF' })
            .borderRadius(8)
            .flexShrink(0)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
            .onClick(() => this.sendHidTap(0x29))

          Divider()
            .vertical(true)
            .height(16)
            .color('#26FFFFFF')

          if (this.fnActive) {
            Row({ space: this.isPhone ? 3 : 4 }) {
              ForEach(F_KEYS, (fkey: FKeyDef) => {
                Button(fkey.label, { type: ButtonType.Normal })
                  .layoutWeight(1)
                  .height(this.isPhone ? 28 : 30)
                  .padding(0)
                  .fontSize(this.isPhone ? 9.5 : 10.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor('#F5F6FA')
                  .backgroundColor('#1EFFFFFF')
                  .border({ width: 0.7, color: '#28FFFFFF' })
                  .borderRadius(7)
                  .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
                  .onClick(() => this.sendHidTap(fkey.usage))
              }, (fkey: FKeyDef) => fkey.label)
            }
            .layoutWeight(1)
            .alignItems(VerticalAlign.Center)
          } else {
            Button({ type: ButtonType.Normal }) {
              Row({ space: 4 }) {
                Row()
                  .width(5)
                  .height(5)
                  .borderRadius(2.5)
                  .backgroundColor(this.centerModeDotColor())
                Text(this.centerModeLabel())
                  .fontSize(10.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor('#F4F6FC')
                  .maxLines(1)
              }
              .alignItems(VerticalAlign.Center)
            }
              .height(this.isPhone ? 26 : 30)
              .padding({ left: 8, right: 9 })
              .backgroundColor(this.centerModeBgTint())
              .border({ width: 0.7, color: this.centerModeBorderTint() })
              .borderRadius(8)
              .flexShrink(0)
              .accessibilityText('切换 Touch Bar 模式，长按打开场景编辑器')
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
              .onClick(() => this.cycleCenterMode())
              .gesture(
                LongPressGesture({ duration: 420 })
                  .onAction(() => {
                    triggerTouchBarHaptic(this.keyboardHaptics, true);
                    this.releaseAllTouchBarModifiers();
                    this.onRequestOpenEditor(this.activeSceneId);
                  })
              )

            if (this.centerMode === 'lyrics') {
              this.lyricsCapsule()
            } else if (this.centerMode === 'stats') {
              this.statsStrip()
            } else {
              this.sceneSlotStrip()
            }

            Divider()
              .vertical(true)
              .height(16)
              .color('#26FFFFFF')

            Row({ space: 4 }) {
              if (!this.isPhone && this.osLayout !== 'windows') {
                Button(this.imeLabel, { type: ButtonType.Normal })
                  .height(30)
                  .padding({ left: 8, right: 8 })
                  .fontSize(11)
                  .fontWeight(FontWeight.Medium)
                  .fontColor('#E4FFFFFF')
                  .backgroundColor('#18FFFFFF')
                  .border({ width: 0.7, color: '#24FFFFFF' })
                  .borderRadius(8)
                  .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
                  .onClick(() => this.sendAction(TB_ACTION_SWITCH_IME))
              }

              Button({ type: ButtonType.Normal }) {
                StudioGlyph({
                  name: 'brightness',
                  glyphSize: this.isPhone ? 16 : 17,
                  color: '#FFD147'
                })
              }
                .width(this.isPhone ? 28 : 30)
                .height(this.isPhone ? 26 : 30)
                .padding(0)
                .backgroundColor('#28FFB800')
                .border({ width: 0.7, color: '#55FFB800' })
                .borderRadius(8)
                .accessibilityText('调节亮度')
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
                .onClick(() => this.openSlider('brightness'))

              Button({ type: ButtonType.Normal }) {
                StudioGlyph({
                  name: 'audio',
                  glyphSize: this.isPhone ? 16 : 17,
                  color: '#3CE0FF'
                })
              }
                .width(this.isPhone ? 28 : 30)
                .height(this.isPhone ? 26 : 30)
                .padding(0)
                .backgroundColor('#2800C8FF')
                .border({ width: 0.7, color: '#553D82FF' })
                .borderRadius(8)
                .accessibilityText('调节音量')
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
                .onClick(() => this.openSlider('volume'))

              Button({ type: ButtonType.Normal }) {
                StudioGlyph({
                  name: this.isMuted ? 'audio-off' : 'audio-low',
                  glyphSize: this.isPhone ? 16 : 17,
                  color: this.isMuted ? '#FF6B81' : '#D4E4FF'
                })
              }
                .width(this.isPhone ? 28 : 30)
                .height(this.isPhone ? 26 : 30)
                .padding(0)
                .backgroundColor(this.isMuted ? '#3EFF4D6D' : '#1EFFFFFF')
                .border({ width: 0.7, color: this.isMuted ? '#78FF4D6D' : '#26FFFFFF' })
                .borderRadius(8)
                .accessibilityText(this.isMuted ? '取消静音' : '静音')
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
                .onClick(() => this.sendAction(TB_ACTION_TOGGLE_MUTE))

              Button({ type: ButtonType.Normal }) {
                StudioGlyph({
                  name: 'screenshot',
                  glyphSize: this.isPhone ? 16 : 17,
                  color: '#D4B5FF'
                })
              }
                .width(this.isPhone ? 28 : 30)
                .height(this.isPhone ? 26 : 30)
                .padding(0)
                .backgroundColor('#249B63FF')
                .border({ width: 0.7, color: '#489B63FF' })
                .borderRadius(8)
                .accessibilityText('截屏')
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
                .onClick(() => this.sendAction(TB_ACTION_SCREENSHOT))
            }
            .flexShrink(0)
            .alignItems(VerticalAlign.Center)
          }
        }
        .width('100%')
        .height(this.isPhone ? 32 : 36)
        .alignItems(VerticalAlign.Center)

        if (this.sliderKind !== 'none') {
          TouchBarFluidSlider({
            kind: this.sliderKind === 'brightness' ? 'brightness' : 'volume',
            value: this.sliderKind === 'brightness' ? this.brightnessPct : this.volumePct,
            isMuted: this.isMuted,
            isPhone: this.isPhone,
            reduceMotion: this.effectiveReduceMotion(),
            keyboardHaptics: this.keyboardHaptics,
            onValueChange: (pct: number) => {
              this.applyFluidSliderValue(this.sliderKind, pct);
            },
            onToggleMute: () => {
              this.sendAction(TB_ACTION_TOGGLE_MUTE);
            },
            onDismiss: () => {
              this.closeSlider();
            }
          })
            .transition(this.sliderTransitionEffect())
        }
      }
      .width('100%')
    }
    .width('100%')
    .padding({ left: 8, right: 8, top: 5, bottom: 5 })
    .backgroundColor('#0D0F14')
    .linearGradient({
      direction: GradientDirection.Right,
      colors: [
        [this.accentPrimaryGlow, 0.0],
        [this.accentSecondaryGlow, 0.45],
        ['#1800E5FF', 1.0]
      ]
    })
    .border({ width: 0.85, color: '#2CFFFFFF' })
    .borderRadius(13)
    .shadow({ radius: 16, color: '#38000000', offsetX: 0, offsetY: 4 })
    .flexShrink(0)
  }
}
