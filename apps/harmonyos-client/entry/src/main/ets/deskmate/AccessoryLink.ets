import { BusinessError, usbManager } from '@kit.BasicServicesKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import native from 'libdeskmate_device.so';

const DOMAIN: number = 0x3210;
const TAG: string = 'DeskMateLink';

export type LinkState = 'searching' | 'authorizing' | 'connected' | 'disconnected' | 'error';

export interface LinkSnapshot {
  state: LinkState;
  message: string;
  accessoryFd: number;
  hostSerial?: string;
  hostDescription?: string;
}

interface NativeFailureSnapshot {
  failure?: string;
}

// Owns the USBAccessoryHandle. Native only ever borrows accessoryFd; every close
// happens here (ADR 0004). Closing is also what wakes the blocked poll() with
// POLLHUP on this platform, so it must always be followed by native stopSession.
export class AccessoryLink {
  private handle: usbManager.USBAccessoryHandle | undefined = undefined;
  private pollTimer: number = -1;
  private busy: boolean = false;
  private disposed: boolean = false;
  private retryRequired: boolean = false;
  private pendingReconnect: boolean = false;
  private pendingDisconnect: boolean = false;
  private reconnectTimer: number = -1;
  private state: LinkState = 'searching';
  private message: string = 'waiting for USB accessory';
  private hostSerial: string = '';
  private hostDescription: string = '';
  private onUpdate: (snapshot: LinkSnapshot) => void;

  constructor(onUpdate: (snapshot: LinkSnapshot) => void) {
    this.onUpdate = onUpdate;
  }

  start(): void {
    if (this.pollTimer >= 0) {
      return;
    }
    this.disposed = false;
    this.pendingDisconnect = false;
    this.pollTimer = setInterval(() => {
      this.tick();
    }, 1000);
    this.tick();
  }

  stop(): void {
    this.disposed = true;
    this.pendingReconnect = false;
    this.pendingDisconnect = false;
    if (this.reconnectTimer >= 0) {
      clearTimeout(this.reconnectTimer);
      this.reconnectTimer = -1;
    }
    if (this.pollTimer >= 0) {
      clearInterval(this.pollTimer);
      this.pollTimer = -1;
    }
    this.hostSerial = '';
    this.hostDescription = '';
    this.closeAccessory();
  }

  retry(): void {
    this.pendingDisconnect = false;
    this.retryRequired = false;
    this.tick();
  }

  disconnectSession(): void {
    if (this.disposed) {
      return;
    }
    if (this.reconnectTimer >= 0) {
      clearTimeout(this.reconnectTimer);
      this.reconnectTimer = -1;
    }
    this.pendingReconnect = false;
    if (this.busy) {
      this.pendingDisconnect = true;
      return;
    }
    this.pendingDisconnect = false;
    this.closeAccessory();
    this.disconnect('user_disconnected');
  }

  reconnect(): void {
    if (this.disposed) {
      return;
    }
    if (this.reconnectTimer >= 0) {
      clearTimeout(this.reconnectTimer);
      this.reconnectTimer = -1;
    }
    this.pendingDisconnect = false;
    if (this.busy) {
      this.pendingReconnect = true;
      return;
    }
    this.pendingReconnect = false;
    this.closeAccessory();
    this.retryRequired = false;
    this.publish('searching', 'reconnecting USB session');
    this.reconnectTimer = setTimeout(() => {
      this.reconnectTimer = -1;
      if (!this.disposed) {
        this.tick();
      }
    }, 350);
  }

  private fail(message: string): void {
    if (this.disposed) {
      return;
    }
    this.retryRequired = true;
    this.publish('error', message);
  }

  private disconnect(reason: string): void {
    if (this.disposed) {
      return;
    }
    this.retryRequired = true;
    this.publish('disconnected', reason);
  }

  snapshot(): LinkSnapshot {
    return {
      state: this.state,
      message: this.message,
      accessoryFd: this.handle === undefined ? -1 : this.handle.accessoryFd,
      hostSerial: this.hostSerial,
      hostDescription: this.hostDescription
    };
  }

  private publish(state: LinkState, message: string): void {
    if (this.state === state && this.message === message) {
      return;
    }
    this.state = state;
    this.message = message;
    this.onUpdate(this.snapshot());
  }

  private closeAccessory(): void {
    const opened: usbManager.USBAccessoryHandle | undefined = this.handle;
    this.handle = undefined;
    if (opened === undefined) {
      native.requestStop();
      return;
    }
    // Order matters on this platform: the worker blocks in poll() and only the
    // official closeAccessory() wakes it (POLLHUP). requestStop() is
    // non-blocking, so it must come first, then the close, then the join.
    native.requestStop();
    try {
      usbManager.closeAccessory(opened);
      hilog.info(DOMAIN, TAG, 'accessory closed');
    } catch (error) {
      const failure = error as BusinessError;
      hilog.error(DOMAIN, TAG, 'closeAccessory failed: %{public}s',
        `${failure.code} ${failure.message}`);
    }
    native.stopSession();
  }

  private tick(): void {
    if (this.disposed || this.busy) {
      return;
    }
    if (this.handle !== undefined) {
      try {
        if (usbManager.getAccessoryList().length === 0) {
          this.closeAccessory();
          this.retryRequired = false;
          this.hostSerial = '';
          this.hostDescription = '';
          this.publish('searching', 'waiting for USB accessory');
          return;
        }
      } catch (error) {
        const failure = error as BusinessError;
        hilog.warn(DOMAIN, TAG, 'getAccessoryList failed during session: %{public}d', failure.code);
      }
      // The worker exits by itself when the accessory hangs up or the rebuild
      // budget is spent. Preserve the session disconnect reason so the UI
      // distinguishes host-initiated disconnect from a USB error.
      if (!native.isRunning()) {
        let reason: string = 'session_ended';
        try {
          const parsed: NativeFailureSnapshot =
            JSON.parse(native.snapshotJson()) as NativeFailureSnapshot;
          if (parsed.failure !== undefined && parsed.failure.length > 0) {
            reason = parsed.failure;
          }
        } catch (_err) {
          // Keep default reason if snapshot JSON cannot be parsed.
        }
        hilog.warn(DOMAIN, TAG, 'native worker exited: %{public}s', reason);
        this.closeAccessory();
        this.disconnect(reason);
      }
      return;
    }
    this.busy = true;
    this.authorizeAndOpen().finally(() => {
      this.busy = false;
      if (this.pendingDisconnect && !this.disposed) {
        this.pendingDisconnect = false;
        this.disconnectSession();
        return;
      }
      if (this.pendingReconnect && !this.disposed) {
        this.pendingReconnect = false;
        this.reconnect();
      }
    });
  }

  private async authorizeAndOpen(): Promise<void> {
    let accessories: Array<Readonly<usbManager.USBAccessory>> = [];
    try {
      accessories = usbManager.getAccessoryList();
    } catch (error) {
      const failure = error as BusinessError;
      if (!this.retryRequired) {
        this.fail(`getAccessoryList failed: ${failure.code}`);
      }
      return;
    }
    if (accessories.length === 0) {
      this.retryRequired = false;
      this.hostSerial = '';
      this.hostDescription = '';
      this.publish('searching', 'waiting for USB accessory');
      return;
    }
    if (this.retryRequired) {
      return;
    }

    const accessory: Readonly<usbManager.USBAccessory> = accessories[0];
    this.hostSerial = accessory.serialNumber ? accessory.serialNumber.trim() : '';
    this.hostDescription = accessory.description ? accessory.description.trim() : '';
    this.publish('authorizing', 'requesting accessory permission');
    let granted = false;
    try {
      granted = await usbManager.requestAccessoryRight(accessory);
    } catch (error) {
      const failure = error as BusinessError;
      this.fail(`requestAccessoryRight failed: ${failure.code}`);
      return;
    }
    if (this.disposed || this.pendingDisconnect) {
      return;
    }
    if (!granted) {
      this.fail('accessory permission denied');
      return;
    }

    let opened: usbManager.USBAccessoryHandle;
    try {
      opened = usbManager.openAccessory(accessory);
    } catch (error) {
      const failure = error as BusinessError;
      this.fail(`openAccessory failed: ${failure.code}`);
      return;
    }
    if (opened.accessoryFd <= 0) {
      try {
        usbManager.closeAccessory(opened);
      } catch (error) {
        const failure = error as BusinessError;
        hilog.error(DOMAIN, TAG, 'close rejected open: %{public}s',
          `${failure.code}`);
      }
      this.fail(`invalid accessoryFd=${opened.accessoryFd}`);
      return;
    }
    if (this.disposed || this.pendingDisconnect) {
      usbManager.closeAccessory(opened);
      return;
    }

    this.handle = opened;
    const started: boolean = native.startSession(opened.accessoryFd);
    if (!started) {
      this.closeAccessory();
      this.fail('native session rejected the descriptor');
      return;
    }
    this.publish('connected', `accessory fd=${opened.accessoryFd}`);
    hilog.info(DOMAIN, TAG, 'session started fd=%{public}d', opened.accessoryFd);
  }
}
