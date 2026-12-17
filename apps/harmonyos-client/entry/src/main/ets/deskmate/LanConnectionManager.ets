import native from 'libdeskmate_device.so';
import { common } from '@kit.AbilityKit';
import { scanBarcode, scanCore } from '@kit.ScanKit';

export interface DiscoveredLanHost {
  ip: string;
  tcpPort: number;
  hostName: string;
  osTag: string;
  fingerprint: string;
  lastSeenMs: number;
  trusted: boolean;
}

export interface TrustedLanHost {
  fingerprint: string;
  name: string;
  lastSeenMs: number;
}

export interface ParsedLanPairingUri {
  valid: boolean;
  version?: number;
  hostIp?: string;
  tcpPort?: number;
  fingerprint?: string;
  token?: string;
  error?: string;
}

export interface LanStartOptions {
  hostIp?: string;
  tcpPort?: number;
  pin?: string;
  qrUri?: string;
  expectedFingerprint?: string;
  clientName?: string;
  fecMode?: number;
  preferUdpVideo?: boolean;
}

export interface LanQrScanResult {
  cancelled: boolean;
  uri: string;
  error: string;
}

interface RawDiscoveredHost {
  ip?: string;
  tcpPort?: number;
  hostName?: string;
  osTag?: string;
  fingerprint?: string;
  lastSeenMs?: number;
}

interface RawTrustedHost {
  fingerprint?: string;
  name?: string;
  lastSeenMs?: number;
}

export function lanErrorDisplayMessage(code: string): string {
  if (code === 'pairing_required') {
    return '该电脑尚未配对，请输入 6 位配对码或扫描二维码';
  }
  if (code === 'non_private_address') {
    return '仅支持局域网私有 IPv4 地址（10.x / 172.16-31.x / 192.168.x）';
  }
  if (code === 'invalid_qr_uri') {
    return '二维码格式无效或包含非局域网地址';
  }
  if (code === 'fingerprint_mismatch') {
    return '主机安全指纹校验失败，已拦截潜在中间人连接';
  }
  if (code === 'auth_failed') {
    return '配对码错误或已过期，请核对电脑端 6 位配对码';
  }
  if (code === 'usb_active') {
    return '当前已通过 USB 有线连接，有线通道优先';
  }
  if (code === 'connect_failed') {
    return '无法连接该电脑，请确认与电脑处于同一局域网并开启局域网服务';
  }
  if (code === 'handshake_failed') {
    return '局域网安全握手失败，请重试';
  }
  if (code === 'disconnected') {
    return '局域网连接已断开';
  }
  return code.length > 0 ? `局域网连接异常（${code}）` : '';
}

export function lanFecModeDisplayName(mode: number): string {
  if (mode === 1) {
    return '高抗丢包';
  }
  if (mode === 2) {
    return '关闭 FEC';
  }
  return '自动';
}

export function lanTransportDisplayName(transport: string): string {
  if (transport === 'lan_udp_fec') {
    return '局域网 UDP+FEC';
  }
  if (transport === 'lan_tcp') {
    return '局域网 TCP';
  }
  if (transport === 'lan_connecting') {
    return '局域网连接中';
  }
  return 'USB 直连';
}

export class LanConnectionManager {
  resolveTrustStorePath(context: common.UIAbilityContext | undefined): string {
    if (context === undefined || !context.filesDir || context.filesDir.length === 0) {
      return '';
    }
    return `${context.filesDir}/lan_trust.json`;
  }

  getTrustedHosts(context: common.UIAbilityContext | undefined): Array<TrustedLanHost> {
    const storePath: string = this.resolveTrustStorePath(context);
    if (storePath.length === 0) {
      return [];
    }
    try {
      const raw: string = native.getLanTrustedHosts(storePath);
      const parsed: Object = JSON.parse(raw) as Object;
      if (!Array.isArray(parsed)) {
        return [];
      }
      const items: Array<RawTrustedHost> = parsed as Array<RawTrustedHost>;
      const out: Array<TrustedLanHost> = [];
      for (let i: number = 0; i < items.length; i++) {
        const entry: RawTrustedHost = items[i];
        const fp: string = typeof entry.fingerprint === 'string' ? entry.fingerprint.trim() : '';
        if (fp.length === 0) {
          continue;
        }
        out.push({
          fingerprint: fp,
          name: typeof entry.name === 'string' && entry.name.trim().length > 0 ? entry.name.trim() : '已信任电脑',
          lastSeenMs: typeof entry.lastSeenMs === 'number' ? entry.lastSeenMs : 0
        });
      }
      return out;
    } catch (_err) {
      return [];
    }
  }

  forgetTrustedHost(context: common.UIAbilityContext | undefined, fingerprint: string): boolean {
    const storePath: string = this.resolveTrustStorePath(context);
    if (storePath.length === 0 || fingerprint.trim().length === 0) {
      return false;
    }
    try {
      return native.forgetLanHost(storePath, fingerprint.trim());
    } catch (_err) {
      return false;
    }
  }

  private parseDiscoveredHosts(
    raw: string,
    trustedFps: Set<string>
  ): Array<DiscoveredLanHost> {
    const out: Array<DiscoveredLanHost> = [];
    const seenKeys: Set<string> = new Set<string>();
    try {
      const parsed: Object = JSON.parse(raw) as Object;
      if (Array.isArray(parsed)) {
        const items: Array<RawDiscoveredHost> = parsed as Array<RawDiscoveredHost>;
        for (let i: number = 0; i < items.length; i++) {
          const item: RawDiscoveredHost = items[i];
          const ip: string = typeof item.ip === 'string' ? item.ip.trim() : '';
          if (ip.length === 0) {
            continue;
          }
          const tcpPort: number =
            typeof item.tcpPort === 'number' && item.tcpPort > 0 ? item.tcpPort : 19820;
          const fp: string = typeof item.fingerprint === 'string' ? item.fingerprint.trim() : '';
          const dedupKey: string = fp.length > 0 ? fp : `${ip}:${tcpPort}`;
          if (seenKeys.has(dedupKey)) {
            continue;
          }
          seenKeys.add(dedupKey);
          out.push({
            ip: ip,
            tcpPort: tcpPort,
            hostName: typeof item.hostName === 'string' && item.hostName.trim().length > 0
              ? item.hostName.trim()
              : ip,
            osTag: typeof item.osTag === 'string' ? item.osTag.trim() : 'desktop',
            fingerprint: fp,
            lastSeenMs: typeof item.lastSeenMs === 'number' ? item.lastSeenMs : Date.now(),
            trusted: fp.length > 0 && trustedFps.has(fp)
          });
        }
      }
    } catch (_err) {
      // Return empty list if native discovery is unavailable.
    }
    return out;
  }

  discoverHosts(
    context: common.UIAbilityContext | undefined,
    timeoutMs: number = 650
  ): Array<DiscoveredLanHost> {
    const trustedList: Array<TrustedLanHost> = this.getTrustedHosts(context);
    const trustedFps: Set<string> = new Set<string>();
    for (let i: number = 0; i < trustedList.length; i++) {
      trustedFps.add(trustedList[i].fingerprint);
    }
    try {
      const raw: string = native.discoverLanHosts(timeoutMs);
      return this.parseDiscoveredHosts(raw, trustedFps);
    } catch (_err) {
      return [];
    }
  }

  async discoverHostsAsync(
    context: common.UIAbilityContext | undefined,
    timeoutMs: number = 650
  ): Promise<Array<DiscoveredLanHost>> {
    const trustedList: Array<TrustedLanHost> = this.getTrustedHosts(context);
    const trustedFps: Set<string> = new Set<string>();
    for (let i: number = 0; i < trustedList.length; i++) {
      trustedFps.add(trustedList[i].fingerprint);
    }
    try {
      const raw: string = await native.discoverLanHostsAsync(timeoutMs);
      return this.parseDiscoveredHosts(raw, trustedFps);
    } catch (_err) {
      return [];
    }
  }

  parsePairingUri(uri: string): ParsedLanPairingUri {
    try {
      const raw: string = native.parseLanPairingUri(uri.trim());
      return JSON.parse(raw) as ParsedLanPairingUri;
    } catch (_err) {
      return { valid: false, error: 'invalid_qr_uri' };
    }
  }

  async scanPairingQrCode(context: common.UIAbilityContext | undefined): Promise<LanQrScanResult> {
    if (context === undefined) {
      return { cancelled: false, uri: '', error: '无法获取应用上下文，请改用 6 位配对码连接' };
    }
    try {
      const options: scanBarcode.ScanOptions = {
        scanTypes: [scanCore.ScanType.QR_CODE],
        enableMultiMode: false,
        enableAlbum: false
      };
      const result: scanBarcode.ScanResult = await scanBarcode.startScanForResult(context, options);
      const rawUri: string = result !== undefined && result.originalValue !== undefined
        ? result.originalValue.trim()
        : '';
      if (rawUri.length === 0) {
        return { cancelled: true, uri: '', error: '' };
      }
      const parsed: ParsedLanPairingUri = this.parsePairingUri(rawUri);
      if (!parsed.valid) {
        return { cancelled: false, uri: '', error: lanErrorDisplayMessage('invalid_qr_uri') };
      }
      return { cancelled: false, uri: rawUri, error: '' };
    } catch (_err) {
      return {
        cancelled: false,
        uri: '',
        error: '系统扫码暂不可用或已取消，可使用 6 位配对码手动连接'
      };
    }
  }

  startLan(context: common.UIAbilityContext | undefined, options: LanStartOptions): boolean {
    const storePath: string = this.resolveTrustStorePath(context);
    const payload: Record<string, Object> = {
      'hostIp': options.hostIp !== undefined ? options.hostIp.trim() : '',
      'tcpPort': options.tcpPort !== undefined && options.tcpPort > 0 ? options.tcpPort : 19820,
      'pin': options.pin !== undefined ? options.pin.trim() : '',
      'qrUri': options.qrUri !== undefined ? options.qrUri.trim() : '',
      'expectedFingerprint': options.expectedFingerprint !== undefined ? options.expectedFingerprint.trim() : '',
      'trustStorePath': storePath,
      'clientName': options.clientName !== undefined && options.clientName.trim().length > 0
        ? options.clientName.trim()
        : 'HarmonyOS DeskMate',
      'fecMode': options.fecMode !== undefined ? options.fecMode : 0,
      'preferUdpVideo': options.preferUdpVideo !== undefined ? options.preferUdpVideo : true
    };
    try {
      return native.startLan(JSON.stringify(payload));
    } catch (_err) {
      return false;
    }
  }

  stopLan(): boolean {
    try {
      return native.stopLan();
    } catch (_err) {
      return false;
    }
  }
}
