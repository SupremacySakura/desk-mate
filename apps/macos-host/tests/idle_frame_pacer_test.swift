import CoreMedia
import CoreVideo
import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    if !condition() {
        FileHandle.standardError.write(Data("FAIL: \(message)\n".utf8))
        exit(1)
    }
}

private func makeNV12Buffer(
    width: Int,
    height: Int,
    yBytesPerRow: Int,
    uvBytesPerRow: Int,
    primaries: CFString,
    seed: UInt8
) -> (pixelBuffer: CVPixelBuffer, backingY: UnsafeMutablePointer<UInt8>, backingUV: UnsafeMutablePointer<UInt8>) {
    let uvHeight = (height + 1) / 2
    let ySize = yBytesPerRow * height
    let uvSize = uvBytesPerRow * uvHeight
    let backingY = UnsafeMutablePointer<UInt8>.allocate(capacity: ySize)
    let backingUV = UnsafeMutablePointer<UInt8>.allocate(capacity: uvSize)

    // Fill padding with sentinel bytes first, then fill active pixels with deterministic patterns.
    backingY.initialize(repeating: 0xEE, count: ySize)
    backingUV.initialize(repeating: 0xDD, count: uvSize)

    for row in 0..<height {
        for col in 0..<width {
            backingY[row * yBytesPerRow + col] = UInt8((Int(seed) + row * 13 + col * 3) & 0xFF)
        }
    }
    let uvWidth = (width + 1) / 2
    for row in 0..<uvHeight {
        for col in 0..<uvWidth {
            let offset = row * uvBytesPerRow + col * 2
            backingUV[offset] = UInt8((Int(seed) + 50 + row * 7 + col * 5) & 0xFF)
            backingUV[offset + 1] = UInt8((Int(seed) + 120 + row * 11 + col * 2) & 0xFF)
        }
    }

    var planeBaseAddresses: [UnsafeMutableRawPointer?] = [
        UnsafeMutableRawPointer(backingY),
        UnsafeMutableRawPointer(backingUV),
    ]
    var planeWidths: [Int] = [width, uvWidth]
    var planeHeights: [Int] = [height, uvHeight]
    var planeBytesPerRow: [Int] = [yBytesPerRow, uvBytesPerRow]

    var pixelBuffer: CVPixelBuffer?
    let status = planeBaseAddresses.withUnsafeMutableBufferPointer { basePtr in
        planeWidths.withUnsafeMutableBufferPointer { widthPtr in
            planeHeights.withUnsafeMutableBufferPointer { heightPtr in
                planeBytesPerRow.withUnsafeMutableBufferPointer { bprPtr in
                    CVPixelBufferCreateWithPlanarBytes(
                        kCFAllocatorDefault,
                        width,
                        height,
                        kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
                        nil,
                        0,
                        2,
                        basePtr.baseAddress!,
                        widthPtr.baseAddress!,
                        heightPtr.baseAddress!,
                        bprPtr.baseAddress!,
                        nil,
                        nil,
                        nil,
                        &pixelBuffer
                    )
                }
            }
        }
    }
    expect(status == kCVReturnSuccess && pixelBuffer != nil, "CVPixelBufferCreateWithPlanarBytes failed with status \(status)")
    let buffer = pixelBuffer!
    CVBufferSetAttachment(buffer, kCVImageBufferColorPrimariesKey, primaries, .shouldPropagate)
    CVBufferSetAttachment(
        buffer,
        kCVImageBufferTransferFunctionKey,
        kCVImageBufferTransferFunction_ITU_R_709_2,
        .shouldPropagate
    )
    CVBufferSetAttachment(
        buffer,
        kCVImageBufferYCbCrMatrixKey,
        kCVImageBufferYCbCrMatrix_ITU_R_709_2,
        .shouldPropagate
    )
    return (buffer, backingY, backingUV)
}

private func testIdleFpsPolicy() {
    expect(IdleFramePacer(targetFrameRate: 120.0).idleFps == 60.0, "120 Hz must pace idle at 60 Hz")
    expect(IdleFramePacer(targetFrameRate: 90.0).idleFps == 60.0, "90 Hz must pace idle at 60 Hz")
    expect(IdleFramePacer(targetFrameRate: 60.0).idleFps == 60.0, "60 Hz must pace idle at 60 Hz")
    expect(IdleFramePacer(targetFrameRate: 30.0).idleFps == 30.0, "30 Hz must pace idle at 30 Hz")
    expect(IdleFramePacer(targetFrameRate: 0.0).idleFps == 1.0, "0 Hz must clamp idle floor to 1 Hz")
    print("PASS idle FPS policy (120/90/60/30 Hz)")
}

private func testActiveDebounceAndIdleCadence() {
    let pacer = IdleFramePacer(targetFrameRate: 60.0)
    let src = makeNV12Buffer(
        width: 16,
        height: 10,
        yBytesPerRow: 32,
        uvBytesPerRow: 32,
        primaries: kCVImageBufferColorPrimaries_ITU_R_709_2,
        seed: 7
    )
    defer {
        src.backingY.deallocate()
        src.backingUV.deallocate()
    }

    // No frame recorded yet -> must skip.
    expect(pacer.nextIdleFrame(now: 1.0, hostTime: CMTime(seconds: 1.0, preferredTimescale: 1000)) == nil,
           "Must not emit idle frame before first live frame")

    // Active 60 Hz stream with slight VSYNC jitter (16-19ms < 25ms grace): zero idle frames, zero copies.
    var t = 10.0
    for index in 0..<5 {
        _ = pacer.recordLiveFrame(
            pixelBuffer: src.pixelBuffer,
            presentationTime: CMTime(seconds: t, preferredTimescale: 60000),
            now: t
        )
        let probeNow = t + (index % 2 == 0 ? 0.016 : 0.019)
        let idle = pacer.nextIdleFrame(now: probeNow, hostTime: CMTime(seconds: probeNow, preferredTimescale: 60000))
        expect(idle == nil, "Active stream within grace period must not trigger idle frame")
        t += 0.01667
    }
    expect(pacer.copyCount == 0, "Active motion must perform zero pixel buffer copies")

    // Exceed grace period (>= 1.5 / 60 = 0.025s) -> first idle frame emitted.
    let lastLiveTime = t - 0.01667
    let tooEarly = lastLiveTime + pacer.idleGraceSeconds - 0.001
    expect(pacer.nextIdleFrame(now: tooEarly, hostTime: CMTime(seconds: tooEarly, preferredTimescale: 60000)) == nil,
           "Tick just before grace expiry must not fire")

    let firstIdleTime = lastLiveTime + pacer.idleGraceSeconds + 0.0005
    let first = pacer.nextIdleFrame(now: firstIdleTime, hostTime: CMTime(seconds: firstIdleTime, preferredTimescale: 60000))
    expect(first != nil, "First idle frame must fire once grace period elapses")
    expect(abs(CMTimeGetSeconds(first!.duration) - (1.0 / 60.0)) < 0.0001,
           "Idle frame duration must match 1 / idleFps")

    // Subsequent idle pacing at 1 / idleFps.
    let midInterval = firstIdleTime + 0.008
    expect(pacer.nextIdleFrame(now: midInterval, hostTime: CMTime(seconds: midInterval, preferredTimescale: 60000)) == nil,
           "Mid-interval tick must not double-fire")

    let secondIdleTime = firstIdleTime + pacer.idleIntervalSeconds
    let second = pacer.nextIdleFrame(now: secondIdleTime, hostTime: CMTime(seconds: secondIdleTime, preferredTimescale: 60000))
    expect(second != nil, "Second idle frame must fire at 1 / idleFps")

    let thirdIdleTime = secondIdleTime + pacer.idleIntervalSeconds
    let third = pacer.nextIdleFrame(now: thirdIdleTime, hostTime: CMTime(seconds: thirdIdleTime, preferredTimescale: 60000))
    expect(third != nil, "Third idle frame must fire steadily at 1 / idleFps")
    print("PASS active debounce and 60 Hz idle cadence")
}

private func verifyCopyOnIdle(primaries: CFString, label: String) {
    let width = 18
    let height = 10
    let yStride = 64
    let uvStride = 64
    let seed: UInt8 = primaries == kCVImageBufferColorPrimaries_P3_D65 ? 31 : 73

    let src = makeNV12Buffer(
        width: width,
        height: height,
        yBytesPerRow: yStride,
        uvBytesPerRow: uvStride,
        primaries: primaries,
        seed: seed
    )
    defer {
        src.backingY.deallocate()
        src.backingUV.deallocate()
    }

    let pacer = IdleFramePacer(targetFrameRate: 120.0)
    _ = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(seconds: 20.0, preferredTimescale: 60000),
        now: 20.0
    )
    expect(pacer.hasPendingLiveBuffer, "\(label): live frame must be retained in pending slot")
    expect(!pacer.hasIdleSnapshot, "\(label): snapshot must not be allocated before idle")
    expect(pacer.copyCount == 0, "\(label): zero copy during live capture")

    let firstTime = 20.0 + pacer.idleGraceSeconds + 0.001
    guard let first = pacer.nextIdleFrame(now: firstTime, hostTime: CMTime(seconds: firstTime, preferredTimescale: 60000)) else {
        expect(false, "\(label): expected first idle frame")
        return
    }
    expect(!pacer.hasPendingLiveBuffer, "\(label): pending SCStream buffer must be released immediately after Copy-on-Idle")
    expect(pacer.hasIdleSnapshot, "\(label): idle snapshot must be cached")
    expect(pacer.copyCount == 1, "\(label): exactly one deep copy on entering idle")
    expect(first.pixelBuffer !== src.pixelBuffer, "\(label): snapshot must be a distinct CVPixelBuffer")
    var probeIOSurface: CVPixelBuffer?
    let ioSurfaceAttrs: [String: Any] = [kCVPixelBufferIOSurfacePropertiesKey as String: [:] as [String: Any]]
    if CVPixelBufferCreate(
        kCFAllocatorDefault,
        16,
        16,
        kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
        ioSurfaceAttrs as CFDictionary,
        &probeIOSurface
    ) == kCVReturnSuccess && probeIOSurface != nil {
        expect(CVPixelBufferGetIOSurface(first.pixelBuffer) != nil, "\(label): snapshot must be IOSurface-backed when IOSurface is available")
    }
    expect(CVPixelBufferGetWidth(first.pixelBuffer) == width && CVPixelBufferGetHeight(first.pixelBuffer) == height,
           "\(label): snapshot dimensions must match source")

    // Mutate source buffer memory in-place to prove snapshot independence.
    let uvHeight = (height + 1) / 2
    src.backingY.initialize(repeating: 0x00, count: yStride * height)
    src.backingUV.initialize(repeating: 0xFF, count: uvStride * uvHeight)

    // Verify snapshot Y and UV bytes still match original pattern row by row.
    expect(CVPixelBufferLockBaseAddress(first.pixelBuffer, .readOnly) == kCVReturnSuccess,
           "\(label): lock snapshot failed")
    defer { CVPixelBufferUnlockBaseAddress(first.pixelBuffer, .readOnly) }

    let snapY = CVPixelBufferGetBaseAddressOfPlane(first.pixelBuffer, 0)!.assumingMemoryBound(to: UInt8.self)
    let snapYBPR = CVPixelBufferGetBytesPerRowOfPlane(first.pixelBuffer, 0)
    for row in 0..<height {
        for col in 0..<width {
            let expected = UInt8((Int(seed) + row * 13 + col * 3) & 0xFF)
            let actual = snapY[row * snapYBPR + col]
            expect(actual == expected, "\(label): Y mismatch at (\(col),\(row)): got \(actual), expected \(expected)")
        }
    }

    let snapUV = CVPixelBufferGetBaseAddressOfPlane(first.pixelBuffer, 1)!.assumingMemoryBound(to: UInt8.self)
    let snapUVBPR = CVPixelBufferGetBytesPerRowOfPlane(first.pixelBuffer, 1)
    let uvWidth = (width + 1) / 2
    for row in 0..<uvHeight {
        for col in 0..<uvWidth {
            let offset = row * snapUVBPR + col * 2
            let expectedU = UInt8((Int(seed) + 50 + row * 7 + col * 5) & 0xFF)
            let expectedV = UInt8((Int(seed) + 120 + row * 11 + col * 2) & 0xFF)
            expect(snapUV[offset] == expectedU && snapUV[offset + 1] == expectedV,
                   "\(label): UV mismatch at (\(col),\(row))")
        }
    }

    // Verify propagated color attachments.
    let gotPrimaries = CVBufferCopyAttachment(first.pixelBuffer, kCVImageBufferColorPrimariesKey, nil)
    let gotTransfer = CVBufferCopyAttachment(first.pixelBuffer, kCVImageBufferTransferFunctionKey, nil)
    let gotMatrix = CVBufferCopyAttachment(first.pixelBuffer, kCVImageBufferYCbCrMatrixKey, nil)
    expect(CFEqual(gotPrimaries, primaries), "\(label): ColorPrimaries attachment not propagated")
    expect(CFEqual(gotTransfer, kCVImageBufferTransferFunction_ITU_R_709_2), "\(label): TransferFunction attachment not propagated")
    expect(CFEqual(gotMatrix, kCVImageBufferYCbCrMatrix_ITU_R_709_2), "\(label): YCbCrMatrix attachment not propagated")

    // Second idle tick must reuse the exact same read-only snapshot instance with zero extra copies.
    let secondTime = firstTime + pacer.idleIntervalSeconds
    guard let second = pacer.nextIdleFrame(now: secondTime, hostTime: CMTime(seconds: secondTime, preferredTimescale: 60000)) else {
        expect(false, "\(label): expected second idle frame")
        return
    }
    expect(second.pixelBuffer === first.pixelBuffer, "\(label): subsequent idle frames must reuse identical snapshot pointer")
    expect(pacer.copyCount == 1, "\(label): subsequent idle frames must perform zero additional copies")
}

private func testCopyOnIdleNV12DeepCopy() {
    verifyCopyOnIdle(primaries: kCVImageBufferColorPrimaries_P3_D65, label: "DisplayP3")
    verifyCopyOnIdle(primaries: kCVImageBufferColorPrimaries_ITU_R_709_2, label: "BT709")
    print("PASS Copy-on-Idle NV12 deep copy with non-compact stride and P3/BT.709 attachments")
}

private func testMonotonicPTSAndLiveFrameProtection() {
    let pacer = IdleFramePacer(targetFrameRate: 60.0)
    let src = makeNV12Buffer(
        width: 16,
        height: 16,
        yBytesPerRow: 32,
        uvBytesPerRow: 32,
        primaries: kCVImageBufferColorPrimaries_ITU_R_709_2,
        seed: 19
    )
    defer {
        src.backingY.deallocate()
        src.backingUV.deallocate()
    }

    let pts0 = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(value: 10_000, timescale: 1000),
        now: 10.0
    )
    expect(CMTimeCompare(pts0, CMTime(value: 10_000, timescale: 1000)) == 0, "Initial live PTS should pass through")

    // First idle frame with host time advancing normally.
    let t1 = 10.0 + pacer.idleGraceSeconds + 0.001
    let idle1 = pacer.nextIdleFrame(now: t1, hostTime: CMTime(value: 10_022, timescale: 1000))
    expect(idle1 != nil, "Expected first idle frame")
    expect(CMTimeCompare(idle1!.presentationTime, pts0) > 0, "First idle PTS must exceed live PTS")

    // Second idle frame with stale/equal host time -> must clamp upward by +1ms.
    let t2 = t1 + pacer.idleIntervalSeconds
    let idle2 = pacer.nextIdleFrame(now: t2, hostTime: CMTime(value: 10_020, timescale: 1000))
    expect(idle2 != nil, "Expected second idle frame")
    expect(CMTimeCompare(idle2!.presentationTime, idle1!.presentationTime) > 0,
           "Stale idle hostTime must be clamped strictly above previous PTS")
    expect(CMTimeCompare(idle2!.presentationTime, CMTime(value: 10_023, timescale: 1000)) == 0,
           "Clamped idle PTS must advance by +1ms")

    // Motion resumes: real frame captured 2ms BEFORE the last emitted idle frame -> must clamp +1ms, never drop.
    let resumedPTS = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(value: 10_021, timescale: 1000),
        now: t2 + 0.002
    )
    expect(CMTimeCompare(resumedPTS, idle2!.presentationTime) > 0,
           "Resumed live frame with slightly earlier capture PTS must be clamped upward instead of dropped")
    expect(CMTimeCompare(resumedPTS, CMTime(value: 10_024, timescale: 1000)) == 0,
           "Resumed live frame PTS must clamp to lastSubmittedPTS + 1ms")

    // Next live frame with higher PTS passes through cleanly.
    let nextLivePTS = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(value: 10_040, timescale: 1000),
        now: t2 + 0.018
    )
    expect(CMTimeCompare(nextLivePTS, CMTime(value: 10_040, timescale: 1000)) == 0,
           "Subsequent advancing live PTS should pass through directly")
    print("PASS monotonic PTS clamping and live frame protection")
}

private func testColorProfileInvalidationAndStopReset() {
    let pacer = IdleFramePacer(targetFrameRate: 60.0)
    let src = makeNV12Buffer(
        width: 16,
        height: 16,
        yBytesPerRow: 32,
        uvBytesPerRow: 32,
        primaries: kCVImageBufferColorPrimaries_P3_D65,
        seed: 5
    )
    defer {
        src.backingY.deallocate()
        src.backingUV.deallocate()
    }

    _ = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(value: 5_000, timescale: 1000),
        now: 5.0
    )
    let firstAt = 5.0 + pacer.idleGraceSeconds + 0.005
    let first = pacer.nextIdleFrame(now: firstAt, hostTime: CMTime(seconds: firstAt, preferredTimescale: 1000))
    expect(first != nil, "Expected idle frame before invalidation")

    // Color profile switch invalidates cached frames immediately.
    pacer.invalidateCachedFrames()
    expect(!pacer.hasPendingLiveBuffer && !pacer.hasIdleSnapshot,
           "invalidateCachedFrames must clear both pending and snapshot buffers")
    expect(pacer.nextIdleFrame(now: firstAt + 0.05, hostTime: CMTime(seconds: firstAt + 0.05, preferredTimescale: 1000)) == nil,
           "No idle frame may be emitted after color profile invalidation until a new live frame arrives")

    // New live frame arrives -> idle pacing reactivates cleanly with monotonic PTS.
    let liveAt = firstAt + 0.07
    let liveAfterSwitch = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(seconds: liveAt, preferredTimescale: 1000),
        now: liveAt
    )
    expect(CMTimeCompare(liveAfterSwitch, first!.presentationTime) > 0,
           "PTS must stay monotonic across color profile switch")
    let resumedAt = liveAt + pacer.idleGraceSeconds + 0.005
    let resumedIdle = pacer.nextIdleFrame(now: resumedAt, hostTime: CMTime(seconds: resumedAt, preferredTimescale: 1000))
    expect(resumedIdle != nil, "Idle pacing must resume after new live frame arrives")

    // Full reset on stop/failure clears buffers and PTS.
    pacer.reset()
    expect(!pacer.hasPendingLiveBuffer && !pacer.hasIdleSnapshot, "reset must release all buffers")
    expect(!pacer.currentLastSubmittedPTS.isValid, "reset must clear lastSubmittedPTS")
    expect(pacer.nextIdleFrame(now: 6.0, hostTime: CMTime(value: 6_000, timescale: 1000)) == nil,
           "No idle frame may be emitted after reset")
    print("PASS color profile invalidation and stop reset")
}

private func testIdleKeyframeRequest() {
    let pacer = IdleFramePacer(targetFrameRate: 60.0)
    let src = makeNV12Buffer(
        width: 16,
        height: 16,
        yBytesPerRow: 32,
        uvBytesPerRow: 32,
        primaries: kCVImageBufferColorPrimaries_ITU_R_709_2,
        seed: 11
    )
    defer {
        src.backingY.deallocate()
        src.backingUV.deallocate()
    }

    _ = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(value: 30_000, timescale: 1000),
        now: 30.0
    )

    var pendingRequestID: UInt32 = 0
    var encoderKeyframeRequests = 0

    // Enter idle with no pending IDR request.
    let t1 = 30.0 + pacer.idleGraceSeconds + 0.001
    expect(pacer.nextIdleFrame(now: t1, hostTime: CMTime(seconds: t1, preferredTimescale: 60000)) != nil,
           "Expected idle frame #1")
    let triggered0 = pacer.applyPendingKeyframeRequestIfNeeded(
        now: t1,
        requestIDProvider: { pendingRequestID },
        requestKeyframe: { encoderKeyframeRequests += 1 }
    )
    expect(!triggered0 && encoderKeyframeRequests == 0, "Zero requestID must not trigger keyframe")

    // Client requests IDR while screen is completely still -> next idle tick triggers requestKeyframe().
    pendingRequestID = 1
    let t2 = t1 + pacer.idleIntervalSeconds
    expect(pacer.nextIdleFrame(now: t2, hostTime: CMTime(seconds: t2, preferredTimescale: 60000)) != nil,
           "Expected idle frame #2")
    let triggered1 = pacer.applyPendingKeyframeRequestIfNeeded(
        now: t2,
        requestIDProvider: { pendingRequestID },
        requestKeyframe: { encoderKeyframeRequests += 1 }
    )
    expect(triggered1 && encoderKeyframeRequests == 1,
           "Pending keyframeRequestID must trigger encoder.requestKeyframe() on idle path")

    // Same requestID within 120ms cooldown must not spam keyframes.
    let t3 = t2 + pacer.idleIntervalSeconds
    expect(pacer.nextIdleFrame(now: t3, hostTime: CMTime(seconds: t3, preferredTimescale: 60000)) != nil,
           "Expected idle frame #3")
    let triggered2 = pacer.applyPendingKeyframeRequestIfNeeded(
        now: t3,
        requestIDProvider: { pendingRequestID },
        requestKeyframe: { encoderKeyframeRequests += 1 }
    )
    expect(!triggered2 && encoderKeyframeRequests == 1,
           "Repeated requestID within 120ms must be throttled")

    // Same requestID after >= 120ms retries keyframe.
    let t4 = t2 + 0.13
    expect(pacer.nextIdleFrame(now: t4, hostTime: CMTime(seconds: t4, preferredTimescale: 60000)) != nil,
           "Expected idle frame #4")
    let triggered3 = pacer.applyPendingKeyframeRequestIfNeeded(
        now: t4,
        requestIDProvider: { pendingRequestID },
        requestKeyframe: { encoderKeyframeRequests += 1 }
    )
    expect(triggered3 && encoderKeyframeRequests == 2,
           "Still-pending requestID after >= 120ms must re-trigger keyframe")

    // New requestID triggers immediately without waiting 120ms.
    pendingRequestID = 2
    let t5 = t4 + pacer.idleIntervalSeconds
    expect(pacer.nextIdleFrame(now: t5, hostTime: CMTime(seconds: t5, preferredTimescale: 60000)) != nil,
           "Expected idle frame #5")
    let triggered4 = pacer.applyPendingKeyframeRequestIfNeeded(
        now: t5,
        requestIDProvider: { pendingRequestID },
        requestKeyframe: { encoderKeyframeRequests += 1 }
    )
    expect(triggered4 && encoderKeyframeRequests == 3,
           "New keyframeRequestID must trigger keyframe immediately on next idle tick")
    print("PASS idle-period IDR keyframe request handling")
}

private func makeP010Buffer(
    width: Int,
    height: Int,
    yBytesPerRow: Int,
    uvBytesPerRow: Int,
    primaries: CFString,
    transfer: CFString,
    matrix: CFString,
    seed: UInt16
) -> (pixelBuffer: CVPixelBuffer, backingY: UnsafeMutablePointer<UInt8>, backingUV: UnsafeMutablePointer<UInt8>) {
    let uvWidth = (width + 1) / 2
    let uvHeight = (height + 1) / 2
    let ySize = yBytesPerRow * height
    let uvSize = uvBytesPerRow * uvHeight
    let backingY = UnsafeMutablePointer<UInt8>.allocate(capacity: ySize)
    let backingUV = UnsafeMutablePointer<UInt8>.allocate(capacity: uvSize)

    backingY.initialize(repeating: 0xAA, count: ySize)
    backingUV.initialize(repeating: 0xBB, count: uvSize)

    for row in 0..<height {
        let rowPtr = UnsafeMutableRawPointer(backingY.advanced(by: row * yBytesPerRow))
        for col in 0..<width {
            let val: UInt16 = ((seed &+ UInt16(row * 17 + col * 5)) & 0x03FF) << 6
            rowPtr.storeBytes(of: val.littleEndian, toByteOffset: col * 2, as: UInt16.self)
        }
    }
    for row in 0..<uvHeight {
        let rowPtr = UnsafeMutableRawPointer(backingUV.advanced(by: row * uvBytesPerRow))
        for col in 0..<uvWidth {
            let uVal: UInt16 = ((seed &+ 100 &+ UInt16(row * 11 + col * 7)) & 0x03FF) << 6
            let vVal: UInt16 = ((seed &+ 300 &+ UInt16(row * 13 + col * 3)) & 0x03FF) << 6
            rowPtr.storeBytes(of: uVal.littleEndian, toByteOffset: col * 4, as: UInt16.self)
            rowPtr.storeBytes(of: vVal.littleEndian, toByteOffset: col * 4 + 2, as: UInt16.self)
        }
    }

    var planeBaseAddresses: [UnsafeMutableRawPointer?] = [
        UnsafeMutableRawPointer(backingY),
        UnsafeMutableRawPointer(backingUV),
    ]
    var planeWidths: [Int] = [width, uvWidth]
    var planeHeights: [Int] = [height, uvHeight]
    var planeBytesPerRow: [Int] = [yBytesPerRow, uvBytesPerRow]

    var pixelBuffer: CVPixelBuffer?
    let status = planeBaseAddresses.withUnsafeMutableBufferPointer { basePtr in
        planeWidths.withUnsafeMutableBufferPointer { widthPtr in
            planeHeights.withUnsafeMutableBufferPointer { heightPtr in
                planeBytesPerRow.withUnsafeMutableBufferPointer { bprPtr in
                    CVPixelBufferCreateWithPlanarBytes(
                        kCFAllocatorDefault,
                        width,
                        height,
                        kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange,
                        nil,
                        0,
                        2,
                        basePtr.baseAddress!,
                        widthPtr.baseAddress!,
                        heightPtr.baseAddress!,
                        bprPtr.baseAddress!,
                        nil,
                        nil,
                        nil,
                        &pixelBuffer
                    )
                }
            }
        }
    }
    expect(status == kCVReturnSuccess && pixelBuffer != nil, "P010 CVPixelBufferCreateWithPlanarBytes failed: \(status)")
    let buffer = pixelBuffer!
    CVBufferSetAttachment(buffer, kCVImageBufferColorPrimariesKey, primaries, .shouldPropagate)
    CVBufferSetAttachment(buffer, kCVImageBufferTransferFunctionKey, transfer, .shouldPropagate)
    CVBufferSetAttachment(buffer, kCVImageBufferYCbCrMatrixKey, matrix, .shouldPropagate)
    return (buffer, backingY, backingUV)
}

private func testCopyOnIdleP010DeepCopy() {
    let width = 18
    let height = 10
    let yStride = 96
    let uvStride = 96
    let seed: UInt16 = 41
    let src = makeP010Buffer(
        width: width,
        height: height,
        yBytesPerRow: yStride,
        uvBytesPerRow: uvStride,
        primaries: kCVImageBufferColorPrimaries_ITU_R_2020,
        transfer: kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ,
        matrix: kCVImageBufferYCbCrMatrix_ITU_R_2020,
        seed: seed
    )
    defer {
        src.backingY.deallocate()
        src.backingUV.deallocate()
    }

    let pacer = IdleFramePacer(targetFrameRate: 120.0)
    _ = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(seconds: 40.0, preferredTimescale: 60000),
        now: 40.0
    )
    expect(pacer.copyCount == 0, "P010 live frame must not copy before idle")

    let firstTime = 40.0 + pacer.idleGraceSeconds + 0.001
    guard let first = pacer.nextIdleFrame(now: firstTime, hostTime: CMTime(seconds: firstTime, preferredTimescale: 60000)) else {
        expect(false, "P010 expected first idle frame")
        return
    }
    expect(!pacer.hasPendingLiveBuffer && pacer.hasIdleSnapshot && pacer.copyCount == 1,
           "P010 Copy-on-Idle must release pending buffer and cache snapshot once")
    expect(CVPixelBufferGetPixelFormatType(first.pixelBuffer) == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange,
           "P010 snapshot must preserve 10-bit P010 pixel format")

    // Overwrite source memory to prove deep copy independence.
    let uvHeight = (height + 1) / 2
    src.backingY.initialize(repeating: 0x00, count: yStride * height)
    src.backingUV.initialize(repeating: 0xFF, count: uvStride * uvHeight)

    expect(CVPixelBufferLockBaseAddress(first.pixelBuffer, .readOnly) == kCVReturnSuccess, "P010 lock snapshot failed")
    defer { CVPixelBufferUnlockBaseAddress(first.pixelBuffer, .readOnly) }

    let snapY = CVPixelBufferGetBaseAddressOfPlane(first.pixelBuffer, 0)!.assumingMemoryBound(to: UInt8.self)
    let snapYBPR = CVPixelBufferGetBytesPerRowOfPlane(first.pixelBuffer, 0)
    for row in 0..<height {
        let rowPtr = UnsafeRawPointer(snapY.advanced(by: row * snapYBPR))
        for col in 0..<width {
            let expected: UInt16 = ((seed &+ UInt16(row * 17 + col * 5)) & 0x03FF) << 6
            let actual = UInt16(littleEndian: rowPtr.load(fromByteOffset: col * 2, as: UInt16.self))
            expect(actual == expected, "P010 Y mismatch at (\(col),\(row)): got \(actual), expected \(expected)")
        }
    }

    let snapUV = CVPixelBufferGetBaseAddressOfPlane(first.pixelBuffer, 1)!.assumingMemoryBound(to: UInt8.self)
    let snapUVBPR = CVPixelBufferGetBytesPerRowOfPlane(first.pixelBuffer, 1)
    let uvWidth = (width + 1) / 2
    for row in 0..<uvHeight {
        let rowPtr = UnsafeRawPointer(snapUV.advanced(by: row * snapUVBPR))
        for col in 0..<uvWidth {
            let expectedU: UInt16 = ((seed &+ 100 &+ UInt16(row * 11 + col * 7)) & 0x03FF) << 6
            let expectedV: UInt16 = ((seed &+ 300 &+ UInt16(row * 13 + col * 3)) & 0x03FF) << 6
            let actualU = UInt16(littleEndian: rowPtr.load(fromByteOffset: col * 4, as: UInt16.self))
            let actualV = UInt16(littleEndian: rowPtr.load(fromByteOffset: col * 4 + 2, as: UInt16.self))
            expect(actualU == expectedU && actualV == expectedV, "P010 UV mismatch at (\(col),\(row))")
        }
    }

    let gotPrimaries = CVBufferCopyAttachment(first.pixelBuffer, kCVImageBufferColorPrimariesKey, nil)
    let gotTransfer = CVBufferCopyAttachment(first.pixelBuffer, kCVImageBufferTransferFunctionKey, nil)
    let gotMatrix = CVBufferCopyAttachment(first.pixelBuffer, kCVImageBufferYCbCrMatrixKey, nil)
    expect(CFEqual(gotPrimaries, kCVImageBufferColorPrimaries_ITU_R_2020), "P010 BT.2020 primaries not propagated")
    expect(CFEqual(gotTransfer, kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ), "P010 PQ transfer not propagated")
    expect(CFEqual(gotMatrix, kCVImageBufferYCbCrMatrix_ITU_R_2020), "P010 BT.2020 matrix not propagated")

    let secondTime = firstTime + pacer.idleIntervalSeconds
    let second = pacer.nextIdleFrame(now: secondTime, hostTime: CMTime(seconds: secondTime, preferredTimescale: 60000))
    expect(second != nil && second!.pixelBuffer === first.pixelBuffer && pacer.copyCount == 1,
           "P010 subsequent idle ticks must reuse snapshot without extra copies")
    print("PASS Copy-on-Idle P010 deep copy with non-compact stride and BT.2020 PQ attachments")
}

private func testUnsupportedFormatCopyFailureReleasesPending() {
    var bgraBuffer: CVPixelBuffer?
    let status = CVPixelBufferCreate(
        kCFAllocatorDefault,
        16,
        16,
        kCVPixelFormatType_32BGRA,
        nil,
        &bgraBuffer
    )
    expect(status == kCVReturnSuccess && bgraBuffer != nil, "Failed to create BGRA test buffer")
    expect(IdleFramePacer.copyBiPlanarYUVPixelBuffer(bgraBuffer!) == nil,
           "Unsupported BGRA pixel format must return nil from copyBiPlanarYUVPixelBuffer")

    let pacer = IdleFramePacer(targetFrameRate: 60.0)
    _ = pacer.recordLiveFrame(
        pixelBuffer: bgraBuffer!,
        presentationTime: CMTime(seconds: 50.0, preferredTimescale: 60000),
        now: 50.0
    )
    expect(pacer.hasPendingLiveBuffer, "Pending live buffer should be set before idle")

    let t1 = 50.0 + pacer.idleGraceSeconds + 0.001
    let first = pacer.nextIdleFrame(now: t1, hostTime: CMTime(seconds: t1, preferredTimescale: 60000))
    expect(first == nil, "Unsupported format must fail gracefully and return nil")
    expect(!pacer.hasPendingLiveBuffer && !pacer.hasIdleSnapshot && pacer.copyCount == 0,
           "Failed copy must immediately release pendingLivePixelBuffer to avoid spin-loop retries")

    let t2 = t1 + pacer.idleIntervalSeconds
    let second = pacer.nextIdleFrame(now: t2, hostTime: CMTime(seconds: t2, preferredTimescale: 60000))
    expect(second == nil && !pacer.hasPendingLiveBuffer,
           "Subsequent idle ticks after copy failure must remain quiescent until a new live frame arrives")
    print("PASS unsupported pixel format copy failure releases pending buffer cleanly")
}

private func testCustomPolicyClampingAndTargetCapping() {
    // Default initializer must remain fixed(60) for backward compatibility.
    let defaultPacer = IdleFramePacer(targetFrameRate: 120.0)
    expect(defaultPacer.policy == .fixed(60), "Default policy must be fixed(60)")
    expect(defaultPacer.isEnabled && defaultPacer.idleFps == 60.0, "Default 120 Hz pacer must cap at 60 FPS")

    // Fixed policy clamping & normalization.
    expect(IdleFrameRatePolicy.fixed(0).normalized == .off, "fixed(0) must normalize to .off")
    expect(IdleFrameRatePolicy.fixed(-15).normalized == .off, "negative fixed FPS must normalize to .off")
    expect(IdleFrameRatePolicy.fixed(200).normalized == .fixed(120), "fixed(200) must clamp to fixed(120)")
    expect(IdleFrameRatePolicy.fixed(45).isCustomFixed, "45 FPS must be flagged as custom fixed")
    expect(!IdleFrameRatePolicy.fixed(60).isCustomFixed, "60 FPS preset must not be flagged as custom fixed")

    // Target capping matrix across 30/60/90/120 Hz.
    let cases: [(IdleFrameRatePolicy, Double, Double)] = [
        (.fixed(30), 30.0, 30.0),
        (.fixed(30), 60.0, 30.0),
        (.fixed(30), 90.0, 30.0),
        (.fixed(30), 120.0, 30.0),
        (.fixed(60), 30.0, 30.0),
        (.fixed(60), 60.0, 60.0),
        (.fixed(60), 90.0, 60.0),
        (.fixed(60), 120.0, 60.0),
        (.fixed(90), 60.0, 60.0),
        (.fixed(90), 90.0, 90.0),
        (.fixed(90), 120.0, 90.0),
        (.fixed(120), 60.0, 60.0),
        (.fixed(120), 90.0, 90.0),
        (.fixed(120), 120.0, 120.0),
        (.fixed(45), 30.0, 30.0),
        (.fixed(45), 60.0, 45.0),
        (.fixed(45), 120.0, 45.0),
        (.fixed(0), 120.0, 0.0),
        (.fixed(200), 90.0, 90.0),
        (.fixed(200), 120.0, 120.0),
        (.matchTarget, 60.0, 60.0),
        (.matchTarget, 90.0, 90.0),
        (.matchTarget, 120.0, 120.0),
        (.off, 120.0, 0.0),
    ]
    for (policy, target, expected) in cases {
        let pacer = IdleFramePacer(targetFrameRate: target, policy: policy)
        expect(pacer.idleFps == expected,
               "Policy \(policy) at \(target) Hz resolved to \(pacer.idleFps), expected \(expected)")
        expect(pacer.isEnabled == (expected > 0),
               "isEnabled mismatch for \(policy) at \(target) Hz")
    }
    print("PASS custom policy clamping and target refresh capping")
}

private func testOffPolicyBehavior() {
    let pacer = IdleFramePacer(targetFrameRate: 120.0, policy: .off)
    expect(!pacer.isEnabled, "off policy must have isEnabled == false")
    expect(pacer.idleFps == 0.0, "off policy idleFps must be 0")
    expect(pacer.idleIntervalSeconds == 0.0 && pacer.idleGraceSeconds == 0.0,
           "off policy interval and grace must be 0 without divide-by-zero")

    let src = makeNV12Buffer(
        width: 16,
        height: 16,
        yBytesPerRow: 32,
        uvBytesPerRow: 32,
        primaries: kCVImageBufferColorPrimaries_ITU_R_709_2,
        seed: 9
    )
    defer {
        src.backingY.deallocate()
        src.backingUV.deallocate()
    }

    let pts1 = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(value: 10_000, timescale: 1000),
        now: 10.0
    )
    expect(CMTimeCompare(pts1, CMTime(value: 10_000, timescale: 1000)) == 0, "off policy first PTS passthrough")
    expect(!pacer.hasPendingLiveBuffer && !pacer.hasIdleSnapshot,
           "off policy recordLiveFrame must not retain SCStream pixel buffer")
    expect(pacer.copyCount == 0, "off policy must perform zero copies")
    expect(pacer.nextIdleFrame(now: 12.0, hostTime: CMTime(value: 12_000, timescale: 1000)) == nil,
           "off policy nextIdleFrame must always return nil")

    // Stale/equal PTS while disabled must still clamp strictly monotonically.
    let pts2 = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(value: 9_990, timescale: 1000),
        now: 10.02
    )
    expect(CMTimeCompare(pts2, CMTime(value: 10_001, timescale: 1000)) == 0,
           "off policy must still enforce strictly monotonic PTS")
    print("PASS off policy disables pacing, releases live buffers, and keeps monotonic PTS")
}

private func testHighRefresh120FpsCadence() {
    let pacer = IdleFramePacer(targetFrameRate: 120.0, policy: .matchTarget)
    expect(pacer.isEnabled && pacer.idleFps == 120.0, "120 Hz matchTarget must resolve to 120 FPS")
    expect(abs(pacer.idleIntervalSeconds - (1.0 / 120.0)) < 0.00001,
           "120 FPS interval must be ~8.333ms")
    expect(abs(pacer.idleGraceSeconds - 0.0125) < 0.00001,
           "120 Hz matchTarget grace window must be ~12.5ms, got \(pacer.idleGraceSeconds)")

    let pacer11988 = IdleFramePacer(targetFrameRate: 119.88, policy: .matchTarget)
    expect(abs(pacer11988.idleGraceSeconds - (1.5 / 119.88)) < 0.00001,
           "119.88 Hz matchTarget grace window must be ~12.51ms, got \(pacer11988.idleGraceSeconds)")

    let src = makeNV12Buffer(
        width: 16,
        height: 16,
        yBytesPerRow: 32,
        uvBytesPerRow: 32,
        primaries: kCVImageBufferColorPrimaries_P3_D65,
        seed: 23
    )
    defer {
        src.backingY.deallocate()
        src.backingUV.deallocate()
    }

    // Continuous 120 Hz live frames (8.33ms cadence < 12.5ms grace) -> zero Copy-on-Idle.
    var liveTime = 60.0
    for _ in 0..<6 {
        _ = pacer.recordLiveFrame(
            pixelBuffer: src.pixelBuffer,
            presentationTime: CMTime(seconds: liveTime, preferredTimescale: 60000),
            now: liveTime
        )
        let midFrame = liveTime + 0.00833
        expect(pacer.nextIdleFrame(now: midFrame, hostTime: CMTime(seconds: midFrame, preferredTimescale: 60000)) == nil,
               "Continuous 8.33ms 120 Hz live frames must stay within 12.5ms grace")
        liveTime += 0.00833
    }
    expect(pacer.copyCount == 0, "Continuous 120 Hz live motion must perform zero Copy-on-Idle copies")

    // Final live frame, then stillness just before 12.5ms grace -> must not emit.
    let lastLive = liveTime
    _ = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(seconds: lastLive, preferredTimescale: 60000),
        now: lastLive
    )
    let beforeGrace = lastLive + 0.012
    expect(pacer.nextIdleFrame(now: beforeGrace, hostTime: CMTime(seconds: beforeGrace, preferredTimescale: 60000)) == nil,
           "120 FPS pacer must wait for 12.5ms grace window")
    expect(pacer.copyCount == 0, "Must not copy before 12.5ms grace expires")

    // Immediately emits once stillness exceeds 12.5ms grace.
    let t1 = lastLive + 0.0126
    guard let f1 = pacer.nextIdleFrame(now: t1, hostTime: CMTime(seconds: t1, preferredTimescale: 60000)) else {
        expect(false, "120 FPS expected first idle frame immediately after 12.5ms grace")
        return
    }
    expect(pacer.copyCount == 1, "First 120 Hz idle frame must perform exactly one Copy-on-Idle copy")
    expect(abs(CMTimeGetSeconds(f1.duration) - (1.0 / 120.0)) < 0.0001,
           "120 FPS idle frame duration must be ~8.33ms")

    // Second idle frame after ~8.33ms reuses snapshot without extra copy.
    let t2 = t1 + pacer.idleIntervalSeconds
    guard let f2 = pacer.nextIdleFrame(now: t2, hostTime: CMTime(seconds: t2, preferredTimescale: 60000)) else {
        expect(false, "120 FPS expected second idle frame at ~8.33ms")
        return
    }
    expect(f2.pixelBuffer === f1.pixelBuffer && pacer.copyCount == 1,
           "120 FPS subsequent idle frame must reuse single deep-copied snapshot")
    print("PASS 120 FPS high-refresh idle cadence (12.5ms grace + ~8.33ms cadence)")
}

private func testLiveHotPolicyUpdates() {
    let pacer = IdleFramePacer(targetFrameRate: 120.0, policy: .fixed(60))
    let src = makeNV12Buffer(
        width: 16,
        height: 16,
        yBytesPerRow: 32,
        uvBytesPerRow: 32,
        primaries: kCVImageBufferColorPrimaries_ITU_R_709_2,
        seed: 55
    )
    defer {
        src.backingY.deallocate()
        src.backingUV.deallocate()
    }

    var lastPTS = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(seconds: 70.0, preferredTimescale: 60000),
        now: 70.0
    )

    // Enter idle at 60 FPS.
    let t1 = 70.0 + pacer.idleGraceSeconds + 0.001
    guard let idle60 = pacer.nextIdleFrame(now: t1, hostTime: CMTime(seconds: t1, preferredTimescale: 60000)) else {
        expect(false, "Expected initial 60 FPS idle frame")
        return
    }
    expect(CMTimeCompare(idle60.presentationTime, lastPTS) > 0, "60 FPS idle PTS must advance")
    lastPTS = idle60.presentationTime

    // Hot-update 60 -> 120 FPS while already in idle phase.
    pacer.updatePolicy(.fixed(120), now: t1 + 0.001)
    expect(pacer.idleFps == 120.0 && pacer.hasIdleSnapshot,
           "60->120 hot update must preserve snapshot and update idleFps to 120")
    let t2 = t1 + (1.0 / 120.0) + 0.0005
    guard let idle120 = pacer.nextIdleFrame(now: t2, hostTime: CMTime(seconds: t2, preferredTimescale: 60000)) else {
        expect(false, "60->120 hot update must emit at new ~8.33ms cadence")
        return
    }
    expect(CMTimeCompare(idle120.presentationTime, lastPTS) > 0, "120 FPS idle PTS must advance monotonically")
    expect(abs(CMTimeGetSeconds(idle120.duration) - (1.0 / 120.0)) < 0.0001, "Duration must reflect 120 FPS")
    lastPTS = idle120.presentationTime

    // Hot-update 120 -> 30 FPS while in idle phase.
    pacer.updatePolicy(.fixed(30), now: t2 + 0.001)
    expect(pacer.idleFps == 30.0, "120->30 hot update must set idleFps to 30")
    // 10ms later is too early for 30 FPS (~33.3ms interval).
    let tooSoon30 = t2 + 0.010
    expect(pacer.nextIdleFrame(now: tooSoon30, hostTime: CMTime(seconds: tooSoon30, preferredTimescale: 60000)) == nil,
           "120->30 hot update must respect 33.3ms interval")
    let t3 = t2 + (1.0 / 30.0) + 0.001
    guard let idle30 = pacer.nextIdleFrame(now: t3, hostTime: CMTime(seconds: t3, preferredTimescale: 60000)) else {
        expect(false, "120->30 hot update must emit once 33.3ms elapses")
        return
    }
    expect(CMTimeCompare(idle30.presentationTime, lastPTS) > 0, "30 FPS idle PTS must advance monotonically")
    expect(abs(CMTimeGetSeconds(idle30.duration) - (1.0 / 30.0)) < 0.0001, "Duration must reflect 30 FPS")
    lastPTS = idle30.presentationTime

    // Hot-update 30 -> off: must release snapshot & pending buffer, zero interval/grace, preserve lastSubmittedPTS.
    pacer.updatePolicy(.off, now: t3 + 0.002)
    expect(!pacer.isEnabled && pacer.idleFps == 0.0 && pacer.idleIntervalSeconds == 0.0 && pacer.idleGraceSeconds == 0.0,
           "30->off hot update must disable pacer cleanly without divide-by-zero")
    expect(!pacer.hasPendingLiveBuffer && !pacer.hasIdleSnapshot,
           "30->off hot update must immediately release cached buffers")
    expect(CMTimeCompare(pacer.currentLastSubmittedPTS, lastPTS) == 0,
           "30->off hot update must preserve lastSubmittedPTS for monotonic continuity")
    expect(pacer.nextIdleFrame(now: t3 + 0.1, hostTime: CMTime(seconds: t3 + 0.1, preferredTimescale: 60000)) == nil,
           "Disabled pacer must emit no idle frames")

    // Hot-update off -> 90 FPS: waits for next live frame, then resumes at 90 FPS with monotonic PTS.
    pacer.updatePolicy(.fixed(90), now: t3 + 0.15)
    expect(pacer.isEnabled && pacer.idleFps == 90.0, "off->90 hot update must enable 90 FPS pacing")
    expect(pacer.nextIdleFrame(now: t3 + 0.2, hostTime: CMTime(seconds: t3 + 0.2, preferredTimescale: 60000)) == nil,
           "off->90 must not emit before a new live frame arrives")

    // Feed a live frame with a slightly older PTS than lastPTS to verify PTS continuity was preserved across off.
    let liveAfterReenable = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTimeSubtract(lastPTS, CMTime(value: 2, timescale: 1000)),
        now: t3 + 0.25
    )
    expect(CMTimeCompare(liveAfterReenable, lastPTS) > 0,
           "Live frame after off->90 must remain strictly monotonic above pre-off PTS")
    lastPTS = liveAfterReenable

    let t4 = t3 + 0.25 + pacer.idleGraceSeconds + 0.001
    guard let idle90 = pacer.nextIdleFrame(now: t4, hostTime: CMTime(seconds: t4, preferredTimescale: 60000)) else {
        expect(false, "off->90 must resume idle pacing after new live frame")
        return
    }
    expect(CMTimeCompare(idle90.presentationTime, lastPTS) > 0, "Resumed 90 FPS idle PTS must advance monotonically")
    expect(abs(CMTimeGetSeconds(idle90.duration) - (1.0 / 90.0)) < 0.0001, "Duration must reflect 90 FPS")
    print("PASS live hot policy updates (60->120->30->off->90) with monotonic PTS")
}

private func testPolicyPersistenceAndFallback() {
    let suiteName = "com.deskmate.tests.idle-policy.\(UUID().uuidString)"
    guard let defaults = UserDefaults(suiteName: suiteName) else {
        expect(false, "Failed to create isolated UserDefaults suite")
        return
    }
    defer { defaults.removePersistentDomain(forName: suiteName) }

    // Missing key falls back to defaultPolicy (.fixed(60)).
    expect(IdleFrameRatePolicy.load(from: defaults) == .fixed(60),
           "Missing UserDefaults key must fall back to fixed(60)")

    let roundTripPolicies: [IdleFrameRatePolicy] = [
        .off,
        .fixed(1),
        .fixed(30),
        .fixed(60),
        .fixed(75),
        .fixed(90),
        .fixed(120),
        .matchTarget,
        .auto,
    ]
    for policy in roundTripPolicies {
        policy.save(to: defaults)
        let loaded = IdleFrameRatePolicy.load(from: defaults)
        expect(loaded == policy, "Persistence round-trip failed for \(policy): got \(loaded)")
    }

    // Out-of-range storage values normalize safely.
    defaults.set("fixed:0", forKey: IdleFrameRatePolicy.userDefaultsKey)
    expect(IdleFrameRatePolicy.load(from: defaults) == .off, "fixed:0 must decode to .off")
    defaults.set("fixed:999", forKey: IdleFrameRatePolicy.userDefaultsKey)
    expect(IdleFrameRatePolicy.load(from: defaults) == .fixed(120), "fixed:999 must clamp to .fixed(120)")

    // Corrupted / unknown storage values fall back safely to default fixed(60).
    for invalid in ["", "garbage", "fixed:", "fixed:-5", "fixed:abc", "unknown_mode"] {
        defaults.set(invalid, forKey: IdleFrameRatePolicy.userDefaultsKey)
        expect(IdleFrameRatePolicy.load(from: defaults) == .fixed(60),
               "Invalid stored value '\(invalid)' must fall back to fixed(60)")
    }
    print("PASS UserDefaults policy persistence and fallback")
}

private func testSourceDisplayRefreshRateCapping() {
    // 60 Hz physical mirror display + 119.88 Hz negotiated tablet -> capped to 60.0 Hz.
    let cappedMirror = IdleFramePacer.effectiveFrameRate(
        negotiatedRawHz: 11988,
        explicitFrameRate: nil,
        fallbackHz: 60.0,
        sourceDisplayRefreshHz: 60.0
    )
    expect(abs(cappedMirror - 60.0) < 0.001,
           "60Hz mirror display must cap 119.88Hz negotiated rate to 60.0Hz, got \(cappedMirror)")
    let matchTargetPacer = IdleFramePacer(targetFrameRate: cappedMirror, policy: .matchTarget)
    expect(abs(matchTargetPacer.idleFps - 60.0) < 0.001,
           ".matchTarget on 60Hz-capped mirror display must resolve to 60 FPS")

    // 0.5 Hz tolerance preserves 119.88 vs 120.00 and 59.94 vs 60.00 and minor 60.4 vs 60.0.
    let exact120 = IdleFramePacer.effectiveFrameRate(
        negotiatedRawHz: 11988,
        explicitFrameRate: nil,
        fallbackHz: 60.0,
        sourceDisplayRefreshHz: 120.0
    )
    expect(abs(exact120 - 119.88) < 0.001, "120Hz source must not truncate 119.88Hz")

    let exact5994 = IdleFramePacer.effectiveFrameRate(
        negotiatedRawHz: 5994,
        explicitFrameRate: nil,
        fallbackHz: 60.0,
        sourceDisplayRefreshHz: 60.0
    )
    expect(abs(exact5994 - 59.94) < 0.001, "60Hz source must not truncate 59.94Hz")

    let withinTolerance = IdleFramePacer.effectiveFrameRate(
        negotiatedRawHz: 6040,
        explicitFrameRate: nil,
        fallbackHz: 60.0,
        sourceDisplayRefreshHz: 60.0
    )
    expect(abs(withinTolerance - 60.40) < 0.001, "Within 0.5Hz tolerance must not be truncated")

    // Missing / invalid source refresh rate leaves desired rate uncapped.
    let uncappedNil = IdleFramePacer.effectiveFrameRate(
        negotiatedRawHz: 11988,
        explicitFrameRate: nil,
        fallbackHz: 60.0,
        sourceDisplayRefreshHz: nil
    )
    expect(abs(uncappedNil - 119.88) < 0.001, "nil source refresh must not cap")
    let uncappedZero = IdleFramePacer.effectiveFrameRate(
        negotiatedRawHz: 11988,
        explicitFrameRate: nil,
        fallbackHz: 60.0,
        sourceDisplayRefreshHz: 0.0
    )
    expect(abs(uncappedZero - 119.88) < 0.001, "0Hz source refresh must not cap")
    print("PASS source display refresh rate capping (60Hz mirror + 0.5Hz tolerance)")
}

private func testMirror60HzJitterZeroSpuriousCopyAndGracePacing() {
    // Verify computeIdleGraceSeconds across 60 Hz, 120 Hz, 30 FPS, and off.
    let pacer = IdleFramePacer(targetFrameRate: 60.0, policy: .fixed(60))
    expect(abs(pacer.idleGraceSeconds - 0.025) < 0.00001,
           "60Hz fixed(60) grace must be 25ms, got \(pacer.idleGraceSeconds)")

    let pacer60Match = IdleFramePacer(targetFrameRate: 60.0, policy: .matchTarget)
    expect(abs(pacer60Match.idleGraceSeconds - 0.025) < 0.00001,
           "60Hz matchTarget grace must be 25ms, got \(pacer60Match.idleGraceSeconds)")

    let pacer120Fixed30 = IdleFramePacer(targetFrameRate: 120.0, policy: .fixed(30))
    expect(abs(pacer120Fixed30.idleGraceSeconds - 0.05) < 0.00001,
           "120Hz fixed(30) grace must be 50ms, got \(pacer120Fixed30.idleGraceSeconds)")

    expect(IdleFramePacer.computeIdleGraceSeconds(targetFrameRate: 120.0, resolvedIdleFps: 0.0) == 0.0,
           "off policy must compute 0.0 grace seconds")

    let src = makeNV12Buffer(
        width: 16,
        height: 16,
        yBytesPerRow: 32,
        uvBytesPerRow: 32,
        primaries: kCVImageBufferColorPrimaries_ITU_R_709_2,
        seed: 91
    )
    defer {
        src.backingY.deallocate()
        src.backingUV.deallocate()
    }

    // Simulate active 60Hz capture with realistic 16.67-22ms ScreenCaptureKit jitter.
    let jitterGaps: [Double] = [0.01667, 0.019, 0.022, 0.0175, 0.021, 0.022, 0.018]
    var now = 100.0
    for gap in jitterGaps {
        _ = pacer.recordLiveFrame(
            pixelBuffer: src.pixelBuffer,
            presentationTime: CMTime(seconds: now, preferredTimescale: 60000),
            now: now
        )
        // Probe ticks inside the 16.67-22ms jitter gap before next live frame arrives.
        let probe1 = now + 0.01667
        let probe2 = now + gap - 0.0005
        expect(pacer.nextIdleFrame(now: probe1, hostTime: CMTime(seconds: probe1, preferredTimescale: 60000)) == nil,
               "16.67-22ms active jitter must not trigger idle frame")
        expect(pacer.nextIdleFrame(now: probe2, hostTime: CMTime(seconds: probe2, preferredTimescale: 60000)) == nil,
               "16.67-22ms active jitter must not trigger idle frame at gap end")
        now += gap
    }
    expect(pacer.copyCount == 0, "Active 60Hz motion with 16.67-22ms jitter must perform zero Copy-on-Idle copies")

    // Final live frame, then screen becomes truly still past 25ms grace.
    _ = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(seconds: now, preferredTimescale: 60000),
        now: now
    )
    let beforeGrace = now + 0.024
    expect(pacer.nextIdleFrame(now: beforeGrace, hostTime: CMTime(seconds: beforeGrace, preferredTimescale: 60000)) == nil,
           "24ms stillness must stay within 25ms grace")
    expect(pacer.copyCount == 0, "Must not copy before 25ms grace expires")

    let firstIdleAt = now + pacer.idleGraceSeconds + 0.0005
    guard let firstIdle = pacer.nextIdleFrame(now: firstIdleAt, hostTime: CMTime(seconds: firstIdleAt, preferredTimescale: 60000)) else {
        expect(false, "Expected first idle frame once 25ms grace elapses")
        return
    }
    expect(pacer.copyCount == 1, "Must perform exactly one Copy-on-Idle copy when entering idle")

    let secondIdleAt = firstIdleAt + pacer.idleIntervalSeconds
    guard let secondIdle = pacer.nextIdleFrame(now: secondIdleAt, hostTime: CMTime(seconds: secondIdleAt, preferredTimescale: 60000)) else {
        expect(false, "Expected steady second idle frame at 1/60s")
        return
    }
    expect(secondIdle.pixelBuffer === firstIdle.pixelBuffer && pacer.copyCount == 1,
           "Subsequent idle frames must reuse snapshot without extra copies")

    // Verify updatePolicy hot-switching updates both idleGraceSeconds and nextIdleDueTime synchronously.
    let hotPacer = IdleFramePacer(targetFrameRate: 120.0, policy: .fixed(30))
    expect(abs(hotPacer.idleGraceSeconds - 0.05) < 0.00001, "Initial 120Hz fixed(30) grace must be 50ms")
    _ = hotPacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(seconds: 200.0, preferredTimescale: 60000),
        now: 200.0
    )
    // At +20ms under fixed(30), still within 50ms grace -> nil.
    expect(hotPacer.nextIdleFrame(now: 200.020, hostTime: CMTime(seconds: 200.020, preferredTimescale: 60000)) == nil,
           "20ms after live frame must not emit under 50ms fixed(30) grace")
    // Hot-switch fixed(30) -> matchTarget (12.5ms grace): nextIdleDueTime moves to 200.0125 -> immediately due at 200.020.
    hotPacer.updatePolicy(.matchTarget, now: 200.020)
    expect(abs(hotPacer.idleGraceSeconds - 0.0125) < 0.00001,
           "updatePolicy(.matchTarget) at 120Hz must update idleGraceSeconds to 12.5ms")
    expect(hotPacer.nextIdleFrame(now: 200.020, hostTime: CMTime(seconds: 200.020, preferredTimescale: 60000)) != nil,
           "updatePolicy(.matchTarget) must shorten nextIdleDueTime synchronously so idle frame emits immediately")

    // Reverse hot-switch while pending: matchTarget (12.5ms) -> fixed(30) (50ms) extends nextIdleDueTime.
    _ = hotPacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(seconds: 210.0, preferredTimescale: 60000),
        now: 210.0
    )
    hotPacer.updatePolicy(.fixed(30), now: 210.010)
    expect(abs(hotPacer.idleGraceSeconds - 0.05) < 0.00001,
           "updatePolicy(.fixed(30)) must update idleGraceSeconds to 50ms")
    expect(hotPacer.nextIdleFrame(now: 210.020, hostTime: CMTime(seconds: 210.020, preferredTimescale: 60000)) == nil,
           "updatePolicy(.fixed(30)) must extend nextIdleDueTime to 210.050s")
    expect(hotPacer.nextIdleFrame(now: 210.051, hostTime: CMTime(seconds: 210.051, preferredTimescale: 60000)) != nil,
           "Idle frame must emit once extended 50ms grace elapses")

    // Hot-switch to off zeroes idleGraceSeconds.
    hotPacer.updatePolicy(.off, now: 210.060)
    expect(hotPacer.idleGraceSeconds == 0.0 && !hotPacer.isEnabled,
           "updatePolicy(.off) must set idleGraceSeconds to 0.0")
    print("PASS 60Hz active jitter zero-copy debounce, 1.5-frame grace scaling, and updatePolicy sync")
}

private func testJittered11988HzIdlePacing() {
    let pacer = IdleFramePacer(targetFrameRate: 119.88, policy: .matchTarget)
    let interval = pacer.idleIntervalSeconds
    let src = makeNV12Buffer(
        width: 16,
        height: 16,
        yBytesPerRow: 32,
        uvBytesPerRow: 32,
        primaries: kCVImageBufferColorPrimaries_P3_D65,
        seed: 77
    )
    defer {
        src.backingY.deallocate()
        src.backingUV.deallocate()
    }

    var lastPTS = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(seconds: 300.0, preferredTimescale: 60000),
        now: 300.0
    )

    // Enter idle right after 1.5-frame grace.
    let anchor = 300.0 + pacer.idleGraceSeconds + 0.0005
    guard let first = pacer.nextIdleFrame(
        now: anchor,
        hostTime: CMTime(seconds: anchor, preferredTimescale: 60000)
    ) else {
        expect(false, "119.88Hz jitter test: expected initial idle frame")
        return
    }
    expect(CMTimeCompare(first.presentationTime, lastPTS) > 0,
           "119.88Hz jitter test: first idle PTS must advance")
    lastPTS = first.presentationTime

    // 120 consecutive ticks with realistic GCD jitter (-1.5ms .. +1.5ms) -> zero skips, zero double-fires.
    let jitterOffsets: [Double] = [
        -0.0006, 0.0009, -0.0014, 0.0012, -0.0003, 0.0005, -0.0015, 0.0015,
        0.0000, -0.0008, 0.0004, -0.0011, 0.0013, -0.0002, 0.0007, -0.0010,
    ]
    var emitted = 1
    for i in 1...120 {
        let jitter = jitterOffsets[i % jitterOffsets.count]
        let tickTime = anchor + Double(i) * interval + jitter
        guard let frame = pacer.nextIdleFrame(
            now: tickTime,
            hostTime: CMTime(seconds: tickTime, preferredTimescale: 60000)
        ) else {
            expect(false, "119.88Hz jitter test: unexpected skip at tick \(i) (jitter=\(jitter * 1000)ms)")
            return
        }
        expect(CMTimeCompare(frame.presentationTime, lastPTS) > 0,
               "119.88Hz jitter test: PTS must stay strictly monotonic at tick \(i)")
        lastPTS = frame.presentationTime
        emitted += 1
    }
    expect(emitted == 121, "Expected 121 emitted frames with zero skips, got \(emitted)")

    // Transient late tick (1.35x interval late) followed by on-grid ticks:
    // must emit the late tick AND stay phase-locked so the very next on-grid tick is NOT skipped.
    let lateTick = anchor + 122.35 * interval
    guard let lateFrame = pacer.nextIdleFrame(
        now: lateTick,
        hostTime: CMTime(seconds: lateTick, preferredTimescale: 60000)
    ) else {
        expect(false, "119.88Hz jitter test: late tick must emit")
        return
    }
    expect(CMTimeCompare(lateFrame.presentationTime, lastPTS) > 0, "late tick PTS must advance")
    lastPTS = lateFrame.presentationTime

    let nextOnGrid = anchor + 123.0 * interval
    guard let recoveredFrame = pacer.nextIdleFrame(
        now: nextOnGrid,
        hostTime: CMTime(seconds: nextOnGrid, preferredTimescale: 60000)
    ) else {
        expect(false, "119.88Hz jitter test: on-grid tick immediately after late tick must NOT be skipped")
        return
    }
    expect(CMTimeCompare(recoveredFrame.presentationTime, lastPTS) > 0, "recovered tick PTS must advance")
    lastPTS = recoveredFrame.presentationTime

    // Near-full-interval late tick (0.98x interval late) followed by the immediately following
    // grid tick (0.02x interval later): must suppress double-fire and recover cleanly on the next slot.
    let almostFullLate = anchor + 124.98 * interval
    expect(pacer.nextIdleFrame(
        now: almostFullLate,
        hostTime: CMTime(seconds: almostFullLate, preferredTimescale: 60000)
    ) != nil, "119.88Hz jitter test: almost-full-interval late tick must emit")
    let immediateNext = anchor + 125.0 * interval
    expect(pacer.nextIdleFrame(
        now: immediateNext,
        hostTime: CMTime(seconds: immediateNext, preferredTimescale: 60000)
    ) == nil, "119.88Hz jitter test: tick 0.02x interval after emit must not double-fire")
    let afterSuppression = anchor + 126.0 * interval
    expect(pacer.nextIdleFrame(
        now: afterSuppression,
        hostTime: CMTime(seconds: afterSuppression, preferredTimescale: 60000)
    ) != nil, "119.88Hz jitter test: tick after double-fire suppression must recover cleanly")

    print("PASS 119.88Hz jittered idle pacing (0 skips across 120 jittered ticks + late-tick phase lock)")
}

private func testAutoSmartIdleScheduleAndInstantWake() {
    // PRD 7.2 schedule checks (never raises above target Hz).
    expect(IdleFrameRatePolicy.auto.modeWireValue == "auto", "auto modeWireValue must be 'auto'")
    expect(IdleFrameRatePolicy.off.modeWireValue == "off", "off modeWireValue must be 'off'")
    expect(IdleFrameRatePolicy.matchTarget.modeWireValue == "match_target", "matchTarget modeWireValue must be 'match_target'")
    expect(IdleFrameRatePolicy.fixed(30).modeWireValue == "fixed", "fixed modeWireValue must be 'fixed'")
    expect(IdleFrameRatePolicy(storageValue: "auto") == .auto, "parse 'auto' storage value")
    expect(IdleFrameRatePolicy(storageValue: "-2") == .auto, "parse '-2' storage value")
    expect(IdleFrameRatePolicy(storageValue: "smart") == .auto, "parse 'smart' storage value")
    expect(IdleFrameRatePolicy.auto.storageValue == "auto", "auto storageValue round-trip")

    let matrix: [(Double, Double, Double)] = [
        // 60 Hz target
        (60.0, 0.0, 60.0),
        (60.0, 0.5, 60.0),
        (60.0, 1.0, 30.0),
        (60.0, 2.0, 30.0),
        (60.0, 4.99, 30.0),
        (60.0, 5.0, 10.0),
        (60.0, 10.0, 10.0),
        (60.0, 29.99, 10.0),
        (60.0, 30.0, 2.0),
        (60.0, 35.0, 2.0),
        // 120 Hz target
        (120.0, 0.5, 120.0),
        (120.0, 2.0, 30.0),
        (120.0, 10.0, 10.0),
        (120.0, 35.0, 2.0),
        // Low target (24 Hz): never raises above target Hz
        (24.0, 0.5, 24.0),
        (24.0, 2.0, 24.0),
        (24.0, 10.0, 10.0),
        (24.0, 35.0, 2.0),
        // Very low target (1 Hz): stays at 1 Hz everywhere
        (1.0, 0.5, 1.0),
        (1.0, 2.0, 1.0),
        (1.0, 10.0, 1.0),
        (1.0, 35.0, 1.0),
    ]
    for (target, elapsed, expected) in matrix {
        let got = IdleFrameRatePolicy.auto.resolvedIdleFps(for: target, idleElapsedSeconds: elapsed)
        expect(got == expected,
               "auto policy at target=\(target) elapsed=\(elapsed)s gave \(got), expected \(expected)")
    }

    // End-to-end pacer state transitions across 0.5s -> 2s -> 10s -> 35s -> instant wake.
    let src = makeNV12Buffer(
        width: 16,
        height: 16,
        yBytesPerRow: 32,
        uvBytesPerRow: 32,
        primaries: kCVImageBufferColorPrimaries_ITU_R_709_2,
        seed: 42
    )
    defer {
        src.backingY.deallocate()
        src.backingUV.deallocate()
    }

    let pacer = IdleFramePacer(targetFrameRate: 60.0, policy: .auto)
    let t0 = 100.0
    _ = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(seconds: t0, preferredTimescale: 60000),
        now: t0
    )
    expect(!pacer.isIdlePaced && pacer.idleElapsedSeconds == 0.0, "Live frame must clear idle state")

    // 0.5s idle -> active tier (60 Hz)
    let f05 = pacer.nextIdleFrame(now: t0 + 0.5, hostTime: CMTime(seconds: t0 + 0.5, preferredTimescale: 60000))
    expect(f05 != nil, "Expected idle frame at +0.5s")
    expect(pacer.isIdlePaced, "isIdlePaced must be true once repeat frame emitted")
    expect(pacer.idleFps == 60.0, "At 0.5s auto must remain at 60 FPS, got \(pacer.idleFps)")
    expect(abs(CMTimeGetSeconds(f05!.duration) - (1.0 / 60.0)) < 0.0001, "0.5s duration must match 60 FPS")

    // 2.0s idle -> 30 FPS tier
    let f2 = pacer.nextIdleFrame(now: t0 + 2.0, hostTime: CMTime(seconds: t0 + 2.0, preferredTimescale: 60000))
    expect(f2 != nil, "Expected idle frame at +2.0s")
    expect(pacer.idleFps == 30.0, "At 2.0s auto must drop to 30 FPS, got \(pacer.idleFps)")
    expect(abs(CMTimeGetSeconds(f2!.duration) - (1.0 / 30.0)) < 0.0001, "2.0s duration must match 30 FPS")

    // 10.0s idle -> 10 FPS tier
    let f10 = pacer.nextIdleFrame(now: t0 + 10.0, hostTime: CMTime(seconds: t0 + 10.0, preferredTimescale: 60000))
    expect(f10 != nil, "Expected idle frame at +10.0s")
    expect(pacer.idleFps == 10.0, "At 10.0s auto must drop to 10 FPS, got \(pacer.idleFps)")
    expect(abs(CMTimeGetSeconds(f10!.duration) - (1.0 / 10.0)) < 0.0001, "10.0s duration must match 10 FPS")

    // 35.0s idle -> 2 FPS tier
    let f35 = pacer.nextIdleFrame(now: t0 + 35.0, hostTime: CMTime(seconds: t0 + 35.0, preferredTimescale: 60000))
    expect(f35 != nil, "Expected idle frame at +35.0s")
    expect(pacer.idleFps == 2.0, "At 35.0s auto must drop to 2 FPS, got \(pacer.idleFps)")
    expect(abs(CMTimeGetSeconds(f35!.duration) - (1.0 / 2.0)) < 0.0001, "35.0s duration must match 2 FPS")

    // Instant wake on input/cursor/recovery activity WITHOUT waiting for next 0.5s tick!
    let wakeTime = t0 + 35.05
    let speedChanged = pacer.recordActivity(now: wakeTime)
    expect(speedChanged, "Waking from 2 FPS tier must signal timer reschedule")
    expect(!pacer.isIdlePaced, "Activity wake must clear isIdlePaced immediately")
    expect(pacer.idleElapsedSeconds == 0.0, "Activity wake must reset idleElapsedSeconds to 0")
    expect(pacer.idleFps == 60.0, "Activity wake must restore active target FPS (60), got \(pacer.idleFps)")
    expect(abs(pacer.idleIntervalSeconds - (1.0 / 60.0)) < 0.0001, "Activity wake must restore 60 FPS interval")

    // Entering idle again shortly after wake starts fresh at 60 FPS (< 1.0s).
    let afterWakeIdle = pacer.nextIdleFrame(
        now: wakeTime + 0.1,
        hostTime: CMTime(seconds: wakeTime + 0.1, preferredTimescale: 60000)
    )
    expect(afterWakeIdle != nil && pacer.idleFps == 60.0, "Idle immediately after activity wake must stay at 60 FPS")

    // Also verify instant wake via a new live frame from deep idle (2 FPS).
    _ = pacer.nextIdleFrame(now: wakeTime + 35.0, hostTime: CMTime(seconds: wakeTime + 35.0, preferredTimescale: 60000))
    expect(pacer.idleFps == 2.0 && pacer.isIdlePaced, "Expected deep idle 2 FPS tier before live wake")
    let liveWakeTime = wakeTime + 35.02
    _ = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(seconds: liveWakeTime, preferredTimescale: 60000),
        now: liveWakeTime
    )
    expect(!pacer.isIdlePaced && pacer.idleElapsedSeconds == 0.0 && pacer.idleFps == 60.0,
           "New live frame must instantly wake auto pacer from 2 FPS to 60 FPS")

    print("PASS auto smart idle schedule (0.5s->target, 2s->30, 10s->10, 35s->2) and instant wake")
}

private func testOffModeRecoverySnapshotGenerationFence() {
    let pacer = IdleFramePacer(targetFrameRate: 60.0, policy: .off)
    let src = makeNV12Buffer(
        width: 16,
        height: 16,
        yBytesPerRow: 32,
        uvBytesPerRow: 32,
        primaries: kCVImageBufferColorPrimaries_ITU_R_709_2,
        seed: 23
    )
    defer {
        src.backingY.deallocate()
        src.backingUV.deallocate()
    }

    _ = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(value: 1_000, timescale: 1000),
        now: 1.0,
        generation: 7
    )
    expect(!pacer.hasPendingLiveBuffer && !pacer.hasIdleSnapshot,
           "off mode must keep idle pacing slots empty")
    expect(pacer.nextIdleFrame(now: 2.0, hostTime: CMTime(value: 2_000, timescale: 1000)) == nil,
           "off mode must emit zero periodic idle frames")
    expect(pacer.hasRecoveryFrame && pacer.currentRecoverySnapshotGeneration == 7,
           "off mode must retain one generation-tagged recovery frame")
    expect(pacer.recoveryCopyCount == 0,
           "recordLiveFrame in off mode must stay zero-copy during motion")

    // Mismatched generation must be rejected and discard the stale snapshot.
    expect(pacer.makeRecoveryKeyframeFrame(expectedGeneration: 6, now: 2.0, hostTime: CMTime(value: 2_000, timescale: 1000)) == nil,
           "mismatched generation recovery request must return nil")
    expect(!pacer.hasRecoveryFrame, "mismatched generation must invalidate stale recovery snapshot")

    // Matching generation materializes snapshot once, respects cooldown, and keeps monotonic PTS.
    _ = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(value: 2_500, timescale: 1000),
        now: 2.5,
        generation: 8
    )
    expect(pacer.materializeRecoverySnapshot(expectedGeneration: 8),
           "materializeRecoverySnapshot must succeed for matching generation")
    expect(pacer.hasMaterializedRecoverySnapshot && pacer.recoveryCopyCount == 1,
           "expected one independent recovery copy")
    let r1 = pacer.makeRecoveryKeyframeFrame(
        expectedGeneration: 8,
        now: 2.6,
        hostTime: CMTime(value: 2_600, timescale: 1000)
    )
    expect(r1 != nil && CMTimeCompare(r1!.presentationTime, CMTime(value: 2_500, timescale: 1000)) > 0,
           "matching generation recovery request must return monotonic recovery frame")
    expect(pacer.makeRecoveryKeyframeFrame(
        expectedGeneration: 8,
        now: 2.65,
        hostTime: CMTime(value: 2_650, timescale: 1000)
    ) == nil, "recovery request within cooldown must be throttled")
    let r2 = pacer.makeRecoveryKeyframeFrame(
        expectedGeneration: 8,
        now: 2.75,
        hostTime: CMTime(value: 2_750, timescale: 1000)
    )
    expect(r2 != nil && CMTimeCompare(r2!.presentationTime, r1!.presentationTime) > 0,
           "recovery request after cooldown must succeed with monotonic PTS")

    // Switching active -> off promotes existing idle snapshot without extra copy.
    pacer.updatePolicy(.fixed(60), now: 3.0)
    expect(!pacer.hasRecoveryFrame, "switching off -> active must clear recovery snapshot")
    _ = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(value: 3_000, timescale: 1000),
        now: 3.0,
        generation: 9
    )
    let idleTime = 3.0 + pacer.idleGraceSeconds + 0.005
    expect(pacer.nextIdleFrame(now: idleTime, hostTime: CMTime(seconds: idleTime, preferredTimescale: 1000)) != nil,
           "expected idle snapshot before switching to off")
    let copiesBeforeOff = pacer.copyCount
    pacer.updatePolicy(.off, now: idleTime + 0.01)
    expect(!pacer.hasPendingLiveBuffer && !pacer.hasIdleSnapshot,
           "active -> off must clear idle pacing slots")
    expect(pacer.copyCount == copiesBeforeOff && pacer.hasMaterializedRecoverySnapshot && pacer.currentRecoverySnapshotGeneration == 9,
           "active -> off must promote existing independent idle snapshot for recovery")

    pacer.invalidateCachedFrames()
    expect(!pacer.hasRecoveryFrame, "invalidateCachedFrames must clear recovery snapshot")
    print("PASS off-mode recovery snapshot generation fence (P1-09)")
}

@main
private enum IdleFramePacerTest {
    static func main() {
        testIdleFpsPolicy()
        testCustomPolicyClampingAndTargetCapping()
        testOffPolicyBehavior()
        testOffModeRecoverySnapshotGenerationFence()
        testAutoSmartIdleScheduleAndInstantWake()
        testHighRefresh120FpsCadence()
        testLiveHotPolicyUpdates()
        testPolicyPersistenceAndFallback()
        testActiveDebounceAndIdleCadence()
        testCopyOnIdleNV12DeepCopy()
        testCopyOnIdleP010DeepCopy()
        testUnsupportedFormatCopyFailureReleasesPending()
        testMonotonicPTSAndLiveFrameProtection()
        testColorProfileInvalidationAndStopReset()
        testIdleKeyframeRequest()
        testSourceDisplayRefreshRateCapping()
        testMirror60HzJitterZeroSpuriousCopyAndGracePacing()
        testJittered11988HzIdlePacing()
    }
}
