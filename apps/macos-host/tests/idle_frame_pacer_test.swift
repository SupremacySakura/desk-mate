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

    // Active 60 Hz stream with slight VSYNC jitter (16-19ms < 20.83ms grace): zero idle frames, zero copies.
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

    // Exceed grace period (>= 1.25 / 60 = 0.020833s) -> first idle frame emitted.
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
    let first = pacer.nextIdleFrame(now: 5.05, hostTime: CMTime(value: 5_050, timescale: 1000))
    expect(first != nil, "Expected idle frame before invalidation")

    // Color profile switch invalidates cached frames immediately.
    pacer.invalidateCachedFrames()
    expect(!pacer.hasPendingLiveBuffer && !pacer.hasIdleSnapshot,
           "invalidateCachedFrames must clear both pending and snapshot buffers")
    expect(pacer.nextIdleFrame(now: 5.10, hostTime: CMTime(value: 5_100, timescale: 1000)) == nil,
           "No idle frame may be emitted after color profile invalidation until a new live frame arrives")

    // New live frame arrives -> idle pacing reactivates cleanly with monotonic PTS.
    let liveAfterSwitch = pacer.recordLiveFrame(
        pixelBuffer: src.pixelBuffer,
        presentationTime: CMTime(value: 5_120, timescale: 1000),
        now: 5.12
    )
    expect(CMTimeCompare(liveAfterSwitch, first!.presentationTime) > 0,
           "PTS must stay monotonic across color profile switch")
    let resumedIdle = pacer.nextIdleFrame(now: 5.15, hostTime: CMTime(value: 5_150, timescale: 1000))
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

@main
private enum IdleFramePacerTest {
    static func main() {
        testIdleFpsPolicy()
        testActiveDebounceAndIdleCadence()
        testCopyOnIdleNV12DeepCopy()
        testCopyOnIdleP010DeepCopy()
        testUnsupportedFormatCopyFailureReleasesPending()
        testMonotonicPTSAndLiveFrameProtection()
        testColorProfileInvalidationAndStopReset()
        testIdleKeyframeRequest()
    }
}
