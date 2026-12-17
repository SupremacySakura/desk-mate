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

private struct StudioPressScaleStyle: ButtonStyle {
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

/// 1:1 Oink interactive proportional multi-display topology well.
struct SpatialDisplayArrangerView: View {
    @Environment(\.accessibilityReduceMotion) private var systemReduceMotion
    @ObservedObject private var theme = OinkThemeStore.shared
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
    var onToggleMirror: (() -> Void)? = nil
    var onOpenAddDevice: (() -> Void)? = nil
    var onRightClickSession: ((UInt64) -> Void)? = nil
    var onApplyLayout: ([(displayID: UInt32, origin: CGPoint)]) -> Void = { _ in }
    var onRefreshDisplays: () -> Void = {}

    private var reduceMotion: Bool { systemReduceMotion || theme.reduceMotion }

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

    private var activeSessionForToolbar: ActiveDisplaySessionState? {
        if let lid = selectedLinkID, let match = sessions.first(where: { $0.linkID == lid }) {
            return match
        }
        return sessions.first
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

    var body: some View {
        ZStack {
            GeometryReader { geo in
                let items = renderedItems
                let viewportSource = (isDraggingAnything && !interaction.dragStartItems.isEmpty) ? interaction.dragStartItems : items
                let viewport = DisplayTopologySolver.computeViewport(
                    displays: viewportSource,
                    canvasSize: geo.size,
                    padding: 46.0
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

                    Canvas { context, _ in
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
                                with: .color(interaction.isSwapPreview ? StudioPalette.warning : theme.accentColor.opacity(0.85)),
                                style: StrokeStyle(lineWidth: 1.3, dash: [4, 4])
                            )
                        }
                    }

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
                            RoundedRectangle(cornerRadius: 16, style: .continuous)
                                .fill(theme.accentSoftColor.opacity(draggingGroup ? 0.45 : 0.22))
                                .overlay(
                                    RoundedRectangle(cornerRadius: 16, style: .continuous)
                                        .strokeBorder(
                                            theme.accentColor.opacity(draggingGroup ? 0.95 : 0.72),
                                            style: StrokeStyle(lineWidth: draggingGroup ? 1.8 : 1.4, dash: [5, 4])
                                        )
                                )
                                .contentShape(RoundedRectangle(cornerRadius: 16, style: .continuous))
                                .gesture(groupDragGesture)

                            HStack(spacing: 4) {
                                StudioGlyph(name: "drag", size: 11)
                                Text("拖动整组 · \(groupIDs.count) 屏")
                                    .font(.system(size: 9.5, weight: .medium))
                            }
                            .foregroundStyle(theme.accentDeepColor)
                            .padding(.horizontal, 8)
                            .padding(.vertical, 3)
                            .background(Capsule().fill(StudioPalette.card))
                            .overlay(Capsule().stroke(StudioPalette.line, lineWidth: 1.0))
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
                        let w = max(56.0, rect.width)
                        let h = max(40.0, rect.height)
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
                        .overlay {
                            if item.isDeskMateVirtual, let linkID = item.linkID, let onRightClickSession {
                                RightClickCaptureOverlay {
                                    selectDisplay(item)
                                    onRightClickSession(linkID)
                                }
                            }
                        }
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

            // Oink floating top-right white capsule toolbar (ok-float-bar)
            VStack {
                HStack {
                    Spacer(minLength: 0)
                    floatingToolbarCapsule
                }
                Spacer(minLength: 0)
                HStack {
                    floatingStageStatusPill
                    Spacer(minLength: 0)
                }
            }
            .padding(14)
        }
        .frame(maxWidth: .infinity)
        .frame(minHeight: expandVertically ? 280 : 212, maxHeight: expandVertically ? .infinity : 212)
        .background(StudioPalette.well)
        .clipShape(RoundedRectangle(cornerRadius: StudioPalette.stageRadius, style: .continuous))
    }

    private var floatingToolbarCapsule: some View {
        let isMirroring = (activeSessionForToolbar?.workMode == 3)
        let hasActiveSession = (activeSessionForToolbar != nil)

        return HStack(spacing: 2) {
            HStack(spacing: 4) {
                Text("macOS 主")
                    .font(.system(size: 12, weight: .semibold))
                    .foregroundStyle(theme.accentDeepColor)
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 5)
            .background(Capsule().fill(theme.accentSoftColor))

            if let onOpenAddDevice {
                Button {
                    onOpenAddDevice()
                } label: {
                    Image(systemName: "plus")
                        .font(.system(size: 12, weight: .medium))
                        .foregroundStyle(StudioPalette.text)
                        .frame(width: 26, height: 26)
                        .contentShape(Circle())
                }
                .buttonStyle(.plain)
                .help("添加设备")
            }

            Rectangle()
                .fill(StudioPalette.line2)
                .frame(width: 1, height: 14)
                .padding(.horizontal, 3)

            if let onToggleMirror, hasActiveSession {
                Button {
                    onToggleMirror()
                } label: {
                    Text(isMirroring ? "镜像中" : "扩展中")
                        .font(.system(size: 12, weight: isMirroring ? .semibold : .medium))
                        .foregroundStyle(isMirroring ? theme.accentDeepColor : StudioPalette.text)
                        .padding(.horizontal, 9)
                        .padding(.vertical, 5)
                        .background(
                            Capsule()
                                .fill(isMirroring ? theme.accentSoftColor : Color.clear)
                        )
                        .contentShape(Capsule())
                }
                .buttonStyle(.plain)
                .help(isMirroring ? "切换回扩展副屏" : "切换为镜像主屏")
            }

            Button {
                onRefreshDisplays()
            } label: {
                Image(systemName: "scope")
                    .font(.system(size: 12.5, weight: .medium))
                    .foregroundStyle(interaction.refreshHovered ? StudioPalette.text : StudioPalette.text2)
                    .frame(width: 28, height: 26)
                    .background(
                        Capsule()
                            .fill(interaction.refreshHovered ? StudioPalette.hover : Color.clear)
                    )
                    .contentShape(Capsule())
            }
            .buttonStyle(StudioPressScaleStyle(reduceMotion: reduceMotion))
            .onHover { hovering in
                interaction.refreshHovered = hovering
            }
            .help("刷新并居中显示器拓扑")
        }
        .padding(.horizontal, 6)
        .padding(.vertical, 4)
        .background(Capsule().fill(StudioPalette.card))
        .overlay(Capsule().stroke(StudioPalette.line, lineWidth: 1.0))
    }

    @ViewBuilder
    private var floatingStageStatusPill: some View {
        let isSpecialDrag = !interaction.draggedGroupIDs.isEmpty || interaction.isSwapPreview
        let isVirtualFocus = activeSelectedItem?.isDeskMateVirtual == true
        let dotColor: Color = (isSpecialDrag || isVirtualFocus) ? theme.accentColor : StudioPalette.text3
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
                    Text(sel.name)
                        .font(.system(size: 11.5, weight: .semibold))
                        .foregroundStyle(StudioPalette.text)
                        .lineLimit(1)

                    Text("·")
                        .font(.system(size: 11))
                        .foregroundStyle(StudioPalette.text3)

                    if !interaction.draggedGroupIDs.isEmpty {
                        Text("正在整体移动 \(interaction.draggedGroupIDs.count) 块屏幕")
                            .font(.system(size: 11, weight: .medium))
                            .foregroundStyle(theme.accentDeepColor)
                    } else if interaction.isSwapPreview {
                        Text("松手将交换两块屏幕顺序")
                            .font(.system(size: 11, weight: .medium))
                            .foregroundStyle(theme.accentDeepColor)
                    } else {
                        Text(sel.isGhostPreview ? specSummary : sel.resolutionLabel)
                            .font(.system(size: 11, design: .monospaced))
                            .monospacedDigit()
                            .foregroundStyle(StudioPalette.text2)
                            .lineLimit(1)
                    }
                } else {
                    Text("主屏\(position.shortLabel)")
                        .font(.system(size: 11.5, weight: .medium))
                        .foregroundStyle(StudioPalette.text)
                }
            }
            .allowsHitTesting(false)

            if showScaleControls, let session = selectedSession {
                Rectangle()
                    .fill(StudioPalette.line)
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
                                    .foregroundStyle(active ? StudioPalette.text : StudioPalette.text2)
                                    .padding(.horizontal, 7)
                                    .padding(.vertical, 3)
                                    .background(
                                        Capsule()
                                            .fill(active ? StudioPalette.card : Color.clear)
                                    )
                                    .contentShape(Capsule())
                            }
                            .buttonStyle(.plain)
                            .help("HiDPI 缩放：\(preset.label)")
                        }
                    }
                    .padding(2)
                    .background(Capsule().fill(StudioPalette.well))
                } else {
                    Text("非 HiDPI")
                        .font(.system(size: 10, weight: .medium))
                        .foregroundStyle(StudioPalette.text3)
                }
            }
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 5.5)
        .background(Capsule().fill(StudioPalette.card.opacity(0.95)))
        .overlay(Capsule().stroke(StudioPalette.line, lineWidth: 1.0))
    }

    private func tileGradient(for item: TopologyDisplayItem) -> LinearGradient {
        if item.isGhostPreview {
            return LinearGradient(
                colors: [StudioPalette.card.opacity(0.55), StudioPalette.wellHi.opacity(0.65)],
                startPoint: .topLeading,
                endPoint: .bottomTrailing
            )
        }
        if item.isDeskMateVirtual {
            let idx = abs(item.indexNumber) % 2
            if idx == 0 {
                return LinearGradient(
                    colors: [
                        Color(red: 0.231, green: 0.184, blue: 0.388), // #3B2F63
                        Color(red: 0.753, green: 0.361, blue: 0.494), // #C05C7E
                        Color(red: 0.953, green: 0.510, blue: 0.435)  // #F3826F
                    ],
                    startPoint: .topLeading,
                    endPoint: .bottomTrailing
                )
            } else {
                return LinearGradient(
                    colors: [
                        Color(red: 0.118, green: 0.227, blue: 0.373), // #1E3A5F
                        Color(red: 0.173, green: 0.369, blue: 0.541), // #2C5E8A
                        Color(red: 0.851, green: 0.467, blue: 0.341)  // #D97757
                    ],
                    startPoint: .topLeading,
                    endPoint: .bottomTrailing
                )
            }
        }
        if item.isPrimary {
            return LinearGradient(
                colors: [
                    Color(red: 0.118, green: 0.161, blue: 0.231), // #1E293B
                    Color(red: 0.200, green: 0.255, blue: 0.333), // #334155
                    Color(red: 0.059, green: 0.090, blue: 0.165)  // #0F172A
                ],
                startPoint: .topLeading,
                endPoint: .bottomTrailing
            )
        }
        return LinearGradient(
            colors: [
                Color(red: 0.090, green: 0.145, blue: 0.329), // #172554
                Color(red: 0.192, green: 0.180, blue: 0.506), // #312E81
                Color(red: 0.059, green: 0.090, blue: 0.165)  // #0F172A
            ],
            startPoint: .topLeading,
            endPoint: .bottomTrailing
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
        let showAccentRing = (item.isDeskMateVirtual && !item.isGhostPreview && (isFocused || isInSelectedGroup)) || isDragged

        ZStack {
            if item.isGhostPreview {
                RoundedRectangle(cornerRadius: StudioPalette.tileRadius, style: .continuous)
                    .fill(tileGradient(for: item))
                    .overlay(
                        RoundedRectangle(cornerRadius: StudioPalette.tileRadius, style: .continuous)
                            .strokeBorder(StudioPalette.line2, style: StrokeStyle(lineWidth: 1.2, dash: [4, 4]))
                    )
            } else {
                RoundedRectangle(cornerRadius: StudioPalette.tileRadius, style: .continuous)
                    .fill(tileGradient(for: item))
                    .overlay(
                        RadialGradient(
                            colors: [
                                (item.isDeskMateVirtual ? Color(red: 1.0, green: 0.843, blue: 0.667) : Color(red: 0.404, green: 0.910, blue: 0.976)).opacity(0.28),
                                Color.clear
                            ],
                            center: item.isDeskMateVirtual ? .topLeading : .topTrailing,
                            startRadius: 4,
                            endRadius: max(width, height) * 0.65
                        )
                        .clipShape(RoundedRectangle(cornerRadius: StudioPalette.tileRadius, style: .continuous))
                    )
                    .overlay(
                        RoundedRectangle(cornerRadius: StudioPalette.tileRadius, style: .continuous)
                            .stroke(showAccentRing ? theme.accentColor : Color.white.opacity(0.10), lineWidth: showAccentRing ? 2.5 : 1.0)
                    )
            }

            // Centered Oink white label card (ok-mon-label)
            if width >= 72 && height >= 44 {
                VStack(spacing: 1.5) {
                    Text(item.name)
                        .font(.system(size: 11, weight: .bold))
                        .foregroundStyle(Color(red: 0.106, green: 0.110, blue: 0.133)) // #1B1C22
                        .lineLimit(1)
                        .truncationMode(.tail)

                    let sub: String = {
                        if item.isGhostPreview { return "拖动设定方位" }
                        if item.pixelWidth > 0 && item.pixelHeight > 0 {
                            return "\(item.pixelWidth) × \(item.pixelHeight)"
                        }
                        if item.streaming && item.liveFps > 0 {
                            return "\(item.liveFps) FPS"
                        }
                        return "副屏"
                    }()
                    Text(sub)
                        .font(.system(size: 9.5, weight: .medium, design: .monospaced))
                        .monospacedDigit()
                        .foregroundStyle(Color(red: 0.373, green: 0.376, blue: 0.416)) // #5F606A
                        .lineLimit(1)
                }
                .padding(.horizontal, 12)
                .padding(.vertical, 5.5)
                .background(
                    RoundedRectangle(cornerRadius: 9, style: .continuous)
                        .fill(Color.white.opacity(item.isGhostPreview ? 0.82 : 0.93))
                        .shadow(color: Color.black.opacity(0.14), radius: 6, x: 0, y: 2)
                )
                .padding(.horizontal, 8)
            }
        }
        .frame(width: width, height: height)
        .scaleEffect(isDragged && !reduceMotion ? 1.018 : 1.0)
        .animation(.easeOut(duration: 0.14), value: isDragged)
        .contentShape(Rectangle())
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
