import {
  DiscoveredLanHost,
  lanTransportDisplayName,
  TrustedLanHost
} from '../deskmate/LanConnectionManager';
import {
  ACCENT_PRESET_STORAGE_KEY,
  APPEARANCE_MODE_STORAGE_KEY,
  CUSTOM_ACCENT_HEX_STORAGE_KEY,
  OinkPalette,
  RADIUS_AVATAR,
  RADIUS_CARD,
  RADIUS_PILL,
  resolveOinkPalette,
  SYSTEM_DARK_MODE_STORAGE_KEY
} from '../deskmate/ThemeTokens';
import {
  HostDeviceItem,
  HostOsType
} from '../deskmate/UiModels';
import { StudioGlyph } from './StudioGlyph';

export type ComputerCardState = 'online' | 'unpaired' | 'offline';

export interface ComputerCardModel {
  id: string;
  name: string;
  os: HostOsType;
  channelTag: string;
  addressText: string;
  statusText: string;
  state: ComputerCardState;
  paired: boolean;
  isActiveSession: boolean;
  lanIp: string;
  lanPort: number;
  lanFingerprint: string;
  recentHost?: HostDeviceItem;
}

@Component
export struct HomeView {
  @Prop compact: boolean = false;
  @Prop isPhone: boolean = false;
  @Prop safeTopVp: number = 0;
  @Prop safeBottomVp: number = 0;
  @Prop linkState: string = 'searching';
  @Prop frameReady: boolean = false;
  @Prop disconnected: boolean = false;
  @Prop peerDisconnected: boolean = false;
  @Prop userDisconnected: boolean = false;
  @Prop fps: number = 0;
  @Prop linkRttMs: number = -1;
  @Prop lanRttMs: number = -1;
  @Prop activeHostName: string = '桌伴电脑主机';
  @Prop activeHostOs: HostOsType = 'desktop';
  @Prop activeTransport: string = 'usb';
  @Prop lanSessionActive: boolean = false;
  @Prop lanHostIp: string = '';
  @Prop lanFingerprint: string = '';
  @Prop lanDiscoveredHosts: Array<DiscoveredLanHost> = [];
  @Prop lanTrustedHosts: Array<TrustedLanHost> = [];
  @Prop lanScanning: boolean = false;
  @Prop lanStatusNotice: string = '';
  @Prop recentHosts: Array<HostDeviceItem> = [];

  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  @State private addSheetOpen: boolean = false;
  @State private addIpDraft: string = '';
  @State private addPortDraft: string = '19820';
  @State private addPinDraft: string = '';
  @State private addExpectedFingerprint: string = '';
  @State private addHostTitle: string = '';

  @State private pickerCard: ComputerCardModel | undefined = undefined;

  onOpenDiagnostics: () => void = () => {};
  onScanLanQr: () => void = () => {};
  onOpenSettings: () => void = () => {};
  onRefreshAll: () => void = () => {};
  onOpenComputerModes: (card: ComputerCardModel) => void = () => {};
  onQuickLaunchComputer: (card: ComputerCardModel) => void = () => {};
  onConnectLanHost: (ip: string, port: number, pin: string, expectedFingerprint: string) => void = () => {};
  onReconnectUsb: () => void = () => {};
  onDisconnectActive: () => void = () => {};
  onForgetLanHost: (fingerprint: string) => void = () => {};
  onRemoveRecentHost: (host: HostDeviceItem) => void = () => {};

  private theme(): OinkPalette {
    return resolveOinkPalette(
      this.appearanceMode,
      this.systemDark,
      this.accentPreset,
      this.customAccentHex
    );
  }

  private themeKey(): string {
    return `${this.appearanceMode}:${this.systemDark ? 1 : 0}:${this.accentPreset}:${this.customAccentHex}`;
  }

  private normalizeOsFromTag(tag: string): HostOsType {
    const lower: string = tag.toLowerCase();
    if (lower.includes('mac') || lower.includes('darwin')) {
      return 'macos';
    }
    if (lower.includes('win')) {
      return 'windows';
    }
    return 'desktop';
  }

  private buildComputerCards(): Array<ComputerCardModel> {
    const cards: Array<ComputerCardModel> = [];
    const seenKeys: Set<string> = new Set<string>();
    const activeOnline: boolean = this.linkState === 'connected' && !this.disconnected;

    if (activeOnline) {
      const isLan: boolean = this.lanSessionActive || this.activeTransport.startsWith('lan');
      const rtt: number = isLan ? this.lanRttMs : this.linkRttMs;
      const rttLabel: string = rtt >= 0 ? ` · ${rtt.toFixed(1)}ms` : '';
      const fpsLabel: string = this.frameReady && this.fps > 0 ? ` · ${this.fps}Hz` : '';
      const addr: string = isLan
        ? (this.lanHostIp.length > 0 ? `${this.lanHostIp}:19820` : lanTransportDisplayName(this.activeTransport))
        : 'USB 直连通道';
      const statusStr: string = this.frameReady
        ? `已就绪${fpsLabel}${rttLabel}`
        : (isLan ? '局域网已连接 · 协商中' : 'USB 已连接 · 准备中');

      cards.push({
        id: isLan ? `active-lan:${this.lanFingerprint.length > 0 ? this.lanFingerprint : this.lanHostIp}` : 'active-usb',
        name: this.activeHostName,
        os: this.activeHostOs,
        channelTag: isLan ? 'LAN' : 'USB',
        addressText: addr,
        statusText: statusStr,
        state: 'online',
        paired: true,
        isActiveSession: true,
        lanIp: isLan ? this.lanHostIp : '',
        lanPort: 19820,
        lanFingerprint: isLan ? this.lanFingerprint : ''
      });
      if (isLan && this.lanHostIp.length > 0) {
        seenKeys.add(`ip:${this.lanHostIp}`);
      }
      if (isLan && this.lanFingerprint.length > 0) {
        seenKeys.add(`fp:${this.lanFingerprint}`);
      }
      seenKeys.add(`name:${this.activeHostName.trim().toLowerCase()}`);
    }

    for (let i: number = 0; i < this.lanDiscoveredHosts.length; i++) {
      const host: DiscoveredLanHost = this.lanDiscoveredHosts[i];
      const ipKey: string = `ip:${host.ip}`;
      const fpKey: string = host.fingerprint.length > 0 ? `fp:${host.fingerprint}` : '';
      if (seenKeys.has(ipKey) || (fpKey.length > 0 && seenKeys.has(fpKey))) {
        continue;
      }
      seenKeys.add(ipKey);
      if (fpKey.length > 0) {
        seenKeys.add(fpKey);
      }
      seenKeys.add(`name:${host.hostName.trim().toLowerCase()}`);

      cards.push({
        id: `lan:${host.fingerprint.length > 0 ? host.fingerprint : host.ip}`,
        name: host.hostName,
        os: this.normalizeOsFromTag(host.osTag),
        channelTag: 'LAN',
        addressText: `${host.ip}:${host.tcpPort}`,
        statusText: host.trusted ? '局域网在线 · 已配对' : '待配对 · 点击输入 6 位码',
        state: host.trusted ? 'online' : 'unpaired',
        paired: host.trusted,
        isActiveSession: false,
        lanIp: host.ip,
        lanPort: host.tcpPort,
        lanFingerprint: host.fingerprint
      });
    }

    for (let i: number = 0; i < this.lanTrustedHosts.length; i++) {
      const trusted: TrustedLanHost = this.lanTrustedHosts[i];
      const fpKey: string = `fp:${trusted.fingerprint}`;
      const nameKey: string = `name:${trusted.name.trim().toLowerCase()}`;
      if (seenKeys.has(fpKey) || seenKeys.has(nameKey)) {
        continue;
      }
      seenKeys.add(fpKey);
      seenKeys.add(nameKey);
      cards.push({
        id: `trusted:${trusted.fingerprint}`,
        name: trusted.name,
        os: 'desktop',
        channelTag: 'LAN',
        addressText: trusted.fingerprint.length > 10 ? `指纹 ${trusted.fingerprint.substring(0, 10)}` : '已配对主机',
        statusText: '离线',
        state: 'offline',
        paired: true,
        isActiveSession: false,
        lanIp: '',
        lanPort: 19820,
        lanFingerprint: trusted.fingerprint
      });
    }

    for (let i: number = 0; i < this.recentHosts.length; i++) {
      const recent: HostDeviceItem = this.recentHosts[i];
      const nameKey: string = `name:${recent.name.trim().toLowerCase()}`;
      if (seenKeys.has(nameKey)) {
        continue;
      }
      seenKeys.add(nameKey);
      const isUsbRecent: boolean = recent.channel !== 'lan';
      const usbDisconnectedHint: boolean = isUsbRecent && (this.disconnected || this.linkState === 'error');
      cards.push({
        id: `recent:${recent.id}`,
        name: recent.name,
        os: recent.os,
        channelTag: isUsbRecent ? 'USB' : 'LAN',
        addressText: recent.lastResolution.length > 0 ? recent.lastResolution : '上次连接记录',
        statusText: usbDisconnectedHint ? '已断开 · 点击重连' : '离线',
        state: 'offline',
        paired: true,
        isActiveSession: false,
        lanIp: '',
        lanPort: 19820,
        lanFingerprint: '',
        recentHost: recent
      });
    }

    return cards;
  }

  private onlineCount(cards: Array<ComputerCardModel>): number {
    let count: number = 0;
    for (let i: number = 0; i < cards.length; i++) {
      if (cards[i].state === 'online' || cards[i].state === 'unpaired') {
        count += 1;
      }
    }
    return count;
  }

  private cardRows(cards: Array<ComputerCardModel>): Array<Array<ComputerCardModel>> {
    const cols: number = this.compact ? 1 : 2;
    const rows: Array<Array<ComputerCardModel>> = [];
    for (let i: number = 0; i < cards.length; i += cols) {
      rows.push(cards.slice(i, i + cols));
    }
    return rows;
  }

  private openAddSheet(ip: string = '', port: number = 19820, fingerprint: string = '', title: string = ''): void {
    this.addIpDraft = ip;
    this.addPortDraft = port > 0 ? `${port}` : '19820';
    this.addPinDraft = '';
    this.addExpectedFingerprint = fingerprint;
    this.addHostTitle = title;
    this.addSheetOpen = true;
  }

  private submitAddLanHost(): void {
    const ip: string = this.addIpDraft.trim();
    const portNum: number = parseInt(this.addPortDraft.trim(), 10);
    const port: number = Number.isFinite(portNum) && portNum > 0 && portNum <= 65535 ? portNum : 19820;
    const pin: string = this.addPinDraft.trim();
    const fp: string = this.addExpectedFingerprint.trim();
    this.addSheetOpen = false;
    this.onConnectLanHost(ip, port, pin, fp);
  }

  private handleCardTap(card: ComputerCardModel): void {
    if (card.state === 'online' && card.paired) {
      this.onOpenComputerModes(card);
      return;
    }
    if (card.state === 'unpaired') {
      this.openAddSheet(card.lanIp, card.lanPort, card.lanFingerprint, card.name);
      return;
    }
    if (card.state === 'offline' && card.channelTag === 'USB' && card.recentHost !== undefined) {
      this.onReconnectUsb();
      return;
    }
    this.pickerCard = card;
  }

  private osGlyphName(os: HostOsType): string {
    if (os === 'macos') {
      return 'macos';
    }
    if (os === 'windows') {
      return 'windows';
    }
    return 'display';
  }

  private osGlyphColor(os: HostOsType, palette: OinkPalette): string {
    if (os === 'windows') {
      return '#0078D4';
    }
    return palette.text;
  }

  @Builder
  private topCircleButton(glyphName: string, label: string, onTap: () => void) {
    Button({ type: ButtonType.Circle }) {
      StudioGlyph({
        name: glyphName,
        glyphSize: 18,
        color: this.theme().text,
        strokeWidth: 1.9
      })
    }
    .width(42)
    .height(42)
    .backgroundColor(this.theme().surface)
    .border({ width: 1, color: this.theme().border })
    .accessibilityText(label)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
    .onClick(onTap)
  }

  @Builder
  private computerCard(card: ComputerCardModel) {
    Row({ space: 13 }) {
      // Left 52vp OS avatar square
      Stack({ alignContent: Alignment.Center }) {
        StudioGlyph({
          name: this.osGlyphName(card.os),
          glyphSize: 22,
          color: this.osGlyphColor(card.os, this.theme()),
          strokeWidth: 1.8
        })
      }
      .width(52)
      .height(52)
      .borderRadius(RADIUS_AVATAR)
      .backgroundColor(this.theme().well)
      .flexShrink(0)

      // Middle computer info
      Column({ space: 4 }) {
        Text(card.name)
          .fontSize(15)
          .fontWeight(FontWeight.Bold)
          .fontColor(card.state === 'offline' ? this.theme().text2 : this.theme().text)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .width('100%')

        Row({ space: 6 }) {
          if (card.channelTag.length > 0) {
            Text(card.channelTag)
              .fontSize(10)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().primaryDeep)
              .padding({ left: 6, right: 6, top: 1.5, bottom: 1.5 })
              .backgroundColor(this.theme().primarySoft)
              .borderRadius(5)
              .flexShrink(0)
          }

          Text(card.addressText)
            .fontSize(12)
            .fontColor(this.theme().text2)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .layoutWeight(1)
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        Row({ space: 7 }) {
          Stack({ alignContent: Alignment.Center }) {
            if (card.state !== 'offline') {
              Row()
                .width(14)
                .height(14)
                .borderRadius(7)
                .backgroundColor(card.state === 'online' ? this.theme().onlineSoft : this.theme().unpairedSoft)
            }
            Row()
              .width(8)
              .height(8)
              .borderRadius(4)
              .backgroundColor(
                card.state === 'online'
                  ? this.theme().online
                  : (card.state === 'unpaired' ? this.theme().unpaired : this.theme().offline)
              )
          }
          .width(14)
          .height(14)
          .flexShrink(0)

          Text(card.statusText)
            .fontSize(11.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(
              card.state === 'online'
                ? this.theme().onlineText
                : (card.state === 'unpaired' ? this.theme().unpaired : this.theme().offline)
            )
            .fontFeature('"tnum" 1')
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .layoutWeight(1)
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)
        .margin({ top: 2 })
      }
      .layoutWeight(1)
      .alignItems(HorizontalAlign.Start)

      // Right action: 44vp quick-launch play button or chevron
      if (card.state === 'online' && card.paired) {
        Button({ type: ButtonType.Circle }) {
          StudioGlyph({
            name: 'play-solid',
            glyphSize: 16,
            color: this.theme().onInv
          })
        }
        .width(44)
        .height(44)
        .backgroundColor(this.theme().inv)
        .flexShrink(0)
        .accessibilityText(`快速连接 ${card.name}`)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.93 })
        .onClick(() => {
          this.onQuickLaunchComputer(card);
        })
      } else {
        StudioGlyph({
          name: 'chevron-right',
          glyphSize: 18,
          color: this.theme().text3,
          strokeWidth: 2
        })
      }
    }
    .width('100%')
    .padding(15)
    .backgroundColor(this.theme().card)
    .border({
      width: card.isActiveSession ? 1.5 : 1,
      color: card.isActiveSession ? this.theme().primary : this.theme().border
    })
    .borderRadius(RADIUS_CARD)
    .opacity(card.state === 'offline' ? 0.66 : 1.0)
    .alignItems(VerticalAlign.Center)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.985 })
    .onClick(() => this.handleCardTap(card))
    .gesture(
      LongPressGesture({ repeat: false, duration: 420 })
        .onAction(() => {
          this.pickerCard = card;
        })
    )
  }

  @Builder
  private emptyStateCard() {
    Column({ space: 12 }) {
      Stack({ alignContent: Alignment.Center }) {
        StudioGlyph({
          name: 'logo',
          glyphSize: 24,
          color: this.theme().primaryDeep,
          strokeWidth: 2
        })
      }
      .width(52)
      .height(52)
      .borderRadius(RADIUS_AVATAR)
      .backgroundColor(this.theme().primarySoft)

      Text(this.lanScanning ? '正在搜索局域网电脑…' : '暂无可用电脑')
        .fontSize(16)
        .fontWeight(FontWeight.Bold)
        .fontColor(this.theme().text)

      Text('插入 USB-C 数据线直连，或点击下方「+」扫码 / 输入局域网 IP 配对')
        .fontSize(12.5)
        .lineHeight(18)
        .fontColor(this.theme().text2)
        .textAlign(TextAlign.Center)
        .constraintSize({ maxWidth: 320 })

      Row({ space: 10 }) {
        Button('扫码直连', { type: ButtonType.Capsule })
          .height(36)
          .padding({ left: 16, right: 16 })
          .fontSize(12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().onPrimary)
          .backgroundColor(this.theme().primary)
          .onClick(() => this.onScanLanQr())

        Button('手动添加', { type: ButtonType.Capsule })
          .height(36)
          .padding({ left: 16, right: 16 })
          .fontSize(12.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text)
          .backgroundColor(this.theme().well)
          .onClick(() => this.openAddSheet())
      }
      .margin({ top: 4 })
    }
    .width('100%')
    .padding({ top: 36, bottom: 36, left: 20, right: 20 })
    .backgroundColor(this.theme().card)
    .border({ width: 1, color: this.theme().border })
    .borderRadius(RADIUS_CARD)
    .alignItems(HorizontalAlign.Center)
  }

  @Builder
  private addLanHostOverlay() {
    Stack({ alignContent: Alignment.Bottom }) {
      Column()
        .width('100%')
        .height('100%')
        .backgroundColor('#66000000')
        .onClick(() => {
          this.addSheetOpen = false;
        })

      Column({ space: 14 }) {
        Row() {
          Text(this.addHostTitle.length > 0 ? `配对 ${this.addHostTitle}` : '添加局域网电脑')
            .fontSize(17)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.theme().text)
          Blank()
          Button({ type: ButtonType.Circle }) {
            StudioGlyph({ name: 'close', glyphSize: 16, color: this.theme().text2 })
          }
          .width(32)
          .height(32)
          .backgroundColor(this.theme().well)
          .onClick(() => {
            this.addSheetOpen = false;
          })
        }
        .width('100%')

        Column({ space: 8 }) {
          Text('局域网私网 IP')
            .fontSize(12)
            .fontColor(this.theme().text2)
          Row({ space: 8 }) {
            TextInput({ placeholder: '例如 192.168.1.10', text: this.addIpDraft })
              .layoutWeight(1)
              .height(42)
              .fontSize(14)
              .fontColor(this.theme().text)
              .placeholderColor(this.theme().text3)
              .backgroundColor(this.theme().well)
              .borderRadius(12)
              .padding({ left: 12, right: 12 })
              .onChange((val: string) => {
                this.addIpDraft = val;
              })

            TextInput({ placeholder: '端口', text: this.addPortDraft })
              .width(84)
              .height(42)
              .fontSize(14)
              .type(InputType.Number)
              .fontColor(this.theme().text)
              .placeholderColor(this.theme().text3)
              .backgroundColor(this.theme().well)
              .borderRadius(12)
              .padding({ left: 10, right: 10 })
              .onChange((val: string) => {
                this.addPortDraft = val;
              })
          }
          .width('100%')
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)

        Column({ space: 8 }) {
          Text('6 位配对码（已信任电脑可留空）')
            .fontSize(12)
            .fontColor(this.theme().text2)
          TextInput({ placeholder: '输入电脑端显示的 6 位数字码', text: this.addPinDraft })
            .width('100%')
            .height(42)
            .fontSize(14)
            .maxLength(6)
            .type(InputType.Number)
            .fontColor(this.theme().text)
            .placeholderColor(this.theme().text3)
            .backgroundColor(this.theme().well)
            .borderRadius(12)
            .padding({ left: 12, right: 12 })
            .onChange((val: string) => {
              this.addPinDraft = val;
            })
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)

        Row({ space: 10 }) {
          Button({ type: ButtonType.Normal }) {
            Row({ space: 6 }) {
              StudioGlyph({ name: 'scan', glyphSize: 16, color: this.theme().text })
              Text('系统扫码')
                .fontSize(13.5)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.theme().text)
            }
          }
          .height(44)
          .padding({ left: 16, right: 16 })
          .backgroundColor(this.theme().well)
          .borderRadius(12)
          .onClick(() => {
            this.addSheetOpen = false;
            this.onScanLanQr();
          })

          Button('连接并配对', { type: ButtonType.Normal })
            .layoutWeight(1)
            .height(44)
            .fontSize(14)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.theme().onPrimary)
            .backgroundColor(this.theme().primary)
            .borderRadius(12)
            .onClick(() => this.submitAddLanHost())
        }
        .width('100%')
        .margin({ top: 4 })
      }
      .width('100%')
      .constraintSize({ maxWidth: 480 })
      .padding({
        left: 20,
        right: 20,
        top: 18,
        bottom: Math.max(20, this.safeBottomVp + 14)
      })
      .backgroundColor(this.theme().cardSolid)
      .borderRadius({ topLeft: 22, topRight: 22 })
      .border({ width: { top: 1 }, color: this.theme().border })
    }
    .width('100%')
    .height('100%')
    .zIndex(30)
  }

  @Builder
  private optionPickerOverlay(card: ComputerCardModel) {
    Stack({ alignContent: Alignment.Bottom }) {
      Column()
        .width('100%')
        .height('100%')
        .backgroundColor('#66000000')
        .onClick(() => {
          this.pickerCard = undefined;
        })

      Column({ space: 10 }) {
        Column({ space: 3 }) {
          Text(card.name)
            .fontSize(16)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.theme().text)
          Text(`${card.channelTag} · ${card.addressText} · ${card.statusText}`)
            .fontSize(12)
            .fontColor(this.theme().text2)
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)
        .padding({ bottom: 4 })

        if (!card.paired || card.state === 'unpaired') {
          this.pickerOptionRow('输入 6 位码配对', this.theme().text, () => {
            this.pickerCard = undefined;
            this.openAddSheet(card.lanIp, card.lanPort, card.lanFingerprint, card.name);
          })
          this.pickerOptionRow('扫描二维码配对', this.theme().text, () => {
            this.pickerCard = undefined;
            this.onScanLanQr();
          })
        }

        if (card.state === 'online' && card.paired) {
          this.pickerOptionRow('选择工作模式', this.theme().text, () => {
            this.pickerCard = undefined;
            this.onOpenComputerModes(card);
          })
        }

        if (card.state === 'offline' && card.channelTag === 'USB') {
          this.pickerOptionRow('重新连接 USB', this.theme().primaryDeep, () => {
            this.pickerCard = undefined;
            this.onReconnectUsb();
          })
        }

        this.pickerOptionRow('查看连接状态', this.theme().text, () => {
          this.pickerCard = undefined;
          this.onOpenDiagnostics();
        })

        if (card.isActiveSession) {
          this.pickerOptionRow('断开当前连接', this.theme().danger, () => {
            this.pickerCard = undefined;
            this.onDisconnectActive();
          })
        }

        if (card.lanFingerprint.length > 0) {
          this.pickerOptionRow('忘记此设备', this.theme().danger, () => {
            const fp: string = card.lanFingerprint;
            this.pickerCard = undefined;
            this.onForgetLanHost(fp);
          })
        } else if (card.recentHost !== undefined) {
          this.pickerOptionRow('忘记此设备', this.theme().danger, () => {
            const recent: HostDeviceItem | undefined = card.recentHost;
            this.pickerCard = undefined;
            if (recent !== undefined) {
              this.onRemoveRecentHost(recent);
            }
          })
        }

        Button('取消', { type: ButtonType.Normal })
          .width('100%')
          .height(44)
          .fontSize(14)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text2)
          .backgroundColor(this.theme().well)
          .borderRadius(12)
          .margin({ top: 2 })
          .onClick(() => {
            this.pickerCard = undefined;
          })
      }
      .width('100%')
      .constraintSize({ maxWidth: 460 })
      .padding({
        left: 18,
        right: 18,
        top: 18,
        bottom: Math.max(18, this.safeBottomVp + 12)
      })
      .backgroundColor(this.theme().cardSolid)
      .borderRadius({ topLeft: 22, topRight: 22 })
      .border({ width: { top: 1 }, color: this.theme().border })
    }
    .width('100%')
    .height('100%')
    .zIndex(30)
  }

  @Builder
  private pickerOptionRow(title: string, color: string, onTap: () => void) {
    Button(title, { type: ButtonType.Normal })
      .width('100%')
      .height(44)
      .fontSize(14)
      .fontWeight(FontWeight.Medium)
      .fontColor(color)
      .backgroundColor(this.theme().surface)
      .border({ width: 1, color: this.theme().border })
      .borderRadius(12)
      .onClick(onTap)
  }

  @Builder
  private homeMainContent(cards: Array<ComputerCardModel>, onlineTotal: number) {
    // Moonlight V+ Top Bar
    Row({ space: 10 }) {
      Row({ space: 12 }) {
        Stack({ alignContent: Alignment.Center }) {
          StudioGlyph({
            name: 'logo',
            glyphSize: 20,
            color: this.theme().primary,
            strokeWidth: 2.1
          })
        }
        .width(44)
        .height(44)
        .borderRadius(13)
        .backgroundColor(this.theme().card)
        .border({ width: 1, color: this.theme().border })
        .flexShrink(0)

        Column({ space: 3 }) {
          Text('桌伴副屏')
            .fontSize(20)
            .fontWeight(FontWeight.Bold)
            .letterSpacing(-0.4)
            .fontColor(this.theme().text)
            .maxLines(1)

          Row({ space: 5 }) {
            Row()
              .width(6)
              .height(6)
              .borderRadius(3)
              .backgroundColor(
                onlineTotal > 0
                  ? this.theme().online
                  : this.theme().offline
              )
            Text(`${onlineTotal} 在线`)
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(
                onlineTotal > 0
                  ? this.theme().onlineText
                  : this.theme().text2
              )
            Text(`/ ${cards.length} 台电脑`)
              .fontSize(11.5)
              .fontColor(this.theme().text2)
          }
          .alignItems(VerticalAlign.Center)
        }
        .alignItems(HorizontalAlign.Start)
      }
      .layoutWeight(1)
      .alignItems(VerticalAlign.Center)

      Row({ space: 8 }) {
        this.topCircleButton('diagnostics', '连接状态', () => this.onOpenDiagnostics())
        this.topCircleButton('scan', '扫码直连', () => this.onScanLanQr())
        this.topCircleButton('settings', '设置', () => this.onOpenSettings())
      }
      .alignItems(VerticalAlign.Center)
    }
    .width('100%')
    .constraintSize({ maxWidth: 1040 })
    .padding({
      left: 18,
      right: 18,
      top: Math.max(this.safeTopVp + 8, 14),
      bottom: 12
    })

    // Scrollable Computer Grid / List
    Scroll() {
      Column({ space: 12 }) {
        if (this.lanStatusNotice.length > 0) {
          Row({ space: 8 }) {
            Row()
              .width(6)
              .height(6)
              .borderRadius(3)
              .backgroundColor(this.theme().unpaired)
            Text(this.lanStatusNotice)
              .fontSize(12)
              .fontColor(this.theme().text)
              .layoutWeight(1)
          }
          .width('100%')
          .padding({ left: 12, right: 12, top: 9, bottom: 9 })
          .backgroundColor(this.theme().unpairedSoft)
          .borderRadius(12)
        }

        if (cards.length === 0) {
          this.emptyStateCard()
        } else {
          Column({ space: this.compact ? 11 : 12 }) {
            ForEach(
              this.cardRows(cards),
              (row: Array<ComputerCardModel>, rowIndex: number) => {
                Row({ space: 12 }) {
                  ForEach(
                    row,
                    (card: ComputerCardModel) => {
                      Column() {
                        this.computerCard(card)
                      }
                      .layoutWeight(1)
                    },
                    (card: ComputerCardModel) =>
                      `${card.id}:${card.state}:${card.paired}:${card.isActiveSession}:${card.statusText}:${card.lanIp}:${this.themeKey()}`
                  )
                  if (!this.compact && row.length < 2) {
                    Blank().layoutWeight(1)
                  }
                }
                .width('100%')
                .alignItems(VerticalAlign.Top)
              },
              (row: Array<ComputerCardModel>, rowIndex: number) =>
                `pc-row-${this.compact ? '1' : '2'}-${rowIndex}:${row.map((c: ComputerCardModel) => `${c.id}:${c.state}:${c.paired ? 1 : 0}:${c.isActiveSession ? 1 : 0}:${c.statusText}:${c.addressText}`).join('|')}:${this.themeKey()}`
            )
          }
          .width('100%')
        }
      }
      .width('100%')
      .constraintSize({ maxWidth: 1040 })
      .padding({ left: 18, right: 18, top: 2, bottom: 16 })
    }
    .width('100%')
    .layoutWeight(1)
    .align(Alignment.Top)
    .edgeEffect(EdgeEffect.Spring)
    .scrollBar(BarState.Off)
  }

  @Builder
  private homeWithCards(cards: Array<ComputerCardModel>) {
    this.homeMainContent(cards, this.onlineCount(cards))
  }

  build() {
    Stack({ alignContent: Alignment.TopStart }) {
      Column() {
        this.homeWithCards(this.buildComputerCards())

        // Moonlight V+ Centered 3-Circle BottomBar
        Row({ space: 24 }) {
          Button({ type: ButtonType.Circle }) {
            StudioGlyph({
              name: 'refresh',
              glyphSize: 18,
              color: this.lanScanning ? this.theme().primaryDeep : this.theme().text2,
              strokeWidth: 2
            })
          }
          .width(44)
          .height(44)
          .backgroundColor(this.theme().surface)
          .border({ width: 1, color: this.theme().border })
          .accessibilityText('刷新电脑列表')
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.93 })
          .onClick(() => this.onRefreshAll())

          Button({ type: ButtonType.Circle }) {
            StudioGlyph({
              name: 'plus',
              glyphSize: 22,
              color: this.theme().onPrimary,
              strokeWidth: 2.3
            })
          }
          .width(56)
          .height(56)
          .backgroundColor(this.theme().primary)
          .accessibilityText('添加局域网电脑')
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.93 })
          .onClick(() => this.openAddSheet())

          Button({ type: ButtonType.Circle }) {
            StudioGlyph({
              name: 'diagnostics',
              glyphSize: 18,
              color: this.theme().text2,
              strokeWidth: 2
            })
          }
          .width(44)
          .height(44)
          .backgroundColor(this.theme().surface)
          .border({ width: 1, color: this.theme().border })
          .accessibilityText('连接状态')
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.93 })
          .onClick(() => this.onOpenDiagnostics())
        }
        .width('100%')
        .justifyContent(FlexAlign.Center)
        .alignItems(VerticalAlign.Center)
        .padding({
          top: 8,
          bottom: Math.max(16, this.safeBottomVp + 10)
        })
      }
      .width('100%')
      .height('100%')
      .backgroundColor(this.theme().bg)
      .alignItems(HorizontalAlign.Center)

      if (this.addSheetOpen) {
        this.addLanHostOverlay()
      }

      if (this.pickerCard !== undefined) {
        this.optionPickerOverlay(this.pickerCard)
      }
    }
    .width('100%')
    .height('100%')
  }
}
