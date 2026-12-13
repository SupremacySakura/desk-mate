import CoreMedia
import CoreVideo
import Foundation

struct PacedIdleFrame {
    let pixelBuffer: CVPixelBuffer
    let presentationTime: CMTime
    let duration: CMTime
}

/// Maintains 60 FPS (or target FPS when < 60 Hz) idle frame pacing on `captureQueue`
/// using Copy-on-Idle bi-planar YUV (NV12 `420v` / P010 `x420`) snapshots and strictly
/// monotonic presentation timestamps.
final class IdleFramePacer {
    let targetFrameRate: Double
    let idleFps: Double
    let idleIntervalSeconds: Double
    let idleGraceSeconds: Double

    private var pendingLivePixelBuffer: CVPixelBuffer?
    private var idleSnapshotPixelBuffer: CVPixelBuffer?
    private var lastSubmittedPTS: CMTime = .invalid
    private var nextIdleDueTime: Double = 0
    private var inIdlePhase = false
    private var lastForcedKeyframeID: UInt32 = 0
    private var lastForcedKeyframeTime: Double = 0
    private(set) var copyCount = 0

    static func computeIdleFps(for targetFrameRate: Double) -> Double {
        let sanitized = targetFrameRate.isFinite ? targetFrameRate : 60.0
        return min(60.0, max(1.0, sanitized))
    }

    init(targetFrameRate: Double) {
        self.targetFrameRate = targetFrameRate
        let resolvedIdleFps = Self.computeIdleFps(for: targetFrameRate)
        self.idleFps = resolvedIdleFps
        self.idleIntervalSeconds = 1.0 / resolvedIdleFps
        self.idleGraceSeconds = 1.25 / resolvedIdleFps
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

    /// Records a newly captured ScreenCaptureKit frame and returns a strictly monotonic PTS.
    /// Keeps at most 1 live `CVPixelBuffer` reference with zero copy during active motion.
    func recordLiveFrame(
        pixelBuffer: CVPixelBuffer,
        presentationTime: CMTime,
        now: Double
    ) -> CMTime {
        pendingLivePixelBuffer = pixelBuffer
        idleSnapshotPixelBuffer = nil
        inIdlePhase = false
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
            // Align with CapturePipeline's 1 ms timer leeway so minor GCD jitter
            // never skips an idle pacing slot.
            let earlyTolerance = min(0.002, idleIntervalSeconds * 0.15)
            guard now + earlyTolerance >= nextIdleDueTime else {
                return nil
            }
        }

        let snapshot: CVPixelBuffer
        if let existing = idleSnapshotPixelBuffer {
            snapshot = existing
        } else if let live = pendingLivePixelBuffer {
            guard let copied = Self.copyBiPlanarYUVPixelBuffer(live) else {
                // Release the live buffer and advance nextIdleDueTime so an
                // uncopyable/unsupported frame never triggers a 16.7 ms retry loop.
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
        } else if now - nextIdleDueTime > idleIntervalSeconds {
            nextIdleDueTime = now + idleIntervalSeconds
        } else {
            nextIdleDueTime += idleIntervalSeconds
        }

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

    /// Invalidates cached pixel buffers (e.g. on color profile switch) while preserving
    /// monotonic PTS continuity until the next live frame arrives.
    func invalidateCachedFrames() {
        pendingLivePixelBuffer = nil
        idleSnapshotPixelBuffer = nil
        inIdlePhase = false
        nextIdleDueTime = 0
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
