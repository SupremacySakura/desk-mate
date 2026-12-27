import { curves } from '@kit.ArkUI';
import { lanTransportDisplayName } from '../deskmate/LanConnectionManager';
import {
  projectMomentum,
  REDUCE_MOTION_STORAGE_KEY,
  rubberbandOffset,
  uiSpringAnimateParam
} from '../deskmate/Motion';
import {
  ACCENT_PRESET_STORAGE_KEY,
  APPEARANCE_MODE_STORAGE_KEY,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  OinkPalette,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY
} from '../deskmate/ThemeTokens';
import { StudioGlyph } from './StudioGlyph';

const IDLE_DIM_DELAY_MS: number = 3500;
const IDLE_DIM_OPACITY: number = 0.36;

@Component
export struct DisplayHudOverlay {
  @Prop isPhone: boolean = false;
  @Prop isPortrait: boolean = false;
  @Prop isMirrorMode: boolean = false;
  @Prop hostSupportsMirrorDisplay: boolean = true;
  @Prop hostSupportsClipboardSync: boolean = false;
  @Prop displayKeyboardActive: boolean = false;
  @Prop penOnlyMode: boolean = false;
  @Prop micActive: boolean = false;
  @Prop micMuted: boolean = false;
  @Prop @Watch('onControlsExpandedChanged') controlsExpanded: boolean = false;
  @Prop @Watch('onBoundsChanged') showFps: boolean = false;
  @Prop rxFps: number = 0;
  @Prop fps: number = 0;
  @Prop bitrateMbps: number = 0;
  @Prop activeCodec: string = '';
  @Prop activePixelFormat: string = '';
  @Prop activeDynamicRange: number = 0;
  @Prop activeResolution: string = '';
  @Prop dropRatePct: number = 0;
  @Prop linkRttMs: number = -1;
  @Prop decodeAvgMs: number = -1;
  @Prop batteryLevel: number = -1;
  @Prop activeTransport: string = 'usb';
  @Prop lanRttMs: number = -1;
  @Prop lanLossPct: number = 0;
  @Prop @Watch('onBoundsChanged') padLeft: number = 14;
  @Prop @Watch('onBoundsChanged') padRight: number = 14;
  @Prop @Watch('onBoundsChanged') padTop: number = 10;
  @Prop @Watch('onBoundsChanged') padBottom: number = 10;
  @StorageProp(REDUCE_MOTION_STORAGE_KEY) private reduceMotion: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  onReturnHome: () => void = () => {};
  onSwitchToKeyboard: () => void = () => {};
  onToggleMirrorMode: () => void = () => {};
  onToggleOrientation: () => void = () => {};
  onTogglePenOnlyMode: () => void = () => {};
  onToggleShowFps: () => void = () => {};
  onToggleMicMute: () => void = () => {};
  onToggleControls: () => void = () => {};
  onToggleDisplayKeyboard: () => void = () => {};
  onSendClipboard: (result: PasteButtonOnClickResult) => void = () => {};

  @State private dockSide: 'left' | 'right' = 'left';
  @State private hudX: number = 14;
  @State private hudY: number = 10;
  @State private isDragging: boolean = false;
  @State private isIdleDimmed: boolean = false;

  private containerW: number = 0;
  private containerH: number = 0;
  private dragStartX: number = 14;
  private dragStartY: number = 10;
  private idleTimer: number = -1;
  private suppressClickUntilMs: number = 0;
  private positionInitialized: boolean = false;

  aboutToAppear(): void {
    this.hudX = this.padLeft;
    this.hudY = this.padTop;
    this.scheduleIdleDim();
  }

  aboutToDisappear(): void {
    this.cancelIdleTimer();
  }

  onControlsExpandedChanged(): void {
    if (this.controlsExpanded) {
      this.wakeFromIdle();
    } else {
      this.scheduleIdleDim();
    }
  }

  onBoundsChanged(): void {
    this.reclampDockedPosition();
  }

  private theme(): OinkPalette {
    return resolveOinkPalette(
      this.appearanceMode,
      this.systemDark,
      this.accentPreset,
      this.customAccentHex
    );
  }

  private isLanTransport(): boolean {
    return this.activeTransport.startsWith('lan');
  }

  private transportShortLabel(): string {
    if (this.activeTransport === 'lan_usb_ip_udp_fec' || this.activeTransport === 'usb_ip_udp_fec') {
      return 'USB-IP UDP';
    }
    if (this.activeTransport === 'lan_usb_ip_tcp' || this.activeTransport === 'usb_ip_tcp') {
      return 'USB-IP TCP';
    }
    if (this.activeTransport === 'lan_udp_fec') {
      return 'Wi-Fi UDP';
    }
    if (this.activeTransport === 'lan_tcp') {
      return 'Wi-Fi TCP';
    }
    if (this.activeTransport === 'lan_connecting') {
      return 'Wi-Fi 连接中';
    }
    return lanTransportDisplayName(this.activeTransport);
  }

  private effectiveRttMs(): number {
    return this.isLanTransport() && this.lanRttMs >= 0 ? this.lanRttMs : this.linkRttMs;
  }

  private effectiveLossPct(): number {
    return this.isLanTransport() ? Math.max(this.lanLossPct, this.dropRatePct) : this.dropRatePct;
  }

  private pillSize(): number {
    return this.isPhone ? 34 : 38;
  }

  private minYForSide(side: 'left' | 'right'): number {
    if (side === 'right' && this.showFps) {
      return this.padTop + (this.isPhone ? 52 : 58);
    }
    return this.padTop;
  }

  private maxY(): number {
    return Math.max(this.padTop, this.containerH - this.padBottom - this.pillSize());
  }

  private snapXForSide(side: 'left' | 'right'): number {
    if (side === 'left') {
      return this.padLeft;
    }
    return Math.max(this.padLeft, this.containerW - this.padRight - this.pillSize());
  }

  private reclampDockedPosition(): void {
    if (this.containerW <= 0 || this.containerH <= 0) {
      return;
    }
    if (!this.positionInitialized) {
      this.hudX = this.padLeft;
      this.hudY = this.padTop;
      this.positionInitialized = true;
      return;
    }
    if (this.isDragging) {
      return;
    }
    this.hudX = this.snapXForSide(this.dockSide);
    this.hudY = Math.min(this.maxY(), Math.max(this.minYForSide(this.dockSide), this.hudY));
  }

  private cancelIdleTimer(): void {
    if (this.idleTimer >= 0) {
      clearTimeout(this.idleTimer);
      this.idleTimer = -1;
    }
  }

  private wakeFromIdle(): void {
    this.cancelIdleTimer();
    if (this.isIdleDimmed) {
      this.isIdleDimmed = false;
    }
  }

  private scheduleIdleDim(): void {
    this.cancelIdleTimer();
    if (this.controlsExpanded || this.isDragging) {
      return;
    }
    this.idleTimer = setTimeout(() => {
      this.idleTimer = -1;
      if (!this.controlsExpanded && !this.isDragging) {
        this.isIdleDimmed = true;
      }
    }, IDLE_DIM_DELAY_MS);
  }

  private finishDrag(velocityX: number, velocityY: number): void {
    this.isDragging = false;
    this.suppressClickUntilMs = Date.now() + 180;
    if (this.containerW <= 0 || this.containerH <= 0) {
      this.scheduleIdleDim();
      return;
    }
    const projX: number = this.hudX + projectMomentum(velocityX);
    const projY: number = this.hudY + projectMomentum(velocityY);
    const nextSide: 'left' | 'right' =
      (projX + this.pillSize() * 0.5) >= (this.containerW * 0.5) ? 'right' : 'left';
    const targetX: number = this.snapXForSide(nextSide);
    const targetY: number = Math.min(
      this.maxY(),
      Math.max(this.minYForSide(nextSide), projY)
    );
    this.getUIContext().animateTo(uiSpringAnimateParam(this.reduceMotion, 0.34, 0.85), () => {
      this.dockSide = nextSide;
      this.hudX = targetX;
      this.hudY = targetY;
    });
    this.scheduleIdleDim();
  }

  private chevronRotationAngle(): number {
    if (this.dockSide === 'left') {
      return this.controlsExpanded ? 180 : 0;
    }
    return this.controlsExpanded ? 0 : 180;
  }

  private hudControlTransition(): TransitionEffect {
    if (this.reduceMotion) {
      return TransitionEffect.asymmetric(
        TransitionEffect.OPACITY.animation({ duration: 150, curve: Curve.EaseOut }),
        TransitionEffect.OPACITY.animation({ duration: 110, curve: Curve.EaseOut })
      );
    }
    const enterShiftX: number = this.dockSide === 'left' ? -8 : 8;
    const exitShiftX: number = this.dockSide === 'left' ? -6 : 6;
    const anchorX: string = this.dockSide === 'left' ? '0%' : '100%';
    return TransitionEffect.asymmetric(
      TransitionEffect.OPACITY
        .combine(TransitionEffect.translate({ x: enterShiftX }))
        .combine(TransitionEffect.scale({ x: 0.95, y: 0.95, centerX: anchorX, centerY: '50%' }))
        .animation({ curve: curves.springMotion(0.28, 1.0) }),
      TransitionEffect.OPACITY
        .combine(TransitionEffect.translate({ x: exitShiftX }))
        .combine(TransitionEffect.scale({ x: 0.96, y: 0.96, centerX: anchorX, centerY: '50%' }))
        .animation({ duration: 130, curve: Curve.EaseOut })
    );
  }

  @Builder
  private togglePillButton() {
    Button({ type: ButtonType.Normal }) {
      Stack({ alignContent: Alignment.Center }) {
        StudioGlyph({
          name: 'chevron-right',
          glyphSize: 18,
          color: '#F4F4F6'
        })
          .rotate({ angle: this.chevronRotationAngle() })

        if (this.penOnlyMode && !this.controlsExpanded) {
          Row() {
            StudioGlyph({
              name: 'edit',
              glyphSize: 9,
              color: this.theme().primary
            })
          }
          .position({ x: this.pillSize() - 13, y: this.pillSize() - 13 })
          .opacity(0.78)
          .hitTestBehavior(HitTestMode.None)
        }

        if (this.micActive && !this.controlsExpanded) {
          Row() {}
            .width(6)
            .height(6)
            .borderRadius(99)
            .backgroundColor(this.micMuted ? '#9CA3AF' : '#34D399')
            .position({ x: this.pillSize() - 10, y: 4 })
            .hitTestBehavior(HitTestMode.None)
        }
      }
      .width('100%')
      .height('100%')
    }
    .width(this.pillSize())
    .height(this.pillSize())
    .borderRadius(999)
    .backgroundColor('#B81B1A18')
    .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
      colorMode: ThemeColorMode.DARK,
      adaptiveColor: AdaptiveColor.DEFAULT,
      scale: 0.85
    })
    .border({ width: 0.8, color: '#29FFFFFF' })
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .accessibilityText(this.controlsExpanded ? '收起显示工具栏' : '展开显示工具栏')
    .onTouch((event: TouchEvent) => {
      if (event.type === TouchType.Down) {
        this.wakeFromIdle();
      }
    })
    .onClick(() => {
      if (Date.now() < this.suppressClickUntilMs) {
        return;
      }
      this.wakeFromIdle();
      this.onToggleControls();
    })
    .gesture(
      PanGesture({ fingers: 1, direction: PanDirection.All, distance: 6 })
        .onActionStart(() => {
          this.wakeFromIdle();
          if (this.controlsExpanded) {
            this.onToggleControls();
          }
          this.isDragging = true;
          this.dragStartX = this.hudX;
          this.dragStartY = this.hudY;
        })
        .onActionUpdate((event: GestureEvent) => {
          if (this.containerW <= 0 || this.containerH <= 0) {
            return;
          }
          const maxX: number = Math.max(this.padLeft, this.containerW - this.padRight - this.pillSize());
          const maxY: number = this.maxY();
          const rawX: number = this.dragStartX + event.offsetX;
          const rawY: number = this.dragStartY + event.offsetY;
          if (rawX < this.padLeft) {
            this.hudX = this.padLeft + rubberbandOffset(rawX - this.padLeft, 90, 0.45);
          } else if (rawX > maxX) {
            this.hudX = maxX + rubberbandOffset(rawX - maxX, 90, 0.45);
          } else {
            this.hudX = rawX;
          }
          if (rawY < this.padTop) {
            this.hudY = this.padTop + rubberbandOffset(rawY - this.padTop, 90, 0.45);
          } else if (rawY > maxY) {
            this.hudY = maxY + rubberbandOffset(rawY - maxY, 90, 0.45);
          } else {
            this.hudY = rawY;
          }
        })
        .onActionEnd((event: GestureEvent) => {
          this.finishDrag(event.velocityX, event.velocityY);
        })
        .onActionCancel(() => {
          this.finishDrag(0, 0);
        })
    )
  }

  @Builder
  private penOnlyPillButton() {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 4 }) {
        StudioGlyph({
          name: 'edit',
          glyphSize: 15,
          color: this.penOnlyMode ? this.theme().onPrimary : '#F4F4F6'
        })
        Text('仅笔防误触')
          .fontSize(this.isPhone ? 12 : 12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.penOnlyMode ? this.theme().onPrimary : '#F4F4F6')
      }
      .alignItems(VerticalAlign.Center)
    }
    .height(this.pillSize())
    .padding({ left: this.isPhone ? 11 : 13, right: this.isPhone ? 11 : 13 })
    .backgroundColor(this.penOnlyMode ? this.theme().primary : '#B81B1A18')
    .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
      colorMode: ThemeColorMode.DARK,
      adaptiveColor: AdaptiveColor.DEFAULT,
      scale: 0.85
    })
    .border({ width: 0.8, color: this.penOnlyMode ? this.theme().primary : '#29FFFFFF' })
    .borderRadius(999)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .transition(this.hudControlTransition())
    .accessibilityText(this.penOnlyMode ? '关闭仅笔防误触' : '开启仅笔防误触')
    .onClick(() => {
      this.wakeFromIdle();
      this.onTogglePenOnlyMode();
    })
  }

  @Builder
  private telemetryPillButton() {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 4 }) {
        StudioGlyph({
          name: 'performance',
          glyphSize: 15,
          color: this.showFps ? this.theme().primary : '#F4F4F6'
        })
        Text(this.showFps ? '隐藏性能' : '性能显示')
          .fontSize(this.isPhone ? 12 : 12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor('#F4F4F6')
      }
      .alignItems(VerticalAlign.Center)
    }
    .height(this.pillSize())
    .padding({ left: this.isPhone ? 11 : 13, right: this.isPhone ? 11 : 13 })
    .backgroundColor(this.showFps ? this.theme().primarySoft : '#B81B1A18')
    .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
      colorMode: ThemeColorMode.DARK,
      adaptiveColor: AdaptiveColor.DEFAULT,
      scale: 0.85
    })
    .border({ width: 0.8, color: this.showFps ? this.theme().primary : '#29FFFFFF' })
    .borderRadius(999)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .transition(this.hudControlTransition())
    .accessibilityText(this.showFps ? '隐藏性能显示' : '开启性能显示')
    .onClick(() => {
      this.wakeFromIdle();
      this.onToggleShowFps();
    })
  }

  @Builder
  private micPillButton() {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 5 }) {
        Row() {}
          .width(6)
          .height(6)
          .borderRadius(99)
          .backgroundColor(this.micMuted ? '#9CA3AF' : '#34D399')
        Text(this.micMuted ? '已静音' : '收音中')
          .fontSize(this.isPhone ? 12 : 12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.micMuted ? '#D1D5DB' : '#D1FAE5')
      }
      .alignItems(VerticalAlign.Center)
    }
    .height(this.pillSize())
    .padding({ left: this.isPhone ? 11 : 13, right: this.isPhone ? 11 : 13 })
    .backgroundColor(this.micMuted ? '#B81B1A18' : '#BF0D2B22')
    .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
      colorMode: ThemeColorMode.DARK,
      adaptiveColor: AdaptiveColor.DEFAULT,
      scale: 0.85
    })
    .border({ width: 0.8, color: this.micMuted ? '#29FFFFFF' : '#7034D399' })
    .borderRadius(999)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .transition(this.hudControlTransition())
    .accessibilityText(this.micMuted ? '取消麦克风静音' : '静音麦克风')
    .onClick(() => {
      this.wakeFromIdle();
      this.onToggleMicMute();
    })
  }

  @Builder
  private homePillButton() {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 4 }) {
        StudioGlyph({
          name: 'back',
          glyphSize: 18,
          color: '#F4F4F6'
        })
        Text('返回主页')
          .fontSize(this.isPhone ? 12 : 12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor('#F4F4F6')
      }
      .alignItems(VerticalAlign.Center)
    }
    .height(this.pillSize())
    .padding({ left: this.isPhone ? 12 : 14, right: this.isPhone ? 12 : 14 })
    .backgroundColor('#B81B1A18')
    .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
      colorMode: ThemeColorMode.DARK,
      adaptiveColor: AdaptiveColor.DEFAULT,
      scale: 0.85
    })
    .border({ width: 0.8, color: '#29FFFFFF' })
    .borderRadius(999)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .transition(this.hudControlTransition())
    .accessibilityText('返回主页')
    .onClick(() => {
      this.wakeFromIdle();
      this.onReturnHome();
    })
  }

  @Builder
  private displayKeyboardPillButton() {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 4 }) {
        StudioGlyph({
          name: 'keyboard',
          glyphSize: 15,
          color: this.displayKeyboardActive ? this.theme().onPrimary : '#F4F4F6'
        })
        Text('键盘')
          .fontSize(this.isPhone ? 12 : 12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.displayKeyboardActive ? this.theme().onPrimary : '#F4F4F6')
      }
      .alignItems(VerticalAlign.Center)
    }
    .height(this.pillSize())
    .padding({ left: this.isPhone ? 11 : 13, right: this.isPhone ? 11 : 13 })
    .backgroundColor(this.displayKeyboardActive ? this.theme().primary : '#B81B1A18')
    .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
      colorMode: ThemeColorMode.DARK,
      adaptiveColor: AdaptiveColor.DEFAULT,
      scale: 0.85
    })
    .border({ width: 0.8, color: this.displayKeyboardActive ? this.theme().primary : '#29FFFFFF' })
    .borderRadius(999)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .transition(this.hudControlTransition())
    .accessibilityText(this.displayKeyboardActive ? '收起悬浮键盘' : '展开悬浮键盘')
    .onClick(() => {
      this.wakeFromIdle();
      this.onToggleDisplayKeyboard();
    })
  }

  @Builder
  private keyboardPillButton() {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 4 }) {
        StudioGlyph({
          name: 'touch',
          glyphSize: 16,
          color: '#F4F4F6'
        })
        Text('触控板')
          .fontSize(this.isPhone ? 12 : 12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor('#F4F4F6')
      }
      .alignItems(VerticalAlign.Center)
    }
    .height(this.pillSize())
    .padding({ left: this.isPhone ? 11 : 13, right: this.isPhone ? 11 : 13 })
    .backgroundColor('#B81B1A18')
    .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
      colorMode: ThemeColorMode.DARK,
      adaptiveColor: AdaptiveColor.DEFAULT,
      scale: 0.85
    })
    .border({ width: 0.8, color: '#29FFFFFF' })
    .borderRadius(999)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .transition(this.hudControlTransition())
    .accessibilityText('切换为键盘与触控板')
    .onClick(() => {
      this.wakeFromIdle();
      this.onSwitchToKeyboard();
    })
  }

  @Builder
  private orientationPillButton() {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 4 }) {
        StudioGlyph({
          name: 'refresh',
          glyphSize: 15,
          color: '#F4F4F6'
        })
        Text(this.isPortrait ? '横屏' : '竖屏')
          .fontSize(this.isPhone ? 12 : 12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor('#F4F4F6')
      }
      .alignItems(VerticalAlign.Center)
    }
    .height(this.pillSize())
    .padding({ left: this.isPhone ? 11 : 13, right: this.isPhone ? 11 : 13 })
    .backgroundColor('#B81B1A18')
    .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
      colorMode: ThemeColorMode.DARK,
      adaptiveColor: AdaptiveColor.DEFAULT,
      scale: 0.85
    })
    .border({ width: 0.8, color: '#29FFFFFF' })
    .borderRadius(999)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .transition(this.hudControlTransition())
    .accessibilityText(this.isPortrait ? '切换为横屏副屏' : '切换为竖屏副屏')
    .onClick(() => {
      this.wakeFromIdle();
      this.onToggleOrientation();
    })
  }

  @Builder
  private mirrorPillButton() {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 4 }) {
        StudioGlyph({
          name: 'display',
          glyphSize: 15,
          color: this.isMirrorMode ? this.theme().primary : '#F4F4F6'
        })
        Text(this.isMirrorMode ? '扩展' : '镜像')
          .fontSize(this.isPhone ? 12 : 12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor('#F4F4F6')
      }
      .alignItems(VerticalAlign.Center)
    }
    .height(this.pillSize())
    .padding({ left: this.isPhone ? 11 : 13, right: this.isPhone ? 11 : 13 })
    .backgroundColor(this.isMirrorMode ? this.theme().primarySoft : '#B81B1A18')
    .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
      colorMode: ThemeColorMode.DARK,
      adaptiveColor: AdaptiveColor.DEFAULT,
      scale: 0.85
    })
    .border({ width: 0.8, color: this.isMirrorMode ? this.theme().primary : '#29FFFFFF' })
    .borderRadius(999)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .transition(this.hudControlTransition())
    .accessibilityText(this.isMirrorMode ? '切换为扩展副屏' : '切换为镜像主屏')
    .onClick(() => {
      this.wakeFromIdle();
      this.onToggleMirrorMode();
    })
  }

  @Builder
  private clipboardPillButton() {
    PasteButton({
      icon: PasteIconStyle.LINES,
      buttonType: ButtonType.Capsule
    })
      .iconSize(16)
      .iconColor('#F4F4F6')
      .backgroundColor('#D91B1A18')
      .borderWidth(0.8)
      .borderColor('#29FFFFFF')
      .height(this.pillSize())
      .padding({
        left: this.isPhone ? 11 : 13,
        right: this.isPhone ? 11 : 13,
        top: 6,
        bottom: 6
      })
      .onClick((_event: ClickEvent, result: PasteButtonOnClickResult) => {
        this.wakeFromIdle();
        this.onSendClipboard(result);
      })
  }

  @Builder
  private telemetryCapsule() {
    Column({ space: this.isPhone ? 3 : 4 }) {
      Row({ space: this.isPhone ? 6 : 9 }) {
        Row()
          .width(6)
          .height(6)
          .borderRadius(3)
          .backgroundColor(this.theme().primary)
        if (this.isLanTransport()) {
          Text(this.transportShortLabel())
            .fontSize(this.isPhone ? 10 : 11)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().primary)
          Divider().vertical(true).height(11).color('#26FFFFFF')
        }
        Row({ space: 3 }) {
          Text(`Rx ${this.rxFps} / Rd ${this.fps}`)
            .fontSize(this.isPhone ? 11 : 12.5)
            .fontWeight(FontWeight.Bold)
            .fontColor('#F4F4F6')
            .fontFeature('"tnum" 1')
          Text('FPS')
            .fontSize(this.isPhone ? 9.5 : 10.5)
            .fontColor('#9E9B95')
        }
        Divider().vertical(true).height(11).color('#26FFFFFF')
        Row({ space: 3 }) {
          Text(`${this.bitrateMbps.toFixed(1)}`)
            .fontSize(this.isPhone ? 11 : 12.5)
            .fontWeight(FontWeight.Bold)
            .fontColor('#F4F4F6')
            .fontFeature('"tnum" 1')
          Text('Mbps')
            .fontSize(this.isPhone ? 9.5 : 10.5)
            .fontColor('#9E9B95')
        }
        Divider().vertical(true).height(11).color('#26FFFFFF')
        Text(this.activeCodec.length > 0
          ? (this.activePixelFormat === 'p010'
            ? (this.activeDynamicRange === 2 ? `${this.activeCodec} 10-bit HDR` : `${this.activeCodec} 10-bit`)
            : this.activeCodec)
          : '--')
          .fontSize(this.isPhone ? 10.5 : 11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor('#F4F4F6')
        if (this.activeResolution.length > 0) {
          Divider().vertical(true).height(11).color('#26FFFFFF')
          Text(this.activeResolution)
            .fontSize(this.isPhone ? 10.5 : 11.5)
            .fontColor('#9E9B95')
            .fontFeature('"tnum" 1')
        }
      }
      Row({ space: this.isPhone ? 6 : 9 }) {
        Text(this.isLanTransport()
          ? `丢包 ${this.effectiveLossPct().toFixed(2)}%`
          : `丢帧 ${this.dropRatePct.toFixed(2)}%`)
          .fontSize(this.isPhone ? 10 : 11)
          .fontColor(this.effectiveLossPct() > 0 ? '#F8717D' : '#AEACA8')
          .fontFeature('"tnum" 1')
        Divider().vertical(true).height(10).color('#26FFFFFF')
        Text(this.isLanTransport()
          ? `RTT ${this.effectiveRttMs() >= 0 ? this.effectiveRttMs().toFixed(1) + ' ms' : '--'}`
          : `链路 ${this.linkRttMs >= 0 ? this.linkRttMs.toFixed(1) + ' ms' : '--'}`)
          .fontSize(this.isPhone ? 10 : 11)
          .fontColor('#AEACA8')
          .fontFeature('"tnum" 1')
        Divider().vertical(true).height(10).color('#26FFFFFF')
        Text(`解码 ${this.decodeAvgMs >= 0 ? this.decodeAvgMs.toFixed(2) + ' ms' : '--'}`)
          .fontSize(this.isPhone ? 10 : 11)
          .fontColor('#AEACA8')
          .fontFeature('"tnum" 1')
        if (this.batteryLevel >= 0) {
          Divider().vertical(true).height(10).color('#26FFFFFF')
          Text(`电量 ${this.batteryLevel}%`)
            .fontSize(this.isPhone ? 10 : 11)
            .fontColor('#AEACA8')
            .fontFeature('"tnum" 1')
        }
      }
    }
    .alignItems(HorizontalAlign.End)
    .padding({
      left: this.isPhone ? 10 : 14,
      right: this.isPhone ? 10 : 14,
      top: this.isPhone ? 6 : 7,
      bottom: this.isPhone ? 6 : 7
    })
    .backgroundColor('#B81B1A18')
    .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
      colorMode: ThemeColorMode.DARK,
      adaptiveColor: AdaptiveColor.DEFAULT,
      scale: 0.85
    })
    .borderRadius(16)
    .border({ width: 0.8, color: '#29FFFFFF' })
    .hitTestBehavior(HitTestMode.None)
  }

  build() {
    Stack({ alignContent: Alignment.TopStart }) {
      if (this.showFps) {
        Row() {
          this.telemetryCapsule()
        }
        .width('100%')
        .justifyContent(FlexAlign.End)
        .padding({
          top: this.padTop,
          right: this.padRight
        })
        .hitTestBehavior(HitTestMode.None)
      }

      Row({ space: 8 }) {
        if (this.dockSide === 'left') {
          this.togglePillButton()
          if (this.controlsExpanded) {
            this.homePillButton()
            if (this.hostSupportsMirrorDisplay) {
              this.mirrorPillButton()
            }
            if (!this.isMirrorMode) {
              this.orientationPillButton()
            }
            this.keyboardPillButton()
            this.displayKeyboardPillButton()
            this.telemetryPillButton()
            this.penOnlyPillButton()
            if (this.micActive) {
              this.micPillButton()
            }
            if (this.hostSupportsClipboardSync) {
              this.clipboardPillButton()
            }
          }
        } else {
          if (this.controlsExpanded) {
            if (this.hostSupportsClipboardSync) {
              this.clipboardPillButton()
            }
            if (this.micActive) {
              this.micPillButton()
            }
            this.penOnlyPillButton()
            this.telemetryPillButton()
            this.displayKeyboardPillButton()
            this.keyboardPillButton()
            if (!this.isMirrorMode) {
              this.orientationPillButton()
            }
            if (this.hostSupportsMirrorDisplay) {
              this.mirrorPillButton()
            }
            this.homePillButton()
          }
          this.togglePillButton()
        }
      }
      .alignItems(VerticalAlign.Center)
      .position({
        x: this.dockSide === 'right' ? (this.hudX + this.pillSize()) : this.hudX,
        y: this.hudY
      })
      .markAnchor({ x: this.dockSide === 'right' ? '100%' : '0%', y: 0 })
      .opacity(this.controlsExpanded || this.isDragging || !this.isIdleDimmed ? 1.0 : IDLE_DIM_OPACITY)
      .animation({ duration: this.controlsExpanded ? 0 : (this.isIdleDimmed ? 420 : 140), curve: Curve.EaseOut })
    }
    .width('100%')
    .height('100%')
    .hitTestBehavior(HitTestMode.None)
    .zIndex(10)
    .onAreaChange((_oldArea: Area, newArea: Area) => {
      const w: number = Number(newArea.width);
      const h: number = Number(newArea.height);
      if (Number.isFinite(w) && w > 0) {
        this.containerW = w;
      }
      if (Number.isFinite(h) && h > 0) {
        this.containerH = h;
      }
      this.reclampDockedPosition();
    })
  }
}
