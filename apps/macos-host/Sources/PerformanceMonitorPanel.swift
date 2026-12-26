import AppKit
import Foundation
import SwiftUI

struct PerformanceMonitorSamplePayload {
    let sample: PerformanceSample
    let deviceName: String
    let activeLinkID: UInt64?
    let availableDevices: [(linkID: UInt64, name: String)]
}

final class PerformanceMonitorModel: ObservableObject {
    static let miniModeKey = "oink.perfMonitor.miniMode"
    static let pinnedKey = "oink.perfMonitor.pinned"
    static let detailsExpandedKey = "oink.perfMonitor.detailsExpanded"

    @Published var ringBuffer = PerformanceSampleRingBuffer(capacity: 60)
    @Published var deviceName: String = "未连接设备"
    @Published var availableDevices: [(linkID: UInt64, name: String)] = []
    @Published var activeLinkID: UInt64? = nil
    @Published var isVisible: Bool = false
    @Published var isMiniMode: Bool {
        didSet { UserDefaults.standard.set(isMiniMode, forKey: Self.miniModeKey) }
    }
    @Published var isPinned: Bool {
        didSet { UserDefaults.standard.set(isPinned, forKey: Self.pinnedKey) }
    }
    @Published var isDetailsExpanded: Bool {
        didSet { UserDefaults.standard.set(isDetailsExpanded, forKey: Self.detailsExpandedKey) }
    }

    init() {
        self.isMiniMode = UserDefaults.standard.bool(forKey: Self.miniModeKey)
        if UserDefaults.standard.object(forKey: Self.pinnedKey) != nil {
            self.isPinned = UserDefaults.standard.bool(forKey: Self.pinnedKey)
        } else {
            self.isPinned = true
        }
        self.isDetailsExpanded = UserDefaults.standard.bool(forKey: Self.detailsExpandedKey)
    }

    func record(_ payload: PerformanceMonitorSamplePayload) {
        self.deviceName = payload.deviceName
        self.availableDevices = payload.availableDevices
        self.activeLinkID = payload.activeLinkID
        self.ringBuffer.append(payload.sample)
    }

    var stability: PerformanceStabilityLevel {
        ringBuffer.stabilityLevel
    }

    var latest: PerformanceSample? {
        ringBuffer.latest
    }

    var multiDeviceIndexLabel: String? {
        guard availableDevices.count > 1 else { return nil }
        if let activeLinkID,
           let idx = availableDevices.firstIndex(where: { $0.linkID == activeLinkID }) {
            return "\(idx + 1)/\(availableDevices.count)"
        }
        return "1/\(availableDevices.count)"
    }
}

private final class MonitorInteractiveHitState {
    var topLeftRects: [String: CGRect] = [:]
}

private struct MonitorInteractiveRectsKey: PreferenceKey {
    static var defaultValue: [String: CGRect] = [:]

    static func reduce(value: inout [String: CGRect], nextValue: () -> [String: CGRect]) {
        value.merge(nextValue(), uniquingKeysWith: { _, new in new })
    }
}

private extension View {
    func monitorInteractiveHitArea(_ id: String) -> some View {
        background(
            GeometryReader { proxy in
                Color.clear.preference(
                    key: MonitorInteractiveRectsKey.self,
                    value: [id: proxy.frame(in: .named("monitorPanelRoot"))]
                )
            }
        )
    }
}

private final class BorderlessMonitorPanel: NSPanel {
    let hitState = MonitorInteractiveHitState()
    var onDragFinished: (() -> Void)?

    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { false }

    override func sendEvent(_ event: NSEvent) {
        if event.type == .leftMouseDown,
           let contentView = self.contentView {
            let locationInContent = contentView.convert(event.locationInWindow, from: nil)
            let excluded = PerformanceMonitorDragPolicy.interactiveRectsBottomLeft(
                fromTopLeftRects: hitState.topLeftRects,
                containerHeight: contentView.bounds.height
            )
            if PerformanceMonitorDragPolicy.shouldStartWindowDrag(
                locationInContent: locationInContent,
                contentBounds: contentView.bounds,
                interactiveRectsBottomLeft: excluded
            ) {
                self.performDrag(with: event)
                self.onDragFinished?()
                return
            }
        }
        super.sendEvent(event)
    }
}

final class PerformanceMonitorPanelController: NSObject, NSWindowDelegate {
    static let hasOriginKey = "oink.perfMonitor.hasOrigin"
    static let originXKey = "oink.perfMonitor.originX"
    static let originYKey = "oink.perfMonitor.originY"

    let model = PerformanceMonitorModel()
    private var panel: NSPanel?
    private var sampleTimer: Timer?
    private var screenObserver: NSObjectProtocol?
    private var preferredLinkID: UInt64?
    private var suppressingMoveSave = false
    private let sampleProvider: (UInt64?) -> PerformanceMonitorSamplePayload
    var onVisibilityChange: ((Bool) -> Void)?

    convenience init(sampleProvider: @escaping () -> (PerformanceSample, String)) {
        self.init { _ in
            let (sample, name) = sampleProvider()
            return PerformanceMonitorSamplePayload(
                sample: sample,
                deviceName: name,
                activeLinkID: nil,
                availableDevices: []
            )
        }
    }

    init(sampleProvider: @escaping (UInt64?) -> PerformanceMonitorSamplePayload) {
        self.sampleProvider = sampleProvider
        super.init()
        self.screenObserver = NotificationCenter.default.addObserver(
            forName: NSApplication.didChangeScreenParametersNotification,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            self?.clampPanelToVisibleScreens()
        }
    }

    deinit {
        if let screenObserver {
            NotificationCenter.default.removeObserver(screenObserver)
        }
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
        clampPanelToVisibleScreens()
        sampleNow()
        startSampling()
        panel.orderFrontRegardless()
        model.isVisible = true
        onVisibilityChange?(true)
    }

    func hide() {
        stopSampling()
        saveCurrentOrigin()
        panel?.orderOut(nil)
        model.isVisible = false
        onVisibilityChange?(false)
    }

    func shutdown() {
        stopSampling()
        saveCurrentOrigin()
        if let screenObserver {
            NotificationCenter.default.removeObserver(screenObserver)
            self.screenObserver = nil
        }
        panel?.close()
        panel = nil
        model.isVisible = false
    }

    func setMiniMode(_ mini: Bool) {
        guard model.isMiniMode != mini else { return }
        model.isMiniMode = mini
        applyPanelLevelAndSize(animated: !OinkThemeStore.shared.reduceMotion)
    }

    func setDetailsExpanded(_ expanded: Bool) {
        guard model.isDetailsExpanded != expanded else { return }
        model.isDetailsExpanded = expanded
        if !model.isMiniMode {
            applyPanelLevelAndSize(animated: !OinkThemeStore.shared.reduceMotion)
        }
    }

    func setPinned(_ pinned: Bool) {
        model.isPinned = pinned
        panel?.level = pinned ? .floating : .normal
    }

    func cycleTargetDevice() {
        let ids = model.availableDevices.map(\.linkID)
        guard ids.count > 1,
              let nextID = PerformanceMonitorMetrics.nextTargetLinkID(
                  availableLinkIDs: ids,
                  currentLinkID: preferredLinkID ?? model.activeLinkID
              ) else {
            return
        }
        preferredLinkID = nextID
        sampleNow()
    }

    private var currentTargetSize: NSSize {
        PerformanceMonitorMetrics.panelSize(
            isMini: model.isMiniMode,
            detailsExpanded: model.isDetailsExpanded
        )
    }

    private var visibleScreenFrames: [NSRect] {
        NSScreen.screens.map(\.visibleFrame)
    }

    private func ensurePanel() {
        guard panel == nil else { return }
        let size = currentTargetSize
        let origin = initialOrigin(for: size)
        let panel = BorderlessMonitorPanel(
            contentRect: NSRect(origin: origin, size: size),
            styleMask: [.borderless, .nonactivatingPanel],
            backing: .buffered,
            defer: false
        )
        panel.isOpaque = false
        panel.backgroundColor = .clear
        panel.hasShadow = true
        panel.isMovableByWindowBackground = false
        panel.hidesOnDeactivate = false
        panel.isReleasedWhenClosed = false
        panel.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary]
        panel.level = model.isPinned ? .floating : .normal
        panel.delegate = self
        panel.onDragFinished = { [weak self] in
            self?.clampPanelToVisibleScreens()
            self?.saveCurrentOrigin()
        }

        let rootView = PerformanceMonitorPanelView(
            model: model,
            theme: OinkThemeStore.shared,
            onToggleMini: { [weak self] in
                guard let self else { return }
                self.setMiniMode(!self.model.isMiniMode)
            },
            onToggleDetails: { [weak self] in
                guard let self else { return }
                self.setDetailsExpanded(!self.model.isDetailsExpanded)
            },
            onTogglePin: { [weak self] in
                guard let self else { return }
                self.setPinned(!self.model.isPinned)
            },
            onCycleDevice: { [weak self] in
                self?.cycleTargetDevice()
            },
            onClose: { [weak self] in
                self?.hide()
            },
            onInteractiveRectsChanged: { [weak panel] rects in
                panel?.hitState.topLeftRects = rects
            }
        )
        let hosting = NSHostingView(rootView: rootView)
        hosting.wantsLayer = true
        hosting.layer?.backgroundColor = NSColor.clear.cgColor
        panel.contentView = hosting
        hosting.layoutSubtreeIfNeeded()
        self.panel = panel
    }

    private func initialOrigin(for size: NSSize) -> NSPoint {
        let frames = visibleScreenFrames
        let rawOrigin: NSPoint
        if UserDefaults.standard.bool(forKey: Self.hasOriginKey) {
            rawOrigin = NSPoint(
                x: UserDefaults.standard.double(forKey: Self.originXKey),
                y: UserDefaults.standard.double(forKey: Self.originYKey)
            )
        } else if let screen = NSScreen.main ?? NSScreen.screens.first {
            let visible = screen.visibleFrame
            rawOrigin = NSPoint(
                x: visible.maxX - size.width - 20,
                y: visible.maxY - size.height - 24
            )
        } else {
            rawOrigin = NSPoint(x: 800, y: 120)
        }
        return PerformanceMonitorMetrics.clampedOrigin(
            origin: rawOrigin,
            size: size,
            visibleFrames: frames
        )
    }

    private func saveCurrentOrigin() {
        guard let panel else { return }
        UserDefaults.standard.set(true, forKey: Self.hasOriginKey)
        UserDefaults.standard.set(Double(panel.frame.origin.x), forKey: Self.originXKey)
        UserDefaults.standard.set(Double(panel.frame.origin.y), forKey: Self.originYKey)
    }

    private func clampPanelToVisibleScreens() {
        guard let panel else { return }
        let clamped = PerformanceMonitorMetrics.clampedOrigin(
            origin: panel.frame.origin,
            size: panel.frame.size,
            visibleFrames: visibleScreenFrames
        )
        if clamped != panel.frame.origin {
            suppressingMoveSave = true
            panel.setFrameOrigin(clamped)
            suppressingMoveSave = false
            saveCurrentOrigin()
        }
    }

    private func applyPanelLevelAndSize(animated: Bool) {
        guard let panel else { return }
        panel.level = model.isPinned ? .floating : .normal
        let targetFrame = PerformanceMonitorMetrics.resizedFrameAnchoringTopRight(
            currentFrame: panel.frame,
            targetSize: currentTargetSize,
            visibleFrames: visibleScreenFrames
        )
        suppressingMoveSave = true
        panel.setFrame(targetFrame, display: true, animate: animated)
        suppressingMoveSave = false
        saveCurrentOrigin()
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
        let payload = sampleProvider(preferredLinkID)
        preferredLinkID = payload.activeLinkID
        model.record(payload)
    }

    func windowDidMove(_ notification: Notification) {
        guard !suppressingMoveSave, panel?.isVisible == true else { return }
        saveCurrentOrigin()
    }

    func windowWillClose(_ notification: Notification) {
        stopSampling()
        saveCurrentOrigin()
        model.isVisible = false
        onVisibilityChange?(false)
    }
}

private struct PerformanceMonitorPanelView: View {
    @ObservedObject var model: PerformanceMonitorModel
    @ObservedObject var theme: OinkThemeStore
    let onToggleMini: () -> Void
    let onToggleDetails: () -> Void
    let onTogglePin: () -> Void
    let onCycleDevice: () -> Void
    let onClose: () -> Void
    let onInteractiveRectsChanged: ([String: CGRect]) -> Void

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
        .coordinateSpace(name: "monitorPanelRoot")
        .onPreferenceChange(MonitorInteractiveRectsKey.self) { rects in
            onInteractiveRectsChanged(rects)
        }
        .preferredColorScheme(theme.appearanceMode.preferredColorScheme)
    }

    private var miniContent: some View {
        let sample = model.latest
        let connected = sample?.connected ?? false
        let isLan = connected && (sample?.transportLabel.uppercased().contains("LAN") == true)
        let hasFallback = connected && !(sample?.fallbackReason.isEmpty ?? true) && sample?.fallbackReason != "none"
        let hasWarning = connected && (
            hasFallback ||
            (sample?.hasActiveAnomaly == true) ||
            ((sample?.backlogDropDelta ?? 0) > 0) ||
            ((sample?.backpressureDelta ?? 0) > 0) ||
            ((sample?.idrRejectWindow ?? 0) > 0) ||
            ((sample?.unrecoverableWindow ?? 0) > 0)
        )
        let fpsText = "\(Int((sample?.fps ?? 0).rounded())) FPS"
        let rttText: String = {
            guard connected, let sample else { return "--" }
            if isLan && sample.rttMs > 0.05 {
                return String(format: "%.1fms", sample.rttMs)
            }
            return "--"
        }()
        let channelText = connected ? (isLan ? "LAN" : "USB") : "离线"
        let flagText = hasFallback ? " · 回退" : (hasWarning ? " · !" : "")
        let displayText = connected ? "\(fpsText) · \(rttText) · \(channelText)\(flagText)" : "离线 · 待连接"

        return HStack(spacing: 4) {
            Circle()
                .fill(hasWarning ? StudioPalette.warning : stabilityColor)
                .frame(width: 7, height: 7)

            Text(displayText)
                .font(.system(size: 10.5, weight: .semibold, design: .monospaced))
                .monospacedDigit()
                .foregroundStyle(hasWarning ? StudioPalette.warning : StudioPalette.text)
                .lineLimit(1)
                .minimumScaleFactor(0.85)
                .truncationMode(.tail)

            Spacer(minLength: 2)

            Button(action: onToggleMini) {
                Image(systemName: "arrow.up.left.and.arrow.down.right")
                    .font(.system(size: 10, weight: .semibold))
                    .foregroundStyle(StudioPalette.text2)
                    .frame(width: 18, height: 18)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .monitorInteractiveHitArea("mini.expand")
            .help("展开性能监测窗")

            Button(action: onClose) {
                Image(systemName: "xmark")
                    .font(.system(size: 10, weight: .semibold))
                    .foregroundStyle(StudioPalette.text2)
                    .frame(width: 18, height: 18)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .monitorInteractiveHitArea("mini.close")
            .help("关闭监测窗")
        }
        .padding(.horizontal, 10)
        .frame(
            width: PerformanceMonitorMetrics.miniSize.width,
            height: PerformanceMonitorMetrics.miniSize.height
        )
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
        let isLanSample = connected && (sample?.transportLabel.uppercased().contains("LAN") == true)
        let rttLabel = PerformanceMonitorMetrics.formatRttTile(
            connected: connected,
            isLan: isLanSample,
            rttMs: sample?.rttMs ?? 0
        )
        let bitrateLabel = connected ? String(format: "%.1f M", sample?.bitrateMbps ?? 0) : "--"
        let bitrateSub: String = {
            if isLanSample, let target = sample?.targetBitrateKbps, target > 0 {
                return String(format: "ABR %.1fM", Double(target) / 1000.0)
            }
            return "实时码率"
        }()
        let channelLabel: String = {
            guard connected, let sample else { return "未连接" }
            if !isLanSample { return "USB 有线" }
            return sample.transportLabel.uppercased().contains("UDP") ? "Wi-Fi UDP+FEC" : "Wi-Fi TCP"
        }()
        let hasFallback = connected && !(sample?.fallbackReason.isEmpty ?? true) && sample?.fallbackReason != "none"
        let hasWarning = connected && (
            hasFallback ||
            (sample?.hasActiveAnomaly == true) ||
            ((sample?.backlogDropDelta ?? 0) > 0) ||
            ((sample?.backpressureDelta ?? 0) > 0) ||
            ((sample?.idrRejectWindow ?? 0) > 0) ||
            ((sample?.unrecoverableWindow ?? 0) > 0)
        )
        let summaryText: String = {
            guard connected, let sample else { return "等待接入" }
            if hasFallback {
                return "回退: \(sample.fallbackReason)"
            }
            if hasWarning && !sample.anomalySummary.isEmpty && sample.anomalySummary != "链路无异常" {
                return sample.anomalySummary
            }
            if isLanSample {
                return String(format: "丢包 %.1f%% · FEC %llu", sample.lossPercent, sample.fecRecovered)
            }
            return "有线直连"
        }()
        let panelSize = PerformanceMonitorMetrics.panelSize(
            isMini: false,
            detailsExpanded: model.isDetailsExpanded
        )

        return VStack(spacing: 0) {
            // Header
            HStack(spacing: 6) {
                if let indexLabel = model.multiDeviceIndexLabel {
                    Button(action: onCycleDevice) {
                        HStack(spacing: 5) {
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
                            Text(indexLabel)
                                .font(.system(size: 9.5, design: .monospaced))
                                .foregroundStyle(StudioPalette.text3)
                            Image(systemName: "chevron.down")
                                .font(.system(size: 8.5, weight: .semibold))
                                .foregroundStyle(StudioPalette.text3)
                        }
                        .padding(.vertical, 3)
                        .padding(.horizontal, 4)
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .monitorInteractiveHitArea("expanded.device")
                    .help("点击切换监测设备")
                } else {
                    HStack(spacing: 5) {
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
                    }
                }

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
                .monitorInteractiveHitArea("expanded.pin")
                .help(model.isPinned ? "取消置顶" : "窗口置顶")

                Button(action: onToggleMini) {
                    Image(systemName: "arrow.down.right.and.arrow.up.left")
                        .font(.system(size: 10, weight: .medium))
                        .foregroundStyle(StudioPalette.text2)
                        .frame(width: 22, height: 22)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .monitorInteractiveHitArea("expanded.mini")
                .help("切换迷你浮条")

                Button(action: onClose) {
                    Image(systemName: "xmark")
                        .font(.system(size: 10, weight: .semibold))
                        .foregroundStyle(StudioPalette.text2)
                        .frame(width: 22, height: 22)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .monitorInteractiveHitArea("expanded.close")
                .help("关闭监测窗")
            }
            .padding(.horizontal, 11)
            .frame(height: 35)

            Rectangle()
                .fill(StudioPalette.line)
                .frame(height: 1.0)

            // Metric tiles
            HStack(spacing: 8) {
                metricTile(
                    value: connected ? "\(fpsVal)" : "--",
                    label: "FPS",
                    valueColor: connected ? theme.accentDeepColor : StudioPalette.text3
                )
                metricTile(
                    value: rttLabel,
                    label: "RTT 延迟",
                    valueColor: connected ? StudioPalette.text : StudioPalette.text3
                )
                metricTile(
                    value: bitrateLabel,
                    label: bitrateSub,
                    valueColor: connected ? StudioPalette.successText : StudioPalette.text3
                )
            }
            .padding(.horizontal, 12)
            .padding(.top, 10)
            .padding(.bottom, 8)

            // 60s rolling FPS sparkline + summary footer
            VStack(spacing: 5) {
                FpsSparklineView(
                    values: model.ringBuffer.fpsHistory,
                    targetRefreshHz: sample?.targetRefreshHz ?? 0,
                    accentColor: theme.accentColor
                )
                .frame(height: 92)

                HStack(spacing: 4) {
                    Text(channelLabel)
                        .font(.system(size: 9.5, weight: .medium, design: .monospaced))
                        .foregroundStyle(StudioPalette.text2)
                        .lineLimit(1)

                    Spacer(minLength: 4)

                    Text(summaryText)
                        .font(.system(size: 9.5, design: .monospaced))
                        .monospacedDigit()
                        .foregroundStyle(hasWarning ? StudioPalette.warning : StudioPalette.text3)
                        .lineLimit(1)
                        .truncationMode(.tail)

                    Button(action: onToggleDetails) {
                        HStack(spacing: 2) {
                            Text(model.isDetailsExpanded ? "收起" : "详情")
                                .font(.system(size: 9.5, weight: .medium))
                            Image(systemName: model.isDetailsExpanded ? "chevron.up" : "chevron.down")
                                .font(.system(size: 8, weight: .semibold))
                        }
                        .foregroundStyle(StudioPalette.text2)
                        .padding(.horizontal, 4)
                        .padding(.vertical, 2)
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .monitorInteractiveHitArea("expanded.details")
                    .help(model.isDetailsExpanded ? "收起全链路详情" : "展开全链路详情")
                }
            }
            .padding(.horizontal, 9)
            .padding(.vertical, 7)
            .background(
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .fill(StudioPalette.well)
            )
            .padding(.horizontal, 12)
            .padding(.bottom, model.isDetailsExpanded ? 8 : 12)

            if model.isDetailsExpanded {
                detailsSection(sample: sample, connected: connected)
                    .padding(.horizontal, 12)
                    .padding(.bottom, 12)
            }
        }
        .frame(width: panelSize.width, height: panelSize.height, alignment: .top)
        .background(
            RoundedRectangle(cornerRadius: 16, style: .continuous)
                .fill(StudioPalette.pop)
        )
        .overlay(
            RoundedRectangle(cornerRadius: 16, style: .continuous)
                .stroke(StudioPalette.line2, lineWidth: 1.0)
        )
    }

    private func detailsSection(sample: PerformanceSample?, connected: Bool) -> some View {
        let pipeText: String = {
            guard connected, let sample else { return "--" }
            return PerformanceMonitorMetrics.formatPipelineDetail(
                captureFps: sample.captureFps,
                encodeFps: sample.encodeFps,
                sendFps: sample.fps,
                idleFps: sample.idleFps,
                encodeAvgMs: sample.encodeAvgMs
            )
        }()
        let specText = (connected && !(sample?.specSummary.isEmpty ?? true)) ? (sample?.specSummary ?? "--") : "--"
        let anomalyText: String = {
            guard connected, let sample else { return "等待设备接入" }
            return sample.anomalySummary.isEmpty ? "链路无异常" : sample.anomalySummary
        }()
        let anomalyWarn = connected && anomalyText != "链路无异常"

        return VStack(spacing: 0) {
            detailRow(label: "全链路", value: pipeText, valueColor: StudioPalette.text)
            Rectangle().fill(StudioPalette.line).frame(height: 1).padding(.horizontal, 8)
            detailRow(label: "规格", value: specText, valueColor: StudioPalette.text2)
            Rectangle().fill(StudioPalette.line).frame(height: 1).padding(.horizontal, 8)
            detailRow(label: "异常", value: anomalyText, valueColor: anomalyWarn ? StudioPalette.warning : StudioPalette.successText)
        }
        .padding(.vertical, 3)
        .background(
            RoundedRectangle(cornerRadius: 10, style: .continuous)
                .fill(StudioPalette.well)
        )
    }

    private func detailRow(label: String, value: String, valueColor: Color) -> some View {
        HStack(spacing: 6) {
            Text(label)
                .font(.system(size: 9.5, weight: .medium))
                .foregroundStyle(StudioPalette.text3)
                .frame(width: 36, alignment: .leading)
            Text(value)
                .font(.system(size: 9.5, design: .monospaced))
                .monospacedDigit()
                .foregroundStyle(valueColor)
                .lineLimit(1)
                .truncationMode(.tail)
                .frame(maxWidth: .infinity, alignment: .trailing)
        }
        .padding(.horizontal, 9)
        .frame(height: 22)
    }

    private func metricTile(value: String, label: String, valueColor: Color) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(value)
                .font(.system(size: 15, weight: .bold, design: .monospaced))
                .monospacedDigit()
                .foregroundStyle(valueColor)
                .lineLimit(1)
                .minimumScaleFactor(0.75)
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
    let targetRefreshHz: Int
    let accentColor: Color

    var body: some View {
        Canvas { context, size in
            let w = size.width
            let h = size.height
            let axisWidth: CGFloat = 24
            let plotW = max(10, w - axisWidth)
            let topPad: CGFloat = 6
            let botPad: CGFloat = 6
            let plotH = max(10, h - topPad - botPad)
            guard plotW > 4, plotH > 4 else { return }

            let peak = values.max() ?? 0
            let maxVal = PerformanceMonitorMetrics.fpsScaleMax(
                peakFps: peak,
                targetRefreshHz: targetRefreshHz
            )
            let topTick = Int(maxVal.rounded())
            let midTick = topTick / 2
            let levels: [(frac: CGFloat, label: String, dashed: Bool)] = [
                (0.0, "\(topTick)", true),
                (0.5, "\(midTick)", true),
                (1.0, "0", false),
            ]
            for level in levels {
                let y = topPad + plotH * level.frac
                var grid = Path()
                grid.move(to: CGPoint(x: 0, y: y))
                grid.addLine(to: CGPoint(x: plotW, y: y))
                let style = level.dashed
                    ? StrokeStyle(lineWidth: 0.75, dash: [3, 3])
                    : StrokeStyle(lineWidth: 0.75)
                context.stroke(grid, with: .color(StudioPalette.line), style: style)

                let text = Text(level.label)
                    .font(.system(size: 8.5, design: .monospaced))
                    .foregroundColor(StudioPalette.text3)
                context.draw(
                    text,
                    at: CGPoint(x: w - 1, y: y),
                    anchor: .trailing
                )
            }

            guard !values.isEmpty else { return }
            let capacity = 60
            let stepX = plotW / CGFloat(max(1, capacity - 1))
            let startIdx = max(0, capacity - values.count)

            var line = Path()
            var area = Path()
            var firstPoint = CGPoint.zero
            var lastPoint = CGPoint.zero

            for (offset, val) in values.enumerated() {
                let x = CGFloat(startIdx + offset) * stepX
                let clamped = max(0, min(maxVal, val))
                let y = topPad + plotH - CGFloat(clamped / maxVal) * plotH
                let pt = CGPoint(x: x, y: y)
                if offset == 0 {
                    firstPoint = pt
                    line.move(to: pt)
                    area.move(to: CGPoint(x: pt.x, y: topPad + plotH))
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

            area.addLine(to: CGPoint(x: lastPoint.x, y: topPad + plotH))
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
