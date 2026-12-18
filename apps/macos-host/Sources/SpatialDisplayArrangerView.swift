import AppKit
import SwiftUI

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
