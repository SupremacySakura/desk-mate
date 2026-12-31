import CoreMedia
import CoreVideo
import Foundation
import VideoToolbox

enum EncoderError: Error, CustomStringConvertible {
    case unsupportedCodec(String)
    case main10HardwareUnavailable(OSStatus)
    case sessionCreation(OSStatus)
    case sessionProperty(key: String, status: OSStatus)
    case sessionPreparation(OSStatus)
    case missingSession
    case dimensionMismatch(expected: String, actual: String)
    case encode(OSStatus)
    case invalidSample(String)
    case conversion(String)
    case completion(OSStatus)

    var description: String {
        switch self {
        case .unsupportedCodec(let codec):
            return "unsupported codec: \(codec)"
        case .main10HardwareUnavailable(let status):
            return "hardware HEVC Main10 (P010) encoder unavailable (OSStatus \(status))"
        case .sessionCreation(let status):
            return "VTCompressionSessionCreate failed with OSStatus \(status)"
        case .sessionProperty(let key, let status):
            return "VTSessionSetProperty \(key) failed with OSStatus \(status)"
        case .sessionPreparation(let status):
            return "VTCompressionSessionPrepareToEncodeFrames failed with OSStatus \(status)"
        case .missingSession:
            return "compression session is not active"
        case .dimensionMismatch(let expected, let actual):
            return "pixel buffer dimensions changed: expected \(expected), got \(actual)"
        case .encode(let status):
            return "VTCompressionSessionEncodeFrame failed with OSStatus \(status)"
        case .invalidSample(let message):
            return "invalid encoded sample: \(message)"
        case .conversion(let message):
            return "Annex-B conversion failed: \(message)"
        case .completion(let status):
            return "VTCompressionSessionCompleteFrames failed with OSStatus \(status)"
        }
    }
}

struct EncodedFrame {
    let annexB: Data
    let presentationTime: CMTime
    let keyframe: Bool
}

struct EncodeLatencyMetrics: Equatable {
    let avgMs: Double
    let maxMs: Double
    let submitAvgMs: Double

    static let zero = EncodeLatencyMetrics(avgMs: 0, maxMs: 0, submitAvgMs: 0)
}

private final class EncoderCallbackContext {
    weak var encoder: VideoEncoderCore?
    private let condition = NSCondition()
    private var callbacksInFlight = 0
    private var stopping = false

    func beginCallback() -> VideoEncoderCore? {
        condition.lock()
        defer { condition.unlock() }
        guard !stopping else { return nil }
        callbacksInFlight += 1
        return encoder
    }

    func endCallback() {
        condition.lock()
        callbacksInFlight -= 1
        if callbacksInFlight == 0 {
            condition.broadcast()
        }
        condition.unlock()
    }

    func stopAndWait() {
        condition.lock()
        stopping = true
        while callbacksInFlight > 0 {
            condition.wait()
        }
        condition.unlock()
    }
}

private let deskMateCompressionCallback: VTCompressionOutputCallback = {
    refcon, _, status, infoFlags, sampleBuffer in
    guard let refcon else { return }
    let context = Unmanaged<EncoderCallbackContext>.fromOpaque(refcon)
        .takeUnretainedValue()
    guard let encoder = context.beginCallback() else { return }
    defer { context.endCallback() }
    encoder.handleOutput(status: status, infoFlags: infoFlags, sampleBuffer: sampleBuffer)
}

enum StreamQualityPreset: Int32, Codable, Equatable {
    case standard = 0
    case textSharp = 1

    var displayLabel: String {
        switch self {
        case .standard: return "标准流畅"
        case .textSharp: return "文字清晰"
        }
    }
}

enum ColorProfileMode: Int32, Codable, Equatable {
    case auto = 0
    case standardSrgb = 1
    case displayP3 = 2

    var displayLabel: String {
        switch self {
        case .auto: return "自动"
        case .standardSrgb: return "标准 sRGB"
        case .displayP3: return "广色域 P3"
        }
    }
}

enum EffectiveColorSpace: Int32, Equatable {
    case bt709 = 1
    case displayP3 = 2

    var displayLabel: String {
        switch self {
        case .bt709: return "BT.709 (sRGB)"
        case .displayP3: return "Display P3"
        }
    }

    static func resolve(requested: ColorProfileMode, sourceIsWideGamut: Bool) -> EffectiveColorSpace {
        switch requested {
        case .standardSrgb:
            return .bt709
        case .displayP3:
            return .displayP3
        case .auto:
            return sourceIsWideGamut ? .displayP3 : .bt709
        }
    }
}

enum DynamicRangeMode: Int32, Codable, Equatable {
    case sdr8Bit = 0
    case sdr10Bit = 1
    case hdr10Pq = 2

    var displayLabel: String {
        switch self {
        case .sdr8Bit: return "8-bit SDR"
        case .sdr10Bit: return "10-bit SDR"
        case .hdr10Pq: return "HDR10 (BT.2020 PQ)"
        }
    }
}

enum StreamPixelFormat: Int32, Codable, Equatable {
    case nv12 = 1
    case p010 = 2

    var shortLabel: String {
        switch self {
        case .nv12: return "NV12"
        case .p010: return "P010"
        }
    }

    var displayLabel: String {
        switch self {
        case .nv12: return "NV12 (8-bit)"
        case .p010: return "P010 (10-bit)"
        }
    }
}

struct ResolvedStreamColorConfig: Equatable {
    let pixelFormat: StreamPixelFormat
    let effectiveColorSpace: EffectiveColorSpace
    let effectiveDynamicRange: DynamicRangeMode
    let fallback8Bit: Bool
    let diagnosticLabel: String

    /// Decodes a wire `dynamic_range_mode` value. Unknown future values fold to `.sdr8Bit`
    /// with `unknownFallback8Bit = true` (aligned with `deskmate-protocol/src/session.rs`).
    static func decodeDynamicRangeMode(_ raw: Int32) -> (mode: DynamicRangeMode, unknownFallback8Bit: Bool) {
        if let parsed = DynamicRangeMode(rawValue: raw) {
            return (parsed, false)
        }
        return (.sdr8Bit, true)
    }

    static func resolve(
        codec: String,
        negotiatedPixelFormat: StreamPixelFormat,
        requestedColorMode: ColorProfileMode,
        requestedDynamicRange: DynamicRangeMode,
        sourceIsWideGamut: Bool,
        sourceSupportsEDR: Bool,
        forceFallback8Bit: Bool = false
    ) -> ResolvedStreamColorConfig {
        let colorSpace = EffectiveColorSpace.resolve(
            requested: requestedColorMode,
            sourceIsWideGamut: sourceIsWideGamut
        )
        let canUseP010 = (codec == "hevc" && negotiatedPixelFormat == .p010)

        if forceFallback8Bit || !canUseP010 {
            let fellBack = forceFallback8Bit || (requestedDynamicRange != .sdr8Bit)
            let label = Self.makeDiagnosticLabel(
                colorSpace: colorSpace,
                dynamicRange: .sdr8Bit,
                fallback8Bit: fellBack
            )
            return ResolvedStreamColorConfig(
                pixelFormat: .nv12,
                effectiveColorSpace: colorSpace,
                effectiveDynamicRange: .sdr8Bit,
                fallback8Bit: fellBack,
                diagnosticLabel: label
            )
        }

        switch requestedDynamicRange {
        case .sdr8Bit:
            return ResolvedStreamColorConfig(
                pixelFormat: .nv12,
                effectiveColorSpace: colorSpace,
                effectiveDynamicRange: .sdr8Bit,
                fallback8Bit: false,
                diagnosticLabel: Self.makeDiagnosticLabel(
                    colorSpace: colorSpace,
                    dynamicRange: .sdr8Bit,
                    fallback8Bit: false
                )
            )
        case .sdr10Bit:
            return ResolvedStreamColorConfig(
                pixelFormat: .p010,
                effectiveColorSpace: colorSpace,
                effectiveDynamicRange: .sdr10Bit,
                fallback8Bit: false,
                diagnosticLabel: Self.makeDiagnosticLabel(
                    colorSpace: colorSpace,
                    dynamicRange: .sdr10Bit,
                    fallback8Bit: false
                )
            )
        case .hdr10Pq:
            let effectiveRange: DynamicRangeMode = sourceSupportsEDR ? .hdr10Pq : .sdr10Bit
            return ResolvedStreamColorConfig(
                pixelFormat: .p010,
                effectiveColorSpace: colorSpace,
                effectiveDynamicRange: effectiveRange,
                fallback8Bit: false,
                diagnosticLabel: Self.makeDiagnosticLabel(
                    colorSpace: colorSpace,
                    dynamicRange: effectiveRange,
                    fallback8Bit: false
                )
            )
        }
    }

    static func makeDiagnosticLabel(
        colorSpace: EffectiveColorSpace,
        dynamicRange: DynamicRangeMode,
        fallback8Bit: Bool
    ) -> String {
        switch dynamicRange {
        case .hdr10Pq:
            return "HDR10 (BT.2020 PQ · 10-bit)"
        case .sdr10Bit:
            return "10-bit SDR (\(colorSpace.displayLabel))"
        case .sdr8Bit:
            if fallback8Bit {
                return "8-bit SDR (\(colorSpace.displayLabel) · 已回退)"
            }
            return "8-bit SDR (\(colorSpace.displayLabel))"
        }
    }
}

enum ColorProfileUpdateAction: Equatable {
    case deferUntilReconfigureCompletes
    case waitForPixelFormatReconfigure(desired: StreamPixelFormat)
    case applyImmediately(pixelFormat: StreamPixelFormat, forceFallback8Bit: Bool)
}

enum PixelFormatTickAction: Equatable {
    case none
    case requestLinkDowngradeToNv12
    case restartCapture
}

enum PixelFormatTransitionPlanner {
    static func desiredPixelFormat(for requestedRange: DynamicRangeMode) -> StreamPixelFormat {
        requestedRange == .sdr8Bit ? .nv12 : .p010
    }

    static func planColorProfileUpdate(
        requestedDynamicRangeRaw: Int32,
        currentPixelFormat: StreamPixelFormat,
        isReconfiguring: Bool,
        requestPixelFormatReconfigure: (StreamPixelFormat) -> Bool
    ) -> (requestedRange: DynamicRangeMode, unknownFallback8Bit: Bool, action: ColorProfileUpdateAction) {
        let decoded = ResolvedStreamColorConfig.decodeDynamicRangeMode(requestedDynamicRangeRaw)
        if isReconfiguring {
            return (decoded.mode, decoded.unknownFallback8Bit, .deferUntilReconfigureCompletes)
        }
        let desired = desiredPixelFormat(for: decoded.mode)
        if currentPixelFormat != desired {
            if requestPixelFormatReconfigure(desired) {
                return (decoded.mode, decoded.unknownFallback8Bit, .waitForPixelFormatReconfigure(desired: desired))
            }
            let forceFallback = decoded.unknownFallback8Bit || (decoded.mode != .sdr8Bit && currentPixelFormat != .p010)
            return (decoded.mode, decoded.unknownFallback8Bit, .applyImmediately(pixelFormat: currentPixelFormat, forceFallback8Bit: forceFallback))
        }
        return (decoded.mode, decoded.unknownFallback8Bit, .applyImmediately(pixelFormat: currentPixelFormat, forceFallback8Bit: decoded.unknownFallback8Bit))
    }

    static func planTick(
        negotiatedPixelFormat: StreamPixelFormat?,
        activeCapturePixelFormat: StreamPixelFormat,
        requestedDynamicRange: DynamicRangeMode,
        isReconfiguring: Bool,
        runtimeMain10FallbackLatched: Bool,
        colorProfileReceived: Bool = true
    ) -> PixelFormatTickAction {
        if isReconfiguring {
            return .none
        }
        guard let negotiated = negotiatedPixelFormat else {
            return .none
        }
        if negotiated == .p010 && activeCapturePixelFormat == .nv12 &&
           ((colorProfileReceived && requestedDynamicRange == .sdr8Bit) || runtimeMain10FallbackLatched) {
            return .requestLinkDowngradeToNv12
        }
        if negotiated != activeCapturePixelFormat {
            if !colorProfileReceived && negotiated == .p010 && activeCapturePixelFormat == .nv12 {
                return .none
            }
            return .restartCapture
        }
        return .none
    }
}

final class VideoEncoderCore {
    let codec: String
    let width: Int
    let height: Int
    let frameRate: Double
    private(set) var qualityPreset: StreamQualityPreset
    private(set) var maxBitrateMbps: Int
    private var appliedBitRateBps: Int?
    private var isHardwareEncoderSession = true
    private var qualityPropertySupported = true
    /// Optional internal test hook to intercept VTSessionSetProperty calls.
    internal var propertySetterForTesting: ((VTCompressionSession, CFString, CFTypeRef) -> OSStatus)?
    /// Optional init-time property setter hook (e.g. injecting Quality failure during createSession).
    internal let initPropertySetterForTesting: ((VTCompressionSession, CFString, CFTypeRef) -> OSStatus)?
    /// Optional test flag to force a CPU software VideoToolbox session (reproducing Intel VM fallback).
    internal let forceSoftwareEncoderForTesting: Bool
    internal var hasSyncedBitRateCache: Bool {
        lock.lock()
        defer { lock.unlock() }
        return appliedBitRateBps != nil
    }
    internal var isHardwareEncoderSessionForTesting: Bool {
        lock.lock()
        defer { lock.unlock() }
        return isHardwareEncoderSession
    }
    internal var qualityPropertySupportedForTesting: Bool {
        lock.lock()
        defer { lock.unlock() }
        return qualityPropertySupported
    }
    internal static func isQualityUnsupportedStatus(_ status: OSStatus) -> Bool {
        status == kVTPropertyNotSupportedErr || status == kVTParameterErr
    }
    internal var pendingKeyframeRequestedForTesting: Bool {
        lock.lock()
        defer { lock.unlock() }
        return forceKeyframeNext
    }

    internal var hasPendingKeyframeRequest: Bool {
        lock.lock()
        defer { lock.unlock() }
        return !invalidated && session != nil && forceKeyframeNext
    }

    internal var isIdleBitrateClampedForTesting: Bool {
        lock.lock()
        defer { lock.unlock() }
        return idleBitrateClamped
    }
    internal func clearPendingKeyframeForTesting() {
        lock.lock()
        forceKeyframeNext = false
        lock.unlock()
    }
    let effectiveColorSpace: EffectiveColorSpace
    let pixelFormat: StreamPixelFormat
    let dynamicRangeMode: DynamicRangeMode
    let onFrame: (EncodedFrame) -> Void
    let onFailure: (String) -> Void

    // Strict lock ordering: always acquire `vtSessionLock` outside `lock`.
    // Never acquire `vtSessionLock` or invoke VTCompressionSession C APIs on
    // the VideoToolbox output callback thread (`deskMateCompressionCallback`).
    private let vtSessionLock = NSLock()
    private let lock = NSLock()
    private let callbackContext = EncoderCallbackContext()
    private var retainedCallbackContext: Unmanaged<EncoderCallbackContext>?
    private var session: VTCompressionSession?
    private var invalidated = false
    private var parameterSets = Data()
    private var forceKeyframeNext = true
    private var framesEncoded = 0
    private var keyframesEncoded = 0
    private var framesDroppedByEncoder = 0
    private var configuredBitRate = 0
    private var idleBitrateClamped = false
    static let idleBitRateBps = 1_000_000
    private static let idleQuality: Double = 0.08
    private static let minFeedbackQuality: Double = 0.05
    private static let rateFeedbackWindowSeconds: TimeInterval = 0.15
    private static let spikeGuardRatio: Double = 4.5
    private static let spikeGuardStep: Double = 0.06
    private static let spikeGuardCooldownSeconds: TimeInterval = 0.05
    private var currentQuality: Double = 0.45
    private var savedActiveQuality: Double = 0.45
    private var pendingFeedbackQuality: Double?
    private var rateWindowBytes = 0
    private var rateWindowStartUptime: TimeInterval = 0
    private var lastSpikeGuardUptime: TimeInterval = 0
    private var lastInputPTS = CMTime.invalid
    private var nalUnitHeaderLength = 4

    // Bounded O(1) ring buffer mapping in-flight presentation timestamps to
    // encode submission uptime for zero-allocation latency telemetry.
    private static let inFlightLatencyCapacity = 64
    private static let latencyEmaAlpha = 0.15
    private static let latencyMaxWindowSeconds: TimeInterval = 2.0
    private var inFlightPTS = Array(repeating: (pts: CMTime.invalid, submitUptime: TimeInterval(0)), count: inFlightLatencyCapacity)
    private var inFlightHead = 0
    private var inFlightCount = 0
    private var encodeAvgMs = 0.0
    private var encodeSubmitAvgMs = 0.0
    private var encodeWindowMaxMs = 0.0
    private var encodePrevWindowMaxMs = 0.0
    private var encodeMaxWindowStartUptime: TimeInterval = 0
    private var hasEncodeLatencySample = false
    private var hasEncodeSubmitSample = false

    private static let cachedHardwareMain10Support: Bool = probeHardwareMain10()
    private static let cachedHardwareHevc444Support: Bool = probeHardwareHevc444()

    /// One-time hardware-only probe for HEVC Main10 (P010). Never reports CPU software Main10
    /// as supported so Intel/restricted GPUs stay strictly on 8-bit NV12.
    static func supportsHardwareMain10() -> Bool {
        cachedHardwareMain10Support
    }

    /// One-time hardware-only probe for HEVC Main 4:4:4 (RExt). Uses the raw VideoToolbox
    /// profile string because macOS SDK headers do not expose a Swift constant for Main444.
    /// Never allows CPU software fallback.
    static func supportsHardwareHevc444() -> Bool {
        cachedHardwareHevc444Support
    }

    static func hdrMetadataInsertionMode(
        for dynamicRangeMode: DynamicRangeMode,
        isP010Main10: Bool
    ) -> CFString? {
        guard isP010Main10 && dynamicRangeMode == .hdr10Pq else { return nil }
        return kVTHDRMetadataInsertionMode_None
    }

    private static func probeHardwareMain10() -> Bool {
        probeHevcProfile(
            pixelFormat: kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange,
            profileLevel: kVTProfileLevel_HEVC_Main10_AutoLevel
        )
    }

    private static func probeHardwareHevc444() -> Bool {
        probeHevcProfile(
            pixelFormat: kCVPixelFormatType_444YpCbCr8BiPlanarVideoRange,
            profileLevel: "HEVC_Main444_AutoLevel" as CFString
        )
    }

    private static func probeHevcProfile(pixelFormat: OSType, profileLevel: CFString) -> Bool {
        let hardwareRequiredSpec: [String: Any] = [
            kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder as String: true,
        ]
        let sourceAttributes: [String: Any] = [
            kCVPixelBufferPixelFormatTypeKey as String: NSNumber(value: pixelFormat),
            kCVPixelBufferIOSurfacePropertiesKey as String: [:] as [String: Any],
        ]
        var probeSession: VTCompressionSession?
        let createStatus = VTCompressionSessionCreate(
            allocator: kCFAllocatorDefault,
            width: 640,
            height: 360,
            codecType: kCMVideoCodecType_HEVC,
            encoderSpecification: hardwareRequiredSpec as CFDictionary,
            imageBufferAttributes: sourceAttributes as CFDictionary,
            compressedDataAllocator: kCFAllocatorDefault,
            outputCallback: nil,
            refcon: nil,
            compressionSessionOut: &probeSession
        )
        guard createStatus == noErr, let probeSession else {
            return false
        }
        defer { VTCompressionSessionInvalidate(probeSession) }
        let profileStatus = VTSessionSetProperty(
            probeSession,
            key: kVTCompressionPropertyKey_ProfileLevel,
            value: profileLevel
        )
        return profileStatus == noErr
    }

    static func computeTargetBitRate(
        width: Int,
        height: Int,
        frameRate: Double,
        codec: String,
        qualityPreset: StreamQualityPreset,
        maxBitrateMbps: Int,
        pixelFormat: StreamPixelFormat = .nv12
    ) -> Int {
        if maxBitrateMbps > 0 {
            let clampedMbps = min(150, max(5, maxBitrateMbps))
            return clampedMbps * 1_000_000
        }
        let pixels = Double(max(1, width) * max(1, height))
        let clampedFps = min(240.0, max(1.0, frameRate))
        let effectiveFps = clampedFps <= 60.0 ? clampedFps : (60.0 + (clampedFps - 60.0) * 0.5)
        let bitsPerPixel: Double
        switch qualityPreset {
        case .standard:
            bitsPerPixel = codec == "hevc" ? 0.065 : 0.09
        case .textSharp:
            bitsPerPixel = codec == "hevc" ? 0.125 : 0.165
        }
        let bitDepthBoost = (pixelFormat == .p010 && codec == "hevc") ? 1.15 : 1.0
        let autoCapBps = (qualityPreset == .textSharp ? 100 : 45) * 1_000_000
        let floorBps = min(autoCapBps, 8_000_000)
        return min(autoCapBps, max(floorBps, Int(pixels * effectiveFps * bitsPerPixel * bitDepthBoost)))
    }

    init(
        codec: String,
        width: Int,
        height: Int,
        frameRate: Double,
        qualityPreset: StreamQualityPreset = .standard,
        maxBitrateMbps: Int = 0,
        effectiveColorSpace: EffectiveColorSpace = .bt709,
        pixelFormat: StreamPixelFormat = .nv12,
        dynamicRangeMode: DynamicRangeMode = .sdr8Bit,
        initPropertySetterForTesting: ((VTCompressionSession, CFString, CFTypeRef) -> OSStatus)? = nil,
        forceSoftwareEncoderForTesting: Bool = false,
        onFrame: @escaping (EncodedFrame) -> Void,
        onFailure: @escaping (String) -> Void
    ) throws {
        guard codec == "hevc" || codec == "h264" else {
            throw EncoderError.unsupportedCodec(codec)
        }
        self.codec = codec
        self.width = width
        self.height = height
        self.frameRate = frameRate
        self.qualityPreset = qualityPreset
        self.maxBitrateMbps = maxBitrateMbps
        self.effectiveColorSpace = effectiveColorSpace
        self.pixelFormat = (codec == "hevc" && pixelFormat == .p010) ? .p010 : .nv12
        self.dynamicRangeMode = (self.pixelFormat == .p010) ? dynamicRangeMode : .sdr8Bit
        self.initPropertySetterForTesting = initPropertySetterForTesting
        self.forceSoftwareEncoderForTesting = forceSoftwareEncoderForTesting
        self.onFrame = onFrame
        self.onFailure = onFailure
        try createSession()
    }

    deinit {
        stop()
    }

    var encodedFrameCount: Int {
        lock.lock()
        defer { lock.unlock() }
        return framesEncoded
    }

    var keyframeCount: Int {
        lock.lock()
        defer { lock.unlock() }
        return keyframesEncoded
    }

    var droppedFrameCount: Int {
        lock.lock()
        defer { lock.unlock() }
        return framesDroppedByEncoder
    }

    var targetBitRateBps: Int {
        lock.lock()
        defer { lock.unlock() }
        return configuredBitRate
    }

    var encodeLatencyMetrics: EncodeLatencyMetrics {
        let now = ProcessInfo.processInfo.systemUptime
        lock.lock()
        defer { lock.unlock() }
        rollEncodeMaxWindowLocked(now: now)
        return EncodeLatencyMetrics(
            avgMs: encodeAvgMs,
            maxMs: max(encodeWindowMaxMs, encodePrevWindowMaxMs),
            submitAvgMs: encodeSubmitAvgMs
        )
    }

    private func rollEncodeMaxWindowLocked(now: TimeInterval) {
        if encodeMaxWindowStartUptime == 0 {
            encodeMaxWindowStartUptime = now
            return
        }
        let elapsed = now - encodeMaxWindowStartUptime
        if elapsed >= Self.latencyMaxWindowSeconds * 2.0 {
            encodePrevWindowMaxMs = 0
            encodeWindowMaxMs = 0
            encodeMaxWindowStartUptime = now
        } else if elapsed >= Self.latencyMaxWindowSeconds {
            encodePrevWindowMaxMs = encodeWindowMaxMs
            encodeWindowMaxMs = 0
            encodeMaxWindowStartUptime += Self.latencyMaxWindowSeconds
        }
    }

    private func recordInFlightSubmitLocked(pts: CMTime, submitUptime: TimeInterval) {
        let capacity = Self.inFlightLatencyCapacity
        if inFlightCount == capacity {
            inFlightHead = (inFlightHead + 1) % capacity
            inFlightCount -= 1
        }
        let writeIdx = (inFlightHead + inFlightCount) % capacity
        inFlightPTS[writeIdx] = (pts: pts, submitUptime: submitUptime)
        inFlightCount += 1
    }

    private func removeInFlightExactLocked(pts: CMTime) {
        let capacity = Self.inFlightLatencyCapacity
        guard inFlightCount > 0 else { return }
        let lastOffset = inFlightCount - 1
        let lastIdx = (inFlightHead + lastOffset) % capacity
        if inFlightPTS[lastIdx].pts.isValid && CMTimeCompare(inFlightPTS[lastIdx].pts, pts) == 0 {
            inFlightPTS[lastIdx] = (pts: .invalid, submitUptime: 0)
            inFlightCount -= 1
            return
        }
        var found = -1
        for offset in 0..<inFlightCount {
            let idx = (inFlightHead + offset) % capacity
            if inFlightPTS[idx].pts.isValid && CMTimeCompare(inFlightPTS[idx].pts, pts) == 0 {
                found = offset
                break
            }
        }
        guard found >= 0 else { return }
        for offset in found..<(inFlightCount - 1) {
            let dst = (inFlightHead + offset) % capacity
            let src = (inFlightHead + offset + 1) % capacity
            inFlightPTS[dst] = inFlightPTS[src]
        }
        let tailIdx = (inFlightHead + inFlightCount - 1) % capacity
        inFlightPTS[tailIdx] = (pts: .invalid, submitUptime: 0)
        inFlightCount -= 1
    }

    private func consumeInFlightSubmitLocked(forOutputPTS pts: CMTime) -> TimeInterval? {
        guard pts.isValid, inFlightCount > 0 else { return nil }
        let capacity = Self.inFlightLatencyCapacity
        while inFlightCount > 0 {
            let entry = inFlightPTS[inFlightHead]
            if !entry.pts.isValid {
                inFlightHead = (inFlightHead + 1) % capacity
                inFlightCount -= 1
                continue
            }
            let cmp = CMTimeCompare(entry.pts, pts)
            if cmp < 0 {
                // Drop strictly older unmatched entries (e.g. skipped/aborted frame).
                inFlightPTS[inFlightHead] = (pts: .invalid, submitUptime: 0)
                inFlightHead = (inFlightHead + 1) % capacity
                inFlightCount -= 1
            } else if cmp == 0 {
                let submitUptime = entry.submitUptime
                inFlightPTS[inFlightHead] = (pts: .invalid, submitUptime: 0)
                inFlightHead = (inFlightHead + 1) % capacity
                inFlightCount -= 1
                return submitUptime
            } else {
                return nil
            }
        }
        return nil
    }

    private func recordEncodeSubmitDurationLocked(_ submitMs: Double) {
        let clamped = max(0.0, submitMs)
        if hasEncodeSubmitSample {
            encodeSubmitAvgMs = encodeSubmitAvgMs * (1.0 - Self.latencyEmaAlpha) + clamped * Self.latencyEmaAlpha
        } else {
            encodeSubmitAvgMs = clamped
            hasEncodeSubmitSample = true
        }
    }

    private func recordEncodeOutputLatencyLocked(forOutputPTS pts: CMTime, outputUptime: TimeInterval) {
        rollEncodeMaxWindowLocked(now: outputUptime)
        guard let submitUptime = consumeInFlightSubmitLocked(forOutputPTS: pts) else {
            return
        }
        let latencyMs = max(0.0, (outputUptime - submitUptime) * 1000.0)
        if hasEncodeLatencySample {
            encodeAvgMs = encodeAvgMs * (1.0 - Self.latencyEmaAlpha) + latencyMs * Self.latencyEmaAlpha
        } else {
            encodeAvgMs = latencyMs
            hasEncodeLatencySample = true
        }
        if latencyMs > encodeWindowMaxMs {
            encodeWindowMaxMs = latencyMs
        }
    }

    func requestKeyframe() {
        lock.lock()
        if !invalidated && session != nil {
            forceKeyframeNext = true
        }
        lock.unlock()
    }

    static func effectiveDynamicBitrateBps(
        requestedKbps: Int,
        width: Int,
        height: Int,
        frameRate: Double,
        codec: String,
        qualityPreset: StreamQualityPreset,
        maxBitrateMbps: Int,
        pixelFormat: StreamPixelFormat = .nv12
    ) -> Int {
        let minBps = 4_000_000
        let ceilingBps: Int
        if maxBitrateMbps > 0 {
            ceilingBps = min(150, max(5, maxBitrateMbps)) * 1_000_000
        } else {
            ceilingBps = computeTargetBitRate(
                width: width,
                height: height,
                frameRate: frameRate,
                codec: codec,
                qualityPreset: qualityPreset,
                maxBitrateMbps: 0,
                pixelFormat: pixelFormat
            )
        }
        let requestedBps = max(minBps, min(150_000_000, requestedKbps * 1_000))
        return min(max(minBps, ceilingBps), requestedBps)
    }

    private func setSessionProperty(
        _ activeSession: VTCompressionSession,
        key: CFString,
        value: CFTypeRef
    ) -> OSStatus {
        if let setter = propertySetterForTesting {
            return setter(activeSession, key, value)
        }
        return VTSessionSetProperty(activeSession, key: key, value: value)
    }

    static func maxQuality(for preset: StreamQualityPreset) -> Double {
        preset == .textSharp ? 0.78 : 0.62
    }

    /// Estimates an initial `kVTCompressionPropertyKey_Quality` in `[0.15, maxQ]` from the
    /// target bits-per-pixel so even the first IDR stays compact and respects the user cap.
    /// On Apple Silicon (`ave.hevc`), `DataRateLimits` / `ConstantBitRate` trigger a deep
    /// 36–85 ms multi-frame lookahead buffer (50+ ms frame gaps -> 30–150 FPS jitter), whereas
    /// `Quality` mode runs on the single-frame ~9 ms real-time pipeline at a locked 120 FPS
    /// and supports sub-millisecond hot-updates every 150 ms to enforce exact bitrate caps.
    static func initialQuality(
        forTargetBitRateBps targetBps: Int,
        width: Int,
        height: Int,
        frameRate: Double,
        preset: StreamQualityPreset
    ) -> Double {
        let maxQ = maxQuality(for: preset)
        let pixels = Double(max(1, width) * max(1, height))
        let clampedFps = min(240.0, max(1.0, frameRate))
        let effectiveFps = clampedFps <= 60.0 ? clampedFps : (60.0 + (clampedFps - 60.0) * 0.5)
        let bpp = Double(max(1, targetBps)) / (pixels * effectiveFps)
        let raw = 0.14 + bpp * 2.8
        return min(maxQ, max(0.15, raw))
    }

    private func applyBitrateProperties(
        session activeSession: VTCompressionSession,
        targetBps: Int,
        targetQuality: Double
    ) -> Bool {
        let avgStatus = setSessionProperty(
            activeSession,
            key: kVTCompressionPropertyKey_AverageBitRate,
            value: NSNumber(value: targetBps)
        )
        guard avgStatus == noErr else {
            NSLog("DeskMate: VTSessionSetProperty(AverageBitRate=%d) failed: %d", targetBps, Int(avgStatus))
            return false
        }
        lock.lock()
        let qualitySupported = qualityPropertySupported
        let isHardware = isHardwareEncoderSession
        lock.unlock()
        let hasTestHook = (propertySetterForTesting != nil)
        if !hasTestHook && !qualitySupported {
            return true
        }
        // Intentionally omit DataRateLimits, ConstantBitRate, and EnableLowLatencyRateControl:
        // on Apple Silicon VideoToolbox, DataRateLimits/CBR engage a 36–85 ms multi-frame lookahead
        // buffer with 50+ ms output gaps. Pairing AverageBitRate with closed-loop dynamic Quality
        // keeps encode latency ~9–11 ms, delivers a locked 119.88 FPS, and strictly enforces caps.
        let qStatus = setSessionProperty(
            activeSession,
            key: kVTCompressionPropertyKey_Quality,
            value: NSNumber(value: targetQuality)
        )
        guard qStatus == noErr else {
            if !hasTestHook && !isHardware && Self.isQualityUnsupportedStatus(qStatus) {
                lock.lock()
                qualityPropertySupported = false
                lock.unlock()
                NSLog(
                    "DeskMate: software fallback encoder rejected Quality=%.3f (%d); disabling Quality rate control",
                    targetQuality,
                    Int(qStatus)
                )
                return true
            }
            // AverageBitRate already succeeded while Quality failed:
            // invalidate cache so the next call cannot deduplicate stale state.
            lock.lock()
            appliedBitRateBps = nil
            lock.unlock()
            NSLog("DeskMate: VTSessionSetProperty(Quality=%.3f) failed: %d", targetQuality, Int(qStatus))
            return false
        }
        return true
    }

    private func commitAppliedBitrateProperties(
        targetBps: Int,
        targetQuality: Double,
        presetUpdate: (preset: StreamQualityPreset, maxMbps: Int)?
    ) {
        lock.lock()
        if let presetUpdate {
            qualityPreset = presetUpdate.preset
            maxBitrateMbps = presetUpdate.maxMbps
        }
        configuredBitRate = targetBps
        appliedBitRateBps = targetBps
        idleBitrateClamped = false
        currentQuality = targetQuality
        savedActiveQuality = targetQuality
        pendingFeedbackQuality = nil
        rateWindowBytes = 0
        rateWindowStartUptime = 0
        lastSpikeGuardUptime = 0
        lock.unlock()
    }

    /// Applies a deferred feedback Quality update. Caller must hold `vtSessionLock`
    /// and must NOT hold `lock` or be executing on the VideoToolbox callback thread.
    private func applyFeedbackQualityProperty(
        session pendingSession: VTCompressionSession,
        quality pendingQuality: Double,
        isHardware: Bool
    ) {
        let qStatus = setSessionProperty(
            pendingSession,
            key: kVTCompressionPropertyKey_Quality,
            value: NSNumber(value: pendingQuality)
        )
        if qStatus != noErr && propertySetterForTesting == nil && !isHardware &&
           Self.isQualityUnsupportedStatus(qStatus) {
            lock.lock()
            qualityPropertySupported = false
            lock.unlock()
        }
    }

    private func maybeAdjustQualityForMeasuredBitrate(frameBytes: Int, keyframe: Bool, now: TimeInterval) {
        lock.lock()
        defer { lock.unlock() }
        if !qualityPropertySupported && propertySetterForTesting == nil {
            return
        }
        rateWindowBytes += frameBytes
        if rateWindowStartUptime == 0 {
            rateWindowStartUptime = now
        }
        let capBps = Double(max(1, idleBitrateClamped ? Self.idleBitRateBps : configuredBitRate))
        let maxQ = idleBitrateClamped ? Self.idleQuality : Self.maxQuality(for: qualityPreset)
        let nominalFrameBytes = max(4_096.0, capBps / 8.0 / max(1.0, frameRate))
        if !keyframe && !idleBitrateClamped &&
            Double(frameBytes) > nominalFrameBytes * Self.spikeGuardRatio &&
            currentQuality > Self.minFeedbackQuality &&
            (lastSpikeGuardUptime == 0 || (now - lastSpikeGuardUptime) >= Self.spikeGuardCooldownSeconds) {
            let nextQ = max(Self.minFeedbackQuality, currentQuality - Self.spikeGuardStep)
            if abs(nextQ - currentQuality) >= 0.005, session != nil, !invalidated {
                currentQuality = nextQ
                savedActiveQuality = nextQ
                lastSpikeGuardUptime = now
                pendingFeedbackQuality = nextQ
            }
            return
        }
        let dt = now - rateWindowStartUptime
        guard dt >= Self.rateFeedbackWindowSeconds else {
            return
        }
        let actualBps = Double(rateWindowBytes) * 8.0 / dt
        rateWindowBytes = 0
        rateWindowStartUptime = now

        var nextQ = currentQuality
        if actualBps > capBps * 1.05 {
            let ratio = actualBps / capBps
            let step = ratio > 2.0 ? 0.12 : (ratio > 1.3 ? 0.06 : 0.03)
            nextQ = max(Self.minFeedbackQuality, currentQuality - step)
        } else if !idleBitrateClamped && actualBps < capBps * 0.82 && currentQuality < maxQ {
            nextQ = min(maxQ, currentQuality + 0.025)
        }
        if abs(nextQ - currentQuality) >= 0.005, session != nil, !invalidated {
            currentQuality = nextQ
            if !idleBitrateClamped {
                savedActiveQuality = nextQ
            }
            pendingFeedbackQuality = nextQ
        }
    }

    @discardableResult
    func updateStreamBitrateConfig(
        preset: StreamQualityPreset,
        maxBitrateMbps nextMaxMbps: Int,
        dynamicTargetKbps: Int? = nil
    ) -> Bool {
        vtSessionLock.lock()
        defer { vtSessionLock.unlock() }

        lock.lock()
        let activeSession = invalidated ? nil : session
        let prevPreset = qualityPreset
        let prevMax = maxBitrateMbps
        let prevApplied = appliedBitRateBps
        let prevConfigured = configuredBitRate
        let prevQuality = currentQuality
        let savedQ = savedActiveQuality
        let wasIdleClamped = idleBitrateClamped
        lock.unlock()

        guard let activeSession else {
            return false
        }
        let clampedMax = max(0, nextMaxMbps)
        let targetBps: Int
        if let dynamicTargetKbps, dynamicTargetKbps > 0 {
            targetBps = Self.effectiveDynamicBitrateBps(
                requestedKbps: dynamicTargetKbps,
                width: width,
                height: height,
                frameRate: frameRate,
                codec: codec,
                qualityPreset: preset,
                maxBitrateMbps: clampedMax,
                pixelFormat: pixelFormat
            )
        } else {
            targetBps = Self.computeTargetBitRate(
                width: width,
                height: height,
                frameRate: frameRate,
                codec: codec,
                qualityPreset: preset,
                maxBitrateMbps: clampedMax,
                pixelFormat: pixelFormat
            )
        }
        let presetChanged = (prevPreset != preset)
        // Exact match only: never skip a necessary adjustment (e.g. 20.1 -> 20.0 Mbps)
        // or skip when cache was invalidated after a partial VT failure.
        if !wasIdleClamped && !presetChanged && prevMax == clampedMax && prevApplied == targetBps {
            return true
        }
        let estimatedQ = Self.initialQuality(
            forTargetBitRateBps: targetBps,
            width: width,
            height: height,
            frameRate: frameRate,
            preset: preset
        )
        let maxQ = Self.maxQuality(for: preset)
        if wasIdleClamped {
            if !presetChanged && prevMax == clampedMax && prevConfigured == targetBps {
                return true
            }
            let nextActiveQuality: Double
            if presetChanged || targetBps < prevConfigured {
                nextActiveQuality = min(maxQ, presetChanged ? estimatedQ : min(savedQ, estimatedQ))
            } else {
                nextActiveQuality = min(maxQ, estimatedQ)
            }
            if targetBps < Self.idleBitRateBps {
                let clampedQ = min(Self.idleQuality, nextActiveQuality)
                let ok = applyBitrateProperties(
                    session: activeSession,
                    targetBps: targetBps,
                    targetQuality: clampedQ
                )
                if ok {
                    lock.lock()
                    qualityPreset = preset
                    maxBitrateMbps = clampedMax
                    configuredBitRate = targetBps
                    savedActiveQuality = nextActiveQuality
                    currentQuality = clampedQ
                    pendingFeedbackQuality = nil
                    rateWindowBytes = 0
                    rateWindowStartUptime = 0
                    lastSpikeGuardUptime = 0
                    lock.unlock()
                }
                return ok
            }
            lock.lock()
            qualityPreset = preset
            maxBitrateMbps = clampedMax
            configuredBitRate = targetBps
            savedActiveQuality = nextActiveQuality
            lock.unlock()
            return true
        }
        let targetQuality: Double
        if presetChanged || targetBps < prevConfigured {
            targetQuality = min(maxQ, estimatedQ)
        } else {
            targetQuality = min(maxQ, max(prevQuality, estimatedQ))
        }
        let ok = applyBitrateProperties(
            session: activeSession,
            targetBps: targetBps,
            targetQuality: targetQuality
        )
        if ok {
            commitAppliedBitrateProperties(
                targetBps: targetBps, targetQuality: targetQuality,
                presetUpdate: (preset, clampedMax)
            )
        }
        return ok
    }

    @discardableResult
    func updateDynamicBitrate(kbps: Int) -> Bool {
        vtSessionLock.lock()
        defer { vtSessionLock.unlock() }

        lock.lock()
        let activeSession = invalidated ? nil : session
        let prevApplied = appliedBitRateBps
        let prevConfigured = configuredBitRate
        let prevQuality = currentQuality
        let savedQ = savedActiveQuality
        let preset = qualityPreset
        let capMbps = maxBitrateMbps
        let wasIdleClamped = idleBitrateClamped
        lock.unlock()

        guard let activeSession else {
            return false
        }
        let targetBps = Self.effectiveDynamicBitrateBps(
            requestedKbps: kbps,
            width: width,
            height: height,
            frameRate: frameRate,
            codec: codec,
            qualityPreset: preset,
            maxBitrateMbps: capMbps,
            pixelFormat: pixelFormat
        )
        // Exact match only: never skip a cap-clamping step like 20.1 -> 20.0 Mbps,
        // and never skip when cache was invalidated after partial VT failure.
        if !wasIdleClamped && prevApplied == targetBps {
            return true
        }
        let estimatedQ = Self.initialQuality(
            forTargetBitRateBps: targetBps,
            width: width,
            height: height,
            frameRate: frameRate,
            preset: preset
        )
        let maxQ = Self.maxQuality(for: preset)
        if wasIdleClamped {
            // Preserve the idle clamp during static screen so periodic ABR updates never
            // oscillate VideoToolbox properties. Defer the new active target until exit from
            // idle (or forced keyframe), unless the new target is lower than the idle clamp.
            if prevConfigured == targetBps {
                return true
            }
            let nextActiveQuality: Double
            if targetBps < prevConfigured {
                nextActiveQuality = min(maxQ, min(savedQ, estimatedQ))
            } else {
                nextActiveQuality = min(maxQ, estimatedQ)
            }
            if targetBps < Self.idleBitRateBps {
                let clampedQ = min(Self.idleQuality, nextActiveQuality)
                let ok = applyBitrateProperties(
                    session: activeSession,
                    targetBps: targetBps,
                    targetQuality: clampedQ
                )
                if ok {
                    lock.lock()
                    configuredBitRate = targetBps
                    savedActiveQuality = nextActiveQuality
                    currentQuality = clampedQ
                    pendingFeedbackQuality = nil
                    rateWindowBytes = 0
                    rateWindowStartUptime = 0
                    lastSpikeGuardUptime = 0
                    lock.unlock()
                }
                return ok
            }
            lock.lock()
            configuredBitRate = targetBps
            savedActiveQuality = nextActiveQuality
            lock.unlock()
            return true
        }
        let targetQuality: Double
        if targetBps < prevConfigured {
            targetQuality = min(maxQ, min(prevQuality, estimatedQ))
        } else {
            targetQuality = min(maxQ, max(prevQuality, estimatedQ))
        }
        let ok = applyBitrateProperties(
            session: activeSession,
            targetBps: targetBps,
            targetQuality: targetQuality
        )
        if ok {
            commitAppliedBitrateProperties(
                targetBps: targetBps, targetQuality: targetQuality,
                presetUpdate: nil
            )
        }
        return ok
    }

    /// Clamps `AverageBitRate` and `Quality` down during repeated static-idle frames so
    /// VideoToolbox cannot emit idle bitrate bursts while keeping full 120 Hz frame pacing.
    /// Restores the active `configuredBitRate` and `savedActiveQuality` immediately on motion
    /// or forced IDR so the first live frame is crisp.
    @discardableResult
    func setIdleBitrateActive(_ active: Bool) -> Bool {
        vtSessionLock.lock()
        defer { vtSessionLock.unlock() }
        return setIdleBitrateActiveLocked(active)
    }

    /// Caller must hold `vtSessionLock` and must NOT hold `lock`.
    @discardableResult
    private func setIdleBitrateActiveLocked(_ active: Bool) -> Bool {
        lock.lock()
        let activeSession = invalidated ? nil : session
        let wasClamped = idleBitrateClamped
        let activeTargetBps = configuredBitRate > 0 ? configuredBitRate : (appliedBitRateBps ?? 0)
        let restoreQ = savedActiveQuality
        let liveQ = currentQuality
        lock.unlock()

        guard let activeSession else {
            return false
        }
        if active {
            guard !wasClamped, activeTargetBps > Self.idleBitRateBps else {
                return true
            }
            if applyBitrateProperties(
                session: activeSession,
                targetBps: Self.idleBitRateBps,
                targetQuality: Self.idleQuality
            ) {
                lock.lock()
                savedActiveQuality = liveQ
                currentQuality = Self.idleQuality
                pendingFeedbackQuality = nil
                idleBitrateClamped = true
                rateWindowBytes = 0
                rateWindowStartUptime = 0
                lastSpikeGuardUptime = 0
                lock.unlock()
                return true
            }
            return false
        } else {
            guard wasClamped else {
                return true
            }
            let restoreBps = max(1, activeTargetBps)
            if applyBitrateProperties(
                session: activeSession,
                targetBps: restoreBps,
                targetQuality: restoreQ
            ) {
                lock.lock()
                appliedBitRateBps = restoreBps
                currentQuality = restoreQ
                pendingFeedbackQuality = nil
                idleBitrateClamped = false
                rateWindowBytes = 0
                rateWindowStartUptime = 0
                lastSpikeGuardUptime = 0
                lock.unlock()
                return true
            }
            return false
        }
    }

    func encode(pixelBuffer: CVPixelBuffer, presentationTime: CMTime, duration: CMTime) throws {
        let actualWidth = CVPixelBufferGetWidth(pixelBuffer)
        let actualHeight = CVPixelBufferGetHeight(pixelBuffer)
        guard actualWidth == width, actualHeight == height else {
            throw EncoderError.dimensionMismatch(
                expected: "\(width)x\(height)",
                actual: "\(actualWidth)x\(actualHeight)"
            )
        }

        vtSessionLock.lock()
        defer { vtSessionLock.unlock() }

        lock.lock()
        guard !invalidated, let activeSession = session else {
            lock.unlock()
            throw EncoderError.missingSession
        }
        if lastInputPTS.isValid && CMTimeCompare(presentationTime, lastInputPTS) <= 0 {
            lock.unlock()
            return
        }
        lastInputPTS = presentationTime
        let forceKeyframe = forceKeyframeNext
        forceKeyframeNext = false
        let needsRestoreForKeyframe = forceKeyframe && idleBitrateClamped
        let feedbackQuality = needsRestoreForKeyframe ? nil : pendingFeedbackQuality
        pendingFeedbackQuality = nil
        let isHardware = isHardwareEncoderSession
        let submitStart = ProcessInfo.processInfo.systemUptime
        recordInFlightSubmitLocked(pts: presentationTime, submitUptime: submitStart)
        lock.unlock()

        if needsRestoreForKeyframe {
            _ = setIdleBitrateActiveLocked(false)
        } else if let feedbackQuality {
            applyFeedbackQualityProperty(
                session: activeSession,
                quality: feedbackQuality,
                isHardware: isHardware
            )
        }

        let frameProperties: CFDictionary? = forceKeyframe
            ? ([kVTEncodeFrameOptionKey_ForceKeyFrame as String: true] as CFDictionary)
            : nil
        let status = VTCompressionSessionEncodeFrame(
            activeSession,
            imageBuffer: pixelBuffer,
            presentationTimeStamp: presentationTime,
            duration: duration,
            frameProperties: frameProperties,
            sourceFrameRefcon: nil,
            infoFlagsOut: nil
        )
        let submitEnd = ProcessInfo.processInfo.systemUptime
        lock.lock()
        if status == noErr {
            recordEncodeSubmitDurationLocked((submitEnd - submitStart) * 1000.0)
        } else {
            removeInFlightExactLocked(pts: presentationTime)
        }
        lock.unlock()
        guard status == noErr else {
            throw EncoderError.encode(status)
        }
    }

    func stop() {
        vtSessionLock.lock()
        lock.lock()
        invalidated = true
        pendingFeedbackQuality = nil
        let activeSession = session
        session = nil
        lock.unlock()

        if let activeSession {
            _ = VTCompressionSessionCompleteFrames(activeSession, untilPresentationTimeStamp: .invalid)
            VTCompressionSessionInvalidate(activeSession)
        }
        vtSessionLock.unlock()

        callbackContext.stopAndWait()
        callbackContext.encoder = nil
        releaseCallbackContext()
    }

    fileprivate func handleOutput(
        status: OSStatus,
        infoFlags: VTEncodeInfoFlags,
        sampleBuffer: CMSampleBuffer?
    ) {
        if status != noErr {
            onFailure("compression callback failed with OSStatus \(status)")
            return
        }
        if infoFlags.contains(.frameDropped) {
            let droppedPTS = sampleBuffer.map { CMSampleBufferGetPresentationTimeStamp($0) } ?? .invalid
            lock.lock()
            framesDroppedByEncoder += 1
            if droppedPTS.isValid {
                _ = consumeInFlightSubmitLocked(forOutputPTS: droppedPTS)
            }
            lock.unlock()
            return
        }
        guard let sampleBuffer else {
            onFailure("compression callback returned no sample buffer")
            return
        }
        do {
            try deliver(sampleBuffer: sampleBuffer)
        } catch {
            onFailure("\(error)")
        }
    }

    private func deliver(sampleBuffer: CMSampleBuffer) throws {
        guard let formatDescription = CMSampleBufferGetFormatDescription(sampleBuffer) else {
            throw EncoderError.invalidSample("missing format description")
        }
        guard let dataBuffer = CMSampleBufferGetDataBuffer(sampleBuffer) else {
            throw EncoderError.invalidSample("missing block buffer")
        }
        let totalLength = CMBlockBufferGetDataLength(dataBuffer)
        guard totalLength > 0 else {
            throw EncoderError.invalidSample("empty block buffer")
        }

        let keyframe = isKeyFrame(sampleBuffer)

        lock.lock()
        if keyframe || parameterSets.isEmpty {
            do {
                let extracted = try extractParameterSets(from: formatDescription)
                var header = Data()
                for set in extracted {
                    header.append(AnnexB.startCode)
                    header.append(set)
                }
                parameterSets = header
            } catch {
                if parameterSets.isEmpty {
                    lock.unlock()
                    throw error
                }
            }
        }
        let header = parameterSets
        let currentNALLength = nalUnitHeaderLength
        lock.unlock()

        let prefix: Data? = keyframe ? header : nil
        let out: Data
        if CMBlockBufferIsRangeContiguous(dataBuffer, atOffset: 0, length: totalLength) {
            var lengthAtOffset = 0
            var pointerTotalLength = 0
            var dataPointer: UnsafeMutablePointer<CChar>?
            let ptrStatus = CMBlockBufferGetDataPointer(
                dataBuffer,
                atOffset: 0,
                lengthAtOffsetOut: &lengthAtOffset,
                totalLengthOut: &pointerTotalLength,
                dataPointerOut: &dataPointer
            )
            if ptrStatus == noErr, let dataPointer, lengthAtOffset >= totalLength {
                let rawBytes = UnsafeRawPointer(dataPointer).assumingMemoryBound(to: UInt8.self)
                let buffer = UnsafeBufferPointer(start: rawBytes, count: totalLength)
                out = try AnnexB.convertLengthPrefixed(
                    bytes: buffer,
                    nalUnitHeaderLength: currentNALLength,
                    prefix: prefix
                )
            } else {
                out = try convertCopiedBlockBuffer(
                    dataBuffer,
                    totalLength: totalLength,
                    nalUnitHeaderLength: currentNALLength,
                    prefix: prefix
                )
            }
        } else {
            out = try convertCopiedBlockBuffer(
                dataBuffer,
                totalLength: totalLength,
                nalUnitHeaderLength: currentNALLength,
                prefix: prefix
            )
        }

        let outputPTS = CMSampleBufferGetPresentationTimeStamp(sampleBuffer)
        let outputUptime = ProcessInfo.processInfo.systemUptime
        lock.lock()
        framesEncoded += 1
        if keyframe { keyframesEncoded += 1 }
        recordEncodeOutputLatencyLocked(forOutputPTS: outputPTS, outputUptime: outputUptime)
        lock.unlock()

        maybeAdjustQualityForMeasuredBitrate(frameBytes: out.count, keyframe: keyframe, now: outputUptime)

        onFrame(EncodedFrame(
            annexB: out,
            presentationTime: outputPTS,
            keyframe: keyframe
        ))
    }

    private func createSession() throws {
        let isP010Main10 = (codec == "hevc" && pixelFormat == .p010)
        let codecType: CMVideoCodecType
        let profileLevel: String
        switch codec {
        case "hevc":
            codecType = kCMVideoCodecType_HEVC
            profileLevel = isP010Main10
                ? (kVTProfileLevel_HEVC_Main10_AutoLevel as String)
                : (kVTProfileLevel_HEVC_Main_AutoLevel as String)
        default:
            codecType = kCMVideoCodecType_H264
            profileLevel = kVTProfileLevel_H264_High_AutoLevel as String
        }

        // Low-latency rate control calibrated on Apple Silicon VideoToolbox:
        // - Scale bitrate sublinearly above 60 fps (smaller inter-frame deltas).
        // - Always keep PrioritizeEncodingSpeedOverQuality = true (setting false causes an
        //   11 ms synchronous stall that caps 120 Hz streams to ~82–90 FPS even on static idle).
        // - Pair AverageBitRate with a 2.0 s / 1.25× DataRateLimits cap, and NEVER set Quality,
        //   ConstantBitRate, or EnableLowLatencyRateControl (Quality switches ave.hevc into CQ
        //   mode that ignores bitrate caps; CBR/LLRC stall 120 Hz submission).
        // - Use effectively infinite GOP over the reliable USB/TCP link so periodic
        //   IDR bursts never cause 1% low FPS dips; recovery still forces an immediate
        //   IDR on demand.
        let bitRate = Self.computeTargetBitRate(
            width: width,
            height: height,
            frameRate: frameRate,
            codec: codec,
            qualityPreset: qualityPreset,
            maxBitrateMbps: maxBitrateMbps,
            pixelFormat: pixelFormat
        )
        let initQuality = Self.initialQuality(
            forTargetBitRateBps: bitRate,
            width: width,
            height: height,
            frameRate: frameRate,
            preset: qualityPreset
        )
        lock.lock()
        configuredBitRate = bitRate
        appliedBitRateBps = nil
        idleBitrateClamped = false
        currentQuality = initQuality
        savedActiveQuality = initQuality
        pendingFeedbackQuality = nil
        rateWindowBytes = 0
        rateWindowStartUptime = 0
        lastSpikeGuardUptime = 0
        lock.unlock()
        let isHdr10Pq = isP010Main10 && dynamicRangeMode == .hdr10Pq
        let colorPrimaries: CFString
        let transferFunction: CFString
        let ycbcrMatrix: CFString
        if isHdr10Pq {
            colorPrimaries = kCVImageBufferColorPrimaries_ITU_R_2020
            transferFunction = kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ
            ycbcrMatrix = kCVImageBufferYCbCrMatrix_ITU_R_2020
        } else {
            colorPrimaries = effectiveColorSpace == .displayP3
                ? kCVImageBufferColorPrimaries_P3_D65
                : kCVImageBufferColorPrimaries_ITU_R_709_2
            transferFunction = kCVImageBufferTransferFunction_ITU_R_709_2
            ycbcrMatrix = kCVImageBufferYCbCrMatrix_ITU_R_709_2
        }
        let properties: [String: Any] = [
            kVTCompressionPropertyKey_RealTime as String: true,
            kVTCompressionPropertyKey_AllowFrameReordering as String: false,
            kVTCompressionPropertyKey_ProfileLevel as String: profileLevel,
            kVTCompressionPropertyKey_ExpectedFrameRate as String: NSNumber(value: frameRate),
            kVTCompressionPropertyKey_AverageBitRate as String: NSNumber(value: bitRate),
            kVTCompressionPropertyKey_AllowTemporalCompression as String: true,
            kVTCompressionPropertyKey_ColorPrimaries as String: colorPrimaries as String,
            kVTCompressionPropertyKey_TransferFunction as String: transferFunction as String,
            kVTCompressionPropertyKey_YCbCrMatrix as String: ycbcrMatrix as String,
        ]
        // Best-effort low-latency hints supported on Apple Silicon VideoToolbox.
        let maxKeyFrameIntervalFrames = max(600, Int((frameRate * 600.0).rounded()))
        // Always keep PrioritizeEncodingSpeedOverQuality = true so 120 Hz
        // never stalls encoding, and drive rate control with AverageBitRate +
        // closed-loop Quality feedback (omitting DataRateLimits/CBR/LLRC so
        // Apple Silicon stays on its ~9 ms single-frame pipeline instead of
        // 36–85 ms multi-frame lookahead buffering).
        var optionalProperties: [(CFString, AnyObject)] = [
            (kVTCompressionPropertyKey_MaximumRealTimeFrameRate, NSNumber(value: frameRate)),
            (kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality, kCFBooleanTrue),
            (kVTCompressionPropertyKey_MaxFrameDelayCount, NSNumber(value: 0)),
            (kVTCompressionPropertyKey_Quality, NSNumber(value: initQuality)),
            (kVTCompressionPropertyKey_MaxKeyFrameInterval,
             NSNumber(value: maxKeyFrameIntervalFrames)),
            (kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration,
             NSNumber(value: 600.0)),
        ]
        if let hdrInsertionMode = Self.hdrMetadataInsertionMode(
            for: dynamicRangeMode,
            isP010Main10: isP010Main10
        ) {
            optionalProperties.append((
                kVTCompressionPropertyKey_HDRMetadataInsertionMode,
                hdrInsertionMode
            ))
        }
        let hardwareRequiredSpec: [String: Any] = [
            kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder as String: true,
        ]
        let hardwarePreferredSpec: [String: Any] = [
            kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder as String: true,
        ]
        let sourcePixelFormat: OSType = isP010Main10
            ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange
            : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
        let sourceAttributes: [String: Any] = [
            kCVPixelBufferPixelFormatTypeKey as String: NSNumber(value: sourcePixelFormat),
            kCVPixelBufferIOSurfacePropertiesKey as String: [:] as [String: Any],
        ]

        var created: VTCompressionSession?
        var usedSoftwareFallback = false
        callbackContext.encoder = self
        let retained = Unmanaged.passRetained(callbackContext)
        func createSession(_ spec: [String: Any]) -> OSStatus {
            VTCompressionSessionCreate(
                allocator: kCFAllocatorDefault,
                width: Int32(width),
                height: Int32(height),
                codecType: codecType,
                encoderSpecification: spec as CFDictionary,
                imageBufferAttributes: sourceAttributes as CFDictionary,
                compressedDataAllocator: kCFAllocatorDefault,
                outputCallback: deskMateCompressionCallback,
                refcon: retained.toOpaque(),
                compressionSessionOut: &created
            )
        }
        var status: OSStatus
        if forceSoftwareEncoderForTesting && !isP010Main10 {
            let softwareOnlySpec: [String: Any] = [
                kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder as String: false,
            ]
            status = createSession(softwareOnlySpec)
            if status == noErr && created != nil {
                usedSoftwareFallback = true
            }
        } else {
            status = createSession(hardwareRequiredSpec)
        }
        if status != noErr || created == nil {
            let hwStatus = status
            created = nil
            if isP010Main10 {
                // Never fall back to CPU software HEVC Main10: signal hardware unavailability
                // so CapturePipeline cleanly falls back to 8-bit NV12.
                retained.release()
                callbackContext.encoder = nil
                throw EncoderError.main10HardwareUnavailable(hwStatus)
            }
            // Older Intel Macs without hardware HEVC (or restricted GPUs) fail
            // RequireHardwareAcceleratedVideoEncoder; fall back to preferring hardware
            // with software encoding allowed for 8-bit sessions.
            status = createSession(hardwarePreferredSpec)
            if status == noErr && created != nil {
                usedSoftwareFallback = true
                NSLog(
                    "DeskMate VideoEncoder: hardware-only %@ encoder unavailable (OSStatus %d); falling back to software-capable VideoToolbox session",
                    codec,
                    hwStatus
                )
            }
        }
        guard status == noErr, let created else {
            retained.release()
            callbackContext.encoder = nil
            throw EncoderError.sessionCreation(status)
        }
        retainedCallbackContext = retained

        for (key, value) in properties {
            let propertyStatus = VTSessionSetProperty(
                created,
                key: key as CFString,
                value: value as AnyObject
            )
            guard propertyStatus == noErr else {
                VTCompressionSessionInvalidate(created)
                callbackContext.stopAndWait()
                callbackContext.encoder = nil
                releaseCallbackContext()
                if isP010Main10 && key == (kVTCompressionPropertyKey_ProfileLevel as String) {
                    throw EncoderError.main10HardwareUnavailable(propertyStatus)
                }
                throw EncoderError.sessionProperty(key: key, status: propertyStatus)
            }
        }

        var optionalBitrateStateSynced = true
        var qualitySupported = true
        for (key, value) in optionalProperties {
            let optStatus: OSStatus
            if let hook = initPropertySetterForTesting {
                optStatus = hook(created, key, value)
            } else {
                optStatus = VTSessionSetProperty(created, key: key, value: value)
            }
            if key == kVTCompressionPropertyKey_Quality && optStatus != noErr {
                if initPropertySetterForTesting == nil && usedSoftwareFallback &&
                   Self.isQualityUnsupportedStatus(optStatus) {
                    // Software fallback encoders (e.g. Intel Macs without hardware HEVC
                    // or CI VMs) reject kVTCompressionPropertyKey_Quality (-12902 / -12900).
                    // Fall back cleanly to AverageBitRate-only control while keeping
                    // appliedBitRateBps synced since AverageBitRate succeeded.
                    qualitySupported = false
                    NSLog(
                        "DeskMate VideoEncoder: software fallback encoder does not support Quality property (%d); using AverageBitRate-only rate control",
                        Int(optStatus)
                    )
                } else {
                    optionalBitrateStateSynced = false
                    NSLog(
                        "DeskMate VideoEncoder: initial Quality set failed (%d); leaving appliedBitRateBps cache unset",
                        Int(optStatus)
                    )
                }
            }
        }

        let prepareStatus = VTCompressionSessionPrepareToEncodeFrames(created)
        guard prepareStatus == noErr else {
            VTCompressionSessionInvalidate(created)
            callbackContext.stopAndWait()
            callbackContext.encoder = nil
            releaseCallbackContext()
            throw EncoderError.sessionPreparation(prepareStatus)
        }
        lock.lock()
        session = created
        isHardwareEncoderSession = !usedSoftwareFallback
        qualityPropertySupported = qualitySupported
        // Only mark appliedBitRateBps synced when AverageBitRate (required) and
        // Quality (when supported by this encoder) both returned noErr.
        appliedBitRateBps = optionalBitrateStateSynced ? bitRate : nil
        lock.unlock()
    }

    private func releaseCallbackContext() {
        lock.lock()
        let retained = retainedCallbackContext
        retainedCallbackContext = nil
        lock.unlock()
        retained?.release()
    }

    private func convertCopiedBlockBuffer(
        _ dataBuffer: CMBlockBuffer,
        totalLength: Int,
        nalUnitHeaderLength: Int,
        prefix: Data?
    ) throws -> Data {
        var payload = Data(count: totalLength)
        let copyStatus = payload.withUnsafeMutableBytes { raw -> OSStatus in
            guard let base = raw.baseAddress else { return -1 }
            return CMBlockBufferCopyDataBytes(
                dataBuffer,
                atOffset: 0,
                dataLength: totalLength,
                destination: base
            )
        }
        guard copyStatus == noErr else {
            throw EncoderError.invalidSample("CMBlockBufferCopyDataBytes returned \(copyStatus)")
        }
        return try AnnexB.convertLengthPrefixed(
            payload,
            nalUnitHeaderLength: nalUnitHeaderLength,
            prefix: prefix
        )
    }

    private func extractParameterSets(from formatDescription: CMFormatDescription) throws -> [Data] {
        let isHevc = codec == "hevc"
        typealias ParameterSetGetter = (
            CMFormatDescription,
            Int,
            UnsafeMutablePointer<UnsafePointer<UInt8>?>?,
            UnsafeMutablePointer<Int>?,
            UnsafeMutablePointer<Int>?,
            UnsafeMutablePointer<Int32>?
        ) -> OSStatus
        let getter: ParameterSetGetter = isHevc
            ? CMVideoFormatDescriptionGetHEVCParameterSetAtIndex
            : CMVideoFormatDescriptionGetH264ParameterSetAtIndex
        let label = isHevc ? "HEVC" : "H.264"
        var count = 0
        var headerLength: Int32 = 4
        var sets: [Data] = []
        var status = getter(formatDescription, 0, nil, nil, &count, &headerLength)
        guard status == noErr, count > 0 else {
            throw EncoderError.invalidSample("\(label) parameter set enumeration failed")
        }
        for index in 0..<count {
            var pointer: UnsafePointer<UInt8>?
            var size = 0
            status = getter(
                formatDescription,
                index,
                &pointer,
                &size,
                &count,
                &headerLength
            )
            guard status == noErr, let pointer, size > 0 else {
                throw EncoderError.invalidSample("\(label) parameter set \(index) unavailable")
            }
            sets.append(Data(bytes: pointer, count: size))
        }
        nalUnitHeaderLength = Int(headerLength)
        return sets
    }

    private func isKeyFrame(_ sampleBuffer: CMSampleBuffer) -> Bool {
        guard let attachments = CMSampleBufferGetSampleAttachmentsArray(
            sampleBuffer,
            createIfNecessary: false
        ) as? [NSDictionary], let first = attachments.first else {
            return true
        }
        let notSync = (first[kCMSampleAttachmentKey_NotSync as String] as? NSNumber)?.boolValue ?? false
        return !notSync
    }
}
