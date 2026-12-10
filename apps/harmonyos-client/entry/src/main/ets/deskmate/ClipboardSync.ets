import { util } from '@kit.ArkTS';

export const CLIPBOARD_SYNC_RECEIVE_KEY: string = 'deskMateClipboardSyncReceive';
export const CLIPBOARD_MAX_UTF8_BYTES: number = 65536;
export const CLIPBOARD_ECHO_SUPPRESSION_MS: number = 1500;

export const CLIPBOARD_SEND_QUEUED: number = 0;
export const CLIPBOARD_SEND_TOO_LARGE: number = 1;
export const CLIPBOARD_SEND_NOT_NEGOTIATED: number = 2;
export const CLIPBOARD_SEND_EMPTY: number = 3;
export const CLIPBOARD_SEND_INVALID_UTF8: number = 4;

const utf8Encoder: util.TextEncoder = util.TextEncoder.create('utf-8');

export function encodeUtf8Bytes(text: string): Uint8Array {
  if (text.length === 0) {
    return new Uint8Array(0);
  }
  const encoded: Uint8Array | undefined = utf8Encoder.encodeInto(text);
  return encoded !== undefined ? encoded : new Uint8Array(0);
}

export function fnv1a32Bytes(bytes: Uint8Array): number {
  let hash: number = 0x811C9DC5;
  for (let i: number = 0; i < bytes.length; i++) {
    hash ^= bytes[i];
    hash = Math.imul(hash, 0x01000193) >>> 0;
  }
  return hash >>> 0;
}

export class ClipboardEchoGuard {
  private lastRemoteHash32: number = 0;
  private lastRemoteAtMs: number = 0;
  private hasRemoteRecord: boolean = false;

  reset(): void {
    this.lastRemoteHash32 = 0;
    this.lastRemoteAtMs = 0;
    this.hasRemoteRecord = false;
  }

  recordRemoteReceived(utf8Bytes: Uint8Array, nowMs: number): void {
    this.lastRemoteHash32 = fnv1a32Bytes(utf8Bytes);
    this.lastRemoteAtMs = nowMs;
    this.hasRemoteRecord = true;
  }

  shouldSuppressLocalSend(utf8Bytes: Uint8Array, nowMs: number): boolean {
    if (!this.hasRemoteRecord) {
      return false;
    }
    if (nowMs < this.lastRemoteAtMs || (nowMs - this.lastRemoteAtMs) >= CLIPBOARD_ECHO_SUPPRESSION_MS) {
      this.reset();
      return false;
    }
    return fnv1a32Bytes(utf8Bytes) === this.lastRemoteHash32;
  }
}
