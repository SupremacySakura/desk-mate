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

export { KeyboardPalmClock } from '../deskmate/KeyboardFeedback';

type PeripheralLayoutMode = 'split' | 'keyboard' | 'trackpad';

interface PeripheralLayoutOption {
  id: PeripheralLayoutMode;
  label: string;
}

const PERIPHERAL_LAYOUT_OPTIONS: Array<PeripheralLayoutOption> = [
  { id: 'split', label: '键鼠' },
  { id: 'keyboard', label: '键盘' },
  { id: 'trackpad', label: '触控' }
];

const PHONE_PERIPHERAL_LAYOUT_OPTIONS: Array<PeripheralLayoutOption> = [
  { id: 'keyboard', label: '键盘' },
  { id: 'trackpad', label: '触控' }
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
  @Prop reconnectState: string = 'connected';
  @Prop reconnectAttempt: number = 0;
  @Prop reconnectMaxAttempts: number = 5;
  @Prop reconnectToken: number = 0;
  @Prop @Watch('onTouchBarConfigJsonChanged') touchBarConfigJson: string = '';
  @Prop @Watch('onTouchBarRecentAppsJsonChanged') touchBarRecentAppsJson: string = '[]';
  @Prop @Watch('onExternalReleaseModifiers') releaseModifiersToken: number = 0;
  @Prop @Watch('onDismissModalTokenChanged') dismissModalToken: number = 0;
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

  private readonly palmClock: KeyboardPalmClock = new KeyboardPalmClock();
  private readonly modifierBridge: TouchBarModifierBridge = new TouchBarModifierBridge();
  private lastSyncedConfigJson: string = '';
  private lastSyncedRecentAppsJson: string = '';

  aboutToAppear(): void {
    this.syncDefaultOsLayout();
    this.onDeviceFormChanged();
    this.onTouchBarConfigJsonChanged();
    this.onTouchBarRecentAppsJsonChanged();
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
  }

  private onDismissModalTokenChanged(): void {
    if (this.touchBarEditorOpen) {
      this.closeTouchBarEditor();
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
    this.emitSafetyReleaseAll();
    if (this.touchBarEditorOpen) {
      this.touchBarEditorOpen = false;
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
    this.localReleaseModifiersToken += 1;
    native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);
    if (nextMode === 'keyboard') {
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
  }

  @Builder
  private palmRestDeck(label: string) {
    Column() {
      if (!this.isPhone) {
        Text(label)
          .fontSize(10.5)
          .fontColor($r('app.color.dm_ink_muted'))
          .opacity(0.45)
      }
    }
    .width('100%')
    .height('100%')
    .justifyContent(FlexAlign.Center)
    .alignItems(HorizontalAlign.Center)
    .backgroundColor($r('app.color.dm_subtle'))
    .opacity(0.68)
    .border({ width: 0.7, color: $r('app.color.dm_soft_hairline') })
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
        .fontColor(this.osLayout === 'macos' ? this.theme().onInv : $r('app.color.dm_ink_secondary'))
        .backgroundColor(this.osLayout === 'macos' ? this.theme().inv : Color.Transparent)
        .shadow(this.segThumbShadow(this.osLayout === 'macos'))
        .borderRadius(7)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
        .onClick(() => this.selectOsLayout('macos'))

      Button(this.isPhone ? 'Win' : 'Windows', { type: ButtonType.Normal })
        .height(this.isPhone ? 24 : 26)
        .padding({ left: this.isPhone ? 9 : 11, right: this.isPhone ? 9 : 11 })
        .fontSize(this.isPhone ? 10.5 : 11.5)
        .fontWeight(this.osLayout === 'windows' ? FontWeight.Medium : FontWeight.Normal)
        .fontColor(this.osLayout === 'windows' ? this.theme().onInv : $r('app.color.dm_ink_secondary'))
        .backgroundColor(this.osLayout === 'windows' ? this.theme().inv : Color.Transparent)
        .shadow(this.segThumbShadow(this.osLayout === 'windows'))
        .borderRadius(7)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
        .onClick(() => this.selectOsLayout('windows'))
    }
    .padding(2.5)
    .backgroundColor($r('app.color.dm_subtle'))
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
      .fontColor($r('app.color.dm_ink_secondary'))
      .backgroundColor($r('app.color.dm_subtle'))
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
        color: $r('app.color.dm_ink_secondary')
      })
    }
    .width(this.isPhone ? 24 : 26)
    .height(this.isPhone ? 24 : 26)
    .backgroundColor($r('app.color.dm_subtle'))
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
        .fontColor($r('app.color.dm_ink'))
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
        .selectedColor($r('app.color.dm_accent'))
        .trackColor($r('app.color.dm_subtle'))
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
        .fontColor($r('app.color.dm_ink'))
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
        .selectedColor($r('app.color.dm_accent'))
        .trackColor($r('app.color.dm_subtle'))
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
          color: $r('app.color.dm_accent')
        })
        Text(this.isPhone ? `场景 · ${this.activeSceneName}` : `自定义 Touch Bar 场景 · ${this.activeSceneName}`)
          .fontSize(this.isPhone ? 10.5 : 11)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_accent'))
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
      }
      .alignItems(VerticalAlign.Center)
    }
    .height(this.isPhone ? 24 : 26)
    .padding({ left: 9, right: 10 })
    .backgroundColor($r('app.color.dm_accent_soft'))
    .border({ width: 0.7, color: $r('app.color.dm_accent_border') })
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
            .fontColor($r('app.color.dm_ink_muted'))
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
      .padding({ left: 10, right: 10, top: 6, bottom: 6 })
      .backgroundColor($r('app.color.dm_surface'))
      .border({ width: 0.8, color: $r('app.color.dm_hairline') })
      .borderRadius(12)
      .transition(panelExpandTransition(this.effectiveReduceMotion(), -6, 0.28, true))
    } else {
      Row({ space: 10 }) {
        Row({ space: 6 }) {
          Text('键位')
            .fontSize(11.5)
            .fontColor($r('app.color.dm_ink_muted'))
          this.osLayoutSegmentControl()
        }
        .alignItems(VerticalAlign.Center)
        .flexShrink(0)

        Divider().vertical(true).height(18).color($r('app.color.dm_soft_hairline'))

        this.touchBarSceneEntryButton()

        Divider().vertical(true).height(18).color($r('app.color.dm_soft_hairline'))

        this.pointerSliderRow()
        this.scrollSliderRow()
        this.speedResetButton()
        this.closeTuningButton()
      }
      .width('100%')
      .padding({ left: 12, right: 10, top: 6, bottom: 6 })
      .backgroundColor($r('app.color.dm_surface'))
      .border({ width: 0.8, color: $r('app.color.dm_hairline') })
      .borderRadius(12)
      .alignItems(VerticalAlign.Center)
      .transition(panelExpandTransition(this.effectiveReduceMotion(), -6, 0.28, true))
    }
  }

  @Builder
  private topToolbar() {
    Row({ space: 6 }) {
      Button({ type: ButtonType.Normal }) {
        StudioGlyph({
          name: 'back',
          glyphSize: 15,
          color: $r('app.color.dm_ink')
        })
      }
      .width(this.isPhone ? 30 : 32)
      .height(this.isPhone ? 30 : 32)
      .backgroundColor($r('app.color.dm_surface'))
      .border({ width: 0.8, color: $r('app.color.dm_hairline') })
      .borderRadius(this.isPhone ? 9 : 10)
      .shadow({ radius: 5, color: '#0C000000', offsetX: 0, offsetY: 1 })
      .flexShrink(0)
      .accessibilityText('返回主页')
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
      .onClick(() => {
        this.emitSafetyReleaseAll();
        this.onReturnHome();
      })

      Row({ space: 6 }) {
        Row()
          .width(6.5)
          .height(6.5)
          .borderRadius(3.25)
          .backgroundColor(this.reconnectState === 'failed'
            ? $r('app.color.dm_danger')
            : (this.reconnectState === 'reconnecting'
              ? $r('app.color.dm_warning')
              : $r('app.color.dm_positive')))
          .shadow({ radius: 5, color: this.reconnectState === 'failed'
            ? '#66FF4D6D'
            : (this.reconnectState === 'reconnecting' ? '#66FFB020' : '#6636CF8E'), offsetX: 0, offsetY: 0 })
        Text(this.isPhone ? hostOsDisplayName(this.hostOs) : `${this.hostName} · ${trackpadBackendLabel(this.trackpadBackend)}`)
          .fontSize(this.isPhone ? 11 : 11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('app.color.dm_ink'))
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
      }
      .height(this.isPhone ? 30 : 32)
      .padding({ left: 9, right: 10 })
      .backgroundColor($r('app.color.dm_surface'))
      .border({ width: 0.8, color: $r('app.color.dm_hairline') })
      .borderRadius(this.isPhone ? 9 : 10)
      .shadow({ radius: 5, color: '#0C000000', offsetX: 0, offsetY: 1 })
      .constraintSize({ maxWidth: this.isPhone ? 96 : 240 })
      .flexShrink(0)

      Blank()

      if (this.layoutMode === 'keyboard' && !this.isPhone) {
        Button(this.touchBarExpanded ? '收起歌词条' : '展开歌词条', { type: ButtonType.Normal })
          .height(32)
          .padding({ left: 10, right: 10 })
          .fontSize(11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.touchBarExpanded ? $r('app.color.dm_accent') : $r('app.color.dm_ink_secondary'))
          .backgroundColor(this.touchBarExpanded ? $r('app.color.dm_accent_soft') : $r('app.color.dm_surface'))
          .border({
            width: 0.8,
            color: this.touchBarExpanded ? $r('app.color.dm_accent_border') : $r('app.color.dm_hairline')
          })
          .borderRadius(10)
          .flexShrink(0)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => this.toggleTouchBarExpanded())
      }

      Row({ space: 2 }) {
        ForEach(this.isPhone ? PHONE_PERIPHERAL_LAYOUT_OPTIONS : PERIPHERAL_LAYOUT_OPTIONS, (item: PeripheralLayoutOption) => {
          Button(item.label, { type: ButtonType.Normal })
            .height(this.isPhone ? 25 : 27)
            .padding({ left: this.isPhone ? 7.5 : 10, right: this.isPhone ? 7.5 : 10 })
            .fontSize(this.isPhone ? 10.5 : 11.5)
            .fontWeight(this.layoutMode === item.id ? FontWeight.Medium : FontWeight.Normal)
            .fontColor(this.layoutMode === item.id ? this.theme().onInv : $r('app.color.dm_ink_secondary'))
            .backgroundColor(this.layoutMode === item.id ? this.theme().inv : Color.Transparent)
            .shadow(this.segThumbShadow(this.layoutMode === item.id))
            .borderRadius(this.isPhone ? 7 : 8)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => this.setLayoutMode(item.id))
        }, (item: PeripheralLayoutOption) => `layout:${item.id}`)
      }
      .height(this.isPhone ? 30 : 32)
      .padding(2.5)
      .backgroundColor($r('app.color.dm_subtle'))
      .borderRadius(this.isPhone ? 9 : 10)
      .flexShrink(0)
      .alignItems(VerticalAlign.Center)

      if (this.isPhone) {
        Button({ type: ButtonType.Normal }) {
          StudioGlyph({
            name: 'settings',
            glyphSize: 15,
            color: this.tuningPanelExpanded ? $r('app.color.dm_accent') : $r('app.color.dm_ink_secondary')
          })
        }
        .width(30)
        .height(30)
        .backgroundColor(this.tuningPanelExpanded ? $r('app.color.dm_accent_soft') : $r('app.color.dm_surface'))
        .border({
          width: 0.8,
          color: this.tuningPanelExpanded ? $r('app.color.dm_accent_border') : $r('app.color.dm_hairline')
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
              color: this.tuningPanelExpanded ? $r('app.color.dm_accent') : $r('app.color.dm_ink_secondary')
            })
            Text('调校')
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.tuningPanelExpanded ? $r('app.color.dm_accent') : $r('app.color.dm_ink_secondary'))
          }
          .alignItems(VerticalAlign.Center)
        }
        .height(32)
        .padding({ left: 9, right: 10 })
        .backgroundColor(this.tuningPanelExpanded ? $r('app.color.dm_accent_soft') : $r('app.color.dm_surface'))
        .border({
          width: 0.8,
          color: this.tuningPanelExpanded ? $r('app.color.dm_accent_border') : $r('app.color.dm_hairline')
        })
        .borderRadius(10)
        .flexShrink(0)
        .accessibilityText('键鼠调校与键位设置')
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => this.toggleTuningPanel())
      }

      Button('切回副屏', { type: ButtonType.Normal })
        .height(this.isPhone ? 30 : 32)
        .padding({ left: this.isPhone ? 9.5 : 11, right: this.isPhone ? 9.5 : 11 })
        .fontSize(this.isPhone ? 11.5 : 12)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_accent_fg'))
        .backgroundColor($r('app.color.dm_accent'))
        .borderRadius(this.isPhone ? 9 : 10)
        .shadow({ radius: 8, color: '#382E7BFF', offsetX: 0, offsetY: 2 })
        .flexShrink(0)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => {
          this.emitSafetyReleaseAll();
          this.onSwitchToDisplay();
        })
    }
    .width('100%')
    .height(this.isPhone ? 38 : 44)
    .padding({ left: 4, right: 4 })
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private reconnectBanner() {
    Row({ space: 8 }) {
      Row()
        .width(7)
        .height(7)
        .borderRadius(3.5)
        .backgroundColor(this.reconnectState === 'failed' ? $r('app.color.dm_danger') : $r('app.color.dm_warning'))
        .flexShrink(0)
      Text(this.reconnectState === 'failed'
        ? '自动重连失败，请检查数据线或电脑端状态'
        : (this.reconnectAttempt > 0
          ? `连接已断开，正在自动重连（第 ${this.reconnectAttempt}/${this.reconnectMaxAttempts} 次）…`
          : '连接已断开，正在自动重连…'))
        .fontSize(this.isPhone ? 11 : 12)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.reconnectState === 'failed' ? $r('app.color.dm_danger') : $r('app.color.dm_warning'))
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
        .layoutWeight(1)

      Button(this.reconnectState === 'failed' ? '重新连接' : '立即重试', { type: ButtonType.Normal })
        .height(this.isPhone ? 24 : 26)
        .padding({ left: 10, right: 10 })
        .fontSize(this.isPhone ? 10.5 : 11.5)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_accent_fg'))
        .backgroundColor($r('app.color.dm_accent'))
        .borderRadius(7)
        .flexShrink(0)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .onClick(() => this.onRetryReconnect())

      Button('返回首页', { type: ButtonType.Normal })
        .height(this.isPhone ? 24 : 26)
        .padding({ left: 9, right: 9 })
        .fontSize(this.isPhone ? 10.5 : 11.5)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('app.color.dm_ink_secondary'))
        .backgroundColor($r('app.color.dm_subtle'))
        .border({ width: 0.7, color: $r('app.color.dm_hairline') })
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
    .backgroundColor(this.reconnectState === 'failed' ? $r('app.color.dm_danger_soft') : $r('app.color.dm_warning_soft'))
    .border({
      width: 0.8,
      color: this.reconnectState === 'failed' ? $r('app.color.dm_danger_border') : $r('app.color.dm_warning_border')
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

        if (this.layoutMode === 'keyboard' || (this.isPhone && this.layoutMode === 'split')) {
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
      .backgroundColor($r('app.color.dm_canvas'))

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
    }
    .width('100%')
    .height('100%')
  }
}
