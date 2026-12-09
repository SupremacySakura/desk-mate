import AppKit
import CoreGraphics
import Foundation

enum DisplayInventory {
    static func onlineDisplayIDs() -> [CGDirectDisplayID] { [] }
}

final class MockPenSink: TouchInputSink {
    struct ProximityCall: Equatable {
        let entering: Bool
        let isEraser: Bool
        let deviceID: UInt64
    }
    struct TabletPointCall: Equatable {
        let phase: DMPenPhase
        let point: CGPoint
        let pressure: Double
        let tiltX: Double
        let tiltY: Double
        let buttons: UInt32
        let isEraser: Bool
        let useSecondaryButton: Bool
        let deviceID: UInt64
    }
    struct MouseCall: Equatable {
        let type: CGEventType
        let point: CGPoint
    }
    struct ScrollCall: Equatable {
        let dx: Int32
        let dy: Int32
        let phase: TouchScrollPhase
    }
    struct ShortcutCall: Equatable {
        let keyCode: CGKeyCode
        let modifiers: CGEventFlags
    }
    enum EventTag: Equatable {
        case proximity(entering: Bool, isEraser: Bool)
        case point(phase: DMPenPhase, isEraser: Bool, pressure: Double)
        case mouse(type: CGEventType)
    }

    var cursor: CGPoint? = nil
    var proximityCalls: [ProximityCall] = []
    var tabletPointCalls: [TabletPointCall] = []
    var mouseCalls: [MouseCall] = []
    var scrollCalls: [ScrollCall] = []
    var shortcutCalls: [ShortcutCall] = []
    var keyCalls: [(keyCode: CGKeyCode, down: Bool, modifiers: CGEventFlags)] = []
    var timeline: [EventTag] = []

    func warpCursor(to point: CGPoint) { cursor = point }
    func currentCursorLocation() -> CGPoint? { cursor }
    func postMouse(
        type: CGEventType,
        at point: CGPoint,
        button: CGMouseButton,
        deltaX: Int64,
        deltaY: Int64,
        clickState: Int64
    ) {
        cursor = point
        mouseCalls.append(MouseCall(type: type, point: point))
        timeline.append(.mouse(type: type))
    }
    func postScroll(
        at point: CGPoint,
        deltaX: Int32,
        deltaY: Int32,
        phase: TouchScrollPhase,
        momentumPhase: TouchMomentumPhase
    ) {
        scrollCalls.append(ScrollCall(dx: deltaX, dy: deltaY, phase: phase))
    }
    func postShortcut(keyCode: CGKeyCode, modifiers: CGEventFlags) {
        shortcutCalls.append(ShortcutCall(keyCode: keyCode, modifiers: modifiers))
    }
    func postKey(keyCode: CGKeyCode, down: Bool, modifiers: CGEventFlags, isRepeat: Bool) {
        keyCalls.append((keyCode, down, modifiers))
    }
    func postModifierFlags(_ modifiers: CGEventFlags, keyCode: CGKeyCode) {}
    func postConsumerKey(usage: UInt32, down: Bool) {}
    func desktopUnionBounds(fallback: CGRect) -> CGRect { fallback }
    func virtualHIDAvailable(for mode: TouchInputMode) -> Bool { false }
    func sendVirtualHID(mode: TouchInputMode, contacts: [TouchContactSample], primaryButton: Bool) -> Bool { false }
    func resetVirtualHID() {}

    func postTabletProximity(entering: Bool, isEraser: Bool, deviceID: UInt64) {
        proximityCalls.append(ProximityCall(entering: entering, isEraser: isEraser, deviceID: deviceID))
        timeline.append(.proximity(entering: entering, isEraser: isEraser))
    }

    func postTabletPoint(
        phase: DMPenPhase,
        at point: CGPoint,
        pressure: Double,
        tiltX: Double,
        tiltY: Double,
        buttons: UInt32,
        isEraser: Bool,
        useSecondaryButton: Bool,
        clickState: Int64,
        deviceID: UInt64
    ) {
        cursor = point
        tabletPointCalls.append(TabletPointCall(
            phase: phase,
            point: point,
            pressure: pressure,
            tiltX: tiltX,
            tiltY: tiltY,
            buttons: buttons,
            isEraser: isEraser,
            useSecondaryButton: useSecondaryButton,
            deviceID: deviceID
        ))
        timeline.append(.point(phase: phase, isEraser: isEraser, pressure: pressure))
    }
}

func assertTrue(_ cond: Bool, _ msg: String) {
    if !cond {
        fputs("FAIL: \(msg)\n", stderr)
        exit(1)
    }
}

@main
struct PenInputTestMain {
    static func main() {
        let bounds = CGRect(x: 100, y: 200, width: 1000, height: 800)

        // 1. Stylus bypasses VirtualTrackpad mode, settles active finger drag, and maps directly to displayBounds.
        do {
            let sink = MockPenSink()
            let engine = TouchInputEngine(sink: sink, mode: .virtualTrackpad)
            let fingerDown = DMInputEventValue(
                kind: .touchDown,
                pointerID: 1,
                flags: 0x0002 | 0x0004,
                x: 0.5,
                y: 0.5,
                timestampUs: 1_000_000
            )
            assertTrue(engine.process(fingerDown, displayBounds: bounds, now: 1.0), "Finger down in virtualTrackpad")
            engine.tick(displayBounds: bounds, now: 1.40) // latch drag

            let penDown = DMPenInputEventValue(
                phase: .down,
                flags: 0x0001 | 0x0002 | 0x0020,
                x: 0.25,
                y: 0.5,
                pressure: 0.75,
                tiltX: -18,
                tiltY: 22,
                twist: 0,
                timestampUs: 1_450_000
            )
            assertTrue(engine.processPen(penDown, displayBounds: bounds, now: 1.45), "Stylus bypasses virtualTrackpad")
            assertTrue(sink.proximityCalls == [MockPenSink.ProximityCall(entering: true, isEraser: false, deviceID: 1)], "Proximity enter emitted")
            assertTrue(sink.tabletPointCalls.count == 1, "Tablet point emitted")
            let pt = sink.tabletPointCalls[0]
            assertTrue(pt.phase == .down && abs(pt.point.x - 350.0) < 0.5 && abs(pt.point.y - 600.0) < 0.5, "Absolute displayBounds mapping")
            assertTrue(abs(pt.pressure - 0.75) < 0.001, "Pressure forwarded")

            // End stroke cleanly
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .up, flags: 0x0001, x: 0.25, y: 0.5), displayBounds: bounds, now: 1.50), "Pen up")
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .hoverExit, flags: 0, x: 0.25, y: 0.5), displayBounds: bounds, now: 1.55), "HoverExit")
            assertTrue(sink.proximityCalls.count == 2 && sink.proximityCalls[1].entering == false, "Paired proximity exit emitted")
        }

        // 2. Eraser toggle re-emits proximity (exits pen, enters eraser).
        do {
            let sink = MockPenSink()
            let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .hoverEnter, flags: 0x0001, x: 0.2, y: 0.2), displayBounds: bounds, now: 2.0), "HoverEnter pen")
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .hoverMove, flags: 0x0001 | 0x0010, x: 0.3, y: 0.3), displayBounds: bounds, now: 2.02), "Switch to eraser")
            assertTrue(sink.proximityCalls.count == 3, "Expected enter(pen), exit(pen), enter(eraser)")
            assertTrue(sink.proximityCalls[0] == MockPenSink.ProximityCall(entering: true, isEraser: false, deviceID: 1), "Enter pen")
            assertTrue(sink.proximityCalls[1] == MockPenSink.ProximityCall(entering: false, isEraser: false, deviceID: 1), "Exit pen")
            assertTrue(sink.proximityCalls[2] == MockPenSink.ProximityCall(entering: true, isEraser: true, deviceID: 1), "Enter eraser")
        }

        // 3. Contact-active HoverExit, Cancel, and reset() all release tip (up/cancel, pressure 0) BEFORE proximity exit.
        do {
            let sink = MockPenSink()
            let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)

            // 3a: Down -> HoverExit
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .down, flags: 0x0003, x: 0.5, y: 0.5, pressure: 0.8), displayBounds: bounds, now: 3.0), "Down")
            sink.timeline.removeAll()
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .hoverExit, flags: 0, x: 0.5, y: 0.5), displayBounds: bounds, now: 3.05), "HoverExit while down")
            assertTrue(sink.timeline.count == 2, "Up then proximity exit")
            assertTrue(sink.timeline[0] == .point(phase: .up, isEraser: false, pressure: 0.0), "Point .up emitted first")
            assertTrue(sink.timeline[1] == .proximity(entering: false, isEraser: false), "Proximity exit emitted second")

            // 3b: Down -> Cancel
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .down, flags: 0x0003, x: 0.5, y: 0.5, pressure: 0.6), displayBounds: bounds, now: 3.1), "Down 2")
            sink.timeline.removeAll()
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .cancel, flags: 0, x: 0.5, y: 0.5), displayBounds: bounds, now: 3.15), "Cancel while down")
            assertTrue(sink.timeline.count == 2, "Cancel then proximity exit")
            assertTrue(sink.timeline[0] == .point(phase: .cancel, isEraser: false, pressure: 0.0), "Point .cancel emitted first")
            assertTrue(sink.timeline[1] == .proximity(entering: false, isEraser: false), "Proximity exit emitted second")

            // 3c: Down -> reset()
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .down, flags: 0x0003, x: 0.6, y: 0.4, pressure: 0.9), displayBounds: bounds, now: 3.2), "Down 3")
            sink.timeline.removeAll()
            engine.reset(displayBounds: bounds)
            assertTrue(sink.timeline.count == 2, "reset() emits up then proximity exit")
            assertTrue(sink.timeline[0] == .point(phase: .up, isEraser: false, pressure: 0.0), "reset() emits .up first")
            assertTrue(sink.timeline[1] == .proximity(entering: false, isEraser: false), "reset() emits proximity exit second")
        }

        // 4. DrawingTablet mode: kInputFlagTrackpadSurface 2-finger pan/pinch works without right-click tap,
        //    hover does not interrupt active 2-finger scroll, and pen Down settles scroll without releasing held keys.
        do {
            let sink = MockPenSink()
            let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)
            engine.isDrawingTabletMode = true

            // Hold Space (HID 0x2C) like an ExpressKey hold.
            let spaceDown = DMInputEventValue(
                kind: .key, pointerID: 0, flags: 0x0001,
                x: 0, y: 0, dx: 0, dy: 0, keycode: 0x2C, timestampUs: 4_000_000)
            assertTrue(engine.process(spaceDown, displayBounds: bounds, now: 4.0), "ExpressKey Space down")
            assertTrue(sink.keyCalls.count == 1 && sink.keyCalls[0].down == true, "Space key down posted")

            // 2-finger TrackpadSurface pan
            let tpFlagsBase = 0x0008 | 0x0002 | (2 << 8)
            let d1 = DMInputEventValue(kind: .touchDown, pointerID: 1, flags: tpFlagsBase, x: 0.4, y: 0.5, dx: 1.6, dy: 0, keycode: 0, timestampUs: 4_010_000)
            let d2 = DMInputEventValue(kind: .touchDown, pointerID: 2, flags: tpFlagsBase | 0x0004, x: 0.45, y: 0.5, dx: 1.6, dy: 0, keycode: 0, timestampUs: 4_010_000)
            assertTrue(engine.process(d1, displayBounds: bounds, now: 4.01), "TP 2-finger down 1")
            assertTrue(engine.process(d2, displayBounds: bounds, now: 4.01), "TP 2-finger down 2")
            let m1 = DMInputEventValue(kind: .touchMove, pointerID: 1, flags: tpFlagsBase, x: 0.4, y: 0.42, dx: 1.6, dy: 0, keycode: 0, timestampUs: 4_025_000)
            let m2 = DMInputEventValue(kind: .touchMove, pointerID: 2, flags: tpFlagsBase | 0x0004, x: 0.45, y: 0.42, dx: 1.6, dy: 0, keycode: 0, timestampUs: 4_025_000)
            assertTrue(engine.process(m1, displayBounds: bounds, now: 4.025), "TP 2-finger move 1")
            assertTrue(engine.process(m2, displayBounds: bounds, now: 4.025), "TP 2-finger move 2")
            assertTrue(sink.scrollCalls.contains { $0.phase == .began }, "2-finger pan emits Trackpad scroll")

            // Pen HoverMove while panning must NOT end the active scroll!
            let hover = DMPenInputEventValue(phase: .hoverMove, flags: 0x0001 | 0x0020, x: 0.5, y: 0.5, timestampUs: 4_030_000)
            assertTrue(engine.processPen(hover, displayBounds: bounds, now: 4.03), "HoverMove during 2-finger pan")
            assertTrue(!sink.scrollCalls.contains { $0.phase == .ended }, "HoverMove does not kill active 2-finger pan")

            // Pen Down settles active 2-finger scroll cleanly without releasing held Space key
            let keyCountBefore = sink.keyCalls.count
            let penDown = DMPenInputEventValue(phase: .down, flags: 0x0001 | 0x0002 | 0x0020, x: 0.5, y: 0.5, pressure: 0.6, timestampUs: 4_040_000)
            assertTrue(engine.processPen(penDown, displayBounds: bounds, now: 4.04), "Pen Down settles 2-finger pan")
            assertTrue(sink.scrollCalls.contains { $0.phase == .ended }, "Pen Down ends active 2-finger scroll")
            assertTrue(sink.keyCalls.count == keyCountBefore, "Pen Down preserves held ExpressKey Space")

            // Stale penTipDown lifted automatically if TrackpadSurface touch arrives
            let tpAbort = DMInputEventValue(kind: .touchDown, pointerID: 3, flags: 0x0008 | 0x0002 | 0x0004 | (1 << 8), x: 0.3, y: 0.3, dx: 1.6, dy: 0, keycode: 0, timestampUs: 4_050_000)
            assertTrue(engine.process(tpAbort, displayBounds: bounds, now: 4.05), "Trackpad touch lifts stale penTipDown")
            assertTrue(sink.tabletPointCalls.last?.phase == .up, "Stale penTipDown released before trackpad touch")

            // Quick short 2-finger tap on TrackpadSurface in DrawingTablet mode must NOT synthesize right-click
            sink.mouseCalls.removeAll()
            let td1 = DMInputEventValue(kind: .touchDown, pointerID: 10, flags: tpFlagsBase, x: 0.5, y: 0.5, dx: 1.6, dy: 0, keycode: 0, timestampUs: 4_100_000)
            let td2 = DMInputEventValue(kind: .touchDown, pointerID: 11, flags: tpFlagsBase | 0x0004, x: 0.52, y: 0.5, dx: 1.6, dy: 0, keycode: 0, timestampUs: 4_100_000)
            let tuFlags = 0x0008 | 0x0002
            let tu1 = DMInputEventValue(kind: .touchUp, pointerID: 10, flags: tuFlags | (1 << 8), x: 0.5, y: 0.5, dx: 1.6, dy: 0, keycode: 0, timestampUs: 4_140_000)
            let tu2 = DMInputEventValue(kind: .touchUp, pointerID: 11, flags: tuFlags | 0x0004, x: 0.52, y: 0.5, dx: 1.6, dy: 0, keycode: 0, timestampUs: 4_140_000)
            _ = engine.process(td1, displayBounds: bounds, now: 4.10)
            _ = engine.process(td2, displayBounds: bounds, now: 4.10)
            _ = engine.process(tu1, displayBounds: bounds, now: 4.14)
            _ = engine.process(tu2, displayBounds: bounds, now: 4.14)
            assertTrue(!sink.mouseCalls.contains { $0.type == .rightMouseDown }, "DrawingTablet mode suppresses right-click tap on TrackpadSurface")
        }

        print("PASS macOS stylus pen input unit tests")
    }
}
