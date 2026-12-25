import AudioToolbox
import CoreAudio
import Foundation

/// Captures macOS system audio using Core Audio Process Tap (macOS 14.2+),
/// converts it to 48 kHz stereo S16LE PCM in 10 ms packets (1920 bytes),
/// and optionally mutes local Mac speakers natively via `CATapDescription.muteBehavior`.
final class AudioCapturePipeline {
    static let targetSampleRate: Double = 48_000.0
    static let targetChannels: Int = 2
    static let packetFrames: Int = 480 // 10 ms @ 48 kHz
    static let packetBytes: Int = packetFrames * targetChannels * 2 // 1920 bytes

    private let stateLock = NSLock()
    private let ioQueue = DispatchQueue(label: "dev.deskmate.host.audio.io", qos: .userInteractive)
    private var tapID: AudioObjectID = AudioObjectID(kAudioObjectUnknown)
    private var aggregateDeviceID: AudioObjectID = AudioObjectID(kAudioObjectUnknown)
    private var ioProcID: AudioDeviceIOProcID?
    private var running = false
    private var muteLocalSpeakers = false

    private var sourceFormat = AudioStreamBasicDescription()
    // Accessed exclusively on `ioQueue` (after `cleanupCoreAudio` completes in `stop()`).
    private var pendingPCM = Data()
    private var resamplePhase: Double = 0.0
    private var prevSampleL: Float = 0.0
    private var prevSampleR: Float = 0.0
    private var hasPrevSample = false

    private let onPacket: (_ pcm: Data, _ sampleRate: UInt32, _ channels: UInt8, _ ptsUs: UInt64) -> Void
    private let onError: (_ message: String) -> Void

    init(
        onPacket: @escaping (_ pcm: Data, _ sampleRate: UInt32, _ channels: UInt8, _ ptsUs: UInt64) -> Void,
        onError: @escaping (_ message: String) -> Void
    ) {
        self.onPacket = onPacket
        self.onError = onError
        self.pendingPCM.reserveCapacity(Self.packetBytes * 4)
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
            kAudioSubTapDriftCompensationKey as String: true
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

        stateLock.lock()
        self.sourceFormat = format
        self.muteLocalSpeakers = muteLocalSpeakers
        self.running = true
        stateLock.unlock()

        ioQueue.sync {
            self.pendingPCM.removeAll(keepingCapacity: true)
            self.resamplePhase = 0.0
            self.prevSampleL = 0.0
            self.prevSampleR = 0.0
            self.hasPrevSample = false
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

        stateLock.lock()
        self.tapID = createdTapID
        self.aggregateDeviceID = createdAggID
        self.ioProcID = validProcID
        stateLock.unlock()
        NSLog("DeskMate Audio: started Process Tap (srcRate=%.0fHz ch=%u muteHost=%d)",
              format.mSampleRate, format.mChannelsPerFrame, muteLocalSpeakers ? 1 : 0)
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
            self.pendingPCM.removeAll(keepingCapacity: true)
            self.resamplePhase = 0.0
            self.prevSampleL = 0.0
            self.prevSampleR = 0.0
            self.hasPrevSample = false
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
        var stereoFloat: [Float] = []

        if isNonInterleaved || bufferList.count >= 2 {
            guard let leftData = bufferList[0].mData else { return }
            let frameCount = Int(bufferList[0].mDataByteSize) / MemoryLayout<Float>.size
            guard frameCount > 0 else { return }
            let leftPtr = leftData.assumingMemoryBound(to: Float.self)
            let rightPtr: UnsafePointer<Float>
            if bufferList.count >= 2, let rData = bufferList[1].mData {
                rightPtr = UnsafePointer(rData.assumingMemoryBound(to: Float.self))
            } else {
                rightPtr = UnsafePointer(leftPtr)
            }
            stereoFloat.reserveCapacity(frameCount * 2)
            for i in 0..<frameCount {
                stereoFloat.append(leftPtr[i])
                stereoFloat.append(rightPtr[i])
            }
        } else {
            let buf = bufferList[0]
            guard let rawData = buf.mData else { return }
            let channels = max(1, Int(buf.mNumberChannels))
            let totalFloats = Int(buf.mDataByteSize) / MemoryLayout<Float>.size
            let frameCount = totalFloats / channels
            guard frameCount > 0 else { return }
            let ptr = rawData.assumingMemoryBound(to: Float.self)
            stereoFloat.reserveCapacity(frameCount * 2)
            for i in 0..<frameCount {
                let base = i * channels
                let l = ptr[base]
                let r = channels >= 2 ? ptr[base + 1] : l
                stereoFloat.append(l)
                stereoFloat.append(r)
            }
        }

        let inputFrames = stereoFloat.count / 2
        guard inputFrames > 0 else { return }

        var convertedBytes = Data()
        if abs(srcRate - Self.targetSampleRate) < 1.0 {
            convertedBytes.reserveCapacity(inputFrames * 4)
            for i in 0..<inputFrames {
                let sL = Self.floatToInt16(stereoFloat[i * 2])
                let sR = Self.floatToInt16(stereoFloat[i * 2 + 1])
                var leL = sL.littleEndian
                var leR = sR.littleEndian
                withUnsafeBytes(of: &leL) { convertedBytes.append(contentsOf: $0) }
                withUnsafeBytes(of: &leR) { convertedBytes.append(contentsOf: $0) }
            }
        } else {
            // Linear interpolation resampler to 48 kHz stereo S16LE.
            let step = srcRate / Self.targetSampleRate
            let estimatedOut = Int(Double(inputFrames) / step) + 4
            convertedBytes.reserveCapacity(estimatedOut * 4)
            var phase = resamplePhase
            while phase < Double(inputFrames) {
                let idx = Int(phase)
                let frac = Float(phase - Double(idx))
                let curL = stereoFloat[min(idx, inputFrames - 1) * 2]
                let curR = stereoFloat[min(idx, inputFrames - 1) * 2 + 1]
                let prevL: Float
                let prevR: Float
                if idx == 0 {
                    prevL = hasPrevSample ? prevSampleL : curL
                    prevR = hasPrevSample ? prevSampleR : curR
                } else {
                    prevL = stereoFloat[(idx - 1) * 2]
                    prevR = stereoFloat[(idx - 1) * 2 + 1]
                }
                let outL = prevL + (curL - prevL) * frac
                let outR = prevR + (curR - prevR) * frac
                var leL = Self.floatToInt16(outL).littleEndian
                var leR = Self.floatToInt16(outR).littleEndian
                withUnsafeBytes(of: &leL) { convertedBytes.append(contentsOf: $0) }
                withUnsafeBytes(of: &leR) { convertedBytes.append(contentsOf: $0) }
                phase += step
            }
            resamplePhase = phase - Double(inputFrames)
            prevSampleL = stereoFloat[(inputFrames - 1) * 2]
            prevSampleR = stereoFloat[(inputFrames - 1) * 2 + 1]
            hasPrevSample = true
        }

        pendingPCM.append(convertedBytes)
        let nowUs = DispatchTime.now().uptimeNanoseconds / 1_000
        while pendingPCM.count >= Self.packetBytes {
            let chunk = pendingPCM.prefix(Self.packetBytes)
            pendingPCM.removeFirst(Self.packetBytes)
            onPacket(Data(chunk), UInt32(Self.targetSampleRate), UInt8(Self.targetChannels), nowUs)
        }
    }

    @inline(__always)
    private static func floatToInt16(_ value: Float) -> Int16 {
        let clamped = max(-1.0, min(1.0, value))
        return Int16(clamped * 32767.0)
    }
}
