import Accelerate
import Foundation

/// Real-time 512-point Hann-windowed 16-band logarithmic FFT analyzer using Accelerate/vDSP.
final class AudioSpectrumAnalyzer {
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
