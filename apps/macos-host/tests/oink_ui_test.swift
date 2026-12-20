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
    }
}
