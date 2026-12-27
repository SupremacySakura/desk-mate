import AppKit
import CoreMedia
import CoreGraphics
import Foundation

struct HostOptions {
    var displayID: UInt32?
    var createDisplay = false
    var width = 2800
    var height = 1840
    var sizeExplicit = false
    var frameRate = 60.0
    var frameRateExplicit = false
    var codec = "hevc"
    var dryRun = false
}

final class AppController: NSObject, NSApplicationDelegate, NSWindowDelegate {
    let options: HostOptions
    var terminationPending = false
    var preparedForAppUpdateExit = false
    var activeModalCount = 0
    var performanceMonitorController: PerformanceMonitorPanelController?
    let windowModel = HostWindowModel()
    var selectedSource: UInt32?
    var autoVirtualDisplay = true
    var windowSnapbackEnabled = true
    var displayPosition: DisplayPosition = .right
    var videoEnabled = true
    var allowInput = true
    var clipboardSyncEnabled = true
    var audioTargetDeviceIDs: Set<String> = []
    var audioMuteHost = false
    var audioError: String? = nil
    var virtualMicBusy = false
    var virtualMicStatusMessage: String? = nil
    var autoSwitchDefaultInputForVirtualMic = true
    var defaultInputAutoSwitchGuard = DefaultInputAutoSwitchGuard()
    var audioPipeline: AudioCapturePipeline?
    var audioRetryAfterUptime: TimeInterval = 0
    let audioRoutingLock = NSLock()
    var activeAudioLinkIDs: [UInt64] = []
    var touchInputMode: TouchInputMode = .compatibleGestures
    var multiFingerGestureMode: MultiFingerGestureMode = .auto
    var pointerSpeedGain: Double = 1.0
    var touchCapability = InputInjector.capabilityStatus()
    let startupManager = StartupServiceManager()
    var startupStatus = StartupStatus()
    let pairedStore = PairedDeviceStore()
    let windowSnapback = WindowSnapbackManager()
    let updateManager = UpdateManager()
    var autoStartService = true
    var autoConnectOnPlug = true
    var lanEnabled = true
    let lanDiscoveryPublisher = LanDiscoveryPublisher()
    var latestLanState = LanServiceState()
    let usbNetHelperClient = UsbNetHelperClient()
    var usbNetState = UsbNetHelperState()
    var usbNetBusy = false
    var lastUsbNetPollUptime: TimeInterval = 0
    var lastKnownUsbNetActiveIps: Set<String> = []
    var idleFrameRatePolicy: IdleFrameRatePolicy = .defaultPolicy
    var performancePreset: PerformancePreferencePreset = .smartBalanced
    var devicePresetOverrides: [String: PerformancePreferencePreset] = [:]
    var devicePriorityTiers: [String: DevicePriorityTier] = [:]
    var serviceRunning = false
    var serviceTransitioning = false
    var onlineDeviceIDs: Set<String> = []
    var lastSnapbackSampleUptime: TimeInterval = 0
    static let displayPreference = "preferredExtendedDisplayID"
    static let autoVirtualPreference = "autoVirtualDisplay"
    static let windowSnapbackPreference = "windowSnapbackEnabled"
    static let positionPreference = "virtualDisplayPosition"
    static let inputPreference = "allowReverseInput"
    static let clipboardSyncPreference = "clipboardSyncEnabled"
    static let audioTargetsPreference = "audioTargetDeviceIDs"
    static let audioMuteHostPreference = "audioMuteHost"
    static let autoSwitchDefaultInputPreference = "autoSwitchDefaultInputForVirtualMic"
    static let touchModePreference = "touchInputMode"
    static let autoStartPreference = "autoStartService"
    static let autoConnectOnPlugPreference = "autoConnectOnPlug"
    static let lanEnabledPreference = "lanServiceEnabled"
    static let pointerSpeedGainPreference = "pointerSpeedGain"
    static let idleFrameRatePolicyPreference = IdleFrameRatePolicy.userDefaultsKey

    let inputDrainLock = NSLock()
    var pendingInputDrainLinks: Set<UInt64> = []
    var inputDrainScheduled = false

    var channels: [UInt64: DeviceChannel] = [:]
    var stoppingChannels: [DeviceChannel] = []
    var selectedLinkID: UInt64?
    var dryRunChannel: DeviceChannel?
    var manualPreviewSession: DisplaySession?

    var bridgeHandle: BridgeHandle?
    var trackpadPreferencesProvider = SystemMacTrackpadPreferencesProvider()
    var cachedTrackpadPreferences = MacTrackpadPreferences()
    var lastTrackpadPreferencesCheckUptime: TimeInterval = -100.0
    var timer: Timer?
    var keyframeTimer: Timer?
    var momentumTimer: DispatchSourceTimer?
    var wakeDebounceWorkItem: DispatchWorkItem?
    var layoutVerifyWorkItem: DispatchWorkItem?
    var suppressExternalLayoutCaptureUntil: TimeInterval = 0
    var clipboardToastDismissWorkItem: DispatchWorkItem?
    var powerPolicy = MacSystemPowerPolicy()
    let powerKeepAlive = PowerKeepAliveController()
    var pendingWakeFromSystemSleep = false
    var systemSleeping: Bool {
        get { powerPolicy.systemSleeping }
        set { powerPolicy.systemSleeping = newValue }
    }
    var activityToken: NSObjectProtocol?
    var lastRawSnapshot = "{\"activeLinkCount\":0,\"links\":[],\"state\":\"starting\"}"
    var latestSnapshot: BridgeSnapshot?
    var fatalError: String?
    var lastReportTick = Date()
    var cachedScreenPermission = CGPreflightScreenCaptureAccess()
    var cachedAXPermission = AXIsProcessTrusted()
    var cachedPostEventPermission = CGPreflightPostEventAccess()
    var cachedInputPermission = AXIsProcessTrusted() && CGPreflightPostEventAccess()
    var lastPermissionCheckTime = 0.0
    var accessibilityWatchDeadline = 0.0

    init(options: HostOptions) {
        self.options = options
        self.selectedSource = options.displayID ??
            (UserDefaults.standard.object(forKey: Self.displayPreference) as? NSNumber)?.uint32Value
        if options.displayID != nil {
            self.autoVirtualDisplay = false
        } else if options.createDisplay {
            self.autoVirtualDisplay = true
        } else if UserDefaults.standard.object(forKey: Self.autoVirtualPreference) != nil {
            self.autoVirtualDisplay = UserDefaults.standard.bool(forKey: Self.autoVirtualPreference)
        } else {
            self.autoVirtualDisplay = true
        }
        if UserDefaults.standard.object(forKey: Self.windowSnapbackPreference) != nil {
            self.windowSnapbackEnabled = UserDefaults.standard.bool(forKey: Self.windowSnapbackPreference)
        } else {
            self.windowSnapbackEnabled = true
        }
        if let rawPos = UserDefaults.standard.string(forKey: Self.positionPreference),
           let parsedPos = DisplayPosition(rawValue: rawPos) {
            self.displayPosition = parsedPos
        }

        if UserDefaults.standard.object(forKey: Self.inputPreference) != nil {
            self.allowInput = UserDefaults.standard.bool(forKey: Self.inputPreference)
        } else {
            self.allowInput = true
        }
        if UserDefaults.standard.object(forKey: Self.clipboardSyncPreference) != nil {
            self.clipboardSyncEnabled = UserDefaults.standard.bool(forKey: Self.clipboardSyncPreference)
        } else {
            self.clipboardSyncEnabled = true
        }
        if let savedAudioTargets = UserDefaults.standard.stringArray(forKey: Self.audioTargetsPreference) {
            self.audioTargetDeviceIDs = Set(savedAudioTargets)
        }
        if UserDefaults.standard.object(forKey: Self.audioMuteHostPreference) != nil {
            self.audioMuteHost = UserDefaults.standard.bool(forKey: Self.audioMuteHostPreference)
        }
        if UserDefaults.standard.object(forKey: Self.autoSwitchDefaultInputPreference) != nil {
            self.autoSwitchDefaultInputForVirtualMic = UserDefaults.standard.bool(forKey: Self.autoSwitchDefaultInputPreference)
        } else {
            self.autoSwitchDefaultInputForVirtualMic = true
        }
        if let rawMode = UserDefaults.standard.string(forKey: Self.touchModePreference),
           let parsedMode = TouchInputMode(rawValue: rawMode) {
            self.touchInputMode = parsedMode
        }
        self.multiFingerGestureMode = MultiFingerGestureMode.load()
        InputInjector.mode = self.touchInputMode
        InputInjector.multiFingerGestureMode = self.multiFingerGestureMode
        self.touchCapability = InputInjector.refreshCapability()
        if UserDefaults.standard.object(forKey: Self.autoStartPreference) != nil {
            self.autoStartService = UserDefaults.standard.bool(forKey: Self.autoStartPreference)
        } else {
            self.autoStartService = true
        }
        if UserDefaults.standard.object(forKey: Self.autoConnectOnPlugPreference) != nil {
            self.autoConnectOnPlug = UserDefaults.standard.bool(forKey: Self.autoConnectOnPlugPreference)
        } else {
            self.autoConnectOnPlug = true
        }
        if UserDefaults.standard.object(forKey: Self.lanEnabledPreference) != nil {
            self.lanEnabled = UserDefaults.standard.bool(forKey: Self.lanEnabledPreference)
        } else {
            self.lanEnabled = true
        }
        if UserDefaults.standard.object(forKey: Self.pointerSpeedGainPreference) != nil {
            let savedGain = UserDefaults.standard.double(forKey: Self.pointerSpeedGainPreference)
            self.pointerSpeedGain = savedGain.isFinite ? max(0.5, min(2.0, savedGain)) : 1.0
        }
        InputInjector.hostPointerSpeedGain = self.pointerSpeedGain
        self.cachedTrackpadPreferences = self.trackpadPreferencesProvider.currentPreferences()
        self.lastTrackpadPreferencesCheckUptime = ProcessInfo.processInfo.systemUptime
        self.idleFrameRatePolicy = IdleFrameRatePolicy.load(
            from: .standard,
            key: Self.idleFrameRatePolicyPreference
        )
        if let rawPreset = UserDefaults.standard.string(forKey: PerformancePreferencePreset.userDefaultsKey),
           let parsedPreset = PerformancePreferencePreset(rawValue: rawPreset) {
            self.performancePreset = parsedPreset
        }
        if let rawOverrides = UserDefaults.standard.dictionary(forKey: PerformancePreferencePreset.deviceOverridesKey) as? [String: String] {
            var map: [String: PerformancePreferencePreset] = [:]
            for (k, v) in rawOverrides {
                if let parsed = PerformancePreferencePreset(rawValue: v) {
                    map[k] = parsed
                }
            }
            self.devicePresetOverrides = map
        }
        if let rawPriorities = UserDefaults.standard.dictionary(forKey: DevicePriorityTier.userDefaultsKey) as? [String: String] {
            var map: [String: DevicePriorityTier] = [:]
            for (k, v) in rawPriorities {
                if let parsed = DevicePriorityTier(rawValue: v) {
                    map[k] = parsed
                }
            }
            self.devicePriorityTiers = map
        }
        super.init()
    }

    func syncPowerKeepAlive() {
        let hasActiveLinks = !channels.isEmpty
        let isDryRunActive = options.dryRun && dryRunChannel != nil && serviceRunning
        let shouldPrevent = MacSystemPowerPolicy.shouldPreventIdleSystemSleep(
            serviceRunning: serviceRunning,
            hasActiveLinks: hasActiveLinks,
            isDryRunActive: isDryRunActive,
            systemSleeping: powerPolicy.systemSleeping,
            terminationPending: terminationPending
        )
        powerKeepAlive.update(shouldPreventSleep: shouldPrevent)
    }

    func refreshPermissions(force: Bool = false) {
        let now = ProcessInfo.processInfo.systemUptime
        let watchingAccessibility = now < accessibilityWatchDeadline
        if force || watchingAccessibility || !cachedScreenPermission || !cachedInputPermission || (now - lastPermissionCheckTime) >= 2.0 {
            cachedScreenPermission = CGPreflightScreenCaptureAccess()
            let wasInputOK = cachedInputPermission
            cachedAXPermission = AXIsProcessTrusted()
            cachedPostEventPermission = CGPreflightPostEventAccess()
            cachedInputPermission = cachedAXPermission && cachedPostEventPermission
            if cachedInputPermission && !wasInputOK {
                accessibilityWatchDeadline = 0.0
                if UserDefaults.standard.object(forKey: Self.inputPreference) == nil || allowInput {
                    allowInput = true
                }
            }
            lastPermissionCheckTime = now
        }
    }

    func refreshTrackpadPreferences(force: Bool = false) {
        let now = ProcessInfo.processInfo.systemUptime
        if force || (now - lastTrackpadPreferencesCheckUptime) >= 5.0 {
            cachedTrackpadPreferences = trackpadPreferencesProvider.currentPreferences()
            lastTrackpadPreferencesCheckUptime = now
        }
    }

    @inline(__always)
    func withBridge<T>(_ body: (OpaquePointer) -> T) -> T? {
        bridgeHandle?.withBridge(body)
    }

    func prepare() {
        refreshPermissions(force: true)
        guard cachedScreenPermission else { syncWindow(); return }
        fatalError = nil
        if options.dryRun {
            let channel = dryRunChannel ?? DeviceChannel(
                linkID: 0,
                position: displayPosition,
                inputEngine: InputInjector.makeEngine(
                    mode: touchInputMode,
                    multiFingerGestureMode: multiFingerGestureMode,
                    hostPointerSpeedGain: pointerSpeedGain
                )
            )
            channel.deviceName = "本机采集测试"
            channel.captureWanted = true
            if !autoVirtualDisplay && channel.displaySession == nil {
                do {
                    channel.displaySession = try attachManualDisplay(excluding: [])
                } catch {
                    fail("\(error)")
                    syncWindow()
                    return
                }
            }
            dryRunChannel = channel
            lastRawSnapshot = "{\"activeLinkCount\":0,\"links\":[],\"state\":\"dry-run\",\"negotiated\":\"local only\"}"
            Task { await startCaptureIfNeeded(for: channel) }
            syncWindow()
            return
        }

        if !autoVirtualDisplay && manualPreviewSession == nil {
            do {
                manualPreviewSession = try attachManualDisplay(excluding: [])
            } catch {
                fail("\(error)")
                syncWindow()
                return
            }
        }
        if bridgeHandle == nil {
            createBridge()
        }
        syncWindow()
    }

    func observeSystemEvents() {
        let workspace = NSWorkspace.shared.notificationCenter
        workspace.addObserver(
            forName: NSWorkspace.sessionDidResignActiveNotification,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            self?.handlePowerEvent(.sessionDidResignActive)
        }
        workspace.addObserver(
            forName: NSWorkspace.sessionDidBecomeActiveNotification,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            self?.handlePowerEvent(.sessionDidBecomeActive)
        }
        workspace.addObserver(
            forName: NSWorkspace.screensDidSleepNotification,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            self?.handlePowerEvent(.screensDidSleep)
        }
        workspace.addObserver(
            forName: NSWorkspace.screensDidWakeNotification,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            self?.handlePowerEvent(.screensDidWake)
        }
        workspace.addObserver(
            forName: NSWorkspace.willSleepNotification,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            self?.handleSystemEvent(DM_HOST_EVENT_WILL_SLEEP)
        }
        workspace.addObserver(
            forName: NSWorkspace.didWakeNotification,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            self?.handlePowerEvent(.didWake)
        }

        let distributed = DistributedNotificationCenter.default()
        distributed.addObserver(
            forName: NSNotification.Name("com.apple.screenIsLocked"),
            object: nil,
            queue: .main
        ) { [weak self] _ in
            self?.handlePowerEvent(.screenIsLocked)
        }
        distributed.addObserver(
            forName: NSNotification.Name("com.apple.screenIsUnlocked"),
            object: nil,
            queue: .main
        ) { [weak self] _ in
            self?.handlePowerEvent(.screenIsUnlocked)
        }
    }

    func handlePowerEvent(_ source: MacPowerEventSource) {
        let transition = powerPolicy.apply(source)
        syncPowerKeepAlive()

        switch source {
        case .screenIsLocked, .sessionDidResignActive:
            NSLog("DeskMate: system lock/session event (%@), suspended=%d inputBlocked=%d clipboardBlocked=%d",
                  source.rawValue,
                  powerPolicy.isCaptureSuspended ? 1 : 0,
                  powerPolicy.isInputBlocked ? 1 : 0,
                  powerPolicy.isClipboardBlocked ? 1 : 0)
            // One-shot input reset prevents stuck modifier/touch states when locking via hotkey,
            // while keeping live lock-screen SCStream capture and USB links active while displays are awake.
            for channel in allActiveChannelsSorted() {
                channel.inputEngine.reset(displayBounds: channel.displaySession?.bounds())
            }
            syncMomentumTimer()
            syncClipboardSyncCoordinator()
            if powerPolicy.isCaptureSuspended {
                wakeDebounceWorkItem?.cancel()
                wakeDebounceWorkItem = nil
                for channel in allActiveChannelsSorted() {
                    channel.captureRecoveryTask?.cancel()
                    channel.captureRecoveryTask = nil
                    channel.captureRetryCount = 0
                    channel.captureError = nil
                    if channel.captureWanted && videoEnabled && !channel.removedFromBridge {
                        channel.capturePausedForSystemState = true
                    }
                    if channel.capture != nil {
                        stopCapture(for: channel, destroyAutoDisplay: false)
                    }
                }
            }
            syncWindow()

        case .screensDidSleep:
            NSLog("DeskMate: system display sleep event (%@), suspended=%d inputBlocked=%d clipboardBlocked=%d",
                  source.rawValue,
                  powerPolicy.isCaptureSuspended ? 1 : 0,
                  powerPolicy.isInputBlocked ? 1 : 0,
                  powerPolicy.isClipboardBlocked ? 1 : 0)
            wakeDebounceWorkItem?.cancel()
            wakeDebounceWorkItem = nil
            for channel in allActiveChannelsSorted() {
                channel.inputEngine.reset(displayBounds: channel.displaySession?.bounds())
            }
            syncMomentumTimer()
            syncClipboardSyncCoordinator()
            if powerPolicy.isCaptureSuspended {
                for channel in allActiveChannelsSorted() {
                    channel.captureRecoveryTask?.cancel()
                    channel.captureRecoveryTask = nil
                    channel.captureRetryCount = 0
                    channel.captureError = nil
                    if channel.captureWanted && videoEnabled && !channel.removedFromBridge {
                        channel.capturePausedForSystemState = true
                    }
                    if channel.capture != nil {
                        stopCapture(for: channel, destroyAutoDisplay: false)
                    }
                }
            }
            syncWindow()

        case .screensDidWake, .didWake:
            if transition.wasSystemSleeping || source == .didWake {
                pendingWakeFromSystemSleep = true
            }
            let effectiveWasSystemSleeping = pendingWakeFromSystemSleep
            let delay = MacSystemPowerPolicy.wakeRecoveryDebounceSeconds(
                wasSystemSleeping: effectiveWasSystemSleeping,
                source: source
            )
            NSLog("DeskMate: system wake event (%@), scheduling debounced recovery in %.2fs (wasSleep=%d locked=%d suspended=%d)",
                  source.rawValue, delay, effectiveWasSystemSleeping ? 1 : 0,
                  powerPolicy.screenLocked ? 1 : 0, powerPolicy.isCaptureSuspended ? 1 : 0)
            wakeDebounceWorkItem?.cancel()
            let work = DispatchWorkItem { [weak self] in
                self?.performDebouncedWakeRecovery(source: source, wasSystemSleeping: effectiveWasSystemSleeping)
            }
            wakeDebounceWorkItem = work
            DispatchQueue.main.asyncAfter(deadline: .now() + delay, execute: work)
            if !options.dryRun {
                updateManager.checkForUpdatesIfThrottled(reason: source.rawValue)
            }

        case .screenIsUnlocked, .sessionDidBecomeActive:
            syncClipboardSyncCoordinator()
            let effectiveWasSystemSleeping = pendingWakeFromSystemSleep
            let hasMissingCapture = allActiveChannelsSorted().contains {
                $0.captureWanted && videoEnabled && !$0.removedFromBridge && $0.capture == nil
            }
            let hasActiveStreamingLinks = channels.values.contains {
                $0.bridgeState == "streaming" && !$0.removedFromBridge
            }
            let hadPassiveDisconnect = !(latestSnapshot?.passivelyDisconnectedIds?.isEmpty ?? true)
            let needsRecovery = effectiveWasSystemSleeping || hasMissingCapture || !hasActiveStreamingLinks || hadPassiveDisconnect

            if needsRecovery {
                guard !powerPolicy.isCaptureSuspended || effectiveWasSystemSleeping else {
                    NSLog("DeskMate: ignoring %@ recovery while displays still sleeping", source.rawValue)
                    syncWindow()
                    return
                }
                let delay = MacSystemPowerPolicy.wakeRecoveryDebounceSeconds(
                    wasSystemSleeping: effectiveWasSystemSleeping,
                    source: source
                )
                NSLog("DeskMate: system unlock event (%@), scheduling debounced recovery in %.2fs (wasSleep=%d missingCapture=%d)",
                      source.rawValue, delay, effectiveWasSystemSleeping ? 1 : 0, hasMissingCapture ? 1 : 0)
                wakeDebounceWorkItem?.cancel()
                let work = DispatchWorkItem { [weak self] in
                    self?.performDebouncedWakeRecovery(source: source, wasSystemSleeping: effectiveWasSystemSleeping)
                }
                wakeDebounceWorkItem = work
                DispatchQueue.main.asyncAfter(deadline: .now() + delay, execute: work)
            } else {
                NSLog("DeskMate: system unlock event (%@), capture remained live; refreshing keyframes without pipeline restart",
                      source.rawValue)
                for channel in allActiveChannelsSorted() {
                    channel.capture?.requestKeyframe()
                }
                syncWindow()
            }

        case .willSleep:
            handleSystemEvent(DM_HOST_EVENT_WILL_SLEEP)
        }
    }

    private func performDebouncedWakeRecovery(source: MacPowerEventSource, wasSystemSleeping: Bool) {
        wakeDebounceWorkItem = nil
        let effectiveWasSystemSleeping = wasSystemSleeping || pendingWakeFromSystemSleep
        pendingWakeFromSystemSleep = false

        let hasActiveStreamingLinks = channels.values.contains {
            $0.bridgeState == "streaming" && !$0.removedFromBridge
        }
        let hadPassiveDisconnect = !(latestSnapshot?.passivelyDisconnectedIds?.isEmpty ?? true)
        let shouldWakeBridge = MacSystemPowerPolicy.shouldInvokeBridgeSystemWake(
            source: source,
            wasSystemSleeping: effectiveWasSystemSleeping,
            hasActiveStreamingLinks: hasActiveStreamingLinks,
            hadPassiveDisconnect: hadPassiveDisconnect
        )

        NSLog("DeskMate: running debounced system wake recovery (%@, wasSleep=%d, locked=%d, suspended=%d, wakeBridge=%d)",
              source.rawValue, effectiveWasSystemSleeping ? 1 : 0,
              powerPolicy.screenLocked ? 1 : 0,
              powerPolicy.isCaptureSuspended ? 1 : 0, shouldWakeBridge ? 1 : 0)

        if shouldWakeBridge, serviceRunning {
            _ = withBridge { dm_bridge_handle_system_wake($0) }
        }

        // Skip capture recovery only if displays or the system are still asleep.
        // When awake on the lock screen (displaysSleeping == false && systemSleeping == false),
        // resume SCStream immediately so single-display users can see and unlock macOS.
        guard !powerPolicy.isCaptureSuspended else {
            syncPowerKeepAlive()
            syncWindow()
            return
        }

        if !powerPolicy.shouldSuppressExternalLayoutChanges {
            Task { @MainActor in
                await self.rearrangeAllVirtualDisplays()
            }
        }
        for channel in allActiveChannelsSorted() {
            if let preferredScale = (!channel.deviceID.isEmpty ? pairedStore.preferredScalePreset(for: channel.deviceID) : nil),
               channel.scalePreset != preferredScale {
                channel.scalePreset = preferredScale
                if channel.displaySession != nil {
                    let linkID = channel.linkID
                    Task { @MainActor in self.setScalePreset(preferredScale, for: linkID) }
                }
            }
            channel.capturePausedForSystemState = false
            guard channel.captureWanted, videoEnabled, !channel.removedFromBridge else { continue }
            if let capture = channel.capture {
                capture.requestKeyframe()
            } else if !channel.captureStarting && cachedScreenPermission {
                channel.captureRecoveryTask?.cancel()
                channel.captureRecoveryTask = nil
                channel.captureRetryCount = 0
                channel.captureError = nil
                Task { @MainActor in
                    await self.startCaptureIfNeeded(for: channel)
                }
            }
        }
        syncClipboardSyncCoordinator()
        syncPowerKeepAlive()
        syncWindow()
    }

    func handleSystemEvent(_ event: Int) {
        if event == DM_HOST_EVENT_WILL_SLEEP {
            wakeDebounceWorkItem?.cancel()
            wakeDebounceWorkItem = nil
            pendingWakeFromSystemSleep = false
            _ = powerPolicy.apply(.willSleep)
            syncPowerKeepAlive()
            syncClipboardSyncCoordinator()
            TouchBarCoordinator.shared.reset()
            for channel in allActiveChannelsSorted() {
                channel.inputEngine.reset(displayBounds: channel.displaySession?.bounds())
            }
            syncMomentumTimer()
        }
        guard let status = withBridge({ dm_bridge_host_event($0, Int32(event)) }) else { return }
        if status != 0 {
            NSLog("DeskMate: host event %d not applied (status %d)", Int32(event), status)
        }
        if event == DM_HOST_EVENT_WILL_SLEEP {
            windowSnapback.cancelAllPendingRestores()
            stopAudioCapture()
            forceRestoreDefaultInputForVirtualMic()
            ClipboardSyncCoordinator.shared.stop()
            clipboardToastDismissWorkItem?.cancel()
            clipboardToastDismissWorkItem = nil
            for channel in channels.values {
                channel.captureWanted = false
                channel.capturePausedForSystemState = false
                stopCapture(for: channel, destroyAutoDisplay: true, immediate: true)
            }
            if let dryRunChannel {
                dryRunChannel.captureWanted = false
                dryRunChannel.capturePausedForSystemState = false
                stopCapture(for: dryRunChannel, destroyAutoDisplay: true, immediate: true)
            }
        }
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        if preparedForAppUpdateExit {
            return .terminateNow
        }
        guard !terminationPending else { return .terminateLater }
        terminationPending = true
        performanceMonitorController?.shutdown()
        syncPowerKeepAlive()
        powerKeepAlive.release()
        wakeDebounceWorkItem?.cancel()
        wakeDebounceWorkItem = nil
        stopAudioCapture()
        ClipboardSyncCoordinator.shared.stop()
        clipboardToastDismissWorkItem?.cancel()
        clipboardToastDismissWorkItem = nil
        if let activityToken {
            ProcessInfo.processInfo.endActivity(activityToken)
            self.activityToken = nil
        }
        timer?.invalidate()
        timer = nil
        keyframeTimer?.invalidate()
        keyframeTimer = nil
        momentumTimer?.cancel()
        momentumTimer = nil
        lanDiscoveryPublisher.stop()
        TouchBarCoordinator.shared.reset()
        _ = withBridge { dm_bridge_stop($0) }
        var seen = Set<ObjectIdentifier>()
        let allChannels = (Array(channels.values) + (dryRunChannel.map { [$0] } ?? []) + stoppingChannels).filter {
            seen.insert(ObjectIdentifier($0)).inserted
        }
        for channel in allChannels {
            channel.captureWanted = false
            channel.captureRecoveryTask?.cancel()
            channel.destroyDisplayTask?.cancel()
        }
        let activeChannels = allChannels.filter {
            $0.capture != nil || $0.captureStarting || $0.captureStopTask != nil
        }
        guard !activeChannels.isEmpty else { return .terminateNow }

        // AppKit keeps the main run loop available while ScreenCaptureKit stops.
        var replied = false
        func finish() {
            guard !replied else { return }
            replied = true
            sender.reply(toApplicationShouldTerminate: true)
        }
        // Preserve the shutdown deadline if a system capture request never returns.
        DispatchQueue.main.asyncAfter(deadline: .now() + 5) { finish() }
        Task { @MainActor in
            for channel in activeChannels {
                await channel.waitForCaptureStartToFinish()
                await channel.captureStopTask?.value
                if let capture = channel.capture {
                    channel.capture = nil
                    await capture.stop()
                }
            }
            finish()
        }
        return .terminateLater
    }

    func applicationWillTerminate(_ notification: Notification) {
        updateManager.stopBackgroundScheduling()
        performanceMonitorController?.shutdown()
        powerKeepAlive.release()
        forceRestoreDefaultInputForVirtualMic()
        TouchBarCoordinator.shared.reset()
        ClipboardSyncCoordinator.shared.stop()
        windowSnapback.cancelAllPendingRestores()
        var seen = Set<ObjectIdentifier>()
        let allChannels = (Array(channels.values) + (dryRunChannel.map { [$0] } ?? []) + stoppingChannels).filter {
            seen.insert(ObjectIdentifier($0)).inserted
        }
        for channel in allChannels {
            channel.inputEngine.reset(displayBounds: channel.displaySession?.bounds())
            if windowSnapbackEnabled && channel.workMode == 1 && !channel.deviceID.isEmpty,
               let session = channel.displaySession, session.info.createdByUs {
                windowSnapback.captureFinalSnapshotSync(deviceId: channel.deviceID, displayID: session.info.displayID)
            }
            channel.displaySession?.destroy()
            channel.displaySession = nil
        }
        manualPreviewSession?.destroy()
        manualPreviewSession = nil
        channels.removeAll()
        stoppingChannels.removeAll()
        dryRunChannel = nil
        lanDiscoveryPublisher.stop()
        if let handle = bridgeHandle {
            bridgeHandle = nil
            handle.invalidateAndDestroy()
        }
    }

    func fail(_ message: String) {
        if fatalError == nil {
            fatalError = message
        }
        NSLog("DeskMate error: %@", message)
        DispatchQueue.main.async { [weak self] in
            self?.syncWindow()
        }
    }
}
