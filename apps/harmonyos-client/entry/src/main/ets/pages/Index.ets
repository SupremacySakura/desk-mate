import { AccessoryLink, LinkSnapshot } from '../deskmate/AccessoryLink';
import {
  DiscoveredLanHost,
  LanConnectionManager,
  lanErrorDisplayMessage,
  lanTransportDisplayName,
  NormalizedLanError,
  normalizeLanErrorCode,
  shouldEvictLanIpForError,
  TrustedLanHost
} from '../deskmate/LanConnectionManager';
import {
  DISPLAY_LAN_RECOVERY_BUDGET_MS,
  DisplayAutoReconnectPolicy,
  DisplayRecoveryWatchdog,
  isSessionRecovering,
  isTerminalDisplaySession
} from '../deskmate/DisplayRecoveryWatchdog';
import {
  BackgroundAudioKeeper,
  BackgroundKeepAlivePlan,
  evaluateBackgroundKeepAlive
} from '../deskmate/BackgroundAudioKeeper';
import { MicPermissionToken, MicSessionGate } from '../deskmate/MicSessionGate';
import {
  computeDisplayMetricsPx,
  computeDisplayViewport,
  DisplayMetricsPx,
  DisplayOrientationMode,
  DisplayViewport,
  isPhoneDevice,
  normalizeDisplayOrientationMode,
  normalizeSafeAreaMode,
  preferredOrientationForPage,
  readCutoutInsets,
  readRoundedCornerRadiusVp,
  readSafeAreaInsets,
  SafeAreaInsets
} from '../deskmate/DeviceLayout';
import {
  FALLBACK_BUNDLE_NAME,
  FALLBACK_VERSION_CODE,
  FALLBACK_VERSION_NAME
} from '../deskmate/PrivacyContent';
import {
  buildClientDiagnosticSummary,
  classifyClientConnectionFault,
  ClientPerformanceSignals,
  ClientDiagnosticSignals,
  ClientFaultAttribution
} from '../deskmate/ConnectionDiagnostics';
import {
  DEFAULT_CONNECT_MODE_RESTORE_LAST,
  DEFAULT_CONNECT_MODE_STAY_HOME,
  DefaultConnectModeDecision,
  DefaultConnectModeSessionController,
  diagnosticDefaultConnectModeLabel,
  diagnosticLastWorkModeLabel,
  normalizeDefaultConnectModePreference,
  normalizeLastWorkMode,
  PendingTaskIntent
} from '../deskmate/DefaultConnectModePolicy';
import {
  CLIPBOARD_MAX_UTF8_BYTES,
  CLIPBOARD_SEND_EMPTY,
  CLIPBOARD_SEND_NOT_NEGOTIATED,
  CLIPBOARD_SEND_QUEUED,
  CLIPBOARD_SEND_TOO_LARGE,
  CLIPBOARD_SYNC_RECEIVE_KEY,
  ClipboardEchoGuard,
  encodeUtf8Bytes
} from '../deskmate/ClipboardSync';
import {
  buildWorkModesForState,
  codecDisplayName,
  colorProfileDisplayName,
  defaultHarmonyModeOrder,
  normalizeColorProfileMode,
  dynamicRangeDisplayName,
  normalizeDynamicRangeMode,
  DEFAULT_TRACKPAD_SCROLL_SPEED,
  DEFAULT_TRACKPAD_SPEED,
  DiagnosticRow,
  EnginePerformance,
  EngineSnapshot,
  findWorkModeById,
  HostDeviceItem,
  hostOsDisplayName,
  HUD_PRIMARY_ACTIONS_STORAGE_KEY,
  isHarmonyModeOrderCustomized,
  isSameRecentHost,
  lookupPerHostLastMode,
  maxBitrateDisplayName,
  MODE_ORDER_STORAGE_KEY_PHONE,
  MODE_ORDER_STORAGE_KEY_TABLET,
  ModeLaunchEntryId,
  moveHarmonyModeOrderItem,
  normalizeMaxBitrateMbps,
  normalizeResolutionKey,
  normalizeStreamQualityPreset,
  normalizeTrackpadScrollSpeed,
  normalizeTrackpadSpeed,
  Page,
  parseHarmonyModeOrderJson,
  parseRecentHostsJson,
  PER_HOST_MODE_MEMORY_STORAGE_KEY,
  RecentHostRecord,
  recentRecordToOfflineItem,
  refreshDisplayName,
  removeRecentHost,
  ResolvedUsbHostIdentity,
  resolutionDisplayName,
  resolveTargetResolutionDims,
  resolveUsbHostIdentity,
  serializeHarmonyModeOrder,
  serializeRecentHosts,
  shouldReturnHomeOnDisconnect,
  streamQualityDisplayName,
  upsertPerHostLastModeJson,
  upsertRecentHost,
  WorkModeId,
  WorkModeItem
} from '../deskmate/UiModels';
import {
  ACCENT_PRESET_STORAGE_KEY,
  AccentPresetId,
  APPEARANCE_MODE_STORAGE_KEY,
  AppearanceMode,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  OinkPalette,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY,
  USER_REDUCE_MOTION_STORAGE_KEY
} from '../deskmate/ThemeTokens';
import { AboutContentView } from '../components/AboutView';
import { DiagnosticsView } from '../components/DiagnosticsView';
import { DisplayHudOverlay } from '../components/DisplayHudOverlay';
import { DisplayKeyboardOverlay } from '../components/DisplayKeyboardOverlay';
import {
  DisplayTransitionState,
  resolveSurfaceGeneration,
  SurfaceGenerationResolution
} from '../deskmate/DisplayTransitionState';
import { DrawingTabletView } from '../components/DrawingTabletView';
import { ComputerCardModel, EMPTY_COMPUTER_CARD, HomeView } from '../components/HomeView';
import { ModeGridView } from '../components/ModeGridView';
import { KeyboardTrackpadView } from '../components/KeyboardTrackpadView';
import { PenInputRouter, PenSurfaceRect, isStylusSourceTool } from '../deskmate/PenInputRouter';
import {
  CANVAS_GESTURES_STORAGE_KEY_ACTIVATION,
  CANVAS_GESTURES_STORAGE_KEY_ENABLED,
  CANVAS_GESTURES_STORAGE_KEY_PEN_ONLY,
  CANVAS_GESTURE_STYLUS_WINDOW_MS,
  CanvasDisplayOutputPoint,
  CanvasGestureActivationMode,
  CanvasGestureListener,
  CanvasGestureRecognizer,
  CanvasPointerInput,
  CanvasShortcutSpec,
  normalizeCanvasGestureActivationMode
} from '../deskmate/CanvasGestureRecognizer';
import {
  createDefaultPressureCurveConfig,
  parsePressureCurveConfigJson,
  PRESSURE_CURVE_STORAGE_KEY,
  PressureCurveConfig,
  serializePressureCurveConfig
} from '../deskmate/PressureCurve';
import { PressureCurveModal } from '../components/PressureCurveModal';
import { SettingsView } from '../components/SettingsView';
import {
  HID_FLAG_RELEASE_ALL,
  KEY_KIND,
  TP_FLAG_SURFACE,
  TP_KIND_CANCEL,
  trackpadBackendLabel
} from '../deskmate/KeyboardLayout';
import {
  ExternalInputSession,
  ExternalMouseAction,
  ExternalWireInputEvent
} from '../deskmate/ExternalInputMapper';
import { REDUCE_MOTION_STORAGE_KEY, uiSpringAnimateParam } from '../deskmate/Motion';
import {
  EXPRESS_KEYS_STORAGE_KEY_COLLAPSED,
  EXPRESS_KEYS_STORAGE_KEY_CONFIG,
  EXPRESS_KEYS_STORAGE_KEY_ON_RIGHT,
  EXPRESS_KEYS_STORAGE_KEY_PROPORTIONS
} from '../deskmate/TabletExpressKeys';
import {
  TOUCH_BAR_CONFIG_STORAGE_KEY,
  TOUCH_BAR_RECENT_APPS_STORAGE_KEY
} from '../deskmate/TouchBarCustomScenes';
import {
  parseVibeCodingConfigJson,
  VIBE_CODING_CONFIG_STORAGE_KEY
} from '../deskmate/VibeCodingModel';
import native from 'libdeskmate_device.so';
import { abilityAccessCtrl, bundleManager, common } from '@kit.AbilityKit';
import { audio } from '@kit.AudioKit';
import { batteryInfo, deviceInfo, pasteboard } from '@kit.BasicServicesKit';
import { display, UIContext, window } from '@kit.ArkUI';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { buildCanvasPointerInputs } from '../deskmate/CanvasPointerInputs';
import { DisplayTouchRouter } from '../deskmate/DisplayTouchRouter';

const EXTERNAL_INPUT_HOST_ID: string = 'deskmate_external_input_host';
const EXTERNAL_INPUT_LOG_DOMAIN: number = 0x0000;
const EXTERNAL_INPUT_LOG_TAG: string = 'DeskMateInput';
const MIC_ROUTE_LOG_TAG: string = 'DeskMateMicRoute';

PersistentStorage.persistProp('deskMateShowFps', false);
PersistentStorage.persistProp('deskMateCodec', 'auto');
PersistentStorage.persistProp('deskMateStreamQuality', 0);
PersistentStorage.persistProp('deskMateMaxBitrateMbps', 0);
PersistentStorage.persistProp('deskMateColorProfile', 0);
PersistentStorage.persistProp('deskMateDynamicRangeMode', 0);
PersistentStorage.persistProp('deskMateRefreshHz', 0);
PersistentStorage.persistProp('deskMateResolution', 'auto');
PersistentStorage.persistProp('deskMateCustomWidth', 1920);
PersistentStorage.persistProp('deskMateCustomHeight', 1080);
PersistentStorage.persistProp('deskMateSafeAreaMode', 'auto');
PersistentStorage.persistProp('deskMateDisplayOrientation', 'landscape');
PersistentStorage.persistProp('deskMateKeyboardHaptics', true);
PersistentStorage.persistProp('deskMateTrackpadSpeed', DEFAULT_TRACKPAD_SPEED);
PersistentStorage.persistProp('deskMateTrackpadScrollSpeed', DEFAULT_TRACKPAD_SCROLL_SPEED);
PersistentStorage.persistProp('deskMateRecentHosts', '[]');
PersistentStorage.persistProp(EXPRESS_KEYS_STORAGE_KEY_CONFIG, '');
PersistentStorage.persistProp(EXPRESS_KEYS_STORAGE_KEY_PROPORTIONS, true);
PersistentStorage.persistProp(EXPRESS_KEYS_STORAGE_KEY_ON_RIGHT, false);
PersistentStorage.persistProp(EXPRESS_KEYS_STORAGE_KEY_COLLAPSED, false);
PersistentStorage.persistProp(PRESSURE_CURVE_STORAGE_KEY, '');
PersistentStorage.persistProp(CANVAS_GESTURES_STORAGE_KEY_ENABLED, true);
PersistentStorage.persistProp(CANVAS_GESTURES_STORAGE_KEY_ACTIVATION, 'stylus_window');
PersistentStorage.persistProp(CANVAS_GESTURES_STORAGE_KEY_PEN_ONLY, false);
PersistentStorage.persistProp(CLIPBOARD_SYNC_RECEIVE_KEY, true);
PersistentStorage.persistProp(TOUCH_BAR_CONFIG_STORAGE_KEY, '');
PersistentStorage.persistProp(TOUCH_BAR_RECENT_APPS_STORAGE_KEY, '[]');
PersistentStorage.persistProp(VIBE_CODING_CONFIG_STORAGE_KEY, '');
PersistentStorage.persistProp('deskMateDefaultConnectMode', DEFAULT_CONNECT_MODE_STAY_HOME);
PersistentStorage.persistProp('deskMateLastWorkMode', '');
PersistentStorage.persistProp('deskMateLanFecMode', 0);
PersistentStorage.persistProp(APPEARANCE_MODE_STORAGE_KEY, 'system');
PersistentStorage.persistProp(ACCENT_PRESET_STORAGE_KEY, 'amber');
PersistentStorage.persistProp(CUSTOM_ACCENT_HEX_STORAGE_KEY, '#F5B82E');
PersistentStorage.persistProp(USER_REDUCE_MOTION_STORAGE_KEY, false);
PersistentStorage.persistProp('deskMateTransitionMaskEnabled', true);
PersistentStorage.persistProp('deskMateWiredFirst', true);
PersistentStorage.persistProp('deskMateAutoReconnect', true);
PersistentStorage.persistProp('deskMateThreeFingerGesture', true);
PersistentStorage.persistProp('deskMateFourFingerMissionControl', true);
PersistentStorage.persistProp('deskMateExternalInputEnabled', true);
PersistentStorage.persistProp('deskMateExternalMouseRelativeMode', false);
PersistentStorage.persistProp('deskMateExternalKeyboardSwapCtrlCmd', false);
PersistentStorage.persistProp('deskMateAudioPlayback', true);
PersistentStorage.persistProp('deskMateMicAec', true);
PersistentStorage.persistProp(MODE_ORDER_STORAGE_KEY_TABLET, '');
PersistentStorage.persistProp(MODE_ORDER_STORAGE_KEY_PHONE, '');
PersistentStorage.persistProp(PER_HOST_MODE_MEMORY_STORAGE_KEY, '[]');
PersistentStorage.persistProp(HUD_PRIMARY_ACTIONS_STORAGE_KEY, '');

const VIBE_MIC_STANDBY_START_GRACE_MS: number = 1500;

interface LanHostCacheEntry {
  host: DiscoveredLanHost;
  missedPolls: number;
  seenAtMs: number;
}

@Entry
@Component
struct Index {
  @State private link: LinkSnapshot =
    { state: 'searching', message: 'starting', accessoryFd: -1 };
  @State private engine: string = '{}';
  private latestEngineJson: string = '{}';
  @State private page: Page = 'home';
  @State private frameReady: boolean = false;
  @State private controlsExpanded: boolean = false;
  @StorageLink('deskMateShowFps') private showFps: boolean = false;
  @StorageLink('deskMateCodec') private preferredCodec: string = 'auto';
  @StorageLink('deskMateStreamQuality') private streamQualityPreset: number = 0;
  @StorageLink('deskMateMaxBitrateMbps') private maxBitrateMbps: number = 0;
  @StorageLink('deskMateColorProfile') private colorProfileMode: number = 0;
  @StorageLink('deskMateDynamicRangeMode') private dynamicRangeMode: number = 0;
  @StorageLink('deskMateRefreshHz') private preferredRefreshHz: number = 0;
  @StorageLink('deskMateResolution') private preferredResolution: string = 'auto';
  @StorageLink('deskMateCustomWidth') private customWidth: number = 1920;
  @StorageLink('deskMateCustomHeight') private customHeight: number = 1080;
  @StorageLink('deskMateSafeAreaMode') private safeAreaMode: string = 'auto';
  @StorageLink('deskMateDisplayOrientation') private displayOrientation: string = 'landscape';
  @StorageLink('deskMateKeyboardHaptics') private keyboardHaptics: boolean = true;
  @StorageLink('deskMateTrackpadSpeed') private trackpadSpeed: number = DEFAULT_TRACKPAD_SPEED;
  @StorageLink('deskMateTrackpadScrollSpeed') private trackpadScrollSpeed: number = DEFAULT_TRACKPAD_SCROLL_SPEED;
  @StorageLink('deskMateRecentHosts') private recentHostsJson: string = '[]';
  @StorageLink(PRESSURE_CURVE_STORAGE_KEY) @Watch('onPressureCurveJsonChanged') private pressureCurveConfigJson: string = '';
  @StorageLink(CANVAS_GESTURES_STORAGE_KEY_ENABLED) @Watch('onCanvasGestureSettingsChanged') private canvasGesturesEnabled: boolean = true;
  @StorageLink(CANVAS_GESTURES_STORAGE_KEY_ACTIVATION) @Watch('onCanvasGestureSettingsChanged') private canvasGestureActivationRaw: string = 'stylus_window';
  @StorageLink(CANVAS_GESTURES_STORAGE_KEY_PEN_ONLY) @Watch('onCanvasGestureSettingsChanged') private penOnlyMode: boolean = false;
  @StorageLink(CLIPBOARD_SYNC_RECEIVE_KEY) private clipboardSyncReceive: boolean = true;
  @StorageLink(TOUCH_BAR_CONFIG_STORAGE_KEY) private touchBarConfigJson: string = '';
  @StorageLink(TOUCH_BAR_RECENT_APPS_STORAGE_KEY) private touchBarRecentAppsJson: string = '[]';
  @StorageLink(VIBE_CODING_CONFIG_STORAGE_KEY) private vibeConfigJson: string = '';
  @StorageLink('deskMateDefaultConnectMode') private defaultConnectMode: string = DEFAULT_CONNECT_MODE_STAY_HOME;
  @StorageLink('deskMateLastWorkMode') private lastWorkMode: string = '';
  @StorageLink('deskMateLanFecMode') private lanFecMode: number = 0;
  @StorageLink(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: AppearanceMode = 'system';
  @StorageLink(ACCENT_PRESET_STORAGE_KEY) private accentPreset: AccentPresetId = 'amber';
  @StorageLink(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';
  @StorageLink(USER_REDUCE_MOTION_STORAGE_KEY) private userReduceMotion: boolean = false;
  @StorageLink('deskMateTransitionMaskEnabled') private transitionMaskEnabled: boolean = true;
  @StorageLink('deskMateWiredFirst') private wiredFirstEnabled: boolean = true;
  @StorageLink('deskMateAutoReconnect') private autoReconnectEnabled: boolean = true;
  @StorageLink('deskMateThreeFingerGesture') private threeFingerGestureEnabled: boolean = true;
  @StorageLink('deskMateFourFingerMissionControl') private fourFingerMissionControlEnabled: boolean = true;
  @StorageLink('deskMateExternalInputEnabled') private externalInputEnabled: boolean = true;
  @StorageLink('deskMateExternalMouseRelativeMode') private externalMouseRelativeMode: boolean = false;
  @StorageLink('deskMateExternalKeyboardSwapCtrlCmd') private externalKeyboardSwapCtrlCmd: boolean = false;
  @StorageLink('deskMateAudioPlayback') private audioPlaybackEnabled: boolean = true;
  @StorageLink('deskMateMicAec') private micAecEnabled: boolean = true;
  @StorageLink(MODE_ORDER_STORAGE_KEY_TABLET) private modeOrderTabletJson: string = '';
  @StorageLink(MODE_ORDER_STORAGE_KEY_PHONE) private modeOrderPhoneJson: string = '';
  @StorageLink(PER_HOST_MODE_MEMORY_STORAGE_KEY) private perHostModeMemoryJson: string = '[]';
  @StorageLink(HUD_PRIMARY_ACTIONS_STORAGE_KEY) private hudPrimaryActionsJson: string = '';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDarkMode: boolean = false;
  @State private selectedComputerName: string = '';
  @State private settingsReturnPage: Page = 'home';
  @State private lanSessionActive: boolean = false;
  @State private lanIsUsbIp: boolean = false;
  private lanUserInitiated: boolean = false;
  @State private activeTransport: string = 'usb';
  @State private usbAccessoryAttached: boolean = false;
  @State private usbAccessorySerial: string = '';
  @State private usbAccessoryDescription: string = '';
  @State private lanDiscoveredHosts: Array<DiscoveredLanHost> = [];
  private lanHostCache: Map<string, LanHostCacheEntry> = new Map<string, LanHostCacheEntry>();
  @State private lanTrustedHosts: Array<TrustedLanHost> = [];
  @State private lanScanning: boolean = false;
  @State private lanStatusNotice: string = '';
  @State private lanHostIp: string = '';
  private lanHostPort: number = 19820;
  @State private lanHostName: string = '';
  @State private lanFingerprint: string = '';
  @State private lanRttMs: number = -1;
  @State private lanLossPct: number = 0;
  @State private lanFecRecovered: number = 0;
  private lastLanErrorCode: string = '';
  private lastSyncedLanTrustFp: string = '';
  @StorageProp(REDUCE_MOTION_STORAGE_KEY) private reduceMotion: boolean = false;
  @State private displayGestureToastText: string = '';
  @State private displayGestureToastVisible: boolean = false;
  @State private pressureCurveConfig: PressureCurveConfig = createDefaultPressureCurveConfig();
  @State private pressureCurveModalOpen: boolean = false;
  @State private sessionPortraitOverride: boolean | undefined = undefined;
  @State private currentWorkMode: number = 1;
  @State private hostSupportsMirrorDisplay: boolean = true;
  @State private hostSupportsStreamQuality: boolean = true;
  @State private hostSupportsStylusPen: boolean = false;
  @State private hostSupportsCanvasNativeTouch: boolean = false;
  @State private hostSupportsClipboardSync: boolean = false;
  @State private hostSupportsTextInput: boolean = false;
  @State private displayKeyboardOpen: boolean = false;
  @State private hostSupportsColorProfile: boolean = false;
  @State private hostSupportsHdr10: boolean = false;
  @State private hostSupportsMicUplink: boolean = false;
  @State private activeColorProfile: number = 0;
  @State private clientSupportsHevcMain10: boolean = false;
  @State private clientSupportsHdr10Display: boolean = false;
  @State private activeDynamicRange: number = 0;
  @State private activePixelFormat: string = '';
  @State private hdrFallback8Bit: boolean = false;
  @StorageProp('deskMateAppInForeground') @Watch('onAppForegroundChanged') private appInForeground: boolean = true;
  @State private micActive: boolean = false;
  @State private micMuted: boolean = false;
  @State private micDriverUnavailable: boolean = false;
  @State private micHostAck: boolean = false;
  @State private keyboardLayoutMode: string = 'split';
  @State private keyboardLaunchLayoutMode: string = '';
  @State private keyboardLaunchLayoutToken: number = 0;
  @State private displayPenActive: boolean = false;
  private vibeMicStandbyRequested: boolean = false;
  private vibeMicStandbyActive: boolean = false;
  private vibeMicStandbyStartInFlight: boolean = false;
  private vibeMicStandbyFailed: boolean = false;
  private vibeMicStandbyToken: number = 0;
  private vibeMicStandbyPausedForBackground: boolean = false;
  private vibeMicStandbyStartedAtMs: number = 0;
  private readonly externalInput: ExternalInputSession = new ExternalInputSession();
  private externalFocusTimer: number = -1;
  private lastExternalKeyTickToken: string = '';
  private lastExternalMouseX: number = 0;
  private lastExternalMouseY: number = 0;
  private hasLastExternalMousePos: boolean = false;
  private externalInputLogBudget: number = 12;
  private micBuiltInFallbackAttempted: boolean = false;
  private micZeroRmsConsecutivePolls: number = 0;
  private audioDownlinkActive: boolean = false;
  private micGate: MicSessionGate = new MicSessionGate();
  private micEchoHintShownThisSession: boolean = false;
  @State private tabletTargetWidth: number = 0;
  @State private tabletTargetHeight: number = 0;
  @State private drawingTabletHideToken: number = 0;
  @State private drawingTabletDismissModalToken: number = 0;
  private drawingTabletModalOpen: boolean = false;
  private displayPenRouter: PenInputRouter = new PenInputRouter();
  private displayGestureToastTimer: number = -1;
  private displayGestureGateTimer: number = -1;
  private lastDisplayGestureGateSent: boolean = false;
  private displayGestureRecognizer: CanvasGestureRecognizer = new CanvasGestureRecognizer();
  private readonly displayTouchRouter: DisplayTouchRouter = new DisplayTouchRouter({
    threeFingerEnabled: () => this.threeFingerGestureEnabled,
    fourFingerEnabled: () => this.fourFingerMissionControlEnabled,
    supportsCanvasTouch: () => this.hostSupportsCanvasNativeTouch,
    shortcutGateOpen: (nowMs: number) => this.displayGestureRecognizer.isDisplayShortcutGateOpen(nowMs),
    pointerSpeed: () => this.trackpadSpeed,
    scrollSpeed: () => this.trackpadScrollSpeed
  });
  private readonly displayGestureListener: CanvasGestureListener = {
    onTriggerShortcut: (spec: CanvasShortcutSpec) => {
      this.displayTouchRouter.sendDisplayShortcutSpec(spec);
      this.showDisplayGestureToast(spec.toastText);
    },
    onTrackpadFrame: () => {},
    onTrackpadCancel: () => {},
    onDisplayTouchFrame: (cancel: boolean, points: Array<CanvasDisplayOutputPoint>) => {
      this.displayTouchRouter.emitDisplayTouchSnapshot(cancel, points);
    }
  };
  private lastDisplayWorkMode: number = 1;
  private lastWorkModeRejectionCount: number = 0;
  @State private displayTransitionVisible: boolean = false;
  @State private displayTransitionTitle: string = '';
  @State private displayTransitionSubtitle: string = '';
  private displayTransition: DisplayTransitionState = new DisplayTransitionState();
  private displaySurfaceGeneration: number = 0;
  private lastNativeSurfaceGeneration: number = -1;
  private lastSurfaceAttached: boolean = false;
  @State private handshakeHostOs: string = 'unknown';
  @State private trackpadBackend: string = 'unknown';
  @State private customWidthDraft: string = '1920';
  @State private customHeightDraft: string = '1080';
  @State private customResolutionError: string = '';
  @State private activeWorkModeId: string = '';
  @State private diagnosticsReturnPage: Page = 'home';
  @State private inspectedCard: ComputerCardModel | undefined = undefined;
  @State private pendingPairCard: ComputerCardModel = EMPTY_COMPUTER_CARD;
  @State private pendingPairToken: number = 0;
  @State private appVersionName: string = FALLBACK_VERSION_NAME;
  @State private appVersionCode: number = FALLBACK_VERSION_CODE;
  @State private appBundleName: string = FALLBACK_BUNDLE_NAME;
  @State private copiedDiagnosticSummary: boolean = false;
  private copiedDiagnosticTimer: number = -1;
  private linkAuthorizingSinceMs: number = 0;
  private linkSearchingSinceMs: number = Date.now();
  @State private fps: number = 0;
  @State private rxFps: number = 0;
  @State private dropRatePct: number = 0;
  @State private bitrateMbps: number = 0;
  @State private decodeAvgMs: number = -1;
  @State private linkRttMs: number = -1;
  @State private decoderOutMaxGapMs: number = 0;
  @State private decoderPushMaxGapMs: number = 0;
  @State private decoderOutJitter3x: number = 0;
  @State private decoderPushJitter3x: number = 0;
  @State private decoderWaitingForKeyframe: boolean = false;
  @State private effectiveTargetRefreshHz: number = 60;
  @State private batteryLevel: number = -1;
  @State private activeCodec: string = '';
  @State private activeResolution: string = '';
  @State private droppedFrames: number = 0;
  @State private codecChangedWhileConnected: boolean = false;
  @State private refreshChangedWhileConnected: boolean = false;
  @State private resolutionChangedWhileConnected: boolean = false;
  @State private safeAreaChangedWhileConnected: boolean = false;
  @State private orientationChangedWhileConnected: boolean = false;
  private readonly isPhone: boolean = isPhoneDevice();
  @State private windowWidthVp: number = isPhoneDevice() ? 390 : 1024;
  @State private windowHeightVp: number = isPhoneDevice() ? 844 : 768;
  @State private safeTopVp: number = 0;
  @State private safeBottomVp: number = 0;
  @State private safeLeftVp: number = 0;
  @State private safeRightVp: number = 0;
  @State private cutoutTopVp: number = 0;
  @State private cutoutBottomVp: number = 0;
  @State private cutoutLeftVp: number = 0;
  @State private cutoutRightVp: number = 0;
  @State private cornerRadiusVp: number = isPhoneDevice() ? 28 : 0;
  private isDisappeared: boolean = false;
  private mainWindow: window.Window | undefined = undefined;
  private lastAppliedOrientation: window.Orientation | undefined = undefined;
  private lastReportedPortrait: boolean = false;
  private autoRotateTimer: number = -1;
  private readonly handleWindowSizeChange = (size: window.Size): void => {
    try {
      const uiContext: UIContext = this.getUIContext();
      if (size.width > 0 && size.height > 0) {
        this.windowWidthVp = uiContext.px2vp(size.width);
        this.windowHeightVp = uiContext.px2vp(size.height);
      }
    } catch (error) {
      // Ignore transient UIContext lookup errors during teardown.
    }
    if (this.mainWindow !== undefined) {
      this.refreshSafeAreas(this.mainWindow);
    }
    if (this.page === 'display' && this.sessionPortraitOverride === undefined &&
        normalizeDisplayOrientationMode(this.displayOrientation) === 'auto' &&
        size.width > 0 && size.height > 0) {
      const nowPortrait: boolean = size.height > size.width;
      if (nowPortrait !== this.lastReportedPortrait) {
        this.scheduleAutoRotateSwitch(nowPortrait);
      } else {
        this.clearAutoRotateTimer();
      }
    }
  };
  private readonly handleAvoidAreaChange = (_options: window.AvoidAreaOptions): void => {
    if (this.mainWindow !== undefined) {
      this.refreshSafeAreas(this.mainWindow);
    }
  };

  private accessoryLink: AccessoryLink =
    new AccessoryLink((snapshot: LinkSnapshot) => {
      const attachedNow: boolean = snapshot.usbAccessoryAttached === true || snapshot.state === 'connected';
      const attachedSerial: string = snapshot.usbAccessorySerial !== undefined
        ? snapshot.usbAccessorySerial
        : (snapshot.hostSerial ?? '');
      const attachedDesc: string = snapshot.usbAccessoryDescription !== undefined
        ? snapshot.usbAccessoryDescription
        : (snapshot.hostDescription ?? '');
      if (this.usbAccessoryAttached !== attachedNow) {
        this.usbAccessoryAttached = attachedNow;
      }
      if (this.usbAccessorySerial !== attachedSerial) {
        this.usbAccessorySerial = attachedSerial;
      }
      if (this.usbAccessoryDescription !== attachedDesc) {
        this.usbAccessoryDescription = attachedDesc;
      }
      // P0 fix: While a LAN session is active, never let USB polling non-connected
      // snapshots (searching / error like 14400004 / disconnected) overwrite this.link
      // or kick an active LAN display page back to home.
      if (this.lanSessionActive &&
        (snapshot.state !== 'connected' || this.lanIsUsbIp || this.lanUserInitiated || !this.wiredFirstEnabled)) {
        return;
      }
      if (snapshot.state !== 'connected' && this.link.state === 'connected') {
        this.defaultConnectModeController.resetSession();
        this.clearPendingMirrorAutoEnter();
        if (snapshot.state === 'disconnected' || snapshot.state === 'error') {
          this.clearPendingTaskIntent();
        }
        this.lanRecoverySinceMs = 0;
        this.displayLanRecovering = false;
        this.displayTransition.clear();
        this.syncDisplayTransitionUi();
        this.frameReady = false;
        this.enteredThisLink = false;
        this.fps = 0;
        this.rxFps = 0;
        this.dropRatePct = 0;
        this.bitrateMbps = 0;
        this.decodeAvgMs = -1;
        this.linkRttMs = -1;
        this.activeCodec = '';
        this.activeResolution = '';
        this.handshakeHostOs = 'unknown';
        this.trackpadBackend = 'unknown';
        this.currentWorkMode = 1;
        this.lastDisplayWorkMode = 1;
        this.hostSupportsMirrorDisplay = true;
        this.hostSupportsStreamQuality = true;
        this.hostSupportsStylusPen = false;
        this.hostSupportsCanvasNativeTouch = false;
        this.hostSupportsClipboardSync = false;
        this.hostSupportsTextInput = false;
        this.closeDisplayKeyboard(true);
        this.hostSupportsColorProfile = false;
        this.hostSupportsHdr10 = false;
        this.hostSupportsMicUplink = false;
        this.activeColorProfile = 0;
        this.activeDynamicRange = 0;
        this.activePixelFormat = '';
        this.hdrFallback8Bit = false;
        this.micGate.onDisconnect();
        this.teardownNativeMicForDisconnect();
        this.micActive = false;
        this.micMuted = false;
        this.micHostAck = false;
        this.audioDownlinkActive = false;
        this.micEchoHintShownThisSession = false;
        this.displayTouchRouter.clearCanvasTouch();
        this.clipboardEchoGuard.reset();
        this.tabletTargetWidth = 0;
        this.tabletTargetHeight = 0;
        this.displayPenRouter.cancelIfActive(false);
        this.displayPenRouter.clearStylusActivity();
        this.displayPenActive = false;
        this.displayGestureRecognizer.reset(true, this.displayGestureListener);
        this.displayGestureRecognizer.clearStylusActivity();
        this.clearDisplayGestureGateTimer();
        this.syncDisplayGestureGate();
        this.lastWorkModeRejectionCount = 0;
        this.droppedFrames = 0;
        this.codecChangedWhileConnected = false;
        this.refreshChangedWhileConnected = false;
        this.resolutionChangedWhileConnected = false;
        this.safeAreaChangedWhileConnected = false;
        this.orientationChangedWhileConnected = false;
        this.sessionPortraitOverride = undefined;
        this.clearAutoRotateTimer();
        this.lastRendered = 0;
        this.lastReceived = 0;
        this.lastDropped = 0;
        this.lastRxBytes = 0;
        this.lastSampleAt = 0;
        this.lastRenderProgressAt = 0;
        this.lastRenderedObserved = 0;
        this.displayRecoveryWatchdog.reset(0);
        this.resetDisplayAutoReconnectBudget();
        this.reconnectBaselineRendered = 0;
        this.reconnectSawTransition = false;
        this.nonStreamingSince = 0;
        this.displayReconnectPending = false;
        this.displayReconnectDeadline = 0;
        this.recentHostRecordedSig = '';
        this.latestEngineJson = '{}';
        this.engine = '{}';
        this.stopBackgroundKeepAlive();
        this.syncTouchCapture();
        if (this.page === 'keyboard') {
          const calmDisconnect: boolean =
            snapshot.state === 'disconnected' &&
            (snapshot.message === 'peer_disconnected' || snapshot.message === 'user_disconnected');
          if (calmDisconnect) {
            this.clearKeyboardReconnectState();
            this.sendReleaseAllAndCancel();
            this.navigate('home');
            if (snapshot.message === 'peer_disconnected') {
              this.showToast('电脑端已主动断开连接');
            }
          } else if (this.autoReconnectEnabled) {
            this.beginKeyboardAutoReconnect(false);
          } else {
            this.keyboardReconnectState = 'failed';
          }
        } else if (shouldReturnHomeOnDisconnect(
          this.page,
          false,
          snapshot.state === 'disconnected',
          this.lanSessionActive,
          this.displayReconnectPending
        )) {
          if (this.page === 'drawing_tablet') {
            this.drawingTabletHideToken += 1;
          }
          this.navigate('home');
        }
      }
      const nowMs: number = Date.now();
      if (snapshot.state === 'authorizing') {
        if (this.link.state !== 'authorizing' || this.linkAuthorizingSinceMs === 0) {
          this.linkAuthorizingSinceMs = nowMs;
        }
        this.linkSearchingSinceMs = 0;
      } else if (snapshot.state === 'searching') {
        if (this.link.state !== 'searching' || this.linkSearchingSinceMs === 0) {
          this.linkSearchingSinceMs = nowMs;
        }
        this.linkAuthorizingSinceMs = 0;
      } else {
        this.linkAuthorizingSinceMs = 0;
        this.linkSearchingSinceMs = 0;
      }
      const becameConnected: boolean =
        snapshot.state === 'connected' &&
        (this.link.state !== 'connected' || this.lanSessionActive);
      // Always update this.link directly (never wrap in animateTo) so returning
      // from a system USB permission dialog can never drop or defer state sync.
      this.link = snapshot;
      if (becameConnected) {
        this.bgKeepAliveSuppressedByCancel = false;
        if (this.lanSessionActive) {
          this.lanManager.stopLan();
        }
        this.lanSessionActive = false;
        this.lanIsUsbIp = false;
        this.lanUserInitiated = false;
        this.resetDisplayAutoReconnectBudget();
        this.displayRecoveryWatchdog.reset(Date.now());
        this.activeTransport = 'usb';
        this.lanHostIp = '';
        this.lanHostPort = 19820;
        this.lanHostName = '';
        this.lanFingerprint = '';
        this.lastSyncedLanTrustFp = '';
        this.lanStatusNotice = '';
        this.lastLanErrorCode = '';
        this.lanRecoverySinceMs = 0;
        this.displayLanRecovering = false;
        this.syncAccessoryPreemptionPolicy();
        native.setAudioPlaybackEnabled(this.audioPlaybackEnabled);
        native.setMicAecEnabled(this.micAecEnabled);
        this.syncAutoReconnectToNative();
        this.recordRecentUsbHost();
      }
    });
  private refreshTimer: number = -1;
  private lanHomePollTimer: number = -1;
  private lastRendered: number = 0;
  private lastReceived: number = 0;
  private lastDropped: number = 0;
  private lastRxBytes: number = 0;
  private lastSampleAt: number = 0;
  private lastBatterySampleAt: number = 0;
  private lastRenderProgressAt: number = 0;
  private lastRenderedObserved: number = 0;
  private readonly displayRecoveryWatchdog: DisplayRecoveryWatchdog = new DisplayRecoveryWatchdog();
  private readonly displayAutoReconnectPolicy: DisplayAutoReconnectPolicy = new DisplayAutoReconnectPolicy();
  private reconnectBaselineRendered: number = 0;
  private reconnectSawTransition: boolean = false;
  private nonStreamingSince: number = 0;
  private autoReconnectAttempts: number = 0;
  private displayReconnectPending: boolean = false;
  private displayReconnectDeadline: number = 0;
  private lanRecoverySinceMs: number = 0;
  @State private displayLanRecovering: boolean = false;
  private enteredThisLink: boolean = false;
  private defaultConnectModeController: DefaultConnectModeSessionController =
    new DefaultConnectModeSessionController();
  private pendingTaskIntent: PendingTaskIntent | null = null;
  private pendingTaskGeneration: number = 0;
  private pendingTaskTargetHostId: string = '';
  private pendingTaskTargetIp: string = '';
  private pendingTaskTargetFingerprint: string = '';
  private pendingTaskTransport: string = '';
  private pendingMirrorAutoEnter: boolean = false;
  private pendingMirrorAutoEnterSinceMs: number = 0;
  private pendingMirrorBaselineRendered: number = 0;
  private touchCaptureActive: boolean = false;
  private recentHostRecordedSig: string = '';
  @State private keyboardReconnectState: string = 'connected';
  @State private keyboardReconnectAttempt: number = 0;
  @State private keyboardReconnectToken: number = 0;
  @State private keyboardReleaseModifiersToken: number = 0;
  @State private keyboardDismissModalToken: number = 0;
  private keyboardModalOpen: boolean = false;
  private readonly keyboardReconnectDelaysMs: Array<number> = [800, 1500, 2500, 4000, 6000];
  private keyboardReconnectTimer: number = -1;
  private keyboardReconnectManual: boolean = false;
  private keyboardLastLanAttemptAtMs: number = 0;
  private keyboardWorkModeLastSentAt: number = 0;
  private backgroundAudioKeeper: BackgroundAudioKeeper = new BackgroundAudioKeeper();
  private bgKeepAliveSuppressedByCancel: boolean = false;
  private lastKeepAliveSessionStage: string = '';
  private lastKeepAliveAudioActive: boolean = false;
  private clipboardEchoGuard: ClipboardEchoGuard = new ClipboardEchoGuard();
  private lanManager: LanConnectionManager = new LanConnectionManager();

  private resolveAbilityContext(): common.UIAbilityContext | undefined {
    try {
      return this.getUIContext().getHostContext() as common.UIAbilityContext;
    } catch (_err) {
      return undefined;
    }
  }

  private syncAccessoryPreemptionPolicy(): void {
    this.accessoryLink.setAutoStartSuspended(
      this.lanSessionActive && (this.lanIsUsbIp || this.lanUserInitiated || !this.wiredFirstEnabled)
    );
  }

  private syncAutoReconnectToNative(): void {
    try {
      native.setAutoReconnect(this.autoReconnectEnabled);
    } catch (_err) {
      // Ignore if native helper is unavailable.
    }
  }

  private syncDisplayMultiFingerConfig(): void {
    try {
      native.setDisplayMultiFingerConfig(
        this.threeFingerGestureEnabled,
        this.fourFingerMissionControlEnabled
      );
    } catch (_err) {
      // Ignore if native helper is unavailable.
    }
  }

  private startLanHomePollTimer(): void {
    if (this.lanHomePollTimer >= 0) {
      return;
    }
    this.lanHomePollTimer = setInterval(() => {
      if (this.isDisappeared || this.page !== 'home' || !this.appInForeground) {
        return;
      }
      this.refreshLanHosts();
    }, 5000);
  }

  private stopLanHomePollTimer(): void {
    if (this.lanHomePollTimer >= 0) {
      clearInterval(this.lanHomePollTimer);
      this.lanHomePollTimer = -1;
    }
  }

  private syncBackgroundAudioKeepAlive(sessionStage?: string, audioActive?: boolean): void {
    if (sessionStage !== undefined) {
      this.lastKeepAliveSessionStage = sessionStage;
    }
    if (audioActive !== undefined) {
      this.lastKeepAliveAudioActive = audioActive;
    }
    const plan: BackgroundKeepAlivePlan = evaluateBackgroundKeepAlive({
      linkConnected: this.link.state === 'connected',
      sessionStage: this.lastKeepAliveSessionStage,
      page: this.page,
      workMode: this.currentWorkMode,
      audioActive: this.lastKeepAliveAudioActive,
      audioPlaybackEnabled: this.audioPlaybackEnabled,
      suppressedByUserCancel: this.bgKeepAliveSuppressedByCancel
    });
    const hostName: string = plan.active ? this.activeHostIdentity().name : '';
    this.backgroundAudioKeeper.syncKeepAlive(
      this.resolveAbilityContext(),
      plan,
      hostName,
      this.appBundleName
    );
  }

  private stopBackgroundKeepAlive(): void {
    this.lastKeepAliveSessionStage = '';
    this.lastKeepAliveAudioActive = false;
    this.backgroundAudioKeeper.syncKeepAlive(
      this.resolveAbilityContext(),
      { active: false, bgModes: [], avSessionWanted: false },
      '',
      this.appBundleName
    );
  }

  private syncDisplayTrackpadTuning(): void {
    try {
      native.setDisplayTrackpadTuning(
        normalizeTrackpadSpeed(this.trackpadSpeed),
        normalizeTrackpadScrollSpeed(this.trackpadScrollSpeed)
      );
    } catch (_err) {
      // Ignore if native helper is unavailable.
    }
  }

  private isDisplayMacHost(): boolean {
    if (this.handshakeHostOs === 'macos') {
      return true;
    }
    if (this.handshakeHostOs === 'windows') {
      return false;
    }
    return this.activeHostIdentity().os === 'macos';
  }

  private clearDisplayGestureGateTimer(): void {
    if (this.displayGestureGateTimer >= 0) {
      clearTimeout(this.displayGestureGateTimer);
      this.displayGestureGateTimer = -1;
    }
  }

  private clearDisplayGestureToastTimer(): void {
    if (this.displayGestureToastTimer >= 0) {
      clearTimeout(this.displayGestureToastTimer);
      this.displayGestureToastTimer = -1;
    }
  }

  private showDisplayGestureToast(text: string, durationMs: number = 820): void {
    if (this.isDisappeared) {
      return;
    }
    this.clearDisplayGestureToastTimer();
    this.displayGestureToastText = text;
    if (this.effectiveReduceMotion()) {
      this.displayGestureToastVisible = true;
    } else {
      try {
        this.getUIContext().animateTo(uiSpringAnimateParam(false, 0.24, 0.94), () => {
          this.displayGestureToastVisible = true;
        });
      } catch (_err) {
        this.displayGestureToastVisible = true;
      }
    }
    this.displayGestureToastTimer = setTimeout(() => {
      this.displayGestureToastTimer = -1;
      if (this.isDisappeared) {
        return;
      }
      if (this.effectiveReduceMotion()) {
        this.displayGestureToastVisible = false;
      } else {
        try {
          this.getUIContext().animateTo({ duration: 200, curve: Curve.EaseOut }, () => {
            this.displayGestureToastVisible = false;
          });
        } catch (_err) {
          this.displayGestureToastVisible = false;
        }
      }
    }, durationMs);
  }

  private onCanvasGestureSettingsChanged(): void {
    this.syncDisplayGestureConfig();
    this.syncDisplayGestureGate();
  }

  private syncDisplayGestureConfig(): void {
    const mode: CanvasGestureActivationMode = normalizeCanvasGestureActivationMode(this.canvasGestureActivationRaw);
    this.displayGestureRecognizer.setConfig(
      this.canvasGesturesEnabled,
      mode,
      this.isDisplayMacHost(),
      this.penOnlyMode
    );
    if (!this.canvasGesturesEnabled && !this.penOnlyMode && !this.displayGestureRecognizer.isIdle()) {
      this.displayGestureRecognizer.reset(true, this.displayGestureListener);
    }
  }

  private syncDisplayGestureGate(): void {
    this.syncDisplayGestureConfig();
    const canGate: boolean =
      this.page === 'display' && this.link.state === 'connected' && this.frameReady;
    const nowMs: number = Date.now();
    const shouldGate: boolean = canGate && this.displayGestureRecognizer.isDisplayShortcutGateOpen(nowMs);
    if (!shouldGate && !this.displayGestureRecognizer.isIdle()) {
      return;
    }
    if (shouldGate !== this.lastDisplayGestureGateSent) {
      this.lastDisplayGestureGateSent = shouldGate;
      try {
        native.setDisplayGestureGate(shouldGate);
      } catch (_err) {
        // Ignore if native helper is unavailable.
      }
    }
    this.clearDisplayGestureGateTimer();
    if (shouldGate && !this.penOnlyMode && this.displayGestureRecognizer.getActivationMode() === 'stylus_window') {
      const lastActivity: number = this.displayGestureRecognizer.getLastStylusActivityMs();
      if (lastActivity >= 0) {
        const remainingMs: number = Math.max(50, (lastActivity + CANVAS_GESTURE_STYLUS_WINDOW_MS + 40) - nowMs);
        this.displayGestureGateTimer = setTimeout(() => {
          this.displayGestureGateTimer = -1;
          if (this.isDisappeared) {
            return;
          }
          this.syncDisplayGestureGate();
        }, remainingMs);
      }
    }
  }

  private syncTouchCapture(): void {
    const active: boolean =
      this.page === 'display' && this.link.state === 'connected' && this.frameReady;
    if (active !== this.touchCaptureActive) {
      this.touchCaptureActive = active;
      if (active) {
        this.syncDisplayTrackpadTuning();
        this.syncDisplayMultiFingerConfig();
      } else {
        this.displayPenRouter.cancelIfActive(false);
        this.displayPenActive = false;
        this.displayGestureRecognizer.reset(true, this.displayGestureListener);
      }
      native.setTouchEnabled(active);
    }
    this.syncDisplayGestureGate();
  }

  private isCompactLayout(): boolean {
    return this.windowWidthVp < 600;
  }

  private isDisconnected(): boolean {
    if (this.frameReady) {
      return false;
    }
    if (this.link.state === 'disconnected') {
      return true;
    }
    if (this.link.state !== 'connected') {
      return false;
    }
    const parsed: EngineSnapshot | undefined = this.parseEngine();
    if (parsed === undefined) {
      return false;
    }
    return parsed.session === 'disconnected' ||
      parsed.session === 'stopped' ||
      parsed.session === 'failed';
  }

  private isUserDisconnected(): boolean {
    return this.isDisconnected() &&
      this.link.state === 'disconnected' &&
      this.link.message === 'user_disconnected';
  }

  private isPeerDisconnected(): boolean {
    if (!this.isDisconnected()) {
      return false;
    }
    if (this.link.state === 'disconnected' && this.link.message === 'peer_disconnected') {
      return true;
    }
    const parsed: EngineSnapshot | undefined = this.parseEngine();
    return parsed !== undefined && parsed.failure === 'peer_disconnected';
  }

  private hasPendingReconnectChange(): boolean {
    return this.link.state === 'connected' && (
      this.codecChangedWhileConnected ||
      this.refreshChangedWhileConnected ||
      this.resolutionChangedWhileConnected ||
      this.safeAreaChangedWhileConnected ||
      this.orientationChangedWhileConnected
    );
  }

  private clearAutoRotateTimer(): void {
    if (this.autoRotateTimer >= 0) {
      clearTimeout(this.autoRotateTimer);
      this.autoRotateTimer = -1;
    }
  }

  private resolveEffectivePortrait(): boolean {
    if (this.sessionPortraitOverride !== undefined) {
      return this.sessionPortraitOverride;
    }
    const mode: DisplayOrientationMode = normalizeDisplayOrientationMode(this.displayOrientation);
    if (mode === 'portrait') {
      return true;
    }
    if (mode === 'auto') {
      return this.windowHeightVp > this.windowWidthVp;
    }
    return false;
  }

  private scheduleAutoRotateSwitch(targetPortrait: boolean): void {
    this.clearAutoRotateTimer();
    this.autoRotateTimer = setTimeout(() => {
      this.autoRotateTimer = -1;
      if (this.isDisappeared || this.page !== 'display' || this.sessionPortraitOverride !== undefined) {
        return;
      }
      if (normalizeDisplayOrientationMode(this.displayOrientation) !== 'auto') {
        return;
      }
      const currentPortrait: boolean = this.windowHeightVp > this.windowWidthVp;
      if (currentPortrait === targetPortrait && currentPortrait !== this.lastReportedPortrait) {
        this.applyDisplayOrientationSwitch(targetPortrait);
      }
    }, 600);
  }

  private refreshSafeAreas(appWindow: window.Window): void {
    try {
      const uiContext: UIContext = this.getUIContext();
      const insets: SafeAreaInsets = readSafeAreaInsets(appWindow, uiContext);
      this.safeTopVp = insets.top;
      this.safeBottomVp = insets.bottom;
      this.safeLeftVp = insets.left;
      this.safeRightVp = insets.right;

      const cutout: SafeAreaInsets = readCutoutInsets(appWindow, uiContext);
      this.cutoutTopVp = cutout.top;
      this.cutoutBottomVp = cutout.bottom;
      this.cutoutLeftVp = cutout.left;
      this.cutoutRightVp = cutout.right;

      this.cornerRadiusVp = readRoundedCornerRadiusVp(uiContext, this.isPhone);
    } catch (error) {
      // Ignore if UIContext is not attached yet.
    }
  }

  private currentDisplayViewport(): DisplayViewport {
    if (this.page !== 'display') {
      return {
        leftVp: 0,
        topVp: 0,
        widthVp: this.windowWidthVp,
        heightVp: this.windowHeightVp,
        safeLeftVp: this.safeLeftVp,
        safeRightVp: this.safeRightVp,
        safeTopVp: this.safeTopVp,
        safeBottomVp: this.safeBottomVp
      };
    }
    const cutout: SafeAreaInsets = {
      top: this.cutoutTopVp,
      bottom: this.cutoutBottomVp,
      left: this.cutoutLeftVp,
      right: this.cutoutRightVp
    };
    return computeDisplayViewport(
      this.windowWidthVp,
      this.windowHeightVp,
      cutout,
      this.cornerRadiusVp,
      this.isPhone,
      normalizeSafeAreaMode(this.safeAreaMode),
      this.activeResolution
    );
  }

  private updateWindowMetrics(appWindow: window.Window): void {
    try {
      const props: window.WindowProperties = appWindow.getWindowProperties();
      const uiContext: UIContext = this.getUIContext();
      if (props.windowRect.width > 0 && props.windowRect.height > 0) {
        this.windowWidthVp = uiContext.px2vp(props.windowRect.width);
        this.windowHeightVp = uiContext.px2vp(props.windowRect.height);
      }
    } catch (error) {
      // Keep default fallback dimensions if windowRect query fails.
    }
    this.refreshSafeAreas(appWindow);
  }

  private resolveTargetWindowOrientation(): window.Orientation {
    if (this.page === 'keyboard' && this.isPhone && this.keyboardLayoutMode === 'vibe') {
      return window.Orientation.AUTO_ROTATION_PORTRAIT;
    }
    if (this.page === 'keyboard' || this.page === 'drawing_tablet') {
      return preferredOrientationForPage(this.isPhone, true, 'landscape', true);
    }
    if (this.page === 'display') {
      const mode: DisplayOrientationMode = this.sessionPortraitOverride !== undefined
        ? (this.sessionPortraitOverride ? 'portrait' : 'landscape')
        : normalizeDisplayOrientationMode(this.displayOrientation);
      return preferredOrientationForPage(this.isPhone, true, mode, false);
    }
    return preferredOrientationForPage(this.isPhone, false, 'landscape', false);
  }

  private applyOrientationForPage(appWindow?: window.Window): void {
    const target: window.Orientation = this.resolveTargetWindowOrientation();
    if (target === this.lastAppliedOrientation) {
      return;
    }
    this.lastAppliedOrientation = target;
    if (appWindow !== undefined) {
      appWindow.setPreferredOrientation(target).catch(() => {});
      return;
    }
    if (this.mainWindow !== undefined) {
      this.mainWindow.setPreferredOrientation(target).catch(() => {});
      return;
    }
    window.getLastWindow(this.getUIContext().getHostContext()).then((resolved: window.Window) => {
      this.mainWindow = resolved;
      resolved.setPreferredOrientation(target).catch(() => {});
    }).catch(() => {});
  }

  private applyWindowPresentation(appWindow: window.Window): void {
    const immersive: boolean = this.page === 'display' || this.page === 'keyboard' || this.page === 'drawing_tablet';
    const bars: Array<'status' | 'navigation'> = immersive ? [] : ['status', 'navigation'];
    appWindow.setWindowSystemBarEnable(bars).catch(() => {});
    this.applyOrientationForPage(appWindow);
  }

  private syncWindowPresentation(): void {
    if (this.mainWindow !== undefined) {
      this.applyWindowPresentation(this.mainWindow);
      return;
    }
    window.getLastWindow(this.getUIContext().getHostContext()).then((appWindow: window.Window) => {
      this.mainWindow = appWindow;
      this.applyWindowPresentation(appWindow);
    }).catch(() => {});
  }

  private reportDisplayMetricsSync(): void {
    try {
      const info: display.Display = display.getDefaultDisplaySync();
      if (info.width > 0 && info.height > 0) {
        const targetPortrait: boolean = this.resolveEffectivePortrait();
        this.lastReportedPortrait = targetPortrait;
        const metrics: DisplayMetricsPx = computeDisplayMetricsPx(
          info,
          undefined,
          this.isPhone,
          normalizeSafeAreaMode(this.safeAreaMode),
          targetPortrait
        );
        native.setDisplayMetrics(metrics.widthPx, metrics.heightPx, metrics.refreshHz);
      }
    } catch (error) {
      // Fallback presets inside native DeviceEngine are used if display query is unavailable.
    }
  }

  private async reportDisplayMetricsAsync(): Promise<void> {
    try {
      const info: display.Display = display.getDefaultDisplaySync();
      if (info.width <= 0 || info.height <= 0) {
        return;
      }
      let cutoutInfo: display.CutoutInfo | undefined = undefined;
      try {
        cutoutInfo = await info.getCutoutInfo();
      } catch (error) {
        cutoutInfo = undefined;
      }
      const targetPortrait: boolean = this.resolveEffectivePortrait();
      this.lastReportedPortrait = targetPortrait;
      const metrics: DisplayMetricsPx = computeDisplayMetricsPx(
        info,
        cutoutInfo,
        this.isPhone,
        normalizeSafeAreaMode(this.safeAreaMode),
        targetPortrait
      );
      native.setDisplayMetrics(metrics.widthPx, metrics.heightPx, metrics.refreshHz);
    } catch (error) {
      // Keep sync metrics if async display query fails.
    }
  }

  private selectSafeAreaMode(mode: string): void {
    const normalized: string = normalizeSafeAreaMode(mode);
    if (this.safeAreaMode === normalized) {
      return;
    }
    this.safeAreaMode = normalized;
    void this.reportDisplayMetricsAsync();
    if (this.link.state === 'connected') {
      this.safeAreaChangedWhileConnected = true;
    }
  }

  private selectDisplayOrientation(mode: string): void {
    const normalized: DisplayOrientationMode = normalizeDisplayOrientationMode(mode);
    if (this.displayOrientation === normalized && this.sessionPortraitOverride === undefined) {
      return;
    }
    this.displayOrientation = normalized;
    this.sessionPortraitOverride = undefined;
    this.reportDisplayMetricsSync();
    void this.reportDisplayMetricsAsync();
    this.syncPreferredResolutionToNative();
    if (this.link.state === 'connected') {
      this.orientationChangedWhileConnected = true;
    }
  }

  private applyDisplayOrientationSwitch(targetPortrait: boolean): void {
    this.clearAutoRotateTimer();
    this.lastReportedPortrait = targetPortrait;
    this.reportDisplayMetricsSync();
    void this.reportDisplayMetricsAsync();
    this.syncPreferredResolutionToNative();
    if (this.link.state === 'connected' && native.isRunning()) {
      const parsed: EngineSnapshot | undefined = this.parseEngine();
      this.displayReconnectPending = true;
      this.displayReconnectDeadline = Date.now() + 6000;
      this.reconnectBaselineRendered = parsed !== undefined ? (parsed.decoderRendered || 0) : this.lastRenderedObserved;
      this.reconnectSawTransition = false;
      this.displayTransition.beginOrientationSwitch(
        targetPortrait,
        parsed !== undefined ? (parsed.decoderKeyframesRendered || 0) : 0,
        parsed !== undefined ? (parsed.decoderOpens || 0) : 0,
        Date.now()
      );
      this.syncDisplayTransitionUi();
      this.triggerReconnect(false);
      this.showToast(targetPortrait ? '正在切换为竖屏副屏…' : '正在切换为横屏副屏…');
    }
  }

  private toggleDisplayOrientationInSession(): void {
    const nextPortrait: boolean = !this.resolveEffectivePortrait();
    this.sessionPortraitOverride = nextPortrait;
    this.controlsExpanded = false;
    this.syncWindowPresentation();
    this.applyDisplayOrientationSwitch(nextPortrait);
  }

  private selectCodec(codec: string): void {
    if (this.preferredCodec === codec) {
      return;
    }
    this.preferredCodec = codec;
    native.setPreferredCodec(codec);
    if (this.link.state === 'connected') {
      this.codecChangedWhileConnected = true;
    }
  }

  private selectStreamQuality(preset: number): void {
    const normalized: number = normalizeStreamQualityPreset(preset);
    if (this.streamQualityPreset === normalized) {
      return;
    }
    this.streamQualityPreset = normalized;
    native.setStreamQuality(normalized, normalizeMaxBitrateMbps(this.maxBitrateMbps));
    const parsed: EngineSnapshot | undefined = this.parseEngine();
    const sessionEstablished: boolean = parsed !== undefined && (
      parsed.session === 'streaming' || parsed.session === 'paused' ||
      parsed.session === 'reconfiguring' || parsed.session === 'awaiting_first_idr'
    );
    if (this.link.state === 'connected' && sessionEstablished && !this.hostSupportsStreamQuality) {
      this.showToast('当前电脑端版本暂不支持实时画质切换');
    }
  }

  private selectMaxBitrateMbps(mbps: number): void {
    const normalized: number = normalizeMaxBitrateMbps(mbps);
    if (this.maxBitrateMbps === normalized) {
      return;
    }
    this.maxBitrateMbps = normalized;
    native.setStreamQuality(normalizeStreamQualityPreset(this.streamQualityPreset), normalized);
    const parsed: EngineSnapshot | undefined = this.parseEngine();
    const sessionEstablished: boolean = parsed !== undefined && (
      parsed.session === 'streaming' || parsed.session === 'paused' ||
      parsed.session === 'reconfiguring' || parsed.session === 'awaiting_first_idr'
    );
    if (this.link.state === 'connected' && sessionEstablished && !this.hostSupportsStreamQuality) {
      this.showToast('当前电脑端版本暂不支持最高码率调节');
    }
  }

  private selectColorProfile(mode: number): void {
    const normalized: number = normalizeColorProfileMode(mode);
    if (this.colorProfileMode === normalized) {
      return;
    }
    this.colorProfileMode = normalized;
    native.setColorProfile(normalized);
    const parsed: EngineSnapshot | undefined = this.parseEngine();
    const sessionEstablished: boolean = parsed !== undefined && (
      parsed.session === 'streaming' || parsed.session === 'paused' ||
      parsed.session === 'reconfiguring' || parsed.session === 'awaiting_first_idr'
    );
    if (this.link.state === 'connected' && sessionEstablished && !this.hostSupportsColorProfile) {
      this.showToast('当前电脑端版本暂不支持色彩模式切换');
    }
  }

  private selectDynamicRangeMode(mode: number): void {
    const normalized: number = normalizeDynamicRangeMode(mode);
    if (normalized !== 0 && !this.clientSupportsHevcMain10) {
      this.showToast('当前设备不支持硬件 HEVC Main10，已保持 8-bit');
      return;
    }
    if (normalized === 2 && !this.clientSupportsHdr10Display) {
      this.showToast('当前屏幕暂不支持 HDR10 PQ 显示');
      return;
    }
    if (this.dynamicRangeMode === normalized) {
      return;
    }
    this.dynamicRangeMode = normalized;
    native.setDynamicRangeMode(normalized);
    const parsed: EngineSnapshot | undefined = this.parseEngine();
    const sessionEstablished: boolean = parsed !== undefined && (
      parsed.session === 'streaming' || parsed.session === 'paused' ||
      parsed.session === 'reconfiguring' || parsed.session === 'awaiting_first_idr'
    );
    if (normalized !== 0 && this.link.state === 'connected' && sessionEstablished && !this.hostSupportsHdr10) {
      this.showToast('当前电脑端版本暂不支持 10-bit / HDR，请升级桌面端');
    }
  }

  private selectRefreshHz(encodedHz: number): void {
    if (this.preferredRefreshHz === encodedHz) {
      return;
    }
    this.preferredRefreshHz = encodedHz;
    native.setPreferredRefreshHz(encodedHz);
    if (this.link.state === 'connected') {
      this.refreshChangedWhileConnected = true;
    }
  }

  private syncPreferredResolutionToNative(): void {
    const dims: Array<number> = resolveTargetResolutionDims(
      this.preferredResolution,
      this.customWidth,
      this.customHeight,
      this.resolveEffectivePortrait()
    );
    native.setPreferredResolution(dims[0], dims[1]);
  }

  private selectResolution(key: string): void {
    const normalized: string = normalizeResolutionKey(key);
    this.customResolutionError = '';
    if (normalized === 'custom') {
      this.customWidthDraft = `${this.customWidth}`;
      this.customHeightDraft = `${this.customHeight}`;
    }
    if (this.preferredResolution === normalized) {
      return;
    }
    this.preferredResolution = normalized;
    this.syncPreferredResolutionToNative();
    if (this.link.state === 'connected') {
      this.resolutionChangedWhileConnected = true;
    }
  }

  private applyCustomResolution(): void {
    const rawW: number = Number(this.customWidthDraft.trim());
    const rawH: number = Number(this.customHeightDraft.trim());
    if (!Number.isFinite(rawW) || !Number.isFinite(rawH) || rawW <= 0 || rawH <= 0) {
      this.customResolutionError = '请输入有效的正整数宽高';
      return;
    }
    const landW: number = Math.round(Math.max(rawW, rawH)) & ~1;
    const landH: number = Math.round(Math.min(rawW, rawH)) & ~1;
    if (landW < 640 || landW > 3840 || landH < 480 || landH > 2160) {
      this.customResolutionError = '范围需在 640–3840 × 480–2160 之间';
      return;
    }
    if (landW / landH > 3.5) {
      this.customResolutionError = '长宽比不能超过 3.5:1';
      return;
    }
    this.customResolutionError = '';
    const changed: boolean =
      this.preferredResolution !== 'custom' ||
      this.customWidth !== landW ||
      this.customHeight !== landH;
    this.customWidth = landW;
    this.customHeight = landH;
    this.customWidthDraft = `${landW}`;
    this.customHeightDraft = `${landH}`;
    this.preferredResolution = 'custom';
    this.syncPreferredResolutionToNative();
    if (changed && this.link.state === 'connected') {
      this.resolutionChangedWhileConnected = true;
    }
  }

  private loadBundleMetadata(): void {
    try {
      const info: bundleManager.BundleInfo =
        bundleManager.getBundleInfoForSelfSync(bundleManager.BundleFlag.GET_BUNDLE_INFO_DEFAULT);
      if (info.versionName && info.versionName.length > 0) {
        this.appVersionName = info.versionName;
      }
      if (info.versionCode > 0) {
        this.appVersionCode = info.versionCode;
      }
      if (info.name && info.name.length > 0) {
        this.appBundleName = info.name;
      }
    } catch (error) {
      // Keep fallback metadata if bundleManager query is unavailable.
    }
  }

  private triggerReconnect(forceHard: boolean = false): void {
    this.bgKeepAliveSuppressedByCancel = false;
    this.codecChangedWhileConnected = false;
    this.refreshChangedWhileConnected = false;
    this.resolutionChangedWhileConnected = false;
    this.safeAreaChangedWhileConnected = false;
    this.orientationChangedWhileConnected = false;
    this.reportDisplayMetricsSync();
    this.syncPreferredResolutionToNative();
    this.frameReady = false;
    this.fps = 0;
    this.rxFps = 0;
    this.dropRatePct = 0;
    this.bitrateMbps = 0;
    this.decodeAvgMs = -1;
    this.linkRttMs = -1;
    this.lastRendered = 0;
    this.lastReceived = 0;
    this.lastDropped = 0;
    this.lastRxBytes = 0;
    this.lastSampleAt = 0;
    const resetNow: number = Date.now();
    this.lastRenderedObserved = 0;
    this.lastRenderProgressAt = resetNow;
    this.displayRecoveryWatchdog.reset(resetNow);
    this.nonStreamingSince = 0;

    if (!forceHard && this.link.state === 'connected' && native.isRunning()) {
      if (native.reconnectSession()) {
        return;
      }
    }
    if (this.lanSessionActive || this.activeTransport.startsWith('lan') || this.activeTransport.startsWith('usb_ip')) {
      if (this.lanHostIp.length > 0) {
        this.handleConnectLanHost(
          this.lanHostIp,
          this.lanHostPort > 0 ? this.lanHostPort : 19820,
          '',
          this.lanFingerprint
        );
        return;
      }
    }
    if (this.link.state === 'disconnected') {
      this.accessoryLink.retry();
      return;
    }
    this.accessoryLink.reconnect();
  }

  private resetDisplayAutoReconnectBudget(): void {
    this.displayAutoReconnectPolicy.resetForNewLinkOrManualReconnect();
    this.autoReconnectAttempts = this.displayAutoReconnectPolicy.getAttempts();
  }

  private handleReconnectUsbAction(): void {
    this.bgKeepAliveSuppressedByCancel = false;
    this.resetDisplayAutoReconnectBudget();
    if (this.pendingTaskTransport !== 'usb') {
      this.clearPendingTaskIntent();
      this.clearPendingMirrorAutoEnter();
    }
    this.lanRecoverySinceMs = 0;
    this.displayLanRecovering = false;
    this.lanUserInitiated = false;
    if (this.lanSessionActive) {
      this.lanManager.stopLan();
      this.lanSessionActive = false;
      this.lanIsUsbIp = false;
      this.activeTransport = 'usb';
      this.lanHostIp = '';
      this.lanHostPort = 19820;
      this.lanHostName = '';
      this.lanFingerprint = '';
      this.lastSyncedLanTrustFp = '';
      this.lanRttMs = -1;
      this.lanLossPct = 0;
      this.lanFecRecovered = 0;
      this.frameReady = false;
      this.link = { state: 'searching', message: 'reconnecting_usb', accessoryFd: -1 };
      this.syncAccessoryPreemptionPolicy();
      this.accessoryLink.retry();
      return;
    }
    this.syncAccessoryPreemptionPolicy();
    if (this.accessoryLink.hasOpenHandle()) {
      this.accessoryLink.reconnect();
    } else {
      this.accessoryLink.retry();
    }
  }

  private startAccessoryServices(): void {
    this.accessoryLink.start();
    if (this.refreshTimer >= 0) {
      return;
    }
    this.refreshTimer = setInterval(() => {
      const json: string = native.snapshotJson();
      this.latestEngineJson = json;
      const onKeyboardPage: boolean = this.page === 'keyboard';
      if (!onKeyboardPage && json !== this.engine) {
        this.engine = json;
      }
      const parsed: EngineSnapshot | undefined = this.parseEngine();
      if (this.link.state !== 'connected') {
        if (!this.lanSessionActive && !this.lanUserInitiated && this.accessoryLink.hasOpenHandle() && native.isRunning()) {
          const transport: string = parsed !== undefined && parsed.transport !== undefined ? parsed.transport : '';
          if (!transport.startsWith('lan') && !transport.startsWith('usb_ip')) {
            this.accessoryLink.syncSnapshotIfConnected();
            return;
          }
        }
        if (this.frameReady) {
          this.frameReady = false;
        }
        this.closeDisplayKeyboard(true);
        this.defaultConnectModeController.resetSession();
        this.clearPendingMirrorAutoEnter();
        if (this.link.state === 'disconnected' || this.link.state === 'error') {
          this.clearPendingTaskIntent();
        }
        this.lanRecoverySinceMs = 0;
        this.displayLanRecovering = false;
        this.displayTransition.clear();
        this.syncDisplayTransitionUi();
        this.stopBackgroundKeepAlive();
        if (onKeyboardPage) {
          const calmLinkDrop: boolean =
            this.link.state === 'disconnected' &&
            (this.link.message === 'peer_disconnected' || this.link.message === 'user_disconnected');
          if (calmLinkDrop) {
            this.clearKeyboardReconnectState();
            this.sendReleaseAllAndCancel();
            this.enteredThisLink = false;
            this.navigate('home');
          } else if (this.keyboardReconnectState === 'connected') {
            if (this.autoReconnectEnabled) {
              this.beginKeyboardAutoReconnect(false);
            } else {
              this.keyboardReconnectState = 'failed';
            }
          }
        } else if (shouldReturnHomeOnDisconnect(
          this.page,
          false,
          this.link.state === 'disconnected',
          this.lanSessionActive,
          this.displayReconnectPending
        )) {
          if (this.page === 'drawing_tablet') {
            this.sendReleaseAllAndCancel();
          }
          this.frameReady = false;
          this.enteredThisLink = false;
          this.displayReconnectPending = false;
          this.displayReconnectDeadline = 0;
          this.reconnectSawTransition = false;
          this.syncTouchCapture();
          this.navigate('home');
        }
        return;
      }
      if (parsed === undefined) {
        return;
      }
      this.syncBackgroundAudioKeepAlive(parsed.session, parsed.audioActive === true);
      if (onKeyboardPage) {
        if (parsed.session === 'disconnected' ||
            parsed.session === 'stopped' ||
            parsed.session === 'failed' ||
            parsed.session === 'error') {
          this.defaultConnectModeController.resetSession();
          this.micGate.onDisconnect();
          this.teardownNativeMicForDisconnect();
          this.micActive = false;
          this.micMuted = false;
          this.micHostAck = false;
          this.frameReady = false;
          this.fps = 0;
          this.rxFps = 0;
          this.dropRatePct = 0;
          this.bitrateMbps = 0;
          this.decodeAvgMs = -1;
          this.linkRttMs = -1;
          if (parsed.failure === 'peer_disconnected') {
            this.clearKeyboardReconnectState();
            this.sendReleaseAllAndCancel();
            this.enteredThisLink = false;
            this.engine = json;
            this.navigate('home');
            this.showToast('电脑端已主动断开连接');
            return;
          }
          if (this.keyboardReconnectState === 'connected') {
            if (this.autoReconnectEnabled) {
              this.beginKeyboardAutoReconnect(false);
            } else {
              this.keyboardReconnectState = 'failed';
            }
          }
          return;
        }
        if (parsed.session === 'reconnecting') {
          this.teardownNativeMicForReconnect(parsed.micActive === true);
          return;
        }
        if (parsed.hostOs !== undefined && parsed.hostOs.length > 0 && parsed.hostOs !== this.handshakeHostOs) {
          this.handshakeHostOs = parsed.hostOs;
        }
        if (parsed.trackpadBackend !== undefined && parsed.trackpadBackend.length > 0 && parsed.trackpadBackend !== this.trackpadBackend) {
          this.trackpadBackend = parsed.trackpadBackend;
        }
        this.micActive = parsed.micActive === true;
        this.micMuted = parsed.micMuted === true;
        this.micDriverUnavailable = parsed.micDriverUnavailable === true;
        this.micHostAck = parsed.micHostAck === true;
        this.audioDownlinkActive = parsed.audioActive === true;
        if ((this.vibeMicStandbyPausedForBackground ||
             (this.vibeMicStandbyRequested &&
              !this.vibeMicStandbyActive &&
              !this.vibeMicStandbyStartInFlight &&
              !this.vibeMicStandbyFailed)) &&
            this.appInForeground &&
            this.keyboardLayoutMode === 'vibe' &&
            parsed.session === 'streaming') {
          if (!this.micDriverUnavailable && parseVibeCodingConfigJson(this.vibeConfigJson).phoneMicEnabled) {
            this.handleRequestVibeMicStandby(true);
          } else {
            this.vibeMicStandbyPausedForBackground = false;
          }
        }
        this.evaluateMicGate(parsed);
        const keyboardSessionReady: boolean =
          parsed.session === 'streaming' ||
          parsed.session === 'paused' ||
          parsed.session === 'reconfiguring' ||
          parsed.session === 'awaiting_first_idr';
        if (keyboardSessionReady) {
          this.defaultConnectModeController.markActiveSessionConsumed();
        }
        if (parsed.session === 'streaming') {
          if (this.keyboardReconnectState !== 'connected') {
            this.completeKeyboardReconnectRecovery();
          } else if (parsed.workMode !== 2 && (Date.now() - this.keyboardWorkModeLastSentAt) >= 1200) {
            native.setWorkMode(2);
            this.keyboardWorkModeLastSentAt = Date.now();
          }
        }
        return;
      }
      if (parsed.session === 'reconnecting') {
        this.teardownNativeMicForReconnect(parsed.micActive === true);
      }
      this.updateTelemetry(parsed);
      if (this.lanSessionActive && parsed.lanError !== undefined && parsed.lanError.length > 0) {
        const normErr: NormalizedLanError = normalizeLanErrorCode(parsed.lanError, parsed.error);
        const errKey: string = `${normErr.code}|${normErr.detail}`;
        if (normErr.code.length > 0 && errKey !== this.lastLanErrorCode) {
          this.lastLanErrorCode = errKey;
          const targetIp: string = parsed.lanIp !== undefined && parsed.lanIp.length > 0 ? parsed.lanIp : this.lanHostIp;
          this.lanStatusNotice = lanErrorDisplayMessage(normErr.code, normErr.detail, targetIp);
          this.showToast(this.lanStatusNotice);
          if (shouldEvictLanIpForError(normErr.code, normErr.detail)) {
            this.evictStaleLanHostIp(targetIp);
            if (this.page === 'home') {
              this.refreshLanHosts();
            }
          }
          if (normErr.code === 'auth_failed' ||
              normErr.code === 'fingerprint_mismatch' ||
              shouldEvictLanIpForError(normErr.code, normErr.detail)) {
            this.clearPendingMirrorAutoEnter();
            this.clearPendingTaskIntent();
          }
        }
      }
      if (parsed.session === 'disconnected' ||
          parsed.session === 'stopped' ||
          parsed.session === 'failed' ||
          parsed.session === 'error') {
        if (this.lanSessionActive) {
          const userInitiatedLan: boolean = this.lanUserInitiated;
          this.lanSessionActive = false;
          this.lanIsUsbIp = false;
          this.lanUserInitiated = false;
          this.resetDisplayAutoReconnectBudget();
          this.displayRecoveryWatchdog.reset(0);
          this.activeTransport = 'usb';
          this.lanHostIp = '';
          this.lanHostPort = 19820;
          this.lanHostName = '';
          this.lanFingerprint = '';
          this.lastSyncedLanTrustFp = '';
          this.lanRttMs = -1;
          this.lanLossPct = 0;
          this.lanFecRecovered = 0;
          this.lanTrustedHosts = this.lanManager.getTrustedHosts(this.resolveAbilityContext());
          this.link = {
            state: userInitiatedLan ? 'disconnected' : 'searching',
            message: userInitiatedLan ? 'user_disconnected' : 'lan_ended',
            accessoryFd: -1
          };
          if (userInitiatedLan) {
            this.accessoryLink.disconnectSession();
          }
          this.syncAccessoryPreemptionPolicy();
          if (this.page === 'home') {
            this.refreshLanHosts();
          }
        } else if (parsed.session === 'stopped' && this.link.state === 'connected') {
          this.accessoryLink.pollNow();
        }
        this.defaultConnectModeController.resetSession();
        this.clearPendingMirrorAutoEnter();
        this.clearPendingTaskIntent();
        this.lastWorkModeRejectionCount = 0;
        this.lanRecoverySinceMs = 0;
        this.displayLanRecovering = false;
        this.displayTransition.clear();
        this.syncDisplayTransitionUi();
        this.micGate.onDisconnect();
        this.teardownNativeMicForDisconnect();
        this.frameReady = false;
        this.hostSupportsCanvasNativeTouch = false;
        this.hostSupportsClipboardSync = false;
        this.hostSupportsTextInput = false;
        this.closeDisplayKeyboard(true);
        this.hostSupportsColorProfile = false;
        this.hostSupportsHdr10 = false;
        this.hostSupportsMicUplink = false;
        this.activeColorProfile = 0;
        this.activeDynamicRange = 0;
        this.activePixelFormat = '';
        this.hdrFallback8Bit = false;
        this.micActive = false;
        this.micMuted = false;
        this.audioDownlinkActive = false;
        this.micEchoHintShownThisSession = false;
        this.displayTouchRouter.clearCanvasTouch();
        this.fps = 0;
        this.rxFps = 0;
        this.dropRatePct = 0;
        this.bitrateMbps = 0;
        this.decodeAvgMs = -1;
        this.linkRttMs = -1;
        if (this.page === 'keyboard' || this.page === 'drawing_tablet') {
          this.sendReleaseAllAndCancel();
          this.enteredThisLink = false;
          this.navigate('home');
        } else if (shouldReturnHomeOnDisconnect(
          this.page,
          false,
          parsed.session === 'disconnected',
          this.lanSessionActive,
          false
        )) {
          this.enteredThisLink = false;
          this.displayReconnectPending = false;
          this.displayReconnectDeadline = 0;
          this.reconnectSawTransition = false;
          this.nonStreamingSince = 0;
          this.syncTouchCapture();
          this.navigate('home');
        }
        this.syncTouchCapture();
        return;
      }
      const now: number = Date.now();
      const renderedNow: number = parsed.decoderRendered || 0;
      const receivedNow: number = parsed.framesReceived || 0;
      const surfaceAttached: boolean = parsed.surface === 'attached';
      const surfaceGenResolution: SurfaceGenerationResolution = resolveSurfaceGeneration(
        parsed.surface_generation,
        surfaceAttached,
        this.lastNativeSurfaceGeneration,
        this.lastSurfaceAttached,
        this.displaySurfaceGeneration
      );
      this.lastNativeSurfaceGeneration = surfaceGenResolution.nextNativeSurfaceGen;
      this.lastSurfaceAttached = surfaceGenResolution.nextSurfaceAttached;
      this.displaySurfaceGeneration = surfaceGenResolution.generation;
      if (surfaceGenResolution.changed) {
        this.displayTransition.onSurfaceGenerationChanged(this.displaySurfaceGeneration, now);
      }
      const inForegroundWithSurface: boolean =
        parsed.lifecycle !== 'background' && surfaceAttached;
      const isLanTransport: boolean =
        this.lanSessionActive ||
        (parsed.transport !== undefined &&
          (parsed.transport.startsWith('lan') || parsed.transport.startsWith('usb_ip')));
      const watchdogRenderDead: boolean = this.displayRecoveryWatchdog.evaluateRenderDead({
        nowMs: now,
        isLanTransport: isLanTransport,
        isStreaming: parsed.session === 'streaming',
        inForegroundWithSurface: inForegroundWithSurface,
        workMode: parsed.workMode || this.currentWorkMode,
        fps: this.fps,
        framesReceived: receivedNow,
        framesDroppedWaitingKeyframe: parsed.decoderWaitingKeyframeDrops || 0,
        framesSubmitted: parsed.decoderSubmitted || 0,
        framesRendered: renderedNow,
        lanUnrecoverable: parsed.lanUnrecoverable || 0,
        decoderRecoveries: parsed.decoderRecoveries || 0,
        waitingForKeyframe: parsed.decoderWaitingForKeyframe === true
      });
      this.lastRenderedObserved = this.displayRecoveryWatchdog.getLastRenderedObserved();
      this.lastRenderProgressAt = this.displayRecoveryWatchdog.getLastRenderProgressAtMs();

      this.displayTransition.onSessionSample(
        this.page === 'display',
        true,
        parsed.session,
        parsed.workMode || this.currentWorkMode,
        parsed.decoderKeyframesRendered || 0,
        parsed.decoderOpens || 0,
        parsed.workModeAckRevision || 0,
        now,
        {
          inForegroundWithSurface: inForegroundWithSurface,
          workMode: parsed.workMode || this.currentWorkMode,
          framesReceived: receivedNow,
          framesRendered: renderedNow,
          framesDroppedWaitingKeyframe: parsed.decoderWaitingKeyframeDrops || 0,
          lanUnrecoverable: parsed.lanUnrecoverable || 0,
          decoderRecoveries: parsed.decoderRecoveries || 0,
          waitingForKeyframe: parsed.decoderWaitingForKeyframe === true,
          reconnectPending: this.displayReconnectPending
        },
        this.displaySurfaceGeneration
      );
      this.syncDisplayTransitionUi();

      const inLiveReconfigure: boolean =
        parsed.session === 'reconfiguring' || parsed.session === 'awaiting_first_idr';
      const sessionReady: boolean =
        parsed.session === 'streaming' || parsed.session === 'paused' || inLiveReconfigure;
      if (parsed.session === 'streaming' && inForegroundWithSurface && renderedNow > 0) {
        const renderActive: boolean = (now - this.lastRenderProgressAt) < 2000;
        const wasFrameReady: boolean = this.frameReady;
        this.frameReady = true;
        if (!wasFrameReady && this.page === 'display') {
          this.requestExternalInputFocus();
        }
        this.recordRecentUsbHost();
        if (!this.displayReconnectPending && renderActive) {
          this.nonStreamingSince = 0;
        }
      } else if (!sessionReady) {
        this.frameReady = false;
        if (this.activeResolution.length > 0 || this.activeCodec.length > 0) {
          this.recordRecentUsbHost();
        }
      }
      const renderActiveForBudget: boolean = (now - this.lastRenderProgressAt) < 2000;
      this.displayAutoReconnectPolicy.observeRenderSample({
        nowMs: now,
        isStreaming: parsed.session === 'streaming',
        inForegroundWithSurface: inForegroundWithSurface,
        reconnectPending: this.displayReconnectPending,
        renderDead: watchdogRenderDead,
        renderActive: renderActiveForBudget,
        framesRendered: renderedNow,
        decoderRecoveries: parsed.decoderRecoveries || 0
      });
      this.autoReconnectAttempts = this.displayAutoReconnectPolicy.getAttempts();
      if (this.maybeCompletePendingMirrorAutoEnter(parsed)) {
        return;
      }
      if (this.maybeAutoEnterDefaultWorkMode(sessionReady, parsed)) {
        return;
      }

      if (this.page === 'display') {
        const isNativeRecovering: boolean = isSessionRecovering(parsed.session, this.activeTransport);
        const isTerminalSession: boolean = !isNativeRecovering && isTerminalDisplaySession(parsed.session);
        if (!inForegroundWithSurface) {
          this.nonStreamingSince = 0;
          this.lastRenderProgressAt = now;
        } else if (isNativeRecovering) {
          this.nonStreamingSince = 0;
          if (this.lanRecoverySinceMs === 0) {
            this.lanRecoverySinceMs = now;
          }
          if (!this.displayLanRecovering) {
            this.displayLanRecovering = true;
          }
          if ((now - this.lanRecoverySinceMs) >= DISPLAY_LAN_RECOVERY_BUDGET_MS) {
            this.lanRecoverySinceMs = 0;
            this.displayLanRecovering = false;
            this.displayReconnectPending = false;
            this.displayReconnectDeadline = 0;
            this.reconnectSawTransition = false;
            this.nonStreamingSince = 0;
            this.frameReady = false;
            this.enteredThisLink = false;
            this.syncTouchCapture();
            this.navigate('home');
          }
        } else if (isTerminalSession) {
          this.lanRecoverySinceMs = 0;
          this.displayLanRecovering = false;
          this.displayReconnectPending = false;
          this.displayReconnectDeadline = 0;
          this.reconnectSawTransition = false;
          this.nonStreamingSince = 0;
          this.frameReady = false;
          this.enteredThisLink = false;
          this.syncTouchCapture();
          this.navigate('home');
        } else if (this.displayReconnectPending) {
          this.lanRecoverySinceMs = 0;
          this.displayLanRecovering = false;
          if (parsed.session !== 'streaming' || renderedNow < this.reconnectBaselineRendered) {
            this.reconnectSawTransition = true;
          }
          const recovered: boolean =
            parsed.session === 'streaming' && renderedNow > 0 &&
            (this.reconnectSawTransition || renderedNow > this.reconnectBaselineRendered) &&
            (now - this.lastRenderProgressAt) < 2000;
          if (recovered) {
            this.displayReconnectPending = false;
            this.displayReconnectDeadline = 0;
            this.reconnectSawTransition = false;
          } else if (now >= this.displayReconnectDeadline) {
            this.displayReconnectPending = false;
            this.displayReconnectDeadline = 0;
            this.reconnectSawTransition = false;
            this.frameReady = false;
            this.enteredThisLink = false;
            this.syncTouchCapture();
            this.navigate('home');
          }
        } else {
          this.lanRecoverySinceMs = 0;
          this.displayLanRecovering = false;
          const leftStreaming: boolean =
            parsed.session !== 'streaming' && parsed.session !== 'paused';
          if (leftStreaming) {
            if (this.nonStreamingSince === 0) {
              this.nonStreamingSince = now;
            }
          } else {
            this.nonStreamingSince = 0;
          }
          const renderDead: boolean = watchdogRenderDead;
          const nonStreamingGraceMs: number = inLiveReconfigure ? 6000 : 2000;
          const sessionDead: boolean =
            this.nonStreamingSince > 0 && (now - this.nonStreamingSince) >= nonStreamingGraceMs;

          if (sessionDead) {
            this.frameReady = false;
            this.enteredThisLink = false;
            this.displayReconnectPending = false;
            this.displayReconnectDeadline = 0;
            this.reconnectSawTransition = false;
            this.nonStreamingSince = 0;
            this.syncTouchCapture();
            this.navigate('home');
          } else if (renderDead) {
            if (this.displayAutoReconnectPolicy.consumeAutoReconnectAttempt(this.autoReconnectEnabled)) {
              this.autoReconnectAttempts = this.displayAutoReconnectPolicy.getAttempts();
              this.displayReconnectPending = true;
              this.displayReconnectDeadline = now + 5000;
              this.reconnectBaselineRendered = renderedNow;
              this.reconnectSawTransition = false;
              this.triggerReconnect(false);
            } else {
              this.autoReconnectAttempts = this.displayAutoReconnectPolicy.getAttempts();
              this.displayReconnectPending = false;
              this.displayReconnectDeadline = 0;
              this.reconnectSawTransition = false;
              this.nonStreamingSince = 0;
              this.frameReady = false;
              this.enteredThisLink = false;
              this.syncTouchCapture();
              this.navigate('home');
            }
          }
        }
      }
      this.syncTouchCapture();
    }, 250);
  }

  private stopAccessoryServices(): void {
    this.stopLanHomePollTimer();
    if (this.refreshTimer >= 0) {
      clearInterval(this.refreshTimer);
      this.refreshTimer = -1;
    }
    this.accessoryLink.stop();
  }

  private refreshBatteryLevel(force: boolean = false): void {
    const now: number = Date.now();
    if (!force && this.lastBatterySampleAt > 0 && (now - this.lastBatterySampleAt) < 15000) {
      return;
    }
    this.lastBatterySampleAt = now;
    try {
      const soc: number = batteryInfo.batterySOC;
      if (Number.isFinite(soc) && soc >= 0 && soc <= 100) {
        this.batteryLevel = Math.round(soc);
      }
    } catch (error) {
      // Keep previous battery level if query fails.
    }
  }

  aboutToAppear(): void {
    this.isDisappeared = false;
    this.backgroundAudioKeeper.setSystemCancelCallback(() => {
      this.bgKeepAliveSuppressedByCancel = true;
    });
    this.backgroundAudioKeeper.setMediaSessionStopCallback(() => {
      this.syncBackgroundAudioKeepAlive();
    });
    this.syncPressureCurveFromStorage();
    this.loadBundleMetadata();
    this.refreshBatteryLevel(true);
    this.reportDisplayMetricsSync();
    const metricsReady: Promise<void> = this.reportDisplayMetricsAsync();
    this.customWidthDraft = `${this.customWidth}`;
    this.customHeightDraft = `${this.customHeight}`;
    native.setPreferredCodec(this.preferredCodec);
    native.setStreamQuality(
      normalizeStreamQualityPreset(this.streamQualityPreset),
      normalizeMaxBitrateMbps(this.maxBitrateMbps)
    );
    native.setColorProfile(normalizeColorProfileMode(this.colorProfileMode));
    native.setDynamicRangeMode(normalizeDynamicRangeMode(this.dynamicRangeMode));
    native.setPreferredRefreshHz(this.preferredRefreshHz);
    native.setAudioPlaybackEnabled(this.audioPlaybackEnabled);
    native.setMicAecEnabled(this.micAecEnabled);
    this.syncAutoReconnectToNative();
    this.syncDisplayMultiFingerConfig();
    this.syncPreferredResolutionToNative();
    try {
      native.setClipboardCallback((text: string) => {
        void this.handleRemoteClipboardText(text);
      });
      const pendingClip: string = native.takeClipboardText();
      if (pendingClip.length > 0) {
        void this.handleRemoteClipboardText(pendingClip);
      }
    } catch (_err) {
      // Ignore if native clipboard callback is unavailable.
    }
    window.getLastWindow(this.getUIContext().getHostContext()).then((appWindow: window.Window) => {
      this.mainWindow = appWindow;
      this.updateWindowMetrics(appWindow);
      appWindow.on('windowSizeChange', this.handleWindowSizeChange);
      appWindow.on('avoidAreaChange', this.handleAvoidAreaChange);
      this.applyWindowPresentation(appWindow);
    }).catch(() => {});
    const timeoutPromise: Promise<void> = new Promise<void>((resolve) => {
      setTimeout(() => resolve(), 40);
    });
    Promise.race([metricsReady, timeoutPromise]).then(() => {
      if (!this.isDisappeared) {
        this.startAccessoryServices();
        this.refreshLanHosts();
        if (this.page === 'home') {
          this.startLanHomePollTimer();
        }
      }
    }).catch(() => {
      if (!this.isDisappeared) {
        this.startAccessoryServices();
        this.refreshLanHosts();
        if (this.page === 'home') {
          this.startLanHomePollTimer();
        }
      }
    });
  }

  aboutToDisappear(): void {
    this.isDisappeared = true;
    this.micGate.onDisconnect();
    this.teardownNativeMicForDisconnect();
    this.clearAutoRotateTimer();
    this.clearExternalFocusTimer();
    this.clearDisplayGestureGateTimer();
    this.clearDisplayGestureToastTimer();
    if (this.copiedDiagnosticTimer !== -1) {
      clearTimeout(this.copiedDiagnosticTimer);
      this.copiedDiagnosticTimer = -1;
    }
    this.displayGestureToastVisible = false;
    this.clearKeyboardReconnectState();
    if (this.lastNativeSurfaceGeneration >= 0) {
      this.lastSurfaceAttached = false;
      this.lastNativeSurfaceGeneration = -1;
      this.displayTransition.clear();
    } else if (this.lastSurfaceAttached) {
      this.lastSurfaceAttached = false;
      this.displaySurfaceGeneration += 1;
      this.displayTransition.onSurfaceGenerationChanged(this.displaySurfaceGeneration, Date.now());
    }
    this.backgroundAudioKeeper.dispose(this.resolveAbilityContext());
    if (this.mainWindow !== undefined) {
      try {
        this.mainWindow.off('windowSizeChange', this.handleWindowSizeChange);
        this.mainWindow.off('avoidAreaChange', this.handleAvoidAreaChange);
      } catch (error) {
        // Window may already be destroyed.
      }
      this.mainWindow = undefined;
    }
    if (this.touchCaptureActive) {
      this.touchCaptureActive = false;
      native.setTouchEnabled(false);
    }
    this.displayGestureRecognizer.reset(true, this.displayGestureListener);
    this.displayPenRouter.cancelIfActive(false);
    this.releaseExternalInput();
    try {
      native.setClipboardCallback(null);
    } catch (_err) {
      // Ignore teardown cleanup errors.
    }
    if (this.lanSessionActive) {
      this.lanManager.stopLan();
      this.lanSessionActive = false;
      this.lanIsUsbIp = false;
      this.lanUserInitiated = false;
    }
    this.stopAccessoryServices();
  }

  onPageHide(): void {
    this.pressureCurveModalOpen = false;
    this.closeDisplayKeyboard(true);
    this.releaseExternalInput();
    this.clearDisplayGestureGateTimer();
    this.clearDisplayGestureToastTimer();
    this.displayGestureToastVisible = false;
    if (this.page === 'keyboard' || this.page === 'drawing_tablet') {
      this.sendReleaseAllAndCancel();
    }
    if (this.page === 'drawing_tablet') {
      this.drawingTabletHideToken += 1;
    } else {
      this.displayGestureRecognizer.reset(true, this.displayGestureListener);
      this.displayPenRouter.cancelIfActive(false);
      this.displayPenActive = false;
      this.syncDisplayGestureGate();
    }
  }

  private syncPressureCurveFromStorage(): void {
    const parsed: PressureCurveConfig = parsePressureCurveConfigJson(this.pressureCurveConfigJson);
    this.pressureCurveConfig = parsed;
    this.displayPenRouter.setPressureCurveConfig(parsed);
  }

  private onPressureCurveJsonChanged(): void {
    this.syncPressureCurveFromStorage();
  }

  private applyPressureCurveConfig(next: PressureCurveConfig): void {
    this.pressureCurveConfig = next;
    this.displayPenRouter.setPressureCurveConfig(next);
    this.pressureCurveConfigJson = serializePressureCurveConfig(next);
  }

  private parseEngine(): EngineSnapshot | undefined {
    const raw: string = this.latestEngineJson;
    if (raw === '{}') {
      return undefined;
    }
    try {
      return JSON.parse(raw) as EngineSnapshot;
    } catch (error) {
      return undefined;
    }
  }

  private updateTelemetry(parsed: EngineSnapshot | undefined): void {
    if (parsed === undefined) {
      this.fps = 0;
      this.rxFps = 0;
      this.dropRatePct = 0;
      this.bitrateMbps = 0;
      this.decodeAvgMs = -1;
      this.linkRttMs = -1;
      this.decoderOutMaxGapMs = 0;
      this.decoderPushMaxGapMs = 0;
      this.decoderOutJitter3x = 0;
      this.decoderPushJitter3x = 0;
      this.decoderWaitingForKeyframe = false;
      this.effectiveTargetRefreshHz = 60;
      this.activeCodec = '';
      this.activeResolution = '';
      this.droppedFrames = 0;
      return;
    }
    this.activeCodec = parsed.codec || '';
    this.activeResolution = parsed.resolution || '';
    if (parsed.transport !== undefined && parsed.transport.length > 0) {
      this.activeTransport = parsed.transport;
    }
    if (parsed.lanIsUsbIp !== undefined && parsed.lanIsUsbIp !== this.lanIsUsbIp) {
      this.lanIsUsbIp = parsed.lanIsUsbIp;
      this.syncAccessoryPreemptionPolicy();
    }
    if (parsed.lanIp !== undefined) {
      this.lanHostIp = parsed.lanIp;
    }
    if (parsed.lanHostName !== undefined) {
      this.lanHostName = parsed.lanHostName;
    }
    if (parsed.lanFingerprint !== undefined && parsed.lanFingerprint.length > 0) {
      this.lanFingerprint = parsed.lanFingerprint;
    }
    if (parsed.lanRttMs !== undefined) {
      this.lanRttMs = parsed.lanRttMs;
    }
    if (parsed.lanLossPct !== undefined) {
      this.lanLossPct = parsed.lanLossPct;
    }
    if (parsed.lanFecRecovered !== undefined) {
      this.lanFecRecovered = parsed.lanFecRecovered;
    }
    if (parsed.workMode !== undefined && parsed.workMode > 0) {
      this.currentWorkMode = parsed.workMode;
      if (parsed.workMode === 1 || parsed.workMode === 3) {
        this.lastDisplayWorkMode = parsed.workMode;
      }
    }
    const handshakeEstablished: boolean =
      parsed.session === 'streaming' || parsed.session === 'paused' ||
      parsed.session === 'reconfiguring' || parsed.session === 'awaiting_first_idr';
    if (handshakeEstablished) {
      if (this.lanSessionActive) {
        const trustKey: string = this.lanFingerprint.length > 0 ? this.lanFingerprint : this.lanHostIp;
        if (trustKey.length > 0 && trustKey !== this.lastSyncedLanTrustFp) {
          this.lastSyncedLanTrustFp = trustKey;
          this.lanTrustedHosts = this.lanManager.getTrustedHosts(this.resolveAbilityContext());
          const fpMatch: string = this.lanFingerprint;
          const ipMatch: string = this.lanHostIp;
          this.lanDiscoveredHosts = this.lanDiscoveredHosts.map((host: DiscoveredLanHost): DiscoveredLanHost => {
            const matched: boolean =
              (fpMatch.length > 0 && host.fingerprint === fpMatch) ||
              (ipMatch.length > 0 && host.ip === ipMatch);
            if (!matched || host.trusted) {
              return host;
            }
            const updated: DiscoveredLanHost = {
              ip: host.ip,
              tcpPort: host.tcpPort,
              hostName: host.hostName,
              osTag: host.osTag,
              fingerprint: host.fingerprint,
              lastSeenMs: host.lastSeenMs,
              trusted: true,
              isUsbIp: host.isUsbIp
            };
            const cacheKey: string = this.lanHostCacheKey(updated);
            const cached: LanHostCacheEntry | undefined = this.lanHostCache.get(cacheKey);
            if (cached !== undefined) {
              cached.host = updated;
            }
            return updated;
          });
        }
      }
      if (parsed.hostSupportsMirrorDisplay !== undefined) {
        this.hostSupportsMirrorDisplay = parsed.hostSupportsMirrorDisplay;
      }
      if (parsed.hostSupportsStreamQuality !== undefined) {
        this.hostSupportsStreamQuality = parsed.hostSupportsStreamQuality;
      }
      if (parsed.hostSupportsStylusPen !== undefined) {
        this.hostSupportsStylusPen = parsed.hostSupportsStylusPen;
      }
      if (parsed.hostSupportsCanvasNativeTouch !== undefined) {
        this.hostSupportsCanvasNativeTouch = parsed.hostSupportsCanvasNativeTouch;
      }
      if (parsed.hostSupportsClipboardSync !== undefined) {
        this.hostSupportsClipboardSync = parsed.hostSupportsClipboardSync;
      }
      if (parsed.hostSupportsTextInput !== undefined) {
        this.hostSupportsTextInput = parsed.hostSupportsTextInput;
      }
      if (parsed.hostSupportsColorProfile !== undefined) {
        this.hostSupportsColorProfile = parsed.hostSupportsColorProfile;
      }
      if (parsed.hostSupportsHdr10 !== undefined) {
        this.hostSupportsHdr10 = parsed.hostSupportsHdr10;
      }
      if (parsed.hostSupportsMicUplink !== undefined) {
        this.hostSupportsMicUplink = parsed.hostSupportsMicUplink;
      }
      if (parsed.activeColorProfile !== undefined) {
        this.activeColorProfile = normalizeColorProfileMode(parsed.activeColorProfile);
      }
      if (parsed.activeDynamicRange !== undefined) {
        this.activeDynamicRange = normalizeDynamicRangeMode(parsed.activeDynamicRange);
      }
      if (parsed.activePixelFormat !== undefined) {
        this.activePixelFormat = parsed.activePixelFormat;
      }
      if (parsed.hdrFallback8Bit !== undefined) {
        this.hdrFallback8Bit = parsed.hdrFallback8Bit;
      }
    }
    if (parsed.clientSupportsHevcMain10 !== undefined) {
      this.clientSupportsHevcMain10 = parsed.clientSupportsHevcMain10;
    }
    if (parsed.clientSupportsHdr10Display !== undefined) {
      this.clientSupportsHdr10Display = parsed.clientSupportsHdr10Display;
    }
    if (parsed.session === 'reconnecting') {
      this.micActive = false;
      this.micMuted = false;
      this.micHostAck = false;
    } else {
      this.micActive = parsed.micActive === true;
      this.micMuted = parsed.micMuted === true;
      this.micDriverUnavailable = parsed.micDriverUnavailable === true;
      this.micHostAck = parsed.micHostAck === true;
    }
    this.audioDownlinkActive = parsed.audioActive === true;
    this.evaluateMicGate(parsed);
    if (this.audioDownlinkActive && this.micActive && !this.micMuted && !this.micEchoHintShownThisSession) {
      this.micEchoHintShownThisSession = true;
      this.showToast('同时开启电脑音频与平板麦克风，建议佩戴耳机以防回声', 3000);
    }
    if (parsed.tabletTargetWidth !== undefined && parsed.tabletTargetWidth > 0) {
      this.tabletTargetWidth = parsed.tabletTargetWidth;
    }
    if (parsed.tabletTargetHeight !== undefined && parsed.tabletTargetHeight > 0) {
      this.tabletTargetHeight = parsed.tabletTargetHeight;
    }
    if (parsed.session === 'streaming') {
      if (parsed.workMode === 4 && !this.isPhone && this.page === 'display') {
        this.activeWorkModeId = 'drawing_tablet';
        this.recordLastWorkMode('drawing_tablet');
        this.displayReconnectPending = false;
        this.nonStreamingSince = 0;
        this.navigate('drawing_tablet');
      } else if ((parsed.workMode === 1 || parsed.workMode === 3) && this.page === 'drawing_tablet') {
        this.drawingTabletHideToken += 1;
        this.sendReleaseAllAndCancel();
        const resetNow: number = Date.now();
        this.lastRenderProgressAt = resetNow;
        this.displayRecoveryWatchdog.reset(resetNow);
        this.displayAutoReconnectPolicy.clearHealthyWindow();
        this.nonStreamingSince = 0;
        this.displayReconnectPending = false;
        this.reconnectSawTransition = false;
        this.activeWorkModeId = parsed.workMode === 3 ? 'mirror_display' : 'extend_display';
        this.recordLastWorkMode(this.activeWorkModeId);
        this.navigate('display');
      }
    }
    const rejCount: number = parsed.workModeRejectionCount || 0;
    if (rejCount < this.lastWorkModeRejectionCount) {
      this.lastWorkModeRejectionCount = rejCount;
    } else if (rejCount > this.lastWorkModeRejectionCount) {
      this.lastWorkModeRejectionCount = rejCount;
      const wasWaitingMirror: boolean =
        this.pendingMirrorAutoEnter ||
        this.activeWorkModeId === 'mirror_display' ||
        this.currentWorkMode === 3;
      this.clearPendingMirrorAutoEnter();
      this.clearPendingTaskIntent();
      this.displayTransition.onWorkModeRejected();
      this.syncDisplayTransitionUi();
      this.showToast(
        wasWaitingMirror
          ? '电脑当前未检测到激活的物理显示器，无法进入镜像主屏'
          : '电脑当前未检测到激活的物理显示器，无法切换该模式'
      );
    }
    if (parsed.hostOs !== undefined && parsed.hostOs.length > 0) {
      this.handshakeHostOs = parsed.hostOs;
    }
    if (parsed.trackpadBackend !== undefined && parsed.trackpadBackend.length > 0) {
      this.trackpadBackend = parsed.trackpadBackend;
    }
    const totalDropped: number = (parsed.framesDropped || 0) + (parsed.decoderDropped || 0);
    this.droppedFrames = totalDropped;
    this.decodeAvgMs = (parsed.decodeAvgMs !== undefined && parsed.decodeAvgMs >= 0)
      ? parsed.decodeAvgMs
      : -1;
    this.linkRttMs = (parsed.linkRttMs !== undefined && parsed.linkRttMs >= 0)
      ? parsed.linkRttMs
      : -1;
    const outMaxCandidate: number = Math.max(
      parsed.decoderOutMaxGapMs || 0,
      parsed.decoderWinOutMaxGapMs || 0
    );
    const pushMaxCandidate: number = Math.max(
      parsed.decoderPushMaxGapMs || 0,
      parsed.decoderWinPushMaxGapMs || 0
    );
    this.decoderOutMaxGapMs = outMaxCandidate > 0 ? outMaxCandidate : 0;
    this.decoderPushMaxGapMs = pushMaxCandidate > 0 ? pushMaxCandidate : 0;
    const outJitter3xCompleted: number = parsed.decoderOutJitter3x || 0;
    const outJitter3xWin: number = parsed.performance?.decoderJitter?.winOutJitter3x || 0;
    const pushJitter3xCompleted: number = parsed.decoderPushJitter3x || 0;
    const pushJitter3xWin: number = parsed.performance?.decoderJitter?.winPushJitter3x || 0;
    this.decoderOutJitter3x = Math.max(0, outJitter3xCompleted + outJitter3xWin);
    this.decoderPushJitter3x = Math.max(0, pushJitter3xCompleted + pushJitter3xWin);
    this.decoderWaitingForKeyframe = parsed.decoderWaitingForKeyframe === true;
    const refreshCandidate: number =
      parsed.preferredRefreshHz !== undefined && parsed.preferredRefreshHz > 0
        ? parsed.preferredRefreshHz
        : (parsed.displayRefreshHz !== undefined && parsed.displayRefreshHz > 0
          ? parsed.displayRefreshHz
          : this.preferredRefreshHz);
    this.effectiveTargetRefreshHz = refreshCandidate > 0 ? refreshCandidate : 60;
    this.refreshBatteryLevel(false);

    const now: number = Date.now();
    const rendered: number = parsed.decoderRendered || 0;
    const received: number = parsed.framesReceived || 0;
    const rxBytes: number = parsed.rxBytes || 0;
    if (this.lastSampleAt === 0 || rendered < this.lastRendered ||
        received < this.lastReceived || totalDropped < this.lastDropped ||
        rxBytes < this.lastRxBytes) {
      this.lastRendered = rendered;
      this.lastReceived = received;
      this.lastDropped = totalDropped;
      this.lastRxBytes = rxBytes;
      this.lastSampleAt = now;
      return;
    }
    const elapsedMs: number = now - this.lastSampleAt;
    if (elapsedMs < 450) {
      return;
    }
    const frameDelta: number = rendered - this.lastRendered;
    const rxDelta: number = received - this.lastReceived;
    const dropDelta: number = Math.max(0, totalDropped - this.lastDropped);
    const byteDelta: number = rxBytes - this.lastRxBytes;
    this.fps = Math.round(frameDelta * 1000 / elapsedMs);
    this.rxFps = Math.round(rxDelta * 1000 / elapsedMs);
    const denom: number = rxDelta + dropDelta;
    this.dropRatePct = denom > 0 ? (dropDelta * 100 / denom) : 0;
    const isLanTransport: boolean =
      this.lanSessionActive ||
      this.activeTransport.startsWith('lan') ||
      this.activeTransport.startsWith('usb_ip');
    const measuredRxKbps: number | undefined = parsed.performance?.measuredRxBitrateKbps;
    if (isLanTransport && parsed.lanBitrateKbps !== undefined && parsed.lanBitrateKbps > 0) {
      this.bitrateMbps = parsed.lanBitrateKbps / 1000.0;
    } else if (isLanTransport && measuredRxKbps !== undefined && measuredRxKbps > 0) {
      this.bitrateMbps = measuredRxKbps / 1000.0;
    } else {
      this.bitrateMbps = (byteDelta * 8) / (elapsedMs * 1000);
    }
    this.lastRendered = rendered;
    this.lastReceived = received;
    this.lastDropped = totalDropped;
    this.lastRxBytes = rxBytes;
    this.lastSampleAt = now;
  }

  private localDeviceLabel(): string {
    try {
      const market: string = deviceInfo.marketName ? deviceInfo.marketName.trim() : '';
      if (market.length > 0 && market !== 'default') {
        return market;
      }
    } catch (error) {
      // Fallback to generic device category label below.
    }
    return this.isPhone ? '鸿蒙手机' : '鸿蒙平板';
  }

  private showToast(message: string, durationMs: number = 2200): void {
    try {
      this.getUIContext().getPromptAction().showToast({
        message: message,
        duration: durationMs
      });
    } catch (error) {
      // Ignore transient UIContext lookup errors during teardown.
    }
  }

  private onAppForegroundChanged(): void {
    if (!this.appInForeground) {
      this.micGate.onTrueBackground();
      this.vibeMicStandbyToken += 1;
      this.vibeMicStandbyFailed = false;
      const hadStandby: boolean = this.vibeMicStandbyRequested || this.vibeMicStandbyActive;
      this.vibeMicStandbyRequested = false;
      this.vibeMicStandbyActive = false;
      this.vibeMicStandbyStartedAtMs = 0;
      if (hadStandby) {
        if (!this.micDriverUnavailable) {
          this.vibeMicStandbyPausedForBackground = true;
          try {
            native.setMicLocalMuted(true);
            native.stopMicCapture();
            native.requestMicHotStandby(false);
          } catch (_err) {
            // Guard older native binary.
          }
        } else {
          this.vibeMicStandbyPausedForBackground = false;
          try {
            native.stopMicCapture();
          } catch (_err) {
            // Guard older native binary.
          }
        }
      } else {
        try {
          native.stopMicCapture();
        } catch (_err) {
          // Guard older native binary.
        }
      }
      this.micActive = false;
      this.micMuted = false;
      this.micHostAck = false;
      this.closeDisplayKeyboard(true);
      this.releaseExternalInput();
      if (this.page === 'keyboard') {
        this.sendReleaseAllAndCancel();
      }
      return;
    }
    this.micGate.onForeground();
    this.vibeMicStandbyFailed = false;
    if (!this.isDisappeared) {
      if (this.page === 'home') {
        this.refreshLanHosts();
      }
      this.accessoryLink.pollNow();
    }
    if (!this.isDisappeared && this.link.state === 'connected') {
      this.latestEngineJson = native.snapshotJson();
      const parsed: EngineSnapshot | undefined = this.parseEngine();
      if (this.vibeMicStandbyPausedForBackground) {
        const eligible: boolean =
          this.page === 'keyboard' &&
          this.keyboardLayoutMode === 'vibe' &&
          !this.micDriverUnavailable &&
          parsed?.micDriverUnavailable !== true &&
          parseVibeCodingConfigJson(this.vibeConfigJson).phoneMicEnabled;
        if (!eligible) {
          this.vibeMicStandbyPausedForBackground = false;
          this.evaluateMicGate(parsed);
        } else if (parsed?.session === 'streaming') {
          this.handleRequestVibeMicStandby(true);
        } else {
          this.evaluateMicGate(parsed);
        }
      } else {
        this.evaluateMicGate(parsed);
      }
    } else if (!this.isDisappeared) {
      this.vibeMicStandbyPausedForBackground = false;
    }
  }

  private snapshotMicHotStandby(): boolean {
    return /"micHotStandby"\s*:\s*true/.test(this.latestEngineJson);
  }

  private teardownNativeMicForDisconnect(): void {
    this.vibeMicStandbyToken += 1;
    const hadStandby: boolean =
      this.vibeMicStandbyRequested ||
      this.vibeMicStandbyActive ||
      this.vibeMicStandbyPausedForBackground;
    this.vibeMicStandbyRequested = false;
    this.vibeMicStandbyActive = false;
    this.vibeMicStandbyFailed = false;
    this.vibeMicStandbyPausedForBackground = false;
    this.vibeMicStandbyStartedAtMs = 0;
    this.micBuiltInFallbackAttempted = false;
    this.micZeroRmsConsecutivePolls = 0;
    try {
      native.stopMicCapture();
      if (hadStandby) {
        native.requestMicHotStandby(false);
      }
    } catch (_err) {
      // Guard older native binary.
    }
  }

  private teardownNativeMicForReconnect(micActiveFromSnapshot: boolean = false): void {
    const hadMicState: boolean =
      this.micActive ||
      micActiveFromSnapshot ||
      this.micHostAck ||
      this.micGate.isPermissionRequestInFlight() ||
      this.vibeMicStandbyRequested ||
      this.vibeMicStandbyActive ||
      this.vibeMicStandbyStartInFlight ||
      this.vibeMicStandbyPausedForBackground;
    this.micGate.onDisconnect();
    if (hadMicState) {
      this.teardownNativeMicForDisconnect();
    }
    this.micActive = false;
    this.micMuted = false;
    this.micHostAck = false;
  }

  private evaluateMicGate(parsed: EngineSnapshot | undefined): void {
    if (parsed === undefined || this.isDisappeared) {
      return;
    }
    const connected: boolean = this.link.state === 'connected';
    const streaming: boolean = parsed.session === 'streaming';
    const micRequested: boolean = parsed.micRequested === true;
    const micActive: boolean = parsed.micActive === true;
    const sessionGen: number = parsed.micSessionGen || 0;
    const requestGen: number = parsed.micRequestGen || 0;
    if (!micRequested || parsed.micDriverUnavailable === true) {
      this.micGate.onHostStop();
      if (parsed.micDriverUnavailable === true) {
        this.vibeMicStandbyToken += 1;
        this.vibeMicStandbyActive = false;
        this.vibeMicStandbyRequested = false;
        this.vibeMicStandbyPausedForBackground = false;
        this.vibeMicStandbyStartedAtMs = 0;
        if (micActive || this.micActive) {
          try {
            native.stopMicCapture();
          } catch (_err) {
            // Guard older native binary.
          }
        }
        this.micActive = false;
        this.micMuted = false;
        this.micHostAck = false;
      } else if (!this.snapshotMicHotStandby() && !this.vibeMicStandbyStartInFlight) {
        const withinStandbyGrace: boolean =
          this.vibeMicStandbyActive &&
          this.vibeMicStandbyRequested &&
          micActive &&
          this.vibeMicStandbyStartedAtMs > 0 &&
          (Date.now() - this.vibeMicStandbyStartedAtMs) < VIBE_MIC_STANDBY_START_GRACE_MS;
        if (withinStandbyGrace) {
          return;
        }
        if (this.vibeMicStandbyActive) {
          this.vibeMicStandbyActive = false;
          this.vibeMicStandbyStartedAtMs = 0;
          if (!micActive) {
            this.vibeMicStandbyRequested = false;
          }
        }
        if (micActive && !this.vibeMicStandbyRequested) {
          try {
            native.stopMicCapture();
          } catch (_err) {
            // Guard older native binary.
          }
          this.micActive = false;
          this.micMuted = false;
          this.micHostAck = false;
        }
      }
      return;
    }
    if (micActive && parsed.micMuted !== true) {
      let rms: number = 0;
      try {
        rms = native.micRmsLevel();
      } catch (_err) {
        rms = 0;
      }
      if (rms > 0.00001) {
        this.micZeroRmsConsecutivePolls = 0;
      } else {
        this.micZeroRmsConsecutivePolls += 1;
        if (this.micZeroRmsConsecutivePolls >= 4 && !this.micBuiltInFallbackAttempted) {
          this.micBuiltInFallbackAttempted = true;
          void this.ensureBuiltInMicIfUsbHubSilent(true);
        }
      }
    } else {
      this.micZeroRmsConsecutivePolls = 0;
      if (!micActive) {
        this.micBuiltInFallbackAttempted = false;
      }
    }
    const token: MicPermissionToken | undefined = this.micGate.beginPermissionRequestIfNeeded(
      connected,
      streaming,
      micRequested,
      micActive,
      sessionGen,
      requestGen
    );
    if (token !== undefined) {
      void this.requestMicPermissionAndStart(token);
    }
  }

  private async requestMicPermissionAndStart(token: MicPermissionToken): Promise<void> {
    if (this.isDisappeared) {
      return;
    }
    try {
      const ctx: common.UIAbilityContext | undefined = this.resolveAbilityContext();
      if (ctx === undefined) {
        this.latestEngineJson = native.snapshotJson();
        const latest: EngineSnapshot | undefined = this.parseEngine();
        if (latest !== undefined && this.micGate.canCommitPermissionResult(
          token,
          this.link.state === 'connected',
          latest.session === 'streaming',
          latest.micRequested === true,
          latest.micSessionGen || 0,
          latest.micRequestGen || 0
        )) {
          native.reportMicPermissionDenied(token.sessionGen, token.requestGen);
        }
        return;
      }
      const atManager: abilityAccessCtrl.AtManager = abilityAccessCtrl.createAtManager();
      const result = await atManager.requestPermissionsFromUser(ctx, ['ohos.permission.MICROPHONE']);
      if (this.isDisappeared) {
        return;
      }
      this.latestEngineJson = native.snapshotJson();
      const latest: EngineSnapshot | undefined = this.parseEngine();
      const stillValid: boolean = latest !== undefined &&
        this.appInForeground &&
        this.micGate.canCommitPermissionResult(
          token,
          this.link.state === 'connected',
          latest.session === 'streaming',
          latest.micRequested === true,
          latest.micSessionGen || 0,
          latest.micRequestGen || 0
        );
      if (!stillValid) {
        // Request became stale (host Stop, disconnect, background, or newer
        // generation arrived while the permission dialog was open).
        if (latest?.micRequested !== true && !this.vibeMicStandbyActive && !this.vibeMicStandbyStartInFlight) {
          if (latest?.micActive === true) {
            try {
              native.stopMicCapture();
            } catch (_err) {
              // Guard older native binary.
            }
          }
          this.micActive = false;
          this.micMuted = false;
        } else {
          this.micActive = latest?.micActive === true;
          this.micMuted = latest?.micMuted === true;
        }
        return;
      }
      const granted: boolean = result.authResults !== undefined && result.authResults.length > 0 && result.authResults[0] === 0;
      if (granted) {
        const started: boolean = native.startMicCapture(
          token.sessionGen,
          token.requestGen,
          this.micAecEnabled
        );
        if (started) {
          this.micBuiltInFallbackAttempted = false;
          this.micZeroRmsConsecutivePolls = 0;
          void this.ensureBuiltInMicIfUsbHubSilent(false);
          this.latestEngineJson = native.snapshotJson();
          const afterStart: EngineSnapshot | undefined = this.parseEngine();
          this.micActive = true;
          this.micMuted = afterStart?.micMuted === true;
          if (!this.micMuted && this.audioDownlinkActive && (!this.micEchoHintShownThisSession || !this.micAecEnabled)) {
            this.micEchoHintShownThisSession = true;
            this.showToast(
              this.micAecEnabled
                ? '同时开启电脑音频与平板麦克风，建议佩戴耳机以防回声'
                : '已关闭麦克风降噪，同时开启电脑音频与平板麦克风建议佩戴耳机以防回声',
              3000
            );
          }
        } else {
          this.latestEngineJson = native.snapshotJson();
          const afterFail: EngineSnapshot | undefined = this.parseEngine();
          const stillCurrent: boolean = afterFail !== undefined &&
            afterFail.session === 'streaming' &&
            afterFail.micRequested === true &&
            (afterFail.micSessionGen || 0) === token.sessionGen &&
            (afterFail.micRequestGen || 0) === token.requestGen;
          // Rust `dm_ohos_rt_start_mic_capture` already reports generation-scoped
          // failure when the backend genuinely failed (and stays silent when the
          // request was invalidated by Stop or a newer Start). Avoid duplicate reporting.
          if (stillCurrent) {
            this.showToast('启动平板麦克风失败，请重试');
          }
          this.micActive = false;
          this.micMuted = false;
        }
      } else {
        const reported: boolean =
          native.reportMicPermissionDenied(token.sessionGen, token.requestGen);
        this.micActive = false;
        this.micMuted = false;
        if (reported) {
          this.showToast('未授予麦克风权限，已关闭平板麦克风');
        }
      }
    } catch (_err) {
      this.latestEngineJson = native.snapshotJson();
      const latest: EngineSnapshot | undefined = this.parseEngine();
      if (latest !== undefined && this.micGate.canCommitPermissionResult(
        token,
        this.link.state === 'connected',
        latest.session === 'streaming',
        latest.micRequested === true,
        latest.micSessionGen || 0,
        latest.micRequestGen || 0
      )) {
        native.reportMicPermissionDenied(token.sessionGen, token.requestGen);
      }
      this.micActive = false;
      this.micMuted = false;
    }
  }

  private handleRequestVibeMicStandby(enabled: boolean): void {
    this.vibeMicStandbyRequested = enabled;
    if (!enabled) {
      this.vibeMicStandbyToken += 1;
      this.vibeMicStandbyActive = false;
      this.vibeMicStandbyFailed = false;
      this.vibeMicStandbyPausedForBackground = false;
      this.vibeMicStandbyStartedAtMs = 0;
      try {
        native.setMicLocalMuted(true);
        native.stopMicCapture();
        native.requestMicHotStandby(false);
      } catch (_err) {
        // Older native binary guard.
      }
      this.micActive = false;
      this.micMuted = false;
      this.micHostAck = false;
      this.micDriverUnavailable = false;
      return;
    }
    if (this.link.state !== 'connected' || !this.appInForeground || this.micDriverUnavailable) {
      return;
    }
    this.vibeMicStandbyFailed = false;
    this.latestEngineJson = native.snapshotJson();
    const parsed: EngineSnapshot | undefined = this.parseEngine();
    if (parsed === undefined || parsed.session !== 'streaming' || parsed.micDriverUnavailable === true) {
      return;
    }
    void this.startVibeMicStandbyPermissionAndCapture();
  }

  private async startVibeMicStandbyPermissionAndCapture(): Promise<void> {
    if (this.isDisappeared || this.vibeMicStandbyStartInFlight || this.vibeMicStandbyActive) {
      return;
    }
    this.vibeMicStandbyToken += 1;
    const standbyToken: number = this.vibeMicStandbyToken;
    this.vibeMicStandbyStartInFlight = true;
    try {
      const ctx: common.UIAbilityContext | undefined = this.resolveAbilityContext();
      if (ctx === undefined) {
        if (standbyToken === this.vibeMicStandbyToken) {
          this.vibeMicStandbyFailed = true;
          this.showToast('手机麦克风启动失败，已切换为仅发听写热键');
        }
        return;
      }
      const atManager: abilityAccessCtrl.AtManager = abilityAccessCtrl.createAtManager();
      const result = await atManager.requestPermissionsFromUser(ctx, ['ohos.permission.MICROPHONE']);
      if (this.isDisappeared || standbyToken !== this.vibeMicStandbyToken) {
        return;
      }
      this.latestEngineJson = native.snapshotJson();
      const latest: EngineSnapshot | undefined = this.parseEngine();
      if (latest === undefined) {
        return;
      }
      const eligible: boolean =
        this.vibeMicStandbyRequested &&
        this.appInForeground &&
        this.link.state === 'connected' &&
        this.page === 'keyboard' &&
        this.keyboardLayoutMode === 'vibe' &&
        parseVibeCodingConfigJson(this.vibeConfigJson).phoneMicEnabled &&
        latest.session === 'streaming' &&
        latest.micDriverUnavailable !== true;
      if (!eligible) {
        return;
      }
      const granted: boolean =
        result.authResults !== undefined &&
        result.authResults.length > 0 &&
        result.authResults[0] === 0;
      if (!granted) {
        this.vibeMicStandbyFailed = true;
        try {
          native.requestMicHotStandby(false);
        } catch (_err) {
          // Older native binary guard.
        }
        this.micActive = false;
        this.micMuted = false;
        this.micHostAck = false;
        this.showToast('未授予麦克风权限，已切换为仅发听写热键');
        return;
      }
      // Stop any conflicting host-initiated capture before entering muted Vibe hot standby.
      if (latest.micRequested === true || latest.micActive === true) {
        this.micGate.onHostStop();
        try {
          native.stopMicCapture();
        } catch (_err) {
          // Older native binary guard.
        }
      }
      const standbyOk: boolean = native.requestMicHotStandby(true);
      if (!standbyOk) {
        this.vibeMicStandbyFailed = true;
        this.showToast('手机麦克风启动失败，已切换为仅发听写热键');
        return;
      }
      const started: boolean = native.startMicCapture(0, 0, this.micAecEnabled);
      if (!started) {
        this.vibeMicStandbyFailed = true;
        try {
          native.requestMicHotStandby(false);
        } catch (_err) {
          // Older native binary guard.
        }
        this.micActive = false;
        this.micMuted = false;
        this.micHostAck = false;
        this.showToast('手机麦克风启动失败，已切换为仅发听写热键');
        return;
      }
      try {
        native.setMicLocalMuted(true);
      } catch (_err) {
        // Defense in depth; startMicCapture already starts muted in standby.
      }
      this.vibeMicStandbyPausedForBackground = false;
      this.vibeMicStandbyActive = true;
      this.vibeMicStandbyStartedAtMs = Date.now();
      this.micBuiltInFallbackAttempted = false;
      this.micZeroRmsConsecutivePolls = 0;
      void this.ensureBuiltInMicIfUsbHubSilent(false);
      this.latestEngineJson = native.snapshotJson();
      const afterStart: EngineSnapshot | undefined = this.parseEngine();
      this.micActive = afterStart?.micActive === true;
      this.micMuted = afterStart?.micMuted !== false;
      this.micHostAck = afterStart?.micHostAck === true;
    } catch (_err) {
      if (standbyToken === this.vibeMicStandbyToken) {
        this.vibeMicStandbyFailed = true;
        try {
          native.requestMicHotStandby(false);
        } catch (_innerErr) {
          // Older native binary guard.
        }
        this.micActive = false;
        this.micMuted = false;
        this.micHostAck = false;
      }
    } finally {
      this.vibeMicStandbyStartInFlight = false;
    }
  }

  private async ensureBuiltInMicIfUsbHubSilent(forceSwitch: boolean): Promise<void> {
    if (this.isDisappeared) {
      return;
    }
    try {
      const audioMgr: audio.AudioManager = audio.getAudioManager();
      let devices: audio.AudioDeviceDescriptors = [];
      try {
        devices = audioMgr.getRoutingManager().getAvailableDevices(audio.DeviceUsage.MEDIA_INPUT_DEVICES);
      } catch (_err) {
        try {
          devices = audioMgr.getSessionManager().getAvailableDevices(audio.DeviceUsage.MEDIA_INPUT_DEVICES);
        } catch (_innerErr) {
          return;
        }
      }
      let builtinMic: audio.AudioDeviceDescriptor | undefined = undefined;
      let hasExternalInput: boolean = false;
      let hasUnknownUsbHubMic: boolean = false;
      for (let i: number = 0; i < devices.length; i++) {
        const dev: audio.AudioDeviceDescriptor = devices[i];
        const dt: number = dev.deviceType as number;
        if (dev.deviceType === audio.DeviceType.MIC) {
          builtinMic = dev;
        } else {
          hasExternalInput = true;
          // USB-C hubs/docks (e.g. Hagibis-2 Usb_arm_mic) often register as
          // deviceType 1001 / INVALID with an empty 3.5mm jack that outputs pure digital zeros.
          if (dt >= 1000 || dev.deviceType === audio.DeviceType.INVALID) {
            hasUnknownUsbHubMic = true;
          }
        }
      }
      if (builtinMic === undefined || (!hasUnknownUsbHubMic && !(forceSwitch && hasExternalInput))) {
        return;
      }
      let enhancedSelected: boolean = false;
      try {
        const enhanceMgr: audio.AudioDeviceEnhanceManager = audioMgr.getDeviceEnhanceManager();
        if (enhanceMgr.isEnhancedRoutingSupported()) {
          await enhanceMgr.selectInputDevice(builtinMic);
          enhancedSelected = true;
          hilog.info(
            EXTERNAL_INPUT_LOG_DOMAIN,
            MIC_ROUTE_LOG_TAG,
            'selected built-in MIC via DeviceEnhanceManager (force=%{public}d, unknownHub=%{public}d, devices=%{public}d)',
            forceSwitch ? 1 : 0, hasUnknownUsbHubMic ? 1 : 0, devices.length
          );
        }
      } catch (enhanceErr) {
        hilog.warn(
          EXTERNAL_INPUT_LOG_DOMAIN,
          MIC_ROUTE_LOG_TAG,
          'DeviceEnhanceManager.selectInputDevice failed: %{public}s',
          String(enhanceErr)
        );
      }
      try {
        await audioMgr.getSessionManager().selectMediaInputDevice(builtinMic);
        hilog.info(
          EXTERNAL_INPUT_LOG_DOMAIN,
          MIC_ROUTE_LOG_TAG,
          'selected built-in MIC via AudioSessionManager (enhanced=%{public}d)',
          enhancedSelected ? 1 : 0
        );
      } catch (sessionErr) {
        hilog.warn(
          EXTERNAL_INPUT_LOG_DOMAIN,
          MIC_ROUTE_LOG_TAG,
          'AudioSessionManager.selectMediaInputDevice failed: %{public}s',
          String(sessionErr)
        );
      }
      // AudioSessionManager.selectMediaInputDevice only applies to SOURCE_TYPE_MIC
      // (not SOURCE_TYPE_VOICE_COMMUNICATION). If DeviceEnhanceManager was not
      // supported and unmuted capture is still pure digital zero under AEC, switch
      // this session's capturer to SOURCE_TYPE_MIC so built-in MIC routing takes effect.
      if (!enhancedSelected && forceSwitch && this.micAecEnabled) {
        try {
          native.setMicAecEnabled(false);
          hilog.info(
            EXTERNAL_INPUT_LOG_DOMAIN,
            MIC_ROUTE_LOG_TAG,
            'switched capturer to SOURCE_TYPE_MIC for built-in MIC fallback'
          );
        } catch (_aecErr) {
          // Guard older native binary.
        }
      }
    } catch (_outerErr) {
      // Ignore audio routing errors on unsupported OS builds.
    }
  }

  private toggleLocalMicMute(): void {
    if (!this.micActive) {
      return;
    }
    const nextMuted: boolean = !this.micMuted;
    native.setMicLocalMuted(nextMuted);
    this.micMuted = nextMuted;
    this.showClipboardToast(nextMuted ? '平板麦克风已静音' : '平板麦克风已恢复收音');
  }

  private showClipboardToast(message: string): void {
    if (this.isDisappeared) {
      return;
    }
    if (this.page === 'display') {
      this.showDisplayGestureToast(message, 1500);
      return;
    }
    this.showToast(message, 1500);
  }

  private async handleRemoteClipboardText(text: string): Promise<void> {
    if (this.isDisappeared || !this.clipboardSyncReceive || this.link.state !== 'connected') {
      return;
    }
    if (text.length === 0) {
      return;
    }
    const utf8Bytes: Uint8Array = encodeUtf8Bytes(text);
    if (utf8Bytes.length === 0 || utf8Bytes.length > CLIPBOARD_MAX_UTF8_BYTES) {
      return;
    }
    if (this.clipboardEchoGuard.shouldSuppressRemoteReceive(utf8Bytes, Date.now())) {
      return;
    }
    this.clipboardEchoGuard.recordRemoteReceived(utf8Bytes, Date.now());
    try {
      const data: pasteboard.PasteData =
        pasteboard.createData(pasteboard.MIMETYPE_TEXT_PLAIN, text);
      await pasteboard.getSystemPasteboard().setData(data);
      this.showClipboardToast('已同步电脑剪贴板');
    } catch (_error) {
      // Ignore transient pasteboard write failures when backgrounded.
    }
  }

  private async handlePasteButtonSend(
    result: PasteButtonOnClickResult,
    collapseHud: boolean = false
  ): Promise<void> {
    if (result !== PasteButtonOnClickResult.SUCCESS) {
      this.showClipboardToast('剪贴板临时授权未通过，请重试');
      return;
    }
    if (this.link.state !== 'connected' || this.isDisconnected() || !this.hostSupportsClipboardSync) {
      if (collapseHud) {
        this.controlsExpanded = false;
      }
      this.showClipboardToast('当前电脑端暂不支持剪贴板同步');
      return;
    }
    try {
      const pasteData: pasteboard.PasteData = await pasteboard.getSystemPasteboard().getData();
      if (collapseHud) {
        this.controlsExpanded = false;
      }
      const primaryText: string = pasteData.getPrimaryText() ?? '';
      if (primaryText.length === 0) {
        this.showClipboardToast('剪贴板暂无纯文本');
        return;
      }
      const utf8Bytes: Uint8Array = encodeUtf8Bytes(primaryText);
      if (utf8Bytes.length === 0) {
        this.showClipboardToast('剪贴板暂无纯文本');
        return;
      }
      if (utf8Bytes.length > CLIPBOARD_MAX_UTF8_BYTES) {
        this.showClipboardToast('剪贴板文本超过 64 KB，已跳过同步');
        return;
      }
      if (this.clipboardEchoGuard.shouldSuppressLocalSend(utf8Bytes, Date.now())) {
        this.showClipboardToast('已是最新同步内容');
        return;
      }
      const status: number = native.sendClipboardText(primaryText);
      if (status === CLIPBOARD_SEND_QUEUED) {
        this.clipboardEchoGuard.recordLocalSent(utf8Bytes, Date.now());
        this.showClipboardToast('已发送剪贴板到电脑');
      } else if (status === CLIPBOARD_SEND_TOO_LARGE) {
        this.showClipboardToast('剪贴板文本超过 64 KB，已跳过同步');
      } else if (status === CLIPBOARD_SEND_EMPTY) {
        this.showClipboardToast('剪贴板暂无纯文本');
      } else if (status === CLIPBOARD_SEND_NOT_NEGOTIATED) {
        this.showClipboardToast('当前电脑端暂不支持剪贴板同步');
      } else {
        this.showClipboardToast('发送剪贴板失败');
      }
    } catch (_error) {
      if (collapseHud) {
        this.controlsExpanded = false;
      }
      this.showClipboardToast('读取剪贴板失败');
    }
  }

  private activeHostIdentity(): ResolvedUsbHostIdentity {
    if (this.lanSessionActive) {
      const lanOs = this.handshakeHostOs === 'macos'
        ? 'macos'
        : (this.handshakeHostOs === 'windows' ? 'windows' : 'desktop');
      const lanName: string = this.lanHostName.length > 0
        ? this.lanHostName
        : (this.lanHostIp.length > 0 ? this.lanHostIp : '局域网电脑主机');
      return {
        id: `lan:${this.lanHostIp.length > 0 ? this.lanHostIp : 'host'}`,
        name: lanName,
        os: lanOs
      };
    }
    return resolveUsbHostIdentity(this.link.hostSerial, this.link.hostDescription, this.handshakeHostOs);
  }

  private standbyUsbHostIdentity(): ResolvedUsbHostIdentity {
    return resolveUsbHostIdentity(
      this.usbAccessorySerial,
      this.usbAccessoryDescription,
      'unknown'
    );
  }

  private recordRecentUsbHost(): void {
    if (this.lanSessionActive || this.activeTransport !== 'usb') {
      return;
    }
    const identity: ResolvedUsbHostIdentity = this.activeHostIdentity();
    const sig: string =
      `${identity.id}|${identity.name}|${identity.os}|${this.activeCodec}|${this.activeResolution}|${this.frameReady ? 1 : 0}`;
    if (sig === this.recentHostRecordedSig && this.recentHostRecordedSig.length > 0) {
      return;
    }
    this.recentHostRecordedSig = sig;
    const current: Array<RecentHostRecord> = parseRecentHostsJson(this.recentHostsJson);
    const nextRecord: RecentHostRecord = {
      id: identity.id,
      name: identity.name,
      os: identity.os,
      channel: 'usb',
      lastConnectedAt: Date.now(),
      lastResolution: this.activeResolution,
      lastCodec: this.activeCodec
    };
    this.recentHostsJson = serializeRecentHosts(upsertRecentHost(current, nextRecord, 6));
  }

  private visibleRecentHosts(): Array<HostDeviceItem> {
    const records: Array<RecentHostRecord> = parseRecentHostsJson(this.recentHostsJson);
    const hideActiveHost: boolean =
      this.link.state === 'connected' && !this.isDisconnected();
    const activeIdentity: ResolvedUsbHostIdentity = this.activeHostIdentity();
    const activeStub: RecentHostRecord = {
      id: activeIdentity.id,
      name: activeIdentity.name,
      os: activeIdentity.os,
      channel: 'usb',
      lastConnectedAt: 0,
      lastResolution: '',
      lastCodec: ''
    };
    const nowMs: number = Date.now();
    const out: Array<HostDeviceItem> = [];
    for (let i: number = 0; i < records.length; i++) {
      const record: RecentHostRecord = records[i];
      if (hideActiveHost && isSameRecentHost(record, activeStub)) {
        continue;
      }
      out.push(recentRecordToOfflineItem(record, nowMs));
    }
    return out;
  }

  private lanHostCacheKey(host: DiscoveredLanHost): string {
    return host.fingerprint.length > 0 ? host.fingerprint : `${host.ip}:${host.tcpPort}`;
  }

  private evictStaleLanHostIp(targetIp: string): void {
    const trimmedIp: string = targetIp.trim();
    if (trimmedIp.length === 0) {
      return;
    }
    const keysToDelete: Array<string> = [];
    this.lanHostCache.forEach((entry: LanHostCacheEntry, key: string) => {
      if (entry.host.ip === trimmedIp) {
        keysToDelete.push(key);
      }
    });
    if (keysToDelete.length === 0) {
      return;
    }
    for (let i: number = 0; i < keysToDelete.length; i++) {
      this.lanHostCache.delete(keysToDelete[i]);
    }
    const remaining: Array<DiscoveredLanHost> = [];
    this.lanHostCache.forEach((entry: LanHostCacheEntry) => {
      remaining.push(entry.host);
    });
    this.sortDiscoveredLanHosts(remaining);
    this.lanDiscoveredHosts = remaining;
  }

  private sortDiscoveredLanHosts(list: Array<DiscoveredLanHost>): void {
    list.sort((a: DiscoveredLanHost, b: DiscoveredLanHost): number => {
      const aUsb: number = a.isUsbIp === true ? 1 : 0;
      const bUsb: number = b.isUsbIp === true ? 1 : 0;
      if (aUsb !== bUsb) {
        return bUsb - aUsb;
      }
      if (a.hostName !== b.hostName) {
        return a.hostName < b.hostName ? -1 : 1;
      }
      return a.ip < b.ip ? -1 : (a.ip > b.ip ? 1 : 0);
    });
  }

  private refreshLanHosts(): void {
    if (this.lanScanning) {
      return;
    }
    this.lanScanning = true;
    const ctx: common.UIAbilityContext | undefined = this.resolveAbilityContext();
    this.lanTrustedHosts = this.lanManager.getTrustedHosts(ctx);
    this.lanManager.discoverHostsAsync(ctx, 800).then((found: Array<DiscoveredLanHost>) => {
      if (this.isDisappeared) {
        return;
      }
      const freshTrusted: Array<TrustedLanHost> = this.lanManager.getTrustedHosts(ctx);
      const trustedFps: Set<string> = new Set<string>();
      for (let i: number = 0; i < freshTrusted.length; i++) {
        trustedFps.add(freshTrusted[i].fingerprint);
      }
      const now: number = Date.now();
      const seenKeys: Set<string> = new Set<string>();
      for (let i: number = 0; i < found.length; i++) {
        const incoming: DiscoveredLanHost = found[i];
        const key: string = this.lanHostCacheKey(incoming);
        seenKeys.add(key);
        const existing: LanHostCacheEntry | undefined = this.lanHostCache.get(key);
        if (existing !== undefined && existing.host.isUsbIp === true && incoming.isUsbIp !== true) {
          if (existing.missedPolls + 1 < 2 && (now - existing.seenAtMs) <= 12000) {
            existing.missedPolls += 1;
            continue;
          }
        }
        this.lanHostCache.set(key, {
          host: incoming,
          missedPolls: 0,
          seenAtMs: now
        });
      }
      const keysToDelete: Array<string> = [];
      this.lanHostCache.forEach((entry: LanHostCacheEntry, key: string) => {
        if (seenKeys.has(key)) {
          return;
        }
        entry.missedPolls += 1;
        if (entry.missedPolls >= 2 || (now - entry.seenAtMs) > 12000) {
          keysToDelete.push(key);
        }
      });
      for (let i: number = 0; i < keysToDelete.length; i++) {
        this.lanHostCache.delete(keysToDelete[i]);
      }
      const merged: Array<DiscoveredLanHost> = [];
      this.lanHostCache.forEach((entry: LanHostCacheEntry) => {
        const isTrusted: boolean =
          entry.host.fingerprint.length > 0 && trustedFps.has(entry.host.fingerprint);
        if (entry.host.trusted !== isTrusted) {
          entry.host = {
            ip: entry.host.ip,
            tcpPort: entry.host.tcpPort,
            hostName: entry.host.hostName,
            osTag: entry.host.osTag,
            fingerprint: entry.host.fingerprint,
            lastSeenMs: entry.host.lastSeenMs,
            trusted: isTrusted,
            isUsbIp: entry.host.isUsbIp
          };
        }
        merged.push(entry.host);
      });
      this.sortDiscoveredLanHosts(merged);
      this.lanDiscoveredHosts = merged;
      this.lanTrustedHosts = freshTrusted;
      this.lanScanning = false;
    }).catch(() => {
      if (!this.isDisappeared) {
        this.lanScanning = false;
      }
    });
  }

  private readLanStartErrorMessage(targetIp: string): string {
    try {
      const parsed: EngineSnapshot = JSON.parse(native.snapshotJson()) as EngineSnapshot;
      if (parsed.lanError !== undefined && parsed.lanError.length > 0) {
        const normErr: NormalizedLanError = normalizeLanErrorCode(parsed.lanError, parsed.error);
        return lanErrorDisplayMessage(normErr.code, normErr.detail, targetIp);
      }
      if (parsed.error !== undefined && parsed.error.length > 0) {
        return parsed.error;
      }
    } catch (_err) {
      // Ignore snapshot parse error.
    }
    return '';
  }

  private handleConnectLanHost(
    ip: string,
    port: number,
    pin: string,
    expectedFingerprint: string = ''
  ): boolean {
    const trimmedIp: string = ip.trim();
    if (trimmedIp.length === 0) {
      this.lanStatusNotice = '请输入电脑的局域网私网 IP 地址';
      return false;
    }
    const fpTrimmed: string = expectedFingerprint.trim();
    if (this.pendingTaskIntent !== null) {
      const sameLanTarget: boolean =
        this.pendingTaskTransport === 'lan' &&
        ((fpTrimmed.length > 0 && this.pendingTaskTargetFingerprint.length > 0 &&
          fpTrimmed === this.pendingTaskTargetFingerprint) ||
         (this.pendingTaskTargetIp.length > 0 && trimmedIp === this.pendingTaskTargetIp));
      if (!sameLanTarget) {
        this.clearPendingTaskIntent();
        this.clearPendingMirrorAutoEnter();
      }
    }
    const matchedDiscovered: DiscoveredLanHost | undefined = this.lanDiscoveredHosts.find(
      (host: DiscoveredLanHost) =>
        (fpTrimmed.length > 0 && host.fingerprint === fpTrimmed) ||
        host.ip === trimmedIp
    );
    const targetIsUsbIp: boolean = matchedDiscovered !== undefined && matchedDiscovered.isUsbIp === true;
    // Explicit user action: always honor user intent to connect via LAN.
    const allowPreemptUsb: boolean = true;
    if (!this.lanSessionActive) {
      this.accessoryLink.setAutoStartSuspended(true);
      if (this.accessoryLink.hasOpenHandle() || this.link.state === 'connected' ||
          this.link.state === 'authorizing' || this.usbAccessoryAttached) {
        this.accessoryLink.disconnectSession();
      }
    }
    const ctx: common.UIAbilityContext | undefined = this.resolveAbilityContext();
    this.lanStatusNotice = '';
    this.lastLanErrorCode = '';
    const ok: boolean = this.lanManager.startLan(ctx, {
      hostIp: trimmedIp,
      tcpPort: port > 0 ? port : 19820,
      pin: pin.trim(),
      expectedFingerprint: fpTrimmed,
      clientName: this.localDeviceLabel(),
      fecMode: this.lanFecMode,
      preferUdpVideo: true,
      allowPreemptUsb: allowPreemptUsb,
      autoReconnect: this.autoReconnectEnabled
    });
    if (!ok) {
      this.lanUserInitiated = false;
      this.syncAccessoryPreemptionPolicy();
      const realError: string = this.readLanStartErrorMessage(trimmedIp);
      this.lanStatusNotice = realError.length > 0
        ? realError
        : '局域网连接启动失败，请检查地址与配对码';
      this.showToast(this.lanStatusNotice);
      return false;
    }
    const matchedTrusted: TrustedLanHost | undefined = fpTrimmed.length > 0
      ? this.lanTrustedHosts.find((host: TrustedLanHost) => host.fingerprint === fpTrimmed)
      : undefined;
    this.lanHostName = matchedDiscovered !== undefined && matchedDiscovered.hostName.length > 0
      ? matchedDiscovered.hostName
      : (matchedTrusted !== undefined && matchedTrusted.name.length > 0 ? matchedTrusted.name : trimmedIp);
    this.lanSessionActive = true;
    this.lanIsUsbIp = targetIsUsbIp;
    this.lanUserInitiated = true;
    this.bgKeepAliveSuppressedByCancel = false;
    this.lanHostIp = trimmedIp;
    this.lanHostPort = port > 0 ? port : 19820;
    this.lanFingerprint = fpTrimmed;
    this.lastSyncedLanTrustFp = '';
    this.lastWorkModeRejectionCount = 0;
    this.lanRecoverySinceMs = 0;
    this.displayLanRecovering = false;
    this.resetDisplayAutoReconnectBudget();
    this.displayRecoveryWatchdog.reset(Date.now());
    this.activeTransport = 'lan_connecting';
    this.frameReady = false;
    this.fps = 0;
    this.linkRttMs = -1;
    this.lanRttMs = -1;
    this.link = { state: 'connected', message: 'lan_connected', accessoryFd: -1 };
    this.syncAccessoryPreemptionPolicy();
    native.setAudioPlaybackEnabled(this.audioPlaybackEnabled);
    native.setMicAecEnabled(this.micAecEnabled);
    this.syncAutoReconnectToNative();
    this.latestEngineJson = native.snapshotJson();
    this.engine = this.latestEngineJson;
    this.showToast(`正在局域网连接 ${trimmedIp}…`);
    return true;
  }

  private async handleScanLanQr(): Promise<void> {
    const ctx: common.UIAbilityContext | undefined = this.resolveAbilityContext();
    const scanRes = await this.lanManager.scanPairingQrCode(ctx);
    if (this.isDisappeared || scanRes.cancelled) {
      return;
    }
    if (scanRes.error.length > 0 || scanRes.uri.length === 0) {
      this.lanStatusNotice = scanRes.error.length > 0 ? scanRes.error : '二维码扫描失败';
      this.showToast(this.lanStatusNotice);
      return;
    }
    const parsedUri = this.lanManager.parsePairingUri(scanRes.uri);
    const scannedIpEarly: string = parsedUri.valid && parsedUri.hostIp !== undefined ? parsedUri.hostIp : '';
    const scannedFpEarly: string = parsedUri.valid && parsedUri.fingerprint !== undefined ? parsedUri.fingerprint : '';
    const matchedEarly: DiscoveredLanHost | undefined = this.lanDiscoveredHosts.find(
      (host: DiscoveredLanHost) =>
        (scannedFpEarly.length > 0 && host.fingerprint === scannedFpEarly) ||
        (scannedIpEarly.length > 0 && host.ip === scannedIpEarly)
    );
    const scannedIsUsbIp: boolean = matchedEarly !== undefined && matchedEarly.isUsbIp === true;
    // Explicit user action: always honor user intent to connect via scanned QR.
    const allowPreemptUsbScan: boolean = true;
    if (!this.lanSessionActive) {
      this.accessoryLink.setAutoStartSuspended(true);
      if (this.accessoryLink.hasOpenHandle() || this.link.state === 'connected' ||
          this.link.state === 'authorizing' || this.usbAccessoryAttached) {
        this.accessoryLink.disconnectSession();
      }
    }
    this.lanStatusNotice = '';
    this.lastLanErrorCode = '';
    this.clearPendingTaskIntent();
    this.clearPendingMirrorAutoEnter();
    const ok: boolean = this.lanManager.startLan(ctx, {
      qrUri: scanRes.uri,
      clientName: this.localDeviceLabel(),
      fecMode: this.lanFecMode,
      preferUdpVideo: true,
      allowPreemptUsb: allowPreemptUsbScan,
      autoReconnect: this.autoReconnectEnabled
    });
    if (!ok) {
      this.lanUserInitiated = false;
      this.syncAccessoryPreemptionPolicy();
      const realError: string = this.readLanStartErrorMessage(scannedIpEarly);
      this.lanStatusNotice = realError.length > 0
        ? realError
        : '扫码配对启动失败';
      this.showToast(this.lanStatusNotice);
      return;
    }
    if (parsedUri.valid) {
      const scannedIp: string = scannedIpEarly;
      const scannedFp: string = scannedFpEarly;
      if (scannedIp.length > 0) {
        this.lanHostIp = scannedIp;
      }
      if (parsedUri.tcpPort !== undefined && parsedUri.tcpPort > 0) {
        this.lanHostPort = parsedUri.tcpPort;
      }
      this.lanFingerprint = scannedFp;
      this.lastSyncedLanTrustFp = '';
      if (matchedEarly !== undefined && matchedEarly.hostName.length > 0) {
        this.lanHostName = matchedEarly.hostName;
      } else if (scannedIp.length > 0) {
        this.lanHostName = scannedIp;
      }
    }
    this.lanSessionActive = true;
    this.lanIsUsbIp = scannedIsUsbIp;
    this.lanUserInitiated = true;
    this.bgKeepAliveSuppressedByCancel = false;
    this.lastWorkModeRejectionCount = 0;
    this.lanRecoverySinceMs = 0;
    this.displayLanRecovering = false;
    this.resetDisplayAutoReconnectBudget();
    this.displayRecoveryWatchdog.reset(Date.now());
    this.activeTransport = 'lan_connecting';
    this.frameReady = false;
    this.fps = 0;
    this.linkRttMs = -1;
    this.lanRttMs = -1;
    this.link = { state: 'connected', message: 'lan_connected', accessoryFd: -1 };
    this.syncAccessoryPreemptionPolicy();
    native.setAudioPlaybackEnabled(this.audioPlaybackEnabled);
    native.setMicAecEnabled(this.micAecEnabled);
    this.syncAutoReconnectToNative();
    this.latestEngineJson = native.snapshotJson();
    this.engine = this.latestEngineJson;
    this.showToast('扫码成功，正在建立加密局域网连接…');
  }

  private async handleProbeLanHost(ip: string): Promise<Array<DiscoveredLanHost>> {
    if (this.isDisappeared) {
      return [];
    }
    const ctx: common.UIAbilityContext | undefined = this.resolveAbilityContext();
    const probed: Array<DiscoveredLanHost> = await this.lanManager.probeHostAsync(ctx, ip, 1500);
    if (this.isDisappeared) {
      return [];
    }
    if (probed.length > 0) {
      const now: number = Date.now();
      for (let i: number = 0; i < probed.length; i++) {
        const hit: DiscoveredLanHost = probed[i];
        const hitKey: string = this.lanHostCacheKey(hit);
        const existing: LanHostCacheEntry | undefined = this.lanHostCache.get(hitKey);
        if (existing !== undefined && existing.host.isUsbIp === true && hit.isUsbIp !== true) {
          continue;
        }
        this.lanHostCache.set(hitKey, {
          host: hit,
          missedPolls: 0,
          seenAtMs: now
        });
      }
      const merged: Array<DiscoveredLanHost> = [];
      this.lanHostCache.forEach((entry: LanHostCacheEntry) => {
        merged.push(entry.host);
      });
      this.sortDiscoveredLanHosts(merged);
      this.lanDiscoveredHosts = merged;
    }
    return probed;
  }

  private handleForgetLanHost(fingerprint: string): void {
    const ctx: common.UIAbilityContext | undefined = this.resolveAbilityContext();
    if (this.lanManager.forgetTrustedHost(ctx, fingerprint)) {
      this.lanTrustedHosts = this.lanManager.getTrustedHosts(ctx);
      this.refreshLanHosts();
      this.showToast('已移除该已信任局域网主机');
    }
  }

  private cleanupAndReturnHomeOnDisconnect(): void {
    this.closeDisplayKeyboard(true);
    this.defaultConnectModeController.resetSession();
    this.clearPendingMirrorAutoEnter();
    this.clearPendingTaskIntent();
    this.lastWorkModeRejectionCount = 0;
    this.lanRecoverySinceMs = 0;
    this.displayLanRecovering = false;
    this.displayTransition.clear();
    this.syncDisplayTransitionUi();
    this.micGate.onDisconnect();
    this.micActive = false;
    this.micMuted = false;
    this.audioDownlinkActive = false;
    this.displayReconnectPending = false;
    this.displayReconnectDeadline = 0;
    this.reconnectSawTransition = false;
    this.nonStreamingSince = 0;
    this.stopBackgroundKeepAlive();
    this.syncTouchCapture();
    if (shouldReturnHomeOnDisconnect(this.page, false, true, false, false)) {
      this.releaseExternalInput();
      if (this.page === 'keyboard' || this.page === 'drawing_tablet') {
        this.clearKeyboardReconnectState();
        this.sendReleaseAllAndCancel();
      }
      if (this.page === 'drawing_tablet') {
        this.drawingTabletHideToken += 1;
      }
      this.enteredThisLink = false;
      this.navigate('home');
    }
  }

  private toggleShowFps(enabled: boolean): void {
    this.showFps = enabled;
  }

  private handleDisconnectUsb(): void {
    if (this.lanSessionActive) {
      this.teardownNativeMicForDisconnect();
      this.lanManager.stopLan();
      this.lanSessionActive = false;
      this.lanIsUsbIp = false;
      this.lanUserInitiated = false;
      this.resetDisplayAutoReconnectBudget();
      this.displayRecoveryWatchdog.reset(0);
      this.activeTransport = 'usb';
      this.lanHostIp = '';
      this.lanHostPort = 19820;
      this.lanHostName = '';
      this.lanFingerprint = '';
      this.lastSyncedLanTrustFp = '';
      this.lanRttMs = -1;
      this.lanLossPct = 0;
      this.lanFecRecovered = 0;
      this.frameReady = false;
      this.link = { state: 'searching', message: 'user_disconnected', accessoryFd: -1 };
      this.latestEngineJson = native.snapshotJson();
      this.engine = this.latestEngineJson;
      this.syncAccessoryPreemptionPolicy();
      this.refreshLanHosts();
      this.cleanupAndReturnHomeOnDisconnect();
      this.showToast('已断开局域网会话');
      return;
    }
    this.lanUserInitiated = false;
    this.accessoryLink.disconnectSession();
    this.frameReady = false;
    this.activeTransport = 'usb';
    this.link = { state: 'disconnected', message: 'user_disconnected', accessoryFd: -1 };
    this.latestEngineJson = native.snapshotJson();
    this.engine = this.latestEngineJson;
    this.cleanupAndReturnHomeOnDisconnect();
    this.showToast('已断开 USB 会话，点击重新连接即可恢复');
  }

  private handleRemoveRecentHost(host: HostDeviceItem): void {
    try {
      this.getUIContext().getPromptAction().showDialog({
        title: '移除历史设备',
        message: `确定从最近连接列表中移除「${host.name}」吗？`,
        buttons: [
          { text: '取消', color: $r('app.color.dm_ink_secondary') },
          { text: '删除', color: $r('app.color.dm_danger') }
        ]
      }).then((result) => {
        if (result.index === 1) {
          const current: Array<RecentHostRecord> = parseRecentHostsJson(this.recentHostsJson);
          this.recentHostsJson = serializeRecentHosts(removeRecentHost(current, host.id));
          this.showToast(`已移除「${host.name}」`);
        }
      }).catch(() => {});
    } catch (_error) {
      const current: Array<RecentHostRecord> = parseRecentHostsJson(this.recentHostsJson);
      this.recentHostsJson = serializeRecentHosts(removeRecentHost(current, host.id));
      this.showToast(`已移除「${host.name}」`);
    }
  }

  private closeDisplayKeyboard(releaseKeys: boolean = true): void {
    if (!this.displayKeyboardOpen) {
      return;
    }
    this.displayKeyboardOpen = false;
    this.keyboardReleaseModifiersToken += 1;
    if (releaseKeys) {
      native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);
    }
  }

  private sendReleaseAllAndCancel(): void {
    this.releaseExternalInput();
    native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);
    native.sendInput(TP_KIND_CANCEL, 0, TP_FLAG_SURFACE, 0, 0, 0, 0, 0);
    this.keyboardReleaseModifiersToken += 1;
  }

  private flushExternalInputEvents(events: Array<ExternalWireInputEvent>): void {
    for (let i: number = 0; i < events.length; i++) {
      const ev: ExternalWireInputEvent = events[i];
      try {
        native.sendInput(ev.kind, ev.pointerId, ev.flags, ev.x, ev.y, ev.dx, ev.dy, ev.keycode);
      } catch (_err) {
        // Guard older native binary that may not support MOUSE_KIND yet.
      }
    }
  }

  private releaseExternalInput(): void {
    const events: Array<ExternalWireInputEvent> = this.externalInput.buildReleaseAll();
    if (events.length > 0) {
      this.flushExternalInputEvents(events);
    }
  }

  private externalMouseSpeedGain(): number {
    const ratio: number = normalizeTrackpadSpeed(this.trackpadSpeed) / DEFAULT_TRACKPAD_SPEED;
    if (!Number.isFinite(ratio)) {
      return 1.0;
    }
    if (ratio < 0.25) {
      return 0.25;
    }
    if (ratio > 3.0) {
      return 3.0;
    }
    return ratio;
  }

  private canRouteExternalInputForDisplay(): boolean {
    return this.externalInputEnabled &&
      this.page === 'display' &&
      this.link.state === 'connected' &&
      this.frameReady &&
      !this.controlsExpanded &&
      !this.displayKeyboardOpen &&
      !this.pressureCurveModalOpen;
  }

  private canRouteExternalInputForKeyboard(): boolean {
    return this.externalInputEnabled &&
      this.page === 'keyboard' &&
      this.link.state === 'connected' &&
      !this.keyboardModalOpen;
  }

  private mapArkMouseAction(action: MouseAction): ExternalMouseAction | undefined {
    if (action === MouseAction.Press) {
      return 'press';
    }
    if (action === MouseAction.Release) {
      return 'release';
    }
    if (action === MouseAction.Move) {
      return 'move';
    }
    if (action === MouseAction.Hover) {
      return 'hover';
    }
    if (action === MouseAction.CANCEL) {
      return 'cancel';
    }
    return undefined;
  }

  private mapArkMouseButton(button: MouseButton): number {
    if (button === MouseButton.Left) {
      return 1;
    }
    if (button === MouseButton.Right) {
      return 2;
    }
    if (button === MouseButton.Middle) {
      return 4;
    }
    if (button === MouseButton.Back) {
      return 8;
    }
    if (button === MouseButton.Forward) {
      return 16;
    }
    return 0;
  }

  private clearExternalFocusTimer(): void {
    if (this.externalFocusTimer >= 0) {
      clearTimeout(this.externalFocusTimer);
      this.externalFocusTimer = -1;
    }
  }

  private focusExternalInputHostNow(): void {
    if (this.isDisappeared || (this.page !== 'display' && this.page !== 'keyboard')) {
      return;
    }
    try {
      this.getUIContext().getFocusController().requestFocus(EXTERNAL_INPUT_HOST_ID);
    } catch (_err) {
      // Ignore when UIContext or focus host is not mounted yet.
    }
  }

  private requestExternalInputFocus(): void {
    if (this.isDisappeared) {
      return;
    }
    if (this.page !== 'display' && this.page !== 'keyboard') {
      return;
    }
    this.focusExternalInputHostNow();
    this.clearExternalFocusTimer();
    this.externalFocusTimer = setTimeout(() => {
      this.externalFocusTimer = -1;
      this.focusExternalInputHostNow();
    }, 60);
  }

  private externalScrollSpeedGain(): number {
    const ratio: number = normalizeTrackpadScrollSpeed(this.trackpadScrollSpeed) / DEFAULT_TRACKPAD_SCROLL_SPEED;
    if (!Number.isFinite(ratio)) {
      return 1.0;
    }
    if (ratio < 0.25) {
      return 0.25;
    }
    if (ratio > 3.0) {
      return 3.0;
    }
    return ratio;
  }

  private handleExternalKeyEvent(event: KeyEvent, forDisplay: boolean): boolean {
    const allowed: boolean = forDisplay
      ? this.canRouteExternalInputForDisplay()
      : this.canRouteExternalInputForKeyboard();
    if (!allowed) {
      return false;
    }
    const tickToken: string = `${event.keyCode}:${event.type}`;
    if (this.lastExternalKeyTickToken === tickToken) {
      return true;
    }
    const isDown: boolean = event.type === KeyType.Down;
    const isRepeat: boolean = isDown && this.externalInput.isKeyCodePressed(event.keyCode);
    const wire: ExternalWireInputEvent | undefined = this.externalInput.handleKeyEvent(
      event.keyCode,
      isDown,
      isRepeat,
      this.externalKeyboardSwapCtrlCmd
    );
    if (wire === undefined) {
      return false;
    }
    this.lastExternalKeyTickToken = tickToken;
    Promise.resolve().then(() => {
      if (this.lastExternalKeyTickToken === tickToken) {
        this.lastExternalKeyTickToken = '';
      }
    });
    if (this.externalInputLogBudget > 0) {
      this.externalInputLogBudget -= 1;
      hilog.info(
        EXTERNAL_INPUT_LOG_DOMAIN,
        EXTERNAL_INPUT_LOG_TAG,
        'ext key page=%{public}s keyCode=%{public}d down=%{public}d hid=0x%{public}x flags=0x%{public}x',
        this.page, event.keyCode, isDown ? 1 : 0, wire.keycode, wire.flags
      );
    }
    this.flushExternalInputEvents([wire]);
    return true;
  }

  private handleRootExternalKeyEvent(event: KeyEvent): boolean {
    if (this.page === 'display') {
      return this.handleExternalKeyEvent(event, true);
    }
    if (this.page === 'keyboard') {
      return this.handleExternalKeyEvent(event, false);
    }
    return false;
  }

  private handleExternalMouseEvent(event: MouseEvent, forDisplay: boolean): void {
    if (isStylusSourceTool(event.sourceTool)) {
      return;
    }
    const allowed: boolean = forDisplay
      ? this.canRouteExternalInputForDisplay()
      : this.canRouteExternalInputForKeyboard();
    if (!allowed) {
      return;
    }
    const mappedAction: ExternalMouseAction | undefined = this.mapArkMouseAction(event.action);
    if (mappedAction === undefined) {
      return;
    }
    if (mappedAction === 'press') {
      this.focusExternalInputHostNow();
    }
    if (Number.isFinite(event.x) && Number.isFinite(event.y)) {
      this.lastExternalMouseX = event.x;
      this.lastExternalMouseY = event.y;
      this.hasLastExternalMousePos = true;
    }
    const vp: DisplayViewport = this.currentDisplayViewport();
    const viewW: number = forDisplay ? vp.widthVp : this.windowWidthVp;
    const viewH: number = forDisplay ? vp.heightVp : this.windowHeightVp;
    const relativeMode: boolean = forDisplay ? this.externalMouseRelativeMode : true;
    const events: Array<ExternalWireInputEvent> = this.externalInput.handleMouseEvent(
      mappedAction,
      this.mapArkMouseButton(event.button),
      event.x,
      event.y,
      viewW,
      viewH,
      relativeMode,
      false,
      this.externalMouseSpeedGain()
    );
    if (events.length > 0) {
      this.flushExternalInputEvents(events);
    }
  }

  private handleExternalAxisEvent(
    event: AxisEvent,
    forDisplay: boolean,
    fromRoot: boolean = false
  ): void {
    const allowed: boolean = forDisplay
      ? this.canRouteExternalInputForDisplay()
      : this.canRouteExternalInputForKeyboard();
    if (!allowed) {
      return;
    }
    if (event.action === AxisAction.END || event.action === AxisAction.CANCEL) {
      return;
    }
    const rawDy: number = event.getVerticalAxisValue();
    const rawDx: number = event.getHorizontalAxisValue();
    if (rawDx === 0 && rawDy === 0) {
      return;
    }

    const vp: DisplayViewport = this.currentDisplayViewport();
    const viewW: number = forDisplay ? vp.widthVp : this.windowWidthVp;
    const viewH: number = forDisplay ? vp.heightVp : this.windowHeightVp;
    let localX: number = (forDisplay && fromRoot) ? (event.x - vp.leftVp) : event.x;
    let localY: number = (forDisplay && fromRoot) ? (event.y - vp.topVp) : event.y;
    if (forDisplay && this.hasLastExternalMousePos &&
      (!Number.isFinite(localX) || !Number.isFinite(localY) || (localX <= 0 && localY <= 0))) {
      localX = this.lastExternalMouseX;
      localY = this.lastExternalMouseY;
    }
    const relativeMode: boolean = forDisplay ? this.externalMouseRelativeMode : true;
    const scrollGain: number = this.externalScrollSpeedGain();
    const isDiscreteWheel: boolean = event.sourceTool === SourceTool.MOUSE;
    // OpenHarmony AxisEvent reports positive vertical values when scrolling down
    // (content moving up), whereas DeskMate wire scroll matches macOS/Windows/Android
    // where negative dy scrolls down and positive dy scrolls up.
    const wireDx: number = isDiscreteWheel ? (-rawDx / 5.0) * scrollGain : (-rawDx * scrollGain);
    const wireDy: number = isDiscreteWheel ? (-rawDy / 5.0) * scrollGain : (-rawDy * scrollGain);
    const wire: ExternalWireInputEvent | undefined = this.externalInput.handleScrollEvent(
      wireDx,
      wireDy,
      localX,
      localY,
      viewW,
      viewH,
      relativeMode,
      false,
      false,
      !isDiscreteWheel
    );
    if (wire !== undefined) {
      if (this.externalInputLogBudget > 0) {
        this.externalInputLogBudget -= 1;
        hilog.info(
          EXTERNAL_INPUT_LOG_DOMAIN,
          EXTERNAL_INPUT_LOG_TAG,
          'ext axis page=%{public}s action=%{public}d tool=%{public}d raw=(%{public}.2f,%{public}.2f) wire=(%{public}.2f,%{public}.2f) smooth=%{public}d',
          this.page, event.action, event.sourceTool, rawDx, rawDy, wire.dx, wire.dy, isDiscreteWheel ? 0 : 1
        );
      }
      this.flushExternalInputEvents([wire]);
    }
  }

  private handleRootExternalAxisEvent(event: AxisEvent): void {
    if (this.page === 'display') {
      this.handleExternalAxisEvent(event, true, true);
    } else if (this.page === 'keyboard') {
      this.handleExternalAxisEvent(event, false, true);
    }
  }

  private clearKeyboardReconnectState(): void {
    if (this.keyboardReconnectTimer >= 0) {
      clearTimeout(this.keyboardReconnectTimer);
      this.keyboardReconnectTimer = -1;
    }
    this.keyboardReconnectState = 'connected';
    this.keyboardReconnectAttempt = 0;
    this.keyboardReconnectManual = false;
    this.keyboardLastLanAttemptAtMs = 0;
  }

  private beginKeyboardAutoReconnect(immediate: boolean = false): void {
    if (this.isDisappeared || this.page !== 'keyboard') {
      return;
    }
    this.sendReleaseAllAndCancel();
    if (!immediate && !this.autoReconnectEnabled) {
      this.keyboardReconnectState = 'failed';
      return;
    }
    if (!immediate && this.keyboardReconnectState === 'reconnecting') {
      return;
    }
    if (this.keyboardReconnectTimer >= 0) {
      clearTimeout(this.keyboardReconnectTimer);
      this.keyboardReconnectTimer = -1;
    }
    this.keyboardReconnectState = 'reconnecting';
    this.keyboardReconnectAttempt = 0;
    this.keyboardReconnectManual = immediate;
    this.teardownNativeMicForReconnect();
    if (immediate) {
      this.bgKeepAliveSuppressedByCancel = false;
      this.runKeyboardReconnectStep();
    } else {
      this.keyboardReconnectTimer = setTimeout(() => {
        this.keyboardReconnectTimer = -1;
        this.runKeyboardReconnectStep();
      }, this.keyboardReconnectDelaysMs[0]);
    }
  }

  private runKeyboardReconnectStep(): void {
    if (this.isDisappeared || this.page !== 'keyboard') {
      this.clearKeyboardReconnectState();
      return;
    }
    if (this.keyboardReconnectState !== 'reconnecting') {
      return;
    }
    if (!this.autoReconnectEnabled && !this.keyboardReconnectManual) {
      this.clearKeyboardReconnectState();
      this.keyboardReconnectState = 'failed';
      return;
    }
    const maxAttempts: number = this.keyboardReconnectDelaysMs.length;
    if (this.keyboardReconnectAttempt >= maxAttempts) {
      this.keyboardReconnectState = 'failed';
      return;
    }
    const isLanTarget: boolean =
      this.lanSessionActive || this.activeTransport.startsWith('lan') || this.activeTransport.startsWith('usb_ip');
    if (isLanTarget) {
      const snap: EngineSnapshot | undefined = this.parseEngine();
      const sessionState: string = snap !== undefined ? (snap.session || '').trim().toLowerCase() : '';
      const inFlightHandshake: boolean =
        sessionState === 'streaming' ||
        sessionState === 'paused' ||
        sessionState === 'connecting' ||
        sessionState === 'reconnecting' ||
        sessionState === 'handshaking' ||
        sessionState === 'reconfiguring' ||
        sessionState === 'awaiting_first_idr' ||
        (this.lanSessionActive &&
          sessionState === 'idle' &&
          this.keyboardLastLanAttemptAtMs > 0 &&
          (Date.now() - this.keyboardLastLanAttemptAtMs) < 3000);
      if (inFlightHandshake) {
        if (sessionState === 'streaming') {
          this.completeKeyboardReconnectRecovery();
          return;
        }
        if (this.keyboardReconnectTimer >= 0) {
          clearTimeout(this.keyboardReconnectTimer);
        }
        this.keyboardReconnectTimer = setTimeout(() => {
          this.keyboardReconnectTimer = -1;
          this.runKeyboardReconnectStep();
        }, 1000);
        return;
      }
    }
    const wasManualFirstTry: boolean = this.keyboardReconnectManual;
    this.keyboardReconnectManual = false;
    this.keyboardReconnectAttempt += 1;
    if (this.lanSessionActive || this.activeTransport.startsWith('lan')) {
      if (this.lanHostIp.length > 0) {
        this.keyboardLastLanAttemptAtMs = Date.now();
        this.handleConnectLanHost(
          this.lanHostIp,
          this.lanHostPort > 0 ? this.lanHostPort : 19820,
          '',
          this.lanFingerprint
        );
      } else {
        this.keyboardReconnectState = 'failed';
        return;
      }
    } else if (this.link.state === 'connected' && native.isRunning()) {
      this.triggerReconnect(false);
    } else {
      this.accessoryLink.retry();
    }
    if (wasManualFirstTry && !this.autoReconnectEnabled) {
      return;
    }
    const nextDelayMs: number = this.keyboardReconnectAttempt < maxAttempts
      ? this.keyboardReconnectDelaysMs[this.keyboardReconnectAttempt]
      : 4000;
    if (this.keyboardReconnectTimer >= 0) {
      clearTimeout(this.keyboardReconnectTimer);
    }
    this.keyboardReconnectTimer = setTimeout(() => {
      this.keyboardReconnectTimer = -1;
      this.runKeyboardReconnectStep();
    }, nextDelayMs);
  }

  private completeKeyboardReconnectRecovery(): void {
    const wasReconnecting: boolean = this.keyboardReconnectState !== 'connected';
    this.clearKeyboardReconnectState();
    this.defaultConnectModeController.markActiveSessionConsumed();
    this.activeWorkModeId = 'keyboard_trackpad';
    this.enteredThisLink = true;
    native.setWorkMode(2);
    this.keyboardWorkModeLastSentAt = Date.now();
    if (wasReconnecting) {
      this.keyboardReconnectToken += 1;
      this.showToast('键盘与触控板已自动重连');
    }
  }

  private activeStableHostId(): string {
    if (this.lanSessionActive) {
      return `lan:${this.lanFingerprint.length > 0 ? this.lanFingerprint : (this.lanHostIp.length > 0 ? this.lanHostIp : 'host')}`;
    }
    return this.activeHostIdentity().id;
  }

  private currentModeOrder(): Array<ModeLaunchEntryId> {
    const rawJson: string = this.isPhone ? this.modeOrderPhoneJson : this.modeOrderTabletJson;
    return parseHarmonyModeOrderJson(rawJson, this.isPhone);
  }

  private isCurrentModeOrderCustomized(): boolean {
    return isHarmonyModeOrderCustomized(this.currentModeOrder(), this.isPhone);
  }

  private handleMoveModeOrder(fromIndex: number, toIndex: number): void {
    const next: Array<ModeLaunchEntryId> = moveHarmonyModeOrderItem(this.currentModeOrder(), fromIndex, toIndex);
    const json: string = serializeHarmonyModeOrder(next);
    if (this.isPhone) {
      this.modeOrderPhoneJson = json;
    } else {
      this.modeOrderTabletJson = json;
    }
  }

  private handleResetModeOrder(): void {
    const json: string = serializeHarmonyModeOrder(defaultHarmonyModeOrder(this.isPhone));
    if (this.isPhone) {
      this.modeOrderPhoneJson = json;
    } else {
      this.modeOrderTabletJson = json;
    }
    this.showToast('已恢复默认模式顺序');
  }

  private recordPerHostLastMode(entryId: ModeLaunchEntryId): void {
    const hostId: string = this.activeStableHostId();
    if (hostId.length === 0 || this.link.state !== 'connected') {
      return;
    }
    const nextJson: string = upsertPerHostLastModeJson(this.perHostModeMemoryJson, hostId, entryId);
    if (nextJson !== this.perHostModeMemoryJson) {
      this.perHostModeMemoryJson = nextJson;
    }
  }

  private isDisplayHudFaultPresent(): boolean {
    const fault: ClientFaultAttribution = this.currentFaultAttribution();
    return fault.kind !== 'none' && fault.title.length > 0;
  }

  private displayHudFaultMessage(): string {
    const fault: ClientFaultAttribution = this.currentFaultAttribution();
    return fault.kind !== 'none' ? fault.title : '';
  }

  private recordLastWorkMode(workMode: string): void {
    const normalized: string = normalizeLastWorkMode(workMode);
    if (normalized.length === 0) {
      return;
    }
    if (normalized !== this.lastWorkMode) {
      this.lastWorkMode = normalized;
    }
    this.recordPerHostLastMode(normalized as ModeLaunchEntryId);
  }

  private clearPendingTaskIntent(): void {
    this.pendingTaskIntent = null;
    this.pendingTaskTargetHostId = '';
    this.pendingTaskTargetIp = '';
    this.pendingTaskTargetFingerprint = '';
    this.pendingTaskTransport = '';
    this.pendingTaskGeneration += 1;
  }

  private setPendingTaskIntentForConnect(
    card: ComputerCardModel,
    targetEntryId: string,
    transport: string
  ): number {
    this.pendingTaskGeneration += 1;
    const rawHostId: string = card.hostIdentityId !== undefined ? card.hostIdentityId.trim() : '';
    const fallbackLanId: string = card.lanFingerprint.length > 0
      ? `lan:${card.lanFingerprint}`
      : (card.lanIp.length > 0 ? `lan:${card.lanIp}` : '');
    const hostId: string = rawHostId.length > 0
      ? rawHostId
      : (transport === 'lan' ? fallbackLanId : card.id);
    this.pendingTaskTargetHostId = hostId;
    this.pendingTaskTargetIp = transport === 'lan' ? card.lanIp.trim() : '';
    this.pendingTaskTargetFingerprint = transport === 'lan' ? card.lanFingerprint.trim() : '';
    this.pendingTaskTransport = transport;
    this.pendingTaskIntent = new PendingTaskIntent(hostId, targetEntryId, transport, true, false);
    return this.pendingTaskGeneration;
  }

  private pendingTaskIntentMatchesActiveHost(intent: PendingTaskIntent | null): boolean {
    if (intent === null) {
      return false;
    }
    if (this.pendingTaskTransport === 'lan' && !this.lanSessionActive) {
      return false;
    }
    if (this.pendingTaskTransport === 'usb' && this.lanSessionActive) {
      return false;
    }
    if (this.lanSessionActive) {
      if (this.pendingTaskTargetFingerprint.length > 0 && this.lanFingerprint.length > 0) {
        return this.pendingTaskTargetFingerprint === this.lanFingerprint;
      }
      if (this.pendingTaskTargetIp.length > 0 && this.lanHostIp.length > 0) {
        return this.pendingTaskTargetIp === this.lanHostIp;
      }
      return intent.matchesHost(this.activeStableHostId());
    }
    if (this.pendingTaskTargetHostId.length === 0 ||
        this.pendingTaskTargetHostId === 'available-usb' ||
        this.pendingTaskTargetHostId === 'usb-host-primary') {
      return true;
    }
    return intent.matchesHost(this.activeStableHostId());
  }

  private resolveLastWorkModeForCurrentHost(): string {
    const perHostLast: string = lookupPerHostLastMode(
      this.perHostModeMemoryJson,
      this.activeStableHostId(),
      this.isPhone
    );
    return perHostLast.length > 0 ? perHostLast : this.lastWorkMode;
  }

  private clearPendingMirrorAutoEnter(): void {
    this.pendingMirrorAutoEnter = false;
    this.pendingMirrorAutoEnterSinceMs = 0;
    this.pendingMirrorBaselineRendered = 0;
  }

  private resetDisplayWatchdogForEntry(): void {
    const now: number = Date.now();
    this.lastRenderProgressAt = now;
    this.displayRecoveryWatchdog.reset(now);
    this.displayAutoReconnectPolicy.clearHealthyWindow();
    this.nonStreamingSince = 0;
    this.displayReconnectPending = false;
    this.displayReconnectDeadline = 0;
    this.lanRecoverySinceMs = 0;
    this.displayLanRecovering = false;
    this.reconnectSawTransition = false;
    this.autoReconnectAttempts = this.displayAutoReconnectPolicy.getAttempts();
  }

  private beginMirrorDisplayEntry(parsed?: EngineSnapshot): boolean {
    this.currentWorkMode = 3;
    this.lastDisplayWorkMode = 3;
    this.activeWorkModeId = 'mirror_display';
    this.enteredThisLink = true;
    native.setWorkMode(3);
    const snap: EngineSnapshot | undefined = parsed !== undefined ? parsed : this.parseEngine();
    const mirrorFrameAlreadyReady: boolean =
      this.frameReady && snap !== undefined && snap.workMode === 3;
    if (mirrorFrameAlreadyReady) {
      this.recordLastWorkMode('mirror_display');
      this.clearPendingMirrorAutoEnter();
      this.resetDisplayWatchdogForEntry();
      this.navigate('display');
      return true;
    }
    this.pendingMirrorAutoEnter = true;
    this.pendingMirrorAutoEnterSinceMs = Date.now();
    this.pendingMirrorBaselineRendered =
      (snap !== undefined && snap.workMode !== 3) ? (snap.decoderRendered || 0) : 0;
    return false;
  }

  private maybeCompletePendingMirrorAutoEnter(parsed: EngineSnapshot): boolean {
    if (!this.pendingMirrorAutoEnter) {
      return false;
    }
    if (this.page !== 'home' && this.page !== 'modes') {
      this.clearPendingMirrorAutoEnter();
      return false;
    }
    const rendered: number = parsed.decoderRendered || 0;
    const renderedAdvanced: boolean =
      rendered > this.pendingMirrorBaselineRendered ||
      (this.pendingMirrorBaselineRendered > 0 && rendered > 0 && rendered < this.pendingMirrorBaselineRendered);
    if (parsed.workMode === 3 && this.frameReady && renderedAdvanced) {
      this.recordLastWorkMode('mirror_display');
      this.clearPendingMirrorAutoEnter();
      this.resetDisplayWatchdogForEntry();
      this.navigate('display');
      return true;
    }
    if (Date.now() - this.pendingMirrorAutoEnterSinceMs >= 6000) {
      this.clearPendingMirrorAutoEnter();
      this.showToast(
        this.page === 'modes'
          ? '镜像主屏准备超时，请确认电脑端存在激活的物理显示器后重试'
          : '镜像主屏准备超时，已停留在首页'
      );
    }
    return false;
  }

  private maybeAutoEnterDefaultWorkMode(sessionReady: boolean, parsed: EngineSnapshot): boolean {
    const matchedPending: PendingTaskIntent | null =
      this.pendingTaskIntentMatchesActiveHost(this.pendingTaskIntent)
        ? this.pendingTaskIntent
        : null;
    const evalHostId: string = matchedPending !== null && matchedPending.hostId.length > 0
      ? matchedPending.hostId
      : this.activeStableHostId();
    const rawLast: string = this.resolveLastWorkModeForCurrentHost();
    const lastWasVibe: boolean = rawLast === 'vibe_coding';
    const decision: DefaultConnectModeDecision = this.defaultConnectModeController.evaluate(
      true,
      sessionReady,
      this.frameReady,
      this.page === 'home',
      this.defaultConnectMode,
      rawLast,
      this.hostSupportsMirrorDisplay,
      this.hostSupportsStylusPen,
      this.isPhone,
      false,
      false,
      lastWasVibe,
      matchedPending,
      evalHostId
    );
    if (decision.action === 'stay_home_with_notice') {
      if (matchedPending !== null) {
        this.clearPendingTaskIntent();
      }
      if (decision.noticeMessage.length > 0) {
        this.showToast(decision.noticeMessage);
      }
      return false;
    }
    if (decision.action !== 'enter_mode') {
      return false;
    }
    if (matchedPending !== null) {
      this.clearPendingTaskIntent();
    }
    if (decision.targetWorkMode === 'extend_display') {
      this.currentWorkMode = 1;
      this.lastDisplayWorkMode = 1;
      this.activeWorkModeId = 'extend_display';
      this.enteredThisLink = true;
      this.recordLastWorkMode('extend_display');
      native.setWorkMode(1);
      this.resetDisplayWatchdogForEntry();
      this.navigate('display');
      return true;
    }
    if (decision.targetWorkMode === 'mirror_display') {
      return this.beginMirrorDisplayEntry(parsed);
    }
    if (decision.targetWorkMode === 'keyboard_trackpad') {
      if (decision.openVibeLayout === true) {
        this.enterVibeCodingQuickEntry();
      } else {
        this.enterKeyboardTrackpadMode();
      }
      return true;
    }
    if (decision.targetWorkMode === 'drawing_tablet') {
      this.enterDrawingTabletMode();
      return true;
    }
    return false;
  }

  private enterKeyboardTrackpadMode(): void {
    this.bgKeepAliveSuppressedByCancel = false;
    this.clearKeyboardReconnectState();
    this.defaultConnectModeController.markConsumedForCurrentSession();
    this.activeWorkModeId = 'keyboard_trackpad';
    const defaultLayout: string = this.isPhone ? 'keyboard' : 'split';
    this.keyboardLaunchLayoutMode = defaultLayout;
    this.keyboardLaunchLayoutToken += 1;
    this.keyboardLayoutMode = defaultLayout;
    this.recordLastWorkMode('keyboard_trackpad');
    this.enteredThisLink = true;
    native.setWorkMode(2);
    this.keyboardWorkModeLastSentAt = Date.now();
    this.navigate('keyboard');
  }

  private enterVibeCodingQuickEntry(): void {
    this.bgKeepAliveSuppressedByCancel = false;
    this.clearKeyboardReconnectState();
    this.defaultConnectModeController.markConsumedForCurrentSession();
    this.activeWorkModeId = 'keyboard_trackpad';
    this.keyboardLaunchLayoutMode = 'vibe';
    this.keyboardLaunchLayoutToken += 1;
    this.keyboardLayoutMode = 'vibe';
    if ('keyboard_trackpad' !== this.lastWorkMode) {
      this.lastWorkMode = 'keyboard_trackpad';
    }
    this.recordPerHostLastMode('vibe_coding');
    this.enteredThisLink = true;
    native.setWorkMode(2);
    this.keyboardWorkModeLastSentAt = Date.now();
    this.navigate('keyboard');
  }

  private switchKeyboardToDisplayMode(): void {
    this.bgKeepAliveSuppressedByCancel = false;
    this.clearKeyboardReconnectState();
    this.sendReleaseAllAndCancel();
    const resetNow: number = Date.now();
    this.lastRenderProgressAt = resetNow;
    this.displayRecoveryWatchdog.reset(resetNow);
    this.displayAutoReconnectPolicy.clearHealthyWindow();
    this.nonStreamingSince = 0;
    this.displayReconnectPending = false;
    this.reconnectSawTransition = false;
    const restoreMode: number = (this.lastDisplayWorkMode === 3 && this.hostSupportsMirrorDisplay) ? 3 : 1;
    this.currentWorkMode = restoreMode;
    this.activeWorkModeId = restoreMode === 3 ? 'mirror_display' : 'extend_display';
    this.recordLastWorkMode(this.activeWorkModeId);
    native.setWorkMode(restoreMode);
    this.navigate('display');
  }

  private exitKeyboardToHome(): void {
    this.clearKeyboardReconnectState();
    if (this.link.state === 'connected' && !this.isDisconnected()) {
      this.defaultConnectModeController.markActiveSessionConsumed();
    }
    this.sendReleaseAllAndCancel();
    const restoreMode: number = (this.lastDisplayWorkMode === 3 && this.hostSupportsMirrorDisplay) ? 3 : 1;
    this.currentWorkMode = restoreMode;
    native.setWorkMode(restoreMode);
    this.navigate('home');
  }

  private enterDrawingTabletMode(): void {
    this.bgKeepAliveSuppressedByCancel = false;
    this.defaultConnectModeController.markConsumedForCurrentSession();
    this.activeWorkModeId = 'drawing_tablet';
    this.recordLastWorkMode('drawing_tablet');
    this.enteredThisLink = true;
    this.currentWorkMode = 4;
    native.setWorkMode(4);
    this.navigate('drawing_tablet');
  }

  private switchDrawingTabletToDisplayMode(): void {
    this.bgKeepAliveSuppressedByCancel = false;
    this.sendReleaseAllAndCancel();
    const resetNow: number = Date.now();
    this.lastRenderProgressAt = resetNow;
    this.displayRecoveryWatchdog.reset(resetNow);
    this.displayAutoReconnectPolicy.clearHealthyWindow();
    this.nonStreamingSince = 0;
    this.displayReconnectPending = false;
    this.reconnectSawTransition = false;
    const restoreMode: number = (this.lastDisplayWorkMode === 3 && this.hostSupportsMirrorDisplay) ? 3 : 1;
    this.currentWorkMode = restoreMode;
    this.activeWorkModeId = restoreMode === 3 ? 'mirror_display' : 'extend_display';
    this.recordLastWorkMode(this.activeWorkModeId);
    native.setWorkMode(restoreMode);
    this.navigate('display');
  }

  private exitDrawingTabletToHome(): void {
    if (this.link.state === 'connected' && !this.isDisconnected()) {
      this.defaultConnectModeController.markActiveSessionConsumed();
    }
    this.sendReleaseAllAndCancel();
    const restoreMode: number = (this.lastDisplayWorkMode === 3 && this.hostSupportsMirrorDisplay) ? 3 : 1;
    this.currentWorkMode = restoreMode;
    native.setWorkMode(restoreMode);
    this.navigate('home');
  }

  private syncDisplayTransitionUi(): void {
    const nextVisible: boolean = this.displayTransition.isVisible();
    const nextTitle: string = this.displayTransition.getTitle();
    const nextSubtitle: string = this.displayTransition.getSubtitle();
    if (this.displayTransitionVisible !== nextVisible) {
      this.displayTransitionVisible = nextVisible;
    }
    if (this.displayTransitionTitle !== nextTitle) {
      this.displayTransitionTitle = nextTitle;
    }
    if (this.displayTransitionSubtitle !== nextSubtitle) {
      this.displayTransitionSubtitle = nextSubtitle;
    }
  }

  private toggleMirrorModeInSession(): void {
    if (!this.hostSupportsMirrorDisplay) {
      this.showToast('请将电脑端升级至最新版本以启用镜像主屏');
      return;
    }
    const nextMode: number = this.currentWorkMode === 3 ? 1 : 3;
    const parsed: EngineSnapshot | undefined = this.parseEngine();
    const baselineKeyframesRendered: number =
      parsed !== undefined ? (parsed.decoderKeyframesRendered || 0) : 0;
    const baselineDecoderOpens: number =
      parsed !== undefined ? (parsed.decoderOpens || 0) : 0;
    const baselineWorkModeAckRevision: number =
      parsed !== undefined ? (parsed.workModeAckRevision || 0) : 0;
    this.currentWorkMode = nextMode;
    this.bgKeepAliveSuppressedByCancel = false;
    this.lastDisplayWorkMode = nextMode;
    this.activeWorkModeId = nextMode === 3 ? 'mirror_display' : 'extend_display';
    this.recordLastWorkMode(this.activeWorkModeId);
    this.controlsExpanded = false;
    this.closeDisplayKeyboard(true);
    this.displayTransition.beginModeSwitch(
      nextMode,
      baselineKeyframesRendered,
      baselineDecoderOpens,
      baselineWorkModeAckRevision,
      Date.now()
    );
    this.syncDisplayTransitionUi();
    native.setWorkMode(nextMode);
    this.showToast(nextMode === 3 ? '已切换为镜像主屏' : '已切换为扩展副屏');
  }

  private handleSelectWorkMode(mode: WorkModeItem): void {
    if (mode.id === 'extend_display' || mode.id === 'mirror_display') {
      if (this.link.state === 'error') {
        this.accessoryLink.retry();
        return;
      }
      if (this.isDisconnected()) {
        this.triggerReconnect(false);
        return;
      }
      if (this.link.state === 'connected') {
        if (mode.id === 'mirror_display' && !this.hostSupportsMirrorDisplay) {
          this.showToast('请将电脑端升级至最新版本以启用镜像主屏');
          return;
        }
        this.bgKeepAliveSuppressedByCancel = false;
        if (mode.id === 'mirror_display') {
          this.defaultConnectModeController.markActiveSessionConsumed();
          if (!this.beginMirrorDisplayEntry()) {
            this.showToast('正在准备镜像画面，请稍候…');
          }
          return;
        }
        if (this.frameReady) {
          this.currentWorkMode = 1;
          this.lastDisplayWorkMode = 1;
          this.activeWorkModeId = 'extend_display';
          this.defaultConnectModeController.markActiveSessionConsumed();
          this.recordLastWorkMode('extend_display');
          native.setWorkMode(1);
          this.resetDisplayWatchdogForEntry();
          this.navigate('display');
          return;
        }
        this.showToast('正在准备扩展画面，请稍候…');
        return;
      }
      this.showToast('请先通过 USB-C 数据线或局域网连接电脑');
      return;
    }

    if (mode.id === 'keyboard_trackpad') {
      if (this.link.state === 'error') {
        this.accessoryLink.retry();
        return;
      }
      if (this.isDisconnected()) {
        this.triggerReconnect(false);
        return;
      }
      if (this.link.state === 'connected') {
        this.enterKeyboardTrackpadMode();
        return;
      }
      this.showToast('请先通过 USB-C 数据线或局域网连接电脑');
      return;
    }

    if (mode.id === 'drawing_tablet') {
      if (this.link.state === 'error') {
        this.accessoryLink.retry();
        return;
      }
      if (this.isDisconnected()) {
        this.triggerReconnect(false);
        return;
      }
      if (this.link.state === 'connected') {
        if (!this.hostSupportsStylusPen) {
          this.showToast('请将电脑端升级至最新版本以启用数位板模式');
          return;
        }
        this.enterDrawingTabletMode();
        return;
      }
      this.showToast('请先通过 USB-C 数据线或局域网连接电脑');
    }
  }

  private currentPalette(): OinkPalette {
    return resolveOinkPalette(this.appearanceMode, this.systemDarkMode, this.accentPreset, this.customAccentHex);
  }

  private effectiveReduceMotion(): boolean {
    return this.reduceMotion || this.userReduceMotion;
  }

  private handleRefreshAll(): void {
    this.refreshLanHosts();
    if (!this.lanSessionActive && this.link.state !== 'connected') {
      this.accessoryLink.retry();
    }
  }

  private handleOpenComputerModes(card: ComputerCardModel): void {
    this.clearPendingTaskIntent();
    this.clearPendingMirrorAutoEnter();
    if (!card.isActiveSession && card.channelTag === 'USB') {
      const switchingFromLan: boolean = this.lanSessionActive;
      this.handleReconnectUsbAction();
      this.showToast(switchingFromLan ? '正在切换至 USB AOA 有线直连…' : '正在建立 USB AOA 有线直连…');
      return;
    }
    if (!card.isActiveSession && card.lanIp.length > 0 && card.lanPort > 0) {
      if (!this.handleConnectLanHost(card.lanIp, card.lanPort, '', card.lanFingerprint)) {
        return;
      }
    }
    this.selectedComputerName = card.name;
    this.navigate('modes');
  }

  private handleQuickLaunchComputer(card: ComputerCardModel): void {
    const targetModeId: WorkModeId = this.resolveQuickLaunchWorkModeId();
    if (!card.isActiveSession && card.channelTag === 'USB') {
      const switchingFromLan: boolean = this.lanSessionActive;
      this.setPendingTaskIntentForConnect(card, targetModeId, 'usb');
      this.handleReconnectUsbAction();
      this.selectedComputerName = card.name;
      this.navigate('modes');
      this.showToast(switchingFromLan ? '正在切换至 USB AOA 有线直连…' : '正在建立 USB AOA 有线直连…');
      return;
    }
    if (!card.isActiveSession && card.lanIp.length > 0 && card.lanPort > 0) {
      this.setPendingTaskIntentForConnect(card, targetModeId, 'lan');
      if (!this.handleConnectLanHost(card.lanIp, card.lanPort, '', card.lanFingerprint)) {
        this.clearPendingTaskIntent();
        return;
      }
      this.selectedComputerName = card.name;
      this.navigate('modes');
      return;
    }
    this.clearPendingTaskIntent();
    this.handleSelectModeById(targetModeId);
  }

  private resolveQuickLaunchWorkModeId(): WorkModeId {
    const pref: string = normalizeDefaultConnectModePreference(this.defaultConnectMode);
    if (pref === 'mirror_display' || pref === 'drawing_tablet' || pref === 'keyboard_trackpad' || pref === 'extend_display') {
      return pref as WorkModeId;
    }
    if (pref === DEFAULT_CONNECT_MODE_RESTORE_LAST) {
      const last: string = normalizeLastWorkMode(this.resolveLastWorkModeForCurrentHost());
      if (last === 'mirror_display' || last === 'drawing_tablet' || last === 'keyboard_trackpad' || last === 'extend_display') {
        return last as WorkModeId;
      }
    }
    return 'extend_display';
  }

  private handleSelectModeEntry(entryId: ModeLaunchEntryId): void {
    this.clearPendingTaskIntent();
    if (entryId === 'vibe_coding') {
      if (this.link.state === 'error') {
        this.accessoryLink.retry();
        return;
      }
      if (this.isDisconnected()) {
        this.triggerReconnect(false);
        return;
      }
      if (this.link.state === 'connected') {
        this.enterVibeCodingQuickEntry();
        return;
      }
      this.showToast('请先通过 USB-C 数据线或局域网连接电脑');
      return;
    }
    this.handleSelectModeById(entryId as WorkModeId);
  }

  private handleLaunchModeFromHome(card: ComputerCardModel, entryId: ModeLaunchEntryId): void {
    if (!card.isActiveSession && card.channelTag === 'USB') {
      const switchingFromLan: boolean = this.lanSessionActive;
      this.setPendingTaskIntentForConnect(card, entryId, 'usb');
      this.handleReconnectUsbAction();
      this.selectedComputerName = card.name;
      this.navigate('modes');
      this.showToast(switchingFromLan ? '正在切换至 USB AOA 有线直连…' : '正在建立 USB AOA 有线直连…');
      return;
    }
    if (!card.isActiveSession && card.lanIp.length > 0 && card.lanPort > 0) {
      this.setPendingTaskIntentForConnect(card, entryId, 'lan');
      if (!this.handleConnectLanHost(card.lanIp, card.lanPort, '', card.lanFingerprint)) {
        this.clearPendingTaskIntent();
        return;
      }
      this.selectedComputerName = card.name;
      this.navigate('modes');
      return;
    }
    this.clearPendingTaskIntent();
    this.selectedComputerName = card.name;
    this.handleSelectModeEntry(entryId);
  }

  private handleSelectModeById(modeId: WorkModeId): void {
    const modes: Array<WorkModeItem> = buildWorkModesForState(
      this.link.state,
      this.frameReady,
      this.isDisconnected(),
      this.isPhone,
      this.hostSupportsMirrorDisplay,
      this.hostSupportsStylusPen
    );
    const target: WorkModeItem | undefined =
      modes.find((item: WorkModeItem) => item.id === modeId) ?? findWorkModeById(modeId);
    if (target !== undefined) {
      this.handleSelectWorkMode(target);
    }
  }

  private navigate(page: Page): void {
    if (this.page === 'diagnostics' && page !== 'diagnostics') {
      this.inspectedCard = undefined;
    }
    if (page !== 'home' && page !== 'modes') {
      this.clearPendingMirrorAutoEnter();
    }
    this.controlsExpanded = false;
    this.pressureCurveModalOpen = false;
    this.drawingTabletModalOpen = false;
    this.keyboardModalOpen = false;
    if (this.page === 'drawing_tablet' && page !== 'drawing_tablet') {
      this.drawingTabletHideToken += 1;
    }
    if (this.page !== page) {
      this.releaseExternalInput();
    }
    if (page !== 'display') {
      this.closeDisplayKeyboard(true);
      this.clearAutoRotateTimer();
      this.lanRecoverySinceMs = 0;
      this.displayLanRecovering = false;
      this.displayTransition.clear();
      this.syncDisplayTransitionUi();
      this.clearDisplayGestureGateTimer();
      this.displayGestureToastVisible = false;
      this.displayGestureRecognizer.reset(true, this.displayGestureListener);
      this.displayPenRouter.cancelIfActive(false);
      this.displayPenActive = false;
    }
    if (this.latestEngineJson !== this.engine) {
      this.engine = this.latestEngineJson;
    }
    this.page = page;
    if (page === 'home') {
      this.activeWorkModeId = '';
      this.stopBackgroundKeepAlive();
      this.refreshLanHosts();
      this.startLanHomePollTimer();
    } else {
      this.stopLanHomePollTimer();
      this.syncBackgroundAudioKeepAlive();
    }
    if (page === 'display') {
      this.refreshBatteryLevel(true);
    }
    if (page === 'display' || page === 'keyboard') {
      this.requestExternalInputFocus();
    } else {
      this.clearExternalFocusTimer();
    }
    this.syncTouchCapture();
    this.syncWindowPresentation();
  }

  onBackPress(): boolean {
    if (this.page === 'display' && this.displayKeyboardOpen) {
      this.closeDisplayKeyboard(true);
      return true;
    }
    if (this.pressureCurveModalOpen) {
      this.pressureCurveModalOpen = false;
      return true;
    }
    if (this.page === 'diagnostics') {
      this.navigate(this.diagnosticsReturnPage);
      return true;
    }
    if (this.page === 'settings') {
      this.navigate(this.settingsReturnPage);
      return true;
    }
    if (this.page === 'modes') {
      this.navigate('home');
      return true;
    }
    if (this.page === 'about') {
      this.navigate('settings');
      return true;
    }
    if (this.page === 'keyboard') {
      if (this.keyboardModalOpen) {
        this.keyboardDismissModalToken += 1;
        return true;
      }
      this.exitKeyboardToHome();
      return true;
    }
    if (this.page === 'drawing_tablet') {
      if (this.drawingTabletModalOpen) {
        this.drawingTabletDismissModalToken += 1;
        return true;
      }
      this.exitDrawingTabletToHome();
      return true;
    }
    if (this.page !== 'home') {
      this.navigate('home');
      return true;
    }
    return false;
  }

  private buildDiagnosticSignals(): ClientDiagnosticSignals {
    const parsed: EngineSnapshot | undefined = this.parseEngine();
    const nowMs: number = Date.now();
    const hostIdentity: ResolvedUsbHostIdentity = this.activeHostIdentity();
    const performance: ClientPerformanceSignals | undefined = this.buildPerformanceSignals(parsed?.performance);
    return {
      linkState: this.link.state,
      linkMessage: this.link.message,
      frameReady: this.frameReady,
      disconnected: this.isDisconnected(),
      peerDisconnected: this.isPeerDisconnected(),
      userDisconnected: this.isUserDisconnected(),
      sessionStage: parsed?.session ?? '',
      engineFailure: parsed?.failure ?? '',
      engineError: parsed?.error ?? '',
      authorizingElapsedMs: this.link.state === 'authorizing' && this.linkAuthorizingSinceMs > 0
        ? Math.max(0, nowMs - this.linkAuthorizingSinceMs)
        : 0,
      searchingElapsedMs: this.link.state === 'searching' && this.linkSearchingSinceMs > 0
        ? Math.max(0, nowMs - this.linkSearchingSinceMs)
        : 0,
      isPhone: this.isPhone,
      hostLabel: `${hostIdentity.name} · ${hostOsDisplayName(hostIdentity.os)} (${hostIdentity.id})`,
      activeCodec: this.activeCodec,
      activeResolution: this.activeResolution,
      fps: this.fps,
      bitrateMbps: this.bitrateMbps,
      linkRttMs: this.linkRttMs,
      decodeAvgMs: this.decodeAvgMs,
      defaultConnectMode: this.defaultConnectMode,
      lastWorkMode: this.lastWorkMode,
      appVersionName: this.appVersionName,
      deviceModel: deviceInfo.marketName || deviceInfo.productModel || 'HarmonyOS',
      performance: performance
    };
  }

  private buildPerformanceSignals(performance: EnginePerformance | undefined): ClientPerformanceSignals | undefined {
    if (performance === undefined) {
      return undefined;
    }
    return {
      streamId: performance.streamId,
      generation: performance.generation,
      captureFps: performance.capture?.windowFps,
      encodeFps: performance.encode?.windowFps,
      hostSendFps: performance.hostSend?.windowFps,
      clientReceiveFps: performance.clientReceive?.windowFps,
      clientSubmitFps: performance.clientSubmit?.windowFps,
      clientRenderFps: performance.clientRender?.windowFps,
      kfCumulative: performance.kf?.cumulative,
      kfWindow: performance.kf?.window,
      kfLastCompletedWindow: performance.kf?.lastCompletedWindow,
      mftCongCumulative: performance.mftCong?.cumulative,
      mftCongWindow: performance.mftCong?.window,
      mftCongLastCompletedWindow: performance.mftCong?.lastCompletedWindow,
      mftCongApplicable: performance.mftCongApplicable,
      idrRejectCumulative: performance.idrReject?.cumulative,
      idrRejectWindow: performance.idrReject?.window,
      idrRejectLastCompletedWindow: performance.idrReject?.lastCompletedWindow,
      unrecCumulative: performance.unrec?.cumulative,
      unrecWindow: performance.unrec?.window,
      unrecLastCompletedWindow: performance.unrec?.lastCompletedWindow,
      udpBytes: performance.udpBytes,
      udpDataBytes: performance.udpDataBytes,
      udpFecBytes: performance.udpFecBytes,
      udpBytesWindow: performance.udpBytesWindow,
      udpDataBytesWindow: performance.udpDataBytesWindow,
      udpFecBytesWindow: performance.udpFecBytesWindow,
      udpDatagramsReceived: performance.udpDatagramsReceived,
      udpDatagramsAccepted: performance.udpDatagramsAccepted,
      tcpVideoBytes: performance.tcpVideoBytes,
      tcpVideoBytesWindow: performance.tcpVideoBytesWindow,
      tcpTotalBytes: performance.tcpTotalBytes,
      tcpTotalBytesWindow: performance.tcpTotalBytesWindow,
      tcpFallbackFrames: performance.tcpFallbackFrames,
      tcpFallbackFramesWindow: performance.tcpFallbackFramesWindow,
      configuredMaxBitrateKbps: performance.configuredMaxBitrateKbps,
      targetBitrateKbps: performance.targetBitrateKbps,
      targetBitrateSource: performance.targetBitrateSource,
      measuredRxBitrateKbps: performance.measuredRxBitrateKbps,
      lanBitrateKbps: performance.lanBitrateKbps,
      decoderQueueOverflow: performance.decoderQueueOverflow,
      decoderKeyframeSuperseded: performance.decoderKeyframeSuperseded,
      decoderIdrWaitRejects: performance.decoderIdrWaitRejects,
      recoveryRequests: performance.recovery?.requests,
      recoveryPeerRequests: performance.recovery?.peerRequests,
      recoveryCongestionRequests: performance.recovery?.congestionRequests,
      recoveryClientRequests: performance.recovery?.clientRequests,
      recoveryCompleted: performance.recovery?.completed,
      recoverySuperseded: performance.recovery?.superseded,
      recoveryPending: performance.recovery?.pending,
      recoveryLastWaitMs: performance.recovery?.lastWaitNs !== undefined
        ? performance.recovery.lastWaitNs / 1_000_000
        : undefined,
      recoveryMaxWaitMs: performance.recovery?.maxWaitNs !== undefined
        ? performance.recovery.maxWaitNs / 1_000_000
        : undefined,
      recoveryEpoch: performance.recovery?.epoch,
      recoveryLastSource: performance.recovery?.lastSource,
      lastDisconnectValid: performance.lastDisconnect?.valid,
      lastDisconnectReason: performance.lastDisconnect?.reason,
      lastDisconnectGeneration: performance.lastDisconnect?.generation,
      lastDisconnectLinkId: performance.lastDisconnect?.linkId,
      lastDisconnectAtUnixMs: performance.lastDisconnect?.atUnixMs,
      reconnectAttempts: performance.reconnect?.attempts,
      reconnectCompleted: performance.reconnect?.completed,
      reconnectLastDurationMs: performance.reconnect?.lastDurationMs,
      reconnectMaxDurationMs: performance.reconnect?.maxDurationMs,
      reconnectLastSource: performance.reconnect?.lastSource
    };
  }

  private currentFaultAttribution(): ClientFaultAttribution {
    return classifyClientConnectionFault(this.buildDiagnosticSignals());
  }

  private inspectedStatusLabel(card: ComputerCardModel): string {
    if (!card.paired || card.state === 'unpaired') {
      return '在线 · 待配对';
    }
    if (card.state === 'online') {
      return '在线 · 未连接';
    }
    if (card.statusText.includes('已断开')) {
      return '未连接 · 已断开';
    }
    return '未连接 · 离线';
  }

  private inspectedDiagnosticRows(card: ComputerCardModel): Array<DiagnosticRow> {
    const channelText: string = card.channelTag === 'LAN' ? '局域网 LAN' : 'USB-C';
    const rows: Array<DiagnosticRow> = [
      { label: '目标主机', value: card.name },
      { label: '连接状态', value: this.inspectedStatusLabel(card) },
      { label: '传输通道', value: channelText }
    ];
    if (card.addressText.length > 0) {
      rows.push({ label: '设备地址', value: card.addressText });
    }
    rows.push({ label: '配对状态', value: card.paired ? '已配对' : '未配对' });
    if (card.lanFingerprint.length > 0) {
      rows.push({ label: '设备指纹', value: card.lanFingerprint });
    }
    rows.push({ label: '会话状态', value: '当前未与该设备建立连接' });
    return rows;
  }

  private buildInspectedDiagnosticSummary(card: ComputerCardModel): string {
    const lines: Array<string> = [
      'DeskMate 设备连接状态摘要',
      `目标主机: ${card.name}`,
      `连接状态: ${this.inspectedStatusLabel(card)}`,
      `传输通道: ${card.channelTag === 'LAN' ? '局域网 LAN' : 'USB-C'}`,
      `配对状态: ${card.paired ? '已配对' : '未配对'}`
    ];
    if (card.addressText.length > 0) {
      lines.push(`设备地址: ${card.addressText}`);
    }
    if (card.lanFingerprint.length > 0) {
      lines.push(`设备指纹: ${card.lanFingerprint}`);
    }
    lines.push('实时指标: 当前未与该设备建立连接（FPS/延迟/码率: --）');
    return lines.join('\n');
  }

  private async handleCopyDiagnosticSummary(): Promise<void> {
    const inspectingOther: boolean =
      this.page === 'diagnostics' && this.inspectedCard !== undefined && !this.inspectedCard.isActiveSession;
    let summary: string = '';
    if (inspectingOther && this.inspectedCard !== undefined) {
      summary = this.buildInspectedDiagnosticSummary(this.inspectedCard);
    } else {
      const signals: ClientDiagnosticSignals = this.buildDiagnosticSignals();
      const fault: ClientFaultAttribution = classifyClientConnectionFault(signals);
      summary = buildClientDiagnosticSummary(signals, fault);
    }
    try {
      const data: pasteboard.PasteData =
        pasteboard.createData(pasteboard.MIMETYPE_TEXT_PLAIN, summary);
      await pasteboard.getSystemPasteboard().setData(data);
      this.copiedDiagnosticSummary = true;
      if (this.copiedDiagnosticTimer !== -1) {
        clearTimeout(this.copiedDiagnosticTimer);
      }
      this.copiedDiagnosticTimer = setTimeout(() => {
        this.copiedDiagnosticSummary = false;
        this.copiedDiagnosticTimer = -1;
      }, 1800);
      this.showToast('已复制诊断摘要');
    } catch (_error) {
      this.showToast('复制诊断摘要失败');
    }
  }

  private statusTitle(): string {
    const fault: ClientFaultAttribution = this.currentFaultAttribution();
    if (fault.title.length > 0) {
      return fault.title;
    }
    if (this.link.state === 'connected') {
      if (this.frameReady) {
        return '扩展桌面已就绪';
      }
      return '正在准备画面';
    }
    return '连接数据线即可扩展';
  }

  private diagnosticRows(): Array<DiagnosticRow> {
    const parsed: EngineSnapshot | undefined = this.parseEngine();
    const resTargetLabel: string =
      resolutionDisplayName(this.preferredResolution, this.customWidth, this.customHeight);
    const hasHostIdentity: boolean =
      this.link.state === 'connected' || this.isDisconnected() || this.link.state === 'error';
    const hostIdentity: ResolvedUsbHostIdentity = this.activeHostIdentity();
    const hostRowValue: string =
      `${hostIdentity.name} · ${hostOsDisplayName(hostIdentity.os)} (${hostIdentity.id})`;
    if (parsed === undefined) {
      const rows: Array<DiagnosticRow> = [
        { label: '连接状态', value: this.statusTitle() },
        { label: 'USB 链路', value: this.link.message }
      ];
      if (hasHostIdentity) {
        rows.push({ label: '当前主机', value: hostRowValue });
      }
      rows.push(
        { label: '默认进入模式', value: diagnosticDefaultConnectModeLabel(this.defaultConnectMode) },
        { label: '上次工作模式', value: diagnosticLastWorkModeLabel(this.lastWorkMode) },
        { label: '偏好编码', value: codecDisplayName(this.preferredCodec) },
        { label: '目标分辨率', value: resTargetLabel },
        { label: '目标帧率', value: refreshDisplayName(this.preferredRefreshHz) },
        { label: '会话快照', value: '暂无会话数据' }
      );
      this.appendPerformanceDiagnosticRows(rows, undefined);
      return rows;
    }
    const dropped: number = (parsed.framesDropped || 0) + (parsed.decoderDropped || 0);
    const pushAvg: string = (parsed.decoderPushAvgGapMs || 0).toFixed(2);
    const pushMax: string = (parsed.decoderPushMaxGapMs || 0).toFixed(2);
    const winPushMax: string = (parsed.decoderWinPushMaxGapMs || 0).toFixed(2);
    const outMin: string = (parsed.decoderOutMinGapMs || 0).toFixed(2);
    const outAvg: string = (parsed.decoderOutAvgGapMs || 0).toFixed(2);
    const outMax: string = (parsed.decoderOutMaxGapMs || 0).toFixed(2);
    const winOutMax: string = (parsed.decoderWinOutMaxGapMs || 0).toFixed(2);
    const qWaitAvg: string = (parsed.decoderQueueWaitAvgMs || 0).toFixed(2);
    const qWaitMax: string = (parsed.decoderQueueWaitMaxMs || 0).toFixed(2);
    const refreshLabel: string = parsed.preferredRefreshLabel || refreshDisplayName(this.preferredRefreshHz);
    const isLanRow: boolean =
      this.lanSessionActive ||
      this.activeTransport.startsWith('lan') ||
      this.activeTransport.startsWith('usb_ip') ||
      (parsed.transport !== undefined &&
        (parsed.transport.startsWith('lan') || parsed.transport.startsWith('usb_ip')));
    const rowRttMs: number = isLanRow
      ? (this.lanRttMs >= 0 ? this.lanRttMs : this.linkRttMs)
      : this.linkRttMs;
    const rowRttLabel: string = isLanRow ? 'LAN RTT' : 'USB RTT';
    const rows: Array<DiagnosticRow> = [
      { label: '连接状态', value: this.statusTitle() },
      { label: '传输通道', value: lanTransportDisplayName(this.activeTransport) },
      { label: '链路状态', value: this.link.message }
    ];
    if (
      this.lanSessionActive ||
      (parsed.transport !== undefined &&
        (parsed.transport.startsWith('lan') || parsed.transport.startsWith('usb_ip')))
    ) {
      rows.push(
        { label: '局域网主机', value: `${parsed.lanHostName || this.lanHostName || '--'} (${parsed.lanIp || this.lanHostIp || '--'})` },
        { label: '局域网链路质量', value: `RTT ${this.lanRttMs >= 0 ? this.lanRttMs.toFixed(1) + ' ms' : '--'} · 丢包 ${this.lanLossPct.toFixed(2)}% · FEC恢复 ${this.lanFecRecovered} 帧` }
      );
      if (parsed.lanError !== undefined && parsed.lanError.length > 0) {
        const targetIp: string = parsed.lanIp !== undefined && parsed.lanIp.length > 0 ? parsed.lanIp : this.lanHostIp;
        const normErr: NormalizedLanError = normalizeLanErrorCode(parsed.lanError, parsed.error);
        rows.push({ label: '局域网错误', value: lanErrorDisplayMessage(normErr.code, normErr.detail, targetIp) });
      }
    }
    if (hasHostIdentity) {
      rows.push({ label: '当前主机', value: hostRowValue });
    }
    rows.push(
      { label: '会话阶段', value: parsed.session },
      { label: '工作模式', value: parsed.workMode === 4 ? '数位板' : (parsed.workMode === 3 ? '镜像主屏' : (parsed.workMode === 2 ? '键盘与触控板' : '扩展副屏')) },
      { label: '默认进入模式', value: diagnosticDefaultConnectModeLabel(this.defaultConnectMode) },
      { label: '上次工作模式', value: diagnosticLastWorkModeLabel(this.lastWorkMode) },
      { label: '画质与码率', value: `${streamQualityDisplayName(this.streamQualityPreset)} · 上限 ${maxBitrateDisplayName(this.maxBitrateMbps)}` },
      { label: '色彩模式', value: `${colorProfileDisplayName(this.colorProfileMode)}（生效：${colorProfileDisplayName(this.activeColorProfile)}）` },
      { label: '10-bit / HDR', value: `${dynamicRangeDisplayName(this.dynamicRangeMode)}（生效：${dynamicRangeDisplayName(this.activeDynamicRange)} · 格式=${this.activePixelFormat.length > 0 ? this.activePixelFormat.toUpperCase() : '--'}${this.hdrFallback8Bit ? ' · 已回退8-bit' : ''} · 本机Main10=${this.clientSupportsHevcMain10 ? '支持' : '否'}）` },
      { label: '主机能力', value: `0x${(parsed.inputCapabilities || 0).toString(16).toUpperCase().padStart(4, '0')} · 镜像=${parsed.hostSupportsMirrorDisplay ? '支持' : '否'} · 画质=${parsed.hostSupportsStreamQuality ? '支持' : '否'} · 压感笔=${parsed.hostSupportsStylusPen ? '支持' : '否'} · 画布触控=${parsed.hostSupportsCanvasNativeTouch ? '支持' : '否'} · 色彩=${parsed.hostSupportsColorProfile ? '支持' : '否'} · HDR10=${parsed.hostSupportsHdr10 ? '支持' : '否'} · 剪贴板=${parsed.hostSupportsClipboardSync ? '支持' : '否'}` },
      { label: '触控后端', value: trackpadBackendLabel(parsed.trackpadBackend) },
      { label: '协商编码', value: `${parsed.codec || '未协商'}（偏好：${codecDisplayName(parsed.preferredCodec || this.preferredCodec)}）` },
      { label: '输出规格', value: `${parsed.resolution || parsed.profile || '未协商'}（目标：${resTargetLabel} · ${refreshLabel} / 屏幕 ${parsed.displayResolution || ''}@${parsed.displayRefreshHz || 0}Hz）` },
      { label: '实时性能', value: `Rx ${this.rxFps} / Rd ${this.fps} FPS · ${this.bitrateMbps.toFixed(1)} Mbps · 丢帧 ${this.dropRatePct.toFixed(2)}%` },
      { label: '链路与解码延迟', value: `${rowRttLabel} ${rowRttMs >= 0 ? rowRttMs.toFixed(1) + ' ms' : '--'} · 解码 ${this.decodeAvgMs >= 0 ? this.decodeAvgMs.toFixed(2) + ' ms' : '--'}` },
      { label: '音频通路', value: parsed.audioMode !== undefined && parsed.audioMode.length > 0 ? parsed.audioMode : '未启用' },
      {
        label: '音频缓冲',
        value: (parsed.audioActive === true || (parsed.audioMode !== undefined && parsed.audioMode !== '未启用'))
          ? `${(parsed.audioFillMs || 0).toFixed(1)} / ${(parsed.audioTargetMs || 0).toFixed(1)} ms · 漂移 ${(parsed.audioRatePpm || 0) >= 0 ? '+' : ''}${Math.round(parsed.audioRatePpm || 0)} ppm · 欠载 ${parsed.audioUnderruns || 0} · 裁剪 ${parsed.audioTrims || 0}`
          : '未启用'
      },
      { label: '解码抖动(5s)', value: `push ${pushAvg}/${pushMax}ms (实时${winPushMax}ms, 2x:${parsed.decoderPushJitter2x || 0} 3x:${parsed.decoderPushJitter3x || 0}) · out ${outMin}/${outAvg}/${outMax}ms (实时${winOutMax}ms, 2x:${parsed.decoderOutJitter2x || 0} 3x:${parsed.decoderOutJitter3x || 0}) · 排队 ${qWaitAvg}/${qWaitMax}ms (深${parsed.decoderQueueDepthMax || 0}) · ${parsed.decoderFrames5s || 0}帧` },
      { label: '帧统计', value: `收 ${parsed.framesReceived} · 交 ${parsed.decoderSubmitted} · 渲 ${parsed.decoderRendered} · 丢 ${dropped} · 错 ${parsed.decoderErrors || 0}` },
      { label: '触控转发', value: `已发送 ${parsed.inputSent} · 丢弃 ${parsed.inputRejected}` },
      { label: '失败原因', value: parsed.failure.length > 0 ? parsed.failure : '无' },
      { label: '错误详情', value: parsed.error.length > 0 ? parsed.error : '无' }
    );
    this.appendPerformanceDiagnosticRows(rows, parsed.performance);
    return rows;
  }

  private formatPerformanceNumber(value: number | undefined, digits: number): string {
    if (value === undefined || !Number.isFinite(value)) {
      return '--';
    }
    return value.toFixed(digits);
  }

  private formatPerformanceInteger(value: number | undefined): string {
    if (value === undefined || !Number.isFinite(value)) {
      return '--';
    }
    return `${Math.round(value)}`;
  }

  private formatPerformanceText(value: string | undefined): string {
    return value !== undefined && value.length > 0 ? value : 'none';
  }

  private formatPerformanceBoolean(value: boolean | undefined): string {
    if (value === undefined) {
      return '--';
    }
    return value ? 'yes' : 'no';
  }

  private appendPerformanceDiagnosticRows(
    rows: Array<DiagnosticRow>,
    performance: EnginePerformance | undefined
  ): void {
    if (performance === undefined) {
      rows.push(
        { label: '分阶段性能', value: '--' },
        { label: '性能计数', value: '--' },
        { label: '恢复与重连', value: '--' }
      );
      return;
    }
    const stageText: string =
      `clientReceive ${this.formatPerformanceNumber(performance.clientReceive?.windowFps, 1)} · ` +
      `clientSubmit ${this.formatPerformanceNumber(performance.clientSubmit?.windowFps, 1)} · ` +
      `clientRender ${this.formatPerformanceNumber(performance.clientRender?.windowFps, 1)} FPS · ` +
      `hostSend ${this.formatPerformanceNumber(performance.hostSend?.windowFps, 1)} · ` +
      `capture ${this.formatPerformanceNumber(performance.capture?.windowFps, 1)} · ` +
      `encode ${this.formatPerformanceNumber(performance.encode?.windowFps, 1)} · ` +
      `target ${this.formatPerformanceInteger(performance.targetBitrateKbps)} kbps (${this.formatPerformanceText(performance.targetBitrateSource)}) · ` +
      `configuredMax ${this.formatPerformanceInteger(performance.configuredMaxBitrateKbps)} kbps · ` +
      `measuredRx ${this.formatPerformanceInteger(performance.measuredRxBitrateKbps)} kbps · ` +
      `LAN ${this.formatPerformanceInteger(performance.lanBitrateKbps)} kbps`;
    const countersText: string =
      `kf ${this.formatPerformanceInteger(performance.kf?.cumulative)} (win ${this.formatPerformanceInteger(performance.kf?.window)}, last ${this.formatPerformanceInteger(performance.kf?.lastCompletedWindow)}) · ` +
      `mftCong ${this.formatPerformanceInteger(performance.mftCong?.cumulative)} (win ${this.formatPerformanceInteger(performance.mftCong?.window)}, last ${this.formatPerformanceInteger(performance.mftCong?.lastCompletedWindow)}, applicable ${this.formatPerformanceBoolean(performance.mftCongApplicable)}) · ` +
      `idrReject ${this.formatPerformanceInteger(performance.idrReject?.cumulative)} (win ${this.formatPerformanceInteger(performance.idrReject?.window)}, last ${this.formatPerformanceInteger(performance.idrReject?.lastCompletedWindow)}) · ` +
      `unrec ${this.formatPerformanceInteger(performance.unrec?.cumulative)} (win ${this.formatPerformanceInteger(performance.unrec?.window)}, last ${this.formatPerformanceInteger(performance.unrec?.lastCompletedWindow)}) · ` +
      `UDP ${this.formatPerformanceInteger(performance.udpBytes)}B (win ${this.formatPerformanceInteger(performance.udpBytesWindow)}B, data ${this.formatPerformanceInteger(performance.udpDataBytes)}/${this.formatPerformanceInteger(performance.udpDataBytesWindow)}B, FEC ${this.formatPerformanceInteger(performance.udpFecBytes)}/${this.formatPerformanceInteger(performance.udpFecBytesWindow)}B, datagrams ${this.formatPerformanceInteger(performance.udpDatagramsReceived)}/${this.formatPerformanceInteger(performance.udpDatagramsAccepted)}) · ` +
      `TCP ${this.formatPerformanceInteger(performance.tcpTotalBytes)}B (win ${this.formatPerformanceInteger(performance.tcpTotalBytesWindow)}B, video ${this.formatPerformanceInteger(performance.tcpVideoBytes)}/${this.formatPerformanceInteger(performance.tcpVideoBytesWindow)}B, fallback ${this.formatPerformanceInteger(performance.tcpFallbackFrames)}/${this.formatPerformanceInteger(performance.tcpFallbackFramesWindow)}) · ` +
      `decoderOverflow ${this.formatPerformanceInteger(performance.decoderQueueOverflow)} · ` +
      `keyframeSuperseded ${this.formatPerformanceInteger(performance.decoderKeyframeSuperseded)} · ` +
      `idrWaitRejects ${this.formatPerformanceInteger(performance.decoderIdrWaitRejects)}`;
    const recoveryText: string =
      `recovery requests ${this.formatPerformanceInteger(performance.recovery?.requests)} (peer ${this.formatPerformanceInteger(performance.recovery?.peerRequests)}, ` +
      `congestion ${this.formatPerformanceInteger(performance.recovery?.congestionRequests)}, client ${this.formatPerformanceInteger(performance.recovery?.clientRequests)}) · ` +
      `completed ${this.formatPerformanceInteger(performance.recovery?.completed)}, superseded ${this.formatPerformanceInteger(performance.recovery?.superseded)}, ` +
      `pending ${this.formatPerformanceInteger(performance.recovery?.pending)}, ` +
      `lastWait ${performance.recovery?.lastWaitNs !== undefined ? this.formatPerformanceNumber(performance.recovery.lastWaitNs / 1_000_000, 1) : '--'} ms, ` +
      `maxWait ${performance.recovery?.maxWaitNs !== undefined ? this.formatPerformanceNumber(performance.recovery.maxWaitNs / 1_000_000, 1) : '--'} ms, ` +
      `epoch ${this.formatPerformanceInteger(performance.recovery?.epoch)}, source ${this.formatPerformanceText(performance.recovery?.lastSource)} · ` +
      `reconnect ${this.formatPerformanceInteger(performance.reconnect?.attempts)} attempts / ${this.formatPerformanceInteger(performance.reconnect?.completed)} completed, ` +
      `last ${this.formatPerformanceInteger(performance.reconnect?.lastDurationMs)} ms, max ${this.formatPerformanceInteger(performance.reconnect?.maxDurationMs)} ms, ` +
      `source ${this.formatPerformanceText(performance.reconnect?.lastSource)} · ` +
      `lastDisconnect ${performance.lastDisconnect?.valid === true
        ? `${this.formatPerformanceText(performance.lastDisconnect.reason)} (gen ${this.formatPerformanceInteger(performance.lastDisconnect.generation)}, link ${this.formatPerformanceInteger(performance.lastDisconnect.linkId)}, at ${this.formatPerformanceInteger(performance.lastDisconnect.atUnixMs)})`
        : 'none'}`;
    rows.push(
      { label: '分阶段性能', value: stageText },
      { label: '性能计数', value: countersText },
      { label: '恢复与重连', value: recoveryText }
    );
  }

  @Builder
  private shell() {
    Column() {
      if (this.page === 'home') {
        HomeView({
          compact: this.isCompactLayout(),
          isPhone: this.isPhone,
          safeTopVp: this.safeTopVp,
          safeBottomVp: this.safeBottomVp,
          linkState: this.link.state,
          frameReady: this.frameReady,
          disconnected: this.isDisconnected(),
          peerDisconnected: this.isPeerDisconnected(),
          userDisconnected: this.isUserDisconnected(),
          fps: this.fps,
          linkRttMs: this.linkRttMs,
          lanRttMs: this.lanRttMs,
          activeHostName: this.activeHostIdentity().name,
          activeHostIdentityId: this.activeStableHostId(),
          activeHostOs: this.activeHostIdentity().os,
          activeTransport: this.activeTransport,
          usbAccessoryAttached: this.usbAccessoryAttached,
          usbAccessoryHostName: this.standbyUsbHostIdentity().name,
          usbAccessoryHostId: this.standbyUsbHostIdentity().id,
          usbAccessoryHostOs: this.standbyUsbHostIdentity().os,
          lanSessionActive: this.lanSessionActive,
          lanIsUsbIp: this.lanIsUsbIp,
          lanHostIp: this.lanHostIp,
          lanHostPort: this.lanHostPort,
          lanFingerprint: this.lanFingerprint,
          lanDiscoveredHosts: this.lanDiscoveredHosts,
          lanTrustedHosts: this.lanTrustedHosts,
          lanScanning: this.lanScanning,
          lanStatusNotice: this.lanStatusNotice,
          recentHosts: this.visibleRecentHosts(),
          pendingPairToken: this.pendingPairToken,
          pendingPairCard: this.pendingPairCard,
          modeOrder: this.currentModeOrder(),
          modeOrderCustomized: this.isCurrentModeOrderCustomized(),
          perHostLastModeJson: this.perHostModeMemoryJson,
          currentWorkMode: this.currentWorkMode,
          hostSupportsMirrorDisplay: this.hostSupportsMirrorDisplay,
          hostSupportsStylusPen: this.hostSupportsStylusPen,
          onOpenDiagnostics: (card?: ComputerCardModel) => {
            this.inspectedCard = card;
            this.diagnosticsReturnPage = 'home';
            this.navigate('diagnostics');
          },
          onScanLanQr: () => {
            void this.handleScanLanQr();
          },
          onOpenSettings: () => {
            this.settingsReturnPage = 'home';
            this.navigate('settings');
          },
          onRefreshAll: () => this.handleRefreshAll(),
          onOpenComputerModes: (card: ComputerCardModel) => this.handleOpenComputerModes(card),
          onQuickLaunchComputer: (card: ComputerCardModel) => this.handleQuickLaunchComputer(card),
          onLaunchModeFromHome: (card: ComputerCardModel, entryId: ModeLaunchEntryId) => {
            this.handleLaunchModeFromHome(card, entryId);
          },
          onMoveModeOrder: (fromIndex: number, toIndex: number) => {
            this.handleMoveModeOrder(fromIndex, toIndex);
          },
          onResetModeOrder: () => {
            this.handleResetModeOrder();
          },
          onConnectLanHost: (ip: string, port: number, pin: string, expectedFingerprint?: string) => {
            this.handleConnectLanHost(ip, port, pin, expectedFingerprint ?? '');
          },
          onProbeLanHost: (ip: string): Promise<Array<DiscoveredLanHost>> => {
            return this.handleProbeLanHost(ip);
          },
          onReconnectUsb: () => this.handleReconnectUsbAction(),
          onDisconnectActive: () => this.handleDisconnectUsb(),
          onForgetLanHost: (fp: string) => this.handleForgetLanHost(fp),
          onRemoveRecentHost: (host: HostDeviceItem) => this.handleRemoveRecentHost(host)
        })
      } else if (this.page === 'modes') {
        ModeGridView({
          compact: this.isCompactLayout(),
          isPhone: this.isPhone,
          safeTopVp: this.safeTopVp,
          safeBottomVp: this.safeBottomVp,
          computerName: this.selectedComputerName.length > 0 ? this.selectedComputerName : this.activeHostIdentity().name,
          activeTransport: this.activeTransport,
          fps: this.fps,
          activeResolution: this.activeResolution,
          linkState: this.link.state,
          frameReady: this.frameReady,
          disconnected: this.isDisconnected(),
          currentWorkMode: this.currentWorkMode,
          hostSupportsClipboardSync: this.hostSupportsClipboardSync,
          micActive: this.micActive,
          micMuted: this.micMuted,
          threeFingerGestureEnabled: this.threeFingerGestureEnabled,
          fourFingerMissionControlEnabled: this.fourFingerMissionControlEnabled,
          workModes: buildWorkModesForState(
            this.link.state,
            this.frameReady,
            this.isDisconnected(),
            this.isPhone,
            this.hostSupportsMirrorDisplay,
            this.hostSupportsStylusPen
          ),
          modeOrder: this.currentModeOrder(),
          modeOrderCustomized: this.isCurrentModeOrderCustomized(),
          lastHostModeId: lookupPerHostLastMode(this.perHostModeMemoryJson, this.activeStableHostId(), this.isPhone),
          onBack: () => {
            this.clearPendingTaskIntent();
            this.clearPendingMirrorAutoEnter();
            this.navigate('home');
          },
          onOpenSettings: () => {
            this.settingsReturnPage = 'modes';
            this.navigate('settings');
          },
          onSelectMode: (_modeId: WorkModeId) => {},
          onSelectModeEntry: (entryId: ModeLaunchEntryId) => this.handleSelectModeEntry(entryId),
          onMoveModeOrder: (fromIndex: number, toIndex: number) => {
            this.handleMoveModeOrder(fromIndex, toIndex);
          },
          onResetModeOrder: () => {
            this.handleResetModeOrder();
          },
          onSendClipboard: (result: PasteButtonOnClickResult) => {
            void this.handlePasteButtonSend(result, false);
          },
          onToggleMicMute: () => this.toggleLocalMicMute(),
          onDisconnect: () => this.handleDisconnectUsb()
        })
      } else if (this.page === 'settings') {
        // Inline directly in @Builder shell() so ArkUI V1 observes compact/state props reactively without positional @Builder value capture.
        SettingsView({
          compact: this.isCompactLayout(),
          windowWidthVp: this.windowWidthVp,
          isPhone: this.isPhone,
          safeTopVp: this.safeTopVp,
          safeBottomVp: this.safeBottomVp,
          showFps: this.showFps,
          preferredCodec: this.preferredCodec,
          streamQualityPreset: normalizeStreamQualityPreset(this.streamQualityPreset),
          maxBitrateMbps: normalizeMaxBitrateMbps(this.maxBitrateMbps),
          colorProfileMode: normalizeColorProfileMode(this.colorProfileMode),
          activeColorProfile: normalizeColorProfileMode(this.activeColorProfile),
          hostSupportsColorProfile: this.hostSupportsColorProfile,
          dynamicRangeMode: normalizeDynamicRangeMode(this.dynamicRangeMode),
          activeDynamicRange: normalizeDynamicRangeMode(this.activeDynamicRange),
          activePixelFormat: this.activePixelFormat,
          clientSupportsHevcMain10: this.clientSupportsHevcMain10,
          clientSupportsHdr10Display: this.clientSupportsHdr10Display,
          hostSupportsHdr10: this.hostSupportsHdr10,
          hdrFallback8Bit: this.hdrFallback8Bit,
          isConnected: this.link.state === 'connected',
          preferredRefreshHz: this.preferredRefreshHz,
          preferredResolution: this.preferredResolution,
          customWidth: this.customWidth,
          customHeight: this.customHeight,
          customWidthDraft: this.customWidthDraft,
          customHeightDraft: this.customHeightDraft,
          customResolutionError: this.customResolutionError,
          safeAreaMode: this.safeAreaMode,
          displayOrientation: this.displayOrientation,
          transitionMaskEnabled: this.transitionMaskEnabled,
          defaultConnectMode: this.defaultConnectMode,
          lastWorkMode: this.lastWorkMode,
          lanFecMode: this.lanFecMode,
          wiredFirstEnabled: this.wiredFirstEnabled,
          autoReconnectEnabled: this.autoReconnectEnabled,
          keyboardHaptics: this.keyboardHaptics,
          trackpadSpeed: normalizeTrackpadSpeed(this.trackpadSpeed),
          trackpadScrollSpeed: normalizeTrackpadScrollSpeed(this.trackpadScrollSpeed),
          threeFingerGestureEnabled: this.threeFingerGestureEnabled,
          fourFingerMissionControlEnabled: this.fourFingerMissionControlEnabled,
          externalInputEnabled: this.externalInputEnabled,
          externalMouseRelativeMode: this.externalMouseRelativeMode,
          externalKeyboardSwapCtrlCmd: this.externalKeyboardSwapCtrlCmd,
          pressureCurveConfig: this.pressureCurveConfig,
          canvasGesturesEnabled: this.canvasGesturesEnabled,
          canvasGestureActivation: normalizeCanvasGestureActivationMode(this.canvasGestureActivationRaw),
          penOnlyMode: this.penOnlyMode,
          audioPlaybackEnabled: this.audioPlaybackEnabled,
          micAecEnabled: this.micAecEnabled,
          clipboardSyncReceive: this.clipboardSyncReceive,
          userReduceMotion: this.userReduceMotion,
          activeTransport: this.activeTransport,
          frameReady: this.frameReady,
          fps: this.fps,
          linkRttMs: this.linkRttMs,
          lanRttMs: this.lanRttMs,
          dropRatePct: this.dropRatePct,
          lanLossPct: this.lanLossPct,
          targetRefreshHz: this.effectiveTargetRefreshHz,
          decoderOutMaxGapMs: this.decoderOutMaxGapMs,
          decoderPushMaxGapMs: this.decoderPushMaxGapMs,
          decoderOutJitter3x: this.decoderOutJitter3x,
          decoderPushJitter3x: this.decoderPushJitter3x,
          waitingForKeyframe: this.decoderWaitingForKeyframe,
          recovering: this.displayTransitionVisible || this.displayReconnectPending,
          copiedSummary: this.copiedDiagnosticSummary,
          activeCodec: this.activeCodec,
          activeResolution: this.activeResolution,
          pendingReconnect: this.hasPendingReconnectChange(),
          appVersionName: this.appVersionName,
          appVersionCode: this.appVersionCode,
          appBundleName: this.appBundleName,
          onBack: () => this.navigate(this.settingsReturnPage),
          onToggleShowFps: (enabled: boolean) => {
            this.toggleShowFps(enabled);
          },
          onSelectDefaultConnectMode: (mode: string) => {
            this.defaultConnectMode = normalizeDefaultConnectModePreference(mode);
          },
          onSelectLanFecMode: (mode: number) => {
            this.lanFecMode = mode;
          },
          onToggleWiredFirst: (enabled: boolean) => {
            this.wiredFirstEnabled = enabled;
            this.syncAccessoryPreemptionPolicy();
          },
          onToggleAutoReconnect: (enabled: boolean) => {
            this.autoReconnectEnabled = enabled;
            this.syncAutoReconnectToNative();
            if (!enabled && this.keyboardReconnectState === 'reconnecting' && !this.keyboardReconnectManual) {
              this.clearKeyboardReconnectState();
              this.keyboardReconnectState = 'failed';
            }
          },
          onToggleTransitionMask: (enabled: boolean) => {
            this.transitionMaskEnabled = enabled;
          },
          onToggleThreeFingerGesture: (enabled: boolean) => {
            this.threeFingerGestureEnabled = enabled;
            this.syncDisplayMultiFingerConfig();
          },
          onToggleFourFingerMissionControl: (enabled: boolean) => {
            this.fourFingerMissionControlEnabled = enabled;
            this.syncDisplayMultiFingerConfig();
          },
          onToggleKeyboardHaptics: (enabled: boolean) => {
            this.keyboardHaptics = enabled;
          },
          onToggleExternalInput: (enabled: boolean) => {
            this.externalInputEnabled = enabled;
            if (!enabled) {
              this.releaseExternalInput();
            }
          },
          onToggleExternalMouseRelative: (enabled: boolean) => {
            this.externalMouseRelativeMode = enabled;
            this.externalInput.resetPointerAnchor();
          },
          onToggleExternalKeyboardSwapCtrlCmd: (enabled: boolean) => {
            this.externalKeyboardSwapCtrlCmd = enabled;
          },
          onSelectTrackpadSpeed: (speed: number) => {
            this.trackpadSpeed = normalizeTrackpadSpeed(speed);
            this.syncDisplayTrackpadTuning();
          },
          onSelectTrackpadScrollSpeed: (speed: number) => {
            this.trackpadScrollSpeed = normalizeTrackpadScrollSpeed(speed);
            this.syncDisplayTrackpadTuning();
          },
          onSelectSafeArea: (mode: string) => this.selectSafeAreaMode(mode),
          onSelectDisplayOrientation: (mode: string) => this.selectDisplayOrientation(mode),
          onSelectCodec: (codec: string) => this.selectCodec(codec),
          onSelectStreamQuality: (preset: number) => this.selectStreamQuality(preset),
          onSelectMaxBitrateMbps: (mbps: number) => this.selectMaxBitrateMbps(mbps),
          onSelectColorProfile: (mode: number) => this.selectColorProfile(mode),
          onSelectDynamicRangeMode: (mode: number) => this.selectDynamicRangeMode(mode),
          onSelectResolution: (key: string) => this.selectResolution(key),
          onCustomWidthChange: (val: string) => {
            this.customWidthDraft = val;
            this.customResolutionError = '';
          },
          onCustomHeightChange: (val: string) => {
            this.customHeightDraft = val;
            this.customResolutionError = '';
          },
          onApplyCustomResolution: () => this.applyCustomResolution(),
          onSelectRefreshHz: (encodedHz: number) => this.selectRefreshHz(encodedHz),
          onReconnect: () => {
            this.resetDisplayAutoReconnectBudget();
            this.triggerReconnect(false);
          },
          onOpenDiagnostics: () => {
            this.inspectedCard = undefined;
            this.diagnosticsReturnPage = 'settings';
            this.navigate('diagnostics');
          },
          onCopyDiagnostics: () => {
            void this.handleCopyDiagnosticSummary();
          },
          onOpenPressureCurve: () => {
            this.pressureCurveModalOpen = true;
          },
          onToggleCanvasGesturesEnabled: (enabled: boolean) => {
            this.canvasGesturesEnabled = enabled;
            this.onCanvasGestureSettingsChanged();
          },
          onSelectCanvasGestureActivation: (mode: CanvasGestureActivationMode) => {
            this.canvasGestureActivationRaw = mode;
            this.onCanvasGestureSettingsChanged();
          },
          onTogglePenOnlyMode: (enabled: boolean) => {
            this.penOnlyMode = enabled;
            this.onCanvasGestureSettingsChanged();
          },
          onToggleAudioPlayback: (enabled: boolean) => {
            this.audioPlaybackEnabled = enabled;
            if (enabled) {
              this.backgroundAudioKeeper.clearMediaSessionStopSuppression();
            }
            native.setAudioPlaybackEnabled(enabled);
            this.syncBackgroundAudioKeepAlive();
          },
          onToggleMicAec: (enabled: boolean) => {
            this.micAecEnabled = enabled;
            native.setMicAecEnabled(enabled);
            if (this.micActive && !enabled && this.audioDownlinkActive) {
              this.showToast('已关闭麦克风降噪，建议佩戴耳机以防回声');
            }
          },
          onToggleClipboardSyncReceive: (enabled: boolean) => {
            this.clipboardSyncReceive = enabled;
          },
          onSelectAppearanceMode: (mode: AppearanceMode) => {
            this.appearanceMode = mode;
          },
          onSelectAccentPreset: (preset: AccentPresetId) => {
            this.accentPreset = preset;
          },
          onApplyCustomAccentHex: (hex: string) => {
            this.customAccentHex = hex;
            this.accentPreset = 'custom';
          },
          onToggleUserReduceMotion: (enabled: boolean) => {
            this.userReduceMotion = enabled;
          }
        })
      } else if (this.page === 'about') {
        Scroll() {
          Column() {
            AboutContentView({
              compact: this.isCompactLayout(),
              appVersionName: this.appVersionName,
              appVersionCode: this.appVersionCode,
              appBundleName: this.appBundleName,
              onNavigateSettings: () => this.navigate('settings'),
              onNavigateHome: () => this.navigate('home')
            })
          }
          .width('100%')
          .padding({ top: Math.max(16, this.safeTopVp + 8), bottom: Math.max(16, this.safeBottomVp + 8) })
        }
        .width('100%')
        .height('100%')
      } else {
        DiagnosticsView({
          compact: this.isCompactLayout(),
          isPhone: this.isPhone,
          safeTopVp: this.safeTopVp,
          safeBottomVp: this.safeBottomVp,
          linkState: this.link.state,
          frameReady: this.frameReady,
          disconnected: this.isDisconnected(),
          lanSessionActive: this.lanSessionActive,
          activeTransport: this.activeTransport,
          fps: this.fps,
          linkRttMs: this.linkRttMs,
          lanRttMs: this.lanRttMs,
          dropRatePct: this.dropRatePct,
          lanLossPct: this.lanLossPct,
          targetRefreshHz: this.effectiveTargetRefreshHz,
          decoderOutMaxGapMs: this.decoderOutMaxGapMs,
          decoderPushMaxGapMs: this.decoderPushMaxGapMs,
          decoderOutJitter3x: this.decoderOutJitter3x,
          decoderPushJitter3x: this.decoderPushJitter3x,
          waitingForKeyframe: this.decoderWaitingForKeyframe,
          recovering: this.displayTransitionVisible || this.displayReconnectPending,
          copiedSummary: this.copiedDiagnosticSummary,
          hasInspectedCard: this.inspectedCard !== undefined,
          inspectedCard: this.inspectedCard ?? EMPTY_COMPUTER_CARD,
          activeHostName: this.activeHostIdentity().name,
          rows: (this.inspectedCard !== undefined && !this.inspectedCard.isActiveSession)
            ? this.inspectedDiagnosticRows(this.inspectedCard)
            : this.diagnosticRows(),
          onReconnect: () => {
            this.inspectedCard = undefined;
            this.handleReconnectUsbAction();
          },
          onConnectInspectedLan: (card: ComputerCardModel) => {
            if (this.handleConnectLanHost(card.lanIp, card.lanPort, '', card.lanFingerprint)) {
              this.inspectedCard = undefined;
            }
          },
          onPairInspectedLan: (card: ComputerCardModel) => {
            this.inspectedCard = undefined;
            this.pendingPairCard = card;
            this.pendingPairToken += 1;
            this.navigate('home');
          },
          onCopySummary: () => {
            void this.handleCopyDiagnosticSummary();
          },
          onBack: () => {
            this.inspectedCard = undefined;
            this.navigate(this.diagnosticsReturnPage);
          }
        })
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor(this.currentPalette().bg)
    .zIndex(1)
  }

  private xComponentWidth(): string {
    if (this.page !== 'display') {
      return '100%';
    }
    return `${this.currentDisplayViewport().widthVp}vp`;
  }

  private xComponentHeight(): string {
    if (this.page !== 'display') {
      return '100%';
    }
    return `${this.currentDisplayViewport().heightVp}vp`;
  }

  private xComponentMarginLeft(): number {
    return this.page === 'display' ? this.currentDisplayViewport().leftVp : 0;
  }

  private xComponentMarginTop(): number {
    return this.page === 'display' ? this.currentDisplayViewport().topVp : 0;
  }

  private displayPenSurfaceRect(): PenSurfaceRect {
    const vp: DisplayViewport = this.currentDisplayViewport();
    return {
      leftVp: 0,
      topVp: 0,
      widthVp: vp.widthVp,
      heightVp: vp.heightVp
    };
  }

  build() {
    Stack({ alignContent: Alignment.TopStart }) {
      XComponent({
        id: 'deskmate_surface',
        type: XComponentType.SURFACE,
        libraryname: 'deskmate_device'
      })
        .width(this.xComponentWidth())
        .height(this.xComponentHeight())
        .margin({
          left: this.xComponentMarginLeft(),
          top: this.xComponentMarginTop()
        })
        .backgroundColor('#000000')

      // XComponent bound to libraryname routes touch/hover directly to C++
      // OH_NativeXComponent, bypassing ArkTS callbacks attached to it.
      // Overlay a transparent ArkTS interaction layer aligned to the surface
      // so stylus events (pressure/tilt/hover) and 10s-window canvas gestures
      // work on display/mirror pages while HitTestMode.Transparent passes
      // regular fingers down to C++ multi-touch when the gate is closed.
      if (this.page === 'display') {
        Stack()
          .width(this.xComponentWidth())
          .height(this.xComponentHeight())
          .margin({
            left: this.xComponentMarginLeft(),
            top: this.xComponentMarginTop()
          })
          .backgroundColor(Color.Transparent)
          .hitTestBehavior(HitTestMode.Transparent)
          .focusable(true)
          .defaultFocus(true)
          .zIndex(1)
          .onKeyEvent((event: KeyEvent): boolean => {
            return this.handleExternalKeyEvent(event, true);
          })
          .onMouse((event: MouseEvent) => {
            this.handleExternalMouseEvent(event, true);
          })
          .onAxisEvent((event: AxisEvent) => {
            this.handleExternalAxisEvent(event, true);
          })
          .onTouch((event: TouchEvent) => {
            if (this.page !== 'display' || this.link.state !== 'connected' || !this.frameReady) {
              return;
            }
            if (event.sourceTool === SourceTool.MOUSE) {
              return;
            }
            if (isStylusSourceTool(event.sourceTool)) {
              if (this.hostSupportsStylusPen) {
                this.displayPenRouter.handleTouchEvent(event, this.displayPenSurfaceRect(), false);
                if (this.displayPenRouter.isPenDown()) {
                  this.displayGestureRecognizer.notifyPenTipDown(this.displayGestureListener);
                }
              }
              this.displayPenActive = this.displayPenRouter.isPenInRange() || this.displayPenRouter.isPenDown();
              this.displayGestureRecognizer.recordStylusActivity(
                Date.now(),
                this.displayPenRouter.getLastNormX(),
                this.displayPenRouter.getLastNormY()
              );
              this.syncDisplayGestureGate();
              return;
            }
            this.displayPenRouter.noteNonStylusTouchEvent(event);
            this.displayPenActive = this.displayPenRouter.isPenInRange() || this.displayPenRouter.isPenDown();
            this.syncDisplayGestureConfig();
            const nowMs: number = Date.now();
            if (!this.displayGestureRecognizer.isDisplayShortcutGateOpen(nowMs)
              && this.displayGestureRecognizer.isIdle()) {
              this.syncDisplayGestureGate();
              return;
            }
            const vp: DisplayViewport = this.currentDisplayViewport();
            const pointers: Array<CanvasPointerInput> =
              buildCanvasPointerInputs(event, this.displayPenRouter.getActiveStylusTouchId());
            this.displayGestureRecognizer.processTouchFrame(
              nowMs,
              vp.widthVp,
              vp.heightVp,
              pointers,
              false,
              this.displayPenRouter.isPenInRange(),
              this.displayPenRouter.isPenDown(),
              this.displayPenRouter.getLastPenInactiveAtMs(),
              event.type === TouchType.Cancel,
              this.displayGestureListener
            );
            if (this.displayGestureRecognizer.isIdle()) {
              this.syncDisplayGestureGate();
            }
          })
          .onHover((isHover: boolean, event: HoverEvent) => {
            if (this.page === 'display' && this.link.state === 'connected' && this.frameReady) {
              if (this.hostSupportsStylusPen) {
                this.displayPenRouter.handleHover(isHover, event, this.displayPenSurfaceRect(), false);
              }
              if (isStylusSourceTool(event.sourceTool)) {
                this.displayPenActive = isHover;
                this.displayGestureRecognizer.recordStylusActivity(
                  Date.now(),
                  this.displayPenRouter.getLastNormX(),
                  this.displayPenRouter.getLastNormY()
                );
                this.syncDisplayGestureGate();
              }
            }
          })
          .onHoverMove((event: HoverEvent) => {
            if (this.page === 'display' && this.link.state === 'connected' && this.frameReady) {
              if (this.hostSupportsStylusPen) {
                this.displayPenRouter.handleHoverMove(event, this.displayPenSurfaceRect(), false);
              }
              if (isStylusSourceTool(event.sourceTool)) {
                this.displayPenActive = true;
                this.displayGestureRecognizer.recordStylusActivity(
                  Date.now(),
                  this.displayPenRouter.getLastNormX(),
                  this.displayPenRouter.getLastNormY()
                );
                this.syncDisplayGestureGate();
              }
            }
          })
      }

      if (this.page === 'drawing_tablet') {
        DrawingTabletView({
          hostName: this.activeHostIdentity().name,
          hostOs: this.activeHostIdentity().os,
          handshakeHostOs: this.handshakeHostOs,
          targetWidthPx: this.tabletTargetWidth,
          targetHeightPx: this.tabletTargetHeight,
          pageHideToken: this.drawingTabletHideToken,
          dismissModalToken: this.drawingTabletDismissModalToken,
          padLeft: Math.max(10, this.safeLeftVp, this.cutoutLeftVp),
          padRight: Math.max(10, this.safeRightVp, this.cutoutRightVp),
          padTop: Math.max(8, this.cutoutTopVp > 0 ? this.cutoutTopVp + 2 : 8),
          padBottom: Math.max(8, this.safeBottomVp),
          onReturnHome: () => this.exitDrawingTabletToHome(),
          onSwitchToDisplay: () => this.switchDrawingTabletToDisplayMode(),
          onModalOpenChanged: (open: boolean) => {
            this.drawingTabletModalOpen = open;
          }
        })
          .width('100%')
          .height('100%')
          .zIndex(2)
      } else if (this.page === 'keyboard') {
        Stack() {
          KeyboardTrackpadView({
          isPhone: this.isPhone,
          hostName: this.activeHostIdentity().name,
          hostOs: this.activeHostIdentity().os,
          handshakeHostOs: this.handshakeHostOs,
          trackpadBackend: this.trackpadBackend,
          keyboardHaptics: this.keyboardHaptics,
          trackpadSpeed: normalizeTrackpadSpeed(this.trackpadSpeed),
          trackpadScrollSpeed: normalizeTrackpadScrollSpeed(this.trackpadScrollSpeed),
          threeFingerGestureEnabled: this.threeFingerGestureEnabled,
          fourFingerMissionControlEnabled: this.fourFingerMissionControlEnabled,
          padLeft: Math.max(10, this.safeLeftVp, this.cutoutLeftVp),
          padRight: Math.max(10, this.safeRightVp, this.cutoutRightVp),
          padTop: Math.max(6, this.cutoutTopVp > 0 ? this.cutoutTopVp + 2 : 6),
          padBottom: Math.max(8, this.safeBottomVp),
          reconnectState: this.keyboardReconnectState,
          reconnectAttempt: this.keyboardReconnectAttempt,
          reconnectMaxAttempts: this.keyboardReconnectDelaysMs.length,
          reconnectToken: this.keyboardReconnectToken,
          touchBarConfigJson: this.touchBarConfigJson,
          touchBarRecentAppsJson: this.touchBarRecentAppsJson,
          vibeConfigJson: this.vibeConfigJson,
          micDriverUnavailable: this.micDriverUnavailable,
          micHostAck: this.micHostAck,
          micActive: this.micActive,
          releaseModifiersToken: this.keyboardReleaseModifiersToken,
          dismissModalToken: this.keyboardDismissModalToken,
          launchLayoutMode: this.keyboardLaunchLayoutMode,
          launchLayoutToken: this.keyboardLaunchLayoutToken,
          onTouchBarConfigChanged: (json: string) => {
            this.touchBarConfigJson = json;
          },
          onTouchBarRecentAppsChanged: (json: string) => {
            this.touchBarRecentAppsJson = json;
          },
          onVibeConfigChanged: (json: string) => {
            this.vibeConfigJson = json;
          },
          onRequestVibeMicStandby: (enabled: boolean) => {
            this.handleRequestVibeMicStandby(enabled);
          },
          onLayoutModeChanged: (mode: string) => {
            if (this.keyboardLayoutMode !== mode) {
              this.keyboardLayoutMode = mode;
              if (this.page === 'keyboard' && this.link.state === 'connected') {
                this.recordPerHostLastMode(mode === 'vibe' ? 'vibe_coding' : 'keyboard_trackpad');
              }
              if (this.page === 'keyboard' && this.isPhone) {
                this.applyOrientationForPage();
              }
            }
          },
          onTouchBarClipboardTextSent: (text: string) => {
            const bytes: Uint8Array = encodeUtf8Bytes(text);
            if (bytes.length > 0) {
              const nowMs: number = Date.now();
              this.clipboardEchoGuard.recordRemoteReceived(bytes, nowMs);
              this.clipboardEchoGuard.recordLocalSent(bytes, nowMs);
            }
          },
          onModalOpenChanged: (open: boolean) => {
            this.keyboardModalOpen = open;
            if (open) {
              this.releaseExternalInput();
            } else {
              this.requestExternalInputFocus();
            }
          },
          onReturnHome: () => this.exitKeyboardToHome(),
          onSwitchToDisplay: () => this.switchKeyboardToDisplayMode(),
          onRetryReconnect: () => this.beginKeyboardAutoReconnect(true),
          onChangeTrackpadSpeed: (speed: number) => {
            this.trackpadSpeed = normalizeTrackpadSpeed(speed);
            this.syncDisplayTrackpadTuning();
          },
          onChangeTrackpadScrollSpeed: (speed: number) => {
            this.trackpadScrollSpeed = normalizeTrackpadScrollSpeed(speed);
            this.syncDisplayTrackpadTuning();
          }
        })
          .width('100%')
          .height('100%')
        }
        .width('100%')
        .height('100%')
        .focusable(true)
        .defaultFocus(true)
        .onKeyEvent((event: KeyEvent): boolean => {
          return this.handleExternalKeyEvent(event, false);
        })
        .onMouse((event: MouseEvent) => {
          this.handleExternalMouseEvent(event, false);
        })
        .onAxisEvent((event: AxisEvent) => {
          this.handleExternalAxisEvent(event, false);
        })
        .zIndex(2)
      } else if (this.page !== 'display') {
        this.shell()
        if (this.pressureCurveModalOpen) {
          PressureCurveModal({
            config: this.pressureCurveConfig,
            onChangeConfig: (next: PressureCurveConfig) => {
              this.applyPressureCurveConfig(next);
            },
            onClose: () => {
              this.pressureCurveModalOpen = false;
            }
          })
            .width('100%')
            .height('100%')
            .zIndex(20)
        }
      } else {
        if (this.page === 'display' && this.displayTransitionVisible && this.transitionMaskEnabled) {
          Column() {
            Column({ space: 12 }) {
              LoadingProgress()
                .width(36)
                .height(36)
                .color(this.currentPalette().primary)
              Text(this.displayTransitionTitle.length > 0 ? this.displayTransitionTitle : '正在切换显示模式…')
                .fontSize(16)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.currentPalette().text)
                .maxLines(1)
              if (this.displayTransitionSubtitle.length > 0) {
                Text(this.displayTransitionSubtitle)
                  .fontSize(12.5)
                  .fontColor(this.currentPalette().text2)
                  .maxLines(1)
              }
            }
            .padding({ left: 28, right: 28, top: 24, bottom: 24 })
            .borderRadius(16)
            .backgroundColor(this.currentPalette().card)
            .border({ width: 1, color: this.currentPalette().border })
            .alignItems(HorizontalAlign.Center)
          }
          .width('100%')
          .height('100%')
          .justifyContent(FlexAlign.Center)
          .alignItems(HorizontalAlign.Center)
          .backgroundColor(this.currentPalette().bg)
          .zIndex(5)
        }
        if (this.page === 'display' && this.displayLanRecovering && !(this.displayTransitionVisible && this.transitionMaskEnabled)) {
          Row({ space: 8 }) {
            LoadingProgress()
              .width(16)
              .height(16)
              .color(this.currentPalette().primary)
            Text('无线重连中…')
              .fontSize(12.5)
              .fontWeight(FontWeight.Medium)
              .fontColor('#F4F4F6')
              .maxLines(1)
          }
          .padding({ left: 13, right: 14, top: 8, bottom: 8 })
          .borderRadius(14)
          .backgroundColor('#E61B1A18')
          .border({ width: 0.8, color: '#2EFFFFFF' })
          .shadow({ radius: 16, color: '#40000000', offsetX: 0, offsetY: 6 })
          .position({ x: '50%', y: Math.max(10, this.currentDisplayViewport().safeTopVp + 8) + 46 })
          .markAnchor({ x: '50%', y: 0 })
          .hitTestBehavior(HitTestMode.None)
          .zIndex(15)
        }
        // DisplayHudOverlay 内部根 Stack 已自带 .hitTestBehavior(HitTestMode.None) 与 .zIndex(10)。
        // 严禁在自定义 @Component 调用点直接链式附加 .zIndex() 等外层通用属性：ArkUI 会生成一层
        // 全屏 HitTestMode.Default 的 __Common__ 包装节点，拦截整屏触控、手写笔与悬浮事件。
        // Keep DisplayHudOverlay free of outer modifiers (e.g. .zIndex()); its root Stack sets
        // HitTestMode.None + zIndex(10), whereas outer modifiers create a blocking __Common__ wrapper.
        DisplayHudOverlay({
          isPhone: this.isPhone,
          isPortrait: this.resolveEffectivePortrait(),
          isMirrorMode: this.currentWorkMode === 3,
          hostSupportsMirrorDisplay: this.hostSupportsMirrorDisplay,
          hostSupportsClipboardSync: this.hostSupportsClipboardSync,
          displayKeyboardActive: this.displayKeyboardOpen,
          penOnlyMode: this.penOnlyMode,
          penActive: this.displayPenActive,
          micActive: this.micActive,
          micMuted: this.micMuted,
          audioPlaybackEnabled: this.audioPlaybackEnabled,
          streamQualityPreset: normalizeStreamQualityPreset(this.streamQualityPreset),
          faultPresent: this.isDisplayHudFaultPresent(),
          faultMessage: this.displayHudFaultMessage(),
          hudPrimaryActionsJson: this.hudPrimaryActionsJson,
          controlsExpanded: this.controlsExpanded,
          showFps: this.showFps,
          rxFps: this.rxFps,
          fps: this.fps,
          bitrateMbps: this.bitrateMbps,
          activeCodec: this.activeCodec,
          activePixelFormat: this.activePixelFormat,
          activeDynamicRange: this.activeDynamicRange,
          activeResolution: this.activeResolution,
          dropRatePct: this.dropRatePct,
          linkRttMs: this.linkRttMs,
          decodeAvgMs: this.decodeAvgMs,
          batteryLevel: this.batteryLevel,
          activeTransport: this.activeTransport,
          lanRttMs: this.lanRttMs,
          lanLossPct: this.lanLossPct,
          padLeft: Math.max(14, this.currentDisplayViewport().safeLeftVp + 6),
          padRight: Math.max(14, this.currentDisplayViewport().safeRightVp + 6),
          padTop: Math.max(10, this.currentDisplayViewport().safeTopVp + 8),
          padBottom: Math.max(10, this.currentDisplayViewport().safeBottomVp + 8),
          onReturnHome: () => this.navigate('home'),
          onSwitchToKeyboard: () => this.enterKeyboardTrackpadMode(),
          onToggleMirrorMode: () => this.toggleMirrorModeInSession(),
          onToggleOrientation: () => this.toggleDisplayOrientationInSession(),
          onTogglePenOnlyMode: () => {
            this.penOnlyMode = !this.penOnlyMode;
            this.onCanvasGestureSettingsChanged();
          },
          onToggleShowFps: () => this.toggleShowFps(!this.showFps),
          onToggleMicMute: () => this.toggleLocalMicMute(),
          onToggleDisplayKeyboard: () => {
            if (this.displayKeyboardOpen) {
              this.closeDisplayKeyboard(true);
            } else {
              this.getUIContext().animateTo(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.28, 1.0), () => {
                this.controlsExpanded = false;
              });
              this.displayKeyboardOpen = true;
            }
          },
          onSendClipboard: (result: PasteButtonOnClickResult) => {
            void this.handlePasteButtonSend(result, true);
          },
          onToggleAudioPlayback: () => {
            const next: boolean = !this.audioPlaybackEnabled;
            this.audioPlaybackEnabled = next;
            if (next) {
              this.backgroundAudioKeeper.clearMediaSessionStopSuppression();
            }
            native.setAudioPlaybackEnabled(next);
            this.syncBackgroundAudioKeepAlive();
            this.showDisplayGestureToast(next ? '已开启音频输出' : '已静音音频输出', 1400);
          },
          onToggleQualityPreset: () => {
            const next: number = normalizeStreamQualityPreset(this.streamQualityPreset) === 1 ? 0 : 1;
            this.selectStreamQuality(next);
            this.showDisplayGestureToast(next === 1 ? '已切换至文字清晰画质' : '已切换至标准流畅画质', 1400);
          },
          onOpenDiagnostics: () => {
            this.controlsExpanded = false;
            this.inspectedCard = undefined;
            this.diagnosticsReturnPage = 'display';
            this.navigate('diagnostics');
          },
          onOpenSettings: () => {
            this.controlsExpanded = false;
            this.settingsReturnPage = 'display';
            this.navigate('settings');
          },
          onReconnectSession: () => {
            this.controlsExpanded = false;
            this.resetDisplayAutoReconnectBudget();
            this.triggerReconnect(false);
            this.showDisplayGestureToast('正在重连会话…', 1400);
          },
          onDisconnectSession: () => {
            this.controlsExpanded = false;
            this.handleDisconnectUsb();
          },
          onHudPrimaryActionsChanged: (json: string) => {
            this.hudPrimaryActionsJson = json;
          },
          onToggleControls: () => {
            const nextExpanded: boolean = !this.controlsExpanded;
            if (nextExpanded) {
              this.releaseExternalInput();
            } else {
              this.requestExternalInputFocus();
            }
            this.getUIContext().animateTo(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.28, 1.0), () => {
              this.controlsExpanded = nextExpanded;
            });
          }
        })

        // DisplayKeyboardOverlay 内部根 Stack 已自带 .hitTestBehavior(HitTestMode.None) 与 .zIndex(25)。
        // 严禁在自定义 @Component 调用点链式附加 .zIndex() 等外层通用属性，避免生成阻断画布触控的 __Common__ 包装节点。
        if (this.displayKeyboardOpen) {
          DisplayKeyboardOverlay({
            isPhone: this.isPhone,
            isPortrait: this.resolveEffectivePortrait(),
            hostOs: this.activeHostIdentity().os,
            handshakeHostOs: this.handshakeHostOs,
            keyboardHaptics: this.keyboardHaptics,
            resetToken: this.keyboardReleaseModifiersToken,
            padLeft: Math.max(14, this.currentDisplayViewport().safeLeftVp + 6),
            padRight: Math.max(14, this.currentDisplayViewport().safeRightVp + 6),
            padBottom: Math.max(10, this.currentDisplayViewport().safeBottomVp + 8),
            onClose: () => {
              this.closeDisplayKeyboard(true);
              this.requestExternalInputFocus();
            }
          })
        }

        if (this.displayGestureToastVisible && this.displayGestureToastText.length > 0) {
          Row({ space: 7 }) {
            Row()
              .width(6)
              .height(6)
              .borderRadius(99)
              .backgroundColor(this.currentPalette().primary)
            Text(this.displayGestureToastText)
              .fontSize(12.5)
              .fontWeight(FontWeight.Medium)
              .fontColor('#F4F4F6')
              .maxLines(1)
          }
          .padding({ left: 13, right: 14, top: 8, bottom: 8 })
          .borderRadius(14)
          .backgroundColor('#E61B1A18')
          .backgroundBlurStyle(BlurStyle.BACKGROUND_THICK, {
            colorMode: ThemeColorMode.DARK,
            adaptiveColor: AdaptiveColor.DEFAULT,
            scale: 0.9
          })
          .border({ width: 0.8, color: '#2EFFFFFF' })
          .shadow({ radius: 16, color: '#40000000', offsetX: 0, offsetY: 6 })
          .position({ x: '50%', y: Math.max(10, this.currentDisplayViewport().safeTopVp + 8) + 46 })
          .markAnchor({ x: '50%', y: 0 })
          .hitTestBehavior(HitTestMode.None)
          .zIndex(30)
        }
      }
    }
    .id(EXTERNAL_INPUT_HOST_ID)
    .width('100%')
    .height('100%')
    .backgroundColor('#000000')
    .focusable(true)
    .defaultFocus(true)
    .focusOnTouch(true)
    .onKeyPreIme((event: KeyEvent): boolean => {
      return this.handleRootExternalKeyEvent(event);
    })
    .onKeyEventDispatch((event: KeyEvent): boolean => {
      return this.handleRootExternalKeyEvent(event);
    })
    .onKeyEvent((event: KeyEvent): boolean => {
      return this.handleRootExternalKeyEvent(event);
    })
    .onAxisEvent((event: AxisEvent) => {
      this.handleRootExternalAxisEvent(event);
    })
  }
}
