import { BusinessError, commonEventManager, usbManager } from '@kit.BasicServicesKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import native from 'libdeskmate_device.so';

const DOMAIN: number = 0x3210;
const TAG: string = 'DeskMateLink';
const USB_POLL_INTERVAL_MS: number = 350;
const AUTO_RETRY_BACKOFF_MS: Array<number> = [400, 800, 1500, 2000];
const HEALTHY_SESSION_MIN_MS: number = 3000;
const QUICK_FAIL_THRESHOLD_MS: number = 2500;
const MAX_QUICK_FAILS: number = 2;

export type LinkState = 'searching' | 'authorizing' | 'connected' | 'disconnected' | 'error';

export interface LinkSnapshot {
  state: LinkState;
  message: string;
  accessoryFd: number;
  hostSerial?: string;
  hostDescription?: string;
  usbAccessoryAttached?: boolean;
  usbAccessorySerial?: string;
  usbAccessoryDescription?: string;
}

interface NativeHealthSnapshot {
  failure?: string;
  session?: string;
  framesReceived?: number;
}

// Owns the USBAccessoryHandle. Native only ever borrows accessoryFd; every close
// happens here (ADR 0004). Closing is also what wakes the blocked poll() with
// POLLHUP on this platform, so it must always be followed by native stopSession.
export class AccessoryLink {
  private handle: usbManager.USBAccessoryHandle | undefined = undefined;
  private pollTimer: number = -1;
  private usbEventSubscriber: commonEventManager.CommonEventSubscriber | undefined = undefined;
  private subscribeGeneration: number = 0;
  private busy: boolean = false;
  private authGeneration: number = 0;
  private awaitingPermissionDialog: boolean = false;
  private disposed: boolean = false;
  private manualHold: boolean = false;
  private autoRetryCount: number = 0;
  private quickFailCount: number = 0;
  private openedAtMs: number = 0;
  private sessionHealthyForCurrentOpen: boolean = false;
  private nextRetryAtMs: number = 0;
  private autoStartSuspended: boolean = false;
  private pendingReconnect: boolean = false;
  private pendingDisconnect: boolean = false;
  private reconnectTimer: number = -1;
  private state: LinkState = 'searching';
  private message: string = 'waiting for USB accessory';
  private hostSerial: string = '';
  private hostDescription: string = '';
  private usbAccessoryAttached: boolean = false;
  private usbAccessorySerial: string = '';
  private usbAccessoryDescription: string = '';
  private onUpdate: (snapshot: LinkSnapshot) => void;

  constructor(onUpdate: (snapshot: LinkSnapshot) => void) {
    this.onUpdate = onUpdate;
  }

  private subscribeUsbCommonEvents(): void {
    if (this.usbEventSubscriber !== undefined) {
      return;
    }
    const gen: number = this.subscribeGeneration;
    try {
      const subscribeInfo: commonEventManager.CommonEventSubscribeInfo = {
        events: [
          commonEventManager.Support.COMMON_EVENT_USB_ACCESSORY_ATTACHED,
          commonEventManager.Support.COMMON_EVENT_USB_ACCESSORY_DETACHED
        ]
      };
      commonEventManager.createSubscriber(subscribeInfo).then((subscriber: commonEventManager.CommonEventSubscriber) => {
        if (this.disposed || gen !== this.subscribeGeneration || this.usbEventSubscriber !== undefined) {
          return;
        }
        this.usbEventSubscriber = subscriber;
        commonEventManager.subscribe(subscriber, (err: BusinessError, data: commonEventManager.CommonEventData) => {
          if (err !== undefined && err !== null && err.code !== 0) {
            return;
          }
          if (this.disposed || gen !== this.subscribeGeneration) {
            return;
          }
          if (data.event === commonEventManager.Support.COMMON_EVENT_USB_ACCESSORY_ATTACHED) {
            this.manualHold = false;
            this.autoRetryCount = 0;
            this.quickFailCount = 0;
            this.nextRetryAtMs = 0;
          }
          this.tick();
        });
      }).catch(() => {});
    } catch (_err) {
      // Polling fallback remains active when commonEventManager is unavailable.
    }
  }

  private unsubscribeUsbCommonEvents(): void {
    const subscriber: commonEventManager.CommonEventSubscriber | undefined = this.usbEventSubscriber;
    this.usbEventSubscriber = undefined;
    if (subscriber !== undefined) {
      try {
        commonEventManager.unsubscribe(subscriber);
      } catch (_err) {
        // Ignore teardown errors.
      }
    }
  }

  hasOpenHandle(): boolean {
    return this.handle !== undefined;
  }

  syncSnapshotIfConnected(): void {
    if (this.disposed || this.handle === undefined) {
      return;
    }
    const fd: number = this.handle.accessoryFd;
    if (this.state !== 'connected') {
      this.publish('connected', `accessory fd=${fd}`);
      return;
    }
    this.onUpdate(this.snapshot());
  }

  private tryRecoverGrantedPermissionWait(): boolean {
    if (!this.busy || !this.awaitingPermissionDialog || this.handle !== undefined || this.autoStartSuspended) {
      return false;
    }
    try {
      const accessories: Array<Readonly<usbManager.USBAccessory>> = usbManager.getAccessoryList();
      if (accessories.length > 0 && usbManager.hasAccessoryRight(accessories[0])) {
        hilog.warn(DOMAIN, TAG, 'requestAccessoryRight stuck after permission granted; recovering');
        this.authGeneration += 1;
        this.awaitingPermissionDialog = false;
        this.busy = false;
        return true;
      }
    } catch (_err) {
      // Keep waiting if permission check fails.
    }
    return false;
  }

  setAutoStartSuspended(suspended: boolean): void {
    if (this.autoStartSuspended === suspended) {
      return;
    }
    this.autoStartSuspended = suspended;
    if (suspended) {
      if (this.handle === undefined && this.state === 'authorizing') {
        this.authGeneration += 1;
        this.awaitingPermissionDialog = false;
        this.busy = false;
        this.publish('searching', 'waiting for USB accessory');
      }
      return;
    }
    if (!this.disposed) {
      this.nextRetryAtMs = 0;
      if (this.handle !== undefined && native.isRunning()) {
        this.syncSnapshotIfConnected();
      }
      this.tick();
    }
  }

  pollNow(): void {
    this.tick();
  }

  start(): void {
    if (this.pollTimer >= 0) {
      return;
    }
    this.disposed = false;
    this.pendingDisconnect = false;
    this.subscribeGeneration += 1;
    this.subscribeUsbCommonEvents();
    this.pollTimer = setInterval(() => {
      this.tick();
    }, USB_POLL_INTERVAL_MS);
    this.tick();
  }

  stop(): void {
    this.disposed = true;
    this.subscribeGeneration += 1;
    this.pendingReconnect = false;
    this.pendingDisconnect = false;
    this.unsubscribeUsbCommonEvents();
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
    this.usbAccessoryAttached = false;
    this.usbAccessorySerial = '';
    this.usbAccessoryDescription = '';
    this.closeAccessory();
  }

  retry(): void {
    this.pendingDisconnect = false;
    this.manualHold = false;
    this.autoRetryCount = 0;
    this.quickFailCount = 0;
    this.nextRetryAtMs = 0;
    if (this.handle !== undefined && native.isRunning()) {
      if (!this.autoStartSuspended) {
        this.syncSnapshotIfConnected();
      }
      this.tick();
      return;
    }
    this.tryRecoverGrantedPermissionWait();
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
    this.pendingDisconnect = false;
    if (this.busy) {
      this.authGeneration += 1;
      this.awaitingPermissionDialog = false;
      this.busy = false;
    }
    this.manualHold = true;
    this.closeAccessory();
    this.disconnect('user_disconnected', true);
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
      if (!this.tryRecoverGrantedPermissionWait()) {
        this.pendingReconnect = true;
        return;
      }
    }
    this.pendingReconnect = false;
    this.closeAccessory();
    this.manualHold = false;
    this.autoRetryCount = 0;
    this.quickFailCount = 0;
    this.nextRetryAtMs = 0;
    this.publish('searching', 'reconnecting USB session');
    this.reconnectTimer = setTimeout(() => {
      this.reconnectTimer = -1;
      if (!this.disposed) {
        this.tick();
      }
    }, 350);
  }

  private scheduleTransientRetryOrHold(): void {
    if (this.autoRetryCount < AUTO_RETRY_BACKOFF_MS.length) {
      const delayMs: number = AUTO_RETRY_BACKOFF_MS[this.autoRetryCount];
      this.autoRetryCount += 1;
      this.nextRetryAtMs = Date.now() + delayMs;
      return;
    }
    this.manualHold = true;
  }

  private fail(message: string, transient: boolean = true): void {
    if (this.disposed) {
      return;
    }
    if (transient) {
      this.scheduleTransientRetryOrHold();
    } else {
      this.manualHold = true;
    }
    this.publish('error', message);
  }

  private disconnect(reason: string, holdUntilManualOrUnplug: boolean = false): void {
    if (this.disposed) {
      return;
    }
    if (holdUntilManualOrUnplug) {
      this.manualHold = true;
    } else {
      this.scheduleTransientRetryOrHold();
    }
    this.publish('disconnected', reason);
  }

  snapshot(): LinkSnapshot {
    return {
      state: this.state,
      message: this.message,
      accessoryFd: this.handle === undefined ? -1 : this.handle.accessoryFd,
      hostSerial: this.hostSerial,
      hostDescription: this.hostDescription,
      usbAccessoryAttached: this.usbAccessoryAttached,
      usbAccessorySerial: this.usbAccessorySerial,
      usbAccessoryDescription: this.usbAccessoryDescription
    };
  }

  private updateUsbAttachment(attached: boolean, serial: string, description: string): void {
    if (this.disposed) {
      return;
    }
    if (this.usbAccessoryAttached === attached &&
        this.usbAccessorySerial === serial &&
        this.usbAccessoryDescription === description) {
      return;
    }
    this.usbAccessoryAttached = attached;
    this.usbAccessorySerial = serial;
    this.usbAccessoryDescription = description;
    this.onUpdate(this.snapshot());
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
    this.openedAtMs = 0;
    this.sessionHealthyForCurrentOpen = false;
    if (opened === undefined) {
      if (!this.autoStartSuspended) {
        native.requestStop();
      }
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
          this.manualHold = false;
          this.autoRetryCount = 0;
          this.quickFailCount = 0;
          this.nextRetryAtMs = 0;
          this.hostSerial = '';
          this.hostDescription = '';
          this.usbAccessoryAttached = false;
          this.usbAccessorySerial = '';
          this.usbAccessoryDescription = '';
          this.publish('searching', 'waiting for USB accessory');
          return;
        }
        this.usbAccessoryAttached = true;
      } catch (error) {
        const failure = error as BusinessError;
        hilog.warn(DOMAIN, TAG, 'getAccessoryList failed during session: %{public}d', failure.code);
      }
      // The worker exits by itself when the accessory hangs up or the rebuild
      // budget is spent. Preserve the session disconnect reason so the UI
      // distinguishes host-initiated disconnect from a USB error.
      if (!native.isRunning()) {
        const openDurationMs: number =
          this.openedAtMs > 0 ? (Date.now() - this.openedAtMs) : 0;
        const wasHealthy: boolean = this.sessionHealthyForCurrentOpen;
        let reason: string = 'session_ended';
        try {
          const parsed: NativeHealthSnapshot =
            JSON.parse(native.snapshotJson()) as NativeHealthSnapshot;
          if (parsed.failure !== undefined && parsed.failure.length > 0) {
            reason = parsed.failure;
          }
        } catch (_err) {
          // Keep default reason if snapshot JSON cannot be parsed.
        }
        hilog.warn(DOMAIN, TAG, 'native worker exited: %{public}s (alive=%{public}dms)',
          reason, openDurationMs);
        this.closeAccessory();
        let holdForPeer: boolean = reason === 'peer_disconnected';
        if (!wasHealthy && openDurationMs < QUICK_FAIL_THRESHOLD_MS) {
          this.quickFailCount += 1;
          if (this.quickFailCount >= MAX_QUICK_FAILS) {
            hilog.warn(
              DOMAIN,
              TAG,
              'USB accessory exited quickly %{public}d times (<%{public}dms); pausing auto-retry until replug or manual reconnect',
              this.quickFailCount,
              QUICK_FAIL_THRESHOLD_MS
            );
            holdForPeer = true;
          }
        }
        this.disconnect(reason, holdForPeer);
        return;
      }
      // Only reset retry/quick-fail budgets once the session has actually
      // started streaming or stayed healthy past the startup threshold.
      if (!this.sessionHealthyForCurrentOpen && this.openedAtMs > 0) {
        const aliveMs: number = Date.now() - this.openedAtMs;
        let healthyNow: boolean = false;
        try {
          const parsed: NativeHealthSnapshot =
            JSON.parse(native.snapshotJson()) as NativeHealthSnapshot;
          const sessionName: string = parsed.session ?? '';
          const streamingNow: boolean =
            sessionName === 'streaming' ||
            (parsed.framesReceived !== undefined && parsed.framesReceived > 0);
          const stableNonStartup: boolean =
            aliveMs >= HEALTHY_SESSION_MIN_MS &&
            sessionName !== '' &&
            sessionName !== 'starting' &&
            sessionName !== 'reconnecting' &&
            sessionName !== 'disconnected' &&
            sessionName !== 'stopped' &&
            sessionName !== 'error';
          healthyNow = streamingNow || stableNonStartup;
        } catch (_err) {
          // Ignore transient snapshot parse failure.
        }
        if (healthyNow) {
          this.sessionHealthyForCurrentOpen = true;
          this.autoRetryCount = 0;
          this.quickFailCount = 0;
        }
      }
      if (this.state !== 'connected' && !this.autoStartSuspended) {
        this.publish('connected', `accessory fd=${this.handle.accessoryFd}`);
      }
      return;
    }
    const myGen: number = ++this.authGeneration;
    this.busy = true;
    this.authorizeAndOpen(myGen).finally(() => {
      if (myGen !== this.authGeneration) {
        return;
      }
      this.awaitingPermissionDialog = false;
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

  private async authorizeAndOpen(gen: number): Promise<void> {
    let accessories: Array<Readonly<usbManager.USBAccessory>> = [];
    try {
      accessories = usbManager.getAccessoryList();
    } catch (error) {
      const failure = error as BusinessError;
      if (!this.manualHold && (this.nextRetryAtMs === 0 || Date.now() >= this.nextRetryAtMs)) {
        this.fail(`getAccessoryList failed: ${failure.code}`, true);
      }
      return;
    }
    if (accessories.length === 0) {
      this.manualHold = false;
      this.autoRetryCount = 0;
      this.quickFailCount = 0;
      this.openedAtMs = 0;
      this.sessionHealthyForCurrentOpen = false;
      this.nextRetryAtMs = 0;
      this.hostSerial = '';
      this.hostDescription = '';
      this.updateUsbAttachment(false, '', '');
      this.publish('searching', 'waiting for USB accessory');
      return;
    }
    const accessory: Readonly<usbManager.USBAccessory> = accessories[0];
    const detectedSerial: string = accessory.serialNumber ? accessory.serialNumber.trim() : '';
    const detectedDescription: string = accessory.description ? accessory.description.trim() : '';
    this.updateUsbAttachment(true, detectedSerial, detectedDescription);
    if (this.manualHold || this.autoStartSuspended) {
      return;
    }
    if (this.nextRetryAtMs > 0 && Date.now() < this.nextRetryAtMs) {
      return;
    }

    this.hostSerial = detectedSerial;
    this.hostDescription = detectedDescription;
    let granted: boolean = false;
    let alreadyGranted: boolean = false;
    try {
      alreadyGranted = usbManager.hasAccessoryRight(accessory);
    } catch (error) {
      const failure = error as BusinessError;
      hilog.warn(DOMAIN, TAG, 'hasAccessoryRight failed: %{public}d', failure.code);
      alreadyGranted = false;
    }
    if (alreadyGranted) {
      granted = true;
    } else {
      this.publish('authorizing', 'requesting accessory permission');
      this.awaitingPermissionDialog = true;
      try {
        granted = await usbManager.requestAccessoryRight(accessory);
      } catch (error) {
        if (this.disposed || gen !== this.authGeneration) {
          return;
        }
        this.awaitingPermissionDialog = false;
        if (this.pendingDisconnect || this.autoStartSuspended) {
          if (this.autoStartSuspended && !this.pendingDisconnect && this.state === 'authorizing') {
            this.publish('searching', 'waiting for USB accessory');
          }
          return;
        }
        const failure = error as BusinessError;
        this.fail(`requestAccessoryRight failed: ${failure.code}`, true);
        return;
      }
      if (this.disposed || gen !== this.authGeneration) {
        return;
      }
      this.awaitingPermissionDialog = false;
    }
    if (this.pendingDisconnect || this.autoStartSuspended) {
      if (this.autoStartSuspended && !this.pendingDisconnect && this.state === 'authorizing') {
        this.publish('searching', 'waiting for USB accessory');
      }
      return;
    }
    if (!granted) {
      this.fail('accessory permission denied', false);
      return;
    }

    let opened: usbManager.USBAccessoryHandle;
    try {
      opened = usbManager.openAccessory(accessory);
    } catch (error) {
      const failure = error as BusinessError;
      this.fail(`openAccessory failed: ${failure.code}`, true);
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
      this.fail(`invalid accessoryFd=${opened.accessoryFd}`, true);
      return;
    }
    if (this.disposed || gen !== this.authGeneration || this.pendingDisconnect || this.autoStartSuspended) {
      try {
        usbManager.closeAccessory(opened);
      } catch (_err) {
        // Ignore close errors during abort.
      }
      if (!this.disposed && gen === this.authGeneration &&
          this.autoStartSuspended && !this.pendingDisconnect && this.state === 'authorizing') {
        this.publish('searching', 'waiting for USB accessory');
      }
      return;
    }

    this.handle = opened;
    const started: boolean = native.startSession(opened.accessoryFd);
    if (!started) {
      this.closeAccessory();
      this.fail('native session rejected the descriptor', true);
      return;
    }
    this.manualHold = false;
    this.nextRetryAtMs = 0;
    this.openedAtMs = Date.now();
    this.sessionHealthyForCurrentOpen = false;
    this.publish('connected', `accessory fd=${opened.accessoryFd}`);
    hilog.info(DOMAIN, TAG, 'session started fd=%{public}d', opened.accessoryFd);
  }
}
