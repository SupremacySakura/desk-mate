import CoreGraphics
import Foundation

/// Maps USB HID Usage ID (Page 0x07 Keyboard/Keypad) to macOS Carbon CGKeyCode.
enum HidUsageKeyMap {
    static let modShiftMask: Int = 0x0010
    static let modCtrlMask: Int = 0x0020
    static let modAltMask: Int = 0x0040
    static let modMetaMask: Int = 0x0080
    static let modAllMask: Int = 0x00F0

    static let keyFlagDown: Int = 0x0001
    static let keyFlagRepeat: Int = 0x0002
    static let keyFlagConsumerPage: Int = 0x0004
    static let keyFlagReleaseAll: Int = 0x0008

    static func cgKeyCode(forHidUsage usage: UInt32) -> CGKeyCode? {
        switch usage {
        case 0x04: return 0    // A
        case 0x05: return 11   // B
        case 0x06: return 8    // C
        case 0x07: return 2    // D
        case 0x08: return 14   // E
        case 0x09: return 3    // F
        case 0x0A: return 5    // G
        case 0x0B: return 4    // H
        case 0x0C: return 34   // I
        case 0x0D: return 38   // J
        case 0x0E: return 40   // K
        case 0x0F: return 37   // L
        case 0x10: return 46   // M
        case 0x11: return 45   // N
        case 0x12: return 31   // O
        case 0x13: return 35   // P
        case 0x14: return 12   // Q
        case 0x15: return 15   // R
        case 0x16: return 1    // S
        case 0x17: return 17   // T
        case 0x18: return 32   // U
        case 0x19: return 9    // V
        case 0x1A: return 13   // W
        case 0x1B: return 7    // X
        case 0x1C: return 16   // Y
        case 0x1D: return 6    // Z
        case 0x1E: return 18   // 1
        case 0x1F: return 19   // 2
        case 0x20: return 20   // 3
        case 0x21: return 21   // 4
        case 0x22: return 23   // 5
        case 0x23: return 22   // 6
        case 0x24: return 26   // 7
        case 0x25: return 28   // 8
        case 0x26: return 25   // 9
        case 0x27: return 29   // 0
        case 0x28: return 36   // Return
        case 0x29: return 53   // Escape
        case 0x2A: return 51   // Backspace
        case 0x2B: return 48   // Tab
        case 0x2C: return 49   // Space
        case 0x2D: return 27   // Minus
        case 0x2E: return 24   // Equal
        case 0x2F: return 33   // LeftBracket
        case 0x30: return 30   // RightBracket
        case 0x31: return 42   // Backslash
        case 0x32: return 42   // Non-US #
        case 0x33: return 41   // Semicolon
        case 0x34: return 39   // Quote
        case 0x35: return 50   // Grave
        case 0x36: return 43   // Comma
        case 0x37: return 47   // Period
        case 0x38: return 44   // Slash
        case 0x39: return 57   // CapsLock
        case 0x3A: return 122  // F1
        case 0x3B: return 120  // F2
        case 0x3C: return 99   // F3
        case 0x3D: return 118  // F4
        case 0x3E: return 96   // F5
        case 0x3F: return 97   // F6
        case 0x40: return 98   // F7
        case 0x41: return 100  // F8
        case 0x42: return 101  // F9
        case 0x43: return 109  // F10
        case 0x44: return 103  // F11
        case 0x45: return 111  // F12
        case 0x46: return 105  // PrintScreen / F13 fallback
        case 0x4A: return 115  // Home
        case 0x4B: return 116  // PageUp
        case 0x4C: return 117  // Forward Delete
        case 0x4D: return 119  // End
        case 0x4E: return 121  // PageDown
        case 0x4F: return 124  // RightArrow
        case 0x50: return 123  // LeftArrow
        case 0x51: return 125  // DownArrow
        case 0x52: return 126  // UpArrow
        case 0x68: return 105  // F13
        case 0x69: return 107  // F14
        case 0x6A: return 113  // F15
        case 0x6B: return 106  // F16
        case 0x6C: return 64   // F17
        case 0x6D: return 79   // F18
        case 0x6E: return 80   // F19
        case 0x6F: return 90   // F20
        case 0xE0: return 59   // Left Control
        case 0xE1: return 56   // Left Shift
        case 0xE2: return 58   // Left Option
        case 0xE3: return 55   // Left Command
        case 0xE4: return 62   // Right Control
        case 0xE5: return 60   // Right Shift
        case 0xE6: return 61   // Right Option
        case 0xE7: return 54   // Right Command
        case 0xFF: return 63   // Fn / Globe
        default: return nil
        }
    }

    static func modifierBit(forHidUsage usage: UInt32) -> Int {
        switch usage {
        case 0xE0, 0xE4: return modCtrlMask
        case 0xE1, 0xE5: return modShiftMask
        case 0xE2, 0xE6: return modAltMask
        case 0xE3, 0xE7: return modMetaMask
        default: return 0
        }
    }

    static func cgFlag(forModifierBit bit: Int) -> CGEventFlags {
        switch bit {
        case modShiftMask: return .maskShift
        case modCtrlMask: return .maskControl
        case modAltMask: return .maskAlternate
        case modMetaMask: return .maskCommand
        default: return []
        }
    }

    static func modifierKeyCodes(forBit bit: Int) -> [CGKeyCode] {
        switch bit {
        case modShiftMask: return [56, 60]
        case modCtrlMask: return [59, 62]
        case modAltMask: return [58, 61]
        case modMetaMask: return [55, 54]
        default: return []
        }
    }
}

/// Quartz trackpad physics engine adapter backed by `desktop-core`'s Rust
/// `DmTrackpadEngine` (One-Euro filtering, S-curve acceleration, tap/drag/scroll,
/// pinch zoom, 120 Hz inertia momentum, and multi-finger gesture routing).
final class QuartzTrackpadSurfaceState {
    private static let maxActionsPerCall = 32

    var activeWidthMm: Double = 120.0 {
        didSet {
            if activeWidthMm != oldValue {
                syncConfig()
            }
        }
    }
    var activeHeightMm: Double = 72.0 {
        didSet {
            if activeHeightMm != oldValue {
                syncConfig()
            }
        }
    }
    var pointerSpeedMultiplier: Double = 1.8 {
        didSet {
            if pointerSpeedMultiplier != oldValue {
                syncConfig()
            }
        }
    }
    var hostPointerSpeedGain: Double = 1.0 {
        didSet {
            let clamped = hostPointerSpeedGain.isFinite ? max(0.5, min(2.0, hostPointerSpeedGain)) : 1.0
            if hostPointerSpeedGain != clamped {
                hostPointerSpeedGain = clamped
                return
            }
            if hostPointerSpeedGain != oldValue {
                syncConfig()
            }
        }
    }
    var scrollSpeedMultiplier: Double = 1.0 {
        didSet {
            if scrollSpeedMultiplier != oldValue {
                syncConfig()
            }
        }
    }
    var suppressTapAndSystemGestures: Bool = false {
        didSet {
            if suppressTapAndSystemGestures != oldValue {
                syncConfig()
            }
        }
    }
    var multiFingerRouter: MultiFingerGestureRouter {
        didSet {
            syncGestureConfig()
        }
    }

    var multiFingerGestureMode: MultiFingerGestureMode {
        get { multiFingerRouter.mode }
        set {
            multiFingerRouter.mode = newValue
            syncGestureConfig()
        }
    }

    private var engine: OpaquePointer?
    private var actionBuffer: [DmTrackpadAction]
    private var activeContactIDs: Set<Int> = []
    private var physicalLeftHeld = false
    private var physicalRightHeld = false
    private var leftButtonHeld = false
    private var twoDidScroll = false
    private var threeActive = false
    private var cachedUnionBounds: CGRect?
    private var cachedUnionTime: TimeInterval = -10
    var cursorPoint: CGPoint?

    init(multiFingerRouter: MultiFingerGestureRouter = MultiFingerGestureRouter()) {
        self.multiFingerRouter = multiFingerRouter
        self.actionBuffer = [DmTrackpadAction](
            repeating: DmTrackpadAction(),
            count: Self.maxActionsPerCall
        )
        var cfg = makeTrackpadConfig()
        self.engine = dm_trackpad_create(&cfg)
    }

    deinit {
        if let engine {
            dm_trackpad_destroy(engine)
        }
    }

    var momentumActive: Bool {
        guard let engine else { return false }
        return dm_trackpad_is_momentum_active(engine) != 0
    }

    var hasActiveMomentum: Bool {
        guard let engine else { return false }
        return dm_trackpad_has_pending_timers(engine) != 0
    }

    var hasActiveTouchOrMomentum: Bool {
        guard let engine else { return false }
        return dm_trackpad_has_active_state(engine) != 0
    }

    var hasSingleFingerLeftButtonHeld: Bool {
        leftButtonHeld && activeContactIDs.count <= 1 && !twoDidScroll && !threeActive
    }

    func pointerGain(forSpeedMmS speed: Double) -> Double {
        dm_trackpad_pointer_gain_for_speed(speed)
    }

    func process(
        _ event: DMInputEventValue,
        displayBounds: CGRect,
        sink: TouchInputSink,
        clientNow: TimeInterval,
        hostNow: TimeInterval? = nil,
        surfaceWidthMm: Double = 120.0
    ) -> Bool {
        guard let engine else { return false }
        let effectiveHostNow = hostNow ?? clientNow

        if surfaceWidthMm != activeWidthMm && event.dx > 0.25 && event.dx < 4.5 {
            activeWidthMm = max(40.0, surfaceWidthMm)
        }
        syncGestureConfig()

        let isPhysicalButton = (event.flags & 0x0010) != 0
        let kind: Int32
        switch event.kind {
        case .touchDown:
            kind = DM_TP_TOUCH_DOWN
        case .touchMove:
            kind = DM_TP_TOUCH_MOVE
        case .touchUp:
            kind = DM_TP_TOUCH_UP
        case .touchCancel:
            kind = DM_TP_TOUCH_CANCEL
        case .scroll, .key, .mouse:
            return false
        }

        if isPhysicalButton {
            if event.pointerID != 1 {
                physicalLeftHeld = (event.kind == .touchDown)
            }
        } else {
            switch event.kind {
            case .touchDown, .touchMove:
                activeContactIDs.insert(event.pointerID)
            case .touchUp:
                activeContactIDs.remove(event.pointerID)
            case .touchCancel:
                activeContactIDs.removeAll()
                physicalLeftHeld = false
                physicalRightHeld = false
                twoDidScroll = false
                threeActive = false
            case .scroll, .key, .mouse:
                break
            }
        }

        var flags: UInt32 = 0
        if event.isMultiTouchFrame {
            flags |= DM_TP_FLAG_MULTI_TOUCH_FRAME
        }
        if event.isFrameCommit {
            flags |= DM_TP_FLAG_FRAME_COMMIT
        }
        if isPhysicalButton {
            flags |= DM_TP_FLAG_PHYSICAL_BUTTON
        }

        let clientUs = UInt64(max(0.0, clientNow * 1_000_000.0).rounded())
        let hostUs = UInt64(max(0.0, effectiveHostNow * 1_000_000.0).rounded())

        var input = DmTrackpadTouchInput(
            kind: kind,
            pointer_id: Int32(event.pointerID),
            flags: flags,
            scroll_speed_milli: event.keycode,
            norm_x: event.x,
            norm_y: event.y,
            aspect_ratio: event.dx,
            pointer_speed_override: event.dy,
            client_timestamp_us: clientUs,
            host_timestamp_us: hostUs
        )

        let count = actionBuffer.withUnsafeMutableBufferPointer { buf in
            dm_trackpad_process_touch(engine, &input, buf.baseAddress, buf.count)
        }
        applyActions(count: count, displayBounds: displayBounds, sink: sink, hostNow: effectiveHostNow)

        if event.kind == .touchCancel {
            cursorPoint = nil
            cachedUnionBounds = nil
        } else if event.kind == .touchUp && activeContactIDs.isEmpty {
            threeActive = false
            if !leftButtonHeld && !physicalLeftHeld && !momentumActive && !hasActiveMomentum {
                cursorPoint = nil
            }
        }
        return true
    }

    func process(
        _ event: DMInputEventValue,
        displayBounds: CGRect,
        sink: TouchInputSink,
        now: TimeInterval
    ) -> Bool {
        process(event, displayBounds: displayBounds, sink: sink, clientNow: now, hostNow: now)
    }

    func tick(displayBounds: CGRect, sink: TouchInputSink, now: TimeInterval) {
        guard let engine else { return }
        let nowUs = UInt64(max(0.0, now * 1_000_000.0).rounded())
        let count = actionBuffer.withUnsafeMutableBufferPointer { buf in
            dm_trackpad_tick_momentum(engine, nowUs, buf.baseAddress, buf.count)
        }
        applyActions(count: count, displayBounds: displayBounds, sink: sink, hostNow: now)
    }

    func resetTouchOnly(displayBounds: CGRect?, sink: TouchInputSink) {
        reset(displayBounds: displayBounds, sink: sink)
    }

    func reset(displayBounds: CGRect?, sink: TouchInputSink) {
        guard let engine else { return }
        let count = actionBuffer.withUnsafeMutableBufferPointer { buf in
            dm_trackpad_reset(engine, buf.baseAddress, buf.count)
        }
        applyActions(
            count: count,
            displayBounds: displayBounds ?? .zero,
            sink: sink,
            hostNow: ProcessInfo.processInfo.systemUptime
        )
        activeContactIDs.removeAll()
        physicalLeftHeld = false
        physicalRightHeld = false
        leftButtonHeld = false
        twoDidScroll = false
        threeActive = false
        cursorPoint = nil
        cachedUnionBounds = nil
        _ = multiFingerRouter.reset()
    }

    private func makeTrackpadConfig() -> DmTrackpadConfig {
        var cfg = dm_trackpad_config_default()
        cfg.width_mm = activeWidthMm
        cfg.height_mm = activeHeightMm
        cfg.one_euro_min_cutoff = 12.0
        cfg.one_euro_beta = 0.35
        cfg.one_euro_d_cutoff = 1.0
        cfg.base_counts_per_mm = 6.5
        cfg.pointer_speed_multiplier = pointerSpeedMultiplier
        cfg.host_pointer_speed_gain = hostPointerSpeedGain
        cfg.scroll_speed_multiplier = scrollSpeedMultiplier
        cfg.scroll_units_per_mm = 7.5
        cfg.momentum_start_threshold = 40.0
        cfg.momentum_stop_threshold = 18.0
        cfg.momentum_decay_per_step = 0.93
        cfg.pinch_step_mm = 5.0
        cfg.invert_scroll_x = 0
        cfg.enable_hold_drag = 0
        cfg.suppress_tap_and_system_gestures = suppressTapAndSystemGestures ? 1 : 0
        var gCfg = multiFingerRouter.currentGestureConfig()
        gCfg.enable_three_finger_tap = 1
        cfg.gesture_config = gCfg
        return cfg
    }

    private func syncConfig() {
        guard let engine else { return }
        var cfg = makeTrackpadConfig()
        dm_trackpad_set_config(engine, &cfg)
    }

    private func syncGestureConfig() {
        guard let engine else { return }
        var gCfg = multiFingerRouter.currentGestureConfig()
        gCfg.enable_three_finger_tap = 1
        dm_trackpad_set_gesture_config(engine, &gCfg)
    }

    private func applyActions(count: Int, displayBounds: CGRect, sink: TouchInputSink, hostNow: TimeInterval) {
        let written = min(count, actionBuffer.count)
        guard written > 0 else { return }

        for i in 0..<written {
            let action = actionBuffer[i]
            switch action.kind {
            case DM_TP_ACTION_MOVE:
                let ix = Int64(action.dx)
                let iy = Int64(action.dy)
                guard ix != 0 || iy != 0 else { continue }
                let cur = currentCursor(in: displayBounds, sink: sink)
                let union = unionBounds(fallback: displayBounds, sink: sink, hostNow: hostNow)
                let nextPt = CGPoint(
                    x: min(max(cur.x + CGFloat(ix), union.minX), max(union.minX, union.maxX - 1)),
                    y: min(max(cur.y + CGFloat(iy), union.minY), max(union.minY, union.maxY - 1))
                )
                cursorPoint = nextPt
                let dragging = action.dragging != 0
                let eventType: CGEventType = dragging ? .leftMouseDragged : .mouseMoved
                sink.postMouse(
                    type: eventType,
                    at: nextPt,
                    button: .left,
                    deltaX: ix,
                    deltaY: iy,
                    clickState: dragging ? 1 : 0
                )

            case DM_TP_ACTION_LEFT_DOWN:
                let pt = currentCursor(in: displayBounds, sink: sink)
                cursorPoint = pt
                leftButtonHeld = true
                sink.postMouse(type: .leftMouseDown, at: pt, button: .left, deltaX: 0, deltaY: 0, clickState: 1)

            case DM_TP_ACTION_LEFT_UP:
                let pt = currentCursor(in: displayBounds, sink: sink)
                cursorPoint = pt
                leftButtonHeld = false
                sink.postMouse(type: .leftMouseUp, at: pt, button: .left, deltaX: 0, deltaY: 0, clickState: 1)

            case DM_TP_ACTION_RIGHT_CLICK:
                let pt = currentCursor(in: displayBounds, sink: sink)
                cursorPoint = pt
                sink.postMouse(type: .rightMouseDown, at: pt, button: .right, deltaX: 0, deltaY: 0, clickState: 1)
                sink.postMouse(type: .rightMouseUp, at: pt, button: .right, deltaX: 0, deltaY: 0, clickState: 1)

            case DM_TP_ACTION_MIDDLE_CLICK:
                let pt = currentCursor(in: displayBounds, sink: sink)
                cursorPoint = pt
                sink.postMouse(type: .otherMouseDown, at: pt, button: .center, deltaX: 0, deltaY: 0, clickState: 1)
                sink.postMouse(type: .otherMouseUp, at: pt, button: .center, deltaX: 0, deltaY: 0, clickState: 1)

            case DM_TP_ACTION_RIGHT_DOWN:
                let pt = currentCursor(in: displayBounds, sink: sink)
                cursorPoint = pt
                physicalRightHeld = true
                sink.postMouse(type: .rightMouseDown, at: pt, button: .right, deltaX: 0, deltaY: 0, clickState: 1)

            case DM_TP_ACTION_RIGHT_UP:
                let pt = currentCursor(in: displayBounds, sink: sink)
                cursorPoint = pt
                physicalRightHeld = false
                sink.postMouse(type: .rightMouseUp, at: pt, button: .right, deltaX: 0, deltaY: 0, clickState: 1)

            case DM_TP_ACTION_SCROLL:
                let pt = currentCursor(in: displayBounds, sink: sink)
                let scrollPhase: TouchScrollPhase
                switch action.scroll_phase {
                case DM_SCROLL_PHASE_BEGAN:
                    scrollPhase = .began
                    twoDidScroll = true
                case DM_SCROLL_PHASE_CHANGED:
                    scrollPhase = .changed
                    twoDidScroll = true
                default:
                    scrollPhase = .ended
                    if action.momentum_phase == DM_MOMENTUM_PHASE_NONE {
                        twoDidScroll = false
                    }
                }
                let momentumPhase: TouchMomentumPhase
                switch action.momentum_phase {
                case DM_MOMENTUM_PHASE_BEGAN:
                    momentumPhase = .begin
                case DM_MOMENTUM_PHASE_CHANGED:
                    momentumPhase = .continuous
                case DM_MOMENTUM_PHASE_ENDED:
                    momentumPhase = .end
                default:
                    momentumPhase = .none
                }
                sink.postScroll(
                    at: pt,
                    deltaX: action.dx,
                    deltaY: action.dy,
                    phase: scrollPhase,
                    momentumPhase: momentumPhase
                )
                if momentumPhase == .end && activeContactIDs.isEmpty && !leftButtonHeld && !physicalLeftHeld {
                    cursorPoint = nil
                }

            case DM_TP_ACTION_PINCH_ZOOM:
                if action.dx > 0 {
                    sink.postShortcut(keyCode: 24, modifiers: .maskCommand)
                } else if action.dx < 0 {
                    sink.postShortcut(keyCode: 27, modifiers: .maskCommand)
                }

            case DM_TP_ACTION_THREE_FINGER_SWIPE, DM_TP_ACTION_FOUR_FINGER_SWIPE:
                threeActive = true
                _ = multiFingerRouter.executeShortcutCode(action.shortcut)

            case DM_TP_ACTION_CANCEL_DRAG:
                if leftButtonHeld {
                    let pt = currentCursor(in: displayBounds, sink: sink)
                    leftButtonHeld = false
                    sink.postMouse(type: .leftMouseUp, at: pt, button: .left, deltaX: 0, deltaY: 0, clickState: 1)
                }

            case DM_TP_ACTION_RELEASE_ALL:
                let pt = currentCursor(in: displayBounds, sink: sink)
                if physicalRightHeld {
                    physicalRightHeld = false
                    sink.postMouse(type: .rightMouseUp, at: pt, button: .right, deltaX: 0, deltaY: 0, clickState: 1)
                }
                if leftButtonHeld {
                    leftButtonHeld = false
                    sink.postMouse(type: .leftMouseUp, at: pt, button: .left, deltaX: 0, deltaY: 0, clickState: 1)
                }

            default:
                break
            }
        }
    }

    private func unionBounds(fallback: CGRect, sink: TouchInputSink, hostNow: TimeInterval) -> CGRect {
        if let cached = cachedUnionBounds, (hostNow - cachedUnionTime) < 2.0 {
            return cached
        }
        let fresh = sink.desktopUnionBounds(fallback: fallback)
        cachedUnionBounds = fresh
        cachedUnionTime = hostNow
        return fresh
    }

    private func currentCursor(in bounds: CGRect, sink: TouchInputSink) -> CGPoint {
        if let cursorPoint { return cursorPoint }
        if let sys = sink.currentCursorLocation() { return sys }
        return CGPoint(x: bounds.midX, y: bounds.midY)
    }
}
