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
  defaultHarmonyModeOrder,
  harmonyModeLaunchTitle,
  HostDeviceItem,
  HostOsType,
  isValidHarmonyModeEntry,
  lookupPerHostLastMode,
  ModeLaunchEntryId
} from '../deskmate/UiModels';
import { StudioGlyph } from './StudioGlyph';

export type ComputerCardState = 'online' | 'unpaired' | 'offline';

export interface ComputerCardModel {
  id: string;
  hostIdentityId?: string;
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

export const EMPTY_COMPUTER_CARD: ComputerCardModel = {
  id: '',
  name: '',
  os: 'desktop',
  channelTag: '',
  addressText: '',
  statusText: '',
  state: 'offline',
  paired: false,
  isActiveSession: false,
  lanIp: '',
  lanPort: 19820,
  lanFingerprint: ''
};

function homeOsGlyphName(os: HostOsType): string {
  if (os === 'macos') {
    return 'macos';
  }
  if (os === 'windows') {
    return 'windows';
  }
  return 'display';
}

function homeOsGlyphColor(os: HostOsType, palette: OinkPalette): string {
  if (os === 'windows') {
    return '#0078D4';
  }
  return palette.text;
}

@Component
struct HomeComputerCard {
  @Prop cardKey: string = '';
  @Prop card: ComputerCardModel = EMPTY_COMPUTER_CARD;
  @Consume('homeComputerCards') allCards: Array<ComputerCardModel>;
  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  onTap: (card: ComputerCardModel) => void = () => {};
  onQuickLaunch: (card: ComputerCardModel) => void = () => {};
  onLongPress: (card: ComputerCardModel) => void = () => {};

  private currentCard(): ComputerCardModel {
    if (this.cardKey.length > 0) {
      for (let i: number = 0; i < this.allCards.length; i++) {
        const candidate: ComputerCardModel = this.allCards[i];
        if (`${candidate.id}:${candidate.channelTag}` === this.cardKey) {
          return candidate;
        }
      }
    }
    return this.card;
  }

  private theme(): OinkPalette {
    return resolveOinkPalette(
      this.appearanceMode,
      this.systemDark,
      this.accentPreset,
      this.customAccentHex
    );
  }

  build() {
    Row({ space: 13 }) {
      // Left 52vp OS avatar square
      Stack({ alignContent: Alignment.Center }) {
        StudioGlyph({
          name: homeOsGlyphName(this.currentCard().os),
          glyphSize: 22,
          color: homeOsGlyphColor(this.currentCard().os, this.theme()),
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
        Text(this.currentCard().name)
          .fontSize(15)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.currentCard().state === 'offline' ? this.theme().text2 : this.theme().text)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .width('100%')

        Row({ space: 6 }) {
          if (this.currentCard().channelTag.length > 0) {
            Text(this.currentCard().channelTag)
              .fontSize(10)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().primaryDeep)
              .padding({ left: 6, right: 6, top: 1.5, bottom: 1.5 })
              .backgroundColor(this.theme().primarySoft)
              .borderRadius(5)
              .maxLines(1)
              .flexShrink(0)
          }

          Text(this.currentCard().addressText)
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
            if (this.currentCard().state !== 'offline') {
              Row()
                .width(14)
                .height(14)
                .borderRadius(7)
                .backgroundColor(this.currentCard().state === 'online' ? this.theme().onlineSoft : this.theme().unpairedSoft)
            }
            Row()
              .width(8)
              .height(8)
              .borderRadius(4)
              .backgroundColor(
                this.currentCard().state === 'online'
                  ? this.theme().online
                  : (this.currentCard().state === 'unpaired' ? this.theme().unpaired : this.theme().offline)
              )
          }
          .width(14)
          .height(14)
          .flexShrink(0)

          Text(this.currentCard().statusText)
            .fontSize(11.5)
            .fontWeight(FontWeight.Medium)
            .fontColor(
              this.currentCard().state === 'online'
                ? this.theme().onlineText
                : (this.currentCard().state === 'unpaired' ? this.theme().unpaired : this.theme().offline)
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
      if (this.currentCard().state === 'online' && this.currentCard().paired) {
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
        .accessibilityText(`快速连接 ${this.currentCard().name}`)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.93 })
        .onClick(() => this.onQuickLaunch(this.currentCard()))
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
      width: this.currentCard().isActiveSession ? 1.5 : 1,
      color: this.currentCard().isActiveSession ? this.theme().primary : this.theme().border
    })
    .borderRadius(RADIUS_CARD)
    .opacity(this.currentCard().state === 'offline' ? 0.66 : 1.0)
    .alignItems(VerticalAlign.Center)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.985 })
    .onClick(() => this.onTap(this.currentCard()))
    .gesture(
      LongPressGesture({ repeat: false, duration: 420 })
        .onAction(() => this.onLongPress(this.currentCard()))
    )
  }
}

@Component
export struct HomeView {
  @Prop @Watch('onCardInputsChanged') compact: boolean = false;
  @Prop isPhone: boolean = false;
  @Prop safeTopVp: number = 0;
  @Prop safeBottomVp: number = 0;
  @Prop @Watch('onCardInputsChanged') linkState: string = 'searching';
  @Prop @Watch('onCardInputsChanged') frameReady: boolean = false;
  @Prop @Watch('onCardInputsChanged') disconnected: boolean = false;
  @Prop @Watch('onCardInputsChanged') peerDisconnected: boolean = false;
  @Prop @Watch('onCardInputsChanged') userDisconnected: boolean = false;
  @Prop @Watch('onCardInputsChanged') fps: number = 0;
  @Prop @Watch('onCardInputsChanged') linkRttMs: number = -1;
  @Prop @Watch('onCardInputsChanged') lanRttMs: number = -1;
  @Prop @Watch('onCardInputsChanged') activeHostName: string = '桌伴电脑主机';
  @Prop @Watch('onCardInputsChanged') activeHostIdentityId: string = '';
  @Prop @Watch('onCardInputsChanged') activeHostOs: HostOsType = 'desktop';
  @Prop @Watch('onCardInputsChanged') activeTransport: string = 'usb';
  @Prop @Watch('onCardInputsChanged') usbAccessoryAttached: boolean = false;
  @Prop @Watch('onCardInputsChanged') usbAccessoryHostName: string = '桌伴电脑主机';
  @Prop @Watch('onCardInputsChanged') usbAccessoryHostId: string = '';
  @Prop @Watch('onCardInputsChanged') usbAccessoryHostOs: HostOsType = 'desktop';
  @Prop @Watch('onCardInputsChanged') lanSessionActive: boolean = false;
  @Prop @Watch('onCardInputsChanged') lanIsUsbIp: boolean = false;
  @Prop @Watch('onCardInputsChanged') lanHostIp: string = '';
  @Prop @Watch('onCardInputsChanged') lanHostPort: number = 19820;
  @Prop @Watch('onCardInputsChanged') lanFingerprint: string = '';
  @Prop @Watch('onCardInputsChanged') lanDiscoveredHosts: Array<DiscoveredLanHost> = [];
  @Prop @Watch('onCardInputsChanged') lanTrustedHosts: Array<TrustedLanHost> = [];
  @Prop lanScanning: boolean = false;
  @Prop lanStatusNotice: string = '';
  @Prop @Watch('onCardInputsChanged') recentHosts: Array<HostDeviceItem> = [];
  @Prop @Watch('onPendingPairTokenChanged') pendingPairToken: number = 0;
  @Prop pendingPairCard: ComputerCardModel = EMPTY_COMPUTER_CARD;
  @Prop modeOrder: Array<ModeLaunchEntryId> = [];
  @Prop modeOrderCustomized: boolean = false;
  @Prop perHostLastModeJson: string = '[]';
  @Prop currentWorkMode: number = 1;
  @Prop hostSupportsMirrorDisplay: boolean = true;
  @Prop hostSupportsStylusPen: boolean = false;

  @StorageProp(APPEARANCE_MODE_STORAGE_KEY) private appearanceMode: string = 'system';
  @StorageProp(SYSTEM_DARK_MODE_STORAGE_KEY) private systemDark: boolean = false;
  @StorageProp(ACCENT_PRESET_STORAGE_KEY) private accentPreset: string = 'amber';
  @StorageProp(CUSTOM_ACCENT_HEX_STORAGE_KEY) private customAccentHex: string = '#F5B82E';

  @Provide('homeComputerCards') cards: Array<ComputerCardModel> = [];
  @State private onlineTotal: number = 0;
  @State private cardRowsList: Array<Array<ComputerCardModel>> = [];
  @State private heroCardList: Array<ComputerCardModel> = [];
  @State private companionUsbList: Array<ComputerCardModel> = [];
  @State private secondaryCardRows: Array<Array<ComputerCardModel>> = [];
  @State private secondaryHeaderText: string = '';
  private lastCardsSignature: string = '';

  @State private addSheetOpen: boolean = false;
  @State private addIpDraft: string = '';
  @State private addPortDraft: string = '19820';
  @State private addPinDraft: string = '';
  @State private addExpectedFingerprint: string = '';
  @State private addHostTitle: string = '';
  @State private addProbing: boolean = false;
  @State private addProbeStatus: string = '';
  @State private addProbeSuccess: boolean = false;
  private addSheetGen: number = 0;
  private addProbeGen: number = 0;
  private addProbedIp: string = '';
  private componentAlive: boolean = true;

  @State private pickerCard: ComputerCardModel | undefined = undefined;
  @State private modeReorderEditing: boolean = false;

  onOpenDiagnostics: (card?: ComputerCardModel) => void = () => {};
  onScanLanQr: () => void = () => {};
  onOpenSettings: () => void = () => {};
  onRefreshAll: () => void = () => {};
  onOpenComputerModes: (card: ComputerCardModel) => void = () => {};
  onQuickLaunchComputer: (card: ComputerCardModel) => void = () => {};
  onLaunchModeFromHome: (card: ComputerCardModel, entryId: ModeLaunchEntryId) => void = () => {};
  onMoveModeOrder: (fromIndex: number, toIndex: number) => void = () => {};
  onResetModeOrder: () => void = () => {};
  onConnectLanHost: (ip: string, port: number, pin: string, expectedFingerprint: string) => void = () => {};
  onProbeLanHost: (ip: string) => Promise<Array<DiscoveredLanHost>> = async (_ip: string): Promise<Array<DiscoveredLanHost>> => [];
  onReconnectUsb: () => void = () => {};
  onDisconnectActive: () => void = () => {};
  onForgetLanHost: (fingerprint: string) => void = () => {};
  onRemoveRecentHost: (host: HostDeviceItem) => void = () => {};

  aboutToAppear(): void {
    this.componentAlive = true;
    this.syncCards();
  }

  aboutToDisappear(): void {
    this.componentAlive = false;
    this.addSheetOpen = false;
    this.addSheetGen += 1;
    this.addProbeGen += 1;
    this.addProbing = false;
    this.addProbedIp = '';
  }

  private onCardInputsChanged(): void {
    this.syncCards();
  }

  private onPendingPairTokenChanged(): void {
    if (this.pendingPairToken <= 0 || this.pendingPairCard.id.length === 0) {
      return;
    }
    this.openAddSheet(
      this.pendingPairCard.lanIp,
      this.pendingPairCard.lanPort,
      this.pendingPairCard.lanFingerprint,
      this.pendingPairCard.name
    );
  }

  private syncCards(): void {
    const nextCards: Array<ComputerCardModel> = this.buildComputerCards();
    const sig: string = `${this.compact ? 1 : 0}|${this.frameReady ? 1 : 0}|${this.linkState}|` + nextCards.map((c: ComputerCardModel) =>
      `${c.id}|${c.name}|${c.os}|${c.channelTag}|${c.addressText}|${c.statusText}|${c.state}|${c.paired ? 1 : 0}|${c.isActiveSession ? 1 : 0}|${c.lanIp}|${c.lanPort}|${c.lanFingerprint}`
    ).join(';;');
    if (sig === this.lastCardsSignature) {
      return;
    }
    this.lastCardsSignature = sig;
    this.cards = nextCards;
    this.onlineTotal = this.onlineCount(nextCards);
    this.cardRowsList = this.cardRows(nextCards);
    const hero: ComputerCardModel | undefined = this.primaryHeroCard();
    const companion: ComputerCardModel | undefined = this.companionUsbCard(hero);
    const others: Array<ComputerCardModel> = this.secondaryCards(hero);
    this.heroCardList = hero !== undefined ? [hero] : [];
    this.companionUsbList = companion !== undefined ? [companion] : [];
    this.secondaryCardRows = this.cardRows(others);
    this.secondaryHeaderText = this.secondarySectionLabel(hero, others);
  }

  private heroCardRenderKey(card: ComputerCardModel): string {
    return `hero:${card.id}:${card.channelTag}:${card.name}:${card.os}:${card.addressText}:${card.statusText}:${card.state}:${card.paired ? 1 : 0}:${card.isActiveSession ? 1 : 0}:${this.frameReady ? 1 : 0}:${this.linkState}:${this.disconnected ? 1 : 0}:${this.userDisconnected ? 1 : 0}:${this.lanSessionActive ? 1 : 0}:${this.hostSupportsMirrorDisplay ? 1 : 0}:${this.hostSupportsStylusPen ? 1 : 0}:${this.isPhone ? 1 : 0}:${this.compact ? 1 : 0}:${this.modeReorderEditing ? 1 : 0}:${this.modeOrderCustomized ? 1 : 0}:${this.currentWorkMode}:${this.lastModeForCard(card)}:${this.resolvedModeOrder().join(',')}:${this.themeKey()}`;
  }

  private modeChipRenderKey(card: ComputerCardModel, entryId: ModeLaunchEntryId): string {
    const order: Array<ModeLaunchEntryId> = this.resolvedModeOrder();
    return `hero-mode:${card.id}:${card.isActiveSession ? 1 : 0}:${entryId}:${this.indexOfModeEntry(order, entryId)}:${order.length}:${this.modeReorderEditing ? 1 : 0}:${this.currentWorkMode}:${this.frameReady ? 1 : 0}:${this.linkState}:${this.disconnected ? 1 : 0}:${this.hostSupportsMirrorDisplay ? 1 : 0}:${this.hostSupportsStylusPen ? 1 : 0}:${this.isPhone ? 1 : 0}:${this.lastModeForCard(card)}:${this.themeKey()}`;
  }

  private modeRowRenderKey(card: ComputerCardModel, row: Array<ModeLaunchEntryId>, rowIndex: number): string {
    const order: Array<ModeLaunchEntryId> = this.resolvedModeOrder();
    return `hero-row:${card.id}:${card.isActiveSession ? 1 : 0}:${rowIndex}:${this.compact ? 2 : 3}:${order.length}:${row.join('|')}:${this.modeReorderEditing ? 1 : 0}:${this.currentWorkMode}:${this.frameReady ? 1 : 0}:${this.linkState}:${this.disconnected ? 1 : 0}:${this.hostSupportsMirrorDisplay ? 1 : 0}:${this.hostSupportsStylusPen ? 1 : 0}:${this.isPhone ? 1 : 0}:${this.lastModeForCard(card)}:${this.themeKey()}`;
  }

  private companionCardRenderKey(card: ComputerCardModel): string {
    return `companion:${card.id}:${card.channelTag}:${card.name}:${card.os}:${card.addressText}:${card.statusText}:${card.state}:${this.lanSessionActive ? 1 : 0}:${this.linkState}:${this.themeKey()}`;
  }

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
    let hasActiveUsbCard: boolean = false;

    if (activeOnline) {
      const isLan: boolean =
        this.lanSessionActive ||
        this.activeTransport.startsWith('lan') ||
        this.activeTransport.startsWith('usb_ip');
      const isUsbIp: boolean =
        this.lanIsUsbIp ||
        this.activeTransport === 'lan_usb_ip_udp_fec' ||
        this.activeTransport === 'lan_usb_ip_tcp' ||
        this.activeTransport === 'lan_usb_ip' ||
        this.activeTransport === 'usb_ip' ||
        this.activeTransport === 'usb_ip_udp_fec' ||
        this.activeTransport === 'usb_ip_tcp';
      if (!isLan) {
        hasActiveUsbCard = true;
      }
      const rtt: number = isLan ? this.lanRttMs : this.linkRttMs;
      const rttLabel: string = rtt >= 0 ? ` · ${rtt.toFixed(1)}ms` : '';
      const fpsLabel: string = this.frameReady && this.fps > 0 ? ` · ${this.fps}Hz` : '';
      const activeLanPort: number = this.lanHostPort > 0 ? this.lanHostPort : 19820;
      const addr: string = isLan
        ? (this.lanHostIp.length > 0 ? `${this.lanHostIp}:${activeLanPort}` : lanTransportDisplayName(this.activeTransport))
        : 'USB 直连通道';
      const statusStr: string = this.frameReady
        ? `已就绪${fpsLabel}${rttLabel}`
        : (this.activeTransport === 'lan_connecting'
            ? '正在连接…'
            : (isUsbIp
                ? 'USB 共享网络已连接 · 协商中'
                : (isLan ? '局域网已连接 · 协商中' : 'USB 已连接 · 准备中')));

      cards.push({
        id: isLan ? `active-lan:${this.lanFingerprint.length > 0 ? this.lanFingerprint : this.lanHostIp}` : 'active-usb',
        hostIdentityId: this.activeHostIdentityId.length > 0
          ? this.activeHostIdentityId
          : (isLan ? `lan:${this.lanHostIp.length > 0 ? this.lanHostIp : 'host'}` : 'usb-host-primary'),
        name: this.activeHostName,
        os: this.activeHostOs,
        channelTag: isUsbIp ? 'USB 共享网络' : (isLan ? 'LAN' : 'USB'),
        addressText: addr,
        statusText: statusStr,
        state: 'online',
        paired: true,
        isActiveSession: true,
        lanIp: isLan ? this.lanHostIp : '',
        lanPort: isLan ? activeLanPort : 19820,
        lanFingerprint: isLan ? this.lanFingerprint : ''
      });
      if (isLan && this.lanHostIp.length > 0) {
        seenKeys.add(`ip:${this.lanHostIp}`);
      }
      if (isLan && this.lanFingerprint.length > 0) {
        seenKeys.add(`fp:${this.lanFingerprint}`);
      }
      const activeNameNorm: string = this.activeHostName.trim().toLowerCase();
      if (activeNameNorm.length > 0) {
        seenKeys.add(isLan ? `lan-name:${activeNameNorm}` : `usb-name:${activeNameNorm}`);
      }
    }

    if (this.usbAccessoryAttached && !hasActiveUsbCard) {
      const usbName: string = this.usbAccessoryHostName.trim().length > 0
        ? this.usbAccessoryHostName.trim()
        : '桌伴电脑主机';
      const usbStatus: string = activeOnline
        ? 'USB 有线已接入 · 点击切换有线直连'
        : (this.linkState === 'authorizing'
            ? '正在等待 USB 授权…'
            : (this.linkState === 'error'
                ? 'USB 连接异常 · 点击重试'
                : (this.disconnected && !this.lanSessionActive
                    ? 'USB 有线已断开 · 点击重连'
                    : 'USB 有线已接入 · 点击有线直连')));
      cards.push({
        id: 'available-usb',
        hostIdentityId: this.usbAccessoryHostId.length > 0 ? this.usbAccessoryHostId : 'usb-host-primary',
        name: usbName,
        os: this.usbAccessoryHostOs,
        channelTag: 'USB',
        addressText: 'USB 有线直连',
        statusText: usbStatus,
        state: 'online',
        paired: true,
        isActiveSession: false,
        lanIp: '',
        lanPort: 0,
        lanFingerprint: ''
      });
      seenKeys.add(`usb-name:${usbName.toLowerCase()}`);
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
      const hostNameNorm: string = host.hostName.trim().toLowerCase();
      if (hostNameNorm.length > 0) {
        seenKeys.add(`lan-name:${hostNameNorm}`);
      }

      const isUsbIpHost: boolean = host.isUsbIp === true;
      cards.push({
        id: `lan:${host.fingerprint.length > 0 ? host.fingerprint : host.ip}`,
        hostIdentityId: `lan:${host.fingerprint.length > 0 ? host.fingerprint : host.ip}`,
        name: host.hostName,
        os: this.normalizeOsFromTag(host.osTag),
        channelTag: isUsbIpHost ? 'USB 共享网络' : 'LAN',
        addressText: `${host.ip}:${host.tcpPort}`,
        statusText: isUsbIpHost
          ? (host.trusted ? 'USB 共享网络在线 · 已配对' : 'USB 共享网络 · 点击配对')
          : (host.trusted ? '局域网在线 · 已配对' : '待配对 · 点击输入 6 位码'),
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
      const lanNameKey: string = `lan-name:${trusted.name.trim().toLowerCase()}`;
      if (seenKeys.has(fpKey) || seenKeys.has(lanNameKey)) {
        continue;
      }
      seenKeys.add(fpKey);
      seenKeys.add(lanNameKey);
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
      const isUsbRecent: boolean = recent.channel !== 'lan';
      const recentNameNorm: string = recent.name.trim().toLowerCase();
      const scopedNameKey: string = isUsbRecent ? `usb-name:${recentNameNorm}` : `lan-name:${recentNameNorm}`;
      if (seenKeys.has(scopedNameKey)) {
        continue;
      }
      seenKeys.add(scopedNameKey);
      const activeNameNorm: string = this.activeHostName.trim().toLowerCase();
      const matchesDisconnectedUsbHost: boolean =
        !this.lanSessionActive && activeNameNorm.length > 0 && recentNameNorm === activeNameNorm;
      const usbDisconnectedHint: boolean =
        isUsbRecent && matchesDisconnectedUsbHost && (this.disconnected || this.linkState === 'error');
      cards.push({
        id: `recent:${recent.id}`,
        hostIdentityId: recent.id,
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
    this.addSheetGen += 1;
    this.addProbeGen += 1;
    const trimmedIp: string = ip.trim();
    const trimmedFp: string = fingerprint.trim();
    const trimmedTitle: string = title.trim();
    this.addIpDraft = ip;
    this.addPortDraft = port > 0 ? `${port}` : '19820';
    this.addPinDraft = '';
    this.addExpectedFingerprint = trimmedFp;
    this.addHostTitle = trimmedTitle;
    this.addProbedIp = (trimmedIp.length > 0 && (trimmedFp.length > 0 || trimmedTitle.length > 0)) ? trimmedIp : '';
    this.addProbing = false;
    this.addProbeStatus = '';
    this.addProbeSuccess = false;
    this.addSheetOpen = true;
  }

  private closeAddSheet(): void {
    this.addSheetOpen = false;
    this.addSheetGen += 1;
    this.addProbeGen += 1;
    this.addProbing = false;
    this.addProbeStatus = '';
    this.addProbeSuccess = false;
    this.addProbedIp = '';
    this.addExpectedFingerprint = '';
    this.addHostTitle = '';
  }

  private handleAddIpChange(val: string): void {
    const prevTrimmed: string = this.addIpDraft.trim();
    const nextTrimmed: string = val.trim();
    this.addIpDraft = val;
    if (nextTrimmed !== prevTrimmed) {
      this.addPortDraft = '19820';
      this.addExpectedFingerprint = '';
      this.addHostTitle = '';
      this.addProbedIp = '';
      this.addProbeStatus = '';
      this.addProbeSuccess = false;
      this.addProbeGen += 1;
      this.addProbing = false;
    }
  }

  private async runManualProbe(): Promise<void> {
    if (this.addProbing || !this.addSheetOpen || !this.componentAlive) {
      return;
    }
    const targetIp: string = this.addIpDraft.trim();
    if (targetIp.length === 0) {
      this.addProbeSuccess = false;
      this.addProbeStatus = '请先输入私有局域网或 Tailscale IP';
      return;
    }
    const sheetGen: number = this.addSheetGen;
    this.addProbeGen += 1;
    const probeGen: number = this.addProbeGen;
    const isCurrent = (): boolean =>
      this.componentAlive &&
      this.addSheetOpen &&
      sheetGen === this.addSheetGen &&
      probeGen === this.addProbeGen &&
      this.addIpDraft.trim() === targetIp;
    this.addProbing = true;
    this.addProbeSuccess = false;
    this.addProbeStatus = `正在检测 ${targetIp} 上的桌伴主机…`;
    try {
      const hosts: Array<DiscoveredLanHost> = await this.onProbeLanHost(targetIp);
      if (!isCurrent()) {
        return;
      }
      if (hosts.length > 0) {
        const hit: DiscoveredLanHost = hosts[0];
        this.addPortDraft = `${hit.tcpPort}`;
        this.addProbedIp = hit.ip.trim();
        this.addExpectedFingerprint = hit.fingerprint.trim();
        this.addHostTitle = hit.hostName.trim();
        this.addProbeSuccess = true;
        const linkTag: string = hit.isUsbIp === true ? 'USB 共享网络 · ' : '';
        this.addProbeStatus = `已探测到 ${hit.hostName}（${linkTag}${hit.ip}:${hit.tcpPort} · ${hit.trusted ? '已配对' : '待配对'}）`;
      } else {
        this.addProbedIp = '';
        this.addExpectedFingerprint = '';
        this.addHostTitle = '';
        this.addProbeSuccess = false;
        this.addProbeStatus = '未收到该 IP 的探测响应，仍可直接尝试连接';
      }
    } catch (_err) {
      if (!isCurrent()) {
        return;
      }
      this.addProbeSuccess = false;
      this.addProbeStatus = '探测失败，请检查网络或直接尝试连接';
    } finally {
      if (isCurrent()) {
        this.addProbing = false;
      }
    }
  }

  private submitAddLanHost(): void {
    const ip: string = this.addIpDraft.trim();
    const portNum: number = parseInt(this.addPortDraft.trim(), 10);
    const port: number = Number.isFinite(portNum) && portNum > 0 && portNum <= 65535 ? portNum : 19820;
    const pin: string = this.addPinDraft.trim();
    const fp: string = ip === this.addProbedIp ? this.addExpectedFingerprint.trim() : '';
    this.closeAddSheet();
    this.onConnectLanHost(ip, port, pin, fp);
  }

  private resolvedModeOrder(): Array<ModeLaunchEntryId> {
    const src: Array<ModeLaunchEntryId> = this.modeOrder.length > 0
      ? this.modeOrder
      : defaultHarmonyModeOrder(this.isPhone);
    const out: Array<ModeLaunchEntryId> = [];
    for (let i: number = 0; i < src.length; i++) {
      const id: ModeLaunchEntryId = src[i];
      if (isValidHarmonyModeEntry(id, this.isPhone) && out.indexOf(id) < 0) {
        out.push(id);
      }
    }
    const defaults: Array<ModeLaunchEntryId> = defaultHarmonyModeOrder(this.isPhone);
    for (let i: number = 0; i < defaults.length; i++) {
      if (out.indexOf(defaults[i]) < 0) {
        out.push(defaults[i]);
      }
    }
    return out;
  }

  private stableHostIdForCard(card: ComputerCardModel): string {
    if (card.hostIdentityId !== undefined && card.hostIdentityId.trim().length > 0) {
      return card.hostIdentityId.trim();
    }
    if (card.isActiveSession && this.activeHostIdentityId.trim().length > 0) {
      return this.activeHostIdentityId.trim();
    }
    return card.id;
  }

  private lastModeForCard(card: ComputerCardModel): string {
    return lookupPerHostLastMode(this.perHostLastModeJson, this.stableHostIdForCard(card), this.isPhone);
  }

  private primaryContinueEntryForCard(card: ComputerCardModel): ModeLaunchEntryId {
    const remembered: string = this.lastModeForCard(card);
    if (remembered.length > 0 && isValidHarmonyModeEntry(remembered, this.isPhone)) {
      return remembered as ModeLaunchEntryId;
    }
    return this.isPhone ? 'keyboard_trackpad' : 'extend_display';
  }

  private primaryContinueLabelForCard(card: ComputerCardModel): string {
    const remembered: string = this.lastModeForCard(card);
    if (remembered.length > 0 && isValidHarmonyModeEntry(remembered, this.isPhone)) {
      return `继续上次：${harmonyModeLaunchTitle(remembered)}`;
    }
    return this.isPhone ? '进入：键盘与触控板' : '进入：扩展副屏';
  }

  private modeChipGlyph(entryId: ModeLaunchEntryId): string {
    if (entryId === 'extend_display') {
      return 'extend-mode';
    }
    if (entryId === 'mirror_display') {
      return 'mirror-mode';
    }
    if (entryId === 'drawing_tablet') {
      return 'pen';
    }
    if (entryId === 'keyboard_trackpad') {
      return 'trackpad-mode';
    }
    return 'audio';
  }

  private modeChipSubtitle(entryId: ModeLaunchEntryId): string {
    if (entryId === 'extend_display') {
      return '第二块屏幕';
    }
    if (entryId === 'mirror_display') {
      return '同步主屏';
    }
    if (entryId === 'drawing_tablet') {
      return '压感手写';
    }
    if (entryId === 'keyboard_trackpad') {
      return '操控电脑';
    }
    return '快捷入口';
  }

  private isModeChipAvailable(card: ComputerCardModel, entryId: ModeLaunchEntryId): boolean {
    if (!card.isActiveSession) {
      return true;
    }
    if (entryId === 'mirror_display') {
      return this.hostSupportsMirrorDisplay;
    }
    if (entryId === 'drawing_tablet') {
      return this.hostSupportsStylusPen;
    }
    return true;
  }

  private isModeChipRunning(card: ComputerCardModel, entryId: ModeLaunchEntryId): boolean {
    if (!card.isActiveSession) {
      return false;
    }
    if (entryId === 'extend_display') {
      return this.currentWorkMode === 1 && this.frameReady;
    }
    if (entryId === 'mirror_display') {
      return this.currentWorkMode === 3 && this.frameReady;
    }
    if (entryId === 'keyboard_trackpad') {
      return this.currentWorkMode === 2;
    }
    if (entryId === 'drawing_tablet') {
      return this.currentWorkMode === 4;
    }
    return false;
  }

  private primaryHeroCard(): ComputerCardModel | undefined {
    for (let i: number = 0; i < this.cards.length; i++) {
      if (this.cards[i].isActiveSession && this.cards[i].state === 'online' && this.cards[i].paired) {
        return this.cards[i];
      }
    }
    for (let i: number = 0; i < this.cards.length; i++) {
      if (this.cards[i].state === 'online' && this.cards[i].paired) {
        return this.cards[i];
      }
    }
    return undefined;
  }

  private isLanCard(card: ComputerCardModel): boolean {
    return card.channelTag === 'LAN' || card.channelTag === 'USB 共享网络';
  }

  private isUsbCard(card: ComputerCardModel): boolean {
    return card.channelTag === 'USB';
  }

  private companionUsbCard(hero: ComputerCardModel | undefined): ComputerCardModel | undefined {
    if (hero === undefined || !this.isLanCard(hero)) {
      return undefined;
    }
    for (let i: number = 0; i < this.cards.length; i++) {
      if (this.cards[i].id === 'available-usb') {
        return this.cards[i];
      }
    }
    return undefined;
  }

  private secondaryCards(hero: ComputerCardModel | undefined): Array<ComputerCardModel> {
    if (hero === undefined) {
      return this.cards;
    }
    const companion: ComputerCardModel | undefined = this.companionUsbCard(hero);
    const rest: Array<ComputerCardModel> = [];
    for (let i: number = 0; i < this.cards.length; i++) {
      const candidate: ComputerCardModel = this.cards[i];
      if (candidate.id === hero.id && candidate.channelTag === hero.channelTag) {
        continue;
      }
      if (companion !== undefined &&
          candidate.id === companion.id &&
          candidate.channelTag === companion.channelTag) {
        continue;
      }
      rest.push(candidate);
    }
    return rest;
  }

  private secondarySectionLabel(hero: ComputerCardModel | undefined, others: Array<ComputerCardModel>): string {
    if (hero !== undefined && this.isUsbCard(hero) && !this.frameReady) {
      for (let i: number = 0; i < others.length; i++) {
        if (others[i].state === 'online') {
          return `可切换至其他电脑（${others.length}）`;
        }
      }
    }
    return `其他电脑（${others.length}）`;
  }

  private heroStatusToneColor(card: ComputerCardModel): string {
    if (this.isUsbCard(card) && !this.frameReady) {
      if (this.linkState === 'error') {
        return this.theme().danger;
      }
      if (this.linkState === 'authorizing' || card.isActiveSession) {
        return this.theme().unpaired;
      }
      if (this.disconnected && !this.lanSessionActive) {
        return this.theme().offline;
      }
    }
    return this.theme().online;
  }

  private heroStatusTextColor(card: ComputerCardModel): string {
    if (this.isUsbCard(card) && !this.frameReady) {
      if (this.linkState === 'error') {
        return this.theme().danger;
      }
      if (this.linkState === 'authorizing' || card.isActiveSession) {
        return this.theme().unpaired;
      }
      if (this.disconnected && !this.lanSessionActive) {
        return this.theme().text2;
      }
    }
    return this.theme().onlineText;
  }

  private shouldShowHeroDisconnectButton(card: ComputerCardModel): boolean {
    if (!this.isUsbCard(card) || this.frameReady) {
      return false;
    }
    if (card.isActiveSession) {
      return true;
    }
    if (card.id === 'available-usb') {
      return this.linkState === 'authorizing' ||
        this.linkState === 'error' ||
        (this.disconnected && !this.lanSessionActive && !this.userDisconnected);
    }
    return false;
  }

  private heroDisconnectLabel(card: ComputerCardModel): string {
    if (card.id === 'available-usb' && this.linkState === 'authorizing') {
      return '取消连接';
    }
    return '断开 USB';
  }

  private heroPrimaryButtonLabel(card: ComputerCardModel): string {
    if (card.id === 'available-usb') {
      if (this.linkState === 'authorizing') {
        return '重试授权';
      }
      if (this.linkState === 'error') {
        return '重试 USB';
      }
      if (this.disconnected && !this.lanSessionActive) {
        return '重连 USB';
      }
      return '连接 USB 直连';
    }
    return this.primaryContinueLabelForCard(card);
  }

  private handleHeroPrimaryAction(card: ComputerCardModel): void {
    if (!card.isActiveSession && card.channelTag === 'USB') {
      this.onOpenComputerModes(card);
      return;
    }
    this.onLaunchModeFromHome(card, this.primaryContinueEntryForCard(card));
  }

  @Builder
  private usbCompanionSwitchCard(card: ComputerCardModel) {
    Column({ space: 6 }) {
      Row({ space: 6 }) {
        Row()
          .width(6)
          .height(6)
          .borderRadius(3)
          .backgroundColor(this.theme().online)
          .flexShrink(0)
        Text('已检测到 USB 有线连接 · 点击切换')
          .fontSize(11.5)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.theme().text2)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .layoutWeight(1)
      }
      .width('100%')
      .padding({ left: 2 })
      .alignItems(VerticalAlign.Center)

      Row({ space: 12 }) {
        Stack({ alignContent: Alignment.Center }) {
          StudioGlyph({
            name: 'usb',
            glyphSize: 18,
            color: this.theme().primaryDeep,
            strokeWidth: 1.9
          })
        }
        .width(40)
        .height(40)
        .borderRadius(11)
        .backgroundColor(this.theme().primarySoft)
        .flexShrink(0)

        Column({ space: 2 }) {
          Text(card.name)
            .fontSize(14)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.theme().text)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .width('100%')

          Text(card.statusText)
            .fontSize(11.5)
            .fontColor(this.theme().text2)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .width('100%')
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)

        Button(this.lanSessionActive ? '切换 USB' : '连接 USB', { type: ButtonType.Capsule })
          .height(34)
          .padding({ left: 13, right: 13 })
          .fontSize(12)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.theme().onPrimary)
          .backgroundColor(this.theme().primary)
          .flexShrink(0)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => this.handleCardTap(card))
      }
      .width('100%')
      .padding({ left: 13, right: 13, top: 11, bottom: 11 })
      .backgroundColor(this.theme().card)
      .border({ width: 1.2, color: this.theme().primarySoft })
      .borderRadius(RADIUS_CARD)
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
    .width('100%')
  }

  private modeChipRows(order: Array<ModeLaunchEntryId>): Array<Array<ModeLaunchEntryId>> {
    const cols: number = this.compact ? 2 : 3;
    const rows: Array<Array<ModeLaunchEntryId>> = [];
    for (let i: number = 0; i < order.length; i += cols) {
      rows.push(order.slice(i, i + cols));
    }
    return rows;
  }

  private indexOfModeEntry(order: Array<ModeLaunchEntryId>, entryId: ModeLaunchEntryId): number {
    for (let i: number = 0; i < order.length; i++) {
      if (order[i] === entryId) {
        return i;
      }
    }
    return -1;
  }

  private modeChipIndex(entryId: ModeLaunchEntryId): number {
    return this.indexOfModeEntry(this.resolvedModeOrder(), entryId);
  }

  private modeChipCount(): number {
    return this.resolvedModeOrder().length;
  }

  @Builder
  private mergedModeChip(
    card: ComputerCardModel,
    entryId: ModeLaunchEntryId
  ) {
    Column({ space: 6 }) {
      Row({ space: 8 }) {
        Stack({ alignContent: Alignment.Center }) {
          StudioGlyph({
            name: this.modeChipGlyph(entryId),
            glyphSize: 16,
            color: entryId === 'vibe_coding'
              ? '#FFFFFF'
              : (this.isModeChipRunning(card, entryId) ? this.theme().onPrimary : this.theme().text),
            strokeWidth: 1.85
          })
        }
        .width(30)
        .height(30)
        .borderRadius(9)
        .backgroundColor(entryId === 'vibe_coding'
          ? '#4F46E5'
          : (this.isModeChipRunning(card, entryId) ? this.theme().primary : this.theme().surface))
        .flexShrink(0)

        Column({ space: 1.5 }) {
          Row({ space: 4 }) {
            Text(harmonyModeLaunchTitle(entryId))
              .fontSize(12.5)
              .fontWeight(FontWeight.Bold)
              .fontColor(this.isModeChipAvailable(card, entryId) ? this.theme().text : this.theme().text3)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)

            if (this.lastModeForCard(card) === entryId) {
              Row()
                .width(6)
                .height(6)
                .borderRadius(3)
                .backgroundColor(this.theme().primary)
                .flexShrink(0)
            }
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)

          Text(this.isModeChipRunning(card, entryId)
            ? '运行中'
            : (this.isModeChipAvailable(card, entryId)
              ? this.modeChipSubtitle(entryId)
              : '需更新主机'))
            .fontSize(10.5)
            .fontColor(this.isModeChipRunning(card, entryId)
              ? this.theme().onlineText
              : (entryId === 'vibe_coding' ? this.theme().primaryDeep : this.theme().text3))
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)

      if (this.modeReorderEditing) {
        Row({ space: 6 }) {
          Button({ type: ButtonType.Normal }) {
            StudioGlyph({
              name: 'chevron-up',
              glyphSize: 12,
              color: this.modeChipIndex(entryId) > 0 ? this.theme().text : this.theme().text3
            })
          }
          .layoutWeight(1)
          .height(24)
          .borderRadius(7)
          .backgroundColor(this.theme().surface)
          .enabled(this.modeChipIndex(entryId) > 0)
          .opacity(this.modeChipIndex(entryId) > 0 ? 1 : 0.4)
          .accessibilityText('前移')
          .onClick(() => {
            const idx: number = this.modeChipIndex(entryId);
            if (idx > 0) {
              this.onMoveModeOrder(idx, idx - 1);
            }
          })

          Button({ type: ButtonType.Normal }) {
            StudioGlyph({
              name: 'chevron-down',
              glyphSize: 12,
              color: this.modeChipIndex(entryId) < this.modeChipCount() - 1 ? this.theme().text : this.theme().text3
            })
          }
          .layoutWeight(1)
          .height(24)
          .borderRadius(7)
          .backgroundColor(this.theme().surface)
          .enabled(this.modeChipIndex(entryId) < this.modeChipCount() - 1)
          .opacity(this.modeChipIndex(entryId) < this.modeChipCount() - 1 ? 1 : 0.4)
          .accessibilityText('后移')
          .onClick(() => {
            const idx: number = this.modeChipIndex(entryId);
            const count: number = this.modeChipCount();
            if (idx >= 0 && idx < count - 1) {
              this.onMoveModeOrder(idx, idx + 1);
            }
          })
        }
        .width('100%')
      }
    }
    .width('100%')
    .padding({ left: 10, right: 10, top: 10, bottom: 10 })
    .backgroundColor(this.isModeChipRunning(card, entryId) ? this.theme().primarySoft : this.theme().well)
    .border({
      width: this.isModeChipRunning(card, entryId) ? 1.2 : 0.8,
      color: this.isModeChipRunning(card, entryId)
        ? this.theme().primary
        : (entryId === 'vibe_coding' ? '#334F46E5' : this.theme().border)
    })
    .borderRadius(12)
    .opacity(this.isModeChipAvailable(card, entryId) ? 1 : 0.56)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
    .onClick(() => {
      if (this.modeReorderEditing) {
        return;
      }
      this.onLaunchModeFromHome(card, entryId);
    })
  }

  @Builder
  private mergedHeroComputerCard(card: ComputerCardModel) {
    Column({ space: 13 }) {
      // Top host summary row + named continue action
      Row({ space: 13 }) {
        Stack({ alignContent: Alignment.Center }) {
          StudioGlyph({
            name: homeOsGlyphName(card.os),
            glyphSize: 22,
            color: homeOsGlyphColor(card.os, this.theme()),
            strokeWidth: 1.8
          })
        }
        .width(50)
        .height(50)
        .borderRadius(RADIUS_AVATAR)
        .backgroundColor(this.theme().well)
        .flexShrink(0)

        Column({ space: 3 }) {
          Text(card.name)
            .fontSize(15.5)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.theme().text)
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
                .maxLines(1)
                .flexShrink(0)
            }
            Text(card.addressText)
              .fontSize(11.5)
              .fontColor(this.theme().text2)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)

          Row({ space: 6 }) {
            Row()
              .width(7)
              .height(7)
              .borderRadius(4)
              .backgroundColor(this.heroStatusToneColor(card))
              .flexShrink(0)
            Text(card.statusText)
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.heroStatusTextColor(card))
              .fontFeature('"tnum" 1')
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)

        if (!this.compact) {
          Row({ space: 8 }) {
            if (this.shouldShowHeroDisconnectButton(card)) {
              Button(this.heroDisconnectLabel(card), { type: ButtonType.Capsule })
                .height(36)
                .padding({ left: 13, right: 13 })
                .fontSize(12.5)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.theme().danger)
                .backgroundColor(this.theme().well)
                .border({ width: 1, color: this.theme().border })
                .flexShrink(0)
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
                .onClick(() => this.onDisconnectActive())
            }
            Button(this.heroPrimaryButtonLabel(card), { type: ButtonType.Capsule })
              .height(36)
              .padding({ left: 14, right: 14 })
              .fontSize(12.5)
              .fontWeight(FontWeight.Bold)
              .fontColor(this.theme().onPrimary)
              .backgroundColor(this.theme().primary)
              .flexShrink(0)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
              .onClick(() => this.handleHeroPrimaryAction(card))
          }
          .flexShrink(0)
          .alignItems(VerticalAlign.Center)
        }
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)
      .onClick(() => this.onOpenComputerModes(card))
      .gesture(
        LongPressGesture({ repeat: false, duration: 420 })
          .onAction(() => {
            this.pickerCard = card;
          })
      )

      if (this.compact) {
        if (this.shouldShowHeroDisconnectButton(card)) {
          Row({ space: 8 }) {
            Button(this.heroPrimaryButtonLabel(card), { type: ButtonType.Capsule })
              .layoutWeight(1)
              .height(38)
              .fontSize(13)
              .fontWeight(FontWeight.Bold)
              .fontColor(this.theme().onPrimary)
              .backgroundColor(this.theme().primary)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
              .onClick(() => this.handleHeroPrimaryAction(card))

            Button(this.heroDisconnectLabel(card), { type: ButtonType.Capsule })
              .height(38)
              .padding({ left: 16, right: 16 })
              .fontSize(13)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().danger)
              .backgroundColor(this.theme().well)
              .border({ width: 1, color: this.theme().border })
              .flexShrink(0)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
              .onClick(() => this.onDisconnectActive())
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)
        } else {
          Button(this.heroPrimaryButtonLabel(card), { type: ButtonType.Capsule })
            .width('100%')
            .height(38)
            .fontSize(13)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.theme().onPrimary)
            .backgroundColor(this.theme().primary)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => this.handleHeroPrimaryAction(card))
        }
      }

      if (card.isActiveSession || !this.isUsbCard(card)) {
        Divider().color(this.theme().divider).strokeWidth(0.8)

        // Quick mode strip header
        Column({ space: 6 }) {
          Row({ space: 6 }) {
            if (this.compact) {
              Text('一键进入模式')
                .fontSize(11.5)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.theme().text2)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
                .layoutWeight(1)
            } else {
              Row({ space: 6 }) {
                Text('一键进入模式')
                  .fontSize(11.5)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.theme().text2)
                  .maxLines(1)
                  .textOverflow({ overflow: TextOverflow.Ellipsis })
                  .flexShrink(0)
                if (this.lastModeForCard(card).length > 0) {
                  Text(`上次：${harmonyModeLaunchTitle(this.lastModeForCard(card))}`)
                    .fontSize(10.5)
                    .fontColor(this.theme().primaryDeep)
                    .padding({ left: 6, right: 6, top: 1.5, bottom: 1.5 })
                    .backgroundColor(this.theme().primarySoft)
                    .borderRadius(999)
                    .maxLines(1)
                    .textOverflow({ overflow: TextOverflow.Ellipsis })
                    .flexShrink(1)
                }
              }
              .layoutWeight(1)
              .alignItems(VerticalAlign.Center)
            }
            if (!this.compact && (this.modeReorderEditing || this.modeOrderCustomized)) {
              Button('恢复默认顺序', { type: ButtonType.Capsule })
                .height(24)
                .padding({ left: 8, right: 8 })
                .fontSize(10.5)
                .fontColor(this.theme().primaryDeep)
                .backgroundColor(this.theme().primarySoft)
                .flexShrink(0)
                .onClick(() => this.onResetModeOrder())
            }
            Button(this.modeReorderEditing ? '完成' : '排序', { type: ButtonType.Capsule })
              .height(24)
              .padding({ left: 9, right: 9 })
              .fontSize(10.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.modeReorderEditing ? this.theme().onPrimary : this.theme().text2)
              .backgroundColor(this.modeReorderEditing ? this.theme().primary : this.theme().well)
              .flexShrink(0)
              .onClick(() => {
                this.modeReorderEditing = !this.modeReorderEditing;
              })
            Button('全部', { type: ButtonType.Capsule })
              .height(24)
              .padding({ left: 9, right: 9 })
              .fontSize(10.5)
              .fontColor(this.theme().text2)
              .backgroundColor(this.theme().well)
              .flexShrink(0)
              .onClick(() => this.onOpenComputerModes(card))
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)

          if (this.compact && (this.modeReorderEditing || this.modeOrderCustomized)) {
            Row({ space: 8 }) {
              Text(this.modeReorderEditing ? '点击卡片箭头调整顺序' : '已使用自定义顺序')
                .fontSize(10.5)
                .fontColor(this.theme().text3)
                .layoutWeight(1)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
              Button('恢复默认顺序', { type: ButtonType.Capsule })
                .height(24)
                .padding({ left: 8, right: 8 })
                .fontSize(10.5)
                .fontColor(this.theme().primaryDeep)
                .backgroundColor(this.theme().primarySoft)
                .flexShrink(0)
                .onClick(() => this.onResetModeOrder())
            }
            .width('100%')
            .alignItems(VerticalAlign.Center)
          }
        }
        .width('100%')

        // Form-factor-ordered quick mode chips
        Column({ space: 8 }) {
          ForEach(
            this.modeChipRows(this.resolvedModeOrder()),
            (row: Array<ModeLaunchEntryId>, rowIndex: number) => {
              Row({ space: 8 }) {
                ForEach(
                  row,
                  (entryId: ModeLaunchEntryId) => {
                    Column() {
                      this.mergedModeChip(card, entryId)
                    }
                    .layoutWeight(1)
                  },
                  (entryId: ModeLaunchEntryId) => this.modeChipRenderKey(card, entryId)
                )
                if (row.length < (this.compact ? 2 : 3)) {
                  ForEach(
                    this.compact ? [0] : (row.length === 1 ? [0, 1] : [0]),
                    (spacerIdx: number) => {
                      Column().layoutWeight(1)
                    },
                    (spacerIdx: number) => `spacer:${rowIndex}:${spacerIdx}`
                  )
                }
              }
              .width('100%')
              .alignItems(VerticalAlign.Top)
            },
            (row: Array<ModeLaunchEntryId>, rowIndex: number) => this.modeRowRenderKey(card, row, rowIndex)
          )
        }
        .width('100%')
      }
    }
    .width('100%')
    .padding(16)
    .backgroundColor(this.theme().card)
    .border({
      width: card.isActiveSession ? 1.5 : 1,
      color: card.isActiveSession ? this.theme().primary : this.theme().border
    })
    .borderRadius(RADIUS_CARD)
  }

  private handleCardTap(card: ComputerCardModel): void {
    if (card.channelTag === 'USB' && !card.isActiveSession) {
      this.onOpenComputerModes(card);
      return;
    }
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
          this.closeAddSheet();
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
            this.closeAddSheet();
          })
        }
        .width('100%')

        Column({ space: 8 }) {
          Text('私有局域网或 Tailscale IP')
            .fontSize(12)
            .fontColor(this.theme().text2)
          Row({ space: 8 }) {
            TextInput({ placeholder: '例如 192.168.1.10 或 100.x.y.z', text: this.addIpDraft })
              .layoutWeight(1)
              .height(42)
              .fontSize(14)
              .fontColor(this.theme().text)
              .placeholderColor(this.theme().text3)
              .backgroundColor(this.theme().well)
              .borderRadius(12)
              .padding({ left: 12, right: 12 })
              .onChange((val: string) => {
                this.handleAddIpChange(val);
              })

            TextInput({ placeholder: '端口', text: this.addPortDraft })
              .width(78)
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

          Row({ space: 8 }) {
            Button(this.addProbing ? '探测中…' : '探测设备', { type: ButtonType.Normal })
              .height(30)
              .padding({ left: 12, right: 12 })
              .fontSize(12)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.theme().primaryDeep)
              .backgroundColor(this.theme().primarySoft)
              .borderRadius(8)
              .enabled(!this.addProbing)
              .onClick(() => {
                void this.runManualProbe();
              })

            if (this.addProbeStatus.length > 0) {
              Text(this.addProbeStatus)
                .fontSize(11.5)
                .fontColor(this.addProbeSuccess ? this.theme().onlineText : this.theme().text2)
                .maxLines(2)
                .layoutWeight(1)
            }
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)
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
            this.closeAddSheet();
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

  private activePickerCard(): ComputerCardModel {
    return this.pickerCard !== undefined ? this.pickerCard : EMPTY_COMPUTER_CARD;
  }

  @Builder
  private optionPickerOverlay() {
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
          Text(this.activePickerCard().name)
            .fontSize(16)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.theme().text)
          Text(`${this.activePickerCard().channelTag} · ${this.activePickerCard().addressText} · ${this.activePickerCard().statusText}`)
            .fontSize(12)
            .fontColor(this.theme().text2)
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)
        .padding({ bottom: 4 })

        if (!this.activePickerCard().paired || this.activePickerCard().state === 'unpaired') {
          this.pickerOptionRow('输入 6 位码配对', this.theme().text, () => {
            const card: ComputerCardModel = this.activePickerCard();
            this.pickerCard = undefined;
            this.openAddSheet(card.lanIp, card.lanPort, card.lanFingerprint, card.name);
          })
          this.pickerOptionRow('扫描二维码配对', this.theme().text, () => {
            this.pickerCard = undefined;
            this.onScanLanQr();
          })
        }

        if (this.activePickerCard().state === 'online' && this.activePickerCard().paired && this.activePickerCard().channelTag === 'USB' && !this.activePickerCard().isActiveSession) {
          Button(this.lanSessionActive ? '切换至 USB 有线直连' : '建立 USB 有线直连', { type: ButtonType.Normal })
            .width('100%')
            .height(44)
            .fontSize(14)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.theme().primaryDeep)
            .backgroundColor(this.theme().surface)
            .border({ width: 1, color: this.theme().border })
            .borderRadius(12)
            .onClick(() => {
              this.pickerCard = undefined;
              this.onReconnectUsb();
            })
        } else if (this.activePickerCard().state === 'online' && this.activePickerCard().paired) {
          this.pickerOptionRow('选择工作模式', this.theme().text, () => {
            const card: ComputerCardModel = this.activePickerCard();
            this.pickerCard = undefined;
            this.onOpenComputerModes(card);
          })
        }

        if (this.activePickerCard().state === 'offline' && this.activePickerCard().channelTag === 'USB') {
          this.pickerOptionRow('重新连接 USB', this.theme().primaryDeep, () => {
            this.pickerCard = undefined;
            this.onReconnectUsb();
          })
        }

        this.pickerOptionRow('查看连接状态', this.theme().text, () => {
          const selectedCard: ComputerCardModel = this.activePickerCard();
          this.pickerCard = undefined;
          this.onOpenDiagnostics(selectedCard);
        })

        if (this.activePickerCard().isActiveSession) {
          this.pickerOptionRow('断开当前连接', this.theme().danger, () => {
            this.pickerCard = undefined;
            this.onDisconnectActive();
          })
        }

        if (this.activePickerCard().lanFingerprint.length > 0) {
          this.pickerOptionRow('忘记此设备', this.theme().danger, () => {
            const fp: string = this.activePickerCard().lanFingerprint;
            this.pickerCard = undefined;
            this.onForgetLanHost(fp);
          })
        } else if (this.activePickerCard().recentHost !== undefined) {
          this.pickerOptionRow('忘记此设备', this.theme().danger, () => {
            const recent: HostDeviceItem | undefined = this.activePickerCard().recentHost;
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
  private homeMainContent() {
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
                this.onlineTotal > 0
                  ? this.theme().online
                  : this.theme().offline
              )
            Text(`${this.onlineTotal} 在线`)
              .fontSize(11.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(
                this.onlineTotal > 0
                  ? this.theme().onlineText
                  : this.theme().text2
              )
            Text(`/ ${this.cards.length} 台电脑`)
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

        if (this.cards.length === 0) {
          this.emptyStateCard()
        } else {
          ForEach(
            this.heroCardList,
            (card: ComputerCardModel) => {
              this.mergedHeroComputerCard(card)
            },
            (card: ComputerCardModel) => this.heroCardRenderKey(card)
          )

          ForEach(
            this.companionUsbList,
            (card: ComputerCardModel) => {
              this.usbCompanionSwitchCard(card)
            },
            (card: ComputerCardModel) => this.companionCardRenderKey(card)
          )

          if (this.secondaryCardRows.length > 0) {
            if (this.heroCardList.length > 0) {
              Row() {
                Text(this.secondaryHeaderText)
                  .fontSize(12)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.theme().text2)
              }
              .width('100%')
              .padding({ left: 2, top: 4 })
            }

            Column({ space: this.compact ? 11 : 12 }) {
              ForEach(
                this.secondaryCardRows,
                (row: Array<ComputerCardModel>, _rowIndex: number) => {
                  Row({ space: 12 }) {
                    ForEach(
                      row,
                      (card: ComputerCardModel) => {
                        Column() {
                          HomeComputerCard({
                            cardKey: `${card.id}:${card.channelTag}`,
                            card: card,
                            onTap: (selected: ComputerCardModel) => this.handleCardTap(selected),
                            onQuickLaunch: (selected: ComputerCardModel) => this.onQuickLaunchComputer(selected),
                            onLongPress: (selected: ComputerCardModel) => {
                              this.pickerCard = selected;
                            }
                          })
                        }
                        .layoutWeight(1)
                      },
                      (card: ComputerCardModel) => `${card.id}:${card.channelTag}`
                    )
                    if (!this.compact && row.length < 2) {
                      Blank().layoutWeight(1)
                    }
                  }
                  .width('100%')
                  .alignItems(VerticalAlign.Top)
                },
                (row: Array<ComputerCardModel>, rowIndex: number) =>
                  `pc-row-${this.compact ? '1' : '2'}-${rowIndex}:${row.map((c: ComputerCardModel) => `${c.id}:${c.channelTag}`).join('|')}`
              )
            }
            .width('100%')
          }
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

  build() {
    Stack({ alignContent: Alignment.TopStart }) {
      Column() {
        this.homeMainContent()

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
        this.optionPickerOverlay()
      }
    }
    .width('100%')
    .height('100%')
  }
}
