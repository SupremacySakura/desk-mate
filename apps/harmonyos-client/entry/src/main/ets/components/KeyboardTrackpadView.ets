import native from 'libdeskmate_device.so';
import {
  panelExpandTransition,
  REDUCE_MOTION_STORAGE_KEY,
  uiSpringAnimateParam
} from '../deskmate/Motion';
import {
  ACCENT_PRESET_STORAGE_KEY,
  APPEARANCE_MODE_STORAGE_KEY,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  hexWithAlpha,
  OinkPalette,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY,
  USER_REDUCE_MOTION_STORAGE_KEY
} from '../deskmate/ThemeTokens';
import {
  HID_FLAG_RELEASE_ALL,
  KEY_KIND,
  KeyboardOsLayout,
  TP_FLAG_SURFACE,
  TP_KIND_CANCEL,
  trackpadBackendLabel
} from '../deskmate/KeyboardLayout';
import {
  DEFAULT_TRACKPAD_SCROLL_SPEED,
  DEFAULT_TRACKPAD_SPEED,
  formatTrackpadScrollSpeed,
  formatTrackpadSpeed,
  HostOsType,
  hostOsDisplayName,
  TRACKPAD_SCROLL_SPEED_MAX,
  TRACKPAD_SCROLL_SPEED_MIN,
  TRACKPAD_SCROLL_SPEED_STEP,
  TRACKPAD_SPEED_MAX,
  TRACKPAD_SPEED_MIN,
  TRACKPAD_SPEED_STEP
} from '../deskmate/UiModels';
import {
  createDefaultTouchBarConfig,
  parseRecentAppsJson,
  parseTouchBarConfigJson,
  SCENE_ID_GENERAL,
  serializeRecentApps,
  serializeTouchBarConfig,
  TouchBarConfig,
  TouchBarRecentApp
} from '../deskmate/TouchBarCustomScenes';
import { StudioGlyph } from './StudioGlyph';
import { TouchBarEditorModal } from './TouchBarEditorModal';
import { TouchBarModifierBridge, TouchBarPanel } from './TouchBarPanel';
import { KeyboardPalmClock } from '../deskmate/KeyboardFeedback';
import { KeyboardPanel } from './KeyboardPanel';
import { TrackpadPanel } from './TrackpadPanel';
import {
  createDefaultVibeCodingConfig,
  parseVibeCodingConfigJson,
  serializeVibeCodingConfig,
  VibeCodingConfig
} from '../deskmate/VibeCodingModel';
import { VibeCodingPanel } from './VibeCodingPanel';
import { VibeCodingEditorModal } from './VibeCodingEditorModal';

export { KeyboardPalmClock } from '../deskmate/KeyboardFeedback';

export type PeripheralLayoutMode = 'split' | 'keyboard' | 'trackpad' | 'vibe';

interface PeripheralLayoutOption {
  id: PeripheralLayoutMode;
  label: string;
}

const PERIPHERAL_LAYOUT_OPTIONS: Array<PeripheralLayoutOption> = [
  { id: 'split', label: '键鼠' },
  { id: 'keyboard', label: '键盘' },
  { id: 'trackpad', label: '触控' },
  { id: 'vibe', label: 'Vibe' }
];

const PHONE_PERIPHERAL_LAYOUT_OPTIONS: Array<PeripheralLayoutOption> = [
  { id: 'keyboard', label: '键盘' },
  { id: 'trackpad', label: '触控' },
  { id: 'vibe', label: 'Vibe' }
];

@Component
export struct KeyboardTrackpadView {
  @Prop @Watch('onDeviceFormChanged') isPhone: boolean = false;
  @Prop hostName: string = 'Mac 电脑';
  @Prop @Watch('syncDefaultOsLayout') hostOs: HostOsType = 'desktop';
  @Prop @Watch('syncDefaultOsLayout') handshakeHostOs: string = 'unknown';
  @Prop trackpadBackend: string = 'unknown';
  @Prop keyboardHaptics: boolean = true;
  @Prop trackpadSpeed: number = DEFAULT_TRACKPAD_SPEED;
  @Prop trackpadScrollSpeed: number = DEFAULT_TRACKPAD_SCROLL_SPEED;
  @Prop threeFingerGestureEnabled: boolean = true;
  @Prop fourFingerMissionControlEnabled: boolean = true;
  @Prop padLeft: number = 16;
  @Prop padRight: number = 16;
  @Prop padTop: number = 6;
  @Prop padBottom: number = 8;
  @Prop @Watch('onReconnectStateChanged') reconnectState: string = 'connected';
  @Prop reconnectAttempt: number = 0;
  @Prop reconnectMaxAttempts: number = 5;
  @Prop reconnectToken: number = 0;
  @Prop @Watch('onTouchBarConfigJsonChanged') touchBarConfigJson: string = '';
  @Prop @Watch('onTouchBarRecentAppsJsonChanged') touchBarRecentAppsJson: string = '[]';
  @Prop @Watch('onVibeConfigJsonChanged') vibeConfigJson: string = '';
  @Prop micDriverUnavailable: boolean = false;
  @Prop micHostAck: boolean = false;
  @Prop micActive: boolean = false;
  @Prop @Watch('onExternalReleaseModifiers') releaseModifiersToken: number = 0;
  @Prop @Watch('onDismissModalTokenChanged') dismissModalToken: number = 0;
  @Prop @Watch('onLaunchLayoutTokenChanged') launchLayoutMode: string = '';
  @Prop @Watch('onLaunchLayoutTokenChanged') launchLayoutToken: number = 0;
  @StorageProp(REDUCE_MOTION_STORAGE_KEY) private reduceMotion: boolean = false;
  @StorageProp(USER_REDUCE_MOTION_STORAGE_KEY) private userReduceMotion: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  onReturnHome: () => void = () => {};
  onSwitchToDisplay: () => void = () => {};
  onRetryReconnect: () => void = () => {};
  onChangeTrackpadSpeed: (speed: number) => void = () => {};
  onChangeTrackpadScrollSpeed: (speed: number) => void = () => {};
  onTouchBarConfigChanged: (json: string) => void = () => {};
  onTouchBarRecentAppsChanged: (json: string) => void = () => {};
  onTouchBarClipboardTextSent: (text: string) => void = () => {};
  onVibeConfigChanged: (json: string) => void = () => {};
  onRequestVibeMicStandby: (enabled: boolean) => void = () => {};
  onLayoutModeChanged: (mode: string) => void = () => {};
  onModalOpenChanged: (open: boolean) => void = () => {};

  @State private osLayout: KeyboardOsLayout = 'macos';
  @State private osLayoutPinnedByUser: boolean = false;
  @State private layoutMode: PeripheralLayoutMode = 'split';
  @State private tuningPanelExpanded: boolean = false;
  @State private fnActive: boolean = false;
  @State private touchBarExpanded: boolean = false;
  @State private touchBarConfig: TouchBarConfig = createDefaultTouchBarConfig();
  @State private touchBarRecentApps: Array<TouchBarRecentApp> = [];
  @State private touchBarEditorOpen: boolean = false;
  @State private activeSceneId: string = SCENE_ID_GENERAL;
  @State private activeSceneName: string = '通用效率';
  @State private foregroundAppId: string = '';
  @State private foregroundAppName: string = '';
  @State private localReleaseModifiersToken: number = 0;
  @State private vibeConfig: VibeCodingConfig = createDefaultVibeCodingConfig();
  @State private vibeEditorOpen: boolean = false;
  @State private vibeEditorProfileId: string = 'cli_agent';
  @State private vibeAbortToken: number = 0;

  private readonly palmClock: KeyboardPalmClock = new KeyboardPalmClock();
  private readonly modifierBridge: TouchBarModifierBridge = new TouchBarModifierBridge();
  private lastSyncedConfigJson: string = '';
  private lastSyncedRecentAppsJson: string = '';
  private lastSyncedVibeConfigJson: string = '';
  private vibeMicStandbyRequested: boolean = false;

  aboutToAppear(): void {
    this.syncDefaultOsLayout();
    this.applyLaunchLayout(this.launchLayoutMode);
    this.onDeviceFormChanged();
    this.onTouchBarConfigJsonChanged();
    this.onTouchBarRecentAppsJsonChanged();
    this.onVibeConfigJsonChanged();
    this.onLayoutModeChanged(this.layoutMode);
    this.syncVibeMicStandby();
  }

  private resolveLaunchLayout(raw: string): PeripheralLayoutMode {
    const trimmed: string = raw.trim();
    if (trimmed === 'vibe' || trimmed === 'vibe_coding') {
      return 'vibe';
    }
    if (trimmed === 'trackpad') {
      return 'trackpad';
    }
    if (trimmed === 'keyboard') {
      return 'keyboard';
    }
    if (trimmed === 'split' && !this.isPhone) {
      return 'split';
    }
    return this.isPhone ? 'keyboard' : 'split';
  }

  private applyLaunchLayout(raw: string): void {
    const trimmed: string = raw.trim();
    if (trimmed.length === 0) {
      return;
    }
    const target: PeripheralLayoutMode = this.resolveLaunchLayout(trimmed);
    if (this.layoutMode === 'vibe' && target !== 'vibe') {
      this.vibeAbortToken += 1;
    }
    this.layoutMode = target;
    if (target === 'keyboard') {
      this.touchBarExpanded = !this.isPhone;
    } else {
      this.touchBarExpanded = false;
    }
  }

  private onLaunchLayoutTokenChanged(): void {
    if (this.launchLayoutMode.trim().length === 0) {
      return;
    }
    const prev: PeripheralLayoutMode = this.layoutMode;
    this.applyLaunchLayout(this.launchLayoutMode);
    if (prev !== this.layoutMode) {
      this.onLayoutModeChanged(this.layoutMode);
      this.syncVibeMicStandby();
    }
  }

  private onVibeConfigJsonChanged(): void {
    if (this.vibeConfigJson === this.lastSyncedVibeConfigJson && this.lastSyncedVibeConfigJson.length > 0) {
      return;
    }
    this.vibeConfig = parseVibeCodingConfigJson(this.vibeConfigJson);
    this.lastSyncedVibeConfigJson = this.vibeConfigJson;
    this.syncVibeMicStandby();
  }

  private handleVibeConfigChange(next: VibeCodingConfig): void {
    this.vibeConfig = next;
    const json: string = serializeVibeCodingConfig(next);
    this.lastSyncedVibeConfigJson = json;
    this.onVibeConfigChanged(json);
    this.syncVibeMicStandby();
  }

  private syncVibeMicStandby(): void {
    const shouldStandby: boolean = this.layoutMode === 'vibe' && this.vibeConfig.phoneMicEnabled;
    if (shouldStandby !== this.vibeMicStandbyRequested) {
      this.vibeMicStandbyRequested = shouldStandby;
      this.onRequestVibeMicStandby(shouldStandby);
    }
  }

  private openVibeEditor(profileId: string): void {
    this.vibeAbortToken += 1;
    this.emitSafetyReleaseAll();
    this.tuningPanelExpanded = false;
    this.vibeEditorProfileId = profileId;
    this.vibeEditorOpen = true;
    this.onModalOpenChanged(true);
  }

  private closeVibeEditor(): void {
    this.vibeEditorOpen = false;
    this.onModalOpenChanged(false);
  }

  private onTouchBarConfigJsonChanged(): void {
    if (this.touchBarConfigJson === this.lastSyncedConfigJson && this.lastSyncedConfigJson.length > 0) {
      return;
    }
    this.touchBarConfig = parseTouchBarConfigJson(this.touchBarConfigJson);
    this.lastSyncedConfigJson = this.touchBarConfigJson;
  }

  private onTouchBarRecentAppsJsonChanged(): void {
    if (this.touchBarRecentAppsJson === this.lastSyncedRecentAppsJson && this.lastSyncedRecentAppsJson.length > 0) {
      return;
    }
    this.touchBarRecentApps = parseRecentAppsJson(this.touchBarRecentAppsJson);
    this.lastSyncedRecentAppsJson = this.touchBarRecentAppsJson;
  }

  private onExternalReleaseModifiers(): void {
    this.localReleaseModifiersToken += 1;
    this.vibeAbortToken += 1;
  }

  private onReconnectStateChanged(): void {
    if (this.reconnectState !== 'connected') {
      this.vibeAbortToken += 1;
    }
  }

  private onDismissModalTokenChanged(): void {
    if (this.touchBarEditorOpen) {
      this.closeTouchBarEditor();
    }
    if (this.vibeEditorOpen) {
      this.closeVibeEditor();
    }
  }

  private openTouchBarEditor(initialSceneId?: string): void {
    this.emitSafetyReleaseAll();
    this.tuningPanelExpanded = false;
    if (initialSceneId !== undefined && initialSceneId.length > 0) {
      this.activeSceneId = initialSceneId;
    }
    this.touchBarEditorOpen = true;
    this.onModalOpenChanged(true);
  }

  private closeTouchBarEditor(): void {
    this.touchBarEditorOpen = false;
    this.onModalOpenChanged(false);
  }

  private handleTouchBarConfigChange(next: TouchBarConfig): void {
    this.touchBarConfig = next;
    const json: string = serializeTouchBarConfig(next);
    this.lastSyncedConfigJson = json;
    this.onTouchBarConfigChanged(json);
  }

  private handleTouchBarRecentAppsChange(next: Array<TouchBarRecentApp>): void {
    this.touchBarRecentApps = next;
    const json: string = serializeRecentApps(next);
    this.lastSyncedRecentAppsJson = json;
    this.onTouchBarRecentAppsChanged(json);
  }

  private onDeviceFormChanged(): void {
    if (this.isPhone && this.layoutMode === 'split') {
      this.layoutMode = 'keyboard';
      this.touchBarExpanded = false;
    }
  }

  aboutToDisappear(): void {
    this.vibeAbortToken += 1;
    if (this.vibeMicStandbyRequested) {
      this.vibeMicStandbyRequested = false;
      this.onRequestVibeMicStandby(false);
    }
    this.emitSafetyReleaseAll();
    if (this.touchBarEditorOpen) {
      this.touchBarEditorOpen = false;
      this.onModalOpenChanged(false);
    }
    if (this.vibeEditorOpen) {
      this.vibeEditorOpen = false;
      this.onModalOpenChanged(false);
    }
  }

  private resolvedHostOs(): KeyboardOsLayout {
    if (this.handshakeHostOs === 'windows' || this.hostOs === 'windows') {
      return 'windows';
    }
    return 'macos';
  }

  private syncDefaultOsLayout(): void {
    if (!this.osLayoutPinnedByUser) {
      this.osLayout = this.resolvedHostOs();
    }
  }

  private emitSafetyReleaseAll(): void {
    this.localReleaseModifiersToken += 1;
    native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);
    native.sendInput(TP_KIND_CANCEL, 0, TP_FLAG_SURFACE, 0, 0, 0, 0, 0);
  }

  private theme(): OinkPalette {
    return resolveOinkPalette(
      this.appearanceMode,
      this.systemDark,
      this.accentPreset,
      this.customAccentHex
    );
  }

  private effectiveReduceMotion(): boolean {
    return this.reduceMotion || this.userReduceMotion;
  }

  private toggleTouchBarExpanded(): void {
    this.getUIContext().animateTo(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.28, 1.0), () => {
      this.touchBarExpanded = !this.touchBarExpanded;
    });
  }

  private selectOsLayout(target: KeyboardOsLayout): void {
    if (this.osLayout === target) {
      return;
    }
    this.emitSafetyReleaseAll();
    this.osLayoutPinnedByUser = true;
    this.osLayout = target;
  }

  private isSpeedAtDefault(): boolean {
    return Math.abs(this.trackpadSpeed - DEFAULT_TRACKPAD_SPEED) < 0.03 &&
      Math.abs(this.trackpadScrollSpeed - DEFAULT_TRACKPAD_SCROLL_SPEED) < 0.03;
  }

  private segThumbShadow(active: boolean): ShadowOptions {
    if (active) {
      return { radius: 3, color: '#14000000', offsetX: 0, offsetY: 1 };
    }
    return { radius: 0, color: Color.Transparent, offsetX: 0, offsetY: 0 };
  }

  private toggleTuningPanel(): void {
    this.getUIContext().animateTo(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.30, 1.0), () => {
      this.tuningPanelExpanded = !this.tuningPanelExpanded;
    });
  }

  private setLayoutMode(nextMode: PeripheralLayoutMode): void {
    if (this.isPhone && nextMode === 'split') {
      return;
    }
    if (nextMode === this.layoutMode) {
      return;
    }
    const leavingVibe: boolean = this.layoutMode === 'vibe' && nextMode !== 'vibe';
    if (leavingVibe) {
      this.vibeAbortToken += 1;
    }
    this.localReleaseModifiersToken += 1;
    native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);
    if (nextMode === 'keyboard' || nextMode === 'vibe') {
      native.sendInput(TP_KIND_CANCEL, 0, TP_FLAG_SURFACE, 0, 0, 0, 0, 0);
    }
    this.getUIContext().animateTo(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.30, 1.0), () => {
      this.layoutMode = nextMode;
      if (nextMode === 'keyboard') {
        this.touchBarExpanded = !this.isPhone;
      } else {
        this.touchBarExpanded = false;
      }
    });
    this.onLayoutModeChanged(nextMode);
    this.syncVibeMicStandby();
  }

  @Builder
  private palmRestDeck(label: string) {
    Column() {
      if (!this.isPhone) {
        Text(label)
          .fontSize(10.5)
          .fontColor(this.theme().text3)
          .opacity(0.55)
      }
    }
    .width('100%')
    .height('100%')
    .justifyContent(FlexAlign.Center)
    .alignItems(HorizontalAlign.Center)
    .backgroundColor(this.theme().well)
    .opacity(0.85)
    .border({ width: 0.8, color: this.theme().divider })
    .borderRadius(14)
    .shadow({ radius: 4, color: '#08000000', offsetX: 0, offsetY: 1 })
    .hitTestBehavior(HitTestMode.Block)
    .onTouch((_event: TouchEvent) => {
      // Intentionally absorb resting palm touches so typing feels natural.
    })
  }

  @Builder
  private osLayoutSegmentControl() {
    Row({ space: 2 }) {
      Button('Mac', { type: ButtonType.Normal })
        .height(this.isPhone ? 24 : 26)
        .padding({ left: this.isPhone ? 9 : 11, right: this.isPhone ? 9 : 11 })
        .fontSize(this.isPhone ? 10.5 : 11.5)
        .fontWeight(this.osLayout === 'macos' ? FontWeight.Medium : FontWeight.Normal)
        .fontColor(this.osLayout === 'macos' ? this.theme().onPrimary : this.theme().text2)
        .backgroundColor(this.osLayout === 'macos' ? this.theme().primary : Color.Transparent)
        .shadow(this.segThumbShadow(this.osLayout === 'macos'))
        .borderRadius(7)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
        .onClick(() => this.selectOsLayout('macos'))

      Button(this.isPhone ? 'Win' : 'Windows', { type: ButtonType.Normal })
        .height(this.isPhone ? 24 : 26)
        .padding({ left: this.isPhone ? 9 : 11, right: this.isPhone ? 9 : 11 })
        .fontSize(this.isPhone ? 10.5 : 11.5)
        .fontWeight(this.osLayout === 'windows' ? FontWeight.Medium : FontWeight.Normal)
        .fontColor(this.osLayout === 'windows' ? this.theme().onPrimary : this.theme().text2)
        .backgroundColor(this.osLayout === 'windows' ? this.theme().primary : Color.Transparent)
        .shadow(this.segThumbShadow(this.osLayout === 'windows'))
        .borderRadius(7)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
        .onClick(() => this.selectOsLayout('windows'))
    }
    .padding(2.5)
    .backgroundColor(this.theme().well)
    .border({ width: 0.7, color: this.theme().divider })
    .borderRadius(9)
    .flexShrink(0)
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private speedResetButton() {
    Button('重置', { type: ButtonType.Normal })
      .height(this.isPhone ? 24 : 26)
      .padding({ left: 9, right: 9 })
      .fontSize(this.isPhone ? 10.5 : 11)
      .fontWeight(FontWeight.Medium)
      .fontColor(this.theme().text2)
      .backgroundColor(this.theme().well)
      .borderRadius(8)
      .flexShrink(0)
      .enabled(!this.isSpeedAtDefault())
      .opacity(this.isSpeedAtDefault() ? 0.45 : 1)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
      .onClick(() => {
        this.onChangeTrackpadSpeed(DEFAULT_TRACKPAD_SPEED);
        this.onChangeTrackpadScrollSpeed(DEFAULT_TRACKPAD_SCROLL_SPEED);
      })
  }

  @Builder
  private closeTuningButton() {
    Button({ type: ButtonType.Normal }) {
      StudioGlyph({
        name: 'close',
        glyphSize: 13,
        color: this.theme().text2
      })
    }
    .width(this.isPhone ? 24 : 26)
    .height(this.isPhone ? 24 : 26)
    .backgroundColor(this.theme().well)
    .borderRadius(8)
    .flexShrink(0)
    .accessibilityText('收起调校面板')
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .onClick(() => this.toggleTuningPanel())
  }

  @Builder
  private pointerSliderRow() {
    Row({ space: 6 }) {
      Text(`指针 ${formatTrackpadSpeed(this.trackpadSpeed)}`)
        .fontSize(this.isPhone ? 10.5 : 11.5)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.theme().text)
        .fontFeature('"tnum" 1')
        .width(this.isPhone ? 68 : 76)
      Slider({
        value: this.trackpadSpeed,
        min: TRACKPAD_SPEED_MIN,
        max: TRACKPAD_SPEED_MAX,
        step: TRACKPAD_SPEED_STEP,
        style: SliderStyle.OutSet
      })
        .layoutWeight(1)
        .blockColor(this.theme().primary)
        .selectedColor(this.theme().primary)
        .trackColor(this.theme().well)
        .onChange((val: number) => this.onChangeTrackpadSpeed(val))
    }
    .layoutWeight(1)
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private scrollSliderRow() {
    Row({ space: 6 }) {
      Text(`滚动 ${formatTrackpadScrollSpeed(this.trackpadScrollSpeed)}`)
        .fontSize(this.isPhone ? 10.5 : 11.5)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.theme().text)
        .fontFeature('"tnum" 1')
        .width(this.isPhone ? 68 : 76)
      Slider({
        value: this.trackpadScrollSpeed,
        min: TRACKPAD_SCROLL_SPEED_MIN,
        max: TRACKPAD_SCROLL_SPEED_MAX,
        step: TRACKPAD_SCROLL_SPEED_STEP,
        style: SliderStyle.OutSet
      })
        .layoutWeight(1)
        .blockColor(this.theme().primary)
        .selectedColor(this.theme().primary)
        .trackColor(this.theme().well)
        .onChange((val: number) => this.onChangeTrackpadScrollSpeed(val))
    }
    .layoutWeight(1)
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private touchBarSceneEntryButton() {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 4 }) {
        StudioGlyph({
          name: 'edit',
          glyphSize: this.isPhone ? 11.5 : 12.5,
          color: this.theme().primaryDeep
        })
        Text(this.isPhone ? `场景 · ${this.activeSceneName}` : `自定义 Touch Bar 场景 · ${this.activeSceneName}`)
          .fontSize(this.isPhone ? 10.5 : 11)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().primaryDeep)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
      }
      .alignItems(VerticalAlign.Center)
    }
    .height(this.isPhone ? 24 : 26)
    .padding({ left: 9, right: 10 })
    .backgroundColor(this.theme().primarySoft)
    .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x5C) })
    .borderRadius(8)
    .constraintSize({ maxWidth: this.isPhone ? 140 : 230 })
    .flexShrink(0)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .onClick(() => this.openTouchBarEditor(this.activeSceneId))
  }

  @Builder
  private tuningDrawer() {
    if (this.isPhone) {
      Column({ space: 6 }) {
        Row({ space: 6 }) {
          Text('键位')
            .fontSize(10.5)
            .fontColor(this.theme().text3)
          this.osLayoutSegmentControl()
          this.touchBarSceneEntryButton()
          Blank()
          this.speedResetButton()
          this.closeTuningButton()
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        Row({ space: 10 }) {
          this.pointerSliderRow()
          this.scrollSliderRow()
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)
      }
      .width('100%')
      .padding({ left: 10, right: 10, top: 7, bottom: 7 })
      .backgroundColor(this.theme().card)
      .border({ width: 0.8, color: this.theme().border })
      .borderRadius(12)
      .transition(panelExpandTransition(this.effectiveReduceMotion(), -6, 0.28, true))
    } else {
      Row({ space: 10 }) {
        Row({ space: 6 }) {
          Text('键位')
            .fontSize(11.5)
            .fontColor(this.theme().text3)
          this.osLayoutSegmentControl()
        }
        .alignItems(VerticalAlign.Center)
        .flexShrink(0)

        Divider().vertical(true).height(18).color(this.theme().divider)

        this.touchBarSceneEntryButton()

        Divider().vertical(true).height(18).color(this.theme().divider)

        this.pointerSliderRow()
        this.scrollSliderRow()
        this.speedResetButton()
        this.closeTuningButton()
      }
      .width('100%')
      .padding({ left: 12, right: 10, top: 7, bottom: 7 })
      .backgroundColor(this.theme().card)
      .border({ width: 0.8, color: this.theme().border })
      .borderRadius(12)
      .alignItems(VerticalAlign.Center)
      .transition(panelExpandTransition(this.effectiveReduceMotion(), -6, 0.28, true))
    }
  }

  @Builder
  private topToolbar() {
    Row({ space: 8 }) {
      Button({ type: ButtonType.Normal }) {
        StudioGlyph({
          name: 'back',
          glyphSize: 15,
          color: this.theme().text
        })
      }
      .width(this.isPhone ? 30 : 34)
      .height(this.isPhone ? 30 : 34)
      .backgroundColor(this.theme().card)
      .border({ width: 0.8, color: this.theme().border })
      .borderRadius(this.isPhone ? 9 : 10)
      .shadow({ radius: 5, color: '#0C000000', offsetX: 0, offsetY: 1 })
      .flexShrink(0)
      .accessibilityText('返回主页')
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
      .onClick(() => {
        this.emitSafetyReleaseAll();
        this.onReturnHome();
      })

      if (!(this.isPhone && this.layoutMode === 'vibe')) {
        Row({ space: 6 }) {
          Row()
            .width(6.5)
            .height(6.5)
            .borderRadius(3.25)
            .backgroundColor(this.reconnectState === 'failed'
              ? this.theme().danger
              : (this.reconnectState === 'reconnecting'
                ? this.theme().unpaired
                : this.theme().online))
            .shadow({ radius: 5, color: this.reconnectState === 'failed'
              ? hexWithAlpha(this.theme().danger, 0x66)
              : (this.reconnectState === 'reconnecting'
                ? hexWithAlpha(this.theme().unpaired, 0x66)
                : hexWithAlpha(this.theme().online, 0x66)), offsetX: 0, offsetY: 0 })
          Text(this.isPhone ? hostOsDisplayName(this.hostOs) : `${this.hostName} · ${trackpadBackendLabel(this.trackpadBackend)}`)
            .fontSize(this.isPhone ? 11 : 11.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().text)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
        .height(this.isPhone ? 30 : 34)
        .padding({ left: 10, right: 11 })
        .backgroundColor(this.theme().card)
        .border({ width: 0.8, color: this.theme().border })
        .borderRadius(this.isPhone ? 9 : 10)
        .shadow({ radius: 5, color: '#0C000000', offsetX: 0, offsetY: 1 })
        .constraintSize({ maxWidth: this.isPhone ? 96 : 240 })
        .flexShrink(0)
      }

      Blank()

      if (this.layoutMode === 'keyboard' && !this.isPhone) {
        Button(this.touchBarExpanded ? '收起歌词条' : '展开歌词条', { type: ButtonType.Normal })
          .height(34)
          .padding({ left: 11, right: 11 })
          .fontSize(11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.touchBarExpanded ? this.theme().primaryDeep : this.theme().text2)
          .backgroundColor(this.touchBarExpanded ? this.theme().primarySoft : this.theme().card)
          .border({
            width: 0.8,
            color: this.touchBarExpanded ? hexWithAlpha(this.theme().primary, 0x66) : this.theme().border
          })
          .borderRadius(10)
          .flexShrink(0)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => this.toggleTouchBarExpanded())
      }

      Row({ space: 2 }) {
        ForEach(this.isPhone ? PHONE_PERIPHERAL_LAYOUT_OPTIONS : PERIPHERAL_LAYOUT_OPTIONS, (item: PeripheralLayoutOption) => {
          Button(item.label, { type: ButtonType.Normal })
            .height(this.isPhone ? 25 : 28)
            .padding({ left: this.isPhone ? 8 : 11, right: this.isPhone ? 8 : 11 })
            .fontSize(this.isPhone ? 10.5 : 11.5)
            .fontWeight(this.layoutMode === item.id ? FontWeight.Medium : FontWeight.Normal)
            .fontColor(this.layoutMode === item.id ? this.theme().onPrimary : this.theme().text2)
            .backgroundColor(this.layoutMode === item.id ? this.theme().primary : Color.Transparent)
            .shadow(this.segThumbShadow(this.layoutMode === item.id))
            .borderRadius(this.isPhone ? 7 : 8)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => this.setLayoutMode(item.id))
        }, (item: PeripheralLayoutOption) => `layout:${item.id}`)
      }
      .height(this.isPhone ? 30 : 34)
      .padding(2.5)
      .backgroundColor(this.theme().well)
      .border({ width: 0.7, color: this.theme().divider })
      .borderRadius(this.isPhone ? 9 : 10)
      .flexShrink(0)
      .alignItems(VerticalAlign.Center)

      if (this.isPhone) {
        Button({ type: ButtonType.Normal }) {
          StudioGlyph({
            name: 'settings',
            glyphSize: 15,
            color: this.tuningPanelExpanded ? this.theme().primaryDeep : this.theme().text2
          })
        }
        .width(30)
        .height(30)
        .backgroundColor(this.tuningPanelExpanded ? this.theme().primarySoft : this.theme().card)
        .border({
          width: 0.8,
          color: this.tuningPanelExpanded ? hexWithAlpha(this.theme().primary, 0x66) : this.theme().border
        })
        .borderRadius(9)
        .flexShrink(0)
        .accessibilityText('键鼠调校与键位设置')
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => this.toggleTuningPanel())
      } else {
        Button({ type: ButtonType.Normal }) {
          Row({ space: 4 }) {
            StudioGlyph({
              name: 'settings',
              glyphSize: 15,
              color: this.tuningPanelExpanded ? this.theme().primaryDeep : this.theme().text2
            })
            Text('调校')
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.tuningPanelExpanded ? this.theme().primaryDeep : this.theme().text2)
          }
          .alignItems(VerticalAlign.Center)
        }
        .height(34)
        .padding({ left: 10, right: 11 })
        .backgroundColor(this.tuningPanelExpanded ? this.theme().primarySoft : this.theme().card)
        .border({
          width: 0.8,
          color: this.tuningPanelExpanded ? hexWithAlpha(this.theme().primary, 0x66) : this.theme().border
        })
        .borderRadius(10)
        .flexShrink(0)
        .accessibilityText('键鼠调校与键位设置')
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => this.toggleTuningPanel())
      }

      Button(this.isPhone && this.layoutMode === 'vibe' ? '副屏' : '切回副屏', { type: ButtonType.Normal })
        .height(this.isPhone ? 30 : 34)
        .padding({ left: this.isPhone ? 9 : 12, right: this.isPhone ? 9 : 12 })
        .fontSize(this.isPhone ? 11.5 : 12)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.theme().onPrimary)
        .backgroundColor(this.theme().primary)
        .borderRadius(this.isPhone ? 9 : 10)
        .shadow({ radius: 8, color: hexWithAlpha(this.theme().primary, 0x38), offsetX: 0, offsetY: 2 })
        .flexShrink(0)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => {
          this.emitSafetyReleaseAll();
          this.onSwitchToDisplay();
        })
    }
    .width('100%')
    .height(this.isPhone ? 38 : 44)
    .padding({ left: 2, right: 2 })
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private reconnectBanner() {
    Row({ space: 8 }) {
      Row()
        .width(7)
        .height(7)
        .borderRadius(3.5)
        .backgroundColor(this.reconnectState === 'failed' ? this.theme().danger : this.theme().unpaired)
        .flexShrink(0)
      Text(this.reconnectState === 'failed'
        ? '自动重连失败，请检查数据线或电脑端状态'
        : (this.reconnectAttempt > 0
          ? `连接已断开，正在自动重连（第 ${this.reconnectAttempt}/${this.reconnectMaxAttempts} 次）…`
          : '连接已断开，正在自动重连…'))
        .fontSize(this.isPhone ? 11 : 12)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.reconnectState === 'failed' ? this.theme().danger : this.theme().unpaired)
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
        .layoutWeight(1)

      Button(this.reconnectState === 'failed' ? '重新连接' : '立即重试', { type: ButtonType.Normal })
        .height(this.isPhone ? 24 : 26)
        .padding({ left: 10, right: 10 })
        .fontSize(this.isPhone ? 10.5 : 11.5)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.theme().onPrimary)
        .backgroundColor(this.theme().primary)
        .borderRadius(7)
        .flexShrink(0)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => this.onRetryReconnect())

      Button('返回首页', { type: ButtonType.Normal })
        .height(this.isPhone ? 24 : 26)
        .padding({ left: 9, right: 9 })
        .fontSize(this.isPhone ? 10.5 : 11.5)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.theme().text2)
        .backgroundColor(this.theme().well)
        .border({ width: 0.7, color: this.theme().border })
        .borderRadius(7)
        .flexShrink(0)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => {
          this.emitSafetyReleaseAll();
          this.onReturnHome();
        })
    }
    .width('100%')
    .padding({ left: 12, right: 10, top: 6, bottom: 6 })
    .backgroundColor(this.reconnectState === 'failed' ? this.theme().dangerSoft : this.theme().unpairedSoft)
    .border({
      width: 0.8,
      color: this.reconnectState === 'failed'
        ? hexWithAlpha(this.theme().danger, 0x55)
        : hexWithAlpha(this.theme().unpaired, 0x55)
    })
    .borderRadius(11)
    .alignItems(VerticalAlign.Center)
    .flexShrink(0)
  }

  build() {
    Stack({ alignContent: Alignment.Center }) {
      Column({ space: this.isPhone ? 6 : 8 }) {
        this.topToolbar()

        if (this.reconnectState !== 'connected') {
          this.reconnectBanner()
        }

        if (this.tuningPanelExpanded) {
          this.tuningDrawer()
        }

        Column() {
          TouchBarPanel({
            osLayout: this.osLayout,
            isPhone: this.isPhone,
            keyboardHaptics: this.keyboardHaptics,
            fnActive: this.fnActive,
            expandedDeck: this.layoutMode === 'keyboard' && this.touchBarExpanded,
            reconnectToken: this.reconnectToken,
            config: this.touchBarConfig,
            recentApps: this.touchBarRecentApps,
            releaseModifiersToken: this.localReleaseModifiersToken,
            modifierBridge: this.modifierBridge,
            onTouchBarActivity: () => {
              this.palmClock.lastKeyDownAtMs = Date.now();
            },
            onRequestOpenEditor: (sceneId: string) => {
              this.openTouchBarEditor(sceneId);
            },
            onClipboardTextSent: (text: string) => {
              this.onTouchBarClipboardTextSent(text);
            },
            onRecentAppsChanged: (next: Array<TouchBarRecentApp>) => {
              this.handleTouchBarRecentAppsChange(next);
            },
            onActiveSceneChanged: (sceneId: string, sceneName: string) => {
              this.activeSceneId = sceneId;
              this.activeSceneName = sceneName;
            },
            onForegroundAppChanged: (appId: string, appName: string) => {
              this.foregroundAppId = appId;
              this.foregroundAppName = appName;
            }
          })
        }
        .width('100%')
        .visibility(this.layoutMode === 'vibe' ? Visibility.None : Visibility.Visible)

        if (this.layoutMode === 'vibe') {
          Column() {
            VibeCodingPanel({
              isPhone: this.isPhone,
              osLayout: this.osLayout,
              keyboardHaptics: this.keyboardHaptics,
              trackpadSpeed: this.trackpadSpeed,
              trackpadScrollSpeed: this.trackpadScrollSpeed,
              threeFingerGestureEnabled: this.threeFingerGestureEnabled,
              fourFingerMissionControlEnabled: this.fourFingerMissionControlEnabled,
              palmClock: this.palmClock,
              foregroundAppId: this.foregroundAppId,
              foregroundAppName: this.foregroundAppName,
              micDriverUnavailable: this.micDriverUnavailable,
              micHostAck: this.micHostAck,
              micActive: this.micActive,
              config: this.vibeConfig,
              abortToken: this.vibeAbortToken,
              connected: this.reconnectState === 'connected',
              onOpenEditor: (profileId: string) => {
                this.openVibeEditor(profileId);
              },
              onSelectProfileId: (profileId: string) => {
                const next: VibeCodingConfig = parseVibeCodingConfigJson(serializeVibeCodingConfig(this.vibeConfig));
                next.activeProfileId = profileId;
                this.handleVibeConfigChange(next);
              }
            })
          }
          .width('100%')
          .layoutWeight(1)
        } else if (this.layoutMode === 'keyboard' || (this.isPhone && this.layoutMode === 'split')) {
          if (!this.isPhone) {
            Column()
              .width('100%')
              .layoutWeight(this.touchBarExpanded ? 25 : 33)
          }

          Column() {
            KeyboardPanel({
              osLayout: this.osLayout,
              includeFunctionRow: true,
              isPhone: this.isPhone,
              keyboardHaptics: this.keyboardHaptics,
              palmClock: this.palmClock,
              modifierBridge: this.modifierBridge,
              onFnActiveChange: (active: boolean) => {
                this.fnActive = active;
              }
            })
          }
          .width('100%')
          .layoutWeight(this.isPhone ? 1 : 67)
        } else if (this.layoutMode === 'split') {
          Column() {
            KeyboardPanel({
              osLayout: this.osLayout,
              includeFunctionRow: false,
              isPhone: this.isPhone,
              keyboardHaptics: this.keyboardHaptics,
              palmClock: this.palmClock,
              modifierBridge: this.modifierBridge,
              onFnActiveChange: (active: boolean) => {
                this.fnActive = active;
              }
            })
          }
          .width('100%')
          .layoutWeight(56)

          Row({ space: this.isPhone ? 8 : 12 }) {
            Column() {
              this.palmRestDeck('掌托区')
            }
            .height('100%')
            .layoutWeight(this.isPhone ? 18 : 25)

            Column() {
              TrackpadPanel({
                isPhone: this.isPhone,
                keyboardHaptics: this.keyboardHaptics,
                trackpadSpeed: this.trackpadSpeed,
                trackpadScrollSpeed: this.trackpadScrollSpeed,
                threeFingerGestureEnabled: this.threeFingerGestureEnabled,
                fourFingerMissionControlEnabled: this.fourFingerMissionControlEnabled,
                palmClock: this.palmClock
              })
            }
            .height('100%')
            .layoutWeight(this.isPhone ? 64 : 50)

            Column() {
              this.palmRestDeck('掌托区')
            }
            .height('100%')
            .layoutWeight(this.isPhone ? 18 : 25)
          }
          .width('100%')
          .layoutWeight(44)
        } else {
          Column() {
            TrackpadPanel({
              isPhone: this.isPhone,
              keyboardHaptics: this.keyboardHaptics,
              trackpadSpeed: this.trackpadSpeed,
              trackpadScrollSpeed: this.trackpadScrollSpeed,
              threeFingerGestureEnabled: this.threeFingerGestureEnabled,
              fourFingerMissionControlEnabled: this.fourFingerMissionControlEnabled,
              palmClock: this.palmClock
            })
          }
          .width('100%')
          .layoutWeight(1)
        }
      }
      .width('100%')
      .height('100%')
      .padding({
        left: Math.max(this.isPhone ? 10 : 16, this.padLeft),
        right: Math.max(this.isPhone ? 10 : 16, this.padRight),
        top: Math.max(6, this.padTop),
        bottom: Math.max(8, this.padBottom)
      })
      .backgroundColor(this.theme().bg)

      if (this.touchBarEditorOpen) {
        TouchBarEditorModal({
          config: this.touchBarConfig,
          recentApps: this.touchBarRecentApps,
          isMac: this.osLayout === 'macos',
          isPhone: this.isPhone,
          initialSceneId: this.activeSceneId,
          foregroundAppId: this.foregroundAppId,
          foregroundAppName: this.foregroundAppName,
          onChangeConfig: (next: TouchBarConfig) => {
            this.handleTouchBarConfigChange(next);
          },
          onClose: () => {
            this.closeTouchBarEditor();
          }
        })
      }

      if (this.vibeEditorOpen) {
        VibeCodingEditorModal({
          config: this.vibeConfig,
          osLayout: this.osLayout,
          isPhone: this.isPhone,
          initialProfileId: this.vibeEditorProfileId,
          foregroundAppId: this.foregroundAppId,
          foregroundAppName: this.foregroundAppName,
          onChangeConfig: (next: VibeCodingConfig) => {
            this.handleVibeConfigChange(next);
          },
          onClose: () => {
            this.closeVibeEditor();
          }
        })
      }
    }
    .width('100%')
    .height('100%')
  }
}
