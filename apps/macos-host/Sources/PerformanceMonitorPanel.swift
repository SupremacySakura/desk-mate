import AppKit
import Foundation
import SwiftUI

final class PerformanceMonitorModel: ObservableObject {
    static let miniModeKey = "oink.perfMonitor.miniMode"
    static let pinnedKey = "oink.perfMonitor.pinned"

    @Published var ringBuffer = PerformanceSampleRingBuffer(capacity: 60)
    @Published var deviceName: String = "未连接设备"
    @Published var isVisible: Bool = false
    @Published var isMiniMode: Bool {
        didSet { UserDefaults.standard.set(isMiniMode, forKey: Self.miniModeKey) }
    }
    @Published var isPinned: Bool {
        didSet { UserDefaults.standard.set(isPinned, forKey: Self.pinnedKey) }
    }

    init() {
        self.isMiniMode = UserDefaults.standard.bool(forKey: Self.miniModeKey)
        if UserDefaults.standard.object(forKey: Self.pinnedKey) != nil {
            self.isPinned = UserDefaults.standard.bool(forKey: Self.pinnedKey)
        } else {
            self.isPinned = true
        }
    }

    func record(_ sample: PerformanceSample, deviceName: String) {
        self.deviceName = deviceName
        self.ringBuffer.append(sample)
    }

    var stability: PerformanceStabilityLevel {
        ringBuffer.stabilityLevel
    }

    var latest: PerformanceSample? {
        ringBuffer.latest
    }
}

private final class BorderlessMonitorPanel: NSPanel {
    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { false }
}

final class PerformanceMonitorPanelController: NSObject, NSWindowDelegate {
    static let expandedSize = NSSize(width: 300, height: 218)
    static let miniSize = NSSize(width: 220, height: 40)

    let model = PerformanceMonitorModel()
    private var panel: NSPanel?
    private var sampleTimer: Timer?
    private let sampleProvider: () -> (PerformanceSample, String)
    var onVisibilityChange: ((Bool) -> Void)?

    init(sampleProvider: @escaping () -> (PerformanceSample, String)) {
        self.sampleProvider = sampleProvider
        super.init()
    }

    var isVisible: Bool {
        panel?.isVisible ?? false
    }

    func toggle() {
        if isVisible {
            hide()
        } else {
            show()
        }
    }

    func show() {
        ensurePanel()
        guard let panel else { return }
        applyPanelLevelAndSize(animated: false)
        sampleNow()
        startSampling()
        panel.orderFrontRegardless()
        model.isVisible = true
        onVisibilityChange?(true)
    }

    func hide() {
        stopSampling()
        panel?.orderOut(nil)
        model.isVisible = false
        onVisibilityChange?(false)
    }

    func shutdown() {
        stopSampling()
        panel?.close()
        panel = nil
        model.isVisible = false
    }

    func setMiniMode(_ mini: Bool) {
        guard model.isMiniMode != mini else { return }
        model.isMiniMode = mini
        applyPanelLevelAndSize(animated: !OinkThemeStore.shared.reduceMotion)
    }

    func setPinned(_ pinned: Bool) {
        model.isPinned = pinned
        panel?.level = pinned ? .floating : .normal
    }

    private func ensurePanel() {
        guard panel == nil else { return }
        let size = model.isMiniMode ? Self.miniSize : Self.expandedSize
        let origin = defaultOrigin(for: size)
        let panel = BorderlessMonitorPanel(
            contentRect: NSRect(origin: origin, size: size),
            styleMask: [.borderless, .nonactivatingPanel],
            backing: .buffered,
            defer: false
        )
        panel.isOpaque = false
        panel.backgroundColor = .clear
        panel.hasShadow = true
        panel.isMovableByWindowBackground = true
        panel.hidesOnDeactivate = false
        panel.isReleasedWhenClosed = false
        panel.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary]
        panel.level = model.isPinned ? .floating : .normal
        panel.delegate = self

        let rootView = PerformanceMonitorPanelView(
            model: model,
            theme: OinkThemeStore.shared,
            onToggleMini: { [weak self] in
                guard let self else { return }
                self.setMiniMode(!self.model.isMiniMode)
            },
            onTogglePin: { [weak self] in
                guard let self else { return }
                self.setPinned(!self.model.isPinned)
            },
            onClose: { [weak self] in
                self?.hide()
            }
        )
        let hosting = NSHostingView(rootView: rootView)
        hosting.wantsLayer = true
        hosting.layer?.backgroundColor = NSColor.clear.cgColor
        panel.contentView = hosting
        self.panel = panel
    }

    private func defaultOrigin(for size: NSSize) -> NSPoint {
        if let screen = NSScreen.main ?? NSScreen.screens.first {
            let visible = screen.visibleFrame
            return NSPoint(
                x: visible.maxX - size.width - 20,
                y: visible.minY + 24
            )
        }
        return NSPoint(x: 800, y: 120)
    }

    private func applyPanelLevelAndSize(animated: Bool) {
        guard let panel else { return }
        panel.level = model.isPinned ? .floating : .normal
        let targetSize = model.isMiniMode ? Self.miniSize : Self.expandedSize
        var frame = panel.frame
        let topY = frame.maxY
        let rightX = frame.maxX
        frame.size = targetSize
        frame.origin.x = rightX - targetSize.width
        frame.origin.y = topY - targetSize.height
        panel.setFrame(frame, display: true, animate: animated)
    }

    private func startSampling() {
        guard sampleTimer == nil else { return }
        let timer = Timer(timeInterval: 1.0, repeats: true) { [weak self] _ in
            self?.sampleNow()
        }
        RunLoop.main.add(timer, forMode: .common)
        sampleTimer = timer
    }

    private func stopSampling() {
        sampleTimer?.invalidate()
        sampleTimer = nil
    }

    func sampleNow() {
        let (sample, deviceName) = sampleProvider()
        model.record(sample, deviceName: deviceName)
    }

    func windowWillClose(_ notification: Notification) {
        stopSampling()
        model.isVisible = false
        onVisibilityChange?(false)
    }
}

private struct PerformanceMonitorPanelView: View {
    @ObservedObject var model: PerformanceMonitorModel
    @ObservedObject var theme: OinkThemeStore
    let onToggleMini: () -> Void
    let onTogglePin: () -> Void
    let onClose: () -> Void

    private var stabilityColor: Color {
        switch model.stability {
        case .excellent: return StudioPalette.success
        case .good: return theme.accentColor
        case .fluctuating: return StudioPalette.warning
        case .offline: return StudioPalette.text3
        }
    }

    private var stabilityTextColor: Color {
        switch model.stability {
        case .excellent: return StudioPalette.successText
        case .good: return theme.accentDeepColor
        case .fluctuating: return StudioPalette.warning
        case .offline: return StudioPalette.text3
        }
    }

    var body: some View {
        Group {
            if model.isMiniMode {
                miniContent
            } else {
                expandedContent
            }
        }
        .preferredColorScheme(theme.appearanceMode.preferredColorScheme)
    }

    private var miniContent: some View {
        let sample = model.latest
        let fpsText = "\(Int((sample?.fps ?? 0).rounded())) FPS"
        let rttText: String = {
            guard let sample, sample.connected else { return "--" }
            if sample.transportLabel.uppercased().contains("USB") && sample.rttMs <= 0.05 {
                return "USB"
            }
            return String(format: "%.1f ms", sample.rttMs)
        }()
        let channelText = (sample?.connected == true) ? (sample?.transportLabel ?? "USB") : "离线"

        return HStack(spacing: 6) {
            Circle()
                .fill(stabilityColor)
                .frame(width: 7, height: 7)

            Text("\(fpsText) · \(rttText) · \(channelText)")
                .font(.system(size: 11, weight: .semibold, design: .monospaced))
                .monospacedDigit()
                .foregroundStyle(StudioPalette.text)
                .lineLimit(1)
                .truncationMode(.tail)

            Spacer(minLength: 2)

            Button(action: onToggleMini) {
                Image(systemName: "arrow.up.left.and.arrow.down.right")
                    .font(.system(size: 10, weight: .semibold))
                    .foregroundStyle(StudioPalette.text2)
                    .frame(width: 20, height: 20)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .help("展开性能监测窗")

            Button(action: onClose) {
                Image(systemName: "xmark")
                    .font(.system(size: 10, weight: .semibold))
                    .foregroundStyle(StudioPalette.text2)
                    .frame(width: 20, height: 20)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .help("关闭监测窗")
        }
        .padding(.horizontal, 11)
        .frame(width: 220, height: 40)
        .background(
            RoundedRectangle(cornerRadius: 14, style: .continuous)
                .fill(StudioPalette.pop)
        )
        .overlay(
            RoundedRectangle(cornerRadius: 14, style: .continuous)
                .stroke(StudioPalette.line2, lineWidth: 1.0)
        )
    }

    private var expandedContent: some View {
        let sample = model.latest
        let connected = sample?.connected ?? false
        let fpsVal = Int((sample?.fps ?? 0).rounded())
        let rttLabel: String = {
            guard connected, let sample else { return "--" }
            if sample.transportLabel.uppercased().contains("USB") && sample.rttMs <= 0.05 {
                return "USB"
            }
            return String(format: "%.1fms", sample.rttMs)
        }()
        let bitrateLabel = connected ? String(format: "%.1fM", sample?.bitrateMbps ?? 0) : "--"
        let channelLabel = connected ? (sample?.transportLabel ?? "USB") : "未连接"
        let isLanSample = connected && (sample?.transportLabel.uppercased().contains("LAN") == true)
        let fecText: String = {
            guard connected, let sample else { return "60s 采样" }
            if isLanSample {
                return String(format: "丢包 %.1f%% · FEC %llu", sample.lossPercent, sample.fecRecovered)
            }
            return "有线直连"
        }()
        let lanStatusLine: String? = {
            guard isLanSample, let sample else { return nil }
            var parts: [String] = []
            if sample.targetBitrateKbps > 0 {
                parts.append(String(format: "ABR %.1fM", Double(sample.targetBitrateKbps) / 1000.0))
            }
            if !sample.fallbackReason.isEmpty && sample.fallbackReason != "none" {
                parts.append("回退: \(sample.fallbackReason)")
            }
            return parts.isEmpty ? nil : parts.joined(separator: " · ")
        }()

        return VStack(spacing: 0) {
            // Header
            HStack(spacing: 6) {
                Circle()
                    .fill(stabilityColor)
                    .frame(width: 7, height: 7)

                Text(model.stability.rawValue)
                    .font(.system(size: 11.5, weight: .semibold))
                    .foregroundStyle(stabilityTextColor)

                Text("·")
                    .font(.system(size: 11))
                    .foregroundStyle(StudioPalette.text3)

                Text(model.deviceName)
                    .font(.system(size: 11.5, weight: .medium))
                    .foregroundStyle(StudioPalette.text)
                    .lineLimit(1)
                    .truncationMode(.tail)

                Spacer(minLength: 4)

                Button(action: onTogglePin) {
                    Image(systemName: model.isPinned ? "pin.fill" : "pin")
                        .font(.system(size: 10.5, weight: .medium))
                        .foregroundStyle(model.isPinned ? theme.accentDeepColor : StudioPalette.text3)
                        .frame(width: 22, height: 22)
                        .background(
                            RoundedRectangle(cornerRadius: 6, style: .continuous)
                                .fill(model.isPinned ? theme.accentSoftColor : Color.clear)
                        )
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .help(model.isPinned ? "取消置顶" : "窗口置顶")

                Button(action: onToggleMini) {
                    Image(systemName: "arrow.down.right.and.arrow.up.left")
                        .font(.system(size: 10, weight: .medium))
                        .foregroundStyle(StudioPalette.text2)
                        .frame(width: 22, height: 22)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .help("切换迷你浮条")

                Button(action: onClose) {
                    Image(systemName: "xmark")
                        .font(.system(size: 10, weight: .semibold))
                        .foregroundStyle(StudioPalette.text2)
                        .frame(width: 22, height: 22)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .help("关闭监测窗")
            }
            .padding(.horizontal, 11)
            .frame(height: 34)

            Rectangle()
                .fill(StudioPalette.line)
                .frame(height: 1.0)

            // Metric tiles
            HStack(spacing: 6) {
                metricTile(
                    value: connected ? "\(fpsVal)" : "--",
                    label: "FPS",
                    valueColor: connected ? theme.accentDeepColor : StudioPalette.text3
                )
                metricTile(
                    value: rttLabel,
                    label: "RTT 延迟",
                    valueColor: StudioPalette.text
                )
                metricTile(
                    value: bitrateLabel,
                    label: "实时码率",
                    valueColor: StudioPalette.successText
                )
            }
            .padding(.horizontal, 10)
            .padding(.top, 9)
            .padding(.bottom, 6)

            // 60s rolling FPS sparkline
            VStack(spacing: 4) {
                FpsSparklineView(
                    values: model.ringBuffer.fpsHistory,
                    accentColor: theme.accentColor
                )
                .frame(height: 52)

                HStack {
                    Text(channelLabel)
                        .font(.system(size: 10, weight: .medium, design: .monospaced))
                        .foregroundStyle(StudioPalette.text2)
                        .lineLimit(1)
                    Spacer(minLength: 4)
                    Text(fecText)
                        .font(.system(size: 10, design: .monospaced))
                        .monospacedDigit()
                        .foregroundStyle(StudioPalette.text3)
                        .lineLimit(1)
                }
                if let lanStatusLine {
                    HStack {
                        Text(lanStatusLine)
                            .font(.system(size: 9.5, design: .monospaced))
                            .monospacedDigit()
                            .foregroundStyle(StudioPalette.text3)
                            .lineLimit(1)
                            .truncationMode(.tail)
                        Spacer(minLength: 0)
                    }
                }
            }
            .padding(.horizontal, 9)
            .padding(.vertical, 7)
            .background(
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .fill(StudioPalette.well)
            )
            .padding(.horizontal, 10)
            .padding(.bottom, 10)
        }
        .frame(width: 300, height: 218)
        .background(
            RoundedRectangle(cornerRadius: 16, style: .continuous)
                .fill(StudioPalette.pop)
        )
        .overlay(
            RoundedRectangle(cornerRadius: 16, style: .continuous)
                .stroke(StudioPalette.line2, lineWidth: 1.0)
        )
    }

    private func metricTile(value: String, label: String, valueColor: Color) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(value)
                .font(.system(size: 15, weight: .bold, design: .monospaced))
                .monospacedDigit()
                .foregroundStyle(valueColor)
                .lineLimit(1)
                .minimumScaleFactor(0.8)
            Text(label)
                .font(.system(size: 9.5, weight: .medium))
                .foregroundStyle(StudioPalette.text3)
                .lineLimit(1)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(.horizontal, 9)
        .padding(.vertical, 7)
        .background(
            RoundedRectangle(cornerRadius: 10, style: .continuous)
                .fill(StudioPalette.well)
        )
    }
}

private struct FpsSparklineView: View {
    let values: [Double]
    let accentColor: Color

    var body: some View {
        Canvas { context, size in
            let w = size.width
            let h = size.height
            guard w > 4, h > 4 else { return }

            // Subtle baseline grid
            for frac in [0.25, 0.5, 0.75] {
                var grid = Path()
                let y = h * frac
                grid.move(to: CGPoint(x: 0, y: y))
                grid.addLine(to: CGPoint(x: w, y: y))
                context.stroke(grid, with: .color(StudioPalette.line), lineWidth: 0.75)
            }

            guard !values.isEmpty else { return }
            let maxVal = max(60.0, values.max() ?? 60.0)
            let capacity = 60
            let stepX = w / CGFloat(max(1, capacity - 1))
            let startIdx = max(0, capacity - values.count)

            var line = Path()
            var area = Path()
            var firstPoint = CGPoint.zero
            var lastPoint = CGPoint.zero

            for (offset, val) in values.enumerated() {
                let x = CGFloat(startIdx + offset) * stepX
                let clamped = max(0, min(maxVal, val))
                let y = h - CGFloat(clamped / maxVal) * (h - 6) - 3
                let pt = CGPoint(x: x, y: y)
                if offset == 0 {
                    firstPoint = pt
                    line.move(to: pt)
                    area.move(to: CGPoint(x: pt.x, y: h))
                    area.addLine(to: pt)
                } else {
                    line.addLine(to: pt)
                    area.addLine(to: pt)
                }
                lastPoint = pt
            }

            if values.count == 1 {
                let dot = CGRect(x: firstPoint.x - 2.5, y: firstPoint.y - 2.5, width: 5, height: 5)
                context.fill(Path(ellipseIn: dot), with: .color(accentColor))
                return
            }

            area.addLine(to: CGPoint(x: lastPoint.x, y: h))
            area.closeSubpath()
            context.fill(area, with: .color(accentColor.opacity(0.16)))
            context.stroke(
                line,
                with: .color(accentColor),
                style: StrokeStyle(lineWidth: 1.8, lineCap: .round, lineJoin: .round)
            )
        }
    }
}
