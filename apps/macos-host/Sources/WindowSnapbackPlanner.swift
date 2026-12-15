import CoreGraphics
import Foundation

struct SnapbackRect: Codable, Equatable {
    var x: Double
    var y: Double
    var width: Double
    var height: Double

    var centerX: Double { x + width * 0.5 }
    var centerY: Double { y + height * 0.5 }
    var maxX: Double { x + width }
    var maxY: Double { y + height }
    var isEmpty: Bool { width <= 0.0 || height <= 0.0 }

    init(x: Double, y: Double, width: Double, height: Double) {
        self.x = x
        self.y = y
        self.width = width
        self.height = height
    }

    init(cgRect: CGRect) {
        self.x = Double(cgRect.origin.x)
        self.y = Double(cgRect.origin.y)
        self.width = Double(cgRect.size.width)
        self.height = Double(cgRect.size.height)
    }

    var cgRect: CGRect {
        CGRect(x: x, y: y, width: width, height: height)
    }

    func containsPoint(x px: Double, y py: Double) -> Bool {
        guard !isEmpty else { return false }
        return px >= x && px < maxX && py >= y && py < maxY
    }

    func containsCenter(of other: SnapbackRect) -> Bool {
        guard !other.isEmpty else { return false }
        return containsPoint(x: other.centerX, y: other.centerY)
    }
}

struct SavedDisplayWindow: Codable, Equatable {
    var appId: String
    var title: String
    var windowNumber: Int64
    var relX: Double
    var relY: Double
    var relW: Double
    var relH: Double
    var wasZoomed: Bool
}

struct WindowSnapbackSnapshot: Codable, Equatable {
    var deviceId: String
    var updatedAt: Double
    var windows: [SavedDisplayWindow]
}

struct LiveWindowCandidate: Equatable {
    var candidateId: Int
    var appId: String
    var title: String
    var windowNumber: Int64
    var frame: SnapbackRect
    var onTargetDisplay: Bool
}

struct WindowSnapbackMove: Equatable {
    var candidateId: Int
    var windowNumber: Int64
    var appId: String
    var targetFrame: SnapbackRect
    var wasZoomed: Bool
    var matchTier: Int
}

enum WindowSnapbackPlanner {
    static let maxWindowsPerDevice = 32
    static let minClampedWidth = 200.0
    static let minClampedHeight = 150.0
    static let requiredConsecutiveEmptySamples = 2

    private static let ignoredBundleIDs: Set<String> = [
        "com.apple.dock",
        "com.apple.windowmanager",
        "com.apple.controlcenter",
        "com.apple.notificationcenterui",
        "com.apple.spotlight",
        "com.apple.loginwindow",
        "com.apple.systemuiserver",
        "com.apple.screensaver.engine"
    ]

    static func normalizeAppId(_ raw: String) -> String {
        raw.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
    }

    static func normalizeTitle(_ raw: String) -> String {
        raw.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    static func isIgnoredSystemApp(bundleId: String, selfBundleId: String?) -> Bool {
        let normalized = normalizeAppId(bundleId)
        if normalized.isEmpty {
            return true
        }
        if let selfBundleId, !selfBundleId.isEmpty, normalized == normalizeAppId(selfBundleId) {
            return true
        }
        return ignoredBundleIDs.contains(normalized)
    }

    /// Converts an AppKit bottom-left-origin rect (such as `NSScreen.visibleFrame`)
    /// into Quartz top-left-origin global display coordinates.
    static func appKitToQuartzRect(_ appKitRect: SnapbackRect, mainDisplayHeight: Double) -> SnapbackRect {
        SnapbackRect(
            x: appKitRect.x,
            y: mainDisplayHeight - (appKitRect.y + appKitRect.height),
            width: appKitRect.width,
            height: appKitRect.height
        )
    }

    static func normalizeWindow(
        frame: SnapbackRect,
        workArea: SnapbackRect,
        appId: String,
        title: String,
        windowNumber: Int64,
        wasZoomed: Bool? = nil
    ) -> SavedDisplayWindow? {
        let normApp = normalizeAppId(appId)
        guard !normApp.isEmpty,
              workArea.width > 1.0, workArea.height > 1.0,
              frame.width >= 40.0, frame.height >= 40.0 else {
            return nil
        }

        let relX = (frame.x - workArea.x) / workArea.width
        let relY = (frame.y - workArea.y) / workArea.height
        let relW = frame.width / workArea.width
        let relH = frame.height / workArea.height
        let inferredZoomed = wasZoomed ?? (relW >= 0.98 && relH >= 0.98)

        return SavedDisplayWindow(
            appId: normApp,
            title: normalizeTitle(title),
            windowNumber: windowNumber,
            relX: relX,
            relY: relY,
            relW: relW,
            relH: relH,
            wasZoomed: inferredZoomed
        )
    }

    static func restoreFrame(saved: SavedDisplayWindow, workArea: SnapbackRect) -> SnapbackRect {
        guard workArea.width > 0.0, workArea.height > 0.0 else {
            return workArea
        }

        let minW = min(minClampedWidth, workArea.width)
        let minH = min(minClampedHeight, workArea.height)
        let desiredW = saved.wasZoomed ? workArea.width : (saved.relW * workArea.width).rounded()
        let desiredH = saved.wasZoomed ? workArea.height : (saved.relH * workArea.height).rounded()
        let clampedW = min(workArea.width, max(minW, desiredW))
        let clampedH = min(workArea.height, max(minH, desiredH))

        let desiredX = saved.wasZoomed ? workArea.x : (workArea.x + (saved.relX * workArea.width).rounded())
        let desiredY = saved.wasZoomed ? workArea.y : (workArea.y + (saved.relY * workArea.height).rounded())
        let maxOriginX = workArea.x + max(0.0, workArea.width - clampedW)
        let maxOriginY = workArea.y + max(0.0, workArea.height - clampedH)

        let clampedX = min(maxOriginX, max(workArea.x, desiredX))
        let clampedY = min(maxOriginY, max(workArea.y, desiredY))

        return SnapbackRect(x: clampedX, y: clampedY, width: clampedW, height: clampedH)
    }

    static func planRestore(
        savedWindows: [SavedDisplayWindow],
        candidates: [LiveWindowCandidate],
        targetWorkArea: SnapbackRect
    ) -> [WindowSnapbackMove] {
        guard !savedWindows.isEmpty, !candidates.isEmpty,
              targetWorkArea.width > 1.0, targetWorkArea.height > 1.0 else {
            return []
        }

        var usedSaved = Set<Int>()
        var usedCandidates = Set<Int>()
        var moves: [WindowSnapbackMove] = []

        func claim(savedIndex: Int, candidateIndex: Int, tier: Int) {
            usedSaved.insert(savedIndex)
            usedCandidates.insert(candidateIndex)
            let cand = candidates[candidateIndex]
            guard !cand.onTargetDisplay else { return }
            let saved = savedWindows[savedIndex]
            let targetFrame = restoreFrame(saved: saved, workArea: targetWorkArea)
            moves.append(
                WindowSnapbackMove(
                    candidateId: cand.candidateId,
                    windowNumber: cand.windowNumber,
                    appId: normalizeAppId(cand.appId),
                    targetFrame: targetFrame,
                    wasZoomed: saved.wasZoomed,
                    matchTier: tier
                )
            )
        }

        // Tier 1: exact runtime windowNumber + same appId
        for (sIdx, saved) in savedWindows.enumerated() where !usedSaved.contains(sIdx) {
            guard saved.windowNumber != 0 else { continue }
            let sApp = normalizeAppId(saved.appId)
            guard !sApp.isEmpty else { continue }
            if let cIdx = candidates.indices.first(where: { idx in
                !usedCandidates.contains(idx) &&
                candidates[idx].windowNumber == saved.windowNumber &&
                normalizeAppId(candidates[idx].appId) == sApp
            }) {
                claim(savedIndex: sIdx, candidateIndex: cIdx, tier: 1)
            }
        }

        // Tier 2: same appId + exact title
        for (sIdx, saved) in savedWindows.enumerated() where !usedSaved.contains(sIdx) {
            let sApp = normalizeAppId(saved.appId)
            let sTitle = normalizeTitle(saved.title)
            guard !sApp.isEmpty, !sTitle.isEmpty else { continue }
            if let cIdx = candidates.indices.first(where: { idx in
                !usedCandidates.contains(idx) &&
                normalizeAppId(candidates[idx].appId) == sApp &&
                normalizeTitle(candidates[idx].title) == sTitle
            }) {
                claim(savedIndex: sIdx, candidateIndex: cIdx, tier: 2)
            }
        }

        // Tier 3: same appId + prefix/substring title match
        for (sIdx, saved) in savedWindows.enumerated() where !usedSaved.contains(sIdx) {
            let sApp = normalizeAppId(saved.appId)
            let sTitle = normalizeTitle(saved.title)
            guard !sApp.isEmpty, !sTitle.isEmpty else { continue }
            let sLower = sTitle.lowercased()

            var bestIdx: Int?
            var bestScore = 0
            for cIdx in candidates.indices where !usedCandidates.contains(cIdx) {
                guard normalizeAppId(candidates[cIdx].appId) == sApp else { continue }
                let cTitle = normalizeTitle(candidates[cIdx].title)
                guard !cTitle.isEmpty else { continue }
                let cLower = cTitle.lowercased()

                let score: Int
                if cLower.hasPrefix(sLower) || sLower.hasPrefix(cLower) {
                    score = 1000 + min(cLower.count, sLower.count)
                } else if cLower.contains(sLower) || sLower.contains(cLower) {
                    score = 500 + min(cLower.count, sLower.count)
                } else {
                    score = 0
                }
                if score > bestScore {
                    bestScore = score
                    bestIdx = cIdx
                }
            }
            if let bestIdx {
                claim(savedIndex: sIdx, candidateIndex: bestIdx, tier: 3)
            }
        }

        // Tier 4: sole remaining unmatched window for the same appId in both snapshot and candidates
        var remainingSavedByApp: [String: [Int]] = [:]
        for (sIdx, saved) in savedWindows.enumerated() where !usedSaved.contains(sIdx) {
            let sApp = normalizeAppId(saved.appId)
            guard !sApp.isEmpty else { continue }
            remainingSavedByApp[sApp, default: []].append(sIdx)
        }
        var remainingCandsByApp: [String: [Int]] = [:]
        for cIdx in candidates.indices where !usedCandidates.contains(cIdx) {
            let cApp = normalizeAppId(candidates[cIdx].appId)
            guard !cApp.isEmpty else { continue }
            remainingCandsByApp[cApp, default: []].append(cIdx)
        }
        for appId in remainingSavedByApp.keys.sorted() {
            guard let sList = remainingSavedByApp[appId], sList.count == 1,
                  let cList = remainingCandsByApp[appId], cList.count == 1 else {
                continue
            }
            claim(savedIndex: sList[0], candidateIndex: cList[0], tier: 4)
        }

        return moves
    }
}

private struct WindowSnapbackDiskPayload: Codable {
    var version: Int = 1
    var devices: [String: WindowSnapbackSnapshot]
}

final class WindowSnapbackStore: @unchecked Sendable {
    private let storageURL: URL
    private let lock = NSLock()
    private var snapshots: [String: WindowSnapbackSnapshot] = [:]
    private var consecutiveEmptyCounts: [String: Int] = [:]

    static func defaultStorageURL() -> URL {
        let base = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first
            ?? URL(fileURLWithPath: NSTemporaryDirectory(), isDirectory: true)
        return base
            .appendingPathComponent("DeskMate", isDirectory: true)
            .appendingPathComponent("window-snapback-v1.json", isDirectory: false)
    }

    init(storageURL: URL = WindowSnapbackStore.defaultStorageURL()) {
        self.storageURL = storageURL
        loadLocked()
    }

    func snapshot(for deviceId: String) -> WindowSnapbackSnapshot? {
        let key = deviceId.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !key.isEmpty else { return nil }
        lock.lock()
        defer { lock.unlock() }
        return snapshots[key]
    }

    func resetEmptyConfirmation(for deviceId: String) {
        let key = deviceId.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !key.isEmpty else { return }
        lock.lock()
        consecutiveEmptyCounts[key] = 0
        lock.unlock()
    }

    /// Records a sampled list of windows for a device.
    /// - Parameters:
    ///   - displayOnlineAndActive: Must be `true` (virtual extended display online & active) to accept samples.
    ///   - allowEmptyClear: When `true` (periodic online sampling), two consecutive empty samples clear the stored snapshot.
    ///     When `false` (pre-destroy / disconnect / sleep final sample), empty samples never overwrite an existing snapshot.
    @discardableResult
    func recordSample(
        deviceId: String,
        windows: [SavedDisplayWindow],
        displayOnlineAndActive: Bool,
        allowEmptyClear: Bool = true,
        now: Double = Date().timeIntervalSince1970
    ) -> Bool {
        let key = deviceId.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !key.isEmpty, displayOnlineAndActive else { return false }

        lock.lock()
        defer { lock.unlock() }

        if !windows.isEmpty {
            consecutiveEmptyCounts[key] = 0
            let capped = Array(windows.prefix(WindowSnapbackPlanner.maxWindowsPerDevice))
            let next = WindowSnapbackSnapshot(deviceId: key, updatedAt: now, windows: capped)
            let changed = snapshots[key]?.windows != capped
            snapshots[key] = next
            if changed {
                saveLocked()
            }
            return true
        }

        // Empty sample: protect against accidental empty overwrite during teardown.
        guard allowEmptyClear else {
            return false
        }
        guard let existing = snapshots[key], !existing.windows.isEmpty else {
            consecutiveEmptyCounts[key] = 0
            return false
        }
        let nextEmptyCount = (consecutiveEmptyCounts[key] ?? 0) + 1
        consecutiveEmptyCounts[key] = nextEmptyCount
        if nextEmptyCount >= WindowSnapbackPlanner.requiredConsecutiveEmptySamples {
            snapshots.removeValue(forKey: key)
            consecutiveEmptyCounts[key] = 0
            saveLocked()
            return true
        }
        return false
    }

    private func loadLocked() {
        guard let data = try? Data(contentsOf: storageURL),
              let payload = try? JSONDecoder().decode(WindowSnapbackDiskPayload.self, from: data) else {
            snapshots = [:]
            return
        }
        var cleaned: [String: WindowSnapbackSnapshot] = [:]
        for (key, snap) in payload.devices where !key.isEmpty && !snap.windows.isEmpty {
            var copy = snap
            copy.deviceId = key
            copy.windows = Array(snap.windows.prefix(WindowSnapbackPlanner.maxWindowsPerDevice))
            cleaned[key] = copy
        }
        snapshots = cleaned
    }

    private func saveLocked() {
        let dir = storageURL.deletingLastPathComponent()
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        let payload = WindowSnapbackDiskPayload(version: 1, devices: snapshots)
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        guard let data = try? encoder.encode(payload) else { return }
        try? data.write(to: storageURL, options: .atomic)
    }
}
