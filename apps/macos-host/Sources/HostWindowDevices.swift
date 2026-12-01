import AppKit
import SwiftUI

extension HostWindow {
    // MARK: - Paired Devices Page

    var devicesContent: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack(alignment: .center, spacing: 12) {
                VStack(alignment: .leading, spacing: 3) {
                    Text("已配对客户端设备")
                        .font(.system(size: 17, weight: .semibold))
                        .foregroundStyle(StudioPalette.ink)

                    Text("管理允许通过 USB 连接此 Mac 的平板或手机；关闭授权将禁止自动接管并立即断开会话。")
                        .font(.system(size: 12))
                        .foregroundStyle(StudioPalette.inkSecondary)
                        .fixedSize(horizontal: false, vertical: true)
                }

                Spacer(minLength: 12)

                StudioStatusBadge(
                    text: "\(state.pairedDevices.count) 台设备",
                    tone: state.pairedDevices.isEmpty ? .neutral : .positive
                )

                Button {
                    refreshDevices()
                } label: {
                    HStack(spacing: 5) {
                        Image(systemName: "arrow.clockwise")
                            .font(.system(size: 10.5, weight: .medium))
                        Text("刷新")
                    }
                }
                .buttonStyle(StudioSecondaryButtonStyle())
            }

            if state.pairedDevices.isEmpty {
                VStack(alignment: .leading, spacing: 6) {
                    Text("暂无已配对的客户端设备")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.ink)
                    Text("使用 USB 数据线连接平板并打开 DeskMate 后，设备会自动记录在这里；也可点击右上角「刷新」手动扫描已接入设备。")
                        .font(.system(size: 12))
                        .foregroundStyle(StudioPalette.inkMuted)
                        .lineSpacing(2.5)
                        .fixedSize(horizontal: false, vertical: true)
                }
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(18)
                .background(StudioPalette.cardSurface)
                .clipShape(RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous))
                .overlay(
                    RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                        .stroke(StudioPalette.hairline, lineWidth: 1.0)
                )
            } else {
                VStack(spacing: 10) {
                    ForEach(state.pairedDevices) { device in
                        pairedDeviceCard(device)
                    }
                }
            }
        }
    }

    private func pairedDeviceCard(_ device: PairedDevice) -> some View {
        let isConnected = state.connectedDeviceIDs.contains(device.id) || (state.connectedDeviceID == device.id)
        let isManuallyDisconnected = !isConnected && state.manuallyDisconnectedDeviceIDs.contains(device.id)
        let isPassivelyDisconnected = !isConnected && state.passivelyDisconnectedDeviceIDs.contains(device.id)
        let isOnline = state.onlineDeviceIDs.contains(device.id) || isConnected || isManuallyDisconnected || isPassivelyDisconnected
        let canReconnectThis = state.serviceRunning && device.allowed && !isConnected && isOnline
        let isRenaming = (model.renamingDeviceID == device.id)

        return VStack(spacing: 0) {
            HStack(spacing: 12) {
                StudioDeviceGlyph(active: isConnected, allowed: device.allowed, size: 36)

                VStack(alignment: .leading, spacing: 4) {
                    Text(device.displayName)
                        .font(.system(size: 13.5, weight: .medium))
                        .foregroundStyle(StudioPalette.ink)
                        .lineLimit(1)

                    HStack(spacing: 8) {
                        if isConnected {
                            StudioStatusBadge(text: "当前连接", tone: .accent)
                        } else if !device.allowed {
                            StudioStatusBadge(text: "已禁止连接", tone: .warning)
                        } else if isManuallyDisconnected {
                            StudioStatusBadge(text: "已手动断开", tone: .neutral)
                        } else if isPassivelyDisconnected {
                            StudioStatusBadge(text: "连接已断开", tone: .warning)
                        } else if isOnline {
                            StudioStatusBadge(text: "USB 已接入", tone: .positive)
                        } else {
                            StudioStatusBadge(text: "未接入", tone: .neutral)
                        }

                        if let prefPos = device.preferredPosition {
                            Text("默认\(prefPos.shortLabel)")
                                .font(.system(size: 10.5, weight: .medium))
                                .foregroundStyle(StudioPalette.inkSecondary)
                                .padding(.horizontal, 7)
                                .padding(.vertical, 2)
                                .background(Capsule().fill(StudioPalette.subtleSurface))
                        }

                        Text("最近连接 \(PairedDeviceStore.relativeTimeText(from: device.lastConnectedAt))")
                            .font(.system(size: 11.5))
                            .foregroundStyle(StudioPalette.inkMuted)
                            .lineLimit(1)
                            .fixedSize(horizontal: true, vertical: false)
                    }

                    if let resolution = device.lastResolution, !resolution.isEmpty {
                        Text(resolution)
                            .font(.system(size: 11, design: .monospaced))
                            .monospacedDigit()
                            .foregroundStyle(StudioPalette.inkMuted)
                            .lineLimit(1)
                    }
                }

                Spacer(minLength: 8)

                HStack(spacing: 10) {
                    if canReconnectThis {
                        Button("重新连接") {
                            reconnectDevice(device.id)
                        }
                        .buttonStyle(StudioPrimaryButtonStyle())
                        .fixedSize()
                    }

                    StudioHairlineToggle(isOn: device.allowed) {
                        setDeviceAllowed(device.id, !device.allowed)
                    }

                    Menu {
                        Menu("默认扩展方位") {
                            Button {
                                setDevicePreferredPosition(device.id, nil)
                            } label: {
                                if device.preferredPosition == nil {
                                    Label("自动分配空闲侧", systemImage: "checkmark")
                                } else {
                                    Text("自动分配空闲侧")
                                }
                            }
                            Divider()
                            ForEach(DisplayPosition.allCases, id: \.self) { pos in
                                Button {
                                    setDevicePreferredPosition(device.id, pos)
                                } label: {
                                    if device.preferredPosition == pos {
                                        Label(pos.label, systemImage: "checkmark")
                                    } else {
                                        Text(pos.label)
                                    }
                                }
                            }
                        }
                        if isConnected, let session = state.activeSessions.first(where: { $0.deviceID == device.id }) {
                            Button("断开当前连接") {
                                disconnectLink(session.linkID)
                            }
                        } else if canReconnectThis {
                            Button("重新连接") {
                                reconnectDevice(device.id)
                            }
                        }
                        Divider()
                        Button("重命名设备") {
                            model.renamingDeviceID = device.id
                            model.renameDraft = device.displayName
                        }
                        Button("复制设备标识") {
                            copyDeviceID(device.id)
                        }
                        Divider()
                        Button(role: .destructive) {
                            if model.renamingDeviceID == device.id {
                                model.renamingDeviceID = nil
                            }
                            removeDevice(device.id)
                        } label: {
                            Text("移除设备")
                        }
                    } label: {
                        Image(systemName: "ellipsis")
                            .font(.system(size: 12, weight: .medium))
                            .foregroundStyle(StudioPalette.inkSecondary)
                            .frame(width: 28, height: 28)
                            .background(
                                RoundedRectangle(cornerRadius: 8, style: .continuous)
                                    .fill(StudioPalette.subtleSurface)
                            )
                            .overlay(
                                RoundedRectangle(cornerRadius: 8, style: .continuous)
                                    .stroke(StudioPalette.hairline, lineWidth: 1.0)
                            )
                    }
                    .menuStyle(.borderlessButton)
                    .fixedSize()
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12)

            if isRenaming {
                Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

                HStack(spacing: 8) {
                    TextField("输入自定义设备名称（留空恢复默认）", text: $model.renameDraft)
                        .textFieldStyle(.plain)
                        .font(.system(size: 12))
                        .padding(.horizontal, 10)
                        .padding(.vertical, 6.5)
                        .background(
                            RoundedRectangle(cornerRadius: 9, style: .continuous)
                                .fill(StudioPalette.cardSurface)
                        )
                        .overlay(
                            RoundedRectangle(cornerRadius: 9, style: .continuous)
                                .stroke(StudioPalette.hairline, lineWidth: 1.0)
                        )

                    Button("保存") {
                        renameDevice(device.id, model.renameDraft)
                        model.renamingDeviceID = nil
                    }
                    .buttonStyle(StudioPrimaryButtonStyle())

                    Button("取消") {
                        model.renamingDeviceID = nil
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())
                }
                .padding(.horizontal, 16)
                .padding(.vertical, 10)
                .background(StudioPalette.subtleSurface)
            }
        }
        .background(StudioPalette.cardSurface)
        .clipShape(RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                .stroke(isConnected ? StudioPalette.accentBorder : StudioPalette.hairline, lineWidth: isConnected ? 1.4 : 1.0)
        )
    }
}
