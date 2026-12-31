import AppKit
import CoreGraphics
import Foundation

// Stub DisplayInventory required by LiveTouchInputSink.swift
enum DisplayInventory {
    static func onlineDisplayIDs() -> [CGDirectDisplayID] { [] }
}

private func check(_ condition: @autoclosure () -> Bool, _ message: String) {
    if !condition() {
        fputs("FAIL: \(message)\n", stderr)
        exit(1)
    }
}

private final class RecordingMouseSink: TouchInputSink {
    struct MouseEvent: Equatable {
        let type: CGEventType
        let point: CGPoint
        let button: CGMouseButton
        let buttonNumber: Int64
        let deltaX: Int64
        let deltaY: Int64
        let clickState: Int64
    }

    struct ScrollEvent: Equatable {
        let point: CGPoint
        let deltaX: Int32
        let deltaY: Int32
        let unit: CGScrollEventUnit
    }

    var cursor: CGPoint?
    var unionBounds = CGRect(x: 0, y: 0, width: 3840, height: 1080)
    var primaryBounds = CGRect(x: 0, y: 0, width: 1920, height: 1080)
    var mouseEvents: [MouseEvent] = []
    var scrollEvents: [ScrollEvent] = []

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
        postMouseButton(
            type: type,
            at: point,
            button: button,
            buttonNumber: Int64(button.rawValue),
            deltaX: deltaX,
            deltaY: deltaY,
            clickState: clickState
        )
    }
    func postMouseButton(
        type: CGEventType,
        at point: CGPoint,
        button: CGMouseButton,
        buttonNumber: Int64,
        deltaX: Int64,
        deltaY: Int64,
        clickState: Int64
    ) {
        cursor = point
        mouseEvents.append(MouseEvent(
            type: type,
            point: point,
            button: button,
            buttonNumber: buttonNumber,
            deltaX: deltaX,
            deltaY: deltaY,
            clickState: clickState
        ))
    }
    func postScroll(
        at point: CGPoint,
        deltaX: Int32,
        deltaY: Int32,
        phase: TouchScrollPhase,
        momentumPhase: TouchMomentumPhase
    ) {
        scrollEvents.append(ScrollEvent(point: point, deltaX: deltaX, deltaY: deltaY, unit: .pixel))
    }
    func postScrollUnits(
        at point: CGPoint,
        deltaX: Int32,
        deltaY: Int32,
        unit: CGScrollEventUnit
    ) {
        scrollEvents.append(ScrollEvent(point: point, deltaX: deltaX, deltaY: deltaY, unit: unit))
    }
    func postShortcut(keyCode: CGKeyCode, modifiers: CGEventFlags) {}
    func desktopUnionBounds(fallback: CGRect) -> CGRect { unionBounds }
    func primaryDisplayBounds(fallback: CGRect) -> CGRect { primaryBounds }
    func virtualHIDAvailable(for mode: TouchInputMode) -> Bool { false }
    func sendVirtualHID(mode: TouchInputMode, contacts: [TouchContactSample], primaryButton: Bool) -> Bool { false }
    func resetVirtualHID() {}
}

private func makeMouseEvent(
    action: DMMouseAction,
    flags: Int = 0,
    x: Float = 0,
    y: Float = 0,
    dx: Float = 0,
    dy: Float = 0,
    keycode: UInt32 = 0,
    timestampUs: UInt64 = 0
) -> DMInputEventValue {
    DMInputEventValue(
        kind: .mouse,
        pointerID: action.rawValue,
        flags: flags,
        x: x,
        y: y,
        dx: dx,
        dy: dy,
        keycode: keycode,
        timestampUs: timestampUs
    )
}

private func testWireDecoding() {
    var raw = DMInputEvent()
    raw.kind = 8
    raw.pointer_id = 2
    raw.flags = Int32(DMInputEventValue.mouseFlagHasPosition | DMInputEventValue.mouseFlagPrimaryScreen)
    raw.x = 0.25
    raw.y = 0.75
    raw.dx = 10
    raw.dy = -5
    raw.keycode = 4
    raw.timestamp_us = 123_456

    let val = DMInputEventValue(raw)
    check(val.kind == .mouse, "raw kind=8 must decode to .mouse")
    check(val.mouseAction == .buttonDown, "pointer_id=2 must decode to .buttonDown")
    check(val.mouseButton == .back, "keycode=4 must decode to .back")
    check(!val.isMouseRelative, "Relative flag should be false")
    check(val.mouseHasPosition, "HasPosition flag should be true")
    check(!val.isMouseSmoothScroll, "SmoothScroll flag should be false")
    check(val.isMousePrimaryScreen, "PrimaryScreen flag should be true")
    check(val.mouseButton?.buttonNumber == 3, "Back buttonNumber must be 3")
    check(DMMouseButton.forward.buttonNumber == 4, "Forward buttonNumber must be 4")
    print("PASS DMInputEvent kind=8 mouse wire decoding")
}

private func testRelativeAndAbsoluteMove() {
    let sink = RecordingMouseSink()
    sink.cursor = CGPoint(x: 100, y: 200)
    let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures, hostPointerSpeedGain: 1.5)
    let secondary = CGRect(x: 1920, y: 0, width: 1920, height: 1080)

    // Relative move works even when displayBounds is .zero (Keyboard & Trackpad mode).
    check(
        engine.process(
            makeMouseEvent(action: .move, flags: DMInputEventValue.mouseFlagRelative, dx: 20, dy: -10),
            displayBounds: .zero,
            now: 1.0
        ),
        "Relative move must succeed with empty displayBounds"
    )
    check(sink.mouseEvents.count == 1, "Expected 1 mouseMoved event")
    check(sink.mouseEvents[0].type == .mouseMoved, "Expected .mouseMoved")
    check(sink.mouseEvents[0].point == CGPoint(x: 130, y: 185), "Expected scaled relative target (130,185), got \(sink.mouseEvents[0].point)")
    check(sink.mouseEvents[0].deltaX == 30 && sink.mouseEvents[0].deltaY == -15, "Expected scaled deltas (30,-15)")

    // Relative move clamps to desktopUnionBounds.
    check(
        engine.process(
            makeMouseEvent(action: .move, flags: DMInputEventValue.mouseFlagRelative, dx: 10_000, dy: 10_000),
            displayBounds: .zero,
            now: 1.01
        ),
        "Clamped relative move must succeed"
    )
    check(sink.mouseEvents.last?.point == CGPoint(x: 3839, y: 1079), "Relative move must clamp to unionBounds")

    // Absolute move maps to secondary displayBounds when PrimaryScreen flag is unset.
    check(
        engine.process(
            makeMouseEvent(action: .move, flags: 0, x: 0.5, y: 0.5),
            displayBounds: secondary,
            now: 1.02
        ),
        "Absolute move on secondary display must succeed"
    )
    check(sink.mouseEvents.last?.point == CGPoint(x: 2880, y: 540), "Expected secondary center (2880,540)")

    // Absolute move with PrimaryScreen flag maps to primaryBounds.
    check(
        engine.process(
            makeMouseEvent(action: .move, flags: DMInputEventValue.mouseFlagPrimaryScreen, x: 0.5, y: 0.25),
            displayBounds: secondary,
            now: 1.03
        ),
        "Absolute move with PrimaryScreen flag must succeed"
    )
    check(sink.mouseEvents.last?.point == CGPoint(x: 960, y: 270), "Expected primary (960,270)")

    // Absolute move with empty displayBounds falls back to primaryBounds.
    check(
        engine.process(
            makeMouseEvent(action: .move, flags: 0, x: 0.25, y: 0.5),
            displayBounds: .zero,
            now: 1.04
        ),
        "Absolute move with empty displayBounds must fall back to primaryBounds"
    )
    check(sink.mouseEvents.last?.point == CGPoint(x: 480, y: 540), "Expected primary fallback (480,540)")

    print("PASS external mouse relative & absolute movement")
}

private func testButtonsDragAndMultiClick() {
    let sink = RecordingMouseSink()
    sink.cursor = CGPoint(x: 300, y: 300)
    let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)
    let bounds = CGRect(x: 0, y: 0, width: 1920, height: 1080)

    // Left down -> drag -> up.
    check(engine.process(makeMouseEvent(action: .buttonDown, keycode: 1), displayBounds: bounds, now: 10.0), "left down")
    check(engine.process(makeMouseEvent(action: .move, flags: DMInputEventValue.mouseFlagRelative, dx: 15, dy: 5), displayBounds: bounds, now: 10.05), "left drag")
    check(engine.process(makeMouseEvent(action: .buttonUp, keycode: 1), displayBounds: bounds, now: 10.10), "left up")
    check(sink.mouseEvents[0].type == .leftMouseDown && sink.mouseEvents[0].clickState == 1, "leftDown clickState=1")
    check(sink.mouseEvents[1].type == .leftMouseDragged, "left move while held must post .leftMouseDragged")
    check(sink.mouseEvents[2].type == .leftMouseUp && sink.mouseEvents[2].clickState == 1, "leftUp clickState=1")

    // Double-click and triple-click within 0.5s and 4pt.
    sink.cursor = CGPoint(x: 300, y: 300)
    sink.mouseEvents.removeAll()
    check(engine.process(makeMouseEvent(action: .buttonDown, keycode: 1), displayBounds: bounds, now: 12.00), "click1 down")
    check(engine.process(makeMouseEvent(action: .buttonUp, keycode: 1), displayBounds: bounds, now: 12.02), "click1 up")
    check(sink.mouseEvents[0].clickState == 1 && sink.mouseEvents[1].clickState == 1, "first click must be clickState=1")

    sink.cursor = CGPoint(x: 302, y: 302) // within 4pt (hypot ~2.83)
    check(engine.process(makeMouseEvent(action: .buttonDown, keycode: 1), displayBounds: bounds, now: 12.30), "double down")
    check(engine.process(makeMouseEvent(action: .buttonUp, keycode: 1), displayBounds: bounds, now: 12.32), "double up")
    check(sink.mouseEvents[2].clickState == 2 && sink.mouseEvents[3].clickState == 2, "second click within 0.5s/4pt must be clickState=2")

    check(engine.process(makeMouseEvent(action: .buttonDown, keycode: 1), displayBounds: bounds, now: 12.50), "triple down")
    check(engine.process(makeMouseEvent(action: .buttonUp, keycode: 1), displayBounds: bounds, now: 12.52), "triple up")
    check(sink.mouseEvents[4].clickState == 3 && sink.mouseEvents[5].clickState == 3, "third click must be clickState=3")

    // Moving > 4pt resets clickState to 1.
    sink.cursor = CGPoint(x: 325, y: 305)
    check(engine.process(makeMouseEvent(action: .buttonDown, keycode: 1), displayBounds: bounds, now: 12.60), "far down")
    check(sink.mouseEvents[6].clickState == 1, "click >4pt away must reset clickState to 1")
    check(engine.process(makeMouseEvent(action: .buttonUp, keycode: 1), displayBounds: bounds, now: 12.62), "far up")

    // Waiting > 0.5s resets clickState to 1.
    check(engine.process(makeMouseEvent(action: .buttonDown, keycode: 1), displayBounds: bounds, now: 13.20), "late down")
    check(sink.mouseEvents[8].clickState == 1, "click >0.5s later must reset clickState to 1")
    check(engine.process(makeMouseEvent(action: .buttonUp, keycode: 1), displayBounds: bounds, now: 13.22), "late up")

    // Right, Middle, Back (buttonNumber=3), Forward (buttonNumber=4).
    let expected: [(UInt32, CGEventType, CGEventType, CGEventType, Int64)] = [
        (2, .rightMouseDown, .rightMouseDragged, .rightMouseUp, 1),
        (3, .otherMouseDown, .otherMouseDragged, .otherMouseUp, 2),
        (4, .otherMouseDown, .otherMouseDragged, .otherMouseUp, 3),
        (5, .otherMouseDown, .otherMouseDragged, .otherMouseUp, 4),
    ]
    for (id, downType, dragType, upType, btnNum) in expected {
        sink.mouseEvents.removeAll()
        check(engine.process(makeMouseEvent(action: .buttonDown, keycode: id), displayBounds: bounds, now: 20.0 + Double(id)), "btn \(id) down")
        check(engine.process(makeMouseEvent(action: .move, flags: DMInputEventValue.mouseFlagRelative, dx: 2, dy: 0), displayBounds: bounds, now: 20.02 + Double(id)), "btn \(id) drag")
        check(engine.process(makeMouseEvent(action: .buttonUp, keycode: id), displayBounds: bounds, now: 20.04 + Double(id)), "btn \(id) up")
        check(sink.mouseEvents.count == 3, "btn \(id) expected 3 events")
        check(sink.mouseEvents[0].type == downType && sink.mouseEvents[0].buttonNumber == btnNum, "btn \(id) down mismatch")
        check(sink.mouseEvents[1].type == dragType && sink.mouseEvents[1].buttonNumber == btnNum, "btn \(id) drag mismatch")
        check(sink.mouseEvents[2].type == upType && sink.mouseEvents[2].buttonNumber == btnNum, "btn \(id) up mismatch")
    }

    // Held button mask on Move (bit3 = Back) when pressedMouseButtons is empty.
    sink.mouseEvents.removeAll()
    check(
        engine.process(
            makeMouseEvent(action: .move, flags: DMInputEventValue.mouseFlagRelative, dx: 5, dy: 5, keycode: 1 << 3),
            displayBounds: bounds,
            now: 30.0
        ),
        "held mask move"
    )
    check(sink.mouseEvents[0].type == .otherMouseDragged && sink.mouseEvents[0].buttonNumber == 3,
          "held mask bit3 must emit otherMouseDragged buttonNumber=3")

    // ButtonDown with HasPosition moves to normalized coordinates.
    sink.mouseEvents.removeAll()
    check(
        engine.process(
            makeMouseEvent(action: .buttonDown, flags: DMInputEventValue.mouseFlagHasPosition, x: 0.5, y: 0.25, keycode: 2),
            displayBounds: bounds,
            now: 31.0
        ),
        "positioned right down"
    )
    check(sink.mouseEvents[0].point == CGPoint(x: 960, y: 270), "HasPosition right down must map to (960,270)")
    check(engine.process(makeMouseEvent(action: .buttonUp, keycode: 2), displayBounds: bounds, now: 31.05), "right up")

    print("PASS external mouse buttons, drag, Back/Forward, and multi-click")
}

private func testScrollAndReleaseAllAndReset() {
    let sink = RecordingMouseSink()
    sink.cursor = CGPoint(x: 400, y: 300)
    let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)
    let bounds = CGRect(x: 0, y: 0, width: 1920, height: 1080)

    // Discrete line scroll.
    check(
        engine.process(
            makeMouseEvent(action: .scroll, flags: 0, dx: 0, dy: -3),
            displayBounds: bounds,
            now: 40.0
        ),
        "discrete scroll"
    )
    check(sink.scrollEvents.count == 1, "expected 1 scroll event")
    check(sink.scrollEvents[0].unit == .line && sink.scrollEvents[0].deltaY == -3 && sink.scrollEvents[0].point == CGPoint(x: 400, y: 300),
          "discrete scroll must use .line units at cursor")

    // Smooth pixel scroll with HasPosition.
    check(
        engine.process(
            makeMouseEvent(
                action: .scroll,
                flags: DMInputEventValue.mouseFlagSmoothScroll | DMInputEventValue.mouseFlagHasPosition,
                x: 0.5,
                y: 0.5,
                dx: 12,
                dy: -24
            ),
            displayBounds: bounds,
            now: 40.05
        ),
        "smooth scroll"
    )
    check(sink.scrollEvents[1].unit == .pixel && sink.scrollEvents[1].deltaX == 12 && sink.scrollEvents[1].deltaY == -24 && sink.scrollEvents[1].point == CGPoint(x: 960, y: 540),
          "smooth scroll must use .pixel units at mapped position")

    // Huge / non-finite deltas clamp safely without overflowing.
    check(
        engine.process(
            makeMouseEvent(action: .scroll, flags: DMInputEventValue.mouseFlagSmoothScroll, dx: Float.greatestFiniteMagnitude, dy: -Float.greatestFiniteMagnitude),
            displayBounds: bounds,
            now: 40.1
        ),
        "huge scroll must clamp safely"
    )
    check(sink.scrollEvents[2].deltaX > 0 && sink.scrollEvents[2].deltaY < 0, "huge clamped scroll preserves sign")
    check(!engine.process(makeMouseEvent(action: .scroll, flags: 0, dx: Float.nan, dy: Float.infinity), displayBounds: bounds, now: 40.12),
          "NaN/Inf scroll must clamp to 0 and return false")

    // ReleaseAll releases all held buttons.
    sink.mouseEvents.removeAll()
    _ = engine.process(makeMouseEvent(action: .buttonDown, keycode: 1), displayBounds: bounds, now: 41.0)
    _ = engine.process(makeMouseEvent(action: .buttonDown, keycode: 4), displayBounds: bounds, now: 41.01)
    sink.mouseEvents.removeAll()
    check(engine.process(makeMouseEvent(action: .releaseAll), displayBounds: bounds, now: 41.05), "releaseAll")
    check(sink.mouseEvents.count == 2, "releaseAll must release both held buttons")
    check(sink.mouseEvents[0].type == .leftMouseUp && sink.mouseEvents[1].type == .otherMouseUp && sink.mouseEvents[1].buttonNumber == 3,
          "releaseAll must emit leftMouseUp and Back otherMouseUp")

    // reset() releases all held buttons cleanly.
    _ = engine.process(makeMouseEvent(action: .buttonDown, keycode: 2), displayBounds: bounds, now: 42.0)
    _ = engine.process(makeMouseEvent(action: .buttonDown, keycode: 5), displayBounds: bounds, now: 42.01)
    sink.mouseEvents.removeAll()
    engine.reset(displayBounds: bounds)
    check(sink.mouseEvents.count == 2, "reset() must release both held buttons")
    check(sink.mouseEvents[0].type == .rightMouseUp && sink.mouseEvents[1].type == .otherMouseUp && sink.mouseEvents[1].buttonNumber == 4,
          "reset() must emit rightMouseUp and Forward otherMouseUp")

    // Bottom-edge Dock push: absolute move near bottom (y >= 0.992) snaps to maxY-1 and emits positive downward deltaY.
    engine.enableDockEdgeNudge = false
    sink.cursor = CGPoint(x: 500, y: 1079)
    sink.mouseEvents.removeAll()
    check(
        engine.process(makeMouseEvent(action: .move, flags: 0, x: 0.5, y: 0.995), displayBounds: bounds, now: 43.0),
        "bottom-edge absolute move must succeed"
    )
    check(sink.mouseEvents.last?.point.y == 1079, "y >= 0.992 must snap to bottom edge maxY-1 (1079)")
    check((sink.mouseEvents.last?.deltaY ?? 0) >= 12, "bottom-edge move must emit positive downward deltaY for Dock reveal")

    // Fractional smooth scroll accumulates instead of dropping sub-1 deltas.
    sink.scrollEvents.removeAll()
    check(!engine.process(makeMouseEvent(action: .scroll, flags: DMInputEventValue.mouseFlagSmoothScroll, dx: 0, dy: -0.6), displayBounds: bounds, now: 44.0),
          "first -0.6 pixel scroll should accumulate remainder")
    check(engine.process(makeMouseEvent(action: .scroll, flags: DMInputEventValue.mouseFlagSmoothScroll, dx: 0, dy: -0.6), displayBounds: bounds, now: 44.02),
          "second -0.6 pixel scroll should emit -1")
    check(sink.scrollEvents.last?.deltaY == -1, "accumulated fractional scroll must emit -1")

    // Discrete wheel sub-1 notch (>=0.25) still emits ±1 line immediately.
    sink.scrollEvents.removeAll()
    check(engine.process(makeMouseEvent(action: .scroll, flags: 0, dx: 0, dy: -0.5), displayBounds: bounds, now: 44.1),
          "discrete wheel notch should not be dropped")
    check(sink.scrollEvents.last?.unit == .line && sink.scrollEvents.last?.deltaY == -1,
          "discrete wheel notch must emit -1 line")

    print("PASS external mouse scroll, Dock edge push, ReleaseAll, and reset safety")
}

@main
private enum MouseInputTest {
    static func main() {
        testWireDecoding()
        testRelativeAndAbsoluteMove()
        testButtonsDragAndMultiClick()
        testScrollAndReleaseAllAndReset()
    }
}
