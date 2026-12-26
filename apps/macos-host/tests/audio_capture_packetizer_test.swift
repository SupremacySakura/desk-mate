import Foundation

private var failures = 0

private func check(_ condition: Bool, _ message: String, file: String = #file, line: Int = #line) {
    if !condition {
        fputs("\(file):\(line): CHECK failed: \(message)\n", stderr)
        failures += 1
    }
}

private func decodeStereoS16LE(_ bytes: UnsafeBufferPointer<UInt8>) -> [(Int16, Int16)] {
    let frames = bytes.count / 4
    var out: [(Int16, Int16)] = []
    out.reserveCapacity(frames)
    for i in 0..<frames {
        let base = i * 4
        let uL = UInt16(bytes[base]) | (UInt16(bytes[base + 1]) << 8)
        let uR = UInt16(bytes[base + 2]) | (UInt16(bytes[base + 3]) << 8)
        out.append((Int16(bitPattern: uL), Int16(bitPattern: uR)))
    }
    return out
}

private func deterministicSample(_ index: Int, channel: Int) -> Float {
    // Distinct deterministic pattern staying comfortably inside [-0.85, 0.85]
    // so S16LE conversion is exact and any dropped/duplicated frame fails loudly.
    let step = ((index * 17 + channel * 101) % 1000) - 500
    return Float(step) / 1000.0
}

private func testConstants() {
    check(AudioPcmPacketizer.targetSampleRate == 48_000.0, "target sample rate is 48 kHz")
    check(AudioPcmPacketizer.targetChannels == 2, "target channels is stereo (2)")
    check(AudioPcmPacketizer.packetFrames == 240, "packetFrames is 240 (5 ms @ 48 kHz)")
    check(AudioPcmPacketizer.packetBytes == 960, "packetBytes is 960 bytes")
    check(AudioCapturePipeline.packetFrames == 240, "pipeline packetFrames mirrors packetizer")
    check(AudioCapturePipeline.packetBytes == 960, "pipeline packetBytes mirrors packetizer")
}

private func testPacketizationContinuity(callbackFrames: Int, callbackCount: Int) {
    var packetizer = AudioPcmPacketizer()
    var emitted: [(Int16, Int16)] = []
    var packetSizes: [Int] = []
    var inputIndex = 0
    var left = [Float](repeating: 0, count: callbackFrames)
    var right = [Float](repeating: 0, count: callbackFrames)

    for cb in 0..<callbackCount {
        for i in 0..<callbackFrames {
            left[i] = deterministicSample(inputIndex + i, channel: 0)
            right[i] = deterministicSample(inputIndex + i, channel: 1)
        }
        left.withUnsafeBufferPointer { lBuf in
            right.withUnsafeBufferPointer { rBuf in
                packetizer.processNonInterleaved(
                    left: lBuf.baseAddress!,
                    right: rBuf.baseAddress!,
                    frameCount: callbackFrames,
                    srcRate: 48_000.0
                ) { packet in
                    packetSizes.append(packet.count)
                    emitted.append(contentsOf: decodeStereoS16LE(packet))
                }
            }
        }
        inputIndex += callbackFrames
        check(
            packetizer.bufferedFrameCount < AudioPcmPacketizer.packetFrames,
            "cb=\(cb) frames=\(callbackFrames): remainder \(packetizer.bufferedFrameCount) must be < 240"
        )
        check(
            emitted.count + packetizer.bufferedFrameCount == inputIndex,
            "cb=\(cb) frames=\(callbackFrames): zero drift invariant failed"
        )
    }

    let expectedPackets = inputIndex / AudioPcmPacketizer.packetFrames
    check(
        packetSizes.count == expectedPackets,
        "frames=\(callbackFrames): expected \(expectedPackets) packets, got \(packetSizes.count)"
    )
    check(
        packetSizes.allSatisfy { $0 == AudioPcmPacketizer.packetBytes },
        "frames=\(callbackFrames): all packets must be exactly 960 bytes"
    )
    check(
        packetizer.bufferedFrameCount == inputIndex % AudioPcmPacketizer.packetFrames,
        "frames=\(callbackFrames): exact trailing remainder expected"
    )

    for i in 0..<emitted.count {
        let expL = AudioPcmPacketizer.floatToInt16(deterministicSample(i, channel: 0))
        let expR = AudioPcmPacketizer.floatToInt16(deterministicSample(i, channel: 1))
        if emitted[i].0 != expL || emitted[i].1 != expR {
            check(false, "frames=\(callbackFrames): mismatch at frame \(i) got \(emitted[i]) expected (\(expL), \(expR))")
            break
        }
    }

    packetizer.reset()
    check(packetizer.bufferedByteCount == 0, "frames=\(callbackFrames): reset clears buffered bytes")
}

private func testBufferFrameSizeClamping() {
    check(
        AudioPcmPacketizer.preferredBufferFrameSize(rangeMin: 64, rangeMax: 1024) == 128,
        "[64, 1024] selects preferred 128 frames"
    )
    check(
        AudioPcmPacketizer.preferredBufferFrameSize(rangeMin: 256, rangeMax: 2048) == 256,
        "[256, 2048] clamps up to supported min 256 frames"
    )
    check(
        AudioPcmPacketizer.preferredBufferFrameSize(rangeMin: 512, rangeMax: 4096) == 512,
        "[512, 4096] clamps up to device minimum 512 frames"
    )
    check(
        AudioPcmPacketizer.preferredBufferFrameSize(rangeMin: 32, rangeMax: 64) == 64,
        "[32, 64] clamps down to device maximum 64 frames"
    )
    check(
        AudioPcmPacketizer.preferredBufferFrameSize(rangeMin: 128, rangeMax: 128) == 128,
        "[128, 128] selects 128 frames"
    )
    check(
        AudioPcmPacketizer.preferredBufferFrameSize(rangeMin: nil, rangeMax: nil) == 128,
        "nil range falls back to preferred 128 frames"
    )
    check(
        AudioPcmPacketizer.preferredBufferFrameSize(rangeMin: .nan, rangeMax: 1024) == 128,
        "NaN range falls back to preferred 128 frames"
    )
    check(
        AudioPcmPacketizer.preferredBufferFrameSize(rangeMin: 1024, rangeMax: 256) == 128,
        "inverted range falls back to preferred 128 frames"
    )
}

private func testResampling44100To48000ContinuityAndParity() {
    var nonInterleaved = AudioPcmPacketizer()
    var interleaved = AudioPcmPacketizer()
    var outNI: [(Int16, Int16)] = []
    var outI: [(Int16, Int16)] = []

    let srcRate = 44_100.0
    let callbackFrames = 512
    let totalInputFrames = 44_100
    let freqHz = 440.0
    let twoPi = 2.0 * Double.pi

    var left = [Float](repeating: 0, count: callbackFrames)
    var right = [Float](repeating: 0, count: callbackFrames)
    var stereo = [Float](repeating: 0, count: callbackFrames * 2)

    var produced = 0
    while produced < totalInputFrames {
        let count = min(callbackFrames, totalInputFrames - produced)
        for i in 0..<count {
            let t = Double(produced + i) / srcRate
            let l = Float(0.5 * sin(twoPi * freqHz * t))
            let r = Float(0.5 * cos(twoPi * freqHz * t))
            left[i] = l
            right[i] = r
            stereo[i * 2] = l
            stereo[i * 2 + 1] = r
        }
        left.withUnsafeBufferPointer { lBuf in
            right.withUnsafeBufferPointer { rBuf in
                nonInterleaved.processNonInterleaved(
                    left: lBuf.baseAddress!,
                    right: rBuf.baseAddress!,
                    frameCount: count,
                    srcRate: srcRate
                ) { packet in
                    check(packet.count == AudioPcmPacketizer.packetBytes, "resampled NI packet is 960 bytes")
                    outNI.append(contentsOf: decodeStereoS16LE(packet))
                }
            }
        }
        stereo.withUnsafeBufferPointer { sBuf in
            interleaved.processInterleaved(
                samples: sBuf.baseAddress!,
                channels: 2,
                frameCount: count,
                srcRate: srcRate
            ) { packet in
                check(packet.count == AudioPcmPacketizer.packetBytes, "resampled I packet is 960 bytes")
                outI.append(contentsOf: decodeStereoS16LE(packet))
            }
        }
        produced += count
    }

    let totalOutFrames = outNI.count + nonInterleaved.bufferedFrameCount
    check(
        abs(totalOutFrames - 48_000) <= 2,
        "44.1k->48k 1s output expected ~48000 frames, got \(totalOutFrames)"
    )
    check(
        outNI.count == outI.count,
        "interleaved and non-interleaved resampler must emit identical frame count"
    )
    for i in 0..<min(outNI.count, outI.count) {
        if outNI[i].0 != outI[i].0 || outNI[i].1 != outI[i].1 {
            check(false, "interleaved/non-interleaved parity mismatch at frame \(i)")
            break
        }
    }

    // Check continuity across every frame (including callback boundaries):
    // 440 Hz @ 48 kHz with amplitude 0.5 has max step ~ 0.5 * 2pi*440/48000 * 32767 ~= 944.
    var maxDelta = 0
    for i in 1..<outNI.count {
        let dL = abs(Int(outNI[i].0) - Int(outNI[i - 1].0))
        let dR = abs(Int(outNI[i].1) - Int(outNI[i - 1].1))
        maxDelta = max(maxDelta, max(dL, dR))
    }
    check(maxDelta < 1200, "44.1k->48k sine wave continuity maxDelta=\(maxDelta) should stay < 1200")
    check(
        nonInterleaved.bufferedFrameCount < AudioPcmPacketizer.packetFrames,
        "resampled remainder must stay < 240 frames"
    )
}

private func testFloatClamping() {
    var packetizer = AudioPcmPacketizer()
    let inputsL: [Float] = [1.5, -1.5, 1.0, -1.0, 0.0, .nan, .infinity, -.infinity]
    let inputsR: [Float] = [-1.5, 1.5, 0.5, -0.5, 0.0, 2.0, -2.0, 0.25]
    let expectedL: [Int16] = [32767, -32767, 32767, -32767, 0, 0, 0, 0]
    let expectedR: [Int16] = [-32767, 32767, Int16(0.5 * 32767.0), Int16(-0.5 * 32767.0), 0, 32767, -32767, Int16(0.25 * 32767.0)]

    var stereo = [Float](repeating: 0, count: AudioPcmPacketizer.packetFrames * 2)
    for i in 0..<inputsL.count {
        stereo[i * 2] = inputsL[i]
        stereo[i * 2 + 1] = inputsR[i]
    }
    var captured: [(Int16, Int16)] = []
    stereo.withUnsafeBufferPointer { buf in
        packetizer.processInterleaved(
            samples: buf.baseAddress!,
            channels: 2,
            frameCount: AudioPcmPacketizer.packetFrames,
            srcRate: 48_000.0
        ) { packet in
            captured.append(contentsOf: decodeStereoS16LE(packet))
        }
    }
    check(captured.count == AudioPcmPacketizer.packetFrames, "clamping test emitted exact 240 frames")
    for i in 0..<inputsL.count {
        check(
            captured[i].0 == expectedL[i] && captured[i].1 == expectedR[i],
            "clamp[\(i)] got \(captured[i]) expected (\(expectedL[i]), \(expectedR[i]))"
        )
    }

    // Verify clamping also holds on the resampler path for out-of-range inputs [-1.5, 1.5].
    var resampledPacketizer = AudioPcmPacketizer()
    let rsFrames = 240
    var rsStereo = [Float](repeating: 0, count: rsFrames * 2)
    for i in 0..<rsFrames {
        rsStereo[i * 2] = 1.5
        rsStereo[i * 2 + 1] = -1.5
    }
    var rsCaptured: [(Int16, Int16)] = []
    rsStereo.withUnsafeBufferPointer { buf in
        resampledPacketizer.processInterleaved(
            samples: buf.baseAddress!,
            channels: 2,
            frameCount: rsFrames,
            srcRate: 44_100.0
        ) { packet in
            rsCaptured.append(contentsOf: decodeStereoS16LE(packet))
        }
    }
    check(rsCaptured.count == AudioPcmPacketizer.packetFrames, "resampled clamp emitted 240 frames")
    check(
        rsCaptured.allSatisfy { $0.0 == 32767 && $0.1 == -32767 },
        "resampled out-of-range [-1.5, 1.5] clamps to [-32767, 32767]"
    )
}

@main
struct AudioCapturePacketizerTestMain {
    static func main() {
        testConstants()
        testPacketizationContinuity(callbackFrames: 128, callbackCount: 120)
        testPacketizationContinuity(callbackFrames: 256, callbackCount: 80)
        testPacketizationContinuity(callbackFrames: 512, callbackCount: 80)
        testBufferFrameSizeClamping()
        testResampling44100To48000ContinuityAndParity()
        testFloatClamping()
        if failures != 0 {
            exit(1)
        }
        print("all AudioPcmPacketizer tests passed")
    }
}
