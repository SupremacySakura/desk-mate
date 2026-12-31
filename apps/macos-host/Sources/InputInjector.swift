import AppKit
import CoreGraphics
import Foundation

/// Stateful 4-mode multi-touch interpreter running on normalized tablet input.
final class TouchInputEngine {
    private struct ActiveContact {
        let id: Int
        var normX: Float
        var normY: Float
        let downX: Float
        let downY: Float
        let downTime: TimeInterval
        var lastNormX: Float
        var lastNormY: Float
    }

    private struct PendingSinglePress {
        let id: Int
        let startPoint: CGPoint
        let startNormX: Float
        let startNormY: Float
        let startTime: TimeInterval
        var movedExceedsTap: Bool
    }

    private enum KeyCodes {
        static let equal: CGKeyCode = 24     // ⌘+
        static let minus: CGKeyCode = 27     // ⌘-
        static let leftArrow: CGKeyCode = 123
        static let rightArrow: CGKeyCode = 124
        static let downArrow: CGKeyCode = 125
        static let upArrow: CGKeyCode = 126
    }

    private let sink: TouchInputSink
    private var currentMode: TouchInputMode
    private var fallbackNotified = false

    private var contacts: [Int: ActiveContact] = [:]
    private var primaryID: Int?
    private var maxFingersInGesture = 0
    private var gestureCooldownUntilZero = false

    private var lastCursorPoint: CGPoint?
    private var lastClickTime: TimeInterval = 0
    private var lastClickPoint: CGPoint?
    private var clickCount: Int64 = 1

    private var pendingSingle: PendingSinglePress?
    private var singleDragging = false
    private var trackpadLatchDragging = false
    private var trackpadCursor: CGPoint?
    private var trackpadLastNorm: (x: Float, y: Float)?

    private var twoFingerActive = false
    private var twoFingerStartTime: TimeInterval = 0
    private var twoFingerStartMidNorm: (x: Float, y: Float) = (0, 0)
    private var twoFingerPrevMidNorm: (x: Float, y: Float) = (0, 0)
    private var twoFingerStartDistPts: CGFloat = 0
    private var twoFingerPinchRefDistNorm: Float = 0
    private var twoFingerLockedPinch = false
    private var twoFingerDidScroll = false

    private var scrollRemainderX: Double = 0
    private var scrollRemainderY: Double = 0

    private let multiFingerRouter: MultiFingerGestureRouter
    private var multiFingerDragActive = false

    private var virtualHIDActive = false
    private var virtualHIDActiveMode: TouchInputMode?
    private let quartzTrackpad: QuartzTrackpadSurfaceState
    var isDrawingTabletMode: Bool = false {
        didSet {
            quartzTrackpad.suppressTapAndSystemGestures = isDrawingTabletMode
        }
    }
    var hostPointerSpeedGain: Double = 1.0 {
        didSet {
            let clamped = hostPointerSpeedGain.isFinite ? max(0.5, min(2.0, hostPointerSpeedGain)) : 1.0
            if hostPointerSpeedGain != clamped {
                hostPointerSpeedGain = clamped
                return
            }
            quartzTrackpad.hostPointerSpeedGain = clamped
        }
    }
    private var pressedKeyCodes: Set<CGKeyCode> = []
    private var pressedConsumerUsages: Set<UInt32> = []
    private var heldModifierSnapshotMask: Int = 0
    private var activeModifierFlags: CGEventFlags = []

    // External native mouse state (InputKind::Mouse = 8)
    private var pressedMouseButtons: Set<UInt32> = []
    private var lastMouseClickTime: TimeInterval = 0
    private var lastMouseClickPoint: CGPoint?
    private var lastMouseClickButton: UInt32 = 0
    private var mouseClickCount: Int64 = 1
    private var mouseScrollRemainderX: Double = 0
    private var mouseScrollRemainderY: Double = 0
    private var mouseAtBottomEdge = false
    private var dockEdgeNudgeGeneration: UInt64 = 0
    var enableDockEdgeNudge: Bool = true

    // Stylus / Pen high-priority absolute routing state
    private var penInProximity = false
    private var penActive = false
    private var penLastInactiveTime: TimeInterval?
    private var penIsEraser = false
    private var penTipDown = false
    private var penUsingSecondaryButton = false
    private var penLastPoint: CGPoint?
    private let penDeviceID: UInt64 = 1

    // Canvas gesture passthrough state (kInputFlagCanvasTouch = 0x0020)
    private var canvasTouchActive = false
    private var canvasMagnifyActive = false
    private var canvasPrevDistPts: CGFloat = 0

    // Legacy single-pointer / pre-multitouch fallback state
    private var legacyLastPoint: CGPoint?
    private var legacyPrimaryDown = false

    var hasActiveMomentum: Bool {
        quartzTrackpad.hasActiveMomentum
    }

    var multiFingerGestureMode: MultiFingerGestureMode {
        get { multiFingerRouter.mode }
        set {
            multiFingerRouter.mode = newValue
            quartzTrackpad.multiFingerGestureMode = newValue
        }
    }

    init(
        sink: TouchInputSink,
        mode: TouchInputMode = .compatibleGestures,
        multiFingerGestureMode: MultiFingerGestureMode = .auto,
        hostPointerSpeedGain: Double = 1.0,
        preferencesProvider: MacTrackpadPreferencesProvider = SystemMacTrackpadPreferencesProvider(),
        gestureExecutor: MacSystemGestureExecutor = SystemMacGestureExecutor()
    ) {
        self.sink = sink
        self.currentMode = mode
        let clampedGain = hostPointerSpeedGain.isFinite ? max(0.5, min(2.0, hostPointerSpeedGain)) : 1.0
        self.hostPointerSpeedGain = clampedGain
        self.multiFingerRouter = MultiFingerGestureRouter(
            mode: multiFingerGestureMode,
            preferencesProvider: preferencesProvider,
            executor: gestureExecutor
        )
        self.quartzTrackpad = QuartzTrackpadSurfaceState(
            multiFingerRouter: MultiFingerGestureRouter(
                mode: multiFingerGestureMode,
                preferencesProvider: preferencesProvider,
                executor: gestureExecutor
            )
        )
        self.quartzTrackpad.hostPointerSpeedGain = clampedGain
    }

    var mode: TouchInputMode {
        get { currentMode }
        set {
            guard newValue != currentMode else { return }
            reset(displayBounds: nil)
            sink.resetVirtualHID()
            currentMode = newValue
            fallbackNotified = false
        }
    }

    var isUsingFallbackBackend: Bool {
        guard currentMode.usesVirtualHIDWhenAvailable else { return false }
        return !sink.virtualHIDAvailable(for: currentMode)
    }

    func capabilityStatus(probeDetail: String = "") -> TouchCapabilityStatus {
        let hidOK = sink.virtualHIDAvailable(for: currentMode)
        switch currentMode {
        case .nativeTouch:
            if hidOK {
                return TouchCapabilityStatus(
                    virtualHIDAvailable: true,
                    fallbackActive: false,
                    activeBackendLabel: "虚拟触摸屏 HID (最多 10 触点)",
                    statusDetail: "已启用 IOHIDUserDevice 原生多点触控通路。"
                )
            }
            return TouchCapabilityStatus(
                virtualHIDAvailable: false,
                fallbackActive: true,
                activeBackendLabel: "兼容手势映射（回退）",
                statusDetail: probeDetail.isEmpty ? "当前签名未包含 virtual HID 权限，已自动使用兼容手势映射。" : probeDetail
            )
        case .virtualTrackpad:
            if hidOK {
                return TouchCapabilityStatus(
                    virtualHIDAvailable: true,
                    fallbackActive: false,
                    activeBackendLabel: "虚拟妙控板 HID",
                    statusDetail: "已启用 IOHIDUserDevice 妙控板模拟通路。"
                )
            }
            return TouchCapabilityStatus(
                virtualHIDAvailable: false,
                fallbackActive: false,
                activeBackendLabel: "Quartz 物理触控板引擎",
                statusDetail: "与键鼠模式同款物理触控板引擎（One-Euro 滤波、分段加速、120 Hz 惯性滚动、轻拍拖拽与多指手势）。"
            )
        case .compatibleGestures:
            return TouchCapabilityStatus(
                virtualHIDAvailable: hidOK,
                fallbackActive: false,
                activeBackendLabel: "兼容手势映射",
                statusDetail: "使用 CoreGraphics 事件与系统快捷键执行单指 / 多指操作。"
            )
        case .singleTouchOnly:
            return TouchCapabilityStatus(
                virtualHIDAvailable: hidOK,
                fallbackActive: false,
                activeBackendLabel: "仅单点触控",
                statusDetail: "仅处理主触点点击与拖动，忽略多指手势。"
            )
        }
    }

    @discardableResult
    func process(_ event: DMInputEventValue, displayBounds: CGRect, now: TimeInterval = ProcessInfo.processInfo.systemUptime) -> Bool {
        let effectiveTime = event.timestampUs > 0 ? TimeInterval(event.timestampUs) * 1.0e-6 : now
        if event.kind == .key {
            return processKeyEvent(event)
        }
        if event.kind == .mouse {
            return processMouseEvent(event, displayBounds: displayBounds, now: effectiveTime)
        }
        if event.isTrackpadSurface {
            if penTipDown && (event.kind == .touchDown || event.kind == .touchMove) {
                let pt = penLastPoint ?? lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY)
                postPenTipUp(at: pt)
            }
            if sink.virtualHIDAvailable(for: .virtualTrackpad) {
                return processTrackpadVirtualHID(event, displayBounds: displayBounds, now: effectiveTime)
            }
            return quartzTrackpad.process(event, displayBounds: displayBounds, sink: sink, clientNow: effectiveTime, hostNow: now)
        }
        guard displayBounds.width > 0, displayBounds.height > 0 else { return false }
        let isTouchPointer = (event.kind == .touchDown || event.kind == .touchMove || event.kind == .touchUp || event.kind == .touchCancel)
        let isSingleFingerTouch = isTouchPointer && !event.isCanvasTouch && event.reportedContactCount <= 1
        let isActiveMultitouchGesture =
            contacts.count >= 2 || twoFingerActive || twoFingerDidScroll ||
            multiFingerRouter.isActive || maxFingersInGesture >= 2 || canvasTouchActive
        if isSingleFingerTouch && !isActiveMultitouchGesture && isPenPalmProtected(at: effectiveTime) {
            releaseResidualSingleFingerPress(displayBounds: displayBounds)
            return false
        }

        if event.isCanvasTouch && !canvasTouchActive {
            releaseResidualSingleFingerPress(displayBounds: displayBounds)
            canvasTouchActive = true
            canvasPrevDistPts = 0
        }

        if !event.isCanvasTouch && !canvasTouchActive && currentMode == .virtualTrackpad {
            if sink.virtualHIDAvailable(for: .virtualTrackpad) {
                return processTrackpadVirtualHID(event, displayBounds: displayBounds, now: effectiveTime)
            }
            let adapted = adaptDisplayEventForTrackpad(event, displayBounds: displayBounds)
            // Full-screen tablet display is ~1.9x wider than the half-width keyboard trackpad box.
            return quartzTrackpad.process(
                adapted,
                displayBounds: displayBounds,
                sink: sink,
                clientNow: effectiveTime,
                hostNow: now,
                surfaceWidthMm: 230.0
            )
        }
        if !event.isMultiTouchFrame {
            return processLegacyEvent(event, displayBounds: displayBounds, now: effectiveTime)
        }

        let x = clamp(event.x)
        let y = clamp(event.y)
        let id = event.pointerID

        switch event.kind {
        case .touchDown:
            contacts[id] = makeContact(id: id, x: x, y: y, downTime: effectiveTime)
            if primaryID == nil {
                primaryID = id
            }
        case .touchMove:
            if var existing = contacts[id] {
                existing.lastNormX = existing.normX
                existing.lastNormY = existing.normY
                existing.normX = x
                existing.normY = y
                contacts[id] = existing
            } else {
                contacts[id] = makeContact(id: id, x: x, y: y, downTime: effectiveTime)
                if primaryID == nil {
                    primaryID = id
                }
            }
        case .touchUp:
            contacts.removeValue(forKey: id)
        case .touchCancel:
            if (event.isCanvasTouch || canvasTouchActive) && event.isFrameCommit {
                contacts.removeAll()
            } else {
                contacts.removeValue(forKey: id)
            }
        case .scroll, .key, .mouse:
            return false
        }

        maxFingersInGesture = max(maxFingersInGesture, contacts.count)

        guard event.isFrameCommit else {
            return true
        }

        return evaluateFrame(displayBounds: displayBounds, now: effectiveTime, isCancel: event.kind == .touchCancel)
    }

    func tick(displayBounds: CGRect, now: TimeInterval = ProcessInfo.processInfo.systemUptime) {
        quartzTrackpad.tick(displayBounds: displayBounds, sink: sink, now: now)
        guard displayBounds.width > 0, displayBounds.height > 0 else { return }
        guard !gestureCooldownUntilZero, !canvasTouchActive, contacts.count == 1, !isPenPalmProtected(at: now) else { return }

        switch currentMode {
        case .compatibleGestures:
            if let pending = pendingSingle, (now - pending.startTime) >= 0.045 {
                commitSinglePressIfNeeded(displayBounds: displayBounds, now: now)
            }
        case .nativeTouch:
            if !sink.virtualHIDAvailable(for: .nativeTouch),
               let pending = pendingSingle, (now - pending.startTime) >= 0.045 {
                commitSinglePressIfNeeded(displayBounds: displayBounds, now: now)
            }
        case .virtualTrackpad:
            // Handled by quartzTrackpad.tick(...) above.
            break
        case .singleTouchOnly:
            break
        }
    }

    private func makeContact(id: Int, x: Float, y: Float, downTime: TimeInterval) -> ActiveContact {
        ActiveContact(id: id, normX: x, normY: y, downX: x, downY: y, downTime: downTime, lastNormX: x, lastNormY: y)
    }

    @discardableResult
    func processPen(
        _ event: DMPenInputEventValue,
        displayBounds: CGRect,
        now: TimeInterval = ProcessInfo.processInfo.systemUptime
    ) -> Bool {
        guard displayBounds.width > 0, displayBounds.height > 0 else { return false }
        let effectiveTime = event.timestampUs > 0 ? TimeInterval(event.timestampUs) * 1.0e-6 : now
        let isHoverOrActive = (event.phase == .hoverEnter || event.phase == .hoverMove || event.phase == .down || event.phase == .move)
        let isTipContact = (event.phase == .down) || (event.phase == .move && event.tipDown)
        if isTipContact {
            let settlePoint = penLastPoint ?? lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY)
            if quartzTrackpad.hasActiveTouchOrMomentum {
                quartzTrackpad.resetTouchOnly(displayBounds: displayBounds, sink: sink)
            }
            if virtualHIDActive {
                _ = sink.sendVirtualHID(mode: virtualHIDActiveMode ?? currentMode, contacts: [], primaryButton: false)
                virtualHIDActive = false
                virtualHIDActiveMode = nil
            }
            endCanvasMagnifyIfNeeded(at: settlePoint)
            if twoFingerDidScroll {
                sink.postScroll(at: settlePoint, deltaX: 0, deltaY: 0, phase: .ended)
                twoFingerDidScroll = false
            }
            if singleDragging || trackpadLatchDragging || legacyPrimaryDown {
                sink.postMouse(type: .leftMouseUp, at: settlePoint, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                singleDragging = false
                trackpadLatchDragging = false
                legacyPrimaryDown = false
            }
            contacts.removeAll()
            pendingSingle = nil
            canvasTouchActive = false
            canvasPrevDistPts = 0
        } else if isHoverOrActive {
            releaseResidualSingleFingerPress(displayBounds: displayBounds)
        }

        if isHoverOrActive {
            penActive = true
        } else {
            penActive = false
            penLastInactiveTime = effectiveTime
        }

        let isEraser = event.isEraser
        let buttons = event.tabletButtonsMask

        if event.phase == .hoverExit || event.phase == .cancel {
            let exitPoint = penLastPoint ?? lastCursorPoint ?? mapPoint(event.x, event.y, in: displayBounds)
            if penTipDown {
                sink.postTabletPoint(
                    phase: event.phase == .cancel ? .cancel : .up,
                    at: exitPoint,
                    pressure: 0.0,
                    tiltX: Double(event.tiltX),
                    tiltY: Double(event.tiltY),
                    buttons: 0,
                    isEraser: penIsEraser,
                    useSecondaryButton: penUsingSecondaryButton,
                    clickState: clickCount,
                    deviceID: penDeviceID
                )
                penTipDown = false
                penUsingSecondaryButton = false
            }
            if penInProximity {
                sink.postTabletProximity(
                    entering: false,
                    isEraser: penIsEraser,
                    deviceID: penDeviceID,
                    at: exitPoint
                )
                penInProximity = false
            }
            return true
        }

        let point = mapPoint(event.x, event.y, in: displayBounds)

        if isHoverOrActive {
            ensureCursorInDisplay(at: point, displayBounds: displayBounds)
        }

        if !penInProximity || penIsEraser != isEraser {
            if penInProximity {
                let exitPoint = penLastPoint ?? lastCursorPoint ?? point
                sink.postTabletProximity(
                    entering: false,
                    isEraser: penIsEraser,
                    deviceID: penDeviceID,
                    at: exitPoint
                )
            }
            sink.postTabletProximity(
                entering: true,
                isEraser: isEraser,
                deviceID: penDeviceID,
                at: point
            )
            penInProximity = true
            penIsEraser = isEraser
        }

        switch event.phase {
        case .hoverEnter, .hoverMove:
            if penTipDown {
                postPenTipUp(
                    at: point, tiltX: Double(event.tiltX), tiltY: Double(event.tiltY),
                    buttons: buttons & ~1, isEraser: isEraser
                )
            }
            sink.postTabletPoint(
                phase: event.phase,
                at: point,
                pressure: 0.0,
                tiltX: Double(event.tiltX),
                tiltY: Double(event.tiltY),
                buttons: buttons,
                isEraser: isEraser,
                useSecondaryButton: false,
                clickState: 0,
                deviceID: penDeviceID
            )
        case .down:
            postPenTipDown(at: point, event: event, now: effectiveTime, buttons: buttons, isEraser: isEraser)
        case .move:
            let effectivePhase: DMPenPhase = (penTipDown || event.tipDown) ? .move : .hoverMove
            if !penTipDown && event.tipDown {
                postPenTipDown(at: point, event: event, now: effectiveTime, buttons: buttons, isEraser: isEraser)
            } else {
                sink.postTabletPoint(
                    phase: effectivePhase,
                    at: point,
                    pressure: effectivePhase == .move ? Double(event.pressure) : 0.0,
                    tiltX: Double(event.tiltX),
                    tiltY: Double(event.tiltY),
                    buttons: effectivePhase == .move ? (buttons | 1) : buttons,
                    isEraser: isEraser,
                    useSecondaryButton: penUsingSecondaryButton,
                    clickState: effectivePhase == .move ? clickCount : 0,
                    deviceID: penDeviceID
                )
            }
        case .up:
            postPenTipUp(
                at: point, tiltX: Double(event.tiltX), tiltY: Double(event.tiltY),
                buttons: buttons & ~1, isEraser: isEraser
            )
        case .hoverExit, .cancel:
            break
        }
        penLastPoint = point
        lastCursorPoint = point
        return true
    }

    func reset(displayBounds: CGRect?) {
        releaseAllKeys()
        quartzTrackpad.reset(displayBounds: displayBounds, sink: sink)
        let point = penLastPoint ?? lastCursorPoint ?? legacyLastPoint ?? (displayBounds.map { CGPoint(x: $0.midX, y: $0.midY) } ?? .zero)
        releaseAllMouseButtons(at: point)
        if penTipDown {
            postPenTipUp(at: point)
        }
        if penInProximity {
            sink.postTabletProximity(entering: false, isEraser: penIsEraser, deviceID: penDeviceID, at: point)
            penInProximity = false
        }
        penIsEraser = false
        penActive = false
        penLastInactiveTime = nil
        penLastPoint = nil
        endCanvasMagnifyIfNeeded(at: point)
        if twoFingerDidScroll {
            sink.postScroll(at: point, deltaX: 0, deltaY: 0, phase: .ended)
            twoFingerDidScroll = false
        }
        let wasMultiDragging = multiFingerRouter.reset()
        if singleDragging || trackpadLatchDragging || legacyPrimaryDown || multiFingerDragActive || wasMultiDragging {
            sink.postMouse(type: .leftMouseUp, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
        }
        if virtualHIDActive {
            _ = sink.sendVirtualHID(mode: virtualHIDActiveMode ?? currentMode, contacts: [], primaryButton: false)
            virtualHIDActive = false
            virtualHIDActiveMode = nil
        }
        contacts.removeAll()
        primaryID = nil
        maxFingersInGesture = 0
        gestureCooldownUntilZero = false
        pendingSingle = nil
        singleDragging = false
        multiFingerDragActive = false
        trackpadLatchDragging = false
        trackpadCursor = nil
        trackpadLastNorm = nil
        legacyPrimaryDown = false
        twoFingerActive = false
        twoFingerLockedPinch = false
        canvasTouchActive = false
        canvasPrevDistPts = 0
        scrollRemainderX = 0
        scrollRemainderY = 0
        mouseScrollRemainderX = 0
        mouseScrollRemainderY = 0
        cancelDockEdgeNudge()
    }

    private func isPenPalmProtected(at time: TimeInterval) -> Bool {
        if penActive {
            return true
        }
        guard let inactiveAt = penLastInactiveTime else {
            return false
        }
        let elapsed = time - inactiveAt
        return elapsed >= 0.0 && elapsed < (0.450 - 1.0e-6)
    }

    private func releaseResidualSingleFingerPress(displayBounds: CGRect?) {
        guard contacts.count <= 1 && !twoFingerActive && !twoFingerDidScroll &&
              !multiFingerRouter.isActive && !canvasTouchActive && maxFingersInGesture <= 1 else {
            return
        }
        if singleDragging || trackpadLatchDragging || legacyPrimaryDown {
            let pt = lastCursorPoint ?? (displayBounds.map { CGPoint(x: $0.midX, y: $0.midY) } ?? .zero)
            sink.postMouse(type: .leftMouseUp, at: pt, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
            singleDragging = false
            trackpadLatchDragging = false
            legacyPrimaryDown = false
        }
        if virtualHIDActive && contacts.count <= 1 {
            _ = sink.sendVirtualHID(mode: virtualHIDActiveMode ?? currentMode, contacts: [], primaryButton: false)
            virtualHIDActive = false
            virtualHIDActiveMode = nil
        }
        if quartzTrackpad.hasSingleFingerLeftButtonHeld {
            quartzTrackpad.resetTouchOnly(displayBounds: displayBounds, sink: sink)
        }
        contacts.removeAll()
        pendingSingle = nil
        primaryID = nil
        maxFingersInGesture = 0
    }

    private func endCanvasMagnifyIfNeeded(at point: CGPoint) {
        if canvasMagnifyActive {
            sink.postMagnify(at: point, magnification: 0.0, phase: .ended)
            canvasMagnifyActive = false
        }
    }

    private func adaptDisplayEventForTrackpad(_ event: DMInputEventValue, displayBounds: CGRect) -> DMInputEventValue {
        let aspect: Float = displayBounds.height > 0 ? Float(displayBounds.width / displayBounds.height) : 1.6
        let pointerWire = (event.keycode >> 16) & 0xFFFF
        let scrollWire = event.keycode & 0xFFFF
        let pointerSpeed: Float = (pointerWire >= 400 && pointerWire <= 4000) ? (Float(pointerWire) / 1000.0) : 0
        let scrollCode: UInt32 = (scrollWire >= 250 && scrollWire <= 4000) ? scrollWire : 0
        return DMInputEventValue(
            kind: event.kind,
            pointerID: event.pointerID,
            flags: event.flags | 0x0008,
            x: event.x,
            y: event.y,
            dx: aspect,
            dy: pointerSpeed,
            keycode: scrollCode,
            timestampUs: event.timestampUs
        )
    }

    // MARK: - Frame Evaluation Dispatch

    private func evaluateFrame(displayBounds: CGRect, now: TimeInterval, isCancel: Bool = false) -> Bool {
        if canvasTouchActive {
            return evaluateCanvasTouchFrame(displayBounds: displayBounds, now: now)
        }
        switch currentMode {
        case .singleTouchOnly:
            return evaluateSingleTouchOnlyFrame(displayBounds: displayBounds, now: now)
        case .compatibleGestures:
            return evaluateCompatibleGesturesFrame(displayBounds: displayBounds, now: now)
        case .virtualTrackpad:
            if sink.virtualHIDAvailable(for: .virtualTrackpad) {
                return dispatchVirtualTrackpadHID(displayBounds: displayBounds, now: now, isCancel: isCancel)
            }
            return evaluateRelativeTrackpadFrame(displayBounds: displayBounds, now: now, isCancel: isCancel)
        case .nativeTouch:
            if sink.virtualHIDAvailable(for: .nativeTouch) {
                return dispatchNativeTouchHID(displayBounds: displayBounds, now: now)
            }
            return evaluateCompatibleGesturesFrame(displayBounds: displayBounds, now: now)
        }
    }

    private func evaluateCanvasTouchFrame(displayBounds: CGRect, now: TimeInterval) -> Bool {
        let count = contacts.count
        if count == 0 {
            let point = lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY)
            endCanvasMagnifyIfNeeded(at: point)
            endTwoFingerScrollIfNeeded(at: point)
            resetGestureTrackingOnly()
            canvasTouchActive = false
            canvasPrevDistPts = 0
            return true
        }

        if count != 2 {
            let point = lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY)
            endCanvasMagnifyIfNeeded(at: point)
            endTwoFingerScrollIfNeeded(at: point)
            twoFingerActive = false
            twoFingerLockedPinch = false
            gestureCooldownUntilZero = true
            return true
        }

        if gestureCooldownUntilZero {
            return true
        }

        let sorted = contacts.values.sorted { $0.id < $1.id }
        guard sorted.count >= 2 else { return false }
        let c0 = sorted[0]
        let c1 = sorted[1]
        let mx = (c0.normX + c1.normX) * 0.5
        let my = (c0.normY + c1.normY) * 0.5
        let distPts = hypot(
            CGFloat(c0.normX - c1.normX) * displayBounds.width,
            CGFloat(c0.normY - c1.normY) * displayBounds.height
        )
        let targetPoint = mapPoint(mx, my, in: displayBounds)

        if !twoFingerActive {
            twoFingerActive = true
            twoFingerStartTime = now
            twoFingerStartMidNorm = (mx, my)
            twoFingerPrevMidNorm = (mx, my)
            twoFingerStartDistPts = distPts
            canvasPrevDistPts = distPts
            twoFingerLockedPinch = false
            twoFingerDidScroll = false
            scrollRemainderX = 0
            scrollRemainderY = 0
            ensureCursorInDisplay(at: targetPoint, displayBounds: displayBounds, alwaysWarp: true)
            return true
        }

        let centerPts = hypot(
            CGFloat(mx - twoFingerStartMidNorm.x) * displayBounds.width,
            CGFloat(my - twoFingerStartMidNorm.y) * displayBounds.height
        )
        let distChangePts = abs(distPts - twoFingerStartDistPts)

        if !twoFingerDidScroll && (twoFingerLockedPinch || (distChangePts > 14.0 && distChangePts > centerPts * 1.15)) {
            twoFingerLockedPinch = true
            if !canvasMagnifyActive {
                ensureCursorInDisplay(at: targetPoint, displayBounds: displayBounds, alwaysWarp: true)
                sink.postMagnify(at: targetPoint, magnification: 0.0, phase: .began)
                canvasMagnifyActive = true
            }
            if canvasPrevDistPts > 1.0 {
                let rawDelta = Double((distPts - canvasPrevDistPts) / canvasPrevDistPts)
                let clampedDelta = min(max(rawDelta, -0.5), 0.5)
                if abs(clampedDelta) >= 0.002 {
                    sink.postMagnify(at: targetPoint, magnification: clampedDelta, phase: .changed)
                    canvasPrevDistPts = distPts
                    lastCursorPoint = targetPoint
                }
            } else {
                canvasPrevDistPts = distPts
            }
            return true
        }

        if !twoFingerLockedPinch && (twoFingerDidScroll || centerPts > 6.0) {
            let dxNorm = mx - twoFingerPrevMidNorm.x
            let dyNorm = my - twoFingerPrevMidNorm.y
            twoFingerPrevMidNorm = (mx, my)
            canvasPrevDistPts = distPts

            ensureCursorInDisplay(at: targetPoint, displayBounds: displayBounds)
            lastCursorPoint = targetPoint

            postTrackpadScroll(dxNorm: dxNorm, dyNorm: dyNorm, in: displayBounds, at: targetPoint)
        }
        return true
    }

    // MARK: - Mode 1: Native Touch Screen (IOHIDUserDevice)

    private func dispatchNativeTouchHID(displayBounds: CGRect, now: TimeInterval) -> Bool {
        let count = contacts.count
        if count == 0 {
            _ = multiFingerRouter.reset()
            gestureCooldownUntilZero = false
            maxFingersInGesture = 0
            let hadHID = virtualHIDActive
            virtualHIDActive = false
            virtualHIDActiveMode = nil
            if hadHID {
                return sink.sendVirtualHID(mode: .nativeTouch, contacts: [], primaryButton: false)
            }
            return true
        }

        if gestureCooldownUntilZero {
            return true
        }

        if count >= 3 {
            let active = Array(contacts.values)
            let cx = Double(active.reduce(Float(0)) { $0 + $1.normX }) / Double(active.count)
            let cy = Double(active.reduce(Float(0)) { $0 + $1.normY }) / Double(active.count)
            let step = multiFingerRouter.processFrame(
                contactCount: count,
                centroidX: cx,
                centroidY: cy,
                timestamp: now,
                allowThreeFingerDrag: false,
                onBeforeSystemGesture: { [self] in
                    if self.virtualHIDActive {
                        _ = self.sink.sendVirtualHID(mode: .nativeTouch, contacts: [], primaryButton: false)
                        self.virtualHIDActive = false
                        self.virtualHIDActiveMode = nil
                    }
                }
            )
            switch step {
            case .triggered, .cooldown:
                gestureCooldownUntilZero = true
                return true
            case .pendingStabilization:
                if virtualHIDActive {
                    _ = sink.sendVirtualHID(mode: .nativeTouch, contacts: [], primaryButton: false)
                    virtualHIDActive = false
                    virtualHIDActiveMode = nil
                }
                return true
            default:
                break
            }
        } else if multiFingerRouter.isActive {
            _ = multiFingerRouter.reset()
        }

        let unionBounds = sink.desktopUnionBounds(fallback: displayBounds)
        let samples = contacts.values
            .sorted { $0.id < $1.id }
            .prefix(10)
            .map { contact -> TouchContactSample in
                let pt = mapPoint(contact.normX, contact.normY, in: displayBounds)
                let ux = Float((pt.x - unionBounds.origin.x) / max(unionBounds.width, 1))
                let uy = Float((pt.y - unionBounds.origin.y) / max(unionBounds.height, 1))
                return TouchContactSample(id: contact.id, x: clamp(ux), y: clamp(uy))
            }
        virtualHIDActive = !samples.isEmpty
        virtualHIDActiveMode = virtualHIDActive ? .nativeTouch : nil
        return sink.sendVirtualHID(mode: .nativeTouch, contacts: samples, primaryButton: false)
    }

    // MARK: - Mode 2: Virtual Trackpad (IOHIDUserDevice + Relative Fallback)

    private func dispatchVirtualTrackpadHID(displayBounds: CGRect, now: TimeInterval, isCancel: Bool = false) -> Bool {
        let count = contacts.count
        if count == 0 {
            let zeroStep: MultiFingerGestureStepResult
            if !isCancel && (multiFingerDragActive || multiFingerRouter.isActive || multiFingerRouter.isInCooldown) {
                zeroStep = processMultiFingerFrame(contactCount: 0, timestamp: now, allowThreeFingerDrag: false)
            } else {
                zeroStep = .ignored
            }
            let wasMultiDragging = (zeroStep == .threeFingerDragEnd) || multiFingerRouter.reset()
            if multiFingerDragActive || wasMultiDragging {
                let cursor = currentTrackpadCursor(in: displayBounds)
                postLeftMouseUpAndClearMultiDrag(at: cursor)
            } else if zeroStep == .threeFingerTap {
                let cursor = currentTrackpadCursor(in: displayBounds)
                performMiddleClick(at: cursor)
            }
            let hadState = virtualHIDActive || trackpadLatchDragging
            pendingSingle = nil
            trackpadLatchDragging = false
            maxFingersInGesture = 0
            gestureCooldownUntilZero = false
            virtualHIDActive = false
            virtualHIDActiveMode = nil
            if hadState {
                return sink.sendVirtualHID(mode: .virtualTrackpad, contacts: [], primaryButton: false)
            }
            return true
        }

        if shouldSuppressUntilCooldownEnds(count: count, now: now) {
            return true
        }

        if count >= 3 {
            pendingSingle = nil
            trackpadLatchDragging = false
            let flushHID: () -> Void = { [self] in
                if self.virtualHIDActive {
                    _ = self.sink.sendVirtualHID(mode: .virtualTrackpad, contacts: [], primaryButton: false)
                    self.virtualHIDActive = false
                    self.virtualHIDActiveMode = nil
                }
            }
            return handleDisplayMultiFingerFrame(
                displayBounds: displayBounds,
                now: now,
                allowThreeFingerDrag: true,
                isTrackpadCoords: true,
                beforeAction: flushHID
            )
        } else if multiFingerDragActive || multiFingerRouter.isActive || multiFingerRouter.isInCooldown {
            let step = processMultiFingerFrame(contactCount: count, timestamp: now, allowThreeFingerDrag: true)
            if multiFingerDragActive || step == .threeFingerDragEnd {
                let cursor = currentTrackpadCursor(in: displayBounds)
                postLeftMouseUpAndClearMultiDrag(at: cursor)
            }
            gestureCooldownUntilZero = true
            return true
        }

        if count == 1, let c = contacts.values.first {
            let pt = mapPoint(c.normX, c.normY, in: displayBounds)
            if var pending = pendingSingle, pending.id == c.id {
                let travel = hypot(pt.x - pending.startPoint.x, pt.y - pending.startPoint.y)
                if travel >= 10.0 {
                    pending.movedExceedsTap = true
                    pendingSingle = pending
                } else if !trackpadLatchDragging && !pending.movedExceedsTap && (now - pending.startTime) >= 0.36 {
                    trackpadLatchDragging = true
                }
            } else if maxFingersInGesture == 1 {
                pendingSingle = makePendingSingle(id: c.id, point: pt, contact: c, now: now)
            }
        } else {
            pendingSingle = nil
            trackpadLatchDragging = false
        }

        let samples = contacts.values
            .sorted { $0.id < $1.id }
            .prefix(10)
            .map { TouchContactSample(id: $0.id, x: $0.normX, y: $0.normY) }
        virtualHIDActive = true
        virtualHIDActiveMode = .virtualTrackpad
        return sink.sendVirtualHID(
            mode: .virtualTrackpad,
            contacts: samples,
            primaryButton: trackpadLatchDragging
        )
    }

    private func evaluateRelativeTrackpadFrame(displayBounds: CGRect, now: TimeInterval, isCancel: Bool = false) -> Bool {
        let count = contacts.count

        if count == 0 {
            let zeroStep: MultiFingerGestureStepResult
            if !isCancel && (multiFingerDragActive || multiFingerRouter.isActive || multiFingerRouter.isInCooldown) {
                zeroStep = processMultiFingerFrame(contactCount: 0, timestamp: now, allowThreeFingerDrag: false)
            } else {
                zeroStep = .ignored
            }
            let wasMultiDragging = (zeroStep == .threeFingerDragEnd) || multiFingerRouter.reset()
            if multiFingerDragActive || wasMultiDragging {
                let cursor = currentTrackpadCursor(in: displayBounds)
                postLeftMouseUpAndClearMultiDrag(at: cursor)
            }
            if twoFingerDidScroll {
                let cursor = currentTrackpadCursor(in: displayBounds)
                sink.postScroll(at: cursor, deltaX: 0, deltaY: 0, phase: .ended)
                twoFingerDidScroll = false
            }
            if trackpadLatchDragging || singleDragging {
                let cursor = currentTrackpadCursor(in: displayBounds)
                postLeftMouseUpAndClearSingleDrag(at: cursor)
            } else if zeroStep == .threeFingerTap && !wasMultiDragging {
                let cursor = currentTrackpadCursor(in: displayBounds)
                performMiddleClick(at: cursor)
            } else if let pending = pendingSingle, !pending.movedExceedsTap,
                      !gestureCooldownUntilZero, maxFingersInGesture <= 1,
                      (now - pending.startTime) < 0.26 {
                let cursor = currentTrackpadCursor(in: displayBounds)
                performLeftClick(at: cursor, displayBounds: displayBounds, now: now)
            } else if twoFingerActive, maxFingersInGesture == 2, !gestureCooldownUntilZero,
                      !twoFingerDidScroll, !twoFingerLockedPinch,
                      (now - twoFingerStartTime) < 0.30 {
                let cursor = currentTrackpadCursor(in: displayBounds)
                performRightClick(at: cursor, displayBounds: displayBounds)
            }
            resetGestureTrackingOnly()
            return true
        }

        if shouldSuppressUntilCooldownEnds(count: count, now: now) {
            return true
        }

        if count >= 3 {
            if trackpadLatchDragging || singleDragging {
                let cursor = currentTrackpadCursor(in: displayBounds)
                postLeftMouseUpAndClearSingleDrag(at: cursor)
            }
            pendingSingle = nil
            endTwoFingerScrollIfNeeded(at: currentTrackpadCursor(in: displayBounds))
            twoFingerActive = false
            twoFingerLockedPinch = false
            return handleDisplayMultiFingerFrame(
                displayBounds: displayBounds,
                now: now,
                allowThreeFingerDrag: true,
                isTrackpadCoords: true
            )
        } else if multiFingerDragActive || multiFingerRouter.isActive || multiFingerRouter.isInCooldown {
            let step = processMultiFingerFrame(contactCount: count, timestamp: now, allowThreeFingerDrag: true)
            if multiFingerDragActive || step == .threeFingerDragEnd {
                let cursor = currentTrackpadCursor(in: displayBounds)
                postLeftMouseUpAndClearMultiDrag(at: cursor)
                gestureCooldownUntilZero = true
                return true
            }
            if step == .cooldown {
                gestureCooldownUntilZero = true
                return true
            }
        }

        if count == 2 {
            if maxFingersInGesture > 2 {
                gestureCooldownUntilZero = true
                return true
            }
            pendingSingle = nil
            if trackpadLatchDragging || singleDragging {
                let cursor = currentTrackpadCursor(in: displayBounds)
                postLeftMouseUpAndClearSingleDrag(at: cursor)
            }
            let cursor = currentTrackpadCursor(in: displayBounds)
            return handleTwoFingerFrame(displayBounds: displayBounds, scrollLocation: cursor, now: now)
        }

        // count == 1
        if maxFingersInGesture > 1 {
            endTwoFingerScrollIfNeeded(at: currentTrackpadCursor(in: displayBounds))
            twoFingerActive = false
            twoFingerLockedPinch = false
            gestureCooldownUntilZero = true
            return true
        }

        guard let c = contacts.values.first else { return false }
        let desktopBounds = sink.desktopUnionBounds(fallback: displayBounds)

        if var pending = pendingSingle, pending.id == c.id {
            let prevCursor = trackpadCursor ?? currentTrackpadCursor(in: displayBounds)
            let prevNorm = trackpadLastNorm ?? (c.lastNormX, c.lastNormY)
            trackpadLastNorm = (c.normX, c.normY)

            let gain = 1.25 * hostPointerSpeedGain
            let rawDx = Double(c.normX - prevNorm.x) * Double(displayBounds.width) * gain
            let rawDy = Double(c.normY - prevNorm.y) * Double(displayBounds.height) * gain
            let nextCursor = clampPoint(
                CGPoint(x: prevCursor.x + rawDx, y: prevCursor.y + rawDy),
                to: desktopBounds
            )
            let deltaX = Int64((nextCursor.x.rounded() - prevCursor.x.rounded()))
            let deltaY = Int64((nextCursor.y.rounded() - prevCursor.y.rounded()))
            trackpadCursor = nextCursor
            lastCursorPoint = nextCursor

            let totalMove = hypot(
                CGFloat(c.normX - pending.startNormX) * displayBounds.width,
                CGFloat(c.normY - pending.startNormY) * displayBounds.height
            )
            if totalMove >= 10.0 {
                pending.movedExceedsTap = true
                pendingSingle = pending
            }
            if !trackpadLatchDragging && !pending.movedExceedsTap && (now - pending.startTime) >= 0.36 {
                trackpadLatchDragging = true
                clickCount = nextClickCount(at: nextCursor, now: now)
                sink.postMouse(type: .leftMouseDown, at: nextCursor, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                singleDragging = true
            } else if trackpadLatchDragging || singleDragging {
                if deltaX != 0 || deltaY != 0 || nextCursor != prevCursor {
                    sink.postMouse(type: .leftMouseDragged, at: nextCursor, button: .left, deltaX: deltaX, deltaY: deltaY, clickState: clickCount)
                }
            } else if deltaX != 0 || deltaY != 0 || nextCursor != prevCursor {
                sink.postMouse(type: .mouseMoved, at: nextCursor, button: .left, deltaX: deltaX, deltaY: deltaY, clickState: 0)
            }
        } else {
            let liveCursor = currentTrackpadCursor(in: displayBounds)
            trackpadCursor = liveCursor
            trackpadLastNorm = (c.normX, c.normY)
            lastCursorPoint = liveCursor
            let pt = mapPoint(c.normX, c.normY, in: displayBounds)
            pendingSingle = makePendingSingle(id: c.id, point: pt, contact: c, now: now)
        }
        return true
    }

    // MARK: - Mode 3: Compatible Gesture Mapping

    private func evaluateCompatibleGesturesFrame(displayBounds: CGRect, now: TimeInterval) -> Bool {
        let count = contacts.count

        if count == 0 {
            let wasMultiDragging = multiFingerRouter.reset()
            if multiFingerDragActive || wasMultiDragging {
                let point = lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY)
                postLeftMouseUpAndClearMultiDrag(at: point)
            }
            if twoFingerDidScroll {
                let point = lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY)
                sink.postScroll(at: point, deltaX: 0, deltaY: 0, phase: .ended)
                twoFingerDidScroll = false
            }
            if singleDragging {
                let point = lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY)
                sink.postMouse(type: .leftMouseUp, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                singleDragging = false
            } else if let pending = pendingSingle, !gestureCooldownUntilZero, maxFingersInGesture <= 1 {
                performLeftClick(at: pending.startPoint, displayBounds: displayBounds, now: now)
            } else if twoFingerActive, maxFingersInGesture == 2, !gestureCooldownUntilZero,
                      !twoFingerDidScroll, !twoFingerLockedPinch,
                      (now - twoFingerStartTime) < 0.30 {
                let tapPt = mapPoint(twoFingerStartMidNorm.x, twoFingerStartMidNorm.y, in: displayBounds)
                performRightClick(at: tapPt, displayBounds: displayBounds)
            }
            resetGestureTrackingOnly()
            return true
        }

        if gestureCooldownUntilZero {
            return true
        }

        if count >= 3 {
            releaseSingleDragIfActive(in: displayBounds)
            pendingSingle = nil
            endTwoFingerScrollIfNeeded(at: lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY))
            twoFingerActive = false
            twoFingerLockedPinch = false
            return handleDisplayMultiFingerFrame(
                displayBounds: displayBounds,
                now: now,
                allowThreeFingerDrag: true,
                isTrackpadCoords: false
            )
        } else if multiFingerDragActive || multiFingerRouter.isActive {
            let wasDragging = multiFingerRouter.reset()
            if multiFingerDragActive || wasDragging {
                let point = lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY)
                postLeftMouseUpAndClearMultiDrag(at: point)
                gestureCooldownUntilZero = true
                return true
            }
        }

        if count == 2 {
            if maxFingersInGesture > 2 {
                gestureCooldownUntilZero = true
                return true
            }
            releaseSingleDragIfActive(in: displayBounds)
            pendingSingle = nil
            return handleTwoFingerFrame(displayBounds: displayBounds, scrollLocation: nil, now: now)
        }

        // count == 1
        if maxFingersInGesture > 1 {
            endTwoFingerScrollIfNeeded(at: lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY))
            twoFingerActive = false
            twoFingerLockedPinch = false
            gestureCooldownUntilZero = true
            return true
        }

        guard let c = contacts.values.first else { return false }
        let point = mapPoint(c.normX, c.normY, in: displayBounds)

        if singleDragging {
            let prev = lastCursorPoint ?? point
            let dx = Int64((point.x - prev.x).rounded())
            let dy = Int64((point.y - prev.y).rounded())
            lastCursorPoint = point
            sink.postMouse(type: .leftMouseDragged, at: point, button: .left, deltaX: dx, deltaY: dy, clickState: clickCount)
        } else if let pending = pendingSingle, pending.id == c.id {
            let travel = hypot(point.x - pending.startPoint.x, point.y - pending.startPoint.y)
            if travel >= 8.0 || (now - pending.startTime) >= 0.045 {
                commitSinglePressIfNeeded(displayBounds: displayBounds, now: pending.startTime)
                if singleDragging && point != pending.startPoint {
                    let dx = Int64((point.x - pending.startPoint.x).rounded())
                    let dy = Int64((point.y - pending.startPoint.y).rounded())
                    lastCursorPoint = point
                    sink.postMouse(type: .leftMouseDragged, at: point, button: .left, deltaX: dx, deltaY: dy, clickState: clickCount)
                }
            }
        } else {
            pendingSingle = makePendingSingle(id: c.id, point: point, contact: c, now: now)
        }
        return true
    }

    private func commitSinglePressIfNeeded(displayBounds: CGRect, now: TimeInterval) {
        guard let pending = pendingSingle, !singleDragging else { return }
        clickCount = nextClickCount(at: pending.startPoint, now: now)
        ensureCursorInDisplay(at: pending.startPoint, displayBounds: displayBounds, alwaysWarp: true)
        sink.postMouse(type: .leftMouseDown, at: pending.startPoint, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
        singleDragging = true
        pendingSingle = nil
    }

    private func handleTwoFingerFrame(displayBounds: CGRect, scrollLocation: CGPoint?, now: TimeInterval) -> Bool {
        let sorted = contacts.values.sorted { $0.id < $1.id }
        guard sorted.count >= 2 else { return false }
        let c0 = sorted[0]
        let c1 = sorted[1]
        let mx = (c0.normX + c1.normX) * 0.5
        let my = (c0.normY + c1.normY) * 0.5
        let normDist = hypot(c0.normX - c1.normX, c0.normY - c1.normY)
        let distPts = hypot(
            CGFloat(c0.normX - c1.normX) * displayBounds.width,
            CGFloat(c0.normY - c1.normY) * displayBounds.height
        )

        if !twoFingerActive {
            twoFingerActive = true
            twoFingerStartTime = now
            twoFingerStartMidNorm = (mx, my)
            twoFingerPrevMidNorm = (mx, my)
            twoFingerStartDistPts = distPts
            twoFingerPinchRefDistNorm = normDist
            twoFingerLockedPinch = false
            twoFingerDidScroll = false
            scrollRemainderX = 0
            scrollRemainderY = 0
            return true
        }

        let centerPts = hypot(
            CGFloat(mx - twoFingerStartMidNorm.x) * displayBounds.width,
            CGFloat(my - twoFingerStartMidNorm.y) * displayBounds.height
        )
        let distChangePts = abs(distPts - twoFingerStartDistPts)

        if !twoFingerDidScroll && (twoFingerLockedPinch || (distChangePts > 22.0 && distChangePts > centerPts * 1.25)) {
            twoFingerLockedPinch = true
            if scrollLocation == nil {
                let targetPoint = mapPoint(mx, my, in: displayBounds)
                ensureCursorInDisplay(at: targetPoint, displayBounds: displayBounds)
            }
            if twoFingerPinchRefDistNorm > 0.001 {
                let ratio = normDist / twoFingerPinchRefDistNorm
                let delta = normDist - twoFingerPinchRefDistNorm
                if ratio >= 1.11 || delta >= 0.042 {
                    sink.postShortcut(keyCode: KeyCodes.equal, modifiers: .maskCommand)
                    twoFingerPinchRefDistNorm = normDist
                } else if ratio <= 0.90 || delta <= -0.042 {
                    sink.postShortcut(keyCode: KeyCodes.minus, modifiers: .maskCommand)
                    twoFingerPinchRefDistNorm = normDist
                }
            } else {
                twoFingerPinchRefDistNorm = normDist
            }
            return true
        }

        if !twoFingerLockedPinch && (twoFingerDidScroll || centerPts > 10.0) {
            let dxNorm = mx - twoFingerPrevMidNorm.x
            let dyNorm = my - twoFingerPrevMidNorm.y
            twoFingerPrevMidNorm = (mx, my)

            let targetPoint = scrollLocation ?? mapPoint(mx, my, in: displayBounds)
            if scrollLocation == nil {
                ensureCursorInDisplay(at: targetPoint, displayBounds: displayBounds)
            }

            postTrackpadScroll(dxNorm: dxNorm, dyNorm: dyNorm, in: displayBounds, at: targetPoint)
        }
        return true
    }

    private func handleDisplayMultiFingerFrame(
        displayBounds: CGRect,
        now: TimeInterval,
        allowThreeFingerDrag: Bool,
        isTrackpadCoords: Bool,
        beforeAction: (() -> Void)? = nil
    ) -> Bool {
        let active = Array(contacts.values)
        guard active.count >= 3 else { return false }
        let cx = Double(active.reduce(Float(0)) { $0 + $1.normX }) / Double(active.count)
        let cy = Double(active.reduce(Float(0)) { $0 + $1.normY }) / Double(active.count)
        let anchorPoint = isTrackpadCoords
            ? currentTrackpadCursor(in: displayBounds)
            : (lastCursorPoint ?? mapPoint(Float(cx), Float(cy), in: displayBounds))

        let step = multiFingerRouter.processFrame(
            contactCount: active.count,
            centroidX: cx,
            centroidY: cy,
            timestamp: now,
            allowThreeFingerDrag: allowThreeFingerDrag,
            enableThreeFingerTap: isTrackpadCoords,
            onBeforeSystemGesture: { [self] in
                beforeAction?()
                if self.multiFingerDragActive {
                    self.sink.postMouse(type: .leftMouseUp, at: anchorPoint, button: .left, deltaX: 0, deltaY: 0, clickState: self.clickCount)
                    self.multiFingerDragActive = false
                }
                if self.singleDragging || self.trackpadLatchDragging {
                    self.sink.postMouse(type: .leftMouseUp, at: anchorPoint, button: .left, deltaX: 0, deltaY: 0, clickState: self.clickCount)
                    self.singleDragging = false
                    self.trackpadLatchDragging = false
                }
                self.endTwoFingerScrollIfNeeded(at: anchorPoint)
            }
        )

        switch step {
        case .threeFingerDragBegin:
            beforeAction?()
            let startPt = isTrackpadCoords ? currentTrackpadCursor(in: displayBounds) : mapPoint(Float(cx), Float(cy), in: displayBounds)
            clickCount = 1
            lastCursorPoint = startPt
            if isTrackpadCoords {
                trackpadCursor = startPt
            } else {
                ensureCursorInDisplay(at: startPt, displayBounds: displayBounds, alwaysWarp: true)
            }
            sink.postMouse(type: .leftMouseDown, at: startPt, button: .left, deltaX: 0, deltaY: 0, clickState: 1)
            multiFingerDragActive = true
        case .threeFingerDragMove(let dx, let dy):
            let desktopBounds = sink.desktopUnionBounds(fallback: displayBounds)
            let prev = isTrackpadCoords ? currentTrackpadCursor(in: displayBounds) : (lastCursorPoint ?? mapPoint(Float(cx), Float(cy), in: displayBounds))
            let nextPt: CGPoint
            if isTrackpadCoords {
                let gain = 1.25 * hostPointerSpeedGain
                nextPt = clampPoint(
                    CGPoint(
                        x: prev.x + dx * Double(displayBounds.width) * gain,
                        y: prev.y + dy * Double(displayBounds.height) * gain
                    ),
                    to: desktopBounds
                )
                trackpadCursor = nextPt
            } else {
                nextPt = mapPoint(Float(cx), Float(cy), in: displayBounds)
            }
            let deltaX = Int64((nextPt.x.rounded() - prev.x.rounded()))
            let deltaY = Int64((nextPt.y.rounded() - prev.y.rounded()))
            lastCursorPoint = nextPt
            if deltaX != 0 || deltaY != 0 || nextPt != prev {
                sink.postMouse(type: .leftMouseDragged, at: nextPt, button: .left, deltaX: deltaX, deltaY: deltaY, clickState: 1)
            }
        case .threeFingerDragEnd:
            if multiFingerDragActive {
                let pt = isTrackpadCoords ? currentTrackpadCursor(in: displayBounds) : (lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY))
                sink.postMouse(type: .leftMouseUp, at: pt, button: .left, deltaX: 0, deltaY: 0, clickState: 1)
                multiFingerDragActive = false
            }
            gestureCooldownUntilZero = true
        case .threeFingerTap:
            beforeAction?()
            if isTrackpadCoords {
                performMiddleClick(at: currentTrackpadCursor(in: displayBounds))
            }
        case .triggered, .cooldown:
            beforeAction?()
            multiFingerDragActive = false
            gestureCooldownUntilZero = true
        case .pendingStabilization:
            beforeAction?()
        case .ignored:
            break
        }
        return true
    }

    private func endTwoFingerScrollIfNeeded(at point: CGPoint) {
        if twoFingerDidScroll {
            sink.postScroll(at: point, deltaX: 0, deltaY: 0, phase: .ended)
            twoFingerDidScroll = false
        }
    }

    private func shouldSuppressUntilCooldownEnds(count: Int, now: TimeInterval) -> Bool {
        guard gestureCooldownUntilZero else { return false }
        if count >= 4 && multiFingerRouter.isInCooldown {
            _ = processMultiFingerFrame(contactCount: count, timestamp: now, allowThreeFingerDrag: false)
        }
        return true
    }

    private func processMultiFingerFrame(
        contactCount: Int,
        timestamp: TimeInterval,
        allowThreeFingerDrag: Bool
    ) -> MultiFingerGestureStepResult {
        multiFingerRouter.processFrame(
            contactCount: contactCount,
            centroidX: 0,
            centroidY: 0,
            timestamp: timestamp,
            allowThreeFingerDrag: allowThreeFingerDrag,
            enableThreeFingerTap: true
        )
    }

    private func resetGestureTrackingOnly() {
        pendingSingle = nil
        trackpadLastNorm = nil
        twoFingerActive = false
        twoFingerLockedPinch = false
        twoFingerDidScroll = false
        _ = multiFingerRouter.reset()
        multiFingerDragActive = false
        gestureCooldownUntilZero = false
        maxFingersInGesture = 0
        scrollRemainderX = 0
        scrollRemainderY = 0
        mouseScrollRemainderX = 0
        mouseScrollRemainderY = 0
        cancelDockEdgeNudge()
    }

    // MARK: - Mode 4: Single Touch Only

    private func evaluateSingleTouchOnlyFrame(displayBounds: CGRect, now: TimeInterval) -> Bool {
        if contacts.isEmpty {
            _ = multiFingerRouter.reset()
            releaseSingleDragIfActive(in: displayBounds)
            primaryID = nil
            gestureCooldownUntilZero = false
            maxFingersInGesture = 0
            return true
        }

        if gestureCooldownUntilZero {
            return true
        }

        if contacts.count >= 3 {
            releaseSingleDragIfActive(in: displayBounds)
            return handleDisplayMultiFingerFrame(
                displayBounds: displayBounds,
                now: now,
                allowThreeFingerDrag: false,
                isTrackpadCoords: false
            )
        } else if multiFingerRouter.isActive {
            _ = multiFingerRouter.reset()
        }

        guard let targetID = primaryID ?? contacts.keys.sorted().first else { return false }
        primaryID = targetID
        guard let c = contacts[targetID] else {
            // Primary finger lifted while secondary still down: release drag and wait until all release.
            releaseSingleDragIfActive(in: displayBounds)
            gestureCooldownUntilZero = true
            return true
        }

        let point = mapPoint(c.normX, c.normY, in: displayBounds)
        if !singleDragging {
            clickCount = nextClickCount(at: point, now: now)
            ensureCursorInDisplay(at: point, displayBounds: displayBounds, alwaysWarp: true)
            sink.postMouse(type: .leftMouseDown, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
            singleDragging = true
        } else if lastCursorPoint != point {
            let prev = lastCursorPoint ?? point
            let dx = Int64((point.x - prev.x).rounded())
            let dy = Int64((point.y - prev.y).rounded())
            lastCursorPoint = point
            sink.postMouse(type: .leftMouseDragged, at: point, button: .left, deltaX: dx, deltaY: dy, clickState: clickCount)
        }
        return true
    }

    // MARK: - Legacy Non-MultiTouch Wire Fallback

    private func processLegacyEvent(_ event: DMInputEventValue, displayBounds: CGRect, now: TimeInterval) -> Bool {
        if currentMode == .singleTouchOnly && event.kind == .scroll {
            return false
        }
        switch event.kind {
        case .touchDown:
            let point = mapPoint(event.x, event.y, in: displayBounds)
            clickCount = nextClickCount(at: point, now: now)
            legacyLastPoint = point
            legacyPrimaryDown = true
            ensureCursorInDisplay(at: point, displayBounds: displayBounds, alwaysWarp: true)
            sink.postMouse(type: .leftMouseDown, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
            return true
        case .touchMove:
            let point = mapPoint(event.x, event.y, in: displayBounds)
            let prev = legacyLastPoint ?? point
            let dx = Int64((point.x - prev.x).rounded())
            let dy = Int64((point.y - prev.y).rounded())
            legacyLastPoint = point
            lastCursorPoint = point
            if (event.flags & 0x0001) != 0 || legacyPrimaryDown {
                sink.postMouse(type: .leftMouseDragged, at: point, button: .left, deltaX: dx, deltaY: dy, clickState: clickCount)
            } else {
                sink.postMouse(type: .mouseMoved, at: point, button: .left, deltaX: dx, deltaY: dy, clickState: 0)
            }
            return true
        case .touchUp, .touchCancel:
            let point = mapPoint(event.x, event.y, in: displayBounds)
            let prev = legacyLastPoint ?? point
            let dx = Int64((point.x - prev.x).rounded())
            let dy = Int64((point.y - prev.y).rounded())
            legacyLastPoint = point
            lastCursorPoint = point
            legacyPrimaryDown = false
            sink.postMouse(type: .leftMouseUp, at: point, button: .left, deltaX: dx, deltaY: dy, clickState: clickCount)
            return true
        case .scroll:
            let point = mapPoint(event.x, event.y, in: displayBounds)
            ensureCursorInDisplay(at: point, displayBounds: displayBounds)
            legacyLastPoint = point
            let clampedDx = event.dx.isFinite ? max(-50.0, min(50.0, Double(event.dx))) : 0.0
            let clampedDy = event.dy.isFinite ? max(-50.0, min(50.0, Double(event.dy))) : 0.0
            let maxRem = Double(Int32.max) / 2.0
            let nextRemY = scrollRemainderY + clampedDy * Double(displayBounds.height) * 1.25
            let nextRemX = scrollRemainderX + clampedDx * Double(displayBounds.width) * 1.25
            scrollRemainderY = nextRemY.isFinite ? max(-maxRem, min(maxRem, nextRemY)) : 0.0
            scrollRemainderX = nextRemX.isFinite ? max(-maxRem, min(maxRem, nextRemX)) : 0.0
            let vertical = Int32(clamping: Int64(scrollRemainderY.rounded(.towardZero)))
            let horizontal = Int32(clamping: Int64(scrollRemainderX.rounded(.towardZero)))
            scrollRemainderY -= Double(vertical)
            scrollRemainderX -= Double(horizontal)
            guard vertical != 0 || horizontal != 0 else { return false }
            sink.postScroll(at: point, deltaX: horizontal, deltaY: vertical, phase: .changed)
            return true
        case .key, .mouse:
            return false
        }
    }

    // MARK: - Pointer & Coordinate Helpers

    private func ensureCursorInDisplay(
        at targetPoint: CGPoint,
        displayBounds: CGRect,
        alwaysWarp: Bool = false
    ) {
        let liveCursor = sink.currentCursorLocation() ?? lastCursorPoint
        if alwaysWarp || liveCursor == nil || !displayBounds.contains(liveCursor!) {
            sink.warpCursor(to: targetPoint)
            sink.postMouse(type: .mouseMoved, at: targetPoint, button: .left, deltaX: 0, deltaY: 0, clickState: 0)
            lastCursorPoint = targetPoint
        }
    }

    private func performLeftClick(at point: CGPoint, displayBounds: CGRect, now: TimeInterval) {
        clickCount = nextClickCount(at: point, now: now)
        ensureCursorInDisplay(at: point, displayBounds: displayBounds, alwaysWarp: true)
        sink.postMouse(type: .leftMouseDown, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
        sink.postMouse(type: .leftMouseUp, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
    }

    private func performRightClick(at point: CGPoint, displayBounds: CGRect) {
        ensureCursorInDisplay(at: point, displayBounds: displayBounds, alwaysWarp: true)
        sink.postMouse(type: .rightMouseDown, at: point, button: .right, deltaX: 0, deltaY: 0, clickState: 1)
        sink.postMouse(type: .rightMouseUp, at: point, button: .right, deltaX: 0, deltaY: 0, clickState: 1)
    }

    private func performMiddleClick(at point: CGPoint) {
        sink.postMouse(type: .otherMouseDown, at: point, button: .center, deltaX: 0, deltaY: 0, clickState: 1)
        sink.postMouse(type: .otherMouseUp, at: point, button: .center, deltaX: 0, deltaY: 0, clickState: 1)
    }

    private func nextClickCount(at point: CGPoint, now: TimeInterval) -> Int64 {
        let interval = NSEvent.doubleClickInterval > 0 ? NSEvent.doubleClickInterval : 0.5
        if let prevDown = lastClickPoint,
           (now - lastClickTime) <= interval,
           hypot(point.x - prevDown.x, point.y - prevDown.y) <= 18.0 {
            clickCount = min(clickCount + 1, 3)
        } else {
            clickCount = 1
        }
        lastClickTime = now
        lastClickPoint = point
        return clickCount
    }

    private func currentTrackpadCursor(in bounds: CGRect) -> CGPoint {
        if let trackpadCursor {
            return trackpadCursor
        }
        if let systemPoint = sink.currentCursorLocation() {
            return systemPoint
        }
        if let lastCursorPoint {
            return lastCursorPoint
        }
        return CGPoint(x: bounds.midX, y: bounds.midY)
    }

    private func mapPoint(_ x: Float, _ y: Float, in bounds: CGRect) -> CGPoint {
        CGPoint(
            x: bounds.origin.x + bounds.width * CGFloat(clamp(x)),
            y: bounds.origin.y + bounds.height * CGFloat(clamp(y))
        )
    }

    private func clampPoint(_ point: CGPoint, to bounds: CGRect) -> CGPoint {
        CGPoint(
            x: min(max(point.x, bounds.minX), max(bounds.minX, bounds.maxX - 1)),
            y: min(max(point.y, bounds.minY), max(bounds.minY, bounds.maxY - 1))
        )
    }

    private func makePendingSingle(id: Int, point: CGPoint, contact: ActiveContact, now: TimeInterval) -> PendingSinglePress {
        PendingSinglePress(
            id: id, startPoint: point, startNormX: contact.normX,
            startNormY: contact.normY, startTime: now, movedExceedsTap: false
        )
    }

    private func clamp(_ value: Float) -> Float {
        min(max(value, 0), 1)
    }

    // MARK: - Trackpad Surface Virtual HID & HID Keyboard Injection

    private func processTrackpadVirtualHID(_ event: DMInputEventValue, displayBounds: CGRect, now: TimeInterval) -> Bool {
        if event.kind == .touchCancel {
            contacts.removeAll()
            return dispatchVirtualTrackpadHID(displayBounds: displayBounds, now: now, isCancel: true)
        }
        let x = clamp(event.x)
        let y = clamp(event.y)
        let id = event.pointerID
        switch event.kind {
        case .touchDown:
            contacts[id] = makeContact(id: id, x: x, y: y, downTime: now)
        case .touchMove:
            if var existing = contacts[id] {
                existing.lastNormX = existing.normX
                existing.lastNormY = existing.normY
                existing.normX = x
                existing.normY = y
                contacts[id] = existing
            } else {
                contacts[id] = makeContact(id: id, x: x, y: y, downTime: now)
            }
        case .touchUp:
            contacts.removeValue(forKey: id)
        case .touchCancel, .scroll, .key, .mouse:
            return false
        }
        maxFingersInGesture = max(maxFingersInGesture, contacts.count)
        if event.isMultiTouchFrame && !event.isFrameCommit {
            return true
        }
        return dispatchVirtualTrackpadHID(displayBounds: displayBounds, now: now)
    }

    private func cancelDockEdgeNudge() {
        mouseAtBottomEdge = false
        dockEdgeNudgeGeneration &+= 1
    }

    private func scheduleDockEdgeNudge(at point: CGPoint) {
        guard enableDockEdgeNudge else { return }
        dockEdgeNudgeGeneration &+= 1
        let gen = dockEdgeNudgeGeneration
        let delays: [TimeInterval] = [0.045, 0.095, 0.145, 0.195]
        for delay in delays {
            DispatchQueue.main.asyncAfter(deadline: .now() + delay) { [weak self] in
                guard let self, self.dockEdgeNudgeGeneration == gen, self.mouseAtBottomEdge else { return }
                self.sink.postMouseButton(
                    type: .mouseMoved,
                    at: point,
                    button: .left,
                    buttonNumber: 0,
                    deltaX: 0,
                    deltaY: 12,
                    clickState: 0
                )
            }
        }
    }

    private func processMouseEvent(_ event: DMInputEventValue, displayBounds: CGRect, now: TimeInterval) -> Bool {
        guard let action = event.mouseAction else { return false }
        let absBounds = resolveMouseAbsoluteBounds(for: event, displayBounds: displayBounds)
        let fallbackCursorBounds = (absBounds.width > 0 && absBounds.height > 0) ? absBounds : displayBounds

        switch action {
        case .move:
            let current = currentMousePoint(fallbackBounds: fallbackCursorBounds)
            let target: CGPoint
            let activeBounds: CGRect
            var deltaX: Int64
            var deltaY: Int64
            if event.isMouseRelative {
                let rawDx = event.dx.isFinite ? Double(event.dx) : 0.0
                let rawDy = event.dy.isFinite ? Double(event.dy) : 0.0
                let scaledDx = rawDx * hostPointerSpeedGain
                let scaledDy = rawDy * hostPointerSpeedGain
                let rawTarget = CGPoint(x: current.x + CGFloat(scaledDx), y: current.y + CGFloat(scaledDy))
                let unionBounds = sink.desktopUnionBounds(fallback: absBounds)
                let candidateBounds = sink.displayBounds(containing: rawTarget, fallback: unionBounds)
                if candidateBounds.width > 0, candidateBounds.height > 0, candidateBounds.contains(rawTarget) {
                    activeBounds = candidateBounds
                    target = clampPoint(rawTarget, to: candidateBounds)
                } else {
                    let currentBounds = sink.displayBounds(containing: current, fallback: unionBounds)
                    activeBounds = (currentBounds.width > 0 && currentBounds.height > 0) ? currentBounds : unionBounds
                    target = (activeBounds.width > 0 && activeBounds.height > 0)
                        ? clampPoint(rawTarget, to: activeBounds)
                        : rawTarget
                }
                deltaX = Int64(scaledDx.rounded())
                deltaY = Int64(scaledDy.rounded())
                if scaledDy > 0, activeBounds.height > 0, target.y >= activeBounds.maxY - 1.5 {
                    deltaY = max(deltaY, 8)
                }
            } else {
                guard absBounds.width > 0, absBounds.height > 0 else { return false }
                activeBounds = absBounds
                var mapped = clampPoint(mapPoint(event.x, event.y, in: absBounds), to: absBounds)
                // Snap bottom 0.8% of tablet viewport to the exact bottom pixel so
                // system gesture bars / edge rounding never stop short of macOS Dock.
                if event.y >= 0.992 {
                    mapped.y = max(absBounds.minY, absBounds.maxY - 1)
                }
                target = mapped
                deltaX = Int64((target.x - current.x).rounded())
                deltaY = Int64((target.y - current.y).rounded())
            }
            lastCursorPoint = target
            if let dragButton = dominantDraggedMouseButton(heldMask: event.keycode) {
                cancelDockEdgeNudge()
                let clicks = (lastMouseClickButton == dragButton.rawValue) ? mouseClickCount : 1
                sink.postMouseButton(
                    type: dragButton.draggedEventType,
                    at: target,
                    button: dragButton.cgMouseButton,
                    buttonNumber: dragButton.buttonNumber,
                    deltaX: deltaX,
                    deltaY: deltaY,
                    clickState: clicks
                )
            } else {
                let atBottomEdge = activeBounds.height > 0 && target.y >= activeBounds.maxY - 1.5
                if atBottomEdge {
                    if !event.isMouseRelative {
                        deltaY = max(deltaY, 12)
                    }
                    let wasAtBottom = mouseAtBottomEdge
                    mouseAtBottomEdge = true
                    if !event.isMouseRelative && !wasAtBottom {
                        scheduleDockEdgeNudge(at: target)
                    }
                } else if activeBounds.height > 0 && target.y < activeBounds.maxY - 4 {
                    cancelDockEdgeNudge()
                }
                sink.postMouseButton(
                    type: .mouseMoved,
                    at: target,
                    button: .left,
                    buttonNumber: 0,
                    deltaX: deltaX,
                    deltaY: deltaY,
                    clickState: 0
                )
            }
            return true

        case .buttonDown:
            guard let button = event.mouseButton else { return false }
            cancelDockEdgeNudge()
            if quartzTrackpad.hasActiveTouchOrMomentum {
                quartzTrackpad.resetTouchOnly(displayBounds: displayBounds, sink: sink)
            }
            let target = resolveMouseActionPoint(
                for: event,
                absBounds: absBounds,
                fallbackCursorBounds: fallbackCursorBounds
            )
            lastCursorPoint = target
            pressedMouseButtons.insert(button.rawValue)
            let clicks = nextMouseClickCount(button: button.rawValue, at: target, now: now)
            sink.postMouseButton(
                type: button.downEventType,
                at: target,
                button: button.cgMouseButton,
                buttonNumber: button.buttonNumber,
                deltaX: 0,
                deltaY: 0,
                clickState: clicks
            )
            return true

        case .buttonUp:
            guard let button = event.mouseButton else { return false }
            cancelDockEdgeNudge()
            let target = resolveMouseActionPoint(
                for: event,
                absBounds: absBounds,
                fallbackCursorBounds: fallbackCursorBounds
            )
            lastCursorPoint = target
            pressedMouseButtons.remove(button.rawValue)
            let clicks = (lastMouseClickButton == button.rawValue) ? mouseClickCount : 1
            sink.postMouseButton(
                type: button.upEventType,
                at: target,
                button: button.cgMouseButton,
                buttonNumber: button.buttonNumber,
                deltaX: 0,
                deltaY: 0,
                clickState: clicks
            )
            return true

        case .scroll:
            let target = resolveMouseActionPoint(
                for: event,
                absBounds: absBounds,
                fallbackCursorBounds: fallbackCursorBounds
            )
            let maxScroll = Double(Int32.max / 2)
            let safeDx = event.dx.isFinite ? max(-maxScroll, min(maxScroll, Double(event.dx))) : 0.0
            let safeDy = event.dy.isFinite ? max(-maxScroll, min(maxScroll, Double(event.dy))) : 0.0
            guard safeDx != 0.0 || safeDy != 0.0 else { return false }

            if (safeDx > 0 && mouseScrollRemainderX < 0) || (safeDx < 0 && mouseScrollRemainderX > 0) {
                mouseScrollRemainderX = 0
            }
            if (safeDy > 0 && mouseScrollRemainderY < 0) || (safeDy < 0 && mouseScrollRemainderY > 0) {
                mouseScrollRemainderY = 0
            }
            mouseScrollRemainderX += safeDx
            mouseScrollRemainderY += safeDy

            var dx = Int32(clamping: Int64(mouseScrollRemainderX.rounded(.towardZero)))
            var dy = Int32(clamping: Int64(mouseScrollRemainderY.rounded(.towardZero)))
            mouseScrollRemainderX -= Double(dx)
            mouseScrollRemainderY -= Double(dy)

            // Guarantee a discrete mouse wheel notch never gets dropped by sub-1 scaling.
            if !event.isMouseSmoothScroll {
                if dx == 0 && abs(safeDx) >= 0.25 {
                    dx = safeDx > 0 ? 1 : -1
                    mouseScrollRemainderX = 0
                }
                if dy == 0 && abs(safeDy) >= 0.25 {
                    dy = safeDy > 0 ? 1 : -1
                    mouseScrollRemainderY = 0
                }
            }
            guard dx != 0 || dy != 0 else { return false }
            lastCursorPoint = target
            sink.postScrollUnits(
                at: target,
                deltaX: dx,
                deltaY: dy,
                unit: event.isMouseSmoothScroll ? .pixel : .line
            )
            return true

        case .releaseAll:
            cancelDockEdgeNudge()
            mouseScrollRemainderX = 0
            mouseScrollRemainderY = 0
            let target = currentMousePoint(fallbackBounds: fallbackCursorBounds)
            releaseAllMouseButtons(at: target)
            return true
        }
    }

    private func resolveMouseAbsoluteBounds(for event: DMInputEventValue, displayBounds: CGRect) -> CGRect {
        let hasDisplayBounds = displayBounds.width > 0 && displayBounds.height > 0
        if event.isMousePrimaryScreen || !hasDisplayBounds {
            let fallback = hasDisplayBounds ? displayBounds : sink.desktopUnionBounds(fallback: .zero)
            return sink.primaryDisplayBounds(fallback: fallback)
        }
        return displayBounds
    }

    private func resolveMouseActionPoint(
        for event: DMInputEventValue,
        absBounds: CGRect,
        fallbackCursorBounds: CGRect
    ) -> CGPoint {
        if event.mouseHasPosition && !event.isMouseRelative && absBounds.width > 0 && absBounds.height > 0 {
            return clampPoint(mapPoint(event.x, event.y, in: absBounds), to: absBounds)
        }
        return currentMousePoint(fallbackBounds: fallbackCursorBounds)
    }

    private func currentMousePoint(fallbackBounds: CGRect) -> CGPoint {
        if let live = sink.currentCursorLocation() {
            return live
        }
        if let lastCursorPoint {
            return lastCursorPoint
        }
        if fallbackBounds.width > 0 && fallbackBounds.height > 0 {
            return CGPoint(x: fallbackBounds.midX, y: fallbackBounds.midY)
        }
        return .zero
    }

    private func dominantDraggedMouseButton(heldMask: UInt32) -> DMMouseButton? {
        for button in DMMouseButton.orderedForDrag where pressedMouseButtons.contains(button.rawValue) {
            return button
        }
        if heldMask != 0 {
            for button in DMMouseButton.orderedForDrag where (heldMask & button.heldMaskBit) != 0 {
                return button
            }
        }
        return nil
    }

    private func nextMouseClickCount(button: UInt32, at point: CGPoint, now: TimeInterval) -> Int64 {
        if lastMouseClickButton == button,
           let prev = lastMouseClickPoint,
           (now - lastMouseClickTime) >= 0,
           (now - lastMouseClickTime) <= 0.5,
           hypot(point.x - prev.x, point.y - prev.y) <= 10.0 {
            mouseClickCount = min(mouseClickCount + 1, 3)
        } else {
            mouseClickCount = 1
        }
        lastMouseClickTime = now
        lastMouseClickPoint = point
        lastMouseClickButton = button
        return mouseClickCount
    }

    func releaseAllMouseButtons(at point: CGPoint) {
        let held = pressedMouseButtons.sorted()
        pressedMouseButtons.removeAll()
        for raw in held {
            guard let button = DMMouseButton(rawValue: raw) else { continue }
            let clicks = (lastMouseClickButton == raw) ? mouseClickCount : 1
            sink.postMouseButton(
                type: button.upEventType,
                at: point,
                button: button.cgMouseButton,
                buttonNumber: button.buttonNumber,
                deltaX: 0,
                deltaY: 0,
                clickState: clicks
            )
        }
    }

    private func processKeyEvent(_ event: DMInputEventValue) -> Bool {
        if (event.flags & HidUsageKeyMap.keyFlagReleaseAll) != 0 {
            releaseAllKeys()
            return true
        }
        let down = (event.flags & HidUsageKeyMap.keyFlagDown) != 0
        let isRepeat = (event.flags & HidUsageKeyMap.keyFlagRepeat) != 0
        let isConsumer = (event.flags & HidUsageKeyMap.keyFlagConsumerPage) != 0

        // Modifier snapshot self-healing (bits 4..7): release any modifier held
        // locally whose snapshot bit in this packet is 0 (unless this event itself
        // is pressing that modifier).
        let snapshot = event.flags & HidUsageKeyMap.modAllMask
        let pressingBit = (!isConsumer && down) ? HidUsageKeyMap.modifierBit(forHidUsage: event.keycode) : 0
        for bit in [HidUsageKeyMap.modShiftMask, HidUsageKeyMap.modCtrlMask,
                    HidUsageKeyMap.modAltMask, HidUsageKeyMap.modMetaMask] {
            if (heldModifierSnapshotMask & bit) != 0 && (snapshot & bit) == 0 && (pressingBit & bit) == 0 {
                releaseModifierBit(bit)
            }
        }

        if isConsumer {
            sink.postConsumerKey(usage: event.keycode, down: down)
            if down {
                pressedConsumerUsages.insert(event.keycode)
            } else {
                pressedConsumerUsages.remove(event.keycode)
            }
            return true
        }

        guard let keyCode = HidUsageKeyMap.cgKeyCode(forHidUsage: event.keycode) else {
            return false
        }
        if event.keycode == 0xFF {
            if down {
                pressedKeyCodes.insert(keyCode)
                activeModifierFlags.insert(.maskSecondaryFn)
            } else {
                pressedKeyCodes.remove(keyCode)
                activeModifierFlags.remove(.maskSecondaryFn)
            }
            sink.postModifierFlags(activeModifierFlags, keyCode: keyCode)
            return true
        }
        let modBit = HidUsageKeyMap.modifierBit(forHidUsage: event.keycode)
        if modBit != 0 {
            let flag = HidUsageKeyMap.cgFlag(forModifierBit: modBit)
            if down {
                pressedKeyCodes.insert(keyCode)
                heldModifierSnapshotMask |= modBit
                activeModifierFlags.insert(flag)
            } else {
                pressedKeyCodes.remove(keyCode)
                let siblings = HidUsageKeyMap.modifierKeyCodes(forBit: modBit)
                if siblings.allSatisfy({ !pressedKeyCodes.contains($0) }) {
                    heldModifierSnapshotMask &= ~modBit
                    activeModifierFlags.remove(flag)
                }
            }
            sink.postModifierFlags(activeModifierFlags, keyCode: keyCode)
            return true
        }

        if down {
            pressedKeyCodes.insert(keyCode)
        } else {
            pressedKeyCodes.remove(keyCode)
        }
        sink.postKey(keyCode: keyCode, down: down, modifiers: activeModifierFlags, isRepeat: isRepeat)
        return true
    }

    private func releaseModifierBit(_ bit: Int) {
        let codes = HidUsageKeyMap.modifierKeyCodes(forBit: bit)
        let flag = HidUsageKeyMap.cgFlag(forModifierBit: bit)
        activeModifierFlags.remove(flag)
        heldModifierSnapshotMask &= ~bit
        var postedCode: CGKeyCode?
        for code in codes {
            if pressedKeyCodes.remove(code) != nil {
                postedCode = code
            }
        }
        if let code = postedCode {
            sink.postModifierFlags(activeModifierFlags, keyCode: code)
        }
    }

    func releaseAllKeys() {
        for code in pressedKeyCodes {
            if let modFlag = modifierFlag(forKeyCode: code) {
                activeModifierFlags.remove(modFlag)
                sink.postModifierFlags(activeModifierFlags, keyCode: code)
            } else {
                sink.postKey(keyCode: code, down: false, modifiers: [], isRepeat: false)
            }
        }
        for usage in pressedConsumerUsages {
            sink.postConsumerKey(usage: usage, down: false)
        }
        pressedKeyCodes.removeAll()
        pressedConsumerUsages.removeAll()
        heldModifierSnapshotMask = 0
        activeModifierFlags = []
    }

    static func splitUtf16Chunks(_ text: String, maxCodeUnits: Int = 20) -> [[UniChar]] {
        guard !text.isEmpty, maxCodeUnits > 0 else { return [] }
        let codeUnits = Array(text.utf16)
        var chunks: [[UniChar]] = []
        var index = 0
        while index < codeUnits.count {
            var end = min(index + maxCodeUnits, codeUnits.count)
            if end < codeUnits.count {
                let last = codeUnits[end - 1]
                let next = codeUnits[end]
                // Never split a UTF-16 surrogate pair across chunk boundaries.
                if (0xD800...0xDBFF).contains(last) &&
                   (0xDC00...0xDFFF).contains(next) &&
                   (end - index) > 1 {
                    end -= 1
                }
            }
            chunks.append(Array(codeUnits[index..<end]))
            index = end
        }
        return chunks
    }

    func injectText(_ text: String) {
        guard !text.isEmpty else { return }
        guard AXIsProcessTrusted() && CGPreflightPostEventAccess() else { return }
        let chunks = Self.splitUtf16Chunks(text, maxCodeUnits: 20)
        guard !chunks.isEmpty else { return }
        let source = CGEventSource(stateID: .hidSystemState)
        for chunk in chunks {
            guard let keyDown = CGEvent(keyboardEventSource: source, virtualKey: 0, keyDown: true),
                  let keyUp = CGEvent(keyboardEventSource: source, virtualKey: 0, keyDown: false) else {
                continue
            }
            keyDown.flags = []
            keyUp.flags = []
            chunk.withUnsafeBufferPointer { buffer in
                guard let base = buffer.baseAddress else { return }
                keyDown.keyboardSetUnicodeString(stringLength: buffer.count, unicodeString: base)
                keyUp.keyboardSetUnicodeString(stringLength: buffer.count, unicodeString: base)
            }
            keyDown.post(tap: .cghidEventTap)
            keyUp.post(tap: .cghidEventTap)
        }
    }

    private func modifierFlag(forKeyCode code: CGKeyCode) -> CGEventFlags? {
        switch code {
        case 56, 60: return .maskShift
        case 59, 62: return .maskControl
        case 58, 61: return .maskAlternate
        case 55, 54: return .maskCommand
        case 63: return .maskSecondaryFn
        default: return nil
        }
    }

    private func postPenTipUp(
        at point: CGPoint, tiltX: Double = 0.0, tiltY: Double = 0.0,
        buttons: UInt32 = 0, isEraser: Bool? = nil
    ) {
        sink.postTabletPoint(
            phase: .up,
            at: point,
            pressure: 0.0,
            tiltX: tiltX,
            tiltY: tiltY,
            buttons: buttons,
            isEraser: isEraser ?? penIsEraser,
            useSecondaryButton: penUsingSecondaryButton,
            clickState: clickCount,
            deviceID: penDeviceID
        )
        penTipDown = false
        penUsingSecondaryButton = false
    }

    private func postPenTipDown(
        at point: CGPoint, event: DMPenInputEventValue,
        now: TimeInterval, buttons: UInt32, isEraser: Bool
    ) {
        clickCount = nextClickCount(at: point, now: now)
        penUsingSecondaryButton = event.barrelSecondary
        penTipDown = true
        sink.postTabletPoint(
            phase: .down,
            at: point,
            pressure: Double(event.pressure),
            tiltX: Double(event.tiltX),
            tiltY: Double(event.tiltY),
            buttons: buttons | 1,
            isEraser: isEraser,
            useSecondaryButton: penUsingSecondaryButton,
            clickState: clickCount,
            deviceID: penDeviceID
        )
    }

    private func postLeftMouseUpAndClearMultiDrag(at point: CGPoint) {
        sink.postMouse(type: .leftMouseUp, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
        multiFingerDragActive = false
    }

    private func postLeftMouseUpAndClearSingleDrag(at point: CGPoint) {
        sink.postMouse(type: .leftMouseUp, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
        trackpadLatchDragging = false
        singleDragging = false
    }

    private func postTrackpadScroll(dxNorm: Float, dyNorm: Float, in displayBounds: CGRect, at targetPoint: CGPoint) {
        scrollRemainderY += Double(dyNorm) * Double(displayBounds.height) * 1.25
        scrollRemainderX += Double(dxNorm) * Double(displayBounds.width) * 1.25
        let vertical = Int32(scrollRemainderY.rounded(.towardZero))
        let horizontal = Int32(scrollRemainderX.rounded(.towardZero))
        scrollRemainderY -= Double(vertical)
        scrollRemainderX -= Double(horizontal)

        if vertical != 0 || horizontal != 0 {
            let phase: TouchScrollPhase = twoFingerDidScroll ? .changed : .began
            sink.postScroll(at: targetPoint, deltaX: horizontal, deltaY: vertical, phase: phase)
            twoFingerDidScroll = true
        }
    }

    private func releaseSingleDragIfActive(in displayBounds: CGRect) {
        guard singleDragging else { return }
        let point = lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY)
        sink.postMouse(type: .leftMouseUp, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
        singleDragging = false
    }
}

/// Global facade used by `AppController` for injecting normalized Device input into macOS.
enum InputInjector {
    private static let sink = LiveTouchInputSink()
    private static let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)
    private static var cachedProbe = LiveTouchInputSink.probeCapabilityDetail()

    static func makeEngine(
        mode: TouchInputMode,
        multiFingerGestureMode: MultiFingerGestureMode = engine.multiFingerGestureMode,
        hostPointerSpeedGain: Double = engine.hostPointerSpeedGain
    ) -> TouchInputEngine {
        TouchInputEngine(
            sink: sink,
            mode: mode,
            multiFingerGestureMode: multiFingerGestureMode,
            hostPointerSpeedGain: hostPointerSpeedGain
        )
    }

    static var hostPointerSpeedGain: Double {
        get { engine.hostPointerSpeedGain }
        set { engine.hostPointerSpeedGain = newValue }
    }

    static var hasVirtualTrackpadHID: Bool {
        sink.virtualHIDAvailable(for: .virtualTrackpad)
    }

    static var mode: TouchInputMode {
        get { engine.mode }
        set { engine.mode = newValue }
    }

    static var multiFingerGestureMode: MultiFingerGestureMode {
        get { engine.multiFingerGestureMode }
        set { engine.multiFingerGestureMode = newValue }
    }

    static func refreshCapability() -> TouchCapabilityStatus {
        cachedProbe = LiveTouchInputSink.probeCapabilityDetail()
        return capabilityStatus()
    }

    static func capabilityStatus() -> TouchCapabilityStatus {
        engine.capabilityStatus(probeDetail: cachedProbe.detail)
    }

    @discardableResult
    static func inject(_ event: DMInputEventValue, displayBounds: CGRect) -> Bool {
        engine.process(event, displayBounds: displayBounds)
    }

    static func tick(displayBounds: CGRect) {
        engine.tick(displayBounds: displayBounds)
    }

    static func reset(displayBounds: CGRect? = nil) {
        engine.reset(displayBounds: displayBounds)
    }
}
