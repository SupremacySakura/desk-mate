import AppKit
import SwiftUI

extension HostWindow {
    // MARK: - Home Sidebar (本机 / 在线 / 离线)

    private var offlinePairedDevices: [PairedDevice] {
        let pendingIDs = Set(state.pendingConnectDevices.map(\.id))
        return state.pairedDevices.filter {
            !state.connectedDeviceIDs.contains($0.id) && !pendingIDs.contains($0.id)
        }
    }

    var homeSidebarContent: some View {
        ScrollView(.vertical, showsIndicators: false) {
            VStack(alignment: .leading, spacing: 18) {
                // Local host section
                VStack(alignment: .leading, spacing: 6) {
                    Text("本机")
                        .font(.system(size: 11.5, weight: .medium))
                        .foregroundStyle(StudioPalette.inkMuted)
                        .padding(.horizontal, 10)

                    localHostDeviceRow
                }

                // Online client devices section
                if !state.activeSessions.isEmpty {
                    VStack(alignment: .leading, spacing: 6) {
                        HStack(spacing: 6) {
                            Text("在线")
                                .font(.system(size: 11.5, weight: .medium))
                                .foregroundStyle(StudioPalette.inkMuted)
                            Text("\(state.activeSessions.count)")
                                .font(.system(size: 11, design: .monospaced))
                                .monospacedDigit()
                                .foregroundStyle(StudioPalette.inkMuted)
                        }
                        .padding(.horizontal, 10)

                        VStack(spacing: 4) {
                            ForEach(state.activeSessions) { session in
                                onlineDeviceRow(session)
                            }
                        }
                    }
                }

                // Pending USB devices awaiting manual connect
                if !state.pendingConnectDevices.isEmpty {
                    VStack(alignment: .leading, spacing: 6) {
                        HStack(spacing: 6) {
                            Text("待连接设备")
                                .font(.system(size: 11.5, weight: .medium))
                                .foregroundStyle(StudioPalette.inkMuted)
                            Text("\(state.pendingConnectDevices.count)")
                                .font(.system(size: 11, design: .monospaced))
                                .monospacedDigit()
                                .foregroundStyle(StudioPalette.inkMuted)
                        }
                        .padding(.horizontal, 10)

                        VStack(spacing: 4) {
                            ForEach(state.pendingConnectDevices) { pending in
                                pendingDeviceRow(pending)
                            }
                        }
                    }
                }

                // Offline paired devices section
                if !offlinePairedDevices.isEmpty {
                    VStack(alignment: .leading, spacing: 6) {
                        HStack(spacing: 6) {
                            Text("离线")
                                .font(.system(size: 11.5, weight: .medium))
                                .foregroundStyle(StudioPalette.inkMuted)
                            Text("\(offlinePairedDevices.count)")
                                .font(.system(size: 11, design: .monospaced))
                                .monospacedDigit()
                                .foregroundStyle(StudioPalette.inkMuted)
                        }
                        .padding(.horizontal, 10)

                        VStack(spacing: 4) {
                            ForEach(offlinePairedDevices) { device in
                                offlineDeviceRow(device)
                            }
                        }
                    }
                }

                if state.activeSessions.isEmpty && state.pendingConnectDevices.isEmpty && offlinePairedDevices.isEmpty {
                    VStack(alignment: .leading, spacing: 4) {
                        Text("等待设备连接")
                            .font(.system(size: 12.5, weight: .medium))
                            .foregroundStyle(StudioPalette.inkSecondary)
                        Text("打开设备上的桌伴副屏，再接上 USB 数据线。")
                            .font(.system(size: 11))
                            .foregroundStyle(StudioPalette.inkMuted)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    .padding(.horizontal, 10)
                    .padding(.top, 4)
                }
            }
            .padding(.horizontal, 8)
            .padding(.top, 6)
            .padding(.bottom, 14)
        }
    }

    // MARK: - Home Right Canvas Pane (Minimalist Oink-style Topology)

    var homeCanvasPane: some View {
        VStack(alignment: .leading, spacing: 12) {
            actionCalloutIfNeeded
            updateCalloutIfNeeded
            audioErrorCalloutIfNeeded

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
                onApplyLayout: applyDisplayLayout,
                onRefreshDisplays: refreshDisplays
            )
            .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .padding(.top, 36)
        .padding(.leading, 12)
        .padding(.trailing, 16)
        .padding(.bottom, 16)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }

    @ViewBuilder
    private var audioErrorCalloutIfNeeded: some View {
        if let audioErr = state.audioError, !audioErr.isEmpty {
            HStack(spacing: 10) {
                StudioGlyph(name: "warning", size: 16)
                    .foregroundStyle(StudioPalette.warning)
                Text(audioErr)
                    .font(.system(size: 11.5))
                    .foregroundStyle(StudioPalette.ink)
                    .fixedSize(horizontal: false, vertical: true)
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 10)
            .background(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .fill(StudioPalette.warningWash)
            )
        }
    }

    @ViewBuilder
    private var actionCalloutIfNeeded: some View {
        let stopped = !state.serviceRunning
        let hasBlocked = (state.blockedDeviceName?.isEmpty == false) && !state.linked
        let hasManualDisconnect = !state.manuallyDisconnectedDeviceNames.isEmpty
        let hasPassiveDisconnect = !state.passivelyDisconnectedDeviceNames.isEmpty
        let missingScreen = !state.screenPermission
        let missingInput = state.inputEnabled && !state.inputPermission

        if stopped {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("串流服务当前处于停止状态")
                        .font(.system(size: 12.5, weight: .semibold))
                        .foregroundStyle(StudioPalette.ink)
                    Text("启动服务后将监听 USB 接入并按偏好创建虚拟显示器。")
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.inkSecondary)
                }
                Spacer(minLength: 10)
                Button("启动串流服务") { setServiceRunning(true) }
                    .buttonStyle(StudioPrimaryButtonStyle())
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12)
            .background(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .fill(StudioPalette.subtleSurface)
            )
        } else if hasBlocked, let blocked = state.blockedDeviceName {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("已阻止连接：\(blocked)")
                        .font(.system(size: 12.5, weight: .semibold))
                        .foregroundStyle(StudioPalette.ink)
                    Text("该设备已在左侧离线列表中设为禁止连接，可通过「更多」重新允许。")
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.inkSecondary)
                }
                Spacer(minLength: 10)
                Button("刷新设备") { refreshDevices() }
                    .buttonStyle(StudioSecondaryButtonStyle())
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12)
            .background(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .fill(StudioPalette.warningWash)
            )
        } else if !missingScreen && !missingInput && hasManualDisconnect {
            let names = state.manuallyDisconnectedDeviceNames.joined(separator: "、")
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("已手动断开连接：\(names)")
                        .font(.system(size: 12.5, weight: .semibold))
                        .foregroundStyle(StudioPalette.ink)
                    Text("USB 数据线仍已接入，点击「重新连接」即可恢复投屏，无需拔插数据线。")
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.inkSecondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
                Spacer(minLength: 10)
                Button("重新连接") { reconnectDevice(nil) }
                    .buttonStyle(StudioPrimaryButtonStyle())
                    .fixedSize()
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12)
            .background(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .fill(StudioPalette.cardSurface)
            )
            .overlay(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .stroke(StudioPalette.hairline, lineWidth: 1.0)
            )
        } else if !missingScreen && !missingInput && hasPassiveDisconnect {
            let names = state.passivelyDisconnectedDeviceNames.joined(separator: "、")
            let detail = (state.lastPassiveDisconnectError?.isEmpty == false) ? "（\(state.lastPassiveDisconnectError!)）" : ""
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("连接已意外断开：\(names)")
                        .font(.system(size: 12.5, weight: .semibold))
                        .foregroundStyle(StudioPalette.ink)
                    Text("USB 投屏会话已中断\(detail)，点击「重新连接」重新建立连接。")
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.inkSecondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
                Spacer(minLength: 10)
                Button("重新连接") { reconnectDevice(nil) }
                    .buttonStyle(StudioPrimaryButtonStyle())
                    .fixedSize()
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12)
            .background(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .fill(StudioPalette.warningWash)
            )
        } else if !missingScreen && !missingInput && state.faultKind != "none" && !state.faultTitle.isEmpty {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text(state.faultTitle)
                        .font(.system(size: 12.5, weight: .semibold))
                        .foregroundStyle(StudioPalette.ink)
                    Text(state.faultMessage)
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.inkSecondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
                Spacer(minLength: 10)
                HStack(spacing: 8) {
                    if state.faultAction == "copy_stop_command" && !state.faultStopCommand.isEmpty {
                        Button(model.copiedFaultStopCommand ? "已复制命令" : (state.faultActionLabel.isEmpty ? "复制停服命令" : state.faultActionLabel)) {
                            copyText(state.faultStopCommand)
                            model.copiedFaultStopCommand = true
                            DispatchQueue.main.asyncAfter(deadline: .now() + 1.8) {
                                model.copiedFaultStopCommand = false
                            }
                        }
                        .buttonStyle(StudioPrimaryButtonStyle())
                        .fixedSize()
                        Button("重试") { retry() }
                            .buttonStyle(StudioSecondaryButtonStyle())
                            .fixedSize()
                    } else if state.faultAction == "copy_diagnostic" {
                        Button(model.copiedFaultSummary ? "已复制摘要" : "复制诊断摘要") {
                            let summary = state.faultSummary.isEmpty ? state.diagnostic : state.faultSummary
                            copyText(summary)
                            model.copiedFaultSummary = true
                            DispatchQueue.main.asyncAfter(deadline: .now() + 1.8) {
                                model.copiedFaultSummary = false
                            }
                        }
                        .buttonStyle(StudioPrimaryButtonStyle())
                        .fixedSize()
                    } else {
                        Button(state.faultActionLabel.isEmpty ? "重新连接" : state.faultActionLabel) { retry() }
                            .buttonStyle(StudioPrimaryButtonStyle())
                            .fixedSize()
                    }
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12)
            .background(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .fill(state.faultIsWarning ? StudioPalette.warningWash : StudioPalette.cardSurface)
            )
            .overlay(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .stroke(state.faultIsWarning ? Color.clear : StudioPalette.hairline, lineWidth: 1.0)
            )
        } else if missingScreen || missingInput || state.canRetry {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text(missingScreen ? "需要屏幕录制权限" : (missingInput ? "需要辅助功能权限" : "连接维护"))
                        .font(.system(size: 12.5, weight: .semibold))
                        .foregroundStyle(StudioPalette.ink)

                    Text(
                        missingScreen
                        ? (state.needsRestart ? "如已在系统设置中勾选，请重新打开桌伴副屏使其生效。" : "桌伴副屏需要截取扩展屏幕并编码传输至平板。")
                        : (missingInput ? "开启触控回传需要辅助功能权限以注入鼠标与滚轮事件。" : "可手动重新握手 USB 通道并同步虚拟显示器。")
                    )
                    .font(.system(size: 11.5))
                    .foregroundStyle(StudioPalette.inkSecondary)
                    .fixedSize(horizontal: false, vertical: true)
                }

                Spacer(minLength: 10)

                HStack(spacing: 8) {
                    if missingScreen {
                        Button("授权屏幕录制") { openPermission(true) }
                            .buttonStyle(StudioPrimaryButtonStyle())
                            .fixedSize()
                    } else if missingInput {
                        Button("一键获取") { requestAccessibility(false) }
                            .buttonStyle(StudioPrimaryButtonStyle())
                            .fixedSize()
                        Button("重置旧授权") { requestAccessibility(true) }
                            .buttonStyle(StudioSecondaryButtonStyle())
                            .fixedSize()
                    }

                    if state.canRetry {
                        if !missingScreen && !missingInput {
                            Button("重新连接") { retry() }
                                .buttonStyle(StudioPrimaryButtonStyle())
                        } else {
                            Button("重试") { retry() }
                                .buttonStyle(StudioSecondaryButtonStyle())
                        }
                    }
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12)
            .background(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .fill((missingScreen || missingInput) ? StudioPalette.warningWash : StudioPalette.cardSurface)
            )
            .overlay(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .stroke((missingScreen || missingInput) ? Color.clear : StudioPalette.hairline, lineWidth: 1.0)
            )
        }
    }

    @ViewBuilder
    private var updateCalloutIfNeeded: some View {
        let u = state.update
        let active = (u.phase == .available || u.phase == .downloading ||
                      u.phase == .verifying || u.phase == .installing)
        if active {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 3) {
                    HStack(spacing: 8) {
                        Text(u.availableVersion.map { "发现新版本 v\($0)" } ?? "软件更新")
                            .font(.system(size: 12.5, weight: .semibold))
                            .foregroundStyle(StudioPalette.ink)
                        StudioStatusBadge(text: "v\(u.currentVersion) → v\(u.availableVersion ?? "")", tone: .accent)
                    }
                    Text(u.statusText)
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.inkSecondary)
                        .lineLimit(1)
                }

                Spacer(minLength: 10)

                if u.phase == .available {
                    Button("前往更新") {
                        model.settingsSection = .updates
                        model.rootMode = .settings
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())

                    Button("立即更新") {
                        installUpdate()
                    }
                    .buttonStyle(StudioPrimaryButtonStyle())
                } else {
                    Text("\(Int((u.progress * 100.0).rounded()))%")
                        .font(.system(size: 12, weight: .semibold, design: .monospaced))
                        .monospacedDigit()
                        .foregroundStyle(StudioPalette.accent)
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11)
            .background(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .fill(StudioPalette.accentSoft)
            )
        }
    }
}
