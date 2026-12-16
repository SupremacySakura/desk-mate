import AppKit
import CoreGraphics
import Foundation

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
    func postScroll(
        at point: CGPoint,
        deltaX: Int32,
        deltaY: Int32,
        phase: TouchScrollPhase,
        momentumPhase: TouchMomentumPhase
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
    func postScroll(at point: CGPoint, deltaX: Int32, deltaY: Int32, phase: TouchScrollPhase) {
        postScroll(at: point, deltaX: deltaX, deltaY: deltaY, phase: phase, momentumPhase: .none)
    }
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

final class LiveTouchInputSink: TouchInputSink {
    private let eventSource = CGEventSource(stateID: .hidSystemState)
    private var hidSession: DMVirtualHIDSession?
    private var hidSessionMode: DMVirtualHIDMode?
    private var mouseEventNumber: Int64 = 1

    init() {
        eventSource?.localEventsSuppressionInterval = 0.0
    }

    func warpCursor(to point: CGPoint) {
        CGWarpMouseCursorPosition(point)
    }

    func currentCursorLocation() -> CGPoint? {
        CGEvent(source: nil)?.location
    }

    func postMouse(
        type: CGEventType,
        at point: CGPoint,
        button: CGMouseButton,
        deltaX: Int64,
        deltaY: Int64,
        clickState: Int64
    ) {
        guard let event = CGEvent(
            mouseEventSource: eventSource,
            mouseType: type,
            mouseCursorPosition: point,
            mouseButton: button
        ) else {
            return
        }
        if type == .leftMouseDown || type == .rightMouseDown {
            mouseEventNumber &+= 1
        }
        if type != .mouseMoved {
            event.setIntegerValueField(.mouseEventNumber, value: mouseEventNumber)
        }
        if type == .leftMouseDown || type == .leftMouseDragged {
            event.setDoubleValueField(.mouseEventPressure, value: 1.0)
        } else if type == .leftMouseUp {
            event.setDoubleValueField(.mouseEventPressure, value: 0.0)
        }
        if deltaX != 0 || deltaY != 0 {
            event.setIntegerValueField(.mouseEventDeltaX, value: deltaX)
            event.setIntegerValueField(.mouseEventDeltaY, value: deltaY)
        }
        if clickState > 0 {
            event.setIntegerValueField(.mouseEventClickState, value: clickState)
        }
        event.post(tap: .cghidEventTap)
    }

    func postScroll(
        at point: CGPoint,
        deltaX: Int32,
        deltaY: Int32,
        phase: TouchScrollPhase,
        momentumPhase: TouchMomentumPhase = .none
    ) {
        guard let scroll = CGEvent(
            scrollWheelEvent2Source: eventSource,
            units: .pixel,
            wheelCount: 2,
            wheel1: deltaY,
            wheel2: deltaX,
            wheel3: 0
        ) else {
            return
        }
        scroll.location = point
        scroll.setIntegerValueField(.scrollWheelEventIsContinuous, value: 1)
        if momentumPhase == .none {
            let cgPhase: Int64
            switch phase {
            case .began: cgPhase = Int64(CGScrollPhase.began.rawValue)
            case .changed: cgPhase = Int64(CGScrollPhase.changed.rawValue)
            case .ended: cgPhase = Int64(CGScrollPhase.ended.rawValue)
            }
            scroll.setIntegerValueField(.scrollWheelEventScrollPhase, value: cgPhase)
            scroll.setIntegerValueField(.scrollWheelEventMomentumPhase, value: 0)
        } else {
            let cgMom: Int64
            switch momentumPhase {
            case .none: cgMom = 0
            case .begin: cgMom = Int64(CGMomentumScrollPhase.begin.rawValue)
            case .continuous: cgMom = Int64(CGMomentumScrollPhase.continuous.rawValue)
            case .end: cgMom = Int64(CGMomentumScrollPhase.end.rawValue)
            }
            scroll.setIntegerValueField(.scrollWheelEventScrollPhase, value: 0)
            scroll.setIntegerValueField(.scrollWheelEventMomentumPhase, value: cgMom)
        }
        scroll.post(tap: .cghidEventTap)
    }

    func postMagnify(at point: CGPoint, magnification: Double, phase: TouchGesturePhase) {
        guard let event = CGEvent(source: eventSource),
              let gestureType = CGEventType(rawValue: 29),
              let subtypeField = CGEventField(rawValue: 110),
              let magField = CGEventField(rawValue: 113),
              let phaseField = CGEventField(rawValue: 132) else {
            return
        }
        // CGEvent type 29 (kCGEventGesture) with subtype 8 decodes to
        // NSEventType.magnify (30) carrying magnification delta (113) and phase (132).
        event.type = gestureType
        event.location = point
        event.setIntegerValueField(subtypeField, value: 8)
        event.setDoubleValueField(magField, value: phase == .changed ? magnification : 0.0)
        let cgPhase: CGGesturePhase
        switch phase {
        case .began: cgPhase = .began
        case .changed: cgPhase = .changed
        case .ended: cgPhase = .ended
        }
        event.setIntegerValueField(phaseField, value: Int64(cgPhase.rawValue))
        event.post(tap: .cghidEventTap)
    }

    func postShortcut(keyCode: CGKeyCode, modifiers: CGEventFlags) {
        guard let keyDown = CGEvent(keyboardEventSource: eventSource, virtualKey: keyCode, keyDown: true),
              let keyUp = CGEvent(keyboardEventSource: eventSource, virtualKey: keyCode, keyDown: false) else {
            return
        }
        keyDown.flags = modifiers
        keyUp.flags = modifiers
        keyDown.post(tap: .cghidEventTap)
        keyUp.post(tap: .cghidEventTap)
    }

    func postKey(keyCode: CGKeyCode, down: Bool, modifiers: CGEventFlags, isRepeat: Bool) {
        guard let keyEvent = CGEvent(keyboardEventSource: eventSource, virtualKey: keyCode, keyDown: down) else {
            return
        }
        keyEvent.flags = modifiers
        keyEvent.setIntegerValueField(.keyboardEventAutorepeat, value: isRepeat ? 1 : 0)
        keyEvent.post(tap: .cghidEventTap)
    }

    func postModifierFlags(_ modifiers: CGEventFlags, keyCode: CGKeyCode) {
        guard let flagEvent = CGEvent(keyboardEventSource: eventSource, virtualKey: keyCode, keyDown: true) else {
            return
        }
        flagEvent.type = .flagsChanged
        flagEvent.flags = modifiers
        flagEvent.post(tap: .cghidEventTap)
    }

    func postConsumerKey(usage: UInt32, down: Bool) {
        if usage == 0x20A || usage == 0x065 {
            if down {
                postShortcut(keyCode: 21 /* 4 */, modifiers: [.maskCommand, .maskShift])
            }
            return
        }
        let nxKeyType: Int?
        switch usage {
        case 0xE9: nxKeyType = 0   // NX_KEYTYPE_SOUND_UP
        case 0xEA: nxKeyType = 1   // NX_KEYTYPE_SOUND_DOWN
        case 0x6F: nxKeyType = 2   // NX_KEYTYPE_BRIGHTNESS_UP
        case 0x70: nxKeyType = 3   // NX_KEYTYPE_BRIGHTNESS_DOWN
        case 0xE2: nxKeyType = 7   // NX_KEYTYPE_MUTE
        case 0xCD: nxKeyType = 16  // NX_KEYTYPE_PLAY
        case 0xB5: nxKeyType = 17  // NX_KEYTYPE_NEXT
        case 0xB6: nxKeyType = 18  // NX_KEYTYPE_PREVIOUS
        default: nxKeyType = nil
        }
        guard let nxKeyType else { return }
        let keyState = down ? 0x0A : 0x0B
        let data1 = (nxKeyType << 16) | (keyState << 8)
        let modFlags = NSEvent.ModifierFlags(rawValue: down ? 0x0A00 : 0x0B00)
        guard let event = NSEvent.otherEvent(
            with: .systemDefined,
            location: .zero,
            modifierFlags: modFlags,
            timestamp: ProcessInfo.processInfo.systemUptime,
            windowNumber: 0,
            context: nil,
            subtype: 8,
            data1: data1,
            data2: -1
        ), let cgEvent = event.cgEvent else {
            return
        }
        cgEvent.post(tap: .cghidEventTap)
    }

    func desktopUnionBounds(fallback: CGRect) -> CGRect {
        let ids = DisplayInventory.onlineDisplayIDs()
        guard !ids.isEmpty else { return fallback }
        var union = CGRect.null
        for id in ids {
            let bounds = CGDisplayBounds(id)
            if !bounds.isEmpty {
                union = union.isNull ? bounds : union.union(bounds)
            }
        }
        return union.isNull || union.isEmpty ? fallback : union
    }

    func virtualHIDAvailable(for mode: TouchInputMode) -> Bool {
        guard mode.usesVirtualHIDWhenAvailable else { return false }
        let info = DMVirtualHIDSession.probeCapability()
        return (info["available"] as? Bool) ?? false
    }

    func sendVirtualHID(mode: TouchInputMode, contacts: [TouchContactSample], primaryButton: Bool) -> Bool {
        let targetMode: DMVirtualHIDMode
        switch mode {
        case .nativeTouch:
            targetMode = .touchScreen
        case .virtualTrackpad:
            targetMode = .trackpad
        default:
            return false
        }

        if hidSessionMode != targetMode {
            hidSession?.invalidate()
            hidSession = nil
            hidSessionMode = nil
        }
        if hidSession == nil {
            hidSession = try? DMVirtualHIDSession.create(mode: targetMode)
            if hidSession != nil {
                hidSessionMode = targetMode
            }
        }
        guard let hidSession else { return false }

        var rawContacts = contacts.prefix(10).map { contact -> DMVirtualHIDContact in
            let clampedX = UInt16((min(max(contact.x, 0), 1) * 32767.0).rounded())
            let clampedY = UInt16((min(max(contact.y, 0), 1) * 32767.0).rounded())
            return DMVirtualHIDContact(
                contactID: UInt8(clamping: max(0, contact.id)),
                active: 1,
                x: clampedX,
                y: clampedY
            )
        }
        return rawContacts.withUnsafeMutableBufferPointer { buffer in
            hidSession.sendContacts(buffer.baseAddress, count: buffer.count, primaryButton: primaryButton)
        }
    }

    func resetVirtualHID() {
        hidSession?.invalidate()
        hidSession = nil
        hidSessionMode = nil
    }

    func postTabletProximity(entering: Bool, isEraser: Bool, deviceID: UInt64, at point: CGPoint) {
        guard let event = CGEvent(source: eventSource) else { return }
        event.type = .tabletProximity
        event.location = point
        event.setIntegerValueField(.tabletProximityEventVendorID, value: 0x056A)
        event.setIntegerValueField(.tabletProximityEventTabletID, value: 1)
        event.setIntegerValueField(.tabletProximityEventPointerID, value: 1)
        event.setIntegerValueField(.tabletProximityEventDeviceID, value: Int64(bitPattern: deviceID))
        event.setIntegerValueField(.tabletProximityEventSystemTabletID, value: 1)
        event.setIntegerValueField(.tabletProximityEventVendorPointerType, value: isEraser ? 0x080A : 0x0802)
        event.setIntegerValueField(.tabletProximityEventCapabilityMask, value: 0x0FFF)
        event.setIntegerValueField(.tabletProximityEventEnterProximity, value: entering ? 1 : 0)
        event.setIntegerValueField(.tabletProximityEventPointerType, value: isEraser ? 3 : 1)
        event.post(tap: .cghidEventTap)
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
        let mouseType: CGEventType
        let button: CGMouseButton = useSecondaryButton ? .right : .left
        switch phase {
        case .hoverEnter, .hoverMove, .hoverExit:
            mouseType = .mouseMoved
        case .down:
            mouseType = useSecondaryButton ? .rightMouseDown : .leftMouseDown
        case .move:
            mouseType = useSecondaryButton ? .rightMouseDragged : .leftMouseDragged
        case .up, .cancel:
            mouseType = useSecondaryButton ? .rightMouseUp : .leftMouseUp
        }
        guard let event = CGEvent(
            mouseEventSource: eventSource,
            mouseType: mouseType,
            mouseCursorPosition: point,
            mouseButton: button
        ) else {
            return
        }
        if mouseType == .leftMouseDown || mouseType == .rightMouseDown {
            mouseEventNumber &+= 1
        }
        if mouseType != .mouseMoved {
            event.setIntegerValueField(.mouseEventNumber, value: mouseEventNumber)
        }
        if clickState > 0 && mouseType != .mouseMoved {
            event.setIntegerValueField(.mouseEventClickState, value: clickState)
        }
        let clampedPressure = min(max(pressure, 0.0), 1.0)
        let normTiltX = min(max(tiltX / 90.0, -1.0), 1.0)
        let normTiltY = min(max(tiltY / 90.0, -1.0), 1.0)
        // NX_SUBTYPE_TABLET_POINT == 1
        event.setIntegerValueField(.mouseEventSubtype, value: 1)
        event.setDoubleValueField(.mouseEventPressure, value: clampedPressure)
        event.setDoubleValueField(.tabletEventPointPressure, value: clampedPressure)
        event.setDoubleValueField(.tabletEventTiltX, value: normTiltX)
        event.setDoubleValueField(.tabletEventTiltY, value: normTiltY)
        event.setIntegerValueField(.tabletEventPointButtons, value: Int64(buttons))
        event.setIntegerValueField(.tabletEventDeviceID, value: Int64(bitPattern: deviceID))
        event.setIntegerValueField(.tabletEventPointX, value: Int64(point.x.rounded()))
        event.setIntegerValueField(.tabletEventPointY, value: Int64(point.y.rounded()))
        event.setIntegerValueField(.tabletEventPointZ, value: 0)
        if isEraser {
            event.setIntegerValueField(.tabletProximityEventPointerType, value: 3)
        }
        event.post(tap: .cghidEventTap)
    }

    static func probeCapabilityDetail() -> (available: Bool, detail: String) {
        let info = DMVirtualHIDSession.probeCapability()
        let available = (info["available"] as? Bool) ?? false
        let detail = (info["detail"] as? String) ?? ""
        return (available, detail)
    }
}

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
    private var pressedKeyCodes: Set<CGKeyCode> = []
    private var pressedConsumerUsages: Set<UInt32> = []
    private var heldModifierSnapshotMask: Int = 0
    private var activeModifierFlags: CGEventFlags = []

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
        preferencesProvider: MacTrackpadPreferencesProvider = SystemMacTrackpadPreferencesProvider(),
        gestureExecutor: MacSystemGestureExecutor = SystemMacGestureExecutor()
    ) {
        self.sink = sink
        self.currentMode = mode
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
        if event.isTrackpadSurface {
            if penTipDown && (event.kind == .touchDown || event.kind == .touchMove) {
                let pt = penLastPoint ?? lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY)
                sink.postTabletPoint(
                    phase: .up,
                    at: pt,
                    pressure: 0.0,
                    tiltX: 0.0,
                    tiltY: 0.0,
                    buttons: 0,
                    isEraser: penIsEraser,
                    useSecondaryButton: penUsingSecondaryButton,
                    clickState: clickCount,
                    deviceID: penDeviceID
                )
                penTipDown = false
                penUsingSecondaryButton = false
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
            contacts[id] = ActiveContact(
                id: id,
                normX: x,
                normY: y,
                downX: x,
                downY: y,
                downTime: effectiveTime,
                lastNormX: x,
                lastNormY: y
            )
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
                contacts[id] = ActiveContact(
                    id: id,
                    normX: x,
                    normY: y,
                    downX: x,
                    downY: y,
                    downTime: effectiveTime,
                    lastNormX: x,
                    lastNormY: y
                )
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
        case .scroll, .key:
            return false
        }

        maxFingersInGesture = max(maxFingersInGesture, contacts.count)

        guard event.isFrameCommit else {
            return true
        }

        return evaluateFrame(displayBounds: displayBounds, now: effectiveTime)
    }

    func tick(displayBounds: CGRect, now: TimeInterval = ProcessInfo.processInfo.systemUptime) {
        quartzTrackpad.tick(displayBounds: displayBounds, sink: sink, now: now)
        guard displayBounds.width > 0, displayBounds.height > 0 else { return }
        guard !gestureCooldownUntilZero, !canvasTouchActive, contacts.count == 1, !isPenPalmProtected(at: now) else { return }

        switch currentMode {
        case .compatibleGestures:
            if let pending = pendingSingle, (now - pending.startTime) >= 0.045 {
                commitSinglePressIfNeeded(now: now)
            }
        case .nativeTouch:
            if !sink.virtualHIDAvailable(for: .nativeTouch),
               let pending = pendingSingle, (now - pending.startTime) >= 0.045 {
                commitSinglePressIfNeeded(now: now)
            }
        case .virtualTrackpad:
            // Handled by quartzTrackpad.tick(...) above.
            break
        case .singleTouchOnly:
            break
        }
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
                sink.postTabletPoint(
                    phase: .up,
                    at: point,
                    pressure: 0.0,
                    tiltX: Double(event.tiltX),
                    tiltY: Double(event.tiltY),
                    buttons: buttons & ~1,
                    isEraser: isEraser,
                    useSecondaryButton: penUsingSecondaryButton,
                    clickState: clickCount,
                    deviceID: penDeviceID
                )
                penTipDown = false
                penUsingSecondaryButton = false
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
            clickCount = nextClickCount(at: point, now: effectiveTime)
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
        case .move:
            let effectivePhase: DMPenPhase = (penTipDown || event.tipDown) ? .move : .hoverMove
            if !penTipDown && event.tipDown {
                clickCount = nextClickCount(at: point, now: effectiveTime)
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
            sink.postTabletPoint(
                phase: .up,
                at: point,
                pressure: 0.0,
                tiltX: Double(event.tiltX),
                tiltY: Double(event.tiltY),
                buttons: buttons & ~1,
                isEraser: isEraser,
                useSecondaryButton: penUsingSecondaryButton,
                clickState: clickCount,
                deviceID: penDeviceID
            )
            penTipDown = false
            penUsingSecondaryButton = false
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
        if penTipDown {
            sink.postTabletPoint(
                phase: .up,
                at: point,
                pressure: 0.0,
                tiltX: 0.0,
                tiltY: 0.0,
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

    private func evaluateFrame(displayBounds: CGRect, now: TimeInterval) -> Bool {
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
                return dispatchVirtualTrackpadHID(displayBounds: displayBounds, now: now)
            }
            return evaluateRelativeTrackpadFrame(displayBounds: displayBounds, now: now)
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
            sink.warpCursor(to: targetPoint)
            sink.postMouse(type: .mouseMoved, at: targetPoint, button: .left, deltaX: 0, deltaY: 0, clickState: 0)
            lastCursorPoint = targetPoint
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
                sink.warpCursor(to: targetPoint)
                sink.postMouse(type: .mouseMoved, at: targetPoint, button: .left, deltaX: 0, deltaY: 0, clickState: 0)
                lastCursorPoint = targetPoint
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

            if lastCursorPoint == nil || !displayBounds.contains(lastCursorPoint!) {
                sink.warpCursor(to: targetPoint)
                sink.postMouse(type: .mouseMoved, at: targetPoint, button: .left, deltaX: 0, deltaY: 0, clickState: 0)
            }
            lastCursorPoint = targetPoint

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

    private func dispatchVirtualTrackpadHID(displayBounds: CGRect, now: TimeInterval) -> Bool {
        let count = contacts.count
        if count == 0 {
            let wasMultiDragging = multiFingerRouter.reset()
            if multiFingerDragActive || wasMultiDragging {
                let cursor = currentTrackpadCursor(in: displayBounds)
                sink.postMouse(type: .leftMouseUp, at: cursor, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                multiFingerDragActive = false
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

        if gestureCooldownUntilZero {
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
        } else if multiFingerDragActive || multiFingerRouter.isActive {
            let wasDragging = multiFingerRouter.reset()
            if multiFingerDragActive || wasDragging {
                let cursor = currentTrackpadCursor(in: displayBounds)
                sink.postMouse(type: .leftMouseUp, at: cursor, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                multiFingerDragActive = false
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
                pendingSingle = PendingSinglePress(
                    id: c.id,
                    startPoint: pt,
                    startNormX: c.normX,
                    startNormY: c.normY,
                    startTime: now,
                    movedExceedsTap: false
                )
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

    private func evaluateRelativeTrackpadFrame(displayBounds: CGRect, now: TimeInterval) -> Bool {
        let count = contacts.count

        if count == 0 {
            let wasMultiDragging = multiFingerRouter.reset()
            if multiFingerDragActive || wasMultiDragging {
                let cursor = currentTrackpadCursor(in: displayBounds)
                sink.postMouse(type: .leftMouseUp, at: cursor, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                multiFingerDragActive = false
            }
            if twoFingerDidScroll {
                let cursor = currentTrackpadCursor(in: displayBounds)
                sink.postScroll(at: cursor, deltaX: 0, deltaY: 0, phase: .ended)
                twoFingerDidScroll = false
            }
            if trackpadLatchDragging || singleDragging {
                let cursor = currentTrackpadCursor(in: displayBounds)
                sink.postMouse(type: .leftMouseUp, at: cursor, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                trackpadLatchDragging = false
                singleDragging = false
            } else if let pending = pendingSingle, !pending.movedExceedsTap,
                      !gestureCooldownUntilZero, maxFingersInGesture <= 1,
                      (now - pending.startTime) < 0.26 {
                let cursor = currentTrackpadCursor(in: displayBounds)
                performLeftClick(at: cursor, now: now)
            } else if twoFingerActive, maxFingersInGesture == 2, !gestureCooldownUntilZero,
                      !twoFingerDidScroll, !twoFingerLockedPinch,
                      (now - twoFingerStartTime) < 0.30 {
                let cursor = currentTrackpadCursor(in: displayBounds)
                performRightClick(at: cursor)
            }
            resetGestureTrackingOnly()
            return true
        }

        if gestureCooldownUntilZero {
            return true
        }

        if count >= 3 {
            if trackpadLatchDragging || singleDragging {
                let cursor = currentTrackpadCursor(in: displayBounds)
                sink.postMouse(type: .leftMouseUp, at: cursor, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                trackpadLatchDragging = false
                singleDragging = false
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
        } else if multiFingerDragActive || multiFingerRouter.isActive {
            let wasDragging = multiFingerRouter.reset()
            if multiFingerDragActive || wasDragging {
                let cursor = currentTrackpadCursor(in: displayBounds)
                sink.postMouse(type: .leftMouseUp, at: cursor, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                multiFingerDragActive = false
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
                sink.postMouse(type: .leftMouseUp, at: cursor, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                trackpadLatchDragging = false
                singleDragging = false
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

            let gain = 1.25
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
            pendingSingle = PendingSinglePress(
                id: c.id,
                startPoint: pt,
                startNormX: c.normX,
                startNormY: c.normY,
                startTime: now,
                movedExceedsTap: false
            )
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
                sink.postMouse(type: .leftMouseUp, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                multiFingerDragActive = false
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
                performLeftClick(at: pending.startPoint, now: now)
            } else if twoFingerActive, maxFingersInGesture == 2, !gestureCooldownUntilZero,
                      !twoFingerDidScroll, !twoFingerLockedPinch,
                      (now - twoFingerStartTime) < 0.30 {
                let tapPt = mapPoint(twoFingerStartMidNorm.x, twoFingerStartMidNorm.y, in: displayBounds)
                performRightClick(at: tapPt)
            }
            resetGestureTrackingOnly()
            return true
        }

        if gestureCooldownUntilZero {
            return true
        }

        if count >= 3 {
            if singleDragging {
                let point = lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY)
                sink.postMouse(type: .leftMouseUp, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                singleDragging = false
            }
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
                sink.postMouse(type: .leftMouseUp, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                multiFingerDragActive = false
                gestureCooldownUntilZero = true
                return true
            }
        }

        if count == 2 {
            if maxFingersInGesture > 2 {
                gestureCooldownUntilZero = true
                return true
            }
            if singleDragging {
                let point = lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY)
                sink.postMouse(type: .leftMouseUp, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                singleDragging = false
            }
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
                commitSinglePressIfNeeded(now: pending.startTime)
                if singleDragging && point != pending.startPoint {
                    let dx = Int64((point.x - pending.startPoint.x).rounded())
                    let dy = Int64((point.y - pending.startPoint.y).rounded())
                    lastCursorPoint = point
                    sink.postMouse(type: .leftMouseDragged, at: point, button: .left, deltaX: dx, deltaY: dy, clickState: clickCount)
                }
            }
        } else {
            pendingSingle = PendingSinglePress(
                id: c.id,
                startPoint: point,
                startNormX: c.normX,
                startNormY: c.normY,
                startTime: now,
                movedExceedsTap: false
            )
        }
        return true
    }

    private func commitSinglePressIfNeeded(now: TimeInterval) {
        guard let pending = pendingSingle, !singleDragging else { return }
        clickCount = nextClickCount(at: pending.startPoint, now: now)
        lastCursorPoint = pending.startPoint
        sink.warpCursor(to: pending.startPoint)
        sink.postMouse(type: .mouseMoved, at: pending.startPoint, button: .left, deltaX: 0, deltaY: 0, clickState: 0)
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
            if scrollLocation == nil && (lastCursorPoint == nil || !displayBounds.contains(lastCursorPoint!)) {
                sink.warpCursor(to: targetPoint)
                sink.postMouse(type: .mouseMoved, at: targetPoint, button: .left, deltaX: 0, deltaY: 0, clickState: 0)
                lastCursorPoint = targetPoint
            }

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
                sink.warpCursor(to: startPt)
                sink.postMouse(type: .mouseMoved, at: startPt, button: .left, deltaX: 0, deltaY: 0, clickState: 0)
            }
            sink.postMouse(type: .leftMouseDown, at: startPt, button: .left, deltaX: 0, deltaY: 0, clickState: 1)
            multiFingerDragActive = true
        case .threeFingerDragMove(let dx, let dy):
            let desktopBounds = sink.desktopUnionBounds(fallback: displayBounds)
            let prev = isTrackpadCoords ? currentTrackpadCursor(in: displayBounds) : (lastCursorPoint ?? mapPoint(Float(cx), Float(cy), in: displayBounds))
            let nextPt: CGPoint
            if isTrackpadCoords {
                let gain = 1.25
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
    }

    // MARK: - Mode 4: Single Touch Only

    private func evaluateSingleTouchOnlyFrame(displayBounds: CGRect, now: TimeInterval) -> Bool {
        if contacts.isEmpty {
            _ = multiFingerRouter.reset()
            if singleDragging {
                let point = lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY)
                sink.postMouse(type: .leftMouseUp, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                singleDragging = false
            }
            primaryID = nil
            gestureCooldownUntilZero = false
            maxFingersInGesture = 0
            return true
        }

        if gestureCooldownUntilZero {
            return true
        }

        if contacts.count >= 3 {
            if singleDragging {
                let point = lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY)
                sink.postMouse(type: .leftMouseUp, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                singleDragging = false
            }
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
            if singleDragging {
                let point = lastCursorPoint ?? CGPoint(x: displayBounds.midX, y: displayBounds.midY)
                sink.postMouse(type: .leftMouseUp, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
                singleDragging = false
            }
            gestureCooldownUntilZero = true
            return true
        }

        let point = mapPoint(c.normX, c.normY, in: displayBounds)
        if !singleDragging {
            clickCount = nextClickCount(at: point, now: now)
            lastCursorPoint = point
            sink.warpCursor(to: point)
            sink.postMouse(type: .mouseMoved, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: 0)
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
            lastCursorPoint = point
            legacyPrimaryDown = true
            sink.warpCursor(to: point)
            sink.postMouse(type: .mouseMoved, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: 0)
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
            if legacyLastPoint == nil || !displayBounds.contains(legacyLastPoint!) {
                sink.warpCursor(to: point)
                sink.postMouse(type: .mouseMoved, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: 0)
                legacyLastPoint = point
            }
            scrollRemainderY += Double(event.dy) * Double(displayBounds.height) * 1.25
            scrollRemainderX += Double(event.dx) * Double(displayBounds.width) * 1.25
            let vertical = Int32(scrollRemainderY.rounded(.towardZero))
            let horizontal = Int32(scrollRemainderX.rounded(.towardZero))
            scrollRemainderY -= Double(vertical)
            scrollRemainderX -= Double(horizontal)
            guard vertical != 0 || horizontal != 0 else { return false }
            sink.postScroll(at: point, deltaX: horizontal, deltaY: vertical, phase: .changed)
            return true
        case .key:
            return false
        }
    }

    // MARK: - Pointer & Coordinate Helpers

    private func performLeftClick(at point: CGPoint, now: TimeInterval) {
        clickCount = nextClickCount(at: point, now: now)
        lastCursorPoint = point
        sink.warpCursor(to: point)
        sink.postMouse(type: .mouseMoved, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: 0)
        sink.postMouse(type: .leftMouseDown, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
        sink.postMouse(type: .leftMouseUp, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: clickCount)
    }

    private func performRightClick(at point: CGPoint) {
        lastCursorPoint = point
        sink.warpCursor(to: point)
        sink.postMouse(type: .mouseMoved, at: point, button: .left, deltaX: 0, deltaY: 0, clickState: 0)
        sink.postMouse(type: .rightMouseDown, at: point, button: .right, deltaX: 0, deltaY: 0, clickState: 1)
        sink.postMouse(type: .rightMouseUp, at: point, button: .right, deltaX: 0, deltaY: 0, clickState: 1)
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

    private func clamp(_ value: Float) -> Float {
        min(max(value, 0), 1)
    }

    // MARK: - Trackpad Surface Virtual HID & HID Keyboard Injection

    private func processTrackpadVirtualHID(_ event: DMInputEventValue, displayBounds: CGRect, now: TimeInterval) -> Bool {
        if event.kind == .touchCancel {
            contacts.removeAll()
            return dispatchVirtualTrackpadHID(displayBounds: displayBounds, now: now)
        }
        let x = clamp(event.x)
        let y = clamp(event.y)
        let id = event.pointerID
        switch event.kind {
        case .touchDown:
            contacts[id] = ActiveContact(
                id: id, normX: x, normY: y, downX: x, downY: y,
                downTime: now, lastNormX: x, lastNormY: y
            )
        case .touchMove:
            if var existing = contacts[id] {
                existing.lastNormX = existing.normX
                existing.lastNormY = existing.normY
                existing.normX = x
                existing.normY = y
                contacts[id] = existing
            } else {
                contacts[id] = ActiveContact(
                    id: id, normX: x, normY: y, downX: x, downY: y,
                    downTime: now, lastNormX: x, lastNormY: y
                )
            }
        case .touchUp:
            contacts.removeValue(forKey: id)
        case .touchCancel, .scroll, .key:
            return false
        }
        maxFingersInGesture = max(maxFingersInGesture, contacts.count)
        if event.isMultiTouchFrame && !event.isFrameCommit {
            return true
        }
        return dispatchVirtualTrackpadHID(displayBounds: displayBounds, now: now)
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
}

/// Global facade used by `AppController` for injecting normalized Device input into macOS.
enum InputInjector {
    private static let sink = LiveTouchInputSink()
    private static let engine = TouchInputEngine(sink: sink, mode: .compatibleGestures)
    private static var cachedProbe = LiveTouchInputSink.probeCapabilityDetail()

    static func makeEngine(
        mode: TouchInputMode,
        multiFingerGestureMode: MultiFingerGestureMode = engine.multiFingerGestureMode
    ) -> TouchInputEngine {
        TouchInputEngine(sink: sink, mode: mode, multiFingerGestureMode: multiFingerGestureMode)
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

struct DMInputEventValue {
    enum Kind {
        case touchDown, touchMove, touchUp, touchCancel, scroll, key
    }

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
    var isCanvasTouch: Bool { (flags & 0x0020) != 0 }
    var reportedContactCount: Int { (flags & 0x0F00) >> 8 }

    init(_ raw: DMInputEvent) {
        switch raw.kind {
        case 1: kind = .touchDown
        case 2: kind = .touchMove
        case 3: kind = .touchUp
        case 4: kind = .touchCancel
        case 5: kind = .scroll
        default: kind = .key
        }
        pointerID = Int(raw.pointer_id)
        flags = Int(raw.flags)
        x = raw.x
        y = raw.y
        dx = raw.dx
        dy = raw.dy
        keycode = raw.keycode
        timestampUs = raw.timestamp_us
    }

    init(
        kind: Kind,
        pointerID: Int = 0,
        flags: Int = 0,
        x: Float = 0,
        y: Float = 0,
        dx: Float = 0,
        dy: Float = 0,
        keycode: UInt32 = 0,
        timestampUs: UInt64 = 0
    ) {
        self.kind = kind
        self.pointerID = pointerID
        self.flags = flags
        self.x = x
        self.y = y
        self.dx = dx
        self.dy = dy
        self.keycode = keycode
        self.timestampUs = timestampUs
    }
}

enum DMPenPhase: Int32, Equatable {
    case hoverEnter = 1
    case hoverMove = 2
    case hoverExit = 3
    case down = 4
    case move = 5
    case up = 6
    case cancel = 7
}

struct DMPenInputEventValue: Equatable {
    let phase: DMPenPhase
    let flags: Int
    let x: Float
    let y: Float
    let pressure: Float
    let tiltX: Float
    let tiltY: Float
    let twist: Float
    let timestampUs: UInt64

    var inRange: Bool { (flags & 0x0001) != 0 }
    var tipDown: Bool { (flags & 0x0002) != 0 }
    var barrelPrimary: Bool { (flags & 0x0004) != 0 }
    var barrelSecondary: Bool { (flags & 0x0008) != 0 }
    var isEraser: Bool { (flags & 0x0010) != 0 }
    var isDrawingTabletSurface: Bool { (flags & 0x0020) != 0 }

    var tabletButtonsMask: UInt32 {
        var mask: UInt32 = 0
        if tipDown { mask |= 0x0001 }
        if barrelPrimary { mask |= 0x0002 }
        if barrelSecondary { mask |= 0x0004 }
        return mask
    }

    init(_ raw: DMPenInputEvent) {
        phase = DMPenPhase(rawValue: raw.phase) ?? .hoverMove
        flags = Int(raw.flags)
        x = raw.x
        y = raw.y
        pressure = raw.pressure
        tiltX = raw.tilt_x
        tiltY = raw.tilt_y
        twist = raw.twist
        timestampUs = raw.timestamp_us
    }

    init(
        phase: DMPenPhase,
        flags: Int = 0,
        x: Float = 0,
        y: Float = 0,
        pressure: Float = 0,
        tiltX: Float = 0,
        tiltY: Float = 0,
        twist: Float = 0,
        timestampUs: UInt64 = 0
    ) {
        self.phase = phase
        self.flags = flags
        self.x = x
        self.y = y
        self.pressure = pressure
        self.tiltX = tiltX
        self.tiltY = tiltY
        self.twist = twist
        self.timestampUs = timestampUs
    }
}

func resolvePenTargetBounds(
    workMode: Int32,
    isDrawingTabletSurface: Bool,
    mirrorPhysicalBounds: () -> CGRect?,
    virtualDisplayBounds: CGRect?,
    mainDisplayBounds: CGRect
) -> CGRect {
    if workMode == 3 || workMode == 4 || isDrawingTabletSurface {
        return mirrorPhysicalBounds() ?? mainDisplayBounds
    }
    return virtualDisplayBounds ?? mainDisplayBounds
}
