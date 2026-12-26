import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String, line: Int = #line) {
    if !condition() {
        FileHandle.standardError.write(Data("FAIL line \(line): \(message)\n".utf8))
        exit(1)
    }
}

@main
struct OinkUITestRunner {
    static func main() {
        testAccentPresetsAndHexParsing()
        testThemeStorePersistence()
        testPerformanceRingBufferAndStability()
        testPerformanceMonitorMetricsAndClamping()
        testPerformanceMonitorDragPolicy()
        testSettingsSectionsAndSearch()
        print("oink_ui_test: all assertions passed")
    }

    // MARK: - 1. Accent Presets & Custom Hex Parsing

    static func testAccentPresetsAndHexParsing() {
        let presets = OinkAccentPreset.builtInPresets
        expect(presets.count == 6, "expected 6 built-in accent presets, got \(presets.count)")
        expect(OinkAccentPreset.amber.hexString == "#F5B82E", "amber hex mismatch")
        expect(OinkAccentPreset.pink.hexString == "#FF6B8E", "pink hex mismatch")
        expect(OinkAccentPreset.blue.hexString == "#2E7BFF", "blue hex mismatch")
        expect(OinkAccentPreset.teal.hexString == "#0D9488", "teal hex mismatch")
        expect(OinkAccentPreset.violet.hexString == "#8B5CF6", "violet hex mismatch")
        expect(OinkAccentPreset.orange.hexString == "#FF7A2F", "orange hex mismatch")

        expect(OinkHexColor.normalize("#12abef") == "#12ABEF", "normalize with # failed")
        expect(OinkHexColor.normalize("  ff6b8e ") == "#FF6B8E", "normalize without # failed")
        expect(OinkHexColor.normalize("#FFF") == nil, "3-digit hex should be rejected")
        expect(OinkHexColor.normalize("#GGGGGG") == nil, "invalid hex chars should be rejected")
        expect(OinkHexColor.normalize("") == nil, "empty hex should be rejected")

        // Contrast helper sanity: bright amber prefers dark ink, deep blue prefers white ink
        expect(OinkHexColor.prefersDarkForeground(hex: "#F5B82E") == true, "amber should prefer dark text")
        expect(OinkHexColor.prefersDarkForeground(hex: "#2E7BFF") == false, "blue should prefer light text")
    }

    // MARK: - 2. Theme Store Persistence

    static func testThemeStorePersistence() {
        let suiteName = "dev.deskmate.oink_ui_test.\(UUID().uuidString)"
        guard let defaults = UserDefaults(suiteName: suiteName) else {
            expect(false, "failed to create isolated UserDefaults suite")
            return
        }
        defer { defaults.removePersistentDomain(forName: suiteName) }

        let store1 = OinkThemeStore(defaults: defaults)
        expect(store1.appearanceMode == .system, "default appearance should be system")
        expect(store1.accentPreset == .amber, "default accent should be amber")
        expect(store1.activeAccentHex == "#F5B82E", "default active hex should be amber")
        expect(store1.reduceMotion == false, "default reduceMotion should be false")
        expect(store1.sidebarCollapsed == false, "default sidebarCollapsed should be false")

        store1.appearanceMode = .dark
        store1.reduceMotion = true
        store1.sidebarCollapsed = true
        expect(store1.setCustomAccentHex("33cc99") == true, "valid custom hex should succeed")
        expect(store1.accentPreset == .custom, "preset should switch to custom")
        expect(store1.activeAccentHex == "#33CC99", "custom hex should normalize")
        expect(store1.setCustomAccentHex("not-a-color") == false, "invalid custom hex should fail")
        expect(store1.activeAccentHex == "#33CC99", "invalid custom hex must not overwrite saved value")

        // Reload from same UserDefaults suite and verify persistence
        let store2 = OinkThemeStore(defaults: defaults)
        expect(store2.appearanceMode == .dark, "persisted appearanceMode mismatch")
        expect(store2.accentPreset == .custom, "persisted accentPreset mismatch")
        expect(store2.customAccentHex == "#33CC99", "persisted customAccentHex mismatch")
        expect(store2.activeAccentHex == "#33CC99", "persisted activeAccentHex mismatch")
        expect(store2.reduceMotion == true, "persisted reduceMotion mismatch")
        expect(store2.sidebarCollapsed == true, "persisted sidebarCollapsed mismatch")
    }

    // MARK: - 3. 60-Second Ring Buffer & Stability Evaluation

    static func testPerformanceRingBufferAndStability() {
        var buffer = PerformanceSampleRingBuffer(capacity: 60)
        expect(buffer.stabilityLevel == .offline, "empty buffer should be offline")

        // Push 75 samples -> FIFO capacity strictly capped at 60
        for i in 1...75 {
            buffer.append(PerformanceSample(
                timestamp: Double(i),
                fps: Double(i),
                rttMs: 3.5,
                bitrateMbps: 24.0,
                lossPercent: 0.1,
                fecRecovered: UInt64(i),
                transportLabel: "LAN UDP+FEC",
                connected: true
            ))
        }
        expect(buffer.samples.count == 60, "ring buffer must cap at 60 samples, got \(buffer.samples.count)")
        expect(buffer.samples.first?.timestamp == 16.0, "oldest sample after 75 pushes should be t=16")
        expect(buffer.latest?.timestamp == 75.0, "latest sample should be t=75")
        expect(buffer.stabilityLevel == .excellent, "fps=75, rtt=3.5ms, loss=0.1% should be excellent")

        // Good state: 45 fps, 16 ms, 0.8% loss
        var goodBuf = PerformanceSampleRingBuffer(capacity: 60)
        goodBuf.append(PerformanceSample(
            timestamp: 1,
            fps: 45,
            rttMs: 16.0,
            bitrateMbps: 18.0,
            lossPercent: 0.8,
            fecRecovered: 2,
            transportLabel: "LAN UDP+FEC",
            connected: true
        ))
        expect(goodBuf.stabilityLevel == .good, "fps=45, rtt=16ms, loss=0.8% should be good")

        // Fluctuating state: high loss or high RTT or low FPS
        var fluctBuf = PerformanceSampleRingBuffer(capacity: 60)
        fluctBuf.append(PerformanceSample(
            timestamp: 1,
            fps: 60,
            rttMs: 42.0,
            bitrateMbps: 10.0,
            lossPercent: 3.2,
            fecRecovered: 14,
            transportLabel: "LAN UDP+FEC",
            connected: true
        ))
        expect(fluctBuf.stabilityLevel == .fluctuating, "rtt=42ms, loss=3.2% should be fluctuating")

        // Offline state when disconnected
        fluctBuf.append(PerformanceSample(
            timestamp: 2,
            fps: 0,
            rttMs: 0,
            bitrateMbps: 0,
            lossPercent: 0,
            fecRecovered: 0,
            transportLabel: "离线",
            connected: false
        ))
        expect(fluctBuf.stabilityLevel == .offline, "disconnected latest sample should be offline")

        // Zero FPS while actively streaming (non-idle) must be fluctuating, NOT good
        var stalledBuf = PerformanceSampleRingBuffer(capacity: 60)
        stalledBuf.append(PerformanceSample(
            timestamp: 10,
            fps: 0,
            rttMs: 4.0,
            bitrateMbps: 0.0,
            lossPercent: 0.0,
            fecRecovered: 0,
            transportLabel: "LAN UDP+FEC",
            connected: true,
            streamKey: "1:1:1:lan",
            targetBitrateKbps: 18000,
            fallbackReason: "none",
            isIdleStatic: false,
            streaming: true
        ))
        expect(stalledBuf.stabilityLevel == .fluctuating, "zero FPS while actively streaming must be fluctuating")

        // Zero FPS on normal idle static desktop must stay good (no false alarm)
        var idleBuf = PerformanceSampleRingBuffer(capacity: 60)
        idleBuf.append(PerformanceSample(
            timestamp: 11,
            fps: 0,
            rttMs: 4.0,
            bitrateMbps: 0.1,
            lossPercent: 0.0,
            fecRecovered: 0,
            transportLabel: "LAN UDP+FEC",
            connected: true,
            streamKey: "1:1:1:lan",
            targetBitrateKbps: 18000,
            fallbackReason: "none",
            isIdleStatic: true,
            streaming: true
        ))
        expect(idleBuf.stabilityLevel == .good, "zero FPS on idle static desktop should stay good")

        // Zero FPS when connected but waiting to start streaming stays good
        var waitingBuf = PerformanceSampleRingBuffer(capacity: 60)
        waitingBuf.append(PerformanceSample(
            timestamp: 12,
            fps: 0,
            rttMs: 0.0,
            bitrateMbps: 0.0,
            lossPercent: 0.0,
            fecRecovered: 0,
            transportLabel: "LAN TCP",
            connected: true,
            streamKey: "1:1:0:lan",
            streaming: false
        ))
        expect(waitingBuf.stabilityLevel == .good, "zero FPS before streaming starts should stay good")

        // Stream-key change resets ring buffer so previous stream history never leaks
        var isolatedBuf = PerformanceSampleRingBuffer(capacity: 60)
        isolatedBuf.append(PerformanceSample(
            timestamp: 1,
            fps: 60,
            rttMs: 5.0,
            bitrateMbps: 22.0,
            lossPercent: 4.5,
            fecRecovered: 9,
            transportLabel: "LAN TCP (Fallback)",
            connected: true,
            streamKey: "1:1:1:lan",
            targetBitrateKbps: 15000,
            fallbackReason: "client_fallback_tcp_flag"
        ))
        isolatedBuf.append(PerformanceSample(
            timestamp: 2,
            fps: 60,
            rttMs: 3.0,
            bitrateMbps: 25.0,
            lossPercent: 0.0,
            fecRecovered: 0,
            transportLabel: "LAN UDP+FEC",
            connected: true,
            streamKey: "1:2:2:lan",
            targetBitrateKbps: 25000,
            fallbackReason: "none"
        ))
        expect(isolatedBuf.samples.count == 1, "stream key switch must reset ring buffer history")
        expect(isolatedBuf.latest?.fallbackReason == "none", "new stream sample must not retain old fallback reason")
        expect(isolatedBuf.latest?.targetBitrateKbps == 25000, "new stream sample must preserve ABR target bitrate")
        expect(isolatedBuf.stabilityLevel == .excellent, "new healthy stream should evaluate excellent after switch")

        // R2: Stream A -> offline (empty streamKey) -> Stream B MUST NOT leak Stream A samples
        var offlineGapBuf = PerformanceSampleRingBuffer(capacity: 60)
        offlineGapBuf.append(PerformanceSample(
            timestamp: 100,
            fps: 58,
            rttMs: 6.0,
            bitrateMbps: 20.0,
            lossPercent: 4.0,
            fecRecovered: 7,
            transportLabel: "LAN TCP (Fallback)",
            connected: true,
            streamKey: "1:1:1:0:lan",
            fallbackReason: "client_fallback_tcp_flag"
        ))
        offlineGapBuf.append(PerformanceSample(
            timestamp: 101,
            fps: 0,
            rttMs: 0,
            bitrateMbps: 0,
            lossPercent: 0,
            fecRecovered: 0,
            transportLabel: "离线",
            connected: false,
            streamKey: ""
        ))
        offlineGapBuf.append(PerformanceSample(
            timestamp: 102,
            fps: 60,
            rttMs: 2.0,
            bitrateMbps: 24.0,
            lossPercent: 0.0,
            fecRecovered: 0,
            transportLabel: "LAN UDP+FEC",
            connected: true,
            streamKey: "1:1:2:1:lan",
            targetBitrateKbps: 24000,
            fallbackReason: "none"
        ))
        expect(offlineGapBuf.samples.count == 1, "stream A -> offline -> stream B must drop all stream A & offline samples")
        expect(offlineGapBuf.latest?.streamKey == "1:1:2:1:lan", "latest sample must belong to stream B")
        expect(offlineGapBuf.stabilityLevel == .excellent, "stream B must evaluate cleanly without stream A loss")

        // R2: Historical idle frame must NOT exempt a real stall; disabled idle pacing
        // on a healthy static desktop MUST stay good (unless an anomaly signal is active).
        expect(
            !PerformanceSampleRingBuffer.isNormalStaticZeroFps(
                streaming: true,
                hasEncodedAnyFrame: true,
                idlePacingEnabled: true,
                hasRecentIdleFrame: false,
                hasActiveAnomaly: false
            ),
            "stale historical idle frame must NOT exempt a stalled stream"
        )
        expect(
            PerformanceSampleRingBuffer.isNormalStaticZeroFps(
                streaming: true,
                hasEncodedAnyFrame: true,
                idlePacingEnabled: true,
                hasRecentIdleFrame: true,
                hasActiveAnomaly: false
            ),
            "actively advancing idle pacer with no anomaly is healthy static"
        )
        expect(
            PerformanceSampleRingBuffer.isNormalStaticZeroFps(
                streaming: true,
                hasEncodedAnyFrame: true,
                idlePacingEnabled: false,
                hasRecentIdleFrame: false,
                hasActiveAnomaly: false
            ),
            "idle-pacing-off static desktop with no anomaly must be healthy"
        )
        expect(
            !PerformanceSampleRingBuffer.isNormalStaticZeroFps(
                streaming: true,
                hasEncodedAnyFrame: true,
                idlePacingEnabled: false,
                hasRecentIdleFrame: false,
                hasActiveAnomaly: true
            ),
            "idle-pacing-off zero FPS with active anomaly must be fluctuating"
        )
        var anomalyStaticBuf = PerformanceSampleRingBuffer(capacity: 60)
        anomalyStaticBuf.append(PerformanceSample(
            timestamp: 200,
            fps: 0,
            rttMs: 4.0,
            bitrateMbps: 0.0,
            lossPercent: 0.0,
            fecRecovered: 0,
            transportLabel: "LAN UDP+FEC",
            connected: true,
            streamKey: "1:1:3:0:lan",
            isIdleStatic: false,
            streaming: true,
            hasActiveAnomaly: true
        ))
        expect(anomalyStaticBuf.stabilityLevel == .fluctuating, "active anomaly at 0 FPS must evaluate fluctuating")

        // R3 AC8: Timestamp-based real stall detection:
        // 1) Panel hidden 10s after 1 idle frame then stalled -> hasRecentIdleOutput == false -> fluctuating.
        let hiddenStart: TimeInterval = 1000.0
        let reopenedAt: TimeInterval = 1010.0
        let recentAfterHidden = PerformanceSampleRingBuffer.hasRecentIdleOutput(
            lastEncodedOutputUptime: hiddenStart,
            lastIdleSubmittedUptime: hiddenStart,
            nowUptime: reopenedAt
        )
        expect(!recentAfterHidden, "1 idle frame 10s ago must not count as recent idle output")
        expect(
            !PerformanceSampleRingBuffer.isNormalStaticZeroFps(
                streaming: true,
                hasEncodedAnyFrame: true,
                idlePacingEnabled: true,
                hasRecentIdleFrame: recentAfterHidden,
                hasActiveAnomaly: false
            ),
            "reopened panel after 10s stall must not report normal static"
        )

        // 2) Idle pacer keeps submitting while VT lastEncodedOutputUptime is stalled -> fluctuating.
        let recentSubmitStalledVT = PerformanceSampleRingBuffer.hasRecentIdleOutput(
            lastEncodedOutputUptime: reopenedAt - 6.0,
            lastIdleSubmittedUptime: reopenedAt - 0.2,
            nowUptime: reopenedAt
        )
        expect(!recentSubmitStalledVT, "submitting without recent VT encoded output must be treated as stalled")
        expect(
            !PerformanceSampleRingBuffer.isNormalStaticZeroFps(
                streaming: true,
                hasEncodedAnyFrame: true,
                idlePacingEnabled: true,
                hasRecentIdleFrame: recentSubmitStalledVT,
                hasActiveAnomaly: false
            ),
            "VT output stall despite recent idle submit must evaluate fluctuating"
        )

        // 3) Both idle submit and VT encoded output are recent -> healthy static.
        let healthyIdleNow = PerformanceSampleRingBuffer.hasRecentIdleOutput(
            lastEncodedOutputUptime: reopenedAt - 0.4,
            lastIdleSubmittedUptime: reopenedAt - 0.5,
            nowUptime: reopenedAt
        )
        expect(healthyIdleNow, "recent idle submit + recent VT encoded output must be healthy")
        expect(
            PerformanceSampleRingBuffer.isNormalStaticZeroFps(
                streaming: true,
                hasEncodedAnyFrame: true,
                idlePacingEnabled: true,
                hasRecentIdleFrame: healthyIdleNow,
                hasActiveAnomaly: false
            ),
            "active idle pacing with recent VT output and no anomaly must be normal static"
        )
    }

    // MARK: - 3b. Three-State Sizing, Scale, Multi-Screen Clamping, Cycling & Differentials

    static func testPerformanceMonitorMetricsAndClamping() {
        // Three-state panel sizing
        expect(PerformanceMonitorMetrics.panelSize(isMini: true, detailsExpanded: false) == NSSize(width: 248, height: 40), "mini size mismatch")
        expect(PerformanceMonitorMetrics.panelSize(isMini: true, detailsExpanded: true) == NSSize(width: 248, height: 40), "mini overrides detailsExpanded")
        expect(PerformanceMonitorMetrics.panelSize(isMini: false, detailsExpanded: false) == NSSize(width: 316, height: 236), "standard size mismatch")
        expect(PerformanceMonitorMetrics.panelSize(isMini: false, detailsExpanded: true) == NSSize(width: 316, height: 316), "details size mismatch")

        // Adaptive 60/120 Hz scale cap
        expect(PerformanceMonitorMetrics.fpsScaleMax(peakFps: 59, targetRefreshHz: 60) == 60, "60Hz peak<=65 uses 60 scale")
        expect(PerformanceMonitorMetrics.fpsScaleMax(peakFps: 65, targetRefreshHz: 60) == 60, "65Hz boundary stays on 60 scale")
        expect(PerformanceMonitorMetrics.fpsScaleMax(peakFps: 66, targetRefreshHz: 60) == 120, "peak>65 switches to 120 scale")
        expect(PerformanceMonitorMetrics.fpsScaleMax(peakFps: 30, targetRefreshHz: 120) == 120, "target>60Hz switches to 120 scale")

        // Multi-screen visible-frame clamping (including negative coords & top-right resize anchoring)
        let primary = NSRect(x: 0, y: 0, width: 1728, height: 1080)
        let secondaryLeft = NSRect(x: -1440, y: 0, width: 1440, height: 900)
        let screens = [primary, secondaryLeft]
        let ok = PerformanceMonitorMetrics.clampedOrigin(
            origin: NSPoint(x: 1200, y: 700),
            size: NSSize(width: 316, height: 236),
            visibleFrames: screens
        )
        expect(ok == NSPoint(x: 1200, y: 700), "in-bounds origin should stay unchanged")

        let offRight = PerformanceMonitorMetrics.clampedOrigin(
            origin: NSPoint(x: 5000, y: 2000),
            size: NSSize(width: 316, height: 236),
            visibleFrames: screens
        )
        expect(offRight == NSPoint(x: 1728 - 316, y: 1080 - 236), "far top-right must clamp to primary visibleFrame")

        let offNeg = PerformanceMonitorMetrics.clampedOrigin(
            origin: NSPoint(x: -2000, y: -200),
            size: NSSize(width: 316, height: 236),
            visibleFrames: screens
        )
        expect(offNeg == NSPoint(x: -1440, y: 0), "far negative origin must clamp to secondary screen")

        let resized = PerformanceMonitorMetrics.resizedFrameAnchoringTopRight(
            currentFrame: NSRect(x: 1400, y: 800, width: 316, height: 236),
            targetSize: NSSize(width: 316, height: 316),
            visibleFrames: screens
        )
        expect(resized.maxX == 1716 && resized.maxY == 1036 && resized.height == 316, "resize must anchor top-right")

        // Multi-device cycling & fallback
        expect(PerformanceMonitorMetrics.resolveTargetLinkID(availableLinkIDs: [], preferredLinkID: 1, fallbackLinkID: 2) == nil, "empty returns nil")
        expect(PerformanceMonitorMetrics.resolveTargetLinkID(availableLinkIDs: [10, 20], preferredLinkID: 20, fallbackLinkID: 10) == 20, "preferred kept when alive")
        expect(PerformanceMonitorMetrics.resolveTargetLinkID(availableLinkIDs: [10, 20], preferredLinkID: 99, fallbackLinkID: 20) == 20, "falls back when preferred removed")
        expect(PerformanceMonitorMetrics.resolveTargetLinkID(availableLinkIDs: [10, 20], preferredLinkID: 99, fallbackLinkID: 88) == 10, "falls back to first available")
        expect(PerformanceMonitorMetrics.nextTargetLinkID(availableLinkIDs: [10, 20, 30], currentLinkID: 10) == 20, "cycle 10->20")
        expect(PerformanceMonitorMetrics.nextTargetLinkID(availableLinkIDs: [10, 20, 30], currentLinkID: 30) == 10, "cycle wraps 30->10")
        expect(PerformanceMonitorMetrics.nextTargetLinkID(availableLinkIDs: [10, 20], currentLinkID: 99) == 10, "cycle missing->first")

        // Monotonic differential FPS calculation (resets & tiny dt safely return 0)
        expect(abs(PerformanceMonitorMetrics.rateDelta(current: 160, previous: 100, elapsedSeconds: 1.0) - 60.0) < 0.001, "60 delta/1s == 60fps")
        expect(PerformanceMonitorMetrics.rateDelta(current: 50, previous: 100, elapsedSeconds: 1.0) == 0, "counter reset must not underflow")
        expect(PerformanceMonitorMetrics.rateDelta(current: 120, previous: 100, elapsedSeconds: 0.0) == 0, "zero dt must not divide by zero")

        // Honest RTT formatting
        expect(PerformanceMonitorMetrics.formatRttTile(connected: false, isLan: false, rttMs: 0) == "--", "offline RTT is --")
        expect(PerformanceMonitorMetrics.formatRttTile(connected: true, isLan: false, rttMs: 0) == "USB", "USB unmeasured RTT shows USB")
        expect(PerformanceMonitorMetrics.formatRttTile(connected: true, isLan: true, rttMs: 4.34) == "4.3 ms", "LAN RTT shows real ms")
        expect(PerformanceMonitorMetrics.formatRttTile(connected: true, isLan: true, rttMs: 0) == "--", "LAN zero RTT shows --")

        // Anomaly summary & stability with backlog/backpressure/IDR/unrecoverable/RTT/loss
        expect(PerformanceMonitorMetrics.formatAnomalySummary(backlogDropDelta: 0, backpressureDelta: 0, idrRejectWindow: 0, unrecoverableWindow: 0, fallbackReason: "none") == "链路无异常", "clean anomaly text")
        expect(PerformanceMonitorMetrics.formatAnomalySummary(backlogDropDelta: 0, backpressureDelta: 0, idrRejectWindow: 0, unrecoverableWindow: 0, fallbackReason: "none", rttMs: 40.0, lossPercent: 0.0) == "高延迟 40.0ms", "pure high RTT anomaly text")
        expect(PerformanceMonitorMetrics.formatAnomalySummary(backlogDropDelta: 0, backpressureDelta: 0, idrRejectWindow: 0, unrecoverableWindow: 0, fallbackReason: "none", rttMs: 0.0, lossPercent: 3.0) == "高丢包 3.0%", "pure high loss anomaly text")
        let highBoth = PerformanceMonitorMetrics.formatAnomalySummary(backlogDropDelta: 0, backpressureDelta: 0, idrRejectWindow: 0, unrecoverableWindow: 0, fallbackReason: "none", rttMs: 40.0, lossPercent: 3.0)
        expect(highBoth.contains("高丢包 3.0%") && highBoth.contains("高延迟 40.0ms") && highBoth != "链路无异常", "combined RTT and loss anomaly text")
        let anomText = PerformanceMonitorMetrics.formatAnomalySummary(backlogDropDelta: 2, backpressureDelta: 1, idrRejectWindow: 3, unrecoverableWindow: 4, fallbackReason: "loss")
        expect(anomText.contains("积压丢帧 2") && anomText.contains("写背压 1") && anomText.contains("IDR拒绝 3") && anomText.contains("不可恢复 4") && anomText.contains("回退:loss"), "anomaly text includes all active counters")

        var dropBuf = PerformanceSampleRingBuffer(capacity: 60)
        dropBuf.append(PerformanceSample(
            timestamp: 300,
            fps: 60,
            rttMs: 2.0,
            bitrateMbps: 20.0,
            lossPercent: 0.0,
            fecRecovered: 0,
            transportLabel: "USB",
            connected: true,
            backlogDropDelta: 1
        ))
        expect(dropBuf.stabilityLevel == .fluctuating, "backlogDropDelta > 0 must evaluate fluctuating")

        var idleOkBuf = PerformanceSampleRingBuffer(capacity: 60)
        idleOkBuf.append(PerformanceSample(
            timestamp: 301,
            fps: 0,
            rttMs: 0,
            bitrateMbps: 0,
            lossPercent: 0,
            fecRecovered: 0,
            transportLabel: "USB",
            connected: true,
            isIdleStatic: true,
            streaming: true,
            captureFps: 0,
            encodeFps: 0,
            idleFps: 30
        ))
        expect(idleOkBuf.stabilityLevel == .good, "idle static with idleFps>0 stays good")

        expect(
            PerformanceMonitorMetrics.formatPipelineDetail(
                captureFps: 60, encodeFps: 60, sendFps: 60, idleFps: 0, encodeAvgMs: 0
            ) == "采集 60 · 编码 60 · 发送 60 FPS",
            "pipeline detail without encode latency"
        )
        expect(
            PerformanceMonitorMetrics.formatPipelineDetail(
                captureFps: 60, encodeFps: 60, sendFps: 60, idleFps: 0, encodeAvgMs: 2.36
            ) == "采集 60 · 编码 60(2.4ms) · 发送 60",
            "pipeline detail with encode latency"
        )
        expect(
            PerformanceMonitorMetrics.formatPipelineDetail(
                captureFps: 0, encodeFps: 30, sendFps: 30, idleFps: 30, encodeAvgMs: 1.8
            ) == "采 0 · 编 30(1.8ms) · 发 30(补30)",
            "pipeline detail with idle pacing and encode latency"
        )
        expect(
            PerformanceMonitorMetrics.formatPipelineDetail(
                captureFps: 0, encodeFps: 30, sendFps: 30, idleFps: 30, encodeAvgMs: 0
            ) == "采集 0 · 编码 30 · 发送 30 (补30)",
            "pipeline detail with idle pacing and no encode latency"
        )
    }

    // MARK: - 3c. Performance Monitor Drag Policy

    static func testPerformanceMonitorDragPolicy() {
        let panelHeight: CGFloat = 236
        let contentBounds = CGRect(x: 0, y: 0, width: 316, height: panelHeight)

        // Top-right close button in SwiftUI top-left coordinates: x=283..305, y=6.5..28.5
        let closeSwiftRect = CGRect(x: 283, y: 6.5, width: 22, height: 22)
        let closeAppKitRect = PerformanceMonitorDragPolicy.convertTopLeftRectToBottomLeft(
            closeSwiftRect,
            containerHeight: panelHeight
        )
        expect(closeAppKitRect.minX == 283 && closeAppKitRect.width == 22, "x/width preserved in flip")
        expect(abs(closeAppKitRect.minY - (236 - 28.5)) < 0.001, "bottom-left minY should be height - maxY")
        expect(abs(closeAppKitRect.maxY - (236 - 6.5)) < 0.001, "bottom-left maxY should be height - minY")

        // Mini mode layout check: height=40, expand button top-left x=198..216, y=11..29
        let miniBounds = CGRect(x: 0, y: 0, width: 248, height: 40)
        let miniRects = PerformanceMonitorDragPolicy.interactiveRectsBottomLeft(
            fromTopLeftRects: [
                "mini.expand": CGRect(x: 198, y: 11, width: 18, height: 18),
                "mini.close": CGRect(x: 220, y: 11, width: 18, height: 18),
            ],
            containerHeight: 40
        )
        expect(
            !PerformanceMonitorDragPolicy.shouldStartWindowDrag(
                locationInContent: CGPoint(x: 207, y: 20),
                contentBounds: miniBounds,
                interactiveRectsBottomLeft: miniRects
            ),
            "click inside mini expand button must NOT start window drag"
        )
        expect(
            !PerformanceMonitorDragPolicy.shouldStartWindowDrag(
                locationInContent: CGPoint(x: 229, y: 20),
                contentBounds: miniBounds,
                interactiveRectsBottomLeft: miniRects
            ),
            "click inside mini close button must NOT start window drag"
        )
        expect(
            PerformanceMonitorDragPolicy.shouldStartWindowDrag(
                locationInContent: CGPoint(x: 90, y: 20),
                contentBounds: miniBounds,
                interactiveRectsBottomLeft: miniRects
            ),
            "click on mini pill text/background MUST start window drag"
        )
        expect(
            !PerformanceMonitorDragPolicy.shouldStartWindowDrag(
                locationInContent: CGPoint(x: -4, y: 20),
                contentBounds: miniBounds,
                interactiveRectsBottomLeft: miniRects
            ),
            "click outside bounds must NOT start window drag"
        )

        // Expanded mode: header blank area, metric tiles, sparkline all start drag; buttons excluded
        let expandedRects = PerformanceMonitorDragPolicy.interactiveRectsBottomLeft(
            fromTopLeftRects: [
                "expanded.device": CGRect(x: 11, y: 6, width: 150, height: 22),
                "expanded.pin": CGRect(x: 231, y: 6.5, width: 22, height: 22),
                "expanded.mini": CGRect(x: 259, y: 6.5, width: 22, height: 22),
                "expanded.close": closeSwiftRect,
                "expanded.details": CGRect(x: 258, y: 206, width: 42, height: 18),
            ],
            containerHeight: panelHeight
        )
        expect(
            PerformanceMonitorDragPolicy.shouldStartWindowDrag(
                locationInContent: CGPoint(x: 195, y: panelHeight - 17),
                contentBounds: contentBounds,
                interactiveRectsBottomLeft: expandedRects
            ),
            "expanded header blank area must start drag"
        )
        expect(
            PerformanceMonitorDragPolicy.shouldStartWindowDrag(
                locationInContent: CGPoint(x: 150, y: 120),
                contentBounds: contentBounds,
                interactiveRectsBottomLeft: expandedRects
            ),
            "expanded sparkline/tile area must start drag"
        )
        expect(
            !PerformanceMonitorDragPolicy.shouldStartWindowDrag(
                locationInContent: CGPoint(x: 279, y: panelHeight - 215),
                contentBounds: contentBounds,
                interactiveRectsBottomLeft: expandedRects
            ),
            "expanded details button must NOT start drag"
        )
        expect(
            !PerformanceMonitorDragPolicy.shouldStartWindowDrag(
                locationInContent: CGPoint(x: 242, y: panelHeight - 17),
                contentBounds: contentBounds,
                interactiveRectsBottomLeft: expandedRects
            ),
            "expanded pin button must NOT start drag"
        )
    }

    // MARK: - 4. 10 Settings Categories (<= 3 Chars) & Search Filtering

    static func testSettingsSectionsAndSearch() {
        let all = OinkSettingsSection.allCases
        expect(all.count == 10, "expected exactly 10 settings categories, got \(all.count)")

        let expectedTitles = ["通用", "外观", "连接", "布局", "显示", "触控", "剪贴板", "音频", "诊断", "系统"]
        expect(all.map(\.rawValue) == expectedTitles, "settings category titles/order mismatch")

        for section in all {
            expect(section.rawValue.count >= 2 && section.rawValue.count <= 3,
                   "category '\(section.rawValue)' must be 2–3 chars")
            expect(!section.symbolName.isEmpty, "category '\(section.rawValue)' missing SF Symbol")
        }

        // Empty query returns all 10
        expect(OinkSettingsSection.filtered(by: "").count == 10, "empty search should return all 10")
        expect(OinkSettingsSection.filtered(by: "   ").count == 10, "whitespace search should return all 10")

        // Keyword searches
        let hdrMatches = OinkSettingsSection.filtered(by: "HDR")
        expect(hdrMatches.contains(.display), "'HDR' should match 显示")

        let portMatches = OinkSettingsSection.filtered(by: "19820")
        expect(portMatches == [.network], "'19820' should match 连接")

        let themeMatches = OinkSettingsSection.filtered(by: "主题色")
        expect(themeMatches == [.appearance], "'主题色' should match 外观")

        let perfMatches = OinkSettingsSection.filtered(by: "性能窗")
        expect(perfMatches == [.diagnostics], "'性能窗' should match 诊断")

        let noMatches = OinkSettingsSection.filtered(by: "不存在的关键词xyz")
        expect(noMatches.isEmpty, "unknown keyword should return empty array")

        // Verify SpatialDisplayArrangerView removed meaningless "macOS 主" toolbar pill
        let arrangerPath = "Sources/SpatialDisplayArrangerView.swift"
        let altArrangerPath = "apps/macos-host/Sources/SpatialDisplayArrangerView.swift"
        let resolvedPath = FileManager.default.fileExists(atPath: arrangerPath) ? arrangerPath : altArrangerPath
        if let src = try? String(contentsOfFile: resolvedPath, encoding: .utf8) {
            expect(!src.contains("\"macOS 主\""), "SpatialDisplayArrangerView must not contain \"macOS 主\" label")
        } else {
            expect(false, "could not read SpatialDisplayArrangerView.swift at \(resolvedPath)")
        }
    }
}
