import AppKit
import CoreMedia
import CoreVideo
import Foundation
@preconcurrency import ScreenCaptureKit

enum CaptureError: Error, CustomStringConvertible {
    case targetDisplayMissing(UInt32)
    case outputRegistration(String)
    case start(String)
    case encoderCreation(String)

    var description: String {
        switch self {
        case .targetDisplayMissing(let displayID):
            return "ScreenCaptureKit did not expose display \(displayID); refusing to fall back to the main display"
        case .outputRegistration(let message):
            return "screen output registration failed: \(message)"
        case .start(let message):
            return "ScreenCaptureKit start failed: \(message)"
        case .encoderCreation(let message):
            return "encoder creation failed: \(message)"
        }
    }
}

struct CaptureStatsSnapshot {
    let targetFrameRate: Double
    let receivedFrames: Int
    let idlePacedFrames: Int
    let encodedFrames: Int
    let keyframeCount: Int
    let windowKeyframes: Int
    let lastCompletedWindowKeyframes: Int
    let encoderDroppedFrames: Int
    let skippedStatusFrames: Int
    let windowFps: Double
    let windowMinGapMs: Double
    let windowAvgGapMs: Double
    let windowMaxGapMs: Double
    let encodeAvgMs: Double
    let encodeMaxMs: Double
    let encodeSubmitAvgMs: Double
    let targetBitrateMbps: Double
    let effectiveColorSpaceLabel: String
    let lastEncodedOutputUptime: TimeInterval
    let lastIdleSubmittedUptime: TimeInterval
    let isIdlePaced: Bool
}

enum ColorProfileAckRetryPolicy {
    static func shouldRetry(
        pendingRevision: UInt64?,
        currentRevision: UInt64
    ) -> Bool {
        guard let pendingRevision else { return false }
        return pendingRevision == currentRevision
    }

    static func shouldAcceptCallback(
        appliedRevision: UInt64,
        currentRevision: UInt64
    ) -> Bool {
        appliedRevision == 0 || appliedRevision == currentRevision
    }
}

struct StartupConfigSyncPlan: Equatable {
    let qualityChanged: Bool
    let colorChanged: Bool
    let dynamicRangeRawToReplay: Int32
    let shouldSendInitialAck: Bool

    static func evaluate(
        startQualityRevision: UInt64,
        currentQualityRevision: UInt64,
        startQualityPreset: StreamQualityPreset,
        currentQualityPreset: StreamQualityPreset,
        startMaxBitrateMbps: Int,
        currentMaxBitrateMbps: Int,
        startColorProfileRevision: UInt64,
        currentColorProfileRevision: UInt64,
        startColorProfileMode: ColorProfileMode,
        currentColorProfileMode: ColorProfileMode,
        startDynamicRangeRaw: Int32,
        currentDynamicRangeRaw: Int32,
        startDynamicRangeMode: DynamicRangeMode,
        currentDynamicRangeMode: DynamicRangeMode,
        startForceFallback8Bit: Bool,
        currentForceFallback8Bit: Bool
    ) -> StartupConfigSyncPlan {
        let qualityChanged =
            currentQualityRevision != startQualityRevision ||
            currentQualityPreset != startQualityPreset ||
            currentMaxBitrateMbps != startMaxBitrateMbps
        let colorChanged =
            currentColorProfileRevision != startColorProfileRevision ||
            currentColorProfileMode != startColorProfileMode ||
            currentDynamicRangeRaw != startDynamicRangeRaw ||
            currentDynamicRangeMode != startDynamicRangeMode ||
            currentForceFallback8Bit != startForceFallback8Bit
        return StartupConfigSyncPlan(
            qualityChanged: qualityChanged,
            colorChanged: colorChanged,
            dynamicRangeRawToReplay: currentDynamicRangeRaw,
            shouldSendInitialAck: !colorChanged
        )
    }
}

struct CaptureStartTicket: Equatable {
    let generation: UInt64
}

enum CaptureCommitAction<Pipeline: AnyObject> {
    case commit(replacing: Pipeline?)
    case rejectStale
}

enum CaptureLifecyclePolicy {
    static func beginStart<Pipeline: AnyObject>(
        generation: UInt64,
        inFlight: inout Pipeline?,
        pipeline: Pipeline
    ) -> CaptureStartTicket {
        inFlight = pipeline
        return CaptureStartTicket(generation: generation)
    }

    static func cancelAndBumpGeneration<Pipeline: AnyObject>(
        generation: inout UInt64,
        active: inout Pipeline?,
        inFlight: inout Pipeline?
    ) -> (active: Pipeline?, inFlight: Pipeline?) {
        generation &+= 1
        let prevActive = active
        let prevInFlight = inFlight
        active = nil
        inFlight = nil
        return (prevActive, prevInFlight)
    }

    static func finishStart<Pipeline: AnyObject>(
        ticket: CaptureStartTicket,
        currentGeneration: UInt64,
        isAllowed: Bool,
        active: inout Pipeline?,
        inFlight: inout Pipeline?,
        pipeline: Pipeline
    ) -> CaptureCommitAction<Pipeline> {
        if inFlight === pipeline {
            inFlight = nil
        }
        guard ticket.generation == currentGeneration, isAllowed else {
            return .rejectStale
        }
        let previous = (active !== pipeline) ? active : nil
        active = pipeline
        return .commit(replacing: previous)
    }
}

struct VirtualDisplayReclaimCandidate: Equatable {
    let linkID: UInt64
    let deviceID: String
    let deviceSerial: String
    let siblingLinkIDs: Set<UInt64>
    let hasCreatedVirtualDisplay: Bool
    let isStoppingChannel: Bool
    let isLanSilenced: Bool
    let captureWanted: Bool
    let hasActiveCapture: Bool
}

enum VirtualDisplayReclaimPolicy {
    static func isSamePhysicalDevice(
        target: VirtualDisplayReclaimCandidate,
        other: VirtualDisplayReclaimCandidate
    ) -> Bool {
        if target.linkID == other.linkID { return false }
        let targetID = target.deviceID.trimmingCharacters(in: .whitespacesAndNewlines)
        let otherID = other.deviceID.trimmingCharacters(in: .whitespacesAndNewlines)
        if !targetID.isEmpty && !otherID.isEmpty && targetID == otherID {
            return true
        }
        let targetSerial = target.deviceSerial.trimmingCharacters(in: .whitespacesAndNewlines)
        let otherSerial = other.deviceSerial.trimmingCharacters(in: .whitespacesAndNewlines)
        if !targetSerial.isEmpty && !otherSerial.isEmpty &&
            targetSerial.caseInsensitiveCompare(otherSerial) == .orderedSame {
            return true
        }
        if target.siblingLinkIDs.contains(other.linkID) ||
            other.siblingLinkIDs.contains(target.linkID) {
            return true
        }
        return false
    }

    static func shouldReclaimDisplay(
        for target: VirtualDisplayReclaimCandidate,
        from candidate: VirtualDisplayReclaimCandidate
    ) -> Bool {
        guard candidate.hasCreatedVirtualDisplay else { return false }
        guard isSamePhysicalDevice(target: target, other: candidate) else { return false }
        if candidate.isStoppingChannel {
            return true
        }
        if candidate.isLanSilenced || (!candidate.captureWanted && !candidate.hasActiveCapture) {
            return true
        }
        return false
    }
}

enum BoundedTeardownOutcome: Equatable {
    case completed
    case timedOut
}

enum BoundedTeardownPolicy {
    static let defaultStreamStopTimeoutNs: UInt64 = 1_200_000_000
    static let defaultEncoderDrainTimeoutNs: UInt64 = 800_000_000

    static func runAsyncWithTimeout(
        timeoutNs: UInt64,
        operation: @escaping () async -> Void
    ) async -> BoundedTeardownOutcome {
        await withCheckedContinuation { continuation in
            let lock = NSLock()
            var resumed = false
            let resumeOnce: (BoundedTeardownOutcome) -> Void = { outcome in
                lock.lock()
                let shouldResume = !resumed
                resumed = true
                lock.unlock()
                if shouldResume {
                    continuation.resume(returning: outcome)
                }
            }

            let timeoutTask = Task.detached(priority: .utility) {
                do {
                    try await Task.sleep(nanoseconds: timeoutNs)
                } catch {
                    return
                }
                resumeOnce(.timedOut)
            }

            Task.detached(priority: .utility) {
                await operation()
                resumeOnce(.completed)
                timeoutTask.cancel()
            }
        }
    }

    static func runBlockingWithTimeout(
        timeoutNs: UInt64,
        queue: DispatchQueue,
        operation: @escaping () -> Void
    ) async -> BoundedTeardownOutcome {
        await withCheckedContinuation { continuation in
            let lock = NSLock()
            var resumed = false
            let resumeOnce: (BoundedTeardownOutcome) -> Void = { outcome in
                lock.lock()
                let shouldResume = !resumed
                resumed = true
                lock.unlock()
                if shouldResume {
                    continuation.resume(returning: outcome)
                }
            }

            let timeoutTask = Task.detached(priority: .utility) {
                do {
                    try await Task.sleep(nanoseconds: timeoutNs)
                } catch {
                    return
                }
                resumeOnce(.timedOut)
            }

            queue.async {
                operation()
                resumeOnce(.completed)
                timeoutTask.cancel()
            }
        }
    }
}

enum FirstFrameWatchdogVerdict: Equatable {
    case ok
    case screenCaptureStalled
    case encoderStalled(shouldFallbackToNV12: Bool)
}

enum FirstFrameWatchdogCheckAction: Equatable {
    case cancel
    case rearm(remainingSeconds: TimeInterval)
    case fail(FirstFrameWatchdogVerdict)
}

enum FirstFrameWatchdogPolicy {
    static let defaultTimeoutSeconds: TimeInterval = 3.5
    static let p010FastTimeoutSeconds: TimeInterval = 1.0
    static let p010MinReceivedFrames: Int = 20
    static let p010FastRecoveryDelaySeconds: TimeInterval = 0.05
    static let p010StallPrefix = "FIRST_FRAME_WATCHDOG_P010_STALL:"
    static let captureStallPrefix = "FIRST_FRAME_WATCHDOG_CAPTURE_STALL:"
    static let encoderStallPrefix = "FIRST_FRAME_WATCHDOG_ENCODE_STALL:"

    static func initialTimeoutSeconds(
        pixelFormat: StreamPixelFormat,
        fullTimeoutSeconds: TimeInterval = defaultTimeoutSeconds
    ) -> TimeInterval {
        if pixelFormat == .p010 && fullTimeoutSeconds > p010FastTimeoutSeconds {
            return p010FastTimeoutSeconds
        }
        return fullTimeoutSeconds
    }

    static func evaluateCheck(
        framesReceived: Int,
        framesEncoded: Int,
        pixelFormat: StreamPixelFormat,
        elapsedSeconds: TimeInterval,
        fullTimeoutSeconds: TimeInterval = defaultTimeoutSeconds,
        minP010ReceivedFrames: Int = p010MinReceivedFrames
    ) -> FirstFrameWatchdogCheckAction {
        if framesEncoded > 0 {
            return .cancel
        }
        let remaining = fullTimeoutSeconds - elapsedSeconds
        if remaining > 0.001 {
            if pixelFormat == .p010 && framesReceived >= minP010ReceivedFrames {
                return .fail(.encoderStalled(shouldFallbackToNV12: true))
            }
            return .rearm(remainingSeconds: remaining)
        }
        let verdict = evaluate(
            framesReceived: framesReceived,
            framesEncoded: framesEncoded,
            pixelFormat: pixelFormat
        )
        return .fail(verdict)
    }

    static func recoveryDelaySeconds(reason: String, attempt: Int) -> TimeInterval {
        if reason.hasPrefix(p010StallPrefix) {
            return p010FastRecoveryDelaySeconds
        }
        switch attempt {
        case 1: return 0.5
        case 2: return 1.0
        case 3: return 2.0
        default: return 3.0
        }
    }

    static func evaluate(
        framesReceived: Int,
        framesEncoded: Int,
        pixelFormat: StreamPixelFormat
    ) -> FirstFrameWatchdogVerdict {
        if framesEncoded > 0 {
            return .ok
        }
        if framesReceived == 0 {
            return .screenCaptureStalled
        }
        return .encoderStalled(shouldFallbackToNV12: pixelFormat == .p010)
    }

    static func failureMessage(
        verdict: FirstFrameWatchdogVerdict,
        displayID: UInt32,
        framesReceived: Int,
        timeoutSeconds: TimeInterval,
        pixelFormatLabel: String
    ) -> String? {
        let sec = String(format: "%.1f", timeoutSeconds)
        switch verdict {
        case .ok:
            return nil
        case .screenCaptureStalled:
            return "\(captureStallPrefix) ScreenCaptureKit produced 0 frames in \(sec)s (display=\(displayID), fmt=\(pixelFormatLabel))"
        case .encoderStalled(let shouldFallbackToNV12):
            let prefix = shouldFallbackToNV12 ? p010StallPrefix : encoderStallPrefix
            return "\(prefix) VideoToolbox produced 0 encoded frames from \(framesReceived) captured frames in \(sec)s (display=\(displayID), fmt=\(pixelFormatLabel))"
        }
    }
}

final class CapturePipeline: NSObject, SCStreamOutput, SCStreamDelegate {
    let displayID: UInt32
    let width: Int
    let height: Int
    let frameRate: Double
    private let codec: String
    /// Applied (confirmed on active encoder) quality preset and max bitrate.
    private var qualityPreset: StreamQualityPreset
    private var maxBitrateMbps: Int
    /// Latest desired quality preset and max bitrate requested by host/client.
    private var desiredQualityPreset: StreamQualityPreset
    private var desiredMaxBitrateMbps: Int
    private var negotiatedPixelFormat: StreamPixelFormat
    private var colorProfileMode: ColorProfileMode
    private var requestedDynamicRangeMode: DynamicRangeMode
    private var forceFallback8Bit: Bool
    private var resolvedColorConfig: ResolvedStreamColorConfig
    private let sourceIsWideGamut: Bool
    private let sourceSupportsEDR: Bool
    private let captureQueue: DispatchQueue
    private let encodeQueue: DispatchQueue
    private static let teardownQueue = DispatchQueue(
        label: "dev.deskmate.host.capture-teardown",
        qos: .utility,
        attributes: .concurrent
    )
    private static let watchdogQueue = DispatchQueue(
        label: "dev.deskmate.host.capture-watchdog",
        qos: .utility
    )
    private let idlePacer: IdleFramePacer
    private var cachedIsIdlePaced = false
    private let stateLock = NSLock()
    private var encoder: VideoEncoderCore?
    private var firstFrameWatchdogTimer: DispatchSourceTimer?
    private struct PendingEncodeFrame {
        let pixelBuffer: CVPixelBuffer
        let presentationTime: CMTime
        let duration: CMTime
        let encoder: VideoEncoderCore
        let encoderToken: UInt64
        let isIdle: Bool
        let submittedUptime: TimeInterval
    }
    // Single-slot latest-frame mailbox drained on encodeQueue so VideoToolbox
    // spikes never stall captureQueue callbacks or idleTimer ticks.
    private var pendingEncodeFrame: PendingEncodeFrame?
    private var encodeDrainScheduled = false
    // Monotonic allocator for candidate encoder tokens; NEVER mutates encoderToken.
    private var nextEncoderTokenCounter: UInt64 = 0
    // Token representing ONLY the currently active self.encoder.
    private var encoderToken: UInt64 = 0
    // Independent bitrate constraint slots (all in kbps; nil = unconstrained).
    // Effective dynamic target = min(userCap, multiDeviceBudget, lanAbrCap, directOverride, encoder ceiling).
    private var multiDeviceBudgetKbps: UInt32? = nil
    private var lanAbrCapKbps: UInt32? = nil
    private var dynamicBitrateCapKbps: UInt32? = nil
    // Latest effective ABR target bitrate (kbps) persisted across candidate rebuilds.
    private var lastAbrTargetKbps: UInt32 = 0
    // Monotonic config/encoder generation used to fence off-mode recovery snapshots.
    private var configGeneration: UInt64 = 1
    private var stream: SCStream?
    private var idleTimer: DispatchSourceTimer?
    private var lastLiveFrameUptime: Double = 0
    private var recoverySnapshotWorkItem: DispatchWorkItem?
    private var recoveryKeyframeWorkItem: DispatchWorkItem?
    private static let recoverySnapshotDelaySeconds: Double = 0.05
    private static let recoveryKeyframeLiveGraceSeconds: Double = 0.03
    private var started = false
    private var stopping = false
    private var outputRegistered = false
    private var colorUpdateToken: UInt64 = 0
    private var colorUpdateInFlight = false
    private var activeColorProfileRevision: UInt64 = 0
    private var runtimeMain10FallbackOccurred = false
    private var framesReceived = 0
    private var idlePacedFrames = 0
    private var framesSkippedStatus = 0
    private var lastCaptureUptime: Double = 0
    private var windowStartUptime: Double = 0
    private var windowFrames = 0
    private var windowGapCount = 0
    private var windowGapSumMs: Double = 0
    private var windowGapMinMs: Double = .greatestFiniteMagnitude
    private var windowGapMaxMs: Double = 0
    private var lastWindowFps: Double = 0
    private var lastWindowMinGapMs: Double = 0
    private var lastWindowAvgGapMs: Double = 0
    private var lastWindowMaxGapMs: Double = 0
    private var keyframeWindowStartUptime: Double = 0
    private var keyframeWindowBaseline: Int = 0
    private var keyframeLastCompletedWindow: Int = 0
    private var runtimeFailure: String?
    private var lastBacklogKeyframeUptime: Double = 0
    private var lastEncodedOutputUptime: TimeInterval = 0
    private var lastIdleSubmittedUptime: TimeInterval = 0
    private var consecutiveIdleFrames = 0
    private static let idleBitrateClampThreshold = 3
    private(set) var lastDynamicBitrateUpdateSucceeded: Bool = true

    private let keyframeRequestIDProvider: (() -> UInt32)?
    private let onColorConfigChanged: ((ResolvedStreamColorConfig, Bool, UInt64) -> Void)?
    private let onFrame: (EncodedFrame, UInt64) -> Void
    private let onFailure: (_ message: String, _ recoverable: Bool) -> Void

    static func displayIsWideGamut(_ displayID: UInt32) -> Bool {
        let colorSpace = CGDisplayCopyColorSpace(displayID)
        if colorSpace.isWideGamutRGB {
            return true
        }
        if let name = colorSpace.name as String? {
            return name.localizedCaseInsensitiveContains("P3")
        }
        return false
    }

    static func displaySupportsEDR(_ displayID: UInt32) -> Bool {
        let checkScreens = { () -> Bool in
            for screen in NSScreen.screens {
                if let number = screen.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber,
                   number.uint32Value == displayID {
                    return screen.maximumPotentialExtendedDynamicRangeColorComponentValue > 1.0
                }
            }
            return false
        }
        if Thread.isMainThread {
            return checkScreens()
        }
        return DispatchQueue.main.sync(execute: checkScreens)
    }

    static func makeFallback8BitConfig(from config: ResolvedStreamColorConfig) -> ResolvedStreamColorConfig {
        ResolvedStreamColorConfig(
            pixelFormat: .nv12,
            effectiveColorSpace: config.effectiveColorSpace,
            effectiveDynamicRange: .sdr8Bit,
            fallback8Bit: true,
            diagnosticLabel: ResolvedStreamColorConfig.makeDiagnosticLabel(
                colorSpace: config.effectiveColorSpace,
                dynamicRange: .sdr8Bit,
                fallback8Bit: true
            )
        )
    }

    init(
        displayID: UInt32,
        width: Int,
        height: Int,
        frameRate: Double,
        codec: String,
        qualityPreset: StreamQualityPreset = .standard,
        maxBitrateMbps: Int = 0,
        negotiatedPixelFormat: StreamPixelFormat = .nv12,
        colorProfileMode: ColorProfileMode = .auto,
        dynamicRangeMode: DynamicRangeMode = .sdr8Bit,
        forceFallback8Bit: Bool = false,
        idleFrameRatePolicy: IdleFrameRatePolicy = .defaultPolicy,
        keyframeRequestIDProvider: (() -> UInt32)? = nil,
        onColorConfigChanged: ((ResolvedStreamColorConfig, Bool, UInt64) -> Void)? = nil,
        onFrame: @escaping (EncodedFrame, UInt64) -> Void,
        onFailure: @escaping (_ message: String, _ recoverable: Bool) -> Void
    ) {
        self.displayID = displayID
        self.width = width
        self.height = height
        self.frameRate = frameRate
        self.codec = codec
        self.qualityPreset = qualityPreset
        self.maxBitrateMbps = maxBitrateMbps
        self.desiredQualityPreset = qualityPreset
        self.desiredMaxBitrateMbps = maxBitrateMbps
        self.negotiatedPixelFormat = negotiatedPixelFormat
        let wideGamut = Self.displayIsWideGamut(displayID)
        let supportsEDR = Self.displaySupportsEDR(displayID)
        self.sourceIsWideGamut = wideGamut
        self.sourceSupportsEDR = supportsEDR
        self.colorProfileMode = colorProfileMode
        self.requestedDynamicRangeMode = dynamicRangeMode
        self.forceFallback8Bit = forceFallback8Bit
        self.resolvedColorConfig = ResolvedStreamColorConfig.resolve(
            codec: codec,
            negotiatedPixelFormat: negotiatedPixelFormat,
            requestedColorMode: colorProfileMode,
            requestedDynamicRange: dynamicRangeMode,
            sourceIsWideGamut: wideGamut,
            sourceSupportsEDR: supportsEDR,
            forceFallback8Bit: forceFallback8Bit
        )
        self.captureQueue = DispatchQueue(
            label: "dev.deskmate.host.capture.\(displayID)",
            qos: .userInteractive
        )
        self.encodeQueue = DispatchQueue(
            label: "dev.deskmate.host.encode.\(displayID)",
            qos: .userInteractive
        )
        self.idlePacer = IdleFramePacer(targetFrameRate: frameRate, policy: idleFrameRatePolicy)
        self.keyframeRequestIDProvider = keyframeRequestIDProvider
        self.onColorConfigChanged = onColorConfigChanged
        self.onFrame = onFrame
        self.onFailure = onFailure
        super.init()
    }

    deinit {
        idleTimer?.cancel()
        idleTimer = nil
        recoverySnapshotWorkItem?.cancel()
        recoverySnapshotWorkItem = nil
        recoveryKeyframeWorkItem?.cancel()
        recoveryKeyframeWorkItem = nil
        firstFrameWatchdogTimer?.cancel()
        firstFrameWatchdogTimer = nil
    }

    var activeColorConfig: ResolvedStreamColorConfig {
        locked { resolvedColorConfig }
    }

    var activeColorSpace: EffectiveColorSpace {
        locked { resolvedColorConfig.effectiveColorSpace }
    }

    var hasPendingQualityMismatch: Bool {
        locked { desiredQualityPreset != qualityPreset || desiredMaxBitrateMbps != maxBitrateMbps }
    }

    internal var currentEncoderTokenForTesting: UInt64 {
        locked { encoderToken }
    }

    internal var forceRebuildFailureForTesting: Bool = false

    internal func flushCaptureQueueForTesting() {
        captureQueue.sync {}
        encodeQueue.sync {}
    }

    internal var currentAbrTargetKbpsForTesting: UInt32 {
        locked { lastAbrTargetKbps }
    }

    internal func allocateCandidateTokenForTesting() -> UInt64 {
        nextEncoderToken()
    }

    internal var currentConfigGenerationForTesting: UInt64 {
        locked { configGeneration }
    }

    internal var hasRecoveryFrameForTesting: Bool {
        captureQueue.sync { idlePacer.hasRecoveryFrame }
    }

    internal func recordLiveFrameForTesting(
        pixelBuffer: CVPixelBuffer,
        presentationTime: CMTime,
        now: Double = ProcessInfo.processInfo.systemUptime
    ) -> CMTime {
        captureQueue.sync {
            let gen = locked { configGeneration }
            cancelRecoveryKeyframeOnCaptureQueue()
            lastLiveFrameUptime = now
            let pts = idlePacer.recordLiveFrame(
                pixelBuffer: pixelBuffer,
                presentationTime: presentationTime,
                now: now,
                generation: gen
            )
            if !idlePacer.isEnabled {
                scheduleRecoverySnapshotMaterializationOnCaptureQueue(expectedGeneration: gen)
            }
            return pts
        }
    }

    internal func installEncoderForTesting(_ testEncoder: VideoEncoderCore, started: Bool = true) -> UInt64 {
        let token = locked { () -> UInt64 in
            nextEncoderTokenCounter &+= 1
            if nextEncoderTokenCounter == 0 { nextEncoderTokenCounter = 1 }
            let token = nextEncoderTokenCounter
            self.encoder = testEncoder
            self.encoderToken = token
            self.configGeneration &+= 1
            self.pendingEncodeFrame = nil
            self.consecutiveIdleFrames = 0
            self.started = started
            self.stopping = false
            return token
        }
        captureQueue.sync {
            self.cancelRecoveryWorkOnCaptureQueue()
            self.idlePacer.invalidateCachedFrames()
        }
        return token
    }

    private func nextEncoderToken() -> UInt64 {
        return locked {
            nextEncoderTokenCounter &+= 1
            if nextEncoderTokenCounter == 0 { nextEncoderTokenCounter = 1 }
            return nextEncoderTokenCounter
        }
    }

    private func makeEncoderFrameHandler(token: UInt64) -> (EncodedFrame) -> Void {
        return { [weak self] frame in
            guard let self else { return }
            let now = ProcessInfo.processInfo.systemUptime
            let (isCurrent, watchdogToCancel) = self.locked { () -> (Bool, DispatchSourceTimer?) in
                guard !self.stopping, self.encoderToken == token else { return (false, nil) }
                self.lastEncodedOutputUptime = now
                let wd = self.firstFrameWatchdogTimer
                self.firstFrameWatchdogTimer = nil
                return (true, wd)
            }
            watchdogToCancel?.cancel()
            guard isCurrent else { return }
            self.onFrame(frame, token)
        }
    }

    private func cancelFirstFrameWatchdog() {
        let timer = locked { () -> DispatchSourceTimer? in
            let current = firstFrameWatchdogTimer
            firstFrameWatchdogTimer = nil
            return current
        }
        timer?.cancel()
    }

    internal func setStartedForTesting(_ isStarted: Bool, stopping isStopping: Bool = false) {
        locked {
            started = isStarted
            stopping = isStopping
            if !isStarted {
                runtimeFailure = nil
            }
        }
    }

    internal func startFirstFrameWatchdogForTesting(
        timeoutSeconds: TimeInterval = FirstFrameWatchdogPolicy.defaultTimeoutSeconds
    ) {
        startFirstFrameWatchdog(timeoutSeconds: timeoutSeconds)
    }

    internal func cancelFirstFrameWatchdogForTesting() {
        cancelFirstFrameWatchdog()
    }

    private func startFirstFrameWatchdog(
        timeoutSeconds: TimeInterval = FirstFrameWatchdogPolicy.defaultTimeoutSeconds
    ) {
        let pixelFormat = locked { resolvedColorConfig.pixelFormat }
        let initialDelay = FirstFrameWatchdogPolicy.initialTimeoutSeconds(
            pixelFormat: pixelFormat,
            fullTimeoutSeconds: timeoutSeconds
        )
        scheduleFirstFrameWatchdogStep(
            delaySeconds: initialDelay,
            elapsedSeconds: initialDelay,
            fullTimeoutSeconds: timeoutSeconds
        )
    }

    private func scheduleFirstFrameWatchdogStep(
        delaySeconds: TimeInterval,
        elapsedSeconds: TimeInterval,
        fullTimeoutSeconds: TimeInterval
    ) {
        let delayNs = max(100_000_000, Int((delaySeconds * 1_000_000_000.0).rounded()))
        // Create, configure, install, and resume the DispatchSourceTimer under the
        // same lock so no concurrent cancel/stop/deinit can ever release a
        // suspended DispatchSource (which triggers libdispatch SIGTRAP).
        let previousTimer = locked { () -> DispatchSourceTimer? in
            let prev = firstFrameWatchdogTimer
            guard !stopping, started, runtimeFailure == nil else {
                firstFrameWatchdogTimer = nil
                return prev
            }
            let newTimer = DispatchSource.makeTimerSource(queue: Self.watchdogQueue)
            newTimer.schedule(deadline: .now() + .nanoseconds(delayNs))
            newTimer.setEventHandler { [weak self, weak newTimer] in
                guard let self, let fired = newTimer else { return }
                self.handleFirstFrameWatchdogFired(
                    timer: fired,
                    elapsedSeconds: elapsedSeconds,
                    fullTimeoutSeconds: fullTimeoutSeconds
                )
            }
            firstFrameWatchdogTimer = newTimer
            newTimer.resume()
            return prev
        }
        previousTimer?.cancel()
    }

    private func handleFirstFrameWatchdogFired(
        timer: DispatchSourceTimer,
        elapsedSeconds: TimeInterval,
        fullTimeoutSeconds: TimeInterval
    ) {
        let snapshot = locked { () -> (Int, VideoEncoderCore?, ResolvedStreamColorConfig)? in
            guard firstFrameWatchdogTimer === timer else { return nil }
            firstFrameWatchdogTimer = nil
            guard !stopping, started, runtimeFailure == nil else { return nil }
            return (framesReceived, encoder, resolvedColorConfig)
        }
        guard let (received, activeEncoder, colorConfig) = snapshot else { return }
        let encoded = activeEncoder?.encodedFrameCount ?? 0
        switch FirstFrameWatchdogPolicy.evaluateCheck(
            framesReceived: received,
            framesEncoded: encoded,
            pixelFormat: colorConfig.pixelFormat,
            elapsedSeconds: elapsedSeconds,
            fullTimeoutSeconds: fullTimeoutSeconds
        ) {
        case .cancel:
            return
        case .rearm(let remainingSeconds):
            scheduleFirstFrameWatchdogStep(
                delaySeconds: remainingSeconds,
                elapsedSeconds: fullTimeoutSeconds,
                fullTimeoutSeconds: fullTimeoutSeconds
            )
        case .fail(let verdict):
            guard let message = FirstFrameWatchdogPolicy.failureMessage(
                verdict: verdict,
                displayID: displayID,
                framesReceived: received,
                timeoutSeconds: elapsedSeconds,
                pixelFormatLabel: colorConfig.diagnosticLabel
            ) else {
                return
            }
            NSLog("DeskMate: %@", message)
            recordFailure(message, recoverable: true)
        }
    }

    func didTriggerRuntimeMain10Fallback() -> Bool {
        locked { runtimeMain10FallbackOccurred }
    }

    var receivedFrameCount: Int {
        locked { framesReceived }
    }

    var encodedFrameCount: Int {
        let active = locked { encoder }
        return active?.encodedFrameCount ?? 0
    }

    var isRunning: Bool {
        locked { started }
    }

    func statsSnapshot() -> CaptureStatsSnapshot {
        let (received, idlePaced, skipped, wFps, wMin, wAvg, wMax, activeEncoder, colorConfig, windowKeyframes, lastCompletedKeyframeWindow, lastEncOut, lastIdleSub, isIdlePaced) = locked {
            let fps = lastWindowFps > 0 ? lastWindowFps : (
                windowStartUptime > 0 ? Double(windowFrames) / max(0.001, ProcessInfo.processInfo.systemUptime - windowStartUptime) : 0
            )
            let minMs = lastWindowAvgGapMs > 0 ? lastWindowMinGapMs : (windowGapCount > 0 ? windowGapMinMs : 0)
            let avgMs = lastWindowAvgGapMs > 0 ? lastWindowAvgGapMs : (windowGapCount > 0 ? windowGapSumMs / Double(windowGapCount) : 0)
            let maxMs = lastWindowAvgGapMs > 0 ? lastWindowMaxGapMs : (windowGapCount > 0 ? windowGapMaxMs : 0)
            let currentKeyframes = encoder?.keyframeCount ?? 0
            let now = ProcessInfo.processInfo.systemUptime
            if keyframeWindowStartUptime == 0 || currentKeyframes < keyframeWindowBaseline {
                keyframeLastCompletedWindow = 0
                keyframeWindowStartUptime = now
                keyframeWindowBaseline = currentKeyframes
            } else if now - keyframeWindowStartUptime >= 5.0 {
                keyframeLastCompletedWindow = max(
                    0, currentKeyframes - keyframeWindowBaseline)
                let elapsedWindows = max(
                    1, Int((now - keyframeWindowStartUptime) / 5.0))
                keyframeWindowStartUptime += Double(elapsedWindows) * 5.0
                keyframeWindowBaseline = currentKeyframes
            }
            let windowKeyframes = max(0, currentKeyframes - keyframeWindowBaseline)
            return (framesReceived, idlePacedFrames, framesSkippedStatus, fps, minMs, avgMs, maxMs, encoder, resolvedColorConfig, windowKeyframes, keyframeLastCompletedWindow, lastEncodedOutputUptime, lastIdleSubmittedUptime, cachedIsIdlePaced)
        }
        let encodeLatency = activeEncoder?.encodeLatencyMetrics ?? .zero
        return CaptureStatsSnapshot(
            targetFrameRate: frameRate,
            receivedFrames: received,
            idlePacedFrames: idlePaced,
            encodedFrames: activeEncoder?.encodedFrameCount ?? 0,
            keyframeCount: activeEncoder?.keyframeCount ?? 0,
            windowKeyframes: windowKeyframes,
            lastCompletedWindowKeyframes: lastCompletedKeyframeWindow,
            encoderDroppedFrames: activeEncoder?.droppedFrameCount ?? 0,
            skippedStatusFrames: skipped,
            windowFps: wFps,
            windowMinGapMs: wMin,
            windowAvgGapMs: wAvg,
            windowMaxGapMs: wMax,
            encodeAvgMs: encodeLatency.avgMs,
            encodeMaxMs: encodeLatency.maxMs,
            encodeSubmitAvgMs: encodeLatency.submitAvgMs,
            targetBitrateMbps: Double(activeEncoder?.targetBitRateBps ?? 0) / 1_000_000.0,
            effectiveColorSpaceLabel: colorConfig.diagnosticLabel,
            lastEncodedOutputUptime: lastEncOut,
            lastIdleSubmittedUptime: lastIdleSub,
            isIdlePaced: isIdlePaced
        )
    }

    func requestKeyframe() {
        let activeInfo = locked { () -> (VideoEncoderCore, UInt64)? in
            guard !stopping, let encoder else { return nil }
            return (encoder, encoderToken)
        }
        guard let (active, token) = activeInfo else { return }
        active.requestKeyframe()
        scheduleRecoveryKeyframeIfIdleOff(expectedEncoderToken: token)
    }

    func requestKeyframeForBacklog(expectedEncoderToken: UInt64, minIntervalSeconds: Double = 0.1) {
        let now = ProcessInfo.processInfo.systemUptime
        let active = locked { () -> VideoEncoderCore? in
            guard !stopping, started,
                  encoderToken == expectedEncoderToken,
                  now - lastBacklogKeyframeUptime >= minIntervalSeconds else {
                return nil
            }
            lastBacklogKeyframeUptime = now
            return encoder
        }
        guard let active else { return }
        active.requestKeyframe()
        scheduleRecoveryKeyframeIfIdleOff(expectedEncoderToken: expectedEncoderToken)
    }

    enum BitrateConstraintSource {
        case multiDeviceBudget
        case lanAbr
        case directOverride
    }

    private func resolveEffectiveDynamicBitrateKbpsLocked() -> UInt32 {
        var candidates: [UInt32] = []
        if desiredMaxBitrateMbps > 0 {
            candidates.append(UInt32(clamping: desiredMaxBitrateMbps) * 1000)
        }
        if let budget = multiDeviceBudgetKbps, budget > 0 {
            candidates.append(budget)
        }
        if let lan = lanAbrCapKbps, lan > 0 {
            candidates.append(lan)
        }
        if let direct = dynamicBitrateCapKbps, direct > 0 {
            candidates.append(direct)
        }
        return candidates.min() ?? 0
    }

    /// Updates the multi-device allocator budget constraint (in kbps; `nil` clears it).
    /// Converges with user cap and LAN ABR constraints through a single decision entrypoint.
    func updateMultiDeviceBudget(kbps: Int?) {
        let normalized = kbps.flatMap { $0 > 0 ? UInt32(clamping: $0) : nil }
        updateBitrateConstraint(source: .multiDeviceBudget, kbps: normalized)
    }

    /// Updates the LAN adaptive bitrate target constraint (in kbps; `nil` clears it).
    /// Converges with user cap and multi-device budget through a single decision entrypoint.
    func updateLanAbrBitrate(kbps: Int?) {
        let normalized = kbps.flatMap { $0 > 0 ? UInt32(clamping: $0) : nil }
        updateBitrateConstraint(source: .lanAbr, kbps: normalized)
    }

    func updateDynamicBitrate(kbps: Int) {
        guard kbps > 0 else { return }
        updateBitrateConstraint(source: .directOverride, kbps: UInt32(clamping: kbps))
    }

    private func updateBitrateConstraint(source: BitrateConstraintSource, kbps: UInt32?) {
        let dispatchInfo = locked { () -> (VideoEncoderCore, UInt32)? in
            let prevSlot: UInt32?
            switch source {
            case .multiDeviceBudget:
                prevSlot = multiDeviceBudgetKbps
                multiDeviceBudgetKbps = kbps
            case .lanAbr:
                prevSlot = lanAbrCapKbps
                lanAbrCapKbps = kbps
            case .directOverride:
                prevSlot = dynamicBitrateCapKbps
                dynamicBitrateCapKbps = kbps
            }
            if prevSlot == kbps && lastDynamicBitrateUpdateSucceeded {
                return nil
            }
            let prevEffective = lastAbrTargetKbps
            let effective = resolveEffectiveDynamicBitrateKbpsLocked()
            lastAbrTargetKbps = effective
            guard effective > 0 else { return nil }
            guard effective != prevEffective || !lastDynamicBitrateUpdateSucceeded else { return nil }
            guard !stopping, let activeEncoder = encoder else { return nil }
            return (activeEncoder, effective)
        }
        guard let (activeEncoder, _) = dispatchInfo else { return }
        encodeQueue.async { [weak self] in
            guard let self else { return }
            let targetKbps = self.locked { () -> UInt32 in
                guard !self.stopping, self.encoder === activeEncoder else { return 0 }
                return self.lastAbrTargetKbps
            }
            guard targetKbps > 0 else { return }
            let ok = activeEncoder.updateDynamicBitrate(kbps: Int(targetKbps))
            self.locked {
                if self.encoder === activeEncoder {
                    self.lastDynamicBitrateUpdateSucceeded = ok
                }
            }
            if !ok {
                NSLog("DeskMate: dynamic ABR bitrate update to %dkbps failed", targetKbps)
            }
        }
    }

    @discardableResult
    static func applyAbrTargetBeforeCommit(
        candidate: VideoEncoderCore,
        targetKbps: UInt32
    ) -> Bool {
        guard targetKbps > 0 else { return true }
        return candidate.updateDynamicBitrate(kbps: Int(targetKbps))
    }

    func updateIdleFrameRatePolicy(_ policy: IdleFrameRatePolicy) {
        captureQueue.async { [weak self] in
            guard let self else { return }
            self.idlePacer.updatePolicy(policy)
            self.locked { self.cachedIsIdlePaced = self.idlePacer.isIdlePaced }
            if self.idlePacer.isEnabled {
                self.cancelRecoveryWorkOnCaptureQueue()
            } else {
                let gen = self.locked { self.configGeneration }
                if self.idlePacer.hasRecoveryFrame && !self.idlePacer.hasMaterializedRecoverySnapshot {
                    self.scheduleRecoverySnapshotMaterializationOnCaptureQueue(expectedGeneration: gen)
                }
            }
            self.startIdleTimerOnCaptureQueue()
        }
    }

    /// Wakes the idle frame pacer immediately on cursor/input or recovery activity
    /// without waiting for the next slow auto-idle timer tick.
    func notifyActivity() {
        captureQueue.async { [weak self] in
            guard let self else { return }
            let speedChanged = self.idlePacer.recordActivity()
            self.locked { self.cachedIsIdlePaced = self.idlePacer.isIdlePaced }
            if speedChanged {
                self.startIdleTimerOnCaptureQueue()
            }
        }
    }

    private func applySdr709ColorSpaceAndRange(
        to configuration: SCStreamConfiguration,
        effectiveColorSpace: EffectiveColorSpace
    ) {
        configuration.colorMatrix = kCVImageBufferYCbCrMatrix_ITU_R_709_2
        let targetSpace: CGColorSpace?
        switch effectiveColorSpace {
        case .displayP3:
            targetSpace = CGColorSpace(name: CGColorSpace.displayP3)
                ?? CGColorSpace(name: CGColorSpace.itur_709)
        case .bt709:
            targetSpace = CGColorSpace(name: CGColorSpace.itur_709)
                ?? CGColorSpace(name: CGColorSpace.sRGB)
        }
        if let colorSpaceName = targetSpace?.name {
            configuration.colorSpaceName = colorSpaceName
        }
        if #available(macOS 15.0, *) {
            configuration.captureDynamicRange = .SDR
        }
    }

    private func makeStreamConfiguration(colorConfig: ResolvedStreamColorConfig) -> SCStreamConfiguration {
        let configuration = SCStreamConfiguration()
        configuration.width = width
        configuration.height = height
        // Allow 5% headroom over nominal refresh rate (Sunshine/OBS macOS
        // pattern) so minor VSYNC clock jitter never causes ScreenCaptureKit
        // to drop a frame and halve instantaneous FPS.
        let captureRate = max(frameRate + 2.0, frameRate * 1.05)
        configuration.minimumFrameInterval = CMTime(
            seconds: 1.0 / captureRate,
            preferredTimescale: 60000
        )
        // Keep a 4-frame capture queue (Sunshine/OBS low-latency sweet spot at 120 Hz):
        // enough headroom for minor VSync jitter while trimming worst-case buffering
        // by 2 frames (~16.7 ms at 120 Hz) compared to depth 6.
        configuration.queueDepth = 4
        configuration.showsCursor = true
        configuration.capturesAudio = false
        configuration.excludesCurrentProcessAudio = true

        if colorConfig.pixelFormat == .p010 {
            configuration.pixelFormat = kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange
            if colorConfig.effectiveDynamicRange == .hdr10Pq {
                configuration.colorMatrix = kCVImageBufferYCbCrMatrix_ITU_R_2020
                let targetSpace = CGColorSpace(name: CGColorSpace.itur_2100_PQ)
                    ?? CGColorSpace(name: CGColorSpace.itur_2020)
                if let colorSpaceName = targetSpace?.name {
                    configuration.colorSpaceName = colorSpaceName
                }
                if #available(macOS 15.0, *) {
                    configuration.captureDynamicRange = .hdrCanonicalDisplay
                }
            } else {
                applySdr709ColorSpaceAndRange(
                    to: configuration,
                    effectiveColorSpace: colorConfig.effectiveColorSpace
                )
            }
        } else {
            configuration.pixelFormat = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
            applySdr709ColorSpaceAndRange(
                to: configuration,
                effectiveColorSpace: colorConfig.effectiveColorSpace
            )
        }
        return configuration
    }

    private func buildEncoderWithFallback(
        preset: StreamQualityPreset,
        maxMbps: Int,
        desiredConfig: ResolvedStreamColorConfig
    ) throws -> (encoder: VideoEncoderCore, token: UInt64, appliedConfig: ResolvedStreamColorConfig, runtimeMain10Fallback: Bool) {
        if locked({ forceRebuildFailureForTesting }) {
            throw CaptureError.encoderCreation("injected rebuild failure for testing")
        }
        let token = nextEncoderToken()
        let frameHandler = makeEncoderFrameHandler(token: token)
        do {
            let created = try VideoEncoderCore(
                codec: codec,
                width: width,
                height: height,
                frameRate: frameRate,
                qualityPreset: preset,
                maxBitrateMbps: maxMbps,
                effectiveColorSpace: desiredConfig.effectiveColorSpace,
                pixelFormat: desiredConfig.pixelFormat,
                dynamicRangeMode: desiredConfig.effectiveDynamicRange,
                onFrame: frameHandler,
                onFailure: { [weak self] message in
                    self?.recordFailure(message, recoverable: true)
                }
            )
            return (created, token, desiredConfig, false)
        } catch {
            guard desiredConfig.pixelFormat == .p010 else {
                throw error
            }
            NSLog(
                "DeskMate: P010 Main10 encoder creation failed (%@); silently falling back to 8-bit NV12",
                "\(error)"
            )
            let fallbackConfig = Self.makeFallback8BitConfig(from: desiredConfig)
            let fallbackEncoder = try makeNV12Encoder(
                preset: preset,
                maxMbps: maxMbps,
                token: token,
                effectiveColorSpace: fallbackConfig.effectiveColorSpace,
                onFrame: frameHandler
            )
            return (fallbackEncoder, token, fallbackConfig, true)
        }
    }

    private func makeNV12Encoder(
        preset: StreamQualityPreset,
        maxMbps: Int,
        token: UInt64,
        effectiveColorSpace: EffectiveColorSpace,
        onFrame customOnFrame: ((EncodedFrame) -> Void)? = nil
    ) throws -> VideoEncoderCore {
        try VideoEncoderCore(
            codec: codec,
            width: width,
            height: height,
            frameRate: frameRate,
            qualityPreset: preset,
            maxBitrateMbps: maxMbps,
            effectiveColorSpace: effectiveColorSpace,
            pixelFormat: .nv12,
            dynamicRangeMode: .sdr8Bit,
            onFrame: customOnFrame ?? makeEncoderFrameHandler(token: token),
            onFailure: { [weak self] message in
                self?.recordFailure(message, recoverable: true)
            }
        )
    }

    private func clearColorUpdateInFlightIfCurrent(_ token: UInt64) {
        locked {
            if colorUpdateToken == token {
                colorUpdateInFlight = false
            }
        }
    }

    /// Synchronizes a newly built color candidate encoder with the latest desired
    /// quality/bitrate before it becomes the active encoder. If the desired bitrate
    /// changed and hot-update fails, returns nil so the caller rebuilds with the
    /// latest desired bitrate rather than committing a stale candidate.
    static func reconcileCandidateBitrateOrNil(
        candidate: VideoEncoderCore,
        builtPreset: StreamQualityPreset,
        builtMaxBitrateMbps: Int,
        desiredPreset: StreamQualityPreset,
        desiredMaxBitrateMbps: Int
    ) -> (appliedPreset: StreamQualityPreset, appliedMaxBitrateMbps: Int)? {
        if builtPreset == desiredPreset && builtMaxBitrateMbps == desiredMaxBitrateMbps {
            return (builtPreset, builtMaxBitrateMbps)
        }
        if candidate.updateStreamBitrateConfig(preset: desiredPreset, maxBitrateMbps: desiredMaxBitrateMbps) {
            return (desiredPreset, desiredMaxBitrateMbps)
        }
        return nil
    }

    @discardableResult
    static func reconcileCandidateBitrate(
        candidate: VideoEncoderCore,
        builtPreset: StreamQualityPreset,
        builtMaxBitrateMbps: Int,
        desiredPreset: StreamQualityPreset,
        desiredMaxBitrateMbps: Int
    ) -> (appliedPreset: StreamQualityPreset, appliedMaxBitrateMbps: Int) {
        return reconcileCandidateBitrateOrNil(
            candidate: candidate,
            builtPreset: builtPreset,
            builtMaxBitrateMbps: builtMaxBitrateMbps,
            desiredPreset: desiredPreset,
            desiredMaxBitrateMbps: desiredMaxBitrateMbps
        ) ?? (builtPreset, builtMaxBitrateMbps)
    }

    func updateStreamQuality(preset: StreamQualityPreset, maxBitrateMbps nextMaxMbps: Int) {
        captureQueue.async { [weak self] in
            guard let self else { return }
            let clampedMax = max(0, nextMaxMbps)
            let (action, activeEncoder, colorConfig, effectiveDynamicKbps) = self.locked { () -> (String, VideoEncoderCore?, ResolvedStreamColorConfig, UInt32) in
                self.desiredQualityPreset = preset
                self.desiredMaxBitrateMbps = clampedMax
                let effective = self.resolveEffectiveDynamicBitrateKbpsLocked()
                self.lastAbrTargetKbps = effective
                guard !self.stopping, self.started else {
                    self.qualityPreset = preset
                    self.maxBitrateMbps = clampedMax
                    return ("none", nil, self.resolvedColorConfig, effective)
                }
                if !self.colorUpdateInFlight && self.qualityPreset == preset && self.maxBitrateMbps == clampedMax {
                    return ("none", nil, self.resolvedColorConfig, effective)
                }
                let prevPreset = self.qualityPreset
                if self.encoder != nil {
                    return (prevPreset == preset ? "hot" : "try_hot", self.encoder, self.resolvedColorConfig, effective)
                }
                return ("rebuild", nil, self.resolvedColorConfig, effective)
            }
            guard action != "none" else { return }
            if (action == "hot" || action == "try_hot"),
               let activeEncoder,
               activeEncoder.updateStreamBitrateConfig(
                   preset: preset,
                   maxBitrateMbps: clampedMax,
                   dynamicTargetKbps: effectiveDynamicKbps > 0 ? Int(effectiveDynamicKbps) : nil
               ) {
                self.locked {
                    if !self.stopping && self.encoder === activeEncoder {
                        self.qualityPreset = preset
                        self.maxBitrateMbps = clampedMax
                        self.lastDynamicBitrateUpdateSucceeded = true
                    }
                }
                return
            }
            do {
                let (nextEncoder, nextToken, appliedConfig, runtimeMain10Fallback) = try self.buildEncoderWithFallback(
                    preset: preset,
                    maxMbps: clampedMax,
                    desiredConfig: colorConfig
                )
                let (latestPreset, latestMax) = self.locked { (self.desiredQualityPreset, self.desiredMaxBitrateMbps) }
                let (effectiveEncoder, effectiveToken, effectivePreset, effectiveMax, effectiveConfig, effectiveFallback): (VideoEncoderCore, UInt64, StreamQualityPreset, Int, ResolvedStreamColorConfig, Bool)
                if let reconciled = Self.reconcileCandidateBitrateOrNil(
                    candidate: nextEncoder,
                    builtPreset: preset,
                    builtMaxBitrateMbps: clampedMax,
                    desiredPreset: latestPreset,
                    desiredMaxBitrateMbps: latestMax
                ) {
                    (effectiveEncoder, effectiveToken, effectivePreset, effectiveMax, effectiveConfig, effectiveFallback) =
                        (nextEncoder, nextToken, reconciled.appliedPreset, reconciled.appliedMaxBitrateMbps, appliedConfig, runtimeMain10Fallback)
                } else {
                    nextEncoder.stop()
                    let rebuilt = try self.buildEncoderWithFallback(
                        preset: latestPreset,
                        maxMbps: latestMax,
                        desiredConfig: colorConfig
                    )
                    (effectiveEncoder, effectiveToken, effectivePreset, effectiveMax, effectiveConfig, effectiveFallback) =
                        (rebuilt.encoder, rebuilt.token, latestPreset, latestMax, rebuilt.appliedConfig, rebuilt.runtimeMain10Fallback)
                }
                let latestAbrKbps = self.locked { self.resolveEffectiveDynamicBitrateKbpsLocked() }
                if latestAbrKbps > 0 {
                    _ = Self.applyAbrTargetBeforeCommit(candidate: effectiveEncoder, targetKbps: latestAbrKbps)
                }
                effectiveEncoder.requestKeyframe()
                enum SwapOutcome {
                    case commitNow(oldEncoder: VideoEncoderCore?, configChanged: Bool, callbackRev: UInt64)
                    case waitForStreamUpdate(stream: SCStream, updateToken: UInt64, callbackRev: UInt64)
                    case abort
                }
                let swapOutcome = self.locked { () -> SwapOutcome in
                    guard !self.stopping, self.started else {
                        return .abort
                    }
                    let changed = self.resolvedColorConfig != effectiveConfig
                    if changed, let activeStream = self.stream {
                        if self.colorUpdateInFlight {
                            return .abort
                        }
                        self.colorUpdateToken &+= 1
                        self.colorUpdateInFlight = true
                        return .waitForStreamUpdate(
                            stream: activeStream,
                            updateToken: self.colorUpdateToken,
                            callbackRev: self.activeColorProfileRevision
                        )
                    }
                    let prev = self.encoder
                    self.encoder = effectiveEncoder
                    self.encoderToken = effectiveToken
                    self.configGeneration &+= 1
                    self.pendingEncodeFrame = nil
                    self.consecutiveIdleFrames = 0
                    self.qualityPreset = effectivePreset
                    self.maxBitrateMbps = effectiveMax
                    self.lastAbrTargetKbps = latestAbrKbps
                    self.resolvedColorConfig = effectiveConfig
                    if effectiveFallback {
                        self.runtimeMain10FallbackOccurred = true
                    }
                    return .commitNow(
                        oldEncoder: prev,
                        configChanged: changed,
                        callbackRev: self.activeColorProfileRevision
                    )
                }
                switch swapOutcome {
                case .abort:
                    effectiveEncoder.stop()
                    return
                case .commitNow(let oldEncoder, let configChanged, let cbRev):
                    self.cancelRecoveryWorkOnCaptureQueue()
                    self.idlePacer.invalidateCachedFrames()
                    self.encodeQueue.sync {}
                    oldEncoder?.stop()
                    if configChanged {
                        self.onColorConfigChanged?(effectiveConfig, effectiveFallback, cbRev)
                    }
                case .waitForStreamUpdate(let activeStream, let updateToken, let cbRev):
                    // Mirror updateColorProfile(): wait until SCStream finishes reconfiguring
                    // (e.g. P010 -> NV12 fallback) before committing the new encoder and
                    // stopping the old one, preventing mismatched CVPixelBuffers from hitting
                    // the wrong VTCompressionSession.
                    let updatedConfig = self.makeStreamConfiguration(colorConfig: effectiveConfig)
                    activeStream.updateConfiguration(updatedConfig) { [weak self] error in
                        guard let self else {
                            effectiveEncoder.stop()
                            return
                        }
                        self.captureQueue.async { [weak self] in
                            guard let self else {
                                effectiveEncoder.stop()
                                return
                            }
                            let stillCurrent = self.locked {
                                !self.stopping && self.started && self.colorUpdateToken == updateToken
                            }
                            guard stillCurrent else {
                                effectiveEncoder.stop()
                                return
                            }
                            if let error {
                                NSLog("DeskMate: SCStream fallback config update failed: %@", error.localizedDescription)
                                self.clearColorUpdateInFlightIfCurrent(updateToken)
                                effectiveEncoder.stop()
                                return
                            }
                            let (latestPreset2, latestMax2, priorFallback) = self.locked {
                                (self.desiredQualityPreset, self.desiredMaxBitrateMbps, self.runtimeMain10FallbackOccurred)
                            }
                            let finalEncoder: VideoEncoderCore
                            let finalToken: UInt64
                            let finalPreset: StreamQualityPreset
                            let finalMax: Int
                            let finalConfig: ResolvedStreamColorConfig
                            let finalFallback: Bool
                            if let reconciled = Self.reconcileCandidateBitrateOrNil(
                                candidate: effectiveEncoder,
                                builtPreset: effectivePreset,
                                builtMaxBitrateMbps: effectiveMax,
                                desiredPreset: latestPreset2,
                                desiredMaxBitrateMbps: latestMax2
                            ) {
                                finalEncoder = effectiveEncoder
                                finalToken = effectiveToken
                                finalPreset = reconciled.appliedPreset
                                finalMax = reconciled.appliedMaxBitrateMbps
                                finalConfig = effectiveConfig
                                finalFallback = priorFallback || effectiveFallback
                            } else {
                                effectiveEncoder.stop()
                                do {
                                    let rebuilt = try self.buildEncoderWithFallback(
                                        preset: latestPreset2,
                                        maxMbps: latestMax2,
                                        desiredConfig: effectiveConfig
                                    )
                                    rebuilt.encoder.requestKeyframe()
                                    finalEncoder = rebuilt.encoder
                                    finalToken = rebuilt.token
                                    finalPreset = latestPreset2
                                    finalMax = latestMax2
                                    finalConfig = rebuilt.appliedConfig
                                    finalFallback = priorFallback || effectiveFallback || rebuilt.runtimeMain10Fallback
                                } catch {
                                    self.clearColorUpdateInFlightIfCurrent(updateToken)
                                    NSLog("DeskMate: aborting quality fallback commit after bitrate rebuild failure: %@", "\(error)")
                                    return
                                }
                            }
                            _ = self.finalizeColorCandidateCommit(
                                candidate: finalEncoder,
                                candidateToken: finalToken,
                                effectivePreset: finalPreset,
                                effectiveMax: finalMax,
                                effectiveConfig: finalConfig,
                                effectiveFallback: finalFallback,
                                updateToken: updateToken,
                                effectiveRevision: cbRev
                            )
                        }
                    }
                }
            } catch {
                // Keep applied qualityPreset/maxBitrateMbps untouched on double failure
                // so a subsequent retry with the same desired values will not be swallowed.
                NSLog("DeskMate: hot encoder quality rebuild failed: %@", "\(error)")
            }
        }
    }

    @discardableResult
    internal func finalizeColorCandidateCommit(
        candidate: VideoEncoderCore,
        candidateToken: UInt64,
        effectivePreset: StreamQualityPreset,
        effectiveMax: Int,
        effectiveConfig: ResolvedStreamColorConfig,
        effectiveFallback: Bool,
        updateToken: UInt64,
        effectiveRevision: UInt64
    ) -> Bool {
        let abrTargetKbps = locked { resolveEffectiveDynamicBitrateKbpsLocked() }
        if abrTargetKbps > 0 {
            let abrApplied = Self.applyAbrTargetBeforeCommit(
                candidate: candidate,
                targetKbps: abrTargetKbps
            )
            if !abrApplied {
                candidate.stop()
                clearColorUpdateInFlightIfCurrent(updateToken)
                NSLog("DeskMate: aborting color candidate commit after ABR sync failure (%u kbps)", abrTargetKbps)
                return false
            }
        }
        let (committed, oldEncoder) = locked { () -> (Bool, VideoEncoderCore?) in
            guard !stopping, started, colorUpdateToken == updateToken else {
                return (false, nil)
            }
            colorUpdateInFlight = false
            let prev = encoder
            encoder = candidate
            encoderToken = candidateToken
            configGeneration &+= 1
            pendingEncodeFrame = nil
            consecutiveIdleFrames = 0
            qualityPreset = effectivePreset
            maxBitrateMbps = effectiveMax
            lastAbrTargetKbps = abrTargetKbps
            resolvedColorConfig = effectiveConfig
            runtimeMain10FallbackOccurred = effectiveFallback
            return (true, prev)
        }
        if committed {
            cancelRecoveryWorkOnCaptureQueue()
            idlePacer.invalidateCachedFrames()
            encodeQueue.sync {}
            oldEncoder?.stop()
            onColorConfigChanged?(effectiveConfig, effectiveFallback, effectiveRevision)
            return true
        }
        candidate.stop()
        return false
    }

    @discardableResult
    func updateColorProfile(
        mode: ColorProfileMode,
        dynamicRangeMode: DynamicRangeMode? = nil,
        negotiatedPixelFormat: StreamPixelFormat? = nil,
        forceFallback8Bit: Bool? = nil,
        revision: UInt64 = 0
    ) -> ResolvedStreamColorConfig {
        let desiredConfig = locked { () -> ResolvedStreamColorConfig in
            let nextRange = dynamicRangeMode ?? requestedDynamicRangeMode
            let nextNegotiated = negotiatedPixelFormat ?? self.negotiatedPixelFormat
            let nextForceFallback = forceFallback8Bit ?? self.forceFallback8Bit
            return ResolvedStreamColorConfig.resolve(
                codec: codec,
                negotiatedPixelFormat: nextNegotiated,
                requestedColorMode: mode,
                requestedDynamicRange: nextRange,
                sourceIsWideGamut: sourceIsWideGamut,
                sourceSupportsEDR: sourceSupportsEDR,
                forceFallback8Bit: nextForceFallback
            )
        }
        captureQueue.async { [weak self] in
            guard let self else { return }
            let (shouldRebuild, preset, maxMbps, activeStream, updateToken, effectiveRev) = self.locked { () -> (Bool, StreamQualityPreset, Int, SCStream?, UInt64, UInt64) in
                self.colorProfileMode = mode
                if revision > 0 {
                    self.activeColorProfileRevision = revision
                }
                if let dynamicRangeMode {
                    self.requestedDynamicRangeMode = dynamicRangeMode
                }
                if let negotiatedPixelFormat {
                    self.negotiatedPixelFormat = negotiatedPixelFormat
                }
                if let forceFallback8Bit {
                    self.forceFallback8Bit = forceFallback8Bit
                }
                guard !self.stopping, self.started else {
                    self.resolvedColorConfig = desiredConfig
                    return (false, self.qualityPreset, self.maxBitrateMbps, nil, 0, self.activeColorProfileRevision)
                }
                if !self.colorUpdateInFlight && self.resolvedColorConfig == desiredConfig {
                    return (false, self.qualityPreset, self.maxBitrateMbps, nil, 0, self.activeColorProfileRevision)
                }
                self.colorUpdateToken &+= 1
                self.colorUpdateInFlight = true
                return (true, self.desiredQualityPreset, self.desiredMaxBitrateMbps, self.stream, self.colorUpdateToken, revision > 0 ? revision : self.activeColorProfileRevision)
            }
            guard shouldRebuild else {
                self.requestKeyframe()
                return
            }
            do {
                let (nextEncoder, nextToken, appliedConfig, encoderFallback) = try self.buildEncoderWithFallback(
                    preset: preset,
                    maxMbps: maxMbps,
                    desiredConfig: desiredConfig
                )
                nextEncoder.requestKeyframe()
                let commitEncoder = { (enc: VideoEncoderCore, encToken: UInt64, encPreset: StreamQualityPreset, encMaxMbps: Int, cfg: ResolvedStreamColorConfig, runtimeFallback: Bool) in
                    let (latestPreset, latestMax) = self.locked { (self.desiredQualityPreset, self.desiredMaxBitrateMbps) }
                    let candidateEnc: VideoEncoderCore
                    let candidateToken: UInt64
                    let effectivePreset: StreamQualityPreset
                    let effectiveMax: Int
                    let effectiveCfg: ResolvedStreamColorConfig
                    let effectiveFallback: Bool
                    if let reconciled = Self.reconcileCandidateBitrateOrNil(
                        candidate: enc,
                        builtPreset: encPreset,
                        builtMaxBitrateMbps: encMaxMbps,
                        desiredPreset: latestPreset,
                        desiredMaxBitrateMbps: latestMax
                    ) {
                        candidateEnc = enc
                        candidateToken = encToken
                        effectivePreset = reconciled.appliedPreset
                        effectiveMax = reconciled.appliedMaxBitrateMbps
                        effectiveCfg = cfg
                        effectiveFallback = runtimeFallback
                    } else {
                        // Hot-update of candidate failed: never commit stale bitrate.
                        // Rebuild with latest desired quality/bitrate; if rebuild also
                        // fails, abort replacement and keep the current active encoder.
                        enc.stop()
                        do {
                            let rebuilt = try self.buildEncoderWithFallback(
                                preset: latestPreset,
                                maxMbps: latestMax,
                                desiredConfig: cfg
                            )
                            candidateEnc = rebuilt.encoder
                            candidateToken = rebuilt.token
                            effectivePreset = latestPreset
                            effectiveMax = latestMax
                            effectiveCfg = rebuilt.appliedConfig
                            effectiveFallback = runtimeFallback || rebuilt.runtimeMain10Fallback
                        } catch {
                            self.clearColorUpdateInFlightIfCurrent(updateToken)
                            NSLog("DeskMate: aborting color candidate commit after bitrate rebuild failure: %@", "\(error)")
                            return
                        }
                    }
                    _ = self.finalizeColorCandidateCommit(
                        candidate: candidateEnc,
                        candidateToken: candidateToken,
                        effectivePreset: effectivePreset,
                        effectiveMax: effectiveMax,
                        effectiveConfig: effectiveCfg,
                        effectiveFallback: effectiveFallback,
                        updateToken: updateToken,
                        effectiveRevision: effectiveRev
                    )
                }
                guard let activeStream else {
                    commitEncoder(nextEncoder, nextToken, preset, maxMbps, appliedConfig, encoderFallback)
                    return
                }
                let updatedConfig = self.makeStreamConfiguration(colorConfig: appliedConfig)
                activeStream.updateConfiguration(updatedConfig) { [weak self] error in
                    guard let self else {
                        nextEncoder.stop()
                        return
                    }
                    self.captureQueue.async { [weak self] in
                        guard let self else {
                            nextEncoder.stop()
                            return
                        }
                        let stillCurrent = self.locked {
                            !self.stopping && self.started && self.colorUpdateToken == updateToken
                        }
                        guard stillCurrent else {
                            nextEncoder.stop()
                            return
                        }
                        if error == nil {
                            commitEncoder(nextEncoder, nextToken, preset, maxMbps, appliedConfig, encoderFallback)
                            return
                        }
                        NSLog(
                            "DeskMate: SCStream color/dynamic-range update failed (%@)",
                            error?.localizedDescription ?? "unknown"
                        )
                        nextEncoder.stop()
                        guard appliedConfig.pixelFormat == .p010 else {
                            // Already NV12: keep existing stable encoder without silent mismatch.
                            self.clearColorUpdateInFlightIfCurrent(updateToken)
                            return
                        }
                        self.locked { self.configGeneration &+= 1 }
                        self.cancelRecoveryWorkOnCaptureQueue()
                        self.idlePacer.invalidateCachedFrames()
                        let fallbackConfig = Self.makeFallback8BitConfig(from: appliedConfig)
                        do {
                            let fbToken = self.nextEncoderToken()
                            let fallbackEncoder = try self.makeNV12Encoder(
                                preset: preset,
                                maxMbps: maxMbps,
                                token: fbToken,
                                effectiveColorSpace: fallbackConfig.effectiveColorSpace
                            )
                            fallbackEncoder.requestKeyframe()
                            let nv12StreamConfig = self.makeStreamConfiguration(colorConfig: fallbackConfig)
                            activeStream.updateConfiguration(nv12StreamConfig) { [weak self] fallbackError in
                                guard let self else {
                                    fallbackEncoder.stop()
                                    return
                                }
                                self.captureQueue.async { [weak self] in
                                    guard let self else {
                                        fallbackEncoder.stop()
                                        return
                                    }
                                    let stillValid = self.locked {
                                        !self.stopping && self.started && self.colorUpdateToken == updateToken
                                    }
                                    guard stillValid, fallbackError == nil else {
                                        if stillValid {
                                            self.clearColorUpdateInFlightIfCurrent(updateToken)
                                        }
                                        if let fallbackError {
                                            NSLog(
                                                "DeskMate: SCStream NV12 fallback update failed: %@",
                                                fallbackError.localizedDescription
                                            )
                                        }
                                        fallbackEncoder.stop()
                                        return
                                    }
                                    commitEncoder(fallbackEncoder, fbToken, preset, maxMbps, fallbackConfig, true)
                                }
                            }
                        } catch {
                            self.clearColorUpdateInFlightIfCurrent(updateToken)
                            NSLog("DeskMate: NV12 fallback encoder creation failed: %@", "\(error)")
                        }
                    }
                }
            } catch {
                self.clearColorUpdateInFlightIfCurrent(updateToken)
                NSLog("DeskMate: hot encoder color profile rebuild failed: %@", "\(error)")
            }
        }
        return desiredConfig
    }

    private func cleanupFailedStartAttempt(stream failedStream: SCStream?, encoder failedEncoder: VideoEncoderCore?) {
        let wasRegistered = locked { () -> Bool in
            let reg = outputRegistered
            outputRegistered = false
            started = false
            stream = nil
            encoder = nil
            pendingEncodeFrame = nil
            consecutiveIdleFrames = 0
            runtimeFailure = nil
            return reg
        }
        if let failedStream, wasRegistered {
            try? failedStream.removeStreamOutput(self, type: .screen)
        }
        captureQueue.sync {
            self.stopIdleTimerOnCaptureQueue()
            self.idlePacer.reset()
            self.locked { self.cachedIsIdlePaced = false }
        }
        encodeQueue.sync {}
        failedEncoder?.stop()
    }

    private func teardownStreamAndEncoderBounded(
        stream targetStream: SCStream?,
        wasStarted: Bool,
        wasRegistered: Bool,
        encoder targetEncoder: VideoEncoderCore?,
        contextLabel: String
    ) async {
        let diag = locked { () -> (Int, String) in
            (framesReceived, resolvedColorConfig.diagnosticLabel)
        }
        if let targetStream {
            if wasStarted {
                let stopOutcome = await BoundedTeardownPolicy.runAsyncWithTimeout(
                    timeoutNs: BoundedTeardownPolicy.defaultStreamStopTimeoutNs
                ) {
                    do {
                        try await targetStream.stopCapture()
                    } catch {
                        NSLog("DeskMate: stopCapture ignored error during %@: %@",
                              contextLabel, error.localizedDescription)
                    }
                    if wasRegistered {
                        do {
                            try targetStream.removeStreamOutput(self, type: .screen)
                        } catch {
                            NSLog("DeskMate: removeStreamOutput ignored error during %@: %@",
                                  contextLabel, error.localizedDescription)
                        }
                    }
                }
                if stopOutcome == .timedOut {
                    let encoded = targetEncoder?.encodedFrameCount ?? 0
                    NSLog(
                        "DeskMate: SCStream.stopCapture() timed out during %@ (display=%u recv=%d enc=%d fmt=%@); detaching hung stream cleanup",
                        contextLabel, displayID, diag.0, encoded, diag.1
                    )
                }
            } else if wasRegistered {
                do {
                    try targetStream.removeStreamOutput(self, type: .screen)
                } catch {
                    NSLog("DeskMate: removeStreamOutput ignored error during %@: %@",
                          contextLabel, error.localizedDescription)
                }
            }
        }

        let drainOutcome = await BoundedTeardownPolicy.runBlockingWithTimeout(
            timeoutNs: BoundedTeardownPolicy.defaultEncoderDrainTimeoutNs,
            queue: Self.teardownQueue
        ) {
            self.captureQueue.sync {
                self.stopIdleTimerOnCaptureQueue()
                self.cancelRecoveryWorkOnCaptureQueue()
                self.idlePacer.reset()
                self.locked { self.cachedIsIdlePaced = false }
            }
            self.encodeQueue.sync {}
            targetEncoder?.stop()
        }
        if drainOutcome == .timedOut {
            let encoded = targetEncoder?.encodedFrameCount ?? 0
            NSLog(
                "DeskMate: capture/encoder drain timed out during %@ (display=%u recv=%d enc=%d fmt=%@); detaching hung encoder teardown",
                contextLabel, displayID, diag.0, encoded, diag.1
            )
        }
    }

    private func teardownCancelledStartAttempt(
        stream cancelledStream: SCStream?,
        wasStarted: Bool,
        outputWasAdded: Bool,
        encoder cancelledEncoder: VideoEncoderCore?
    ) async {
        cancelFirstFrameWatchdog()
        let wasRegistered = locked { () -> Bool in
            let reg = outputRegistered
            if stream === cancelledStream || cancelledStream == nil {
                stream = nil
                outputRegistered = false
            }
            started = false
            if encoder === cancelledEncoder || cancelledEncoder == nil {
                encoder = nil
            }
            pendingEncodeFrame = nil
            consecutiveIdleFrames = 0
            return reg
        }
        await teardownStreamAndEncoderBounded(
            stream: cancelledStream,
            wasStarted: wasStarted,
            wasRegistered: outputWasAdded || wasRegistered,
            encoder: cancelledEncoder,
            contextLabel: "cancelled start"
        )
    }

    private func startStreamAttempt(target: SCDisplay, config: ResolvedStreamColorConfig, activeEncoder: VideoEncoderCore) async throws -> SCStream {
        if locked({ stopping }) {
            cleanupFailedStartAttempt(stream: nil, encoder: activeEncoder)
            throw CancellationError()
        }
        let configuration = makeStreamConfiguration(colorConfig: config)
        let filter = SCContentFilter(display: target, excludingWindows: [])
        let candidateStream = SCStream(filter: filter, configuration: configuration, delegate: self)
        let attached = locked { () -> Bool in
            guard !stopping else { return false }
            self.encoder = activeEncoder
            self.stream = candidateStream
            self.resolvedColorConfig = config
            return true
        }
        guard attached else {
            await teardownCancelledStartAttempt(stream: nil, wasStarted: false, outputWasAdded: false, encoder: activeEncoder)
            throw CancellationError()
        }
        do {
            try candidateStream.addStreamOutput(self, type: .screen, sampleHandlerQueue: captureQueue)
        } catch {
            cleanupFailedStartAttempt(stream: candidateStream, encoder: activeEncoder)
            throw CaptureError.outputRegistration(error.localizedDescription)
        }
        let registered = locked { () -> Bool in
            guard !stopping else { return false }
            outputRegistered = true
            return true
        }
        guard registered else {
            await teardownCancelledStartAttempt(stream: candidateStream, wasStarted: false, outputWasAdded: true, encoder: activeEncoder)
            throw CancellationError()
        }
        do {
            try await candidateStream.startCapture()
        } catch {
            if locked({ stopping }) {
                await teardownCancelledStartAttempt(stream: candidateStream, wasStarted: false, outputWasAdded: true, encoder: activeEncoder)
                throw CancellationError()
            }
            cleanupFailedStartAttempt(stream: candidateStream, encoder: activeEncoder)
            throw CaptureError.start(error.localizedDescription)
        }
        if locked({ stopping }) {
            await teardownCancelledStartAttempt(stream: candidateStream, wasStarted: true, outputWasAdded: true, encoder: activeEncoder)
            throw CancellationError()
        }
        return candidateStream
    }

    internal static func executeStartWorkflow<Display, Stream, Encoder>(
        isStopping: () -> Bool,
        buildEncoder: () throws -> (encoder: Encoder, pixelFormat: StreamPixelFormat),
        buildFallbackEncoder: (_ primaryError: Error) throws -> Encoder,
        onEncoderBuilt: (_ encoder: Encoder, _ isFallback: Bool) -> Bool,
        findDisplay: (_ attempt: Int) async -> (display: Display?, lastError: Error?),
        sleepNanoseconds: (UInt64) async -> Void,
        startStream: (_ target: Display, _ encoder: Encoder, _ isFallback: Bool) async throws -> Stream,
        teardownCancelledStream: (Stream, Encoder) async -> Void,
        cleanupEncoder: (Encoder) -> Void,
        commitStarted: (_ stream: Stream, _ encoder: Encoder, _ usedFallback: Bool) -> Bool,
        maxDisplayAttempts: Int = 25,
        retryDelayNanoseconds: UInt64 = 100_000_000,
        missingDisplayError: (Error?) -> Error
    ) async throws -> (stream: Stream, usedFallback: Bool) {
        if isStopping() {
            throw CancellationError()
        }

        let built = try buildEncoder()
        var activeEncoder = built.encoder
        let initialPixelFormat = built.pixelFormat
        if isStopping() || !onEncoderBuilt(activeEncoder, false) {
            cleanupEncoder(activeEncoder)
            throw CancellationError()
        }

        var targetDisplay: Display?
        var lastContentError: Error?
        for attempt in 0..<maxDisplayAttempts {
            if isStopping() {
                cleanupEncoder(activeEncoder)
                throw CancellationError()
            }
            let result = await findDisplay(attempt)
            if isStopping() {
                cleanupEncoder(activeEncoder)
                throw CancellationError()
            }
            if let found = result.display {
                targetDisplay = found
                break
            }
            if let err = result.lastError {
                lastContentError = err
            }
            if attempt < maxDisplayAttempts - 1 {
                await sleepNanoseconds(retryDelayNanoseconds)
                if isStopping() {
                    cleanupEncoder(activeEncoder)
                    throw CancellationError()
                }
            }
        }

        guard let target = targetDisplay else {
            cleanupEncoder(activeEncoder)
            throw missingDisplayError(lastContentError)
        }

        if isStopping() {
            cleanupEncoder(activeEncoder)
            throw CancellationError()
        }

        let startedStream: Stream
        var usedFallback = false
        do {
            startedStream = try await startStream(target, activeEncoder, false)
        } catch is CancellationError {
            cleanupEncoder(activeEncoder)
            throw CancellationError()
        } catch {
            if isStopping() {
                cleanupEncoder(activeEncoder)
                throw CancellationError()
            }
            guard initialPixelFormat == .p010 else {
                throw error
            }
            let fallbackEncoder = try buildFallbackEncoder(error)
            if isStopping() || !onEncoderBuilt(fallbackEncoder, true) {
                cleanupEncoder(fallbackEncoder)
                throw CancellationError()
            }
            activeEncoder = fallbackEncoder
            do {
                startedStream = try await startStream(target, fallbackEncoder, true)
            } catch is CancellationError {
                cleanupEncoder(fallbackEncoder)
                throw CancellationError()
            } catch {
                if isStopping() {
                    cleanupEncoder(fallbackEncoder)
                    throw CancellationError()
                }
                throw error
            }
            usedFallback = true
        }

        if isStopping() || !commitStarted(startedStream, activeEncoder, usedFallback) {
            await teardownCancelledStream(startedStream, activeEncoder)
            throw CancellationError()
        }

        return (startedStream, usedFallback)
    }

    func requestStop() {
        let watchdogToCancel = locked { () -> DispatchSourceTimer? in
            stopping = true
            colorUpdateToken &+= 1
            colorUpdateInFlight = false
            pendingEncodeFrame = nil
            let wd = firstFrameWatchdogTimer
            firstFrameWatchdogTimer = nil
            return wd
        }
        watchdogToCancel?.cancel()
    }

    func start() async throws {
        let (preset, maxMbps, desiredConfig, alreadyStopping) = locked { () -> (StreamQualityPreset, Int, ResolvedStreamColorConfig, Bool) in
            if stopping {
                return (qualityPreset, maxBitrateMbps, resolvedColorConfig, true)
            }
            runtimeMain10FallbackOccurred = false
            return (qualityPreset, maxBitrateMbps, resolvedColorConfig, false)
        }
        guard !alreadyStopping else {
            throw CancellationError()
        }

        var appliedConfig = desiredConfig
        var triggeredMain10Fallback = false
        var startToken: UInt64 = 0
        var fallbackConfig = Self.makeFallback8BitConfig(from: desiredConfig)
        var fallbackToken: UInt64 = 0

        _ = try await Self.executeStartWorkflow(
            isStopping: { self.locked { self.stopping } },
            buildEncoder: {
                do {
                    let built = try self.buildEncoderWithFallback(
                        preset: preset,
                        maxMbps: maxMbps,
                        desiredConfig: desiredConfig
                    )
                    startToken = built.token
                    appliedConfig = built.appliedConfig
                    triggeredMain10Fallback = built.runtimeMain10Fallback
                    return (built.encoder, built.appliedConfig.pixelFormat)
                } catch {
                    throw CaptureError.encoderCreation("\(error)")
                }
            },
            buildFallbackEncoder: { primaryError in
                NSLog(
                    "DeskMate: SCStream P010 start failed (%@); retrying once with 8-bit NV12 fallback",
                    "\(primaryError)"
                )
                let nextFallbackConfig = Self.makeFallback8BitConfig(from: appliedConfig)
                let fbToken = self.nextEncoderToken()
                do {
                    let enc = try self.makeNV12Encoder(
                        preset: preset,
                        maxMbps: maxMbps,
                        token: fbToken,
                        effectiveColorSpace: nextFallbackConfig.effectiveColorSpace
                    )
                    fallbackConfig = nextFallbackConfig
                    fallbackToken = fbToken
                    return enc
                } catch let encError {
                    throw CaptureError.encoderCreation("\(encError)")
                }
            },
            onEncoderBuilt: { enc, isFallback in
                self.locked {
                    guard !self.stopping else { return false }
                    self.encoder = enc
                    if isFallback {
                        self.encoderToken = fallbackToken
                        self.resolvedColorConfig = fallbackConfig
                    } else {
                        self.encoderToken = startToken
                        self.resolvedColorConfig = appliedConfig
                    }
                    return true
                }
            },
            findDisplay: { _ in
                do {
                    let content = try await SCShareableContent.current
                    let found = content.displays.first(where: { $0.displayID == self.displayID })
                    return (found, nil)
                } catch {
                    return (nil, error)
                }
            },
            sleepNanoseconds: { ns in
                try? await Task.sleep(nanoseconds: ns)
            },
            startStream: { target, enc, isFallback in
                let cfg = isFallback ? fallbackConfig : appliedConfig
                let startedStream = try await self.startStreamAttempt(
                    target: target,
                    config: cfg,
                    activeEncoder: enc
                )
                if isFallback {
                    appliedConfig = fallbackConfig
                    triggeredMain10Fallback = true
                }
                return startedStream
            },
            teardownCancelledStream: { cancelledStream, cancelledEncoder in
                await self.teardownCancelledStartAttempt(
                    stream: cancelledStream,
                    wasStarted: true,
                    outputWasAdded: true,
                    encoder: cancelledEncoder
                )
            },
            cleanupEncoder: { enc in
                self.cleanupFailedStartAttempt(stream: nil, encoder: enc)
            },
            commitStarted: { _, _, _ in
                self.locked {
                    guard !self.stopping else { return false }
                    self.started = true
                    self.runtimeMain10FallbackOccurred = triggeredMain10Fallback
                    return true
                }
            },
            missingDisplayError: { lastContentError in
                if let lastContentError {
                    return CaptureError.start("SCShareableContent.current failed: \(lastContentError.localizedDescription)")
                }
                return CaptureError.targetDisplayMissing(self.displayID)
            }
        )

        captureQueue.sync {
            self.startIdleTimerOnCaptureQueue()
        }
        startFirstFrameWatchdog()
        if appliedConfig != desiredConfig && !locked({ stopping }) {
            let cbRev = locked { activeColorProfileRevision }
            onColorConfigChanged?(appliedConfig, triggeredMain10Fallback, cbRev)
        }
    }

    func stop() async {
        let (wasStarted, wasRegistered, activeStream, oldEncoder, watchdogToCancel) = locked {
            () -> (Bool, Bool, SCStream?, VideoEncoderCore?, DispatchSourceTimer?) in
            let snapshotStream = stream
            let snapshotStarted = started
            let snapshotRegistered = outputRegistered
            stream = nil
            stopping = true
            started = false
            outputRegistered = false
            colorUpdateToken &+= 1
            colorUpdateInFlight = false
            pendingEncodeFrame = nil
            nextEncoderTokenCounter &+= 1
            if nextEncoderTokenCounter == 0 { nextEncoderTokenCounter = 1 }
            encoderToken = nextEncoderTokenCounter
            configGeneration &+= 1
            let prevEncoder = encoder
            encoder = nil
            consecutiveIdleFrames = 0
            let wd = firstFrameWatchdogTimer
            firstFrameWatchdogTimer = nil
            return (snapshotStarted, snapshotRegistered, snapshotStream, prevEncoder, wd)
        }
        watchdogToCancel?.cancel()
        await teardownStreamAndEncoderBounded(
            stream: activeStream,
            wasStarted: wasStarted,
            wasRegistered: wasRegistered,
            encoder: oldEncoder,
            contextLabel: "teardown"
        )
    }

    func currentFailure() -> String? {
        locked { runtimeFailure }
    }

    internal static func isPixelFormatCompatible(
        pixelFormatType: OSType,
        expected: StreamPixelFormat
    ) -> Bool {
        let is10BitBiPlanar =
            pixelFormatType == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange ||
            pixelFormatType == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange
        let is8BitBiPlanar =
            pixelFormatType == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange ||
            pixelFormatType == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange
        switch expected {
        case .nv12:
            return !is10BitBiPlanar
        case .p010:
            return !is8BitBiPlanar
        }
    }

    func stream(
        _ stream: SCStream,
        didOutputSampleBuffer sampleBuffer: CMSampleBuffer,
        of outputType: SCStreamOutputType
    ) {
        guard outputType == .screen else { return }
        guard locked({ !stopping && runtimeFailure == nil && self.stream === stream }) else { return }
        guard CMSampleBufferIsValid(sampleBuffer) else {
            recordFailure("ScreenCaptureKit delivered an invalid sample buffer", recoverable: true)
            return
        }
        let status = frameStatus(sampleBuffer)
        if let status, status != .complete && status != .started {
            locked { framesSkippedStatus += 1 }
            return
        }
        guard let pixelBuffer = CMSampleBufferGetImageBuffer(sampleBuffer) else {
            if status == .started {
                locked { framesSkippedStatus += 1 }
                return
            }
            recordFailure("screen sample has no image buffer", recoverable: true)
            return
        }

        let actualPixelFormat = CVPixelBufferGetPixelFormatType(pixelBuffer)
        let shouldSkipMismatched = locked { () -> Bool in
            guard colorUpdateInFlight else { return false }
            return !Self.isPixelFormatCompatible(
                pixelFormatType: actualPixelFormat,
                expected: resolvedColorConfig.pixelFormat
            )
        }
        if shouldSkipMismatched {
            locked { framesSkippedStatus += 1 }
            return
        }

        let now = ProcessInfo.processInfo.systemUptime
        let activeEncoderInfo = locked { () -> (VideoEncoderCore, UInt64, UInt64)? in
            framesReceived += 1
            if windowStartUptime == 0 {
                windowStartUptime = now
            }
            if lastCaptureUptime > 0 {
                let gapMs = (now - lastCaptureUptime) * 1000.0
                windowGapCount += 1
                windowGapSumMs += gapMs
                if gapMs < windowGapMinMs { windowGapMinMs = gapMs }
                if gapMs > windowGapMaxMs { windowGapMaxMs = gapMs }
            }
            lastCaptureUptime = now
            windowFrames += 1
            let elapsed = now - windowStartUptime
            if elapsed >= 5.0 {
                lastWindowFps = Double(windowFrames) / elapsed
                lastWindowMinGapMs = windowGapCount > 0 ? windowGapMinMs : 0
                lastWindowAvgGapMs = windowGapCount > 0 ? (windowGapSumMs / Double(windowGapCount)) : 0
                lastWindowMaxGapMs = windowGapCount > 0 ? windowGapMaxMs : 0
                windowStartUptime = now
                windowFrames = 0
                windowGapCount = 0
                windowGapSumMs = 0
                windowGapMinMs = .greatestFiniteMagnitude
                windowGapMaxMs = 0
            }
            guard let encoder else { return nil }
            return (encoder, encoderToken, configGeneration)
        }

        guard let (activeEncoder, activeToken, activeGen) = activeEncoderInfo else { return }
        let prevInterval = idlePacer.idleIntervalSeconds
        cancelRecoveryKeyframeOnCaptureQueue()
        lastLiveFrameUptime = now
        let submittedPTS = idlePacer.recordLiveFrame(
            pixelBuffer: pixelBuffer,
            presentationTime: CMSampleBufferGetPresentationTimeStamp(sampleBuffer),
            now: now,
            generation: activeGen
        )
        locked { cachedIsIdlePaced = idlePacer.isIdlePaced }
        if idlePacer.isEnabled {
            if abs(prevInterval - idlePacer.idleIntervalSeconds) > 0.0001 {
                startIdleTimerOnCaptureQueue()
            }
        } else {
            scheduleRecoverySnapshotMaterializationOnCaptureQueue(expectedGeneration: activeGen)
        }
        applyPendingKeyframeRequestIfNeeded(encoder: activeEncoder, now: now)
        enqueueEncode(
            pixelBuffer: pixelBuffer,
            presentationTime: submittedPTS,
            duration: CMSampleBufferGetDuration(sampleBuffer),
            encoder: activeEncoder,
            encoderToken: activeToken,
            isIdle: false,
            submittedUptime: now
        )
    }

    func stream(_ stream: SCStream, didStopWithError error: Error) {
        guard locked({ self.stream === stream }) else { return }
        recordFailure("ScreenCaptureKit stopped stream: \(error.localizedDescription)", recoverable: true)
    }

    private func startIdleTimerOnCaptureQueue() {
        stopIdleTimerOnCaptureQueue()
        guard idlePacer.isEnabled else { return }
        guard !locked({ stopping || runtimeFailure != nil }), locked({ started }) else { return }
        let timer = DispatchSource.makeTimerSource(flags: .strict, queue: captureQueue)
        let intervalNs = max(1_000_000, Int((idlePacer.idleIntervalSeconds * 1_000_000_000.0).rounded()))
        let leewayNs = min(1_000_000, max(200_000, intervalNs / 16))
        timer.schedule(
            deadline: .now() + .nanoseconds(intervalNs),
            repeating: .nanoseconds(intervalNs),
            leeway: .nanoseconds(leewayNs)
        )
        timer.setEventHandler { [weak self] in
            self?.handleIdleTimerTick()
        }
        idleTimer = timer
        timer.resume()
    }

    private func stopIdleTimerOnCaptureQueue() {
        if let timer = idleTimer {
            idleTimer = nil
            timer.cancel()
        }
    }

    private func cancelRecoveryKeyframeOnCaptureQueue() {
        recoveryKeyframeWorkItem?.cancel()
        recoveryKeyframeWorkItem = nil
    }

    private func cancelRecoveryWorkOnCaptureQueue() {
        recoverySnapshotWorkItem?.cancel()
        recoverySnapshotWorkItem = nil
        cancelRecoveryKeyframeOnCaptureQueue()
    }

    /// Schedules a single non-repeating Copy-on-Idle snapshot promotion after motion
    /// pauses in `.off` mode so the SCStream buffer is promptly released while retaining
    /// one generation-tagged recovery snapshot for on-demand IDR requests.
    private func scheduleRecoverySnapshotMaterializationOnCaptureQueue(expectedGeneration: UInt64) {
        recoverySnapshotWorkItem?.cancel()
        let work = DispatchWorkItem { [weak self] in
            guard let self else { return }
            self.recoverySnapshotWorkItem = nil
            guard !self.locked({ self.stopping || self.runtimeFailure != nil }),
                  !self.idlePacer.isEnabled else { return }
            let currentGen = self.locked { self.configGeneration }
            guard currentGen == expectedGeneration else {
                self.idlePacer.invalidateRecoverySnapshot()
                return
            }
            self.idlePacer.materializeRecoverySnapshot(expectedGeneration: expectedGeneration)
        }
        recoverySnapshotWorkItem = work
        captureQueue.asyncAfter(deadline: .now() + Self.recoverySnapshotDelaySeconds, execute: work)
    }

    /// When idle pacing is disabled (`.off`), ensures an explicit IDR recovery request
    /// still emits a single forced keyframe from the current-generation recovery snapshot
    /// if the desktop is static, without starting any repeating idle timer.
    private func scheduleRecoveryKeyframeIfIdleOff(expectedEncoderToken: UInt64) {
        captureQueue.async { [weak self] in
            guard let self else { return }
            guard !self.idlePacer.isEnabled else { return }
            guard !self.locked({ self.stopping || self.runtimeFailure != nil }),
                  self.locked({ self.started && self.encoderToken == expectedEncoderToken }) else { return }
            let now = ProcessInfo.processInfo.systemUptime
            let elapsedSinceLive = self.lastLiveFrameUptime > 0 ? (now - self.lastLiveFrameUptime) : .greatestFiniteMagnitude
            if elapsedSinceLive < Self.recoveryKeyframeLiveGraceSeconds {
                let remaining = Self.recoveryKeyframeLiveGraceSeconds - elapsedSinceLive
                self.cancelRecoveryKeyframeOnCaptureQueue()
                let work = DispatchWorkItem { [weak self] in
                    guard let self else { return }
                    self.recoveryKeyframeWorkItem = nil
                    self.emitRecoveryKeyframeIfIdleOffOnCaptureQueue(expectedEncoderToken: expectedEncoderToken)
                }
                self.recoveryKeyframeWorkItem = work
                self.captureQueue.asyncAfter(deadline: .now() + remaining, execute: work)
                return
            }
            self.emitRecoveryKeyframeIfIdleOffOnCaptureQueue(expectedEncoderToken: expectedEncoderToken)
        }
    }

    private func emitRecoveryKeyframeIfIdleOffOnCaptureQueue(expectedEncoderToken: UInt64) {
        guard !idlePacer.isEnabled else { return }
        guard let (activeEncoder, activeToken, activeGen) = locked({ () -> (VideoEncoderCore, UInt64, UInt64)? in
            guard !stopping, runtimeFailure == nil, started,
                  encoderToken == expectedEncoderToken,
                  let encoder else { return nil }
            return (encoder, encoderToken, configGeneration)
        }) else { return }
        guard activeEncoder.hasPendingKeyframeRequest else { return }
        let now = ProcessInfo.processInfo.systemUptime
        guard let recoveryFrame = idlePacer.makeRecoveryKeyframeFrame(
            expectedGeneration: activeGen,
            now: now
        ) else { return }
        activeEncoder.requestKeyframe()
        enqueueEncode(
            pixelBuffer: recoveryFrame.pixelBuffer,
            presentationTime: recoveryFrame.presentationTime,
            duration: recoveryFrame.duration,
            encoder: activeEncoder,
            encoderToken: activeToken,
            isIdle: true,
            submittedUptime: now
        )
    }

    private func handleIdleTimerTick() {
        guard !locked({ stopping || runtimeFailure != nil }), locked({ started }) else { return }
        let now = ProcessInfo.processInfo.systemUptime
        let prevInterval = idlePacer.idleIntervalSeconds
        guard let idleFrame = idlePacer.nextIdleFrame(now: now) else { return }
        locked { cachedIsIdlePaced = idlePacer.isIdlePaced }
        if idlePacer.isEnabled && abs(prevInterval - idlePacer.idleIntervalSeconds) > 0.0001 {
            startIdleTimerOnCaptureQueue()
        }
        guard let (activeEncoder, activeToken) = locked({ () -> (VideoEncoderCore, UInt64)? in
            guard let encoder else { return nil }
            return (encoder, encoderToken)
        }) else { return }
        applyPendingKeyframeRequestIfNeeded(encoder: activeEncoder, now: now)
        enqueueEncode(
            pixelBuffer: idleFrame.pixelBuffer,
            presentationTime: idleFrame.presentationTime,
            duration: idleFrame.duration,
            encoder: activeEncoder,
            encoderToken: activeToken,
            isIdle: true,
            submittedUptime: now
        )
    }

    private func enqueueEncode(
        pixelBuffer: CVPixelBuffer,
        presentationTime: CMTime,
        duration: CMTime,
        encoder: VideoEncoderCore,
        encoderToken: UInt64,
        isIdle: Bool,
        submittedUptime: TimeInterval
    ) {
        let shouldSchedule = locked { () -> Bool in
            guard !stopping, runtimeFailure == nil,
                  self.encoderToken == encoderToken,
                  self.encoder === encoder else {
                return false
            }
            // Latest-frame coalescing: replace any unstarted pending frame so a
            // transient encode spike never builds a stale latency backlog.
            pendingEncodeFrame = PendingEncodeFrame(
                pixelBuffer: pixelBuffer,
                presentationTime: presentationTime,
                duration: duration,
                encoder: encoder,
                encoderToken: encoderToken,
                isIdle: isIdle,
                submittedUptime: submittedUptime
            )
            if encodeDrainScheduled {
                return false
            }
            encodeDrainScheduled = true
            return true
        }
        guard shouldSchedule else { return }
        encodeQueue.async { [weak self] in
            self?.drainEncodeQueue()
        }
    }

    private func drainEncodeQueue() {
        while true {
            let item = locked { () -> PendingEncodeFrame? in
                if stopping || runtimeFailure != nil {
                    pendingEncodeFrame = nil
                    encodeDrainScheduled = false
                    return nil
                }
                guard let next = pendingEncodeFrame else {
                    encodeDrainScheduled = false
                    return nil
                }
                pendingEncodeFrame = nil
                guard encoderToken == next.encoderToken, encoder === next.encoder else {
                    encodeDrainScheduled = false
                    return nil
                }
                return next
            }
            guard let item else { return }
            let clampIdle = locked { () -> Bool in
                if item.isIdle {
                    consecutiveIdleFrames += 1
                    return consecutiveIdleFrames >= Self.idleBitrateClampThreshold
                } else {
                    consecutiveIdleFrames = 0
                    return false
                }
            }
            item.encoder.setIdleBitrateActive(clampIdle)
            do {
                try item.encoder.encode(
                    pixelBuffer: item.pixelBuffer,
                    presentationTime: item.presentationTime,
                    duration: item.duration
                )
                if item.isIdle {
                    locked {
                        idlePacedFrames += 1
                        lastIdleSubmittedUptime = item.submittedUptime
                    }
                }
            } catch {
                let stillCurrent = locked {
                    !stopping && runtimeFailure == nil &&
                        encoderToken == item.encoderToken &&
                        encoder === item.encoder
                }
                if stillCurrent {
                    let prefix = item.isIdle ? "idle encode failed" : "encode failed"
                    recordFailure("\(prefix): \(error)", recoverable: true)
                }
            }
        }
    }

    private func applyPendingKeyframeRequestIfNeeded(encoder: VideoEncoderCore, now: Double) {
        let triggered = idlePacer.applyPendingKeyframeRequestIfNeeded(
            now: now,
            requestIDProvider: keyframeRequestIDProvider,
            requestKeyframe: { encoder.requestKeyframe() }
        )
        if triggered {
            let speedChanged = idlePacer.recordActivity(now: now)
            locked { cachedIsIdlePaced = idlePacer.isIdlePaced }
            if speedChanged {
                startIdleTimerOnCaptureQueue()
            }
        }
    }

    private func frameStatus(_ sampleBuffer: CMSampleBuffer) -> SCFrameStatus? {
        guard let attachments = CMSampleBufferGetSampleAttachmentsArray(
            sampleBuffer,
            createIfNecessary: false
        ) as? [NSDictionary], let first = attachments.first,
        let rawValue = first[SCStreamFrameInfo.status.rawValue] as? NSNumber else {
            return nil
        }
        return SCFrameStatus(rawValue: rawValue.intValue)
    }

    private func recordFailure(_ message: String, recoverable: Bool = false) {
        let (isFirst, watchdogToCancel) = locked { () -> (Bool, DispatchSourceTimer?) in
            if stopping {
                return (false, nil)
            }
            if runtimeFailure == nil {
                runtimeFailure = message
                pendingEncodeFrame = nil
                let wd = firstFrameWatchdogTimer
                firstFrameWatchdogTimer = nil
                return (true, wd)
            }
            return (false, nil)
        }
        watchdogToCancel?.cancel()
        if isFirst {
            locked { configGeneration &+= 1 }
            captureQueue.async { [weak self] in
                self?.stopIdleTimerOnCaptureQueue()
                self?.cancelRecoveryWorkOnCaptureQueue()
                self?.idlePacer.reset()
            }
            onFailure(message, recoverable)
        }
    }

    private func locked<T>(_ body: () -> T) -> T {
        stateLock.lock()
        defer { stateLock.unlock() }
        return body()
    }
}
