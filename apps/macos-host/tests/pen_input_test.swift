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
        let point: CGPoint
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
    struct MagnifyCall: Equatable {
        let point: CGPoint
        let magnification: Double
        let phase: TouchGesturePhase
    }
    struct ShortcutCall: Equatable {
        let keyCode: CGKeyCode
        let modifiers: CGEventFlags
    }
    enum EventTag: Equatable {
        case warp(point: CGPoint)
        case proximity(entering: Bool, isEraser: Bool)
        case point(phase: DMPenPhase, isEraser: Bool, pressure: Double)
        case mouse(type: CGEventType)
        case scroll
        case shortcut
    }

    var cursor: CGPoint? = nil
    var warpCalls: [CGPoint] = []
    var proximityCalls: [ProximityCall] = []
    var tabletPointCalls: [TabletPointCall] = []
    var mouseCalls: [MouseCall] = []
    var scrollCalls: [ScrollCall] = []
    var magnifyCalls: [MagnifyCall] = []
    var shortcutCalls: [ShortcutCall] = []
    var keyCalls: [(keyCode: CGKeyCode, down: Bool, modifiers: CGEventFlags)] = []
    var virtualHIDCalls: [(mode: TouchInputMode, contactCount: Int)] = []
    var virtualHIDEnabled = false
    var timeline: [EventTag] = []

    func warpCursor(to point: CGPoint) {
        cursor = point
        warpCalls.append(point)
        timeline.append(.warp(point: point))
    }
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
        timeline.append(.scroll)
    }
    func postMagnify(
        at point: CGPoint,
        magnification: Double,
        phase: TouchGesturePhase
    ) {
        magnifyCalls.append(MagnifyCall(point: point, magnification: magnification, phase: phase))
    }
    func postShortcut(keyCode: CGKeyCode, modifiers: CGEventFlags) {
        shortcutCalls.append(ShortcutCall(keyCode: keyCode, modifiers: modifiers))
        timeline.append(.shortcut)
    }
    func postKey(keyCode: CGKeyCode, down: Bool, modifiers: CGEventFlags, isRepeat: Bool) {
        keyCalls.append((keyCode, down, modifiers))
    }
    func postModifierFlags(_ modifiers: CGEventFlags, keyCode: CGKeyCode) {}
    func postConsumerKey(usage: UInt32, down: Bool) {}
    func desktopUnionBounds(fallback: CGRect) -> CGRect { fallback }
    func virtualHIDAvailable(for mode: TouchInputMode) -> Bool { virtualHIDEnabled }
    func sendVirtualHID(mode: TouchInputMode, contacts: [TouchContactSample], primaryButton: Bool) -> Bool {
        virtualHIDCalls.append((mode, contacts.count))
        return virtualHIDEnabled
    }
    func resetVirtualHID() {
        virtualHIDCalls.append((.virtualTrackpad, 0))
    }

    func postTabletProximity(entering: Bool, isEraser: Bool, deviceID: UInt64, at point: CGPoint) {
        proximityCalls.append(ProximityCall(entering: entering, isEraser: isEraser, deviceID: deviceID, point: point))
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

func approxPoint(_ a: CGPoint?, _ b: CGPoint, tol: CGFloat = 0.01) -> Bool {
    guard let a else { return false }
    return abs(a.x - b.x) < tol && abs(a.y - b.y) < tol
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
            assertTrue(sink.proximityCalls == [MockPenSink.ProximityCall(entering: true, isEraser: false, deviceID: 1, point: CGPoint(x: 350.0, y: 600.0))], "Proximity enter emitted at mapped point")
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
            assertTrue(sink.proximityCalls[0].entering == true && sink.proximityCalls[0].isEraser == false && sink.proximityCalls[0].deviceID == 1 && approxPoint(sink.proximityCalls[0].point, CGPoint(x: 300.0, y: 360.0)), "Enter pen")
            assertTrue(sink.proximityCalls[1].entering == false && sink.proximityCalls[1].isEraser == false && sink.proximityCalls[1].deviceID == 1 && approxPoint(sink.proximityCalls[1].point, CGPoint(x: 300.0, y: 360.0)), "Exit pen")
            assertTrue(sink.proximityCalls[2].entering == true && sink.proximityCalls[2].isEraser == true && sink.proximityCalls[2].deviceID == 1 && approxPoint(sink.proximityCalls[2].point, CGPoint(x: 400.0, y: 440.0)), "Enter eraser")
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

        // 5. VirtualHID DrawingTablet & Extended/Mirror Display: pen hover MUST preserve active multi-finger touches/scrolls;
        //    only tip contact settles them.
        do {
            // 5a: VirtualHID enabled in DrawingTablet mode + TrackpadSurface
            let sink = MockPenSink()
            sink.virtualHIDEnabled = true
            let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)
            engine.isDrawingTabletMode = true

            let tpFlagsBase = 0x0008 | 0x0002 | (2 << 8)
            assertTrue(engine.process(DMInputEventValue(kind: .touchDown, pointerID: 1, flags: tpFlagsBase, x: 0.4, y: 0.5, dx: 1.6, dy: 0, keycode: 0, timestampUs: 5_000_000), displayBounds: bounds, now: 5.0), "VHID DT down 1")
            assertTrue(engine.process(DMInputEventValue(kind: .touchDown, pointerID: 2, flags: tpFlagsBase | 0x0004, x: 0.45, y: 0.5, dx: 1.6, dy: 0, keycode: 0, timestampUs: 5_000_000), displayBounds: bounds, now: 5.0), "VHID DT down 2")
            assertTrue(sink.virtualHIDCalls.last?.contactCount == 2, "VHID DT forwarded 2 contacts")

            sink.virtualHIDCalls.removeAll()
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .hoverEnter, flags: 0x0001 | 0x0020, x: 0.5, y: 0.5, timestampUs: 5_010_000), displayBounds: bounds, now: 5.01), "VHID DT hoverEnter")
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .hoverMove, flags: 0x0001 | 0x0020, x: 0.52, y: 0.52, timestampUs: 5_015_000), displayBounds: bounds, now: 5.015), "VHID DT hoverMove")
            assertTrue(!sink.virtualHIDCalls.contains { $0.contactCount == 0 }, "Pen hover must not clear active VirtualHID contacts")

            assertTrue(engine.process(DMInputEventValue(kind: .touchMove, pointerID: 1, flags: tpFlagsBase, x: 0.4, y: 0.43, dx: 1.6, dy: 0, keycode: 0, timestampUs: 5_020_000), displayBounds: bounds, now: 5.02), "VHID DT move 1 after hover")
            assertTrue(engine.process(DMInputEventValue(kind: .touchMove, pointerID: 2, flags: tpFlagsBase | 0x0004, x: 0.45, y: 0.43, dx: 1.6, dy: 0, keycode: 0, timestampUs: 5_020_000), displayBounds: bounds, now: 5.02), "VHID DT move 2 after hover")
            assertTrue(sink.virtualHIDCalls.last?.contactCount == 2, "VHID DT 2-finger stream survives hover")

            assertTrue(engine.processPen(DMPenInputEventValue(phase: .down, flags: 0x0001 | 0x0002 | 0x0020, x: 0.52, y: 0.52, pressure: 0.7, timestampUs: 5_030_000), displayBounds: bounds, now: 5.03), "VHID DT tip contact")
            assertTrue(sink.virtualHIDCalls.last?.contactCount == 0, "Tip contact cleanly clears active VirtualHID contacts")

            // 5b: Extended/Mirror Display VirtualHID (.nativeTouch) preserves 2-finger gesture across HoverMove
            let dispSink = MockPenSink()
            dispSink.virtualHIDEnabled = true
            let dispEngine = TouchInputEngine(sink: dispSink, mode: .nativeTouch)
            dispEngine.isDrawingTabletMode = false

            let mtFlags = 0x0002 | (2 << 8)
            assertTrue(dispEngine.process(DMInputEventValue(kind: .touchDown, pointerID: 1, flags: mtFlags | 0x0001, x: 0.3, y: 0.3, timestampUs: 6_000_000), displayBounds: bounds, now: 6.0), "Display VHID down 1")
            assertTrue(dispEngine.process(DMInputEventValue(kind: .touchDown, pointerID: 2, flags: mtFlags | 0x0004, x: 0.4, y: 0.3, timestampUs: 6_000_000), displayBounds: bounds, now: 6.0), "Display VHID down 2")
            assertTrue(dispSink.virtualHIDCalls.last?.contactCount == 2, "Display VHID active 2 contacts")

            dispSink.virtualHIDCalls.removeAll()
            assertTrue(dispEngine.processPen(DMPenInputEventValue(phase: .hoverMove, flags: 0x0001, x: 0.6, y: 0.6, timestampUs: 6_010_000), displayBounds: bounds, now: 6.01), "Display pen hoverMove")
            assertTrue(!dispSink.virtualHIDCalls.contains { $0.contactCount == 0 }, "Display pen hover does not clear VirtualHID contacts")

            assertTrue(dispEngine.process(DMInputEventValue(kind: .touchMove, pointerID: 1, flags: mtFlags | 0x0001, x: 0.32, y: 0.32, timestampUs: 6_020_000), displayBounds: bounds, now: 6.02), "Display VHID move 1 continues")
            assertTrue(dispEngine.process(DMInputEventValue(kind: .touchMove, pointerID: 2, flags: mtFlags | 0x0004, x: 0.42, y: 0.32, timestampUs: 6_020_000), displayBounds: bounds, now: 6.02), "Display VHID move 2 continues")
            assertTrue(dispSink.virtualHIDCalls.last?.contactCount == 2, "Display VHID 2 contacts intact after hover")

            // 5c: ExtendedDisplay CompatibleGestures preserves active 2-finger scroll across HoverMove
            let compatSink = MockPenSink()
            let compatEngine = TouchInputEngine(sink: compatSink, mode: .compatibleGestures)
            compatEngine.isDrawingTabletMode = false
            assertTrue(compatEngine.process(DMInputEventValue(kind: .touchDown, pointerID: 1, flags: mtFlags | 0x0001, x: 0.3, y: 0.5, timestampUs: 7_000_000), displayBounds: bounds, now: 7.0), "Compat down 1")
            assertTrue(compatEngine.process(DMInputEventValue(kind: .touchDown, pointerID: 2, flags: mtFlags | 0x0004, x: 0.35, y: 0.5, timestampUs: 7_000_000), displayBounds: bounds, now: 7.0), "Compat down 2")
            assertTrue(compatEngine.process(DMInputEventValue(kind: .touchMove, pointerID: 1, flags: mtFlags | 0x0001, x: 0.3, y: 0.42, timestampUs: 7_015_000), displayBounds: bounds, now: 7.015), "Compat move 1")
            assertTrue(compatEngine.process(DMInputEventValue(kind: .touchMove, pointerID: 2, flags: mtFlags | 0x0004, x: 0.35, y: 0.42, timestampUs: 7_015_000), displayBounds: bounds, now: 7.015), "Compat move 2")
            assertTrue(compatSink.scrollCalls.contains { $0.phase == .began }, "Compat scroll started")

            assertTrue(compatEngine.processPen(DMPenInputEventValue(phase: .hoverMove, flags: 0x0001, x: 0.6, y: 0.6, timestampUs: 7_020_000), displayBounds: bounds, now: 7.02), "Compat pen hoverMove")
            assertTrue(!compatSink.scrollCalls.contains { $0.phase == .ended }, "Compat pen hover does not kill 2-finger scroll")
            assertTrue(compatEngine.process(DMInputEventValue(kind: .touchMove, pointerID: 1, flags: mtFlags | 0x0001, x: 0.3, y: 0.36, timestampUs: 7_030_000), displayBounds: bounds, now: 7.03), "Compat scroll continues after hover 1")
            assertTrue(compatEngine.process(DMInputEventValue(kind: .touchMove, pointerID: 2, flags: mtFlags | 0x0004, x: 0.35, y: 0.36, timestampUs: 7_030_000), displayBounds: bounds, now: 7.03), "Compat scroll continues after hover 2")
            assertTrue(compatEngine.processPen(DMPenInputEventValue(phase: .down, flags: 0x0001 | 0x0002, x: 0.6, y: 0.6, pressure: 0.5, timestampUs: 7_040_000), displayBounds: bounds, now: 7.04), "Compat tip contact")
            assertTrue(compatSink.scrollCalls.contains { $0.phase == .ended }, "Compat tip contact ends scroll")
        }

        // 6. HoverExit & Cancel carrying bogus (0, 0) coordinates MUST preserve last valid pen/cursor position
        //    and postTabletProximity must carry that point instead of (0, 0).
        do {
            let sink = MockPenSink()
            let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)
            let expectedPoint = CGPoint(x: 700.0, y: 520.0) // 0.6 * 1000 + 100, 0.4 * 800 + 200

            assertTrue(engine.processPen(DMPenInputEventValue(phase: .hoverMove, flags: 0x0001, x: 0.6, y: 0.4), displayBounds: bounds, now: 8.0), "HoverMove to (0.6, 0.4)")
            assertTrue(approxPoint(sink.cursor, expectedPoint), "Cursor moved to expectedPoint")
            let mappedCursor = sink.cursor!
            assertTrue(sink.proximityCalls.last?.point == mappedCursor, "Proximity enter carries entry point")

            // HoverExit with bogus (0, 0)
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .hoverExit, flags: 0, x: 0.0, y: 0.0), displayBounds: bounds, now: 8.02), "HoverExit with (0, 0)")
            assertTrue(sink.cursor == mappedCursor, "HoverExit with (0, 0) does not move cursor")
            assertTrue(sink.proximityCalls.last == MockPenSink.ProximityCall(entering: false, isEraser: false, deviceID: 1, point: mappedCursor), "Proximity exit carries last valid point")

            // Down at (0.6, 0.4) followed by HoverExit with (0, 0) releases tip at mappedCursor
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .down, flags: 0x0003, x: 0.6, y: 0.4, pressure: 0.7), displayBounds: bounds, now: 8.1), "Down at (0.6, 0.4)")
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .hoverExit, flags: 0, x: 0.0, y: 0.0), displayBounds: bounds, now: 8.12), "HoverExit while down with (0, 0)")
            assertTrue(sink.tabletPointCalls.last?.phase == .up, "HoverExit while down emits .up")
            assertTrue(sink.tabletPointCalls.last?.point == mappedCursor, "Synthesized .up stays at mappedCursor")
            assertTrue(sink.cursor == mappedCursor, "Cursor remains at mappedCursor after tip-down HoverExit")
            assertTrue(sink.proximityCalls.last?.point == mappedCursor, "Proximity exit carries mappedCursor after tip-down HoverExit")

            // Down at (0.6, 0.4) followed by Cancel with (0, 0) emits .cancel at mappedCursor
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .down, flags: 0x0003, x: 0.6, y: 0.4, pressure: 0.5), displayBounds: bounds, now: 8.2), "Down 2 at (0.6, 0.4)")
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .cancel, flags: 0, x: 0.0, y: 0.0), displayBounds: bounds, now: 8.22), "Cancel with (0, 0)")
            assertTrue(sink.tabletPointCalls.last?.phase == .cancel, "Cancel emits .cancel")
            assertTrue(sink.tabletPointCalls.last?.point == mappedCursor, "Cancel stays at mappedCursor")
            assertTrue(sink.cursor == mappedCursor, "Cursor remains at mappedCursor after Cancel")
            assertTrue(sink.proximityCalls.last?.point == mappedCursor, "Proximity exit carries mappedCursor after Cancel")
        }

        // 7. MirrorDisplay (workMode == 3) resolves pen target bounds to the selected
        //    mirrored physical display instead of falling back to main display bounds.
        do {
            let mainBounds = CGRect(x: 0, y: 0, width: 1512, height: 982)
            let secondaryMirrorBounds = CGRect(x: 1512, y: 0, width: 2560, height: 1440)
            let virtualDisplayBounds = CGRect(x: -1920, y: 0, width: 1920, height: 1200)

            let resolvedMirror = resolvePenTargetBounds(
                workMode: 3,
                isDrawingTabletSurface: false,
                mirrorPhysicalBounds: { secondaryMirrorBounds },
                virtualDisplayBounds: nil,
                mainDisplayBounds: mainBounds
            )
            assertTrue(resolvedMirror == secondaryMirrorBounds, "MirrorDisplay (workMode == 3) uses mirrored secondary physical display bounds")

            let sink = MockPenSink()
            let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)
            assertTrue(engine.processPen(
                DMPenInputEventValue(phase: .down, flags: 0x0001 | 0x0002, x: 0.5, y: 0.5, pressure: 0.5),
                displayBounds: resolvedMirror,
                now: 9.0
            ), "Pen down on mirrored secondary display")
            assertTrue(
                approxPoint(sink.tabletPointCalls.last?.point, CGPoint(x: 2792.0, y: 720.0)),
                "Mirrored secondary display maps pen coordinates into secondary bounds"
            )

            let resolvedExtended = resolvePenTargetBounds(
                workMode: 1,
                isDrawingTabletSurface: false,
                mirrorPhysicalBounds: {
                    assertTrue(false, "ExtendedDisplay must not query mirror physical bounds")
                    return secondaryMirrorBounds
                },
                virtualDisplayBounds: virtualDisplayBounds,
                mainDisplayBounds: mainBounds
            )
            assertTrue(resolvedExtended == virtualDisplayBounds, "ExtendedDisplay (workMode == 1) uses virtual display bounds")

            let resolvedTablet = resolvePenTargetBounds(
                workMode: 4,
                isDrawingTabletSurface: true,
                mirrorPhysicalBounds: { secondaryMirrorBounds },
                virtualDisplayBounds: virtualDisplayBounds,
                mainDisplayBounds: mainBounds
            )
            assertTrue(resolvedTablet == secondaryMirrorBounds, "DrawingTablet (workMode == 4) uses mirrored physical display bounds")
        }

        // 8. v1.20 Step 3: 450 ms palm-exclusion guard & kInputFlagCanvasTouch smooth magnification/pan.
        do {
            let sink = MockPenSink()
            let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)

            func singleMt(_ kind: DMInputEventValue.Kind, _ id: Int, _ x: Float, _ y: Float) -> DMInputEventValue {
                DMInputEventValue(
                    kind: kind,
                    pointerID: id,
                    flags: 0x0002 | 0x0004 | 0x0001 | (1 << 8),
                    x: x,
                    y: y
                )
            }
            func canvasMt(_ kind: DMInputEventValue.Kind, _ id: Int, _ x: Float, _ y: Float, commit: Bool, count: Int) -> DMInputEventValue {
                DMInputEventValue(
                    kind: kind,
                    pointerID: id,
                    flags: 0x0002 | 0x0020 | (commit ? 0x0004 : 0) | ((count & 0x0F) << 8),
                    x: x,
                    y: y
                )
            }

            // 8a. Residual single-finger drag is released when pen hovers in.
            assertTrue(engine.process(singleMt(.touchDown, 1, 0.2, 0.2), displayBounds: bounds, now: 1.0), "Single finger down")
            assertTrue(engine.process(singleMt(.touchMove, 1, 0.25, 0.25), displayBounds: bounds, now: 1.06), "Single finger drag")
            assertTrue(sink.mouseCalls.contains { $0.type == .leftMouseDown }, "Single drag started")

            assertTrue(engine.processPen(DMPenInputEventValue(phase: .hoverEnter, flags: 0x0001, x: 0.5, y: 0.5), displayBounds: bounds, now: 1.10), "Pen hover enter")
            assertTrue(sink.mouseCalls.last?.type == .leftMouseUp, "Residual single-finger press released on pen hover")

            // Blocked while pen active.
            sink.mouseCalls.removeAll()
            assertTrue(!engine.process(singleMt(.touchDown, 2, 0.3, 0.3), displayBounds: bounds, now: 1.12), "Single touch dropped while pen active")
            assertTrue(sink.mouseCalls.isEmpty, "No mouse event injected while pen active")

            // Pen Down -> Up at t=2.000; 449 ms blocked, 450 ms allowed; CanvasTouch & Key pass through.
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .down, flags: 0x0003, x: 0.5, y: 0.5, pressure: 0.7), displayBounds: bounds, now: 1.90), "Pen down")
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .up, flags: 0x0001, x: 0.5, y: 0.5), displayBounds: bounds, now: 2.000), "Pen up")

            assertTrue(!engine.process(singleMt(.touchDown, 3, 0.3, 0.3), displayBounds: bounds, now: 2.449), "Single touch blocked at 449 ms")
            assertTrue(sink.mouseCalls.isEmpty, "No mouse event at 449 ms")

            let keyEv = DMInputEventValue(kind: .key, flags: 0x0001, keycode: 0x2C)
            assertTrue(engine.process(keyEv, displayBounds: bounds, now: 2.449), "Key event allowed during protection window")
            assertTrue(!sink.keyCalls.isEmpty, "Key delivered during protection window")

            // 8b. kInputFlagCanvasTouch smooth magnify (began -> changed -> ended) anchored at target midpoint, no Cmd+/-/=.
            assertTrue(engine.process(canvasMt(.touchDown, 10, 0.45, 0.50, commit: false, count: 2), displayBounds: bounds, now: 2.449), "Canvas pinch down 1")
            assertTrue(engine.process(canvasMt(.touchDown, 11, 0.55, 0.50, commit: true, count: 2), displayBounds: bounds, now: 2.449), "Canvas pinch down 2")
            assertTrue(approxPoint(sink.cursor, CGPoint(x: 600.0, y: 600.0)), "Cursor anchored at two-finger center in displayBounds")
            assertTrue(engine.process(canvasMt(.touchMove, 10, 0.35, 0.50, commit: false, count: 2), displayBounds: bounds, now: 2.460), "Canvas pinch move 1")
            assertTrue(engine.process(canvasMt(.touchMove, 11, 0.65, 0.50, commit: true, count: 2), displayBounds: bounds, now: 2.460), "Canvas pinch move 2")
            assertTrue(sink.shortcutCalls.isEmpty, "Canvas touch pinch must not emit discrete Cmd+/- shortcuts")
            assertTrue(sink.magnifyCalls.count >= 2, "Smooth magnify began + changed emitted")
            assertTrue(sink.magnifyCalls[0].phase == .began && sink.magnifyCalls[1].phase == .changed && sink.magnifyCalls[1].magnification > 0.0, "Positive magnification delta")
            assertTrue(approxPoint(sink.magnifyCalls[1].point, CGPoint(x: 600.0, y: 600.0)), "Magnify centered at target display midpoint")

            assertTrue(engine.process(canvasMt(.touchUp, 10, 0.35, 0.50, commit: false, count: 1), displayBounds: bounds, now: 2.480), "Canvas pinch up 1")
            assertTrue(engine.process(canvasMt(.touchUp, 11, 0.65, 0.50, commit: true, count: 0), displayBounds: bounds, now: 2.480), "Canvas pinch up 2")
            assertTrue(sink.magnifyCalls.last?.phase == .ended, "Magnify ended cleanly on TouchUp")

            // Single-finger touch allowed at exactly 450 ms (relative to Pen Up at 2.000).
            assertTrue(engine.process(singleMt(.touchDown, 4, 0.3, 0.3), displayBounds: bounds, now: 2.450), "Single touch allowed at 450 ms")
            assertTrue(engine.process(singleMt(.touchUp, 4, 0.3, 0.3), displayBounds: bounds, now: 2.460), "Single touch up")
            assertTrue(sink.mouseCalls.contains { $0.type == .leftMouseDown } && sink.mouseCalls.contains { $0.type == .leftMouseUp }, "Single touch click works at 450 ms")

            // 8c. Canvas pan emits continuous pixel scroll, and pen Down / TouchCancel / reset() settle magnify cleanly.
            sink.scrollCalls.removeAll()
            sink.shortcutCalls.removeAll()
            assertTrue(engine.process(canvasMt(.touchDown, 20, 0.45, 0.50, commit: false, count: 2), displayBounds: bounds, now: 3.00), "Canvas pan down 1")
            assertTrue(engine.process(canvasMt(.touchDown, 21, 0.55, 0.50, commit: true, count: 2), displayBounds: bounds, now: 3.00), "Canvas pan down 2")
            assertTrue(engine.process(canvasMt(.touchMove, 20, 0.45, 0.40, commit: false, count: 2), displayBounds: bounds, now: 3.02), "Canvas pan move 1")
            assertTrue(engine.process(canvasMt(.touchMove, 21, 0.55, 0.40, commit: true, count: 2), displayBounds: bounds, now: 3.02), "Canvas pan move 2")
            assertTrue(sink.scrollCalls.contains { $0.phase == .began }, "Canvas pan emits continuous pixel scroll")
            assertTrue(sink.shortcutCalls.isEmpty, "Canvas pan emits no shortcuts")
            assertTrue(engine.process(canvasMt(.touchCancel, 20, 0.45, 0.40, commit: true, count: 0), displayBounds: bounds, now: 3.04), "Canvas pan TouchCancel")
            assertTrue(sink.scrollCalls.last?.phase == .ended, "TouchCancel ends canvas scroll cleanly")

            // Pen tip down mid-magnify emits .ended cleanly.
            sink.magnifyCalls.removeAll()
            assertTrue(engine.process(canvasMt(.touchDown, 30, 0.45, 0.50, commit: false, count: 2), displayBounds: bounds, now: 4.00), "Pinch before pen down 1")
            assertTrue(engine.process(canvasMt(.touchDown, 31, 0.55, 0.50, commit: true, count: 2), displayBounds: bounds, now: 4.00), "Pinch before pen down 2")
            assertTrue(engine.process(canvasMt(.touchMove, 30, 0.35, 0.50, commit: false, count: 2), displayBounds: bounds, now: 4.02), "Pinch move before pen down 1")
            assertTrue(engine.process(canvasMt(.touchMove, 31, 0.65, 0.50, commit: true, count: 2), displayBounds: bounds, now: 4.02), "Pinch move before pen down 2")
            assertTrue(sink.magnifyCalls.contains { $0.phase == .began } && sink.magnifyCalls.contains { $0.phase == .changed }, "Magnify active")
            assertTrue(engine.processPen(DMPenInputEventValue(phase: .down, flags: 0x0003, x: 0.5, y: 0.5, pressure: 0.5), displayBounds: bounds, now: 4.03), "Pen down mid-magnify")
            assertTrue(sink.magnifyCalls.last?.phase == .ended, "Pen down settles active magnify with .ended")
        }

        // 9. Cross-display cursor warp regression tests (physical mouse moved to another screen)
        do {
            let otherScreenCursor = CGPoint(x: -800, y: 300)
            func mtEvent(_ kind: DMInputEventValue.Kind, _ id: Int, _ x: Float, _ y: Float, commit: Bool, count: Int, canvas: Bool = false) -> DMInputEventValue {
                var flags: Int = 0x0002 | ((count & 0x0F) << 8)
                if commit { flags |= 0x0004 }
                if canvas { flags |= 0x0020 }
                return DMInputEventValue(kind: kind, pointerID: id, flags: flags, x: x, y: y, dx: 0, dy: 0, keycode: 0, timestampUs: 0)
            }
            func warmUpSecondaryCursor(engine: TouchInputEngine, sink: MockPenSink) {
                assertTrue(engine.process(mtEvent(.touchDown, 1, 0.5, 0.5, commit: true, count: 1), displayBounds: bounds, now: 10.0), "warmup down")
                assertTrue(engine.process(mtEvent(.touchUp, 1, 0.5, 0.5, commit: true, count: 0), displayBounds: bounds, now: 10.05), "warmup up")
                assertTrue(bounds.contains(sink.cursor ?? .zero), "warmup places cursor inside displayBounds")
                sink.cursor = otherScreenCursor
                sink.warpCalls.removeAll()
                sink.scrollCalls.removeAll()
                sink.shortcutCalls.removeAll()
                sink.mouseCalls.removeAll()
                sink.tabletPointCalls.removeAll()
                sink.timeline.removeAll()
            }

            // 9a. Two-finger scroll warps back before postScroll
            do {
                let sink = MockPenSink()
                let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)
                warmUpSecondaryCursor(engine: engine, sink: sink)
                assertTrue(engine.process(mtEvent(.touchDown, 1, 0.45, 0.50, commit: false, count: 2), displayBounds: bounds, now: 11.0), "2f down 1")
                assertTrue(engine.process(mtEvent(.touchDown, 2, 0.55, 0.50, commit: true, count: 2), displayBounds: bounds, now: 11.0), "2f down 2")
                assertTrue(engine.process(mtEvent(.touchMove, 1, 0.45, 0.42, commit: false, count: 2), displayBounds: bounds, now: 11.02), "2f move 1")
                assertTrue(engine.process(mtEvent(.touchMove, 2, 0.55, 0.42, commit: true, count: 2), displayBounds: bounds, now: 11.02), "2f move 2")
                assertTrue(!sink.warpCalls.isEmpty && bounds.contains(sink.warpCalls[0]), "2f scroll must warp cursor back into displayBounds")
                let warpIdx = sink.timeline.firstIndex { if case .warp = $0 { return true } else { return false } }
                let scrollIdx = sink.timeline.firstIndex { $0 == .scroll }
                assertTrue(warpIdx != nil && scrollIdx != nil && warpIdx! < scrollIdx!, "2f scroll warps before postScroll")
            }

            // 9b. Canvas two-finger scroll & legacy scroll warp back before postScroll
            do {
                let sink = MockPenSink()
                let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)
                warmUpSecondaryCursor(engine: engine, sink: sink)
                // Canvas two-finger scroll: begin sets cursor, then user moves physical mouse away mid-gesture
                assertTrue(engine.process(mtEvent(.touchDown, 1, 0.45, 0.50, commit: false, count: 2, canvas: true), displayBounds: bounds, now: 12.0), "canvas down 1")
                assertTrue(engine.process(mtEvent(.touchDown, 2, 0.55, 0.50, commit: true, count: 2, canvas: true), displayBounds: bounds, now: 12.0), "canvas down 2")
                sink.cursor = otherScreenCursor
                sink.warpCalls.removeAll()
                sink.timeline.removeAll()
                assertTrue(engine.process(mtEvent(.touchMove, 1, 0.45, 0.42, commit: false, count: 2, canvas: true), displayBounds: bounds, now: 12.02), "canvas move 1")
                assertTrue(engine.process(mtEvent(.touchMove, 2, 0.55, 0.42, commit: true, count: 2, canvas: true), displayBounds: bounds, now: 12.02), "canvas move 2")
                assertTrue(!sink.warpCalls.isEmpty && bounds.contains(sink.warpCalls[0]), "canvas 2f scroll must warp back when live cursor leaves display")
                let cWarpIdx = sink.timeline.firstIndex { if case .warp = $0 { return true } else { return false } }
                let cScrollIdx = sink.timeline.firstIndex { $0 == .scroll }
                assertTrue(cWarpIdx != nil && cScrollIdx != nil && cWarpIdx! < cScrollIdx!, "canvas scroll warps before postScroll")

                // Legacy scroll
                let legacySink = MockPenSink()
                let legacyEngine = TouchInputEngine(sink: legacySink, mode: .compatibleGestures)
                assertTrue(legacyEngine.process(DMInputEventValue(kind: .touchDown, pointerID: 0, flags: 0, x: 0.5, y: 0.5), displayBounds: bounds, now: 12.5), "legacy down")
                assertTrue(legacyEngine.process(DMInputEventValue(kind: .touchUp, pointerID: 0, flags: 0, x: 0.5, y: 0.5), displayBounds: bounds, now: 12.52), "legacy up")
                legacySink.cursor = otherScreenCursor
                legacySink.warpCalls.removeAll()
                legacySink.timeline.removeAll()
                assertTrue(legacyEngine.process(DMInputEventValue(kind: .scroll, pointerID: 0, flags: 0, x: 0.5, y: 0.5, dx: 0, dy: -0.05), displayBounds: bounds, now: 12.55), "legacy scroll")
                assertTrue(!legacySink.warpCalls.isEmpty && bounds.contains(legacySink.warpCalls[0]), "legacy scroll must warp back into displayBounds")
                let lWarpIdx = legacySink.timeline.firstIndex { if case .warp = $0 { return true } else { return false } }
                let lScrollIdx = legacySink.timeline.firstIndex { $0 == .scroll }
                assertTrue(lWarpIdx != nil && lScrollIdx != nil && lWarpIdx! < lScrollIdx!, "legacy scroll warps before postScroll")
            }

            // 9c. Two-finger pinch zoom warps back before shortcut
            do {
                let sink = MockPenSink()
                let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)
                warmUpSecondaryCursor(engine: engine, sink: sink)
                assertTrue(engine.process(mtEvent(.touchDown, 1, 0.45, 0.50, commit: false, count: 2), displayBounds: bounds, now: 13.0), "pinch down 1")
                assertTrue(engine.process(mtEvent(.touchDown, 2, 0.55, 0.50, commit: true, count: 2), displayBounds: bounds, now: 13.0), "pinch down 2")
                assertTrue(engine.process(mtEvent(.touchMove, 1, 0.35, 0.50, commit: false, count: 2), displayBounds: bounds, now: 13.02), "pinch move 1")
                assertTrue(engine.process(mtEvent(.touchMove, 2, 0.65, 0.50, commit: true, count: 2), displayBounds: bounds, now: 13.02), "pinch move 2")
                assertTrue(!sink.warpCalls.isEmpty && bounds.contains(sink.warpCalls[0]), "2f pinch must warp back into displayBounds")
                let pWarpIdx = sink.timeline.firstIndex { if case .warp = $0 { return true } else { return false } }
                let pShortcutIdx = sink.timeline.firstIndex { $0 == .shortcut }
                assertTrue(pWarpIdx != nil && pShortcutIdx != nil && pWarpIdx! < pShortcutIdx!, "pinch warps before Cmd+/- shortcut")
            }

            // 9d. Stylus pen hover/down warps back before postTabletPoint
            do {
                let sink = MockPenSink()
                let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)
                warmUpSecondaryCursor(engine: engine, sink: sink)
                assertTrue(engine.processPen(DMPenInputEventValue(phase: .down, flags: 0x0003, x: 0.4, y: 0.5, pressure: 0.6), displayBounds: bounds, now: 14.0), "pen down cross-display")
                assertTrue(!sink.warpCalls.isEmpty && bounds.contains(sink.warpCalls[0]), "pen down must warp back into displayBounds")
                let penWarpIdx = sink.timeline.firstIndex { if case .warp = $0 { return true } else { return false } }
                let penPtIdx = sink.timeline.firstIndex { if case .point = $0 { return true } else { return false } }
                assertTrue(penWarpIdx != nil && penPtIdx != nil && penWarpIdx! < penPtIdx!, "pen down warps before postTabletPoint")
            }

            // 9e. Single-finger click & drag warp back; virtualTrackpad relative move stays on other screen
            do {
                let sink = MockPenSink()
                let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)
                warmUpSecondaryCursor(engine: engine, sink: sink)
                assertTrue(engine.process(mtEvent(.touchDown, 1, 0.3, 0.4, commit: true, count: 1), displayBounds: bounds, now: 15.0), "drag down")
                assertTrue(engine.process(mtEvent(.touchMove, 1, 0.4, 0.4, commit: true, count: 1), displayBounds: bounds, now: 15.06), "drag move")
                assertTrue(!sink.warpCalls.isEmpty && bounds.contains(sink.warpCalls[0]), "single drag must warp back into displayBounds")
                assertTrue(engine.process(mtEvent(.touchUp, 1, 0.4, 0.4, commit: true, count: 0), displayBounds: bounds, now: 15.08), "drag up")

                // virtualTrackpad relative mode keeps cursor moving freely on the other screen without warping back
                let vtSink = MockPenSink()
                let vtEngine = TouchInputEngine(sink: vtSink, mode: .virtualTrackpad)
                vtSink.cursor = otherScreenCursor
                vtSink.warpCalls.removeAll()
                assertTrue(vtEngine.process(mtEvent(.touchDown, 1, 0.5, 0.5, commit: true, count: 1), displayBounds: bounds, now: 16.0), "vt down")
                assertTrue(vtEngine.process(mtEvent(.touchMove, 1, 0.55, 0.5, commit: true, count: 1), displayBounds: bounds, now: 16.02), "vt move")
                assertTrue(vtSink.warpCalls.isEmpty, "virtualTrackpad relative move must not forcibly warp back into displayBounds")
            }
        }

        print("PASS macOS stylus pen input unit tests")
    }
}
