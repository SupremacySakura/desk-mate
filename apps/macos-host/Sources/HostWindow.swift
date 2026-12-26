import AppKit
import SwiftUI

struct HostWindow: View {
    enum NavMode: Equatable {
        case devices
        case add
        case settings
    }

    @Environment(\.accessibilityReduceMotion) private var systemReduceMotion
    @ObservedObject var model: HostWindowModel
    @ObservedObject var theme = OinkThemeStore.shared

    let chooseSource: (UInt32) -> Void
    let setAutoVirtual: (Bool) -> Void
    let setWindowSnapbackEnabled: (Bool) -> Void
    let setPosition: (DisplayPosition) -> Void
    let setDefaultPosition: (DisplayPosition) -> Void
    let selectLink: (UInt64) -> Void
    let setLinkPosition: (UInt64, DisplayPosition) -> Void
    let setLinkScalePreset: (UInt64, DisplayScalePreset) -> Void
    let setLinkWorkMode: (UInt64, Int32) -> Void
    let setLinkMirrorSource: (UInt64, UInt32?) -> Void
    let disconnectLink: (UInt64) -> Void
    let reconnectDevice: (String?) -> Void
    let applyDisplayLayout: ([(displayID: UInt32, origin: CGPoint)]) -> Void
    let refreshDisplays: () -> Void
    let setVideo: (Bool) -> Void
    let setInput: (Bool) -> Void
    let setClipboardSyncEnabled: (Bool) -> Void
    let setAudioDeviceEnabled: (String, Bool) -> Void
    let setAudioMuteHost: (Bool) -> Void
    let toggleLinkMic: (UInt64) -> Void
    let installVirtualMicDriver: () -> Void
    let uninstallVirtualMicDriver: () -> Void
    let setAutoSwitchDefaultInputForVirtualMic: (Bool) -> Void
    let setTouchInputMode: (TouchInputMode) -> Void
    let setMultiFingerGestureMode: (MultiFingerGestureMode) -> Void
    let setPointerSpeedGain: (Double) -> Void
    let openTrackpadSettings: () -> Void
    let openPermission: (Bool) -> Void
    let requestAccessibility: (Bool) -> Void
    let setLaunchAtLogin: (Bool) -> Void
    let openLoginItemsSettings: () -> Void
    let setAutoStartService: (Bool) -> Void
    let setAutoConnectOnPlug: (Bool) -> Void
    let setLanEnabled: (Bool) -> Void
    let selectLanIp: (String) -> Void
    let refreshLanPairing: () -> Void
    let clearLanTrustedDevices: () -> Void
    let installUsbNetHelper: () -> Void
    let uninstallUsbNetHelper: () -> Void
    let setUsbNetEnabled: (Bool) -> Void
    let setUsbNetRoutingMode: (UsbNetRoutingMode) -> Void
    let reconnectUsbNetHelper: () -> Void
    let setIdleFrameRatePolicy: (IdleFrameRatePolicy) -> Void
    let setServiceRunning: (Bool) -> Void
    let refreshDevices: () -> Void
    let connectPendingDevice: (String) -> Void
    let setDeviceAllowed: (String, Bool) -> Void
    let setDeviceManualConnectOnly: (String, Bool) -> Void
    let setDevicePreferredPosition: (String, DisplayPosition?) -> Void
    let renameDevice: (String, String) -> Void
    let removeDevice: (String) -> Void
    let copyDeviceID: (String) -> Void
    let copyText: (String) -> Void
    let checkForUpdates: () -> Void
    let installUpdate: () -> Void
    let skipUpdate: () -> Void
    let clearSkippedUpdate: () -> Void
    let setAutoCheckUpdates: (Bool) -> Void
    let setUpdateMirrorPrefix: (String) -> Void
    let openReleasesPage: () -> Void
    let togglePerformanceMonitor: () -> Void
    let retry: () -> Void
    let copy: () -> Void

    var state: HostWindowState { model.state }

    var reduceMotion: Bool {
        systemReduceMotion || theme.reduceMotion
    }

    var sidebarCollapsed: Bool {
        theme.sidebarCollapsed && model.navMode == .devices
    }

    var sidebarWidth: CGFloat {
        sidebarCollapsed ? 62 : 226
    }

    var streaming: Bool {
        state.badge == "会话已建立" || state.badge.contains("运行中") || state.liveFps > 0
    }

    var badgeTone: StudioTone {
        if state.badge == "会话已建立" || state.badge.contains("运行中") || state.badge == "测试模式" {
            return .accent
        }
        switch state.badge {
        case "出错":
            return .danger
        case "待授权", "未就绪", "已拦截", "连接已断开":
            return .warning
        case "已手动断开":
            return .neutral
        case "USB 已连接":
            return .positive
        default:
            if state.badge.contains("已连接") {
                return .positive
            }
            return .neutral
        }
    }

    var body: some View {
        ZStack(alignment: .bottom) {
            StudioPalette.surface
                .ignoresSafeArea()

            VStack(spacing: 0) {
                oinkTopBar
                    .frame(height: 44)

                HStack(spacing: 0) {
                    leftSidebar
                        .frame(width: sidebarWidth)
                        .background(StudioPalette.surface)

                    rightMainPane
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                        .background(StudioPalette.surface)
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity)
            }
            .animation(reduceMotion ? .easeOut(duration: 0.12) : .spring(duration: 0.24, bounce: 0), value: sidebarCollapsed)

            if let toastMessage = model.clipboardToastMessage, !toastMessage.isEmpty {
                clipboardToastPill(text: toastMessage, isWarning: model.clipboardToastIsWarning)
                    .padding(.leading, sidebarWidth)
                    .padding(.bottom, model.navMode == .devices ? 58 : 22)
                    .allowsHitTesting(false)
                    .transition(
                        reduceMotion
                            ? .opacity
                            : .asymmetric(
                                insertion: .opacity
                                    .combined(with: .scale(scale: 0.96, anchor: .bottom))
                                    .combined(with: .offset(y: 6)),
                                removal: .opacity.combined(with: .offset(y: 4))
                            )
                    )
            }
        }
        .preferredColorScheme(theme.appearanceMode.preferredColorScheme)
        .animation(
            reduceMotion ? .easeOut(duration: 0.14) : .spring(duration: 0.26, bounce: 0),
            value: model.clipboardToastMessage
        )
        .frame(minWidth: 900, minHeight: 560)
    }

    // MARK: - 44px Fused Top Bar

    private var oinkTopBar: some View {
        let perfActive = state.performanceMonitorVisible
        let collapseHovered = (model.hoveredSidebarItemID == "topbar:collapse")
        let backHovered = (model.hoveredSidebarItemID == "topbar:back")
        let perfHovered = (model.hoveredSidebarItemID == "topbar:perf")

        return HStack(spacing: 8) {
            // Native macOS traffic light safe area
            Color.clear
                .frame(width: 72, height: 1)

            if model.navMode == .devices {
                Button {
                    theme.sidebarCollapsed.toggle()
                } label: {
                    Image(systemName: "sidebar.left")
                        .font(.system(size: 13.5, weight: .medium))
                        .foregroundStyle(collapseHovered ? StudioPalette.text : StudioPalette.text2)
                        .frame(width: 28, height: 28)
                        .background(
                            RoundedRectangle(cornerRadius: 8, style: .continuous)
                                .fill(collapseHovered ? StudioPalette.hover : Color.clear)
                        )
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .onHover { hovering in
                    setHover("topbar:collapse", hovering)
                }
                .help(theme.sidebarCollapsed ? "展开左侧栏" : "折叠左侧栏")
                .accessibilityLabel(theme.sidebarCollapsed ? "展开左侧栏" : "折叠左侧栏")

                HStack(spacing: 6) {
                    OinkBrandLogo(size: 17)
                    Text("桌伴副屏")
                        .font(.system(size: 13, weight: .semibold))
                        .tracking(-0.2)
                        .foregroundStyle(StudioPalette.text)
                }
                .padding(.leading, 2)
            } else {
                Button {
                    model.navMode = .devices
                } label: {
                    HStack(spacing: 5) {
                        Image(systemName: "chevron.left")
                            .font(.system(size: 12, weight: .semibold))
                        Text("返回")
                            .font(.system(size: 12.5, weight: .medium))
                    }
                    .foregroundStyle(StudioPalette.text)
                    .padding(.horizontal, 9)
                    .padding(.vertical, 5)
                    .background(
                        RoundedRectangle(cornerRadius: 8, style: .continuous)
                            .fill(backHovered ? StudioPalette.hover : Color.clear)
                    )
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .onHover { hovering in
                    setHover("topbar:back", hovering)
                }
                .help("返回主界面")

                Text(model.navMode == .add ? "添加设备" : "设置")
                    .font(.system(size: 13.5, weight: .semibold))
                    .tracking(-0.2)
                    .foregroundStyle(StudioPalette.text)
                    .padding(.leading, 2)
            }

            Spacer(minLength: 12)

            if state.update.hasVisibleUpdate {
                globalUpdateBadge
            }

            Button {
                togglePerformanceMonitor()
            } label: {
                HStack(spacing: 5.5) {
                    Image(systemName: "waveform.path.ecg")
                        .font(.system(size: 11.5, weight: .semibold))
                    Text("性能窗")
                        .font(.system(size: 11.5, weight: .semibold))
                }
                .foregroundStyle(perfActive ? theme.accentDeepColor : (perfHovered ? StudioPalette.text : StudioPalette.text2))
                .padding(.horizontal, 11)
                .padding(.vertical, 5.5)
                .background(
                    Capsule()
                        .fill(perfActive ? theme.accentSoftColor : (perfHovered ? StudioPalette.hover : StudioPalette.well))
                )
                .overlay(
                    Capsule()
                        .stroke(perfActive ? theme.accentBorderColor : StudioPalette.line, lineWidth: 1.0)
                )
                .contentShape(Capsule())
            }
            .buttonStyle(.plain)
            .onHover { hovering in
                setHover("topbar:perf", hovering)
            }
            .help(perfActive ? "隐藏独立性能监测窗" : "打开独立性能监测窗")
            .accessibilityLabel(perfActive ? "隐藏独立性能监测窗" : "打开独立性能监测窗")
        }
        .padding(.trailing, 14)
        .background(StudioPalette.surface)
    }

    private var globalUpdateBadge: some View {
        let u = state.update
        let hovered = (model.hoveredSidebarItemID == "topbar:update")
        let labelText: String = {
            if u.phase == .available, let version = u.availableVersion, !version.isEmpty {
                return "v\(version)"
            }
            let pct = Int((u.progress * 100.0).rounded())
            return "更新 \(pct)%"
        }()

        return Button {
            model.settingsSection = .system
            model.scrollTargetSection = .system
            model.navMode = .settings
        } label: {
            HStack(spacing: 4.5) {
                Image(systemName: "arrow.down.circle")
                    .font(.system(size: 11, weight: .semibold))
                Text(labelText)
                    .font(.system(size: 11, weight: .semibold, design: .monospaced))
                    .monospacedDigit()
            }
            .foregroundStyle(theme.accentDeepColor)
            .padding(.horizontal, 9.5)
            .padding(.vertical, 5.5)
            .background(
                Capsule()
                    .fill(hovered ? theme.accentSoftColor.opacity(0.95) : theme.accentSoftColor)
            )
            .overlay(
                Capsule()
                    .stroke(theme.accentBorderColor, lineWidth: 1.0)
            )
            .contentShape(Capsule())
        }
        .buttonStyle(.plain)
        .onHover { hovering in
            setHover("topbar:update", hovering)
        }
        .help(u.phase == .available ? "发现新版本 \(u.availableVersion.map { "v\($0)" } ?? "")，点击查看详情" : u.statusText)
        .accessibilityLabel(u.phase == .available ? "发现新版本，点击查看更新详情" : "正在更新，点击查看详情")
    }

    // MARK: - Three-State Left Sidebar

    private var leftSidebar: some View {
        VStack(spacing: 0) {
            Group {
                switch model.navMode {
                case .devices:
                    homeSidebarContent
                case .add:
                    addDeviceSidebarContent
                case .settings:
                    settingsSidebarContent
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)

            sidebarFooter
        }
    }

    private var rightMainPane: some View {
        Group {
            switch model.navMode {
            case .devices:
                homeCanvasPane
            case .add:
                addDeviceCanvasPane
            case .settings:
                settingsDetailPane
            }
        }
    }

    // MARK: - Fixed Sidebar Footer (+ / ⚙ / ⏻ + version)

    private var sidebarFooter: some View {
        let inAdd = (model.navMode == .add)
        let inSettings = (model.navMode == .settings)
        let hoverAdd = (model.hoveredSidebarItemID == "footer:add")
        let hoverSettings = (model.hoveredSidebarItemID == "footer:settings")
        let hoverPower = (model.hoveredSidebarItemID == "footer:power")

        let addButton = Button {
            model.navMode = inAdd ? .devices : .add
        } label: {
            Image(systemName: "plus")
                .font(.system(size: 14, weight: .semibold))
                .foregroundStyle(inAdd ? theme.accentDeepColor : (hoverAdd ? StudioPalette.text : StudioPalette.text2))
                .frame(width: 30, height: 30)
                .background(
                    RoundedRectangle(cornerRadius: 9, style: .continuous)
                        .fill(inAdd ? theme.accentSoftColor : (hoverAdd ? StudioPalette.hover : Color.clear))
                )
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .onHover { hovering in setHover("footer:add", hovering) }
        .help(inAdd ? "返回设备列表" : "添加无线/扫码设备")
        .accessibilityLabel(inAdd ? "返回设备列表" : "添加设备")

        let settingsButton = Button {
            model.navMode = inSettings ? .devices : .settings
        } label: {
            Image(systemName: "gearshape")
                .font(.system(size: 14.5, weight: .medium))
                .foregroundStyle(inSettings ? theme.accentDeepColor : (hoverSettings ? StudioPalette.text : StudioPalette.text2))
                .frame(width: 30, height: 30)
                .background(
                    RoundedRectangle(cornerRadius: 9, style: .continuous)
                        .fill(inSettings ? theme.accentSoftColor : (hoverSettings ? StudioPalette.hover : Color.clear))
                )
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .onHover { hovering in setHover("footer:settings", hovering) }
        .help(inSettings ? "返回设备列表" : "打开设置")
        .accessibilityLabel(inSettings ? "返回设备列表" : "打开设置")

        let powerButton = Button {
            setServiceRunning(!state.serviceRunning)
        } label: {
            Image(systemName: "power")
                .font(.system(size: 14, weight: .semibold))
                .foregroundStyle(state.serviceRunning ? StudioPalette.successText : (hoverPower ? StudioPalette.text2 : StudioPalette.text3))
                .frame(width: 30, height: 30)
                .background(
                    RoundedRectangle(cornerRadius: 9, style: .continuous)
                        .fill(state.serviceRunning ? StudioPalette.positiveWash : (hoverPower ? StudioPalette.hover : Color.clear))
                )
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .onHover { hovering in setHover("footer:power", hovering) }
        .help(state.serviceRunning ? "停止串流服务" : "启动串流服务")
        .accessibilityLabel(state.serviceRunning ? "停止串流服务" : "启动串流服务")

        return Group {
            if sidebarCollapsed {
                VStack(spacing: 6) {
                    addButton
                    settingsButton
                    powerButton
                }
                .padding(.vertical, 10)
                .frame(maxWidth: .infinity)
                .background(StudioPalette.surface)
            } else {
                HStack(spacing: 5) {
                    addButton
                    settingsButton
                    powerButton

                    Spacer(minLength: 4)

                    Text("v\(state.update.currentVersion)")
                        .font(.system(size: 11, design: .monospaced))
                        .monospacedDigit()
                        .foregroundStyle(StudioPalette.text3)
                        .lineLimit(1)
                }
                .padding(.horizontal, 12)
                .frame(height: 44)
                .background(StudioPalette.surface)
            }
        }
    }

    private func clipboardToastPill(text: String, isWarning: Bool) -> some View {
        HStack(spacing: 8) {
            Circle()
                .fill(isWarning ? StudioPalette.warning : StudioPalette.success)
                .frame(width: 6, height: 6)

            Text(text)
                .font(.system(size: 12, weight: .medium))
                .foregroundStyle(StudioPalette.text)
                .lineLimit(1)
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 7.5)
        .background(
            Capsule()
                .fill(isWarning ? StudioPalette.warningWash : StudioPalette.pop)
                .shadow(color: Color.black.opacity(0.08), radius: 8, x: 0, y: 3)
        )
        .overlay(
            Capsule()
                .stroke(isWarning ? StudioPalette.warningBorder : StudioPalette.line2, lineWidth: 1.0)
        )
    }

    func setHover(_ key: String, _ hovering: Bool) {
        if hovering {
            model.hoveredSidebarItemID = key
        } else if model.hoveredSidebarItemID == key {
            model.hoveredSidebarItemID = nil
        }
    }

    func controlToggleRow(title: String, subtitle: String? = nil, isOn: Bool, action: @escaping () -> Void) -> some View {
        HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 2) {
                Text(title)
                    .font(.system(size: 13, weight: .medium))
                    .foregroundStyle(StudioPalette.text)
                if let subtitle, !subtitle.isEmpty {
                    Text(subtitle)
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.text3)
                        .lineLimit(1)
                        .truncationMode(.tail)
                }
            }

            Spacer(minLength: 10)

            StudioHairlineToggle(isOn: isOn, action: action)
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 12)
    }
}
