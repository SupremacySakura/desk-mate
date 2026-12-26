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
    let hasActiveAnomaly: Bool
    let captureFps: Double
    let encodeFps: Double
    let encodeAvgMs: Double
    let idleFps: Double
    let targetRefreshHz: Int
    let specSummary: String
    let backlogDropDelta: UInt64
    let backpressureDelta: UInt64
    let idrRejectWindow: UInt64
    let unrecoverableWindow: UInt64
    let anomalySummary: String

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
        streaming: Bool = true,
        hasActiveAnomaly: Bool = false,
        captureFps: Double = 0,
        encodeFps: Double = 0,
        encodeAvgMs: Double = 0,
        idleFps: Double = 0,
        targetRefreshHz: Int = 0,
        specSummary: String = "",
        backlogDropDelta: UInt64 = 0,
        backpressureDelta: UInt64 = 0,
        idrRejectWindow: UInt64 = 0,
        unrecoverableWindow: UInt64 = 0,
        anomalySummary: String = ""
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
        self.hasActiveAnomaly = hasActiveAnomaly
        self.captureFps = captureFps
        self.encodeFps = encodeFps
        self.encodeAvgMs = encodeAvgMs
        self.idleFps = idleFps
        self.targetRefreshHz = targetRefreshHz
        self.specSummary = specSummary
        self.backlogDropDelta = backlogDropDelta
        self.backpressureDelta = backpressureDelta
        self.idrRejectWindow = idrRejectWindow
        self.unrecoverableWindow = unrecoverableWindow
        self.anomalySummary = anomalySummary
    }
}

enum PerformanceMonitorMetrics {
    static let miniSize = NSSize(width: 248, height: 40)
    static let standardSize = NSSize(width: 316, height: 236)
    static let detailsSize = NSSize(width: 316, height: 316)

    static func panelSize(isMini: Bool, detailsExpanded: Bool) -> NSSize {
        if isMini {
            return miniSize
        }
        return detailsExpanded ? detailsSize : standardSize
    }

    static func fpsScaleMax(peakFps: Double, targetRefreshHz: Int) -> Double {
        (peakFps > 65.0 || targetRefreshHz > 60) ? 120.0 : 60.0
    }

    static func clampedOrigin(
        origin: NSPoint,
        size: NSSize,
        visibleFrames: [NSRect]
    ) -> NSPoint {
        let validFrames = visibleFrames.filter { $0.width > 0 && $0.height > 0 }
        guard let first = validFrames.first else {
            return origin
        }
        let safeW = max(1, size.width)
        let safeH = max(1, size.height)
        let center = NSPoint(x: origin.x + safeW * 0.5, y: origin.y + safeH * 0.5)

        var best = first
        var foundContaining = false
        var bestDist2 = CGFloat.greatestFiniteMagnitude
        for frame in validFrames {
            if frame.contains(center) {
                best = frame
                foundContaining = true
                break
            }
            let clampedX = min(max(center.x, frame.minX), frame.maxX)
            let clampedY = min(max(center.y, frame.minY), frame.maxY)
            let dx = center.x - clampedX
            let dy = center.y - clampedY
            let dist2 = dx * dx + dy * dy
            if dist2 < bestDist2 {
                bestDist2 = dist2
                best = frame
            }
        }
        _ = foundContaining
        let minX = best.minX
        let maxX = max(best.minX, best.maxX - safeW)
        let minY = best.minY
        let maxY = max(best.minY, best.maxY - safeH)
        return NSPoint(
            x: min(max(origin.x, minX), maxX),
            y: min(max(origin.y, minY), maxY)
        )
    }

    static func resizedFrameAnchoringTopRight(
        currentFrame: NSRect,
        targetSize: NSSize,
        visibleFrames: [NSRect]
    ) -> NSRect {
        let rawOrigin = NSPoint(
            x: currentFrame.maxX - targetSize.width,
            y: currentFrame.maxY - targetSize.height
        )
        let clamped = clampedOrigin(
            origin: rawOrigin,
            size: targetSize,
            visibleFrames: visibleFrames
        )
        return NSRect(origin: clamped, size: targetSize)
    }

    static func resolveTargetLinkID(
        availableLinkIDs: [UInt64],
        preferredLinkID: UInt64?,
        fallbackLinkID: UInt64?
    ) -> UInt64? {
        guard !availableLinkIDs.isEmpty else { return nil }
        if let preferredLinkID, availableLinkIDs.contains(preferredLinkID) {
            return preferredLinkID
        }
        if let fallbackLinkID, availableLinkIDs.contains(fallbackLinkID) {
            return fallbackLinkID
        }
        return availableLinkIDs.first
    }

    static func nextTargetLinkID(
        availableLinkIDs: [UInt64],
        currentLinkID: UInt64?
    ) -> UInt64? {
        guard !availableLinkIDs.isEmpty else { return nil }
        guard let currentLinkID,
              let idx = availableLinkIDs.firstIndex(of: currentLinkID) else {
            return availableLinkIDs.first
        }
        return availableLinkIDs[(idx + 1) % availableLinkIDs.count]
    }

    static func rateDelta(
        current: Int,
        previous: Int,
        elapsedSeconds: TimeInterval
    ) -> Double {
        guard elapsedSeconds > 0.05, current >= previous else {
            return 0
        }
        return Double(current - previous) / elapsedSeconds
    }

    static func formatRttTile(
        connected: Bool,
        isLan: Bool,
        rttMs: Double
    ) -> String {
        guard connected else { return "--" }
        if !isLan && rttMs <= 0.05 {
            return "USB"
        }
        if rttMs <= 0.05 {
            return "--"
        }
        return String(format: "%.1f ms", rttMs)
    }

    static func formatPipelineDetail(
        captureFps: Double,
        encodeFps: Double,
        sendFps: Double,
        idleFps: Double,
        encodeAvgMs: Double
    ) -> String {
        let cap = Int(captureFps.rounded())
        let enc = Int(encodeFps.rounded())
        let snd = Int(sendFps.rounded())
        let idle = Int(idleFps.rounded())
        let hasLatency = encodeAvgMs > 0.05
        if idle > 0 {
            if hasLatency {
                return String(format: "采 %d · 编 %d(%.1fms) · 发 %d(补%d)", cap, enc, encodeAvgMs, snd, idle)
            }
            return "采集 \(cap) · 编码 \(enc) · 发送 \(snd) (补\(idle))"
        }
        if hasLatency {
            return String(format: "采集 %d · 编码 %d(%.1fms) · 发送 %d", cap, enc, encodeAvgMs, snd)
        }
        return "采集 \(cap) · 编码 \(enc) · 发送 \(snd) FPS"
    }

    static func formatAnomalySummary(
        backlogDropDelta: UInt64,
        backpressureDelta: UInt64,
        idrRejectWindow: UInt64,
        unrecoverableWindow: UInt64,
        fallbackReason: String,
        rttMs: Double = 0,
        lossPercent: Double = 0
    ) -> String {
        var parts: [String] = []
        if backlogDropDelta > 0 {
            parts.append("积压丢帧 \(backlogDropDelta)")
        }
        if backpressureDelta > 0 {
            parts.append("写背压 \(backpressureDelta)")
        }
        if idrRejectWindow > 0 {
            parts.append("IDR拒绝 \(idrRejectWindow)")
        }
        if unrecoverableWindow > 0 {
            parts.append("不可恢复 \(unrecoverableWindow)")
        }
        if lossPercent > 2.5 {
            parts.append(String(format: "高丢包 %.1f%%", lossPercent))
        }
        if rttMs > 30.0 {
            parts.append(String(format: "高延迟 %.1fms", rttMs))
        }
        if !fallbackReason.isEmpty && fallbackReason != "none" {
            parts.append("回退:\(fallbackReason)")
        }
        return parts.isEmpty ? "链路无异常" : parts.joined(separator: " · ")
    }
}

enum PerformanceMonitorDragPolicy {
    static func convertTopLeftRectToBottomLeft(
        _ rect: CGRect,
        containerHeight: CGFloat
    ) -> CGRect {
        guard rect.width >= 0, rect.height >= 0, containerHeight > 0 else {
            return .zero
        }
        return CGRect(
            x: rect.minX,
            y: containerHeight - rect.maxY,
            width: rect.width,
            height: rect.height
        )
    }

    static func shouldStartWindowDrag(
        locationInContent: CGPoint,
        contentBounds: CGRect,
        interactiveRectsBottomLeft: [CGRect]
    ) -> Bool {
        guard contentBounds.contains(locationInContent) else {
            return false
        }
        for rect in interactiveRectsBottomLeft where rect.width > 0 && rect.height > 0 {
            if rect.contains(locationInContent) {
                return false
            }
        }
        return true
    }

    static func interactiveRectsBottomLeft(
        fromTopLeftRects rects: [String: CGRect],
        containerHeight: CGFloat
    ) -> [CGRect] {
        rects.values.map { convertTopLeftRectToBottomLeft($0, containerHeight: containerHeight) }
    }
}

struct PerformanceSampleRingBuffer: Equatable {
    let capacity: Int
    private(set) var samples: [PerformanceSample] = []
    private var activeStreamKey: String = ""

    init(capacity: Int = 60) {
        self.capacity = max(1, capacity)
    }

    static func hasRecentIdleOutput(
        lastEncodedOutputUptime: TimeInterval,
        lastIdleSubmittedUptime: TimeInterval,
        nowUptime: TimeInterval,
        maxAgeSeconds: TimeInterval = 2.5
    ) -> Bool {
        let hasRecentEncoded = lastEncodedOutputUptime > 0 &&
            (nowUptime - lastEncodedOutputUptime) <= maxAgeSeconds
        let hasRecentIdle = lastIdleSubmittedUptime > 0 &&
            (nowUptime - lastIdleSubmittedUptime) <= maxAgeSeconds
        return hasRecentEncoded && hasRecentIdle
    }

    static func isNormalStaticZeroFps(
        streaming: Bool,
        hasEncodedAnyFrame: Bool,
        idlePacingEnabled: Bool,
        hasRecentIdleFrame: Bool,
        hasActiveAnomaly: Bool
    ) -> Bool {
        guard streaming, hasEncodedAnyFrame, !hasActiveAnomaly else {
            return false
        }
        if idlePacingEnabled {
            // Historical cumulative idle frames do NOT exempt a real stall;
            // the idle pacer must still be advancing in the current window.
            return hasRecentIdleFrame
        }
        // When idle pacing is explicitly disabled, a zero-FPS static desktop
        // with no anomaly signals (no backlog, no IDR reject, no send stall,
        // no high loss/RTT) is healthy rather than fluctuating.
        return true
    }

    mutating func append(_ sample: PerformanceSample) {
        if !sample.connected {
            samples.removeAll()
            activeStreamKey = ""
            samples.append(sample)
            return
        }
        let prevDisconnected = samples.last.map { !$0.connected } ?? false
        if prevDisconnected {
            samples.removeAll()
        }
        if !sample.streamKey.isEmpty {
            if !activeStreamKey.isEmpty && activeStreamKey != sample.streamKey {
                samples.removeAll()
            } else if samples.contains(where: { !$0.streamKey.isEmpty && $0.streamKey != sample.streamKey }) {
                samples.removeAll()
            }
            activeStreamKey = sample.streamKey
        }
        samples.append(sample)
        if samples.count > capacity {
            samples.removeFirst(samples.count - capacity)
        }
    }

    mutating func reset() {
        samples.removeAll()
        activeStreamKey = ""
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

        if latest.hasActiveAnomaly ||
            latest.backlogDropDelta > 0 ||
            latest.backpressureDelta > 0 ||
            latest.idrRejectWindow > 0 ||
            latest.unrecoverableWindow > 0 ||
            avgLoss > 2.5 ||
            latest.lossPercent > 2.5 ||
            maxRtt > 30.0 {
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
