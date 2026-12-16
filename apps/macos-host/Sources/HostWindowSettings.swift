import AppKit
import CoreImage
import CoreImage.CIFilterBuiltins
import SwiftUI

extension HostWindow {
    // MARK: - Settings Left Sidebar (Oink-style Category List)

    var settingsSidebarContent: some View {
        let backHover = (model.hoveredSidebarItemID == "settings:back")
        return VStack(alignment: .leading, spacing: 10) {
            Button {
                model.rootMode = .home
            } label: {
                HStack(spacing: 8) {
                    StudioGlyph(name: "back", size: 15)
                    Text("设置")
                        .font(.system(size: 14, weight: .semibold))
                        .tracking(-0.2)
                    Spacer(minLength: 0)
                }
                .foregroundStyle(StudioPalette.ink)
                .padding(.horizontal, 12)
                .padding(.vertical, 6)
                .background(
                    RoundedRectangle(cornerRadius: 9, style: .continuous)
                        .fill(backHover ? StudioPalette.rowHover : Color.clear)
                )
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .padding(.horizontal, 8)
            .onHover { hovering in
                model.hoveredSidebarItemID = hovering ? "settings:back" : (model.hoveredSidebarItemID == "settings:back" ? nil : model.hoveredSidebarItemID)
            }

            ScrollView(.vertical, showsIndicators: false) {
                VStack(spacing: 3) {
                    ForEach(SettingsSection.allCases) { section in
                        let active = (model.settingsSection == section)
                        let itemHoverKey = "settings:\(section.rawValue)"
                        let hovered = (model.hoveredSidebarItemID == itemHoverKey)
                        Button {
                            model.settingsSection = section
                        } label: {
                            HStack(spacing: 10) {
                                StudioGlyph(name: section.glyphName, size: 18)
                                    .foregroundStyle(active ? StudioPalette.ink : StudioPalette.inkSecondary)
                                    .frame(width: 20, alignment: .center)

                                Text(section.rawValue)
                                    .font(.system(size: 13, weight: active ? .semibold : .regular))
                                    .foregroundStyle(active ? StudioPalette.ink : StudioPalette.inkSecondary)

                                Spacer(minLength: 0)
                            }
                            .padding(.horizontal, 12)
                            .padding(.vertical, 8.5)
                            .background(
                                RoundedRectangle(cornerRadius: 10, style: .continuous)
                                    .fill(active ? StudioPalette.subtleSurface : (hovered ? StudioPalette.rowHover : Color.clear))
                            )
                            .contentShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
                        }
                        .buttonStyle(.plain)
                        .onHover { hovering in
                            model.hoveredSidebarItemID = hovering ? itemHoverKey : (model.hoveredSidebarItemID == itemHoverKey ? nil : model.hoveredSidebarItemID)
                        }
                    }
                }
                .padding(.horizontal, 10)
                .padding(.bottom, 12)
            }
        }
        .padding(.top, 2)
    }

    // MARK: - Settings Right Detail Pane

    var settingsDetailPane: some View {
        ScrollView(.vertical, showsIndicators: false) {
            VStack(alignment: .leading, spacing: 16) {
                Text(model.settingsSection.rawValue)
                    .font(.system(size: 18, weight: .semibold))
                    .tracking(-0.3)
                    .foregroundStyle(StudioPalette.ink)

                switch model.settingsSection {
                case .general:
                    VStack(spacing: 14) {
                        generalSettingsCard
                        lanSettingsCard
                    }
                case .display:
                    displaySettingsCard
                case .touch:
                    touchInputCard
                case .audio:
                    audioSettingsCard
                case .permissions:
                    permissionsSettingsCard
                case .updates:
                    updateSettingsCard
                case .diagnostics:
                    diagnosticsContent
                }
            }
            .frame(maxWidth: 720, alignment: .leading)
            .padding(.horizontal, 28)
            .padding(.top, 38)
            .padding(.bottom, 24)
            .frame(maxWidth: .infinity, alignment: .top)
        }
    }

    // MARK: - 1. General

    private var generalSettingsCard: some View {
        VStack(spacing: 0) {
            controlToggleRow(
                title: "登录时打开桌伴副屏",
                subtitle: state.loginItemSummary.isEmpty ? "配置 macOS 登录项，登录系统时自动启动应用。" : state.loginItemSummary,
                isOn: state.launchAtLogin,
                action: { setLaunchAtLogin(!state.launchAtLogin) }
            )

            if state.loginItemNeedsApproval || (state.loginItemError?.isEmpty == false) {
                Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

                HStack(spacing: 10) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(state.loginItemNeedsApproval ? "需要在系统登录项中批准" : "登录项注册错误")
                            .font(.system(size: 12, weight: .semibold))
                            .foregroundStyle(StudioPalette.ink)

                        if let err = state.loginItemError, !err.isEmpty {
                            Text(err)
                                .font(.system(size: 11, design: .monospaced))
                                .foregroundStyle(StudioPalette.inkSecondary)
                                .fixedSize(horizontal: false, vertical: true)
                        }
                    }

                    Spacer(minLength: 8)

                    Button("打开登录项设置") {
                        openLoginItemsSettings()
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())
                }
                .padding(.horizontal, 16)
                .padding(.vertical, 10)
                .background(StudioPalette.warningWash)
            }

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            controlToggleRow(
                title: "打开应用后自动启动服务",
                subtitle: "与上方登录项同时开启后，登录 Mac 即可自动提供 USB 扩展串流服务。",
                isOn: state.autoStartService,
                action: { setAutoStartService(!state.autoStartService) }
            )

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            controlToggleRow(
                title: "插入设备时自动连接",
                subtitle: "关闭后插入平板仅在左侧显示为待连接设备，不会自动唤起平板端应用，避免打断充电或文件传输。",
                isOn: state.autoConnectOnPlug,
                action: { setAutoConnectOnPlug(!state.autoConnectOnPlug) }
            )

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            controlToggleRow(
                title: "跨端剪贴板同步（纯 USB）",
                subtitle: "自动双向同步纯文本剪贴板，无需网络权限（仅支持 UTF-8 纯文本，上限 64 KB）。",
                isOn: state.clipboardSyncEnabled,
                action: { setClipboardSyncEnabled(!state.clipboardSyncEnabled) }
            )

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    HStack(spacing: 8) {
                        Text("当前串流服务")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(StudioPalette.ink)

                        StudioStatusBadge(
                            text: state.serviceRunning ? "运行中" : "已停止",
                            tone: state.serviceRunning ? .positive : .neutral
                        )
                    }

                    Text(state.serviceRunning ? "正在监听 USB 平板连接并管理虚拟显示器" : "服务已停止，不会自动接管 USB 设备")
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.inkMuted)
                }

                Spacer(minLength: 10)

                if state.serviceRunning {
                    Button("停止服务") { setServiceRunning(false) }
                        .buttonStyle(StudioSecondaryButtonStyle())
                } else {
                    Button("启动服务") { setServiceRunning(true) }
                        .buttonStyle(StudioPrimaryButtonStyle())
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11)
        }
        .background(StudioPalette.cardSurface)
        .clipShape(RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                .stroke(StudioPalette.hairline, lineWidth: 1.0)
        )
    }

    private var lanSettingsCard: some View {
        let lan = state.lan
        let qrImage = lan.qrUri.isEmpty ? nil : Self.makeQrCodeImage(from: lan.qrUri)
        let addressText = lan.localIp.isEmpty ? "未检测到局域网私网 IP" : "\(lan.localIp):\(lan.tcpPort)"
        return VStack(spacing: 0) {
            controlToggleRow(
                title: "局域网无线连接",
                subtitle: "在同一私网 Wi-Fi 下通过加密 TCP 控制与 UDP/RS-FEC 传输副屏画面（同一设备插入 USB 时自动优先走有线）。",
                isOn: lan.enabled,
                action: { setLanEnabled(!lan.enabled) }
            )

            if lan.enabled {
                Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

                HStack(alignment: .top, spacing: 16) {
                    VStack(alignment: .leading, spacing: 8) {
                        HStack(spacing: 8) {
                            Text("本机私网地址")
                                .font(.system(size: 12, weight: .medium))
                                .foregroundStyle(StudioPalette.inkSecondary)
                            Text(addressText)
                                .font(.system(size: 12, weight: .semibold, design: .monospaced))
                                .foregroundStyle(StudioPalette.ink)
                            StudioStatusBadge(
                                text: lan.running ? "监听中" : "未运行",
                                tone: lan.running ? .positive : .neutral
                            )
                        }

                        HStack(spacing: 8) {
                            Text("6 位配对码")
                                .font(.system(size: 12, weight: .medium))
                                .foregroundStyle(StudioPalette.inkSecondary)
                            Text(lan.pinLocked ? "错误过多，冷却中" : (lan.pin.isEmpty ? "------" : lan.pin))
                                .font(.system(size: 14, weight: .semibold, design: .monospaced))
                                .foregroundStyle(lan.pinLocked ? StudioPalette.warning : StudioPalette.accent)
                            Button("刷新配对码") {
                                refreshLanPairing()
                            }
                            .buttonStyle(StudioSecondaryButtonStyle())
                        }

                        Text(lan.bonjourStatus)
                            .font(.system(size: 11))
                            .foregroundStyle(StudioPalette.inkMuted)
                            .fixedSize(horizontal: false, vertical: true)

                        if !lan.error.isEmpty {
                            Text(lan.error)
                                .font(.system(size: 11))
                                .foregroundStyle(StudioPalette.warning)
                                .fixedSize(horizontal: false, vertical: true)
                        }
                    }

                    Spacer(minLength: 8)

                    if let qrImage {
                        VStack(spacing: 4) {
                            Image(nsImage: qrImage)
                                .interpolation(.none)
                                .resizable()
                                .frame(width: 96, height: 96)
                                .padding(6)
                                .background(Color.white)
                                .clipShape(RoundedRectangle(cornerRadius: 8, style: .continuous))
                                .overlay(
                                    RoundedRectangle(cornerRadius: 8, style: .continuous)
                                        .stroke(StudioPalette.hairline, lineWidth: 1.0)
                                )
                            Text(lan.qrRemainingSeconds > 0 ? "离线二维码 (\(lan.qrRemainingSeconds)s)" : "离线二维码已过期")
                                .font(.system(size: 10.5, design: .monospaced))
                                .foregroundStyle(StudioPalette.inkMuted)
                        }
                    }
                }
                .padding(.horizontal, 16)
                .padding(.vertical, 12)

                Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

                HStack(spacing: 12) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text("已信任无线设备（\(lan.trustedCount) 台）")
                            .font(.system(size: 12.5, weight: .medium))
                            .foregroundStyle(StudioPalette.ink)
                        Text("清除后所有设备下次无线连接需要重新扫码或输入 6 位配对码。")
                            .font(.system(size: 11))
                            .foregroundStyle(StudioPalette.inkMuted)
                    }
                    Spacer(minLength: 8)
                    Button("清除信任设备") {
                        clearLanTrustedDevices()
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())
                    .disabled(lan.trustedCount == 0)
                }
                .padding(.horizontal, 16)
                .padding(.vertical, 11)
            }
        }
        .background(StudioPalette.cardSurface)
        .clipShape(RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                .stroke(StudioPalette.hairline, lineWidth: 1.0)
        )
    }

    private static func makeQrCodeImage(from text: String) -> NSImage? {
        let filter = CIFilter.qrCodeGenerator()
        filter.message = Data(text.utf8)
        filter.correctionLevel = "M"
        guard let outputImage = filter.outputImage else { return nil }
        let scaled = outputImage.transformed(by: CGAffineTransform(scaleX: 6, y: 6))
        let context = CIContext(options: nil)
        guard let cgImage = context.createCGImage(scaled, from: scaled.extent) else { return nil }
        return NSImage(cgImage: cgImage, size: NSSize(width: 96, height: 96))
    }

    // MARK: - 2. Display & Layout

    private var displaySettingsCard: some View {
        VStack(spacing: 0) {
            controlToggleRow(
                title: "画面推流",
                subtitle: "编码发送扩展桌面至已连接设备（当前状态：\(state.video)）",
                isOn: state.videoEnabled,
                action: { setVideo(!state.videoEnabled) }
            )

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            controlToggleRow(
                title: "自动匹配设备生成虚拟屏",
                subtitle: "连接时读取平板比例创建 HiDPI 扩展屏，断开后自动销毁",
                isOn: state.autoVirtualDisplay,
                action: { setAutoVirtual(!state.autoVirtualDisplay) }
            )

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            controlToggleRow(
                title: "拔插自动恢复副屏窗口",
                subtitle: state.inputPermission
                    ? "重新连接并恢复虚拟副屏后，自动将原副屏窗口还原至相对位置与尺寸"
                    : "需开启辅助功能权限以自动归位窗口（无权限时将静默跳过）",
                isOn: state.windowSnapbackEnabled,
                action: { setWindowSnapbackEnabled(!state.windowSnapbackEnabled) }
            )

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            VStack(alignment: .leading, spacing: 8) {
                HStack(spacing: 8) {
                    Text("默认扩展位置")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.ink)
                    Spacer(minLength: 8)
                    Text("相对 Mac 主屏的对齐方向")
                        .font(.system(size: 11))
                        .foregroundStyle(StudioPalette.inkMuted)
                }

                StudioSegmentBar {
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
            .padding(.horizontal, 18)
            .padding(.vertical, 12.5)

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("输出帧率")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.ink)
                    Text("在客户端设备「桌伴副屏」设置中切换目标帧率")
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.inkMuted)
                }
                Spacer(minLength: 8)
                Text(state.negotiatedRefreshLabel.isEmpty ? "跟随客户端" : "跟随客户端 · \(state.negotiatedRefreshLabel)")
                    .font(.system(size: 11.5, design: .monospaced))
                    .foregroundStyle(StudioPalette.inkSecondary)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11)

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            idleFrameRateSettingsSection

            if !state.autoVirtualDisplay {
                Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

                VStack(alignment: .leading, spacing: 8) {
                    HStack {
                        Text(state.fixedSource ? "固定输出显示源" : "选择现有物理 / 虚拟显示器")
                            .font(.system(size: 12.5, weight: .medium))
                            .foregroundStyle(StudioPalette.ink)
                        Spacer()
                        Text(state.source)
                            .font(.system(size: 11.5, design: .monospaced))
                            .foregroundStyle(StudioPalette.inkSecondary)
                    }

                    if !state.fixedSource && !state.choices.isEmpty {
                        VStack(spacing: 6) {
                            ForEach(state.choices) { choice in
                                let selected = (state.selected == choice.id)
                                Button {
                                    chooseSource(choice.id)
                                } label: {
                                    HStack(spacing: 8) {
                                        Circle()
                                            .fill(selected ? StudioPalette.accent : Color.clear)
                                            .frame(width: 7, height: 7)
                                            .overlay(
                                                Circle()
                                                    .stroke(selected ? StudioPalette.accent : StudioPalette.inkMuted, lineWidth: 1.0)
                                            )

                                        Text(choice.title)
                                            .font(.system(size: 12, weight: selected ? .medium : .regular))
                                            .foregroundStyle(selected ? StudioPalette.accent : StudioPalette.ink)

                                        Spacer()

                                        if selected {
                                            Text("当前使用")
                                                .font(.system(size: 11, weight: .medium))
                                                .foregroundStyle(StudioPalette.accent)
                                        }
                                    }
                                    .padding(.horizontal, 12)
                                    .padding(.vertical, 8)
                                    .background(
                                        RoundedRectangle(cornerRadius: StudioPalette.cornerRadius, style: .continuous)
                                            .fill(selected ? StudioPalette.accentSoft : StudioPalette.subtleSurface)
                                    )
                                    .overlay(
                                        RoundedRectangle(cornerRadius: StudioPalette.cornerRadius, style: .continuous)
                                            .stroke(selected ? StudioPalette.accentBorder : StudioPalette.softHairline, lineWidth: 1.0)
                                    )
                                    .contentShape(Rectangle())
                                }
                                .buttonStyle(.plain)
                            }
                        }
                    }
                }
                .padding(.horizontal, 16)
                .padding(.vertical, 12)
            }
        }
        .background(StudioPalette.cardSurface)
        .clipShape(RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                .stroke(StudioPalette.hairline, lineWidth: 1.0)
        )
    }

    private var idleFrameRateSettingsSection: some View {
        let policy = state.idleFrameRatePolicy.normalized
        let isCustom = policy.isCustomFixed
        let isOff = (policy == .off)
        let currentNumeric = policy.fixedFpsValue ?? 60
        let parsedDraft = Int(model.customIdleFpsDraft.trimmingCharacters(in: .whitespacesAndNewlines))
        let canApplyDraft: Bool = {
            guard let parsedDraft else { return false }
            let target = IdleFrameRatePolicy.fixedClamped(parsedDraft)
            return target != policy
        }()

        return VStack(alignment: .leading, spacing: 9) {
            HStack(spacing: 8) {
                Text("屏幕不活跃帧率")
                    .font(.system(size: 13, weight: .medium))
                    .foregroundStyle(StudioPalette.ink)

                Spacer(minLength: 8)

                Text(policy.badgeLabel)
                    .font(.system(size: 11, weight: .medium, design: .monospaced))
                    .monospacedDigit()
                    .foregroundStyle(isOff ? StudioPalette.inkSecondary : StudioPalette.accent)
                    .lineLimit(1)
                    .padding(.horizontal, 9)
                    .padding(.vertical, 3.5)
                    .background(
                        Capsule()
                            .fill(isOff ? StudioPalette.subtleSurface : StudioPalette.accentSoft)
                    )
            }

            StudioSegmentBar {
                StudioSegmentOption(
                    title: "关闭",
                    active: policy == .off,
                    expand: true,
                    action: { setIdleFrameRatePolicy(.off) }
                )
                ForEach(IdleFrameRatePolicy.presetValues, id: \.self) { fps in
                    StudioSegmentOption(
                        title: "\(fps)",
                        active: policy == .fixed(fps),
                        expand: true,
                        action: { setIdleFrameRatePolicy(.fixed(fps)) }
                    )
                }
                StudioSegmentOption(
                    title: "跟随",
                    active: policy == .matchTarget,
                    expand: true,
                    action: { setIdleFrameRatePolicy(.matchTarget) }
                )
            }

            HStack(spacing: 8) {
                Text("自定义 (1–120 FPS)")
                    .font(.system(size: 12, weight: isCustom ? .medium : .regular))
                    .foregroundStyle(isCustom ? StudioPalette.ink : StudioPalette.inkSecondary)
                    .lineLimit(1)

                Spacer(minLength: 8)

                HStack(spacing: 6) {
                    let atMin = (policy == .fixed(IdleFrameRatePolicy.minFixedFps))
                    let atMax = (policy == .fixed(IdleFrameRatePolicy.maxFixedFps))

                    Button {
                        let next = max(IdleFrameRatePolicy.minFixedFps, currentNumeric - 1)
                        setIdleFrameRatePolicy(.fixed(next))
                    } label: {
                        Text("-")
                            .font(.system(size: 13, weight: .medium, design: .monospaced))
                            .foregroundStyle(StudioPalette.ink)
                            .frame(width: 26, height: 26)
                            .background(
                                RoundedRectangle(cornerRadius: 8, style: .continuous)
                                    .fill(StudioPalette.subtleSurface)
                            )
                            .overlay(
                                RoundedRectangle(cornerRadius: 8, style: .continuous)
                                    .stroke(StudioPalette.hairline, lineWidth: 1.0)
                            )
                            .contentShape(RoundedRectangle(cornerRadius: 8, style: .continuous))
                    }
                    .buttonStyle(.plain)
                    .disabled(atMin)
                    .opacity(atMin ? 0.4 : 1.0)
                    .accessibilityLabel("降低自定义不活跃帧率")

                    TextField("60", text: $model.customIdleFpsDraft)
                        .textFieldStyle(.plain)
                        .multilineTextAlignment(.center)
                        .font(.system(size: 12, weight: isCustom ? .semibold : .medium, design: .monospaced))
                        .monospacedDigit()
                        .foregroundStyle(isCustom ? StudioPalette.accent : StudioPalette.ink)
                        .frame(width: 52, height: 26)
                        .background(
                            RoundedRectangle(cornerRadius: 8, style: .continuous)
                                .fill(isCustom ? StudioPalette.accentSoft : StudioPalette.subtleSurface)
                        )
                        .overlay(
                            RoundedRectangle(cornerRadius: 8, style: .continuous)
                                .stroke(isCustom ? StudioPalette.accentBorder : StudioPalette.hairline, lineWidth: 1.0)
                        )
                        .onAppear {
                            syncCustomIdleFpsDraft(for: policy)
                        }
                        .onChange(of: state.idleFrameRatePolicy) { _, newPolicy in
                            syncCustomIdleFpsDraft(for: newPolicy)
                        }
                        .onSubmit {
                            commitCustomIdleFpsDraft()
                        }

                    Button {
                        let next = min(IdleFrameRatePolicy.maxFixedFps, currentNumeric + 1)
                        setIdleFrameRatePolicy(.fixed(next))
                    } label: {
                        Text("+")
                            .font(.system(size: 13, weight: .medium, design: .monospaced))
                            .foregroundStyle(StudioPalette.ink)
                            .frame(width: 26, height: 26)
                            .background(
                                RoundedRectangle(cornerRadius: 8, style: .continuous)
                                    .fill(StudioPalette.subtleSurface)
                            )
                            .overlay(
                                RoundedRectangle(cornerRadius: 8, style: .continuous)
                                    .stroke(StudioPalette.hairline, lineWidth: 1.0)
                            )
                            .contentShape(RoundedRectangle(cornerRadius: 8, style: .continuous))
                    }
                    .buttonStyle(.plain)
                    .disabled(atMax)
                    .opacity(atMax ? 0.4 : 1.0)
                    .accessibilityLabel("提高自定义不活跃帧率")

                    Button("应用") {
                        commitCustomIdleFpsDraft()
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())
                    .disabled(!canApplyDraft)
                }
            }
            .animation(.easeOut(duration: 0.16), value: isCustom)

            Text("画面静止时自动补帧以维持流畅度；实际不会超过当前副屏刷新率，设为较高帧率会略增功耗。")
                .font(.system(size: 11.5))
                .foregroundStyle(StudioPalette.inkMuted)
                .fixedSize(horizontal: false, vertical: true)
        }
        .padding(.horizontal, 18)
        .padding(.vertical, 12.5)
    }

    private func syncCustomIdleFpsDraft(for policy: IdleFrameRatePolicy) {
        switch policy.normalized {
        case .fixed(let fps):
            let text = "\(fps)"
            if model.customIdleFpsDraft != text {
                model.customIdleFpsDraft = text
            }
        case .off, .matchTarget:
            if !model.customIdleFpsDraft.isEmpty {
                model.customIdleFpsDraft = ""
            }
        }
    }

    private func commitCustomIdleFpsDraft() {
        let trimmed = model.customIdleFpsDraft.trimmingCharacters(in: .whitespacesAndNewlines)
        guard let parsed = Int(trimmed) else {
            syncCustomIdleFpsDraft(for: state.idleFrameRatePolicy)
            return
        }
        let resolved = IdleFrameRatePolicy.fixedClamped(parsed)
        setIdleFrameRatePolicy(resolved)
        syncCustomIdleFpsDraft(for: resolved)
    }

    // MARK: - 3. Touch Input

    private var touchInputCard: some View {
        VStack(spacing: 0) {
            controlToggleRow(
                title: "平板触控回传",
                subtitle: "选择 Mac 如何接收客户端触控；支持按场景切换触控模式并实时生效。",
                isOn: state.inputEnabled,
                action: { setInput(!state.inputEnabled) }
            )

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("输入模式")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.ink)
                    Text("选择单指、多指手势或原生/妙控板映射方式")
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.inkMuted)
                }

                Spacer(minLength: 10)

                Menu {
                    ForEach(TouchInputMode.allCases) { mode in
                        Button {
                            setTouchInputMode(mode)
                        } label: {
                            if state.touchInputMode == mode {
                                Label(mode.displayName, systemImage: "checkmark")
                            } else {
                                Text(mode.displayName)
                            }
                        }
                    }
                } label: {
                    Text(state.touchInputMode.displayName)
                        .font(.system(size: 12, weight: .medium))
                        .foregroundStyle(StudioPalette.ink)
                        .lineLimit(1)
                        .padding(.horizontal, 12)
                        .padding(.vertical, 6.5)
                        .background(
                            RoundedRectangle(cornerRadius: 9, style: .continuous)
                                .fill(StudioPalette.subtleSurface)
                        )
                        .overlay(
                            RoundedRectangle(cornerRadius: 9, style: .continuous)
                                .stroke(StudioPalette.hairline, lineWidth: 1.0)
                        )
                }
                .menuStyle(.borderlessButton)
                .fixedSize()
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11)

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            VStack(alignment: .leading, spacing: 8) {
                HStack(spacing: 8) {
                    Text("多指手势指法")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.ink)
                    Spacer(minLength: 8)
                    if !state.resolvedMultiFingerPolicySummary.isEmpty {
                        Text(state.resolvedMultiFingerPolicySummary)
                            .font(.system(size: 11, design: .monospaced))
                            .foregroundStyle(StudioPalette.accent)
                            .lineLimit(1)
                    }
                }

                StudioSegmentBar {
                    ForEach(MultiFingerGestureMode.allCases) { mode in
                        StudioSegmentOption(
                            title: mode.displayName,
                            active: state.multiFingerGestureMode == mode,
                            expand: true,
                            action: { setMultiFingerGestureMode(mode) }
                        )
                    }
                }

                Text(state.multiFingerGestureMode.detailDescription)
                    .font(.system(size: 11.5))
                    .foregroundStyle(StudioPalette.inkMuted)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11)

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            touchModeDetailPanel
        }
        .background(StudioPalette.cardSurface)
        .clipShape(RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                .stroke(StudioPalette.hairline, lineWidth: 1.0)
        )
    }

    @ViewBuilder
    private var touchModeDetailPanel: some View {
        VStack(alignment: .leading, spacing: 10) {
            if !state.inputPermission {
                HStack(spacing: 10) {
                    StudioStatusBadge(text: "需要辅助功能", tone: .warning)
                    Spacer(minLength: 6)
                    Button("一键获取") {
                        requestAccessibility(false)
                    }
                    .buttonStyle(StudioPrimaryButtonStyle())
                    .fixedSize()
                    Button("重置旧授权") {
                        requestAccessibility(true)
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())
                    .fixedSize()
                }
                .padding(.horizontal, 14)
                .padding(.vertical, 10)
                .background(
                    RoundedRectangle(cornerRadius: StudioPalette.cornerRadius, style: .continuous)
                        .fill(StudioPalette.warningWash)
                )
            }

            if state.touchInputMode.usesVirtualHIDWhenAvailable {
                HStack(spacing: 10) {
                    StudioStatusBadge(
                        text: state.touchCapability.virtualHIDAvailable
                            ? "虚拟 HID 可用"
                            : (state.touchInputMode == .virtualTrackpad ? "妙控板手势模拟" : "兼容手势映射回退"),
                        tone: state.touchCapability.virtualHIDAvailable ? .positive : .neutral
                    )

                    Text(state.touchCapability.activeBackendLabel)
                        .font(.system(size: 11, design: .monospaced))
                        .foregroundStyle(StudioPalette.inkMuted)
                        .lineLimit(1)

                    Spacer(minLength: 8)

                    if state.touchInputMode == .virtualTrackpad {
                        Button("触控板设置") {
                            openTrackpadSettings()
                        }
                        .buttonStyle(StudioSecondaryButtonStyle())
                    }

                    Button("管理授权") {
                        openPermission(false)
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())
                }
            }

            Text(state.touchInputMode.summaryText)
                .font(.system(size: 12))
                .foregroundStyle(StudioPalette.inkSecondary)
                .lineSpacing(2)
                .fixedSize(horizontal: false, vertical: true)

            if state.touchInputMode == .compatibleGestures {
                VStack(spacing: 6) {
                    ForEach(state.touchInputMode.compatibleGestureRows, id: \.fingers) { row in
                        HStack(alignment: .firstTextBaseline, spacing: 12) {
                            Text(row.fingers)
                                .font(.system(size: 12, weight: .medium))
                                .foregroundStyle(StudioPalette.ink)
                                .frame(width: 82, alignment: .leading)

                            Text(row.description)
                                .font(.system(size: 12))
                                .foregroundStyle(StudioPalette.inkSecondary)
                                .fixedSize(horizontal: false, vertical: true)

                            Spacer(minLength: 0)
                        }
                    }
                }
                .padding(.top, 2)
            } else if state.touchInputMode == .virtualTrackpad {
                VStack(alignment: .leading, spacing: 5) {
                    ForEach(state.touchInputMode.trackpadGuidanceLines, id: \.self) { line in
                        Text(line)
                            .font(.system(size: 11.5))
                            .foregroundStyle(StudioPalette.inkMuted)
                            .lineSpacing(2)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                }
                .padding(12)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(
                    RoundedRectangle(cornerRadius: StudioPalette.cornerRadius, style: .continuous)
                        .fill(StudioPalette.subtleSurface)
                )
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(.horizontal, 16)
        .padding(.vertical, 12)
    }

    // MARK: - 4. Audio

    private var audioSettingsCard: some View {
        let activeTargets = state.activeSessions.filter {
            !$0.deviceID.isEmpty && state.audioTargetDeviceIDs.contains($0.deviceID)
        }
        return VStack(spacing: 0) {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    HStack(spacing: 8) {
                        Text("音频输出状态")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(StudioPalette.ink)

                        StudioStatusBadge(
                            text: state.audioActive
                                ? (state.audioMuteHost ? "设备端播放 · 本机静音" : "设备端 + 本机同播")
                                : "仅电脑本机",
                            tone: state.audioActive ? .accent : .neutral
                        )
                    }

                    Text(
                        activeTargets.isEmpty
                        ? "在首页左侧设备列表点击扬声器图标，即可随时切换是否向对应设备输出音频。"
                        : "当前输出目标：\(activeTargets.map(\.deviceName).joined(separator: "、"))"
                    )
                    .font(.system(size: 11.5))
                    .foregroundStyle(StudioPalette.inkMuted)
                    .fixedSize(horizontal: false, vertical: true)
                }

                Spacer(minLength: 0)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12)

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            controlToggleRow(
                title: "路由时本机静音",
                subtitle: "向已连接设备输出电脑音频时自动静音 Mac 扬声器；全部关闭后自动恢复。",
                isOn: state.audioMuteHost,
                action: { setAudioMuteHost(!state.audioMuteHost) }
            )

            if let audioErr = state.audioError, !audioErr.isEmpty {
                Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)
                Text(audioErr)
                    .font(.system(size: 11.5))
                    .foregroundStyle(StudioPalette.warning)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, 16)
                    .padding(.vertical, 9)
                    .background(StudioPalette.warningWash)
            }

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    HStack(spacing: 8) {
                        Text("虚拟麦克风插件")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(StudioPalette.ink)

                        StudioStatusBadge(
                            text: state.virtualMicDriverInstalled ? "已安装" : "未安装",
                            tone: state.virtualMicDriverInstalled ? .positive : .neutral
                        )
                    }

                    Text(
                        state.virtualMicStatusMessage
                            ?? (state.virtualMicDriverInstalled
                                ? "已注册「桌伴副屏麦克风 (DeskMate Mic)」，可在系统声音输入或会议软件中选择。"
                                : "首次使用平板作为电脑麦克风时可一键安装内置开源插件，无需外网下载。")
                    )
                    .font(.system(size: 11.5))
                    .foregroundStyle(StudioPalette.inkMuted)
                    .fixedSize(horizontal: false, vertical: true)
                }

                Spacer(minLength: 10)

                if state.virtualMicDriverInstalled {
                    Button(state.virtualMicBusy ? "处理中…" : "卸载虚拟麦克风插件") {
                        uninstallVirtualMicDriver()
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())
                    .disabled(state.virtualMicBusy)
                } else {
                    Button(state.virtualMicBusy ? "安装中…" : "一键安装插件") {
                        installVirtualMicDriver()
                    }
                    .buttonStyle(StudioPrimaryButtonStyle())
                    .disabled(state.virtualMicBusy)
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12)
        }
        .background(StudioPalette.cardSurface)
        .clipShape(RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                .stroke(StudioPalette.hairline, lineWidth: 1.0)
        )
    }

    // MARK: - 5. Permissions

    private var permissionsSettingsCard: some View {
        VStack(spacing: 0) {
            permissionRow(
                title: "屏幕录制",
                granted: state.screenPermission,
                detail: state.screenPermission
                    ? "已授予系统屏幕捕捉权限"
                    : (state.needsRestart ? "请重启桌伴副屏以应用授权" : "需要授权以采集副屏画面"),
                actionTitle: "前往系统设置",
                action: { openPermission(true) }
            )

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    HStack(spacing: 8) {
                        Text("辅助功能")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(StudioPalette.ink)

                        StudioStatusBadge(
                            text: state.inputPermission ? "已授权" : "未授权",
                            tone: state.inputPermission ? .positive : .warning
                        )
                    }

                    Text(state.inputPermission
                        ? "已授予输入事件注入权限"
                        : "一键弹窗注册权限并直达系统设置勾选桌伴副屏；重编覆盖后若失效可点重置。")
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.inkMuted)
                }

                Spacer(minLength: 10)

                if state.inputPermission {
                    Button("系统设置") {
                        openPermission(false)
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())
                } else {
                    HStack(spacing: 8) {
                        Button("重置旧授权") {
                            requestAccessibility(true)
                        }
                        .buttonStyle(StudioSecondaryButtonStyle())

                        Button("一键获取") {
                            requestAccessibility(false)
                        }
                        .buttonStyle(StudioPrimaryButtonStyle())
                    }
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11)
        }
        .background(StudioPalette.cardSurface)
        .clipShape(RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                .stroke(StudioPalette.hairline, lineWidth: 1.0)
        )
    }

    // MARK: - 6. Updates

    private var updateSettingsCard: some View {
        let u = state.update
        let busy = (u.phase == .checking || u.phase == .downloading ||
                    u.phase == .verifying || u.phase == .installing)
        let badgeInfo: (String, StudioTone) = {
            switch u.phase {
            case .idle: return ("v\(u.currentVersion)", .neutral)
            case .checking: return ("检查中", .neutral)
            case .upToDate: return ("已是最新", .positive)
            case .available: return ("v\(u.availableVersion ?? "") 可用", .accent)
            case .downloading: return ("下载中 \(Int((u.progress * 100.0).rounded()))%", .accent)
            case .verifying: return ("校验签名中", .accent)
            case .installing: return ("正在安装", .accent)
            case .failed: return ("更新失败", .warning)
            }
        }()

        return VStack(spacing: 0) {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 3) {
                    HStack(spacing: 8) {
                        Text("当前版本 v\(u.currentVersion)")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(StudioPalette.ink)
                        StudioStatusBadge(text: badgeInfo.0, tone: badgeInfo.1)
                    }

                    Text(u.errorMessage ?? u.statusText)
                        .font(.system(size: 11.5))
                        .foregroundStyle(u.phase == .failed ? StudioPalette.warning : StudioPalette.inkMuted)
                        .fixedSize(horizontal: false, vertical: true)
                }

                Spacer(minLength: 10)

                HStack(spacing: 8) {
                    Button("Releases") {
                        openReleasesPage()
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())

                    if u.phase == .available {
                        Button("重新检查") {
                            checkForUpdates()
                        }
                        .buttonStyle(StudioSecondaryButtonStyle())

                        Button("立即更新并重启") {
                            installUpdate()
                        }
                        .buttonStyle(StudioPrimaryButtonStyle())
                    } else if !busy {
                        Button("检查更新") {
                            checkForUpdates()
                        }
                        .buttonStyle(StudioPrimaryButtonStyle())
                    }
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12)

            if u.phase == .downloading || u.phase == .verifying || u.phase == .installing {
                GeometryReader { geo in
                    ZStack(alignment: .leading) {
                        Capsule()
                            .fill(StudioPalette.softHairline)
                            .frame(height: 5)
                        Capsule()
                            .fill(StudioPalette.accent)
                            .frame(width: max(6, geo.size.width * CGFloat(min(1.0, max(0.0, u.progress)))), height: 5)
                    }
                }
                .frame(height: 5)
                .padding(.horizontal, 16)
                .padding(.bottom, 12)
            }

            if u.phase == .available && !u.releaseNotes.isEmpty {
                Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

                Text(u.releaseNotes)
                    .font(.system(size: 11.5))
                    .foregroundStyle(StudioPalette.inkSecondary)
                    .lineLimit(3)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, 16)
                    .padding(.vertical, 9)
                    .background(StudioPalette.subtleSurface)
            }

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            controlToggleRow(
                title: "启动时自动检查更新",
                subtitle: "从 GitHub Releases 检查带 Ed25519 签名的新版本（免手动重新解除隔离）",
                isOn: u.autoCheckEnabled,
                action: { setAutoCheckUpdates(!u.autoCheckEnabled) }
            )

            Rectangle().fill(StudioPalette.softHairline).frame(height: 1.0)

            VStack(alignment: .leading, spacing: 6) {
                HStack(spacing: 8) {
                    Text("GitHub 加速前缀（可选）")
                        .font(.system(size: 12.5, weight: .medium))
                        .foregroundStyle(StudioPalette.ink)
                    Spacer()
                    Text("通过 Ed25519 校验完整性，留空即直连")
                        .font(.system(size: 11))
                        .foregroundStyle(StudioPalette.inkMuted)
                }

                HStack(spacing: 8) {
                    TextField("例如 https://ghfast.top/", text: $model.mirrorDraft)
                        .textFieldStyle(.plain)
                        .font(.system(size: 12, design: .monospaced))
                        .padding(.horizontal, 10)
                        .padding(.vertical, 6.5)
                        .background(
                            RoundedRectangle(cornerRadius: 9, style: .continuous)
                                .fill(StudioPalette.subtleSurface)
                        )
                        .overlay(
                            RoundedRectangle(cornerRadius: 9, style: .continuous)
                                .stroke(StudioPalette.hairline, lineWidth: 1.0)
                        )
                        .onAppear {
                            model.mirrorDraft = state.update.mirrorPrefix
                        }
                        .onChange(of: state.update.mirrorPrefix) { _, newValue in
                            if model.mirrorDraft != newValue {
                                model.mirrorDraft = newValue
                            }
                        }

                    Button("保存") {
                        setUpdateMirrorPrefix(model.mirrorDraft)
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())

                    if !state.update.mirrorPrefix.isEmpty {
                        Button("清除") {
                            model.mirrorDraft = ""
                            setUpdateMirrorPrefix("")
                        }
                        .buttonStyle(StudioSecondaryButtonStyle())
                    }
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12)
        }
        .background(StudioPalette.cardSurface)
        .clipShape(RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                .stroke(StudioPalette.hairline, lineWidth: 1.0)
        )
    }

    private func permissionRow(title: String, granted: Bool, detail: String, actionTitle: String, action: @escaping () -> Void) -> some View {
        HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 2) {
                HStack(spacing: 8) {
                    Text(title)
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.ink)

                    StudioStatusBadge(
                        text: granted ? "已授权" : "未授权",
                        tone: granted ? .positive : .warning
                    )
                }

                Text(detail)
                    .font(.system(size: 11.5))
                    .foregroundStyle(StudioPalette.inkMuted)
            }

            Spacer(minLength: 10)

            Button(actionTitle, action: action)
                .buttonStyle(StudioSecondaryButtonStyle())
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 11)
    }
}
