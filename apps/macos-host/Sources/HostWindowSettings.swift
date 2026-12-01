import AppKit
import SwiftUI

extension HostWindow {
    // MARK: - Settings Page

    var settingsContent: some View {
        VStack(alignment: .leading, spacing: 18) {
            Text("显示与启动设置")
                .font(.system(size: 17, weight: .semibold))
                .foregroundStyle(StudioPalette.ink)

            // Startup Behavior
            VStack(alignment: .leading, spacing: 8) {
                StudioSectionHeader(title: "启动行为")

                VStack(spacing: 0) {
                    controlToggleRow(
                        title: "登录时打开 DeskMate",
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

            touchInputSection

            // Virtual Display & Source
            VStack(alignment: .leading, spacing: 8) {
                StudioSectionHeader(title: "虚拟显示器与输入源")

                VStack(spacing: 0) {
                    controlToggleRow(
                        title: "自动匹配设备生成虚拟屏",
                        subtitle: "连接时读取平板比例创建 HiDPI 扩展屏，断开后自动销毁",
                        isOn: state.autoVirtualDisplay,
                        action: { setAutoVirtual(!state.autoVirtualDisplay) }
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

                        HStack(spacing: 8) {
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
                    .padding(.horizontal, 16)
                    .padding(.vertical, 11)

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

            // Permissions
            VStack(alignment: .leading, spacing: 8) {
                StudioSectionHeader(title: "系统权限")

                VStack(spacing: 0) {
                    permissionRow(
                        title: "屏幕录制",
                        granted: state.screenPermission,
                        detail: state.screenPermission
                            ? "已授予系统屏幕捕捉权限"
                            : (state.needsRestart ? "请重启 DeskMate 以应用授权" : "需要授权以采集副屏画面"),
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
                                : "一键弹窗注册权限并直达系统设置勾选 DeskMate；重编覆盖后若失效可点重置。")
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

            updateSettingsSection
        }
    }

    private var updateSettingsSection: some View {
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

        return VStack(alignment: .leading, spacing: 8) {
            StudioSectionHeader(title: "软件更新")

            VStack(spacing: 0) {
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
    }

    private var touchInputSection: some View {
        VStack(alignment: .leading, spacing: 8) {
            StudioSectionHeader(title: "触控输入")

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

                touchModeDetailPanel
            }
            .background(StudioPalette.cardSurface)
            .clipShape(RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous))
            .overlay(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .stroke(StudioPalette.hairline, lineWidth: 1.0)
            )
        }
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
                .padding(.horizontal, 12)
                .padding(.vertical, 9)
                .background(
                    RoundedRectangle(cornerRadius: StudioPalette.cornerRadius, style: .continuous)
                        .fill(StudioPalette.warningWash)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: StudioPalette.cornerRadius, style: .continuous)
                        .stroke(StudioPalette.warningBorder, lineWidth: 1.0)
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
                .overlay(
                    RoundedRectangle(cornerRadius: StudioPalette.cornerRadius, style: .continuous)
                        .stroke(StudioPalette.softHairline, lineWidth: 1.0)
                )
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(.horizontal, 16)
        .padding(.vertical, 12)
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
