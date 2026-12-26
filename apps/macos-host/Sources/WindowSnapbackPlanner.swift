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
        let utf8 = Array(raw.utf8)
        guard !utf8.isEmpty else { return "" }
        return utf8.withUnsafeBufferPointer { src in
            var out = [UInt8](repeating: 0, count: utf8.count)
            let needed = out.withUnsafeMutableBufferPointer { dst in
                dm_snapback_normalize_app_id(src.baseAddress, src.count, dst.baseAddress, dst.count)
            }
            if needed == 0 { return "" }
            if needed <= out.count {
                return String(decoding: out.prefix(needed), as: UTF8.self)
            }
            var larger = [UInt8](repeating: 0, count: needed)
            let written = larger.withUnsafeMutableBufferPointer { dst in
                dm_snapback_normalize_app_id(src.baseAddress, src.count, dst.baseAddress, dst.count)
            }
            return String(decoding: larger.prefix(min(written, larger.count)), as: UTF8.self)
        }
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
        guard !normApp.isEmpty else {
            return nil
        }

        let cFrame = DmSnapbackRect(x: frame.x, y: frame.y, width: frame.width, height: frame.height)
        let cWork = DmSnapbackRect(x: workArea.x, y: workArea.y, width: workArea.width, height: workArea.height)
        var relX = 0.0
        var relY = 0.0
        var relW = 0.0
        var relH = 0.0
        var outZoomed: UInt8 = 0
        let ok = dm_snapback_normalize_window(
            cFrame,
            cWork,
            40.0,
            wasZoomed == nil ? 1 : 0,
            &relX,
            &relY,
            &relW,
            &relH,
            &outZoomed
        )
        guard ok != 0 else {
            return nil
        }

        return SavedDisplayWindow(
            appId: normApp,
            title: normalizeTitle(title),
            windowNumber: windowNumber,
            relX: relX,
            relY: relY,
            relW: relW,
            relH: relH,
            wasZoomed: wasZoomed ?? (outZoomed != 0)
        )
    }

    static func restoreFrame(saved: SavedDisplayWindow, workArea: SnapbackRect) -> SnapbackRect {
        let cWork = DmSnapbackRect(x: workArea.x, y: workArea.y, width: workArea.width, height: workArea.height)
        let result = dm_snapback_restore_rect(
            saved.relX,
            saved.relY,
            saved.relW,
            saved.relH,
            saved.wasZoomed ? 1 : 0,
            1,
            cWork
        )
        return SnapbackRect(x: result.x, y: result.y, width: result.width, height: result.height)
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

        var pinnedBuffers: [UnsafeMutableBufferPointer<UInt8>] = []
        defer {
            for buf in pinnedBuffers {
                buf.deallocate()
            }
        }

        func pinUTF8(_ s: String) -> (UnsafePointer<UInt8>?, Int) {
            let bytes = Array(s.utf8)
            guard !bytes.isEmpty else { return (nil, 0) }
            let buf = UnsafeMutableBufferPointer<UInt8>.allocate(capacity: bytes.count)
            _ = buf.initialize(from: bytes)
            pinnedBuffers.append(buf)
            return (UnsafePointer(buf.baseAddress), bytes.count)
        }

        let cSaved: [DmSavedWindow] = savedWindows.map { saved in
            let app = pinUTF8(saved.appId)
            let title = pinUTF8(saved.title)
            return DmSavedWindow(
                app_id_ptr: app.0,
                app_id_len: app.1,
                title_ptr: title.0,
                title_len: title.1,
                window_handle: UInt64(bitPattern: saved.windowNumber),
                rel_x: saved.relX,
                rel_y: saved.relY,
                rel_w: saved.relW,
                rel_h: saved.relH,
                was_zoomed: saved.wasZoomed ? 1 : 0
            )
        }

        let cCandidates: [DmLiveWindow] = candidates.enumerated().map { idx, cand in
            let app = pinUTF8(cand.appId)
            let title = pinUTF8(cand.title)
            return DmLiveWindow(
                candidate_id: UInt64(idx),
                window_handle: UInt64(bitPattern: cand.windowNumber),
                app_id_ptr: app.0,
                app_id_len: app.1,
                title_ptr: title.0,
                title_len: title.1,
                on_target_display: cand.onTargetDisplay ? 1 : 0
            )
        }

        let cWork = DmSnapbackRect(
            x: targetWorkArea.x,
            y: targetWorkArea.y,
            width: targetWorkArea.width,
            height: targetWorkArea.height
        )

        var outMoves = [DmSnapbackMove](
            repeating: DmSnapbackMove(
                candidate_index: 0,
                match_tier: 0,
                candidate_id: 0,
                window_handle: 0,
                target_frame: DmSnapbackRect(x: 0, y: 0, width: 0, height: 0),
                was_zoomed: 0
            ),
            count: candidates.count
        )

        let moveCount = cSaved.withUnsafeBufferPointer { savedBuf in
            cCandidates.withUnsafeBufferPointer { candBuf in
                outMoves.withUnsafeMutableBufferPointer { outBuf in
                    dm_snapback_plan_moves(
                        savedBuf.baseAddress,
                        savedBuf.count,
                        candBuf.baseAddress,
                        candBuf.count,
                        cWork,
                        1,
                        outBuf.baseAddress,
                        outBuf.count
                    )
                }
            }
        }

        let count = min(moveCount, outMoves.count)
        var moves: [WindowSnapbackMove] = []
        moves.reserveCapacity(count)
        for i in 0..<count {
            let m = outMoves[i]
            let idx = Int(m.candidate_index)
            guard idx >= 0 && idx < candidates.count else { continue }
            let cand = candidates[idx]
            moves.append(
                WindowSnapbackMove(
                    candidateId: cand.candidateId,
                    windowNumber: cand.windowNumber,
                    appId: normalizeAppId(cand.appId),
                    targetFrame: SnapbackRect(
                        x: m.target_frame.x,
                        y: m.target_frame.y,
                        width: m.target_frame.width,
                        height: m.target_frame.height
                    ),
                    wasZoomed: m.was_zoomed != 0,
                    matchTier: Int(m.match_tier)
                )
            )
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
        guard !key.isEmpty else { return false }

        lock.lock()
        defer { lock.unlock() }

        let hasExisting = snapshots[key].map { !$0.windows.isEmpty } ?? false
        var consecutiveEmpty = UInt32(max(0, consecutiveEmptyCounts[key] ?? 0))
        let action = dm_snapback_next_empty_action(
            hasExisting ? 1 : 0,
            windows.isEmpty ? 1 : 0,
            displayOnlineAndActive ? 1 : 0,
            allowEmptyClear ? 1 : 0,
            &consecutiveEmpty
        )
        consecutiveEmptyCounts[key] = Int(consecutiveEmpty)

        switch action {
        case DM_SNAPBACK_ACTION_STORE_NON_EMPTY:
            let capped = Array(windows.prefix(WindowSnapbackPlanner.maxWindowsPerDevice))
            let next = WindowSnapbackSnapshot(deviceId: key, updatedAt: now, windows: capped)
            let changed = snapshots[key]?.windows != capped
            snapshots[key] = next
            if changed {
                saveLocked()
            }
            return true
        case DM_SNAPBACK_ACTION_CLEAR_SNAPSHOT:
            snapshots.removeValue(forKey: key)
            saveLocked()
            return true
        default:
            return false
        }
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
