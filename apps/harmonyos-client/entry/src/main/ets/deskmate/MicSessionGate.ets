export interface MicPermissionToken {
  localToken: number;
  sessionGen: number;
  requestGen: number;
}

/**
 * Pure ArkTS state gate for HarmonyOS microphone permission requests and
 * foreground/background lifecycle transitions. Mirrors Android MicSessionGate.
 */
export class MicSessionGate {
  private nextLocalToken: number = 0;
  private activeLocalToken: number = 0;
  private activeSessionGen: number = 0;
  private activeRequestGen: number = 0;
  private lastRequestedSessionGen: number = 0;
  private lastRequestedRequestGen: number = 0;
  private permissionRequestInFlight: boolean = false;
  private appInForeground: boolean = true;

  public isAppInForeground(): boolean {
    return this.appInForeground;
  }

  public isPermissionRequestInFlight(): boolean {
    return this.permissionRequestInFlight;
  }

  public onTrueBackground(): void {
    this.appInForeground = false;
    this.invalidatePendingPermission();
  }

  public onForeground(): void {
    this.appInForeground = true;
    // Clear handled markers so a session that still holds Start can re-mint
    // a fresh permission/start attempt upon returning to foreground.
    this.lastRequestedSessionGen = 0;
    this.lastRequestedRequestGen = 0;
  }

  public onDisconnect(): void {
    this.invalidatePendingPermission();
    this.lastRequestedSessionGen = 0;
    this.lastRequestedRequestGen = 0;
  }

  public onHostStop(): void {
    this.invalidatePendingPermission();
    // Clear handled markers so a subsequent host Start cleanly restarts
    // capture even if the generation tuple is unchanged.
    this.lastRequestedSessionGen = 0;
    this.lastRequestedRequestGen = 0;
  }

  public beginPermissionRequestIfNeeded(
    connected: boolean,
    streaming: boolean,
    micRequested: boolean,
    micActive: boolean,
    sessionGen: number,
    requestGen: number
  ): MicPermissionToken | undefined {
    if (!connected || !streaming || !micRequested || !this.appInForeground) {
      if (!micRequested || !connected || !streaming) {
        this.invalidatePendingPermission();
        this.lastRequestedSessionGen = 0;
        this.lastRequestedRequestGen = 0;
      }
      return undefined;
    }
    if (sessionGen <= 0 || requestGen <= 0) {
      return undefined;
    }
    const isSameGeneration: boolean =
      this.lastRequestedSessionGen === sessionGen &&
      this.lastRequestedRequestGen === requestGen;
    if (micActive && isSameGeneration) {
      return undefined;
    }
    if (this.permissionRequestInFlight &&
        this.activeSessionGen === sessionGen &&
        this.activeRequestGen === requestGen) {
      return undefined;
    }
    if (isSameGeneration) {
      return undefined;
    }
    this.nextLocalToken += 1;
    this.activeLocalToken = this.nextLocalToken;
    this.activeSessionGen = sessionGen;
    this.activeRequestGen = requestGen;
    this.lastRequestedSessionGen = sessionGen;
    this.lastRequestedRequestGen = requestGen;
    this.permissionRequestInFlight = true;
    return {
      localToken: this.activeLocalToken,
      sessionGen: sessionGen,
      requestGen: requestGen
    };
  }

  public canCommitPermissionResult(
    token: MicPermissionToken,
    connected: boolean,
    streaming: boolean,
    micRequested: boolean,
    currentSessionGen: number,
    currentRequestGen: number
  ): boolean {
    const matchesPending: boolean =
      this.permissionRequestInFlight &&
      token.localToken === this.activeLocalToken &&
      token.sessionGen === this.activeSessionGen &&
      token.requestGen === this.activeRequestGen;
    if (matchesPending) {
      this.permissionRequestInFlight = false;
      this.activeLocalToken = 0;
      this.activeSessionGen = 0;
      this.activeRequestGen = 0;
    }
    if (!matchesPending) {
      return false;
    }
    if (!this.appInForeground || !connected || !streaming || !micRequested) {
      return false;
    }
    return currentSessionGen === token.sessionGen && currentRequestGen === token.requestGen;
  }

  private invalidatePendingPermission(): void {
    this.permissionRequestInFlight = false;
    this.activeLocalToken = 0;
    this.activeSessionGen = 0;
    this.activeRequestGen = 0;
  }
}
