import CoreGraphics

struct TouchContactSample: Equatable {
    let id: Int
    let x: Float
    let y: Float
}

enum TouchScrollPhase: Equatable {
    case began
    case changed
    case ended
}

enum TouchMomentumPhase: Equatable {
    case none
    case begin
    case continuous
    case end
}

enum TouchGesturePhase: Equatable {
    case began
    case changed
    case ended
}

protocol TouchInputSink: AnyObject {
    func warpCursor(to point: CGPoint)
    func currentCursorLocation() -> CGPoint?
    func postMouse(
        type: CGEventType,
        at point: CGPoint,
        button: CGMouseButton,
        deltaX: Int64,
        deltaY: Int64,
        clickState: Int64
    )
    func postMouseButton(
        type: CGEventType,
        at point: CGPoint,
        button: CGMouseButton,
        buttonNumber: Int64,
        deltaX: Int64,
        deltaY: Int64,
        clickState: Int64
    )
    func postScroll(
        at point: CGPoint,
        deltaX: Int32,
        deltaY: Int32,
        phase: TouchScrollPhase,
        momentumPhase: TouchMomentumPhase
    )
    func postScrollUnits(
        at point: CGPoint,
        deltaX: Int32,
        deltaY: Int32,
        unit: CGScrollEventUnit
    )
    func postMagnify(
        at point: CGPoint,
        magnification: Double,
        phase: TouchGesturePhase
    )
    func postShortcut(keyCode: CGKeyCode, modifiers: CGEventFlags)
    func postKey(keyCode: CGKeyCode, down: Bool, modifiers: CGEventFlags, isRepeat: Bool)
    func postModifierFlags(_ modifiers: CGEventFlags, keyCode: CGKeyCode)
    func postConsumerKey(usage: UInt32, down: Bool)
    func desktopUnionBounds(fallback: CGRect) -> CGRect
    func displayBounds(containing point: CGPoint, fallback: CGRect) -> CGRect
    func primaryDisplayBounds(fallback: CGRect) -> CGRect
    func virtualHIDAvailable(for mode: TouchInputMode) -> Bool
    func sendVirtualHID(mode: TouchInputMode, contacts: [TouchContactSample], primaryButton: Bool) -> Bool
    func resetVirtualHID()
    func postTabletProximity(entering: Bool, isEraser: Bool, deviceID: UInt64, at point: CGPoint)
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
    )
}

extension TouchInputSink {
    func postMouseButton(
        type: CGEventType,
        at point: CGPoint,
        button: CGMouseButton,
        buttonNumber: Int64,
        deltaX: Int64,
        deltaY: Int64,
        clickState: Int64
    ) {
        postMouse(
            type: type,
            at: point,
            button: button,
            deltaX: deltaX,
            deltaY: deltaY,
            clickState: clickState
        )
    }
    func postScroll(at point: CGPoint, deltaX: Int32, deltaY: Int32, phase: TouchScrollPhase) {
        postScroll(at: point, deltaX: deltaX, deltaY: deltaY, phase: phase, momentumPhase: .none)
    }
    func postScrollUnits(at point: CGPoint, deltaX: Int32, deltaY: Int32, unit: CGScrollEventUnit) {
        postScroll(at: point, deltaX: deltaX, deltaY: deltaY, phase: .changed, momentumPhase: .none)
    }
    func displayBounds(containing point: CGPoint, fallback: CGRect) -> CGRect {
        desktopUnionBounds(fallback: fallback)
    }
    func primaryDisplayBounds(fallback: CGRect) -> CGRect { fallback }
    func postMagnify(at point: CGPoint, magnification: Double, phase: TouchGesturePhase) {}
    func postKey(keyCode: CGKeyCode, down: Bool, modifiers: CGEventFlags, isRepeat: Bool) {}
    func postModifierFlags(_ modifiers: CGEventFlags, keyCode: CGKeyCode) {}
    func postConsumerKey(usage: UInt32, down: Bool) {}
    func postTabletProximity(entering: Bool, isEraser: Bool, deviceID: UInt64, at point: CGPoint) {}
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
    ) {}
}
