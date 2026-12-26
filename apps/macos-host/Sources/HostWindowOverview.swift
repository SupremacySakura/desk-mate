import AppKit
import SwiftUI

extension HostWindow {
    // MARK: - Home Sidebar (本机 / 在线 N / 待连接 / 离线 N)

    private var offlinePairedDevices: [PairedDevice] {
        let pendingIDs = Set(state.pendingConnectDevices.map(\.id))
        return state.pairedDevices.filter {
            !state.connectedDeviceIDs.contains($0.id) && !pendingIDs.contains($0.id)
        }
    }

    var homeSidebarContent: some View {
        ScrollView(.vertical, showsIndicators: false) {
            VStack(alignment: sidebarCollapsed ? .center : .leading, spacing: 14) {
                // Local host
                VStack(alignment: sidebarCollapsed ? .center : .leading, spacing: 4) {
                    if !sidebarCollapsed {
                        sectionHeaderLabel("本机")
                    }
                    localHostDeviceRow
                }

                // Online
                if !state.activeSessions.isEmpty {
                    VStack(alignment: sidebarCollapsed ? .center : .leading, spacing: 4) {
                        if !sidebarCollapsed {
                            sectionHeaderLabel("在线", count: state.activeSessions.count)
                        }
                        VStack(spacing: 3) {
                            ForEach(state.activeSessions) { session in
                                onlineDeviceRow(session)
                            }
                        }
                    }
                }

                // Pending
                if !state.pendingConnectDevices.isEmpty {
                    VStack(alignment: sidebarCollapsed ? .center : .leading, spacing: 4) {
                        if !sidebarCollapsed {
                            sectionHeaderLabel("待连接", count: state.pendingConnectDevices.count)
                        }
                        VStack(spacing: 3) {
                            ForEach(state.pendingConnectDevices) { pending in
                                pendingDeviceRow(pending)
                            }
                        }
                    }
                }

                // Offline
                if !offlinePairedDevices.isEmpty {
                    VStack(alignment: sidebarCollapsed ? .center : .leading, spacing: 4) {
                        if !sidebarCollapsed {
                            sectionHeaderLabel("离线", count: offlinePairedDevices.count)
                        }
                        VStack(spacing: 3) {
                            ForEach(offlinePairedDevices) { device in
                                offlineDeviceRow(device)
                            }
                        }
                    }
                }

                if !sidebarCollapsed && state.activeSessions.isEmpty && state.pendingConnectDevices.isEmpty && offlinePairedDevices.isEmpty {
                    VStack(alignment: .leading, spacing: 4) {
                        Text("等待设备连接")
                            .font(.system(size: 12, weight: .medium))
                            .foregroundStyle(StudioPalette.text2)
                        Text("插入 USB 或点击左下角「+」扫码配对")
                            .font(.system(size: 11))
                            .foregroundStyle(StudioPalette.text3)
                    }
                    .padding(.horizontal, 10)
                    .padding(.top, 4)
                }
            }
            .padding(.horizontal, sidebarCollapsed ? 6 : 8)
            .padding(.top, 4)
            .padding(.bottom, 12)
        }
    }

    private func sectionHeaderLabel(_ title: String, count: Int? = nil) -> some View {
        HStack(spacing: 5) {
            Text(title)
                .font(.system(size: 11, weight: .medium))
                .foregroundStyle(StudioPalette.text3)
            if let count {
                Text("\(count)")
                    .font(.system(size: 10.5, design: .monospaced))
                    .monospacedDigit()
                    .foregroundStyle(StudioPalette.text3)
            }
        }
        .padding(.horizontal, 10)
    }

    // MARK: - Home Right Canvas Pane (Oink Well + Simplified Banners)

    private var activeTopologySession: ActiveDisplaySessionState? {
        if let lid = state.selectedLinkID, let match = state.activeSessions.first(where: { $0.linkID == lid }) {
            return match
        }
        return state.activeSessions.first
    }

    var homeCanvasPane: some View {
        let rightClickedSession = state.activeSessions.first { "tile:\($0.linkID)" == model.openDeviceMenuKey }
        let tileMenuBinding = Binding<Bool>(
            get: { rightClickedSession != nil },
            set: { open in
                if !open, let key = model.openDeviceMenuKey, key.hasPrefix("tile:") {
                    model.openDeviceMenuKey = nil
                    model.hoveredDropdownRowID = nil
                }
            }
        )

        return VStack(alignment: .leading, spacing: 10) {
            compactBannerIfNeeded
            updateCalloutIfNeeded

            SpatialDisplayArrangerView(
                interaction: model.topologyInteraction,
                linked: state.linked,
                streaming: streaming,
                position: state.position,
                displays: state.topologyDisplays,
                sessions: state.activeSessions,
                selectedLinkID: state.selectedLinkID,
                autoVirtualDisplay: state.autoVirtualDisplay,
                sourceLabel: state.source,
                streamSummary: state.streamSummary,
                liveFps: state.liveFps,
                liveBitrateMbps: state.liveBitrateMbps,
                expandVertically: true,
                onSelectPosition: setPosition,
                onSelectSession: selectLink,
                onSelectScalePreset: setLinkScalePreset,
                onToggleMirror: {
                    if let target = activeTopologySession {
                        let nextMode: Int32 = (target.workMode == 3) ? 1 : 3
                        setLinkWorkMode(target.linkID, nextMode)
                    }
                },
                onOpenAddDevice: {
                    model.navMode = .add
                },
                onRightClickSession: { linkID in
                    selectLink(linkID)
                    model.hoveredDropdownRowID = nil
                    model.openDeviceMenuKey = "tile:\(linkID)"
                },
                onApplyLayout: applyDisplayLayout,
                onRefreshDisplays: refreshDisplays
            )
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .popover(isPresented: tileMenuBinding, arrowEdge: .bottom) {
                if let session = rightClickedSession {
                    let paired = state.pairedDevices.first { $0.id == session.deviceID }
                    makeDeviceContextMenuView(
                        menuKey: "tile:\(session.linkID)",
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
            }
        }
        .padding(.top, 4)
        .padding(.leading, 8)
        .padding(.trailing, 14)
        .padding(.bottom, 14)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }

    // MARK: - Simplified One-Line + One-Action Banner

    @ViewBuilder
    private var compactBannerIfNeeded: some View {
        let stopped = !state.serviceRunning
        let missingScreen = !state.screenPermission
        let missingInput = state.inputEnabled && !state.inputPermission
        let hasBlocked = (state.blockedDeviceName?.isEmpty == false) && !state.linked
        let hasManualDisconnect = !state.manuallyDisconnectedDeviceNames.isEmpty
        let hasPassiveDisconnect = !state.passivelyDisconnectedDeviceNames.isEmpty

        if stopped {
            oneLineBanner(
                tone: .neutral,
                text: "串流服务已停止",
                buttonTitle: "启动服务",
                primary: true
            ) { setServiceRunning(true) }
        } else if missingScreen {
            oneLineBanner(
                tone: .warning,
                text: state.needsRestart ? "屏幕录制已授权，请重启应用生效" : "需要屏幕录制权限以发送副屏画面",
                buttonTitle: "前往授权",
                primary: true
            ) { openPermission(true) }
        } else if missingInput {
            oneLineBanner(
                tone: .warning,
                text: "需要辅助功能权限以接收副屏触控",
                buttonTitle: "一键授权",
                primary: true
            ) { requestAccessibility(false) }
        } else if let audioErr = state.audioError, !audioErr.isEmpty {
            oneLineBanner(
                tone: .warning,
                text: audioErr,
                buttonTitle: "音频设置",
                primary: false
            ) {
                model.settingsSection = .audio
                model.scrollTargetSection = .audio
                model.navMode = .settings
            }
        } else if hasBlocked, let blocked = state.blockedDeviceName {
            oneLineBanner(
                tone: .warning,
                text: "已屏蔽设备「\(blocked)」（右键离线设备可允许）",
                buttonTitle: "刷新",
                primary: false
            ) { refreshDevices() }
        } else if hasManualDisconnect {
            oneLineBanner(
                tone: .neutral,
                text: "已断开 \(state.manuallyDisconnectedDeviceNames.joined(separator: "、"))",
                buttonTitle: "重新连接",
                primary: true
            ) { reconnectDevice(nil) }
        } else if hasPassiveDisconnect {
            oneLineBanner(
                tone: .warning,
                text: "与 \(state.passivelyDisconnectedDeviceNames.joined(separator: "、")) 连接中断",
                buttonTitle: "重新连接",
                primary: true
            ) { reconnectDevice(nil) }
        } else if state.faultKind != "none" && !state.faultTitle.isEmpty {
            if state.faultAction == "copy_stop_command" && !state.faultStopCommand.isEmpty {
                oneLineBanner(
                    tone: .warning,
                    text: state.faultTitle,
                    buttonTitle: model.copiedFaultStopCommand ? "已复制" : "复制停服命令",
                    primary: true
                ) {
                    copyText(state.faultStopCommand)
                    model.copiedFaultStopCommand = true
                    DispatchQueue.main.asyncAfter(deadline: .now() + 1.8) {
                        model.copiedFaultStopCommand = false
                    }
                }
            } else {
                oneLineBanner(
                    tone: state.faultIsWarning ? .warning : .neutral,
                    text: state.faultTitle,
                    buttonTitle: state.faultActionLabel.isEmpty ? "重新连接" : state.faultActionLabel,
                    primary: true
                ) { retry() }
            }
        } else if state.usbNet.installed && state.usbNet.needsUpgrade {
            oneLineBanner(
                tone: .warning,
                text: "内置 USB 网络共享组件有新版本（v\(UsbNetHelperManager.expectedVersion)）可更新",
                buttonTitle: state.usbNet.busy ? "更新中…" : "更新内置 USB 网络共享组件",
                primary: true
            ) { installUsbNetHelper() }
        } else if state.lan.usbTetherDeviceDetected && state.lan.usbIps.isEmpty && state.lan.usbTetherRndisDetected {
            if state.usbNet.tetherKitConflict {
                oneLineBanner(
                    tone: .warning,
                    text: "检测到第三方 \(state.usbNet.conflictProcess.isEmpty ? "TetherKit" : state.usbNet.conflictProcess) 正在占用 RNDIS 设备，内置服务已自动避让",
                    buttonTitle: "连接设置",
                    primary: false
                ) {
                    model.settingsSection = .network
                    model.scrollTargetSection = .network
                    model.navMode = .settings
                }
            } else if !state.usbNet.installed {
                oneLineBanner(
                    tone: .accent,
                    text: "检测到 RNDIS USB 网络共享，可一键启用内置后台服务自动建立高速直连（无需 TetherKit）",
                    buttonTitle: state.usbNet.busy ? "启用中…" : "启用内置 USB 网络共享",
                    primary: true
                ) { installUsbNetHelper() }
            } else if state.usbNet.needsUpgrade {
                oneLineBanner(
                    tone: .warning,
                    text: "内置 USB 网络共享组件有新版本可更新",
                    buttonTitle: state.usbNet.busy ? "更新中…" : "更新内置 USB 网络共享组件",
                    primary: true
                ) { installUsbNetHelper() }
            } else if !state.usbNet.enabled {
                oneLineBanner(
                    tone: .neutral,
                    text: "内置 USB 网络共享已暂停，开启后自动桥接 RNDIS 设备",
                    buttonTitle: "立即开启",
                    primary: true
                ) { setUsbNetEnabled(true) }
            } else {
                oneLineBanner(
                    tone: .neutral,
                    text: state.usbNet.lastError ?? (state.usbNet.statusMessage.isEmpty ? "正在为 RNDIS USB 网络共享分配地址…" : state.usbNet.statusMessage),
                    buttonTitle: "重新连接",
                    primary: false
                ) { reconnectUsbNetHelper() }
            }
        }
    }

    @ViewBuilder
    private var updateCalloutIfNeeded: some View {
        let u = state.update
        if u.hasVisibleUpdate {
            if u.phase == .available {
                HStack(spacing: 10) {
                    Circle()
                        .fill(StudioTone.accent.dot)
                        .frame(width: 7, height: 7)

                    Text("发现新版本 v\(u.availableVersion ?? "")")
                        .font(.system(size: 12, weight: .medium))
                        .foregroundStyle(StudioPalette.text)
                        .lineLimit(1)
                        .truncationMode(.tail)

                    Spacer(minLength: 8)

                    Button("跳过此版本") {
                        skipUpdate()
                    }
                    .buttonStyle(StudioFlatActionStyle())
                    .fixedSize()

                    Button("立即更新") {
                        installUpdate()
                    }
                    .buttonStyle(StudioPrimaryButtonStyle())
                    .fixedSize()
                }
                .padding(.horizontal, 14)
                .padding(.vertical, 9)
                .background(
                    RoundedRectangle(cornerRadius: 14, style: .continuous)
                        .fill(StudioTone.accent.background)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: 14, style: .continuous)
                        .stroke(StudioTone.accent.border, lineWidth: 1.0)
                )
            } else {
                oneLineBanner(
                    tone: .accent,
                    text: "\(u.statusText) (\(Int((u.progress * 100.0).rounded()))%)",
                    buttonTitle: "查看详情",
                    primary: false
                ) {
                    model.settingsSection = .system
                    model.scrollTargetSection = .system
                    model.navMode = .settings
                }
            }
        }
    }

    private func oneLineBanner(
        tone: StudioTone,
        text: String,
        buttonTitle: String,
        primary: Bool,
        action: @escaping () -> Void
    ) -> some View {
        HStack(spacing: 10) {
            Circle()
                .fill(tone.dot)
                .frame(width: 7, height: 7)

            Text(text)
                .font(.system(size: 12, weight: .medium))
                .foregroundStyle(StudioPalette.text)
                .lineLimit(1)
                .truncationMode(.tail)

            Spacer(minLength: 8)

            if primary {
                Button(buttonTitle, action: action)
                    .buttonStyle(StudioPrimaryButtonStyle())
                    .fixedSize()
            } else {
                Button(buttonTitle, action: action)
                    .buttonStyle(StudioSecondaryButtonStyle())
                    .fixedSize()
            }
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 9)
        .background(
            RoundedRectangle(cornerRadius: 14, style: .continuous)
                .fill(tone.background)
        )
        .overlay(
            RoundedRectangle(cornerRadius: 14, style: .continuous)
                .stroke(tone.border, lineWidth: 1.0)
        )
    }
}
