import AppKit
import CoreGraphics
import Foundation

// Stub DisplayInventory required by LiveTouchInputSink.swift
enum DisplayInventory {
    static func onlineDisplayIDs() -> [UInt32] { [] }
}

private func assertTrue(_ cond: Bool, _ msg: String) {
    if !cond {
        fputs("FAIL: \(msg)\n", stderr)
        exit(1)
    }
}

private final class StubPrefsProvider: MacTrackpadPreferencesProvider {
    var prefs: MacTrackpadPreferences
    init(_ prefs: MacTrackpadPreferences) { self.prefs = prefs }
    func currentPreferences() -> MacTrackpadPreferences { prefs }
}

private final class RecordingGestureExecutor: MacSystemGestureExecutor {
    var actions: [MacSystemGestureAction] = []
    func execute(_ action: MacSystemGestureAction) {
        actions.append(action)
    }
}

private final class RecordingTouchSink: TouchInputSink {
    struct MouseEvent {
        let type: CGEventType
        let point: CGPoint
        let button: CGMouseButton
    }
    struct HidFrame {
        let mode: TouchInputMode
        let contacts: [TouchContactSample]
        let primaryButton: Bool
    }

    var cursor = CGPoint(x: 500, y: 400)
    var mouseEvents: [MouseEvent] = []
    var hidFrames: [HidFrame] = []
    var shortcuts: [(CGKeyCode, CGEventFlags)] = []
    var hidAvailableModes: Set<TouchInputMode> = []

    func warpCursor(to point: CGPoint) { cursor = point }
    func currentCursorLocation() -> CGPoint? { cursor }
    func postMouse(type: CGEventType, at point: CGPoint, button: CGMouseButton, deltaX: Int64, deltaY: Int64, clickState: Int64) {
        cursor = point
        mouseEvents.append(MouseEvent(type: type, point: point, button: button))
    }
    func postScroll(at point: CGPoint, deltaX: Int32, deltaY: Int32, phase: TouchScrollPhase, momentumPhase: TouchMomentumPhase) {}
    func postShortcut(keyCode: CGKeyCode, modifiers: CGEventFlags) {
        shortcuts.append((keyCode, modifiers))
    }
    func desktopUnionBounds(fallback: CGRect) -> CGRect { fallback }
    func virtualHIDAvailable(for mode: TouchInputMode) -> Bool {
        hidAvailableModes.contains(mode)
    }
    func sendVirtualHID(mode: TouchInputMode, contacts: [TouchContactSample], primaryButton: Bool) -> Bool {
        hidFrames.append(HidFrame(mode: mode, contacts: contacts, primaryButton: primaryButton))
        return true
    }
    func resetVirtualHID() {}
}

private func makeDisplayTouch(
    _ kind: DMInputEventValue.Kind,
    id: Int,
    x: Float,
    y: Float,
    tUs: UInt64,
    commit: Bool,
    count: Int = 0,
    trackpadSurface: Bool = false
) -> DMInputEventValue {
    let flags = 0x0002
        | (commit ? 0x0004 : 0)
        | (trackpadSurface ? 0x0008 : 0)
        | ((count & 0x0F) << 8)
    return DMInputEventValue(
        kind: kind,
        pointerID: id,
        flags: flags,
        x: x,
        y: y,
        dx: trackpadSurface ? 1.6667 : 0,
        dy: 0,
        keycode: 0,
        timestampUs: tUs
    )
}

private func sendFrame(
    _ engine: TouchInputEngine,
    bounds: CGRect,
    kind: DMInputEventValue.Kind,
    points: [(Int, Float, Float)],
    tUs: UInt64,
    trackpadSurface: Bool = false
) {
    let now = TimeInterval(tUs) * 1.0e-6
    for (idx, pt) in points.enumerated() {
        let isLast = (idx == points.count - 1)
        _ = engine.process(
            makeDisplayTouch(
                kind,
                id: pt.0,
                x: pt.1,
                y: pt.2,
                tUs: tUs,
                commit: isLast,
                count: kind == .touchUp ? max(0, points.count - idx - 1) : points.count,
                trackpadSurface: trackpadSurface
            ),
            displayBounds: bounds,
            now: now
        )
    }
}

@main
struct MultiFingerGestureTestMain {
    static func main() {
        let bounds = CGRect(x: 0, y: 0, width: 1920, height: 1200)

        // 1. .auto policy resolution: 3-finger drag + 4-finger Mission Control vs default
        do {
            let dragPrefs = MacTrackpadPreferences(threeFingerDrag: true)
            let p1 = ResolvedMultiFingerPolicy.resolve(mode: .auto, preferences: dragPrefs)
            assertTrue(p1.threeFingerDragEnabled, ".auto detects TrackpadThreeFingerDrag -> 3-finger drag enabled")
            assertTrue(p1.systemGestureFingers == [4], ".auto detects TrackpadThreeFingerDrag -> 4-finger system gestures")

            let fourOnlyPrefs = MacTrackpadPreferences(
                threeFingerDrag: false,
                threeFingerVertSwipe: 0,
                fourFingerVertSwipe: 2
            )
            let p2 = ResolvedMultiFingerPolicy.resolve(mode: .auto, preferences: fourOnlyPrefs)
            assertTrue(p2.threeFingerDragEnabled && p2.systemGestureFingers == [4], ".auto detects 4-finger-only Mission Control")

            let defaultPrefs = MacTrackpadPreferences()
            let p3 = ResolvedMultiFingerPolicy.resolve(mode: .auto, preferences: defaultPrefs)
            assertTrue(!p3.threeFingerDragEnabled && p3.systemGestureFingers == [3, 4], ".auto default allows 3 or 4 fingers")
        }

        // 2. 45ms stabilization window: 3 fingers land, 4th lands at +20ms -> upgrades smoothly to 4-finger Mission Control with ZERO 3-finger drag
        do {
            let prefs = StubPrefsProvider(MacTrackpadPreferences(threeFingerDrag: true))
            let exec = RecordingGestureExecutor()
            let router = MultiFingerGestureRouter(mode: .auto, preferencesProvider: prefs, executor: exec)

            let s1 = router.processFrame(contactCount: 3, centroidX: 0.5, centroidY: 0.6, timestamp: 1.000, allowThreeFingerDrag: true)
            assertTrue(s1 == .pendingStabilization, "3 fingers down enters stabilization window")
            let s2 = router.processFrame(contactCount: 3, centroidX: 0.5, centroidY: 0.58, timestamp: 1.015, allowThreeFingerDrag: true)
            assertTrue(s2 == .pendingStabilization, "3 fingers moving within 45ms stays pending (no premature 3-finger drag)")
            let s3 = router.processFrame(contactCount: 4, centroidX: 0.5, centroidY: 0.58, timestamp: 1.020, allowThreeFingerDrag: true)
            assertTrue(s3 == .pendingStabilization, "4th finger lands at +20ms and upgrades smoothly")
            let s4 = router.processFrame(contactCount: 4, centroidX: 0.5, centroidY: 0.45, timestamp: 1.050, allowThreeFingerDrag: true)
            assertTrue(s4 == .triggered(.missionControl), "4-finger swipe up triggers Mission Control")
            assertTrue(exec.actions == [.missionControl], "Executor received .missionControl once")

            // Sequential 4->3->2->1->0 lift must remain in cooldown with zero stray actions
            let s5 = router.processFrame(contactCount: 3, centroidX: 0.5, centroidY: 0.30, timestamp: 1.060, allowThreeFingerDrag: true)
            let s6 = router.processFrame(contactCount: 2, centroidX: 0.5, centroidY: 0.30, timestamp: 1.070, allowThreeFingerDrag: true)
            let s7 = router.processFrame(contactCount: 1, centroidX: 0.5, centroidY: 0.30, timestamp: 1.080, allowThreeFingerDrag: true)
            let s8 = router.processFrame(contactCount: 0, centroidX: 0.0, centroidY: 0.0, timestamp: 1.090, allowThreeFingerDrag: true)
            assertTrue(s5 == .cooldown && s6 == .cooldown && s7 == .cooldown && s8 == .ignored, "4->3->2->1->0 lift stays in cooldown until 0")
            assertTrue(exec.actions.count == 1, "No duplicate system gestures during lift")
        }

        // 3. Three-finger drag after 45ms stabilization when policy is 3-finger drag + 4-finger Mission Control
        do {
            let prefs = StubPrefsProvider(MacTrackpadPreferences(threeFingerDrag: true))
            let exec = RecordingGestureExecutor()
            let sink = RecordingTouchSink()
            let engine = TouchInputEngine(
                sink: sink,
                mode: .compatibleGestures,
                multiFingerGestureMode: .auto,
                preferencesProvider: prefs,
                gestureExecutor: exec
            )

            sendFrame(engine, bounds: bounds, kind: .touchDown, points: [(1, 0.4, 0.5), (2, 0.5, 0.5), (3, 0.6, 0.5)], tUs: 2_000_000)
            // After 55ms, move 3 fingers -> should begin leftMouseDown + leftMouseDragged, NOT Mission Control
            sendFrame(engine, bounds: bounds, kind: .touchMove, points: [(1, 0.43, 0.5), (2, 0.53, 0.5), (3, 0.63, 0.5)], tUs: 2_055_000)
            sendFrame(engine, bounds: bounds, kind: .touchMove, points: [(1, 0.48, 0.5), (2, 0.58, 0.5), (3, 0.68, 0.5)], tUs: 2_075_000)
            assertTrue(exec.actions.isEmpty, "3-finger drag does not trigger Mission Control")
            assertTrue(sink.mouseEvents.contains { $0.type == .leftMouseDown }, "3-finger drag emits leftMouseDown")
            assertTrue(sink.mouseEvents.contains { $0.type == .leftMouseDragged }, "3-finger drag emits leftMouseDragged")

            sendFrame(engine, bounds: bounds, kind: .touchUp, points: [(1, 0.48, 0.5), (2, 0.58, 0.5), (3, 0.68, 0.5)], tUs: 2_100_000)
            assertTrue(sink.mouseEvents.last?.type == .leftMouseUp, "3-finger drag cleanly releases leftMouseUp")
        }

        // 4. All 4 display touch modes support 4-finger Mission Control & space switching + clean pre-gesture flush
        let modesToTest: [(TouchInputMode, Bool)] = [
            (.nativeTouch, true),
            (.virtualTrackpad, true),
            (.virtualTrackpad, false),
            (.compatibleGestures, false),
            (.singleTouchOnly, false),
        ]
        for (mode, useHID) in modesToTest {
            let prefs = StubPrefsProvider(MacTrackpadPreferences(threeFingerDrag: true))
            let exec = RecordingGestureExecutor()
            let sink = RecordingTouchSink()
            if useHID { sink.hidAvailableModes.insert(mode) }
            let engine = TouchInputEngine(
                sink: sink,
                mode: mode,
                multiFingerGestureMode: .fourFingers,
                preferencesProvider: prefs,
                gestureExecutor: exec
            )

            // Seed 1-finger contact first to ensure single drag / HID contact is flushed cleanly before 4-finger gesture
            sendFrame(engine, bounds: bounds, kind: .touchDown, points: [(1, 0.5, 0.7)], tUs: 3_000_000)
            sendFrame(engine, bounds: bounds, kind: .touchMove, points: [(1, 0.52, 0.7)], tUs: 3_060_000)
            // Land 3 more fingers -> 4 fingers total, swipe up
            sendFrame(engine, bounds: bounds, kind: .touchDown, points: [(2, 0.4, 0.7), (3, 0.6, 0.7), (4, 0.7, 0.7)], tUs: 3_070_000)
            sendFrame(engine, bounds: bounds, kind: .touchMove, points: [(1, 0.5, 0.55), (2, 0.4, 0.55), (3, 0.6, 0.55), (4, 0.7, 0.55)], tUs: 3_110_000)
            assertTrue(exec.actions == [.missionControl], "Mode \(mode.rawValue) (hid=\(useHID)) triggers Mission Control on 4-finger swipe up")
            if mode == .nativeTouch && useHID {
                assertTrue(sink.hidFrames.last?.contacts.isEmpty == true, "NativeTouch HID flushes empty contacts before Mission Control")
            }
            sendFrame(engine, bounds: bounds, kind: .touchUp, points: [(1, 0.5, 0.55), (2, 0.4, 0.55), (3, 0.6, 0.55), (4, 0.7, 0.55)], tUs: 3_150_000)
        }

        // 5. Wireless trackpad surface (QuartzTrackpadSurfaceState) respects MultiFingerGestureRouter & DrawingTablet suppression
        do {
            let prefs = StubPrefsProvider(MacTrackpadPreferences(threeFingerDrag: true))
            let exec = RecordingGestureExecutor()
            let sink = RecordingTouchSink()
            let engine = TouchInputEngine(
                sink: sink,
                mode: .compatibleGestures,
                multiFingerGestureMode: .fourFingers,
                preferencesProvider: prefs,
                gestureExecutor: exec
            )
            sendFrame(engine, bounds: bounds, kind: .touchDown, points: [(1, 0.2, 0.5), (2, 0.4, 0.5), (3, 0.6, 0.5), (4, 0.8, 0.5)], tUs: 4_000_000, trackpadSurface: true)
            sendFrame(engine, bounds: bounds, kind: .touchMove, points: [(1, 0.35, 0.5), (2, 0.55, 0.5), (3, 0.75, 0.5), (4, 0.95, 0.5)], tUs: 4_040_000, trackpadSurface: true)
            assertTrue(exec.actions == [.spaceLeft], "Trackpad surface 4-finger swipe right -> spaceLeft")
            sendFrame(engine, bounds: bounds, kind: .touchUp, points: [(1, 0.35, 0.5), (2, 0.55, 0.5), (3, 0.75, 0.5), (4, 0.95, 0.5)], tUs: 4_060_000, trackpadSurface: true)

            // DrawingTablet mode must suppress system gestures
            exec.actions.removeAll()
            engine.isDrawingTabletMode = true
            sendFrame(engine, bounds: bounds, kind: .touchDown, points: [(1, 0.2, 0.7), (2, 0.4, 0.7), (3, 0.6, 0.7), (4, 0.8, 0.7)], tUs: 5_000_000, trackpadSurface: true)
            sendFrame(engine, bounds: bounds, kind: .touchMove, points: [(1, 0.2, 0.4), (2, 0.4, 0.4), (3, 0.6, 0.4), (4, 0.8, 0.4)], tUs: 5_040_000, trackpadSurface: true)
            assertTrue(exec.actions.isEmpty, "DrawingTablet mode suppresses trackpad system gestures")
        }

        // 6. com.apple.symbolichotkeys parser & Mission Control.app public API fallback
        do {
            let customMods = NSEvent.ModifierFlags([.control, .option]).rawValue
            let dict: [String: Any] = [
                "32": [
                    "enabled": true,
                    "value": [
                        "type": "standard",
                        "parameters": [65535, 99, customMods] // F3 + Ctrl + Option
                    ]
                ],
                "79": [
                    "enabled": false,
                    "value": [
                        "type": "standard",
                        "parameters": [65535, 123, NSEvent.ModifierFlags.control.rawValue]
                    ]
                ],
                "81": [
                    "enabled": true,
                    "value": [
                        "type": "standard",
                        "parameters": [65535, 124, NSEvent.ModifierFlags([.command, .control]).rawValue]
                    ]
                ]
            ]
            let b32 = SymbolicHotKeysParser.parse(dictionary: dict, hotkeyID: 32)
            assertTrue(b32?.keyCode == 99 && b32?.modifiers == [.maskControl, .maskAlternate], "Custom Mission Control hotkey parsed")
            assertTrue(SymbolicHotKeysParser.parse(dictionary: dict, hotkeyID: 79) == nil, "Disabled hotkey returns nil")
            let b81 = SymbolicHotKeysParser.parse(dictionary: dict, hotkeyID: 81)
            assertTrue(b81?.keyCode == 124 && b81?.modifiers == [.maskCommand, .maskControl], "Custom Space Right hotkey parsed")

            // When ID 32 is disabled, SystemMacGestureExecutor falls back to opening Mission Control.app
            var postedKeys: [(CGKeyCode, CGEventFlags)] = []
            var openedAppArgs: [[String]] = []
            let disabledDict: [String: Any] = [
                "32": ["enabled": false, "value": ["type": "standard", "parameters": [65535, 126, 262144]]]
            ]
            let sysExec = SystemMacGestureExecutor(
                symbolicHotKeysProvider: { disabledDict },
                keyPoster: { code, flags in postedKeys.append((code, flags)) },
                openMissionControlApp: { args in
                    openedAppArgs.append(args)
                    return true
                }
            )
            sysExec.execute(.missionControl)
            assertTrue(openedAppArgs == [[]] && postedKeys.isEmpty, "Disabled ID 32 falls back to Mission Control.app without posting Ctrl+Up")
            sysExec.execute(.appExpose)
            assertTrue(openedAppArgs.count == 2 && openedAppArgs[1] == ["2"], "Unconfigured ID 33 falls back to Mission Control.app arg [\"2\"]")
            sysExec.execute(.spaceRight)
            assertTrue(postedKeys.count == 1 && postedKeys[0].0 == 124 && postedKeys[0].1 == .maskControl, "Unconfigured Space Right falls back to Ctrl+Right")
        }

        // 7. Regression: VirtualTrackpad HID stabilization window flushes old 1/2-finger HID contacts
        //    and 3->2 drop before drag engages sets cooldown so 2-finger HID frames are suppressed.
        do {
            let prefs = StubPrefsProvider(MacTrackpadPreferences(threeFingerDrag: true))
            let sink = RecordingTouchSink()
            sink.hidAvailableModes.insert(.virtualTrackpad)
            let exec = RecordingGestureExecutor()
            let engine = TouchInputEngine(
                sink: sink,
                mode: .virtualTrackpad,
                multiFingerGestureMode: .auto,
                preferencesProvider: prefs,
                gestureExecutor: exec
            )

            // Seed 2 active virtual trackpad HID contacts.
            sendFrame(engine, bounds: bounds, kind: .touchDown, points: [(1, 0.40, 0.50), (2, 0.50, 0.50)], tUs: 10_000_000)
            assertTrue(sink.hidFrames.last?.contacts.count == 2, "VirtualTrackpad HID initially has 2 active contacts")

            // 3rd finger lands -> enters 45ms stabilization window -> must flush HID contacts immediately.
            _ = engine.process(
                makeDisplayTouch(.touchDown, id: 3, x: 0.60, y: 0.50, tUs: 10_010_000, commit: true, count: 3),
                displayBounds: bounds,
                now: 10.010
            )
            assertTrue(sink.hidFrames.last?.contacts.isEmpty == true, "Entering 3-finger stabilization immediately flushes VirtualTrackpad HID contacts")
            let hidCountAfterFlush = sink.hidFrames.count

            // 15ms later (still in stabilization, drag not active): lift 3rd finger (3->2) and move 2 fingers.
            _ = engine.process(
                makeDisplayTouch(.touchUp, id: 3, x: 0.60, y: 0.50, tUs: 10_025_000, commit: true, count: 2),
                displayBounds: bounds,
                now: 10.025
            )
            sendFrame(engine, bounds: bounds, kind: .touchMove, points: [(1, 0.40, 0.65), (2, 0.50, 0.65)], tUs: 10_040_000)
            assertTrue(sink.hidFrames.count == hidCountAfterFlush, "3->2 drop from stabilization enforces cooldown and blocks 2-finger HID scroll/right-click")
            assertTrue(exec.actions.isEmpty, "No OS gesture triggered on aborted 3->2 drop")
        }

        // 8. Regression: mode == .threeFingers with direct 4-finger landing enters .cooldown immediately.
        do {
            let prefs = StubPrefsProvider(MacTrackpadPreferences(threeFingerDrag: false))
            let exec = RecordingGestureExecutor()
            let router = MultiFingerGestureRouter(
                mode: .threeFingers,
                preferencesProvider: prefs,
                executor: exec
            )
            let step = router.processFrame(
                contactCount: 4,
                centroidX: 0.5,
                centroidY: 0.5,
                timestamp: 1.000,
                allowThreeFingerDrag: false
            )
            assertTrue(step == .cooldown, "Direct 4-finger landing under .threeFingers returns .cooldown")
            assertTrue(router.isInCooldown, "Router enters cooldown on direct 4-finger landing under .threeFingers")
            assertTrue(!router.isActive, "Router does not remain tracking on rejected 4-finger landing")
            assertTrue(exec.actions.isEmpty, "No system gesture fired on rejected 4-finger landing")
        }

        // 9. Regression: SymbolicHotKeysParser 3-state resolution and SystemMacGestureExecutor disabled respect.
        do {
            let dict: [String: Any] = [
                "32": ["enabled": false, "value": ["type": "standard", "parameters": [65535, 126, 262144]]],
                "33": ["enabled": false, "value": ["type": "standard", "parameters": [65535, 125, 262144]]],
                "36": ["enabled": false, "value": ["type": "standard", "parameters": [65535, 103, 0]]],
                "79": ["enabled": false, "value": ["type": "standard", "parameters": [65535, 123, 262144]]],
                "81": ["enabled": true] // enabled without custom value -> useSystemDefault
            ]
            assertTrue(SymbolicHotKeysParser.resolve(dictionary: dict, hotkeyID: 36) == .explicitlyDisabled, "ID 36 enabled=false resolves to .explicitlyDisabled")
            assertTrue(SymbolicHotKeysParser.resolve(dictionary: dict, hotkeyID: 79) == .explicitlyDisabled, "ID 79 enabled=false resolves to .explicitlyDisabled")
            assertTrue(SymbolicHotKeysParser.resolve(dictionary: dict, hotkeyID: 81) == .useSystemDefault, "ID 81 enabled=true without value resolves to .useSystemDefault")
            assertTrue(SymbolicHotKeysParser.resolve(dictionary: dict, hotkeyID: 999) == .useSystemDefault, "Missing ID resolves to .useSystemDefault")

            var postedKeys: [(CGKeyCode, CGEventFlags)] = []
            var openedAppArgs: [[String]] = []
            let exec = SystemMacGestureExecutor(
                symbolicHotKeysProvider: { dict },
                keyPoster: { code, flags in postedKeys.append((code, flags)) },
                openMissionControlApp: { args in
                    openedAppArgs.append(args)
                    return true
                }
            )
            exec.execute(.showDesktop)
            exec.execute(.spaceLeft)
            assertTrue(postedKeys.isEmpty, "Explicitly disabled IDs 36 and 79 do not post fallback shortcuts")
            exec.execute(.spaceRight)
            assertTrue(postedKeys.count == 1 && postedKeys[0].0 == 124 && postedKeys[0].1 == .maskControl, "ID 81 with enabled=true and no value posts system default Ctrl+Right")
            exec.execute(.missionControl)
            exec.execute(.appExpose)
            assertTrue(openedAppArgs == [[], ["2"]], "Disabled IDs 32/33 still fall back to Mission Control.app public API")
        }

        // 10. Regression: huge finite InputKind::Scroll must not trap with Int32 overflow,
        // and hostPointerSpeedGain must scale trackpad pointer delta.
        do {
            let sink = RecordingTouchSink()
            let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)
            let bounds = CGRect(x: 0, y: 0, width: 1920, height: 1080)
            let hugeScroll = DMInputEventValue(
                kind: .scroll,
                pointerID: 0,
                flags: 0,
                x: 0.5,
                y: 0.5,
                dx: -1e6,
                dy: 1e6,
                keycode: 0,
                timestampUs: 1000
            )
            _ = engine.process(hugeScroll, displayBounds: bounds, now: 0.001)
            let infScroll = DMInputEventValue(
                kind: .scroll,
                pointerID: 0,
                flags: 0,
                x: 0.5,
                y: 0.5,
                dx: .infinity,
                dy: -.infinity,
                keycode: 0,
                timestampUs: 2000
            )
            _ = engine.process(infScroll, displayBounds: bounds, now: 0.002)

            func measureTrackpadDelta(gain: Double) -> CGFloat {
                let s = RecordingTouchSink()
                s.cursor = CGPoint(x: 200, y: 200)
                let e = TouchInputEngine(sink: s, mode: .compatibleGestures, hostPointerSpeedGain: gain)
                sendFrame(e, bounds: bounds, kind: .touchDown, points: [(0, 0.2, 0.2)], tUs: 10_000, trackpadSurface: true)
                sendFrame(e, bounds: bounds, kind: .touchMove, points: [(0, 0.24, 0.2)], tUs: 20_000, trackpadSurface: true)
                sendFrame(e, bounds: bounds, kind: .touchMove, points: [(0, 0.28, 0.2)], tUs: 30_000, trackpadSurface: true)
                return s.cursor.x - 200
            }
            let dHalf = measureTrackpadDelta(gain: 0.5)
            let dOne = measureTrackpadDelta(gain: 1.0)
            let dTwo = measureTrackpadDelta(gain: 2.0)
            assertTrue(dHalf > 0 && dOne > dHalf && dTwo > dOne,
                       "hostPointerSpeedGain must scale pointer delta (0.5x=\(dHalf), 1.0x=\(dOne), 2.0x=\(dTwo))")
        }

        // 11. Three-finger tap -> middle click (router + display trackpad HID + direct touch guard)
        do {
            let prefs = StubPrefsProvider(MacTrackpadPreferences(threeFingerDrag: true))
            let exec = RecordingGestureExecutor()
            let router = MultiFingerGestureRouter(mode: .auto, preferencesProvider: prefs, executor: exec)

            // Simultaneous 3 -> 0 tap with enableThreeFingerTap: true
            let s1 = router.processFrame(contactCount: 3, centroidX: 0.5, centroidY: 0.5, timestamp: 1.000, allowThreeFingerDrag: true, enableThreeFingerTap: true)
            assertTrue(s1 == .pendingStabilization, "3-finger tap down enters stabilization")
            let s2 = router.processFrame(contactCount: 0, centroidX: 0.0, centroidY: 0.0, timestamp: 1.080, allowThreeFingerDrag: false, enableThreeFingerTap: true)
            assertTrue(s2 == .threeFingerTap, "Simultaneous 3->0 tap emits .threeFingerTap when enabled")
            assertTrue(exec.actions.isEmpty, "3-finger tap does not fire system gesture")

            // Staggered 3 -> 2 -> 1 -> 0 tap with enableThreeFingerTap: true
            _ = router.processFrame(contactCount: 3, centroidX: 0.5, centroidY: 0.5, timestamp: 2.000, allowThreeFingerDrag: true, enableThreeFingerTap: true)
            let d2 = router.processFrame(contactCount: 2, centroidX: 0.5, centroidY: 0.5, timestamp: 2.040, allowThreeFingerDrag: true, enableThreeFingerTap: true)
            assertTrue(d2 == .cooldown && router.isInCooldown, "Staggered 3->2 enters cooldown")
            let d1 = router.processFrame(contactCount: 1, centroidX: 0.5, centroidY: 0.5, timestamp: 2.060, allowThreeFingerDrag: true, enableThreeFingerTap: true)
            assertTrue(d1 == .cooldown && router.isInCooldown, "Staggered 2->1 stays in cooldown")
            let d0 = router.processFrame(contactCount: 0, centroidX: 0.0, centroidY: 0.0, timestamp: 2.080, allowThreeFingerDrag: false, enableThreeFingerTap: true)
            assertTrue(d0 == .threeFingerTap, "Staggered 3->2->1->0 tap emits .threeFingerTap when enabled")

            // Disabled by default (enableThreeFingerTap: false)
            _ = router.processFrame(contactCount: 3, centroidX: 0.5, centroidY: 0.5, timestamp: 3.000, allowThreeFingerDrag: true)
            let disabledEnd = router.processFrame(contactCount: 0, centroidX: 0.0, centroidY: 0.0, timestamp: 3.080, allowThreeFingerDrag: false)
            assertTrue(disabledEnd == .ignored, "3-finger tap does NOT emit when enableThreeFingerTap is false")

            // 4-finger lift does NOT emit .threeFingerTap
            _ = router.processFrame(contactCount: 3, centroidX: 0.5, centroidY: 0.5, timestamp: 4.000, allowThreeFingerDrag: true, enableThreeFingerTap: true)
            _ = router.processFrame(contactCount: 4, centroidX: 0.5, centroidY: 0.5, timestamp: 4.020, allowThreeFingerDrag: true, enableThreeFingerTap: true)
            _ = router.processFrame(contactCount: 3, centroidX: 0.5, centroidY: 0.5, timestamp: 4.040, allowThreeFingerDrag: true, enableThreeFingerTap: true)
            _ = router.processFrame(contactCount: 2, centroidX: 0.5, centroidY: 0.5, timestamp: 4.060, allowThreeFingerDrag: true, enableThreeFingerTap: true)
            _ = router.processFrame(contactCount: 1, centroidX: 0.5, centroidY: 0.5, timestamp: 4.080, allowThreeFingerDrag: true, enableThreeFingerTap: true)
            let fourEnd = router.processFrame(contactCount: 0, centroidX: 0.0, centroidY: 0.0, timestamp: 4.100, allowThreeFingerDrag: false, enableThreeFingerTap: true)
            assertTrue(fourEnd == .ignored, "4-finger lift does NOT emit .threeFingerTap")

            // Display trackpad HID mode: simultaneous 3->0 and staggered 3->2->1->0 emit middle click
            let sinkHID = RecordingTouchSink()
            sinkHID.hidAvailableModes.insert(.virtualTrackpad)
            let tpEngine = TouchInputEngine(
                sink: sinkHID,
                mode: .virtualTrackpad,
                multiFingerGestureMode: .auto,
                preferencesProvider: prefs,
                gestureExecutor: exec
            )
            sendFrame(tpEngine, bounds: bounds, kind: .touchDown, points: [(1, 0.4, 0.5), (2, 0.5, 0.5), (3, 0.6, 0.5)], tUs: 5_000_000)
            sendFrame(tpEngine, bounds: bounds, kind: .touchUp, points: [(1, 0.4, 0.5), (2, 0.5, 0.5), (3, 0.6, 0.5)], tUs: 5_070_000)
            assertTrue(
                sinkHID.mouseEvents.count == 2
                    && sinkHID.mouseEvents[0].type == .otherMouseDown && sinkHID.mouseEvents[0].button == .center
                    && sinkHID.mouseEvents[1].type == .otherMouseUp && sinkHID.mouseEvents[1].button == .center,
                "Display virtualTrackpad HID simultaneous 3->0 tap emits center middle click"
            )

            sinkHID.mouseEvents.removeAll()
            sendFrame(tpEngine, bounds: bounds, kind: .touchDown, points: [(1, 0.4, 0.5), (2, 0.5, 0.5), (3, 0.6, 0.5)], tUs: 6_000_000)
            _ = tpEngine.process(makeDisplayTouch(.touchUp, id: 3, x: 0.6, y: 0.5, tUs: 6_030_000, commit: true, count: 2), displayBounds: bounds, now: 6.030)
            _ = tpEngine.process(makeDisplayTouch(.touchUp, id: 2, x: 0.5, y: 0.5, tUs: 6_055_000, commit: true, count: 1), displayBounds: bounds, now: 6.055)
            _ = tpEngine.process(makeDisplayTouch(.touchUp, id: 1, x: 0.4, y: 0.5, tUs: 6_080_000, commit: true, count: 0), displayBounds: bounds, now: 6.080)
            assertTrue(
                sinkHID.mouseEvents.count == 2
                    && sinkHID.mouseEvents[0].type == .otherMouseDown && sinkHID.mouseEvents[0].button == .center
                    && sinkHID.mouseEvents[1].type == .otherMouseUp && sinkHID.mouseEvents[1].button == .center,
                "Display virtualTrackpad HID staggered 3->2->1->0 tap emits center middle click"
            )

            // Display trackpad HID mode: touchCancel must NOT emit middle click
            sinkHID.mouseEvents.removeAll()
            sendFrame(tpEngine, bounds: bounds, kind: .touchDown, points: [(1, 0.4, 0.5), (2, 0.5, 0.5), (3, 0.6, 0.5)], tUs: 7_000_000)
            _ = tpEngine.process(makeDisplayTouch(.touchCancel, id: 1, x: 0.4, y: 0.5, tUs: 7_040_000, commit: true, count: 0), displayBounds: bounds, now: 7.040)
            assertTrue(sinkHID.mouseEvents.isEmpty, "Display virtualTrackpad HID touchCancel does NOT emit middle click")

            // Direct touch mode (.compatibleGestures) must NOT emit middle click on 3-finger tap
            let sinkDirect = RecordingTouchSink()
            let directEngine = TouchInputEngine(
                sink: sinkDirect,
                mode: .compatibleGestures,
                multiFingerGestureMode: .auto,
                preferencesProvider: prefs,
                gestureExecutor: exec
            )
            sendFrame(directEngine, bounds: bounds, kind: .touchDown, points: [(1, 0.4, 0.5), (2, 0.5, 0.5), (3, 0.6, 0.5)], tUs: 8_000_000)
            sendFrame(directEngine, bounds: bounds, kind: .touchUp, points: [(1, 0.4, 0.5), (2, 0.5, 0.5), (3, 0.6, 0.5)], tUs: 8_070_000)
            assertTrue(!sinkDirect.mouseEvents.contains { $0.button == .center }, "Direct touch mode does NOT emit middle click on 3-finger tap")
        }

        print("PASS macOS multi-finger gesture router & 4-finger Mission Control tests")
    }
}
