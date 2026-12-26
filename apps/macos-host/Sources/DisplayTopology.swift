import AppKit
import CoreGraphics
import SwiftUI

struct TopologyDisplayItem: Identifiable, Equatable {
    let id: UInt32
    var indexNumber: Int
    var name: String
    var x: Double
    var y: Double
    var width: Double
    var height: Double
    var pixelWidth: Int
    var pixelHeight: Int
    var refreshHz: Double
    var isPrimary: Bool
    var isVirtual: Bool
    var isDeskMateVirtual: Bool
    var isGhostPreview: Bool = false
    var linkID: UInt64? = nil
    var streaming: Bool = false
    var liveFps: Int = 0
    var mirroredByNames: [String] = []
    var anchorKey: String = ""

    var midX: Double { x + width * 0.5 }
    var midY: Double { y + height * 0.5 }
    var maxX: Double { x + width }
    var maxY: Double { y + height }

    var resolutionLabel: String {
        if pixelWidth > 0 && pixelHeight > 0 {
            let hz = Int(refreshHz.rounded())
            return hz > 0 ? "\(pixelWidth)×\(pixelHeight) @ \(hz)Hz" : "\(pixelWidth)×\(pixelHeight)"
        }
        return "\(Int(width.rounded()))×\(Int(height.rounded()))"
    }
}

struct TopologyGuideLine: Equatable {
    let isHorizontal: Bool
    let pos: Double
    let start: Double
    let end: Double
}

struct TopologySnapResult: Equatable {
    var items: [TopologyDisplayItem]
    var guides: [TopologyGuideLine]
    var isSwap: Bool
}

struct TopologyViewport: Equatable {
    let scale: Double
    let originX: Double
    let originY: Double
    let offsetX: Double
    let offsetY: Double

    func desktopToCanvas(x: Double, y: Double) -> CGPoint {
        CGPoint(
            x: offsetX + (x - originX) * scale,
            y: offsetY + (y - originY) * scale
        )
    }

    func desktopRectToCanvas(x: Double, y: Double, width: Double, height: Double) -> CGRect {
        let pt = desktopToCanvas(x: x, y: y)
        return CGRect(x: pt.x, y: pt.y, width: width * scale, height: height * scale)
    }

    func canvasToDesktop(x: Double, y: Double) -> CGPoint {
        let safeScale = max(scale, 1e-6)
        return CGPoint(
            x: originX + (x - offsetX) / safeScale,
            y: originY + (y - offsetY) / safeScale
        )
    }
}

enum DisplayTopologySolver {
    static let ghostDisplayID: UInt32 = DM_TOPO_GHOST_DISPLAY_ID

    /// Strictly transitive, permutation-invariant display ordering for deterministic numbering:
    /// 1. Primary display(s) first (tie-broken by `(x, y, id)`).
    /// 2. Non-primary displays first sorted by strict total order `(x, y, id)`.
    /// 3. Assigned deterministic left-to-right column buckets using each bucket's
    ///    leftmost `x` as a fixed anchor (starting a new column when `x - anchorX > columnTolerance`).
    /// 4. Final strict total order: `(columnBucket, y, x, id)`.
    static func sortDisplaysForNumbering(
        _ displays: [TopologyDisplayItem],
        columnTolerance: Double = 8.0
    ) -> [TopologyDisplayItem] {
        let primaries = displays
            .filter { $0.isPrimary }
            .sorted { lhs, rhs in
                if lhs.x != rhs.x { return lhs.x < rhs.x }
                if lhs.y != rhs.y { return lhs.y < rhs.y }
                return lhs.id < rhs.id
            }

        let othersByX = displays
            .filter { !$0.isPrimary }
            .sorted { lhs, rhs in
                if lhs.x != rhs.x { return lhs.x < rhs.x }
                if lhs.y != rhs.y { return lhs.y < rhs.y }
                return lhs.id < rhs.id
            }

        var bucketed: [(bucket: Int, item: TopologyDisplayItem)] = []
        bucketed.reserveCapacity(othersByX.count)
        var currentBucket = 0
        var currentAnchorX = 0.0
        for (idx, item) in othersByX.enumerated() {
            if idx == 0 {
                currentAnchorX = item.x
            } else if item.x - currentAnchorX > columnTolerance {
                currentBucket += 1
                currentAnchorX = item.x
            }
            bucketed.append((bucket: currentBucket, item: item))
        }

        let sortedOthers = bucketed
            .sorted { lhs, rhs in
                if lhs.bucket != rhs.bucket { return lhs.bucket < rhs.bucket }
                if lhs.item.y != rhs.item.y { return lhs.item.y < rhs.item.y }
                if lhs.item.x != rhs.item.x { return lhs.item.x < rhs.item.x }
                return lhs.item.id < rhs.item.id
            }
            .map { $0.item }

        return primaries + sortedOthers
    }

    static func computeViewport(
        displays: [TopologyDisplayItem],
        canvasSize: CGSize,
        padding: Double = 22.0
    ) -> TopologyViewport {
        let vp = withTopologyItems(displays) { buf in
            dm_topology_compute_viewport(
                buf.baseAddress,
                buf.count,
                Double(canvasSize.width),
                Double(canvasSize.height),
                padding
            )
        }
        return TopologyViewport(
            scale: vp.scale,
            originX: vp.origin_x,
            originY: vp.origin_y,
            offsetX: vp.offset_x,
            offsetY: vp.offset_y
        )
    }

    static func snapDraggedDisplay(
        displays: [TopologyDisplayItem],
        draggedID: UInt32,
        candidateX: Double,
        candidateY: Double,
        snapTolerance: Double = 90.0
    ) -> TopologySnapResult {
        guard !displays.isEmpty else {
            return TopologySnapResult(items: displays, guides: [], isSwap: false)
        }
        var outPos = [DmTopologyPos](repeating: DmTopologyPos(id: 0, x: 0, y: 0), count: displays.count)
        let guidesCap = max(64, displays.count * 12)
        var outGuides = [DmTopologyGuideLine](
            repeating: DmTopologyGuideLine(is_horizontal: 0, pos: 0, start: 0, end: 0),
            count: guidesCap
        )
        var guidesLen = 0
        let isSwap = withTopologyItems(displays) { buf in
            outPos.withUnsafeMutableBufferPointer { posBuf in
                outGuides.withUnsafeMutableBufferPointer { guideBuf in
                    dm_topology_snap_dragged(
                        buf.baseAddress,
                        buf.count,
                        draggedID,
                        candidateX,
                        candidateY,
                        snapTolerance,
                        posBuf.baseAddress,
                        posBuf.count,
                        guideBuf.baseAddress,
                        guideBuf.count,
                        &guidesLen
                    ) != 0
                }
            }
        }
        return makeSnapResult(displays: displays, positions: outPos, guides: outGuides, guidesLen: guidesLen, isSwap: isSwap)
    }

    /// Moves a rigid group of displays together and snaps the group's bounding box against non-group displays.
    static func snapDraggedGroup(
        displays: [TopologyDisplayItem],
        draggedIDs: Set<UInt32>,
        deltaX: Double,
        deltaY: Double,
        snapTolerance: Double = 90.0
    ) -> TopologySnapResult {
        guard !displays.isEmpty, !draggedIDs.isEmpty else {
            return TopologySnapResult(items: displays, guides: [], isSwap: false)
        }
        let ids = Array(draggedIDs)
        var outPos = [DmTopologyPos](repeating: DmTopologyPos(id: 0, x: 0, y: 0), count: displays.count)
        let guidesCap = max(64, displays.count * 12)
        var outGuides = [DmTopologyGuideLine](
            repeating: DmTopologyGuideLine(is_horizontal: 0, pos: 0, start: 0, end: 0),
            count: guidesCap
        )
        var guidesLen = 0
        let isSwap = withTopologyItems(displays) { buf in
            ids.withUnsafeBufferPointer { idBuf in
                outPos.withUnsafeMutableBufferPointer { posBuf in
                    outGuides.withUnsafeMutableBufferPointer { guideBuf in
                        dm_topology_snap_group(
                            buf.baseAddress,
                            buf.count,
                            idBuf.baseAddress,
                            idBuf.count,
                            deltaX,
                            deltaY,
                            snapTolerance,
                            posBuf.baseAddress,
                            posBuf.count,
                            guideBuf.baseAddress,
                            guideBuf.count,
                            &guidesLen
                        ) != 0
                    }
                }
            }
        }
        return makeSnapResult(displays: displays, positions: outPos, guides: outGuides, guidesLen: guidesLen, isSwap: isSwap)
    }

    static func normalizeToPrimaryOrigin(_ displays: [TopologyDisplayItem]) -> [TopologyDisplayItem] {
        guard !displays.isEmpty else { return displays }
        var outPos = [DmTopologyPos](repeating: DmTopologyPos(id: 0, x: 0, y: 0), count: displays.count)
        _ = withTopologyItems(displays) { buf in
            outPos.withUnsafeMutableBufferPointer { posBuf in
                dm_topology_normalize_primary_origin(buf.baseAddress, buf.count, posBuf.baseAddress, posBuf.count)
            }
        }
        var updated = displays
        let byID = Dictionary(uniqueKeysWithValues: outPos.map { ($0.id, $0) })
        for i in updated.indices {
            if let pos = byID[updated[i].id] {
                updated[i].x = pos.x
                updated[i].y = pos.y
            }
        }
        return updated
    }

    struct VirtualPlacementRequest: Equatable {
        let id: UInt32
        let width: Double
        let height: Double
        let savedPlacement: SavedDisplayPlacement?
        let fallbackPosition: DisplayPosition
    }

    static func inferCardinalPosition(primary: TopologyDisplayItem, target: TopologyDisplayItem) -> DisplayPosition {
        let code = withTopologyItems([primary, target]) { buf in
            dm_topology_infer_cardinal(buf[0], buf[1])
        }
        return displayPosition(from: code)
    }

    /// Captures a target virtual display's exact anchor-relative placement from the current topology.
    static func capturePlacement(
        displays: [TopologyDisplayItem],
        targetID: UInt32
    ) -> SavedDisplayPlacement? {
        guard !displays.isEmpty else { return nil }
        var out = emptySavedPlacement()
        let ok = withTopologyItems(displays) { buf in
            dm_topology_capture_placement(buf.baseAddress, buf.count, targetID, &out) != 0
        }
        guard ok else { return nil }
        return savedDisplayPlacement(from: out)
    }

    /// Resolves exact non-overlapping, edge-snapped origins for virtual displays.
    static func resolveVirtualPlacements(
        fixedDisplays: [TopologyDisplayItem],
        requests: [VirtualPlacementRequest]
    ) -> [(id: UInt32, origin: CGPoint)] {
        guard !requests.isEmpty, !fixedDisplays.isEmpty else { return [] }
        let cReqs: [DmPlacementRequest] = requests.map { req in
            DmPlacementRequest(
                id: req.id,
                width: req.width,
                height: req.height,
                fallback_cardinal: cardinalCode(for: req.fallbackPosition),
                has_saved_placement: req.savedPlacement != nil ? 1 : 0,
                saved_placement: req.savedPlacement.map(cSavedPlacement(from:)) ?? emptySavedPlacement()
            )
        }
        var outPos = [DmTopologyPos](repeating: DmTopologyPos(id: 0, x: 0, y: 0), count: requests.count)
        let count = withTopologyItems(fixedDisplays) { fixedBuf in
            cReqs.withUnsafeBufferPointer { reqBuf in
                outPos.withUnsafeMutableBufferPointer { posBuf in
                    dm_topology_resolve_virtual_placements(
                        fixedBuf.baseAddress,
                        fixedBuf.count,
                        reqBuf.baseAddress,
                        reqBuf.count,
                        posBuf.baseAddress,
                        posBuf.count
                    )
                }
            }
        }
        let written = min(count, outPos.count)
        return (0..<written).map { i in
            (id: outPos[i].id, origin: CGPoint(x: outPos[i].x, y: outPos[i].y))
        }
    }

    private static func withTopologyItems<R>(
        _ displays: [TopologyDisplayItem],
        _ body: (UnsafeBufferPointer<DmTopologyItem>) -> R
    ) -> R {
        var pinnedBuffers: [UnsafeMutableBufferPointer<UInt8>] = []
        defer {
            for buf in pinnedBuffers {
                buf.deallocate()
            }
        }
        let items: [DmTopologyItem] = displays.map { d in
            let bytes = Array(d.anchorKey.utf8)
            let ptr: UnsafePointer<UInt8>?
            if bytes.isEmpty {
                ptr = nil
            } else {
                let buf = UnsafeMutableBufferPointer<UInt8>.allocate(capacity: bytes.count)
                _ = buf.initialize(from: bytes)
                pinnedBuffers.append(buf)
                ptr = UnsafePointer(buf.baseAddress)
            }
            return DmTopologyItem(
                id: d.id,
                x: d.x,
                y: d.y,
                width: d.width,
                height: d.height,
                is_primary: d.isPrimary ? 1 : 0,
                is_virtual: d.isVirtual ? 1 : 0,
                is_deskmate_virtual: d.isDeskMateVirtual ? 1 : 0,
                is_ghost_preview: d.isGhostPreview ? 1 : 0,
                anchor_key_ptr: ptr,
                anchor_key_len: bytes.count
            )
        }
        return items.withUnsafeBufferPointer(body)
    }

    private static func makeSnapResult(
        displays: [TopologyDisplayItem],
        positions: [DmTopologyPos],
        guides: [DmTopologyGuideLine],
        guidesLen: Int,
        isSwap: Bool
    ) -> TopologySnapResult {
        var updated = displays
        let byID = Dictionary(uniqueKeysWithValues: positions.map { ($0.id, $0) })
        for i in updated.indices {
            if let pos = byID[updated[i].id] {
                updated[i].x = pos.x
                updated[i].y = pos.y
            }
        }
        let count = min(guidesLen, guides.count)
        let mappedGuides = (0..<count).map { i in
            let g = guides[i]
            return TopologyGuideLine(
                isHorizontal: g.is_horizontal != 0,
                pos: g.pos,
                start: g.start,
                end: g.end
            )
        }
        return TopologySnapResult(items: updated, guides: mappedGuides, isSwap: isSwap)
    }

    private static func cardinalCode(for position: DisplayPosition) -> Int32 {
        switch position {
        case .right: return DM_TOPO_CARDINAL_RIGHT
        case .left: return DM_TOPO_CARDINAL_LEFT
        case .top: return DM_TOPO_CARDINAL_TOP
        case .bottom: return DM_TOPO_CARDINAL_BOTTOM
        }
    }

    private static func displayPosition(from code: Int32) -> DisplayPosition {
        switch code {
        case DM_TOPO_CARDINAL_LEFT: return .left
        case DM_TOPO_CARDINAL_TOP: return .top
        case DM_TOPO_CARDINAL_BOTTOM: return .bottom
        default: return .right
        }
    }

    private static func emptySavedPlacement() -> DmSavedPlacement {
        let ptr = UnsafeMutablePointer<DmSavedPlacement>.allocate(capacity: 1)
        defer { ptr.deallocate() }
        memset(ptr, 0, MemoryLayout<DmSavedPlacement>.size)
        return ptr.pointee
    }

    private static func cSavedPlacement(from saved: SavedDisplayPlacement) -> DmSavedPlacement {
        var out = emptySavedPlacement()
        let bytes = Array(saved.anchorKey.utf8.prefix(Int(DM_TOPO_ANCHOR_KEY_MAX)))
        out.anchor_key_len = bytes.count
        if !bytes.isEmpty {
            withUnsafeMutableBytes(of: &out.anchor_key) { dst in
                bytes.withUnsafeBytes { src in
                    dst.copyMemory(from: src)
                }
            }
        }
        out.offset_x = saved.offsetX
        out.offset_y = saved.offsetY
        out.anchor_width = saved.anchorWidth
        out.anchor_height = saved.anchorHeight
        out.target_width = saved.targetWidth
        out.target_height = saved.targetHeight
        out.cardinal_fallback = cardinalCode(for: saved.cardinalFallback)
        return out
    }

    private static func savedDisplayPlacement(from c: DmSavedPlacement) -> SavedDisplayPlacement {
        let keyLen = min(c.anchor_key_len, Int(DM_TOPO_ANCHOR_KEY_MAX))
        let anchorKey = withUnsafeBytes(of: c.anchor_key) { raw -> String in
            let slice = raw.prefix(keyLen)
            return String(decoding: slice, as: UTF8.self)
        }
        return SavedDisplayPlacement(
            anchorKey: anchorKey,
            offsetX: c.offset_x,
            offsetY: c.offset_y,
            anchorWidth: c.anchor_width,
            anchorHeight: c.anchor_height,
            targetWidth: c.target_width,
            targetHeight: c.target_height,
            cardinalFallback: displayPosition(from: c.cardinal_fallback)
        )
    }
}

enum TopologySelectedDevice: Equatable {
    case localHost
    case session(UInt64)
}

final class TopologyInteractionModel: ObservableObject {
    @Published var selectedDevice: TopologySelectedDevice = .localHost
    @Published var selectedDisplayID: UInt32? = nil
    @Published var draggedDisplayID: UInt32? = nil
    @Published var draggedGroupIDs: Set<UInt32> = []
    @Published var dragStartItems: [TopologyDisplayItem] = []
    @Published var previewItems: [TopologyDisplayItem] = []
    @Published var activeGuides: [TopologyGuideLine] = []
    @Published var isSwapPreview: Bool = false
    @Published var refreshHovered: Bool = false
}

/// Prevents NSWindow.isMovableByWindowBackground from hijacking drag gestures inside the topology canvas.
final class NonWindowDraggingNSView: NSView {
    override var mouseDownCanMoveWindow: Bool { false }
}

struct NonWindowDraggingOverlay: NSViewRepresentable {
    func makeNSView(context: Context) -> NonWindowDraggingNSView {
        let view = NonWindowDraggingNSView()
        view.wantsLayer = true
        view.layer?.backgroundColor = NSColor.clear.cgColor
        return view
    }

    func updateNSView(_ nsView: NonWindowDraggingNSView, context: Context) {}
}
