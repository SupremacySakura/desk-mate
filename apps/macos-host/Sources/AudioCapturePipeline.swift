import AudioToolbox
import CoreAudio
import Foundation

/// Pure, unit-testable PCM resampler and fixed 5 ms (240-frame / 960-byte) S16LE packetizer.
/// Uses a preallocated byte buffer with head-offset draining and bounded compaction to eliminate
/// per-callback heap churn on the Core Audio IO thread.
struct AudioPcmPacketizer {
    static let targetSampleRate: Double = 48_000.0
    static let targetChannels: Int = 2
    static let packetFrames: Int = 240 // 5 ms @ 48 kHz
    static let packetBytes: Int = packetFrames * targetChannels * 2 // 960 bytes
    static let preferredBufferFrames: UInt32 = 128 // 2.67 ms @ 48 kHz
    static let maxLowLatencyBufferFrames: UInt32 = 256 // 5.33 ms @ 48 kHz

    private var pendingBytes: [UInt8] = []
    private var pendingHead: Int = 0
    private var resamplePhase: Double = 0.0
    private var prevSampleL: Float = 0.0
    private var prevSampleR: Float = 0.0
    private var hasPrevSample = false

    init(initialFrameCapacity: Int = 2048) {
        let reserveBytes = max(Self.packetBytes * 16, initialFrameCapacity * Self.targetChannels * 2)
        pendingBytes.reserveCapacity(reserveBytes)
    }

    var bufferedByteCount: Int {
        pendingBytes.count - pendingHead
    }

    var bufferedFrameCount: Int {
        bufferedByteCount / (Self.targetChannels * 2)
    }

    mutating func reset() {
        pendingBytes.removeAll(keepingCapacity: true)
        pendingHead = 0
        resamplePhase = 0.0
        prevSampleL = 0.0
        prevSampleR = 0.0
        hasPrevSample = false
    }

    /// Computes a low-latency Core Audio buffer frame size clamped to the device's
    /// supported `[rangeMin, rangeMax]`. Prefers `target` (128 frames) and caps at
    /// `maxCap` (256 frames) when the device minimum permits.
    static func preferredBufferFrameSize(
        target: UInt32 = preferredBufferFrames,
        maxCap: UInt32 = maxLowLatencyBufferFrames,
        rangeMin: Double?,
        rangeMax: Double?
    ) -> UInt32 {
        guard let rawMin = rangeMin, let rawMax = rangeMax,
              rawMin.isFinite, rawMax.isFinite, rawMax >= rawMin, rawMax > 0 else {
            return target
        }
        let minFrames = max(UInt32(1), UInt32(rawMin.rounded(.up)))
        let maxFrames = max(minFrames, UInt32(rawMax.rounded(.down)))
        if minFrames > maxCap {
            return minFrames
        }
        let clampedCap = min(maxFrames, maxCap)
        return max(minFrames, min(target, clampedCap))
    }

    mutating func processNonInterleaved(
        left: UnsafePointer<Float>,
        right: UnsafePointer<Float>,
        frameCount: Int,
        srcRate: Double,
        onPacket: (UnsafeBufferPointer<UInt8>) -> Void
    ) {
        guard frameCount > 0 else { return }
        let rate = (srcRate.isFinite && srcRate > 0) ? srcRate : Self.targetSampleRate
        if abs(rate - Self.targetSampleRate) < 1.0 {
            for i in 0..<frameCount {
                appendStereoS16LE(left: left[i], right: right[i])
            }
        } else {
            let step = rate / Self.targetSampleRate
            var phase = resamplePhase
            while phase < Double(frameCount) {
                let idx = Int(phase)
                let frac = Float(phase - Double(idx))
                let clampedIdx = min(idx, frameCount - 1)
                let curL = left[clampedIdx]
                let curR = right[clampedIdx]
                let prevL: Float
                let prevR: Float
                if idx == 0 {
                    prevL = hasPrevSample ? prevSampleL : curL
                    prevR = hasPrevSample ? prevSampleR : curR
                } else {
                    prevL = left[idx - 1]
                    prevR = right[idx - 1]
                }
                appendStereoS16LE(
                    left: prevL + (curL - prevL) * frac,
                    right: prevR + (curR - prevR) * frac
                )
                phase += step
            }
            resamplePhase = phase - Double(frameCount)
            prevSampleL = left[frameCount - 1]
            prevSampleR = right[frameCount - 1]
            hasPrevSample = true
        }
        drainPackets(onPacket: onPacket)
    }

    mutating func processInterleaved(
        samples: UnsafePointer<Float>,
        channels: Int,
        frameCount: Int,
        srcRate: Double,
        onPacket: (UnsafeBufferPointer<UInt8>) -> Void
    ) {
        guard frameCount > 0 else { return }
        let ch = max(1, channels)
        let rate = (srcRate.isFinite && srcRate > 0) ? srcRate : Self.targetSampleRate
        if abs(rate - Self.targetSampleRate) < 1.0 {
            for i in 0..<frameCount {
                let base = i * ch
                let l = samples[base]
                let r = ch >= 2 ? samples[base + 1] : l
                appendStereoS16LE(left: l, right: r)
            }
        } else {
            let step = rate / Self.targetSampleRate
            var phase = resamplePhase
            while phase < Double(frameCount) {
                let idx = Int(phase)
                let frac = Float(phase - Double(idx))
                let curBase = min(idx, frameCount - 1) * ch
                let curL = samples[curBase]
                let curR = ch >= 2 ? samples[curBase + 1] : curL
                let prevL: Float
                let prevR: Float
                if idx == 0 {
                    prevL = hasPrevSample ? prevSampleL : curL
                    prevR = hasPrevSample ? prevSampleR : curR
                } else {
                    let prevBase = (idx - 1) * ch
                    prevL = samples[prevBase]
                    prevR = ch >= 2 ? samples[prevBase + 1] : prevL
                }
                appendStereoS16LE(
                    left: prevL + (curL - prevL) * frac,
                    right: prevR + (curR - prevR) * frac
                )
                phase += step
            }
            resamplePhase = phase - Double(frameCount)
            let lastBase = (frameCount - 1) * ch
            prevSampleL = samples[lastBase]
            prevSampleR = ch >= 2 ? samples[lastBase + 1] : prevSampleL
            hasPrevSample = true
        }
        drainPackets(onPacket: onPacket)
    }

    @inline(__always)
    private mutating func appendStereoS16LE(left: Float, right: Float) {
        let uL = UInt16(bitPattern: Self.floatToInt16(left))
        let uR = UInt16(bitPattern: Self.floatToInt16(right))
        pendingBytes.append(UInt8(truncatingIfNeeded: uL))
        pendingBytes.append(UInt8(truncatingIfNeeded: uL >> 8))
        pendingBytes.append(UInt8(truncatingIfNeeded: uR))
        pendingBytes.append(UInt8(truncatingIfNeeded: uR >> 8))
    }

    private mutating func drainPackets(onPacket: (UnsafeBufferPointer<UInt8>) -> Void) {
        let available = pendingBytes.count - pendingHead
        let packetCount = available / Self.packetBytes
        guard packetCount > 0 else { return }

        let baseOffset = pendingHead
        pendingHead += packetCount * Self.packetBytes
        pendingBytes.withUnsafeBufferPointer { buf in
            guard let base = buf.baseAddress else { return }
            for i in 0..<packetCount {
                let ptr = base.advanced(by: baseOffset + i * Self.packetBytes)
                onPacket(UnsafeBufferPointer(start: ptr, count: Self.packetBytes))
            }
        }
        compactIfNeeded()
    }

    private mutating func compactIfNeeded() {
        let remaining = pendingBytes.count - pendingHead
        if remaining == 0 {
            pendingBytes.removeAll(keepingCapacity: true)
            pendingHead = 0
            return
        }
        guard pendingHead >= Self.packetBytes * 4 else { return }
        pendingBytes.withUnsafeMutableBufferPointer { buf in
            guard let base = buf.baseAddress else { return }
            memmove(base, base.advanced(by: pendingHead), remaining)
        }
        pendingBytes.removeLast(pendingHead)
        pendingHead = 0
    }

    @inline(__always)
    static func floatToInt16(_ value: Float) -> Int16 {
        let safe = value.isFinite ? value : 0.0
        let clamped = max(-1.0, min(1.0, safe))
        return Int16(clamped * 32767.0)
    }
}

/// Captures macOS system audio using Core Audio Process Tap (macOS 14.2+),
/// converts it to 48 kHz stereo S16LE PCM in 5 ms packets (960 bytes),
/// and optionally mutes local Mac speakers natively via `CATapDescription.muteBehavior`.
final class AudioCapturePipeline {
    static let targetSampleRate: Double = AudioPcmPacketizer.targetSampleRate
    static let targetChannels: Int = AudioPcmPacketizer.targetChannels
    static let packetFrames: Int = AudioPcmPacketizer.packetFrames // 5 ms @ 48 kHz
    static let packetBytes: Int = AudioPcmPacketizer.packetBytes // 960 bytes

    private let stateLock = NSLock()
    private let ioQueue = DispatchQueue(label: "dev.deskmate.host.audio.io", qos: .userInteractive)
    private var tapID: AudioObjectID = AudioObjectID(kAudioObjectUnknown)
    private var aggregateDeviceID: AudioObjectID = AudioObjectID(kAudioObjectUnknown)
    private var ioProcID: AudioDeviceIOProcID?
    private var running = false
    private var muteLocalSpeakers = false

    private var sourceFormat = AudioStreamBasicDescription()
    // Accessed exclusively on `ioQueue` (after `cleanupCoreAudio` completes in `stop()`).
    private var packetizer = AudioPcmPacketizer()

    private let onPacket: (_ pcm: UnsafeBufferPointer<UInt8>, _ sampleRate: UInt32, _ channels: UInt8, _ ptsUs: UInt64) -> Void
    private let onError: (_ message: String) -> Void

    init(
        onPacket: @escaping (_ pcm: UnsafeBufferPointer<UInt8>, _ sampleRate: UInt32, _ channels: UInt8, _ ptsUs: UInt64) -> Void,
        onError: @escaping (_ message: String) -> Void
    ) {
        self.onPacket = onPacket
        self.onError = onError
    }

    deinit {
        stop()
    }

    var isRunning: Bool {
        stateLock.lock()
        defer { stateLock.unlock() }
        return running
    }

    var isMutingLocalSpeakers: Bool {
        stateLock.lock()
        defer { stateLock.unlock() }
        return muteLocalSpeakers
    }

    func start(muteLocalSpeakers: Bool) {
        stateLock.lock()
        if running && self.muteLocalSpeakers == muteLocalSpeakers {
            stateLock.unlock()
            return
        }
        stateLock.unlock()

        stop()

        let tapDesc = CATapDescription(stereoGlobalTapButExcludeProcesses: [])
        tapDesc.name = "DeskMate System Audio Tap"
        tapDesc.isPrivate = true
        tapDesc.muteBehavior = muteLocalSpeakers ? .mutedWhenTapped : .unmuted

        var createdTapID: AudioObjectID = AudioObjectID(kAudioObjectUnknown)
        let tapStatus = AudioHardwareCreateProcessTap(tapDesc, &createdTapID)
        guard tapStatus == noErr, createdTapID != AudioObjectID(kAudioObjectUnknown) else {
            let msg = "系统音频采集启动失败（ProcessTap status=\(tapStatus)），请在「系统设置 → 隐私与安全性 → 录屏与系统录音」中允许 DeskMate 录制系统音频。"
            NSLog("DeskMate Audio: %@", msg)
            onError(msg)
            return
        }

        // Read the tap's native stream format.
        var format = AudioStreamBasicDescription()
        var formatSize = UInt32(MemoryLayout<AudioStreamBasicDescription>.size)
        var formatAddr = AudioObjectPropertyAddress(
            mSelector: kAudioTapPropertyFormat,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        let fmtStatus = AudioObjectGetPropertyData(createdTapID, &formatAddr, 0, nil, &formatSize, &format)
        if fmtStatus != noErr || format.mSampleRate <= 0 {
            format.mSampleRate = Self.targetSampleRate
            format.mChannelsPerFrame = UInt32(Self.targetChannels)
            format.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked
        }

        let aggregateUID = "dev.deskmate.audiotap.\(UUID().uuidString)"
        let tapEntry: [String: Any] = [
            kAudioSubTapUIDKey as String: tapDesc.uuid.uuidString,
            // A single-tap private aggregate device has no hardware output sub-device
            // (no second clock to drift against), so disabling drift compensation avoids
            // unnecessary Core Audio SRC buffering latency.
            kAudioSubTapDriftCompensationKey as String: false
        ]
        let aggDesc: [String: Any] = [
            kAudioAggregateDeviceNameKey as String: "DeskMate Audio Tap",
            kAudioAggregateDeviceUIDKey as String: aggregateUID,
            kAudioAggregateDeviceIsPrivateKey as String: true,
            kAudioAggregateDeviceIsStackedKey as String: false,
            kAudioAggregateDeviceTapAutoStartKey as String: true,
            kAudioAggregateDeviceTapListKey as String: [tapEntry]
        ]

        var createdAggID: AudioObjectID = AudioObjectID(kAudioObjectUnknown)
        let aggStatus = AudioHardwareCreateAggregateDevice(aggDesc as CFDictionary, &createdAggID)
        guard aggStatus == noErr, createdAggID != AudioObjectID(kAudioObjectUnknown) else {
            AudioHardwareDestroyProcessTap(createdTapID)
            let msg = "系统音频聚合设备创建失败（status=\(aggStatus)）"
            NSLog("DeskMate Audio: %@", msg)
            onError(msg)
            return
        }

        let requestedBufferFrames = Self.configureLowLatencyBufferFrameSize(for: createdAggID)

        stateLock.lock()
        self.sourceFormat = format
        self.muteLocalSpeakers = muteLocalSpeakers
        self.running = true
        stateLock.unlock()

        ioQueue.sync {
            self.packetizer.reset()
        }

        var procID: AudioDeviceIOProcID?
        let procStatus = AudioDeviceCreateIOProcIDWithBlock(&procID, createdAggID, ioQueue) {
            [weak self] _, inInputData, _, _, _ in
            self?.handleInputBuffers(inInputData)
        }
        guard procStatus == noErr, let validProcID = procID else {
            stateLock.lock()
            self.running = false
            stateLock.unlock()
            cleanupCoreAudio(aggID: createdAggID, tapID: createdTapID, procID: nil)
            let msg = "系统音频 IO 回调注册失败（status=\(procStatus)）"
            NSLog("DeskMate Audio: %@", msg)
            onError(msg)
            return
        }

        let startStatus = AudioDeviceStart(createdAggID, validProcID)
        guard startStatus == noErr else {
            stateLock.lock()
            self.running = false
            stateLock.unlock()
            cleanupCoreAudio(aggID: createdAggID, tapID: createdTapID, procID: validProcID)
            let msg = "系统音频采集启动失败（AudioDeviceStart status=\(startStatus)）"
            NSLog("DeskMate Audio: %@", msg)
            onError(msg)
            return
        }

        let actualBufferFrames = Self.readBufferFrameSize(for: createdAggID)

        stateLock.lock()
        self.tapID = createdTapID
        self.aggregateDeviceID = createdAggID
        self.ioProcID = validProcID
        stateLock.unlock()
        NSLog("DeskMate Audio: started Process Tap (srcRate=%.0fHz ch=%u muteHost=%d reqBuf=%uf actualBuf=%uf packet=%uf driftComp=0)",
              format.mSampleRate, format.mChannelsPerFrame, muteLocalSpeakers ? 1 : 0,
              requestedBufferFrames, actualBufferFrames, UInt32(Self.packetFrames))
    }

    func stop() {
        stateLock.lock()
        let aggID = aggregateDeviceID
        let tap = tapID
        let proc = ioProcID
        let wasRunning = running
        aggregateDeviceID = AudioObjectID(kAudioObjectUnknown)
        tapID = AudioObjectID(kAudioObjectUnknown)
        ioProcID = nil
        running = false
        stateLock.unlock()

        cleanupCoreAudio(aggID: aggID, tapID: tap, procID: proc)
        ioQueue.sync {
            self.packetizer.reset()
        }
        if wasRunning {
            NSLog("DeskMate Audio: stopped Process Tap (host audio restored)")
        }
    }

    private func cleanupCoreAudio(aggID: AudioObjectID, tapID: AudioObjectID, procID: AudioDeviceIOProcID?) {
        if aggID != AudioObjectID(kAudioObjectUnknown) {
            if let procID {
                AudioDeviceStop(aggID, procID)
                AudioDeviceDestroyIOProcID(aggID, procID)
            }
            AudioHardwareDestroyAggregateDevice(aggID)
        }
        if tapID != AudioObjectID(kAudioObjectUnknown) {
            AudioHardwareDestroyProcessTap(tapID)
        }
    }

    private static func configureLowLatencyBufferFrameSize(for aggID: AudioObjectID) -> UInt32 {
        var rangeAddr = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyBufferFrameSizeRange,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        var rangeMin: Double?
        var rangeMax: Double?
        if AudioObjectHasProperty(aggID, &rangeAddr) {
            var range = AudioValueRange()
            var rangeSize = UInt32(MemoryLayout<AudioValueRange>.size)
            if AudioObjectGetPropertyData(aggID, &rangeAddr, 0, nil, &rangeSize, &range) == noErr {
                rangeMin = range.mMinimum
                rangeMax = range.mMaximum
            }
        }

        let targetFrames = AudioPcmPacketizer.preferredBufferFrameSize(
            target: AudioPcmPacketizer.preferredBufferFrames,
            maxCap: AudioPcmPacketizer.maxLowLatencyBufferFrames,
            rangeMin: rangeMin,
            rangeMax: rangeMax
        )

        var sizeAddr = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyBufferFrameSize,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        var settable: DarwinBoolean = false
        guard AudioObjectHasProperty(aggID, &sizeAddr),
              AudioObjectIsPropertySettable(aggID, &sizeAddr, &settable) == noErr,
              settable.boolValue else {
            return targetFrames
        }

        var requested = targetFrames
        let propSize = UInt32(MemoryLayout<UInt32>.size)
        let status = AudioObjectSetPropertyData(aggID, &sizeAddr, 0, nil, propSize, &requested)
        if status != noErr {
            NSLog("DeskMate Audio: bufferFrameSize=%u request ignored (status=%d)", requested, status)
        }
        return requested
    }

    private static func readBufferFrameSize(for aggID: AudioObjectID) -> UInt32 {
        var sizeAddr = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyBufferFrameSize,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        guard AudioObjectHasProperty(aggID, &sizeAddr) else { return 0 }
        var frames: UInt32 = 0
        var propSize = UInt32(MemoryLayout<UInt32>.size)
        let status = AudioObjectGetPropertyData(aggID, &sizeAddr, 0, nil, &propSize, &frames)
        return status == noErr ? frames : 0
    }

    private func handleInputBuffers(_ inputListPtr: UnsafePointer<AudioBufferList>) {
        stateLock.lock()
        guard running else {
            stateLock.unlock()
            return
        }
        let fmt = sourceFormat
        stateLock.unlock()

        let bufferList = UnsafeMutableAudioBufferListPointer(UnsafeMutablePointer(mutating: inputListPtr))
        guard !bufferList.isEmpty else { return }

        let isFloat = (fmt.mFormatFlags & kAudioFormatFlagIsFloat) != 0 || fmt.mFormatFlags == 0
        let isNonInterleaved = (fmt.mFormatFlags & kAudioFormatFlagIsNonInterleaved) != 0
        guard isFloat else { return }

        let srcRate = fmt.mSampleRate > 0 ? fmt.mSampleRate : Self.targetSampleRate
        let nowUs = DispatchTime.now().uptimeNanoseconds / 1_000
        let sampleRateU32 = UInt32(Self.targetSampleRate)
        let channelsU8 = UInt8(Self.targetChannels)

        if isNonInterleaved || bufferList.count >= 2 {
            guard let leftData = bufferList[0].mData else { return }
            let frameCount = Int(bufferList[0].mDataByteSize) / MemoryLayout<Float>.size
            guard frameCount > 0 else { return }
            let leftPtr = UnsafePointer(leftData.assumingMemoryBound(to: Float.self))
            let rightPtr: UnsafePointer<Float>
            if bufferList.count >= 2, let rData = bufferList[1].mData {
                rightPtr = UnsafePointer(rData.assumingMemoryBound(to: Float.self))
            } else {
                rightPtr = leftPtr
            }
            packetizer.processNonInterleaved(
                left: leftPtr,
                right: rightPtr,
                frameCount: frameCount,
                srcRate: srcRate
            ) { [onPacket] packet in
                onPacket(packet, sampleRateU32, channelsU8, nowUs)
            }
        } else {
            let buf = bufferList[0]
            guard let rawData = buf.mData else { return }
            let channels = max(1, Int(buf.mNumberChannels))
            let totalFloats = Int(buf.mDataByteSize) / MemoryLayout<Float>.size
            let frameCount = totalFloats / channels
            guard frameCount > 0 else { return }
            let ptr = UnsafePointer(rawData.assumingMemoryBound(to: Float.self))
            packetizer.processInterleaved(
                samples: ptr,
                channels: channels,
                frameCount: frameCount,
                srcRate: srcRate
            ) { [onPacket] packet in
                onPacket(packet, sampleRateU32, channelsU8, nowUs)
            }
        }
    }
}
