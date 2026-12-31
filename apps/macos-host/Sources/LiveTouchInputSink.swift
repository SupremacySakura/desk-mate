import AppKit
import CoreGraphics
import Foundation

final class LiveTouchInputSink: TouchInputSink {
    private let eventSource = CGEventSource(stateID: .hidSystemState)
    private var hidSession: DMVirtualHIDSession?
    private var hidSessionMode: DMVirtualHIDMode?
    private var mouseEventNumber: Int64 = 1

    init() {
        eventSource?.localEventsSuppressionInterval = 0.0
    }

    func warpCursor(to point: CGPoint) {
        var displayID: CGDirectDisplayID = 0
        var count: UInt32 = 0
        if CGGetDisplaysWithPoint(point, 1, &displayID, &count) == .success && count > 0 {
            let bounds = CGDisplayBounds(displayID)
            let local = CGPoint(x: point.x - bounds.origin.x, y: point.y - bounds.origin.y)
            CGDisplayMoveCursorToPoint(displayID, local)
        }
        CGWarpMouseCursorPosition(point)
        CGAssociateMouseAndMouseCursorPosition(boolean_t(1))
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
        guard let event = CGEvent(
            mouseEventSource: eventSource,
            mouseType: type,
            mouseCursorPosition: point,
            mouseButton: button
        ) else {
            return
        }
        if type == .leftMouseDown || type == .rightMouseDown || type == .otherMouseDown {
            mouseEventNumber &+= 1
        }
        if type != .mouseMoved {
            event.setIntegerValueField(.mouseEventNumber, value: mouseEventNumber)
        }
        if type == .otherMouseDown || type == .otherMouseUp || type == .otherMouseDragged {
            event.setIntegerValueField(.mouseEventButtonNumber, value: buttonNumber)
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

    func postScrollUnits(
        at point: CGPoint,
        deltaX: Int32,
        deltaY: Int32,
        unit: CGScrollEventUnit
    ) {
        guard let scroll = CGEvent(
            scrollWheelEvent2Source: eventSource,
            units: unit,
            wheelCount: 2,
            wheel1: deltaY,
            wheel2: deltaX,
            wheel3: 0
        ) else {
            return
        }
        scroll.location = point
        // External mouse scroll events do not carry trackpad gesture phases
        // (began/changed/ended). Keep isContinuous = 0 so macOS apps always
        // process both discrete (.line) and smooth (.pixel) wheel deltas
        // without dropping phase-less continuous events.
        scroll.setIntegerValueField(.scrollWheelEventIsContinuous, value: 0)
        if unit == .pixel {
            scroll.setIntegerValueField(.scrollWheelEventPointDeltaAxis1, value: Int64(deltaY))
            scroll.setIntegerValueField(.scrollWheelEventPointDeltaAxis2, value: Int64(deltaX))
        }
        scroll.post(tap: .cghidEventTap)
    }

    func displayBounds(containing point: CGPoint, fallback: CGRect) -> CGRect {
        var displayID: CGDirectDisplayID = 0
        var count: UInt32 = 0
        if CGGetDisplaysWithPoint(point, 1, &displayID, &count) == .success && count > 0 {
            let bounds = CGDisplayBounds(displayID)
            if !bounds.isEmpty {
                return bounds
            }
        }
        let ids = DisplayInventory.onlineDisplayIDs()
        var bestBounds: CGRect?
        var bestDistSq = CGFloat.greatestFiniteMagnitude
        for id in ids {
            let b = CGDisplayBounds(id)
            guard !b.isEmpty else { continue }
            let clampedX = min(max(point.x, b.minX), max(b.minX, b.maxX - 1))
            let clampedY = min(max(point.y, b.minY), max(b.minY, b.maxY - 1))
            let dx = point.x - clampedX
            let dy = point.y - clampedY
            let distSq = dx * dx + dy * dy
            if distSq < bestDistSq {
                bestDistSq = distSq
                bestBounds = b
            }
        }
        return bestBounds ?? desktopUnionBounds(fallback: fallback)
    }

    func primaryDisplayBounds(fallback: CGRect) -> CGRect {
        let bounds = CGDisplayBounds(CGMainDisplayID())
        return bounds.isEmpty ? fallback : bounds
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
