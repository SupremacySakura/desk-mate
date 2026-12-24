import CoreMedia
import CoreVideo
import Foundation

/// Policy controlling idle frame pacing when ScreenCaptureKit delivers no new frames.
enum IdleFrameRatePolicy: Equatable, Hashable, Sendable {
    static let minFixedFps = 1
    static let maxFixedFps = 120
    static let defaultPolicy: IdleFrameRatePolicy = .fixed(60)
    static let presetValues: [Int] = [30, 60, 90, 120]
    static let userDefaultsKey = "idleFrameRatePolicy"

    /// Disable idle pacing (0 FPS); rely strictly on ScreenCaptureKit on-demand frames.
    case off
    /// Pace idle frames up to a fixed integer FPS cap (clamped to `1...120`, capped at target refresh rate).
    case fixed(Int)
    /// Match the active secondary display's target refresh rate (e.g. 60 / 90 / 120 Hz).
    case matchTarget

    static func fixedClamped(_ fps: Int) -> IdleFrameRatePolicy {
        if fps <= 0 {
            return .off
        }
        return .fixed(min(maxFixedFps, max(minFixedFps, fps)))
    }

    var normalized: IdleFrameRatePolicy {
        switch self {
        case .off:
            return .off
        case .matchTarget:
            return .matchTarget
        case .fixed(let fps):
            return Self.fixedClamped(fps)
        }
    }

    var isCustomFixed: Bool {
        if case .fixed(let fps) = normalized {
            return !Self.presetValues.contains(fps)
        }
        return false
    }

    var fixedFpsValue: Int? {
        if case .fixed(let fps) = normalized {
            return fps
        }
        return nil
    }

    func resolvedIdleFps(for targetFrameRate: Double) -> Double {
        let sanitized = targetFrameRate.isFinite ? targetFrameRate : 60.0
        let targetFloor = max(1.0, sanitized)
        switch normalized {
        case .off:
            return 0.0
        case .matchTarget:
            return targetFloor
        case .fixed(let limit):
            return min(Double(limit), targetFloor)
        }
    }

    var storageValue: String {
        switch normalized {
        case .off:
            return "off"
        case .matchTarget:
            return "match_target"
        case .fixed(let fps):
            return "fixed:\(fps)"
        }
    }

    init?(storageValue: String) {
        let trimmed = storageValue.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        switch trimmed {
        case "off", "0":
            self = .off
        case "match_target", "match":
            self = .matchTarget
        default:
            guard trimmed.hasPrefix("fixed:") else { return nil }
            let numText = String(trimmed.dropFirst("fixed:".count))
            guard let parsed = Int(numText), parsed >= 0 else { return nil }
            self = Self.fixedClamped(parsed)
        }
    }

    static func load(
        from defaults: UserDefaults = .standard,
        key: String = userDefaultsKey
    ) -> IdleFrameRatePolicy {
        guard let raw = defaults.string(forKey: key),
              let parsed = IdleFrameRatePolicy(storageValue: raw) else {
            return defaultPolicy
        }
        return parsed
    }

    func save(
        to defaults: UserDefaults = .standard,
        key: String = userDefaultsKey
    ) {
        defaults.set(normalized.storageValue, forKey: key)
    }

    var badgeLabel: String {
        switch normalized {
        case .off:
            return "关闭"
        case .matchTarget:
            return "跟随副屏刷新率"
        case .fixed(let fps):
            if Self.presetValues.contains(fps) {
                return "\(fps) FPS"
            }
            return "自定义 · \(fps) FPS"
        }
    }

    var diagnosticDescription: String {
        switch normalized {
        case .off:
            return "关闭 (0 FPS)"
        case .matchTarget:
            return "跟随副屏刷新率"
        case .fixed(let fps):
            if Self.presetValues.contains(fps) {
                return "\(fps) FPS"
            }
            return "自定义 \(fps) FPS"
        }
    }
}

struct PacedIdleFrame {
    let pixelBuffer: CVPixelBuffer
    let presentationTime: CMTime
    let duration: CMTime
}

/// Maintains customizable idle frame pacing (0–120 FPS or match target refresh rate) on
/// `captureQueue` using Copy-on-Idle bi-planar YUV (NV12 `420v` / P010 `x420`) snapshots
/// and strictly monotonic presentation timestamps.
final class IdleFramePacer {
    let targetFrameRate: Double
    private(set) var policy: IdleFrameRatePolicy
    private(set) var idleFps: Double
    private(set) var idleIntervalSeconds: Double
    private(set) var idleGraceSeconds: Double

    private var pendingLivePixelBuffer: CVPixelBuffer?
    private var idleSnapshotPixelBuffer: CVPixelBuffer?
    private var lastSubmittedPTS: CMTime = .invalid
    private var nextIdleDueTime: Double = 0
    private var lastLiveFrameTime: Double = 0
    private var lastIdleEmitTime: Double = 0
    private var inIdlePhase = false
    private var lastForcedKeyframeID: UInt32 = 0
    private var lastForcedKeyframeTime: Double = 0
    private(set) var copyCount = 0

    static func decodeRefreshHz(_ raw: Int32) -> Double {
        guard raw > 0 else { return 0.0 }
        return raw >= 1000 ? Double(raw) / 100.0 : Double(raw)
    }

    static func effectiveFrameRate(
        negotiatedRawHz: Int32,
        explicitFrameRate: Double?,
        fallbackHz: Double,
        sourceDisplayRefreshHz: Double? = nil
    ) -> Double {
        let negotiatedHz = decodeRefreshHz(negotiatedRawHz)
        let desired: Double
        if negotiatedHz > 0 {
            desired = negotiatedHz
        } else if let explicitFrameRate {
            desired = explicitFrameRate
        } else {
            desired = fallbackHz
        }
        if let sourceHz = sourceDisplayRefreshHz,
           sourceHz.isFinite,
           sourceHz > 0,
           desired > sourceHz + 0.5 {
            return sourceHz
        }
        return desired
    }

    static func computeIdleFps(
        for targetFrameRate: Double,
        policy: IdleFrameRatePolicy = .defaultPolicy
    ) -> Double {
        policy.resolvedIdleFps(for: targetFrameRate)
    }

    static func computeIdleGraceSeconds(
        targetFrameRate: Double,
        resolvedIdleFps: Double
    ) -> Double {
        guard resolvedIdleFps > 0 else { return 0.0 }
        let sanitizedTarget = targetFrameRate.isFinite && targetFrameRate > 0 ? targetFrameRate : resolvedIdleFps
        return 1.5 / max(1.0, min(sanitizedTarget, resolvedIdleFps))
    }

    convenience init(targetFrameRate: Double) {
        self.init(targetFrameRate: targetFrameRate, policy: .defaultPolicy)
    }

    init(targetFrameRate: Double, policy: IdleFrameRatePolicy) {
        let normalizedPolicy = policy.normalized
        self.targetFrameRate = targetFrameRate
        self.policy = normalizedPolicy
        let resolvedIdleFps = Self.computeIdleFps(for: targetFrameRate, policy: normalizedPolicy)
        self.idleFps = resolvedIdleFps
        if resolvedIdleFps > 0 {
            self.idleIntervalSeconds = 1.0 / resolvedIdleFps
            self.idleGraceSeconds = Self.computeIdleGraceSeconds(
                targetFrameRate: targetFrameRate,
                resolvedIdleFps: resolvedIdleFps
            )
        } else {
            self.idleIntervalSeconds = 0.0
            self.idleGraceSeconds = 0.0
        }
    }

    var isEnabled: Bool {
        idleFps > 0
    }

    var hasPendingLiveBuffer: Bool {
        pendingLivePixelBuffer != nil
    }

    var hasIdleSnapshot: Bool {
        idleSnapshotPixelBuffer != nil
    }

    var currentLastSubmittedPTS: CMTime {
        lastSubmittedPTS
    }

    /// Hot-updates the idle pacing policy while preserving monotonic PTS continuity.
    func updatePolicy(
        _ newPolicy: IdleFrameRatePolicy,
        now: Double = ProcessInfo.processInfo.systemUptime
    ) {
        let normalizedPolicy = newPolicy.normalized
        let wasEnabled = isEnabled
        let resolvedIdleFps = Self.computeIdleFps(for: targetFrameRate, policy: normalizedPolicy)
        self.policy = normalizedPolicy
        self.idleFps = resolvedIdleFps

        guard resolvedIdleFps > 0 else {
            self.idleIntervalSeconds = 0.0
            self.idleGraceSeconds = 0.0
            invalidateCachedFrames()
            return
        }

        let newInterval = 1.0 / resolvedIdleFps
        let newGrace = Self.computeIdleGraceSeconds(
            targetFrameRate: targetFrameRate,
            resolvedIdleFps: resolvedIdleFps
        )
        self.idleIntervalSeconds = newInterval
        self.idleGraceSeconds = newGrace

        guard wasEnabled else {
            // Re-enabling from off: buffers were cleared while disabled; pacing resumes
            // cleanly as soon as the next live frame arrives.
            return
        }

        if inIdlePhase {
            if lastIdleEmitTime > 0 {
                nextIdleDueTime = max(now, lastIdleEmitTime + newInterval)
            } else {
                nextIdleDueTime = now + newInterval
            }
        } else if pendingLivePixelBuffer != nil && nextIdleDueTime > 0 {
            if lastLiveFrameTime > 0 {
                nextIdleDueTime = lastLiveFrameTime + newGrace
            } else {
                nextIdleDueTime = now + newGrace
            }
        }
    }

    /// Records a newly captured ScreenCaptureKit frame and returns a strictly monotonic PTS.
    /// Keeps at most 1 live `CVPixelBuffer` reference with zero copy during active motion;
    /// when idle pacing is disabled, releases/avoids retaining any `SCStream` buffer.
    func recordLiveFrame(
        pixelBuffer: CVPixelBuffer,
        presentationTime: CMTime,
        now: Double
    ) -> CMTime {
        guard isEnabled else {
            pendingLivePixelBuffer = nil
            idleSnapshotPixelBuffer = nil
            inIdlePhase = false
            nextIdleDueTime = 0
            lastLiveFrameTime = 0
            lastIdleEmitTime = 0
            return clampMonotonicPTS(presentationTime)
        }
        pendingLivePixelBuffer = pixelBuffer
        idleSnapshotPixelBuffer = nil
        inIdlePhase = false
        lastLiveFrameTime = now
        lastIdleEmitTime = 0
        nextIdleDueTime = now + idleGraceSeconds
        return clampMonotonicPTS(presentationTime)
    }

    /// Evaluates whether an idle frame should be emitted at `now` and returns a read-only
    /// Copy-on-Idle bi-planar YUV (NV12/P010) snapshot with strictly monotonic PTS and
    /// nominal idle duration.
    func nextIdleFrame(
        now: Double,
        hostTime: CMTime = CMClockGetTime(CMClockGetHostTimeClock())
    ) -> PacedIdleFrame? {
        guard isEnabled else {
            return nil
        }
        guard idleSnapshotPixelBuffer != nil || pendingLivePixelBuffer != nil else {
            return nil
        }
        guard nextIdleDueTime > 0 else {
            return nil
        }

        if !inIdlePhase {
            guard now >= nextIdleDueTime else {
                return nil
            }
        } else {
            // Absorb realistic GCD timer jitter without skipping a pacing slot,
            // while preventing back-to-back double-fires after a late tick.
            let earlyTolerance = min(0.0025, idleIntervalSeconds * 0.25)
            guard now + earlyTolerance >= nextIdleDueTime else {
                return nil
            }
            if lastIdleEmitTime > 0 && now >= lastIdleEmitTime &&
                (now - lastIdleEmitTime) < idleIntervalSeconds * 0.5 {
                return nil
            }
        }

        let snapshot: CVPixelBuffer
        if let existing = idleSnapshotPixelBuffer {
            snapshot = existing
        } else if let live = pendingLivePixelBuffer {
            guard let copied = Self.copyBiPlanarYUVPixelBuffer(live) else {
                // Release the live buffer and advance nextIdleDueTime so an
                // uncopyable/unsupported frame never triggers a retry spin-loop.
                pendingLivePixelBuffer = nil
                nextIdleDueTime = now + idleIntervalSeconds
                return nil
            }
            idleSnapshotPixelBuffer = copied
            pendingLivePixelBuffer = nil
            copyCount += 1
            snapshot = copied
        } else {
            return nil
        }

        if !inIdlePhase {
            inIdlePhase = true
            nextIdleDueTime = now + idleIntervalSeconds
        } else {
            let behind = now - nextIdleDueTime
            if behind >= idleIntervalSeconds {
                // Stay phase-locked to the repeating cadence grid so a single
                // late tick never skips the following on-time slot.
                let skippedSlots = floor(behind / idleIntervalSeconds)
                nextIdleDueTime += (skippedSlots + 1.0) * idleIntervalSeconds
            } else {
                nextIdleDueTime += idleIntervalSeconds
            }
        }
        lastIdleEmitTime = now

        let pts = clampMonotonicPTS(hostTime)
        let duration = CMTime(seconds: idleIntervalSeconds, preferredTimescale: 60000)
        return PacedIdleFrame(
            pixelBuffer: snapshot,
            presentationTime: pts,
            duration: duration
        )
    }

    /// Shared IDR keyframe request check used on both live and idle frame paths.
    @discardableResult
    func applyPendingKeyframeRequestIfNeeded(
        now: Double,
        requestIDProvider: (() -> UInt32)?,
        requestKeyframe: () -> Void
    ) -> Bool {
        guard let requestIDProvider else { return false }
        let requestID = requestIDProvider()
        if requestID == 0 {
            lastForcedKeyframeID = 0
            lastForcedKeyframeTime = 0
            return false
        }
        if requestID != lastForcedKeyframeID || (now - lastForcedKeyframeTime) >= 0.12 {
            lastForcedKeyframeID = requestID
            lastForcedKeyframeTime = now
            requestKeyframe()
            return true
        }
        return false
    }

    /// Invalidates cached pixel buffers (e.g. on color profile switch or disabling idle pacing)
    /// while preserving monotonic PTS continuity until the next live frame arrives.
    func invalidateCachedFrames() {
        pendingLivePixelBuffer = nil
        idleSnapshotPixelBuffer = nil
        inIdlePhase = false
        nextIdleDueTime = 0
        lastLiveFrameTime = 0
        lastIdleEmitTime = 0
    }

    /// Full reset on pipeline stop or stream failure.
    func reset() {
        invalidateCachedFrames()
        lastSubmittedPTS = .invalid
        lastForcedKeyframeID = 0
        lastForcedKeyframeTime = 0
    }

    private func clampMonotonicPTS(_ candidate: CMTime) -> CMTime {
        let oneMillisecond = CMTime(value: 1, timescale: 1000)
        let resolved: CMTime
        if !candidate.isValid || candidate.isIndefinite {
            if lastSubmittedPTS.isValid {
                resolved = CMTimeAdd(lastSubmittedPTS, oneMillisecond)
            } else {
                resolved = CMClockGetTime(CMClockGetHostTimeClock())
            }
        } else if lastSubmittedPTS.isValid && CMTimeCompare(candidate, lastSubmittedPTS) <= 0 {
            resolved = CMTimeAdd(lastSubmittedPTS, oneMillisecond)
        } else {
            resolved = candidate
        }
        lastSubmittedPTS = resolved
        return resolved
    }

    /// Compatibility wrapper for NV12 (`420v`) deep copy.
    static func copyNV12PixelBuffer(_ source: CVPixelBuffer) -> CVPixelBuffer? {
        guard CVPixelBufferGetPixelFormatType(source) == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange else {
            return nil
        }
        return copyBiPlanarYUVPixelBuffer(source)
    }

    /// Deep-copies an NV12 (`420v`, 8-bit) or P010 (`x420`, 10-bit) pixel buffer into an
    /// independent IOSurface-backed `CVPixelBuffer`, respecting each plane's `bytesPerRow`
    /// and propagating all color/HDR attachments (including BT.2020 / PQ).
    static func copyBiPlanarYUVPixelBuffer(_ source: CVPixelBuffer) -> CVPixelBuffer? {
        let width = CVPixelBufferGetWidth(source)
        let height = CVPixelBufferGetHeight(source)
        guard width > 0, height > 0 else { return nil }
        guard CVPixelBufferIsPlanar(source), CVPixelBufferGetPlaneCount(source) == 2 else {
            return nil
        }

        let pixelFormat = CVPixelBufferGetPixelFormatType(source)
        let plane0BytesPerPixel: Int
        let plane1BytesPerPixel: Int
        switch pixelFormat {
        case kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange:
            plane0BytesPerPixel = 1
            plane1BytesPerPixel = 2
        case kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange:
            plane0BytesPerPixel = 2
            plane1BytesPerPixel = 4
        default:
            return nil
        }

        let ioSurfaceAttributes: [String: Any] = [
            kCVPixelBufferIOSurfacePropertiesKey as String: [:] as [String: Any],
        ]
        var destination: CVPixelBuffer?
        var createStatus = CVPixelBufferCreate(
            kCFAllocatorDefault,
            width,
            height,
            pixelFormat,
            ioSurfaceAttributes as CFDictionary,
            &destination
        )
        if createStatus != kCVReturnSuccess || destination == nil {
            destination = nil
            createStatus = CVPixelBufferCreate(
                kCFAllocatorDefault,
                width,
                height,
                pixelFormat,
                nil,
                &destination
            )
        }
        guard createStatus == kCVReturnSuccess, let dst = destination else {
            return nil
        }

        let srcLockStatus = CVPixelBufferLockBaseAddress(source, .readOnly)
        guard srcLockStatus == kCVReturnSuccess else { return nil }
        defer { CVPixelBufferUnlockBaseAddress(source, .readOnly) }

        let dstLockStatus = CVPixelBufferLockBaseAddress(dst, [])
        guard dstLockStatus == kCVReturnSuccess else { return nil }
        defer { CVPixelBufferUnlockBaseAddress(dst, []) }

        for plane in 0..<2 {
            guard let srcBase = CVPixelBufferGetBaseAddressOfPlane(source, plane),
                  let dstBase = CVPixelBufferGetBaseAddressOfPlane(dst, plane) else {
                return nil
            }
            let srcBPR = CVPixelBufferGetBytesPerRowOfPlane(source, plane)
            let dstBPR = CVPixelBufferGetBytesPerRowOfPlane(dst, plane)
            let srcHeight = CVPixelBufferGetHeightOfPlane(source, plane)
            let dstHeight = CVPixelBufferGetHeightOfPlane(dst, plane)
            let planeHeight = min(srcHeight, dstHeight)
            let planeWidth = min(
                CVPixelBufferGetWidthOfPlane(source, plane),
                CVPixelBufferGetWidthOfPlane(dst, plane)
            )
            let bytesPerPixel = (plane == 0) ? plane0BytesPerPixel : plane1BytesPerPixel
            let copyBytes = min(planeWidth * bytesPerPixel, min(srcBPR, dstBPR))
            guard copyBytes > 0, planeHeight > 0 else { return nil }

            for row in 0..<planeHeight {
                memcpy(
                    dstBase.advanced(by: row * dstBPR),
                    srcBase.advanced(by: row * srcBPR),
                    copyBytes
                )
            }
        }

        CVBufferPropagateAttachments(source, dst)
        return dst
    }
}
