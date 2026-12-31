import CoreGraphics
import Foundation

enum TouchInputMode: String {
    case nativeTouch
    case virtualTrackpad
    case compatibleGestures
    case singleTouchOnly
}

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

protocol TouchInputSink: AnyObject {
    func warpCursor(to point: CGPoint)
    func currentCursorLocation() -> CGPoint?
    func postMouse(type: CGEventType, at point: CGPoint, button: CGMouseButton, deltaX: Int64, deltaY: Int64, clickState: Int64)
    func postScroll(at point: CGPoint, deltaX: Int32, deltaY: Int32, phase: TouchScrollPhase, momentumPhase: TouchMomentumPhase)
    func postShortcut(keyCode: CGKeyCode, modifiers: CGEventFlags)
    func postKey(keyCode: CGKeyCode, down: Bool, modifiers: CGEventFlags, isRepeat: Bool)
    func postModifierFlags(_ modifiers: CGEventFlags, keyCode: CGKeyCode)
    func postConsumerKey(usage: UInt32, down: Bool)
    func desktopUnionBounds(fallback: CGRect) -> CGRect
    func virtualHIDAvailable(for mode: TouchInputMode) -> Bool
    func sendVirtualHID(mode: TouchInputMode, contacts: [TouchContactSample], primaryButton: Bool) -> Bool
    func resetVirtualHID()
}

struct DMInputEventValue {
    enum Kind { case touchDown, touchMove, touchUp, touchCancel, scroll, key, mouse }
    let kind: Kind
    let pointerID: Int
    let flags: Int
    let x: Float
    let y: Float
    let dx: Float
    let dy: Float
    let keycode: UInt32
    let timestampUs: UInt64

    var isMultiTouchFrame: Bool { (flags & 0x0002) != 0 }
    var isFrameCommit: Bool { (flags & 0x0004) != 0 }
    var isTrackpadSurface: Bool { (flags & 0x0008) != 0 }
}

final class MockMacSink: TouchInputSink {
    struct ScrollCall {
        let dx: Int32
        let dy: Int32
        let phase: TouchScrollPhase
        let momentumPhase: TouchMomentumPhase
    }
    struct MouseCall {
        let type: CGEventType
        let point: CGPoint
        let button: CGMouseButton
        let dx: Int64
        let dy: Int64
    }
    struct ShortcutCall {
        let keyCode: CGKeyCode
        let modifiers: CGEventFlags
    }
    var mouseCalls: [MouseCall] = []
    var scrollCalls: [ScrollCall] = []
    var shortcuts: [ShortcutCall] = []
    var cursor = CGPoint(x: 500, y: 500)

    func warpCursor(to point: CGPoint) { cursor = point }
    func currentCursorLocation() -> CGPoint? { cursor }
    func postMouse(type: CGEventType, at point: CGPoint, button: CGMouseButton, deltaX: Int64, deltaY: Int64, clickState: Int64) {
        cursor = point
        mouseCalls.append(MouseCall(type: type, point: point, button: button, dx: deltaX, dy: deltaY))
    }
    func postScroll(at point: CGPoint, deltaX: Int32, deltaY: Int32, phase: TouchScrollPhase, momentumPhase: TouchMomentumPhase) {
        scrollCalls.append(ScrollCall(dx: deltaX, dy: deltaY, phase: phase, momentumPhase: momentumPhase))
    }
    func postShortcut(keyCode: CGKeyCode, modifiers: CGEventFlags) {
        shortcuts.append(ShortcutCall(keyCode: keyCode, modifiers: modifiers))
    }
    func postKey(keyCode: CGKeyCode, down: Bool, modifiers: CGEventFlags, isRepeat: Bool) {}
    func postModifierFlags(_ modifiers: CGEventFlags, keyCode: CGKeyCode) {}
    func postConsumerKey(usage: UInt32, down: Bool) {}
    func desktopUnionBounds(fallback: CGRect) -> CGRect { fallback }
    func virtualHIDAvailable(for mode: TouchInputMode) -> Bool { false }
    func sendVirtualHID(mode: TouchInputMode, contacts: [TouchContactSample], primaryButton: Bool) -> Bool { false }
    func resetVirtualHID() {}
}

func assertTrue(_ cond: Bool, _ msg: String) {
    if !cond {
        fputs("FAIL: \(msg)\n", stderr)
        exit(1)
    }
}

func makeTp(_ kind: DMInputEventValue.Kind, id: Int, x: Float, y: Float, tUs: UInt64, commit: Bool = true) -> DMInputEventValue {
    DMInputEventValue(
        kind: kind,
        pointerID: id,
        flags: 0x0008 | 0x0002 | (commit ? 0x0004 : 0),
        x: x,
        y: y,
        dx: 1.6667,
        dy: 0,
        keycode: 0,
        timestampUs: tUs
    )
}

@main
struct TrackpadKeyboardTestMain {
    static func main() {
        // 1. HID key mapping checks
        assertTrue(HidUsageKeyMap.cgKeyCode(forHidUsage: 0x04) == 0, "HID A -> 0")
        assertTrue(HidUsageKeyMap.cgKeyCode(forHidUsage: 0x28) == 36, "HID Enter -> 36")
        assertTrue(HidUsageKeyMap.cgKeyCode(forHidUsage: 0xE3) == 55, "HID LeftCmd -> 55")
        assertTrue(HidUsageKeyMap.cgKeyCode(forHidUsage: 0x46) == 105, "HID PrintScreen -> 105")
        // F13..F20 (USB HID Page 0x07 usages 0x68..0x6F)
        let f13ToF20: [(UInt32, CGKeyCode, String)] = [
            (0x68, 105, "F13"),
            (0x69, 107, "F14"),
            (0x6A, 113, "F15"),
            (0x6B, 106, "F16"),
            (0x6C, 64, "F17"),
            (0x6D, 79, "F18"),
            (0x6E, 80, "F19"),
            (0x6F, 90, "F20"),
        ]
        for (usage, expected, name) in f13ToF20 {
            assertTrue(
                HidUsageKeyMap.cgKeyCode(forHidUsage: usage) == expected,
                "HID \(name) (0x\(String(usage, radix: 16))) -> \(expected)"
            )
        }
        // Right modifiers & Fn/Globe
        assertTrue(HidUsageKeyMap.cgKeyCode(forHidUsage: 0xE4) == 62, "HID RightCtrl -> 62")
        assertTrue(HidUsageKeyMap.cgKeyCode(forHidUsage: 0xE5) == 60, "HID RightShift -> 60")
        assertTrue(HidUsageKeyMap.cgKeyCode(forHidUsage: 0xE6) == 61, "HID RightOption -> 61")
        assertTrue(HidUsageKeyMap.cgKeyCode(forHidUsage: 0xE7) == 54, "HID RightCmd -> 54")
        assertTrue(HidUsageKeyMap.modifierBit(forHidUsage: 0xE6) == HidUsageKeyMap.modAltMask, "HID RightOption modifierBit -> modAltMask")
        assertTrue(HidUsageKeyMap.cgFlag(forModifierBit: HidUsageKeyMap.modifierBit(forHidUsage: 0xE6)) == .maskAlternate, "HID RightOption flag -> .maskAlternate")
        assertTrue(HidUsageKeyMap.cgKeyCode(forHidUsage: 0xFF) == 63, "HID Fn/Globe -> 63")

        let sink = MockMacSink()
        let tp = QuartzTrackpadSurfaceState()
        let bounds = CGRect(x: 0, y: 0, width: 1920, height: 1200)

        // 2. S-curve monotonicity
        assertTrue(tp.pointerGain(forSpeedMmS: 10) < tp.pointerGain(forSpeedMmS: 120), "S-curve rises mid")
        assertTrue(tp.pointerGain(forSpeedMmS: 500) <= 4.5, "S-curve capped at 4.5")

        // 3. Single tap + Tap-and-Drag with 150ms release grace
        _ = tp.process(makeTp(.touchDown, id: 1, x: 0.5, y: 0.5, tUs: 1_000_000), displayBounds: bounds, sink: sink, now: 1.0)
        _ = tp.process(makeTp(.touchUp, id: 1, x: 0.501, y: 0.501, tUs: 1_070_000), displayBounds: bounds, sink: sink, now: 1.07)
        assertTrue(sink.mouseCalls.count == 2 && sink.mouseCalls[0].type == .leftMouseDown && sink.mouseCalls[1].type == .leftMouseUp, "Single tap click")

        sink.mouseCalls.removeAll()
        _ = tp.process(makeTp(.touchDown, id: 1, x: 0.5, y: 0.5, tUs: 1_150_000), displayBounds: bounds, sink: sink, now: 1.15)
        _ = tp.process(makeTp(.touchMove, id: 1, x: 0.56, y: 0.52, tUs: 1_170_000), displayBounds: bounds, sink: sink, now: 1.17)
        assertTrue(sink.mouseCalls.contains { $0.type == .leftMouseDown }, "Tap-and-drag holds LeftDown")
        _ = tp.process(makeTp(.touchUp, id: 1, x: 0.56, y: 0.52, tUs: 1_200_000), displayBounds: bounds, sink: sink, now: 1.20)
        tp.tick(displayBounds: bounds, sink: sink, now: 1.26)
        assertTrue(!sink.mouseCalls.contains { $0.type == .leftMouseUp }, "Drag stays held within 150ms grace")
        tp.tick(displayBounds: bounds, sink: sink, now: 1.36)
        assertTrue(sink.mouseCalls.contains { $0.type == .leftMouseUp }, "Drag releases after 150ms grace")

        // 4. Sequential 2->1->0 right tap
        sink.mouseCalls.removeAll()
        _ = tp.process(makeTp(.touchDown, id: 1, x: 0.4, y: 0.4, tUs: 2_000_000, commit: false), displayBounds: bounds, sink: sink, now: 2.0)
        _ = tp.process(makeTp(.touchDown, id: 2, x: 0.45, y: 0.4, tUs: 2_010_000, commit: true), displayBounds: bounds, sink: sink, now: 2.01)
        _ = tp.process(makeTp(.touchUp, id: 1, x: 0.4, y: 0.4, tUs: 2_060_000, commit: false), displayBounds: bounds, sink: sink, now: 2.06)
        _ = tp.process(makeTp(.touchMove, id: 2, x: 0.45, y: 0.4, tUs: 2_060_000, commit: true), displayBounds: bounds, sink: sink, now: 2.06)
        _ = tp.process(makeTp(.touchUp, id: 2, x: 0.45, y: 0.4, tUs: 2_080_000, commit: true), displayBounds: bounds, sink: sink, now: 2.08)
        assertTrue(sink.mouseCalls.count == 2 && sink.mouseCalls[0].type == .rightMouseDown && sink.mouseCalls[1].type == .rightMouseUp, "Sequential 2->1->0 right tap")

        // 5. Pixel scroll + 120Hz momentumPhase + instant brake on TouchDown
        sink.scrollCalls.removeAll()
        _ = tp.process(makeTp(.touchDown, id: 1, x: 0.5, y: 0.8, tUs: 3_000_000, commit: false), displayBounds: bounds, sink: sink, now: 3.0)
        _ = tp.process(makeTp(.touchDown, id: 2, x: 0.55, y: 0.8, tUs: 3_000_000, commit: true), displayBounds: bounds, sink: sink, now: 3.0)
        _ = tp.process(makeTp(.touchMove, id: 1, x: 0.5, y: 0.65, tUs: 3_020_000, commit: false), displayBounds: bounds, sink: sink, now: 3.02)
        _ = tp.process(makeTp(.touchMove, id: 2, x: 0.55, y: 0.65, tUs: 3_020_000, commit: true), displayBounds: bounds, sink: sink, now: 3.02)
        _ = tp.process(makeTp(.touchMove, id: 1, x: 0.5, y: 0.50, tUs: 3_036_000, commit: false), displayBounds: bounds, sink: sink, now: 3.036)
        _ = tp.process(makeTp(.touchMove, id: 2, x: 0.55, y: 0.50, tUs: 3_036_000, commit: true), displayBounds: bounds, sink: sink, now: 3.036)
        _ = tp.process(makeTp(.touchUp, id: 1, x: 0.5, y: 0.50, tUs: 3_045_000, commit: false), displayBounds: bounds, sink: sink, now: 3.045)
        _ = tp.process(makeTp(.touchUp, id: 2, x: 0.55, y: 0.50, tUs: 3_045_000, commit: true), displayBounds: bounds, sink: sink, now: 3.045)
        assertTrue(tp.momentumActive, "Momentum launched after fast 2-finger scroll")
        tp.tick(displayBounds: bounds, sink: sink, now: 3.065)
        assertTrue(sink.scrollCalls.contains { $0.momentumPhase == .begin }, "Momentum .begin phase emitted")
        _ = tp.process(makeTp(.touchDown, id: 3, x: 0.5, y: 0.5, tUs: 3_070_000, commit: true), displayBounds: bounds, sink: sink, now: 3.070)
        assertTrue(!tp.momentumActive, "Momentum brakes instantaneously on TouchDown")
        assertTrue(sink.scrollCalls.last?.momentumPhase == .end, "Momentum .end emitted on brake")

        // 6. Three-finger swipe up -> Mission Control (via MultiFingerGestureRouter)
        sink.shortcuts.removeAll()
        struct FixedPrefs: MacTrackpadPreferencesProvider {
            func currentPreferences() -> MacTrackpadPreferences { MacTrackpadPreferences() }
        }
        final class SinkExecutor: MacSystemGestureExecutor {
            let sink: MockMacSink
            init(_ sink: MockMacSink) { self.sink = sink }
            func execute(_ action: MacSystemGestureAction) {
                switch action {
                case .missionControl: sink.postShortcut(keyCode: 126, modifiers: .maskControl)
                case .appExpose: sink.postShortcut(keyCode: 125, modifiers: .maskControl)
                case .showDesktop: sink.postShortcut(keyCode: 103, modifiers: [])
                case .spaceLeft: sink.postShortcut(keyCode: 123, modifiers: .maskControl)
                case .spaceRight: sink.postShortcut(keyCode: 124, modifiers: .maskControl)
                }
            }
        }
        tp.multiFingerRouter = MultiFingerGestureRouter(
            mode: .threeFingers,
            preferencesProvider: FixedPrefs(),
            executor: SinkExecutor(sink)
        )
        _ = tp.process(makeTp(.touchDown, id: 1, x: 0.3, y: 0.7, tUs: 4_000_000, commit: false), displayBounds: bounds, sink: sink, now: 4.0)
        _ = tp.process(makeTp(.touchDown, id: 2, x: 0.5, y: 0.7, tUs: 4_000_000, commit: false), displayBounds: bounds, sink: sink, now: 4.0)
        _ = tp.process(makeTp(.touchDown, id: 3, x: 0.7, y: 0.7, tUs: 4_000_000, commit: true), displayBounds: bounds, sink: sink, now: 4.0)
        _ = tp.process(makeTp(.touchMove, id: 1, x: 0.3, y: 0.3, tUs: 4_020_000, commit: false), displayBounds: bounds, sink: sink, now: 4.02)
        _ = tp.process(makeTp(.touchMove, id: 2, x: 0.5, y: 0.3, tUs: 4_020_000, commit: false), displayBounds: bounds, sink: sink, now: 4.02)
        _ = tp.process(makeTp(.touchMove, id: 3, x: 0.7, y: 0.3, tUs: 4_020_000, commit: true), displayBounds: bounds, sink: sink, now: 4.02)
        assertTrue(sink.shortcuts.count == 1 && sink.shortcuts[0].keyCode == 126 && sink.shortcuts[0].modifiers == .maskControl, "3-finger up -> Mission Control")
        _ = tp.process(makeTp(.touchCancel, id: 1, x: 0.3, y: 0.3, tUs: 4_030_000, commit: true), displayBounds: bounds, sink: sink, now: 4.03)

        // 7. One-Euro position filter responsiveness: steady 120Hz motion delivers >85% within 5 frames
        sink.mouseCalls.removeAll()
        _ = tp.process(makeTp(.touchDown, id: 1, x: 0.2, y: 0.5, tUs: 5_000_000), displayBounds: bounds, sink: sink, clientNow: 5.0, hostNow: 100.0)
        var lastMoveDx: Int64 = 0
        for step in 1...5 {
            let nx = Float(0.2 + Double(step) * 0.01) // 1.2mm/frame -> 144mm/s
            _ = tp.process(makeTp(.touchMove, id: 1, x: nx, y: 0.5, tUs: UInt64(5_000_000 + step * 8_333)), displayBounds: bounds, sink: sink, clientNow: 5.0 + Double(step) * 0.008333, hostNow: 100.0 + Double(step) * 0.008333)
            if let last = sink.mouseCalls.last {
                lastMoveDx = last.dx
            }
        }
        // Raw expected output at ~144mm/s (gain ~2.1): 1.2 * 6.5 * 2.1 ~= 16 px; must not attenuate to ~1-2 px.
        assertTrue(lastMoveDx >= 10, "Steady 120Hz motion unattenuated (got dx=\(lastMoveDx))")
        _ = tp.process(makeTp(.touchCancel, id: 1, x: 0.25, y: 0.5, tUs: 5_050_000), displayBounds: bounds, sink: sink, clientNow: 5.05, hostNow: 100.05)

        // 8. Mismatched clock epochs: client monotonic timestamp_us (500s) vs host tick() uptime (10s)
        sink.scrollCalls.removeAll()
        _ = tp.process(makeTp(.touchDown, id: 1, x: 0.5, y: 0.8, tUs: 500_000_000, commit: false), displayBounds: bounds, sink: sink, clientNow: 500.0, hostNow: 10.0)
        _ = tp.process(makeTp(.touchDown, id: 2, x: 0.55, y: 0.8, tUs: 500_000_000, commit: true), displayBounds: bounds, sink: sink, clientNow: 500.0, hostNow: 10.0)
        _ = tp.process(makeTp(.touchMove, id: 1, x: 0.5, y: 0.65, tUs: 500_016_000, commit: false), displayBounds: bounds, sink: sink, clientNow: 500.016, hostNow: 10.016)
        _ = tp.process(makeTp(.touchMove, id: 2, x: 0.55, y: 0.65, tUs: 500_016_000, commit: true), displayBounds: bounds, sink: sink, clientNow: 500.016, hostNow: 10.016)
        _ = tp.process(makeTp(.touchUp, id: 1, x: 0.5, y: 0.65, tUs: 500_025_000, commit: false), displayBounds: bounds, sink: sink, clientNow: 500.025, hostNow: 10.025)
        _ = tp.process(makeTp(.touchUp, id: 2, x: 0.55, y: 0.65, tUs: 500_025_000, commit: true), displayBounds: bounds, sink: sink, clientNow: 500.025, hostNow: 10.025)
        assertTrue(tp.momentumActive, "Momentum launched despite clock offset")
        tp.tick(displayBounds: bounds, sink: sink, now: 10.045)
        assertTrue(sink.scrollCalls.contains { $0.momentumPhase == .begin }, "Momentum advances on host tick clock even when client clock is +490s ahead")
        _ = tp.process(makeTp(.touchCancel, id: 1, x: 0.5, y: 0.65, tUs: 500_050_000, commit: true), displayBounds: bounds, sink: sink, clientNow: 500.05, hostNow: 10.05)

        // 9. Three-finger tap -> middle click (simultaneous + staggered + drawing tablet suppression)
        sink.mouseCalls.removeAll()
        _ = tp.process(makeTp(.touchDown, id: 1, x: 0.4, y: 0.5, tUs: 600_000_000, commit: false), displayBounds: bounds, sink: sink, clientNow: 600.0, hostNow: 20.0)
        _ = tp.process(makeTp(.touchDown, id: 2, x: 0.5, y: 0.5, tUs: 600_000_000, commit: false), displayBounds: bounds, sink: sink, clientNow: 600.0, hostNow: 20.0)
        _ = tp.process(makeTp(.touchDown, id: 3, x: 0.6, y: 0.5, tUs: 600_000_000, commit: true), displayBounds: bounds, sink: sink, clientNow: 600.0, hostNow: 20.0)
        _ = tp.process(makeTp(.touchUp, id: 1, x: 0.4, y: 0.5, tUs: 600_080_000, commit: false), displayBounds: bounds, sink: sink, clientNow: 600.08, hostNow: 20.08)
        _ = tp.process(makeTp(.touchUp, id: 2, x: 0.5, y: 0.5, tUs: 600_080_000, commit: false), displayBounds: bounds, sink: sink, clientNow: 600.08, hostNow: 20.08)
        _ = tp.process(makeTp(.touchUp, id: 3, x: 0.6, y: 0.5, tUs: 600_080_000, commit: true), displayBounds: bounds, sink: sink, clientNow: 600.08, hostNow: 20.08)
        assertTrue(
            sink.mouseCalls.count == 2
                && sink.mouseCalls[0].type == .otherMouseDown && sink.mouseCalls[0].button == .center
                && sink.mouseCalls[1].type == .otherMouseUp && sink.mouseCalls[1].button == .center,
            "Trackpad surface simultaneous 3-finger tap emits center middle click"
        )

        sink.mouseCalls.removeAll()
        tp.suppressTapAndSystemGestures = true
        _ = tp.process(makeTp(.touchDown, id: 1, x: 0.4, y: 0.5, tUs: 601_000_000, commit: false), displayBounds: bounds, sink: sink, clientNow: 601.0, hostNow: 21.0)
        _ = tp.process(makeTp(.touchDown, id: 2, x: 0.5, y: 0.5, tUs: 601_000_000, commit: false), displayBounds: bounds, sink: sink, clientNow: 601.0, hostNow: 21.0)
        _ = tp.process(makeTp(.touchDown, id: 3, x: 0.6, y: 0.5, tUs: 601_000_000, commit: true), displayBounds: bounds, sink: sink, clientNow: 601.0, hostNow: 21.0)
        _ = tp.process(makeTp(.touchUp, id: 1, x: 0.4, y: 0.5, tUs: 601_080_000, commit: false), displayBounds: bounds, sink: sink, clientNow: 601.08, hostNow: 21.08)
        _ = tp.process(makeTp(.touchUp, id: 2, x: 0.5, y: 0.5, tUs: 601_080_000, commit: false), displayBounds: bounds, sink: sink, clientNow: 601.08, hostNow: 21.08)
        _ = tp.process(makeTp(.touchUp, id: 3, x: 0.6, y: 0.5, tUs: 601_080_000, commit: true), displayBounds: bounds, sink: sink, clientNow: 601.08, hostNow: 21.08)
        assertTrue(sink.mouseCalls.isEmpty, "Drawing tablet suppression blocks trackpad 3-finger tap middle click")

        print("PASS macOS trackpad & HID keyboard unit tests")
    }
}
