import AppKit
import SwiftUI

private func adaptiveColor(light: UInt32, dark: UInt32) -> Color {
    Color(nsColor: NSColor(name: nil) { appearance in
        let isDark = appearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
        let hex = isDark ? dark : light
        let r = CGFloat((hex >> 16) & 0xFF) / 255.0
        let g = CGFloat((hex >> 8) & 0xFF) / 255.0
        let b = CGFloat(hex & 0xFF) / 255.0
        return NSColor(srgbRed: r, green: g, blue: b, alpha: 1.0)
    })
}

enum StudioPalette {
    static let canvas = adaptiveColor(light: 0xF3F4F6, dark: 0x141518)
    static let shellSurface = adaptiveColor(light: 0xF9FAFB, dark: 0x1B1C20)
    static let cardSurface = adaptiveColor(light: 0xFFFFFF, dark: 0x23252B)
    static let segmentThumb = adaptiveColor(light: 0xFFFFFF, dark: 0x353842)
    static let subtleSurface = adaptiveColor(light: 0xECEEF2, dark: 0x2B2E36)
    static let hoverSurface = adaptiveColor(light: 0xE2E5EC, dark: 0x343842)
    static let rowHover = adaptiveColor(light: 0xF0F2F5, dark: 0x23252B)
    static let hairline = adaptiveColor(light: 0xE6E7EC, dark: 0x2E313A)
    static let softHairline = adaptiveColor(light: 0xEFEFF3, dark: 0x272A32)

    static let ink = adaptiveColor(light: 0x1B1C22, dark: 0xF4F4F6)
    static let inkSecondary = adaptiveColor(light: 0x5F616B, dark: 0xA3A6B1)
    static let inkMuted = adaptiveColor(light: 0x9194A0, dark: 0x727580)

    static let accent = adaptiveColor(light: 0x2E7BFF, dark: 0x3D82FF)
    static let accentPressed = adaptiveColor(light: 0x1F68E8, dark: 0x2B6FE8)
    static let accentForeground = adaptiveColor(light: 0xFFFFFF, dark: 0xFFFFFF)
    static let accentSoft = adaptiveColor(light: 0xEBF3FF, dark: 0x1D2B45)
    static let accentBorder = adaptiveColor(light: 0xC7DFFF, dark: 0x2D4775)

    static let positive = adaptiveColor(light: 0x17804C, dark: 0x36CF8E)
    static let positiveWash = adaptiveColor(light: 0xEAF8F1, dark: 0x162B23)
    static let positiveBorder = adaptiveColor(light: 0xBCEAD3, dark: 0x234A3B)

    static let warning = adaptiveColor(light: 0xB25E09, dark: 0xF5B238)
    static let warningWash = adaptiveColor(light: 0xFEF6E7, dark: 0x2D2415)
    static let warningBorder = adaptiveColor(light: 0xF9DFA8, dark: 0x54411F)

    static let danger = adaptiveColor(light: 0xD93848, dark: 0xF8717D)
    static let dangerWash = adaptiveColor(light: 0xFDEEEF, dark: 0x30191D)
    static let dangerBorder = adaptiveColor(light: 0xFAC7CC, dark: 0x5C2830)

    static let cornerRadius: CGFloat = 10
    static let tileRadius: CGFloat = 14
    static let cardRadius: CGFloat = 18
    static let stageRadius: CGFloat = 20
}

enum StudioTone {
    case neutral
    case accent
    case positive
    case warning
    case danger

    var foreground: Color {
        switch self {
        case .neutral: return StudioPalette.inkSecondary
        case .accent: return StudioPalette.accent
        case .positive: return StudioPalette.positive
        case .warning: return StudioPalette.warning
        case .danger: return StudioPalette.danger
        }
    }

    var dot: Color {
        switch self {
        case .neutral: return StudioPalette.inkMuted
        case .accent: return StudioPalette.accent
        case .positive: return StudioPalette.positive
        case .warning: return StudioPalette.warning
        case .danger: return StudioPalette.danger
        }
    }

    var background: Color {
        switch self {
        case .neutral: return StudioPalette.subtleSurface
        case .accent: return StudioPalette.accentSoft
        case .positive: return StudioPalette.positiveWash
        case .warning: return StudioPalette.warningWash
        case .danger: return StudioPalette.dangerWash
        }
    }

    var border: Color {
        switch self {
        case .neutral: return StudioPalette.hairline
        case .accent: return StudioPalette.accentBorder
        case .positive: return StudioPalette.positiveBorder
        case .warning: return StudioPalette.warningBorder
        case .danger: return StudioPalette.dangerBorder
        }
    }
}

struct StudioBackground: View {
    var body: some View {
        StudioPalette.shellSurface
            .ignoresSafeArea()
    }
}

/// Quiet Squircle dual-display glyph (Host display + extended client display).
struct DualDisplayGlyph: View {
    let linked: Bool
    let streaming: Bool
    var size: CGFloat = 32

    var body: some View {
        ZStack {
            RoundedRectangle(cornerRadius: 10, style: .continuous)
                .fill(streaming ? StudioPalette.accentSoft : StudioPalette.subtleSurface)
                .overlay(
                    RoundedRectangle(cornerRadius: 10, style: .continuous)
                        .stroke(streaming ? StudioPalette.accentBorder : StudioPalette.hairline, lineWidth: 1.0)
                )

            Canvas { context, canvasSize in
                let w = canvasSize.width
                let h = canvasSize.height

                let macRect = CGRect(x: w * 0.16, y: h * 0.24, width: w * 0.50, height: h * 0.38)
                let macPath = Path(roundedRect: macRect, cornerRadius: 2.5)
                context.stroke(macPath, with: .color(StudioPalette.ink.opacity(0.75)), lineWidth: 1.25)

                var stand = Path()
                stand.move(to: CGPoint(x: macRect.midX, y: macRect.maxY))
                stand.addLine(to: CGPoint(x: macRect.midX, y: macRect.maxY + h * 0.09))
                stand.move(to: CGPoint(x: macRect.midX - w * 0.10, y: macRect.maxY + h * 0.09))
                stand.addLine(to: CGPoint(x: macRect.midX + w * 0.10, y: macRect.maxY + h * 0.09))
                context.stroke(stand, with: .color(StudioPalette.inkMuted), lineWidth: 1.1)

                let padRect = CGRect(x: w * 0.44, y: h * 0.41, width: w * 0.40, height: h * 0.35)
                let padBg = Path(roundedRect: padRect, cornerRadius: 2.5)
                context.fill(padBg, with: .color(streaming ? StudioPalette.accentSoft : StudioPalette.cardSurface))
                context.stroke(
                    padBg,
                    with: .color((streaming || linked) ? StudioPalette.accent : StudioPalette.ink.opacity(0.85)),
                    lineWidth: (streaming || linked) ? 1.4 : 1.15
                )

                let dotRect = CGRect(x: padRect.maxX - 5.2, y: padRect.minY + 2.8, width: 2.8, height: 2.8)
                let dotColor = streaming ? StudioPalette.accent : (linked ? StudioPalette.positive : StudioPalette.inkMuted.opacity(0.6))
                context.fill(Path(ellipseIn: dotRect), with: .color(dotColor))
            }
        }
        .frame(width: size, height: size)
    }
}

/// Quiet Squircle tablet/phone glyph for Paired Devices & Active Displays.
struct StudioDeviceGlyph: View {
    let active: Bool
    let allowed: Bool
    var size: CGFloat = 34

    var body: some View {
        ZStack {
            RoundedRectangle(cornerRadius: 10, style: .continuous)
                .fill(active ? StudioPalette.accentSoft : StudioPalette.subtleSurface)
                .overlay(
                    RoundedRectangle(cornerRadius: 10, style: .continuous)
                        .stroke(active ? StudioPalette.accentBorder : StudioPalette.hairline, lineWidth: 1.0)
                )

            Canvas { context, canvasSize in
                let w = canvasSize.width
                let h = canvasSize.height
                let frameRect = CGRect(x: w * 0.20, y: h * 0.27, width: w * 0.60, height: h * 0.46)
                let framePath = Path(roundedRect: frameRect, cornerRadius: 3.0)

                context.fill(framePath, with: .color(active ? StudioPalette.accentSoft : StudioPalette.cardSurface))

                let strokeColor: Color
                if !allowed {
                    strokeColor = StudioPalette.inkMuted.opacity(0.7)
                } else if active {
                    strokeColor = StudioPalette.accent
                } else {
                    strokeColor = StudioPalette.ink.opacity(0.82)
                }
                context.stroke(framePath, with: .color(strokeColor), lineWidth: active ? 1.35 : 1.1)

                let dotRect = CGRect(x: frameRect.maxX - 5.5, y: frameRect.minY + 3.5, width: 2.6, height: 2.6)
                let dotColor = !allowed ? StudioPalette.warning : (active ? StudioPalette.accent : StudioPalette.positive)
                context.fill(Path(ellipseIn: dotRect), with: .color(dotColor))
            }
        }
        .frame(width: size, height: size)
    }
}

struct StudioStatusBadge: View {
    let text: String
    let tone: StudioTone

    var body: some View {
        HStack(spacing: 6) {
            Circle()
                .fill(tone.dot)
                .frame(width: 6, height: 6)
            Text(text)
                .font(.system(size: 11, weight: .medium))
                .foregroundStyle(tone.foreground)
                .lineLimit(1)
                .fixedSize(horizontal: true, vertical: false)
        }
        .fixedSize(horizontal: true, vertical: false)
        .padding(.horizontal, 9.5)
        .padding(.vertical, 4)
        .background(Capsule().fill(tone.background))
    }
}

struct StudioSectionHeader: View {
    let title: String
    var detail: String? = nil

    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: 8) {
            Text(title)
                .font(.system(size: 13, weight: .semibold))
                .foregroundStyle(StudioPalette.ink)

            if let detail, !detail.isEmpty {
                Text(detail)
                    .font(.system(size: 11.5))
                    .foregroundStyle(StudioPalette.inkMuted)
            }

            Spacer(minLength: 0)
        }
    }
}

struct StudioHairlineToggle: View {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    let isOn: Bool
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            ZStack(alignment: isOn ? .trailing : .leading) {
                Capsule()
                    .fill(isOn ? StudioPalette.accent : StudioPalette.hoverSurface)
                    .frame(width: 38, height: 22)

                Circle()
                    .fill(Color.white)
                    .frame(width: 16, height: 16)
                    .shadow(color: Color.black.opacity(0.14), radius: 1.5, x: 0, y: 1)
                    .padding(3)
            }
            .animation(reduceMotion ? .easeOut(duration: 0.14) : .spring(duration: 0.24, bounce: 0), value: isOn)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
    }
}

struct StudioSegmentBar<Content: View>: View {
    @ViewBuilder let content: () -> Content

    var body: some View {
        HStack(spacing: 2) {
            content()
        }
        .padding(3)
        .background(
            RoundedRectangle(cornerRadius: StudioPalette.cornerRadius, style: .continuous)
                .fill(StudioPalette.subtleSurface)
        )
    }
}

struct StudioSegmentOption: View {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    let title: String
    let active: Bool
    var expand: Bool = false
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            Text(title)
                .font(.system(size: 11.5, weight: active ? .semibold : .medium))
                .foregroundStyle(active ? StudioPalette.ink : StudioPalette.inkSecondary)
                .lineLimit(1)
                .fixedSize(horizontal: !expand, vertical: false)
                .padding(.horizontal, expand ? 6 : 11)
                .padding(.vertical, 5.5)
                .frame(maxWidth: expand ? .infinity : nil)
                .fixedSize(horizontal: !expand, vertical: false)
                .background(
                    RoundedRectangle(cornerRadius: 7.5, style: .continuous)
                        .fill(active ? StudioPalette.segmentThumb : Color.clear)
                        .shadow(color: active ? Color.black.opacity(0.06) : Color.clear, radius: 2, x: 0, y: 1)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: 7.5, style: .continuous)
                        .stroke(active ? StudioPalette.hairline.opacity(0.6) : Color.clear, lineWidth: 1.0)
                )
                .contentShape(Rectangle())
        }
        .buttonStyle(StudioPressScaleStyle(reduceMotion: reduceMotion))
    }
}

private struct StudioPressScaleStyle: ButtonStyle {
    let reduceMotion: Bool

    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .scaleEffect(configuration.isPressed && !reduceMotion ? 0.97 : 1.0)
            .animation(.easeOut(duration: 0.14), value: configuration.isPressed)
    }
}

private struct StudioPrimaryButtonBody: View {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    let configuration: ButtonStyle.Configuration

    var body: some View {
        configuration.label
            .font(.system(size: 12, weight: .medium))
            .foregroundStyle(StudioPalette.accentForeground)
            .padding(.horizontal, 14)
            .padding(.vertical, 7.5)
            .background(
                RoundedRectangle(cornerRadius: StudioPalette.cornerRadius, style: .continuous)
                    .fill(configuration.isPressed ? StudioPalette.accentPressed : StudioPalette.accent)
            )
            .scaleEffect(configuration.isPressed && !reduceMotion ? 0.97 : 1.0)
            .animation(.easeOut(duration: 0.14), value: configuration.isPressed)
            .contentShape(Rectangle())
    }
}

struct StudioPrimaryButtonStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        StudioPrimaryButtonBody(configuration: configuration)
    }
}

private struct StudioSecondaryButtonBody: View {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    let configuration: ButtonStyle.Configuration

    var body: some View {
        configuration.label
            .font(.system(size: 11.5, weight: .medium))
            .foregroundStyle(StudioPalette.ink)
            .padding(.horizontal, 12)
            .padding(.vertical, 6.5)
            .background(
                RoundedRectangle(cornerRadius: StudioPalette.cornerRadius, style: .continuous)
                    .fill(configuration.isPressed ? StudioPalette.hoverSurface : StudioPalette.subtleSurface)
            )
            .scaleEffect(configuration.isPressed && !reduceMotion ? 0.97 : 1.0)
            .animation(.easeOut(duration: 0.14), value: configuration.isPressed)
            .contentShape(Rectangle())
    }
}

struct StudioSecondaryButtonStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        StudioSecondaryButtonBody(configuration: configuration)
    }
}

private struct StudioFlatActionBody: View {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    let configuration: ButtonStyle.Configuration

    var body: some View {
        configuration.label
            .padding(.horizontal, 8)
            .padding(.vertical, 5)
            .background(
                RoundedRectangle(cornerRadius: 8, style: .continuous)
                    .fill(configuration.isPressed ? StudioPalette.subtleSurface : Color.clear)
            )
            .scaleEffect(configuration.isPressed && !reduceMotion ? 0.97 : 1.0)
            .animation(.easeOut(duration: 0.14), value: configuration.isPressed)
            .contentShape(Rectangle())
    }
}

struct StudioFlatActionStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        StudioFlatActionBody(configuration: configuration)
    }
}

/// Platform OS icon for the Oink-style sidebar device list.
struct PlatformGlyph: View {
    let platform: ClientPlatformKind
    let active: Bool
    let dimmed: Bool
    var size: CGFloat = 22

    private var tintColor: Color {
        if dimmed {
            return StudioPalette.inkMuted.opacity(0.65)
        }
        switch platform {
        case .macos:
            return StudioPalette.ink
        case .windows:
            return active ? StudioPalette.accent : StudioPalette.ink
        case .harmonyos:
            return Color(red: 0.812, green: 0.039, blue: 0.173)
        case .android:
            return active ? StudioPalette.positive : StudioPalette.ink
        case .unknown:
            return active ? StudioPalette.accent : StudioPalette.inkSecondary
        }
    }

    var body: some View {
        Group {
            switch platform {
            case .macos:
                Image(systemName: "apple.logo")
                    .font(.system(size: size * 0.88, weight: .regular))
                    .foregroundStyle(tintColor)
            case .windows:
                Canvas { context, canvasSize in
                    let pad = canvasSize.width * 0.14
                    let gap = canvasSize.width * 0.08
                    let pane = (canvasSize.width - pad * 2 - gap) * 0.5
                    let rects = [
                        CGRect(x: pad, y: pad, width: pane, height: pane),
                        CGRect(x: pad + pane + gap, y: pad, width: pane, height: pane),
                        CGRect(x: pad, y: pad + pane + gap, width: pane, height: pane),
                        CGRect(x: pad + pane + gap, y: pad + pane + gap, width: pane, height: pane),
                    ]
                    for r in rects {
                        context.fill(Path(roundedRect: r, cornerRadius: 1.2), with: .color(tintColor))
                    }
                }
            case .harmonyos:
                // 8-petal symmetric Huawei / HarmonyOS flower emblem
                Canvas { context, canvasSize in
                    let w = canvasSize.width
                    let h = canvasSize.height
                    func pt(_ nx: CGFloat, _ ny: CGFloat, mirror: Bool) -> CGPoint {
                        CGPoint(x: (mirror ? (1.0 - nx) : nx) * w, y: ny * h)
                    }
                    for mirror in [false, true] {
                        // 1. Top inner petal
                        var p1 = Path()
                        p1.move(to: pt(0.528, 0.680, mirror: mirror))
                        p1.addCurve(
                            to: pt(0.572, 0.125, mirror: mirror),
                            control1: pt(0.506, 0.470, mirror: mirror),
                            control2: pt(0.514, 0.250, mirror: mirror)
                        )
                        p1.addCurve(
                            to: pt(0.715, 0.340, mirror: mirror),
                            control1: pt(0.710, 0.135, mirror: mirror),
                            control2: pt(0.748, 0.220, mirror: mirror)
                        )
                        p1.addQuadCurve(
                            to: pt(0.538, 0.680, mirror: mirror),
                            control: pt(0.640, 0.520, mirror: mirror)
                        )
                        p1.closeSubpath()
                        context.fill(p1, with: .color(tintColor))

                        // 2. Upper-middle petal
                        var p2 = Path()
                        p2.move(to: pt(0.572, 0.702, mirror: mirror))
                        p2.addQuadCurve(
                            to: pt(0.845, 0.258, mirror: mirror),
                            control: pt(0.700, 0.455, mirror: mirror)
                        )
                        p2.addCurve(
                            to: pt(0.892, 0.495, mirror: mirror),
                            control1: pt(0.938, 0.345, mirror: mirror),
                            control2: pt(0.948, 0.430, mirror: mirror)
                        )
                        p2.addQuadCurve(
                            to: pt(0.585, 0.714, mirror: mirror),
                            control: pt(0.760, 0.615, mirror: mirror)
                        )
                        p2.closeSubpath()
                        context.fill(p2, with: .color(tintColor))

                        // 3. Lower-middle petal
                        var p3 = Path()
                        p3.move(to: pt(0.594, 0.742, mirror: mirror))
                        p3.addQuadCurve(
                            to: pt(0.986, 0.514, mirror: mirror),
                            control: pt(0.805, 0.610, mirror: mirror)
                        )
                        p3.addCurve(
                            to: pt(0.842, 0.746, mirror: mirror),
                            control1: pt(0.998, 0.635, mirror: mirror),
                            control2: pt(0.932, 0.720, mirror: mirror)
                        )
                        p3.addLine(to: pt(0.594, 0.748, mirror: mirror))
                        p3.closeSubpath()
                        context.fill(p3, with: .color(tintColor))

                        // 4. Bottom base petal
                        var p4 = Path()
                        p4.move(to: pt(0.594, 0.774, mirror: mirror))
                        p4.addLine(to: pt(0.904, 0.780, mirror: mirror))
                        p4.addCurve(
                            to: pt(0.594, 0.782, mirror: mirror),
                            control1: pt(0.822, 0.895, mirror: mirror),
                            control2: pt(0.742, 0.902, mirror: mirror)
                        )
                        p4.closeSubpath()
                        context.fill(p4, with: .color(tintColor))
                    }
                }
            case .android:
                // Android robot head silhouette (dome + antennae + eyes)
                Canvas { context, canvasSize in
                    let w = canvasSize.width
                    let h = canvasSize.height
                    let headW = w * 0.76
                    let headH = h * 0.44
                    let headX = (w - headW) * 0.5
                    let headY = h * 0.36

                    var dome = Path()
                    dome.move(to: CGPoint(x: headX, y: headY + headH))
                    dome.addLine(to: CGPoint(x: headX + headW, y: headY + headH))
                    dome.addArc(
                        center: CGPoint(x: w * 0.5, y: headY + headH),
                        radius: headW * 0.5,
                        startAngle: .degrees(0),
                        endAngle: .degrees(180),
                        clockwise: true
                    )
                    dome.closeSubpath()
                    context.fill(dome, with: .color(tintColor))

                    var ant = Path()
                    ant.move(to: CGPoint(x: w * 0.34, y: headY + headH * 0.16))
                    ant.addLine(to: CGPoint(x: w * 0.24, y: h * 0.16))
                    ant.move(to: CGPoint(x: w * 0.66, y: headY + headH * 0.16))
                    ant.addLine(to: CGPoint(x: w * 0.76, y: h * 0.16))
                    context.stroke(
                        ant,
                        with: .color(tintColor),
                        style: StrokeStyle(lineWidth: max(1.3, size * 0.075), lineCap: .round)
                    )

                    let eyeR = max(1.1, size * 0.055)
                    let eyeY = headY + headH * 0.58
                    let leftEye = CGRect(x: w * 0.36 - eyeR, y: eyeY - eyeR, width: eyeR * 2, height: eyeR * 2)
                    let rightEye = CGRect(x: w * 0.64 - eyeR, y: eyeY - eyeR, width: eyeR * 2, height: eyeR * 2)
                    context.fill(Path(ellipseIn: leftEye), with: .color(StudioPalette.cardSurface))
                    context.fill(Path(ellipseIn: rightEye), with: .color(StudioPalette.cardSurface))
                }
            case .unknown:
                Image(systemName: "ipad.landscape")
                    .font(.system(size: size * 0.80, weight: .medium))
                    .foregroundStyle(tintColor)
            }
        }
        .frame(width: size + 4, height: size + 4, alignment: .center)
    }
}

/// Oink-inspired interactive proportional multi-display topology canvas.
struct SpatialDisplayArrangerView: View {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @ObservedObject var interaction: TopologyInteractionModel
    let linked: Bool
    let streaming: Bool
    let position: DisplayPosition
    var displays: [TopologyDisplayItem] = []
    var sessions: [ActiveDisplaySessionState] = []
    var selectedLinkID: UInt64? = nil
    let autoVirtualDisplay: Bool
    let sourceLabel: String
    let streamSummary: String
    let liveFps: Int
    let liveBitrateMbps: Double
    var expandVertically: Bool = false
    let onSelectPosition: (DisplayPosition) -> Void
    var onSelectSession: (UInt64) -> Void = { _ in }
    var onSelectScalePreset: (UInt64, DisplayScalePreset) -> Void = { _, _ in }
    var onApplyLayout: ([(displayID: UInt32, origin: CGPoint)]) -> Void = { _ in }
    var onRefreshDisplays: () -> Void = {}

    private var baseItems: [TopologyDisplayItem] {
        var list = displays
        if list.isEmpty {
            list = [
                TopologyDisplayItem(
                    id: 1,
                    indexNumber: 1,
                    name: "Mac 主屏",
                    x: 0,
                    y: 0,
                    width: 1728,
                    height: 1117,
                    pixelWidth: 3456,
                    pixelHeight: 2234,
                    refreshHz: 120,
                    isPrimary: true,
                    isVirtual: false,
                    isDeskMateVirtual: false
                )
            ]
        }
        if sessions.isEmpty && autoVirtualDisplay && !list.contains(where: \.isDeskMateVirtual) {
            let primary = list.first(where: \.isPrimary) ?? list[0]
            var bbMinX = primary.x
            var bbMinY = primary.y
            var bbMaxX = primary.maxX
            var bbMaxY = primary.maxY
            for d in list {
                bbMinX = min(bbMinX, d.x)
                bbMinY = min(bbMinY, d.y)
                bbMaxX = max(bbMaxX, d.maxX)
                bbMaxY = max(bbMaxY, d.maxY)
            }
            let gw = max(900.0, (primary.width * 0.72).rounded())
            let gh = max(600.0, (primary.height * 0.72).rounded())
            let gx: Double
            let gy: Double
            switch position {
            case .right:
                gx = bbMaxX
                gy = primary.y + (primary.height - gh) * 0.5
            case .left:
                gx = bbMinX - gw
                gy = primary.y + (primary.height - gh) * 0.5
            case .top:
                gx = primary.x + (primary.width - gw) * 0.5
                gy = bbMinY - gh
            case .bottom:
                gx = primary.x + (primary.width - gw) * 0.5
                gy = bbMaxY
            }
            list.append(TopologyDisplayItem(
                id: DisplayTopologySolver.ghostDisplayID,
                indexNumber: list.count + 1,
                name: "副屏预览",
                x: gx,
                y: gy,
                width: gw,
                height: gh,
                pixelWidth: 0,
                pixelHeight: 0,
                refreshHz: 60,
                isPrimary: false,
                isVirtual: true,
                isDeskMateVirtual: true,
                isGhostPreview: true
            ))
        }
        return list
    }

    private var isDraggingAnything: Bool {
        interaction.draggedDisplayID != nil || !interaction.draggedGroupIDs.isEmpty
    }

    private var renderedItems: [TopologyDisplayItem] {
        (isDraggingAnything && !interaction.previewItems.isEmpty) ? interaction.previewItems : baseItems
    }

    private var selectedGroupDisplayIDs: Set<UInt32> {
        switch interaction.selectedDevice {
        case .localHost:
            return Set(renderedItems.filter { !$0.isDeskMateVirtual && !$0.isGhostPreview }.map(\.id))
        case .session(let lid):
            return Set(renderedItems.filter { $0.linkID == lid }.map(\.id))
        }
    }

    private var activeSelectedItem: TopologyDisplayItem? {
        if let selectedDisplayID = interaction.selectedDisplayID,
           let match = renderedItems.first(where: { $0.id == selectedDisplayID }) {
            return match
        }
        if let firstInGroup = renderedItems.first(where: { selectedGroupDisplayIDs.contains($0.id) }) {
            return firstInGroup
        }
        return renderedItems.first(where: \.isPrimary) ?? renderedItems.first
    }

    private func selectDisplay(_ item: TopologyDisplayItem) {
        interaction.selectedDisplayID = item.id
        if item.isDeskMateVirtual, let linkID = item.linkID {
            interaction.selectedDevice = .session(linkID)
            onSelectSession(linkID)
        } else if !item.isDeskMateVirtual {
            interaction.selectedDevice = .localHost
        }
    }

    private var physicalCount: Int {
        baseItems.filter { !$0.isGhostPreview }.count
    }

    var body: some View {
        ZStack {
            GeometryReader { geo in
                let items = renderedItems
                let viewportSource = (isDraggingAnything && !interaction.dragStartItems.isEmpty) ? interaction.dragStartItems : items
                let viewport = DisplayTopologySolver.computeViewport(
                    displays: viewportSource,
                    canvasSize: geo.size,
                    padding: 42.0
                )
                let groupIDs = selectedGroupDisplayIDs
                let groupCanvasRect: CGRect? = {
                    guard groupIDs.count >= 2 else { return nil }
                    let grouped = items.filter { groupIDs.contains($0.id) }
                    guard grouped.count >= 2 else { return nil }
                    var minX = CGFloat.infinity
                    var minY = CGFloat.infinity
                    var maxX = -CGFloat.infinity
                    var maxY = -CGFloat.infinity
                    for d in grouped {
                        let r = viewport.desktopRectToCanvas(x: d.x, y: d.y, width: d.width, height: d.height)
                        let w = max(44.0, r.width)
                        let h = max(32.0, r.height)
                        minX = min(minX, r.minX)
                        minY = min(minY, r.minY)
                        maxX = max(maxX, r.minX + w)
                        maxY = max(maxY, r.minY + h)
                    }
                    return CGRect(x: minX - 12, y: minY - 12, width: (maxX - minX) + 24, height: (maxY - minY) + 24)
                }()

                ZStack(alignment: .topLeading) {
                    NonWindowDraggingOverlay()

                    Canvas { context, size in
                        let step: CGFloat = 22
                        var gx: CGFloat = 16
                        while gx < size.width - 10 {
                            var gy: CGFloat = 16
                            while gy < size.height - 10 {
                                context.fill(
                                    Path(ellipseIn: CGRect(x: gx - 0.75, y: gy - 0.75, width: 1.5, height: 1.5)),
                                    with: .color(StudioPalette.hairline.opacity(0.55))
                                )
                                gy += step
                            }
                            gx += step
                        }

                        for guide in interaction.activeGuides {
                            var p = Path()
                            if guide.isHorizontal {
                                let a = viewport.desktopToCanvas(x: guide.start, y: guide.pos)
                                let b = viewport.desktopToCanvas(x: guide.end, y: guide.pos)
                                p.move(to: a)
                                p.addLine(to: b)
                            } else {
                                let a = viewport.desktopToCanvas(x: guide.pos, y: guide.start)
                                let b = viewport.desktopToCanvas(x: guide.pos, y: guide.end)
                                p.move(to: a)
                                p.addLine(to: b)
                            }
                            context.stroke(
                                p,
                                with: .color(interaction.isSwapPreview ? StudioPalette.warning : StudioPalette.accent.opacity(0.8)),
                                style: StrokeStyle(lineWidth: 1.2, dash: [4, 4])
                            )
                        }
                    }

                    // Oink-style dashed bounding box for a multi-display device (drag frame/handle to move all screens together)
                    if let gRect = groupCanvasRect {
                        let draggingGroup = !interaction.draggedGroupIDs.isEmpty
                        let groupDragGesture = DragGesture(minimumDistance: 3, coordinateSpace: .named("topologyCanvas"))
                            .onChanged { value in
                                if interaction.draggedGroupIDs.isEmpty {
                                    interaction.draggedGroupIDs = groupIDs
                                    interaction.dragStartItems = baseItems
                                }
                                let baseList = interaction.dragStartItems.isEmpty ? baseItems : interaction.dragStartItems
                                let dx = Double(value.translation.width) / max(viewport.scale, 1e-6)
                                let dy = Double(value.translation.height) / max(viewport.scale, 1e-6)
                                let snapped = DisplayTopologySolver.snapDraggedGroup(
                                    displays: baseList,
                                    draggedIDs: interaction.draggedGroupIDs,
                                    deltaX: dx,
                                    deltaY: dy
                                )
                                interaction.previewItems = snapped.items
                                interaction.activeGuides = snapped.guides
                                interaction.isSwapPreview = snapped.isSwap
                            }
                            .onEnded { _ in
                                let finalItems = interaction.previewItems
                                interaction.draggedGroupIDs = []
                                interaction.dragStartItems = []
                                interaction.previewItems = []
                                interaction.activeGuides = []
                                interaction.isSwapPreview = false
                                guard !finalItems.isEmpty else { return }
                                let normalized = DisplayTopologySolver.normalizeToPrimaryOrigin(
                                    finalItems.filter { !$0.isGhostPreview }
                                )
                                let payload: [(displayID: UInt32, origin: CGPoint)] = normalized.map {
                                    ($0.id, CGPoint(x: $0.x, y: $0.y))
                                }
                                onApplyLayout(payload)
                            }

                        ZStack(alignment: .topLeading) {
                            RoundedRectangle(cornerRadius: 18, style: .continuous)
                                .fill(StudioPalette.accentSoft.opacity(draggingGroup ? 0.40 : 0.22))
                                .overlay(
                                    RoundedRectangle(cornerRadius: 18, style: .continuous)
                                        .strokeBorder(
                                            StudioPalette.accent.opacity(draggingGroup ? 0.95 : 0.72),
                                            style: StrokeStyle(lineWidth: draggingGroup ? 1.8 : 1.4, dash: [5, 4])
                                        )
                                )
                                .contentShape(RoundedRectangle(cornerRadius: 18, style: .continuous))
                                .gesture(groupDragGesture)

                            HStack(spacing: 4) {
                                StudioGlyph(name: "drag", size: 12)
                                Text("拖动整组 · \(groupIDs.count) 屏")
                                    .font(.system(size: 9.5, weight: .medium))
                            }
                            .foregroundStyle(StudioPalette.accent)
                            .padding(.horizontal, 8)
                            .padding(.vertical, 3)
                            .background(Capsule().fill(StudioPalette.cardSurface))
                            .overlay(Capsule().stroke(StudioPalette.accentBorder, lineWidth: 1.0))
                            .offset(x: 10, y: -11)
                            .contentShape(Capsule())
                            .gesture(groupDragGesture)
                        }
                        .frame(width: gRect.width, height: gRect.height)
                        .position(x: gRect.midX, y: gRect.midY)
                        .zIndex(draggingGroup ? 9 : 0.5)
                    }

                    ForEach(items) { item in
                        let rect = viewport.desktopRectToCanvas(
                            x: item.x,
                            y: item.y,
                            width: item.width,
                            height: item.height
                        )
                        let w = max(44.0, rect.width)
                        let h = max(32.0, rect.height)
                        let isDragged = (interaction.draggedDisplayID == item.id) || interaction.draggedGroupIDs.contains(item.id)
                        let isFocused = (activeSelectedItem?.id == item.id)
                        let isInSelectedGroup = groupIDs.contains(item.id)

                        displayTile(
                            item,
                            width: w,
                            height: h,
                            isFocused: isFocused,
                            isInSelectedGroup: isInSelectedGroup,
                            isDragged: isDragged
                        )
                            .position(x: rect.minX + w * 0.5, y: rect.minY + h * 0.5)
                            .zIndex(isDragged ? 10 : (isFocused ? 5 : 2))
                            .gesture(
                                DragGesture(minimumDistance: 3, coordinateSpace: .named("topologyCanvas"))
                                    .onChanged { value in
                                        if interaction.draggedDisplayID == nil {
                                            interaction.draggedDisplayID = item.id
                                            interaction.dragStartItems = baseItems
                                            selectDisplay(item)
                                        }
                                        let baseList = interaction.dragStartItems.isEmpty ? baseItems : interaction.dragStartItems
                                        guard let orig = baseList.first(where: { $0.id == item.id }) else { return }
                                        let candX = orig.x + Double(value.translation.width) / max(viewport.scale, 1e-6)
                                        let candY = orig.y + Double(value.translation.height) / max(viewport.scale, 1e-6)
                                        let snapped = DisplayTopologySolver.snapDraggedDisplay(
                                            displays: baseList,
                                            draggedID: item.id,
                                            candidateX: candX,
                                            candidateY: candY
                                        )
                                        interaction.previewItems = snapped.items
                                        interaction.activeGuides = snapped.guides
                                        interaction.isSwapPreview = snapped.isSwap
                                    }
                                    .onEnded { _ in
                                        let finalItems = interaction.previewItems
                                        interaction.draggedDisplayID = nil
                                        interaction.dragStartItems = []
                                        interaction.previewItems = []
                                        interaction.activeGuides = []
                                        interaction.isSwapPreview = false

                                        guard !finalItems.isEmpty else { return }
                                        if item.isGhostPreview {
                                            if let primary = finalItems.first(where: \.isPrimary),
                                               let ghost = finalItems.first(where: \.isGhostPreview) {
                                                let inferred = DisplayTopologySolver.inferCardinalPosition(primary: primary, target: ghost)
                                                onSelectPosition(inferred)
                                            }
                                        } else {
                                            let normalized = DisplayTopologySolver.normalizeToPrimaryOrigin(
                                                finalItems.filter { !$0.isGhostPreview }
                                            )
                                            let payload: [(displayID: UInt32, origin: CGPoint)] = normalized.map {
                                                ($0.id, CGPoint(x: $0.x, y: $0.y))
                                            }
                                            onApplyLayout(payload)
                                        }
                                    }
                            )
                            .simultaneousGesture(
                                TapGesture().onEnded {
                                    selectDisplay(item)
                                }
                            )
                    }
                }
                .coordinateSpace(name: "topologyCanvas")
            }

            // Floating top-right refresh capsule inside the topology stage (Oink-style)
            VStack {
                HStack {
                    Spacer(minLength: 0)
                    Button {
                        onRefreshDisplays()
                    } label: {
                        HStack(spacing: 5) {
                            StudioGlyph(name: "refresh", size: 13.5)
                            Text("刷新拓扑")
                                .font(.system(size: 11.5, weight: .medium))
                        }
                        .foregroundStyle(interaction.refreshHovered ? StudioPalette.ink : StudioPalette.inkSecondary)
                        .padding(.horizontal, 12)
                        .padding(.vertical, 6.5)
                        .background(
                            Capsule()
                                .fill(interaction.refreshHovered ? StudioPalette.subtleSurface : StudioPalette.cardSurface.opacity(0.94))
                                .shadow(color: Color.black.opacity(0.05), radius: 6, x: 0, y: 2)
                        )
                        .overlay(
                            Capsule()
                                .stroke(StudioPalette.hairline, lineWidth: 1.0)
                        )
                        .contentShape(Capsule())
                    }
                    .buttonStyle(StudioPressScaleStyle(reduceMotion: reduceMotion))
                    .onHover { hovering in
                        interaction.refreshHovered = hovering
                    }
                    .help("刷新当前连接的显示器拓扑")
                }
                Spacer(minLength: 0)
                // Floating bottom-left status capsule inside the topology stage (Optional A)
                HStack {
                    floatingStageStatusPill
                    Spacer(minLength: 0)
                }
            }
            .padding(14)
        }
        .frame(maxWidth: .infinity)
        .frame(minHeight: expandVertically ? 280 : 212, maxHeight: expandVertically ? .infinity : 212)
        .background(StudioPalette.canvas)
        .clipShape(RoundedRectangle(cornerRadius: StudioPalette.stageRadius, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: StudioPalette.stageRadius, style: .continuous)
                .stroke(StudioPalette.hairline, lineWidth: 1.0)
        )
    }

    @ViewBuilder
    private var floatingStageStatusPill: some View {
        let isSpecialDrag = !interaction.draggedGroupIDs.isEmpty || interaction.isSwapPreview
        let isVirtualFocus = activeSelectedItem?.isDeskMateVirtual == true
        let dotColor: Color = (isSpecialDrag || isVirtualFocus) ? StudioPalette.accent : StudioPalette.inkMuted
        let selectedSession: ActiveDisplaySessionState? = {
            if let lid = activeSelectedItem?.linkID {
                return sessions.first(where: { $0.linkID == lid })
            }
            return nil
        }()
        let showScaleControls = (activeSelectedItem?.isDeskMateVirtual == true) &&
            (activeSelectedItem?.isGhostPreview == false) &&
            (selectedSession?.workMode == 1)

        HStack(spacing: 8) {
            HStack(spacing: 7) {
                Circle()
                    .fill(dotColor)
                    .frame(width: 6, height: 6)

                if let sel = activeSelectedItem {
                    Text("#\(sel.indexNumber)")
                        .font(.system(size: 10.5, weight: .semibold, design: .monospaced))
                        .monospacedDigit()
                        .foregroundStyle(sel.isDeskMateVirtual ? StudioPalette.accent : StudioPalette.inkMuted)

                    Text(sel.name)
                        .font(.system(size: 11.5, weight: .semibold))
                        .foregroundStyle(StudioPalette.ink)
                        .lineLimit(1)

                    Text("·")
                        .font(.system(size: 11))
                        .foregroundStyle(StudioPalette.inkMuted)

                    if !interaction.draggedGroupIDs.isEmpty {
                        Text("正在整体移动 \(interaction.draggedGroupIDs.count) 块屏幕")
                            .font(.system(size: 11, weight: .medium))
                            .foregroundStyle(StudioPalette.accent)
                    } else if interaction.isSwapPreview {
                        Text("松手将交换两块屏幕顺序")
                            .font(.system(size: 11, weight: .medium))
                            .foregroundStyle(StudioPalette.accent)
                    } else {
                        Text(sel.isGhostPreview ? specSummary : sel.resolutionLabel)
                            .font(.system(size: 11, design: .monospaced))
                            .monospacedDigit()
                            .foregroundStyle(StudioPalette.inkSecondary)
                            .lineLimit(1)
                    }
                } else {
                    Text("主屏\(position.shortLabel)")
                        .font(.system(size: 11.5, weight: .medium))
                        .foregroundStyle(StudioPalette.ink)
                }
            }
            .allowsHitTesting(false)

            if let session = selectedSession, session.streaming {
                let qualityText: String = {
                    let base = session.qualityPreset == .textSharp ? "文字清晰" : "标准"
                    if session.maxBitrateMbps > 0 {
                        return "\(base) · \(session.maxBitrateMbps)M"
                    }
                    return base
                }()
                Text(qualityText)
                    .font(.system(size: 10, weight: .medium, design: .monospaced))
                    .foregroundStyle(session.qualityPreset == .textSharp ? StudioPalette.accent : StudioPalette.inkMuted)
                    .padding(.horizontal, 6.5)
                    .padding(.vertical, 2.5)
                    .background(Capsule().fill(session.qualityPreset == .textSharp ? StudioPalette.accentSoft : StudioPalette.subtleSurface))
                    .allowsHitTesting(false)
            }

            if showScaleControls, let session = selectedSession {
                Rectangle()
                    .fill(StudioPalette.hairline)
                    .frame(width: 1, height: 14)

                if session.hiDPICapable {
                    HStack(spacing: 2) {
                        ForEach(DisplayScalePreset.allCases) { preset in
                            let active = (session.scalePreset == preset)
                            Button {
                                onSelectScalePreset(session.linkID, preset)
                            } label: {
                                Text(preset.shortLabel)
                                    .font(.system(size: 10.5, weight: active ? .semibold : .medium))
                                    .foregroundStyle(active ? StudioPalette.ink : StudioPalette.inkSecondary)
                                    .padding(.horizontal, 7)
                                    .padding(.vertical, 3)
                                    .background(
                                        Capsule()
                                            .fill(active ? StudioPalette.segmentThumb : Color.clear)
                                    )
                                    .contentShape(Capsule())
                            }
                            .buttonStyle(.plain)
                            .help("HiDPI 缩放：\(preset.label)")
                        }
                    }
                    .padding(2)
                    .background(Capsule().fill(StudioPalette.subtleSurface))
                } else {
                    Text("非 HiDPI")
                        .font(.system(size: 10, weight: .medium))
                        .foregroundStyle(StudioPalette.inkMuted)
                        .help("当前分辨率不支持 HiDPI 缩放")
                }
            }
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 5.5)
        .background(
            Capsule()
                .fill(StudioPalette.cardSurface.opacity(0.94))
                .shadow(color: Color.black.opacity(0.05), radius: 6, x: 0, y: 2)
        )
        .overlay(
            Capsule()
                .stroke(StudioPalette.hairline, lineWidth: 1.0)
        )
    }

    @ViewBuilder
    private func displayTile(
        _ item: TopologyDisplayItem,
        width: CGFloat,
        height: CGFloat,
        isFocused: Bool,
        isInSelectedGroup: Bool,
        isDragged: Bool
    ) -> some View {
        let fillColor: Color = item.isGhostPreview
            ? StudioPalette.cardSurface.opacity(0.55)
            : StudioPalette.cardSurface

        let baseBorderColor: Color = {
            if item.isGhostPreview {
                return StudioPalette.hairline
            }
            if isFocused || isDragged {
                return StudioPalette.accent.opacity(0.45)
            }
            if isInSelectedGroup || item.isDeskMateVirtual {
                return StudioPalette.accentBorder
            }
            return StudioPalette.hairline
        }()

        let showOuterRing = isFocused || isDragged

        ZStack {
            if item.isGhostPreview {
                RoundedRectangle(cornerRadius: StudioPalette.tileRadius, style: .continuous)
                    .fill(fillColor)
                    .overlay(
                        RoundedRectangle(cornerRadius: StudioPalette.tileRadius, style: .continuous)
                            .strokeBorder(baseBorderColor, style: StrokeStyle(lineWidth: isDragged ? 1.5 : 1.1, dash: [4, 4]))
                    )
            } else {
                RoundedRectangle(cornerRadius: StudioPalette.tileRadius, style: .continuous)
                    .fill(fillColor)
                    .overlay(
                        RoundedRectangle(cornerRadius: StudioPalette.tileRadius, style: .continuous)
                            .stroke(baseBorderColor, lineWidth: 1.0)
                    )
            }

            VStack(spacing: 2.5) {
                HStack(spacing: 4) {
                    Text("#\(item.indexNumber)")
                        .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                        .monospacedDigit()
                        .foregroundStyle(item.isDeskMateVirtual && !item.isGhostPreview ? StudioPalette.accent : StudioPalette.inkMuted)

                    if width >= 64 {
                        Text(item.name)
                            .font(.system(size: 11, weight: .semibold))
                            .foregroundStyle(item.isGhostPreview ? StudioPalette.inkMuted : StudioPalette.ink)
                            .lineLimit(1)
                            .truncationMode(.tail)
                    }
                }

                if height >= 46 {
                    let sub: String = {
                        if item.isGhostPreview { return "拖动设定方位" }
                        if item.streaming && item.liveFps > 0 { return "\(item.liveFps) FPS" }
                        if item.isDeskMateVirtual { return "USB-C 副屏" }
                        if !item.mirroredByNames.isEmpty {
                            return "镜像至 \(item.mirroredByNames.joined(separator: "、"))"
                        }
                        if item.isPrimary { return "主屏 · \(item.pixelWidth)×\(item.pixelHeight)" }
                        return "\(item.pixelWidth)×\(item.pixelHeight)"
                    }()
                    Text(sub)
                        .font(.system(size: 9.5, weight: .medium, design: .monospaced))
                        .monospacedDigit()
                        .foregroundStyle(((item.isDeskMateVirtual && !item.isGhostPreview && item.streaming) || !item.mirroredByNames.isEmpty) ? StudioPalette.accent : StudioPalette.inkMuted)
                        .lineLimit(1)
                }
            }
            .padding(.horizontal, 8)
            .clipShape(RoundedRectangle(cornerRadius: StudioPalette.tileRadius, style: .continuous))
        }
        .frame(width: width, height: height)
        .background(
            Group {
                if showOuterRing {
                    RoundedRectangle(cornerRadius: StudioPalette.tileRadius + 3.5, style: .continuous)
                        .stroke(StudioPalette.accent, lineWidth: 2.0)
                        .padding(-3.5)
                }
            }
        )
        .scaleEffect(isDragged && !reduceMotion ? 1.02 : 1.0)
        .shadow(color: isDragged ? Color.black.opacity(0.12) : Color.black.opacity(0.03), radius: isDragged ? 10 : 3, x: 0, y: isDragged ? 4 : 1)
        .animation(.easeOut(duration: 0.14), value: isDragged)
        .contentShape(Rectangle())
    }

    private func roleBadgeText(for item: TopologyDisplayItem) -> String {
        if item.isGhostPreview { return "副屏位置预览" }
        if item.isDeskMateVirtual { return "DeskMate 虚拟屏" }
        if item.isPrimary { return "Mac 主屏" }
        if item.isVirtual { return "虚拟显示器" }
        return "物理扩展屏"
    }

    private var specSummary: String {
        if let selected = sessions.first(where: { $0.linkID == selectedLinkID }) ?? sessions.first,
           !selected.streamSummary.isEmpty {
            return selected.streamSummary
        }
        if !streamSummary.isEmpty {
            return streamSummary
        }
        if autoVirtualDisplay {
            return "按设备比例自动匹配 HiDPI"
        }
        return sourceLabel
    }
}
