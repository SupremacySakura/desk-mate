import CoreGraphics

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
