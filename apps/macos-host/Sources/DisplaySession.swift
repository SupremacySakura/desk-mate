import AppKit
import CoreGraphics
import Foundation

enum DisplayPosition: String, CaseIterable, Identifiable, Codable {
    case right
    case left
    case top
    case bottom

    var id: String { rawValue }

    var label: String {
        switch self {
        case .right: return "主屏右侧"
        case .left: return "主屏左侧"
        case .top: return "主屏上方"
        case .bottom: return "主屏下方"
        }
    }

    var shortLabel: String {
        switch self {
        case .right: return "右侧"
        case .left: return "左侧"
        case .top: return "上方"
        case .bottom: return "下方"
        }
    }
}

enum DisplayScalePreset: String, CaseIterable, Identifiable, Codable {
    case largerText
    case standard
    case moreSpace

    var id: String { rawValue }

    var label: String {
        switch self {
        case .largerText: return "较大文字"
        case .standard: return "默认"
        case .moreSpace: return "更多空间"
        }
    }

    var shortLabel: String {
        switch self {
        case .largerText: return "大字"
        case .standard: return "默认"
        case .moreSpace: return "紧凑"
        }
    }

    var logicalFactor: Double {
        switch self {
        case .largerText: return 0.8
        case .standard: return 1.0
        case .moreSpace: return 1.2
        }
    }
}

struct PhysicalDisplayChoice: Identifiable, Equatable {
    let id: UInt32
    let name: String
    let isPrimary: Bool
    let pixelWidth: Int
    let pixelHeight: Int
}

struct DisplayInfo {
    let displayID: UInt32
    let pointWidth: Int
    let pointHeight: Int
    let pixelWidth: Int
    let pixelHeight: Int
    let refreshRate: Double
    let createdByUs: Bool

    var summary: String {
        String(
            format: "%zux%zu pt / %zux%zu px @ %.2f Hz",
            pointWidth, pointHeight, pixelWidth, pixelHeight, refreshRate
        )
    }
}

enum DisplaySessionError: Error, CustomStringConvertible {
    case unavailable(String)
    case notExtended(String)

    var description: String {
        switch self {
        case .unavailable(let message): return message
        case .notExtended(let message): return message
        }
    }
}

enum DisplayInventory {
    private static func screenNamesByDisplayID() -> [UInt32: String] {
        Dictionary(
            uniqueKeysWithValues: NSScreen.screens.compactMap { screen in
                guard let num = screen.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber else {
                    return nil
                }
                return (num.uint32Value, screen.localizedName)
            }
        )
    }

    static func onlineDisplayIDs() -> [UInt32] {
        var count: UInt32 = 0
        guard CGGetOnlineDisplayList(0, nil, &count) == .success, count > 0 else {
            return []
        }
        var ids = [UInt32](repeating: 0, count: Int(count))
        guard CGGetOnlineDisplayList(count, &ids, &count) == .success else {
            return []
        }
        return Array(ids.prefix(Int(count)))
    }

    static func isOnline(_ displayID: UInt32) -> Bool {
        onlineDisplayIDs().contains(displayID)
    }

    static func info(for displayID: UInt32) -> DisplayInfo? {
        guard isOnline(displayID), let mode = CGDisplayCopyDisplayMode(displayID) else {
            return nil
        }
        return DisplayInfo(
            displayID: displayID,
            pointWidth: mode.width,
            pointHeight: mode.height,
            pixelWidth: mode.pixelWidth,
            pixelHeight: mode.pixelHeight,
            refreshRate: mode.refreshRate,
            createdByUs: false
        )
    }

    static func describeAll() -> [String] {
        onlineDisplayIDs().map { id in
            guard let mode = CGDisplayCopyDisplayMode(id) else {
                return "- id \(id): mode unavailable"
            }
            return String(
                format: "- id %u: %zux%zu pt / %zux%zu px @ %.2f Hz, main %@, mirror %@",
                id,
                mode.width,
                mode.height,
                mode.pixelWidth,
                mode.pixelHeight,
                mode.refreshRate,
                CGDisplayIsMain(id) != 0 ? "true" : "false",
                (CGDisplayIsInMirrorSet(id) != 0 ||
                    CGDisplayMirrorsDisplay(id) != kCGNullDirectDisplay) ? "true" : "false"
            )
        }
    }

    static func stableAnchorKey(for displayID: UInt32, isPrimary: Bool) -> String {
        if isPrimary { return "primary" }
        let vendor = CGDisplayVendorNumber(displayID)
        let model = CGDisplayModelNumber(displayID)
        let serial = CGDisplaySerialNumber(displayID)
        if vendor != 0 || model != 0 || serial != 0 {
            return "cg:\(vendor):\(model):\(serial)"
        }
        return "cg:id:\(displayID)"
    }

    static func snapshotTopologyDisplays(
        sessions: [ActiveDisplaySessionState]
    ) -> [TopologyDisplayItem] {
        let mainID = CGMainDisplayID()
        let activeIDs = onlineDisplayIDs().filter { id in
            CGDisplayIsActive(id) != 0 &&
            CGDisplayIsInMirrorSet(id) == 0 &&
            CGDisplayMirrorsDisplay(id) == kCGNullDirectDisplay
        }
        let sessionsByDisplayID: [UInt32: ActiveDisplaySessionState] = Dictionary(
            sessions.compactMap { s -> (UInt32, ActiveDisplaySessionState)? in
                guard s.workMode != 3, let did = s.displayID, did != mainID else { return nil }
                return (did, s)
            },
            uniquingKeysWith: { first, _ in first }
        )
        var mirroredByDisplayID: [UInt32: [String]] = [:]
        for s in sessions where s.workMode == 3 {
            let targetID = s.displayID ?? s.mirrorSourceDisplayID ?? mainID
            mirroredByDisplayID[targetID, default: []].append(s.deviceName)
        }
        let screenNamesByID = screenNamesByDisplayID()

        var rawItems: [TopologyDisplayItem] = []
        for id in activeIDs {
            let bounds = CGDisplayBounds(id)
            guard bounds.width > 0, bounds.height > 0 else { continue }
            let mode = CGDisplayCopyDisplayMode(id)
            let isPrimary = (id == mainID) || (CGDisplayIsMain(id) != 0)
            let matched = isPrimary ? nil : sessionsByDisplayID[id]
            let isDeskMate = (matched != nil)
            let fallbackName = isPrimary ? "Mac 主屏" : (screenNamesByID[id] ?? "显示器 \(id)")
            let title = matched?.deviceName ?? fallbackName
            let isVirtualFlag = isDeskMate || (CGDisplayVendorNumber(id) == 0x0D53)

            rawItems.append(TopologyDisplayItem(
                id: id,
                indexNumber: 1,
                name: title,
                x: Double(bounds.origin.x),
                y: Double(bounds.origin.y),
                width: Double(bounds.width),
                height: Double(bounds.height),
                pixelWidth: mode?.pixelWidth ?? Int(bounds.width),
                pixelHeight: mode?.pixelHeight ?? Int(bounds.height),
                refreshHz: mode?.refreshRate ?? 60.0,
                isPrimary: isPrimary,
                isVirtual: isVirtualFlag,
                isDeskMateVirtual: isDeskMate,
                isGhostPreview: false,
                linkID: matched?.linkID,
                streaming: matched?.streaming ?? false,
                liveFps: matched?.liveFps ?? 0,
                mirroredByNames: mirroredByDisplayID[id] ?? [],
                anchorKey: stableAnchorKey(for: id, isPrimary: isPrimary)
            ))
        }

        // Deterministic numbering: primary = 1, others grouped into fixed-anchor
        // columns left-to-right then ordered top-to-bottom.
        let sorted = DisplayTopologySolver.sortDisplaysForNumbering(rawItems)
        return sorted.enumerated().map { idx, item in
            var copy = item
            copy.indexNumber = idx + 1
            return copy
        }
    }

    @discardableResult
    static func applyDisplayLayout(_ origins: [(displayID: UInt32, origin: CGPoint)]) -> Bool {
        guard !origins.isEmpty else { return false }
        var config: CGDisplayConfigRef?
        guard CGBeginDisplayConfiguration(&config) == .success, let config else {
            return false
        }
        for item in origins {
            let err = CGConfigureDisplayOrigin(
                config,
                item.displayID,
                Int32(item.origin.x.rounded()),
                Int32(item.origin.y.rounded())
            )
            if err != .success {
                CGCancelDisplayConfiguration(config)
                return false
            }
        }
        return CGCompleteDisplayConfiguration(config, .forSession) == .success
    }

    static func physicalDisplays(excluding excludedIDs: Set<UInt32> = []) -> [PhysicalDisplayChoice] {
        let mainID = CGMainDisplayID()
        let screenNamesByID = screenNamesByDisplayID()
        var result: [PhysicalDisplayChoice] = []
        for id in onlineDisplayIDs() {
            if excludedIDs.contains(id) { continue }
            if CGDisplayVendorNumber(id) == 0x0D53 { continue }
            guard CGDisplayIsActive(id) != 0 else { continue }
            let mode = CGDisplayCopyDisplayMode(id)
            let isPrimary = (id == mainID) || (CGDisplayIsMain(id) != 0)
            let name = screenNamesByID[id] ?? (isPrimary ? "Mac 主屏" : "显示器 \(id)")
            result.append(PhysicalDisplayChoice(
                id: id,
                name: name,
                isPrimary: isPrimary,
                pixelWidth: mode?.pixelWidth ?? Int(CGDisplayBounds(id).width),
                pixelHeight: mode?.pixelHeight ?? Int(CGDisplayBounds(id).height)
            ))
        }
        return result.sorted { lhs, rhs in
            if lhs.isPrimary != rhs.isPrimary { return lhs.isPrimary }
            return lhs.id < rhs.id
        }
    }
}

final class DisplaySession {
    private(set) var info: DisplayInfo
    let targetPixelWidth: Int
    let targetPixelHeight: Int
    let targetRefreshRate: Double
    let isHiDPICapable: Bool
    private(set) var currentScalePreset: DisplayScalePreset = .standard
    private let virtualSession: DMVirtualDisplaySession?

    private init(
        info: DisplayInfo,
        virtualSession: DMVirtualDisplaySession?,
        targetPixelWidth: Int? = nil,
        targetPixelHeight: Int? = nil,
        targetRefreshRate: Double? = nil,
        isHiDPICapable: Bool = false
    ) {
        self.info = info
        self.virtualSession = virtualSession
        self.targetPixelWidth = targetPixelWidth ?? info.pixelWidth
        self.targetPixelHeight = targetPixelHeight ?? info.pixelHeight
        self.targetRefreshRate = targetRefreshRate ?? info.refreshRate
        self.isHiDPICapable = isHiDPICapable
    }

    func matches(pixelWidth: Int, pixelHeight: Int, refreshRate: Double) -> Bool {
        guard info.createdByUs,
              targetPixelWidth == pixelWidth,
              targetPixelHeight == pixelHeight else {
            return false
        }
        if abs(targetRefreshRate - refreshRate) <= 0.02 {
            return true
        }
        return info.refreshRate > 0 && abs(info.refreshRate - refreshRate) <= 0.5
    }

    deinit {
        destroy()
    }

    static func mirrorOutputSize(
        sourceWidth: Int,
        sourceHeight: Int,
        maxWidth: Int,
        maxHeight: Int
    ) -> (width: Int, height: Int) {
        let srcW = max(1, sourceWidth)
        let srcH = max(1, sourceHeight)
        let capW = max(320, maxWidth)
        let capH = max(240, maxHeight)
        let scale = min(1.0, Double(capW) / Double(srcW), Double(capH) / Double(srcH))
        let rawW = Int(floor(Double(srcW) * scale)) & ~1
        let rawH = Int(floor(Double(srcH) * scale)) & ~1
        let isPortrait = srcH > srcW
        let minW = isPortrait ? 480 : 640
        let minH = isPortrait ? 640 : 480
        return (max(minW, min(capW & ~1, rawW)), max(minH, min(capH & ~1, rawH)))
    }

    static func logicalDimensions(
        pixelWidth: Int,
        pixelHeight: Int,
        preset: DisplayScalePreset
    ) -> (logicalWidth: Int, logicalHeight: Int, isHiDPI: Bool) {
        let isPortrait = pixelHeight > pixelWidth
        let useHiDPI = (pixelWidth % 2 == 0) && (pixelHeight % 2 == 0) && max(pixelWidth, pixelHeight) >= 1600
        let minLogicalWidth = isPortrait ? 480 : 640
        let minLogicalHeight = isPortrait ? 640 : 480
        guard useHiDPI else {
            return (max(minLogicalWidth, pixelWidth), max(minLogicalHeight, pixelHeight), false)
        }
        let baseW = max(minLogicalWidth, pixelWidth / 2)
        let baseH = max(minLogicalHeight, pixelHeight / 2)
        switch preset {
        case .standard:
            return (baseW, baseH, true)
        case .largerText:
            let w = max(minLogicalWidth, Int(floor(Double(baseW) * 0.8)) & ~1)
            let h = max(minLogicalHeight, Int(floor(Double(baseH) * 0.8)) & ~1)
            return (w, h, true)
        case .moreSpace:
            let w = max(baseW, Int(floor(Double(baseW) * 1.2)) & ~1)
            let h = max(baseH, Int(floor(Double(baseH) * 1.2)) & ~1)
            return (w, h, true)
        }
    }

    static func attachMirror(displayID: UInt32) throws -> DisplaySession {
        guard let info = DisplayInventory.info(for: displayID) else {
            throw DisplaySessionError.unavailable("mirror display \(displayID) is not online")
        }
        return DisplaySession(info: info, virtualSession: nil)
    }

    static func attach(displayID: UInt32) throws -> DisplaySession {
        guard let info = DisplayInventory.info(for: displayID) else {
            throw DisplaySessionError.unavailable(
                "display \(displayID) is not online; create a virtual screen first (BetterDisplay id 41 by default)"
            )
        }
        guard CGDisplayIsMain(displayID) == 0 else {
            throw DisplaySessionError.notExtended(
                "display \(displayID) is the main display; an Extended Display is required"
            )
        }
        guard CGDisplayIsInMirrorSet(displayID) == 0,
              CGDisplayMirrorsDisplay(displayID) == kCGNullDirectDisplay else {
            throw DisplaySessionError.notExtended(
                "display \(displayID) is mirroring another display; an Extended Display is required"
            )
        }
        return DisplaySession(info: info, virtualSession: nil)
    }

    static func create(
        logicalWidth: Int,
        logicalHeight: Int,
        scale: Int,
        refreshRate: Double,
        position: DisplayPosition = .right,
        savedPlacement: SavedDisplayPlacement? = nil,
        displayName: String = "DeskMate Extended Display",
        serialNum: UInt32 = 0x0001,
        arrange: Bool = true
    ) throws -> DisplaySession {
        let result = DMVirtualDisplaySession.create(
            withLogicalWidth: UInt32(logicalWidth),
            logicalHeight: UInt32(logicalHeight),
            scale: UInt32(scale),
            refreshRate: refreshRate,
            name: displayName,
            serialNum: serialNum
        )
        guard (result["ok"] as? Bool) == true,
              let session = result["session"] as? DMVirtualDisplaySession,
              let displayNumber = result["displayID"] as? NSNumber else {
            throw DisplaySessionError.unavailable(
                result["error"] as? String ?? "CGVirtualDisplay creation failed"
            )
        }
        let applied = session.applyAndSelectHiDPIMode()
        guard (applied["ok"] as? Bool) == true else {
            let message = applied["error"] as? String ?? "mode selection failed"
            _ = session.destroyAndWait()
            throw DisplaySessionError.unavailable(
                "\(message). Failed to apply HiDPI mode on CGVirtualDisplay."
            )
        }
        let displayID = displayNumber.uint32Value
        guard let info = DisplayInventory.info(for: displayID) else {
            _ = session.destroyAndWait()
            throw DisplaySessionError.unavailable("created display \(displayID) is not online")
        }
        let created = DisplaySession(
            info: DisplayInfo(
                displayID: info.displayID,
                pointWidth: info.pointWidth,
                pointHeight: info.pointHeight,
                pixelWidth: info.pixelWidth,
                pixelHeight: info.pixelHeight,
                refreshRate: info.refreshRate,
                createdByUs: true
            ),
            virtualSession: session,
            targetPixelWidth: logicalWidth * scale,
            targetPixelHeight: logicalHeight * scale,
            targetRefreshRate: refreshRate,
            isHiDPICapable: scale == 2
        )
        if arrange {
            _ = Self.arrangeDisplays([(session: created, position: position, savedPlacement: savedPlacement)])
        }
        return created
    }

    @discardableResult
    func applyScalePreset(_ preset: DisplayScalePreset) -> Bool {
        guard isHiDPICapable, let virtualSession else { return false }
        let dims = Self.logicalDimensions(
            pixelWidth: targetPixelWidth,
            pixelHeight: targetPixelHeight,
            preset: preset
        )
        guard dims.isHiDPI else { return false }
        let result = virtualSession.selectHiDPIMode(
            withLogicalWidth: UInt32(dims.logicalWidth),
            logicalHeight: UInt32(dims.logicalHeight),
            refreshRate: info.refreshRate
        )
        guard (result["ok"] as? Bool) == true,
              let updated = DisplayInventory.info(for: info.displayID) else {
            return false
        }
        info = DisplayInfo(
            displayID: updated.displayID,
            pointWidth: updated.pointWidth,
            pointHeight: updated.pointHeight,
            pixelWidth: updated.pixelWidth,
            pixelHeight: updated.pixelHeight,
            refreshRate: updated.refreshRate,
            createdByUs: true
        )
        currentScalePreset = preset
        return true
    }

    static func createMatchingDevice(
        pixelWidth: Int,
        pixelHeight: Int,
        refreshRate: Double,
        position: DisplayPosition,
        savedPlacement: SavedDisplayPlacement? = nil,
        scalePreset: DisplayScalePreset = .standard,
        displayName: String = "DeskMate Extended Display",
        serialNum: UInt32 = 0x0001,
        arrange: Bool = true
    ) throws -> DisplaySession {
        let base = logicalDimensions(pixelWidth: pixelWidth, pixelHeight: pixelHeight, preset: .standard)
        let scale = base.isHiDPI ? 2 : 1
        do {
            let created = try create(
                logicalWidth: base.logicalWidth,
                logicalHeight: base.logicalHeight,
                scale: scale,
                refreshRate: refreshRate,
                position: position,
                savedPlacement: savedPlacement,
                displayName: displayName,
                serialNum: serialNum,
                arrange: arrange
            )
            if scale == 2 && scalePreset != .standard {
                _ = created.applyScalePreset(scalePreset)
            }
            return created
        } catch {
            if scale == 2 {
                // Graceful fallback to 1x if this macOS build cannot publish 2x for an unusual size.
                return try create(
                    logicalWidth: pixelWidth,
                    logicalHeight: pixelHeight,
                    scale: 1,
                    refreshRate: refreshRate,
                    position: position,
                    savedPlacement: savedPlacement,
                    displayName: displayName,
                    serialNum: serialNum,
                    arrange: arrange
                )
            }
            throw error
        }
    }

    static func stableSerialNumber(for deviceID: String, avoiding existing: Set<UInt32>) -> UInt32 {
        var hash: UInt32 = 2166136261
        for byte in deviceID.utf8 {
            hash ^= UInt32(byte)
            hash &*= 16777619
        }
        var candidate = hash == 0 ? 1 : hash
        while existing.contains(candidate) || candidate == 0 {
            candidate &+= 1
        }
        return candidate
    }

    @discardableResult
    static func arrangeDisplays(
        _ entries: [(session: DisplaySession, position: DisplayPosition, savedPlacement: SavedDisplayPlacement?)]
    ) -> [UInt32: CGPoint] {
        let mainID = CGMainDisplayID()
        let mainBounds = CGDisplayBounds(mainID)
        guard !entries.isEmpty, mainBounds.width > 0, mainBounds.height > 0 else { return [:] }

        let managedIDs = Set(entries.map { $0.session.info.displayID })
        var fixedDisplays: [TopologyDisplayItem] = []
        for id in DisplayInventory.onlineDisplayIDs() where !managedIDs.contains(id) {
            guard CGDisplayIsActive(id) != 0,
                  CGDisplayIsInMirrorSet(id) == 0,
                  CGDisplayMirrorsDisplay(id) == kCGNullDirectDisplay else { continue }
            let b = CGDisplayBounds(id)
            guard b.width > 0, b.height > 0 else { continue }
            let isPrimary = (id == mainID) || (CGDisplayIsMain(id) != 0)
            fixedDisplays.append(TopologyDisplayItem(
                id: id,
                indexNumber: fixedDisplays.count + 1,
                name: isPrimary ? "primary" : "display-\(id)",
                x: Double(b.origin.x),
                y: Double(b.origin.y),
                width: Double(b.width),
                height: Double(b.height),
                pixelWidth: Int(b.width.rounded()),
                pixelHeight: Int(b.height.rounded()),
                refreshHz: 60.0,
                isPrimary: isPrimary,
                isVirtual: CGDisplayVendorNumber(id) == 0x0D53,
                isDeskMateVirtual: false,
                anchorKey: DisplayInventory.stableAnchorKey(for: id, isPrimary: isPrimary)
            ))
        }
        guard !fixedDisplays.isEmpty else { return [:] }

        let requests: [DisplayTopologySolver.VirtualPlacementRequest] = entries.compactMap { entry in
            let did = entry.session.info.displayID
            let b = CGDisplayBounds(did)
            guard b.width > 0, b.height > 0 else { return nil }
            return DisplayTopologySolver.VirtualPlacementRequest(
                id: did,
                width: Double(b.width),
                height: Double(b.height),
                savedPlacement: entry.savedPlacement,
                fallbackPosition: entry.position
            )
        }
        guard !requests.isEmpty else { return [:] }

        let resolved = DisplayTopologySolver.resolveVirtualPlacements(
            fixedDisplays: fixedDisplays,
            requests: requests
        )
        guard !resolved.isEmpty else { return [:] }

        var applied: [UInt32: CGPoint] = [:]
        var config: CGDisplayConfigRef?
        guard CGBeginDisplayConfiguration(&config) == .success, let config else { return [:] }
        for item in resolved where item.id != mainID {
            let rounded = CGPoint(x: item.origin.x.rounded(), y: item.origin.y.rounded())
            let err = CGConfigureDisplayOrigin(
                config,
                item.id,
                Int32(rounded.x),
                Int32(rounded.y)
            )
            if err != .success {
                CGCancelDisplayConfiguration(config)
                return [:]
            }
            applied[item.id] = rounded
        }
        guard CGCompleteDisplayConfiguration(config, .forSession) == .success else {
            return [:]
        }
        return applied
    }

    func applyPosition(_ position: DisplayPosition) {
        let mainID = CGMainDisplayID()
        guard info.displayID != mainID else { return }
        let mainBounds = CGDisplayBounds(mainID)
        let extBounds = CGDisplayBounds(info.displayID)
        guard extBounds.width > 0, extBounds.height > 0 else { return }

        let originX: CGFloat
        let originY: CGFloat
        switch position {
        case .right:
            originX = mainBounds.maxX
            originY = mainBounds.origin.y + (mainBounds.height - extBounds.height) / 2.0
        case .left:
            originX = mainBounds.minX - extBounds.width
            originY = mainBounds.origin.y + (mainBounds.height - extBounds.height) / 2.0
        case .top:
            originX = mainBounds.origin.x + (mainBounds.width - extBounds.width) / 2.0
            originY = mainBounds.minY - extBounds.height
        case .bottom:
            originX = mainBounds.origin.x + (mainBounds.width - extBounds.width) / 2.0
            originY = mainBounds.maxY
        }

        var config: CGDisplayConfigRef?
        guard CGBeginDisplayConfiguration(&config) == .success, let config else { return }
        let err = CGConfigureDisplayOrigin(
            config,
            info.displayID,
            Int32(originX.rounded()),
            Int32(originY.rounded())
        )
        if err == .success {
            _ = CGCompleteDisplayConfiguration(config, .forSession)
        } else {
            CGCancelDisplayConfiguration(config)
        }
    }

    /// Returns the display bounds in global CoreGraphics coordinates, used to map
    /// normalized input back onto the correct screen.
    func bounds() -> CGRect {
        CGDisplayBounds(info.displayID)
    }

    func destroy() {
        guard let virtualSession else { return }
        _ = virtualSession.destroyAndWait()
    }
}

/// Serializes virtual display creation, destruction, and CoreGraphics origin arrangement
/// so concurrent device connections never race SkyLight display transactions.
final class DisplayConfigCoordinator {
    static let shared = DisplayConfigCoordinator()
    private let queue = DispatchQueue(label: "dev.deskmate.host.display-config")

    func run<T>(_ operation: @escaping () throws -> T) async throws -> T {
        try await withCheckedThrowingContinuation { continuation in
            queue.async {
                do {
                    continuation.resume(returning: try operation())
                } catch {
                    continuation.resume(throwing: error)
                }
            }
        }
    }

    func run(_ operation: @escaping () -> Void) async {
        await withCheckedContinuation { continuation in
            queue.async {
                operation()
                continuation.resume()
            }
        }
    }
}
