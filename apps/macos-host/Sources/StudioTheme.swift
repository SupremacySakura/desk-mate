import AppKit
import SwiftUI

private func adaptiveColor(light: UInt32, dark: UInt32, lightAlpha: CGFloat = 1.0, darkAlpha: CGFloat = 1.0) -> Color {
    Color(nsColor: NSColor(name: nil) { appearance in
        let isDark = appearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
        let hex = isDark ? dark : light
        let alpha = isDark ? darkAlpha : lightAlpha
        let r = CGFloat((hex >> 16) & 0xFF) / 255.0
        let g = CGFloat((hex >> 8) & 0xFF) / 255.0
        let b = CGFloat(hex & 0xFF) / 255.0
        return NSColor(srgbRed: r, green: g, blue: b, alpha: alpha)
    })
}

enum StudioPalette {
    // MARK: - Exact Oink --ok-* Surface & Neutral Tokens
    static let surface = adaptiveColor(light: 0xFFFFFF, dark: 0x1B1A18)
    static let card = adaptiveColor(light: 0xFFFFFF, dark: 0x242321)
    static let well = adaptiveColor(light: 0xEFEFF2, dark: 0x141312)
    static let wellHi = adaptiveColor(light: 0xF4F4F7, dark: 0x292725)
    static let fill = adaptiveColor(light: 0xE9E9EE, dark: 0x312F2C)
    static let pop = adaptiveColor(light: 0xFFFFFF, dark: 0x2A2927)
    static let hover = adaptiveColor(light: 0x1B1C22, dark: 0xFFFFFF, lightAlpha: 0.05, darkAlpha: 0.06)
    static let line = adaptiveColor(light: 0x1B1C22, dark: 0xFFFFFF, lightAlpha: 0.075, darkAlpha: 0.075)
    static let line2 = adaptiveColor(light: 0x1B1C22, dark: 0xFFFFFF, lightAlpha: 0.14, darkAlpha: 0.15)
    static let text = adaptiveColor(light: 0x1B1C22, dark: 0xF4F4F6)
    static let text2 = adaptiveColor(light: 0x5F606A, dark: 0xAEACA8)
    static let text3 = adaptiveColor(light: 0x9698A2, dark: 0x7A7875)
    static let inv = adaptiveColor(light: 0x1B1C22, dark: 0xEEEEF0)
    static let onInv = adaptiveColor(light: 0xF4F4F6, dark: 0x1B1C22)
    static let success = adaptiveColor(light: 0x2FBF71, dark: 0x5FD99A)
    static let successText = adaptiveColor(light: 0x17794D, dark: 0x5FD99A)
    static let danger = adaptiveColor(light: 0xF04452, dark: 0xF04452)
    static let dangerSoft = adaptiveColor(light: 0xFDE5E7, dark: 0x3D2225)

    // MARK: - Dynamic Theme Accent Tokens (6 presets + custom #RRGGBB)
    static var accent: Color { OinkThemeStore.shared.accentColor }
    static var accentDeep: Color { OinkThemeStore.shared.accentDeepColor }
    static var accentPressed: Color { OinkThemeStore.shared.accentPressedColor }
    static var accentForeground: Color { OinkThemeStore.shared.onAccentColor }
    static var onAccent: Color { OinkThemeStore.shared.onAccentColor }
    static var accentSoft: Color { OinkThemeStore.shared.accentSoftColor }
    static var accentBorder: Color { OinkThemeStore.shared.accentBorderColor }

    // MARK: - Legacy Compatibility Aliases Mapped to Oink Tokens
    static let canvas = well
    static let shellSurface = surface
    static let cardSurface = card
    static let segmentThumb = card
    static let subtleSurface = well
    static let hoverSurface = fill
    static let rowHover = hover
    static let hairline = line
    static let softHairline = line

    static let ink = text
    static let inkSecondary = text2
    static let inkMuted = text3

    static let positive = success
    static let positiveWash = adaptiveColor(light: 0x2FBF71, dark: 0x5FD99A, lightAlpha: 0.14, darkAlpha: 0.16)
    static let positiveBorder = adaptiveColor(light: 0x2FBF71, dark: 0x5FD99A, lightAlpha: 0.34, darkAlpha: 0.36)

    static let warning = adaptiveColor(light: 0xB25E09, dark: 0xF5B238)
    static let warningWash = adaptiveColor(light: 0xFEF6E7, dark: 0x2D2415)
    static let warningBorder = adaptiveColor(light: 0xF9DFA8, dark: 0x54411F)

    static let dangerWash = dangerSoft
    static let dangerBorder = adaptiveColor(light: 0xF04452, dark: 0xF04452, lightAlpha: 0.30, darkAlpha: 0.42)

    static let cornerRadius: CGFloat = 10
    static let tileRadius: CGFloat = 12
    static let cardRadius: CGFloat = 18
    static let stageRadius: CGFloat = 20

    static var windowBackgroundNSColor: NSColor {
        NSColor(name: nil) { appearance in
            let isDark = appearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
            return isDark
                ? NSColor(srgbRed: 0.106, green: 0.102, blue: 0.094, alpha: 1.0) // #1B1A18
                : NSColor(srgbRed: 1.0, green: 1.0, blue: 1.0, alpha: 1.0)       // #FFFFFF
        }
    }
}

enum StudioTone {
    case neutral
    case accent
    case positive
    case warning
    case danger

    var foreground: Color {
        switch self {
        case .neutral: return StudioPalette.text2
        case .accent: return StudioPalette.accentDeep
        case .positive: return StudioPalette.successText
        case .warning: return StudioPalette.warning
        case .danger: return StudioPalette.danger
        }
    }

    var dot: Color {
        switch self {
        case .neutral: return StudioPalette.text3
        case .accent: return StudioPalette.accent
        case .positive: return StudioPalette.success
        case .warning: return StudioPalette.warning
        case .danger: return StudioPalette.danger
        }
    }

    var background: Color {
        switch self {
        case .neutral: return StudioPalette.well
        case .accent: return StudioPalette.accentSoft
        case .positive: return StudioPalette.positiveWash
        case .warning: return StudioPalette.warningWash
        case .danger: return StudioPalette.dangerSoft
        }
    }

    var border: Color {
        switch self {
        case .neutral: return StudioPalette.line
        case .accent: return StudioPalette.accentBorder
        case .positive: return StudioPalette.positiveBorder
        case .warning: return StudioPalette.warningBorder
        case .danger: return StudioPalette.dangerBorder
        }
    }
}

/// Captures right-click events on macOS without interfering with left-click, hover, or drag gestures.
struct RightClickCaptureOverlay: NSViewRepresentable {
    let onRightClick: () -> Void

    func makeNSView(context: Context) -> RightClickMonitorNSView {
        let view = RightClickMonitorNSView()
        view.onRightClick = onRightClick
        return view
    }

    func updateNSView(_ nsView: RightClickMonitorNSView, context: Context) {
        nsView.onRightClick = onRightClick
    }
}

final class RightClickMonitorNSView: NSView {
    var onRightClick: (() -> Void)?
    private var monitor: Any?

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        removeMonitor()
        guard window != nil else { return }
        monitor = NSEvent.addLocalMonitorForEvents(matching: [.rightMouseDown]) { [weak self] event in
            guard let self, let win = self.window, event.window === win else {
                return event
            }
            let localPoint = self.convert(event.locationInWindow, from: nil)
            if self.bounds.contains(localPoint) && !self.isHiddenOrHasHiddenAncestor {
                self.onRightClick?()
                return nil
            }
            return event
        }
    }

    private func removeMonitor() {
        if let monitor {
            NSEvent.removeMonitor(monitor)
            self.monitor = nil
        }
    }

    deinit {
        removeMonitor()
    }

    override func hitTest(_ point: NSPoint) -> NSView? {
        nil
    }
}

/// Oink-style minimal overlapping dual-display brand mark.
struct OinkBrandLogo: View {
    var size: CGFloat = 18

    var body: some View {
        Canvas { context, canvasSize in
            let w = canvasSize.width
            let h = canvasSize.height
            let backRect = CGRect(x: w * 0.08, y: h * 0.16, width: w * 0.56, height: h * 0.44)
            let frontRect = CGRect(x: w * 0.42, y: h * 0.42, width: w * 0.50, height: h * 0.44)
            let backPath = Path(roundedRect: backRect, cornerRadius: 2.2)
            let frontPath = Path(roundedRect: frontRect, cornerRadius: 2.2)
            context.stroke(backPath, with: .color(StudioPalette.accent), lineWidth: 2.0)
            context.fill(frontPath, with: .color(StudioPalette.accent.opacity(0.24)))
            context.stroke(frontPath, with: .color(StudioPalette.accent), lineWidth: 2.0)
        }
        .frame(width: size, height: size)
        .accessibilityHidden(true)
    }
}

struct StudioBackground: View {
    var body: some View {
        StudioPalette.surface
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
                .fill(streaming ? StudioPalette.accentSoft : StudioPalette.well)
                .overlay(
                    RoundedRectangle(cornerRadius: 10, style: .continuous)
                        .stroke(streaming ? StudioPalette.accentBorder : StudioPalette.line, lineWidth: 1.0)
                )

            Canvas { context, canvasSize in
                let w = canvasSize.width
                let h = canvasSize.height

                let macRect = CGRect(x: w * 0.16, y: h * 0.24, width: w * 0.50, height: h * 0.38)
                let macPath = Path(roundedRect: macRect, cornerRadius: 2.5)
                context.stroke(macPath, with: .color(StudioPalette.text.opacity(0.75)), lineWidth: 1.25)

                var stand = Path()
                stand.move(to: CGPoint(x: macRect.midX, y: macRect.maxY))
                stand.addLine(to: CGPoint(x: macRect.midX, y: macRect.maxY + h * 0.09))
                stand.move(to: CGPoint(x: macRect.midX - w * 0.10, y: macRect.maxY + h * 0.09))
                stand.addLine(to: CGPoint(x: macRect.midX + w * 0.10, y: macRect.maxY + h * 0.09))
                context.stroke(stand, with: .color(StudioPalette.text3), lineWidth: 1.1)

                let padRect = CGRect(x: w * 0.44, y: h * 0.41, width: w * 0.40, height: h * 0.35)
                let padBg = Path(roundedRect: padRect, cornerRadius: 2.5)
                context.fill(padBg, with: .color(streaming ? StudioPalette.accentSoft : StudioPalette.card))
                context.stroke(
                    padBg,
                    with: .color((streaming || linked) ? StudioPalette.accent : StudioPalette.text.opacity(0.85)),
                    lineWidth: (streaming || linked) ? 1.4 : 1.15
                )

                let dotRect = CGRect(x: padRect.maxX - 5.2, y: padRect.minY + 2.8, width: 2.8, height: 2.8)
                let dotColor = streaming ? StudioPalette.accent : (linked ? StudioPalette.success : StudioPalette.text3.opacity(0.6))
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
        HStack(spacing: 5.5) {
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
        .padding(.horizontal, 9)
        .padding(.vertical, 3.5)
        .background(Capsule().fill(tone.background))
    }
}

struct StudioSectionHeader: View {
    let title: String
    var detail: String? = nil

    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: 8) {
            Text(title)
                .font(.system(size: 14, weight: .semibold))
                .foregroundStyle(StudioPalette.text)

            if let detail, !detail.isEmpty {
                Text(detail)
                    .font(.system(size: 11.5))
                    .foregroundStyle(StudioPalette.text3)
            }

            Spacer(minLength: 0)
        }
    }
}

struct StudioHairlineToggle: View {
    @Environment(\.accessibilityReduceMotion) private var systemReduceMotion
    @ObservedObject private var theme = OinkThemeStore.shared
    let isOn: Bool
    let action: () -> Void

    private var reduceMotion: Bool { systemReduceMotion || theme.reduceMotion }

    var body: some View {
        Button(action: action) {
            ZStack(alignment: isOn ? .trailing : .leading) {
                Capsule()
                    .fill(isOn ? theme.accentColor : StudioPalette.fill)
                    .frame(width: 40, height: 24)

                Circle()
                    .fill(Color.white)
                    .frame(width: 18, height: 18)
                    .padding(3)
            }
            .animation(reduceMotion ? .easeOut(duration: 0.12) : .spring(duration: 0.22, bounce: 0.08), value: isOn)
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
            RoundedRectangle(cornerRadius: 11, style: .continuous)
                .fill(StudioPalette.well)
        )
    }
}

struct StudioSegmentOption: View {
    @Environment(\.accessibilityReduceMotion) private var systemReduceMotion
    @ObservedObject private var theme = OinkThemeStore.shared
    let title: String
    let active: Bool
    var expand: Bool = false
    let action: () -> Void

    private var reduceMotion: Bool { systemReduceMotion || theme.reduceMotion }

    var body: some View {
        Button(action: action) {
            Text(title)
                .font(.system(size: 12, weight: active ? .semibold : .medium))
                .foregroundStyle(active ? StudioPalette.text : StudioPalette.text2)
                .lineLimit(1)
                .fixedSize(horizontal: !expand, vertical: false)
                .padding(.horizontal, expand ? 6 : 12)
                .padding(.vertical, 5)
                .frame(maxWidth: expand ? .infinity : nil)
                .background(
                    RoundedRectangle(cornerRadius: 8, style: .continuous)
                        .fill(active ? StudioPalette.card : Color.clear)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: 8, style: .continuous)
                        .stroke(active ? StudioPalette.line : Color.clear, lineWidth: 1.0)
                )
                .contentShape(Rectangle())
        }
        .buttonStyle(StudioPressScaleStyle(reduceMotion: reduceMotion))
    }
}

struct StudioPressScaleStyle: ButtonStyle {
    let reduceMotion: Bool

    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .scaleEffect(configuration.isPressed && !reduceMotion ? 0.97 : 1.0)
            .animation(.easeOut(duration: 0.12), value: configuration.isPressed)
    }
}

private struct StudioPrimaryButtonBody: View {
    @Environment(\.accessibilityReduceMotion) private var systemReduceMotion
    @ObservedObject private var theme = OinkThemeStore.shared
    let configuration: ButtonStyle.Configuration

    private var reduceMotion: Bool { systemReduceMotion || theme.reduceMotion }

    var body: some View {
        configuration.label
            .font(.system(size: 12, weight: .semibold))
            .foregroundStyle(StudioPalette.onInv)
            .padding(.horizontal, 13)
            .padding(.vertical, 6.5)
            .background(
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .fill(configuration.isPressed ? StudioPalette.inv.opacity(0.86) : StudioPalette.inv)
            )
            .scaleEffect(configuration.isPressed && !reduceMotion ? 0.97 : 1.0)
            .animation(.easeOut(duration: 0.12), value: configuration.isPressed)
            .contentShape(Rectangle())
    }
}

struct StudioPrimaryButtonStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        StudioPrimaryButtonBody(configuration: configuration)
    }
}

private struct StudioSecondaryButtonBody: View {
    @Environment(\.accessibilityReduceMotion) private var systemReduceMotion
    @ObservedObject private var theme = OinkThemeStore.shared
    let configuration: ButtonStyle.Configuration

    private var reduceMotion: Bool { systemReduceMotion || theme.reduceMotion }

    var body: some View {
        configuration.label
            .font(.system(size: 12, weight: .medium))
            .foregroundStyle(StudioPalette.text)
            .padding(.horizontal, 12)
            .padding(.vertical, 6)
            .background(
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .fill(configuration.isPressed ? StudioPalette.hover : StudioPalette.card)
            )
            .overlay(
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .stroke(StudioPalette.line2, lineWidth: 1.0)
            )
            .scaleEffect(configuration.isPressed && !reduceMotion ? 0.97 : 1.0)
            .animation(.easeOut(duration: 0.12), value: configuration.isPressed)
            .contentShape(Rectangle())
    }
}

struct StudioSecondaryButtonStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        StudioSecondaryButtonBody(configuration: configuration)
    }
}

private struct StudioFlatActionBody: View {
    @Environment(\.accessibilityReduceMotion) private var systemReduceMotion
    @ObservedObject private var theme = OinkThemeStore.shared
    let configuration: ButtonStyle.Configuration

    private var reduceMotion: Bool { systemReduceMotion || theme.reduceMotion }

    var body: some View {
        configuration.label
            .padding(.horizontal, 8)
            .padding(.vertical, 5)
            .background(
                RoundedRectangle(cornerRadius: 8, style: .continuous)
                    .fill(configuration.isPressed ? StudioPalette.hover : Color.clear)
            )
            .scaleEffect(configuration.isPressed && !reduceMotion ? 0.97 : 1.0)
            .animation(.easeOut(duration: 0.12), value: configuration.isPressed)
            .contentShape(Rectangle())
    }
}

struct StudioFlatActionStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        StudioFlatActionBody(configuration: configuration)
    }
}

/// Three-bar signal strength indicator for Oink device rows.
struct OinkSignalBars: View {
    let quality: Int // 0...3
    var activeColor: Color = StudioPalette.success

    var body: some View {
        HStack(alignment: .bottom, spacing: 1.5) {
            ForEach(0..<3, id: \.self) { index in
                let heights: [CGFloat] = [4.0, 7.0, 10.5]
                RoundedRectangle(cornerRadius: 1.0, style: .continuous)
                    .fill(index < quality ? activeColor : StudioPalette.text3.opacity(0.32))
                    .frame(width: 2.5, height: heights[index])
            }
        }
        .frame(height: 11, alignment: .bottom)
        .accessibilityHidden(true)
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
            return StudioPalette.text3.opacity(0.68)
        }
        switch platform {
        case .macos:
            return StudioPalette.text
        case .windows:
            return Color(red: 0.0, green: 0.471, blue: 0.831) // #0078D4
        case .harmonyos:
            return Color(red: 0.812, green: 0.039, blue: 0.173)
        case .android:
            return active ? StudioPalette.success : StudioPalette.text
        case .unknown:
            return active ? StudioPalette.accent : StudioPalette.text2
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
                Canvas { context, canvasSize in
                    let w = canvasSize.width
                    let h = canvasSize.height
                    func pt(_ nx: CGFloat, _ ny: CGFloat, mirror: Bool) -> CGPoint {
                        CGPoint(x: (mirror ? (1.0 - nx) : nx) * w, y: ny * h)
                    }
                    for mirror in [false, true] {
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
                    context.fill(Path(ellipseIn: leftEye), with: .color(StudioPalette.card))
                    context.fill(Path(ellipseIn: rightEye), with: .color(StudioPalette.card))
                }
            case .unknown:
                Image(systemName: "ipad.landscape")
                    .font(.system(size: size * 0.80, weight: .medium))
                    .foregroundStyle(tintColor)
            }
        }
        .frame(width: size + 2, height: size + 2, alignment: .center)
    }
}
