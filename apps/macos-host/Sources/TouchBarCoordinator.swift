import Accelerate
import AppKit
import AudioToolbox
import Carbon
import CoreAudio
import CoreGraphics
import Foundation
import ImageIO
import IOKit.ps

/// Event-driven MediaRemote adapter client via macOS system `/usr/bin/perl` +
/// bundled `libDMMediaRemoteAdapter.dylib`. Works on macOS 15.4+ without disabling SIP,
/// runs with zero polling, and tracks Now Playing metadata, artwork, and exact progress
/// even when the player window is minimized or in the background.
private final class MediaRemoteStreamClient {
    struct Event {
        let empty: Bool
        let playing: Bool
        let title: String
        let artist: String
        let album: String
        let bundleId: String
        let appName: String
        let durationSec: Double
        let elapsedSec: Double
        let playbackRate: Double
        let timestampEpoch: Double
        let artworkHash: UInt64
        let artworkData: Data?
    }

    var onEvent: ((Event) -> Void)?

    private let lock = NSLock()
    private var process: Process?
    private var stdinPipe: Pipe?
    private var stdoutPipe: Pipe?
    private var readBuffer = Data()
    private var desiredRunning = false
    private var nextRestartUptime: TimeInterval = 0

    deinit {
        stop()
    }

    func setRunning(_ shouldRun: Bool) {
        lock.lock()
        desiredRunning = shouldRun
        let currentlyRunning = (process?.isRunning == true)
        let now = ProcessInfo.processInfo.systemUptime
        let canStart = shouldRun && !currentlyRunning && now >= nextRestartUptime
        lock.unlock()

        if !shouldRun && currentlyRunning {
            stop()
        } else if canStart {
            start()
        }
    }

    func sendCommand(_ line: String) -> Bool {
        lock.lock()
        let proc = process
        let pipe = stdinPipe
        lock.unlock()
        guard let proc, proc.isRunning, let pipe,
              let data = (line + "\n").data(using: .utf8) else {
            return false
        }
        do {
            try pipe.fileHandleForWriting.write(contentsOf: data)
            return true
        } catch {
            return false
        }
    }

    private func locateAdapterPaths() -> (script: String, dylib: String)? {
        let fm = FileManager.default
        if let resDir = Bundle.main.resourcePath,
           let fwDir = Bundle.main.privateFrameworksPath {
            let s = (resDir as NSString).appendingPathComponent("dm-mediaremote-adapter.pl")
            let d = (fwDir as NSString).appendingPathComponent("libDMMediaRemoteAdapter.dylib")
            if fm.fileExists(atPath: s) && fm.fileExists(atPath: d) {
                return (s, d)
            }
        }
        // Dev fallback relative to executable (e.g. Contents/MacOS/DeskMate)
        let exeDir = (Bundle.main.executablePath as NSString?)?.deletingLastPathComponent ?? ""
        if !exeDir.isEmpty {
            let contents = (exeDir as NSString).deletingLastPathComponent
            let s = (contents as NSString).appendingPathComponent("Resources/dm-mediaremote-adapter.pl")
            let d = (contents as NSString).appendingPathComponent("Frameworks/libDMMediaRemoteAdapter.dylib")
            if fm.fileExists(atPath: s) && fm.fileExists(atPath: d) {
                return (s, d)
            }
        }
        return nil
    }

    private func start() {
        guard let paths = locateAdapterPaths() else {
            lock.lock()
            nextRestartUptime = ProcessInfo.processInfo.systemUptime + 10.0
            lock.unlock()
            return
        }

        let proc = Process()
        proc.executableURL = URL(fileURLWithPath: "/usr/bin/perl")
        proc.arguments = [paths.script, paths.dylib]

        let inPipe = Pipe()
        let outPipe = Pipe()
        let errPipe = Pipe()
        proc.standardInput = inPipe
        proc.standardOutput = outPipe
        proc.standardError = errPipe

        outPipe.fileHandleForReading.readabilityHandler = { [weak self] handle in
            let chunk = handle.availableData
            guard !chunk.isEmpty else {
                handle.readabilityHandler = nil
                return
            }
            self?.consumeStdoutChunk(chunk)
        }

        errPipe.fileHandleForReading.readabilityHandler = { handle in
            let chunk = handle.availableData
            if chunk.isEmpty {
                handle.readabilityHandler = nil
            }
        }

        proc.terminationHandler = { [weak self] terminated in
            outPipe.fileHandleForReading.readabilityHandler = nil
            errPipe.fileHandleForReading.readabilityHandler = nil
            guard let self else { return }
            self.lock.lock()
            if self.process === terminated {
                self.process = nil
                self.stdinPipe = nil
                self.stdoutPipe = nil
                self.readBuffer.removeAll(keepingCapacity: false)
                self.nextRestartUptime = ProcessInfo.processInfo.systemUptime + 2.0
            }
            self.lock.unlock()
        }

        do {
            try proc.run()
            lock.lock()
            process = proc
            stdinPipe = inPipe
            stdoutPipe = outPipe
            readBuffer.removeAll(keepingCapacity: true)
            lock.unlock()
        } catch {
            lock.lock()
            nextRestartUptime = ProcessInfo.processInfo.systemUptime + 5.0
            lock.unlock()
        }
    }

    func stop() {
        lock.lock()
        let proc = process
        let inPipe = stdinPipe
        let outPipe = stdoutPipe
        process = nil
        stdinPipe = nil
        stdoutPipe = nil
        readBuffer.removeAll(keepingCapacity: false)
        lock.unlock()

        outPipe?.fileHandleForReading.readabilityHandler = nil
        if let inPipe {
            try? inPipe.fileHandleForWriting.write(contentsOf: Data("CMD:QUIT\n".utf8))
            try? inPipe.fileHandleForWriting.close()
        }
        if let proc, proc.isRunning {
            proc.terminate()
        }
    }

    private func consumeStdoutChunk(_ chunk: Data) {
        var lines: [Data] = []
        lock.lock()
        readBuffer.append(chunk)
        while let nl = readBuffer.firstIndex(of: 0x0A) {
            let lineData = readBuffer.subdata(in: readBuffer.startIndex..<nl)
            readBuffer.removeSubrange(readBuffer.startIndex...nl)
            if !lineData.isEmpty {
                lines.append(lineData)
            }
        }
        // Guard against unbounded buffer growth if malformed output arrives.
        if readBuffer.count > 2 * 1024 * 1024 {
            readBuffer.removeAll(keepingCapacity: false)
        }
        lock.unlock()

        for line in lines {
            guard let json = try? JSONSerialization.jsonObject(with: line) as? [String: Any] else {
                continue
            }
            if json["error"] != nil {
                continue
            }
            let empty = (json["empty"] as? Bool) ?? false
            let playing = (json["playing"] as? Bool) ?? false
            let title = (json["title"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            let artist = (json["artist"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            let album = (json["album"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            let bundleId = (json["bundleId"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            let appName = (json["appName"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            let durationSec = (json["duration"] as? NSNumber)?.doubleValue ?? 0.0
            let elapsedSec = (json["elapsedTime"] as? NSNumber)?.doubleValue ?? 0.0
            let playbackRate = (json["playbackRate"] as? NSNumber)?.doubleValue ?? (playing ? 1.0 : 0.0)
            let timestampEpoch = (json["timestamp"] as? NSNumber)?.doubleValue ?? Date().timeIntervalSince1970
            let artworkHash = (json["artworkHash"] as? NSNumber)?.uint64Value ?? 0
            var artworkData: Data? = nil
            if let b64 = json["artworkBase64"] as? String, !b64.isEmpty {
                artworkData = Data(base64Encoded: b64)
            }

            let ev = Event(
                empty: empty || title.isEmpty,
                playing: playing,
                title: title,
                artist: artist,
                album: album,
                bundleId: bundleId,
                appName: appName,
                durationSec: max(0.0, durationSec),
                elapsedSec: max(0.0, elapsedSec),
                playbackRate: max(0.0, playbackRate),
                timestampEpoch: timestampEpoch,
                artworkHash: artworkHash,
                artworkData: artworkData
            )
            DispatchQueue.main.async { [weak self] in
                self?.onEvent?(ev)
            }
        }
    }
}

/// Dynamic runtime bridge to DisplayServices.framework for built-in/Apple display brightness.
private final class DisplayBrightnessAdapter {
    typealias GetBrightnessFn = @convention(c) (CGDirectDisplayID, UnsafeMutablePointer<Float>) -> Int32
    typealias SetBrightnessFn = @convention(c) (CGDirectDisplayID, Float) -> Int32

    private let handle: UnsafeMutableRawPointer?
    private let getFn: GetBrightnessFn?
    private let setFn: SetBrightnessFn?

    init() {
        let path = "/System/Library/PrivateFrameworks/DisplayServices.framework/DisplayServices"
        let h = dlopen(path, RTLD_LAZY)
        self.handle = h
        if let h {
            self.getFn = dlsym(h, "DisplayServicesGetBrightness").map { unsafeBitCast($0, to: GetBrightnessFn.self) }
            self.setFn = dlsym(h, "DisplayServicesSetBrightness").map { unsafeBitCast($0, to: SetBrightnessFn.self) }
        } else {
            self.getFn = nil
            self.setFn = nil
        }
    }

    deinit {
        if let handle {
            dlclose(handle)
        }
    }

    private func targetDisplayID() -> CGDirectDisplayID {
        let main = CGMainDisplayID()
        if CGDisplayIsBuiltin(main) != 0 {
            return main
        }
        var count: UInt32 = 0
        var ids = [CGDirectDisplayID](repeating: 0, count: 8)
        if CGGetOnlineDisplayList(8, &ids, &count) == .success {
            for i in 0..<Int(count) where CGDisplayIsBuiltin(ids[i]) != 0 {
                return ids[i]
            }
        }
        return main
    }

    func getBrightnessPct() -> (UInt8, Bool) {
        guard let getFn else { return (0xFF, false) }
        var val: Float = 0
        let status = getFn(targetDisplayID(), &val)
        guard status == 0, val.isFinite else { return (0xFF, false) }
        return (UInt8(max(0, min(100, Int((val * 100.0).rounded())))), true)
    }

    func setBrightness(percent: Int32) -> Bool {
        guard let setFn else { return false }
        let clamped = max(0.0, min(1.0, Float(percent) / 100.0))
        return setFn(targetDisplayID(), clamped) == 0
    }
}

/// Dynamic runtime bridge to login.framework for immediate macOS screen lock.
private final class ScreenLockAdapter {
    typealias LockScreenFn = @convention(c) () -> Void

    private let handle: UnsafeMutableRawPointer?
    private let lockFn: LockScreenFn?

    init() {
        let path = "/System/Library/PrivateFrameworks/login.framework/Versions/Current/login"
        let h = dlopen(path, RTLD_LAZY)
        self.handle = h
        if let h {
            self.lockFn = dlsym(h, "SACLockScreenImmediate").map { unsafeBitCast($0, to: LockScreenFn.self) }
        } else {
            self.lockFn = nil
        }
    }

    deinit {
        if let handle {
            dlclose(handle)
        }
    }

    func lockImmediate() -> Bool {
        guard let lockFn else { return false }
        lockFn()
        return true
    }
}

/// Real-time 512-point Hann-windowed 16-band logarithmic FFT analyzer using Accelerate/vDSP.
private final class AudioSpectrumAnalyzer {
    private let fftSize = 512
    private let log2n: vDSP_Length = 9
    private let bandCount = 16
    private let fftSetup: FFTSetup?
    private var window: [Float]
    private var ringBuffer: [Float]
    private var ringWrite = 0
    private var smoothedBands: [Float]
    private var silentFrames = 0
    private var frameSeq: UInt32 = 0
    private var lastEmitUptime: TimeInterval = 0

    init() {
        self.fftSetup = vDSP_create_fftsetup(log2n, FFTRadix(kFFTRadix2))
        self.window = [Float](repeating: 0, count: fftSize)
        vDSP_hann_window(&self.window, vDSP_Length(fftSize), Int32(vDSP_HANN_NORM))
        self.ringBuffer = [Float](repeating: 0, count: fftSize)
        self.smoothedBands = [Float](repeating: 0, count: bandCount)
    }

    deinit {
        if let fftSetup {
            vDSP_destroy_fftsetup(fftSetup)
        }
    }

    /// Feeds interleaved S16LE PCM; returns encoded `0x15 TouchBarSpectrum` payload at ~24Hz when ready.
    func processPCM(_ pcm: Data, sampleRate: UInt32, channels: UInt8, minIntervalSec: TimeInterval) -> Data? {
        let ch = max(1, Int(channels))
        let frameStride = ch * 2
        let frameCount = pcm.count / frameStride
        guard frameCount > 0 else { return nil }

        pcm.withUnsafeBytes { raw in
            guard let samples = raw.bindMemory(to: Int16.self).baseAddress else { return }
            let scale: Float = 1.0 / 32768.0
            for i in 0..<frameCount {
                var mono: Float = Float(samples[i * ch]) * scale
                if ch >= 2 {
                    mono = (mono + Float(samples[i * ch + 1]) * scale) * 0.5
                }
                ringBuffer[ringWrite] = mono
                ringWrite = (ringWrite + 1) % fftSize
            }
        }

        let now = ProcessInfo.processInfo.systemUptime
        guard (now - lastEmitUptime) >= minIntervalSec else { return nil }
        lastEmitUptime = now

        guard let fftSetup else { return nil }

        var ordered = [Float](repeating: 0, count: fftSize)
        let tailCount = fftSize - ringWrite
        for i in 0..<tailCount {
            ordered[i] = ringBuffer[ringWrite + i]
        }
        for i in 0..<ringWrite {
            ordered[tailCount + i] = ringBuffer[i]
        }

        var rms: Float = 0
        vDSP_rmsqv(ordered, 1, &rms, vDSP_Length(fftSize))
        if rms < 0.0015 {
            silentFrames += 1
            if silentFrames == 24 {
                frameSeq &+= 1
                return encodeSpectrum(peak: 0, silent: true, seq: frameSeq, bands: [UInt8](repeating: 0, count: bandCount))
            }
            if silentFrames > 24 {
                return nil
            }
        } else {
            silentFrames = 0
        }

        var windowed = [Float](repeating: 0, count: fftSize)
        vDSP_vmul(ordered, 1, window, 1, &windowed, 1, vDSP_Length(fftSize))

        let halfN = fftSize / 2
        var realp = [Float](repeating: 0, count: halfN)
        var imagp = [Float](repeating: 0, count: halfN)
        var mags = [Float](repeating: 0, count: halfN)

        realp.withUnsafeMutableBufferPointer { rBuf in
            imagp.withUnsafeMutableBufferPointer { iBuf in
                var split = DSPSplitComplex(realp: rBuf.baseAddress!, imagp: iBuf.baseAddress!)
                windowed.withUnsafeBufferPointer { wBuf in
                    wBuf.baseAddress!.withMemoryRebound(to: DSPComplex.self, capacity: halfN) { cPtr in
                        vDSP_ctoz(cPtr, 2, &split, 1, vDSP_Length(halfN))
                    }
                }
                vDSP_fft_zrip(fftSetup, &split, 1, log2n, FFTDirection(FFT_FORWARD))
                vDSP_zvmags(&split, 1, &mags, 1, vDSP_Length(halfN))
            }
        }

        let sr = Double(max(8000, Int(sampleRate)))
        let binHz = sr / Double(fftSize)
        let minFreq = 60.0
        let maxFreq = min(14000.0, sr * 0.45)
        let ratio = pow(maxFreq / minFreq, 1.0 / Double(bandCount))
        let powerScale: Float = 1.0 / Float(fftSize * fftSize)

        var outBands = [UInt8](repeating: 0, count: bandCount)
        var maxPeak: Float = 0

        for b in 0..<bandCount {
            let fLow = minFreq * pow(ratio, Double(b))
            let fHigh = fLow * ratio
            let binStart = max(1, min(halfN - 1, Int(floor(fLow / binHz))))
            let binEnd = max(binStart, min(halfN - 1, Int(ceil(fHigh / binHz))))
            var sum: Float = 0
            for k in binStart...binEnd {
                sum += mags[k]
            }
            let avgPower = (sum * powerScale) / Float(binEnd - binStart + 1)
            let db = 10.0 * log10f(max(avgPower, 1e-12))
            let tiltDb = Float(b) * 0.9
            let norm = max(0.0, min(1.0, (db + tiltDb + 58.0) / 50.0))
            let prev = smoothedBands[b]
            let smoothed = norm > prev ? (prev + (norm - prev) * 0.68) : (prev + (norm - prev) * 0.32)
            smoothedBands[b] = smoothed
            maxPeak = max(maxPeak, smoothed)
            outBands[b] = UInt8(max(0, min(255, Int((smoothed * 255.0).rounded()))))
        }

        frameSeq &+= 1
        let peakByte = UInt8(max(0, min(255, Int((maxPeak * 255.0).rounded()))))
        return encodeSpectrum(peak: peakByte, silent: false, seq: frameSeq, bands: outBands)
    }

    /// Graceful multi-band musical groove used ONLY when macOS ProcessTap audio capture
    /// is unavailable while MediaRemote confirms active music playback.
    func synthesizeFallback(now: TimeInterval, trackId: UInt32, isPlaying: Bool, minIntervalSec: TimeInterval) -> Data? {
        guard (now - lastEmitUptime) >= minIntervalSec else { return nil }
        lastEmitUptime = now

        if !isPlaying {
            silentFrames += 1
            if silentFrames == 1 {
                for i in 0..<bandCount { smoothedBands[i] = 0 }
                frameSeq &+= 1
                return encodeSpectrum(peak: 0, silent: true, seq: frameSeq, bands: [UInt8](repeating: 0, count: bandCount))
            }
            return nil
        }

        silentFrames = 0
        let seedPhase = Double(trackId % 997) * 0.013
        let t = now + seedPhase
        let beatRaw = 0.5 + 0.5 * sin(t * 7.8)
        let kick = pow(beatRaw, 2.4)
        let snare = pow(0.5 + 0.5 * sin(t * 3.9 + 1.57), 3.0)

        var outBands = [UInt8](repeating: 0, count: bandCount)
        var maxPeak: Float = 0
        for b in 0..<bandCount {
            let bf = Double(b) / Double(max(1, bandCount - 1))
            let wave1 = 0.5 + 0.5 * sin(t * (5.2 + bf * 6.4) + Double(b) * 0.72)
            let wave2 = 0.5 + 0.5 * cos(t * (8.9 - bf * 3.1) + Double(b) * 1.19)
            let bassWeight = max(0.0, 1.0 - bf * 1.8)
            let midWeight = max(0.0, 1.0 - abs(bf - 0.45) * 2.2)
            let highWeight = max(0.0, (bf - 0.4) * 1.4)
            let rawLevel = 0.14
                + 0.46 * kick * bassWeight
                + 0.34 * wave1 * (0.45 + 0.55 * midWeight)
                + 0.24 * snare * midWeight
                + 0.26 * wave2 * (0.35 + 0.65 * highWeight)
            let target = Float(max(0.08, min(0.94, rawLevel)))
            let prev = smoothedBands[b]
            let smoothed = target > prev ? (prev + (target - prev) * 0.62) : (prev + (target - prev) * 0.30)
            smoothedBands[b] = smoothed
            maxPeak = max(maxPeak, smoothed)
            outBands[b] = UInt8(max(12, min(245, Int((smoothed * 255.0).rounded()))))
        }
        frameSeq &+= 1
        let peakByte = UInt8(max(0, min(255, Int((maxPeak * 255.0).rounded()))))
        return encodeSpectrum(peak: peakByte, silent: false, seq: frameSeq, bands: outBands)
    }

    private func encodeSpectrum(peak: UInt8, silent: Bool, seq: UInt32, bands: [UInt8]) -> Data {
        var out = Data(capacity: 12 + bands.count)
        out.append(1) // encoding_version
        out.append(UInt8(bands.count))
        out.append(peak)
        out.append(silent ? 0x01 : 0x00)
        out.append(contentsOf: [0, 0, 0, 0])
        out.append(UInt8(seq & 0xFF))
        out.append(UInt8((seq >> 8) & 0xFF))
        out.append(UInt8((seq >> 16) & 0xFF))
        out.append(UInt8((seq >> 24) & 0xFF))
        out.append(contentsOf: bands)
        return out
    }
}

/// Coordinates Touch Bar protocol (ControlOpcode 0x10..0x17) on macOS Host:
/// - Tracks per-link subscriptions (`0x10`) and sleeps collectors when idle
/// - Publishes system state (`0x11`: active app, IME, volume, brightness, CPU/RAM, battery)
/// - Event-driven Now Playing via `MediaRemoteStreamClient` (`0x12` + `0x14`, background-safe, zero polling)
/// - Optional async synced LRC lyrics (`0x13`: local cache + NetEase / QQ / KuGou / LRCLIB)
/// - Real-time 16-band logarithmic FFT audio spectrum (`0x15`)
/// - Executes semantic client actions (`0x16`)
final class TouchBarCoordinator {
    static let shared = TouchBarCoordinator()

    private struct Subscription {
        var featureMask: UInt16 = 0
        var flags: UInt8 = 0
        var spectrumHz: UInt8 = 24
        var spectrumBands: UInt8 = 16
        var artMaxPx: UInt8 = 64
        var systemStatsHz: UInt8 = 1
    }

    private struct LyricLine {
        let startMs: UInt32
        let text: String
        let subText: String
    }

    private struct CachedLyricsPayload: Codable {
        let syncedLrc: String
        let transLrc: String
        let fallbackArtUrl: String?
    }

    private struct LyricsResolution {
        let lines: [LyricLine]
        let fallbackArtUrl: String?
    }

    private struct MediaSnapshot: Equatable {
        var playbackState: UInt8 = 0 // 0=Stopped, 1=Playing, 2=Paused
        var trackId: UInt32 = 0
        var durationMs: UInt32 = 0
        var anchorPositionMs: UInt32 = 0
        var anchorUptimeSec: TimeInterval = 0
        var playbackRate: Double = 1.0
        var title: String = ""
        var artist: String = ""
        var album: String = ""
        var sourceApp: String = ""

        func estimatedPositionMs(now: TimeInterval) -> UInt32 {
            guard playbackState == 1 else { return anchorPositionMs }
            let elapsedMs = max(0.0, (now - anchorUptimeSec) * 1000.0) * playbackRate
            let est = Double(anchorPositionMs) + elapsedMs
            if durationMs > 0 {
                return UInt32(min(Double(durationMs), est))
            }
            return UInt32(est)
        }
    }

    private var subscriptions: [UInt64: Subscription] = [:]
    private let subLock = NSLock()

    private let mrStream = MediaRemoteStreamClient()
    private let displayBrightness = DisplayBrightnessAdapter()
    private let screenLock = ScreenLockAdapter()
    private let spectrumAnalyzer = AudioSpectrumAnalyzer()
    private let spectrumLock = NSLock()

    private var lastSystemPushTime: TimeInterval = 0
    private var lastMediaAnchorPushTime: TimeInterval = 0
    private var lastLyricTickTime: TimeInterval = 0
    private var lastRealSpectrumUptime: TimeInterval = 0
    private var lastAppId: String = ""
    private var currentMedia = MediaSnapshot()
    private var mediaDirty = false
    private var lastSentLyricTrackId: UInt32 = 0
    private var lastSentLyricLineIndex: UInt32 = UInt32.max
    private var lastSentArtTrackId: UInt32 = 0
    private var lastArtworkHash: UInt64 = 0
    private var lastArtBody: Data?

    private var lyricLinesByTrack: [UInt32: [LyricLine]] = [:]
    private var lyricFetchInFlight: Set<UInt32> = []
    private let lyricQueue = DispatchQueue(label: "com.deskmate.touchbar.lyrics", qos: .utility)
    private let stateLock = NSLock()

    var wantsAudioSpectrum: Bool {
        subLock.lock()
        defer { subLock.unlock() }
        return subscriptions.values.contains { ($0.featureMask & 0x0010) != 0 && $0.spectrumHz > 0 }
    }

    private init() {
        mrStream.onEvent = { [weak self] ev in
            self?.handleMediaRemoteEvent(ev)
        }
    }

    private func makeTrackId(title: String, artist: String, durationMs: UInt32) -> UInt32 {
        let t = title.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        guard !t.isEmpty else { return 0 }
        let a = artist.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        return fnv1a32("\(t)|\(a)|\(durationMs / 1000)")
    }

    private static let friendlyAppNames: [(match: String, name: String)] = [
        ("com.soda.music", "汽水音乐"),
        ("com.bytedance.luna", "汽水音乐"),
        ("com.luna.music", "汽水音乐"),
        ("com.netease.163music", "网易云音乐"),
        ("com.tencent.qqmusicmac", "QQ音乐"),
        ("com.kugou", "酷狗音乐"),
        ("com.kuwo", "酷我音乐"),
        ("cn.toside.music", "洛雪音乐"),
        ("com.qier222.yesplaymusic", "YesPlayMusic"),
        ("sh.cider", "Cider"),
        ("com.spotify.client", "Spotify"),
        ("com.apple.music", "Apple Music"),
        ("org.videolan.vlc", "VLC"),
        ("com.colliderli.iina", "IINA"),
        ("com.google.chrome", "Chrome"),
        ("com.apple.safari", "Safari"),
        ("com.microsoft.edgemac", "Edge"),
        ("company.thebrowser.browser", "Arc")
    ]

    private func resolveSourceAppName(bundleId: String, appName: String) -> String {
        let lower = bundleId.lowercased()
        for (match, friendly) in Self.friendlyAppNames where lower.hasPrefix(match) {
            return friendly
        }
        if !appName.isEmpty {
            return appName
        }
        return "正在播放"
    }

    private func handleMediaRemoteEvent(_ ev: MediaRemoteStreamClient.Event) {
        let nowUptime = ProcessInfo.processInfo.systemUptime
        if ev.empty {
            if currentMedia.trackId != 0 || currentMedia.playbackState != 0 {
                currentMedia = MediaSnapshot()
                lastSentLyricTrackId = 0
                lastSentLyricLineIndex = UInt32.max
                lastSentArtTrackId = 0
                lastArtworkHash = 0
                lastArtBody = nil
                mediaDirty = true
            }
            return
        }

        let durationMs = UInt32(max(0.0, ev.durationSec * 1000.0))
        let trackId = makeTrackId(title: ev.title, artist: ev.artist, durationMs: durationMs)
        let rate = ev.playing ? (ev.playbackRate > 0.01 ? ev.playbackRate : 1.0) : 0.0
        var liveElapsedSec = ev.elapsedSec
        if ev.playing && ev.timestampEpoch > 0 {
            let delta = Date().timeIntervalSince1970 - ev.timestampEpoch
            if delta > 0 && delta < 3600 {
                liveElapsedSec += delta * rate
            }
        }
        let rawPosMs = max(0.0, liveElapsedSec * 1000.0)
        let posMs = durationMs > 0 ? UInt32(min(Double(durationMs), rawPosMs)) : UInt32(rawPosMs)
        let sourceApp = resolveSourceAppName(bundleId: ev.bundleId, appName: ev.appName)

        let next = MediaSnapshot(
            playbackState: ev.playing ? 1 : 2,
            trackId: trackId,
            durationMs: durationMs,
            anchorPositionMs: posMs,
            anchorUptimeSec: nowUptime,
            playbackRate: rate,
            title: ev.title,
            artist: ev.artist,
            album: ev.album,
            sourceApp: sourceApp
        )

        let trackChanged = (next.trackId != currentMedia.trackId)
        let stateChanged = (next.playbackState != currentMedia.playbackState)
        let durationChanged = (next.durationMs != currentMedia.durationMs)
        let estBefore = currentMedia.estimatedPositionMs(now: nowUptime)
        let posDiff = abs(Int64(next.anchorPositionMs) - Int64(estBefore))

        currentMedia = next
        if trackChanged || stateChanged || durationChanged || posDiff > 450 {
            mediaDirty = true
        }

        if trackChanged {
            lastSentLyricTrackId = 0
            lastSentLyricLineIndex = UInt32.max
            lastSentArtTrackId = 0
            lastArtworkHash = 0
            lastArtBody = nil
            if next.trackId != 0 {
                ensureLyricsFetched(for: next)
            }
        }

        if next.trackId != 0 {
            if let artBytes = ev.artworkData, !artBytes.isEmpty,
               (ev.artworkHash != lastArtworkHash || lastArtBody == nil) {
                if let encoded = encodeMediaArt(trackId: next.trackId, rawImageData: artBytes, maxPx: 64) {
                    lastArtworkHash = ev.artworkHash
                    lastArtBody = encoded
                    lastSentArtTrackId = 0
                    mediaDirty = true
                }
            } else if ev.artworkHash == 0 && trackChanged {
                lastArtworkHash = 0
                lastArtBody = nil
            }
        }
    }

    func ingestAudioPCM(_ pcm: Data, sampleRate: UInt32, channels: UInt8, bridge: OpaquePointer) {
        lastRealSpectrumUptime = ProcessInfo.processInfo.systemUptime
        subLock.lock()
        let targets = subscriptions.compactMap { (linkID, sub) -> (UInt64, UInt8)? in
            guard (sub.featureMask & 0x0010) != 0 && sub.spectrumHz > 0 else { return nil }
            return (linkID, sub.spectrumHz)
        }
        subLock.unlock()
        guard !targets.isEmpty else { return }

        let maxHz = targets.map(\.1).max() ?? 24
        let minInterval = 1.0 / Double(max(10, min(30, Int(maxHz))))

        spectrumLock.lock()
        let encoded = spectrumAnalyzer.processPCM(pcm, sampleRate: sampleRate, channels: channels, minIntervalSec: minInterval)
        spectrumLock.unlock()

        guard let encoded else { return }
        for (linkID, _) in targets {
            send(bridge: bridge, linkID: linkID, opcode: 0x15, body: encoded)
        }
    }

    func tickSpectrumFallbackIfDue(bridge: OpaquePointer, linkID: UInt64) {
        let now = ProcessInfo.processInfo.systemUptime
        guard (now - lastRealSpectrumUptime) > 0.35 else { return }
        subLock.lock()
        let sub = subscriptions[linkID]
        subLock.unlock()
        guard let sub, (sub.featureMask & 0x0010) != 0, sub.spectrumHz > 0 else { return }
        let minInterval = 1.0 / Double(max(10, min(30, Int(sub.spectrumHz))))
        let isPlaying = (currentMedia.playbackState == 1)

        spectrumLock.lock()
        let encoded = spectrumAnalyzer.synthesizeFallback(
            now: now,
            trackId: currentMedia.trackId,
            isPlaying: isPlaying,
            minIntervalSec: minInterval
        )
        spectrumLock.unlock()

        if let encoded {
            send(bridge: bridge, linkID: linkID, opcode: 0x15, body: encoded)
        }
    }

    func tick(bridge: OpaquePointer, linkIDs: [UInt64]) {
        let activeSet = Set(linkIDs)
        subLock.lock()
        subscriptions = subscriptions.filter { activeSet.contains($0.key) }
        subLock.unlock()

        var opcode: UInt8 = 0
        var bodyBuf = [UInt8](repeating: 0, count: 4096)
        var bodyLen: Int = 0
        for linkID in linkIDs {
            while dm_bridge_take_touch_bar_for_link(bridge, linkID, &opcode, &bodyBuf, bodyBuf.count, &bodyLen) != 0 {
                let data = Data(bodyBuf.prefix(bodyLen))
                handleInbound(bridge: bridge, linkID: linkID, opcode: opcode, body: data)
            }
        }

        subLock.lock()
        let subscribedLinks = subscriptions.filter { $0.value.featureMask != 0 }
        subLock.unlock()

        let wantsMedia = subscribedLinks.values.contains { ($0.featureMask & 0x000E) != 0 }
        mrStream.setRunning(wantsMedia)

        guard !subscribedLinks.isEmpty else { return }

        let now = ProcessInfo.processInfo.systemUptime

        // 1. System state (0x11)
        let frontBundle = NSWorkspace.shared.frontmostApplication?.bundleIdentifier ?? ""
        if frontBundle != lastAppId || (now - lastSystemPushTime) >= 1.0 {
            lastAppId = frontBundle
            lastSystemPushTime = now
            let sysBody = encodeSystemState()
            for (linkID, sub) in subscribedLinks where (sub.featureMask & 0x0001) != 0 {
                send(bridge: bridge, linkID: linkID, opcode: 0x11, body: sysBody)
            }
        }

        // 2. Push MediaState (0x12), MediaArt (0x14), and optional Synced Lyrics (0x13)
        pushMediaAndLyrics(bridge: bridge, subscribedLinks: subscribedLinks, now: now)
    }

    func tickLyricsIfDue(bridge: OpaquePointer, linkID: UInt64) {
        let now = ProcessInfo.processInfo.systemUptime
        guard (now - lastLyricTickTime) >= 0.08 else { return }
        subLock.lock()
        let sub = subscriptions[linkID]
        subLock.unlock()
        guard let sub, (sub.featureMask & 0x0004) != 0, currentMedia.playbackState == 1 else { return }
        lastLyricTickTime = now
        pushSyncedLyrics(bridge: bridge, subscribedLinks: [linkID: sub], now: now)
    }

    private func pushMediaAndLyrics(bridge: OpaquePointer, subscribedLinks: [UInt64: Subscription], now: TimeInterval) {
        let cachedLines: [LyricLine]? = {
            stateLock.lock()
            defer { stateLock.unlock() }
            return lyricLinesByTrack[currentMedia.trackId]
        }()

        let estPosMs = currentMedia.estimatedPositionMs(now: now)
        if mediaDirty || (currentMedia.playbackState == 1 && (now - lastMediaAnchorPushTime) >= 3.0) {
            mediaDirty = false
            lastMediaAnchorPushTime = now
            let mediaBody = encodeMediaState(
                currentMedia,
                positionMs: estPosMs,
                hasLyrics: (cachedLines?.isEmpty == false),
                hasArt: (lastArtBody != nil)
            )
            for (linkID, sub) in subscribedLinks where (sub.featureMask & 0x0002) != 0 {
                send(bridge: bridge, linkID: linkID, opcode: 0x12, body: mediaBody)
            }
        }

        if currentMedia.trackId != 0, lastSentArtTrackId != currentMedia.trackId, let artBody = lastArtBody {
            lastSentArtTrackId = currentMedia.trackId
            for (linkID, sub) in subscribedLinks where (sub.featureMask & 0x0008) != 0 {
                send(bridge: bridge, linkID: linkID, opcode: 0x14, body: artBody)
            }
        }

        pushSyncedLyrics(bridge: bridge, subscribedLinks: subscribedLinks, now: now)
    }

    private func pushSyncedLyrics(bridge: OpaquePointer, subscribedLinks: [UInt64: Subscription], now: TimeInterval) {
        guard currentMedia.trackId != 0 else {
            if lastSentLyricTrackId != 0 {
                lastSentLyricTrackId = 0
                lastSentLyricLineIndex = UInt32.max
                let clearBody = encodeLyricState(trackId: 0, lineIndex: UInt32.max, startMs: 0, endMs: 0, text: "", subText: "", nextText: "")
                for (linkID, sub) in subscribedLinks where (sub.featureMask & 0x0004) != 0 {
                    send(bridge: bridge, linkID: linkID, opcode: 0x13, body: clearBody)
                }
            }
            return
        }

        let cachedLines: [LyricLine]? = {
            stateLock.lock()
            defer { stateLock.unlock() }
            return lyricLinesByTrack[currentMedia.trackId]
        }()

        let estPosMs = currentMedia.estimatedPositionMs(now: now)
        let evalPosMs = currentMedia.playbackState == 1 ? (estPosMs + 220) : estPosMs

        if let lines = cachedLines, !lines.isEmpty {
            if let idx = findActiveLyricIndex(lines: lines, positionMs: evalPosMs) {
                let lineIndexU32 = UInt32(idx)
                if lastSentLyricTrackId != currentMedia.trackId || lastSentLyricLineIndex != lineIndexU32 {
                    lastSentLyricTrackId = currentMedia.trackId
                    lastSentLyricLineIndex = lineIndexU32
                    let nextText = (idx + 1 < lines.count) ? lines[idx + 1].text : ""
                    let endMs = (idx + 1 < lines.count)
                        ? max(lines[idx].startMs, lines[idx + 1].startMs)
                        : max(lines[idx].startMs + 4000, currentMedia.durationMs)
                    let lyricBody = encodeLyricState(
                        trackId: currentMedia.trackId,
                        lineIndex: lineIndexU32,
                        startMs: lines[idx].startMs,
                        endMs: endMs,
                        text: lines[idx].text,
                        subText: lines[idx].subText,
                        nextText: nextText
                    )
                    for (linkID, sub) in subscribedLinks where (sub.featureMask & 0x0004) != 0 {
                        send(bridge: bridge, linkID: linkID, opcode: 0x13, body: lyricBody)
                    }
                }
            } else {
                let introIdx = UInt32.max - 1
                if lastSentLyricTrackId != currentMedia.trackId || lastSentLyricLineIndex != introIdx {
                    lastSentLyricTrackId = currentMedia.trackId
                    lastSentLyricLineIndex = introIdx
                    let firstEnd = lines.first?.startMs ?? 0
                    let firstNext = lines.first?.text ?? ""
                    let lyricBody = encodeLyricState(
                        trackId: currentMedia.trackId,
                        lineIndex: UInt32.max,
                        startMs: 0,
                        endMs: firstEnd,
                        text: "",
                        subText: "",
                        nextText: firstNext
                    )
                    for (linkID, sub) in subscribedLinks where (sub.featureMask & 0x0004) != 0 {
                        send(bridge: bridge, linkID: linkID, opcode: 0x13, body: lyricBody)
                    }
                }
            }
            return
        }

        if lastSentLyricTrackId != currentMedia.trackId {
            lastSentLyricTrackId = currentMedia.trackId
            lastSentLyricLineIndex = UInt32.max
            let clearBody = encodeLyricState(trackId: currentMedia.trackId, lineIndex: UInt32.max, startMs: 0, endMs: 0, text: "", subText: "", nextText: "")
            for (linkID, sub) in subscribedLinks where (sub.featureMask & 0x0004) != 0 {
                send(bridge: bridge, linkID: linkID, opcode: 0x13, body: clearBody)
            }
        }
    }

    private func handleInbound(bridge: OpaquePointer, linkID: UInt64, opcode: UInt8, body: Data) {
        if opcode == 0x10 {
            guard body.count == 12, body[0] == 1 else { return }
            let flags = body[1]
            let requestedMask = UInt16(body[2]) | (UInt16(body[3]) << 8)
            let supportedMask: UInt16 = 0x001F
            let grantedMask = requestedMask & supportedMask
            subLock.lock()
            if requestedMask == 0 {
                subscriptions.removeValue(forKey: linkID)
            } else {
                subscriptions[linkID] = Subscription(
                    featureMask: grantedMask,
                    flags: flags,
                    spectrumHz: body[4],
                    spectrumBands: body[5],
                    artMaxPx: body[6],
                    systemStatsHz: body[7]
                )
            }
            subLock.unlock()
            var ack = [UInt8](repeating: 0, count: 12)
            ack[0] = 1
            ack[1] = flags | 0x01
            ack[2] = UInt8(grantedMask & 0xFF)
            ack[3] = UInt8((grantedMask >> 8) & 0xFF)
            ack[4] = body[4]
            ack[5] = body[5]
            ack[6] = body[6]
            ack[7] = body[7]
            send(bridge: bridge, linkID: linkID, opcode: 0x10, body: Data(ack))
            if grantedMask != 0 {
                lastSystemPushTime = 0
                mediaDirty = true
                lastSentLyricLineIndex = UInt32.max
                lastSentArtTrackId = 0
                _ = mrStream.sendCommand("CMD:PING")
            }
        } else if opcode == 0x16 {
            guard body.count >= 12, body[0] == 1 else { return }
            let actionKind = body[1]
            let paramRaw = UInt32(body[4]) | (UInt32(body[5]) << 8) | (UInt32(body[6]) << 16) | (UInt32(body[7]) << 24)
            let paramI32 = Int32(bitPattern: paramRaw)
            let payloadLen = Int(UInt16(body[8]) | (UInt16(body[9]) << 8))
            let payload: String
            if payloadLen > 0 && 12 + payloadLen <= body.count {
                payload = String(data: body.subdata(in: 12..<(12 + payloadLen)), encoding: .utf8) ?? ""
            } else {
                payload = ""
            }
            executeAction(kind: actionKind, param: paramI32, payload: payload)
        }
    }

    private func send(bridge: OpaquePointer, linkID: UInt64, opcode: UInt8, body: Data) {
        body.withUnsafeBytes { raw in
            let ptr = raw.bindMemory(to: UInt8.self).baseAddress
            _ = dm_bridge_send_touch_bar_for_link(bridge, linkID, opcode, ptr, body.count)
        }
    }

    // MARK: - Album Art Compression & Dominant Color (0x14)

    private func encodeMediaArt(trackId: UInt32, rawImageData: Data, maxPx: Int) -> Data? {
        guard let src = CGImageSourceCreateWithData(rawImageData as CFData, nil) else { return nil }
        let thumbOpts: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceThumbnailMaxPixelSize: max(32, min(96, maxPx)),
            kCGImageSourceCreateThumbnailWithTransform: true
        ]
        guard let cgImg = CGImageSourceCreateThumbnailAtIndex(src, 0, thumbOpts as CFDictionary) else { return nil }
        let (r, g, b) = extractAccentRGB(from: cgImg)

        var jpegData: Data?
        for quality in [0.72, 0.55, 0.38] {
            let mutable = NSMutableData()
            guard let dest = CGImageDestinationCreateWithData(mutable, "public.jpeg" as CFString, 1, nil) else { continue }
            let props: [CFString: Any] = [kCGImageDestinationLossyCompressionQuality: quality]
            CGImageDestinationAddImage(dest, cgImg, props as CFDictionary)
            if CGImageDestinationFinalize(dest), mutable.length <= 3600 {
                jpegData = mutable as Data
                break
            }
        }
        guard let finalJpeg = jpegData else { return nil }

        var out = Data(capacity: 16 + finalJpeg.count)
        out.append(1) // encoding_version
        out.append(2) // TouchBarArtFormat::Jpeg
        appendU16(&out, UInt16(cgImg.width))
        appendU16(&out, UInt16(cgImg.height))
        out.append(r)
        out.append(g)
        out.append(b)
        out.append(0)
        appendU16(&out, UInt16(finalJpeg.count))
        appendU32(&out, trackId)
        out.append(finalJpeg)
        return out
    }

    private func extractAccentRGB(from image: CGImage) -> (UInt8, UInt8, UInt8) {
        let size = 8
        var rgba = [UInt8](repeating: 0, count: size * size * 4)
        let colorSpace = CGColorSpaceCreateDeviceRGB()
        guard let ctx = CGContext(
            data: &rgba,
            width: size,
            height: size,
            bitsPerComponent: 8,
            bytesPerRow: size * 4,
            space: colorSpace,
            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
        ) else {
            return (78, 162, 255)
        }
        ctx.draw(image, in: CGRect(x: 0, y: 0, width: size, height: size))
        var bestR: UInt8 = 78
        var bestG: UInt8 = 162
        var bestB: UInt8 = 255
        var bestScore: Int = -1
        for i in stride(from: 0, to: rgba.count, by: 4) {
            let r = Int(rgba[i])
            let g = Int(rgba[i + 1])
            let b = Int(rgba[i + 2])
            let maxC = max(r, max(g, b))
            let minC = min(r, min(g, b))
            let sat = maxC - minC
            let score = sat * 2 + maxC
            if maxC > 50 && score > bestScore {
                bestScore = score
                bestR = UInt8(r)
                bestG = UInt8(g)
                bestB = UInt8(b)
            }
        }
        return (bestR, bestG, bestB)
    }

    // MARK: - System State (0x11)

    private func encodeSystemState() -> Data {
        let app = NSWorkspace.shared.frontmostApplication
        let appId = String((app?.bundleIdentifier ?? "").prefix(120))
        let appName = String((app?.localizedName ?? "").prefix(60))
        let appCategory = classifyApp(bundleId: appId)
        let (imeMode, imeLabel) = currentImeInfo()
        let (volumePct, muted, volumeValid) = readSystemVolume()
        let (brightnessPct, brightnessValid) = displayBrightness.getBrightnessPct()
        let (batteryPct, charging, batteryValid) = readBatteryInfo()
        let (cpuPct, memPct) = readCpuMemUsage()

        var stateFlags: UInt16 = 0
        if muted { stateFlags |= 0x0001 }
        if charging { stateFlags |= 0x0002 }
        if NSEvent.modifierFlags.contains(.capsLock) { stateFlags |= 0x0004 }
        if batteryValid { stateFlags |= 0x0008 }
        if brightnessValid { stateFlags |= 0x0010 }
        if volumeValid { stateFlags |= 0x0020 }

        var out = Data()
        out.append(1)
        out.append(appCategory)
        appendU16(&out, stateFlags)
        out.append(volumePct)
        out.append(brightnessPct)
        out.append(cpuPct)
        out.append(memPct)
        out.append(batteryPct)
        out.append(imeMode)
        appendU16(&out, 0)
        appendU64(&out, UInt64(Date().timeIntervalSince1970 * 1000.0))
        appendStrU8(&out, appId, maxLen: 128)
        appendStrU8(&out, appName, maxLen: 64)
        appendStrU8(&out, imeLabel, maxLen: 16)
        return out
    }

    private func classifyApp(bundleId: String) -> UInt8 {
        let lower = bundleId.lowercased()
        if lower.contains("vscode") || lower.contains("cursor") || lower.contains("xcode") ||
           lower.contains("jetbrains") || lower.contains("zed") || lower.contains("windsurf") {
            return 1
        }
        if lower.contains("safari") || lower.contains("chrome") || lower.contains("firefox") ||
           lower.contains("edge") || lower.contains("arc") || lower.contains("brave") {
            return 2
        }
        if lower.contains("terminal") || lower.contains("iterm") || lower.contains("warp") ||
           lower.contains("kitty") || lower.contains("alacritty") {
            return 3
        }
        if lower.contains("music") || lower.contains("spotify") || lower.contains("netease") ||
           lower.contains("qqmusic") || lower.contains("kugou") || lower.contains("luna") ||
           lower.contains("soda") || lower.contains("vlc") || lower.contains("iina") {
            return 4
        }
        if lower.contains("figma") || lower.contains("photoshop") || lower.contains("finalcut") ||
           lower.contains("sketch") || lower.contains("pixelmator") {
            return 5
        }
        if lower.contains("wechat") || lower.contains("xinwechat") || lower.contains("slack") ||
           lower.contains("discord") || lower.contains("telegram") || lower.contains("lark") {
            return 7
        }
        return 0
    }

    private func currentImeInfo() -> (UInt8, String) {
        guard let source = TISCopyCurrentKeyboardInputSource()?.takeRetainedValue(),
              let rawPtr = TISGetInputSourceProperty(source, kTISPropertyInputSourceID) else {
            return (0, "EN")
        }
        let sourceId = Unmanaged<CFString>.fromOpaque(rawPtr).takeUnretainedValue() as String
        let lower = sourceId.lowercased()
        if lower.contains("pinyin") || lower.contains("wubi") || lower.contains("shuangpin") ||
           lower.contains("sogou") || lower.contains("rime") || lower.contains("scim") ||
           lower.contains("chinese") || lower.contains("tcim") {
            return (2, "中")
        }
        if lower.contains("japanese") || lower.contains("kotoeri") {
            return (3, "あ")
        }
        if lower.contains("korean") {
            return (4, "한")
        }
        return (1, "EN")
    }

    private func defaultOutputAudioDevice() -> AudioDeviceID {
        var deviceId = AudioDeviceID(0)
        var size = UInt32(MemoryLayout<AudioDeviceID>.size)
        var address = AudioObjectPropertyAddress(
            mSelector: kAudioHardwarePropertyDefaultOutputDevice,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        let status = AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &address, 0, nil, &size, &deviceId)
        return status == noErr ? deviceId : AudioDeviceID(0)
    }

    private func readSystemVolume() -> (UInt8, Bool, Bool) {
        let deviceId = defaultOutputAudioDevice()
        guard deviceId != 0 else { return (0xFF, false, false) }
        var volume: Float32 = 0
        var volSize = UInt32(MemoryLayout<Float32>.size)
        var volAddr = AudioObjectPropertyAddress(
            mSelector: kAudioHardwareServiceDeviceProperty_VirtualMainVolume,
            mScope: kAudioDevicePropertyScopeOutput,
            mElement: kAudioObjectPropertyElementMain
        )
        let volOk = AudioObjectGetPropertyData(deviceId, &volAddr, 0, nil, &volSize, &volume) == noErr
        var muted: UInt32 = 0
        var muteSize = UInt32(MemoryLayout<UInt32>.size)
        var muteAddr = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyMute,
            mScope: kAudioDevicePropertyScopeOutput,
            mElement: kAudioObjectPropertyElementMain
        )
        _ = AudioObjectGetPropertyData(deviceId, &muteAddr, 0, nil, &muteSize, &muted)
        let pct = volOk ? UInt8(max(0, min(100, Int((volume * 100.0).rounded())))) : 0xFF
        return (pct, muted != 0, volOk)
    }

    private func setSystemVolume(percent: Int32) {
        let clamped = max(0, min(100, Int(percent)))
        let deviceId = defaultOutputAudioDevice()
        guard deviceId != 0 else { return }
        var vol = Float32(clamped) / 100.0
        var addr = AudioObjectPropertyAddress(
            mSelector: kAudioHardwareServiceDeviceProperty_VirtualMainVolume,
            mScope: kAudioDevicePropertyScopeOutput,
            mElement: kAudioObjectPropertyElementMain
        )
        _ = AudioObjectSetPropertyData(deviceId, &addr, 0, nil, UInt32(MemoryLayout<Float32>.size), &vol)
    }

    private func toggleSystemMute() {
        let (_, currentlyMuted, _) = readSystemVolume()
        let deviceId = defaultOutputAudioDevice()
        guard deviceId != 0 else { return }
        var next: UInt32 = currentlyMuted ? 0 : 1
        var addr = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyMute,
            mScope: kAudioDevicePropertyScopeOutput,
            mElement: kAudioObjectPropertyElementMain
        )
        _ = AudioObjectSetPropertyData(deviceId, &addr, 0, nil, UInt32(MemoryLayout<UInt32>.size), &next)
    }

    private func readBatteryInfo() -> (UInt8, Bool, Bool) {
        guard let info = IOPSCopyPowerSourcesInfo()?.takeRetainedValue(),
              let list = IOPSCopyPowerSourcesList(info)?.takeRetainedValue() as? [CFTypeRef],
              let first = list.first,
              let desc = IOPSGetPowerSourceDescription(info, first)?.takeUnretainedValue() as? [String: Any],
              let capacity = desc[kIOPSCurrentCapacityKey as String] as? Int else {
            return (0xFF, false, false)
        }
        let charging = (desc[kIOPSIsChargingKey as String] as? Bool) ?? false
        return (UInt8(max(0, min(100, capacity))), charging, true)
    }

    private func readCpuMemUsage() -> (UInt8, UInt8) {
        var vmStats = vm_statistics64()
        var count = mach_msg_type_number_t(MemoryLayout<vm_statistics64>.size / MemoryLayout<integer_t>.size)
        let hostPort = mach_host_self()
        var memPct: UInt8 = 0
        let kr = withUnsafeMutablePointer(to: &vmStats) {
            $0.withMemoryRebound(to: integer_t.self, capacity: Int(count)) {
                host_statistics64(hostPort, HOST_VM_INFO64, $0, &count)
            }
        }
        if kr == KERN_SUCCESS {
            let pageSize = UInt64(vm_kernel_page_size)
            let used = (UInt64(vmStats.active_count) + UInt64(vmStats.wire_count) + UInt64(vmStats.compressor_page_count)) * pageSize
            let total = ProcessInfo.processInfo.physicalMemory
            if total > 0 {
                memPct = UInt8(min(100, Int((Double(used) / Double(total)) * 100.0)))
            }
        }
        var loadAvg = [Double](repeating: 0, count: 3)
        var cpuPct: UInt8 = 0
        if getloadavg(&loadAvg, 1) > 0 {
            let cores = max(1, ProcessInfo.processInfo.activeProcessorCount)
            cpuPct = UInt8(min(100, Int((loadAvg[0] / Double(cores)) * 100.0)))
        }
        return (cpuPct, memPct)
    }

    // MARK: - Optional Async Synced Lyrics Pipeline (Parallel Multi-Source Best-Match)

    private enum LyricSource {
        case lrclib
        case netEase
        case qqMusic
        case kuGou
    }

    private struct ScoredLyricCandidate {
        let source: LyricSource
        let score: Int
        let mainLrc: String
        let transLrc: String
        let artUrl: String?
    }

    private static let prefersSimplifiedChinese: Bool = {
        for lang in Locale.preferredLanguages {
            let lower = lang.lowercased()
            if lower.hasPrefix("zh-hant") || lower.hasPrefix("zh-tw") || lower.hasPrefix("zh-hk") || lower.hasPrefix("zh-mo") {
                return false
            }
            if lower.hasPrefix("zh") {
                return true
            }
        }
        return true
    }()

    private func normalizeLyricsScript(_ text: String) -> String {
        guard !text.isEmpty, Self.prefersSimplifiedChinese else { return text }
        return text.applyingTransform(StringTransform("Traditional-Simplified"), reverse: false) ?? text
    }

    private func containsCJK(_ text: String) -> Bool {
        for scalar in text.unicodeScalars {
            let v = scalar.value
            if (v >= 0x4E00 && v <= 0x9FFF) || (v >= 0x3400 && v <= 0x4DBF) || (v >= 0x3040 && v <= 0x30FF) || (v >= 0xAC00 && v <= 0xD7AF) {
                return true
            }
        }
        return false
    }

    private func normalizeForMatch(_ text: String) -> String {
        let simplified = text.applyingTransform(StringTransform("Traditional-Simplified"), reverse: false) ?? text
        var out = ""
        out.reserveCapacity(simplified.count)
        var prevSpace = true
        for scalar in simplified.lowercased().unicodeScalars {
            if CharacterSet.alphanumerics.contains(scalar) {
                out.unicodeScalars.append(scalar)
                prevSpace = false
            } else if !prevSpace {
                out.append(" ")
                prevSpace = true
            }
        }
        return out.trimmingCharacters(in: .whitespaces)
    }

    private func splitArtists(_ artist: String) -> [String] {
        let replaced = artist
            .replacingOccurrences(of: " feat. ", with: " / ", options: .caseInsensitive)
            .replacingOccurrences(of: " ft. ", with: " / ", options: .caseInsensitive)
            .replacingOccurrences(of: "、", with: "/")
            .replacingOccurrences(of: ",", with: "/")
            .replacingOccurrences(of: "&", with: "/")
            .replacingOccurrences(of: "×", with: "/")
        let parts = replaced.split(separator: "/").map { normalizeForMatch(String($0)) }.filter { !$0.isEmpty }
        return parts.isEmpty ? [normalizeForMatch(artist)].filter { !$0.isEmpty } : parts
    }

    private func extractVersionTags(_ rawTitle: String) -> Set<String> {
        let norm = (rawTitle.applyingTransform(StringTransform("Traditional-Simplified"), reverse: false) ?? rawTitle).lowercased()
        var tags = Set<String>()
        let rules: [(String, [String])] = [
            ("live", ["(live", "（live", "[live", "- live", " live", "现场"]),
            ("remix", ["remix", "混音"]),
            ("dj", ["dj版", "(dj", "（dj", " dj", "dj "]),
            ("cover", ["cover", "翻唱"]),
            ("acoustic", ["acoustic", "木吉他", "不插电", "unplugged"]),
            ("instrumental", ["instrumental", "伴奏", "纯音乐", "off vocal", "karaoke"]),
            ("spedup", ["sped up", "speed up", "nightcore", "加速版"]),
            ("slowed", ["slowed", "降速版"]),
            ("demo", ["(demo", "（demo", " demo", "- demo"]),
            ("cantonese", ["粤语", "(粤)", "（粤）", "cantonese"]),
            ("mandarin", ["国语", "(国)", "（国）", "mandarin"])
        ]
        for (tag, needles) in rules {
            if needles.contains(where: { norm.contains($0) }) {
                tags.insert(tag)
            }
        }
        return tags
    }

    private func stringSimilarity(_ aRaw: String, _ bRaw: String) -> Double {
        let a = normalizeForMatch(aRaw)
        let b = normalizeForMatch(bRaw)
        if a.isEmpty || b.isEmpty { return 0.0 }
        if a == b { return 1.0 }

        let aCompact = a.replacingOccurrences(of: " ", with: "")
        let bCompact = b.replacingOccurrences(of: " ", with: "")
        if aCompact == bCompact { return 0.98 }

        if aCompact.contains(bCompact) || bCompact.contains(aCompact) {
            let minLen = min(aCompact.count, bCompact.count)
            let maxLen = max(aCompact.count, bCompact.count)
            let ratio = Double(minLen) / Double(max(1, maxLen))
            if ratio < 0.35 {
                return min(0.35, ratio * 0.9)
            }
            return 0.55 + 0.40 * ratio
        }

        let aChars = Array(aCompact)
        let bChars = Array(bCompact)
        guard aChars.count >= 2 && bChars.count >= 2 else { return 0.0 }
        var aBigrams: [String: Int] = [:]
        for i in 0..<(aChars.count - 1) {
            let bg = String([aChars[i], aChars[i + 1]])
            aBigrams[bg, default: 0] += 1
        }
        var inter = 0
        for i in 0..<(bChars.count - 1) {
            let bg = String([bChars[i], bChars[i + 1]])
            if let c = aBigrams[bg], c > 0 {
                inter += 1
                aBigrams[bg] = c - 1
            }
        }
        return (2.0 * Double(inter)) / Double((aChars.count - 1) + (bChars.count - 1))
    }

    private func sourceAffinityBonus(source: LyricSource, sourceApp: String, preferChinese: Bool) -> Int {
        switch sourceApp {
        case "网易云音乐":
            return source == .netEase ? 15 : 0
        case "QQ音乐":
            return source == .qqMusic ? 15 : 0
        case "酷狗音乐":
            return source == .kuGou ? 15 : 0
        case "Apple Music", "Spotify", "Cider", "Chrome", "Safari", "Edge", "Arc":
            if !preferChinese { return source == .lrclib ? 12 : 0 }
            return source == .lrclib ? 4 : 5
        default:
            if preferChinese {
                return source == .lrclib ? 0 : 5
            } else {
                return source == .lrclib ? 6 : 0
            }
        }
    }

    private func ensureLyricsFetched(for media: MediaSnapshot) {
        stateLock.lock()
        if lyricLinesByTrack[media.trackId] != nil || lyricFetchInFlight.contains(media.trackId) {
            stateLock.unlock()
            return
        }
        lyricFetchInFlight.insert(media.trackId)
        stateLock.unlock()

        lyricQueue.async { [weak self] in
            guard let self else { return }
            let res = self.loadOrFetchLyrics(for: media)
            var fallbackArt: Data? = nil
            if let artUrlStr = res.fallbackArtUrl, let artUrl = URL(string: artUrlStr) {
                fallbackArt = self.fetchImageBytesSync(url: artUrl)
            }
            self.stateLock.lock()
            self.lyricFetchInFlight.remove(media.trackId)
            self.lyricLinesByTrack[media.trackId] = res.lines
            self.stateLock.unlock()

            DispatchQueue.main.async {
                if self.currentMedia.trackId == media.trackId {
                    if !res.lines.isEmpty {
                        self.mediaDirty = true
                    }
                    if self.lastArtBody == nil, let fallbackArt,
                       let encoded = self.encodeMediaArt(trackId: media.trackId, rawImageData: fallbackArt, maxPx: 64) {
                        self.lastArtBody = encoded
                        self.lastSentArtTrackId = 0
                        self.mediaDirty = true
                    }
                }
            }
        }
    }

    private func sanitizeTrackTitle(_ title: String) -> String {
        var s = title
        let patterns = [
            "\\s*[\\(（][^\\)）]*(Live|Remaster|Remix|DJ|Cover|feat\\.|ft\\.|Explicit|Radio Edit|Acoustic|Version|Ver\\.|伴奏|纯音乐|完整版|原唱|翻唱|影视|主题曲|片尾曲|插曲|抖音|国|粤|台|国语|粤语)[^\\)）]*[\\)）]",
            "\\s*[\\[【][^\\]】]*(Live|Remaster|Remix|DJ|Cover|feat\\.|ft\\.|伴奏|纯音乐|完整版|国|粤|国语|粤语)[^\\]】]*[\\]】]",
            "\\s*-\\s*(Live|Remastered.*|Single Version|Radio Edit).*$"
        ]
        for pat in patterns {
            if let regex = try? NSRegularExpression(pattern: pat, options: [.caseInsensitive]) {
                s = regex.stringByReplacingMatches(in: s, range: NSRange(s.startIndex..., in: s), withTemplate: "")
            }
        }
        let trimmed = s.trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? title.trimmingCharacters(in: .whitespacesAndNewlines) : trimmed
    }

    private func primaryArtist(_ artist: String) -> String {
        let seps = ["/", "、", ",", "&", "×"]
        var best = artist.trimmingCharacters(in: .whitespacesAndNewlines)
        for sep in seps {
            if let r = best.range(of: sep) {
                let candidate = String(best[..<r.lowerBound]).trimmingCharacters(in: .whitespacesAndNewlines)
                if !candidate.isEmpty {
                    best = candidate
                }
            }
        }
        return best
    }

    private func lyricCacheURL(for trackId: UInt32) -> URL? {
        guard let caches = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask).first else { return nil }
        let dir = caches.appendingPathComponent("DeskMate/lyrics", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir.appendingPathComponent("v4_\(trackId).json")
    }

    private func fetchBestCandidateParallel(
        queryTitle: String,
        queryArtist: String,
        media: MediaSnapshot,
        preferChinese: Bool
    ) -> ScoredLyricCandidate? {
        let group = DispatchGroup()
        let resultsLock = NSLock()
        var results: [ScoredLyricCandidate] = []
        let concurrentQueue = DispatchQueue.global(qos: .utility)
        let durSec = Int(media.durationMs / 1000)

        let record: (ScoredLyricCandidate?) -> Void = { cand in
            guard let cand else { return }
            resultsLock.lock()
            results.append(cand)
            resultsLock.unlock()
        }

        group.enter()
        concurrentQueue.async {
            defer { group.leave() }
            record(self.fetchFromLrclib(
                queryTitle: queryTitle,
                queryArtist: queryArtist,
                targetMedia: media,
                durationSec: durSec,
                preferChinese: preferChinese
            ))
        }

        group.enter()
        concurrentQueue.async {
            defer { group.leave() }
            record(self.fetchFromNetEase(
                queryTitle: queryTitle,
                queryArtist: queryArtist,
                targetMedia: media,
                preferChinese: preferChinese
            ))
        }

        group.enter()
        concurrentQueue.async {
            defer { group.leave() }
            record(self.fetchFromQQMusic(
                queryTitle: queryTitle,
                queryArtist: queryArtist,
                targetMedia: media,
                preferChinese: preferChinese
            ))
        }

        group.enter()
        concurrentQueue.async {
            defer { group.leave() }
            record(self.fetchFromKuGou(
                queryTitle: queryTitle,
                queryArtist: queryArtist,
                targetMedia: media,
                preferChinese: preferChinese
            ))
        }

        _ = group.wait(timeout: .now() + 4.5)
        resultsLock.lock()
        let best = results.max(by: { $0.score < $1.score })
        resultsLock.unlock()
        return best
    }

    private func loadOrFetchLyrics(for media: MediaSnapshot) -> LyricsResolution {
        if let cacheURL = lyricCacheURL(for: media.trackId),
           let data = try? Data(contentsOf: cacheURL),
           let cached = try? JSONDecoder().decode(CachedLyricsPayload.self, from: data),
           !cached.syncedLrc.isEmpty {
            let lines = parseLrcWithTranslation(mainLrc: cached.syncedLrc, transLrc: cached.transLrc)
            if lines.count >= 2 {
                return LyricsResolution(lines: lines, fallbackArtUrl: cached.fallbackArtUrl)
            }
        }

        let rawTitle = media.title.trimmingCharacters(in: .whitespacesAndNewlines)
        let cleanTitle = sanitizeTrackTitle(rawTitle)
        let mainArtist = primaryArtist(media.artist)
        let preferChinese = containsCJK(rawTitle) || containsCJK(mainArtist)

        // Stage 1: preserve original title qualifiers (Live/Remix/Cover/etc.) + album for exact version match.
        var winner = fetchBestCandidateParallel(
            queryTitle: rawTitle,
            queryArtist: mainArtist,
            media: media,
            preferChinese: preferChinese
        )

        // Stage 2: if no high-confidence hit and sanitized title differs, retry with sanitized title.
        if winner == nil && cleanTitle.lowercased() != rawTitle.lowercased() {
            winner = fetchBestCandidateParallel(
                queryTitle: cleanTitle,
                queryArtist: mainArtist,
                media: media,
                preferChinese: preferChinese
            )
        }

        if let winner {
            let lines = parseLrcWithTranslation(mainLrc: winner.mainLrc, transLrc: winner.transLrc)
            if lines.count >= 2 {
                saveLyricCache(trackId: media.trackId, mainLrc: winner.mainLrc, transLrc: winner.transLrc, fallbackArtUrl: winner.artUrl)
                return LyricsResolution(lines: lines, fallbackArtUrl: winner.artUrl)
            }
        }

        return LyricsResolution(lines: [], fallbackArtUrl: nil)
    }

    private func saveLyricCache(trackId: UInt32, mainLrc: String, transLrc: String, fallbackArtUrl: String?) {
        guard let cacheURL = lyricCacheURL(for: trackId),
              let data = try? JSONEncoder().encode(
                  CachedLyricsPayload(syncedLrc: mainLrc, transLrc: transLrc, fallbackArtUrl: fallbackArtUrl)
              ) else {
            return
        }
        try? data.write(to: cacheURL, options: .atomic)
    }

    private func fetchImageBytesSync(url: URL) -> Data? {
        let req = URLRequest(url: url, timeoutInterval: 3.5)
        let sem = DispatchSemaphore(value: 0)
        var result: Data? = nil
        URLSession.shared.dataTask(with: req) { data, resp, _ in
            defer { sem.signal() }
            guard let http = resp as? HTTPURLResponse, http.statusCode == 200, let data, !data.isEmpty else { return }
            result = data
        }.resume()
        _ = sem.wait(timeout: .now() + 4.0)
        return result
    }

    private func httpGetJson(url: URL, headers: [String: String] = [:]) -> Any? {
        var req = URLRequest(url: url, timeoutInterval: 3.2)
        for (k, v) in headers {
            req.setValue(v, forHTTPHeaderField: k)
        }
        let sem = DispatchSemaphore(value: 0)
        var parsed: Any? = nil
        URLSession.shared.dataTask(with: req) { data, resp, _ in
            defer { sem.signal() }
            guard let http = resp as? HTTPURLResponse, http.statusCode == 200, let data else { return }
            parsed = try? JSONSerialization.jsonObject(with: data)
        }.resume()
        _ = sem.wait(timeout: .now() + 3.6)
        return parsed
    }

    private func scoreTrackCandidate(
        candTitle: String,
        candArtist: String,
        candAlbum: String,
        candDurationMs: Int,
        targetMedia: MediaSnapshot,
        source: LyricSource,
        preferChinese: Bool
    ) -> Int? {
        let targetRawTitle = targetMedia.title
        let targetCleanTitle = sanitizeTrackTitle(targetRawTitle)
        let candCleanTitle = sanitizeTrackTitle(candTitle)

        let titleSim = max(
            stringSimilarity(candTitle, targetRawTitle),
            stringSimilarity(candCleanTitle, targetCleanTitle)
        )
        guard titleSim >= 0.55 else { return nil }

        var artistSim = 0.0
        let targetArtists = splitArtists(targetMedia.artist)
        let candArtists = splitArtists(candArtist)
        if !targetArtists.isEmpty && !candArtists.isEmpty {
            artistSim = stringSimilarity(candArtist, targetMedia.artist)
            for ta in targetArtists {
                for ca in candArtists {
                    artistSim = max(artistSim, stringSimilarity(ca, ta))
                }
            }
            guard artistSim >= 0.45 else { return nil }
        }

        var durBonus = 0
        let targetDurationMs = targetMedia.durationMs
        if targetDurationMs > 0 && candDurationMs > 0 {
            let diffSec = abs(Double(candDurationMs) - Double(targetDurationMs)) / 1000.0
            if diffSec > 10.0 {
                return nil
            } else if diffSec <= 1.5 {
                durBonus = 45
            } else if diffSec <= 3.0 {
                durBonus = 30
            } else if diffSec <= 5.0 {
                durBonus = 10
            } else if diffSec <= 8.0 {
                durBonus = -10
            } else {
                durBonus = -25
            }
        }

        var score = Int((titleSim * 55.0).rounded())
        if titleSim >= 0.98 { score += 5 }
        if !targetArtists.isEmpty {
            score += Int((artistSim * 45.0).rounded())
            if artistSim >= 0.98 { score += 5 }
        }
        score += durBonus

        if !targetMedia.album.isEmpty && !candAlbum.isEmpty {
            let albumSim = stringSimilarity(candAlbum, targetMedia.album)
            if albumSim >= 0.95 { score += 20 }
            else if albumSim >= 0.65 { score += 10 }
        }

        let targetTags = extractVersionTags(targetRawTitle)
        let candTags = extractVersionTags(candTitle)
        let variantTags: Set<String> = ["live", "remix", "dj", "cover", "acoustic", "instrumental", "spedup", "slowed", "demo"]
        let extraCandVariants = candTags.intersection(variantTags).subtracting(targetTags)
        let missingTargetVariants = targetTags.intersection(variantTags).subtracting(candTags)
        if !extraCandVariants.isEmpty { score -= 35 }
        if !missingTargetVariants.isEmpty { score -= 20 }
        if (targetTags.contains("cantonese") && candTags.contains("mandarin")) ||
           (targetTags.contains("mandarin") && candTags.contains("cantonese")) {
            score -= 35
        }

        score += sourceAffinityBonus(source: source, sourceApp: targetMedia.sourceApp, preferChinese: preferChinese)

        let minScore = (targetDurationMs > 0) ? 78 : 68
        return score >= minScore ? score : nil
    }

    private func fetchFromLrclib(
        queryTitle: String,
        queryArtist: String,
        targetMedia: MediaSnapshot,
        durationSec: Int,
        preferChinese: Bool
    ) -> ScoredLyricCandidate? {
        let headers = ["User-Agent": "DeskMate/1.14 (https://github.com/SupremacySakura/desk-mate)"]
        var components = URLComponents(string: "https://lrclib.net/api/get")
        var items = [URLQueryItem(name: "track_name", value: queryTitle)]
        if !queryArtist.isEmpty { items.append(URLQueryItem(name: "artist_name", value: queryArtist)) }
        if !targetMedia.album.isEmpty { items.append(URLQueryItem(name: "album_name", value: targetMedia.album)) }
        if durationSec > 0 { items.append(URLQueryItem(name: "duration", value: String(durationSec))) }
        components?.queryItems = items
        if let url = components?.url,
           let json = httpGetJson(url: url, headers: headers) as? [String: Any],
           let lrc = json["syncedLyrics"] as? String, !lrc.isEmpty,
           parseRawLrc(lrc).count >= 2 {
            let cTitle = json["trackName"] as? String ?? queryTitle
            let cArtist = json["artistName"] as? String ?? queryArtist
            let cAlbum = json["albumName"] as? String ?? targetMedia.album
            let cDurMs = Int(((json["duration"] as? NSNumber)?.doubleValue ?? Double(durationSec)) * 1000.0)
            if let score = scoreTrackCandidate(
                candTitle: cTitle,
                candArtist: cArtist,
                candAlbum: cAlbum,
                candDurationMs: cDurMs,
                targetMedia: targetMedia,
                source: .lrclib,
                preferChinese: preferChinese
            ) {
                return ScoredLyricCandidate(source: .lrclib, score: score + 10, mainLrc: lrc, transLrc: "", artUrl: nil)
            }
        }

        var searchQueries: [[URLQueryItem]] = []
        var q1 = [URLQueryItem(name: "track_name", value: queryTitle)]
        if !queryArtist.isEmpty { q1.append(URLQueryItem(name: "artist_name", value: queryArtist)) }
        if !targetMedia.album.isEmpty { q1.append(URLQueryItem(name: "album_name", value: targetMedia.album)) }
        searchQueries.append(q1)
        if !targetMedia.album.isEmpty {
            var q2 = [URLQueryItem(name: "track_name", value: queryTitle)]
            if !queryArtist.isEmpty { q2.append(URLQueryItem(name: "artist_name", value: queryArtist)) }
            searchQueries.append(q2)
        }
        if !queryArtist.isEmpty {
            searchQueries.append([URLQueryItem(name: "q", value: "\(queryTitle) \(queryArtist)")])
        }

        var bestCand: ScoredLyricCandidate? = nil
        for queryItems in searchQueries {
            var sc = URLComponents(string: "https://lrclib.net/api/search")
            sc?.queryItems = queryItems
            guard let sUrl = sc?.url,
                  let list = httpGetJson(url: sUrl, headers: headers) as? [[String: Any]] else {
                continue
            }
            for entry in list.prefix(10) {
                guard let synced = entry["syncedLyrics"] as? String, !synced.isEmpty else { continue }
                let cTitle = entry["trackName"] as? String ?? (entry["name"] as? String ?? "")
                let cArtist = entry["artistName"] as? String ?? ""
                let cAlbum = entry["albumName"] as? String ?? ""
                let cDurMs = Int(((entry["duration"] as? NSNumber)?.doubleValue ?? 0) * 1000.0)
                guard let score = scoreTrackCandidate(
                    candTitle: cTitle,
                    candArtist: cArtist,
                    candAlbum: cAlbum,
                    candDurationMs: cDurMs,
                    targetMedia: targetMedia,
                    source: .lrclib,
                    preferChinese: preferChinese
                ) else {
                    continue
                }
                if bestCand == nil || score > bestCand!.score {
                    if parseRawLrc(synced).count >= 2 {
                        bestCand = ScoredLyricCandidate(source: .lrclib, score: score, mainLrc: synced, transLrc: "", artUrl: nil)
                    }
                }
            }
            if bestCand != nil { break }
        }
        return bestCand
    }

    private func fetchFromNetEase(
        queryTitle: String,
        queryArtist: String,
        targetMedia: MediaSnapshot,
        preferChinese: Bool
    ) -> ScoredLyricCandidate? {
        let query = queryArtist.isEmpty ? queryTitle : "\(queryTitle) \(queryArtist)"
        let headers = ["User-Agent": "Mozilla/5.0", "Referer": "https://music.163.com"]

        var candidates: [(id: Int64, score: Int, artUrl: String?)] = []
        for endpoint in ["https://music.163.com/api/cloudsearch/pc", "https://music.163.com/api/search/get"] {
            var sc = URLComponents(string: endpoint)
            sc?.queryItems = [
                URLQueryItem(name: "s", value: query),
                URLQueryItem(name: "type", value: "1"),
                URLQueryItem(name: "limit", value: "10")
            ]
            guard let url = sc?.url,
                  let root = httpGetJson(url: url, headers: headers) as? [String: Any],
                  let result = root["result"] as? [String: Any],
                  let songs = result["songs"] as? [[String: Any]],
                  !songs.isEmpty else {
                continue
            }
            for song in songs {
                guard let idNum = song["id"] as? NSNumber else { continue }
                let cTitle = song["name"] as? String ?? ""
                let durVal = (song["dt"] as? NSNumber)?.intValue ?? ((song["duration"] as? NSNumber)?.intValue ?? 0)
                let artistsArr = (song["ar"] as? [[String: Any]]) ?? (song["artists"] as? [[String: Any]]) ?? []
                let cArtist = artistsArr.compactMap { $0["name"] as? String }.joined(separator: " / ")
                let alObj = (song["al"] as? [String: Any]) ?? (song["album"] as? [String: Any])
                let cAlbum = alObj?["name"] as? String ?? ""
                var artUrl = alObj?["picUrl"] as? String
                if let u = artUrl, !u.isEmpty, !u.contains("param=") {
                    artUrl = "\(u)?param=128y128"
                }
                guard let score = scoreTrackCandidate(
                    candTitle: cTitle,
                    candArtist: cArtist,
                    candAlbum: cAlbum,
                    candDurationMs: durVal,
                    targetMedia: targetMedia,
                    source: .netEase,
                    preferChinese: preferChinese
                ) else {
                    continue
                }
                candidates.append((idNum.int64Value, score, artUrl))
            }
            if !candidates.isEmpty { break }
        }

        candidates.sort { $0.score > $1.score }
        for cand in candidates.prefix(3) {
            var lrcComp = URLComponents(string: "https://music.163.com/api/song/lyric")
            lrcComp?.queryItems = [
                URLQueryItem(name: "id", value: String(cand.id)),
                URLQueryItem(name: "lv", value: "1"),
                URLQueryItem(name: "tv", value: "1")
            ]
            guard let lrcURL = lrcComp?.url,
                  let root = httpGetJson(url: lrcURL, headers: headers) as? [String: Any] else {
                continue
            }
            let mainLrc = (root["lrc"] as? [String: Any])?["lyric"] as? String ?? ""
            let transLrc = (root["tlyric"] as? [String: Any])?["lyric"] as? String ?? ""
            if !mainLrc.isEmpty && parseRawLrc(mainLrc).count >= 2 {
                return ScoredLyricCandidate(source: .netEase, score: cand.score, mainLrc: mainLrc, transLrc: transLrc, artUrl: cand.artUrl)
            }
        }
        return nil
    }

    private func fetchFromQQMusic(
        queryTitle: String,
        queryArtist: String,
        targetMedia: MediaSnapshot,
        preferChinese: Bool
    ) -> ScoredLyricCandidate? {
        let query = queryArtist.isEmpty ? queryTitle : "\(queryTitle) \(queryArtist)"
        let headers = ["User-Agent": "Mozilla/5.0", "Referer": "https://y.qq.com/"]
        var sc = URLComponents(string: "https://c.y.qq.com/soso/fcgi-bin/client_search_cp")
        sc?.queryItems = [
            URLQueryItem(name: "w", value: query),
            URLQueryItem(name: "format", value: "json"),
            URLQueryItem(name: "n", value: "8")
        ]
        guard let url = sc?.url,
              let root = httpGetJson(url: url, headers: headers) as? [String: Any],
              let data = root["data"] as? [String: Any],
              let songObj = data["song"] as? [String: Any],
              let list = songObj["list"] as? [[String: Any]],
              !list.isEmpty else {
            return nil
        }

        var candidates: [(songmid: String, score: Int, artUrl: String?)] = []
        for item in list {
            guard let mid = item["songmid"] as? String, !mid.isEmpty else { continue }
            let cTitle = item["songname"] as? String ?? ""
            let singers = item["singer"] as? [[String: Any]] ?? []
            let cArtist = singers.compactMap { $0["name"] as? String }.joined(separator: " / ")
            let cAlbum = item["albumname"] as? String ?? ""
            let intervalSec = (item["interval"] as? NSNumber)?.intValue ?? 0
            let albummid = item["albummid"] as? String ?? ""
            let artUrl = albummid.isEmpty ? nil : "https://y.gtimg.cn/music/photo_new/T002R150x150M000\(albummid).jpg"
            let durMsVal = max(0, intervalSec * 1000)
            guard let score = scoreTrackCandidate(
                candTitle: cTitle,
                candArtist: cArtist,
                candAlbum: cAlbum,
                candDurationMs: durMsVal,
                targetMedia: targetMedia,
                source: .qqMusic,
                preferChinese: preferChinese
            ) else {
                continue
            }
            candidates.append((mid, score, artUrl))
        }
        candidates.sort { $0.score > $1.score }

        for cand in candidates.prefix(3) {
            var lc = URLComponents(string: "https://c.y.qq.com/lyric/fcgi-bin/fcg_query_lyric_new.fcg")
            lc?.queryItems = [
                URLQueryItem(name: "songmid", value: cand.songmid),
                URLQueryItem(name: "format", value: "json"),
                URLQueryItem(name: "nobase64", value: "1")
            ]
            guard let lrcUrl = lc?.url,
                  let root = httpGetJson(url: lrcUrl, headers: headers) as? [String: Any] else {
                continue
            }
            let rawMain = unescapeHtmlEntities(root["lyric"] as? String ?? "")
            let rawTrans = unescapeHtmlEntities(root["trans"] as? String ?? "")
            if !rawMain.isEmpty && parseRawLrc(rawMain).count >= 2 {
                return ScoredLyricCandidate(source: .qqMusic, score: cand.score, mainLrc: rawMain, transLrc: rawTrans, artUrl: cand.artUrl)
            }
        }
        return nil
    }

    private func fetchFromKuGou(
        queryTitle: String,
        queryArtist: String,
        targetMedia: MediaSnapshot,
        preferChinese: Bool
    ) -> ScoredLyricCandidate? {
        let query = queryArtist.isEmpty ? queryTitle : "\(queryTitle) \(queryArtist)"
        var sc = URLComponents(string: "https://lyrics.kugou.com/search")
        var qItems = [
            URLQueryItem(name: "ver", value: "1"),
            URLQueryItem(name: "man", value: "yes"),
            URLQueryItem(name: "client", value: "pc"),
            URLQueryItem(name: "keyword", value: query)
        ]
        if targetMedia.durationMs > 0 {
            qItems.append(URLQueryItem(name: "duration", value: String(targetMedia.durationMs)))
        }
        sc?.queryItems = qItems
        guard let url = sc?.url,
              let root = httpGetJson(url: url, headers: ["User-Agent": "Mozilla/5.0"]) as? [String: Any],
              let candidates = root["candidates"] as? [[String: Any]],
              !candidates.isEmpty else {
            return nil
        }

        var scored: [(id: String, key: String, score: Int)] = []
        for c in candidates.prefix(8) {
            guard let id = c["id"] as? String,
                  let key = c["accesskey"] as? String else { continue }
            let cTitle = c["song"] as? String ?? ""
            let cArtist = c["singer"] as? String ?? ""
            let cDur = (c["duration"] as? NSNumber)?.intValue ?? 0
            guard let score = scoreTrackCandidate(
                candTitle: cTitle,
                candArtist: cArtist,
                candAlbum: "",
                candDurationMs: cDur,
                targetMedia: targetMedia,
                source: .kuGou,
                preferChinese: preferChinese
            ) else {
                continue
            }
            scored.append((id, key, score))
        }
        scored.sort { $0.score > $1.score }

        for cand in scored.prefix(2) {
            var dc = URLComponents(string: "https://lyrics.kugou.com/download")
            dc?.queryItems = [
                URLQueryItem(name: "ver", value: "1"),
                URLQueryItem(name: "client", value: "pc"),
                URLQueryItem(name: "id", value: cand.id),
                URLQueryItem(name: "accesskey", value: cand.key),
                URLQueryItem(name: "fmt", value: "lrc"),
                URLQueryItem(name: "charset", value: "utf8")
            ]
            guard let dUrl = dc?.url,
                  let root = httpGetJson(url: dUrl, headers: ["User-Agent": "Mozilla/5.0"]) as? [String: Any],
                  let b64 = root["content"] as? String,
                  let decodedData = Data(base64Encoded: b64),
                  let lrc = String(data: decodedData, encoding: .utf8),
                  parseRawLrc(lrc).count >= 2 else {
                continue
            }
            return ScoredLyricCandidate(source: .kuGou, score: cand.score, mainLrc: lrc, transLrc: "", artUrl: nil)
        }
        return nil
    }

    private func unescapeHtmlEntities(_ input: String) -> String {
        guard input.contains("&") else { return input }
        return input
            .replacingOccurrences(of: "&apos;", with: "'")
            .replacingOccurrences(of: "&#39;", with: "'")
            .replacingOccurrences(of: "&quot;", with: "\"")
            .replacingOccurrences(of: "&amp;", with: "&")
            .replacingOccurrences(of: "&lt;", with: "<")
            .replacingOccurrences(of: "&gt;", with: ">")
    }

    private func parseRawLrc(_ lrc: String) -> [(UInt32, String)] {
        guard let regex = try? NSRegularExpression(pattern: "\\[(\\d{1,2}):(\\d{2})(?:\\.(\\d{1,3}))?\\]") else {
            return []
        }
        var offsetMs: Int64 = 0
        if let offRegex = try? NSRegularExpression(pattern: "\\[offset\\s*:\\s*([+-]?\\d+)\\]", options: [.caseInsensitive]) {
            let nsAll = lrc as NSString
            if let m = offRegex.firstMatch(in: lrc, range: NSRange(location: 0, length: nsAll.length)) {
                offsetMs = Int64(nsAll.substring(with: m.range(at: 1))) ?? 0
            }
        }

        var out: [(UInt32, String)] = []
        for rawLine in lrc.components(separatedBy: .newlines) {
            let nsLine = rawLine as NSString
            let matches = regex.matches(in: rawLine, range: NSRange(location: 0, length: nsLine.length))
            guard !matches.isEmpty else { continue }
            let lastEnd = matches.last!.range.location + matches.last!.range.length
            let text = nsLine.substring(from: lastEnd).trimmingCharacters(in: .whitespacesAndNewlines)
            guard !text.isEmpty else { continue }
            for match in matches {
                let minVal = UInt32(nsLine.substring(with: match.range(at: 1))) ?? 0
                let secVal = UInt32(nsLine.substring(with: match.range(at: 2))) ?? 0
                var msVal: UInt32 = 0
                if match.range(at: 3).location != NSNotFound {
                    let fracStr = nsLine.substring(with: match.range(at: 3))
                    if fracStr.count == 2 {
                        msVal = (UInt32(fracStr) ?? 0) * 10
                    } else if fracStr.count == 1 {
                        msVal = (UInt32(fracStr) ?? 0) * 100
                    } else {
                        msVal = UInt32(fracStr.prefix(3)) ?? 0
                    }
                }
                let rawMs = Int64(minVal) * 60_000 + Int64(secVal) * 1000 + Int64(msVal)
                let adjustedMs = UInt32(max(0, rawMs - offsetMs))
                out.append((adjustedMs, text))
            }
        }
        out.sort { $0.0 < $1.0 }
        return out
    }

    private func parseLrcWithTranslation(mainLrc: String, transLrc: String) -> [LyricLine] {
        let mainLines = parseRawLrc(mainLrc)
        let transLines = transLrc.isEmpty ? [] : parseRawLrc(transLrc)
        return mainLines.map { (startMs, text) in
            var matchedSub = ""
            if !transLines.isEmpty {
                var bestDiff: Int64 = 1500
                for (tMs, tText) in transLines {
                    let diff = abs(Int64(tMs) - Int64(startMs))
                    if diff < bestDiff {
                        bestDiff = diff
                        matchedSub = tText
                    }
                }
            }
            return LyricLine(
                startMs: startMs,
                text: normalizeLyricsScript(text),
                subText: normalizeLyricsScript(matchedSub)
            )
        }
    }

    private func findActiveLyricIndex(lines: [LyricLine], positionMs: UInt32) -> Int? {
        var lo = 0
        var hi = lines.count - 1
        var best = -1
        while lo <= hi {
            let mid = (lo + hi) / 2
            if lines[mid].startMs <= positionMs {
                best = mid
                lo = mid + 1
            } else {
                hi = mid - 1
            }
        }
        return best >= 0 ? best : nil
    }

    private func encodeMediaState(_ m: MediaSnapshot, positionMs: UInt32, hasLyrics: Bool, hasArt: Bool) -> Data {
        var flags: UInt16 = 0x001C // canSeek | canNext | canPrev
        if hasLyrics { flags |= 0x0001 }
        if hasArt { flags |= 0x0002 }
        var out = Data()
        out.append(1)
        out.append(m.playbackState)
        appendU16(&out, flags)
        appendU32(&out, m.trackId)
        appendU32(&out, m.durationMs)
        appendU32(&out, positionMs)
        appendU16(&out, UInt16(max(0, min(4000, Int((m.playbackRate * 1000.0).rounded())))))
        appendU16(&out, 0)
        appendU64(&out, clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000)
        appendStrU16(&out, m.title, maxLen: 256)
        appendStrU16(&out, m.artist, maxLen: 256)
        appendStrU16(&out, m.album, maxLen: 256)
        appendStrU8(&out, m.sourceApp, maxLen: 64)
        return out
    }

    private func encodeLyricState(trackId: UInt32, lineIndex: UInt32, startMs: UInt32, endMs: UInt32, text: String, subText: String, nextText: String) -> Data {
        var out = Data()
        out.append(1)
        out.append(0)
        appendU16(&out, 0)
        appendU32(&out, trackId)
        appendU32(&out, lineIndex)
        appendU32(&out, startMs)
        appendU32(&out, max(startMs, endMs))
        appendStrU16(&out, text, maxLen: 512)
        appendStrU16(&out, subText, maxLen: 512)
        appendStrU16(&out, nextText, maxLen: 512)
        return out
    }

    // MARK: - Actions (0x16)

    private func executeAction(kind: UInt8, param: Int32, payload: String) {
        guard let action = TouchBarActionRouter.parse(kind: kind, param: param, payload: payload) else {
            return
        }
        switch action {
        case .setVolume(let volumePct):
            setSystemVolume(percent: volumePct)
        case .setBrightness(let brightnessPct):
            if !displayBrightness.setBrightness(percent: brightnessPct) {
                let (cur, valid) = displayBrightness.getBrightnessPct()
                if valid {
                    let delta = Int(brightnessPct) - Int(cur)
                    if abs(delta) >= 4 {
                        postSystemMediaKey(delta > 0 ? NX_KEYTYPE_BRIGHTNESS_UP : NX_KEYTYPE_BRIGHTNESS_DOWN)
                    }
                }
            }
        case .toggleMute:
            toggleSystemMute()
        case .playPause:
            if !mrStream.sendCommand("CMD:PLAY_PAUSE") {
                postSystemMediaKey(NX_KEYTYPE_PLAY)
            }
        case .nextTrack:
            if !mrStream.sendCommand("CMD:NEXT") {
                postSystemMediaKey(NX_KEYTYPE_NEXT)
            }
        case .prevTrack:
            if !mrStream.sendCommand("CMD:PREV") {
                postSystemMediaKey(NX_KEYTYPE_PREVIOUS)
            }
        case .seekMs(let targetMs):
            let sec = Double(targetMs) / 1000.0
            _ = mrStream.sendCommand(String(format: "CMD:SEEK:%.3f", sec))
            if currentMedia.trackId != 0 {
                currentMedia.anchorPositionMs = currentMedia.durationMs > 0 ? min(currentMedia.durationMs, targetMs) : targetMs
                currentMedia.anchorUptimeSec = ProcessInfo.processInfo.systemUptime
                mediaDirty = true
            }
        case .writeClipboard(let text):
            if !text.isEmpty {
                ClipboardSyncCoordinator.shared.writeRemoteTextToPasteboard(text, notifyToast: false)
            }
        case .cycleInputMethod:
            cycleInputMethod()
        case .lockScreen:
            lockScreen()
        case .screenshot:
            postScreenshotShortcut()
        }
    }

    private func lockScreen() {
        if screenLock.lockImmediate() {
            NSLog("[DeskMate][TouchBar] locked screen via SACLockScreenImmediate")
            return
        }
        NSLog("[DeskMate][TouchBar] SACLockScreenImmediate unavailable, falling back to Ctrl+Cmd+Q")
        postLockScreenShortcut()
    }

    private func postLockScreenShortcut() {
        let source = CGEventSource(stateID: .hidSystemState)
        if let down = CGEvent(keyboardEventSource: source, virtualKey: 12, keyDown: true),
           let up = CGEvent(keyboardEventSource: source, virtualKey: 12, keyDown: false) {
            let flags: CGEventFlags = [.maskControl, .maskCommand]
            down.flags = flags
            up.flags = flags
            down.post(tap: .cghidEventTap)
            up.post(tap: .cghidEventTap)
        }
    }

    private func postSystemMediaKey(_ keyType: Int32) {
        let downData1 = Int((Int32(keyType) << 16) | (0x0A << 8))
        let upData1 = Int((Int32(keyType) << 16) | (0x0B << 8))
        if let down = NSEvent.otherEvent(
            with: .systemDefined,
            location: .zero,
            modifierFlags: NSEvent.ModifierFlags(rawValue: 0xA00),
            timestamp: 0,
            windowNumber: 0,
            context: nil,
            subtype: 8,
            data1: downData1,
            data2: -1
        )?.cgEvent {
            down.post(tap: .cghidEventTap)
        }
        if let up = NSEvent.otherEvent(
            with: .systemDefined,
            location: .zero,
            modifierFlags: NSEvent.ModifierFlags(rawValue: 0xB00),
            timestamp: 0,
            windowNumber: 0,
            context: nil,
            subtype: 8,
            data1: upData1,
            data2: -1
        )?.cgEvent {
            up.post(tap: .cghidEventTap)
        }
    }

    private func postScreenshotShortcut() {
        let source = CGEventSource(stateID: .hidSystemState)
        if let down = CGEvent(keyboardEventSource: source, virtualKey: 21, keyDown: true),
           let up = CGEvent(keyboardEventSource: source, virtualKey: 21, keyDown: false) {
            let flags: CGEventFlags = [.maskCommand, .maskShift]
            down.flags = flags
            up.flags = flags
            down.post(tap: .cghidEventTap)
            up.post(tap: .cghidEventTap)
        }
    }

    private func cycleInputMethod() {
        let filter = [kTISPropertyInputSourceCategory as String: kTISCategoryKeyboardInputSource as Any,
                      kTISPropertyInputSourceIsSelectCapable as String: true] as CFDictionary
        guard let list = TISCreateInputSourceList(filter, false)?.takeRetainedValue() as? [TISInputSource],
              list.count > 1,
              let current = TISCopyCurrentKeyboardInputSource()?.takeRetainedValue(),
              let curPtr = TISGetInputSourceProperty(current, kTISPropertyInputSourceID) else {
            return
        }
        let curId = Unmanaged<CFString>.fromOpaque(curPtr).takeUnretainedValue() as String
        if let idx = list.firstIndex(where: { src in
            guard let ptr = TISGetInputSourceProperty(src, kTISPropertyInputSourceID) else { return false }
            return (Unmanaged<CFString>.fromOpaque(ptr).takeUnretainedValue() as String) == curId
        }) {
            let next = list[(idx + 1) % list.count]
            TISSelectInputSource(next)
        }
    }

    // MARK: - Little-Endian Helpers

    private func fnv1a32(_ text: String) -> UInt32 {
        var hash: UInt32 = 2166136261
        for byte in text.utf8 {
            hash ^= UInt32(byte)
            hash = hash &* 16777619
        }
        return hash == 0 ? 1 : hash
    }

    private func appendU16(_ out: inout Data, _ v: UInt16) {
        out.append(UInt8(v & 0xFF))
        out.append(UInt8((v >> 8) & 0xFF))
    }

    private func appendU32(_ out: inout Data, _ v: UInt32) {
        out.append(UInt8(v & 0xFF))
        out.append(UInt8((v >> 8) & 0xFF))
        out.append(UInt8((v >> 16) & 0xFF))
        out.append(UInt8((v >> 24) & 0xFF))
    }

    private func appendU64(_ out: inout Data, _ v: UInt64) {
        for shift in stride(from: 0, to: 64, by: 8) {
            out.append(UInt8((v >> shift) & 0xFF))
        }
    }

    private func appendStrU8(_ out: inout Data, _ s: String, maxLen: Int) {
        let bytes = Array(s.utf8.prefix(min(255, maxLen)))
        out.append(UInt8(bytes.count))
        out.append(contentsOf: bytes)
    }

    private func appendStrU16(_ out: inout Data, _ s: String, maxLen: Int) {
        let bytes = Array(s.utf8.prefix(min(65535, maxLen)))
        appendU16(&out, UInt16(bytes.count))
        out.append(contentsOf: bytes)
    }
}
