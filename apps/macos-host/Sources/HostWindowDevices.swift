import AppKit
import CoreImage
import CoreImage.CIFilterBuiltins
import SwiftUI

extension HostWindow {
    // MARK: - Capability Micro-Icon Colors (Oink 4-badge set)

    private static let capDisplayColor = Color(red: 0.180, green: 0.482, blue: 1.000) // #2E7BFF
    private static let capTouchColor = Color(red: 0.184, green: 0.749, blue: 0.443)   // #2FBF71
    private static let capAudioColor = Color(red: 1.000, green: 0.478, blue: 0.184)   // #FF7A2F
    private static let capMicColor = Color(red: 0.545, green: 0.361, blue: 0.965)     // #8B5CF6

    // MARK: - Local Host Row

    var localHostDeviceRow: some View {
        let hostMuted = state.audioMuteHost && state.audioActive
        let isSelected = (model.topologyInteraction.selectedDevice == .localHost)
        let isHovered = (model.hoveredSidebarItemID == "host")

        return Group {
            if sidebarCollapsed {
                Button {
                    selectLocalHost()
                } label: {
                    PlatformGlyph(platform: .macos, active: true, dimmed: false, size: 20)
                        .frame(width: 40, height: 38)
                        .background(
                            RoundedRectangle(cornerRadius: 11, style: .continuous)
                                .fill(isSelected ? StudioPalette.well : (isHovered ? StudioPalette.hover : Color.clear))
                        )
                        .contentShape(RoundedRectangle(cornerRadius: 11, style: .continuous))
                }
                .buttonStyle(.plain)
                .onHover { setHover("host", $0) }
                .help(state.hostName)
            } else {
                HStack(alignment: .center, spacing: 9) {
                    PlatformGlyph(platform: .macos, active: true, dimmed: false, size: 20)

                    VStack(alignment: .leading, spacing: 4) {
                        Text(state.hostName)
                            .font(.system(size: 13, weight: .semibold))
                            .foregroundStyle(StudioPalette.text)
                            .lineLimit(1)
                            .truncationMode(.tail)

                        HStack(spacing: 6) {
                            capabilityMicroButton(
                                systemName: "display",
                                active: state.videoEnabled,
                                activeColor: Self.capDisplayColor,
                                help: state.videoEnabled ? "画面推流已开启（点击暂停）" : "画面推流已关闭（点击开启）"
                            ) {
                                setVideo(!state.videoEnabled)
                            }

                            capabilityMicroButton(
                                systemName: "hand.tap",
                                active: state.inputEnabled,
                                activeColor: Self.capTouchColor,
                                help: state.inputEnabled ? "触控回传已开启（点击关闭）" : "触控回传已关闭（点击开启）"
                            ) {
                                setInput(!state.inputEnabled)
                            }

                            capabilityMicroButton(
                                systemName: state.audioMuteHost ? "speaker.slash.fill" : "speaker.wave.2.fill",
                                active: !hostMuted,
                                activeColor: state.audioMuteHost ? StudioPalette.warning : Self.capAudioColor,
                                help: state.audioMuteHost ? "路由时本机静音已开启（点击取消）" : "本机扬声器正常输出（点击开启静音）"
                            ) {
                                setAudioMuteHost(!state.audioMuteHost)
                            }
                        }
                    }

                    Spacer(minLength: 4)

                    Text("本机")
                        .font(.system(size: 10.5, weight: .medium))
                        .foregroundStyle(StudioPalette.text3)
                }
                .padding(.horizontal, 10)
                .padding(.vertical, 8.5)
                .background(
                    RoundedRectangle(cornerRadius: 12, style: .continuous)
                        .fill(isSelected ? StudioPalette.well : (isHovered ? StudioPalette.hover : Color.clear))
                )
                .contentShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
                .onHover { setHover("host", $0) }
                .onTapGesture { selectLocalHost() }
            }
        }
    }

    private func selectLocalHost() {
        model.topologyInteraction.selectedDevice = .localHost
        if let hostDisplay = state.topologyDisplays.first(where: { !$0.isDeskMateVirtual && $0.isPrimary })
            ?? state.topologyDisplays.first(where: { !$0.isDeskMateVirtual }) {
            model.topologyInteraction.selectedDisplayID = hostDisplay.id
        }
    }

    // MARK: - Online Device Row (No trailing ···; Right-click opens Oink segmented menu)

    func onlineDeviceRow(_ session: ActiveDisplaySessionState) -> some View {
        let isSelected = (model.topologyInteraction.selectedDevice == .session(session.linkID))
        let rowHoverKey = "online:\(session.linkID)"
        let isHovered = (model.hoveredSidebarItemID == rowHoverKey)
        let audioEnabled = !session.deviceID.isEmpty && state.audioTargetDeviceIDs.contains(session.deviceID)
        let paired = state.pairedDevices.first { $0.id == session.deviceID }
        let isRenaming = !session.deviceID.isEmpty && (model.renamingDeviceID == session.deviceID)
        let menuKey = "link:\(session.linkID)"
        let menuOpenBinding = Binding<Bool>(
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

        return VStack(spacing: 0) {
            Group {
                if sidebarCollapsed {
                    Button {
                        selectSessionRow(session)
                    } label: {
                        ZStack(alignment: .bottomTrailing) {
                            PlatformGlyph(
                                platform: session.platform,
                                active: session.streaming || isSelected,
                                dimmed: false,
                                size: 20
                            )
                            Circle()
                                .fill(session.streaming ? StudioPalette.success : StudioPalette.warning)
                                .frame(width: 6.5, height: 6.5)
                                .offset(x: 2, y: 2)
                        }
                        .frame(width: 40, height: 38)
                        .background(
                            RoundedRectangle(cornerRadius: 11, style: .continuous)
                                .fill(isSelected ? StudioPalette.well : (isHovered ? StudioPalette.hover : Color.clear))
                        )
                        .contentShape(RoundedRectangle(cornerRadius: 11, style: .continuous))
                    }
                    .buttonStyle(.plain)
                    .help("\(session.deviceName) · \(session.latencyPillLabel)（右键更多）")
                } else {
                    HStack(alignment: .center, spacing: 9) {
                        PlatformGlyph(
                            platform: session.platform,
                            active: session.streaming || isSelected,
                            dimmed: false,
                            size: 20
                        )

                        VStack(alignment: .leading, spacing: 4) {
                            Text(session.deviceName)
                                .font(.system(size: 13, weight: isSelected ? .semibold : .medium))
                                .foregroundStyle(StudioPalette.text)
                                .lineLimit(1)
                                .truncationMode(.tail)

                            // 4 colored capability micro-icons: Display / Touch / Audio / Mic
                            HStack(spacing: 5) {
                                capabilityMicroButton(
                                    systemName: session.workMode == 3 ? "rectangle.on.rectangle" : "display",
                                    active: session.streaming && state.videoEnabled,
                                    activeColor: Self.capDisplayColor,
                                    help: session.streaming ? "副屏推流中（右键切换扩展/镜像）" : "画面待就绪"
                                ) {
                                    setVideo(!state.videoEnabled)
                                }

                                capabilityMicroButton(
                                    systemName: "hand.tap",
                                    active: state.inputEnabled,
                                    activeColor: Self.capTouchColor,
                                    help: state.inputEnabled ? "触控已开启" : "触控已关闭"
                                ) {
                                    setInput(!state.inputEnabled)
                                }

                                capabilityMicroButton(
                                    systemName: audioEnabled ? "speaker.wave.2.fill" : "speaker.slash",
                                    active: audioEnabled,
                                    activeColor: Self.capAudioColor,
                                    help: audioEnabled ? "正在向此设备输出音频（点击关闭）" : "点击向此设备输出音频"
                                ) {
                                    if !session.deviceID.isEmpty {
                                        setAudioDeviceEnabled(session.deviceID, !audioEnabled)
                                    }
                                }

                                capabilityMicroButton(
                                    systemName: session.micEnabled ? (session.micMuted ? "mic.slash.fill" : "mic.fill") : "mic.slash",
                                    active: session.micEnabled && !session.micMuted,
                                    activeColor: Self.capMicColor,
                                    help: session.micEnabled ? "正在使用平板麦克风（点击关闭）" : "点击启用平板虚拟麦克风"
                                ) {
                                    toggleLinkMic(session.linkID)
                                }
                            }
                        }

                        Spacer(minLength: 4)

                        // Right-side 3-bar signal + live latency / USB
                        VStack(alignment: .trailing, spacing: 3) {
                            OinkSignalBars(
                                quality: session.signalBars,
                                activeColor: session.signalBars <= 1 ? StudioPalette.warning : StudioPalette.success
                            )
                            Text(session.latencyPillLabel)
                                .font(.system(size: 10, weight: .medium, design: .monospaced))
                                .monospacedDigit()
                                .foregroundStyle(StudioPalette.text3)
                                .lineLimit(1)
                        }
                    }
                    .padding(.horizontal, 10)
                    .padding(.vertical, 8.5)
                    .background(
                        RoundedRectangle(cornerRadius: 12, style: .continuous)
                            .fill(isSelected ? StudioPalette.well : (isHovered ? StudioPalette.hover : Color.clear))
                    )
                    .contentShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
                    .onTapGesture {
                        selectSessionRow(session)
                    }
                }
            }
            .onHover { setHover(rowHoverKey, $0) }
            .overlay {
                RightClickCaptureOverlay {
                    selectSessionRow(session)
                    model.hoveredDropdownRowID = nil
                    model.openDeviceMenuKey = menuKey
                }
            }
            .popover(isPresented: menuOpenBinding, arrowEdge: .trailing) {
                makeDeviceContextMenuView(
                    menuKey: menuKey,
                    deviceID: session.deviceID,
                    displayName: session.deviceName,
                    platform: session.platform,
                    allowed: paired?.allowed ?? true,
                    manualConnectOnly: paired?.manualConnectOnly ?? false,
                    preferredPosition: paired?.preferredPosition ?? session.position,
                    activeLinkID: session.linkID,
                    activeSession: session,
                    canReconnect: false
                )
            }

            if isRenaming && !sidebarCollapsed {
                inlineRenameRow(deviceID: session.deviceID)
            }
        }
    }

    private func selectSessionRow(_ session: ActiveDisplaySessionState) {
        model.topologyInteraction.selectedDevice = .session(session.linkID)
        if let match = state.topologyDisplays.first(where: { $0.linkID == session.linkID }) {
            model.topologyInteraction.selectedDisplayID = match.id
        }
        selectLink(session.linkID)
    }

    private func capabilityMicroButton(
        systemName: String,
        active: Bool,
        activeColor: Color,
        help: String,
        action: @escaping () -> Void
    ) -> some View {
        Button(action: action) {
            Image(systemName: systemName)
                .font(.system(size: 10.5, weight: .semibold))
                .foregroundStyle(active ? activeColor : StudioPalette.text3.opacity(0.55))
                .frame(width: 20, height: 20)
                .background(
                    RoundedRectangle(cornerRadius: 5.5, style: .continuous)
                        .fill(active ? activeColor.opacity(0.13) : Color.clear)
                )
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .help(help)
    }

    // MARK: - Pending Device Row

    func pendingDeviceRow(_ pending: PendingConnectDeviceState) -> some View {
        let paired = state.pairedDevices.first { $0.id == pending.id }
        let displayName = paired?.displayName ?? pending.name
        let platform = paired?.resolvedPlatform ?? pending.platform
        let hoverKey = "pending:\(pending.id)"
        let isHovered = (model.hoveredSidebarItemID == hoverKey)

        return Group {
            if sidebarCollapsed {
                Button {
                    connectPendingDevice(pending.id)
                } label: {
                    PlatformGlyph(platform: platform, active: false, dimmed: false, size: 20)
                        .frame(width: 40, height: 38)
                        .background(
                            RoundedRectangle(cornerRadius: 11, style: .continuous)
                                .fill(isHovered ? StudioPalette.hover : StudioPalette.well.opacity(0.6))
                        )
                        .contentShape(RoundedRectangle(cornerRadius: 11, style: .continuous))
                }
                .buttonStyle(.plain)
                .disabled(!state.serviceRunning)
                .help("连接 \(displayName)")
            } else {
                HStack(alignment: .center, spacing: 9) {
                    PlatformGlyph(platform: platform, active: false, dimmed: false, size: 20)

                    VStack(alignment: .leading, spacing: 2.5) {
                        Text(displayName)
                            .font(.system(size: 12.5, weight: .medium))
                            .foregroundStyle(StudioPalette.text)
                            .lineLimit(1)
                            .truncationMode(.tail)

                        Text("USB 已接入")
                            .font(.system(size: 10.5))
                            .foregroundStyle(StudioPalette.text3)
                            .lineLimit(1)
                    }

                    Spacer(minLength: 4)

                    Button("连接") {
                        connectPendingDevice(pending.id)
                    }
                    .buttonStyle(StudioPrimaryButtonStyle())
                    .disabled(!state.serviceRunning)
                }
                .padding(.horizontal, 10)
                .padding(.vertical, 8)
                .background(
                    RoundedRectangle(cornerRadius: 12, style: .continuous)
                        .fill(isHovered ? StudioPalette.hover : StudioPalette.well.opacity(0.5))
                )
            }
        }
        .onHover { setHover(hoverKey, $0) }
    }

    // MARK: - Offline Device Row (No trailing ···; Right-click opens Oink segmented menu)

    func offlineDeviceRow(_ device: PairedDevice) -> some View {
        let isManuallyDisconnected = state.manuallyDisconnectedDeviceIDs.contains(device.id)
        let isPassivelyDisconnected = state.passivelyDisconnectedDeviceIDs.contains(device.id)
        let isOnline = state.onlineDeviceIDs.contains(device.id) || isManuallyDisconnected || isPassivelyDisconnected
        let canReconnectThis = state.serviceRunning && device.allowed && isOnline
        let isRenaming = (model.renamingDeviceID == device.id)
        let menuKey = "dev:\(device.id)"
        let menuOpenBinding = Binding<Bool>(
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

        let subtitle: String = {
            if !device.allowed { return "已屏蔽" }
            if isManuallyDisconnected { return "已断开" }
            if isPassivelyDisconnected { return "连接中断" }
            if isOnline { return "USB 已接入" }
            return PairedDeviceStore.relativeTimeText(from: device.lastConnectedAt)
        }()

        let hoverKey = "offline:\(device.id)"
        let isHovered = (model.hoveredSidebarItemID == hoverKey)

        return VStack(spacing: 0) {
            Group {
                if sidebarCollapsed {
                    Button {
                        if canReconnectThis {
                            reconnectDevice(device.id)
                        } else {
                            model.openDeviceMenuKey = menuKey
                        }
                    } label: {
                        PlatformGlyph(platform: device.resolvedPlatform, active: false, dimmed: true, size: 20)
                            .frame(width: 40, height: 38)
                            .background(
                                RoundedRectangle(cornerRadius: 11, style: .continuous)
                                    .fill(isHovered ? StudioPalette.hover : Color.clear)
                            )
                            .contentShape(RoundedRectangle(cornerRadius: 11, style: .continuous))
                    }
                    .buttonStyle(.plain)
                    .help("\(device.displayName) · \(subtitle)（右键更多）")
                } else {
                    HStack(alignment: .center, spacing: 9) {
                        PlatformGlyph(platform: device.resolvedPlatform, active: false, dimmed: true, size: 20)

                        VStack(alignment: .leading, spacing: 2.5) {
                            Text(device.displayName)
                                .font(.system(size: 12.5, weight: .medium))
                                .foregroundStyle(StudioPalette.text2)
                                .lineLimit(1)
                                .truncationMode(.tail)

                            Text(subtitle)
                                .font(.system(size: 10.5))
                                .foregroundStyle(!device.allowed ? StudioPalette.warning : StudioPalette.text3)
                                .lineLimit(1)
                        }

                        Spacer(minLength: 4)

                        if canReconnectThis {
                            Button("连接") {
                                reconnectDevice(device.id)
                            }
                            .buttonStyle(StudioSecondaryButtonStyle())
                            .help("重新连接 \(device.displayName)")
                        } else if !device.allowed {
                            Image(systemName: "nosign")
                                .font(.system(size: 11, weight: .medium))
                                .foregroundStyle(StudioPalette.warning)
                        }
                    }
                    .padding(.horizontal, 10)
                    .padding(.vertical, 8)
                    .background(
                        RoundedRectangle(cornerRadius: 12, style: .continuous)
                            .fill(isHovered ? StudioPalette.hover : Color.clear)
                    )
                    .contentShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
                }
            }
            .onHover { setHover(hoverKey, $0) }
            .overlay {
                RightClickCaptureOverlay {
                    model.hoveredDropdownRowID = nil
                    model.openDeviceMenuKey = menuKey
                }
            }
            .popover(isPresented: menuOpenBinding, arrowEdge: .trailing) {
                makeDeviceContextMenuView(
                    menuKey: menuKey,
                    deviceID: device.id,
                    displayName: device.displayName,
                    platform: device.resolvedPlatform,
                    allowed: device.allowed,
                    manualConnectOnly: device.manualConnectOnly ?? false,
                    preferredPosition: device.preferredPosition,
                    activeLinkID: nil,
                    activeSession: nil,
                    canReconnect: canReconnectThis
                )
            }

            if isRenaming && !sidebarCollapsed {
                inlineRenameRow(deviceID: device.id)
            }
        }
    }

    // MARK: - Shared Oink Segmented Device Context Menu Builder

    func makeDeviceContextMenuView(
        menuKey: String,
        deviceID: String,
        displayName: String,
        platform: ClientPlatformKind,
        allowed: Bool,
        manualConnectOnly: Bool,
        preferredPosition: DisplayPosition?,
        activeLinkID: UInt64?,
        activeSession: ActiveDisplaySessionState?,
        canReconnect: Bool
    ) -> some View {
        let audioToTablet = !deviceID.isEmpty && state.audioTargetDeviceIDs.contains(deviceID)
        return OinkDeviceContextMenuView(
            model: model,
            menuKey: menuKey,
            deviceID: deviceID,
            deviceName: displayName,
            platform: platform,
            allowed: allowed,
            manualConnectOnly: manualConnectOnly,
            preferredPosition: preferredPosition,
            activeLinkID: activeLinkID,
            activeSession: activeSession,
            audioToTablet: audioToTablet,
            physicalDisplays: state.physicalDisplays,
            canReconnect: canReconnect,
            onSetLinkPosition: { linkID, pos in setLinkPosition(linkID, pos) },
            onSetLinkScalePreset: { linkID, preset in setLinkScalePreset(linkID, preset) },
            onSetLinkWorkMode: { linkID, mode in setLinkWorkMode(linkID, mode) },
            onSetLinkMirrorSource: { linkID, displayID in setLinkMirrorSource(linkID, displayID) },
            onSetAudioToTablet: { devID, toTablet in
                if !devID.isEmpty {
                    setAudioDeviceEnabled(devID, toTablet)
                }
            },
            onTogglePerformanceMonitor: { togglePerformanceMonitor() },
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
            TextField("设备名称", text: $model.renameDraft)
                .textFieldStyle(.plain)
                .font(.system(size: 11.5))
                .padding(.horizontal, 8)
                .padding(.vertical, 5)
                .background(
                    RoundedRectangle(cornerRadius: 8, style: .continuous)
                        .fill(StudioPalette.well)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: 8, style: .continuous)
                        .stroke(StudioPalette.line2, lineWidth: 1.0)
                )
                .onSubmit {
                    renameDevice(deviceID, model.renameDraft)
                    model.renamingDeviceID = nil
                }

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
        .padding(.horizontal, 8)
        .padding(.bottom, 8)
    }

    // MARK: - Add Device Mode (Left Sidebar + Right QR Well)

    var addDeviceSidebarContent: some View {
        let lan = state.lan
        let ipText = lan.localIp.isEmpty ? "未检测到私网 IP" : lan.localIp
        let pinText = lan.pinLocked ? "冷却中" : (lan.pin.isEmpty ? "------" : lan.pin)

        return ScrollView(.vertical, showsIndicators: false) {
            VStack(alignment: .leading, spacing: 14) {
                VStack(alignment: .leading, spacing: 4) {
                    Text("局域网无线配对")
                        .font(.system(size: 12.5, weight: .semibold))
                        .foregroundStyle(StudioPalette.text)
                    Text("同一 Wi-Fi 下扫码或输入配对码即可连接")
                        .font(.system(size: 11))
                        .foregroundStyle(StudioPalette.text3)
                }

                if !lan.enabled {
                    VStack(alignment: .leading, spacing: 10) {
                        Text("局域网无线连接未开启")
                            .font(.system(size: 12, weight: .medium))
                            .foregroundStyle(StudioPalette.warning)
                        Button("开启无线连接") {
                            setLanEnabled(true)
                        }
                        .buttonStyle(StudioPrimaryButtonStyle())
                    }
                    .padding(12)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .background(
                        RoundedRectangle(cornerRadius: 12, style: .continuous)
                            .fill(StudioPalette.warningWash)
                    )
                } else {
                    VStack(alignment: .leading, spacing: 10) {
                        addInfoRow(label: "局域网 IP", value: ipText)
                        if lan.localIps.count > 1 {
                            VStack(alignment: .leading, spacing: 5) {
                                ForEach(lan.localIps, id: \.self) { ip in
                                    let isSelected = (ip == lan.localIp)
                                    let tag = Self.lanIpTag(ip)
                                    Button {
                                        selectLanIp(ip)
                                    } label: {
                                        HStack(spacing: 6) {
                                            Text(tag)
                                                .font(.system(size: 9.5, weight: .semibold))
                                                .foregroundStyle(isSelected ? theme.accentDeepColor : StudioPalette.text3)
                                                .padding(.horizontal, 5)
                                                .padding(.vertical, 1.5)
                                                .background(
                                                    RoundedRectangle(cornerRadius: 4, style: .continuous)
                                                        .fill(isSelected ? theme.accentSoftColor : StudioPalette.well)
                                                )
                                            Text(ip)
                                                .font(.system(size: 10.5, weight: isSelected ? .semibold : .regular, design: .monospaced))
                                                .foregroundStyle(isSelected ? StudioPalette.text : StudioPalette.text2)
                                                .lineLimit(1)
                                            Spacer(minLength: 0)
                                        }
                                        .padding(.horizontal, 8)
                                        .padding(.vertical, 5)
                                        .background(
                                            RoundedRectangle(cornerRadius: 8, style: .continuous)
                                                .fill(isSelected ? StudioPalette.card : StudioPalette.card.opacity(0.45))
                                        )
                                        .overlay(
                                            RoundedRectangle(cornerRadius: 8, style: .continuous)
                                                .stroke(isSelected ? theme.accentColor : StudioPalette.line, lineWidth: isSelected ? 1.2 : 0.8)
                                        )
                                    }
                                    .buttonStyle(.plain)
                                }
                            }
                        }
                        addInfoRow(label: "监听端口", value: "\(lan.tcpPort)")
                        addInfoRow(label: "Bonjour", value: lan.bonjourStatus)
                    }
                    .padding(12)
                    .background(
                        RoundedRectangle(cornerRadius: 12, style: .continuous)
                            .fill(StudioPalette.well)
                    )

                    VStack(alignment: .leading, spacing: 8) {
                        HStack {
                            Text("6 位配对码")
                                .font(.system(size: 11, weight: .medium))
                                .foregroundStyle(StudioPalette.text3)
                            Spacer()
                            if lan.qrRemainingSeconds > 0 {
                                Text("\(lan.qrRemainingSeconds)s")
                                    .font(.system(size: 10.5, design: .monospaced))
                                    .monospacedDigit()
                                    .foregroundStyle(StudioPalette.text3)
                            }
                        }

                        Text(pinText)
                            .font(.system(size: 24, weight: .bold, design: .monospaced))
                            .tracking(3)
                            .foregroundStyle(lan.pinLocked ? StudioPalette.warning : theme.accentDeepColor)
                            .frame(maxWidth: .infinity, alignment: .center)
                            .padding(.vertical, 8)
                            .background(
                                RoundedRectangle(cornerRadius: 10, style: .continuous)
                                    .fill(StudioPalette.card)
                            )
                            .overlay(
                                RoundedRectangle(cornerRadius: 10, style: .continuous)
                                    .stroke(StudioPalette.line, lineWidth: 1.0)
                            )

                        Button {
                            refreshLanPairing()
                        } label: {
                            HStack(spacing: 5) {
                                Image(systemName: "arrow.clockwise")
                                    .font(.system(size: 11, weight: .semibold))
                                Text("刷新配对码")
                                    .font(.system(size: 12, weight: .medium))
                            }
                            .frame(maxWidth: .infinity)
                        }
                        .buttonStyle(StudioSecondaryButtonStyle())
                    }
                    .padding(12)
                    .background(
                        RoundedRectangle(cornerRadius: 12, style: .continuous)
                            .fill(StudioPalette.well)
                    )

                    if !lan.error.isEmpty {
                        Text(lan.error)
                            .font(.system(size: 11))
                            .foregroundStyle(StudioPalette.warning)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                }
            }
            .padding(.horizontal, 12)
            .padding(.top, 8)
            .padding(.bottom, 16)
        }
    }

    private static func lanIpTag(_ ip: String) -> String {
        let parts = ip.split(separator: ".").compactMap { Int($0) }
        if parts.count == 4 {
            if parts[0] == 100 && parts[1] >= 64 && parts[1] <= 127 {
                return "Tailscale"
            }
            if parts[0] == 10 || (parts[0] == 172 && parts[1] >= 16 && parts[1] <= 31) || (parts[0] == 192 && parts[1] == 168) {
                return "局域网"
            }
            if parts[0] == 169 && parts[1] == 254 {
                return "链路"
            }
        }
        return "私网"
    }

    private func addInfoRow(label: String, value: String) -> some View {
        HStack(spacing: 6) {
            Text(label)
                .font(.system(size: 11, weight: .medium))
                .foregroundStyle(StudioPalette.text3)
            Spacer(minLength: 4)
            Text(value)
                .font(.system(size: 11.5, weight: .semibold, design: .monospaced))
                .foregroundStyle(StudioPalette.text)
                .lineLimit(1)
                .truncationMode(.middle)
        }
    }

    var addDeviceCanvasPane: some View {
        let lan = state.lan
        let qrImage = lan.qrUri.isEmpty ? nil : Self.makePairingQrImage(from: lan.qrUri, size: 196)
        let addressText = lan.localIp.isEmpty ? "等待局域网就绪" : "\(lan.localIp):\(lan.tcpPort)"

        return VStack {
            Spacer(minLength: 12)

            VStack(spacing: 16) {
                if let qrImage, lan.enabled {
                    Image(nsImage: qrImage)
                        .interpolation(.none)
                        .resizable()
                        .frame(width: 196, height: 196)
                        .padding(14)
                        .background(Color.white)
                        .clipShape(RoundedRectangle(cornerRadius: 16, style: .continuous))
                        .shadow(color: Color.black.opacity(0.07), radius: 12, x: 0, y: 4)
                } else {
                    VStack(spacing: 10) {
                        Image(systemName: "qrcode")
                            .font(.system(size: 46, weight: .light))
                            .foregroundStyle(StudioPalette.text3)
                        Text(lan.enabled ? "正在生成配对二维码…" : "请先开启局域网无线连接")
                            .font(.system(size: 12.5, weight: .medium))
                            .foregroundStyle(StudioPalette.text2)
                    }
                    .frame(width: 224, height: 224)
                    .background(
                        RoundedRectangle(cornerRadius: 16, style: .continuous)
                            .fill(StudioPalette.card)
                    )
                    .overlay(
                        RoundedRectangle(cornerRadius: 16, style: .continuous)
                            .stroke(StudioPalette.line, lineWidth: 1.0)
                    )
                }

                VStack(spacing: 4) {
                    Text("使用平板端「桌伴副屏」扫描二维码")
                        .font(.system(size: 14, weight: .semibold))
                        .foregroundStyle(StudioPalette.text)
                    Text("\(addressText) · 接入 USB 数据线时自动切换有线直连")
                        .font(.system(size: 11.5, design: .monospaced))
                        .foregroundStyle(StudioPalette.text3)
                }

                HStack(spacing: 10) {
                    Button(model.copiedPairingPin ? "已复制配对码" : "复制配对码") {
                        guard !lan.pin.isEmpty else { return }
                        copyText(lan.pin)
                        model.copiedPairingPin = true
                        DispatchQueue.main.asyncAfter(deadline: .now() + 1.6) {
                            model.copiedPairingPin = false
                        }
                    }
                    .buttonStyle(StudioPrimaryButtonStyle())
                    .disabled(lan.pin.isEmpty || lan.pinLocked)

                    Button(model.copiedPairingUri ? "已复制链接" : "复制配对链接") {
                        let text = lan.qrUri.isEmpty ? addressText : lan.qrUri
                        copyText(text)
                        model.copiedPairingUri = true
                        DispatchQueue.main.asyncAfter(deadline: .now() + 1.6) {
                            model.copiedPairingUri = false
                        }
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())
                    .disabled(lan.qrUri.isEmpty && lan.localIp.isEmpty)
                }
            }
            .padding(28)
            .background(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .fill(StudioPalette.card)
            )
            .overlay(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .stroke(StudioPalette.line, lineWidth: 1.0)
            )

            Spacer(minLength: 12)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(
            RoundedRectangle(cornerRadius: StudioPalette.stageRadius, style: .continuous)
                .fill(StudioPalette.well)
        )
        .padding(.top, 4)
        .padding(.leading, 8)
        .padding(.trailing, 14)
        .padding(.bottom, 14)
    }

    static func makePairingQrImage(from text: String, size: CGFloat) -> NSImage? {
        let filter = CIFilter.qrCodeGenerator()
        filter.message = Data(text.utf8)
        filter.correctionLevel = "M"
        guard let outputImage = filter.outputImage else { return nil }
        let scale = max(4.0, ceil((size * 2.0) / max(1.0, outputImage.extent.width)))
        let scaled = outputImage.transformed(by: CGAffineTransform(scaleX: scale, y: scale))
        let context = CIContext(options: nil)
        guard let cgImage = context.createCGImage(scaled, from: scaled.extent) else { return nil }
        return NSImage(cgImage: cgImage, size: NSSize(width: size, height: size))
    }
}
