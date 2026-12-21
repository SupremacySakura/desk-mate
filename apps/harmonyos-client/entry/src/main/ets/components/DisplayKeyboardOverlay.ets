import native from 'libdeskmate_device.so';
import {
  computeDisplayKeyboardHeightVp,
  resolveDefaultDisplayKeyboardOsLayout
} from '../deskmate/DisplayKeyboardHelper';
import { triggerSoftKeyHaptic } from '../deskmate/KeyboardFeedback';
import {
  HID_FLAG_KEY_DOWN,
  HID_FLAG_RELEASE_ALL,
  KEY_KIND,
  KeyboardOsLayout
} from '../deskmate/KeyboardLayout';
import {
  ACCENT_PRESET_STORAGE_KEY,
  APPEARANCE_MODE_STORAGE_KEY,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  hexWithAlpha,
  OinkPalette,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY
} from '../deskmate/ThemeTokens';
import { HostOsType } from '../deskmate/UiModels';
import { KeyboardPanel } from './KeyboardPanel';

const HID_USAGE_ESC: number = 0x29;

@Component
export struct DisplayKeyboardOverlay {
  @Prop isPhone: boolean = false;
  @Prop isPortrait: boolean = false;
  @Prop @Watch('syncDefaultOsLayout') hostOs: HostOsType = 'desktop';
  @Prop @Watch('syncDefaultOsLayout') handshakeHostOs: string = 'unknown';
  @Prop keyboardHaptics: boolean = true;
  @Prop @Watch('onResetTokenChanged') resetToken: number = 0;
  @Prop padLeft: number = 14;
  @Prop padRight: number = 14;
  @Prop padBottom: number = 10;

  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  onClose: () => void = () => {};

  @State private osLayout: KeyboardOsLayout = 'macos';
  @State private osLayoutPinnedByUser: boolean = false;
  @State private includeFunctionRow: boolean = false;
  @State private translucent: boolean = true;
  @State private containerHeightVp: number = 0;
  @State private localResetToken: number = 0;
  @State private escPressed: boolean = false;

  aboutToAppear(): void {
    this.syncDefaultOsLayout();
  }

  aboutToDisappear(): void {
    if (this.escPressed) {
      this.escPressed = false;
      this.sendEscKey(false);
    }
  }

  onResetTokenChanged(): void {
    this.escPressed = false;
  }

  private theme(): OinkPalette {
    return resolveOinkPalette(
      this.appearanceMode,
      this.systemDark,
      this.accentPreset,
      this.customAccentHex
    );
  }

  private syncDefaultOsLayout(): void {
    if (!this.osLayoutPinnedByUser) {
      this.osLayout = resolveDefaultDisplayKeyboardOsLayout(this.hostOs, this.handshakeHostOs);
    }
  }

  private releaseAllKeysSafely(): void {
    this.escPressed = false;
    this.localResetToken += 1;
    native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);
  }

  private sendEscKey(down: boolean): void {
    const flags: number = down ? HID_FLAG_KEY_DOWN : 0;
    native.sendInput(KEY_KIND, 0, flags, 0, 0, 0, 0, HID_USAGE_ESC);
  }

  private toggleFunctionRow(): void {
    this.releaseAllKeysSafely();
    this.includeFunctionRow = !this.includeFunctionRow;
  }

  private toggleOsLayout(): void {
    this.releaseAllKeysSafely();
    this.osLayoutPinnedByUser = true;
    this.osLayout = this.osLayout === 'macos' ? 'windows' : 'macos';
  }

  private toggleTranslucent(): void {
    this.translucent = !this.translucent;
  }

  private toolbarHeight(): number {
    return this.isPhone ? 34 : 38;
  }

  private chipHeight(): number {
    return this.isPhone ? 26 : 28;
  }

  private resolvedKeyboardHeightVp(): number {
    return computeDisplayKeyboardHeightVp(
      this.containerHeightVp,
      this.isPhone,
      this.isPortrait,
      this.includeFunctionRow
    );
  }

  @Builder
  private escKeyButton() {
    Row() {
      Text('Esc')
        .fontSize(this.isPhone ? 11 : 12)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.escPressed ? this.theme().onPrimary : this.theme().text)
        .maxLines(1)
    }
    .height(this.chipHeight())
    .padding({ left: this.isPhone ? 9 : 11, right: this.isPhone ? 9 : 11 })
    .alignItems(VerticalAlign.Center)
    .justifyContent(FlexAlign.Center)
    .borderRadius(8)
    .backgroundColor(
      this.escPressed
        ? this.theme().primary
        : (this.translucent ? hexWithAlpha(this.theme().card, 0xCC) : this.theme().card)
    )
    .border({
      width: 0.8,
      color: this.escPressed ? this.theme().primary : this.theme().border
    })
    .accessibilityText('发送 Esc 按键')
    .onTouch((event: TouchEvent) => {
      if (event.type === TouchType.Down) {
        if (!this.escPressed) {
          this.escPressed = true;
          this.sendEscKey(true);
          triggerSoftKeyHaptic(this.keyboardHaptics);
        }
      } else if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
        if (this.escPressed) {
          this.escPressed = false;
          this.sendEscKey(false);
        }
      }
    })
  }

  @Builder
  private toolbarChip(label: string, active: boolean, accessibilityLabel: string, onTap: () => void) {
    Button({ type: ButtonType.Normal }) {
      Text(label)
        .fontSize(this.isPhone ? 11 : 12)
        .fontWeight(FontWeight.Medium)
        .fontColor(active ? this.theme().onPrimary : this.theme().text)
        .maxLines(1)
    }
    .height(this.chipHeight())
    .padding({ left: this.isPhone ? 8 : 10, right: this.isPhone ? 8 : 10 })
    .borderRadius(8)
    .backgroundColor(
      active
        ? this.theme().primary
        : (this.translucent ? hexWithAlpha(this.theme().well, 0xB8) : this.theme().well)
    )
    .border({
      width: 0.8,
      color: active ? this.theme().primary : this.theme().border
    })
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .accessibilityText(accessibilityLabel)
    .onClick(() => onTap())
  }

  @Builder
  private toolbarRow() {
    Row() {
      Row({ space: this.isPhone ? 5 : 7 }) {
        this.escKeyButton()
        this.toolbarChip(
          'F 键行',
          this.includeFunctionRow,
          this.includeFunctionRow ? '隐藏 F 键行' : '显示 F 键行',
          () => this.toggleFunctionRow()
        )
        this.toolbarChip(
          this.osLayout === 'windows' ? 'Win' : 'Mac',
          false,
          this.osLayout === 'windows' ? '当前为 Windows 布局，点击切换为 Mac' : '当前为 Mac 布局，点击切换为 Windows',
          () => this.toggleOsLayout()
        )
      }
      .alignItems(VerticalAlign.Center)

      Blank()

      Row({ space: this.isPhone ? 5 : 7 }) {
        this.toolbarChip(
          this.translucent ? '半透明' : '实色',
          false,
          this.translucent ? '切换为实色背景' : '切换为半透明背景',
          () => this.toggleTranslucent()
        )

        Button({ type: ButtonType.Normal }) {
          Text('收起')
            .fontSize(this.isPhone ? 11 : 12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().onPrimary)
            .maxLines(1)
        }
        .height(this.chipHeight())
        .padding({ left: this.isPhone ? 10 : 12, right: this.isPhone ? 10 : 12 })
        .borderRadius(8)
        .backgroundColor(this.theme().primary)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
        .accessibilityText('收起悬浮键盘')
        .onClick(() => {
          this.onClose();
        })
      }
      .alignItems(VerticalAlign.Center)
    }
    .width('100%')
    .height(this.toolbarHeight())
    .padding({ left: this.isPhone ? 6 : 8, right: this.isPhone ? 6 : 8 })
    .alignItems(VerticalAlign.Center)
    .borderRadius(12)
    .backgroundColor(
      this.translucent
        ? hexWithAlpha(this.theme().bg, 0xB8)
        : this.theme().bg
    )
    .backgroundBlurStyle(
      this.translucent ? BlurStyle.BACKGROUND_THIN : BlurStyle.NONE,
      {
        colorMode: this.theme().isDark ? ThemeColorMode.DARK : ThemeColorMode.LIGHT,
        adaptiveColor: AdaptiveColor.DEFAULT,
        scale: 0.85
      }
    )
    .border({ width: 0.8, color: this.theme().border })
  }

  build() {
    Stack({ alignContent: Alignment.Bottom }) {
      Column({ space: this.isPhone ? 4 : 6 }) {
        this.toolbarRow()

        Column() {
          KeyboardPanel({
            osLayout: this.osLayout,
            includeFunctionRow: this.includeFunctionRow,
            isPhone: this.isPhone,
            keyboardHaptics: this.keyboardHaptics,
            translucentSurface: this.translucent,
            resetToken: this.resetToken + this.localResetToken
          })
        }
        .width('100%')
        .height(this.resolvedKeyboardHeightVp())
      }
      .width('100%')
      .padding({
        left: this.padLeft,
        right: this.padRight,
        bottom: this.padBottom
      })
      .hitTestBehavior(HitTestMode.Default)
      .onTouch(() => {
        // Consume touches inside the keyboard deck so they never pass through to the display canvas.
      })
      .onClick(() => {
        // Consume taps inside the keyboard deck so they never trigger canvas actions.
      })
    }
    .width('100%')
    .height('100%')
    .hitTestBehavior(HitTestMode.None)
    .zIndex(25)
    .onAreaChange((_oldArea: Area, newArea: Area) => {
      const h: number = Number(newArea.height);
      if (Number.isFinite(h) && h > 0) {
        this.containerHeightVp = h;
      }
    })
  }
}
