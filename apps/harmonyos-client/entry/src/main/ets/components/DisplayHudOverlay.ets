import { curves } from '@kit.ArkUI';
import { lanTransportDisplayName } from '../deskmate/LanConnectionManager';
import {
  DEFAULT_HUD_PRIMARY_ACTIONS,
  findHudActionSpec,
  HudActionId,
  HudActionSpec,
  HudConfigController,
  HudMandatoryBadge,
  resolveMandatoryHudBadges
} from '../deskmate/MobileWorkspaceModel';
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
  SYSTEM_DARK_MODE_STORAGE_KEY,
  USER_REDUCE_MOTION_STORAGE_KEY
} from '../deskmate/ThemeTokens';
import { StudioGlyph } from './StudioGlyph';

const IDLE_DIM_DELAY_MS: number = 3500;
const IDLE_DIM_OPACITY: number = 0.36;

const CUSTOMIZABLE_HUD_ACTIONS: Array<HudActionId> = [
  HudActionId.BACK,
  HudActionId.WORK_MODE,
  HudActionId.ROTATE,
  HudActionId.FLOATING_KEYBOARD,
  HudActionId.QUALITY,
  HudActionId.PALM_REJECTION,
  HudActionId.AUDIO_OUTPUT,
  HudActionId.MIC_CONTROL,
  HudActionId.PERF_OVERLAY,
  HudActionId.DIAGNOSTICS,
  HudActionId.RECONNECT
];

@Component
export struct DisplayHudOverlay {
  @Prop isPhone: boolean = false;
  @Prop isPortrait: boolean = false;
  @Prop isMirrorMode: boolean = false;
  @Prop hostSupportsMirrorDisplay: boolean = true;
  @Prop hostSupportsClipboardSync: boolean = false;
  @Prop displayKeyboardActive: boolean = false;
  @Prop penOnlyMode: boolean = false;
  @Prop penActive: boolean = false;
  @Prop micActive: boolean = false;
  @Prop micMuted: boolean = false;
  @Prop audioPlaybackEnabled: boolean = true;
  @Prop streamQualityPreset: number = 0;
  @Prop faultPresent: boolean = false;
  @Prop faultMessage: string = '';
  @Prop @Watch('onHudConfigJsonChanged') hudPrimaryActionsJson: string = '';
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
  @StorageProp(USER_REDUCE_MOTION_STORAGE_KEY) private userReduceMotion: boolean = false;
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
  onToggleAudioPlayback: () => void = () => {};
  onToggleQualityPreset: () => void = () => {};
  onOpenDiagnostics: () => void = () => {};
  onOpenSettings: () => void = () => {};
  onReconnectSession: () => void = () => {};
  onDisconnectSession: () => void = () => {};
  onHudPrimaryActionsChanged: (json: string) => void = () => {};

  @State private dockSide: 'left' | 'right' = 'left';
  @State private hudX: number = 14;
  @State private hudY: number = 10;
  @State private isDragging: boolean = false;
  @State private isIdleDimmed: boolean = false;
  @State private modeMenuOpen: boolean = false;
  @State private moreDrawerOpen: boolean = false;
  @State private customizeOpen: boolean = false;
  @State private primaryActions: Array<HudActionId> = DEFAULT_HUD_PRIMARY_ACTIONS.slice();

  @State private containerW: number = 0;
  @State private containerH: number = 0;
  private dragStartX: number = 14;
  private dragStartY: number = 10;
  private idleTimer: number = -1;
  private suppressClickUntilMs: number = 0;
  private positionInitialized: boolean = false;
  private hudController: HudConfigController = new HudConfigController();

  aboutToAppear(): void {
    this.hudX = this.padLeft;
    this.hudY = this.padTop;
    this.syncHudController();
    this.scheduleIdleDim();
  }

  aboutToDisappear(): void {
    this.cancelIdleTimer();
  }

  onHudConfigJsonChanged(): void {
    this.syncHudController();
  }

  private syncHudController(): void {
    this.hudController = HudConfigController.deserialize(this.hudPrimaryActionsJson);
    this.primaryActions = this.hudController.getPrimaryActions();
  }

  onControlsExpandedChanged(): void {
    if (this.controlsExpanded) {
      this.wakeFromIdle();
    } else {
      this.modeMenuOpen = false;
      this.moreDrawerOpen = false;
      this.customizeOpen = false;
      this.scheduleIdleDim();
    }
  }

  onBoundsChanged(): void {
    this.reclampDockedPosition();
  }

  private effectiveReduceMotion(): boolean {
    return this.reduceMotion || this.userReduceMotion;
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
    return this.activeTransport.startsWith('lan') || this.activeTransport.startsWith('usb_ip');
  }

  private transportShortLabel(): string {
    if (this.activeTransport === 'lan_usb_ip_udp_fec' || this.activeTransport === 'usb_ip_udp_fec') {
      return 'USB-IP UDP';
    }
    if (this.activeTransport === 'lan_usb_ip_tcp' || this.activeTransport === 'usb_ip_tcp') {
      return 'USB-IP TCP';
    }
    if (this.activeTransport === 'lan_usb_ip' || this.activeTransport === 'usb_ip') {
      return 'USB-IP';
    }
    if (this.activeTransport === 'lan_udp_fec') {
      return 'Wi-Fi UDP';
    }
    if (this.activeTransport === 'lan_tcp') {
      return 'Wi-Fi TCP';
    }
    if (this.activeTransport === 'lan') {
      return 'Wi-Fi';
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

  private drawerMaxHeight(): number {
    if (this.containerH <= 0) {
      return this.isPhone ? 240 : 420;
    }
    const bottomSafe: number = Math.max(this.padBottom, 12);
    const available: number = this.containerH - this.hudY - this.pillSize() - 8 - bottomSafe - 8;
    return Math.max(120, Math.floor(available));
  }

  private ensureDrawerFitsVertically(minDesiredHeight: number): void {
    if (this.containerH <= 0) {
      return;
    }
    const topLimit: number = this.minYForSide(this.dockSide);
    if (this.hudY <= topLimit) {
      return;
    }
    const bottomSafe: number = Math.max(this.padBottom, 12);
    const available: number = this.containerH - this.hudY - this.pillSize() - 8 - bottomSafe - 8;
    if (available < minDesiredHeight) {
      const targetY: number = Math.max(topLimit, Math.min(this.hudY, this.containerH - minDesiredHeight - this.pillSize() - 16 - bottomSafe));
      if (this.effectiveReduceMotion()) {
        this.hudY = targetY;
      } else {
        this.getUIContext().animateTo(uiSpringAnimateParam(false, 0.28, 0.95), () => {
          this.hudY = targetY;
        });
      }
    }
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
    if (this.controlsExpanded || this.isDragging || this.micActive || this.faultPresent) {
      return;
    }
    this.idleTimer = setTimeout(() => {
      this.idleTimer = -1;
      if (!this.controlsExpanded && !this.isDragging && !this.micActive && !this.faultPresent) {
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
    this.getUIContext().animateTo(uiSpringAnimateParam(this.effectiveReduceMotion(), 0.34, 0.85), () => {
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
    if (this.effectiveReduceMotion()) {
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

  private mandatoryBadges(): Array<HudMandatoryBadge> {
    // inputShareActive is always false on HarmonyOS (excluded per H1 hardware test).
    return resolveMandatoryHudBadges({
      micActive: this.micActive,
      micMuted: this.micMuted,
      inputShareActive: false,
      penActive: this.penActive,
      palmRejectionEnabled: this.penOnlyMode,
      faultPresent: this.faultPresent,
      faultMessage: this.faultMessage
    });
  }

  private shortLabelForAction(id: HudActionId): string {
    if (id === HudActionId.BACK) {
      return '返回';
    }
    if (id === HudActionId.WORK_MODE) {
      return '模式';
    }
    if (id === HudActionId.ROTATE) {
      return this.isPortrait ? '横屏' : '旋转';
    }
    if (id === HudActionId.FLOATING_KEYBOARD) {
      return '悬浮键盘';
    }
    if (id === HudActionId.MORE) {
      return '更多';
    }
    if (id === HudActionId.QUALITY) {
      return this.streamQualityPreset === 1 ? '文字清晰' : '标准画质';
    }
    if (id === HudActionId.PALM_REJECTION) {
      return '仅笔防误触';
    }
    if (id === HudActionId.AUDIO_OUTPUT) {
      return this.audioPlaybackEnabled ? '音频开' : '音频关';
    }
    if (id === HudActionId.MIC_CONTROL) {
      return this.micMuted ? '已静音' : '麦克风';
    }
    if (id === HudActionId.PERF_OVERLAY) {
      return this.showFps ? '性能开' : '性能关';
    }
    if (id === HudActionId.DIAGNOSTICS) {
      return '诊断';
    }
    if (id === HudActionId.RECONNECT) {
      return '重连';
    }
    const spec: HudActionSpec | undefined = findHudActionSpec(id);
    return spec !== undefined ? spec.label : '';
  }

  private glyphForAction(id: HudActionId): string {
    if (id === HudActionId.BACK) {
      return 'back';
    }
    if (id === HudActionId.WORK_MODE) {
      return 'display';
    }
    if (id === HudActionId.ROTATE) {
      return 'refresh';
    }
    if (id === HudActionId.FLOATING_KEYBOARD) {
      return 'keyboard';
    }
    if (id === HudActionId.MORE) {
      return 'more';
    }
    if (id === HudActionId.QUALITY) {
      return 'video';
    }
    if (id === HudActionId.PALM_REJECTION) {
      return 'edit';
    }
    if (id === HudActionId.AUDIO_OUTPUT) {
      return this.audioPlaybackEnabled ? 'audio' : 'audio-off';
    }
    if (id === HudActionId.MIC_CONTROL) {
      return 'audio-low';
    }
    if (id === HudActionId.PERF_OVERLAY) {
      return 'performance';
    }
    if (id === HudActionId.DIAGNOSTICS) {
      return 'diagnostics';
    }
    if (id === HudActionId.RECONNECT) {
      return 'reconnect';
    }
    return 'info';
  }

  private isActionHighlighted(id: HudActionId): boolean {
    if (id === HudActionId.WORK_MODE) {
      return this.modeMenuOpen;
    }
    if (id === HudActionId.FLOATING_KEYBOARD) {
      return this.displayKeyboardActive;
    }
    if (id === HudActionId.MORE) {
      return this.moreDrawerOpen;
    }
    if (id === HudActionId.PALM_REJECTION) {
      return this.penOnlyMode;
    }
    if (id === HudActionId.PERF_OVERLAY) {
      return this.showFps;
    }
    if (id === HudActionId.MIC_CONTROL) {
      return this.micActive && !this.micMuted;
    }
    return false;
  }

  private triggerHudAction(id: HudActionId): void {
    this.wakeFromIdle();
    if (id === HudActionId.BACK) {
      this.modeMenuOpen = false;
      this.moreDrawerOpen = false;
      this.onReturnHome();
      return;
    }
    if (id === HudActionId.WORK_MODE) {
      this.moreDrawerOpen = false;
      this.customizeOpen = false;
      this.modeMenuOpen = !this.modeMenuOpen;
      if (this.modeMenuOpen) {
        this.ensureDrawerFitsVertically(this.isPhone ? 220 : 260);
      }
      return;
    }
    if (id === HudActionId.ROTATE) {
      if (!this.isMirrorMode) {
        this.onToggleOrientation();
      }
      return;
    }
    if (id === HudActionId.FLOATING_KEYBOARD) {
      this.modeMenuOpen = false;
      this.moreDrawerOpen = false;
      this.onToggleDisplayKeyboard();
      return;
    }
    if (id === HudActionId.MORE) {
      this.modeMenuOpen = false;
      this.moreDrawerOpen = !this.moreDrawerOpen;
      if (this.moreDrawerOpen) {
        this.ensureDrawerFitsVertically(this.isPhone ? 280 : 380);
      } else {
        this.customizeOpen = false;
      }
      return;
    }
    if (id === HudActionId.QUALITY) {
      this.onToggleQualityPreset();
      return;
    }
    if (id === HudActionId.PALM_REJECTION) {
      this.onTogglePenOnlyMode();
      return;
    }
    if (id === HudActionId.AUDIO_OUTPUT) {
      this.onToggleAudioPlayback();
      return;
    }
    if (id === HudActionId.MIC_CONTROL) {
      this.onToggleMicMute();
      return;
    }
    if (id === HudActionId.PERF_OVERLAY) {
      this.onToggleShowFps();
      return;
    }
    if (id === HudActionId.DIAGNOSTICS) {
      this.onOpenDiagnostics();
      return;
    }
    if (id === HudActionId.RECONNECT) {
      this.onReconnectSession();
    }
  }

  private togglePrimaryActionCustomization(id: HudActionId): void {
    if (id === HudActionId.MORE) {
      return;
    }
    const next: Array<HudActionId> = this.primaryActions.slice();
    const existingIdx: number = next.indexOf(id);
    if (existingIdx >= 0) {
      next.splice(existingIdx, 1);
    } else {
      const moreIdx: number = next.indexOf(HudActionId.MORE);
      if (next.length >= 5) {
        // Keep MORE locked and replace the last non-MORE slot.
        for (let i: number = next.length - 1; i >= 0; i--) {
          if (next[i] !== HudActionId.MORE) {
            next.splice(i, 1);
            break;
          }
        }
      }
      if (moreIdx >= 0 && next.indexOf(HudActionId.MORE) >= 0) {
        next.splice(next.indexOf(HudActionId.MORE), 0, id);
      } else {
        next.push(id);
      }
    }
    this.hudController.setPrimaryActions(next);
    this.primaryActions = this.hudController.getPrimaryActions();
    this.onHudPrimaryActionsChanged(this.hudController.serialize());
  }

  private resetHudPrimaryDefaults(): void {
    this.hudController.resetDefaults();
    this.primaryActions = this.hudController.getPrimaryActions();
    this.onHudPrimaryActionsChanged(this.hudController.serialize());
  }

  private handleMandatoryBadgeTap(badge: HudMandatoryBadge): void {
    this.wakeFromIdle();
    if (badge.actionId === HudActionId.MIC_CONTROL) {
      this.onToggleMicMute();
    } else if (badge.actionId === HudActionId.PALM_REJECTION) {
      this.onTogglePenOnlyMode();
    } else if (badge.actionId === HudActionId.RECONNECT) {
      this.onReconnectSession();
    }
  }

  private orderedPrimaryActions(): Array<HudActionId> {
    if (this.dockSide === 'right') {
      return this.primaryActions.slice().reverse();
    }
    return this.primaryActions;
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
  private primaryActionPill(id: HudActionId) {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 4 }) {
        StudioGlyph({
          name: this.glyphForAction(id),
          glyphSize: 15,
          color: this.isActionHighlighted(id) ? this.theme().onPrimary : '#F4F4F6'
        })
        Text(this.shortLabelForAction(id))
          .fontSize(this.isPhone ? 11.5 : 12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.isActionHighlighted(id) ? this.theme().onPrimary : '#F4F4F6')
          .maxLines(1)
      }
      .alignItems(VerticalAlign.Center)
    }
    .height(this.pillSize())
    .padding({ left: this.isPhone ? 10 : 12, right: this.isPhone ? 10 : 12 })
    .backgroundColor(this.isActionHighlighted(id) ? this.theme().primary : '#B81B1A18')
    .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
      colorMode: ThemeColorMode.DARK,
      adaptiveColor: AdaptiveColor.DEFAULT,
      scale: 0.85
    })
    .border({ width: 0.8, color: this.isActionHighlighted(id) ? this.theme().primary : '#29FFFFFF' })
    .borderRadius(999)
    .enabled(!(id === HudActionId.ROTATE && this.isMirrorMode))
    .opacity(id === HudActionId.ROTATE && this.isMirrorMode ? 0.45 : 1.0)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .transition(this.hudControlTransition())
    .accessibilityText(this.shortLabelForAction(id))
    .onClick(() => this.triggerHudAction(id))
  }

  @Builder
  private mandatorySafetyBadgePill(badge: HudMandatoryBadge) {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 5 }) {
        Row() {}
          .width(6)
          .height(6)
          .borderRadius(99)
          .backgroundColor(badge.urgent ? '#F87171' : (badge.id === 'mic_status' && !this.micMuted ? '#34D399' : '#FBBF24'))
        Text(badge.label)
          .fontSize(this.isPhone ? 11 : 12)
          .fontWeight(FontWeight.Medium)
          .fontColor(badge.urgent ? '#FEE2E2' : '#F4F4F6')
          .maxLines(1)
      }
      .alignItems(VerticalAlign.Center)
    }
    .height(this.pillSize())
    .padding({ left: 10, right: 11 })
    .backgroundColor(badge.urgent ? '#D9451A1A' : (badge.id === 'mic_status' && !this.micMuted ? '#BF0D2B22' : '#CC1B1A18'))
    .backgroundBlurStyle(BlurStyle.BACKGROUND_THIN, {
      colorMode: ThemeColorMode.DARK,
      adaptiveColor: AdaptiveColor.DEFAULT,
      scale: 0.85
    })
    .border({
      width: 0.8,
      color: badge.urgent ? '#80F87171' : (badge.id === 'mic_status' && !this.micMuted ? '#7034D399' : '#33FFFFFF')
    })
    .borderRadius(999)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .onClick(() => this.handleMandatoryBadgeTap(badge))
  }

  @Builder
  private workModeSwitcherPanel() {
    Scroll() {
      Column({ space: 8 }) {
        Text('切换工作模式')
          .fontSize(12)
          .fontWeight(FontWeight.Bold)
          .fontColor('#F4F4F6')
          .width('100%')

        if (this.hostSupportsMirrorDisplay) {
          Button({ type: ButtonType.Normal }) {
            Row({ space: 8 }) {
              StudioGlyph({
                name: this.isMirrorMode ? 'extend-mode' : 'mirror-mode',
                glyphSize: 15,
                color: '#F4F4F6'
              })
              Column({ space: 1 }) {
                Text(this.isMirrorMode ? '切到扩展副屏' : '切到镜像主屏')
                  .fontSize(12.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor('#F4F4F6')
                Text('保留实时视频画面')
                  .fontSize(10.5)
                  .fontColor('#9E9B95')
              }
              .alignItems(HorizontalAlign.Start)
              .layoutWeight(1)
            }
            .width('100%')
            .padding({ left: 10, right: 10, top: 8, bottom: 8 })
          }
          .width('100%')
          .backgroundColor('#24FFFFFF')
          .borderRadius(11)
          .onClick(() => {
            this.modeMenuOpen = false;
            this.onToggleMirrorMode();
          })
        }

        Button({ type: ButtonType.Normal }) {
          Row({ space: 8 }) {
            StudioGlyph({ name: 'keyboard', glyphSize: 15, color: '#F4F4F6' })
            Column({ space: 1 }) {
              Text('打开悬浮键盘')
                .fontSize(12.5)
                .fontWeight(FontWeight.Medium)
                .fontColor('#F4F4F6')
              Text('保留当前画面，随时输入')
                .fontSize(10.5)
                .fontColor('#9E9B95')
            }
            .alignItems(HorizontalAlign.Start)
            .layoutWeight(1)
          }
          .width('100%')
          .padding({ left: 10, right: 10, top: 8, bottom: 8 })
        }
        .width('100%')
        .backgroundColor('#24FFFFFF')
        .borderRadius(11)
        .onClick(() => {
          this.modeMenuOpen = false;
          this.onToggleDisplayKeyboard();
        })

        Button({ type: ButtonType.Normal }) {
          Row({ space: 8 }) {
            StudioGlyph({ name: 'trackpad-mode', glyphSize: 15, color: '#F4F4F6' })
            Column({ space: 1 }) {
              Text('键盘与触控板（无视频）')
                .fontSize(12.5)
                .fontWeight(FontWeight.Medium)
                .fontColor('#F4F4F6')
              Text('切换为纯外设操控，关闭画面流')
                .fontSize(10.5)
                .fontColor('#FDE68A')
            }
            .alignItems(HorizontalAlign.Start)
            .layoutWeight(1)
          }
          .width('100%')
          .padding({ left: 10, right: 10, top: 8, bottom: 8 })
        }
        .width('100%')
        .backgroundColor('#24FFFFFF')
        .borderRadius(11)
        .onClick(() => {
          this.modeMenuOpen = false;
          this.onSwitchToKeyboard();
        })
      }
      .width('100%')
    }
    .width(230)
    .constraintSize({ maxHeight: this.drawerMaxHeight() })
    .padding(this.isPhone ? 10 : 12)
    .backgroundColor('#E01B1A18')
    .backgroundBlurStyle(BlurStyle.BACKGROUND_THICK, {
      colorMode: ThemeColorMode.DARK,
      adaptiveColor: AdaptiveColor.DEFAULT,
      scale: 0.9
    })
    .border({ width: 0.8, color: '#33FFFFFF' })
    .borderRadius(16)
    .scrollBar(BarState.Auto)
    .edgeEffect(EdgeEffect.Spring)
  }

  @Builder
  private moreDrawerRow(
    glyph: string,
    title: string,
    badge: string,
    danger: boolean,
    onTap: () => void
  ) {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 9 }) {
        StudioGlyph({
          name: glyph,
          glyphSize: 15,
          color: danger ? '#FCA5A5' : '#F4F4F6'
        })
        Text(title)
          .fontSize(12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(danger ? '#FCA5A5' : '#F4F4F6')
          .layoutWeight(1)
          .textAlign(TextAlign.Start)
        if (badge.length > 0) {
          Text(badge)
            .fontSize(10.5)
            .fontColor(danger ? '#FCA5A5' : '#B8B5AE')
        }
      }
      .width('100%')
      .padding({
        left: 10,
        right: 10,
        top: this.isPhone ? 6.5 : 8,
        bottom: this.isPhone ? 6.5 : 8
      })
    }
    .width('100%')
    .backgroundColor(danger ? '#33DC2626' : '#18FFFFFF')
    .borderRadius(10)
    .onClick(() => onTap())
  }

  @Builder
  private qualityDrawerRow() {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 9 }) {
        StudioGlyph({ name: 'video', glyphSize: 15, color: '#F4F4F6' })
        Text('画质与缩放')
          .fontSize(12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor('#F4F4F6')
          .layoutWeight(1)
          .textAlign(TextAlign.Start)
        Text(this.streamQualityPreset === 1 ? '文字清晰' : '标准')
          .fontSize(10.5)
          .fontColor('#B8B5AE')
      }
      .width('100%')
      .padding({
        left: 10,
        right: 10,
        top: this.isPhone ? 6.5 : 8,
        bottom: this.isPhone ? 6.5 : 8
      })
    }
    .width('100%')
    .backgroundColor('#18FFFFFF')
    .borderRadius(10)
    .onClick(() => this.onToggleQualityPreset())
  }

  @Builder
  private palmRejectionDrawerRow() {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 9 }) {
        StudioGlyph({ name: 'edit', glyphSize: 15, color: '#F4F4F6' })
        Text('仅笔防误触')
          .fontSize(12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor('#F4F4F6')
          .layoutWeight(1)
          .textAlign(TextAlign.Start)
        Text(this.penOnlyMode ? '已开启' : '已关闭')
          .fontSize(10.5)
          .fontColor('#B8B5AE')
      }
      .width('100%')
      .padding({
        left: 10,
        right: 10,
        top: this.isPhone ? 6.5 : 8,
        bottom: this.isPhone ? 6.5 : 8
      })
    }
    .width('100%')
    .backgroundColor('#18FFFFFF')
    .borderRadius(10)
    .onClick(() => this.onTogglePenOnlyMode())
  }

  @Builder
  private audioOutputDrawerRow() {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 9 }) {
        StudioGlyph({
          name: this.audioPlaybackEnabled ? 'audio' : 'audio-off',
          glyphSize: 15,
          color: '#F4F4F6'
        })
        Text('音频输出')
          .fontSize(12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor('#F4F4F6')
          .layoutWeight(1)
          .textAlign(TextAlign.Start)
        Text(this.audioPlaybackEnabled ? '开启' : '静音')
          .fontSize(10.5)
          .fontColor('#B8B5AE')
      }
      .width('100%')
      .padding({
        left: 10,
        right: 10,
        top: this.isPhone ? 6.5 : 8,
        bottom: this.isPhone ? 6.5 : 8
      })
    }
    .width('100%')
    .backgroundColor('#18FFFFFF')
    .borderRadius(10)
    .onClick(() => this.onToggleAudioPlayback())
  }

  @Builder
  private micMuteDrawerRow() {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 9 }) {
        StudioGlyph({ name: 'audio-low', glyphSize: 15, color: '#F4F4F6' })
        Text(this.micMuted ? '恢复麦克风收音' : '静音麦克风')
          .fontSize(12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor('#F4F4F6')
          .layoutWeight(1)
          .textAlign(TextAlign.Start)
        Text(this.micMuted ? '已静音' : '收音中')
          .fontSize(10.5)
          .fontColor('#B8B5AE')
      }
      .width('100%')
      .padding({
        left: 10,
        right: 10,
        top: this.isPhone ? 6.5 : 8,
        bottom: this.isPhone ? 6.5 : 8
      })
    }
    .width('100%')
    .backgroundColor('#18FFFFFF')
    .borderRadius(10)
    .onClick(() => this.onToggleMicMute())
  }

  @Builder
  private perfOverlayDrawerRow() {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 9 }) {
        StudioGlyph({ name: 'performance', glyphSize: 15, color: '#F4F4F6' })
        Text('性能浮窗')
          .fontSize(12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor('#F4F4F6')
          .layoutWeight(1)
          .textAlign(TextAlign.Start)
        Text(this.showFps ? '显示中' : '已隐藏')
          .fontSize(10.5)
          .fontColor('#B8B5AE')
      }
      .width('100%')
      .padding({
        left: 10,
        right: 10,
        top: this.isPhone ? 6.5 : 8,
        bottom: this.isPhone ? 6.5 : 8
      })
    }
    .width('100%')
    .backgroundColor('#18FFFFFF')
    .borderRadius(10)
    .onClick(() => this.onToggleShowFps())
  }

  @Builder
  private moreControlsDrawer() {
    Scroll() {
      Column({ space: this.isPhone ? 5 : 6 }) {
        Row({ space: 6 }) {
          Text(this.customizeOpen ? '自定义常用栏（最多 5 项）' : '更多控制')
            .fontSize(12.5)
            .fontWeight(FontWeight.Bold)
            .fontColor('#F4F4F6')
            .layoutWeight(1)
          Button(this.customizeOpen ? '完成' : '自定义常用栏', { type: ButtonType.Capsule })
            .height(24)
            .padding({ left: 9, right: 9 })
            .fontSize(10.5)
            .fontColor(this.customizeOpen ? this.theme().onPrimary : '#F4F4F6')
            .backgroundColor(this.customizeOpen ? this.theme().primary : '#28FFFFFF')
            .onClick(() => {
              this.customizeOpen = !this.customizeOpen;
            })
        }
        .width('100%')
        .padding({ bottom: 2 })

        if (this.customizeOpen) {
          Text('「更多」始终保留；麦克风收音中与异常重试徽标不可隐藏。')
            .fontSize(10.5)
            .lineHeight(15)
            .fontColor('#9E9B95')
            .width('100%')

          ForEach(CUSTOMIZABLE_HUD_ACTIONS, (actionId: HudActionId) => {
            Button({ type: ButtonType.Normal }) {
              Row({ space: 8 }) {
                StudioGlyph({
                  name: this.glyphForAction(actionId),
                  glyphSize: 14,
                  color: this.primaryActions.indexOf(actionId) >= 0 ? this.theme().primary : '#B8B5AE'
                })
                Text(findHudActionSpec(actionId)?.label ?? actionId)
                  .fontSize(12)
                  .fontColor('#F4F4F6')
                  .layoutWeight(1)
                  .textAlign(TextAlign.Start)
                Text(this.primaryActions.indexOf(actionId) >= 0 ? '已在常用栏' : '加入')
                  .fontSize(10.5)
                  .fontColor(this.primaryActions.indexOf(actionId) >= 0 ? this.theme().primary : '#9E9B95')
              }
              .width('100%')
              .padding({ left: 10, right: 10, top: 7, bottom: 7 })
            }
            .width('100%')
            .backgroundColor(this.primaryActions.indexOf(actionId) >= 0 ? '#2EFFFFFF' : '#14FFFFFF')
            .borderRadius(9)
            .onClick(() => this.togglePrimaryActionCustomization(actionId))
          }, (actionId: HudActionId) => `cust:${actionId}:${this.primaryActions.indexOf(actionId) >= 0 ? 1 : 0}`)

          Button('恢复默认', { type: ButtonType.Capsule })
            .width('100%')
            .height(30)
            .fontSize(11.5)
            .fontWeight(FontWeight.Medium)
            .fontColor('#F4F4F6')
            .backgroundColor('#28FFFFFF')
            .margin({ top: 4 })
            .onClick(() => this.resetHudPrimaryDefaults())
        } else {
          this.qualityDrawerRow()
          this.palmRejectionDrawerRow()
          this.audioOutputDrawerRow()
          if (this.micActive) {
            this.micMuteDrawerRow()
          }
          if (this.hostSupportsClipboardSync) {
            PasteButton({
              icon: PasteIconStyle.LINES,
              text: PasteDescription.PASTE,
              buttonType: ButtonType.Normal
            })
              .iconSize(14)
              .fontSize(12)
              .fontWeight(FontWeight.Medium)
              .fontColor('#FFFFFFFF')
              .iconColor('#FFFFFFFF')
              .backgroundColor('#FF2E2D2A')
              .borderRadius(10)
              .width('100%')
              .height(this.isPhone ? 32 : 34)
              .onClick((_event: ClickEvent, result: PasteButtonOnClickResult) => {
                this.wakeFromIdle();
                this.onSendClipboard(result);
              })
          }
          this.perfOverlayDrawerRow()
          this.moreDrawerRow('diagnostics', '连接诊断', '', false, () => {
            this.moreDrawerOpen = false;
            this.onOpenDiagnostics();
          })
          this.moreDrawerRow('settings', '设置', '', false, () => {
            this.moreDrawerOpen = false;
            this.onOpenSettings();
          })
          this.moreDrawerRow('reconnect', '重连会话', '', false, () => {
            this.moreDrawerOpen = false;
            this.onReconnectSession();
          })

          Divider().color('#22FFFFFF').strokeWidth(0.8).margin({ top: 2, bottom: 2 })

          this.moreDrawerRow('back', '返回首页', '保持连接', false, () => {
            this.moreDrawerOpen = false;
            this.onReturnHome();
          })
          this.moreDrawerRow('power', '断开连接', '结束会话', true, () => {
            this.moreDrawerOpen = false;
            this.onDisconnectSession();
          })
        }
      }
      .width('100%')
      .padding({ bottom: 2 })
    }
    .width(this.isPhone ? 248 : 268)
    .constraintSize({ maxHeight: this.drawerMaxHeight() })
    .padding(this.isPhone ? 10 : 12)
    .backgroundColor('#E61B1A18')
    .backgroundBlurStyle(BlurStyle.BACKGROUND_THICK, {
      colorMode: ThemeColorMode.DARK,
      adaptiveColor: AdaptiveColor.DEFAULT,
      scale: 0.9
    })
    .border({ width: 0.8, color: '#33FFFFFF' })
    .borderRadius(16)
    .scrollBar(BarState.Auto)
    .edgeEffect(EdgeEffect.Spring)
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

      Column({ space: 8 }) {
        Row({ space: 7 }) {
          if (this.dockSide === 'left') {
            this.togglePillButton()
            if (this.controlsExpanded) {
              ForEach(this.orderedPrimaryActions(), (actionId: HudActionId) => {
                this.primaryActionPill(actionId)
              }, (actionId: HudActionId) =>
                `hud-l:${actionId}:${this.modeMenuOpen ? 1 : 0}:${this.moreDrawerOpen ? 1 : 0}:${this.displayKeyboardActive ? 1 : 0}:${this.penOnlyMode ? 1 : 0}:${this.showFps ? 1 : 0}:${this.micMuted ? 1 : 0}:${this.isPortrait ? 1 : 0}:${this.isMirrorMode ? 1 : 0}:${this.audioPlaybackEnabled ? 1 : 0}:${this.streamQualityPreset}`)
            }
            // Mandatory safety badges remain ALWAYS visible even when collapsed or customized
            ForEach(this.mandatoryBadges(), (badge: HudMandatoryBadge) => {
              this.mandatorySafetyBadgePill(badge)
            }, (badge: HudMandatoryBadge) => `badge-l:${badge.id}:${badge.label}`)
          } else {
            ForEach(this.mandatoryBadges(), (badge: HudMandatoryBadge) => {
              this.mandatorySafetyBadgePill(badge)
            }, (badge: HudMandatoryBadge) => `badge-r:${badge.id}:${badge.label}`)
            if (this.controlsExpanded) {
              ForEach(this.orderedPrimaryActions(), (actionId: HudActionId) => {
                this.primaryActionPill(actionId)
              }, (actionId: HudActionId) =>
                `hud-r:${actionId}:${this.modeMenuOpen ? 1 : 0}:${this.moreDrawerOpen ? 1 : 0}:${this.displayKeyboardActive ? 1 : 0}:${this.penOnlyMode ? 1 : 0}:${this.showFps ? 1 : 0}:${this.micMuted ? 1 : 0}:${this.isPortrait ? 1 : 0}:${this.isMirrorMode ? 1 : 0}:${this.audioPlaybackEnabled ? 1 : 0}:${this.streamQualityPreset}`)
            }
            this.togglePillButton()
          }
        }
        .alignItems(VerticalAlign.Center)

        if (this.controlsExpanded && this.modeMenuOpen) {
          this.workModeSwitcherPanel()
        }

        if (this.controlsExpanded && this.moreDrawerOpen) {
          this.moreControlsDrawer()
        }
      }
      .alignItems(this.dockSide === 'right' ? HorizontalAlign.End : HorizontalAlign.Start)
      .position({
        x: this.dockSide === 'right' ? (this.hudX + this.pillSize()) : this.hudX,
        y: this.hudY
      })
      .markAnchor({ x: this.dockSide === 'right' ? '100%' : '0%', y: 0 })
      .opacity(
        this.controlsExpanded || this.isDragging || !this.isIdleDimmed || this.micActive || this.faultPresent
          ? 1.0
          : IDLE_DIM_OPACITY
      )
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
