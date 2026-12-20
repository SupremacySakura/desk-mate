import Foundation

enum PerformanceStabilityLevel: String, Equatable {
    case excellent = "极佳"
    case good = "良好"
    case fluctuating = "波动"
    case offline = "离线"

    var consumerHeadline: String {
        switch self {
        case .excellent: return "连接非常稳定"
        case .good: return "连接状态良好"
        case .fluctuating: return "连接略有波动"
        case .offline: return "等待设备连接"
        }
    }
}

struct PerformanceSample: Equatable {
    let timestamp: TimeInterval
    let fps: Double
    let rttMs: Double
    let bitrateMbps: Double
    let lossPercent: Double
    let fecRecovered: UInt64
    let transportLabel: String
    let connected: Bool
    let streamKey: String
    let targetBitrateKbps: UInt32
    let fallbackReason: String
    let isIdleStatic: Bool
    let streaming: Bool

    init(
        timestamp: TimeInterval,
        fps: Double,
        rttMs: Double,
        bitrateMbps: Double,
        lossPercent: Double,
        fecRecovered: UInt64,
        transportLabel: String,
        connected: Bool,
        streamKey: String = "",
        targetBitrateKbps: UInt32 = 0,
        fallbackReason: String = "none",
        isIdleStatic: Bool = false,
        streaming: Bool = true
    ) {
        self.timestamp = timestamp
        self.fps = fps
        self.rttMs = rttMs
        self.bitrateMbps = bitrateMbps
        self.lossPercent = lossPercent
        self.fecRecovered = fecRecovered
        self.transportLabel = transportLabel
        self.connected = connected
        self.streamKey = streamKey
        self.targetBitrateKbps = targetBitrateKbps
        self.fallbackReason = fallbackReason
        self.isIdleStatic = isIdleStatic
        self.streaming = streaming
    }
}

struct PerformanceSampleRingBuffer: Equatable {
    let capacity: Int
    private(set) var samples: [PerformanceSample] = []

    init(capacity: Int = 60) {
        self.capacity = max(1, capacity)
    }

    mutating func append(_ sample: PerformanceSample) {
        if !sample.streamKey.isEmpty,
           let previous = samples.last,
           !previous.streamKey.isEmpty,
           previous.streamKey != sample.streamKey {
            samples.removeAll()
        }
        samples.append(sample)
        if samples.count > capacity {
            samples.removeFirst(samples.count - capacity)
        }
    }

    mutating func reset() {
        samples.removeAll()
    }

    var latest: PerformanceSample? {
        samples.last
    }

    var fpsHistory: [Double] {
        samples.map(\.fps)
    }

    var stabilityLevel: PerformanceStabilityLevel {
        Self.evaluateStability(samples: samples)
    }

    static func evaluateStability(samples: [PerformanceSample]) -> PerformanceStabilityLevel {
        guard let latest = samples.last, latest.connected else {
            return .offline
        }
        let matchingKey = latest.streamKey
        let recent = Array(samples.suffix(5)).filter { sample in
            sample.connected && (matchingKey.isEmpty || sample.streamKey.isEmpty || sample.streamKey == matchingKey)
        }
        let avgLoss = recent.isEmpty ? latest.lossPercent : (recent.map(\.lossPercent).reduce(0, +) / Double(recent.count))
        let maxRtt = recent.map(\.rttMs).max() ?? latest.rttMs
        let currentFps = latest.fps

        if avgLoss > 2.5 || latest.lossPercent > 2.5 || maxRtt > 30.0 {
            return .fluctuating
        }
        if currentFps > 0 && currentFps < 30.0 {
            return .fluctuating
        }
        if currentFps <= 0 {
            if latest.isIdleStatic {
                return .good
            }
            if latest.streaming {
                return .fluctuating
            }
            return .good
        }
        if currentFps >= 55.0 && maxRtt <= 12.0 && avgLoss <= 0.5 {
            return .excellent
        }
        return .good
    }
}
