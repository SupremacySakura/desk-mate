import SwiftUI

// MARK: - Oink Segmented Device Context Menu (Right-Click Popover)

struct OinkDeviceContextMenuView: View {
    @ObservedObject var model: HostWindowModel
    @ObservedObject private var theme = OinkThemeStore.shared
    let menuKey: String
    let deviceID: String
    let deviceName: String
    let platform: ClientPlatformKind
    let allowed: Bool
    let manualConnectOnly: Bool
    let preferredPosition: DisplayPosition?
    let activeLinkID: UInt64?
    let activeSession: ActiveDisplaySessionState?
    let audioToTablet: Bool
    let physicalDisplays: [PhysicalDisplayChoice]
    let canReconnect: Bool
    let onSetLinkPosition: (UInt64, DisplayPosition) -> Void
    let onSetLinkScalePreset: (UInt64, DisplayScalePreset) -> Void
    let onSetLinkWorkMode: (UInt64, Int32) -> Void
    let onSetLinkMirrorSource: (UInt64, UInt32?) -> Void
    let onSetAudioToTablet: (String, Bool) -> Void
    let onTogglePerformanceMonitor: () -> Void
    let onDisconnectLink: (UInt64) -> Void
    let onReconnectDevice: (String) -> Void
    let onSetPreferredPosition: (String, DisplayPosition?) -> Void
    let onToggleManualConnectOnly: (String, Bool) -> Void
    let onToggleAllowed: (String, Bool) -> Void
    let onStartRename: (String) -> Void
    let onCopyDeviceID: (String) -> Void
    let onRemoveDevice: (String) -> Void

    private func closeMenu() {
        if model.openDeviceMenuKey == menuKey {
            model.openDeviceMenuKey = nil
        }
        model.hoveredDropdownRowID = nil
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            // Header
            HStack(spacing: 8) {
                PlatformGlyph(platform: platform, active: activeLinkID != nil, dimmed: activeLinkID == nil, size: 17)
                Text(deviceName)
                    .font(.system(size: 12.5, weight: .semibold))
                    .foregroundStyle(StudioPalette.text)
                    .lineLimit(1)
                    .truncationMode(.tail)
                Spacer(minLength: 4)
                if let activeSession {
                    Text(activeSession.latencyPillLabel)
                        .font(.system(size: 10, weight: .semibold, design: .monospaced))
                        .foregroundStyle(theme.accentDeepColor)
                        .padding(.horizontal, 6)
                        .padding(.vertical, 2)
                        .background(Capsule().fill(theme.accentSoftColor))
                }
            }
            .padding(.horizontal, 8)
            .padding(.vertical, 6)

            menuDivider

            if let linkID = activeLinkID, let activeSession {
                // Display mode segmented control (扩展 | 镜像 | 键鼠 | 数位板)
                segmentedSection(title: "显示模式") {
                    segmentPill(label: "扩展", active: activeSession.workMode == 1) {
                        onSetLinkWorkMode(linkID, 1)
                        closeMenu()
                    }
                    if !physicalDisplays.isEmpty {
                        segmentPill(label: "镜像", active: activeSession.workMode == 3) {
                            onSetLinkWorkMode(linkID, 3)
                            closeMenu()
                        }
                    }
                    segmentPill(label: "键鼠", active: activeSession.workMode == 2) {
                        onSetLinkWorkMode(linkID, 2)
                        closeMenu()
                    }
                    if !physicalDisplays.isEmpty {
                        segmentPill(label: "数位板", active: activeSession.workMode == 4) {
                            onSetLinkWorkMode(linkID, 4)
                            closeMenu()
                        }
                    }
                }

                // Position segmented control (左 | 右 | 上 | 下)
                if activeSession.workMode != 3 && activeSession.workMode != 4 {
                    segmentedSection(title: "方位") {
                        ForEach(DisplayPosition.allCases, id: \.self) { pos in
                            segmentPill(label: pos.shortLabel, active: activeSession.position == pos) {
                                onSetLinkPosition(linkID, pos)
                                closeMenu()
                            }
                        }
                    }
                } else if physicalDisplays.count >= 2 {
                    mirrorSourceSection(
                        title: activeSession.workMode == 4 ? "映射屏" : "镜像源",
                        currentID: activeSession.mirrorSourceDisplayID,
                        displays: physicalDisplays
                    ) { did in
                        onSetLinkMirrorSource(linkID, did)
                        closeMenu()
                    }
                }

                // Audio segmented control (本地 | 副屏)
                if !deviceID.isEmpty {
                    segmentedSection(title: "音频") {
                        segmentPill(label: "本地", active: !audioToTablet) {
                            onSetAudioToTablet(deviceID, false)
                            closeMenu()
                        }
                        segmentPill(label: "副屏", active: audioToTablet) {
                            onSetAudioToTablet(deviceID, true)
                            closeMenu()
                        }
                    }
                }

                // Quality / HiDPI scale segmented control
                if activeSession.workMode == 1 && activeSession.hiDPICapable {
                    segmentedSection(title: "画质") {
                        ForEach(DisplayScalePreset.allCases) { preset in
                            segmentPill(label: preset.shortLabel, active: activeSession.scalePreset == preset) {
                                onSetLinkScalePreset(linkID, preset)
                                closeMenu()
                            }
                        }
                    }
                }

                menuDivider

                DeviceDropdownRow(
                    model: model,
                    rowID: "\(menuKey):perf",
                    title: "独立性能监测窗",
                    icon: .system("waveform.path.ecg"),
                    tone: .accent
                ) {
                    closeMenu()
                    onTogglePerformanceMonitor()
                }
            } else {
                if canReconnect {
                    DeviceDropdownRow(
                        model: model,
                        rowID: "\(menuKey):reconnect",
                        title: "重新连接",
                        icon: .system("bolt.fill"),
                        tone: .accent
                    ) {
                        closeMenu()
                        onReconnectDevice(deviceID)
                    }
                    menuDivider
                }

                if !deviceID.isEmpty {
                    segmentedSection(title: "默认方位") {
                        segmentPill(label: "自动", active: preferredPosition == nil) {
                            onSetPreferredPosition(deviceID, nil)
                            closeMenu()
                        }
                        ForEach(DisplayPosition.allCases, id: \.self) { pos in
                            segmentPill(label: pos.shortLabel, active: preferredPosition == pos) {
                                onSetPreferredPosition(deviceID, pos)
                                closeMenu()
                            }
                        }
                    }
                    menuDivider
                }
            }

            if !deviceID.isEmpty {
                DeviceDropdownRow(
                    model: model,
                    rowID: "\(menuKey):rename",
                    title: "重命名",
                    icon: .system("pencil"),
                    tone: .neutral
                ) {
                    closeMenu()
                    onStartRename(deviceID)
                }

                DeviceDropdownRow(
                    model: model,
                    rowID: "\(menuKey):manual",
                    title: manualConnectOnly ? "插入时自动连接" : "仅手动连接",
                    icon: manualConnectOnly ? .system("bolt") : .system("hand.tap"),
                    tone: .neutral
                ) {
                    closeMenu()
                    onToggleManualConnectOnly(deviceID, !manualConnectOnly)
                }

                DeviceDropdownRow(
                    model: model,
                    rowID: "\(menuKey):allowed",
                    title: allowed ? "屏蔽设备" : "允许连接",
                    icon: allowed ? .system("nosign") : .system("checkmark.circle"),
                    tone: allowed ? .warning : .positive
                ) {
                    closeMenu()
                    onToggleAllowed(deviceID, !allowed)
                }
            }

            if let linkID = activeLinkID {
                menuDivider
                DeviceDropdownRow(
                    model: model,
                    rowID: "\(menuKey):disconnect",
                    title: "断开连接",
                    icon: .system("bolt.slash"),
                    tone: .danger
                ) {
                    closeMenu()
                    onDisconnectLink(linkID)
                }
            } else if !deviceID.isEmpty {
                menuDivider
                DeviceDropdownRow(
                    model: model,
                    rowID: "\(menuKey):remove",
                    title: "移除设备",
                    icon: .system("trash"),
                    tone: .danger
                ) {
                    closeMenu()
                    onRemoveDevice(deviceID)
                }
            }
        }
        .padding(7)
        .frame(width: 224)
        .background(StudioPalette.pop)
        .preferredColorScheme(theme.appearanceMode.preferredColorScheme)
    }

    private var menuDivider: some View {
        Rectangle()
            .fill(StudioPalette.line)
            .frame(height: 1.0)
            .padding(.vertical, 4)
            .padding(.horizontal, 6)
    }

    private func segmentedSection<Content: View>(title: String, @ViewBuilder content: () -> Content) -> some View {
        VStack(alignment: .leading, spacing: 5) {
            Text(title)
                .font(.system(size: 10.5, weight: .medium))
                .foregroundStyle(StudioPalette.text3)
                .padding(.horizontal, 6)

            HStack(spacing: 2) {
                content()
            }
            .padding(3)
            .background(
                RoundedRectangle(cornerRadius: 9, style: .continuous)
                    .fill(StudioPalette.well)
            )
            .padding(.horizontal, 4)
        }
        .padding(.vertical, 3.5)
    }

    private func segmentPill(label: String, active: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(label)
                .font(.system(size: 11, weight: active ? .semibold : .medium))
                .foregroundStyle(active ? StudioPalette.text : StudioPalette.text2)
                .frame(maxWidth: .infinity)
                .padding(.vertical, 4.5)
                .background(
                    RoundedRectangle(cornerRadius: 6.5, style: .continuous)
                        .fill(active ? StudioPalette.card : Color.clear)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: 6.5, style: .continuous)
                        .stroke(active ? StudioPalette.line : Color.clear, lineWidth: 1.0)
                )
                .contentShape(RoundedRectangle(cornerRadius: 6.5, style: .continuous))
        }
        .buttonStyle(.plain)
    }

    private func mirrorSourceSection(
        title: String,
        currentID: UInt32?,
        displays: [PhysicalDisplayChoice],
        onSelect: @escaping (UInt32?) -> Void
    ) -> some View {
        VStack(alignment: .leading, spacing: 3) {
            Text(title)
                .font(.system(size: 10.5, weight: .medium))
                .foregroundStyle(StudioPalette.text3)
                .padding(.horizontal, 6)

            DeviceDropdownRow(
                model: model,
                rowID: "\(menuKey):mirror:auto",
                title: currentID == nil ? "✓ 跟随主屏" : "跟随主屏",
                icon: .system("display"),
                tone: currentID == nil ? .accent : .neutral
            ) {
                onSelect(nil)
            }
            ForEach(displays) { disp in
                let selected = (currentID == disp.id)
                DeviceDropdownRow(
                    model: model,
                    rowID: "\(menuKey):mirror:\(disp.id)",
                    title: selected ? "✓ \(disp.name)" : disp.name,
                    icon: .system("display"),
                    tone: selected ? .accent : .neutral
                ) {
                    onSelect(disp.id)
                }
            }
        }
        .padding(.vertical, 3)
    }
}

private struct DeviceDropdownRow: View {
    enum RowIcon {
        case glyph(String)
        case system(String)
    }

    enum RowTone {
        case neutral
        case accent
        case positive
        case warning
        case danger
    }

    @ObservedObject var model: HostWindowModel
    let rowID: String
    let title: String
    let icon: RowIcon
    let tone: RowTone
    let action: () -> Void

    private var hovered: Bool {
        model.hoveredDropdownRowID == rowID
    }

    private var iconColor: Color {
        switch tone {
        case .neutral: return StudioPalette.text2
        case .accent: return StudioPalette.accentDeep
        case .positive: return StudioPalette.successText
        case .warning: return StudioPalette.warning
        case .danger: return StudioPalette.danger
        }
    }

    private var textColor: Color {
        tone == .danger ? StudioPalette.danger : StudioPalette.text
    }

    private var hoverBackground: Color {
        tone == .danger ? StudioPalette.dangerSoft : StudioPalette.hover
    }

    var body: some View {
        Button(action: action) {
            HStack(spacing: 8) {
                iconView

                Text(title)
                    .font(.system(size: 12, weight: .regular))
                    .foregroundStyle(textColor)

                Spacer(minLength: 0)
            }
            .padding(.horizontal, 8)
            .padding(.vertical, 6.5)
            .background(
                RoundedRectangle(cornerRadius: 8, style: .continuous)
                    .fill(hovered ? hoverBackground : Color.clear)
            )
            .contentShape(RoundedRectangle(cornerRadius: 8, style: .continuous))
        }
        .buttonStyle(.plain)
        .onHover { hovering in
            if hovering {
                model.hoveredDropdownRowID = rowID
            } else if model.hoveredDropdownRowID == rowID {
                model.hoveredDropdownRowID = nil
            }
        }
    }

    @ViewBuilder
    private var iconView: some View {
        switch icon {
        case .glyph(let name):
            StudioGlyph(name: name, size: 14)
                .foregroundStyle(iconColor)
                .frame(width: 16, alignment: .center)
        case .system(let name):
            Image(systemName: name)
                .font(.system(size: 12, weight: .medium))
                .foregroundStyle(iconColor)
                .frame(width: 16, alignment: .center)
        }
    }
}
