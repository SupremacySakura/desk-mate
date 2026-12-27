import native from 'libdeskmate_device.so';
import {
  TP_FLAG_BUTTON_EVENT,
  TP_FLAG_COUNT_SHIFT,
  TP_FLAG_FRAME_COMMIT,
  TP_FLAG_MULTI_TOUCH,
  TP_FLAG_PRIMARY_BUTTON,
  TP_FLAG_SURFACE,
  TP_KIND_CANCEL,
  TP_KIND_DOWN,
  TP_KIND_MOVE,
  TP_KIND_UP
} from '../deskmate/KeyboardLayout';
import {
  DEFAULT_TRACKPAD_SCROLL_SPEED,
  DEFAULT_TRACKPAD_SPEED,
  encodeTrackpadScrollSpeedForWire,
  normalizeTrackpadSpeed
} from '../deskmate/UiModels';
import { StudioGlyph } from './StudioGlyph';
import { KeyboardPalmClock, triggerSoftKeyHaptic } from '../deskmate/KeyboardFeedback';
import {
  ACCENT_PRESET_STORAGE_KEY,
  APPEARANCE_MODE_STORAGE_KEY,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  hexWithAlpha,
  OinkPalette,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY
} from '../deskmate/ThemeTokens';

interface PendingPalmTouch {
  id: number;
  downAtMs: number;
  startX: number;
  startY: number;
}

interface TrackpadTouchSample {
  id: number;
  normX: number;
  normY: number;
}

const PALM_REJECTION_COOLDOWN_MS: number = 75;
const PALM_PROMOTE_TRAVEL_VP: number = 8;
const EDGE_DEADZONE_VP: number = 9;
const TP_SINGLE_MOVE_FLAGS: number =
  TP_FLAG_SURFACE | TP_FLAG_MULTI_TOUCH | TP_FLAG_FRAME_COMMIT | (1 << TP_FLAG_COUNT_SHIFT);

/**
 * Isolated multitouch trackpad surface with a zero-allocation 1-finger move fast path
 * so Move frames never trigger ArkUI diffs or GC pressure.
 */
@Component
export struct TrackpadPanel {
  @Prop isPhone: boolean = false;
  @Prop keyboardHaptics: boolean = true;
  @Prop trackpadSpeed: number = DEFAULT_TRACKPAD_SPEED;
  @Prop trackpadScrollSpeed: number = DEFAULT_TRACKPAD_SCROLL_SPEED;
  @Prop threeFingerGestureEnabled: boolean = true;
  @Prop fourFingerMissionControlEnabled: boolean = true;
  @Prop showPhysicalButtons: boolean = true;
  @Prop compactHint: string = '';
  @Prop @Watch('onInteractionLockedChanged') interactionLocked: boolean = false;
  @Prop @Watch('onCancelTokenChanged') cancelToken: number = 0;
  palmClock: KeyboardPalmClock = new KeyboardPalmClock();

  @State private activeCount: number = 0;
  @State private leftBtnPressed: boolean = false;
  @State private rightBtnPressed: boolean = false;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  private theme(): OinkPalette {
    return resolveOinkPalette(
      this.appearanceMode,
      this.systemDark,
      this.accentPreset,
      this.customAccentHex
    );
  }

  private widthVp: number = 500;
  private heightVp: number = 280;
  private activeTouches: Map<number, TrackpadTouchSample> = new Map<number, TrackpadTouchSample>();
  private pendingPalmTouches: Map<number, PendingPalmTouch> = new Map<number, PendingPalmTouch>();
  private leftBtnTouchId: number = -1;
  private rightBtnTouchId: number = -1;
  private multiFingerSuppressed: boolean = false;

  // Pre-allocated scratch buffers reused on multi-touch frames.
  private readonly scratchChangedIds: Array<number> = [];
  private readonly scratchChangedKinds: Array<number> = [];
  private readonly scratchLiftedSamples: Map<number, TrackpadTouchSample> = new Map<number, TrackpadTouchSample>();
  private readonly scratchFrameIds: Array<number> = [];
  private readonly scratchFrameKinds: Array<number> = [];
  private readonly scratchFrameX: Array<number> = [];
  private readonly scratchFrameY: Array<number> = [];

  aboutToDisappear(): void {
    this.cancelAllActiveInteractions();
  }

  private onInteractionLockedChanged(): void {
    if (this.interactionLocked) {
      this.cancelAllActiveInteractions();
    }
  }

  private onCancelTokenChanged(): void {
    this.cancelAllActiveInteractions();
  }

  private cancelAllActiveInteractions(): void {
    if (this.leftBtnPressed) {
      this.leftBtnTouchId = -1;
      this.emitPhysicalButton(false, false);
    }
    if (this.rightBtnPressed) {
      this.rightBtnTouchId = -1;
      this.emitPhysicalButton(true, false);
    }
    if (this.activeTouches.size > 0 || this.multiFingerSuppressed) {
      const aspect: number = this.heightVp > 0 ? (this.widthVp / this.heightVp) : 1;
      native.sendInput(
        TP_KIND_CANCEL,
        0,
        TP_FLAG_SURFACE | TP_FLAG_MULTI_TOUCH | TP_FLAG_FRAME_COMMIT,
        0,
        0,
        aspect,
        normalizeTrackpadSpeed(this.trackpadSpeed),
        encodeTrackpadScrollSpeedForWire(this.trackpadScrollSpeed)
      );
    }
    this.activeTouches.clear();
    this.pendingPalmTouches.clear();
    this.multiFingerSuppressed = false;
    if (this.activeCount !== 0) {
      this.activeCount = 0;
    }
  }

  private isActivelyTouched(): boolean {
    return !this.interactionLocked && (this.activeCount > 0 || this.leftBtnPressed || this.rightBtnPressed);
  }

  private idleHintText(): string {
    if (this.compactHint.length > 0) {
      return this.compactHint;
    }
    return this.isPhone
      ? '单指移动 · 多指手势 · 底部左右键'
      : '单指移动 · 双指滚轮 · 三/四指手势与轻点中键';
  }

  private emitPhysicalButton(isRight: boolean, down: boolean): void {
    const pointerId: number = isRight ? 1 : 0;
    const flags: number = TP_FLAG_SURFACE | TP_FLAG_BUTTON_EVENT | (isRight ? 0 : TP_FLAG_PRIMARY_BUTTON);
    native.sendInput(down ? TP_KIND_DOWN : TP_KIND_UP, pointerId, flags, 0, 0, 0, 0, 0);
    if (isRight) {
      this.rightBtnPressed = down;
    } else {
      this.leftBtnPressed = down;
    }
    if (down) {
      triggerSoftKeyHaptic(this.keyboardHaptics);
    }
  }

  private handlePhysicalButtonTouch(isRight: boolean, event: TouchEvent): void {
    if (this.interactionLocked) {
      return;
    }
    const changed: Array<TouchObject> = event.changedTouches;
    for (let i: number = 0; i < changed.length; i++) {
      const t: TouchObject = changed[i];
      if (t.type === TouchType.Down) {
        if (isRight) {
          if (!this.rightBtnPressed) {
            this.rightBtnTouchId = t.id;
            this.emitPhysicalButton(true, true);
          }
        } else {
          if (!this.leftBtnPressed) {
            this.leftBtnTouchId = t.id;
            this.emitPhysicalButton(false, true);
          }
        }
      } else if (t.type === TouchType.Up || t.type === TouchType.Cancel) {
        if (isRight) {
          if (this.rightBtnPressed && (this.rightBtnTouchId < 0 || this.rightBtnTouchId === t.id)) {
            this.rightBtnTouchId = -1;
            this.emitPhysicalButton(true, false);
          }
        } else {
          if (this.leftBtnPressed && (this.leftBtnTouchId < 0 || this.leftBtnTouchId === t.id)) {
            this.leftBtnTouchId = -1;
            this.emitPhysicalButton(false, false);
          }
        }
      }
    }
  }

  private clamp01(val: number): number {
    if (val < 0) {
      return 0;
    }
    if (val > 1) {
      return 1;
    }
    return val;
  }

  private emitAtomicFrame(): void {
    const aspect: number = this.widthVp / this.heightVp;
    const speedMultiplier: number = normalizeTrackpadSpeed(this.trackpadSpeed);
    const scrollWire: number = encodeTrackpadScrollSpeedForWire(this.trackpadScrollSpeed);
    const totalCount: number = this.activeTouches.size;
    const gatedMultiFinger: boolean =
      (totalCount === 3 && !this.threeFingerGestureEnabled) ||
      (totalCount >= 4 && !this.fourFingerMissionControlEnabled);
    if (gatedMultiFinger) {
      if (!this.multiFingerSuppressed) {
        this.multiFingerSuppressed = true;
        native.sendInput(
          TP_KIND_CANCEL,
          0,
          TP_FLAG_SURFACE | TP_FLAG_MULTI_TOUCH | TP_FLAG_FRAME_COMMIT,
          0,
          0,
          aspect,
          speedMultiplier,
          scrollWire
        );
      }
      return;
    }
    if (this.multiFingerSuppressed) {
      if (totalCount === 0) {
        this.multiFingerSuppressed = false;
      }
      return;
    }
    const countBits: number = (Math.min(totalCount, 15) & 0x0F) << TP_FLAG_COUNT_SHIFT;
    const baseFlags: number = TP_FLAG_SURFACE | TP_FLAG_MULTI_TOUCH | countBits;

    this.scratchFrameIds.length = 0;
    this.scratchFrameKinds.length = 0;
    this.scratchFrameX.length = 0;
    this.scratchFrameY.length = 0;

    for (let i: number = 0; i < this.scratchChangedIds.length; i++) {
      const id: number = this.scratchChangedIds[i];
      const kind: number = this.scratchChangedKinds[i];
      if (kind === TP_KIND_UP || kind === TP_KIND_CANCEL) {
        const lifted: TrackpadTouchSample | undefined = this.scratchLiftedSamples.get(id);
        this.scratchFrameIds.push(id);
        this.scratchFrameKinds.push(kind);
        this.scratchFrameX.push(lifted !== undefined ? lifted.normX : 0);
        this.scratchFrameY.push(lifted !== undefined ? lifted.normY : 0);
      }
    }

    this.activeTouches.forEach((sample: TrackpadTouchSample, id: number) => {
      let kind: number = TP_KIND_MOVE;
      for (let i: number = 0; i < this.scratchChangedIds.length; i++) {
        if (this.scratchChangedIds[i] === id && this.scratchChangedKinds[i] === TP_KIND_DOWN) {
          kind = TP_KIND_DOWN;
          break;
        }
      }
      this.scratchFrameIds.push(id);
      this.scratchFrameKinds.push(kind);
      this.scratchFrameX.push(sample.normX);
      this.scratchFrameY.push(sample.normY);
    });

    const len: number = this.scratchFrameIds.length;
    for (let i: number = 0; i < len; i++) {
      const flags: number = i === len - 1 ? (baseFlags | TP_FLAG_FRAME_COMMIT) : baseFlags;
      native.sendInput(
        this.scratchFrameKinds[i],
        this.scratchFrameIds[i],
        flags,
        this.scratchFrameX[i],
        this.scratchFrameY[i],
        aspect,
        speedMultiplier,
        scrollWire
      );
    }
  }

  private handleTouch(event: TouchEvent): void {
    if (this.interactionLocked) {
      return;
    }
    const w: number = this.widthVp;
    const h: number = this.heightVp;
    if (w <= 0 || h <= 0) {
      return;
    }
    const changed: Array<TouchObject> = event.changedTouches;
    const changedLen: number = changed.length;
    if (changedLen === 0) {
      return;
    }

    // Zero-allocation fast path for 1-finger active movement.
    if (changedLen === 1 && changed[0].type === TouchType.Move && this.activeTouches.size === 1) {
      const touch: TouchObject = changed[0];
      const existing: TrackpadTouchSample | undefined = this.activeTouches.get(touch.id);
      if (existing !== undefined) {
        const nx: number = this.clamp01(touch.x / w);
        const ny: number = this.clamp01(touch.y / h);
        existing.normX = nx;
        existing.normY = ny;
        native.sendInput(
          TP_KIND_MOVE,
          touch.id,
          TP_SINGLE_MOVE_FLAGS,
          nx,
          ny,
          w / h,
          normalizeTrackpadSpeed(this.trackpadSpeed),
          encodeTrackpadScrollSpeedForWire(this.trackpadScrollSpeed)
        );
        return;
      }
    }

    const nowMs: number = Date.now();
    this.scratchChangedIds.length = 0;
    this.scratchChangedKinds.length = 0;
    this.scratchLiftedSamples.clear();

    for (let i: number = 0; i < changedLen; i++) {
      const touch: TouchObject = changed[i];
      const nx: number = this.clamp01(touch.x / w);
      const ny: number = this.clamp01(touch.y / h);

      if (touch.type === TouchType.Down) {
        if (this.activeTouches.size === 0 &&
            (touch.x < EDGE_DEADZONE_VP || touch.x > (w - EDGE_DEADZONE_VP))) {
          continue;
        }
        if (this.activeTouches.size === 0 &&
            this.palmClock.lastKeyDownAtMs > 0 &&
            (nowMs - this.palmClock.lastKeyDownAtMs) < PALM_REJECTION_COOLDOWN_MS) {
          // Hold temporarily during brief cooldown; promote on Move once intentional.
          this.pendingPalmTouches.set(touch.id, {
            id: touch.id,
            downAtMs: nowMs,
            startX: touch.x,
            startY: touch.y
          });
          continue;
        }
        if (this.activeTouches.size >= 10 && !this.activeTouches.has(touch.id)) {
          continue;
        }
        this.pendingPalmTouches.delete(touch.id);
        this.activeTouches.set(touch.id, { id: touch.id, normX: nx, normY: ny });
        this.scratchChangedIds.push(touch.id);
        this.scratchChangedKinds.push(TP_KIND_DOWN);
      } else if (touch.type === TouchType.Move) {
        const existing: TrackpadTouchSample | undefined = this.activeTouches.get(touch.id);
        if (existing !== undefined) {
          existing.normX = nx;
          existing.normY = ny;
          this.scratchChangedIds.push(touch.id);
          this.scratchChangedKinds.push(TP_KIND_MOVE);
          continue;
        }
        const pending: PendingPalmTouch | undefined = this.pendingPalmTouches.get(touch.id);
        if (pending !== undefined) {
          const travelVp: number = Math.hypot(touch.x - pending.startX, touch.y - pending.startY);
          const cooldownElapsed: boolean =
            (nowMs - this.palmClock.lastKeyDownAtMs) >= PALM_REJECTION_COOLDOWN_MS;
          if (cooldownElapsed || travelVp >= PALM_PROMOTE_TRAVEL_VP) {
            this.pendingPalmTouches.delete(touch.id);
            if (this.activeTouches.size < 10) {
              this.activeTouches.set(touch.id, { id: touch.id, normX: nx, normY: ny });
              this.scratchChangedIds.push(touch.id);
              this.scratchChangedKinds.push(TP_KIND_DOWN);
            }
          }
        }
      } else if (touch.type === TouchType.Up || touch.type === TouchType.Cancel) {
        const pending: PendingPalmTouch | undefined = this.pendingPalmTouches.get(touch.id);
        if (pending !== undefined) {
          this.pendingPalmTouches.delete(touch.id);
          // Quick intentional tap landing shortly after typing should still work if not canceled.
          if (touch.type === TouchType.Up &&
              (nowMs - this.palmClock.lastKeyDownAtMs) >= PALM_REJECTION_COOLDOWN_MS) {
            const speedMultiplier: number = normalizeTrackpadSpeed(this.trackpadSpeed);
            const scrollWire: number = encodeTrackpadScrollSpeedForWire(this.trackpadScrollSpeed);
            this.scratchLiftedSamples.set(touch.id, { id: touch.id, normX: nx, normY: ny });
            native.sendInput(TP_KIND_DOWN, touch.id, TP_SINGLE_MOVE_FLAGS, nx, ny, w / h, speedMultiplier, scrollWire);
            native.sendInput(TP_KIND_UP, touch.id, TP_FLAG_SURFACE | TP_FLAG_MULTI_TOUCH | TP_FLAG_FRAME_COMMIT, nx, ny, w / h, speedMultiplier, scrollWire);
          }
          continue;
        }
        const existing: TrackpadTouchSample | undefined = this.activeTouches.get(touch.id);
        if (existing === undefined) {
          continue;
        }
        existing.normX = nx;
        existing.normY = ny;
        this.scratchLiftedSamples.set(touch.id, existing);
        this.activeTouches.delete(touch.id);
        this.scratchChangedIds.push(touch.id);
        this.scratchChangedKinds.push(touch.type === TouchType.Cancel ? TP_KIND_CANCEL : TP_KIND_UP);
      }
    }

    // Reconcile full snapshot against event.touches to update all concurrent
    // 4-5 finger positions and prune any ghost contacts whose Up was missed.
    if (event.touches !== undefined && event.touches.length > 0 && event.type !== TouchType.Cancel) {
      const presentIds: Set<number> = new Set<number>();
      for (let i: number = 0; i < event.touches.length; i++) {
        const t: TouchObject = event.touches[i];
        if (t.type === TouchType.Up || t.type === TouchType.Cancel) {
          continue;
        }
        presentIds.add(t.id);
        const existing: TrackpadTouchSample | undefined = this.activeTouches.get(t.id);
        if (existing !== undefined) {
          existing.normX = this.clamp01(t.x / w);
          existing.normY = this.clamp01(t.y / h);
        }
      }
      const ghostIds: Array<number> = [];
      this.activeTouches.forEach((_sample: TrackpadTouchSample, id: number) => {
        if (!presentIds.has(id)) {
          ghostIds.push(id);
        }
      });
      for (let i: number = 0; i < ghostIds.length; i++) {
        const gid: number = ghostIds[i];
        const ghost: TrackpadTouchSample | undefined = this.activeTouches.get(gid);
        if (ghost !== undefined) {
          this.scratchLiftedSamples.set(gid, ghost);
          this.activeTouches.delete(gid);
          this.scratchChangedIds.push(gid);
          this.scratchChangedKinds.push(TP_KIND_UP);
        }
      }
    }

    if (this.activeCount !== this.activeTouches.size) {
      this.activeCount = this.activeTouches.size;
    }
    if (this.scratchChangedIds.length > 0) {
      this.emitAtomicFrame();
    }
  }

  build() {
    Column() {
      Stack({ alignContent: Alignment.Center }) {
        Column({ space: 6 }) {
          StudioGlyph({
            name: 'touch',
            glyphSize: 18,
            color: this.isActivelyTouched()
              ? this.theme().primaryDeep
              : this.theme().text3
          })
          if (this.interactionLocked) {
            Text(this.compactHint.length > 0 ? '语音按住中 · 触控板暂锁' : '语音按住中 · 触控板已暂锁')
              .fontSize(this.isPhone ? 10.5 : 11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().text2)
              .padding({ left: 10, right: 10, top: 3, bottom: 3 })
              .backgroundColor(this.theme().card)
              .border({ width: 0.7, color: this.theme().divider })
              .borderRadius(99)
          } else if (this.leftBtnPressed) {
            Text('左键按压中 · 滑动可拖拽')
              .fontSize(this.isPhone ? 10.5 : 11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().primaryDeep)
              .padding({ left: 10, right: 10, top: 3, bottom: 3 })
              .backgroundColor(this.theme().primarySoft)
              .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x66) })
              .borderRadius(99)
          } else if (this.activeCount > 0) {
            Text(`${this.activeCount} 指触控中`)
              .fontSize(this.isPhone ? 10.5 : 11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().primaryDeep)
              .fontFeature('"tnum" 1')
              .padding({ left: 10, right: 10, top: 3, bottom: 3 })
              .backgroundColor(this.theme().primarySoft)
              .border({ width: 0.7, color: hexWithAlpha(this.theme().primary, 0x66) })
              .borderRadius(99)
          } else {
            Text(this.idleHintText())
              .fontSize(this.isPhone ? 10.5 : 11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().text3)
          }
        }
        .alignItems(HorizontalAlign.Center)
        .opacity(this.interactionLocked ? 0.72 : 1)
        .hitTestBehavior(HitTestMode.None)
      }
      .width('100%')
      .layoutWeight(1)
      .hitTestBehavior(HitTestMode.Block)
      .onAreaChange((_oldArea: Area, newArea: Area) => {
        const w: number = Number(newArea.width);
        const h: number = Number(newArea.height);
        if (Number.isFinite(w) && w > 0) {
          this.widthVp = w;
        }
        if (Number.isFinite(h) && h > 0) {
          this.heightVp = h;
        }
      })
      .onTouch((event: TouchEvent) => this.handleTouch(event))

      if (this.showPhysicalButtons) {
        Divider().color(this.theme().divider).strokeWidth(0.8)

        Row() {
          Row() {
            Text(this.leftBtnPressed ? '左键已按下' : '左键按压 / 拖拽')
              .fontSize(this.isPhone ? 10.5 : 11.5)
              .fontWeight(this.leftBtnPressed ? FontWeight.Medium : FontWeight.Normal)
              .fontColor(this.leftBtnPressed
                ? this.theme().primaryDeep
                : (this.interactionLocked ? this.theme().text3 : this.theme().text2))
          }
          .layoutWeight(68)
          .height('100%')
          .justifyContent(FlexAlign.Center)
          .alignItems(VerticalAlign.Center)
          .backgroundColor(this.leftBtnPressed ? this.theme().primarySoft : this.theme().well)
          .hitTestBehavior(HitTestMode.Block)
          .onTouch((event: TouchEvent) => this.handlePhysicalButtonTouch(false, event))

          Divider().vertical(true).height('60%').color(this.theme().border)

          Row() {
            Text('右键')
              .fontSize(this.isPhone ? 10.5 : 11.5)
              .fontWeight(this.rightBtnPressed ? FontWeight.Medium : FontWeight.Normal)
              .fontColor(this.rightBtnPressed
                ? this.theme().primaryDeep
                : (this.interactionLocked ? this.theme().text3 : this.theme().text2))
          }
          .layoutWeight(32)
          .height('100%')
          .justifyContent(FlexAlign.Center)
          .alignItems(VerticalAlign.Center)
          .backgroundColor(this.rightBtnPressed ? this.theme().primarySoft : this.theme().well)
          .hitTestBehavior(HitTestMode.Block)
          .onTouch((event: TouchEvent) => this.handlePhysicalButtonTouch(true, event))
        }
        .width('100%')
        .height(this.isPhone ? 32 : 38)
        .alignItems(VerticalAlign.Center)
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor(this.interactionLocked ? this.theme().well : this.theme().card)
    .border({
      width: this.isActivelyTouched() ? 1.4 : 0.9,
      color: this.isActivelyTouched()
        ? hexWithAlpha(this.theme().primary, 0x99)
        : (this.interactionLocked ? this.theme().divider : this.theme().border)
    })
    .borderRadius(14)
    .shadow(this.isActivelyTouched()
      ? { radius: 14, color: hexWithAlpha(this.theme().primary, 0x26), offsetX: 0, offsetY: 2 }
      : (this.interactionLocked
        ? { radius: 0, color: Color.Transparent, offsetX: 0, offsetY: 0 }
        : { radius: 8, color: '#0D000000', offsetX: 0, offsetY: 2 }))
    .clip(true)
  }
}
