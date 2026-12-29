import AppKit
import Foundation

// Adapters for state consumed by the GPUI application.

enum HostWindow {
    enum NavMode: Equatable {
        case devices
        case add
        case settings
    }
}

enum OinkSettingsSection: Equatable {
    case general
    case appearance
    case network
    case layout
    case display
    case touch
    case clipboard
    case audio
    case diagnostics
    case system
}

struct PerformanceMonitorSamplePayload {
    let sample: PerformanceSample
    let deviceName: String
    let activeLinkID: UInt64?
    let availableDevices: [(linkID: UInt64, name: String)]
}

final class PerformanceMonitorPanelController {
    var isVisible: Bool = false
    var onVisibilityChange: ((Bool) -> Void)?

    init(sampleProvider _: @escaping (UInt64?) -> PerformanceMonitorSamplePayload) {}

    func toggle() {
        isVisible.toggle()
        onVisibilityChange?(isVisible)
    }

    func shutdown() {
        isVisible = false
    }
}

extension AppController {
    func syncDockVisibility() {}

    /// Headless embedded startup: brings up real Bridge, VirtualDisplay, ScreenCaptureKit,
    /// VideoToolbox, InputInjector, Audio, LanDiscovery, PairedDeviceStore, UpdateManager,
    /// and system power observers without creating legacy SwiftUI windows or status items.
    func startEmbedded() {
        embeddedMode = true
        isEmbeddedStopping = false
        diagnosticReportDirty = true
        appendDiagnosticLog("startEmbedded (autoStart=\(autoStartService), dryRun=\(options.dryRun))", source: "app")
        activityToken = ProcessInfo.processInfo.beginActivity(
            options: [.userInitiatedAllowingIdleSystemSleep, .latencyCritical],
            reason: "DeskMate real-time extended display streaming"
        )
        startupStatus = startupManager.currentStatus()
        let perfController = PerformanceMonitorPanelController { [weak self] preferredLinkID in
            guard let self else {
                return PerformanceMonitorSamplePayload(
                    sample: PerformanceSample(
                        timestamp: ProcessInfo.processInfo.systemUptime,
                        fps: 0,
                        rttMs: 0,
                        bitrateMbps: 0,
                        lossPercent: 0,
                        fecRecovered: 0,
                        transportLabel: "离线",
                        connected: false
                    ),
                    deviceName: "未连接设备",
                    activeLinkID: nil,
                    availableDevices: []
                )
            }
            return self.currentPerformanceSamplePayload(preferredLinkID: preferredLinkID)
        }
        perfController.onVisibilityChange = { [weak self] _ in
            self?.syncWindow()
        }
        self.performanceMonitorController = perfController

        NotificationCenter.default.addObserver(
            forName: NSApplication.didChangeScreenParametersNotification,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            Task { @MainActor in
                self?.handleExternalDisplayParametersChanged()
            }
        }

        startTimer()
        if !options.dryRun {
            observeSystemEvents()
        }
        updateManager.onChange = { [weak self] _ in
            self?.syncWindow()
        }
        lanDiscoveryPublisher.onStateChange = { [weak self] _ in
            DispatchQueue.main.async {
                self?.syncWindow()
            }
        }
        ClipboardSyncCoordinator.shared.onToast = { [weak self] message, isWarning in
            self?.showClipboardToast(message, isWarning: isWarning)
        }
        if !options.dryRun {
            updateManager.startBackgroundScheduling()
        }
        if autoStartService || options.dryRun {
            serviceRunning = true
            prepare()
        } else {
            serviceRunning = false
            lastRawSnapshot = "{\"activeLinkCount\":0,\"links\":[],\"state\":\"stopped\"}"
            syncWindow()
        }
        refreshPairedDevices()
        syncWindow()
    }

    /// Graceful headless teardown without calling `NSApplication.terminate`.
    func stopEmbedded() {
        guard !terminationPending else { return }
        terminationPending = true
        isEmbeddedStopping = true
        pairedDeviceScanPending = false
        appendDiagnosticLog("stopEmbedded", source: "app")
        serviceRunning = false
        updateManager.stopBackgroundScheduling()
        performanceMonitorController?.shutdown()
        powerKeepAlive.release()
        stopAudioCapture()
        forceRestoreDefaultInputForVirtualMic()
        TouchBarCoordinator.shared.reset()
        ClipboardSyncCoordinator.shared.stop()
        clipboardToastDismissWorkItem?.cancel()
        clipboardToastDismissWorkItem = nil
        wakeDebounceWorkItem?.cancel()
        wakeDebounceWorkItem = nil
        layoutVerifyWorkItem?.cancel()
        layoutVerifyWorkItem = nil
        timer?.invalidate()
        timer = nil
        keyframeTimer?.invalidate()
        keyframeTimer = nil
        momentumTimer?.cancel()
        momentumTimer = nil
        if let token = activityToken {
            ProcessInfo.processInfo.endActivity(token)
            activityToken = nil
        }
        windowSnapback.cancelAllPendingRestores()

        var seen = Set<ObjectIdentifier>()
        let allChannels = (Array(channels.values) + (dryRunChannel.map { [$0] } ?? []) + stoppingChannels).filter {
            seen.insert(ObjectIdentifier($0)).inserted
        }
        for channel in allChannels {
            channel.inputEngine.reset(displayBounds: channel.displaySession?.bounds())
            channel.captureWanted = false
            channel.captureRecoveryTask?.cancel()
            channel.captureRecoveryTask = nil
            channel.destroyDisplayTask?.cancel()
            channel.destroyDisplayTask = nil
        }

        let activeChannels = allChannels.filter {
            $0.capture != nil || $0.inFlightCapture != nil || $0.captureStarting || $0.captureStopTask != nil
        }
        if !activeChannels.isEmpty {
            _ = withBridge { dm_bridge_stop($0) }
            // Immediately bump captureGeneration and signal requestStop() on both active
            // and in-flight pipelines before awaiting teardown, matching applicationShouldTerminate.
            var detachedPipelines: [(channel: DeviceChannel, capture: CapturePipeline?, inFlight: CapturePipeline?)] = []
            for channel in activeChannels {
                let (capture, inFlight) = CaptureLifecyclePolicy.cancelAndBumpGeneration(
                    generation: &channel.captureGeneration,
                    active: &channel.capture,
                    inFlight: &channel.inFlightCapture
                )
                capture?.requestStop()
                inFlight?.requestStop()
                detachedPipelines.append((channel, capture, inFlight))
            }
            final class CompletionState: @unchecked Sendable {
                private let lock = NSLock()
                private var finished = false
                let semaphore: DispatchSemaphore?

                init(useSemaphore: Bool) {
                    self.semaphore = useSemaphore ? DispatchSemaphore(value: 0) : nil
                }

                func markDone() {
                    lock.lock()
                    finished = true
                    lock.unlock()
                    semaphore?.signal()
                }

                func isDone() -> Bool {
                    lock.lock()
                    defer { lock.unlock() }
                    return finished
                }
            }
            let completion = CompletionState(useSemaphore: !Thread.isMainThread)
            Task { @MainActor in
                await withTaskGroup(of: Void.self) { group in
                    for entry in detachedPipelines {
                        let channel = entry.channel
                        let capture = entry.capture
                        let inFlight = entry.inFlight
                        group.addTask { @MainActor in
                            await channel.waitForCaptureStartToFinish()
                            await channel.captureStopTask?.value
                            channel.captureStopTask = nil
                            if let capture {
                                await capture.stop()
                            }
                            if let inFlight, inFlight !== capture {
                                await inFlight.stop()
                            }
                            if let lateCapture = channel.capture {
                                channel.capture = nil
                                lateCapture.requestStop()
                                await lateCapture.stop()
                            }
                            if let lateInFlight = channel.inFlightCapture {
                                channel.inFlightCapture = nil
                                lateInFlight.requestStop()
                                await lateInFlight.stop()
                            }
                        }
                    }
                }
                completion.markDone()
            }
            let deadline = Date(timeIntervalSinceNow: 3.0)
            if let semaphore = completion.semaphore {
                _ = semaphore.wait(timeout: .now() + 3.0)
            } else {
                // Pump the main run loop so @MainActor capture teardown continuations
                // complete without deadlocking when stopEmbedded() runs on MainActor.
                while Date() < deadline && !completion.isDone() {
                    RunLoop.current.run(
                        mode: .default,
                        before: min(deadline, Date(timeIntervalSinceNow: 0.01))
                    )
                }
            }
            for channel in activeChannels {
                let (capture, inFlight) = CaptureLifecyclePolicy.cancelAndBumpGeneration(
                    generation: &channel.captureGeneration,
                    active: &channel.capture,
                    inFlight: &channel.inFlightCapture
                )
                if let capture {
                    capture.requestStop()
                    Task.detached { await capture.stop() }
                }
                if let inFlight, inFlight !== capture {
                    inFlight.requestStop()
                    Task.detached { await inFlight.stop() }
                }
            }
        }

        for channel in allChannels {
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
}
