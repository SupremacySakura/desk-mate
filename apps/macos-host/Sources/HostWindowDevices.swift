import AppKit
import SwiftUI

extension HostWindow {
    // MARK: - Sidebar Device Rows (Oink-style)

    var localHostDeviceRow: some View {
        let hostMuted = state.audioMuteHost && state.audioActive
        let isSelected = (model.topologyInteraction.selectedDevice == .localHost)
        let isHovered = (model.hoveredSidebarItemID == "host")
        return HStack(alignment: .center, spacing: 10) {
            PlatformGlyph(platform: .macos, active: true, dimmed: false, size: 22)

            VStack(alignment: .leading, spacing: 4) {
                Text(state.hostName)
                    .font(.system(size: 13, weight: .semibold))
                    .foregroundStyle(StudioPalette.ink)
                    .lineLimit(1)
                    .truncationMode(.tail)

                HStack(spacing: 10) {
                    Button {
                        setVideo(!state.videoEnabled)
                    } label: {
                        StudioGlyph(name: "video", size: 15)
                            .foregroundStyle(state.videoEnabled ? StudioPalette.inkSecondary : StudioPalette.inkMuted.opacity(0.55))
                            .frame(width: 24, height: 24)
                            .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .help(state.videoEnabled ? "画面推流已开启（点击暂停）" : "画面推流已关闭（点击开启）")
                    .accessibilityLabel(state.videoEnabled ? "暂停画面推流" : "开启画面推流")

                    Button {
                        setInput(!state.inputEnabled)
                    } label: {
                        StudioGlyph(name: "touch", size: 15)
                            .foregroundStyle(state.inputEnabled ? StudioPalette.inkSecondary : StudioPalette.inkMuted.opacity(0.55))
                            .frame(width: 24, height: 24)
                            .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .help(state.inputEnabled ? "平板触控回传已开启（点击关闭）" : "平板触控回传已关闭（点击开启）")
                    .accessibilityLabel(state.inputEnabled ? "关闭平板触控回传" : "开启平板触控回传")

                    Button {
                        setAudioMuteHost(!state.audioMuteHost)
                    } label: {
                        StudioGlyph(name: state.audioMuteHost ? "audio-off" : "audio", size: 15)
                            .foregroundStyle(
                                hostMuted
                                ? StudioPalette.inkMuted.opacity(0.55)
                                : (state.audioMuteHost ? StudioPalette.warning : StudioPalette.inkSecondary)
                            )
                            .frame(width: 24, height: 24)
                            .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .help(state.audioMuteHost ? "路由时本机静音已开启（点击取消静音）" : "本机扬声器正常输出（点击开启路由时本机静音）")
                    .accessibilityLabel(state.audioMuteHost ? "取消路由时本机静音" : "开启路由时本机静音")
                }
            }

            Spacer(minLength: 4)
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 9)
        .background(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .fill(isSelected ? StudioPalette.subtleSurface : (isHovered ? StudioPalette.rowHover : Color.clear))
        )
        .contentShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
        .onHover { hovering in
            if hovering {
                model.hoveredSidebarItemID = "host"
            } else if model.hoveredSidebarItemID == "host" {
                model.hoveredSidebarItemID = nil
            }
        }
        .onTapGesture {
            model.topologyInteraction.selectedDevice = .localHost
            if let hostDisplay = state.topologyDisplays.first(where: { !$0.isDeskMateVirtual && $0.isPrimary })
                ?? state.topologyDisplays.first(where: { !$0.isDeskMateVirtual }) {
                model.topologyInteraction.selectedDisplayID = hostDisplay.id
            }
        }
    }

    func onlineDeviceRow(_ session: ActiveDisplaySessionState) -> some View {
        let isSelected = (model.topologyInteraction.selectedDevice == .session(session.linkID))
        let rowHoverKey = "online:\(session.linkID)"
        let isHovered = (model.hoveredSidebarItemID == rowHoverKey)
        let audioEnabled = !session.deviceID.isEmpty && state.audioTargetDeviceIDs.contains(session.deviceID)
        let paired = state.pairedDevices.first { $0.id == session.deviceID }
        let isRenaming = !session.deviceID.isEmpty && (model.renamingDeviceID == session.deviceID)

        return VStack(spacing: 0) {
            HStack(alignment: .center, spacing: 10) {
                PlatformGlyph(
                    platform: session.platform,
                    active: session.streaming || isSelected,
                    dimmed: false,
                    size: 22
                )

                VStack(alignment: .leading, spacing: 4) {
                    Text(session.deviceName)
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.ink)
                        .lineLimit(1)
                        .truncationMode(.tail)

                    HStack(spacing: 8) {
                        Button {
                            if !session.deviceID.isEmpty {
                                setAudioDeviceEnabled(session.deviceID, !audioEnabled)
                            }
                        } label: {
                            StudioGlyph(name: audioEnabled ? "audio" : "audio-off", size: 15)
                                .foregroundStyle(audioEnabled ? StudioPalette.accent : StudioPalette.inkMuted.opacity(0.65))
                                .frame(width: 24, height: 24)
                                .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .help(audioEnabled ? "正在向此设备输出音频（点击关闭）" : "点击向此设备输出电脑音频")
                        .accessibilityLabel(audioEnabled ? "停止向 \(session.deviceName) 输出音频" : "向 \(session.deviceName) 输出电脑音频")

                        Button {
                            toggleLinkMic(session.linkID)
                        } label: {
                            HStack(spacing: 4) {
                                Image(systemName: session.micEnabled ? (session.micMuted ? "mic.slash.fill" : "mic.fill") : "mic.slash")
                                    .font(.system(size: 12.5, weight: .medium))
                                    .foregroundStyle(
                                        session.micEnabled
                                            ? (session.micMuted ? StudioPalette.warning : StudioPalette.positive)
                                            : StudioPalette.inkMuted.opacity(0.65)
                                    )
                                if session.micEnabled && !session.micMuted {
                                    let level = min(1.0, max(0.08, Double(session.micRmsLevel) * 2.8))
                                    ZStack(alignment: .leading) {
                                        Capsule()
                                            .fill(StudioPalette.softHairline)
                                            .frame(width: 22, height: 4)
                                        Capsule()
                                            .fill(StudioPalette.positive)
                                            .frame(width: max(3, 22 * level), height: 4)
                                    }
                                    .animation(.linear(duration: 0.12), value: session.micRmsLevel)
                                }
                            }
                            .frame(height: 24)
                            .padding(.horizontal, session.micEnabled && !session.micMuted ? 4 : 3)
                            .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .help(
                            session.micEnabled
                                ? (session.micMuted ? "平板麦克风已本地静音（点击关闭）" : "正在使用平板作为电脑麦克风（点击关闭）")
                                : "点击将此设备用作电脑虚拟麦克风"
                        )
                        .accessibilityLabel(session.micEnabled ? "关闭 \(session.deviceName) 麦克风" : "开启 \(session.deviceName) 麦克风")

                        if session.streaming && session.liveFps > 0 {
                            HStack(spacing: 3) {
                                Circle()
                                    .fill(StudioPalette.positive)
                                    .frame(width: 5.5, height: 5.5)
                                Text("\(session.liveFps)")
                                    .font(.system(size: 10.5, weight: .medium, design: .monospaced))
                                    .monospacedDigit()
                                    .foregroundStyle(StudioPalette.inkSecondary)
                                Text("fps")
                                    .font(.system(size: 9.5))
                                    .foregroundStyle(StudioPalette.inkMuted)
                            }
                        }

                        Text(session.streaming ? session.position.shortLabel : session.badge)
                            .font(.system(size: 10.5, weight: .medium))
                            .foregroundStyle(session.streaming ? StudioPalette.inkMuted : StudioPalette.warning)
                            .lineLimit(1)
                    }
                }

                Spacer(minLength: 4)

                deviceContextMenu(
                    deviceID: session.deviceID,
                    displayName: session.deviceName,
                    allowed: paired?.allowed ?? true,
                    manualConnectOnly: paired?.manualConnectOnly ?? false,
                    preferredPosition: paired?.preferredPosition ?? session.position,
                    activeLinkID: session.linkID,
                    activeSession: session,
                    canReconnect: false
                )
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 9)
            .background(
                RoundedRectangle(cornerRadius: 12, style: .continuous)
                    .fill(isSelected ? StudioPalette.subtleSurface : (isHovered ? StudioPalette.rowHover : Color.clear))
            )
            .contentShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
            .onHover { hovering in
                if hovering {
                    model.hoveredSidebarItemID = rowHoverKey
                } else if model.hoveredSidebarItemID == rowHoverKey {
                    model.hoveredSidebarItemID = nil
                }
            }
            .onTapGesture {
                model.topologyInteraction.selectedDevice = .session(session.linkID)
                if let match = state.topologyDisplays.first(where: { $0.linkID == session.linkID }) {
                    model.topologyInteraction.selectedDisplayID = match.id
                }
                selectLink(session.linkID)
            }

            if isRenaming {
                inlineRenameRow(deviceID: session.deviceID)
            }
        }
    }

    func pendingDeviceRow(_ pending: PendingConnectDeviceState) -> some View {
        let paired = state.pairedDevices.first { $0.id == pending.id }
        let displayName = paired?.displayName ?? pending.name
        let platform = paired?.resolvedPlatform ?? pending.platform
        let isManualOnly = paired?.manualConnectOnly ?? false
        let hoverKey = "pending:\(pending.id)"
        let isHovered = (model.hoveredSidebarItemID == hoverKey)

        return HStack(alignment: .center, spacing: 10) {
            PlatformGlyph(
                platform: platform,
                active: false,
                dimmed: false,
                size: 22
            )

            VStack(alignment: .leading, spacing: 3) {
                Text(displayName)
                    .font(.system(size: 13, weight: .medium))
                    .foregroundStyle(StudioPalette.ink)
                    .lineLimit(1)
                    .truncationMode(.tail)

                Text(isManualOnly ? "已设为手动连接 · USB 已接入" : "等待手动连接 · USB 已接入")
                    .font(.system(size: 11))
                    .foregroundStyle(StudioPalette.inkMuted)
                    .lineLimit(1)
            }

            Spacer(minLength: 4)

            Button("连接") {
                connectPendingDevice(pending.id)
            }
            .buttonStyle(StudioPrimaryButtonStyle())
            .disabled(!state.serviceRunning)
            .help("向此设备发起 AOA 握手并连接")
            .accessibilityLabel("连接 \(displayName)")
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 8.5)
        .background(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .fill(isHovered ? StudioPalette.rowHover : StudioPalette.subtleSurface.opacity(0.45))
        )
        .onHover { hovering in
            if hovering {
                model.hoveredSidebarItemID = hoverKey
            } else if model.hoveredSidebarItemID == hoverKey {
                model.hoveredSidebarItemID = nil
            }
        }
    }

    func offlineDeviceRow(_ device: PairedDevice) -> some View {
        let isManuallyDisconnected = state.manuallyDisconnectedDeviceIDs.contains(device.id)
        let isPassivelyDisconnected = state.passivelyDisconnectedDeviceIDs.contains(device.id)
        let isOnline = state.onlineDeviceIDs.contains(device.id) || isManuallyDisconnected || isPassivelyDisconnected
        let canReconnectThis = state.serviceRunning && device.allowed && isOnline
        let isRenaming = (model.renamingDeviceID == device.id)

        let subtitle: String = {
            if !device.allowed {
                return "已禁止连接"
            }
            if isManuallyDisconnected {
                return "已手动断开"
            }
            if isPassivelyDisconnected {
                return "连接已断开"
            }
            if isOnline {
                return "USB 已接入"
            }
            return "上次在线 \(PairedDeviceStore.relativeTimeText(from: device.lastConnectedAt))"
        }()

        let hoverKey = "offline:\(device.id)"
        let isHovered = (model.hoveredSidebarItemID == hoverKey)

        return VStack(spacing: 0) {
            HStack(alignment: .center, spacing: 10) {
                PlatformGlyph(
                    platform: device.resolvedPlatform,
                    active: false,
                    dimmed: true,
                    size: 22
                )

                VStack(alignment: .leading, spacing: 3) {
                    Text(device.displayName)
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.inkSecondary)
                        .lineLimit(1)
                        .truncationMode(.tail)

                    Text(subtitle)
                        .font(.system(size: 11))
                        .foregroundStyle(!device.allowed ? StudioPalette.warning : StudioPalette.inkMuted)
                        .lineLimit(1)
                }

                Spacer(minLength: 4)

                if canReconnectThis {
                    Button {
                        reconnectDevice(device.id)
                    } label: {
                        StudioGlyph(name: "reconnect", size: 14)
                            .foregroundStyle(StudioPalette.accent)
                            .frame(width: 24, height: 24)
                            .background(
                                RoundedRectangle(cornerRadius: 6, style: .continuous)
                                    .fill(StudioPalette.accentSoft)
                            )
                            .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .help("重新连接此设备")
                    .accessibilityLabel("重新连接 \(device.displayName)")
                } else {
                    Image(systemName: device.allowed ? "wifi.slash" : "nosign")
                        .font(.system(size: 11.5, weight: .medium))
                        .foregroundStyle(StudioPalette.inkMuted.opacity(0.7))
                        .frame(width: 20, height: 20)
                }

                deviceContextMenu(
                    deviceID: device.id,
                    displayName: device.displayName,
                    allowed: device.allowed,
                    manualConnectOnly: device.manualConnectOnly ?? false,
                    preferredPosition: device.preferredPosition,
                    activeLinkID: nil,
                    activeSession: nil,
                    canReconnect: canReconnectThis
                )
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 8.5)
            .background(
                RoundedRectangle(cornerRadius: 12, style: .continuous)
                    .fill(isHovered ? StudioPalette.rowHover : Color.clear)
            )
            .onHover { hovering in
                if hovering {
                    model.hoveredSidebarItemID = hoverKey
                } else if model.hoveredSidebarItemID == hoverKey {
                    model.hoveredSidebarItemID = nil
                }
            }

            if isRenaming {
                inlineRenameRow(deviceID: device.id)
            }
        }
    }

    private func deviceContextMenu(
        deviceID: String,
        displayName: String,
        allowed: Bool,
        manualConnectOnly: Bool,
        preferredPosition: DisplayPosition?,
        activeLinkID: UInt64?,
        activeSession: ActiveDisplaySessionState?,
        canReconnect: Bool
    ) -> some View {
        let menuKey = activeLinkID.map { "link:\($0)" } ?? "dev:\(deviceID)"
        return DeviceActionDropdownButton(
            model: model,
            menuKey: menuKey,
            deviceID: deviceID,
            deviceName: displayName,
            allowed: allowed,
            manualConnectOnly: manualConnectOnly,
            preferredPosition: preferredPosition,
            activeLinkID: activeLinkID,
            activeSession: activeSession,
            physicalDisplays: state.physicalDisplays,
            canReconnect: canReconnect,
            onSetLinkPosition: { linkID, pos in setLinkPosition(linkID, pos) },
            onSetLinkScalePreset: { linkID, preset in setLinkScalePreset(linkID, preset) },
            onSetLinkWorkMode: { linkID, mode in setLinkWorkMode(linkID, mode) },
            onSetLinkMirrorSource: { linkID, displayID in setLinkMirrorSource(linkID, displayID) },
            onDisconnectLink: { linkID in disconnectLink(linkID) },
            onReconnectDevice: { id in reconnectDevice(id) },
            onSetPreferredPosition: { id, pos in setDevicePreferredPosition(id, pos) },
            onToggleManualConnectOnly: { id, manual in setDeviceManualConnectOnly(id, manual) },
            onToggleAllowed: { id, allow in setDeviceAllowed(id, allow) },
            onStartRename: { id in
                model.renamingDeviceID = id
                model.renameDraft = displayName
            },
            onCopyDeviceID: { id in copyDeviceID(id) },
            onRemoveDevice: { id in
                if model.renamingDeviceID == id {
                    model.renamingDeviceID = nil
                }
                removeDevice(id)
            }
        )
    }

    private func inlineRenameRow(deviceID: String) -> some View {
        HStack(spacing: 6) {
            TextField("自定义名称", text: $model.renameDraft)
                .textFieldStyle(.plain)
                .font(.system(size: 11.5))
                .padding(.horizontal, 8)
                .padding(.vertical, 5)
                .background(
                    RoundedRectangle(cornerRadius: 7, style: .continuous)
                        .fill(StudioPalette.canvas)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: 7, style: .continuous)
                        .stroke(StudioPalette.hairline, lineWidth: 1.0)
                )

            Button("保存") {
                renameDevice(deviceID, model.renameDraft)
                model.renamingDeviceID = nil
            }
            .buttonStyle(StudioPrimaryButtonStyle())

            Button("取消") {
                model.renamingDeviceID = nil
            }
            .buttonStyle(StudioSecondaryButtonStyle())
        }
        .padding(.horizontal, 10)
        .padding(.bottom, 8)
    }
}

/// Custom ellipsis button + Studio-styled dropdown popover (no native macOS disclosure chevron or system Menu).
private struct DeviceActionDropdownButton: View {
    @ObservedObject var model: HostWindowModel
    let menuKey: String
    let deviceID: String
    let deviceName: String
    let allowed: Bool
    let manualConnectOnly: Bool
    let preferredPosition: DisplayPosition?
    let activeLinkID: UInt64?
    let activeSession: ActiveDisplaySessionState?
    let physicalDisplays: [PhysicalDisplayChoice]
    let canReconnect: Bool
    let onSetLinkPosition: (UInt64, DisplayPosition) -> Void
    let onSetLinkScalePreset: (UInt64, DisplayScalePreset) -> Void
    let onSetLinkWorkMode: (UInt64, Int32) -> Void
    let onSetLinkMirrorSource: (UInt64, UInt32?) -> Void
    let onDisconnectLink: (UInt64) -> Void
    let onReconnectDevice: (String) -> Void
    let onSetPreferredPosition: (String, DisplayPosition?) -> Void
    let onToggleManualConnectOnly: (String, Bool) -> Void
    let onToggleAllowed: (String, Bool) -> Void
    let onStartRename: (String) -> Void
    let onCopyDeviceID: (String) -> Void
    let onRemoveDevice: (String) -> Void

    private var isOpen: Bool {
        model.openDeviceMenuKey == menuKey
    }

    private var isOpenBinding: Binding<Bool> {
        Binding(
            get: { model.openDeviceMenuKey == menuKey },
            set: { open in
                if open {
                    model.openDeviceMenuKey = menuKey
                } else if model.openDeviceMenuKey == menuKey {
                    model.openDeviceMenuKey = nil
                    model.hoveredDropdownRowID = nil
                }
            }
        )
    }

    private var isHoveringTrigger: Bool {
        model.hoveredDeviceMenuKey == menuKey
    }

    private func closeMenu() {
        if model.openDeviceMenuKey == menuKey {
            model.openDeviceMenuKey = nil
        }
        model.hoveredDropdownRowID = nil
    }

    var body: some View {
        Button {
            if isOpen {
                closeMenu()
            } else {
                model.hoveredDropdownRowID = nil
                model.openDeviceMenuKey = menuKey
            }
        } label: {
            StudioGlyph(name: "more", size: 15)
                .foregroundStyle((isHoveringTrigger || isOpen) ? StudioPalette.ink : StudioPalette.inkMuted)
                .frame(width: 24, height: 24)
                .background(
                    RoundedRectangle(cornerRadius: 6, style: .continuous)
                        .fill((isHoveringTrigger || isOpen) ? StudioPalette.hoverSurface : Color.clear)
                )
                .contentShape(RoundedRectangle(cornerRadius: 6, style: .continuous))
        }
        .buttonStyle(.plain)
        .accessibilityLabel("\(deviceName) 的更多操作")
        .onHover { hovering in
            if hovering {
                model.hoveredDeviceMenuKey = menuKey
            } else if model.hoveredDeviceMenuKey == menuKey {
                model.hoveredDeviceMenuKey = nil
            }
        }
        .popover(isPresented: isOpenBinding, arrowEdge: .bottom) {
            dropdownContent
        }
    }

    private var dropdownContent: some View {
        VStack(alignment: .leading, spacing: 2) {
            if let linkID = activeLinkID {
                if let activeSession {
                    workModeSection(
                        currentMode: activeSession.workMode,
                        mirrorAvailable: !physicalDisplays.isEmpty,
                        onSelect: { mode in
                            onSetLinkWorkMode(linkID, mode)
                            closeMenu()
                        }
                    )
                    menuDivider
                }

                if activeSession?.workMode != 3 && activeSession?.workMode != 4 {
                    positionSection(
                        title: "副屏方位",
                        includeAuto: false,
                        current: preferredPosition,
                        onSelect: { pos in
                            if let pos {
                                onSetLinkPosition(linkID, pos)
                            }
                            closeMenu()
                        }
                    )

                    if let activeSession, activeSession.workMode == 1, activeSession.hiDPICapable {
                        scaleSection(
                            current: activeSession.scalePreset,
                            onSelect: { preset in
                                onSetLinkScalePreset(linkID, preset)
                                closeMenu()
                            }
                        )
                    }
                } else if physicalDisplays.count >= 2 {
                    mirrorSourceSection(
                        title: activeSession?.workMode == 4 ? "数位板映射屏" : "镜像源显示器",
                        currentID: activeSession?.mirrorSourceDisplayID,
                        displays: physicalDisplays,
                        onSelect: { did in
                            onSetLinkMirrorSource(linkID, did)
                            closeMenu()
                        }
                    )
                }

                menuDivider

                DeviceDropdownRow(
                    model: model,
                    rowID: "\(menuKey):disconnect",
                    title: "断开当前连接",
                    icon: .system("bolt.slash"),
                    tone: .neutral
                ) {
                    closeMenu()
                    onDisconnectLink(linkID)
                }

                if !deviceID.isEmpty {
                    menuDivider
                }
            } else {
                if canReconnect {
                    DeviceDropdownRow(
                        model: model,
                        rowID: "\(menuKey):reconnect",
                        title: "重新连接",
                        icon: .glyph("reconnect"),
                        tone: .accent
                    ) {
                        closeMenu()
                        onReconnectDevice(deviceID)
                    }
                    menuDivider
                }

                if !deviceID.isEmpty {
                    positionSection(
                        title: "默认扩展方位",
                        includeAuto: true,
                        current: preferredPosition,
                        onSelect: { pos in
                            onSetPreferredPosition(deviceID, pos)
                            closeMenu()
                        }
                    )
                    menuDivider
                }
            }

            if !deviceID.isEmpty {
                DeviceDropdownRow(
                    model: model,
                    rowID: "\(menuKey):manual",
                    title: manualConnectOnly ? "插入时自动连接" : "设为仅手动连接",
                    icon: manualConnectOnly ? .system("bolt.fill") : .system("hand.tap"),
                    tone: .neutral
                ) {
                    closeMenu()
                    onToggleManualConnectOnly(deviceID, !manualConnectOnly)
                }

                DeviceDropdownRow(
                    model: model,
                    rowID: "\(menuKey):allowed",
                    title: allowed ? "禁止连接" : "允许连接",
                    icon: allowed ? .system("nosign") : .glyph("check"),
                    tone: allowed ? .warning : .positive
                ) {
                    closeMenu()
                    onToggleAllowed(deviceID, !allowed)
                }

                DeviceDropdownRow(
                    model: model,
                    rowID: "\(menuKey):rename",
                    title: "重命名设备",
                    icon: .glyph("edit"),
                    tone: .neutral
                ) {
                    closeMenu()
                    onStartRename(deviceID)
                }

                DeviceDropdownRow(
                    model: model,
                    rowID: "\(menuKey):copy",
                    title: "复制设备标识",
                    icon: .glyph("copy"),
                    tone: .neutral
                ) {
                    closeMenu()
                    onCopyDeviceID(deviceID)
                }

                if activeLinkID == nil {
                    menuDivider

                    DeviceDropdownRow(
                        model: model,
                        rowID: "\(menuKey):remove",
                        title: "移除设备",
                        icon: .glyph("trash"),
                        tone: .danger
                    ) {
                        closeMenu()
                        onRemoveDevice(deviceID)
                    }
                }
            }
        }
        .padding(6)
        .frame(width: 196)
        .background(StudioPalette.cardSurface)
    }

    private var menuDivider: some View {
        Rectangle()
            .fill(StudioPalette.softHairline)
            .frame(height: 1.0)
            .padding(.vertical, 3)
            .padding(.horizontal, 6)
    }

    private func positionSection(
        title: String,
        includeAuto: Bool,
        current: DisplayPosition?,
        onSelect: @escaping (DisplayPosition?) -> Void
    ) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(title)
                .font(.system(size: 10.5, weight: .medium))
                .foregroundStyle(StudioPalette.inkMuted)
                .padding(.horizontal, 6)

            HStack(spacing: 2) {
                if includeAuto {
                    positionPill(label: "自动", active: current == nil) {
                        onSelect(nil)
                    }
                }
                ForEach(DisplayPosition.allCases, id: \.self) { pos in
                    positionPill(label: pos.shortLabel, active: current == pos) {
                        onSelect(pos)
                    }
                }
            }
            .padding(3)
            .background(
                RoundedRectangle(cornerRadius: 8, style: .continuous)
                    .fill(StudioPalette.subtleSurface)
            )
            .padding(.horizontal, 4)
        }
        .padding(.vertical, 4)
    }

    private func workModeSection(
        currentMode: Int32,
        mirrorAvailable: Bool,
        onSelect: @escaping (Int32) -> Void
    ) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            Text("工作模式")
                .font(.system(size: 10.5, weight: .medium))
                .foregroundStyle(StudioPalette.inkMuted)
                .padding(.horizontal, 6)

            HStack(spacing: 2) {
                positionPill(label: "扩展", active: currentMode == 1) { onSelect(1) }
                if mirrorAvailable {
                    positionPill(label: "镜像", active: currentMode == 3) { onSelect(3) }
                }
                positionPill(label: "键鼠", active: currentMode == 2) { onSelect(2) }
                if mirrorAvailable {
                    positionPill(label: "数位板", active: currentMode == 4) { onSelect(4) }
                }
            }
            .padding(3)
            .background(
                RoundedRectangle(cornerRadius: 8, style: .continuous)
                    .fill(StudioPalette.subtleSurface)
            )
            .padding(.horizontal, 4)
        }
        .padding(.vertical, 4)
    }

    private func scaleSection(
        current: DisplayScalePreset,
        onSelect: @escaping (DisplayScalePreset) -> Void
    ) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            Text("HiDPI 缩放")
                .font(.system(size: 10.5, weight: .medium))
                .foregroundStyle(StudioPalette.inkMuted)
                .padding(.horizontal, 6)

            HStack(spacing: 2) {
                ForEach(DisplayScalePreset.allCases) { preset in
                    positionPill(label: preset.shortLabel, active: current == preset) {
                        onSelect(preset)
                    }
                }
            }
            .padding(3)
            .background(
                RoundedRectangle(cornerRadius: 8, style: .continuous)
                    .fill(StudioPalette.subtleSurface)
            )
            .padding(.horizontal, 4)
        }
        .padding(.vertical, 4)
    }

    private func mirrorSourceSection(
        title: String = "镜像源显示器",
        currentID: UInt32?,
        displays: [PhysicalDisplayChoice],
        onSelect: @escaping (UInt32?) -> Void
    ) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(title)
                .font(.system(size: 10.5, weight: .medium))
                .foregroundStyle(StudioPalette.inkMuted)
                .padding(.horizontal, 6)

            DeviceDropdownRow(
                model: model,
                rowID: "\(menuKey):mirror:auto",
                title: currentID == nil ? "✓ 跟随主屏（默认）" : "跟随主屏（默认）",
                icon: .glyph("display"),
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
                    icon: .glyph("display"),
                    tone: selected ? .accent : .neutral
                ) {
                    onSelect(disp.id)
                }
            }
        }
        .padding(.vertical, 4)
    }

    private func positionPill(label: String, active: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(label)
                .font(.system(size: 11, weight: active ? .semibold : .medium))
                .foregroundStyle(active ? StudioPalette.ink : StudioPalette.inkSecondary)
                .frame(maxWidth: .infinity)
                .padding(.vertical, 4.5)
                .background(
                    RoundedRectangle(cornerRadius: 6, style: .continuous)
                        .fill(active ? StudioPalette.segmentThumb : Color.clear)
                        .shadow(color: active ? Color.black.opacity(0.05) : Color.clear, radius: 1.5, x: 0, y: 1)
                )
                .contentShape(RoundedRectangle(cornerRadius: 6, style: .continuous))
        }
        .buttonStyle(.plain)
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
        case .neutral: return StudioPalette.inkSecondary
        case .accent: return StudioPalette.accent
        case .positive: return StudioPalette.positive
        case .warning: return StudioPalette.warning
        case .danger: return StudioPalette.danger
        }
    }

    private var textColor: Color {
        tone == .danger ? StudioPalette.danger : StudioPalette.ink
    }

    private var hoverBackground: Color {
        tone == .danger ? StudioPalette.dangerWash : StudioPalette.subtleSurface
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
                RoundedRectangle(cornerRadius: 7, style: .continuous)
                    .fill(hovered ? hoverBackground : Color.clear)
            )
            .contentShape(RoundedRectangle(cornerRadius: 7, style: .continuous))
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
                .font(.system(size: 11.5, weight: .medium))
                .foregroundStyle(iconColor)
                .frame(width: 16, alignment: .center)
        }
    }
}
