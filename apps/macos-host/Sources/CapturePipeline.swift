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
    let encoderDroppedFrames: Int
    let skippedStatusFrames: Int
    let windowFps: Double
    let windowMinGapMs: Double
    let windowAvgGapMs: Double
    let windowMaxGapMs: Double
    let targetBitrateMbps: Double
    let effectiveColorSpaceLabel: String
}

final class CapturePipeline: NSObject, SCStreamOutput, SCStreamDelegate {
    let displayID: UInt32
    let width: Int
    let height: Int
    let frameRate: Double
    private let codec: String
    private var qualityPreset: StreamQualityPreset
    private var maxBitrateMbps: Int
    private var colorProfileMode: ColorProfileMode
    private var effectiveColorSpace: EffectiveColorSpace
    private let sourceIsWideGamut: Bool
    private let captureQueue: DispatchQueue
    private let idlePacer: IdleFramePacer
    private let stateLock = NSLock()
    private var encoder: VideoEncoderCore?
    private var stream: SCStream?
    private var idleTimer: DispatchSourceTimer?
    private var started = false
    private var stopping = false
    private var outputRegistered = false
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
    private var runtimeFailure: String?

    private let keyframeRequestIDProvider: (() -> UInt32)?
    private let onFrame: (EncodedFrame) -> Void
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

    init(
        displayID: UInt32,
        width: Int,
        height: Int,
        frameRate: Double,
        codec: String,
        qualityPreset: StreamQualityPreset = .standard,
        maxBitrateMbps: Int = 0,
        colorProfileMode: ColorProfileMode = .auto,
        keyframeRequestIDProvider: (() -> UInt32)? = nil,
        onFrame: @escaping (EncodedFrame) -> Void,
        onFailure: @escaping (_ message: String, _ recoverable: Bool) -> Void
    ) {
        self.displayID = displayID
        self.width = width
        self.height = height
        self.frameRate = frameRate
        self.codec = codec
        self.qualityPreset = qualityPreset
        self.maxBitrateMbps = maxBitrateMbps
        let wideGamut = Self.displayIsWideGamut(displayID)
        self.sourceIsWideGamut = wideGamut
        self.colorProfileMode = colorProfileMode
        self.effectiveColorSpace = EffectiveColorSpace.resolve(
            requested: colorProfileMode,
            sourceIsWideGamut: wideGamut
        )
        self.captureQueue = DispatchQueue(
            label: "dev.deskmate.host.capture.\(displayID)",
            qos: .userInteractive
        )
        self.idlePacer = IdleFramePacer(targetFrameRate: frameRate)
        self.keyframeRequestIDProvider = keyframeRequestIDProvider
        self.onFrame = onFrame
        self.onFailure = onFailure
        super.init()
    }

    deinit {
        idleTimer?.cancel()
        idleTimer = nil
    }

    var activeColorSpace: EffectiveColorSpace {
        locked { effectiveColorSpace }
    }

    var receivedFrameCount: Int {
        locked { framesReceived }
    }

    var encodedFrameCount: Int {
        encoder?.encodedFrameCount ?? 0
    }

    var isRunning: Bool {
        locked { started }
    }

    func statsSnapshot() -> CaptureStatsSnapshot {
        let (received, idlePaced, skipped, wFps, wMin, wAvg, wMax, activeEncoder, colorSpace) = locked {
            let fps = lastWindowFps > 0 ? lastWindowFps : (
                windowStartUptime > 0 ? Double(windowFrames) / max(0.001, ProcessInfo.processInfo.systemUptime - windowStartUptime) : 0
            )
            let minMs = lastWindowAvgGapMs > 0 ? lastWindowMinGapMs : (windowGapCount > 0 ? windowGapMinMs : 0)
            let avgMs = lastWindowAvgGapMs > 0 ? lastWindowAvgGapMs : (windowGapCount > 0 ? windowGapSumMs / Double(windowGapCount) : 0)
            let maxMs = lastWindowAvgGapMs > 0 ? lastWindowMaxGapMs : (windowGapCount > 0 ? windowGapMaxMs : 0)
            return (framesReceived, idlePacedFrames, framesSkippedStatus, fps, minMs, avgMs, maxMs, encoder, effectiveColorSpace)
        }
        return CaptureStatsSnapshot(
            targetFrameRate: frameRate,
            receivedFrames: received,
            idlePacedFrames: idlePaced,
            encodedFrames: activeEncoder?.encodedFrameCount ?? 0,
            keyframeCount: activeEncoder?.keyframeCount ?? 0,
            encoderDroppedFrames: activeEncoder?.droppedFrameCount ?? 0,
            skippedStatusFrames: skipped,
            windowFps: wFps,
            windowMinGapMs: wMin,
            windowAvgGapMs: wAvg,
            windowMaxGapMs: wMax,
            targetBitrateMbps: Double(activeEncoder?.targetBitRateBps ?? 0) / 1_000_000.0,
            effectiveColorSpaceLabel: colorSpace.displayLabel
        )
    }

    func requestKeyframe() {
        encoder?.requestKeyframe()
    }

    private func makeStreamConfiguration(colorSpace: EffectiveColorSpace) -> SCStreamConfiguration {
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
        configuration.queueDepth = 6
        configuration.pixelFormat = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
        configuration.showsCursor = true
        configuration.capturesAudio = false
        configuration.excludesCurrentProcessAudio = true
        configuration.colorMatrix = kCVImageBufferYCbCrMatrix_ITU_R_709_2
        let targetSpace: CGColorSpace?
        switch colorSpace {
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
        return configuration
    }

    func updateStreamQuality(preset: StreamQualityPreset, maxBitrateMbps: Int) {
        captureQueue.async { [weak self] in
            guard let self else { return }
            let (shouldRebuild, colorSpace) = self.locked { () -> (Bool, EffectiveColorSpace) in
                guard !self.stopping, self.started else {
                    self.qualityPreset = preset
                    self.maxBitrateMbps = maxBitrateMbps
                    return (false, self.effectiveColorSpace)
                }
                if self.qualityPreset == preset && self.maxBitrateMbps == maxBitrateMbps {
                    return (false, self.effectiveColorSpace)
                }
                self.qualityPreset = preset
                self.maxBitrateMbps = maxBitrateMbps
                return (true, self.effectiveColorSpace)
            }
            guard shouldRebuild else { return }
            do {
                let nextEncoder = try VideoEncoderCore(
                    codec: self.codec,
                    width: self.width,
                    height: self.height,
                    frameRate: self.frameRate,
                    qualityPreset: preset,
                    maxBitrateMbps: maxBitrateMbps,
                    effectiveColorSpace: colorSpace,
                    onFrame: self.onFrame,
                    onFailure: { [weak self] message in
                        self?.recordFailure(message)
                    }
                )
                nextEncoder.requestKeyframe()
                let oldEncoder = self.locked { () -> VideoEncoderCore? in
                    let prev = self.encoder
                    self.encoder = nextEncoder
                    return prev
                }
                oldEncoder?.stop()
            } catch {
                NSLog("DeskMate: hot encoder quality rebuild failed: %@", "\(error)")
            }
        }
    }

    @discardableResult
    func updateColorProfile(mode: ColorProfileMode) -> EffectiveColorSpace {
        let resolved = EffectiveColorSpace.resolve(
            requested: mode,
            sourceIsWideGamut: sourceIsWideGamut
        )
        captureQueue.async { [weak self] in
            guard let self else { return }
            let (shouldRebuild, preset, maxMbps, activeStream) = self.locked { () -> (Bool, StreamQualityPreset, Int, SCStream?) in
                self.colorProfileMode = mode
                guard !self.stopping, self.started else {
                    self.effectiveColorSpace = resolved
                    return (false, self.qualityPreset, self.maxBitrateMbps, nil)
                }
                if self.effectiveColorSpace == resolved {
                    return (false, self.qualityPreset, self.maxBitrateMbps, nil)
                }
                self.effectiveColorSpace = resolved
                return (true, self.qualityPreset, self.maxBitrateMbps, self.stream)
            }
            guard shouldRebuild else {
                self.requestKeyframe()
                return
            }
            self.idlePacer.invalidateCachedFrames()
            if let activeStream {
                let updatedConfig = self.makeStreamConfiguration(colorSpace: resolved)
                activeStream.updateConfiguration(updatedConfig) { error in
                    if let error {
                        NSLog("DeskMate: SCStream color space update failed: %@", error.localizedDescription)
                    }
                }
            }
            do {
                let nextEncoder = try VideoEncoderCore(
                    codec: self.codec,
                    width: self.width,
                    height: self.height,
                    frameRate: self.frameRate,
                    qualityPreset: preset,
                    maxBitrateMbps: maxMbps,
                    effectiveColorSpace: resolved,
                    onFrame: self.onFrame,
                    onFailure: { [weak self] message in
                        self?.recordFailure(message)
                    }
                )
                nextEncoder.requestKeyframe()
                let oldEncoder = self.locked { () -> VideoEncoderCore? in
                    let prev = self.encoder
                    self.encoder = nextEncoder
                    return prev
                }
                oldEncoder?.stop()
            } catch {
                NSLog("DeskMate: hot encoder color profile rebuild failed: %@", "\(error)")
            }
        }
        return resolved
    }

    func start() async throws {
        let (preset, maxMbps, colorSpace) = locked { (qualityPreset, maxBitrateMbps, effectiveColorSpace) }
        do {
            encoder = try VideoEncoderCore(
                codec: codec,
                width: width,
                height: height,
                frameRate: frameRate,
                qualityPreset: preset,
                maxBitrateMbps: maxMbps,
                effectiveColorSpace: colorSpace,
                onFrame: onFrame,
                onFailure: { [weak self] message in
                    self?.recordFailure(message)
                }
            )
        } catch {
            throw CaptureError.encoderCreation("\(error)")
        }

        var targetDisplay: SCDisplay?
        var lastContentError: Error?
        for attempt in 0..<25 {
            do {
                let content = try await SCShareableContent.current
                if let found = content.displays.first(where: { $0.displayID == displayID }) {
                    targetDisplay = found
                    break
                }
            } catch {
                lastContentError = error
            }
            if attempt < 24 {
                try? await Task.sleep(nanoseconds: 100_000_000)
            }
        }
        guard let target = targetDisplay else {
            if let lastContentError {
                throw CaptureError.start("SCShareableContent.current failed: \(lastContentError.localizedDescription)")
            }
            throw CaptureError.targetDisplayMissing(displayID)
        }

        let configuration = makeStreamConfiguration(colorSpace: colorSpace)

        let filter = SCContentFilter(display: target, excludingWindows: [])
        let stream = SCStream(filter: filter, configuration: configuration, delegate: self)
        self.stream = stream
        do {
            try stream.addStreamOutput(self, type: .screen, sampleHandlerQueue: captureQueue)
            locked { outputRegistered = true }
        } catch {
            throw CaptureError.outputRegistration(error.localizedDescription)
        }
        do {
            try await stream.startCapture()
        } catch {
            throw CaptureError.start(error.localizedDescription)
        }
        locked { started = true }
        captureQueue.sync {
            self.startIdleTimerOnCaptureQueue()
        }
    }

    func stop() async {
        let (wasStarted, wasRegistered) = locked { () -> (Bool, Bool) in
            let snapshot = (started, outputRegistered)
            stopping = true
            started = false
            outputRegistered = false
            return snapshot
        }

        if let stream {
            if wasStarted {
                do {
                    try await stream.stopCapture()
                } catch {
                    NSLog("DeskMate: stopCapture ignored error during teardown: %@",
                          error.localizedDescription)
                }
            }
            if wasRegistered {
                do {
                    try stream.removeStreamOutput(self, type: .screen)
                } catch {
                    NSLog("DeskMate: removeStreamOutput ignored error during teardown: %@",
                          error.localizedDescription)
                }
            }
        }
        stream = nil
        captureQueue.sync {
            self.stopIdleTimerOnCaptureQueue()
            self.idlePacer.reset()
        }
        encoder?.stop()
        encoder = nil
    }

    func currentFailure() -> String? {
        locked { runtimeFailure }
    }

    func stream(
        _ stream: SCStream,
        didOutputSampleBuffer sampleBuffer: CMSampleBuffer,
        of outputType: SCStreamOutputType
    ) {
        guard outputType == .screen else { return }
        if locked({ stopping || runtimeFailure != nil }) { return }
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

        let now = ProcessInfo.processInfo.systemUptime
        let activeEncoder = locked { () -> VideoEncoderCore? in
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
            return encoder
        }

        guard let activeEncoder else { return }
        let submittedPTS = idlePacer.recordLiveFrame(
            pixelBuffer: pixelBuffer,
            presentationTime: CMSampleBufferGetPresentationTimeStamp(sampleBuffer),
            now: now
        )
        applyPendingKeyframeRequestIfNeeded(encoder: activeEncoder, now: now)
        do {
            try activeEncoder.encode(
                pixelBuffer: pixelBuffer,
                presentationTime: submittedPTS,
                duration: CMSampleBufferGetDuration(sampleBuffer)
            )
        } catch {
            recordFailure("encode failed: \(error)")
        }
    }

    func stream(_ stream: SCStream, didStopWithError error: Error) {
        recordFailure("ScreenCaptureKit stopped stream: \(error.localizedDescription)", recoverable: true)
    }

    private func startIdleTimerOnCaptureQueue() {
        guard !locked({ stopping || runtimeFailure != nil }), locked({ started }) else { return }
        stopIdleTimerOnCaptureQueue()
        let timer = DispatchSource.makeTimerSource(flags: .strict, queue: captureQueue)
        let intervalNs = max(1_000_000, Int((idlePacer.idleIntervalSeconds * 1_000_000_000.0).rounded()))
        timer.schedule(
            deadline: .now() + .nanoseconds(intervalNs),
            repeating: .nanoseconds(intervalNs),
            leeway: .milliseconds(2)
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

    private func handleIdleTimerTick() {
        guard !locked({ stopping || runtimeFailure != nil }), locked({ started }) else { return }
        let now = ProcessInfo.processInfo.systemUptime
        guard let idleFrame = idlePacer.nextIdleFrame(now: now) else { return }
        guard let activeEncoder = locked({ encoder }) else { return }
        applyPendingKeyframeRequestIfNeeded(encoder: activeEncoder, now: now)
        do {
            try activeEncoder.encode(
                pixelBuffer: idleFrame.pixelBuffer,
                presentationTime: idleFrame.presentationTime,
                duration: idleFrame.duration
            )
            locked { idlePacedFrames += 1 }
        } catch {
            recordFailure("idle encode failed: \(error)")
        }
    }

    private func applyPendingKeyframeRequestIfNeeded(encoder: VideoEncoderCore, now: Double) {
        idlePacer.applyPendingKeyframeRequestIfNeeded(
            now: now,
            requestIDProvider: keyframeRequestIDProvider,
            requestKeyframe: { encoder.requestKeyframe() }
        )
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
        let isFirst = locked { () -> Bool in
            if stopping {
                return false
            }
            if runtimeFailure == nil {
                runtimeFailure = message
                return true
            }
            return false
        }
        if isFirst {
            captureQueue.async { [weak self] in
                self?.stopIdleTimerOnCaptureQueue()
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
