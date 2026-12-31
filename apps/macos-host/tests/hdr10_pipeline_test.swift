import CoreMedia
import CoreVideo
import Foundation
import VideoToolbox

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    if !condition() {
        FileHandle.standardError.write(Data("FAIL: \(message)\n".utf8))
        exit(1)
    }
}

private func testColorAndDynamicRangeResolutionMatrix() {
    // 1. Default 8-bit NV12 + Sdr8Bit -> no fallback flag.
    let nv12Sdr = ResolvedStreamColorConfig.resolve(
        codec: "hevc",
        negotiatedPixelFormat: .nv12,
        requestedColorMode: .auto,
        requestedDynamicRange: .sdr8Bit,
        sourceIsWideGamut: true,
        sourceSupportsEDR: true
    )
    expect(nv12Sdr.pixelFormat == .nv12 && nv12Sdr.effectiveDynamicRange == .sdr8Bit &&
           nv12Sdr.effectiveColorSpace == .displayP3 && !nv12Sdr.fallback8Bit,
           "NV12 + Sdr8Bit should stay 8-bit Display P3 without fallback8Bit")

    // 2. H.264 requesting 10-bit or HDR10 PQ -> forced 8-bit fallback with fallback8Bit = true.
    let h264Hdr = ResolvedStreamColorConfig.resolve(
        codec: "h264",
        negotiatedPixelFormat: .p010,
        requestedColorMode: .displayP3,
        requestedDynamicRange: .hdr10Pq,
        sourceIsWideGamut: true,
        sourceSupportsEDR: true
    )
    expect(h264Hdr.pixelFormat == .nv12 && h264Hdr.effectiveDynamicRange == .sdr8Bit && h264Hdr.fallback8Bit,
           "H.264 requesting HDR10 must fall back to 8-bit NV12 with fallback8Bit=true")

    // 3. HEVC + NV12 negotiated requesting Sdr10Bit -> forced 8-bit fallback with fallback8Bit = true.
    let hevcNv12Req10 = ResolvedStreamColorConfig.resolve(
        codec: "hevc",
        negotiatedPixelFormat: .nv12,
        requestedColorMode: .standardSrgb,
        requestedDynamicRange: .sdr10Bit,
        sourceIsWideGamut: false,
        sourceSupportsEDR: false
    )
    expect(hevcNv12Req10.pixelFormat == .nv12 && hevcNv12Req10.effectiveDynamicRange == .sdr8Bit &&
           hevcNv12Req10.effectiveColorSpace == .bt709 && hevcNv12Req10.fallback8Bit,
           "HEVC with NV12 requesting 10-bit SDR must report fallback8Bit=true")

    // 4. HEVC + P010 requesting Sdr10Bit -> stays P010 Sdr10Bit, fallback8Bit = false.
    let p010Sdr10 = ResolvedStreamColorConfig.resolve(
        codec: "hevc",
        negotiatedPixelFormat: .p010,
        requestedColorMode: .displayP3,
        requestedDynamicRange: .sdr10Bit,
        sourceIsWideGamut: true,
        sourceSupportsEDR: false
    )
    expect(p010Sdr10.pixelFormat == .p010 && p010Sdr10.effectiveDynamicRange == .sdr10Bit &&
           p010Sdr10.effectiveColorSpace == .displayP3 && !p010Sdr10.fallback8Bit &&
           p010Sdr10.diagnosticLabel.contains("10-bit SDR"),
           "HEVC + P010 + Sdr10Bit must resolve to 10-bit SDR P3 without 8-bit fallback")

    // 5. HEVC + P010 requesting Hdr10Pq on non-EDR virtual display -> smooth downgrade to Sdr10Bit (still P010, fallback8Bit = false).
    let p010NonEdr = ResolvedStreamColorConfig.resolve(
        codec: "hevc",
        negotiatedPixelFormat: .p010,
        requestedColorMode: .auto,
        requestedDynamicRange: .hdr10Pq,
        sourceIsWideGamut: true,
        sourceSupportsEDR: false
    )
    expect(p010NonEdr.pixelFormat == .p010 && p010NonEdr.effectiveDynamicRange == .sdr10Bit &&
           !p010NonEdr.fallback8Bit && p010NonEdr.diagnosticLabel.contains("10-bit SDR"),
           "Non-EDR display requesting HDR10 PQ on P010 must smoothly downgrade to 10-bit SDR")

    // 6. HEVC + P010 requesting Hdr10Pq on EDR display -> true HDR10 PQ.
    let p010Hdr = ResolvedStreamColorConfig.resolve(
        codec: "hevc",
        negotiatedPixelFormat: .p010,
        requestedColorMode: .auto,
        requestedDynamicRange: .hdr10Pq,
        sourceIsWideGamut: true,
        sourceSupportsEDR: true
    )
    expect(p010Hdr.pixelFormat == .p010 && p010Hdr.effectiveDynamicRange == .hdr10Pq &&
           !p010Hdr.fallback8Bit && p010Hdr.diagnosticLabel.contains("HDR10"),
           "EDR display requesting HDR10 PQ on P010 must resolve to true HDR10 PQ")

    // 7. Runtime Main10 fallback helper must convert P010 config into NV12 Sdr8Bit with fallback8Bit = true.
    let fallback = CapturePipeline.makeFallback8BitConfig(from: p010Hdr)
    expect(fallback.pixelFormat == .nv12 && fallback.effectiveDynamicRange == .sdr8Bit &&
           fallback.fallback8Bit && fallback.diagnosticLabel.contains("8-bit"),
           "makeFallback8BitConfig must produce NV12 Sdr8Bit with fallback8Bit=true")

    print("PASS ResolvedStreamColorConfig matrix and fallback helper")
}

private func testP010BitrateBoostAndCap() {
    let nv12Bps = VideoEncoderCore.computeTargetBitRate(
        width: 1920,
        height: 1080,
        frameRate: 60.0,
        codec: "hevc",
        qualityPreset: .standard,
        maxBitrateMbps: 0,
        pixelFormat: .nv12
    )
    let p010Bps = VideoEncoderCore.computeTargetBitRate(
        width: 1920,
        height: 1080,
        frameRate: 60.0,
        codec: "hevc",
        qualityPreset: .standard,
        maxBitrateMbps: 0,
        pixelFormat: .p010
    )
    expect(p010Bps > nv12Bps && p010Bps <= 45_000_000,
           "P010 bitrate (\(p010Bps)) must exceed NV12 (\(nv12Bps)) while respecting 45 Mbps standard auto cap")

    let highResP010Bps = VideoEncoderCore.computeTargetBitRate(
        width: 3840,
        height: 2160,
        frameRate: 120.0,
        codec: "hevc",
        qualityPreset: .textSharp,
        maxBitrateMbps: 0,
        pixelFormat: .p010
    )
    expect(highResP010Bps == 100_000_000,
           "High-res textSharp P010 auto bitrate must clamp at 100 Mbps cap (got \(highResP010Bps))")

    let manual150Bps = VideoEncoderCore.computeTargetBitRate(
        width: 3840,
        height: 2160,
        frameRate: 120.0,
        codec: "hevc",
        qualityPreset: .textSharp,
        maxBitrateMbps: 150,
        pixelFormat: .p010
    )
    expect(manual150Bps == 150_000_000,
           "Manual maxBitrateMbps=150 must resolve to 150 Mbps (got \(manual150Bps))")

    let manualClampedBps = VideoEncoderCore.computeTargetBitRate(
        width: 3840,
        height: 2160,
        frameRate: 120.0,
        codec: "hevc",
        qualityPreset: .textSharp,
        maxBitrateMbps: 200,
        pixelFormat: .p010
    )
    expect(manualClampedBps == 150_000_000,
           "Manual maxBitrateMbps=200 must clamp to 150 Mbps ceiling (got \(manualClampedBps))")

    let dynamic150Bps = VideoEncoderCore.effectiveDynamicBitrateBps(
        requestedKbps: 200_000,
        width: 3840,
        height: 2160,
        frameRate: 120.0,
        codec: "hevc",
        qualityPreset: .textSharp,
        maxBitrateMbps: 150,
        pixelFormat: .p010
    )
    expect(dynamic150Bps == 150_000_000,
           "Dynamic ABR with maxBitrateMbps=150 must clamp to 150 Mbps ceiling (got \(dynamic150Bps))")

    print("PASS P010 bitrate boost, 100 Mbps textSharp auto cap, and 150 Mbps ceiling guard")
}

private func testVirtualDisplaySafeEDRProbe() {
    let supported = DMVirtualDisplaySession.probeEDRCapability()
    print("INFO DMVirtualDisplaySession.probeEDRCapability() = \(supported)")
    print("PASS DMVirtualDisplaySession safe EDR probe (no crash)")
}

private func testHardwareMain10ProbeAndEncodeSmoke() {
    let firstProbe = VideoEncoderCore.supportsHardwareMain10()
    let secondProbe = VideoEncoderCore.supportsHardwareMain10()
    expect(firstProbe == secondProbe, "supportsHardwareMain10() cached result must be deterministic")
    print("INFO VideoEncoderCore.supportsHardwareMain10() = \(firstProbe)")

    guard firstProbe else {
        print("PASS hardware Main10 probe returned false on this host (software fallback strictly disabled)")
        return
    }

    let semaphore = DispatchSemaphore(value: 0)
    var receivedFrame: EncodedFrame?
    var failureMessage: String?

    do {
        let encoder = try VideoEncoderCore(
            codec: "hevc",
            width: 320,
            height: 180,
            frameRate: 60.0,
            qualityPreset: .standard,
            maxBitrateMbps: 0,
            effectiveColorSpace: .displayP3,
            pixelFormat: .p010,
            dynamicRangeMode: .hdr10Pq,
            onFrame: { frame in
                if receivedFrame == nil {
                    receivedFrame = frame
                    semaphore.signal()
                }
            },
            onFailure: { msg in
                failureMessage = msg
                semaphore.signal()
            }
        )
        defer { encoder.stop() }

        var pixelBuffer: CVPixelBuffer?
        let attrs: [String: Any] = [
            kCVPixelBufferIOSurfacePropertiesKey as String: [:] as [String: Any],
        ]
        let status = CVPixelBufferCreate(
            kCFAllocatorDefault,
            320,
            180,
            kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange,
            attrs as CFDictionary,
            &pixelBuffer
        )
        expect(status == kCVReturnSuccess && pixelBuffer != nil, "Failed to allocate P010 smoke pixel buffer")
        let buf = pixelBuffer!
        CVBufferSetAttachment(buf, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_2020, .shouldPropagate)
        CVBufferSetAttachment(buf, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ, .shouldPropagate)
        CVBufferSetAttachment(buf, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_2020, .shouldPropagate)

        encoder.requestKeyframe()
        try encoder.encode(
            pixelBuffer: buf,
            presentationTime: CMTime(value: 1, timescale: 60),
            duration: CMTime(value: 1, timescale: 60)
        )
        let waited = semaphore.wait(timeout: .now() + 3.0)
        expect(waited == .success, "Timed out waiting for P010 HEVC Main10 encoded keyframe")
        expect(failureMessage == nil, "Unexpected encoder failure: \(failureMessage ?? "")")
        guard let frame = receivedFrame else {
            expect(false, "Missing encoded P010 frame")
            return
        }
        expect(frame.keyframe, "First P010 encoded frame must be a keyframe")
        expect(frame.annexB.count > 16, "Encoded P010 Annex-B payload unexpectedly small: \(frame.annexB.count)")
        let prefix = Array(frame.annexB.prefix(4))
        expect(prefix == [0x00, 0x00, 0x00, 0x01], "Encoded P010 frame must start with Annex-B start code")
        print("PASS hardware HEVC Main10 P010 BT.2020/PQ keyframe smoke test (\(frame.annexB.count) bytes)")
    } catch {
        expect(false, "Hardware Main10 smoke encode failed despite probe=true: \(error)")
    }
}

private func testPixelFormatStateMachineAndUnknownDynamicRange() {
    // Scenario A (P1-1): Initial handshake negotiated P010 while requestedDynamicRange == .sdr8Bit
    // and CapturePipeline is running on .nv12 -> tick() requests link downgrade to NV12 and must NOT restart capture.
    let actionA = PixelFormatTransitionPlanner.planTick(
        negotiatedPixelFormat: .p010,
        activeCapturePixelFormat: .nv12,
        requestedDynamicRange: .sdr8Bit,
        isReconfiguring: false,
        runtimeMain10FallbackLatched: false
    )
    expect(actionA == .requestLinkDowngradeToNv12,
           "Scenario A: P010 negotiated with Sdr8Bit on NV12 must request NV12 downgrade, not restart capture (got \(actionA))")

    // Scenario B (P1-2): Currently NV12 receives SetColorProfile(Hdr10Pq) -> only requests reconfigure(P010),
    // does NOT switch encoder prematurely; while isReconfiguring == true, tick() suppresses restart;
    // once StreamCommitted completes (isReconfiguring == false && negotiated == .p010), triggers one restart into P010.
    var requestedFormats: [StreamPixelFormat] = []
    let planB = PixelFormatTransitionPlanner.planColorProfileUpdate(
        requestedDynamicRangeRaw: DynamicRangeMode.hdr10Pq.rawValue,
        currentPixelFormat: .nv12,
        isReconfiguring: false,
        requestPixelFormatReconfigure: { desired in
            requestedFormats.append(desired)
            return true
        }
    )
    expect(requestedFormats == [.p010] &&
           planB.requestedRange == .hdr10Pq &&
           !planB.unknownFallback8Bit &&
           planB.action == .waitForPixelFormatReconfigure(desired: .p010),
           "Scenario B: NV12 -> Hdr10Pq must initiate P010 reconfigure and wait for StreamCommitted")

    let tickWhileReconfiguring = PixelFormatTransitionPlanner.planTick(
        negotiatedPixelFormat: .p010,
        activeCapturePixelFormat: .nv12,
        requestedDynamicRange: .hdr10Pq,
        isReconfiguring: true,
        runtimeMain10FallbackLatched: false
    )
    expect(tickWhileReconfiguring == .none,
           "Scenario B: tick() must suppress capture restart while SessionState::Reconfiguring")

    let tickAfterCommit = PixelFormatTransitionPlanner.planTick(
        negotiatedPixelFormat: .p010,
        activeCapturePixelFormat: .nv12,
        requestedDynamicRange: .hdr10Pq,
        isReconfiguring: false,
        runtimeMain10FallbackLatched: false
    )
    expect(tickAfterCommit == .restartCapture,
           "Scenario B: once StreamCommitted completes with P010, tick() must trigger one clean restartCapture")

    // Also verify rejected reconfigure (e.g. peer lacks P010 or H.264) applies immediately with fallback8Bit = true.
    let planBRejected = PixelFormatTransitionPlanner.planColorProfileUpdate(
        requestedDynamicRangeRaw: DynamicRangeMode.hdr10Pq.rawValue,
        currentPixelFormat: .nv12,
        isReconfiguring: false,
        requestPixelFormatReconfigure: { _ in false }
    )
    expect(planBRejected.action == .applyImmediately(pixelFormat: .nv12, forceFallback8Bit: true),
           "Scenario B (rejected): rejected P010 reconfigure must apply immediately on NV12 with forceFallback8Bit=true")

    // Scenario C (P1-1/P1-3): Runtime Main10 fallback latched -> even if link is still P010,
    // tick() must NOT retry P010 and must only request NV12 downgrade until latch clears on new colorRev.
    let tickLatched = PixelFormatTransitionPlanner.planTick(
        negotiatedPixelFormat: .p010,
        activeCapturePixelFormat: .nv12,
        requestedDynamicRange: .hdr10Pq,
        isReconfiguring: false,
        runtimeMain10FallbackLatched: true
    )
    expect(tickLatched == .requestLinkDowngradeToNv12,
           "Scenario C: latched runtime Main10 fallback must block P010 retry and request NV12 downgrade")

    // Scenario D (P2-2a): Unknown future dynamic_range_mode (e.g. 5) folds to .sdr8Bit with fallback8Bit = true.
    let decodedUnknown = ResolvedStreamColorConfig.decodeDynamicRangeMode(5)
    expect(decodedUnknown.mode == .sdr8Bit && decodedUnknown.unknownFallback8Bit,
           "Scenario D: unknown dynamic_range_mode=5 must decode to .sdr8Bit with unknownFallback8Bit=true")

    let planUnknown = PixelFormatTransitionPlanner.planColorProfileUpdate(
        requestedDynamicRangeRaw: 5,
        currentPixelFormat: .nv12,
        isReconfiguring: false,
        requestPixelFormatReconfigure: { _ in
            expect(false, "Scenario D: NV12 with unknown dynamic_range_mode must not trigger pixel format reconfigure")
            return false
        }
    )
    expect(planUnknown.requestedRange == .sdr8Bit &&
           planUnknown.unknownFallback8Bit &&
           planUnknown.action == .applyImmediately(pixelFormat: .nv12, forceFallback8Bit: true),
           "Scenario D: unknown dynamic_range_mode on NV12 must apply immediately with forceFallback8Bit=true")

    let resolvedUnknown = ResolvedStreamColorConfig.resolve(
        codec: "hevc",
        negotiatedPixelFormat: .p010,
        requestedColorMode: .displayP3,
        requestedDynamicRange: decodedUnknown.mode,
        sourceIsWideGamut: true,
        sourceSupportsEDR: true,
        forceFallback8Bit: decodedUnknown.unknownFallback8Bit
    )
    expect(resolvedUnknown.pixelFormat == .nv12 &&
           resolvedUnknown.effectiveDynamicRange == .sdr8Bit &&
           resolvedUnknown.fallback8Bit,
           "Scenario D: ResolvedStreamColorConfig with forceFallback8Bit=true must resolve to NV12 Sdr8Bit with fallback8Bit=true")

    // Scenario E (Path A / P1-NEW-1): Initial P010 -> Nv12 downgrade in-flight (isReconfiguring == true,
    // negotiated still P010) receives SetColorProfile(Hdr10Pq) -> must defer without calling reconfigure or
    // switching encoder; once StreamCommitted(Nv12) completes, replaying triggers waitForPixelFormatReconfigure(.p010);
    // once StreamCommitted(P010) completes, planTick triggers restartCapture.
    var scenarioEReconfigCalls: [StreamPixelFormat] = []
    let planEDeferred = PixelFormatTransitionPlanner.planColorProfileUpdate(
        requestedDynamicRangeRaw: DynamicRangeMode.hdr10Pq.rawValue,
        currentPixelFormat: .p010,
        isReconfiguring: true,
        requestPixelFormatReconfigure: { desired in
            scenarioEReconfigCalls.append(desired)
            return true
        }
    )
    expect(planEDeferred.requestedRange == .hdr10Pq &&
           !planEDeferred.unknownFallback8Bit &&
           planEDeferred.action == .deferUntilReconfigureCompletes &&
           scenarioEReconfigCalls.isEmpty,
           "Scenario E: SetColorProfile(Hdr10Pq) during P010->Nv12 reconfigure must defer without calling reconfigure")

    let planEReplay = PixelFormatTransitionPlanner.planColorProfileUpdate(
        requestedDynamicRangeRaw: DynamicRangeMode.hdr10Pq.rawValue,
        currentPixelFormat: .nv12,
        isReconfiguring: false,
        requestPixelFormatReconfigure: { desired in
            scenarioEReconfigCalls.append(desired)
            return true
        }
    )
    expect(planEReplay.action == .waitForPixelFormatReconfigure(desired: .p010) &&
           scenarioEReconfigCalls == [.p010],
           "Scenario E: after StreamCommitted(Nv12), replaying deferred Hdr10Pq must request P010 reconfigure")

    let tickEAfterP010Commit = PixelFormatTransitionPlanner.planTick(
        negotiatedPixelFormat: .p010,
        activeCapturePixelFormat: .nv12,
        requestedDynamicRange: .hdr10Pq,
        isReconfiguring: false,
        runtimeMain10FallbackLatched: false
    )
    expect(tickEAfterP010Commit == .restartCapture,
           "Scenario E: after StreamCommitted(P010), planTick must trigger restartCapture into P010")

    // Scenario F (Path B / P1-NEW-1): Nv12 in-flight reconfigure receives SetColorProfile(Hdr10Pq) when peer does not
    // support P010 -> defers while isReconfiguring == true; once reconfigure completes, calls reconfigure(.p010) once
    // (returns false) and falls back immediately to NV12 with forceFallback8Bit=true; subsequent planTick returns .none.
    var scenarioFReconfigCalls: [StreamPixelFormat] = []
    let planFDeferred = PixelFormatTransitionPlanner.planColorProfileUpdate(
        requestedDynamicRangeRaw: DynamicRangeMode.hdr10Pq.rawValue,
        currentPixelFormat: .nv12,
        isReconfiguring: true,
        requestPixelFormatReconfigure: { desired in
            scenarioFReconfigCalls.append(desired)
            return false
        }
    )
    expect(planFDeferred.action == .deferUntilReconfigureCompletes && scenarioFReconfigCalls.isEmpty,
           "Scenario F: SetColorProfile(Hdr10Pq) during NV12 reconfigure must defer without premature rejection")

    let planFReplay = PixelFormatTransitionPlanner.planColorProfileUpdate(
        requestedDynamicRangeRaw: DynamicRangeMode.hdr10Pq.rawValue,
        currentPixelFormat: .nv12,
        isReconfiguring: false,
        requestPixelFormatReconfigure: { desired in
            scenarioFReconfigCalls.append(desired)
            return false
        }
    )
    expect(scenarioFReconfigCalls == [.p010] &&
           planFReplay.action == .applyImmediately(pixelFormat: .nv12, forceFallback8Bit: true),
           "Scenario F: after reconfigure completes, peer rejecting P010 must apply immediately with fallback8Bit=true")

    let tickFAfterReject = PixelFormatTransitionPlanner.planTick(
        negotiatedPixelFormat: .nv12,
        activeCapturePixelFormat: .nv12,
        requestedDynamicRange: .hdr10Pq,
        isReconfiguring: false,
        runtimeMain10FallbackLatched: false
    )
    expect(tickFAfterReject == .none,
           "Scenario F: subsequent planTick on steady NV12 must return .none")

    // Scenario G (Path C / P1-NEW-1): Nv12 -> P010 upgrade in-flight recovery starts on NV12 with fallback8Bit=true
    // solely because negotiated == .nv12 (NOT a runtime Main10 encoder/SCStream failure), so
    // runtimeMain10FallbackLatched stays false -> after StreamCommitted(P010), planTick restarts into P010.
    // Contrast with a real runtime Main10 failure (runtimeMain10FallbackLatched == true) -> requests NV12 downgrade.
    let recoveryConfigWhileNv12 = ResolvedStreamColorConfig.resolve(
        codec: "hevc",
        negotiatedPixelFormat: .nv12,
        requestedColorMode: .auto,
        requestedDynamicRange: .hdr10Pq,
        sourceIsWideGamut: true,
        sourceSupportsEDR: true
    )
    expect(recoveryConfigWhileNv12.pixelFormat == .nv12 && recoveryConfigWhileNv12.fallback8Bit,
           "Scenario G: NV12 recovery while requesting Hdr10Pq reports fallback8Bit=true without runtime Main10 failure")
    let tickGAfterP010Commit = PixelFormatTransitionPlanner.planTick(
        negotiatedPixelFormat: .p010,
        activeCapturePixelFormat: .nv12,
        requestedDynamicRange: .hdr10Pq,
        isReconfiguring: false,
        runtimeMain10FallbackLatched: false
    )
    expect(tickGAfterP010Commit == .restartCapture,
           "Scenario G: without runtime Main10 latch, StreamCommitted(P010) must trigger restartCapture into P010")
    let tickGTrueRuntimeFallback = PixelFormatTransitionPlanner.planTick(
        negotiatedPixelFormat: .p010,
        activeCapturePixelFormat: .nv12,
        requestedDynamicRange: .hdr10Pq,
        isReconfiguring: false,
        runtimeMain10FallbackLatched: true
    )
    expect(tickGTrueRuntimeFallback == .requestLinkDowngradeToNv12,
           "Scenario G: true runtime Main10 failure latch must request NV12 downgrade instead of restarting into P010")

    print("PASS PixelFormatTransitionPlanner scenarios A-G and unknown dynamic_range_mode fallback")
}

private func testHdrMetadataInsertionModePolicy() {
    let hdr10Mode = VideoEncoderCore.hdrMetadataInsertionMode(
        for: .hdr10Pq, isP010Main10: true)
    expect(hdr10Mode != nil && CFEqual(hdr10Mode!, kVTHDRMetadataInsertionMode_None),
           "HDR10 PQ Main10 must use kVTHDRMetadataInsertionMode_None to avoid dynamic SEI/spontaneous IDR stalls")
    expect(VideoEncoderCore.hdrMetadataInsertionMode(for: .hdr10Pq, isP010Main10: false) == nil,
           "HDR10 PQ without P010 Main10 must not set HDR metadata insertion mode")
    expect(VideoEncoderCore.hdrMetadataInsertionMode(for: .sdr8Bit, isP010Main10: true) == nil,
           "SDR 8-bit must not set HDR metadata insertion mode")
    expect(VideoEncoderCore.hdrMetadataInsertionMode(for: .sdr10Bit, isP010Main10: true) == nil,
           "SDR 10-bit must not set HDR metadata insertion mode")
    print("PASS VideoEncoderCore.hdrMetadataInsertionMode policy")
}

private func testAnnexBLengthPrefixedConversion() {
    func makeLengthPrefixed(_ nalPayloads: [Data], headerLength: Int = 4) -> Data {
        var out = Data()
        for payload in nalPayloads {
            var len = payload.count
            var prefix = [UInt8](repeating: 0, count: headerLength)
            for i in stride(from: headerLength - 1, through: 0, by: -1) {
                prefix[i] = UInt8(len & 0xFF)
                len >>= 8
            }
            out.append(contentsOf: prefix)
            out.append(payload)
        }
        return out
    }

    func makeExpectedAnnexB(_ nalPayloads: [Data]) -> Data {
        var out = Data()
        for payload in nalPayloads {
            out.append(AnnexB.startCode)
            out.append(payload)
        }
        return out
    }

    // Single NAL lengths that previously collided with 00 00 00 01 (len=1) or 00 00 01 XX (256..511),
    // including pseudo-VPS/SPS/PPS (320/322/324), static fill frames (479/483/501/511), and boundary 512.
    let singleLengths = [1, 256, 320, 322, 324, 479, 483, 501, 511, 512]
    for length in singleLengths {
        var payload = Data(count: length)
        for i in 0..<length {
            payload[i] = UInt8((i * 37 + length) & 0xFF)
        }
        // Set realistic HEVC P-frame header (TRAIL_R = 1 -> 0x02 0x01) when length >= 2.
        if length >= 2 {
            payload[0] = 0x02
            payload[1] = 0x01
        }
        let input = makeLengthPrefixed([payload], headerLength: 4)
        let expected = makeExpectedAnnexB([payload])
        do {
            let converted = try AnnexB.convertLengthPrefixed(input, nalUnitHeaderLength: 4)
            expect(converted == expected,
                   "Single NAL length \(length) must convert to 00 00 00 01 + exact payload (got \(converted.count) bytes, expected \(expected.count))")
        } catch {
            expect(false, "Single NAL length \(length) threw unexpected error: \(error)")
        }
    }

    // Multi-NAL access unit: first NAL in 256...511 followed by a second NAL.
    let firstNal = Data((0..<483).map { UInt8(($0 + 7) & 0xFF) })
    let secondNal = Data((0..<128).map { UInt8(($0 * 13 + 3) & 0xFF) })
    let multiInput = makeLengthPrefixed([firstNal, secondNal], headerLength: 4)
    let multiExpected = makeExpectedAnnexB([firstNal, secondNal])
    do {
        let converted = try AnnexB.convertLengthPrefixed(multiInput, nalUnitHeaderLength: 4)
        expect(converted == multiExpected,
               "Multi-NAL (483 + 128) must replace both length prefixes with 00 00 00 01 and preserve payloads")
    } catch {
        expect(false, "Multi-NAL conversion threw unexpected error: \(error)")
    }

    // Single-pass Annex-B conversion with prefix (keyframe) and without prefix (P-frame)
    // must match two-pass header + convertLengthPrefixed output bit-for-bit.
    let vpsSpsPpsHeader = AnnexB.startCode + Data([0x40, 0x01, 0x0C, 0x01]) +
        AnnexB.startCode + Data([0x42, 0x01, 0x01, 0x01])
    do {
        let legacyPFrame = try AnnexB.convertLengthPrefixed(multiInput, nalUnitHeaderLength: 4)
        let singlePassPFrame = try multiInput.withUnsafeBytes { raw in
            try AnnexB.convertLengthPrefixed(
                bytes: raw.bindMemory(to: UInt8.self),
                nalUnitHeaderLength: 4,
                prefix: nil
            )
        }
        expect(singlePassPFrame == legacyPFrame,
               "Single-pass P-frame Annex-B conversion must match bit-for-bit")

        var legacyKeyFrame = Data()
        legacyKeyFrame.reserveCapacity(vpsSpsPpsHeader.count + legacyPFrame.count)
        legacyKeyFrame.append(vpsSpsPpsHeader)
        legacyKeyFrame.append(legacyPFrame)
        let singlePassKeyFrame = try multiInput.withUnsafeBytes { raw in
            try AnnexB.convertLengthPrefixed(
                bytes: raw.bindMemory(to: UInt8.self),
                nalUnitHeaderLength: 4,
                prefix: vpsSpsPpsHeader
            )
        }
        expect(singlePassKeyFrame == legacyKeyFrame,
               "Single-pass keyframe Annex-B conversion with header prefix must match bit-for-bit")
    } catch {
        expect(false, "Single-pass Annex-B conversion threw unexpected error: \(error)")
    }

    // Error paths: truncated length prefix, zero-length NAL, out-of-bounds length.
    do {
        _ = try AnnexB.convertLengthPrefixed(Data([0x00, 0x00, 0x01]), nalUnitHeaderLength: 4)
        expect(false, "Truncated length prefix must throw truncatedNALLength")
    } catch AnnexBError.truncatedNALLength {
        // expected
    } catch {
        expect(false, "Expected truncatedNALLength, got \(error)")
    }

    do {
        _ = try AnnexB.convertLengthPrefixed(Data([0x00, 0x00, 0x00, 0x00]), nalUnitHeaderLength: 4)
        expect(false, "Zero-length NAL must throw zeroLengthNALUnit")
    } catch AnnexBError.zeroLengthNALUnit {
        // expected
    } catch {
        expect(false, "Expected zeroLengthNALUnit, got \(error)")
    }

    do {
        _ = try AnnexB.convertLengthPrefixed(Data([0x00, 0x00, 0x01, 0xE3, 0x02, 0x01]), nalUnitHeaderLength: 4)
        expect(false, "Out-of-bounds NAL length (483 > 2) must throw invalidNALLength")
    } catch AnnexBError.invalidNALLength {
        // expected
    } catch {
        expect(false, "Expected invalidNALLength, got \(error)")
    }

    print("PASS AnnexB.convertLengthPrefixed 256..511/1/multi-NAL/error-path regression tests")
}

private func testAbrAndBitrateHotUpdate() {
    // 1. User maxBitrateMbps cap must bound ABR target bitrate.
    let capped = VideoEncoderCore.effectiveDynamicBitrateBps(
        requestedKbps: 80_000,
        width: 2560,
        height: 1600,
        frameRate: 60.0,
        codec: "hevc",
        qualityPreset: .textSharp,
        maxBitrateMbps: 20,
        pixelFormat: .nv12
    )
    expect(capped == 20_000_000, "ABR must respect user maxBitrateMbps=20 cap, got \(capped)")

    let lowered = VideoEncoderCore.effectiveDynamicBitrateBps(
        requestedKbps: 10_000,
        width: 2560,
        height: 1600,
        frameRate: 60.0,
        codec: "hevc",
        qualityPreset: .standard,
        maxBitrateMbps: 20,
        pixelFormat: .nv12
    )
    expect(lowered == 10_000_000, "ABR below user cap should follow requested bitrate, got \(lowered)")

    let floored = VideoEncoderCore.effectiveDynamicBitrateBps(
        requestedKbps: 1_000,
        width: 1920,
        height: 1080,
        frameRate: 60.0,
        codec: "hevc",
        qualityPreset: .standard,
        maxBitrateMbps: 20,
        pixelFormat: .nv12
    )
    expect(floored == 4_000_000, "ABR must floor at 4 Mbps, got \(floored)")

    // 2. Auto mode (maxBitrateMbps == 0) coordinates with preset target ceiling.
    let stdAutoTarget = VideoEncoderCore.computeTargetBitRate(
        width: 2560,
        height: 1600,
        frameRate: 60.0,
        codec: "hevc",
        qualityPreset: .standard,
        maxBitrateMbps: 0,
        pixelFormat: .nv12
    )
    let stdAbrAuto = VideoEncoderCore.effectiveDynamicBitrateBps(
        requestedKbps: 100_000,
        width: 2560,
        height: 1600,
        frameRate: 60.0,
        codec: "hevc",
        qualityPreset: .standard,
        maxBitrateMbps: 0,
        pixelFormat: .nv12
    )
    expect(stdAbrAuto == stdAutoTarget, "auto-mode ABR must match preset target ceiling")

    let sharpAutoTarget = VideoEncoderCore.computeTargetBitRate(
        width: 2560,
        height: 1600,
        frameRate: 60.0,
        codec: "hevc",
        qualityPreset: .textSharp,
        maxBitrateMbps: 0,
        pixelFormat: .nv12
    )
    let sharpAbrAuto = VideoEncoderCore.effectiveDynamicBitrateBps(
        requestedKbps: 100_000,
        width: 2560,
        height: 1600,
        frameRate: 60.0,
        codec: "hevc",
        qualityPreset: .textSharp,
        maxBitrateMbps: 0,
        pixelFormat: .nv12
    )
    expect(sharpAbrAuto == sharpAutoTarget && sharpAbrAuto > stdAbrAuto,
           "textSharp auto ABR ceiling should exceed standard ceiling")

    // 3. Live VideoEncoderCore hot bitrate update, ABR cap enforcement,
    //    20.1 -> 20.0 Mbps exact write (no coarse skip), partial VT failure
    //    cache invalidation, and stopped failure reporting.
    do {
        let encoder = try VideoEncoderCore(
            codec: "hevc",
            width: 1280,
            height: 720,
            frameRate: 60.0,
            qualityPreset: .standard,
            maxBitrateMbps: 0,
            effectiveColorSpace: .bt709,
            pixelFormat: .nv12,
            dynamicRangeMode: .sdr8Bit,
            onFrame: { _ in },
            onFailure: { _ in }
        )
        expect(encoder.updateStreamBitrateConfig(preset: .standard, maxBitrateMbps: 25),
               "online bitrate-only hot update must succeed")
        expect(encoder.targetBitRateBps == 25_000_000,
               "targetBitRateBps must update to 25 Mbps after hot update")
        expect(encoder.updateDynamicBitrate(kbps: 80_000),
               "ABR update clamped to cap must succeed")
        expect(encoder.targetBitRateBps == 25_000_000,
               "ABR update must remain clamped to maxBitrateMbps=25")
        expect(encoder.updateDynamicBitrate(kbps: 12_000),
               "ABR decrease within cap must succeed")
        expect(encoder.targetBitRateBps == 12_000_000,
               "ABR decrease must update targetBitRateBps to 12 Mbps")

        // Verify 20.1 Mbps -> 20.0 Mbps is NOT skipped by coarse delta dedup,
        // closed-loop Quality is written alongside AverageBitRate, and DataRateLimits /
        // ConstantBitRate / EnableLowLatencyRateControl are NEVER written.
        var avgWrites: [Int] = []
        var qualityWrites: [Double] = []
        var forbiddenRateControlWrites: [CFString] = []
        var failNextQuality = false
        let enableLowLatencyRateControlKey = "EnableLowLatencyRateControl" as CFString
        encoder.propertySetterForTesting = { _, key, value in
            if key == kVTCompressionPropertyKey_DataRateLimits ||
               key == kVTCompressionPropertyKey_ConstantBitRate ||
               key == enableLowLatencyRateControlKey {
                forbiddenRateControlWrites.append(key)
                return noErr
            }
            if key == kVTCompressionPropertyKey_AverageBitRate,
               let num = value as? NSNumber {
                avgWrites.append(num.intValue)
                return noErr
            }
            if key == kVTCompressionPropertyKey_Quality,
               let num = value as? NSNumber {
                qualityWrites.append(num.doubleValue)
                return failNextQuality ? kVTParameterErr : noErr
            }
            return noErr
        }
        expect(encoder.updateDynamicBitrate(kbps: 20_100),
               "setting 20.1 Mbps must succeed")
        expect(avgWrites.last == 20_100_000,
               "expected exact 20.1 Mbps AverageBitRate write")
        expect(qualityWrites.count == 1 && qualityWrites.last! >= 0.15 && qualityWrites.last! <= 0.78,
               "expected bounded Quality write for 20.1 Mbps, got \(qualityWrites)")
        expect(encoder.updateDynamicBitrate(kbps: 20_000),
               "lowering 20.1 -> 20.0 Mbps must succeed")
        expect(avgWrites.last == 20_000_000,
               "20.1 -> 20.0 Mbps must NOT be skipped by coarse dedup")

        // Partial VT failure: AverageBitRate succeeds, Quality fails.
        // Cache MUST be invalidated so retrying the exact same target writes again.
        failNextQuality = true
        let writesBeforePartialFail = avgWrites.count
        let qCountBeforePartialFail = qualityWrites.count
        expect(!encoder.updateStreamBitrateConfig(preset: .textSharp, maxBitrateMbps: 19),
               "partial VT failure (AverageBitRate ok, Quality failed) must return false")
        expect(avgWrites.count == writesBeforePartialFail + 1,
               "partial failure should have attempted AverageBitRate write")
        expect(!encoder.hasSyncedBitRateCache,
               "partial VT failure must invalidate appliedBitRateBps cache")
        failNextQuality = false
        expect(encoder.updateStreamBitrateConfig(preset: .textSharp, maxBitrateMbps: 19),
               "retry after partial failure must succeed")
        expect(avgWrites.count == writesBeforePartialFail + 2 && avgWrites.last == 19_000_000,
               "retry after partial failure must re-write 19 Mbps (no stale dedup)")
        expect(qualityWrites.count == qCountBeforePartialFail + 2,
               "retry after partial failure must re-write Quality for 19 Mbps")
        expect(encoder.hasSyncedBitRateCache,
               "successful retry restores synced cache")
        expect(forbiddenRateControlWrites.isEmpty,
               "DataRateLimits / ConstantBitRate / EnableLowLatencyRateControl must never be set (got \(forbiddenRateControlWrites))")
        encoder.propertySetterForTesting = nil

        // Color candidate rebuild concurrent bitrate reduction (40 -> 18 Mbps).
        let candidate = try VideoEncoderCore(
            codec: "hevc",
            width: 1280,
            height: 720,
            frameRate: 60.0,
            qualityPreset: .standard,
            maxBitrateMbps: 40,
            effectiveColorSpace: .bt709,
            pixelFormat: .nv12,
            dynamicRangeMode: .sdr8Bit,
            onFrame: { _ in },
            onFailure: { _ in }
        )
        let reconciled = CapturePipeline.reconcileCandidateBitrate(
            candidate: candidate,
            builtPreset: .standard,
            builtMaxBitrateMbps: 40,
            desiredPreset: .standard,
            desiredMaxBitrateMbps: 18
        )
        expect(reconciled.appliedMaxBitrateMbps == 18 && candidate.targetBitRateBps == 18_000_000,
               "in-flight color candidate must reconcile to concurrent bitrate drop 18 Mbps")
        candidate.stop()

        // Startup await window receiving unknown dynamic range raw 255 must replay
        // raw 255 and suppress the stale initial Ack.
        let startupPlan = StartupConfigSyncPlan.evaluate(
            startQualityRevision: 0,
            currentQualityRevision: 1,
            startQualityPreset: .standard,
            currentQualityPreset: .standard,
            startMaxBitrateMbps: 0,
            currentMaxBitrateMbps: 22,
            startColorProfileRevision: 0,
            currentColorProfileRevision: 1,
            startColorProfileMode: .auto,
            currentColorProfileMode: .auto,
            startDynamicRangeRaw: DynamicRangeMode.sdr8Bit.rawValue,
            currentDynamicRangeRaw: 255,
            startDynamicRangeMode: .sdr8Bit,
            currentDynamicRangeMode: .sdr8Bit,
            startForceFallback8Bit: false,
            currentForceFallback8Bit: true
        )
        expect(startupPlan.qualityChanged, "startup quality revision bump must replay")
        expect(startupPlan.colorChanged, "startup raw 255 change must replay")
        expect(startupPlan.dynamicRangeRawToReplay == 255,
               "startup replay must preserve unknown dynamic range raw 255")
        expect(!startupPlan.shouldSendInitialAck,
               "stale initial color_profile_ack must be suppressed when color changed during startup")
        let replayColorPlan = PixelFormatTransitionPlanner.planColorProfileUpdate(
            requestedDynamicRangeRaw: startupPlan.dynamicRangeRawToReplay,
            currentPixelFormat: .nv12,
            isReconfiguring: false,
            requestPixelFormatReconfigure: { _ in false }
        )
        expect(replayColorPlan.unknownFallback8Bit,
               "replaying raw 255 must keep unknownFallback8Bit == true")

        encoder.stop()
        expect(!encoder.updateDynamicBitrate(kbps: 18_000),
               "ABR update on stopped encoder must return false")
        expect(encoder.targetBitRateBps == 19_000_000,
               "failed ABR update must not mutate configuredBitRate")

        // R3 AC7: Init-time Quality failure must NOT pre-fill appliedBitRateBps cache,
        // createSession must write Quality + PrioritizeEncodingSpeedOverQuality=true
        // and NEVER write DataRateLimits/ConstantBitRate/EnableLowLatencyRateControl, and
        // the first same-value ABR call must genuinely re-write AverageBitRate + Quality.
        var initOptionalKeys: [CFString] = []
        let initFailEncoder = try VideoEncoderCore(
            codec: "hevc",
            width: 1280,
            height: 720,
            frameRate: 60,
            qualityPreset: .textSharp,
            maxBitrateMbps: 20,
            initPropertySetterForTesting: { session, key, value in
                initOptionalKeys.append(key)
                if key == kVTCompressionPropertyKey_Quality {
                    return -12902
                }
                return VTSessionSetProperty(session, key: key, value: value)
            },
            onFrame: { _ in },
            onFailure: { _ in }
        )
        expect(initOptionalKeys.contains(kVTCompressionPropertyKey_Quality) &&
               initOptionalKeys.contains(kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality),
               "createSession must write Quality and PrioritizeEncodingSpeedOverQuality (got \(initOptionalKeys))")
        expect(!initOptionalKeys.contains(kVTCompressionPropertyKey_DataRateLimits) &&
               !initOptionalKeys.contains(kVTCompressionPropertyKey_ConstantBitRate) &&
               !initOptionalKeys.contains(enableLowLatencyRateControlKey),
               "createSession must never write DataRateLimits/CBR/LLRC (got \(initOptionalKeys))")
        expect(!initFailEncoder.hasSyncedBitRateCache,
               "init Quality failure must leave appliedBitRateBps cache unset")
        var abrWrites: [CFString] = []
        initFailEncoder.propertySetterForTesting = { session, key, value in
            abrWrites.append(key)
            let status = VTSessionSetProperty(session, key: key, value: value)
            if key == kVTCompressionPropertyKey_Quality && status != noErr &&
               !initFailEncoder.isHardwareEncoderSessionForTesting &&
               VideoEncoderCore.isQualityUnsupportedStatus(status) {
                // Software fallback encoders (e.g. macos-15-intel CI VM) reject
                // kVTCompressionPropertyKey_Quality (-12902); simulate VT accepting
                // Quality here so the cache-sync contract is still verified.
                return noErr
            }
            return status
        }
        let initTargetKbps = initFailEncoder.targetBitRateBps / 1000
        expect(initFailEncoder.updateDynamicBitrate(kbps: initTargetKbps),
               "first same-value ABR call after init Quality failure should succeed once VT accepts")
        expect(abrWrites.contains(kVTCompressionPropertyKey_AverageBitRate) &&
               abrWrites.contains(kVTCompressionPropertyKey_Quality) &&
               !abrWrites.contains(kVTCompressionPropertyKey_DataRateLimits),
               "first same-value ABR call must write AverageBitRate and Quality without DataRateLimits")
        expect(initFailEncoder.hasSyncedBitRateCache,
               "successful ABR write must mark appliedBitRateBps synced")

        // R3 AC5: CapturePipeline stale encoderToken on -2 backlog callback must NOT
        // trigger requestKeyframe() on the new active encoder or a stopped encoder.
        let pipeline = CapturePipeline(
            displayID: CGMainDisplayID(),
            width: 1280,
            height: 720,
            frameRate: 60,
            codec: "hevc",
            qualityPreset: .standard,
            maxBitrateMbps: 40,
            onFrame: { _, _ in },
            onFailure: { _, _ in }
        )
        let token1 = pipeline.installEncoderForTesting(initFailEncoder, started: true)
        let replacementEncoder = try VideoEncoderCore(
            codec: "hevc",
            width: 1280,
            height: 720,
            frameRate: 60,
            qualityPreset: .standard,
            maxBitrateMbps: 40,
            onFrame: { _ in },
            onFailure: { _ in }
        )
        let token2 = pipeline.installEncoderForTesting(replacementEncoder, started: true)
        expect(token2 != token1, "replacing encoder must advance encoderToken")
        // R4 M4: Allocating a candidate token (e.g. inside buildEncoderWithFallback
        // before candidate creation/config fails) MUST NOT mutate active encoderToken.
        let failedCandidateToken = pipeline.allocateCandidateTokenForTesting()
        expect(failedCandidateToken != token2, "candidate allocator must yield a fresh token")
        expect(pipeline.currentEncoderTokenForTesting == token2,
               "allocating a candidate token must not mutate active encoderToken")
        // Stale token1 must NOT request keyframe on replacementEncoder.
        replacementEncoder.clearPendingKeyframeForTesting()
        pipeline.requestKeyframeForBacklog(expectedEncoderToken: token1, minIntervalSeconds: 0)
        expect(!replacementEncoder.pendingKeyframeRequestedForTesting,
               "stale encoderToken must not request keyframe on the new active encoder")
        // Matching token2 STILL requests keyframe on replacementEncoder after failed candidate alloc.
        pipeline.requestKeyframeForBacklog(expectedEncoderToken: token2, minIntervalSeconds: 0)
        expect(replacementEncoder.pendingKeyframeRequestedForTesting,
               "matching encoderToken must request keyframe on the active encoder")
        // R4 M6: Persist ABR drop (40 -> 18 Mbps while maxBitrateMbps stays 40) and
        // apply it to the color candidate BEFORE commit so it starts at 18 Mbps.
        pipeline.updateDynamicBitrate(kbps: 18_000)
        pipeline.flushCaptureQueueForTesting()
        expect(pipeline.currentAbrTargetKbpsForTesting == 18_000,
               "CapturePipeline must persist latest ABR target kbps across candidate rebuilds")
        let abrCandidate = try VideoEncoderCore(
            codec: "hevc",
            width: 1280,
            height: 720,
            frameRate: 60,
            qualityPreset: .standard,
            maxBitrateMbps: 40,
            onFrame: { _ in },
            onFailure: { _ in }
        )
        expect(CapturePipeline.applyAbrTargetBeforeCommit(candidate: abrCandidate, targetKbps: 18_000),
               "applying latest ABR target (18 Mbps) to candidate before commit must succeed")
        expect(abrCandidate.targetBitRateBps == 18_000_000,
               "candidate committed during 40->18 Mbps ABR drop must start at 18 Mbps, not 40 Mbps")
        abrCandidate.stop()
        // R5 M6: Failed ABR sync during finalizeColorCandidateCommit MUST abort
        // replacement and keep active encoder/token intact (never commit 40 Mbps).
        let abrFailCandidate = try VideoEncoderCore(
            codec: "hevc",
            width: 1280,
            height: 720,
            frameRate: 60,
            qualityPreset: .standard,
            maxBitrateMbps: 40,
            onFrame: { _ in },
            onFailure: { _ in }
        )
        abrFailCandidate.propertySetterForTesting = { _, _, _ in -12902 }
        let failedCommit = pipeline.finalizeColorCandidateCommit(
            candidate: abrFailCandidate,
            candidateToken: failedCandidateToken,
            effectivePreset: .standard,
            effectiveMax: 40,
            effectiveConfig: pipeline.activeColorConfig,
            effectiveFallback: false,
            updateToken: 0,
            effectiveRevision: 1
        )
        expect(!failedCommit,
               "finalizeColorCandidateCommit must abort when ABR target write fails")
        expect(pipeline.currentEncoderTokenForTesting == token2,
               "aborted ABR candidate commit must keep active encoderToken intact")

        // R5 M4: Real failed candidate creation after nextEncoderToken alloc must
        // keep active encoder alive and producing real encoded output frames.
        let emitSem = DispatchSemaphore(value: 0)
        let emitLock = NSLock()
        var emittedFrames = 0
        let emittingEncoder = try VideoEncoderCore(
            codec: "hevc",
            width: 320,
            height: 180,
            frameRate: 60,
            qualityPreset: .standard,
            maxBitrateMbps: 18,
            onFrame: { _ in
                emitLock.lock()
                emittedFrames += 1
                emitLock.unlock()
                emitSem.signal()
            },
            onFailure: { _ in }
        )
        let livePipe = CapturePipeline(
            displayID: CGMainDisplayID(),
            width: 320,
            height: 180,
            frameRate: 60,
            codec: "hevc",
            qualityPreset: .standard,
            maxBitrateMbps: 18,
            onFrame: { _, _ in },
            onFailure: { _, _ in }
        )
        let liveToken = livePipe.installEncoderForTesting(emittingEncoder, started: true)
        livePipe.forceRebuildFailureForTesting = true
        let _ = livePipe.allocateCandidateTokenForTesting()
        livePipe.updateColorProfile(mode: .displayP3, revision: 2)
        livePipe.flushCaptureQueueForTesting()
        expect(livePipe.currentEncoderTokenForTesting == liveToken,
               "failed color candidate creation must preserve live encoderToken")
        var nv12Buf: CVPixelBuffer?
        let nv12Attrs: [String: Any] = [kCVPixelBufferIOSurfacePropertiesKey as String: [:] as [String: Any]]
        let bufRc = CVPixelBufferCreate(
            kCFAllocatorDefault, 320, 180, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
            nv12Attrs as CFDictionary, &nv12Buf
        )
        expect(bufRc == kCVReturnSuccess && nv12Buf != nil, "failed to allocate NV12 smoke buffer")
        emittingEncoder.requestKeyframe()
        try emittingEncoder.encode(
            pixelBuffer: nv12Buf!,
            presentationTime: CMTime(value: 1, timescale: 60),
            duration: CMTime(value: 1, timescale: 60)
        )
        expect(emitSem.wait(timeout: .now() + 3.0) == .success && emittedFrames >= 1,
               "active encoder must keep emitting real frames after failed candidate creation")
        emittingEncoder.stop()

        // R4/R5 M5: Old pendingColorProfileAck revision and stale async callback
        // revision r1 (when currentRevision == r2) must both be rejected.
        expect(!ColorProfileAckRetryPolicy.shouldRetry(pendingRevision: 1, currentRevision: 2),
               "stale pendingColorProfileAck revision 1 must be dropped when current revision is 2")
        expect(ColorProfileAckRetryPolicy.shouldRetry(pendingRevision: 2, currentRevision: 2),
               "matching pendingColorProfileAck revision 2 may be retried")
        expect(!ColorProfileAckRetryPolicy.shouldRetry(pendingRevision: nil, currentRevision: 2),
               "nil pendingColorProfileAck must not retry")
        expect(!ColorProfileAckRetryPolicy.shouldAcceptCallback(appliedRevision: 1, currentRevision: 2),
               "late async onColorConfigChanged callback r1 must be dropped when current revision is r2")
        expect(ColorProfileAckRetryPolicy.shouldAcceptCallback(appliedRevision: 2, currentRevision: 2),
               "matching async onColorConfigChanged callback r2 must be accepted")
        expect(ColorProfileAckRetryPolicy.shouldAcceptCallback(appliedRevision: 0, currentRevision: 2),
               "internal non-revision fallback callback (rev 0) must be accepted")
        // Verify candidate concurrent drop 40->18 Mbps where hot-update fails returns nil
        // (must NOT commit stale 40 Mbps candidate).
        let staleCandidate = try VideoEncoderCore(
            codec: "hevc",
            width: 1280,
            height: 720,
            frameRate: 60,
            qualityPreset: .standard,
            maxBitrateMbps: 40,
            onFrame: { _ in },
            onFailure: { _ in }
        )
        staleCandidate.propertySetterForTesting = { _, _, _ in -12902 }
        let failedReconcile = CapturePipeline.reconcileCandidateBitrateOrNil(
            candidate: staleCandidate,
            builtPreset: .standard,
            builtMaxBitrateMbps: 40,
            desiredPreset: .standard,
            desiredMaxBitrateMbps: 18
        )
        expect(failedReconcile == nil,
               "concurrent drop 40->18 Mbps with failed hot-update must return nil instead of committing stale 40 Mbps")
        // Verify real double failure (hot-update fails + rebuild fails) keeps
        // hasPendingQualityMismatch == true so same-revision retry is allowed.
        replacementEncoder.propertySetterForTesting = { _, _, _ in -12902 }
        pipeline.forceRebuildFailureForTesting = true
        pipeline.updateStreamQuality(preset: .standard, maxBitrateMbps: 18)
        pipeline.flushCaptureQueueForTesting()
        expect(pipeline.hasPendingQualityMismatch,
               "double failure (hot-update + rebuild) must report hasPendingQualityMismatch == true so same-revision retry is allowed")

        staleCandidate.stop()
        replacementEncoder.clearPendingKeyframeForTesting()
        replacementEncoder.stop()
        pipeline.requestKeyframeForBacklog(expectedEncoderToken: token2, minIntervalSeconds: 0)
        expect(!replacementEncoder.pendingKeyframeRequestedForTesting,
               "stopped encoder must ignore requestKeyframeForBacklog even with matching token")
        initFailEncoder.stop()
        print("PASS ABR validation, cap coordination, and bitrate hot-update tests")
    } catch {
        expect(false, "failed to create test VideoEncoderCore: \(error)")
    }
}

private func testHardwareHevc444Probe() {
    let firstProbe = VideoEncoderCore.supportsHardwareHevc444()
    let secondProbe = VideoEncoderCore.supportsHardwareHevc444()
    expect(firstProbe == secondProbe, "supportsHardwareHevc444() cached result must be deterministic")
    print("INFO VideoEncoderCore.supportsHardwareHevc444() = \(firstProbe)")
    print("PASS hardware HEVC 4:4:4 probe determinism")
}

private func testIdleBitrateClamp() {
    do {
        let encoder = try VideoEncoderCore(
            codec: "hevc",
            width: 320,
            height: 180,
            frameRate: 60.0,
            qualityPreset: .standard,
            maxBitrateMbps: 50,
            effectiveColorSpace: .bt709,
            pixelFormat: .nv12,
            dynamicRangeMode: .sdr8Bit,
            onFrame: { _ in },
            onFailure: { _ in }
        )
        defer { encoder.stop() }
        var avgWrites: [Int] = []
        var qWrites: [Double] = []
        encoder.propertySetterForTesting = { _, key, value in
            if key == kVTCompressionPropertyKey_AverageBitRate, let num = value as? NSNumber {
                avgWrites.append(num.intValue)
            } else if key == kVTCompressionPropertyKey_Quality, let num = value as? NSNumber {
                qWrites.append(num.doubleValue)
            }
            return noErr
        }
        expect(encoder.setIdleBitrateActive(true), "clamping bitrate for static idle must succeed")
        expect(avgWrites == [VideoEncoderCore.idleBitRateBps], "expected single 1 Mbps clamp write, got \(avgWrites)")
        expect(qWrites.count == 1 && qWrites[0] <= 0.10, "idle clamp must also lower Quality, got \(qWrites)")
        expect(encoder.targetBitRateBps == 50_000_000, "targetBitRateBps must remain at active 50 Mbps")
        expect(encoder.setIdleBitrateActive(true), "repeated idle clamp call must succeed")
        expect(avgWrites == [VideoEncoderCore.idleBitRateBps] && qWrites.count == 1, "repeated idle clamp must dedup")
        expect(encoder.setIdleBitrateActive(false), "restoring active bitrate on motion must succeed")
        expect(avgWrites == [VideoEncoderCore.idleBitRateBps, 50_000_000] && qWrites.count == 2 && qWrites[1] > qWrites[0],
               "expected restore to 50 Mbps with higher active Quality, got avg=\(avgWrites) q=\(qWrites)")
        // P1-07: Periodic ABR updates (same or different value) while clamped MUST preserve
        // the idle clamp without writing VideoToolbox properties, and only update the
        // deferred active target applied on exit from idle.
        let expectedWakeQuality35 = min(
            VideoEncoderCore.maxQuality(for: .standard),
            VideoEncoderCore.initialQuality(
                forTargetBitRateBps: 35_000_000,
                width: 320,
                height: 180,
                frameRate: 60.0,
                preset: .standard
            )
        )
        expect(encoder.setIdleBitrateActive(true), "re-clamping must succeed")
        expect(encoder.isIdleBitrateClampedForTesting, "encoder must report idle-clamped state")
        let avgCountWhileClamped = avgWrites.count
        let qCountWhileClamped = qWrites.count
        expect(encoder.updateDynamicBitrate(kbps: 50_000), "same-value ABR update while clamped must succeed")
        expect(avgWrites.count == avgCountWhileClamped && qWrites.count == qCountWhileClamped,
               "same-value ABR update while clamped must NOT write VT properties, got avg=\(avgWrites) q=\(qWrites)")
        expect(encoder.isIdleBitrateClampedForTesting, "same-value ABR update must NOT clear idle clamp")
        expect(encoder.updateDynamicBitrate(kbps: 20_000), "lower ABR update while clamped must succeed")
        expect(avgWrites.count == avgCountWhileClamped && qWrites.count == qCountWhileClamped,
               "lower ABR update (20 Mbps > 1 Mbps clamp) while clamped must defer VT writes")
        expect(encoder.isIdleBitrateClampedForTesting, "lower ABR update must NOT clear idle clamp")
        expect(encoder.targetBitRateBps == 20_000_000, "deferred active targetBitRateBps must reflect 20 Mbps")
        expect(encoder.updateDynamicBitrate(kbps: 35_000), "higher ABR update while clamped must succeed")
        expect(encoder.updateDynamicBitrate(kbps: 35_000), "repeated 35 Mbps ABR update while clamped must succeed")
        expect(avgWrites.count == avgCountWhileClamped && qWrites.count == qCountWhileClamped,
               "different/repeated ABR updates while clamped must NOT oscillate VT properties")
        expect(encoder.isIdleBitrateClampedForTesting, "clamp must remain active until motion/keyframe restore")
        expect(encoder.targetBitRateBps == 35_000_000, "deferred active targetBitRateBps must reflect latest 35 Mbps")
        // Exiting idle applies the latest deferred target (35 Mbps) and its Quality.
        expect(encoder.setIdleBitrateActive(false), "restoring active bitrate on motion must succeed")
        expect(!encoder.isIdleBitrateClampedForTesting, "restore must clear idle clamp")
        expect(avgWrites.count == avgCountWhileClamped + 1 && avgWrites.last == 35_000_000,
               "restore after deferred ABR updates must write latest 35 Mbps, got \(avgWrites)")
        expect(qWrites.count == qCountWhileClamped + 1 && qWrites.last != nil && abs(qWrites.last! - expectedWakeQuality35) < 0.0001,
               "restore after deferred ABR updates must apply Quality=\(expectedWakeQuality35), got \(String(describing: qWrites.last))")
        // Also verify updateStreamBitrateConfig preserves idle clamp and applies on restore.
        expect(encoder.setIdleBitrateActive(true), "re-clamping before quality update must succeed")
        let avgCountBeforeQuality = avgWrites.count
        let qCountBeforeQuality = qWrites.count
        expect(encoder.updateStreamBitrateConfig(preset: .standard, maxBitrateMbps: 25),
               "stream bitrate config update while clamped must succeed")
        expect(avgWrites.count == avgCountBeforeQuality && qWrites.count == qCountBeforeQuality && encoder.isIdleBitrateClampedForTesting,
               "updateStreamBitrateConfig while clamped must preserve idle clamp without writing VT properties")
        expect(encoder.setIdleBitrateActive(false), "restore after quality update must succeed")
        expect(avgWrites.last == 25_000_000, "restore must apply updated 25 Mbps ceiling, got \(avgWrites)")
        // Non-idle bitrate reduction must still cap Quality at min(maxQ, min(prevQuality, estimatedQ)).
        let expectedQuality25 = min(
            VideoEncoderCore.maxQuality(for: .standard),
            VideoEncoderCore.initialQuality(
                forTargetBitRateBps: 25_000_000,
                width: 320,
                height: 180,
                frameRate: 60.0,
                preset: .standard
            )
        )
        let lowTargetQuality = min(
            VideoEncoderCore.maxQuality(for: .standard),
            min(
                expectedQuality25,
                VideoEncoderCore.initialQuality(
                    forTargetBitRateBps: 2_000_000,
                    width: 320,
                    height: 180,
                    frameRate: 60.0,
                    preset: .standard
                )
            )
        )
        expect(encoder.updateDynamicBitrate(kbps: 2_000), "non-idle ABR drop must succeed")
        expect(qWrites.last != nil && abs(qWrites.last! - lowTargetQuality) < 0.0001,
               "non-idle ABR drop must clamp Quality to \(lowTargetQuality), got \(String(describing: qWrites.last))")
        print("PASS VideoEncoderCore idle bitrate clamp and deferred ABR restore")
    } catch {
        expect(false, "idle bitrate clamp test failed: \(error)")
    }
}

private func testInitialQualityMonotonicityAndBounds() {
    for preset in [StreamQualityPreset.standard, StreamQualityPreset.textSharp] {
        let maxQ = VideoEncoderCore.maxQuality(for: preset)
        let q15 = VideoEncoderCore.initialQuality(
            forTargetBitRateBps: 15_000_000,
            width: 3840,
            height: 2160,
            frameRate: 120.0,
            preset: preset
        )
        let q45 = VideoEncoderCore.initialQuality(
            forTargetBitRateBps: 45_000_000,
            width: 3840,
            height: 2160,
            frameRate: 120.0,
            preset: preset
        )
        let q80 = VideoEncoderCore.initialQuality(
            forTargetBitRateBps: 80_000_000,
            width: 3840,
            height: 2160,
            frameRate: 120.0,
            preset: preset
        )
        let q150 = VideoEncoderCore.initialQuality(
            forTargetBitRateBps: 150_000_000,
            width: 3840,
            height: 2160,
            frameRate: 120.0,
            preset: preset
        )
        let qLow = VideoEncoderCore.initialQuality(
            forTargetBitRateBps: 2_000_000,
            width: 3840,
            height: 2160,
            frameRate: 120.0,
            preset: preset
        )
        expect(q15 < q45 && q45 < q80,
               "initialQuality must be strictly monotonic (15M < 45M < 80M) for \(preset): got \(q15), \(q45), \(q80)")
        expect(qLow >= 0.15 && q15 <= maxQ && q45 <= maxQ && q80 <= maxQ && q150 <= maxQ,
               "initialQuality must stay within [0.15, \(maxQ)] for \(preset): got low=\(qLow), 15M=\(q15), 45M=\(q45), 80M=\(q80), 150M=\(q150)")
    }
    print("PASS VideoEncoderCore.initialQuality monotonicity and maxQuality bounds")
}

private func testSoftwareFallbackQualityCompatibility() {
    expect(VideoEncoderCore.isQualityUnsupportedStatus(kVTPropertyNotSupportedErr),
           "kVTPropertyNotSupportedErr must be classified as Quality-unsupported")
    expect(VideoEncoderCore.isQualityUnsupportedStatus(kVTParameterErr),
           "kVTParameterErr must be classified as Quality-unsupported")
    expect(!VideoEncoderCore.isQualityUnsupportedStatus(noErr),
           "noErr must not be classified as Quality-unsupported")
    do {
        let swEncoder = try VideoEncoderCore(
            codec: "hevc",
            width: 640,
            height: 360,
            frameRate: 60.0,
            qualityPreset: .standard,
            maxBitrateMbps: 0,
            effectiveColorSpace: .bt709,
            pixelFormat: .nv12,
            dynamicRangeMode: .sdr8Bit,
            forceSoftwareEncoderForTesting: true,
            onFrame: { _ in },
            onFailure: { _ in }
        )
        defer { swEncoder.stop() }
        expect(!swEncoder.isHardwareEncoderSessionForTesting,
               "forced software encoder must be flagged as non-hardware fallback")
        expect(swEncoder.hasSyncedBitRateCache,
               "software fallback encoder must keep appliedBitRateBps synced even when Quality is unsupported")
        expect(swEncoder.updateStreamBitrateConfig(preset: .standard, maxBitrateMbps: 25),
               "software fallback bitrate hot update must succeed")
        expect(swEncoder.targetBitRateBps == 25_000_000,
               "software fallback targetBitRateBps must update to 25 Mbps")
        expect(swEncoder.updateDynamicBitrate(kbps: 12_000),
               "software fallback ABR decrease must succeed")
        expect(swEncoder.targetBitRateBps == 12_000_000,
               "software fallback ABR targetBitRateBps must update to 12 Mbps")
        expect(swEncoder.setIdleBitrateActive(true),
               "software fallback idle bitrate clamp must succeed")
        expect(swEncoder.setIdleBitrateActive(false),
               "software fallback idle bitrate restore must succeed")
        print("PASS software fallback encoder Quality compatibility (qualitySupported=\(swEncoder.qualityPropertySupportedForTesting))")
    } catch {
        expect(false, "software fallback Quality compatibility test failed: \(error)")
    }
}

private func runConcurrentEncodeAndControlStress(
    label: String,
    pixelFormat: StreamPixelFormat,
    dynamicRangeMode: DynamicRangeMode
) {
    let width = 640
    let height = 360
    let cvPixelFormat: OSType = (pixelFormat == .p010)
        ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange
        : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange

    var pixelBuffer: CVPixelBuffer?
    let attrs: [String: Any] = [
        kCVPixelBufferIOSurfacePropertiesKey as String: [:] as [String: Any],
    ]
    let bufStatus = CVPixelBufferCreate(
        kCFAllocatorDefault,
        width,
        height,
        cvPixelFormat,
        attrs as CFDictionary,
        &pixelBuffer
    )
    expect(bufStatus == kCVReturnSuccess && pixelBuffer != nil,
           "[\(label)] failed to allocate \(width)x\(height) CVPixelBuffer (status \(bufStatus))")
    let buf = pixelBuffer!
    if pixelFormat == .p010 && dynamicRangeMode == .hdr10Pq {
        CVBufferSetAttachment(buf, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_2020, .shouldPropagate)
        CVBufferSetAttachment(buf, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ, .shouldPropagate)
        CVBufferSetAttachment(buf, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_2020, .shouldPropagate)
    }

    let stateLock = NSLock()
    var encodedCount = 0
    var hasValidAnnexB = false
    var callbackFailure: String?
    var encodeError: String?

    let encoder: VideoEncoderCore
    do {
        encoder = try VideoEncoderCore(
            codec: "hevc",
            width: width,
            height: height,
            frameRate: 60.0,
            qualityPreset: .standard,
            maxBitrateMbps: 25,
            effectiveColorSpace: .bt709,
            pixelFormat: pixelFormat,
            dynamicRangeMode: dynamicRangeMode,
            onFrame: { frame in
                let prefix = Array(frame.annexB.prefix(4))
                let valid = frame.annexB.count > 16 && prefix == [0x00, 0x00, 0x00, 0x01]
                stateLock.lock()
                encodedCount += 1
                if valid { hasValidAnnexB = true }
                stateLock.unlock()
            },
            onFailure: { msg in
                stateLock.lock()
                if callbackFailure == nil { callbackFailure = msg }
                stateLock.unlock()
            }
        )
    } catch {
        expect(false, "[\(label)] failed to create VideoEncoderCore: \(error)")
        return
    }

    let group = DispatchGroup()
    let encodeQueue = DispatchQueue(label: "dev.deskmate.test.concurrent.encode", qos: .userInteractive)
    let controlQueue = DispatchQueue(label: "dev.deskmate.test.concurrent.control", qos: .userInteractive)
    let frameTotal = 45
    let controlIterations = 120
    let doneLock = NSLock()
    var encodeDone = false

    group.enter()
    encodeQueue.async {
        defer {
            doneLock.lock()
            encodeDone = true
            doneLock.unlock()
            group.leave()
        }
        for i in 1...frameTotal {
            if i == 1 || i == 20 {
                encoder.requestKeyframe()
            }
            do {
                try encoder.encode(
                    pixelBuffer: buf,
                    presentationTime: CMTime(value: Int64(i), timescale: 60),
                    duration: CMTime(value: 1, timescale: 60)
                )
            } catch {
                stateLock.lock()
                if encodeError == nil { encodeError = "\(error)" }
                stateLock.unlock()
                return
            }
            usleep(1_000)
        }
    }

    group.enter()
    controlQueue.async {
        defer { group.leave() }
        let bitrates = [6_000, 12_000, 20_000, 30_000, 15_000, 40_000]
        let maxCaps = [15, 25, 40, 20, 0]
        for j in 0..<controlIterations {
            doneLock.lock()
            let finished = encodeDone
            doneLock.unlock()
            if finished && j >= 20 { break }
            switch j % 3 {
            case 0:
                _ = encoder.updateDynamicBitrate(kbps: bitrates[j % bitrates.count])
            case 1:
                let preset: StreamQualityPreset = (j % 2 == 0) ? .standard : .textSharp
                _ = encoder.updateStreamBitrateConfig(
                    preset: preset,
                    maxBitrateMbps: maxCaps[j % maxCaps.count]
                )
            default:
                _ = encoder.setIdleBitrateActive((j / 3) % 2 == 0)
            }
            usleep(500)
        }
    }

    let waitResult = group.wait(timeout: .now() + 15.0)
    expect(waitResult == .success,
           "[\(label)] timed out during concurrent encode + bitrate/quality updates (possible VideoToolbox deadlock)")

    let stopDone = DispatchSemaphore(value: 0)
    DispatchQueue.global(qos: .userInitiated).async {
        encoder.stop()
        stopDone.signal()
    }
    expect(stopDone.wait(timeout: .now() + 5.0) == .success,
           "[\(label)] encoder.stop() timed out after concurrent encode + control stress")

    stateLock.lock()
    let finalCount = encodedCount
    let finalValid = hasValidAnnexB
    let finalFailure = callbackFailure
    let finalEncodeError = encodeError
    stateLock.unlock()

    expect(finalEncodeError == nil, "[\(label)] unexpected encode error: \(finalEncodeError ?? "")")
    expect(finalFailure == nil, "[\(label)] unexpected encoder callback failure: \(finalFailure ?? "")")
    expect(finalCount > 0 && finalValid,
           "[\(label)] expected >=1 valid Annex-B encoded frame, got count=\(finalCount) valid=\(finalValid)")
    print("PASS concurrent encode + bitrate/quality stress [\(label)] (\(finalCount) frames, zero deadlock)")
}

private func testConcurrentEncodeAndBitrateUpdates() {
    runConcurrentEncodeAndControlStress(
        label: "HEVC NV12",
        pixelFormat: .nv12,
        dynamicRangeMode: .sdr8Bit
    )
    if VideoEncoderCore.supportsHardwareMain10() {
        runConcurrentEncodeAndControlStress(
            label: "HEVC P010 Main10",
            pixelFormat: .p010,
            dynamicRangeMode: .sdr10Bit
        )
    }
}

private final class MockPipelineToken: Equatable {
    let id: Int
    init(_ id: Int) { self.id = id }
    static func == (lhs: MockPipelineToken, rhs: MockPipelineToken) -> Bool { lhs === rhs }
}

private func runAsyncTestOrFail(_ label: String, _ body: @escaping () async -> Void) {
    var done = false
    let lock = NSLock()
    Task {
        await body()
        lock.lock()
        done = true
        lock.unlock()
    }
    let deadline = Date().addingTimeInterval(10.0)
    while Date() < deadline {
        lock.lock()
        let finished = done
        lock.unlock()
        if finished { return }
        RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.01))
    }
    expect(false, "[\(label)] async test timed out")
}

private func testCaptureStartCancellationDuringStop() {
    struct MockStartFailure: Error {}

    // 1. Already stopping before start enters.
    runAsyncTestOrFail("already-stopping") {
        var buildCount = 0
        var threwCancellation = false
        do {
            _ = try await CapturePipeline.executeStartWorkflow(
                isStopping: { true },
                buildEncoder: {
                    buildCount += 1
                    return (encoder: MockPipelineToken(1), pixelFormat: .nv12)
                },
                buildFallbackEncoder: { _ in MockPipelineToken(2) },
                onEncoderBuilt: { _, _ in true },
                findDisplay: { _ in (display: UInt32(1), lastError: nil) },
                sleepNanoseconds: { _ in },
                startStream: { _, _, _ in MockPipelineToken(10) },
                teardownCancelledStream: { _, _ in },
                cleanupEncoder: { _ in },
                commitStarted: { _, _, _ in true },
                missingDisplayError: { _ in MockStartFailure() }
            )
        } catch is CancellationError {
            threwCancellation = true
        } catch {
            expect(false, "already-stopping threw unexpected error: \(error)")
        }
        expect(threwCancellation && buildCount == 0,
               "already-stopping must throw CancellationError without building encoder")
    }

    // 2. Stop arrives during SCShareableContent.current lookup.
    runAsyncTestOrFail("stop-during-findDisplay") {
        var stopping = false
        var cleanedEncoders: [Int] = []
        var streamStarted = false
        var committed = false
        var threwCancellation = false
        do {
            _ = try await CapturePipeline.executeStartWorkflow(
                isStopping: { stopping },
                buildEncoder: { (encoder: MockPipelineToken(1), pixelFormat: .nv12) },
                buildFallbackEncoder: { _ in MockPipelineToken(2) },
                onEncoderBuilt: { _, _ in !stopping },
                findDisplay: { _ in
                    stopping = true
                    return (display: UInt32(42), lastError: nil)
                },
                sleepNanoseconds: { _ in },
                startStream: { _, _, _ in
                    streamStarted = true
                    return MockPipelineToken(10)
                },
                teardownCancelledStream: { _, _ in },
                cleanupEncoder: { cleanedEncoders.append($0.id) },
                commitStarted: { _, _, _ in
                    committed = true
                    return true
                },
                missingDisplayError: { _ in MockStartFailure() }
            )
        } catch is CancellationError {
            threwCancellation = true
        } catch {
            expect(false, "stop-during-findDisplay threw unexpected error: \(error)")
        }
        expect(threwCancellation && !streamStarted && !committed && cleanedEncoders == [1],
               "stop-during-findDisplay must cancel cleanly and stop encoder without starting stream")
    }

    // 3. Stop arrives during retry sleep between SCShareableContent attempts.
    runAsyncTestOrFail("stop-during-sleep") {
        var stopping = false
        var attempts = 0
        var cleanedEncoders: [Int] = []
        var streamStarted = false
        var threwCancellation = false
        do {
            _ = try await CapturePipeline.executeStartWorkflow(
                isStopping: { stopping },
                buildEncoder: { (encoder: MockPipelineToken(1), pixelFormat: .nv12) },
                buildFallbackEncoder: { _ in MockPipelineToken(2) },
                onEncoderBuilt: { _, _ in !stopping },
                findDisplay: { _ in
                    attempts += 1
                    return (display: nil as UInt32?, lastError: nil)
                },
                sleepNanoseconds: { _ in stopping = true },
                startStream: { _, _, _ in
                    streamStarted = true
                    return MockPipelineToken(10)
                },
                teardownCancelledStream: { _, _ in },
                cleanupEncoder: { cleanedEncoders.append($0.id) },
                commitStarted: { _, _, _ in true },
                maxDisplayAttempts: 5,
                retryDelayNanoseconds: 1,
                missingDisplayError: { _ in MockStartFailure() }
            )
        } catch is CancellationError {
            threwCancellation = true
        } catch {
            expect(false, "stop-during-sleep threw unexpected error: \(error)")
        }
        expect(threwCancellation && attempts == 1 && !streamStarted && cleanedEncoders == [1],
               "stop-during-sleep must exit retry loop cleanly")
    }

    // 4. Stop arrives while startStreamAttempt is awaiting SCStream.startCapture().
    runAsyncTestOrFail("stop-during-startStream") {
        var stopping = false
        var tornDownStreams: [Int] = []
        var tornDownEncoders: [Int] = []
        var committed = false
        var threwCancellation = false
        do {
            _ = try await CapturePipeline.executeStartWorkflow(
                isStopping: { stopping },
                buildEncoder: { (encoder: MockPipelineToken(1), pixelFormat: .nv12) },
                buildFallbackEncoder: { _ in MockPipelineToken(2) },
                onEncoderBuilt: { _, _ in !stopping },
                findDisplay: { _ in (display: UInt32(7), lastError: nil) },
                sleepNanoseconds: { _ in },
                startStream: { _, _, _ in
                    stopping = true
                    return MockPipelineToken(11)
                },
                teardownCancelledStream: { stream, encoder in
                    tornDownStreams.append(stream.id)
                    tornDownEncoders.append(encoder.id)
                },
                cleanupEncoder: { _ in },
                commitStarted: { _, _, _ in
                    committed = true
                    return true
                },
                missingDisplayError: { _ in MockStartFailure() }
            )
        } catch is CancellationError {
            threwCancellation = true
        } catch {
            expect(false, "stop-during-startStream threw unexpected error: \(error)")
        }
        expect(threwCancellation && !committed && tornDownStreams == [11] && tornDownEncoders == [1],
               "stop-during-startStream must tear down newly started stream and encoder")
    }

    // 5. P010 primary start fails while stopping -> must NOT enter NV12 fallback.
    runAsyncTestOrFail("stop-skips-p010-fallback") {
        var stopping = false
        var fallbackBuilt = false
        var cleanedEncoders: [Int] = []
        var threwCancellation = false
        do {
            _ = try await CapturePipeline.executeStartWorkflow(
                isStopping: { stopping },
                buildEncoder: { (encoder: MockPipelineToken(1), pixelFormat: .p010) },
                buildFallbackEncoder: { _ in
                    fallbackBuilt = true
                    return MockPipelineToken(2)
                },
                onEncoderBuilt: { _, _ in !stopping },
                findDisplay: { _ in (display: UInt32(7), lastError: nil) },
                sleepNanoseconds: { _ in },
                startStream: { _, _, _ in
                    stopping = true
                    throw MockStartFailure()
                },
                teardownCancelledStream: { _, _ in },
                cleanupEncoder: { cleanedEncoders.append($0.id) },
                commitStarted: { _, _, _ in true },
                missingDisplayError: { _ in MockStartFailure() }
            )
        } catch is CancellationError {
            threwCancellation = true
        } catch {
            expect(false, "stop-skips-p010-fallback threw unexpected error: \(error)")
        }
        expect(threwCancellation && !fallbackBuilt && cleanedEncoders == [1],
               "stop-skips-p010-fallback must not build NV12 fallback when stopping")
    }

    // 6. P010 falls back to NV12, stop arrives right at commit -> fallback stream torn down.
    runAsyncTestOrFail("stop-during-nv12-fallback") {
        var fallbackBuilt = false
        var tornDownStreams: [Int] = []
        var tornDownEncoders: [Int] = []
        var threwCancellation = false
        do {
            _ = try await CapturePipeline.executeStartWorkflow(
                isStopping: { false },
                buildEncoder: { (encoder: MockPipelineToken(1), pixelFormat: .p010) },
                buildFallbackEncoder: { _ in
                    fallbackBuilt = true
                    return MockPipelineToken(2)
                },
                onEncoderBuilt: { _, _ in true },
                findDisplay: { _ in (display: UInt32(7), lastError: nil) },
                sleepNanoseconds: { _ in },
                startStream: { _, _, isFallback in
                    if !isFallback { throw MockStartFailure() }
                    return MockPipelineToken(22)
                },
                teardownCancelledStream: { stream, encoder in
                    tornDownStreams.append(stream.id)
                    tornDownEncoders.append(encoder.id)
                },
                cleanupEncoder: { _ in },
                commitStarted: { _, _, usedFallback in
                    expect(usedFallback, "fallback flag must be true on NV12 retry")
                    return false // Simulates stop() winning the commit lock
                },
                missingDisplayError: { _ in MockStartFailure() }
            )
        } catch is CancellationError {
            threwCancellation = true
        } catch {
            expect(false, "stop-during-nv12-fallback threw unexpected error: \(error)")
        }
        expect(threwCancellation && fallbackBuilt && tornDownStreams == [22] && tornDownEncoders == [2],
               "stop-during-nv12-fallback must tear down fallback stream and encoder")
    }

    // 7. CapturePipeline.start() rejects immediately after requestStop().
    let stoppedPipeline = CapturePipeline(
        displayID: 1,
        width: 640,
        height: 360,
        frameRate: 30,
        codec: "hevc",
        onFrame: { _, _ in },
        onFailure: { _, _ in }
    )
    stoppedPipeline.requestStop()
    runAsyncTestOrFail("pipeline-start-after-requestStop") {
        var threwCancellation = false
        do {
            try await stoppedPipeline.start()
        } catch is CancellationError {
            threwCancellation = true
        } catch {
            expect(false, "pipeline.start() after requestStop() threw unexpected error: \(error)")
        }
        expect(threwCancellation && !stoppedPipeline.isRunning && stoppedPipeline.encodedFrameCount == 0,
               "pipeline.start() after requestStop() must throw CancellationError with no started stream/encoder")
    }

    print("PASS CapturePipeline stop-during-start cancellation checks")
}

private func testCaptureLifecycleGenerationTransitions() {
    var generation: UInt64 = 0
    var active: MockPipelineToken? = nil
    var inFlight: MockPipelineToken? = nil

    // Start p1, then stopCapture while p1 is still in flight.
    let p1 = MockPipelineToken(1)
    let t1 = CaptureLifecyclePolicy.beginStart(generation: generation, inFlight: &inFlight, pipeline: p1)
    expect(t1.generation == 0 && inFlight === p1 && active == nil,
           "beginStart must record inFlight and current generation")

    let stopped1 = CaptureLifecyclePolicy.cancelAndBumpGeneration(
        generation: &generation,
        active: &active,
        inFlight: &inFlight
    )
    expect(generation == 1 && stopped1.active == nil && stopped1.inFlight === p1 && inFlight == nil && active == nil,
           "cancelAndBumpGeneration must bump generation and return inFlight pipeline to stop")

    // Capture becomes wanted again; p2 starts and commits before stale p1 finishes.
    let p2 = MockPipelineToken(2)
    let t2 = CaptureLifecyclePolicy.beginStart(generation: generation, inFlight: &inFlight, pipeline: p2)
    let commit2 = CaptureLifecyclePolicy.finishStart(
        ticket: t2,
        currentGeneration: generation,
        isAllowed: true,
        active: &active,
        inFlight: &inFlight,
        pipeline: p2
    )
    if case .commit(let replacing) = commit2 {
        expect(replacing == nil && active === p2 && inFlight == nil,
               "p2 must commit cleanly with no previous pipeline")
    } else {
        expect(false, "p2 must commit")
    }

    // Stale p1 finally finishes; must NOT touch active (p2) and must be rejected.
    let p3 = MockPipelineToken(3)
    inFlight = p3
    let commit1 = CaptureLifecyclePolicy.finishStart(
        ticket: t1,
        currentGeneration: generation,
        isAllowed: true,
        active: &active,
        inFlight: &inFlight,
        pipeline: p1
    )
    if case .rejectStale = commit1 {
        expect(active === p2 && inFlight === p3,
               "stale p1 must be rejected without clobbering active p2 or newer inFlight p3")
    } else {
        expect(false, "stale p1 must be rejected")
    }

    // If a valid commit somehow encounters a different active pipeline, it returns it for teardown.
    let t3 = CaptureLifecyclePolicy.beginStart(generation: generation, inFlight: &inFlight, pipeline: p3)
    let commit3 = CaptureLifecyclePolicy.finishStart(
        ticket: t3,
        currentGeneration: generation,
        isAllowed: true,
        active: &active,
        inFlight: &inFlight,
        pipeline: p3
    )
    if case .commit(let replacing) = commit3 {
        expect(replacing === p2 && active === p3 && inFlight == nil,
               "replacing commit must return previous active pipeline so caller stops it")
    } else {
        expect(false, "p3 must commit and replace p2")
    }

    // Disallowed finishStart clears matching inFlight without changing active.
    let p4 = MockPipelineToken(4)
    let t4 = CaptureLifecyclePolicy.beginStart(generation: generation, inFlight: &inFlight, pipeline: p4)
    let commit4 = CaptureLifecyclePolicy.finishStart(
        ticket: t4,
        currentGeneration: generation,
        isAllowed: false,
        active: &active,
        inFlight: &inFlight,
        pipeline: p4
    )
    if case .rejectStale = commit4 {
        expect(active === p3 && inFlight == nil,
               "disallowed finishStart must clear matching inFlight and preserve active")
    } else {
        expect(false, "disallowed finishStart must reject")
    }

    // cancelAndBumpGeneration returns both active and inFlight when both exist.
    let p5 = MockPipelineToken(5)
    _ = CaptureLifecyclePolicy.beginStart(generation: generation, inFlight: &inFlight, pipeline: p5)
    let stopped2 = CaptureLifecyclePolicy.cancelAndBumpGeneration(
        generation: &generation,
        active: &active,
        inFlight: &inFlight
    )
    expect(generation == 2 && stopped2.active === p3 && stopped2.inFlight === p5 && active == nil && inFlight == nil,
           "cancelAndBumpGeneration must return both active and inFlight pipelines")

    // Verify P010/NV12 transition pixel format compatibility helper (B3-05).
    expect(CapturePipeline.isPixelFormatCompatible(pixelFormatType: kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, expected: .nv12),
           "NV12 video-range must be compatible with .nv12")
    expect(!CapturePipeline.isPixelFormatCompatible(pixelFormatType: kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange, expected: .nv12),
           "P010 video-range must be rejected when expecting .nv12")
    expect(CapturePipeline.isPixelFormatCompatible(pixelFormatType: kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange, expected: .p010),
           "P010 video-range must be compatible with .p010")
    expect(!CapturePipeline.isPixelFormatCompatible(pixelFormatType: kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, expected: .p010),
           "NV12 video-range must be rejected when expecting .p010")

    print("PASS CaptureLifecyclePolicy generation and in-flight cancellation checks")
}

private func testVirtualDisplayReclaimPolicy() {
    let reconnectingUsb = VirtualDisplayReclaimCandidate(
        linkID: 4,
        deviceID: "usb:6YT0226523000451",
        deviceSerial: "6YT0226523000451",
        siblingLinkIDs: [4, 7],
        hasCreatedVirtualDisplay: false,
        isStoppingChannel: false,
        isLanSilenced: false,
        captureWanted: true,
        hasActiveCapture: false
    )

    // Exact production failure mode: stale link 1/3 is in stoppingChannels while
    // still awaiting pipeline.stop() (destroyDisplayTask == nil). Must reclaim.
    let staleStoppingSameDevice = VirtualDisplayReclaimCandidate(
        linkID: 1,
        deviceID: "usb:6YT0226523000451",
        deviceSerial: "6YT0226523000451",
        siblingLinkIDs: [1],
        hasCreatedVirtualDisplay: true,
        isStoppingChannel: true,
        isLanSilenced: false,
        captureWanted: false,
        hasActiveCapture: false
    )
    expect(
        VirtualDisplayReclaimPolicy.shouldReclaimDisplay(
            for: reconnectingUsb,
            from: staleStoppingSameDevice
        ),
        "must reclaim virtual display from same-device stopping channel even before destroyDisplayTask starts"
    )

    // Cross-transport same physical device (LAN -> USB) matched via serial (case-insensitive).
    let staleLanBySerial = VirtualDisplayReclaimCandidate(
        linkID: 2,
        deviceID: "lan:ba8f0ded16bdb1af",
        deviceSerial: "6yt0226523000451",
        siblingLinkIDs: [2],
        hasCreatedVirtualDisplay: true,
        isStoppingChannel: true,
        isLanSilenced: false,
        captureWanted: false,
        hasActiveCapture: false
    )
    expect(
        VirtualDisplayReclaimPolicy.shouldReclaimDisplay(
            for: reconnectingUsb,
            from: staleLanBySerial
        ),
        "must reclaim virtual display across usb/lan IDs when serial matches"
    )

    // Active silenced sibling link matched via arbiter siblingLinkIDs even without shared serial.
    let silencedSibling = VirtualDisplayReclaimCandidate(
        linkID: 7,
        deviceID: "lan:ba8f0ded16bdb1af",
        deviceSerial: "",
        siblingLinkIDs: [4, 7],
        hasCreatedVirtualDisplay: true,
        isStoppingChannel: false,
        isLanSilenced: true,
        captureWanted: false,
        hasActiveCapture: false
    )
    expect(
        VirtualDisplayReclaimPolicy.shouldReclaimDisplay(
            for: reconnectingUsb,
            from: silencedSibling
        ),
        "must reclaim virtual display from arbiter-silenced sibling channel"
    )

    // Different physical device must NEVER be reclaimed, even if stopping.
    let otherTabletStopping = VirtualDisplayReclaimCandidate(
        linkID: 9,
        deviceID: "usb:OTHER_TABLET_999",
        deviceSerial: "OTHER_TABLET_999",
        siblingLinkIDs: [9],
        hasCreatedVirtualDisplay: true,
        isStoppingChannel: true,
        isLanSilenced: false,
        captureWanted: false,
        hasActiveCapture: false
    )
    expect(
        !VirtualDisplayReclaimPolicy.shouldReclaimDisplay(
            for: reconnectingUsb,
            from: otherTabletStopping
        ),
        "must never reclaim virtual display belonging to a different physical device"
    )

    // Same linkID must never reclaim itself.
    let selfCandidate = VirtualDisplayReclaimCandidate(
        linkID: 4,
        deviceID: "usb:6YT0226523000451",
        deviceSerial: "6YT0226523000451",
        siblingLinkIDs: [4],
        hasCreatedVirtualDisplay: true,
        isStoppingChannel: true,
        isLanSilenced: false,
        captureWanted: false,
        hasActiveCapture: false
    )
    expect(
        !VirtualDisplayReclaimPolicy.shouldReclaimDisplay(
            for: reconnectingUsb,
            from: selfCandidate
        ),
        "must never reclaim display from the same linkID"
    )

    print("PASS VirtualDisplayReclaimPolicy same-device and cross-transport checks")
}

private func testBoundedTeardownAndFirstFrameWatchdog() {
    let sem = DispatchSemaphore(value: 0)
    var fastAsyncOutcome: BoundedTeardownOutcome?
    var hungAsyncOutcome: BoundedTeardownOutcome?
    var fastBlockOutcome: BoundedTeardownOutcome?
    var hungBlockOutcome: BoundedTeardownOutcome?
    var hungAsyncElapsedMs: Double = 0
    var hungBlockElapsedMs: Double = 0
    let releaseHungBlock = DispatchSemaphore(value: 0)
    let testQueue = DispatchQueue(label: "dev.deskmate.test.teardown", qos: .utility, attributes: .concurrent)

    Task.detached {
        fastAsyncOutcome = await BoundedTeardownPolicy.runAsyncWithTimeout(timeoutNs: 500_000_000) {
            try? await Task.sleep(nanoseconds: 10_000_000)
        }

        let t0 = ProcessInfo.processInfo.systemUptime
        hungAsyncOutcome = await BoundedTeardownPolicy.runAsyncWithTimeout(timeoutNs: 80_000_000) {
            try? await Task.sleep(nanoseconds: 5_000_000_000)
        }
        hungAsyncElapsedMs = (ProcessInfo.processInfo.systemUptime - t0) * 1000.0

        fastBlockOutcome = await BoundedTeardownPolicy.runBlockingWithTimeout(
            timeoutNs: 500_000_000,
            queue: testQueue
        ) {
            usleep(10_000)
        }

        let t1 = ProcessInfo.processInfo.systemUptime
        hungBlockOutcome = await BoundedTeardownPolicy.runBlockingWithTimeout(
            timeoutNs: 80_000_000,
            queue: testQueue
        ) {
            _ = releaseHungBlock.wait(timeout: .now() + 2.0)
        }
        hungBlockElapsedMs = (ProcessInfo.processInfo.systemUptime - t1) * 1000.0
        releaseHungBlock.signal()
        sem.signal()
    }

    let waited = sem.wait(timeout: .now() + 5.0)
    expect(waited == .success, "bounded teardown tests must finish promptly")
    expect(fastAsyncOutcome == .completed, "fast async teardown must complete")
    expect(hungAsyncOutcome == .timedOut, "hung async teardown must time out")
    expect(hungAsyncElapsedMs < 400.0, "hung async teardown must not wait for 5s sleep (got \(hungAsyncElapsedMs)ms)")
    expect(fastBlockOutcome == .completed, "fast blocking teardown must complete")
    expect(hungBlockOutcome == .timedOut, "hung blocking teardown must time out")
    expect(hungBlockElapsedMs < 400.0, "hung blocking teardown must return promptly at deadline (got \(hungBlockElapsedMs)ms)")

    // First-frame watchdog policy matrix.
    expect(
        FirstFrameWatchdogPolicy.evaluate(framesReceived: 10, framesEncoded: 1, pixelFormat: .p010) == .ok,
        "encoded frames > 0 must satisfy watchdog"
    )
    expect(
        FirstFrameWatchdogPolicy.evaluate(framesReceived: 0, framesEncoded: 0, pixelFormat: .p010) == .screenCaptureStalled,
        "0 received and 0 encoded frames must classify as screenCaptureStalled"
    )
    expect(
        FirstFrameWatchdogPolicy.evaluate(framesReceived: 5, framesEncoded: 0, pixelFormat: .p010) == .encoderStalled(shouldFallbackToNV12: true),
        "received > 0 with 0 encoded on P010 must request NV12 fallback"
    )
    expect(
        FirstFrameWatchdogPolicy.evaluate(framesReceived: 5, framesEncoded: 0, pixelFormat: .nv12) == .encoderStalled(shouldFallbackToNV12: false),
        "received > 0 with 0 encoded on NV12 must classify as encoderStalled without P010 fallback"
    )
    let p010Msg = FirstFrameWatchdogPolicy.failureMessage(
        verdict: .encoderStalled(shouldFallbackToNV12: true),
        displayID: 85,
        framesReceived: 5,
        timeoutSeconds: 3.5,
        pixelFormatLabel: "10-bit SDR (Display P3)"
    )
    expect(
        p010Msg?.hasPrefix(FirstFrameWatchdogPolicy.p010StallPrefix) == true,
        "P010 stall message must carry p010StallPrefix so AppController latches NV12 fallback"
    )

    // Fast P010 stall watchdog policy.
    expect(
        FirstFrameWatchdogPolicy.initialTimeoutSeconds(pixelFormat: .p010) == FirstFrameWatchdogPolicy.p010FastTimeoutSeconds,
        "P010 initial watchdog timeout must use fast 1.0s check"
    )
    expect(
        FirstFrameWatchdogPolicy.initialTimeoutSeconds(pixelFormat: .nv12) == FirstFrameWatchdogPolicy.defaultTimeoutSeconds,
        "NV12 initial watchdog timeout must keep default 3.5s"
    )
    expect(
        FirstFrameWatchdogPolicy.initialTimeoutSeconds(pixelFormat: .p010, fullTimeoutSeconds: 0.2) == 0.2,
        "P010 watchdog must not extend explicit shorter timeouts"
    )
    expect(
        FirstFrameWatchdogPolicy.evaluateCheck(
            framesReceived: 20,
            framesEncoded: 0,
            pixelFormat: .p010,
            elapsedSeconds: 1.0
        ) == .fail(.encoderStalled(shouldFallbackToNV12: true)),
        "P010 with >=20 captured frames and 0 encoded at 1.0s must immediately fail with P010 fallback"
    )
    expect(
        FirstFrameWatchdogPolicy.evaluateCheck(
            framesReceived: 19,
            framesEncoded: 0,
            pixelFormat: .p010,
            elapsedSeconds: 1.0
        ) == .rearm(remainingSeconds: 2.5),
        "P010 with <20 captured frames at 1.0s must re-arm for remaining 2.5s"
    )
    expect(
        FirstFrameWatchdogPolicy.evaluateCheck(
            framesReceived: 0,
            framesEncoded: 0,
            pixelFormat: .p010,
            elapsedSeconds: 1.0
        ) == .rearm(remainingSeconds: 2.5),
        "P010 with 0 captured frames at 1.0s must re-arm instead of falsely blaming P010"
    )
    expect(
        FirstFrameWatchdogPolicy.evaluateCheck(
            framesReceived: 0,
            framesEncoded: 0,
            pixelFormat: .p010,
            elapsedSeconds: 3.5
        ) == .fail(.screenCaptureStalled),
        "P010 with 0 captured frames at 3.5s must classify as screenCaptureStalled"
    )
    expect(
        FirstFrameWatchdogPolicy.evaluateCheck(
            framesReceived: 5,
            framesEncoded: 0,
            pixelFormat: .p010,
            elapsedSeconds: 3.5
        ) == .fail(.encoderStalled(shouldFallbackToNV12: true)),
        "P010 with 5 captured frames and 0 encoded at 3.5s must trigger P010 fallback"
    )
    expect(
        FirstFrameWatchdogPolicy.evaluateCheck(
            framesReceived: 25,
            framesEncoded: 0,
            pixelFormat: .nv12,
            elapsedSeconds: 1.0
        ) == .rearm(remainingSeconds: 2.5),
        "NV12 must not trigger fast P010 stall at 1.0s"
    )
    expect(
        FirstFrameWatchdogPolicy.evaluateCheck(
            framesReceived: 25,
            framesEncoded: 0,
            pixelFormat: .nv12,
            elapsedSeconds: 3.5
        ) == .fail(.encoderStalled(shouldFallbackToNV12: false)),
        "NV12 at 3.5s with 0 encoded frames must fail without P010 fallback"
    )
    expect(
        FirstFrameWatchdogPolicy.evaluateCheck(
            framesReceived: 30,
            framesEncoded: 1,
            pixelFormat: .p010,
            elapsedSeconds: 1.0
        ) == .cancel,
        "Any encoded frame must cancel watchdog"
    )

    // Fast recovery delay for P010 stalls vs normal backoff.
    expect(
        FirstFrameWatchdogPolicy.recoveryDelaySeconds(
            reason: "\(FirstFrameWatchdogPolicy.p010StallPrefix) stalled",
            attempt: 1
        ) == 0.05,
        "P010 stall recovery delay must be 0.05s"
    )
    expect(
        FirstFrameWatchdogPolicy.recoveryDelaySeconds(
            reason: "\(FirstFrameWatchdogPolicy.captureStallPrefix) stalled",
            attempt: 1
        ) == 0.5,
        "General attempt #1 recovery delay must remain 0.5s"
    )
    expect(
        FirstFrameWatchdogPolicy.recoveryDelaySeconds(
            reason: "\(FirstFrameWatchdogPolicy.encoderStallPrefix) stalled",
            attempt: 2
        ) == 1.0,
        "General attempt #2 recovery delay must remain 1.0s"
    )
    expect(
        FirstFrameWatchdogPolicy.recoveryDelaySeconds(
            reason: "other",
            attempt: 3
        ) == 2.0,
        "General attempt #3 recovery delay must remain 2.0s"
    )
    expect(
        FirstFrameWatchdogPolicy.recoveryDelaySeconds(
            reason: "other",
            attempt: 4
        ) == 3.0,
        "General attempt #4 recovery delay must remain 3.0s"
    )

    print("PASS BoundedTeardownPolicy and FirstFrameWatchdogPolicy checks")
}

private func testFirstFrameWatchdogSuspendedCancelStress() {
    // 1. Starting the watchdog when already stopping or not started must never SIGTRAP.
    let stoppedPipeline = CapturePipeline(
        displayID: 1,
        width: 640,
        height: 360,
        frameRate: 60,
        codec: "hevc",
        onFrame: { _, _ in },
        onFailure: { _, _ in }
    )
    stoppedPipeline.requestStop()
    for _ in 0..<200 {
        stoppedPipeline.startFirstFrameWatchdogForTesting(timeoutSeconds: 0.2)
        stoppedPipeline.cancelFirstFrameWatchdogForTesting()
    }

    let notStartedPipeline = CapturePipeline(
        displayID: 2,
        width: 640,
        height: 360,
        frameRate: 60,
        codec: "hevc",
        onFrame: { _, _ in },
        onFailure: { _, _ in }
    )
    for _ in 0..<200 {
        notStartedPipeline.startFirstFrameWatchdogForTesting(timeoutSeconds: 0.2)
        notStartedPipeline.cancelFirstFrameWatchdogForTesting()
    }

    // 2. Concurrent start/cancel/stop race across multiple queues.
    let racePipeline = CapturePipeline(
        displayID: 3,
        width: 640,
        height: 360,
        frameRate: 60,
        codec: "hevc",
        onFrame: { _, _ in },
        onFailure: { _, _ in }
    )
    let group = DispatchGroup()
    let qStart = DispatchQueue(label: "dev.deskmate.test.wd.start", qos: .userInteractive, attributes: .concurrent)
    let qCancel = DispatchQueue(label: "dev.deskmate.test.wd.cancel", qos: .userInteractive, attributes: .concurrent)
    let qState = DispatchQueue(label: "dev.deskmate.test.wd.state", qos: .userInteractive, attributes: .concurrent)
    let iterations = 2_000

    group.enter()
    qStart.async {
        for _ in 0..<iterations {
            racePipeline.startFirstFrameWatchdogForTesting(timeoutSeconds: 1.0)
        }
        group.leave()
    }
    group.enter()
    qCancel.async {
        for i in 0..<iterations {
            if i % 3 == 0 {
                racePipeline.requestStop()
            } else {
                racePipeline.cancelFirstFrameWatchdogForTesting()
            }
        }
        group.leave()
    }
    group.enter()
    qState.async {
        for i in 0..<iterations {
            racePipeline.setStartedForTesting(i % 2 == 0, stopping: i % 5 == 0)
        }
        group.leave()
    }
    let raceWait = group.wait(timeout: .now() + 15.0)
    expect(raceWait == .success, "watchdog concurrent race test timed out")
    racePipeline.requestStop()

    // 3. Rapid repeated create -> start watchdog -> cancel -> deallocate cycles.
    for _ in 0..<500 {
        autoreleasepool {
            let p = CapturePipeline(
                displayID: 4,
                width: 640,
                height: 360,
                frameRate: 60,
                codec: "hevc",
                onFrame: { _, _ in },
                onFailure: { _, _ in }
            )
            p.setStartedForTesting(true, stopping: false)
            p.startFirstFrameWatchdogForTesting(timeoutSeconds: 5.0)
            p.cancelFirstFrameWatchdogForTesting()
            p.requestStop()
        }
    }

    print("PASS CapturePipeline first-frame watchdog suspended-cancel stress test (no SIGTRAP)")
}

private func testBoundedTeardownCancellationStress() {
    let iterations = 5_000
    let sem = DispatchSemaphore(value: 0)
    var asyncTimeouts = 0
    var blockingTimeouts = 0
    let testQueue = DispatchQueue(label: "dev.deskmate.test.teardown.stress", qos: .utility, attributes: .concurrent)

    Task.detached {
        for _ in 0..<iterations {
            let outcome = await BoundedTeardownPolicy.runAsyncWithTimeout(timeoutNs: 500_000_000) {}
            if outcome == .timedOut {
                asyncTimeouts += 1
            }
        }
        for _ in 0..<iterations {
            let outcome = await BoundedTeardownPolicy.runBlockingWithTimeout(
                timeoutNs: 500_000_000,
                queue: testQueue
            ) {}
            if outcome == .timedOut {
                blockingTimeouts += 1
            }
        }
        sem.signal()
    }

    let waited = sem.wait(timeout: .now() + 30.0)
    expect(waited == .success, "bounded teardown 5000-iteration stress test timed out")
    expect(asyncTimeouts == 0, "runAsyncWithTimeout had \(asyncTimeouts) false timeouts in \(iterations) immediate completions")
    expect(blockingTimeouts == 0, "runBlockingWithTimeout had \(blockingTimeouts) false timeouts in \(iterations) immediate completions")

    print("PASS BoundedTeardownPolicy cancellation stress test (0/\(iterations) async, 0/\(iterations) blocking false timeouts)")
}

private func testBitrateConstraintConvergence() {
    do {
        let encoder = try VideoEncoderCore(
            codec: "hevc",
            width: 1280,
            height: 720,
            frameRate: 60.0,
            qualityPreset: .standard,
            maxBitrateMbps: 25,
            effectiveColorSpace: .bt709,
            pixelFormat: .nv12,
            dynamicRangeMode: .sdr8Bit,
            onFrame: { _ in },
            onFailure: { _ in }
        )
        defer { encoder.stop() }
        var avgWrites: [Int] = []
        encoder.propertySetterForTesting = { _, key, value in
            if key == kVTCompressionPropertyKey_AverageBitRate, let num = value as? NSNumber {
                avgWrites.append(num.intValue)
            }
            return noErr
        }
        let pipeline = CapturePipeline(
            displayID: CGMainDisplayID(),
            width: 1280,
            height: 720,
            frameRate: 60.0,
            codec: "hevc",
            qualityPreset: .standard,
            maxBitrateMbps: 25,
            onFrame: { _, _ in },
            onFailure: { _, _ in }
        )
        _ = pipeline.installEncoderForTesting(encoder, started: true)

        // User cap (25 Mbps) + multi-device lower budget (15 Mbps) + higher LAN ABR (30 Mbps)
        // must strictly resolve to min = 15 Mbps and NOT be overwritten by 250ms LAN ticks.
        pipeline.updateMultiDeviceBudget(kbps: 15_000)
        pipeline.flushCaptureQueueForTesting()
        expect(pipeline.currentAbrTargetKbpsForTesting == 15_000 && encoder.targetBitRateBps == 15_000_000,
               "multi-device budget must lower effective bitrate to 15 Mbps, got \(encoder.targetBitRateBps)")
        let writesAfterBudget = avgWrites.count

        for _ in 0..<4 {
            pipeline.updateLanAbrBitrate(kbps: 30_000)
            pipeline.flushCaptureQueueForTesting()
        }
        expect(pipeline.currentAbrTargetKbpsForTesting == 15_000 && encoder.targetBitRateBps == 15_000_000,
               "higher LAN ABR ticks must NOT overwrite lower multi-device budget of 15 Mbps")
        expect(avgWrites.count == writesAfterBudget,
               "repeated higher LAN ABR ticks must be deduped with zero VT writes")

        // LAN congestion below multi-device budget (10 Mbps) must take effect.
        pipeline.updateLanAbrBitrate(kbps: 10_000)
        pipeline.flushCaptureQueueForTesting()
        expect(pipeline.currentAbrTargetKbpsForTesting == 10_000 && encoder.targetBitRateBps == 10_000_000,
               "lower LAN ABR must tighten effective target to 10 Mbps")

        // LAN recovery to 30 Mbps must cap back at multi-device budget (15 Mbps).
        pipeline.updateLanAbrBitrate(kbps: 30_000)
        pipeline.flushCaptureQueueForTesting()
        expect(pipeline.currentAbrTargetKbpsForTesting == 15_000 && encoder.targetBitRateBps == 15_000_000,
               "LAN recovery must stay capped by multi-device budget of 15 Mbps")

        // Raising user cap to 40 Mbps while multi-device budget is 15 Mbps must NOT spike to 40 Mbps.
        pipeline.updateStreamQuality(preset: .standard, maxBitrateMbps: 40)
        pipeline.flushCaptureQueueForTesting()
        expect(pipeline.currentAbrTargetKbpsForTesting == 15_000 && encoder.targetBitRateBps == 15_000_000,
               "raising user cap must stay bounded by multi-device budget of 15 Mbps, got \(encoder.targetBitRateBps)")

        // Clearing multi-device budget lifts cap to min(userCap=40, lanAbr=30) = 30 Mbps.
        pipeline.updateMultiDeviceBudget(kbps: nil)
        pipeline.flushCaptureQueueForTesting()
        expect(pipeline.currentAbrTargetKbpsForTesting == 30_000 && encoder.targetBitRateBps == 30_000_000,
               "clearing multi-device budget must settle to min(40, 30) = 30 Mbps, got \(encoder.targetBitRateBps)")

        // Lowering user cap to 20 Mbps overrides LAN ABR 30 Mbps.
        pipeline.updateStreamQuality(preset: .standard, maxBitrateMbps: 20)
        pipeline.flushCaptureQueueForTesting()
        expect(pipeline.currentAbrTargetKbpsForTesting == 20_000 && encoder.targetBitRateBps == 20_000_000,
               "lowering user cap to 20 Mbps must strictly cap LAN ABR 30 Mbps, got \(encoder.targetBitRateBps)")

        print("PASS CapturePipeline unified bitrate constraint convergence (P1-07)")
    } catch {
        expect(false, "bitrate constraint convergence test failed: \(error)")
    }
}

private func testOffModeRecoveryKeyframeAndGenerationFence() {
    let lock = NSLock()
    var keyframesEmitted = 0
    var totalFramesEmitted = 0
    let firstKfSem = DispatchSemaphore(value: 0)
    let recoveryKfSem = DispatchSemaphore(value: 0)

    do {
        let pipeline = CapturePipeline(
            displayID: CGMainDisplayID(),
            width: 320,
            height: 180,
            frameRate: 60.0,
            codec: "hevc",
            qualityPreset: .standard,
            maxBitrateMbps: 20,
            idleFrameRatePolicy: .off,
            onFrame: { _, _ in },
            onFailure: { _, _ in }
        )
        let encoder = try VideoEncoderCore(
            codec: "hevc",
            width: 320,
            height: 180,
            frameRate: 60.0,
            qualityPreset: .standard,
            maxBitrateMbps: 20,
            effectiveColorSpace: .bt709,
            pixelFormat: .nv12,
            dynamicRangeMode: .sdr8Bit,
            onFrame: { frame in
                lock.lock()
                totalFramesEmitted += 1
                if frame.keyframe {
                    keyframesEmitted += 1
                    if keyframesEmitted == 1 {
                        firstKfSem.signal()
                    } else if keyframesEmitted == 2 {
                        recoveryKfSem.signal()
                    }
                }
                lock.unlock()
            },
            onFailure: { _ in }
        )
        defer { encoder.stop() }
        _ = pipeline.installEncoderForTesting(encoder, started: true)

        var nv12Buf: CVPixelBuffer?
        let attrs: [String: Any] = [kCVPixelBufferIOSurfacePropertiesKey as String: [:] as [String: Any]]
        let status = CVPixelBufferCreate(
            kCFAllocatorDefault,
            320,
            180,
            kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
            attrs as CFDictionary,
            &nv12Buf
        )
        expect(status == kCVReturnSuccess && nv12Buf != nil, "failed to create NV12 buffer for P1-09 test")

        // Feed one live frame and verify initial IDR is emitted.
        let t0 = ProcessInfo.processInfo.systemUptime - 0.1
        let pts = pipeline.recordLiveFrameForTesting(
            pixelBuffer: nv12Buf!,
            presentationTime: CMTime(value: 1, timescale: 60),
            now: t0
        )
        encoder.requestKeyframe()
        try encoder.encode(
            pixelBuffer: nv12Buf!,
            presentationTime: pts,
            duration: CMTime(value: 1, timescale: 60)
        )
        expect(firstKfSem.wait(timeout: .now() + 3.0) == .success, "expected initial live keyframe")

        // Stay static with idle pacing OFF: zero periodic repeat frames may be emitted.
        Thread.sleep(forTimeInterval: 0.18)
        lock.lock()
        let framesBeforeRecovery = totalFramesEmitted
        lock.unlock()
        expect(framesBeforeRecovery == 1,
               "off mode must emit zero periodic idle frames while static, got \(framesBeforeRecovery)")
        expect(pipeline.hasRecoveryFrameForTesting,
               "off mode must retain a generation-tagged recovery snapshot after a live frame")

        // Client requests recovery IDR while desktop is completely static -> single IDR emitted.
        pipeline.requestKeyframe()
        expect(recoveryKfSem.wait(timeout: .now() + 3.0) == .success,
               "off mode must emit an on-demand recovery keyframe when requestKeyframe() is called")
        Thread.sleep(forTimeInterval: 0.08)
        lock.lock()
        let framesAfterRecovery = totalFramesEmitted
        let keyframesAfterRecovery = keyframesEmitted
        lock.unlock()
        expect(framesAfterRecovery == 2 && keyframesAfterRecovery == 2,
               "expected exactly one recovery keyframe frame, got total=\(framesAfterRecovery) kf=\(keyframesAfterRecovery)")

        // Installing a replacement encoder bumps configGeneration and clears the old snapshot.
        let prevGen = pipeline.currentConfigGenerationForTesting
        var replacementFrames = 0
        let replacementEncoder = try VideoEncoderCore(
            codec: "hevc",
            width: 320,
            height: 180,
            frameRate: 60.0,
            qualityPreset: .standard,
            maxBitrateMbps: 20,
            effectiveColorSpace: .bt709,
            pixelFormat: .nv12,
            dynamicRangeMode: .sdr8Bit,
            onFrame: { _ in
                lock.lock()
                replacementFrames += 1
                lock.unlock()
            },
            onFailure: { _ in }
        )
        defer { replacementEncoder.stop() }
        _ = pipeline.installEncoderForTesting(replacementEncoder, started: true)
        expect(pipeline.currentConfigGenerationForTesting > prevGen,
               "replacing encoder must advance configGeneration")
        expect(!pipeline.hasRecoveryFrameForTesting,
               "replacing encoder must immediately discard old-generation recovery snapshot")
        pipeline.requestKeyframe()
        pipeline.flushCaptureQueueForTesting()
        Thread.sleep(forTimeInterval: 0.08)
        lock.lock()
        let emittedOnReplacement = replacementFrames
        lock.unlock()
        expect(emittedOnReplacement == 0,
               "requestKeyframe() after encoder rebuild must never emit a cross-generation stale snapshot")

        print("PASS off-mode on-demand recovery keyframe and generation fence (P1-09)")
    } catch {
        expect(false, "off-mode recovery keyframe test failed: \(error)")
    }
}

@main
private enum Hdr10PipelineTest {
    static func main() {
        testColorAndDynamicRangeResolutionMatrix()
        testPixelFormatStateMachineAndUnknownDynamicRange()
        testP010BitrateBoostAndCap()
        testInitialQualityMonotonicityAndBounds()
        testVirtualDisplaySafeEDRProbe()
        testHardwareMain10ProbeAndEncodeSmoke()
        testHardwareHevc444Probe()
        testHdrMetadataInsertionModePolicy()
        testAnnexBLengthPrefixedConversion()
        testAbrAndBitrateHotUpdate()
        testIdleBitrateClamp()
        testBitrateConstraintConvergence()
        testOffModeRecoveryKeyframeAndGenerationFence()
        testSoftwareFallbackQualityCompatibility()
        testConcurrentEncodeAndBitrateUpdates()
        testCaptureStartCancellationDuringStop()
        testCaptureLifecycleGenerationTransitions()
        testVirtualDisplayReclaimPolicy()
        testBoundedTeardownAndFirstFrameWatchdog()
        testFirstFrameWatchdogSuspendedCancelStress()
        testBoundedTeardownCancellationStress()
    }
}
