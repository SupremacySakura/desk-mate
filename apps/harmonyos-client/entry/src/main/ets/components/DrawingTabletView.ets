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
  computeTabletActiveRect,
  PenInputRouter,
  PenSurfaceRect,
  PenVisualFeedback
} from '../deskmate/PenInputRouter';
import { HostOsType } from '../deskmate/UiModels';
import { StudioGlyph } from './StudioGlyph';

interface ExpressKeySpec {
  id: string;
  label: string;
  subLabel: string;
  mode: 'tap' | 'hold' | 'eraser_toggle';
  usage: number;
  withPrimaryMod?: boolean;
  withShift?: boolean;
}

const HID_KEY_Z: number = 0x1D;
const HID_KEY_SPACE: number = 0x2C;
const HID_KEY_LBRACKET: number = 0x2F;
const HID_KEY_RBRACKET: number = 0x30;
const HID_KEY_LCTRL: number = 0xE0;
const HID_KEY_LSHIFT: number = 0xE1;
const HID_KEY_LALT: number = 0xE2;
const HID_KEY_LMETA: number = 0xE3;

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

  @State private forceProportions: boolean = true;
  @State private expressKeysOnRight: boolean = false;
  @State private expressKeysCollapsed: boolean = false;
  @State private softwareEraser: boolean = false;
  @State private canvasWidthVp: number = 800;
  @State private canvasHeightVp: number = 500;
  @State private activeHoldKeyIds: Array<string> = [];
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

  private primaryModUsage(): number {
    return this.isMacHost() ? HID_KEY_LMETA : HID_KEY_LCTRL;
  }

  private primaryModBit(): number {
    return this.isMacHost() ? HID_MOD_META : HID_MOD_CTRL;
  }

  private expressKeySpecs(): Array<ExpressKeySpec> {
    const mac: boolean = this.isMacHost();
    return [
      { id: 'undo', label: '撤销', subLabel: mac ? '⌘Z' : 'Ctrl+Z', mode: 'tap', usage: HID_KEY_Z, withPrimaryMod: true },
      { id: 'redo', label: '重做', subLabel: mac ? '⇧⌘Z' : 'Ctrl+⇧Z', mode: 'tap', usage: HID_KEY_Z, withPrimaryMod: true, withShift: true },
      { id: 'space', label: '抓手', subLabel: 'Space', mode: 'hold', usage: HID_KEY_SPACE },
      { id: 'brush_dec', label: '缩笔', subLabel: '[', mode: 'tap', usage: HID_KEY_LBRACKET },
      { id: 'brush_inc', label: '扩笔', subLabel: ']', mode: 'tap', usage: HID_KEY_RBRACKET },
      { id: 'eraser', label: '橡皮', subLabel: this.softwareEraser ? '已开启' : '切换', mode: 'eraser_toggle', usage: 0 },
      { id: 'shift', label: 'Shift', subLabel: '按住', mode: 'hold', usage: HID_KEY_LSHIFT },
      { id: 'alt', label: mac ? 'Opt' : 'Alt', subLabel: '吸色', mode: 'hold', usage: HID_KEY_LALT },
      { id: 'primary', label: mac ? 'Cmd' : 'Ctrl', subLabel: '按住', mode: 'hold', usage: this.primaryModUsage() }
    ];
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

  private releaseAllInputs(): void {
    this.penRouter.cancelIfActive(true);
    this.heldModMask = 0;
    this.activeHoldKeyIds = [];
    native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);
  }

  private sendTapExpressKey(spec: ExpressKeySpec): void {
    const modUsages: Array<number> = [];
    let mask: number = this.heldModMask;
    if (spec.withPrimaryMod) {
      modUsages.push(this.primaryModUsage());
      mask |= this.primaryModBit();
    }
    if (spec.withShift) {
      modUsages.push(HID_KEY_LSHIFT);
      mask |= HID_MOD_SHIFT;
    }
    for (let i: number = 0; i < modUsages.length; i++) {
      native.sendInput(KEY_KIND, 0, mask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, modUsages[i]);
    }
    native.sendInput(KEY_KIND, 0, mask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, spec.usage);
    native.sendInput(KEY_KIND, 0, mask, 0, 0, 0, 0, spec.usage);
    for (let i: number = modUsages.length - 1; i >= 0; i--) {
      native.sendInput(KEY_KIND, 0, this.heldModMask, 0, 0, 0, 0, modUsages[i]);
    }
  }

  private modBitForUsage(usage: number): number {
    if (usage === HID_KEY_LSHIFT) {
      return HID_MOD_SHIFT;
    }
    if (usage === HID_KEY_LCTRL) {
      return HID_MOD_CTRL;
    }
    if (usage === HID_KEY_LALT) {
      return HID_MOD_ALT;
    }
    if (usage === HID_KEY_LMETA) {
      return HID_MOD_META;
    }
    return 0;
  }

  private setHoldExpressKey(spec: ExpressKeySpec, down: boolean): void {
    const bit: number = this.modBitForUsage(spec.usage);
    const alreadyHeld: boolean = this.activeHoldKeyIds.includes(spec.id);
    if (down && !alreadyHeld) {
      this.activeHoldKeyIds = [...this.activeHoldKeyIds, spec.id];
      this.heldModMask |= bit;
      native.sendInput(KEY_KIND, 0, this.heldModMask | HID_FLAG_KEY_DOWN, 0, 0, 0, 0, spec.usage);
    } else if (!down && alreadyHeld) {
      this.activeHoldKeyIds = this.activeHoldKeyIds.filter((id: string) => id !== spec.id);
      this.heldModMask &= ~bit;
      native.sendInput(KEY_KIND, 0, this.heldModMask, 0, 0, 0, 0, spec.usage);
    }
  }

  private targetResolutionLabel(): string {
    if (this.targetWidthPx > 0 && this.targetHeightPx > 0) {
      return `${this.targetWidthPx}×${this.targetHeightPx}`;
    }
    return '主显示器';
  }

  private isExpressKeyActive(spec: ExpressKeySpec): boolean {
    return (spec.mode === 'eraser_toggle' && this.softwareEraser) ||
      (spec.mode === 'hold' && this.activeHoldKeyIds.includes(spec.id));
  }

  @Builder
  private expressKeysSidebar() {
    Column({ space: 6 }) {
      ForEach(this.expressKeySpecs(), (spec: ExpressKeySpec) => {
        Column({ space: 2 }) {
          Text(spec.label)
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.isExpressKeyActive(spec) ? '#FFFFFF' : '#E2E6EE')
            .maxLines(1)
          Text(spec.subLabel)
            .fontSize(9.5)
            .fontColor(this.isExpressKeyActive(spec) ? '#D9E8FF' : '#7E8696')
            .maxLines(1)
        }
        .width('100%')
        .layoutWeight(1)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
        .borderRadius(10)
        .backgroundColor(this.isExpressKeyActive(spec) ? '#2B6CF6' : '#1A1E26')
        .border({
          width: 0.8,
          color: this.isExpressKeyActive(spec) ? '#5C92FF' : '#2C323F'
        })
        .onTouch((event: TouchEvent) => {
          if (spec.mode === 'hold') {
            if (event.type === TouchType.Down) {
              this.setHoldExpressKey(spec, true);
            } else if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
              this.setHoldExpressKey(spec, false);
            }
          } else if (spec.mode === 'tap' && event.type === TouchType.Down) {
            this.sendTapExpressKey(spec);
          } else if (spec.mode === 'eraser_toggle' && event.type === TouchType.Down) {
            this.softwareEraser = !this.softwareEraser;
            this.penRouter.setSoftwareEraser(this.softwareEraser);
          }
        })
      }, (spec: ExpressKeySpec) => `${spec.id}_${this.softwareEraser ? 1 : 0}`)
    }
    .width(74)
    .height('100%')
    .padding({ top: 4, bottom: 4 })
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

      Blank()

      Button({ type: ButtonType.Normal }) {
        Text(this.forceProportions ? '等比映射' : '铺满画布')
          .fontSize(11.5)
          .fontColor(this.forceProportions ? '#8AB4FF' : '#D6DBE5')
      }
      .height(30)
      .padding({ left: 10, right: 10 })
      .borderRadius(8)
      .backgroundColor('#1A1E26')
      .border({ width: 0.8, color: this.forceProportions ? '#3B5EA8' : '#2C323F' })
      .onClick(() => {
        this.forceProportions = !this.forceProportions;
      })

      Button({ type: ButtonType.Normal }) {
        Text(this.expressKeysOnRight ? '快捷键·右' : '快捷键·左')
          .fontSize(11.5)
          .fontColor('#D6DBE5')
      }
      .height(30)
      .padding({ left: 10, right: 10 })
      .borderRadius(8)
      .backgroundColor('#1A1E26')
      .border({ width: 0.8, color: '#2C323F' })
      .onClick(() => {
        this.expressKeysOnRight = !this.expressKeysOnRight;
      })

      Button({ type: ButtonType.Normal }) {
        Text(this.expressKeysCollapsed ? '展开按键' : '收起按键')
          .fontSize(11.5)
          .fontColor('#D6DBE5')
      }
      .height(30)
      .padding({ left: 10, right: 10 })
      .borderRadius(8)
      .backgroundColor('#1A1E26')
      .border({ width: 0.8, color: '#2C323F' })
      .onClick(() => {
        this.expressKeysCollapsed = !this.expressKeysCollapsed;
      })

      Button({ type: ButtonType.Normal }) {
        Text('切回副屏')
          .fontSize(11.5)
          .fontColor('#D6DBE5')
      }
      .height(30)
      .padding({ left: 10, right: 10 })
      .borderRadius(8)
      .backgroundColor('#1A1E26')
      .border({ width: 0.8, color: '#2C323F' })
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
        Text(this.softwareEraser ? '橡皮擦已开启 · 轻触侧边栏恢复画笔' : '使用手写笔在框内绘制（支持压感、倾斜与悬停）')
          .fontSize(11)
          .fontColor('#4D5566')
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
  }
}
