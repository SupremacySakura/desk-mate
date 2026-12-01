import AppKit
import SwiftUI

extension HostWindow {
    // MARK: - Overview Page (Canvas-First + Twin Flat Control Dock)

    var displayOverviewContent: some View {
        VStack(alignment: .leading, spacing: 14) {
            actionCalloutIfNeeded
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
                onSelectPosition: setPosition,
                onSelectSession: selectLink,
                onApplyLayout: applyDisplayLayout,
                onRefreshDisplays: refreshDisplays
            )

            if !state.activeSessions.isEmpty {
                activeSessionsSection
            }

            // 3-column live telemetry bar
            HStack(spacing: 0) {
                metricCell(
                    title: "实时帧率",
                    value: state.liveFps > 0 ? "\(state.liveFps)" : "—",
                    unit: state.liveFps > 0 ? "FPS" : "待机",
                    accent: streaming && state.liveFps > 0
                )

                Rectangle()
                    .fill(StudioPalette.softHairline)
                    .frame(width: 1.0, height: 34)

                metricCell(
                    title: "传输码率",
                    value: state.liveBitrateMbps > 0 ? String(format: "%.1f", state.liveBitrateMbps) : "—",
                    unit: state.liveBitrateMbps > 0 ? "Mbps" : "待机",
                    accent: false
                )

                Rectangle()
                    .fill(StudioPalette.softHairline)
                    .frame(width: 1.0, height: 34)

                metricCell(
                    title: "反向触控",
                    value: state.inputEnabled ? "\(state.inputEventCount)" : "关闭",
                    unit: state.inputEnabled ? "次事件" : "已禁用",
                    accent: false
                )
            }
            .padding(.vertical, 12)
            .background(StudioPalette.cardSurface)
            .clipShape(RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous))
            .overlay(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .stroke(StudioPalette.hairline, lineWidth: 1.0)
            )

            // Twin Flat Control Dock
            HStack(alignment: .top, spacing: 14) {
                // Left column: Video + Touch toggles + pipeline summary
                VStack(spacing: 0) {
                    controlToggleRow(
                        title: "画面推流",
                        subtitle: "编码发送扩展桌面至设备",
                        isOn: state.videoEnabled,
                        action: { setVideo(!state.videoEnabled) }
                    )

                    Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

                    controlToggleRow(
                        title: "平板触控回传",
                        subtitle: state.touchInputMode.displayName,
                        isOn: state.inputEnabled,
                        action: { setInput(!state.inputEnabled) }
                    )

                    Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

                    HStack(spacing: 10) {
                        Text("画面管线")
                            .font(.system(size: 11.5))
                            .foregroundStyle(StudioPalette.inkMuted)
                        Spacer()
                        Text(state.video)
                            .font(.system(size: 11.5, weight: .medium))
                            .foregroundStyle(streaming ? StudioPalette.ink : StudioPalette.inkSecondary)
                            .lineLimit(1)
                    }
                    .padding(.horizontal, 16)
                    .padding(.vertical, 10)
                }
                .frame(maxWidth: .infinity)
                .background(StudioPalette.cardSurface)
                .clipShape(RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous))
                .overlay(
                    RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                        .stroke(StudioPalette.hairline, lineWidth: 1.0)
                )

                // Right column: Position + Frame rate segments
                VStack(alignment: .leading, spacing: 14) {
                    VStack(alignment: .leading, spacing: 8) {
                        HStack {
                            Text(state.activeSessions.count > 1 ? "当前选中副屏方位" : "扩展方位")
                                .font(.system(size: 12.5, weight: .medium))
                                .foregroundStyle(StudioPalette.ink)
                            Spacer()
                            Text("主屏\(state.position.shortLabel)")
                                .font(.system(size: 11))
                                .foregroundStyle(StudioPalette.inkMuted)
                        }

                        HStack(spacing: 6) {
                            ForEach(DisplayPosition.allCases, id: \.self) { pos in
                                StudioSegmentOption(
                                    title: pos.shortLabel,
                                    active: state.position == pos,
                                    expand: true,
                                    action: { setDefaultPosition(pos) }
                                )
                            }
                        }
                    }

                    Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

                    HStack(spacing: 8) {
                        Text("输出帧率")
                            .font(.system(size: 12.5, weight: .medium))
                            .foregroundStyle(StudioPalette.ink)
                        Spacer()
                        Text(state.negotiatedRefreshLabel.isEmpty ? "由客户端设备控制" : "跟随客户端 · \(state.negotiatedRefreshLabel)")
                            .font(.system(size: 11))
                            .foregroundStyle(StudioPalette.inkMuted)
                            .lineLimit(1)
                    }
                }
                .padding(14)
                .frame(maxWidth: .infinity)
                .background(StudioPalette.cardSurface)
                .clipShape(RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous))
                .overlay(
                    RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                        .stroke(StudioPalette.hairline, lineWidth: 1.0)
                )
            }

            audioRoutingCard
        }
    }

    private var audioRoutingCard: some View {
        let hasSelectedDevice = state.activeSessions.contains { !$0.deviceID.isEmpty && state.audioTargetDeviceIDs.contains($0.deviceID) }
        return VStack(spacing: 0) {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    HStack(spacing: 8) {
                        Text("音频输出路由")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(StudioPalette.ink)
                        StudioStatusBadge(
                            text: state.audioActive ? (state.audioMuteHost ? "设备端播放 · 本机静音" : "设备端 + 本机同播") : "仅电脑本机",
                            tone: state.audioActive ? .accent : .neutral
                        )
                    }
                    Text("可单选或多选已连接设备同步播放电脑音频；全部取消勾选即恢复仅本机播放。")
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.inkMuted)
                }
                Spacer(minLength: 10)
                HStack(spacing: 8) {
                    Text("本机静音")
                        .font(.system(size: 12, weight: .medium))
                        .foregroundStyle(hasSelectedDevice ? StudioPalette.ink : StudioPalette.inkMuted)
                    StudioHairlineToggle(isOn: state.audioMuteHost) {
                        setAudioMuteHost(!state.audioMuteHost)
                    }
                    .opacity(hasSelectedDevice ? 1.0 : 0.45)
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11)

            if !state.activeSessions.isEmpty {
                Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)
                HStack(spacing: 8) {
                    ForEach(state.activeSessions) { session in
                        let enabled = !session.deviceID.isEmpty && state.audioTargetDeviceIDs.contains(session.deviceID)
                        Button {
                            if !session.deviceID.isEmpty {
                                setAudioDeviceEnabled(session.deviceID, !enabled)
                            }
                        } label: {
                            HStack(spacing: 6) {
                                Image(systemName: enabled ? "speaker.wave.2.fill" : "speaker.slash")
                                    .font(.system(size: 11, weight: .medium))
                                Text(session.deviceName)
                                    .font(.system(size: 11.5, weight: enabled ? .semibold : .regular))
                                    .lineLimit(1)
                            }
                            .foregroundStyle(enabled ? StudioPalette.accent : StudioPalette.inkSecondary)
                            .padding(.horizontal, 10)
                            .padding(.vertical, 6)
                            .background(
                                RoundedRectangle(cornerRadius: 8, style: .continuous)
                                    .fill(enabled ? StudioPalette.accentSoft : StudioPalette.subtleSurface)
                            )
                            .overlay(
                                RoundedRectangle(cornerRadius: 8, style: .continuous)
                                    .stroke(enabled ? StudioPalette.accentBorder : StudioPalette.softHairline, lineWidth: 1.0)
                            )
                        }
                        .buttonStyle(.plain)
                    }
                    Spacer(minLength: 0)
                }
                .padding(.horizontal, 16)
                .padding(.vertical, 10)
            }

            if let audioErr = state.audioError, !audioErr.isEmpty {
                Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)
                Text(audioErr)
                    .font(.system(size: 11))
                    .foregroundStyle(StudioPalette.warning)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, 16)
                    .padding(.vertical, 8)
                    .background(StudioPalette.warningWash)
            }
        }
        .background(StudioPalette.cardSurface)
        .clipShape(RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                .stroke(StudioPalette.hairline, lineWidth: 1.0)
        )
    }

    private var activeSessionsSection: some View {
        VStack(alignment: .leading, spacing: 8) {
            StudioSectionHeader(title: "在线副屏（\(state.activeSessions.count)）", detail: "点选或拖动拓扑块切换目标")

            VStack(spacing: 8) {
                ForEach(state.activeSessions) { session in
                    activeSessionCard(session)
                }
            }
        }
    }

    private func activeSessionCard(_ session: ActiveDisplaySessionState) -> some View {
        let isSelected = (state.selectedLinkID == session.linkID)
        let sessionTone: StudioTone = session.streaming ? .accent : (session.error != nil ? .warning : .positive)

        return HStack(spacing: 12) {
            StudioDeviceGlyph(active: session.streaming || isSelected, allowed: true, size: 32)

            VStack(alignment: .leading, spacing: 3) {
                HStack(spacing: 7) {
                    Text(session.deviceName)
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.ink)
                        .lineLimit(1)

                    StudioStatusBadge(text: session.badge, tone: sessionTone)

                    if isSelected && state.activeSessions.count > 1 {
                        Text("已选中")
                            .font(.system(size: 10, weight: .medium))
                            .foregroundStyle(StudioPalette.accent)
                            .padding(.horizontal, 6)
                            .padding(.vertical, 2)
                            .background(Capsule().fill(StudioPalette.accentSoft))
                    }
                }

                HStack(spacing: 8) {
                    if !session.streamSummary.isEmpty {
                        Text(session.streamSummary)
                            .font(.system(size: 11, design: .monospaced))
                            .foregroundStyle(StudioPalette.inkSecondary)
                    }
                    if session.streaming && session.liveFps > 0 {
                        Text(session.liveBitrateMbps > 0
                             ? String(format: "%d FPS · %.1f Mbps", session.liveFps, session.liveBitrateMbps)
                             : "\(session.liveFps) FPS")
                            .font(.system(size: 11, weight: .medium, design: .monospaced))
                            .monospacedDigit()
                            .foregroundStyle(StudioPalette.accent)
                    }
                    if let displayID = session.displayID {
                        Text("#\(displayID)")
                            .font(.system(size: 11, design: .monospaced))
                            .foregroundStyle(StudioPalette.inkMuted)
                    }
                }
            }

            Spacer(minLength: 8)

            HStack(spacing: 4) {
                ForEach(DisplayPosition.allCases, id: \.self) { pos in
                    let active = (session.position == pos)
                    Button {
                        setLinkPosition(session.linkID, pos)
                    } label: {
                        Text(pos.shortLabel)
                            .font(.system(size: 10.5, weight: .medium))
                            .foregroundStyle(active ? StudioPalette.accent : StudioPalette.inkSecondary)
                            .padding(.horizontal, 7)
                            .padding(.vertical, 4)
                            .background(
                                RoundedRectangle(cornerRadius: 7, style: .continuous)
                                    .fill(active ? StudioPalette.accentSoft : StudioPalette.subtleSurface)
                            )
                            .overlay(
                                RoundedRectangle(cornerRadius: 7, style: .continuous)
                                    .stroke(active ? StudioPalette.accentBorder : StudioPalette.softHairline, lineWidth: 1.0)
                            )
                    }
                    .buttonStyle(.plain)
                }
            }

            Button("断开") {
                disconnectLink(session.linkID)
            }
            .buttonStyle(StudioSecondaryButtonStyle())
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 10)
        .background(StudioPalette.cardSurface)
        .clipShape(RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                .stroke(isSelected ? StudioPalette.accentBorder : StudioPalette.hairline, lineWidth: isSelected ? 1.4 : 1.0)
        )
        .contentShape(Rectangle())
        .onTapGesture {
            selectLink(session.linkID)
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
            .overlay(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .stroke(StudioPalette.hairline, lineWidth: 1.0)
            )
        } else if hasBlocked, let blocked = state.blockedDeviceName {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("已阻止连接：\(blocked)")
                        .font(.system(size: 12.5, weight: .semibold))
                        .foregroundStyle(StudioPalette.ink)
                    Text("该设备已在「设备」列表中设为禁止连接。")
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.inkSecondary)
                }
                Spacer(minLength: 10)
                Button("前往设备列表") { model.page = .devices }
                    .buttonStyle(StudioSecondaryButtonStyle())
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12)
            .background(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .fill(StudioPalette.warningWash)
            )
            .overlay(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .stroke(StudioPalette.warningBorder, lineWidth: 1.0)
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
            .overlay(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .stroke(StudioPalette.warningBorder, lineWidth: 1.0)
            )
        } else if missingScreen || missingInput || state.canRetry {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text(missingScreen ? "需要屏幕录制权限" : (missingInput ? "需要辅助功能权限" : "连接维护"))
                        .font(.system(size: 12.5, weight: .semibold))
                        .foregroundStyle(StudioPalette.ink)

                    Text(
                        missingScreen
                        ? (state.needsRestart ? "如已在系统设置中勾选，请重新打开 DeskMate 使其生效。" : "DeskMate 需要截取扩展屏幕并编码传输至平板。")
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
                    .stroke((missingScreen || missingInput) ? StudioPalette.warningBorder : StudioPalette.hairline, lineWidth: 1.0)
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
                        model.page = .settings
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
            .overlay(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .stroke(StudioPalette.accentBorder, lineWidth: 1.0)
            )
        }
    }

    private func metricCell(title: String, value: String, unit: String, accent: Bool) -> some View {
        VStack(alignment: .leading, spacing: 3) {
            Text(title)
                .font(.system(size: 11))
                .foregroundStyle(StudioPalette.inkMuted)

            HStack(alignment: .firstTextBaseline, spacing: 4) {
                Text(value)
                    .font(.system(size: 20, weight: .semibold, design: .monospaced))
                    .monospacedDigit()
                    .foregroundStyle(accent ? StudioPalette.accent : StudioPalette.ink)
                Text(unit)
                    .font(.system(size: 11))
                    .foregroundStyle(StudioPalette.inkMuted)
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(.horizontal, 16)
    }
}
