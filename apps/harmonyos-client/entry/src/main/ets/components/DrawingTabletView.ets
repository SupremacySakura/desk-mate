import native from 'libdeskmate_device.so';
import {
  HID_FLAG_KEY_DOWN,
  HID_FLAG_RELEASE_ALL,
  HID_MOD_ALT,
  HID_MOD_CTRL,
  HID_MOD_META,
  HID_MOD_SHIFT,
  KEY_KIND
} from '../deskmate/KeyboardLayout';
import {
  panelExpandTransition,
  REDUCE_MOTION_STORAGE_KEY
} from '../deskmate/Motion';
import {
  computeTabletActiveRect,
  PenInputRouter,
  PenSurfaceRect,
  PenVisualFeedback
} from '../deskmate/PenInputRouter';
import {
  createDefaultExpressKeysConfig,
  EXPRESS_KEYS_STORAGE_KEY_COLLAPSED,
  EXPRESS_KEYS_STORAGE_KEY_CONFIG,
  EXPRESS_KEYS_STORAGE_KEY_ON_RIGHT,
  EXPRESS_KEYS_STORAGE_KEY_PROPORTIONS,
  ExpressKeyProfile,
  ExpressKeysConfig,
  ExpressKeySlot,
  formatExpressKeySidebarSubLabel,
  getActiveProfile,
  HID_KEY_LALT,
  HID_KEY_LCTRL,
  HID_KEY_LMETA,
  HID_KEY_LSHIFT,
  modBitForExpressUsage,
  parseExpressKeysConfigJson,
  REPEAT_ON_HOLD_INITIAL_DELAY_MS,
  REPEAT_ON_HOLD_INTERVAL_MS,
  ResolvedTapCombo,
  resolveExpressKeyEffectiveTap,
  resolveExpressKeyHoldUsage,
  serializeExpressKeysConfig
} from '../deskmate/TabletExpressKeys';
import { HostOsType } from '../deskmate/UiModels';
import { ExpressKeysEditorModal } from './ExpressKeysEditorModal';
import { StudioGlyph } from './StudioGlyph';

@Component
export struct DrawingTabletView {
  @Prop hostName: string = '电脑主机';
  @Prop hostOs: HostOsType = 'desktop';
  @Prop handshakeHostOs: string = 'unknown';
  @Prop targetWidthPx: number = 0;
  @Prop targetHeightPx: number = 0;
  @Prop padLeft: number = 12;
  @Prop padRight: number = 12;
  @Prop padTop: number = 10;
  @Prop padBottom: number = 10;
  onReturnHome: () => void = () => {};
  onSwitchToDisplay: () => void = () => {};

  @StorageLink(EXPRESS_KEYS_STORAGE_KEY_PROPORTIONS) private forceProportions: boolean = true;
  @StorageLink(EXPRESS_KEYS_STORAGE_KEY_ON_RIGHT) private expressKeysOnRight: boolean = false;
  @StorageLink(EXPRESS_KEYS_STORAGE_KEY_COLLAPSED) private expressKeysCollapsed: boolean = false;
  @StorageLink(EXPRESS_KEYS_STORAGE_KEY_CONFIG) private expressKeysConfigJson: string = '';
  @StorageProp(REDUCE_MOTION_STORAGE_KEY) private reduceMotion: boolean = false;

  @State private expressKeysConfig: ExpressKeysConfig = createDefaultExpressKeysConfig();
  @State private softwareEraser: boolean = false;
  @State private canvasWidthVp: number = 800;
  @State private canvasHeightVp: number = 500;
  @State private sidebarKeysHeightVp: number = 500;
  @State private activeHoldKeyIds: Array<string> = [];
  @State private activeSecondaryPenIds: Array<string> = [];
  @State private activeTapSlotId: string = '';
  @State private editMode: boolean = false;
  @State private profilePopoverOpen: boolean = false;
  @State private editorOpen: boolean = false;
  @State private editorInitialSlotIndex: number = 0;
  @State private penFeedback: PenVisualFeedback = {
    active: false,
    inContact: false,
    xVp: 0,
    yVp: 0,
    pressure: 0,
    eraser: false
  };

  private penRouter: PenInputRouter = new PenInputRouter();
  private heldModMask: number = 0;
  private heldSlotUsageMap: Map<string, number> = new Map<string, number>();
  private repeatInitialTimer: number = -1;
  private repeatIntervalTimer: number = -1;
  private repeatingSlotId: string = '';

  aboutToAppear(): void {
    this.expressKeysConfig = parseExpressKeysConfigJson(this.expressKeysConfigJson);
  }

  aboutToDisappear(): void {
    this.releaseAllInputs();
  }

  private isMacHost(): boolean {
    if (this.handshakeHostOs === 'macos') {
      return true;
    }
    if (this.handshakeHostOs === 'windows') {
      return false;
    }
    return this.hostOs === 'macos';
  }

  private activeProfile(): ExpressKeyProfile {
    return getActiveProfile(this.expressKeysConfig);
  }

  private applyExpressKeysConfig(next: ExpressKeysConfig): void {
    this.expressKeysConfig = next;
    this.expressKeysConfigJson = serializeExpressKeysConfig(next);
  }

  private selectProfileById(profileId: string): void {
    this.profilePopoverOpen = false;
    if (profileId === this.expressKeysConfig.activeProfileId) {
      return;
    }
    this.releaseTransientExpressInputs();
    const next: ExpressKeysConfig = {
      schemaVersion: this.expressKeysConfig.schemaVersion,
      activeProfileId: profileId,
      profiles: this.expressKeysConfig.profiles
    };
    this.applyExpressKeysConfig(next);
  }

  private openEditor(slotIndex: number = 0): void {
    this.releaseTransientExpressInputs();
    this.profilePopoverOpen = false;
    this.editMode = false;
    this.editorInitialSlotIndex = slotIndex;
    this.editorOpen = true;
  }

  private activeSurfaceRect(): PenSurfaceRect {
    const effectiveW: number = this.targetWidthPx > 0 ? this.targetWidthPx : 16;
    const effectiveH: number = this.targetHeightPx > 0 ? this.targetHeightPx : 10;
    return computeTabletActiveRect(
      this.canvasWidthVp,
      this.canvasHeightVp,
      effectiveW,
      effectiveH,
      this.forceProportions,
      16
    );
  }

  private clearRepeatTimers(): void {
    if (this.repeatInitialTimer !== -1) {
      clearTimeout(this.repeatInitialTimer);
      this.repeatInitialTimer = -1;
    }
    if (this.repeatIntervalTimer !== -1) {
      clearInterval(this.repeatIntervalTimer);
      this.repeatIntervalTimer = -1;
    }
    this.repeatingSlotId = '';
    this.activeTapSlotId = '';
  }

  private recomputeHeldModMask(): void {
    let mask: number = 0;
    this.heldSlotUsageMap.forEach((usage: number) => {
      mask |= modBitForExpressUsage(usage);
    });
    this.heldModMask = mask;
  }

  private releaseTransientExpressInputs(): void {
    this.clearRepeatTimers();
    if (this.heldSlotUsageMap.size > 0 || this.heldModMask !== 0) {
      this.heldSlotUsageMap.clear();
      this.heldModMask = 0;
      this.activeHoldKeyIds = [];
      native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);
    }
    if (this.activeSecondaryPenIds.length > 0) {
      this.activeSecondaryPenIds = [];
      this.penRouter.setSoftwareBarrelSecondary(false);
    }
  }

  private releaseAllInputs(): void {
    this.releaseTransientExpressInputs();
    this.penRouter.cancelIfActive(true);
    native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);
  }

  private sendTapExpressKey(slot: ExpressKeySlot): void {
    const resolved: ResolvedTapCombo = resolveExpressKeyEffectiveTap(slot, this.isMacHost());
    if (resolved.hidUsage === 0) {
      return;
    }
    const extraModUsages: Array<number> = [];
    const extraModBits: Array<number> = [];
    if ((resolved.modMask & HID_MOD_CTRL) !== 0 && (this.heldModMask & HID_MOD_CTRL) === 0) {
      extraModUsages.push(HID_KEY_LCTRL);
      extraModBits.push(HID_MOD_CTRL);
    }
    if ((resolved.modMask & HID_MOD_ALT) !== 0 && (this.heldModMask & HID_MOD_ALT) === 0) {
      extraModUsages.push(HID_KEY_LALT);
      extraModBits.push(HID_MOD_ALT);
    }
    if ((resolved.modMask & HID_MOD_SHIFT) !== 0 && (this.heldModMask & HID_MOD_SHIFT) === 0) {
      extraModUsages.push(HID_KEY_LSHIFT);
      extraModBits.push(HID_MOD_SHIFT);
    }
    if ((resolved.modMask & HID_MOD_META) !== 0 && (this.heldModMask & HID_MOD_META) === 0) {
      extraModUsages.push(HID_KEY_LMETA);
      extraModBits.push(HID_MOD_META);
    }

    let runningMask: number = this.heldModMask;
    for (let i: number = 0; i < extraModUsages.length; i++) {
      runningMask |= extraModBits[i];
      native.sendInput(KEY_KIND, 0, runningMask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, extraModUsages[i]);
    }
    native.sendInput(KEY_KIND, 0, runningMask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, resolved.hidUsage);
    native.sendInput(KEY_KIND, 0, runningMask, 0, 0, 0, 0, resolved.hidUsage);
    for (let i: number = extraModUsages.length - 1; i >= 0; i--) {
      runningMask &= ~extraModBits[i];
      native.sendInput(KEY_KIND, 0, runningMask, 0, 0, 0, 0, extraModUsages[i]);
    }
  }

  private setHoldExpressKey(slot: ExpressKeySlot, down: boolean): void {
    if (down && !this.heldSlotUsageMap.has(slot.id)) {
      const usage: number = resolveExpressKeyHoldUsage(slot, this.isMacHost());
      if (usage === 0) {
        return;
      }
      this.heldSlotUsageMap.set(slot.id, usage);
      this.recomputeHeldModMask();
      this.activeHoldKeyIds = [...this.activeHoldKeyIds, slot.id];
      native.sendInput(KEY_KIND, 0, this.heldModMask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, usage);
    } else if (!down && this.heldSlotUsageMap.has(slot.id)) {
      const usage: number = this.heldSlotUsageMap.get(slot.id) as number;
      this.heldSlotUsageMap.delete(slot.id);
      this.recomputeHeldModMask();
      this.activeHoldKeyIds = this.activeHoldKeyIds.filter((id: string) => id !== slot.id);
      native.sendInput(KEY_KIND, 0, this.heldModMask, 0, 0, 0, 0, usage);
    }
  }

  private setPenSecondaryHold(slot: ExpressKeySlot, down: boolean): void {
    const alreadyHeld: boolean = this.activeSecondaryPenIds.includes(slot.id);
    if (down && !alreadyHeld) {
      this.activeSecondaryPenIds = [...this.activeSecondaryPenIds, slot.id];
      this.penRouter.setSoftwareBarrelSecondary(true);
    } else if (!down && alreadyHeld) {
      this.activeSecondaryPenIds = this.activeSecondaryPenIds.filter((id: string) => id !== slot.id);
      this.penRouter.setSoftwareBarrelSecondary(this.activeSecondaryPenIds.length > 0);
    }
  }

  private handleExpressKeyTouch(slot: ExpressKeySlot, index: number, event: TouchEvent): void {
    if (this.editMode) {
      if (event.type === TouchType.Up) {
        this.openEditor(index);
      }
      return;
    }

    if (slot.actionType === 'key_hold') {
      if (event.type === TouchType.Down) {
        this.setHoldExpressKey(slot, true);
      } else if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
        this.setHoldExpressKey(slot, false);
      }
    } else if (slot.actionType === 'pen_secondary_hold') {
      if (event.type === TouchType.Down) {
        this.setPenSecondaryHold(slot, true);
      } else if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
        this.setPenSecondaryHold(slot, false);
      }
    } else if (slot.actionType === 'eraser_toggle') {
      if (event.type === TouchType.Down) {
        this.activeTapSlotId = slot.id;
        this.softwareEraser = !this.softwareEraser;
        this.penRouter.setSoftwareEraser(this.softwareEraser);
      } else if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
        if (this.activeTapSlotId === slot.id) {
          this.activeTapSlotId = '';
        }
      }
    } else if (slot.actionType === 'key_tap') {
      if (event.type === TouchType.Down) {
        this.clearRepeatTimers();
        this.activeTapSlotId = slot.id;
        this.sendTapExpressKey(slot);
        if (slot.repeatOnHold) {
          const targetSlotId: string = slot.id;
          this.repeatingSlotId = targetSlotId;
          this.repeatInitialTimer = setTimeout(() => {
            this.repeatInitialTimer = -1;
            if (this.repeatingSlotId !== targetSlotId) {
              return;
            }
            this.sendTapExpressKey(slot);
            this.repeatIntervalTimer = setInterval(() => {
              if (this.repeatingSlotId !== targetSlotId) {
                this.clearRepeatTimers();
                return;
              }
              this.sendTapExpressKey(slot);
            }, REPEAT_ON_HOLD_INTERVAL_MS);
          }, REPEAT_ON_HOLD_INITIAL_DELAY_MS);
        }
      } else if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
        if (this.activeTapSlotId === slot.id || this.repeatingSlotId === slot.id) {
          this.clearRepeatTimers();
        }
      }
    }
  }

  private targetResolutionLabel(): string {
    if (this.targetWidthPx > 0 && this.targetHeightPx > 0) {
      return `${this.targetWidthPx}×${this.targetHeightPx}`;
    }
    return '主显示器';
  }

  private isExpressKeyActive(slot: ExpressKeySlot): boolean {
    if (this.editMode) {
      return false;
    }
    return (slot.actionType === 'eraser_toggle' && this.softwareEraser) ||
      (slot.actionType === 'key_hold' && this.activeHoldKeyIds.includes(slot.id)) ||
      (slot.actionType === 'pen_secondary_hold' && this.activeSecondaryPenIds.includes(slot.id)) ||
      (this.activeTapSlotId === slot.id);
  }

  private slotSubLabel(slot: ExpressKeySlot): string {
    if (this.editMode) {
      return '轻点编辑';
    }
    const held: boolean = this.activeSecondaryPenIds.includes(slot.id);
    return formatExpressKeySidebarSubLabel(slot, this.isMacHost(), this.softwareEraser, held);
  }

  private shouldScrollSidebarKeys(): boolean {
    const count: number = this.activeProfile().keys.length;
    return count > 8 || this.sidebarKeysHeightVp < count * 46;
  }

  @Builder
  private expressKeyButton(slot: ExpressKeySlot, index: number, scrollable: boolean) {
    Column({ space: 2 }) {
      Row({ space: 3 }) {
        Text(slot.label)
          .fontSize(11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.isExpressKeyActive(slot) ? '#FFFFFF' : '#E2E6EE')
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .flexShrink(1)
        if (this.editMode) {
          StudioGlyph({ name: 'edit', glyphSize: 10, color: '#60A5FA' })
        }
      }
      .justifyContent(FlexAlign.Center)
      .alignItems(VerticalAlign.Center)
      .width('100%')

      Text(this.slotSubLabel(slot))
        .fontSize(9.5)
        .fontColor(
          this.editMode
            ? '#8AB4FF'
            : (this.isExpressKeyActive(slot) ? '#D9E8FF' : '#7E8696')
        )
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
    }
    .width('100%')
    .height(scrollable ? 50 : undefined)
    .layoutWeight(scrollable ? 0 : 1)
    .constraintSize(scrollable ? {} : { minHeight: 40, maxHeight: 74 })
    .padding({ left: 4, right: 4 })
    .justifyContent(FlexAlign.Center)
    .alignItems(HorizontalAlign.Center)
    .borderRadius(10)
    .backgroundColor(
      this.isExpressKeyActive(slot)
        ? '#2E7BFF'
        : (this.editMode ? '#1A2233' : '#1A1E26')
    )
    .border({
      width: this.editMode ? 1.1 : 0.8,
      color: this.isExpressKeyActive(slot)
        ? '#5C92FF'
        : (this.editMode ? '#3D82FF' : '#2C323F')
    })
    .scale({ x: this.isExpressKeyActive(slot) ? 0.97 : 1, y: this.isExpressKeyActive(slot) ? 0.97 : 1 })
    .onTouch((event: TouchEvent) => {
      this.handleExpressKeyTouch(slot, index, event);
    })
  }

  @Builder
  private expressKeysSidebar() {
    Column({ space: 6 }) {
      // Compact active profile switcher capsule
      Button({ type: ButtonType.Normal }) {
        Row({ space: 3 }) {
          Text(this.activeProfile().name)
            .fontSize(10.5)
            .fontWeight(FontWeight.Medium)
            .fontColor('#D6DBE5')
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .layoutWeight(1)
            .textAlign(TextAlign.Center)
          StudioGlyph({ name: 'chevron-down', glyphSize: 11, color: '#8C95A6' })
        }
        .width('100%')
        .padding({ left: 7, right: 6 })
        .alignItems(VerticalAlign.Center)
      }
      .width('100%')
      .height(30)
      .borderRadius(9)
      .backgroundColor(this.profilePopoverOpen ? '#1D2B45' : '#181C24')
      .border({ width: 0.8, color: this.profilePopoverOpen ? '#3D82FF' : '#2C323F' })
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
      .onClick(() => {
        this.releaseTransientExpressInputs();
        this.profilePopoverOpen = !this.profilePopoverOpen;
      })

      // Adaptive ExpressKeys slot area
      Stack() {
        if (this.shouldScrollSidebarKeys()) {
          Scroll() {
            Column({ space: 6 }) {
              ForEach(
                this.activeProfile().keys,
                (slot: ExpressKeySlot, index: number) => {
                  this.expressKeyButton(slot, index, true)
                },
                (slot: ExpressKeySlot, index: number) => `${this.activeProfile().id}_${index}_${slot.id}_${slot.label}_${slot.actionType}_${slot.usePrimaryMod ? 1 : 0}_${slot.modMask}_${slot.hidUsage}_${slot.repeatOnHold ? 1 : 0}_${slot.winOverride !== undefined ? 1 : 0}`
              )
            }
            .width('100%')
          }
          .width('100%')
          .height('100%')
          .align(Alignment.Top)
          .edgeEffect(EdgeEffect.Spring)
          .scrollBar(BarState.Off)
        } else {
          Column({ space: 6 }) {
            ForEach(
              this.activeProfile().keys,
              (slot: ExpressKeySlot, index: number) => {
                this.expressKeyButton(slot, index, false)
              },
              (slot: ExpressKeySlot, index: number) => `${this.activeProfile().id}_${index}_${slot.id}_${slot.label}_${slot.actionType}_${slot.usePrimaryMod ? 1 : 0}_${slot.modMask}_${slot.hidUsage}_${slot.repeatOnHold ? 1 : 0}_${slot.winOverride !== undefined ? 1 : 0}`
            )
          }
          .width('100%')
          .height('100%')
        }
      }
      .width('100%')
      .layoutWeight(1)
      .onAreaChange((_oldVal: Area, newVal: Area) => {
        const h: number = Number(newVal.height);
        if (Number.isFinite(h) && h > 0) {
          this.sidebarKeysHeightVp = h;
        }
      })

      // Sidebar Footer: Edit Mode toggle + Full Customizer button
      Row({ space: 4 }) {
        Button({ type: ButtonType.Normal }) {
          Text(this.editMode ? '完成' : '编辑')
            .fontSize(10.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.editMode ? '#FFFFFF' : '#B8C0CF')
            .maxLines(1)
        }
        .layoutWeight(1)
        .height(29)
        .borderRadius(8)
        .backgroundColor(this.editMode ? '#2E7BFF' : '#181C24')
        .border({ width: 0.8, color: this.editMode ? '#5C92FF' : '#2C323F' })
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
        .onClick(() => {
          this.releaseTransientExpressInputs();
          this.profilePopoverOpen = false;
          this.editMode = !this.editMode;
        })

        Button({ type: ButtonType.Normal }) {
          StudioGlyph({ name: 'settings', glyphSize: 13.5, color: '#CBD1DD' })
        }
        .width(30)
        .height(29)
        .borderRadius(8)
        .backgroundColor('#181C24')
        .border({ width: 0.8, color: '#2C323F' })
        .accessibilityText('自定义快捷键方案')
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
        .onClick(() => this.openEditor(0))
      }
      .width('100%')
    }
    .width(82)
    .height('100%')
    .padding({ top: 2, bottom: 2 })
  }

  @Builder
  private profileQuickPopover() {
    Stack({ alignContent: this.expressKeysOnRight ? Alignment.TopEnd : Alignment.TopStart }) {
      // Transparent click-away backdrop
      Row()
        .width('100%')
        .height('100%')
        .backgroundColor('#01000000')
        .onClick(() => {
          this.profilePopoverOpen = false;
        })

      Column({ space: 4 }) {
        Text('切换快捷键方案')
          .fontSize(10.5)
          .fontWeight(FontWeight.Medium)
          .fontColor('#7D8699')
          .padding({ left: 8, right: 8, top: 4, bottom: 4 })

        ForEach(this.expressKeysConfig.profiles, (profile: ExpressKeyProfile) => {
          Button({ type: ButtonType.Normal }) {
            Row({ space: 8 }) {
              Text(profile.name)
                .fontSize(12.5)
                .fontWeight(profile.id === this.expressKeysConfig.activeProfileId ? FontWeight.Medium : FontWeight.Normal)
                .fontColor(profile.id === this.expressKeysConfig.activeProfileId ? '#FFFFFF' : '#CBD1DD')
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
                .layoutWeight(1)
                .textAlign(TextAlign.Start)

              Text(`${profile.keys.length}键`)
                .fontSize(10)
                .fontFeature('"tnum" 1')
                .fontColor('#7D8699')

              if (profile.id === this.expressKeysConfig.activeProfileId) {
                StudioGlyph({ name: 'check', glyphSize: 13, color: '#3D82FF' })
              }
            }
            .width('100%')
            .padding({ left: 8, right: 8 })
            .alignItems(VerticalAlign.Center)
          }
          .width('100%')
          .height(34)
          .borderRadius(8)
          .backgroundColor(profile.id === this.expressKeysConfig.activeProfileId ? '#1D2B45' : Color.Transparent)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.98 })
          .onClick(() => this.selectProfileById(profile.id))
        }, (profile: ExpressKeyProfile) => `${profile.id}_${profile.name}_${profile.keys.length}_${profile.id === this.expressKeysConfig.activeProfileId ? 1 : 0}`)

        Divider().color('#272C38').strokeWidth(0.8).margin({ top: 3, bottom: 3 })

        Button({ type: ButtonType.Normal }) {
          Row({ space: 6 }) {
            StudioGlyph({ name: 'edit', glyphSize: 13, color: '#8AB4FF' })
            Text('自定义方案与按键…')
              .fontSize(12)
              .fontWeight(FontWeight.Medium)
              .fontColor('#8AB4FF')
          }
          .width('100%')
          .padding({ left: 8, right: 8 })
          .alignItems(VerticalAlign.Center)
        }
        .width('100%')
        .height(34)
        .borderRadius(8)
        .backgroundColor(Color.Transparent)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.98 })
        .onClick(() => this.openEditor(0))
      }
      .width(218)
      .padding(6)
      .margin({
        top: 42,
        left: this.expressKeysOnRight ? 0 : 92,
        right: this.expressKeysOnRight ? 92 : 0
      })
      .borderRadius(14)
      .backgroundColor('#181C24')
      .border({ width: 0.8, color: '#2D3442' })
      .shadow({ radius: 20, color: '#55000000', offsetX: 0, offsetY: 8 })
      .transition(panelExpandTransition(this.reduceMotion, -6, 0.28, true))
    }
    .width('100%')
    .height('100%')
  }

  @Builder
  private topToolbar() {
    Row({ space: 8 }) {
      Button({ type: ButtonType.Normal }) {
        Row({ space: 5 }) {
          StudioGlyph({ name: 'back', glyphSize: 14, color: '#D6DBE5' })
          Text('退出')
            .fontSize(12)
            .fontColor('#D6DBE5')
        }
      }
      .height(30)
      .padding({ left: 10, right: 12 })
      .borderRadius(8)
      .backgroundColor('#1A1E26')
      .border({ width: 0.8, color: '#2C323F' })
      .flexShrink(0)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
      .onClick(() => {
        this.releaseAllInputs();
        this.onReturnHome();
      })

      Text(`数位板 · ${this.hostName} (${this.targetResolutionLabel()})`)
        .fontSize(12)
        .fontWeight(FontWeight.Medium)
        .fontColor('#B8C0CF')
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
        .layoutWeight(1)

      Button({ type: ButtonType.Normal }) {
        Text('自定义按键')
          .fontSize(11.5)
          .fontColor('#8AB4FF')
          .maxLines(1)
      }
      .height(30)
      .padding({ left: 10, right: 10 })
      .borderRadius(8)
      .backgroundColor('#1A1E26')
      .border({ width: 0.8, color: '#2D4775' })
      .flexShrink(0)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
      .onClick(() => this.openEditor(0))

      Button({ type: ButtonType.Normal }) {
        Text(this.forceProportions ? '等比映射' : '铺满画布')
          .fontSize(11.5)
          .fontColor(this.forceProportions ? '#8AB4FF' : '#D6DBE5')
          .maxLines(1)
      }
      .height(30)
      .padding({ left: 10, right: 10 })
      .borderRadius(8)
      .backgroundColor('#1A1E26')
      .border({ width: 0.8, color: this.forceProportions ? '#3B5EA8' : '#2C323F' })
      .flexShrink(0)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
      .onClick(() => {
        this.forceProportions = !this.forceProportions;
      })

      Button({ type: ButtonType.Normal }) {
        Text(this.expressKeysOnRight ? '快捷键·右' : '快捷键·左')
          .fontSize(11.5)
          .fontColor('#D6DBE5')
          .maxLines(1)
      }
      .height(30)
      .padding({ left: 10, right: 10 })
      .borderRadius(8)
      .backgroundColor('#1A1E26')
      .border({ width: 0.8, color: '#2C323F' })
      .flexShrink(0)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
      .onClick(() => {
        this.releaseTransientExpressInputs();
        this.profilePopoverOpen = false;
        this.expressKeysOnRight = !this.expressKeysOnRight;
      })

      Button({ type: ButtonType.Normal }) {
        Text(this.expressKeysCollapsed ? '展开按键' : '收起按键')
          .fontSize(11.5)
          .fontColor('#D6DBE5')
          .maxLines(1)
      }
      .height(30)
      .padding({ left: 10, right: 10 })
      .borderRadius(8)
      .backgroundColor('#1A1E26')
      .border({ width: 0.8, color: '#2C323F' })
      .flexShrink(0)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
      .onClick(() => {
        this.releaseTransientExpressInputs();
        this.profilePopoverOpen = false;
        this.expressKeysCollapsed = !this.expressKeysCollapsed;
      })

      Button({ type: ButtonType.Normal }) {
        Text('切回副屏')
          .fontSize(11.5)
          .fontColor('#D6DBE5')
          .maxLines(1)
      }
      .height(30)
      .padding({ left: 10, right: 10 })
      .borderRadius(8)
      .backgroundColor('#1A1E26')
      .border({ width: 0.8, color: '#2C323F' })
      .flexShrink(0)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
      .onClick(() => {
        this.releaseAllInputs();
        this.onSwitchToDisplay();
      })
    }
    .width('100%')
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private drawingSurface() {
    Stack({ alignContent: Alignment.TopStart }) {
      // Subtle centered active mapping area frame
      Column() {
        Blank()
        Text(
          this.editMode
            ? '快捷键编辑模式已开启 · 轻触侧边栏按键可直接修改，点击「完成」恢复绘画'
            : (this.softwareEraser ? '橡皮擦已开启 · 再次轻触橡皮按键恢复画笔' : '使用手写笔在框内绘制（支持压感、倾斜与悬停）')
        )
          .fontSize(11)
          .fontColor(this.editMode ? '#60A5FA' : '#4D5566')
          .margin({ bottom: 10 })
      }
      .width(this.activeSurfaceRect().widthVp)
      .height(this.activeSurfaceRect().heightVp)
      .margin({
        left: this.activeSurfaceRect().leftVp,
        top: this.activeSurfaceRect().topVp
      })
      .borderRadius(12)
      .backgroundColor('#12151C')
      .border({
        width: 1,
        color: this.softwareEraser ? '#664B2C' : '#262C38'
      })
      .alignItems(HorizontalAlign.Center)

      if (this.penFeedback.active) {
        Row()
          .width(this.penFeedback.inContact ? (10 + this.penFeedback.pressure * 14) : 10)
          .height(this.penFeedback.inContact ? (10 + this.penFeedback.pressure * 14) : 10)
          .borderRadius(99)
          .backgroundColor(
            this.penFeedback.inContact
              ? (this.penFeedback.eraser ? '#99F59E0B' : '#993B82F6')
              : '#448FA3C8'
          )
          .border({
            width: 1,
            color: this.penFeedback.eraser ? '#FBBF24' : '#60A5FA'
          })
          .position({
            x: this.penFeedback.xVp - (this.penFeedback.inContact ? (5 + this.penFeedback.pressure * 7) : 5),
            y: this.penFeedback.yVp - (this.penFeedback.inContact ? (5 + this.penFeedback.pressure * 7) : 5)
          })
          .hitTestBehavior(HitTestMode.None)
      }
    }
    .layoutWeight(1)
    .height('100%')
    .borderRadius(14)
    .backgroundColor('#0B0D12')
    .onAreaChange((_oldVal: Area, newVal: Area) => {
      const w: number = Number(newVal.width);
      const h: number = Number(newVal.height);
      if (Number.isFinite(w) && w > 0 && Number.isFinite(h) && h > 0) {
        this.canvasWidthVp = w;
        this.canvasHeightVp = h;
      }
    })
    .onTouch((event: TouchEvent) => {
      this.penRouter.handleTouchEvent(
        event,
        this.activeSurfaceRect(),
        true,
        (fb: PenVisualFeedback) => {
          this.penFeedback = fb;
        }
      );
    })
    .onHover((isHover: boolean, event: HoverEvent) => {
      this.penRouter.handleHover(
        isHover,
        event,
        this.activeSurfaceRect(),
        true,
        (fb: PenVisualFeedback) => {
          this.penFeedback = fb;
        }
      );
    })
    .onHoverMove((event: HoverEvent) => {
      this.penRouter.handleHoverMove(
        event,
        this.activeSurfaceRect(),
        true,
        (fb: PenVisualFeedback) => {
          this.penFeedback = fb;
        }
      );
    })
  }

  build() {
    Stack({ alignContent: Alignment.TopStart }) {
      Column({ space: 8 }) {
        this.topToolbar()

        Row({ space: 10 }) {
          if (!this.expressKeysCollapsed && !this.expressKeysOnRight) {
            this.expressKeysSidebar()
          }
          this.drawingSurface()
          if (!this.expressKeysCollapsed && this.expressKeysOnRight) {
            this.expressKeysSidebar()
          }
        }
        .width('100%')
        .layoutWeight(1)
      }
      .width('100%')
      .height('100%')
      .padding({
        left: this.padLeft,
        right: this.padRight,
        top: this.padTop,
        bottom: this.padBottom
      })
      .backgroundColor('#090B10')

      if (this.profilePopoverOpen && !this.expressKeysCollapsed && !this.editorOpen) {
        this.profileQuickPopover()
      }

      if (this.editorOpen) {
        ExpressKeysEditorModal({
          config: this.expressKeysConfig,
          isMac: this.isMacHost(),
          initialSlotIndex: this.editorInitialSlotIndex,
          onChangeConfig: (next: ExpressKeysConfig) => {
            this.applyExpressKeysConfig(next);
          },
          onClose: () => {
            this.editorOpen = false;
          }
        })
          .width('100%')
          .height('100%')
          .zIndex(10)
      }
    }
    .width('100%')
    .height('100%')
  }
}
