import CoreMedia
import CoreVideo
import Foundation
import VideoToolbox

enum EncoderError: Error, CustomStringConvertible {
    case unsupportedCodec(String)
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

final class VideoEncoderCore {
    let codec: String
    let width: Int
    let height: Int
    let frameRate: Double
    let qualityPreset: StreamQualityPreset
    let maxBitrateMbps: Int
    let effectiveColorSpace: EffectiveColorSpace
    let onFrame: (EncodedFrame) -> Void
    let onFailure: (String) -> Void

    private let lock = NSLock()
    private let callbackContext = EncoderCallbackContext()
    private var retainedCallbackContext: Unmanaged<EncoderCallbackContext>?
    private var session: VTCompressionSession?
    private var parameterSets = Data()
    private var forceKeyframeNext = true
    private var framesEncoded = 0
    private var keyframesEncoded = 0
    private var framesDroppedByEncoder = 0
    private var configuredBitRate = 0
    private var lastInputPTS = CMTime.invalid
    private var nalUnitHeaderLength = 4

    static func computeTargetBitRate(
        width: Int,
        height: Int,
        frameRate: Double,
        codec: String,
        qualityPreset: StreamQualityPreset,
        maxBitrateMbps: Int
    ) -> Int {
        if maxBitrateMbps > 0 {
            let clampedMbps = min(120, max(5, maxBitrateMbps))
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
        let autoCapBps = (qualityPreset == .textSharp ? 75 : 45) * 1_000_000
        let floorBps = min(autoCapBps, 8_000_000)
        return min(autoCapBps, max(floorBps, Int(pixels * effectiveFps * bitsPerPixel)))
    }

    init(
        codec: String,
        width: Int,
        height: Int,
        frameRate: Double,
        qualityPreset: StreamQualityPreset = .standard,
        maxBitrateMbps: Int = 0,
        effectiveColorSpace: EffectiveColorSpace = .bt709,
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

    func requestKeyframe() {
        lock.lock()
        forceKeyframeNext = true
        lock.unlock()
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

        lock.lock()
        guard let session else {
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
        lock.unlock()

        let frameProperties: CFDictionary? = forceKeyframe
            ? ([kVTEncodeFrameOptionKey_ForceKeyFrame as String: true] as CFDictionary)
            : nil
        let status = VTCompressionSessionEncodeFrame(
            session,
            imageBuffer: pixelBuffer,
            presentationTimeStamp: presentationTime,
            duration: duration,
            frameProperties: frameProperties,
            sourceFrameRefcon: nil,
            infoFlagsOut: nil
        )
        guard status == noErr else {
            throw EncoderError.encode(status)
        }
    }

    func stop() {
        lock.lock()
        let activeSession = session
        session = nil
        lock.unlock()

        guard let activeSession else {
            callbackContext.stopAndWait()
            callbackContext.encoder = nil
            releaseCallbackContext()
            return
        }
        _ = VTCompressionSessionCompleteFrames(activeSession, untilPresentationTimeStamp: .invalid)
        callbackContext.stopAndWait()
        VTCompressionSessionInvalidate(activeSession)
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
            lock.lock()
            framesDroppedByEncoder += 1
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

        lock.lock()
        if parameterSets.isEmpty {
            do {
                let extracted = try extractParameterSets(from: formatDescription)
                var header = Data()
                for set in extracted {
                    header.append(AnnexB.startCode)
                    header.append(set)
                }
                parameterSets = header
            } catch {
                lock.unlock()
                throw error
            }
        }
        let header = parameterSets
        let currentNALLength = nalUnitHeaderLength
        let keyframe = isKeyFrame(sampleBuffer)
        lock.unlock()

        let annexB = try AnnexB.convertLengthPrefixed(payload, nalUnitHeaderLength: currentNALLength)
        var out = Data()
        out.reserveCapacity(header.count + annexB.count)
        if keyframe {
            out.append(header)
        }
        out.append(annexB)

        lock.lock()
        framesEncoded += 1
        if keyframe { keyframesEncoded += 1 }
        lock.unlock()

        onFrame(EncodedFrame(
            annexB: out,
            presentationTime: CMSampleBufferGetPresentationTimeStamp(sampleBuffer),
            keyframe: keyframe
        ))
    }

    private func createSession() throws {
        let codecType: CMVideoCodecType
        let profileLevel: String
        switch codec {
        case "hevc":
            codecType = kCMVideoCodecType_HEVC
            profileLevel = kVTProfileLevel_HEVC_Main_AutoLevel as String
        default:
            codecType = kCMVideoCodecType_H264
            profileLevel = kVTProfileLevel_H264_High_AutoLevel as String
        }

        // Sunshine-inspired low-latency rate control:
        // - Scale bitrate sublinearly above 60 fps (smaller inter-frame deltas)
        //   while keeping peak bursts well below USB 2.0 and the 64-fragment cap.
        // - Use infinite GOP (omit periodic MaxKeyFrameInterval) over the
        //   reliable USB link so periodic IDR bursts never cause 1% low FPS
        //   dips; recovery still forces an immediate IDR on demand.
        let bitRate = Self.computeTargetBitRate(
            width: width,
            height: height,
            frameRate: frameRate,
            codec: codec,
            qualityPreset: qualityPreset,
            maxBitrateMbps: maxBitrateMbps
        )
        lock.lock()
        configuredBitRate = bitRate
        lock.unlock()
        let colorPrimaries: CFString = effectiveColorSpace == .displayP3
            ? kCVImageBufferColorPrimaries_P3_D65
            : kCVImageBufferColorPrimaries_ITU_R_709_2
        let properties: [String: Any] = [
            kVTCompressionPropertyKey_RealTime as String: true,
            kVTCompressionPropertyKey_AllowFrameReordering as String: false,
            kVTCompressionPropertyKey_ProfileLevel as String: profileLevel,
            kVTCompressionPropertyKey_ExpectedFrameRate as String: NSNumber(value: frameRate),
            kVTCompressionPropertyKey_AverageBitRate as String: NSNumber(value: bitRate),
            kVTCompressionPropertyKey_AllowTemporalCompression as String: true,
            kVTCompressionPropertyKey_ColorPrimaries as String: colorPrimaries as String,
            kVTCompressionPropertyKey_TransferFunction as String:
                kCVImageBufferTransferFunction_ITU_R_709_2 as String,
            kVTCompressionPropertyKey_YCbCrMatrix as String:
                kCVImageBufferYCbCrMatrix_ITU_R_709_2 as String,
        ]
        // Best-effort low-latency hints supported on Apple Silicon VideoToolbox.
        // Keep single-frame peak budget safely below 64 x 12 KiB = 768 KiB (~600 KiB ceiling).
        let burstWindowSec = 0.25
        let burstMultiplier = (qualityPreset == .textSharp) ? 1.35 : 1.25
        let rawBurstBytes = Int(Double(bitRate) / 8.0 * burstMultiplier * burstWindowSec)
        let safeFrameCeilingBytes = max(400_000, Int(600_000.0 * max(1.0, frameRate * burstWindowSec * 0.45)))
        let burstBytes = min(safeFrameCeilingBytes, max(400_000, rawBurstBytes))
        let maxKeyFrameIntervalFrames = max(600, Int((frameRate * 600.0).rounded()))
        // Always keep PrioritizeEncodingSpeedOverQuality = true so 120 Hz
        // never stalls captureQueue; TextSharp achieves crisper glyphs via
        // higher bitrate, wider burst headroom, and a higher Quality hint.
        var optionalProperties: [(CFString, AnyObject)] = [
            (kVTCompressionPropertyKey_MaximumRealTimeFrameRate, NSNumber(value: frameRate)),
            (kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality, kCFBooleanTrue),
            (kVTCompressionPropertyKey_DataRateLimits,
             [NSNumber(value: burstBytes), NSNumber(value: burstWindowSec)] as CFArray),
            (kVTCompressionPropertyKey_MaxFrameDelayCount, NSNumber(value: 0)),
            (kVTCompressionPropertyKey_MaxKeyFrameInterval,
             NSNumber(value: maxKeyFrameIntervalFrames)),
            (kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration,
             NSNumber(value: 600.0)),
        ]
        if qualityPreset == .textSharp {
            optionalProperties.append((kVTCompressionPropertyKey_Quality, NSNumber(value: 0.85)))
        }
        let hardwareRequiredSpec: [String: Any] = [
            kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder as String: true,
        ]
        let hardwarePreferredSpec: [String: Any] = [
            kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder as String: true,
        ]
        let sourceAttributes: [String: Any] = [
            kCVPixelBufferPixelFormatTypeKey as String:
                NSNumber(value: kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
            kCVPixelBufferIOSurfacePropertiesKey as String: [:] as [String: Any],
        ]

        var created: VTCompressionSession?
        callbackContext.encoder = self
        let retained = Unmanaged.passRetained(callbackContext)
        var status = VTCompressionSessionCreate(
            allocator: kCFAllocatorDefault,
            width: Int32(width),
            height: Int32(height),
            codecType: codecType,
            encoderSpecification: hardwareRequiredSpec as CFDictionary,
            imageBufferAttributes: sourceAttributes as CFDictionary,
            compressedDataAllocator: kCFAllocatorDefault,
            outputCallback: deskMateCompressionCallback,
            refcon: retained.toOpaque(),
            compressionSessionOut: &created
        )
        if status != noErr || created == nil {
            let hwStatus = status
            created = nil
            // Older Intel Macs without hardware HEVC (or restricted GPUs) fail
            // RequireHardwareAcceleratedVideoEncoder; fall back to preferring hardware
            // with software encoding allowed.
            status = VTCompressionSessionCreate(
                allocator: kCFAllocatorDefault,
                width: Int32(width),
                height: Int32(height),
                codecType: codecType,
                encoderSpecification: hardwarePreferredSpec as CFDictionary,
                imageBufferAttributes: sourceAttributes as CFDictionary,
                compressedDataAllocator: kCFAllocatorDefault,
                outputCallback: deskMateCompressionCallback,
                refcon: retained.toOpaque(),
                compressionSessionOut: &created
            )
            if status == noErr && created != nil {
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
                throw EncoderError.sessionProperty(key: key, status: propertyStatus)
            }
        }

        for (key, value) in optionalProperties {
            _ = VTSessionSetProperty(created, key: key, value: value)
        }

        let prepareStatus = VTCompressionSessionPrepareToEncodeFrames(created)
        guard prepareStatus == noErr else {
            VTCompressionSessionInvalidate(created)
            callbackContext.stopAndWait()
            callbackContext.encoder = nil
            releaseCallbackContext()
            throw EncoderError.sessionPreparation(prepareStatus)
        }
        session = created
    }

    private func releaseCallbackContext() {
        retainedCallbackContext?.release()
        retainedCallbackContext = nil
    }

    private func extractParameterSets(from formatDescription: CMFormatDescription) throws -> [Data] {
        var count = 0
        var headerLength: Int32 = 4
        var sets: [Data] = []
        if codec == "hevc" {
            var status = CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(
                formatDescription,
                parameterSetIndex: 0,
                parameterSetPointerOut: nil,
                parameterSetSizeOut: nil,
                parameterSetCountOut: &count,
                nalUnitHeaderLengthOut: &headerLength
            )
            guard status == noErr, count > 0 else {
                throw EncoderError.invalidSample("HEVC parameter set enumeration failed")
            }
            for index in 0..<count {
                var pointer: UnsafePointer<UInt8>?
                var size = 0
                status = CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(
                    formatDescription,
                    parameterSetIndex: index,
                    parameterSetPointerOut: &pointer,
                    parameterSetSizeOut: &size,
                    parameterSetCountOut: &count,
                    nalUnitHeaderLengthOut: &headerLength
                )
                guard status == noErr, let pointer, size > 0 else {
                    throw EncoderError.invalidSample("HEVC parameter set \(index) unavailable")
                }
                sets.append(Data(bytes: pointer, count: size))
            }
        } else {
            var status = CMVideoFormatDescriptionGetH264ParameterSetAtIndex(
                formatDescription,
                parameterSetIndex: 0,
                parameterSetPointerOut: nil,
                parameterSetSizeOut: nil,
                parameterSetCountOut: &count,
                nalUnitHeaderLengthOut: &headerLength
            )
            guard status == noErr, count > 0 else {
                throw EncoderError.invalidSample("H.264 parameter set enumeration failed")
            }
            for index in 0..<count {
                var pointer: UnsafePointer<UInt8>?
                var size = 0
                status = CMVideoFormatDescriptionGetH264ParameterSetAtIndex(
                    formatDescription,
                    parameterSetIndex: index,
                    parameterSetPointerOut: &pointer,
                    parameterSetSizeOut: &size,
                    parameterSetCountOut: &count,
                    nalUnitHeaderLengthOut: &headerLength
                )
                guard status == noErr, let pointer, size > 0 else {
                    throw EncoderError.invalidSample("H.264 parameter set \(index) unavailable")
                }
                sets.append(Data(bytes: pointer, count: size))
            }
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
