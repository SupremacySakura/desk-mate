import AppKit
import SwiftUI

private struct OinkSectionOffsetKey: PreferenceKey {
    static var defaultValue: [OinkSettingsSection: CGFloat] = [:]
    static func reduce(value: inout [OinkSettingsSection: CGFloat], nextValue: () -> [OinkSettingsSection: CGFloat]) {
        value.merge(nextValue(), uniquingKeysWith: { _, new in new })
    }
}

extension HostWindow {
    // MARK: - Settings Left Sidebar (Capsule Search + 10 Strict 2-3 Char Categories)

    var settingsSidebarContent: some View {
        let query = model.settingsSearchQuery
        let trimmed = query.trimmingCharacters(in: .whitespacesAndNewlines)

        return VStack(alignment: .leading, spacing: 10) {
            // Capsule search box
            HStack(spacing: 6) {
                Image(systemName: "magnifyingglass")
                    .font(.system(size: 11.5, weight: .medium))
                    .foregroundStyle(StudioPalette.text3)

                TextField("搜索设置", text: $model.settingsSearchQuery)
                    .textFieldStyle(.plain)
                    .font(.system(size: 12))
                    .foregroundStyle(StudioPalette.text)

                if !query.isEmpty {
                    Button {
                        model.settingsSearchQuery = ""
                    } label: {
                        Image(systemName: "xmark.circle.fill")
                            .font(.system(size: 11.5))
                            .foregroundStyle(StudioPalette.text3)
                    }
                    .buttonStyle(.plain)
                    .help("清空搜索")
                }
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 6.5)
            .background(Capsule().fill(StudioPalette.well))
            .overlay(Capsule().stroke(StudioPalette.line, lineWidth: 1.0))
            .padding(.horizontal, 10)
            .padding(.top, 4)

            ScrollView(.vertical, showsIndicators: false) {
                VStack(spacing: 2) {
                    ForEach(OinkSettingsSection.allCases) { section in
                        let matched = section.matches(trimmed)
                        let active = (model.settingsSection == section) && matched
                        let itemHoverKey = "settings:\(section.rawValue)"
                        let hovered = (model.hoveredSidebarItemID == itemHoverKey)

                        Button {
                            if !matched {
                                model.settingsSearchQuery = ""
                            }
                            model.settingsSection = section
                            model.scrollTargetSection = section
                        } label: {
                            HStack(spacing: 9) {
                                Image(systemName: section.symbolName)
                                    .font(.system(size: 13.5, weight: active ? .semibold : .regular))
                                    .foregroundStyle(active ? theme.accentDeepColor : StudioPalette.text2)
                                    .frame(width: 18, alignment: .center)

                                Text(section.rawValue)
                                    .font(.system(size: 13, weight: active ? .semibold : .regular))
                                    .foregroundStyle(active ? StudioPalette.text : StudioPalette.text2)

                                Spacer(minLength: 0)
                            }
                            .padding(.horizontal, 11)
                            .padding(.vertical, 7.5)
                            .background(
                                RoundedRectangle(cornerRadius: 10, style: .continuous)
                                    .fill(active ? StudioPalette.well : (hovered ? StudioPalette.hover : Color.clear))
                            )
                            .opacity(matched ? 1.0 : 0.36)
                            .contentShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
                        }
                        .buttonStyle(.plain)
                        .onHover { setHover(itemHoverKey, $0) }
                    }
                }
                .padding(.horizontal, 8)
                .padding(.bottom, 12)
            }
        }
    }

    // MARK: - Settings Right Continuous-Scroll Pane (ScrollSpy + Smooth Jump)

    var settingsDetailPane: some View {
        let visibleSections = OinkSettingsSection.filtered(by: model.settingsSearchQuery)

        return ScrollViewReader { proxy in
            ScrollView(.vertical, showsIndicators: false) {
                if visibleSections.isEmpty {
                    VStack(spacing: 8) {
                        Image(systemName: "magnifyingglass")
                            .font(.system(size: 24, weight: .light))
                            .foregroundStyle(StudioPalette.text3)
                        Text("未找到匹配的设置项")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(StudioPalette.text2)
                        Button("清空搜索") {
                            model.settingsSearchQuery = ""
                        }
                        .buttonStyle(StudioSecondaryButtonStyle())
                    }
                    .frame(maxWidth: .infinity)
                    .padding(.top, 90)
                } else {
                    VStack(alignment: .leading, spacing: 22) {
                        ForEach(visibleSections) { section in
                            VStack(alignment: .leading, spacing: 8) {
                                Text(section.rawValue)
                                    .font(.system(size: 15, weight: .semibold))
                                    .tracking(-0.2)
                                    .foregroundStyle(StudioPalette.text)
                                    .padding(.leading, 4)

                                settingsSectionCard(for: section)
                            }
                            .id(section)
                            .background(
                                GeometryReader { geo in
                                    Color.clear.preference(
                                        key: OinkSectionOffsetKey.self,
                                        value: [section: geo.frame(in: .named("oinkSettingsScroll")).minY]
                                    )
                                }
                            )
                        }
                    }
                    .frame(maxWidth: 680, alignment: .leading)
                    .padding(.horizontal, 24)
                    .padding(.top, 12)
                    .padding(.bottom, 40)
                    .frame(maxWidth: .infinity, alignment: .top)
                }
            }
            .coordinateSpace(name: "oinkSettingsScroll")
            .onPreferenceChange(OinkSectionOffsetKey.self) { offsets in
                guard model.scrollTargetSection == nil else { return }
                updateScrollSpy(offsets: offsets, visible: visibleSections)
            }
            .onChange(of: model.scrollTargetSection) { _, target in
                guard let target else { return }
                if reduceMotion {
                    proxy.scrollTo(target, anchor: .top)
                } else {
                    withAnimation(.easeOut(duration: 0.22)) {
                        proxy.scrollTo(target, anchor: .top)
                    }
                }
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.28) {
                    if model.scrollTargetSection == target {
                        model.scrollTargetSection = nil
                    }
                }
            }
        }
        .background(
            RoundedRectangle(cornerRadius: StudioPalette.stageRadius, style: .continuous)
                .fill(StudioPalette.well)
        )
        .padding(.top, 4)
        .padding(.leading, 8)
        .padding(.trailing, 14)
        .padding(.bottom, 14)
    }

    private func updateScrollSpy(offsets: [OinkSettingsSection: CGFloat], visible: [OinkSettingsSection]) {
        guard !visible.isEmpty else { return }
        let threshold: CGFloat = 54
        var candidate: OinkSettingsSection?
        var bestPassedY = -CGFloat.infinity
        for section in visible {
            if let y = offsets[section], y <= threshold, y > bestPassedY {
                bestPassedY = y
                candidate = section
            }
        }
        let resolved = candidate ?? visible.first
        if let resolved, model.settingsSection != resolved {
            model.settingsSection = resolved
        }
    }

    @ViewBuilder
    private func settingsSectionCard(for section: OinkSettingsSection) -> some View {
        switch section {
        case .general: generalSettingsCard
        case .appearance: appearanceSettingsCard
        case .network: networkSettingsCard
        case .layout: layoutSettingsCard
        case .display: displaySettingsCard
        case .touch: touchInputCard
        case .clipboard: clipboardSettingsCard
        case .audio: audioSettingsCard
        case .diagnostics: diagnosticsContent
        case .system: systemSettingsCard
        }
    }

    private func oinkCard<Content: View>(@ViewBuilder content: () -> Content) -> some View {
        VStack(spacing: 0) {
            content()
        }
        .background(StudioPalette.card)
        .clipShape(RoundedRectangle(cornerRadius: 16, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: 16, style: .continuous)
                .stroke(StudioPalette.line, lineWidth: 1.0)
        )
    }

    private var hairline: some View {
        Rectangle()
            .fill(StudioPalette.line)
            .frame(height: 1.0)
            .padding(.leading, 16)
    }

    // MARK: - 1. 通用

    private var generalSettingsCard: some View {
        oinkCard {
            controlToggleRow(
                title: "登录时打开",
                subtitle: state.loginItemNeedsApproval ? "需在系统登录项中批准" : nil,
                isOn: state.launchAtLogin,
                action: { setLaunchAtLogin(!state.launchAtLogin) }
            )

            if state.loginItemNeedsApproval || (state.loginItemError?.isEmpty == false) {
                hairline
                HStack(spacing: 10) {
                    Text(state.loginItemError ?? "请在系统设置中允许登录项")
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.warning)
                        .lineLimit(1)
                    Spacer(minLength: 8)
                    Button("登录项设置") { openLoginItemsSettings() }
                        .buttonStyle(StudioSecondaryButtonStyle())
                }
                .padding(.horizontal, 16)
                .padding(.vertical, 9)
                .background(StudioPalette.warningWash)
            }

            hairline

            controlToggleRow(
                title: "启动后自动运行服务",
                isOn: state.autoStartService,
                action: { setAutoStartService(!state.autoStartService) }
            )
        }
    }

    // MARK: - 2. 外观

    private var appearanceSettingsCard: some View {
        let customBinding = Binding<Color>(
            get: { OinkHexColor.color(hex: theme.customAccentHex) },
            set: { newColor in
                theme.setCustomAccentColor(newColor)
                model.customHexDraft = theme.customAccentHex
            }
        )

        return oinkCard {
            HStack(spacing: 12) {
                Text("外观模式")
                    .font(.system(size: 13, weight: .medium))
                    .foregroundStyle(StudioPalette.text)

                Spacer(minLength: 10)

                StudioSegmentBar {
                    ForEach(OinkAppearanceMode.allCases) { mode in
                        StudioSegmentOption(
                            title: mode.label,
                            active: theme.appearanceMode == mode,
                            action: { theme.appearanceMode = mode }
                        )
                    }
                }
                .frame(width: 230)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11)

            hairline

            VStack(alignment: .leading, spacing: 10) {
                HStack(spacing: 8) {
                    Text("主题色")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.text)
                    Spacer(minLength: 8)
                    Text(theme.accentPreset == .custom ? theme.customAccentHex : theme.accentPreset.label)
                        .font(.system(size: 11.5, design: .monospaced))
                        .foregroundStyle(StudioPalette.text3)
                }

                HStack(spacing: 10) {
                    ForEach(OinkAccentPreset.builtInPresets) { preset in
                        let selected = (theme.accentPreset == preset)
                        Button {
                            theme.accentPreset = preset
                        } label: {
                            ZStack {
                                Circle()
                                    .fill(OinkHexColor.color(hex: preset.hexString))
                                    .frame(width: 24, height: 24)
                                if selected {
                                    Circle()
                                        .stroke(StudioPalette.text, lineWidth: 2)
                                        .frame(width: 30, height: 30)
                                }
                            }
                            .frame(width: 30, height: 30)
                            .contentShape(Circle())
                        }
                        .buttonStyle(.plain)
                        .help(preset.label)
                        .accessibilityLabel("主题色 \(preset.label)")
                    }

                    Spacer(minLength: 8)

                    ColorPicker("", selection: customBinding, supportsOpacity: false)
                        .labelsHidden()
                        .frame(width: 26, height: 26)
                        .help("自定义主题色")

                    TextField("#F5B82E", text: $model.customHexDraft)
                        .textFieldStyle(.plain)
                        .font(.system(size: 11.5, weight: .medium, design: .monospaced))
                        .foregroundStyle(StudioPalette.text)
                        .frame(width: 74)
                        .padding(.horizontal, 8)
                        .padding(.vertical, 5)
                        .background(
                            RoundedRectangle(cornerRadius: 8, style: .continuous)
                                .fill(StudioPalette.well)
                        )
                        .overlay(
                            RoundedRectangle(cornerRadius: 8, style: .continuous)
                                .stroke(theme.accentPreset == .custom ? theme.accentBorderColor : StudioPalette.line, lineWidth: 1.0)
                        )
                        .onAppear {
                            model.customHexDraft = theme.customAccentHex
                        }
                        .onSubmit {
                            if theme.setCustomAccentHex(model.customHexDraft) {
                                model.customHexDraft = theme.customAccentHex
                            } else {
                                model.customHexDraft = theme.customAccentHex
                            }
                        }

                    Button("应用") {
                        if theme.setCustomAccentHex(model.customHexDraft) {
                            model.customHexDraft = theme.customAccentHex
                        } else {
                            model.customHexDraft = theme.customAccentHex
                        }
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())
                    .disabled(OinkHexColor.normalize(model.customHexDraft) == nil)
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12)

            hairline

            controlToggleRow(
                title: "减弱动态效果",
                isOn: theme.reduceMotion,
                action: { theme.reduceMotion.toggle() }
            )
        }
    }

    // MARK: - 3. 连接

    private var networkSettingsCard: some View {
        let lan = state.lan
        let addr = lan.localIp.isEmpty ? "未检测到私网 IP" : "\(lan.localIp):\(lan.tcpPort)"

        return oinkCard {
            controlToggleRow(
                title: "插入设备时自动连接",
                isOn: state.autoConnectOnPlug,
                action: { setAutoConnectOnPlug(!state.autoConnectOnPlug) }
            )

            hairline

            controlToggleRow(
                title: "局域网无线连接",
                subtitle: "同设备接入 USB 时自动有线优先",
                isOn: lan.enabled,
                action: { setLanEnabled(!lan.enabled) }
            )

            hairline

            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("监听端口与地址")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.text)
                    Text(lan.bonjourStatus)
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.text3)
                        .lineLimit(1)
                }
                Spacer(minLength: 8)
                Text(addr)
                    .font(.system(size: 12, weight: .semibold, design: .monospaced))
                    .foregroundStyle(StudioPalette.text2)
                StudioStatusBadge(
                    text: lan.running ? "监听中" : "未运行",
                    tone: lan.running ? .positive : .neutral
                )
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11.5)

            hairline

            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("局域网配对")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.text)
                    Text("已信任 \(lan.trustedCount) 台无线设备")
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.text3)
                }

                Spacer(minLength: 8)

                if lan.trustedCount > 0 {
                    Button("清除信任") { clearLanTrustedDevices() }
                        .buttonStyle(StudioSecondaryButtonStyle())
                }

                Button("扫码配对") {
                    model.navMode = .add
                }
                .buttonStyle(StudioPrimaryButtonStyle())
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11.5)

            hairline

            usbNetHelperSettingsSection
        }
    }

    @ViewBuilder
    private var usbNetHelperSettingsSection: some View {
        let usbNet = state.usbNet
        let badgeInfo: (String, StudioTone) = {
            if usbNet.tetherKitConflict {
                return ("冲突避让", .warning)
            }
            if !usbNet.installed {
                return ("未启用", .neutral)
            }
            if usbNet.needsUpgrade {
                return ("待更新", .warning)
            }
            if !usbNet.running {
                return ("未运行", .warning)
            }
            if !usbNet.enabled {
                return ("已暂停", .neutral)
            }
            if !usbNet.activeInterfaces.isEmpty {
                return ("已桥接 \(usbNet.activeInterfaces.count) 台", .positive)
            }
            return ("后台就绪", .positive)
        }()

        let detailLine: String = {
            if let err = usbNet.lastError, !err.isEmpty {
                return err
            }
            if !usbNet.statusMessage.isEmpty {
                return usbNet.statusMessage
            }
            if !usbNet.installed {
                return "无需安装 TetherKit，一次管理员授权后常驻后台自动接管 Android / HarmonyOS RNDIS 网络共享。"
            }
            return usbNet.routingMode.shortDescription
        }()

        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    HStack(spacing: 8) {
                        Text("内置 USB 网络共享（RNDIS）")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(StudioPalette.text)
                        StudioStatusBadge(text: badgeInfo.0, tone: badgeInfo.1)
                    }
                    Text(detailLine)
                        .font(.system(size: 11.5))
                        .foregroundStyle(usbNet.tetherKitConflict || (usbNet.lastError?.isEmpty == false) ? StudioPalette.warning : StudioPalette.text3)
                        .lineLimit(2)
                }

                Spacer(minLength: 8)

                if !usbNet.installed {
                    Button(usbNet.busy ? "安装中…" : "一键启用") {
                        installUsbNetHelper()
                    }
                    .buttonStyle(StudioPrimaryButtonStyle())
                    .disabled(usbNet.busy)
                } else if usbNet.needsUpgrade {
                    Button(usbNet.busy ? "更新中…" : "更新组件") {
                        installUsbNetHelper()
                    }
                    .buttonStyle(StudioPrimaryButtonStyle())
                    .disabled(usbNet.busy)
                    Button("卸载") {
                        uninstallUsbNetHelper()
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())
                    .disabled(usbNet.busy)
                } else {
                    Button("重连") {
                        reconnectUsbNetHelper()
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())
                    .disabled(usbNet.busy || !usbNet.enabled)
                    Button(usbNet.busy ? "处理中…" : "卸载") {
                        uninstallUsbNetHelper()
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())
                    .disabled(usbNet.busy)
                }
            }

            if usbNet.installed {
                controlToggleRow(
                    title: "自动桥接 RNDIS 设备",
                    subtitle: "退出桌伴副屏后仍保持后台运行",
                    isOn: usbNet.enabled,
                    action: { setUsbNetEnabled(!usbNet.enabled) }
                )
                .padding(.horizontal, -16)
                .padding(.vertical, -8)
            }

            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("路由模式")
                        .font(.system(size: 12.5, weight: .medium))
                        .foregroundStyle(StudioPalette.text)
                    Text(usbNet.routingMode.shortDescription)
                        .font(.system(size: 11))
                        .foregroundStyle(StudioPalette.text3)
                        .lineLimit(1)
                }

                Spacer(minLength: 8)

                StudioSegmentBar {
                    ForEach(UsbNetRoutingMode.allCases) { mode in
                        StudioSegmentOption(
                            title: mode.label,
                            active: usbNet.routingMode == mode,
                            action: { setUsbNetRoutingMode(mode) }
                        )
                    }
                }
                .frame(width: 210)
            }

            if !usbNet.activeInterfaces.isEmpty {
                VStack(alignment: .leading, spacing: 4) {
                    ForEach(usbNet.activeInterfaces) { iface in
                        HStack(spacing: 8) {
                            Text(iface.interfaceName)
                                .font(.system(size: 11.5, weight: .semibold, design: .monospaced))
                                .foregroundStyle(StudioPalette.text)
                            Text(iface.ip.isEmpty ? iface.state : iface.ip)
                                .font(.system(size: 11.5, design: .monospaced))
                                .foregroundStyle(StudioPalette.text2)
                            Spacer(minLength: 4)
                            Text(iface.deviceLabel)
                                .font(.system(size: 11))
                                .foregroundStyle(StudioPalette.text3)
                                .lineLimit(1)
                        }
                        .padding(.horizontal, 10)
                        .padding(.vertical, 6)
                        .background(
                            RoundedRectangle(cornerRadius: 8, style: .continuous)
                                .fill(StudioPalette.well)
                        )
                    }
                }
            }
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 11.5)
    }

    // MARK: - 4. 布局

    private var layoutSettingsCard: some View {
        oinkCard {
            controlToggleRow(
                title: "自动匹配生成虚拟屏",
                isOn: state.autoVirtualDisplay,
                action: { setAutoVirtual(!state.autoVirtualDisplay) }
            )

            hairline

            HStack(spacing: 12) {
                Text("默认方位")
                    .font(.system(size: 13, weight: .medium))
                    .foregroundStyle(StudioPalette.text)

                Spacer(minLength: 10)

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
                .frame(width: 240)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11)

            hairline

            controlToggleRow(
                title: "拔插窗口记忆归位",
                subtitle: state.inputPermission ? nil : "需开启辅助功能权限",
                isOn: state.windowSnapbackEnabled,
                action: { setWindowSnapbackEnabled(!state.windowSnapbackEnabled) }
            )
        }
    }

    // MARK: - 5. 显示

    private var displaySettingsCard: some View {
        oinkCard {
            controlToggleRow(
                title: "画面推流",
                subtitle: state.negotiatedRefreshLabel.isEmpty ? nil : "客户端协商刷新率 \(state.negotiatedRefreshLabel)",
                isOn: state.videoEnabled,
                action: { setVideo(!state.videoEnabled) }
            )

            hairline

            idleFrameRateSettingsSection

            hairline

            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("10-bit / HDR 硬件编码")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.text)
                    Text("按客户端色彩协商自动切换 HEVC Main10")
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.text3)
                }
                Spacer(minLength: 8)
                StudioStatusBadge(
                    text: state.hardwareHdr10Supported ? "硬件支持" : "8-bit 回退",
                    tone: state.hardwareHdr10Supported ? .positive : .neutral
                )
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11.5)

            if !state.autoVirtualDisplay && !state.fixedSource && !state.choices.isEmpty {
                hairline
                VStack(alignment: .leading, spacing: 8) {
                    Text("手动显示源")
                        .font(.system(size: 12.5, weight: .medium))
                        .foregroundStyle(StudioPalette.text2)
                    ForEach(state.choices) { choice in
                        let selected = (state.selected == choice.id)
                        Button {
                            chooseSource(choice.id)
                        } label: {
                            HStack(spacing: 8) {
                                Circle()
                                    .fill(selected ? theme.accentColor : Color.clear)
                                    .frame(width: 7, height: 7)
                                    .overlay(Circle().stroke(selected ? theme.accentColor : StudioPalette.text3, lineWidth: 1.0))
                                Text(choice.title)
                                    .font(.system(size: 12, weight: selected ? .semibold : .regular))
                                    .foregroundStyle(selected ? theme.accentDeepColor : StudioPalette.text)
                                Spacer()
                            }
                            .padding(.horizontal, 10)
                            .padding(.vertical, 7)
                            .background(
                                RoundedRectangle(cornerRadius: 9, style: .continuous)
                                    .fill(selected ? theme.accentSoftColor : StudioPalette.well)
                            )
                        }
                        .buttonStyle(.plain)
                    }
                }
                .padding(.horizontal, 16)
                .padding(.vertical, 11)
            }
        }
    }

    private var idleFrameRateSettingsSection: some View {
        let policy = state.idleFrameRatePolicy.normalized
        let isCustom = policy.isCustomFixed
        let isOff = (policy == .off)
        let currentNumeric = policy.fixedFpsValue ?? 60
        let parsedDraft = Int(model.customIdleFpsDraft.trimmingCharacters(in: .whitespacesAndNewlines))
        let canApplyDraft: Bool = {
            guard let parsedDraft else { return false }
            return IdleFrameRatePolicy.fixedClamped(parsedDraft) != policy
        }()

        return VStack(alignment: .leading, spacing: 9) {
            HStack(spacing: 8) {
                Text("屏幕不活跃刷新率")
                    .font(.system(size: 13, weight: .medium))
                    .foregroundStyle(StudioPalette.text)
                Spacer(minLength: 8)
                Text(policy.badgeLabel)
                    .font(.system(size: 11, weight: .semibold, design: .monospaced))
                    .monospacedDigit()
                    .foregroundStyle(isOff ? StudioPalette.text2 : theme.accentDeepColor)
                    .padding(.horizontal, 8.5)
                    .padding(.vertical, 3)
                    .background(Capsule().fill(isOff ? StudioPalette.well : theme.accentSoftColor))
            }

            StudioSegmentBar {
                StudioSegmentOption(title: "关闭", active: policy == .off, expand: true) {
                    setIdleFrameRatePolicy(.off)
                }
                ForEach(IdleFrameRatePolicy.presetValues, id: \.self) { fps in
                    StudioSegmentOption(title: "\(fps)", active: policy == .fixed(fps), expand: true) {
                        setIdleFrameRatePolicy(.fixed(fps))
                    }
                }
                StudioSegmentOption(title: "跟随", active: policy == .matchTarget, expand: true) {
                    setIdleFrameRatePolicy(.matchTarget)
                }
            }

            HStack(spacing: 8) {
                Text("自定义 (1–120 FPS)")
                    .font(.system(size: 11.5))
                    .foregroundStyle(StudioPalette.text3)

                Spacer(minLength: 8)

                HStack(spacing: 5) {
                    Button("-") {
                        setIdleFrameRatePolicy(.fixed(max(IdleFrameRatePolicy.minFixedFps, currentNumeric - 1)))
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())
                    .disabled(policy == .fixed(IdleFrameRatePolicy.minFixedFps))

                    TextField("60", text: $model.customIdleFpsDraft)
                        .textFieldStyle(.plain)
                        .multilineTextAlignment(.center)
                        .font(.system(size: 12, weight: isCustom ? .semibold : .medium, design: .monospaced))
                        .monospacedDigit()
                        .foregroundStyle(isCustom ? theme.accentDeepColor : StudioPalette.text)
                        .frame(width: 48, height: 26)
                        .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(StudioPalette.well))
                        .overlay(
                            RoundedRectangle(cornerRadius: 8, style: .continuous)
                                .stroke(isCustom ? theme.accentBorderColor : StudioPalette.line, lineWidth: 1.0)
                        )
                        .onAppear { syncCustomIdleFpsDraft(for: policy) }
                        .onChange(of: state.idleFrameRatePolicy) { _, newPolicy in syncCustomIdleFpsDraft(for: newPolicy) }
                        .onSubmit { commitCustomIdleFpsDraft() }

                    Button("+") {
                        setIdleFrameRatePolicy(.fixed(min(IdleFrameRatePolicy.maxFixedFps, currentNumeric + 1)))
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())
                    .disabled(policy == .fixed(IdleFrameRatePolicy.maxFixedFps))

                    Button("应用") { commitCustomIdleFpsDraft() }
                        .buttonStyle(StudioSecondaryButtonStyle())
                        .disabled(!canApplyDraft)
                }
            }
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 12)
    }

    private func syncCustomIdleFpsDraft(for policy: IdleFrameRatePolicy) {
        switch policy.normalized {
        case .fixed(let fps):
            let text = "\(fps)"
            if model.customIdleFpsDraft != text { model.customIdleFpsDraft = text }
        case .off, .matchTarget:
            if !model.customIdleFpsDraft.isEmpty { model.customIdleFpsDraft = "" }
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

    // MARK: - 6. 触控

    private var touchInputCard: some View {
        let gainBinding = Binding<Double>(
            get: { state.pointerSpeedGain },
            set: { setPointerSpeedGain($0) }
        )

        return oinkCard {
            controlToggleRow(
                title: "允许输入注入",
                subtitle: state.inputPermission ? nil : "需开启辅助功能权限",
                isOn: state.inputEnabled,
                action: { setInput(!state.inputEnabled) }
            )

            hairline

            VStack(alignment: .leading, spacing: 8) {
                HStack {
                    Text("触控模式")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.text)
                    Spacer()
                    Text(state.touchCapability.activeBackendLabel)
                        .font(.system(size: 11, design: .monospaced))
                        .foregroundStyle(StudioPalette.text3)
                }

                StudioSegmentBar {
                    ForEach(TouchInputMode.allCases) { mode in
                        StudioSegmentOption(
                            title: mode.shortLabel,
                            active: state.touchInputMode == mode,
                            expand: true,
                            action: { setTouchInputMode(mode) }
                        )
                    }
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11.5)

            hairline

            VStack(alignment: .leading, spacing: 8) {
                HStack {
                    Text("三指手势与四指调度中心")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.text)
                    Spacer()
                    if !state.resolvedMultiFingerPolicySummary.isEmpty {
                        Text(state.resolvedMultiFingerPolicySummary)
                            .font(.system(size: 11, design: .monospaced))
                            .foregroundStyle(theme.accentDeepColor)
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
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11.5)

            hairline

            HStack(spacing: 12) {
                Text("指针速度增益")
                    .font(.system(size: 13, weight: .medium))
                    .foregroundStyle(StudioPalette.text)

                Spacer(minLength: 8)

                Slider(value: gainBinding, in: 0.5...2.0, step: 0.05)
                    .tint(theme.accentColor)
                    .frame(width: 170)

                Text(String(format: "%.2fx", state.pointerSpeedGain))
                    .font(.system(size: 11.5, weight: .semibold, design: .monospaced))
                    .monospacedDigit()
                    .foregroundStyle(StudioPalette.text2)
                    .frame(width: 44, alignment: .trailing)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11.5)
        }
    }

    // MARK: - 7. 剪贴板

    private var clipboardSettingsCard: some View {
        oinkCard {
            controlToggleRow(
                title: "跨端剪贴板双向同步",
                subtitle: "纯文本 UTF-8，上限 64 KB",
                isOn: state.clipboardSyncEnabled,
                action: { setClipboardSyncEnabled(!state.clipboardSyncEnabled) }
            )
        }
    }

    // MARK: - 8. 音频

    private var audioSettingsCard: some View {
        let activeTargets = state.activeSessions.filter {
            !$0.deviceID.isEmpty && state.audioTargetDeviceIDs.contains($0.deviceID)
        }

        return oinkCard {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("音频输出至副屏")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.text)
                    Text(activeTargets.isEmpty ? "在设备行点击扬声器图标切换" : activeTargets.map(\.deviceName).joined(separator: "、"))
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.text3)
                        .lineLimit(1)
                }
                Spacer(minLength: 8)
                StudioStatusBadge(
                    text: state.audioActive ? "输出中" : "仅本机",
                    tone: state.audioActive ? .accent : .neutral
                )
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11.5)

            hairline

            controlToggleRow(
                title: "路由时本机静音",
                isOn: state.audioMuteHost,
                action: { setAudioMuteHost(!state.audioMuteHost) }
            )

            hairline

            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    HStack(spacing: 8) {
                        Text("平板虚拟麦克风")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(StudioPalette.text)
                        StudioStatusBadge(
                            text: state.virtualMicDriverInstalled ? "已安装" : "未安装",
                            tone: state.virtualMicDriverInstalled ? .positive : .neutral
                        )
                    }
                    if let msg = state.virtualMicStatusMessage, !msg.isEmpty {
                        Text(msg)
                            .font(.system(size: 11.5))
                            .foregroundStyle(StudioPalette.text3)
                            .lineLimit(1)
                    }
                }

                Spacer(minLength: 8)

                if state.virtualMicDriverInstalled {
                    Button(state.virtualMicBusy ? "处理中…" : "卸载插件") {
                        uninstallVirtualMicDriver()
                    }
                    .buttonStyle(StudioSecondaryButtonStyle())
                    .disabled(state.virtualMicBusy)
                } else {
                    Button(state.virtualMicBusy ? "安装中…" : "一键安装") {
                        installVirtualMicDriver()
                    }
                    .buttonStyle(StudioPrimaryButtonStyle())
                    .disabled(state.virtualMicBusy)
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11.5)

            hairline

            controlToggleRow(
                title: "手机收音时自动切换系统默认麦克风",
                subtitle: "开启虚拟麦或 Vibe 模式收音时自动切至 DeskMate Mic，结束或断连后自动还原",
                isOn: state.autoSwitchDefaultInputForVirtualMic,
                action: { setAutoSwitchDefaultInputForVirtualMic(!state.autoSwitchDefaultInputForVirtualMic) }
            )
        }
    }

    // MARK: - 10. 系统

    private var systemSettingsCard: some View {
        let u = state.update
        let busy = (u.phase == .checking || u.phase == .downloading ||
                    u.phase == .verifying || u.phase == .installing)

        return oinkCard {
            permissionCompactRow(
                title: "屏幕录制权限",
                granted: state.screenPermission,
                actionTitle: "前往授权",
                action: { openPermission(true) }
            )

            hairline

            HStack(spacing: 12) {
                HStack(spacing: 8) {
                    Text("辅助功能权限")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.text)
                    StudioStatusBadge(
                        text: state.inputPermission ? "已授权" : "未授权",
                        tone: state.inputPermission ? .positive : .warning
                    )
                }
                Spacer(minLength: 8)
                if state.inputPermission {
                    Button("系统设置") { openPermission(false) }
                        .buttonStyle(StudioSecondaryButtonStyle())
                } else {
                    Button("重置") { requestAccessibility(true) }
                        .buttonStyle(StudioSecondaryButtonStyle())
                    Button("一键授权") { requestAccessibility(false) }
                        .buttonStyle(StudioPrimaryButtonStyle())
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11)

            hairline

            HStack(spacing: 12) {
                HStack(spacing: 8) {
                    Text("本地网络权限")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.text)
                    StudioStatusBadge(
                        text: state.lan.running ? "正常" : (state.lan.enabled ? "待就绪" : "已关闭"),
                        tone: state.lan.running ? .positive : .neutral
                    )
                }
                Spacer(minLength: 8)
                Text(state.lan.bonjourStatus)
                    .font(.system(size: 11.5))
                    .foregroundStyle(StudioPalette.text3)
                    .lineLimit(1)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11)

            hairline

            controlToggleRow(
                title: "自动检查更新",
                isOn: u.autoCheckEnabled,
                action: { setAutoCheckUpdates(!u.autoCheckEnabled) }
            )

            hairline

            HStack(spacing: 12) {
                let subtitle: String = {
                    if let err = u.errorMessage, !err.isEmpty {
                        return err
                    }
                    var parts: [String] = [u.statusText]
                    if !u.lastCheckedText.isEmpty {
                        parts.append("上次检查 \(u.lastCheckedText)")
                    }
                    if !u.nextRetryText.isEmpty && !u.statusText.contains(u.nextRetryText) {
                        parts.append(u.nextRetryText)
                    }
                    return parts.joined(separator: " · ")
                }()

                VStack(alignment: .leading, spacing: 2) {
                    Text("当前版本 v\(u.currentVersion)")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(StudioPalette.text)
                    Text(subtitle)
                        .font(.system(size: 11.5))
                        .foregroundStyle(u.phase == .failed ? StudioPalette.warning : StudioPalette.text3)
                        .lineLimit(1)
                        .truncationMode(.tail)
                }

                Spacer(minLength: 8)

                if u.phase == .available {
                    if u.isUpdateSkipped {
                        Button("恢复提醒") { clearSkippedUpdate() }
                            .buttonStyle(StudioSecondaryButtonStyle())
                    } else {
                        Button("跳过此版本") { skipUpdate() }
                            .buttonStyle(StudioSecondaryButtonStyle())
                    }
                    Button("立即更新") { installUpdate() }
                        .buttonStyle(StudioPrimaryButtonStyle())
                } else {
                    Button(busy ? "检查中…" : "检查更新") { checkForUpdates() }
                        .buttonStyle(StudioSecondaryButtonStyle())
                        .disabled(busy)
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 11.5)
        }
    }

    private func permissionCompactRow(title: String, granted: Bool, actionTitle: String, action: @escaping () -> Void) -> some View {
        HStack(spacing: 12) {
            HStack(spacing: 8) {
                Text(title)
                    .font(.system(size: 13, weight: .medium))
                    .foregroundStyle(StudioPalette.text)
                StudioStatusBadge(
                    text: granted ? "已授权" : "未授权",
                    tone: granted ? .positive : .warning
                )
            }
            Spacer(minLength: 8)
            Button(granted ? "系统设置" : actionTitle, action: action)
                .buttonStyle(StudioSecondaryButtonStyle())
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 11)
    }
}
