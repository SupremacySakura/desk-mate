import CoreGraphics
import Foundation

enum DisplayPosition: String, CaseIterable, Identifiable, Codable {
    case right
    case left
    case top
    case bottom

    var id: String { rawValue }
}

enum DisplayScalePreset: String, CaseIterable, Identifiable, Codable {
    case largerText
    case standard
    case moreSpace

    var id: String { rawValue }
}

func assertTrue(_ cond: Bool, _ msg: String) {
    if !cond {
        fputs("FAIL: \(msg)\n", stderr)
        exit(1)
    }
}

func assertApprox(_ a: Double, _ b: Double, tol: Double = 1.0, _ msg: String) {
    if abs(a - b) > tol {
        fputs("FAIL: \(msg) (got \(a), expected \(b))\n", stderr)
        exit(1)
    }
}

func makeItem(
    id: UInt32,
    x: Double,
    y: Double,
    w: Double,
    h: Double,
    isPrimary: Bool = false,
    isDeskMateVirtual: Bool = false,
    anchorKey: String = ""
) -> TopologyDisplayItem {
    TopologyDisplayItem(
        id: id,
        indexNumber: Int(id),
        name: "disp-\(id)",
        x: x,
        y: y,
        width: w,
        height: h,
        pixelWidth: Int(w),
        pixelHeight: Int(h),
        refreshHz: 60.0,
        isPrimary: isPrimary,
        isVirtual: isDeskMateVirtual,
        isDeskMateVirtual: isDeskMateVirtual,
        anchorKey: anchorKey.isEmpty ? (isPrimary ? "primary" : "cg:id:\(id)") : anchorKey
    )
}

@main
struct DisplayTopologyTestMain {
    static func main() {
        // 1. Capture exact offset relative to primary (bottom-aligned on right edge).
        let primary = makeItem(id: 1, x: 0, y: 0, w: 1728, h: 1117, isPrimary: true, anchorKey: "primary")
        let tablet = makeItem(id: 10, x: 1728, y: 317, w: 1400, h: 800, isDeskMateVirtual: true)
        let captured = DisplayTopologySolver.capturePlacement(displays: [primary, tablet], targetID: 10)
        assertTrue(captured != nil, "capturePlacement returns placement")
        assertTrue(captured?.anchorKey == "primary", "anchorKey should be primary")
        assertApprox(captured!.offsetX, 1728, "offsetX")
        assertApprox(captured!.offsetY, 317, "offsetY")
        assertTrue(captured?.cardinalFallback == .right, "cardinalFallback should be right")

        // 2. Restore exact offset on reconnect (same size).
        let restored = DisplayTopologySolver.resolveVirtualPlacements(
            fixedDisplays: [primary],
            requests: [
                DisplayTopologySolver.VirtualPlacementRequest(
                    id: 20,
                    width: 1400,
                    height: 800,
                    savedPlacement: captured,
                    fallbackPosition: .left
                )
            ]
        )
        assertTrue(restored.count == 1, "one restored display")
        assertApprox(Double(restored[0].origin.x), 1728, "exact restored X")
        assertApprox(Double(restored[0].origin.y), 317, "exact restored Y")

        // 3. Re-snap edge cleanly when tablet logical size changes (e.g. scale preset changed from 1400x800 -> 1120x640).
        let resized = DisplayTopologySolver.resolveVirtualPlacements(
            fixedDisplays: [primary],
            requests: [
                DisplayTopologySolver.VirtualPlacementRequest(
                    id: 21,
                    width: 1120,
                    height: 640,
                    savedPlacement: captured,
                    fallbackPosition: .right
                )
            ]
        )
        assertTrue(resized.count == 1, "resized restored display")
        assertApprox(Double(resized[0].origin.x), 1728, "right edge stays flush with primary")
        // Bottom edge was aligned (317 + 800 == 1117), so new bottom stays aligned: 1117 - 640 = 477.
        assertApprox(Double(resized[0].origin.y), 477, "bottom edge stays aligned after resize")

        // 4. Secondary physical monitor anchor + fallback when that external monitor is unplugged.
        let extMon = makeItem(id: 2, x: 1728, y: 0, w: 2560, h: 1440, isPrimary: false, anchorKey: "cg:100:200:300")
        let tabletBelowExt = makeItem(id: 11, x: 2000, y: 1440, w: 1400, h: 900, isDeskMateVirtual: true)
        let extPlacement = DisplayTopologySolver.capturePlacement(
            displays: [primary, extMon, tabletBelowExt],
            targetID: 11
        )
        assertTrue(extPlacement?.anchorKey == "cg:100:200:300", "anchors to touching external monitor")
        assertApprox(extPlacement!.offsetX, 272, "relative X to external monitor")
        assertApprox(extPlacement!.offsetY, 1440, "relative Y to external monitor")

        // Reconnect with external monitor still attached -> exact restore under external monitor.
        let withExt = DisplayTopologySolver.resolveVirtualPlacements(
            fixedDisplays: [primary, extMon],
            requests: [
                DisplayTopologySolver.VirtualPlacementRequest(
                    id: 22,
                    width: 1400,
                    height: 900,
                    savedPlacement: extPlacement,
                    fallbackPosition: .right
                )
            ]
        )
        assertApprox(Double(withExt[0].origin.x), 2000, "restores X under external monitor")
        assertApprox(Double(withExt[0].origin.y), 1440, "restores Y under external monitor")

        // Reconnect without external monitor -> falls back cleanly to cardinalFallback touching primary, no gap/overlap.
        let withoutExt = DisplayTopologySolver.resolveVirtualPlacements(
            fixedDisplays: [primary],
            requests: [
                DisplayTopologySolver.VirtualPlacementRequest(
                    id: 23,
                    width: 1400,
                    height: 900,
                    savedPlacement: extPlacement,
                    fallbackPosition: .bottom
                )
            ]
        )
        assertTrue(withoutExt.count == 1, "fallback placement produced")
        let rx = Double(withoutExt[0].origin.x)
        let ry = Double(withoutExt[0].origin.y)
        let overlapX = min(rx + 1400, primary.maxX) - max(rx, primary.x)
        let overlapY = min(ry + 900, primary.maxY) - max(ry, primary.y)
        assertTrue(!(overlapX > 0.5 && overlapY > 0.5), "fallback must not overlap primary")

        // 5. Two virtual displays requesting the same spot must not overlap each other.
        let twoRes = DisplayTopologySolver.resolveVirtualPlacements(
            fixedDisplays: [primary],
            requests: [
                DisplayTopologySolver.VirtualPlacementRequest(
                    id: 30,
                    width: 1200,
                    height: 800,
                    savedPlacement: captured,
                    fallbackPosition: .right
                ),
                DisplayTopologySolver.VirtualPlacementRequest(
                    id: 31,
                    width: 1200,
                    height: 800,
                    savedPlacement: captured,
                    fallbackPosition: .right
                )
            ]
        )
        assertTrue(twoRes.count == 2, "two virtual displays resolved")
        let a = twoRes[0].origin
        let b = twoRes[1].origin
        let ix = min(Double(a.x) + 1200, Double(b.x) + 1200) - max(Double(a.x), Double(b.x))
        let iy = min(Double(a.y) + 800, Double(b.y) + 800) - max(Double(a.y), Double(b.y))
        assertTrue(!(ix > 0.5 && iy > 0.5), "two virtual displays must not overlap")

        // 6. PairedDeviceStore canonical/serial lookup & placement persistence round-trip.
        let suiteName = "dev.deskmate.test.topology.\(UUID().uuidString)"
        let defaults = UserDefaults(suiteName: suiteName)!
        defaults.removePersistentDomain(forName: suiteName)
        defer { defaults.removePersistentDomain(forName: suiteName) }

        let store = PairedDeviceStore(defaults: defaults)
        store.recordSeenDevice(
            id: "usb:port:1-2",
            name: "MatePad Pro",
            manufacturer: "HUAWEI",
            serial: "ABC123456",
            platform: .harmonyos
        )
        store.setPreferredPlacement(id: "usb:port:1-2", serial: "ABC123456", placement: captured)
        store.setPreferredPosition(id: "usb:port:1-2", serial: "ABC123456", position: .left)

        // Reload from defaults and look up by a different transient USB ID with same serial.
        let reloaded = PairedDeviceStore(defaults: defaults)
        let loadedPos = reloaded.preferredPosition(for: "usb:18d1:2d01", serial: "abc123456")
        let loadedPlacement = reloaded.preferredPlacement(for: "usb:18d1:2d01", serial: "abc123456")
        assertTrue(loadedPos == .left, "serial fallback lookup finds preferredPosition")
        assertTrue(loadedPlacement == captured, "serial fallback lookup finds preferredPlacement")

        // 7. Backward compatibility: legacy JSON without preferredPlacement still decodes cleanly.
        let legacyJSON = """
        [
          {
            "id": "usb:LEGACY01",
            "defaultName": "Old Tablet",
            "serial": "LEGACY01",
            "manufacturer": "Google",
            "allowed": true,
            "lastConnectedAt": 2000,
            "firstPairedAt": 1000,
            "preferredPosition": "top"
          }
        ]
        """
        defaults.set(legacyJSON.data(using: .utf8)!, forKey: "pairedDevicesV1")
        let legacyStore = PairedDeviceStore(defaults: defaults)
        assertTrue(legacyStore.preferredPosition(for: "usb:LEGACY01") == .top, "legacy JSON preferredPosition decoded")
        assertTrue(legacyStore.preferredPlacement(for: "usb:LEGACY01") == nil, "legacy JSON preferredPlacement defaults nil")

        print("PASS macOS display topology & placement persistence unit tests")
    }
}
