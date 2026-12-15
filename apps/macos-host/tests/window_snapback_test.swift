import CoreGraphics
import Foundation

@main
struct WindowSnapbackTests {
    static func main() {
        testRelativeCoordAndWorkAreaClamping()
        testAppKitToQuartzConversion()
        testFourTierMatchingAndDeduplication()
        testEmptyOverwriteProtectionAndIntentionalClear()
        testJsonPersistenceRoundTripAndDeviceCap()
        print("PASS window snapback planner")
    }

    private static func testRelativeCoordAndWorkAreaClamping() {
        let origWork = SnapbackRect(x: 1512, y: 25, width: 1400, height: 895)
        let winFrame = SnapbackRect(x: 1652, y: 115, width: 700, height: 500)
        guard let saved = WindowSnapbackPlanner.normalizeWindow(
            frame: winFrame,
            workArea: origWork,
            appId: "com.tencent.xinWeChat",
            title: "微信",
            windowNumber: 42
        ) else {
            fail("normalizeWindow returned nil for valid window")
        }
        expect(saved.appId == "com.tencent.xinwechat", "appId normalized to lowercase")
        expect(abs(saved.relX - 0.1) < 0.001, "relX matches 0.1")
        expect(abs(saved.relW - 0.5) < 0.001, "relW matches 0.5")
        expect(!saved.wasZoomed, "regular window is not zoomed")

        // Restore onto a display on the LEFT (negative X) with different resolution
        let newWork = SnapbackRect(x: -1200, y: 25, width: 1200, height: 775)
        let restored = WindowSnapbackPlanner.restoreFrame(saved: saved, workArea: newWork)
        expect(restored.x >= newWork.x && restored.maxX <= newWork.maxX, "restored X clamped inside negative work area")
        expect(restored.y >= newWork.y && restored.maxY <= newWork.maxY, "restored Y clamped inside work area")
        expect(abs(restored.width - 600) <= 1.0, "restored width scales proportionally")

        // Extreme out-of-bounds and tiny size clamping
        let tinyOutOfBounds = SavedDisplayWindow(
            appId: "com.apple.terminal",
            title: "zsh",
            windowNumber: 7,
            relX: -0.5,
            relY: 1.5,
            relW: 0.02,
            relH: 0.02,
            wasZoomed: false
        )
        let clampedTiny = WindowSnapbackPlanner.restoreFrame(saved: tinyOutOfBounds, workArea: newWork)
        expect(clampedTiny.width == 200.0, "width clamped to min 200")
        expect(clampedTiny.height == 150.0, "height clamped to min 150")
        expect(clampedTiny.x == newWork.x, "negative relX clamped to workArea.x")
        expect(clampedTiny.maxY == newWork.maxY, "overflow relY clamped so window stays inside workArea")

        // Oversized window and small work area clamping
        let smallWork = SnapbackRect(x: 100, y: 50, width: 180, height: 120)
        let oversized = SavedDisplayWindow(
            appId: "com.google.chrome",
            title: "Docs",
            windowNumber: 8,
            relX: 0.9,
            relY: 0.9,
            relW: 1.8,
            relH: 2.0,
            wasZoomed: false
        )
        let clampedSmall = WindowSnapbackPlanner.restoreFrame(saved: oversized, workArea: smallWork)
        expect(clampedSmall.width == 180.0 && clampedSmall.height == 120.0, "size clamped to workArea when workArea < 200x150")
        expect(clampedSmall.x == 100.0 && clampedSmall.y == 50.0, "origin clamped to small workArea")

        // Zoomed window fills entire target workArea
        let zoomed = SavedDisplayWindow(
            appId: "com.apple.preview",
            title: "Spec.pdf",
            windowNumber: 9,
            relX: 0.0,
            relY: 0.0,
            relW: 1.0,
            relH: 1.0,
            wasZoomed: true
        )
        let restoredZoomed = WindowSnapbackPlanner.restoreFrame(saved: zoomed, workArea: newWork)
        expect(restoredZoomed == newWork, "zoomed window restores to full target work area")
    }

    private static func testAppKitToQuartzConversion() {
        // Main display height = 982; secondary visibleFrame in AppKit y = 200, h = 700
        // Quartz Y = 982 - (200 + 700) = 82
        let appKit = SnapbackRect(x: 1512, y: 200, width: 1400, height: 700)
        let quartz = WindowSnapbackPlanner.appKitToQuartzRect(appKit, mainDisplayHeight: 982)
        expect(quartz.x == 1512 && quartz.y == 82 && quartz.width == 1400 && quartz.height == 700,
               "AppKit visibleFrame converts accurately to Quartz coordinates")
    }

    private static func testFourTierMatchingAndDeduplication() {
        let work = SnapbackRect(x: 1512, y: 25, width: 1400, height: 900)
        let saved: [SavedDisplayWindow] = [
            // Tier 1 target: exact windowNumber 101
            SavedDisplayWindow(appId: "com.google.chrome", title: "Old Tab Name", windowNumber: 101, relX: 0.0, relY: 0.0, relW: 0.5, relH: 1.0, wasZoomed: false),
            // Tier 2 target: exact title (windowNumber changed after relaunch)
            SavedDisplayWindow(appId: "com.google.chrome", title: "DeskMate Architecture", windowNumber: 999, relX: 0.5, relY: 0.0, relW: 0.5, relH: 1.0, wasZoomed: false),
            // Tier 3 target: prefix/substring title match
            SavedDisplayWindow(appId: "com.apple.preview", title: "Design Spec v1.pdf", windowNumber: 888, relX: 0.1, relY: 0.1, relW: 0.4, relH: 0.8, wasZoomed: false),
            // Tier 4 target: sole remaining window of appId with completely changed title
            SavedDisplayWindow(appId: "com.apple.terminal", title: "old-shell", windowNumber: 777, relX: 0.2, relY: 0.2, relW: 0.5, relH: 0.5, wasZoomed: false),
            // Already on target display -> should be claimed without emitting a move
            SavedDisplayWindow(appId: "com.tencent.xinwechat", title: "微信", windowNumber: 555, relX: 0.0, relY: 0.0, relW: 0.4, relH: 0.6, wasZoomed: false),
            // Closed app -> should be skipped
            SavedDisplayWindow(appId: "com.closed.app", title: "Gone", windowNumber: 444, relX: 0.0, relY: 0.0, relW: 0.5, relH: 0.5, wasZoomed: false),
            // Ambiguous app (2 saved, 2 live with unmatched titles) -> must NOT trigger Tier 4
            SavedDisplayWindow(appId: "com.multi.editor", title: "A", windowNumber: 301, relX: 0.0, relY: 0.0, relW: 0.5, relH: 0.5, wasZoomed: false),
            SavedDisplayWindow(appId: "com.multi.editor", title: "B", windowNumber: 302, relX: 0.5, relY: 0.0, relW: 0.5, relH: 0.5, wasZoomed: false)
        ]

        let candidates: [LiveWindowCandidate] = [
            LiveWindowCandidate(candidateId: 1, appId: "com.google.chrome", title: "New Tab - Google", windowNumber: 101, frame: SnapbackRect(x: 100, y: 100, width: 800, height: 600), onTargetDisplay: false),
            LiveWindowCandidate(candidateId: 2, appId: "com.google.chrome", title: "DeskMate Architecture", windowNumber: 202, frame: SnapbackRect(x: 120, y: 120, width: 800, height: 600), onTargetDisplay: false),
            LiveWindowCandidate(candidateId: 3, appId: "com.apple.preview", title: "Design Spec v1.pdf — Page 4", windowNumber: 203, frame: SnapbackRect(x: 140, y: 140, width: 600, height: 500), onTargetDisplay: false),
            LiveWindowCandidate(candidateId: 4, appId: "com.apple.terminal", title: "zsh — desk-mate", windowNumber: 204, frame: SnapbackRect(x: 160, y: 160, width: 600, height: 500), onTargetDisplay: false),
            LiveWindowCandidate(candidateId: 5, appId: "com.tencent.xinwechat", title: "微信", windowNumber: 555, frame: SnapbackRect(x: 1600, y: 100, width: 500, height: 500), onTargetDisplay: true),
            LiveWindowCandidate(candidateId: 6, appId: "com.multi.editor", title: "X", windowNumber: 401, frame: SnapbackRect(x: 50, y: 50, width: 500, height: 500), onTargetDisplay: false),
            LiveWindowCandidate(candidateId: 7, appId: "com.multi.editor", title: "Y", windowNumber: 402, frame: SnapbackRect(x: 80, y: 80, width: 500, height: 500), onTargetDisplay: false)
        ]

        let moves = WindowSnapbackPlanner.planRestore(savedWindows: saved, candidates: candidates, targetWorkArea: work)
        expect(moves.count == 4, "expected 4 moves (tiers 1..4), skipping on-target, closed, and ambiguous windows; got \(moves.count)")

        let byCid = Dictionary(uniqueKeysWithValues: moves.map { ($0.candidateId, $0) })
        expect(byCid[1]?.matchTier == 1, "candidate 1 matched by Tier 1 (windowNumber)")
        expect(byCid[2]?.matchTier == 2, "candidate 2 matched by Tier 2 (exact title)")
        expect(byCid[3]?.matchTier == 3, "candidate 3 matched by Tier 3 (prefix/substring title)")
        expect(byCid[4]?.matchTier == 4, "candidate 4 matched by Tier 4 (sole remaining window)")
        expect(byCid[5] == nil, "window already on target display is not moved")
        expect(byCid[6] == nil && byCid[7] == nil, "ambiguous multi-window app does not trigger Tier 4")
    }

    private static func testEmptyOverwriteProtectionAndIntentionalClear() {
        let tempDir = FileManager.default.temporaryDirectory
            .appendingPathComponent("deskmate-snapback-test-\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: tempDir) }
        let fileURL = tempDir.appendingPathComponent("snapback.json")

        let store = WindowSnapbackStore(storageURL: fileURL)
        let sample = [
            SavedDisplayWindow(appId: "com.apple.safari", title: "GitHub", windowNumber: 12, relX: 0.1, relY: 0.1, relW: 0.6, relH: 0.7, wasZoomed: false)
        ]

        // Offline display sample must be ignored
        expect(!store.recordSample(deviceId: "dev-1", windows: sample, displayOnlineAndActive: false),
               "offline display sample is ignored")
        expect(store.snapshot(for: "dev-1") == nil, "no snapshot saved when display offline")

        // Online non-empty sample saves snapshot
        expect(store.recordSample(deviceId: "dev-1", windows: sample, displayOnlineAndActive: true, now: 100),
               "online non-empty sample succeeds")
        expect(store.snapshot(for: "dev-1")?.windows.count == 1, "snapshot has 1 window")

        // Pre-destroy empty sample (allowEmptyClear: false) MUST NOT overwrite
        expect(!store.recordSample(deviceId: "dev-1", windows: [], displayOnlineAndActive: true, allowEmptyClear: false, now: 101),
               "pre-destroy empty sample does not overwrite")
        expect(store.snapshot(for: "dev-1")?.windows.count == 1, "snapshot preserved after pre-destroy empty read")

        // Offline empty sample MUST NOT overwrite
        expect(!store.recordSample(deviceId: "dev-1", windows: [], displayOnlineAndActive: false, allowEmptyClear: true, now: 102),
               "offline empty sample does not overwrite")
        expect(store.snapshot(for: "dev-1")?.windows.count == 1, "snapshot preserved after offline empty read")

        // First periodic online empty sample does not clear immediately (anti-glitch)
        expect(!store.recordSample(deviceId: "dev-1", windows: [], displayOnlineAndActive: true, allowEmptyClear: true, now: 104),
               "single empty online sample waits for confirmation")
        expect(store.snapshot(for: "dev-1")?.windows.count == 1, "snapshot still intact after 1st empty sample")

        // Second consecutive periodic online empty sample clears snapshot (user intentionally moved windows away)
        expect(store.recordSample(deviceId: "dev-1", windows: [], displayOnlineAndActive: true, allowEmptyClear: true, now: 108),
               "second consecutive online empty sample clears snapshot")
        expect(store.snapshot(for: "dev-1") == nil, "snapshot cleared after consecutive online empty confirmation")
    }

    private static func testJsonPersistenceRoundTripAndDeviceCap() {
        let tempDir = FileManager.default.temporaryDirectory
            .appendingPathComponent("deskmate-snapback-persist-\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: tempDir) }
        let fileURL = tempDir.appendingPathComponent("snapback.json")

        let writer = WindowSnapbackStore(storageURL: fileURL)
        var many: [SavedDisplayWindow] = []
        for i in 0..<40 {
            many.append(SavedDisplayWindow(
                appId: "com.example.app\(i)",
                title: "Win \(i)",
                windowNumber: Int64(1000 + i),
                relX: 0.05,
                relY: 0.05,
                relW: 0.4,
                relH: 0.5,
                wasZoomed: false
            ))
        }
        expect(writer.recordSample(deviceId: "usb:ABC123", windows: many, displayOnlineAndActive: true, now: 200),
               "writer records capped list")

        // Reload from disk in a fresh store instance
        let reader = WindowSnapbackStore(storageURL: fileURL)
        guard let loaded = reader.snapshot(for: "usb:ABC123") else {
            fail("reloaded store missing persisted device snapshot")
        }
        expect(loaded.windows.count == WindowSnapbackPlanner.maxWindowsPerDevice,
               "per-device snapshot capped at 32 windows")
        expect(loaded.windows.first?.appId == "com.example.app0", "first window preserved after reload")
        expect(loaded.windows.last?.appId == "com.example.app31", "32nd window preserved after reload")
    }

    private static func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
        guard condition() else { fail(message) }
    }

    private static func fail(_ message: String) -> Never {
        FileHandle.standardError.write(Data("FAIL: \(message)\n".utf8))
        exit(1)
    }
}
