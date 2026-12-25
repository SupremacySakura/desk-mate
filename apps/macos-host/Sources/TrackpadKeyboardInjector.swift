import CoreGraphics
import Foundation

/// One-Euro low-pass filter for smooth, low-latency pointer tracking on macOS
/// when falling back from virtual HID trackpad to Quartz events.
final class MacOneEuroFilter1D {
    private let minCutoff: Double
    private let beta: Double
    private let dCutoff: Double
    private var initialized = false
    private var prevRaw: Double = 0
    private var prevHat: Double = 0
    private var prevDHat: Double = 0

    init(minCutoff: Double = 12.0, beta: Double = 0.35, dCutoff: Double = 1.0) {
        self.minCutoff = minCutoff
        self.beta = beta
        self.dCutoff = dCutoff
    }

    func reset() {
        initialized = false
        prevRaw = 0
        prevHat = 0
        prevDHat = 0
    }

    func filter(_ value: Double, dtSeconds: Double) -> Double {
        if !initialized {
            initialized = true
            prevRaw = value
            prevHat = value
            prevDHat = 0
            return value
        }
        let dt = min(max(dtSeconds, 0.001), 0.1)
        let dx = (value - prevRaw) / dt
        let ad = Self.alpha(cutoffHz: dCutoff, dtSeconds: dt)
        let dhat = ad * dx + (1.0 - ad) * prevDHat
        let cutoff = minCutoff + beta * abs(dhat)
        let a = Self.alpha(cutoffHz: cutoff, dtSeconds: dt)
        let hat = a * value + (1.0 - a) * prevHat
        prevRaw = value
        prevHat = hat
        prevDHat = dhat
        return hat
    }

    private static func alpha(cutoffHz: Double, dtSeconds: Double) -> Double {
        let safeDt = max(1.0e-4, dtSeconds)
        let safeCutoff = max(1.0e-3, cutoffHz)
        let tau = 1.0 / (2.0 * Double.pi * safeCutoff)
        return 1.0 / (1.0 + tau / safeDt)
    }
}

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

/// Quartz trackpad physics engine used on macOS when IOHIDUserDevice virtual
/// trackpad is unavailable and client sends `kInputFlagTrackpadSurface` frames.
final class QuartzTrackpadSurfaceState {
    private struct TpContact {
        let id: Int
        var normX: Float
        var normY: Float
        let startTime: TimeInterval
        var travelMm: Double = 0
    }

    private struct ScrollSample {
        let timestamp: TimeInterval
        let vxPtsPerS: Double
        let vyPtsPerS: Double
    }

    var activeWidthMm: Double = 120.0
    var activeHeightMm: Double = 72.0
    var pointerSpeedMultiplier: Double = 1.8
    var hostPointerSpeedGain: Double = 1.0 {
        didSet {
            let clamped = hostPointerSpeedGain.isFinite ? max(0.5, min(2.0, hostPointerSpeedGain)) : 1.0
            if hostPointerSpeedGain != clamped {
                hostPointerSpeedGain = clamped
            }
        }
    }
    var scrollSpeedMultiplier: Double = 1.0
    var suppressTapAndSystemGestures: Bool = false
    var multiFingerRouter: MultiFingerGestureRouter

    var multiFingerGestureMode: MultiFingerGestureMode {
        get { multiFingerRouter.mode }
        set { multiFingerRouter.mode = newValue }
    }

    init(multiFingerRouter: MultiFingerGestureRouter = MultiFingerGestureRouter()) {
        self.multiFingerRouter = multiFingerRouter
    }

    private var contacts: [Int: TpContact] = [:]
    private var maxFingers = 0
    private var maxLiftedTravelMm: Double = 0
    private var gestureStartTime: TimeInterval = 0
    private var cooldownUntilZero = false

    private let filterX = MacOneEuroFilter1D()
    private let filterY = MacOneEuroFilter1D()
    private var singlePrev: (id: Int, filtX: Double, filtY: Double, clientTime: TimeInterval)?
    private var remX: Double = 0
    private var remY: Double = 0
    private var cachedUnionBounds: CGRect?
    private var cachedUnionTime: TimeInterval = -10

    private var recentTapUpTime: TimeInterval = -10
    private var tapDragArmed = false
    private var tapDragging = false
    private var dragReleasePending = false
    private var dragReleaseDeadline: TimeInterval = 0
    private var physicalLeftHeld = false
    private var physicalRightHeld = false
    private var leftButtonHeld = false
    var cursorPoint: CGPoint?

    private var twoFingerActive = false
    private var twoTapEligible = false
    private var twoDidScroll = false
    private var twoPinchLocked = false
    private var pendingTwoTap = false
    private var pendingTwoMomentum = false
    private var twoPrevMid: (x: Float, y: Float, time: TimeInterval)?
    private var twoStartMid: (x: Float, y: Float) = (0, 0)
    private var twoStartDistMm: Double = 0
    private var twoPinchRefDistMm: Double = 0
    private var scrollRemX: Double = 0
    private var scrollRemY: Double = 0
    private var scrollSamples: [ScrollSample] = []

    private(set) var momentumActive = false
    private var momentumBeganPosted = false
    private var momentumVx: Double = 0
    private var momentumVy: Double = 0
    private var momentumLastTick: TimeInterval = 0
    private var momentumStepAccum: TimeInterval = 0

    private var threeActive = false
    private var threeDragActive = false

    var hasActiveMomentum: Bool { momentumActive || dragReleasePending }
    var hasActiveTouchOrMomentum: Bool {
        !contacts.isEmpty || twoDidScroll || twoPinchLocked || leftButtonHeld ||
        physicalRightHeld || momentumActive || dragReleasePending || threeActive
    }
    var hasSingleFingerLeftButtonHeld: Bool {
        leftButtonHeld && contacts.count <= 1 && !twoDidScroll && !threeActive
    }

    func pointerGain(forSpeedMmS speed: Double) -> Double {
        let v = max(0.0, speed)
        if v < 30.0 {
            let t = min(max(v / 30.0, 0.0), 1.0)
            let smooth = t * t * (3.0 - 2.0 * t)
            return 0.8 + 0.2 * smooth
        }
        if v <= 250.0 {
            return 1.0 + 2.2 * pow((v - 30.0) / 220.0, 1.35)
        }
        return min(4.5, 3.2 + 1.3 * (1.0 - exp(-(v - 250.0) / 140.0)))
    }

    func process(
        _ event: DMInputEventValue,
        displayBounds: CGRect,
        sink: TouchInputSink,
        clientNow: TimeInterval,
        hostNow: TimeInterval? = nil,
        surfaceWidthMm: Double = 120.0
    ) -> Bool {
        let effectiveHostNow = hostNow ?? clientNow
        if event.dx > 0.25 && event.dx < 4.5 {
            activeWidthMm = max(40.0, surfaceWidthMm)
            activeHeightMm = min(max(activeWidthMm / Double(event.dx), 40.0), activeWidthMm * 1.2)
        }
        if event.dy >= 0.4 && event.dy <= 4.0 {
            pointerSpeedMultiplier = Double(event.dy)
        }
        if event.keycode >= 250 && event.keycode <= 4000 {
            scrollSpeedMultiplier = Double(event.keycode) / 1000.0
        }

        if (event.flags & 0x0010) != 0 {
            let down = (event.kind == .touchDown)
            let isRight = (event.pointerID == 1)
            let pt = currentCursor(in: displayBounds, sink: sink)
            cursorPoint = pt
            if isRight {
                if physicalRightHeld != down {
                    physicalRightHeld = down
                    sink.postMouse(
                        type: down ? .rightMouseDown : .rightMouseUp,
                        at: pt,
                        button: .right,
                        deltaX: 0,
                        deltaY: 0,
                        clickState: 1
                    )
                }
            } else {
                if down {
                    stopMomentum(at: pt, sink: sink)
                    dragReleasePending = false
                    dragReleaseDeadline = 0
                    tapDragArmed = false
                }
                if physicalLeftHeld != down {
                    physicalLeftHeld = down
                    setLeftButton(down || tapDragging, at: pt, sink: sink)
                }
            }
            return true
        }

        if event.kind == .touchCancel {
            reset(displayBounds: displayBounds, sink: sink)
            return true
        }

        let nx = min(max(event.x, 0), 1)
        let ny = min(max(event.y, 0), 1)
        let id = event.pointerID

        switch event.kind {
        case .touchDown:
            stopMomentum(at: currentCursor(in: displayBounds, sink: sink), sink: sink)
            if contacts.isEmpty {
                gestureStartTime = clientNow
                cooldownUntilZero = false
                maxFingers = 0
                maxLiftedTravelMm = 0
                if dragReleasePending {
                    dragReleasePending = false
                    dragReleaseDeadline = 0
                } else if (clientNow - recentTapUpTime) <= 0.220 {
                    tapDragArmed = true
                } else {
                    tapDragArmed = false
                }
            }
            contacts[id] = TpContact(id: id, normX: nx, normY: ny, startTime: clientNow)
        case .touchMove:
            if var existing = contacts[id] {
                existing.travelMm += mmDistance(existing.normX, existing.normY, nx, ny)
                existing.normX = nx
                existing.normY = ny
                contacts[id] = existing
            } else {
                if contacts.isEmpty { gestureStartTime = clientNow }
                contacts[id] = TpContact(id: id, normX: nx, normY: ny, startTime: clientNow)
            }
        case .touchUp:
            if let removed = contacts.removeValue(forKey: id) {
                maxLiftedTravelMm = max(maxLiftedTravelMm, removed.travelMm)
            }
        case .touchCancel, .scroll, .key:
            return false
        }

        maxFingers = max(maxFingers, contacts.count)
        if event.isMultiTouchFrame && !event.isFrameCommit {
            return true
        }
        return evaluate(displayBounds: displayBounds, sink: sink, clientNow: clientNow, hostNow: effectiveHostNow)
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
        if dragReleasePending && now >= dragReleaseDeadline {
            dragReleasePending = false
            dragReleaseDeadline = 0
            tapDragging = false
            setLeftButton(false, at: currentCursor(in: displayBounds, sink: sink), sink: sink)
        }
        guard momentumActive, now > momentumLastTick else { return }
        let elapsed = min(0.1, now - momentumLastTick)
        momentumLastTick = now
        momentumStepAccum += elapsed
        let step = 1.0 / 120.0
        let pt = currentCursor(in: displayBounds, sink: sink)

        while momentumStepAccum >= step && momentumActive {
            momentumStepAccum -= step
            scrollRemX += momentumVx * step
            scrollRemY += momentumVy * step
            let ix = Int32(scrollRemX.rounded(.towardZero))
            let iy = Int32(scrollRemY.rounded(.towardZero))
            if ix != 0 || iy != 0 {
                scrollRemX -= Double(ix)
                scrollRemY -= Double(iy)
                let phase: TouchMomentumPhase = momentumBeganPosted ? .continuous : .begin
                momentumBeganPosted = true
                sink.postScroll(at: pt, deltaX: ix, deltaY: iy, phase: .ended, momentumPhase: phase)
            }
            momentumVx *= 0.93
            momentumVy *= 0.93
            if hypot(momentumVx, momentumVy) < 18.0 {
                stopMomentum(at: pt, sink: sink)
            }
        }
    }

    func resetTouchOnly(displayBounds: CGRect?, sink: TouchInputSink) {
        reset(displayBounds: displayBounds, sink: sink)
    }

    func reset(displayBounds: CGRect?, sink: TouchInputSink) {
        let pt = currentCursor(in: displayBounds ?? .zero, sink: sink)
        stopMomentum(at: pt, sink: sink)
        if twoDidScroll {
            sink.postScroll(at: pt, deltaX: 0, deltaY: 0, phase: .ended, momentumPhase: .none)
        }
        physicalLeftHeld = false
        if physicalRightHeld {
            physicalRightHeld = false
            sink.postMouse(type: .rightMouseUp, at: pt, button: .right, deltaX: 0, deltaY: 0, clickState: 1)
        }
        if leftButtonHeld {
            setLeftButton(false, at: pt, sink: sink)
        }
        contacts.removeAll()
        singlePrev = nil
        filterX.reset()
        filterY.reset()
        remX = 0
        remY = 0
        cursorPoint = nil
        cachedUnionBounds = nil
        twoFingerActive = false
        twoTapEligible = false
        twoDidScroll = false
        twoPinchLocked = false
        pendingTwoTap = false
        pendingTwoMomentum = false
        scrollSamples.removeAll()
        _ = multiFingerRouter.reset()
        threeActive = false
        threeDragActive = false
        tapDragArmed = false
        tapDragging = false
        dragReleasePending = false
        cooldownUntilZero = false
        maxFingers = 0
        maxLiftedTravelMm = 0
    }

    private func evaluate(displayBounds: CGRect, sink: TouchInputSink, clientNow: TimeInterval, hostNow: TimeInterval) -> Bool {
        let count = contacts.count
        if count == 0 {
            let cursor = currentCursor(in: displayBounds, sink: sink)
            let wasRouterDragging = multiFingerRouter.reset()
            if threeDragActive || wasRouterDragging {
                threeDragActive = false
                setLeftButton(physicalLeftHeld, at: cursor, sink: sink)
            }
            if twoDidScroll {
                sink.postScroll(at: cursor, deltaX: 0, deltaY: 0, phase: .ended, momentumPhase: .none)
            }
            if tapDragging {
                dragReleasePending = true
                dragReleaseDeadline = hostNow + 0.150
            } else if physicalLeftHeld {
                // Keep physical press held while user repositions moving finger.
            } else if !suppressTapAndSystemGestures && ((twoFingerActive && twoTapEligible) || pendingTwoTap) {
                if (clientNow - gestureStartTime) < 0.220 && maxLiftedTravelMm < 4.0 {
                    sink.postMouse(type: .rightMouseDown, at: cursor, button: .right, deltaX: 0, deltaY: 0, clickState: 1)
                    sink.postMouse(type: .rightMouseUp, at: cursor, button: .right, deltaX: 0, deltaY: 0, clickState: 1)
                }
            } else if (twoFingerActive && twoDidScroll && !twoPinchLocked) || pendingTwoMomentum {
                launchMomentum(clientNow: clientNow, hostNow: hostNow)
            } else if !suppressTapAndSystemGestures && maxFingers == 1 && !cooldownUntilZero {
                if (clientNow - gestureStartTime) < 0.180 && maxLiftedTravelMm < 3.0 {
                    sink.postMouse(type: .leftMouseDown, at: cursor, button: .left, deltaX: 0, deltaY: 0, clickState: 1)
                    sink.postMouse(type: .leftMouseUp, at: cursor, button: .left, deltaX: 0, deltaY: 0, clickState: 1)
                    recentTapUpTime = clientNow
                }
            }
            singlePrev = nil
            filterX.reset()
            filterY.reset()
            remX = 0
            remY = 0
            if !tapDragging && !physicalLeftHeld && !momentumActive {
                cursorPoint = nil
            }
            twoFingerActive = false
            twoTapEligible = false
            twoDidScroll = false
            twoPinchLocked = false
            pendingTwoTap = false
            pendingTwoMomentum = false
            scrollSamples.removeAll()
            threeActive = false
            threeDragActive = false
            tapDragArmed = false
            cooldownUntilZero = false
            maxFingers = 0
            maxLiftedTravelMm = 0
            return true
        }

        if cooldownUntilZero {
            return true
        }

        if count == 1 {
            if twoFingerActive {
                pendingTwoTap = twoTapEligible
                pendingTwoMomentum = twoDidScroll && !twoPinchLocked
                twoFingerActive = false
                cooldownUntilZero = true
                return true
            }
            if threeActive || threeDragActive {
                let wasDragging = multiFingerRouter.reset()
                if threeDragActive || wasDragging {
                    threeDragActive = false
                    setLeftButton(physicalLeftHeld, at: currentCursor(in: displayBounds, sink: sink), sink: sink)
                }
                threeActive = false
                cooldownUntilZero = true
                return true
            }
            guard let c = contacts.values.first else { return false }
            let rawXMm = Double(c.normX) * activeWidthMm
            let rawYMm = Double(c.normY) * activeHeightMm
            if let prev = singlePrev, prev.id == c.id {
                let dt = min(max(clientNow - prev.clientTime, 0.001), 0.1)
                let filtX = filterX.filter(rawXMm, dtSeconds: dt)
                let filtY = filterY.filter(rawYMm, dtSeconds: dt)
                let fx = filtX - prev.filtX
                let fy = filtY - prev.filtY
                singlePrev = (c.id, filtX, filtY, clientNow)
                if tapDragArmed && !tapDragging && (c.travelMm >= 0.4 || hypot(fx, fy) >= 0.25) {
                    tapDragArmed = false
                    tapDragging = true
                    setLeftButton(true, at: currentCursor(in: displayBounds, sink: sink), sink: sink)
                }
                let speed = hypot(fx, fy) / dt
                let scale = 6.5 * pointerSpeedMultiplier * hostPointerSpeedGain * pointerGain(forSpeedMmS: speed)
                remX += fx * scale
                remY += fy * scale
                let ix = Int64(remX.rounded(.towardZero))
                let iy = Int64(remY.rounded(.towardZero))
                if ix != 0 || iy != 0 {
                    remX -= Double(ix)
                    remY -= Double(iy)
                    let cur = currentCursor(in: displayBounds, sink: sink)
                    let union = unionBounds(fallback: displayBounds, sink: sink, hostNow: hostNow)
                    let nextPt = CGPoint(
                        x: min(max(cur.x + CGFloat(ix), union.minX), max(union.minX, union.maxX - 1)),
                        y: min(max(cur.y + CGFloat(iy), union.minY), max(union.minY, union.maxY - 1))
                    )
                    cursorPoint = nextPt
                    let dragging = tapDragging || physicalLeftHeld
                    let eventType: CGEventType = dragging ? .leftMouseDragged : .mouseMoved
                    sink.postMouse(type: eventType, at: nextPt, button: .left, deltaX: ix, deltaY: iy, clickState: dragging ? 1 : 0)
                }
            } else {
                filterX.reset()
                filterY.reset()
                _ = filterX.filter(rawXMm, dtSeconds: 1.0 / 120.0)
                _ = filterY.filter(rawYMm, dtSeconds: 1.0 / 120.0)
                singlePrev = (c.id, rawXMm, rawYMm, clientNow)
            }
            return true
        }

        if count == 2 {
            if threeActive || threeDragActive {
                let wasDragging = multiFingerRouter.reset()
                if threeDragActive || wasDragging {
                    threeDragActive = false
                    setLeftButton(physicalLeftHeld, at: currentCursor(in: displayBounds, sink: sink), sink: sink)
                }
                threeActive = false
                cooldownUntilZero = true
                return true
            }
            tapDragArmed = false
            if tapDragging {
                tapDragging = false
                setLeftButton(false, at: currentCursor(in: displayBounds, sink: sink), sink: sink)
            }
            singlePrev = nil
            let sorted = contacts.values.sorted { $0.id < $1.id }
            let a = sorted[0]
            let b = sorted[1]
            let mx = 0.5 * (a.normX + b.normX)
            let my = 0.5 * (a.normY + b.normY)
            let distMm = mmDistance(a.normX, a.normY, b.normX, b.normY)
            if !twoFingerActive {
                twoFingerActive = true
                twoDidScroll = false
                twoPinchLocked = false
                twoTapEligible = abs(a.startTime - b.startTime) <= 0.060 && a.travelMm < 4.0 && b.travelMm < 4.0
                twoStartMid = (mx, my)
                twoPrevMid = (mx, my, clientNow)
                twoStartDistMm = distMm
                twoPinchRefDistMm = distMm
                scrollSamples.removeAll()
                return true
            }
            if a.travelMm >= 4.0 || b.travelMm >= 4.0 {
                twoTapEligible = false
            }
            guard let prev = twoPrevMid else { return true }
            let dt = min(max(clientNow - prev.time, 0.001), 0.1)
            let dxMm = Double(mx - prev.x) * activeWidthMm
            let dyMm = Double(my - prev.y) * activeHeightMm
            twoPrevMid = (mx, my, clientNow)
            let centroidMm = mmDistance(twoStartMid.x, twoStartMid.y, mx, my)
            let distDeltaMm = abs(distMm - twoStartDistMm)
            if !twoDidScroll && (twoPinchLocked || (distDeltaMm > 6.5 && distDeltaMm > centroidMm * 1.15)) {
                twoPinchLocked = true
                twoTapEligible = false
                let step = distMm - twoPinchRefDistMm
                if step >= 5.0 {
                    sink.postShortcut(keyCode: 24, modifiers: .maskCommand)
                    twoPinchRefDistMm = distMm
                } else if step <= -5.0 {
                    sink.postShortcut(keyCode: 27, modifiers: .maskCommand)
                    twoPinchRefDistMm = distMm
                }
                return true
            }
            let scrollPtsPerMm = 7.5 * scrollSpeedMultiplier
            let pxX = dxMm * scrollPtsPerMm
            let pxY = dyMm * scrollPtsPerMm
            if hypot(dxMm, dyMm) > 0.25 || centroidMm > 1.5 {
                scrollRemX += pxX
                scrollRemY += pxY
                let ix = Int32(scrollRemX.rounded(.towardZero))
                let iy = Int32(scrollRemY.rounded(.towardZero))
                scrollRemX -= Double(ix)
                scrollRemY -= Double(iy)
                if ix != 0 || iy != 0 {
                    let phase: TouchScrollPhase = twoDidScroll ? .changed : .began
                    let cursor = currentCursor(in: displayBounds, sink: sink)
                    sink.postScroll(at: cursor, deltaX: ix, deltaY: iy, phase: phase, momentumPhase: .none)
                    twoDidScroll = true
                } else if !twoDidScroll {
                    twoDidScroll = true
                }
                twoTapEligible = false
                scrollSamples.append(ScrollSample(timestamp: clientNow, vxPtsPerS: pxX / dt, vyPtsPerS: pxY / dt))
                scrollSamples.removeAll { (clientNow - $0.timestamp) > 0.050 }
            }
            return true
        }

        // count >= 3: unified MultiFingerGestureRouter (3-finger drag & 3/4-finger Mission Control / Spaces)
        let cursor = currentCursor(in: displayBounds, sink: sink)
        if twoDidScroll {
            sink.postScroll(at: cursor, deltaX: 0, deltaY: 0, phase: .ended, momentumPhase: .none)
            twoDidScroll = false
        }
        twoFingerActive = false
        twoTapEligible = false
        twoPinchLocked = false
        if tapDragging {
            tapDragging = false
            setLeftButton(physicalLeftHeld, at: cursor, sink: sink)
        }
        if suppressTapAndSystemGestures {
            if multiFingerRouter.reset() || threeDragActive {
                threeDragActive = false
                setLeftButton(physicalLeftHeld, at: cursor, sink: sink)
            }
            threeActive = false
            return true
        }
        let sumX = contacts.values.reduce(Float(0)) { $0 + $1.normX }
        let sumY = contacts.values.reduce(Float(0)) { $0 + $1.normY }
        let cx = Double(sumX) / Double(count)
        let cy = Double(sumY) / Double(count)
        threeActive = true

        let step = multiFingerRouter.processFrame(
            contactCount: count,
            centroidX: cx,
            centroidY: cy,
            timestamp: clientNow,
            allowThreeFingerDrag: true,
            onBeforeSystemGesture: { [self] in
                self.stopMomentum(at: cursor, sink: sink)
                if self.threeDragActive {
                    self.threeDragActive = false
                }
                if self.leftButtonHeld && !self.physicalLeftHeld {
                    self.setLeftButton(false, at: cursor, sink: sink)
                }
            }
        )
        switch step {
        case .threeFingerDragBegin:
            threeDragActive = true
            setLeftButton(true, at: cursor, sink: sink)
        case .threeFingerDragMove(let dx, let dy):
            let dxMm = dx * activeWidthMm
            let dyMm = dy * activeHeightMm
            let scale = 6.5 * pointerSpeedMultiplier * hostPointerSpeedGain
            remX += dxMm * scale
            remY += dyMm * scale
            let ix = Int64(remX.rounded(.towardZero))
            let iy = Int64(remY.rounded(.towardZero))
            if ix != 0 || iy != 0 {
                remX -= Double(ix)
                remY -= Double(iy)
                let cur = currentCursor(in: displayBounds, sink: sink)
                let union = unionBounds(fallback: displayBounds, sink: sink, hostNow: hostNow)
                let nextPt = CGPoint(
                    x: min(max(cur.x + CGFloat(ix), union.minX), max(union.minX, union.maxX - 1)),
                    y: min(max(cur.y + CGFloat(iy), union.minY), max(union.minY, union.maxY - 1))
                )
                cursorPoint = nextPt
                sink.postMouse(type: .leftMouseDragged, at: nextPt, button: .left, deltaX: ix, deltaY: iy, clickState: 1)
            }
        case .threeFingerDragEnd:
            threeDragActive = false
            setLeftButton(physicalLeftHeld, at: cursor, sink: sink)
            cooldownUntilZero = true
        case .triggered, .cooldown:
            threeDragActive = false
            cooldownUntilZero = true
        case .pendingStabilization, .ignored:
            break
        }
        return true
    }

    private func launchMomentum(clientNow: TimeInterval, hostNow: TimeInterval) {
        var sumW = 0.0
        var sumVx = 0.0
        var sumVy = 0.0
        for s in scrollSamples {
            let age = max(0.0, clientNow - s.timestamp)
            if age > 0.050 { continue }
            let w = 1.0 + (0.050 - age) / 0.050
            sumW += w
            sumVx += w * s.vxPtsPerS
            sumVy += w * s.vyPtsPerS
        }
        scrollSamples.removeAll()
        guard sumW > 0 else { return }
        let vx = sumVx / sumW
        let vy = sumVy / sumW
        guard hypot(vx, vy) >= 40.0 else { return }
        momentumActive = true
        momentumBeganPosted = false
        momentumVx = vx
        momentumVy = vy
        momentumLastTick = hostNow
        momentumStepAccum = 0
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

    private func stopMomentum(at point: CGPoint, sink: TouchInputSink) {
        if momentumActive && momentumBeganPosted {
            sink.postScroll(at: point, deltaX: 0, deltaY: 0, phase: .ended, momentumPhase: .end)
        }
        momentumActive = false
        momentumBeganPosted = false
        momentumVx = 0
        momentumVy = 0
        momentumStepAccum = 0
        scrollRemX = 0
        scrollRemY = 0
    }

    private func setLeftButton(_ down: Bool, at point: CGPoint, sink: TouchInputSink) {
        guard leftButtonHeld != down else { return }
        leftButtonHeld = down
        sink.postMouse(
            type: down ? .leftMouseDown : .leftMouseUp,
            at: point,
            button: .left,
            deltaX: 0,
            deltaY: 0,
            clickState: 1
        )
    }

    private func currentCursor(in bounds: CGRect, sink: TouchInputSink) -> CGPoint {
        if let cursorPoint { return cursorPoint }
        if let sys = sink.currentCursorLocation() { return sys }
        return CGPoint(x: bounds.midX, y: bounds.midY)
    }

    private func mmDistance(_ x1: Float, _ y1: Float, _ x2: Float, _ y2: Float) -> Double {
        let dx = Double(x2 - x1) * activeWidthMm
        let dy = Double(y2 - y1) * activeHeightMm
        return hypot(dx, dy)
    }
}
