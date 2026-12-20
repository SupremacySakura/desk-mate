import {
  DISPLAY_IME_SENTINEL,
  processDisplayImeChange,
  processDisplayImeSubmit
} from '../deskmate/DisplayImeHelper';
import {
  ACCENT_PRESET_STORAGE_KEY,
  APPEARANCE_MODE_STORAGE_KEY,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  OinkPalette,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY
} from '../deskmate/ThemeTokens';

export type DisplayImeSpecialKey = 'backspace' | 'enter' | 'escape' | 'tab';

@Component
export struct DisplayImeBar {
  @Prop isPhone: boolean = false;
  @Prop hostSupportsTextInput: boolean = false;
  @Prop padLeft: number = 14;
  @Prop padRight: number = 14;
  @Prop padBottom: number = 10;

  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  onCommitText: (text: string) => void = () => {};
  onSendSpecialKey: (key: DisplayImeSpecialKey) => void = () => {};
  onClose: () => void = () => {};

  @State private draft: string = DISPLAY_IME_SENTINEL;
  @State private isComposing: boolean = false;
  private inputController: TextInputController = new TextInputController();
  private suppressChange: boolean = false;
  private focusTimer: number = -1;

  aboutToAppear(): void {
    this.draft = DISPLAY_IME_SENTINEL;
    this.isComposing = false;
    this.focusTimer = setTimeout(() => {
      this.focusTimer = -1;
      try {
        focusControl.requestFocus('deskmate_display_ime_input');
      } catch (_err) {
        // Focus may fail if the component is already tearing down.
      }
    }, 40);
  }

  aboutToDisappear(): void {
    if (this.focusTimer >= 0) {
      clearTimeout(this.focusTimer);
      this.focusTimer = -1;
    }
  }

  private theme(): OinkPalette {
    return resolveOinkPalette(
      this.appearanceMode,
      this.systemDark,
      this.accentPreset,
      this.customAccentHex
    );
  }

  private resetDraftToSentinel(): void {
    this.suppressChange = true;
    this.draft = DISPLAY_IME_SENTINEL;
    this.isComposing = false;
    setTimeout(() => {
      this.suppressChange = false;
    }, 0);
  }

  private placeholderLabel(): string {
    return this.hostSupportsTextInput
      ? '系统输入法直打电脑（选词即上屏）'
      : '旧版电脑端仅支持英文按键…';
  }

  @Builder
  private quickKeyButton(label: string, key: DisplayImeSpecialKey) {
    Button({ type: ButtonType.Normal }) {
      Text(label)
        .fontSize(this.isPhone ? 11.5 : 12)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.theme().isDark ? '#F4F4F6' : '#1F1E1C')
    }
    .height(this.isPhone ? 32 : 34)
    .padding({ left: this.isPhone ? 8 : 10, right: this.isPhone ? 8 : 10 })
    .borderRadius(9)
    .backgroundColor(this.theme().isDark ? '#2B2A27' : '#E7E4DD')
    .border({ width: 0.6, color: this.theme().border })
    .focusable(false)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
    .onClick(() => {
      this.onSendSpecialKey(key);
    })
  }

  build() {
    Stack({ alignContent: Alignment.Bottom }) {
      Row({ space: 8 }) {
        Stack({ alignContent: Alignment.Start }) {
          if (this.draft === DISPLAY_IME_SENTINEL && !this.isComposing) {
            Text(this.placeholderLabel())
              .fontSize(this.isPhone ? 12.5 : 13)
              .fontColor(this.theme().isDark ? '#9E9B95' : '#6E6B64')
              .maxLines(1)
              .padding({ left: 12, right: 10 })
              .hitTestBehavior(HitTestMode.None)
          }

          TextInput({
            text: $$this.draft,
            placeholder: '',
            controller: this.inputController
          })
            .id('deskmate_display_ime_input')
            .layoutWeight(1)
            .width('100%')
            .height(this.isPhone ? 34 : 36)
            .fontSize(this.isPhone ? 13 : 13.5)
            .fontColor(this.theme().isDark ? '#F4F4F6' : '#1F1E1C')
            .caretColor(this.theme().primary)
            .backgroundColor(Color.Transparent)
            .padding({ left: 10, right: 10, top: 4, bottom: 4 })
            .enterKeyType(EnterKeyType.Send)
            .onChange((value: string, previewText?: PreviewText) => {
              if (this.suppressChange && value === DISPLAY_IME_SENTINEL) {
                return;
              }
              const hasPreview: boolean =
                previewText !== undefined && previewText.value.length > 0;
              const res = processDisplayImeChange(value, hasPreview);
              if (res.kind === 'composing') {
                this.isComposing = true;
                this.draft = res.resetValue;
                return;
              }
              this.isComposing = false;
              if (res.kind === 'commit') {
                this.draft = value;
                this.onCommitText(res.text);
                this.resetDraftToSentinel();
                return;
              }
              if (res.kind === 'backspace') {
                this.draft = '';
                this.onSendSpecialKey('backspace');
                this.resetDraftToSentinel();
                return;
              }
              if (this.draft !== res.resetValue) {
                this.resetDraftToSentinel();
              }
            })
            .onSubmit((_enterKey: EnterKeyType, event: SubmitEvent) => {
              event.keepEditableState();
              const res = processDisplayImeSubmit(this.draft, this.isComposing);
              if (res.kind === 'ignore') {
                return;
              }
              if (res.kind === 'commit') {
                this.onCommitText(res.text);
                this.resetDraftToSentinel();
                return;
              }
              this.onSendSpecialKey('enter');
            })
        }
        .layoutWeight(1)
        .height(this.isPhone ? 34 : 36)
        .borderRadius(10)
        .backgroundColor(this.theme().isDark ? '#242320' : '#ECE9E3')
        .border({ width: 0.8, color: this.theme().primary })

        Row({ space: 6 }) {
          this.quickKeyButton('退格', 'backspace')
          this.quickKeyButton('回车', 'enter')
          this.quickKeyButton('Esc', 'escape')
          this.quickKeyButton('Tab', 'tab')

          Button({ type: ButtonType.Normal }) {
            Text('收起')
              .fontSize(this.isPhone ? 11.5 : 12)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().onPrimary)
          }
          .height(this.isPhone ? 32 : 34)
          .padding({ left: this.isPhone ? 9 : 12, right: this.isPhone ? 9 : 12 })
          .borderRadius(9)
          .backgroundColor(this.theme().primary)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => {
            this.inputController.stopEditing();
            this.onClose();
          })
        }
        .alignItems(VerticalAlign.Center)
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)
      .padding({
        left: this.isPhone ? 8 : 10,
        right: this.isPhone ? 8 : 10,
        top: this.isPhone ? 6 : 8,
        bottom: this.isPhone ? 6 : 8
      })
      .borderRadius(14)
      .backgroundColor(this.theme().isDark ? '#E61E1D1B' : '#EBF5F3EF')
      .backgroundBlurStyle(BlurStyle.BACKGROUND_THICK, {
        colorMode: this.theme().isDark ? ThemeColorMode.DARK : ThemeColorMode.LIGHT,
        adaptiveColor: AdaptiveColor.DEFAULT,
        scale: 0.9
      })
      .border({ width: 0.8, color: this.theme().border })
      .shadow({ radius: 18, color: '#38000000', offsetX: 0, offsetY: 6 })
      .margin({
        left: this.padLeft,
        right: this.padRight,
        bottom: this.padBottom
      })
      .onClick(() => {
        // Consume taps on the IME bar so they do not leak into the display canvas.
      })
    }
    .width('100%')
    .height('100%')
    .hitTestBehavior(HitTestMode.None)
    .zIndex(25)
  }
}
