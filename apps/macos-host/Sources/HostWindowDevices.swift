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
