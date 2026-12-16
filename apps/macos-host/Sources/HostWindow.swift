import AppKit
import SwiftUI

struct HostWindow: View {
    enum RootMode: Equatable {
        case home
        case settings
    }

    enum SettingsSection: String, CaseIterable, Identifiable {
        case general = "通用"
        case display = "显示与布局"
        case touch = "触控输入"
        case audio = "音频"
        case permissions = "权限"
        case updates = "软件更新"
        case diagnostics = "诊断"

        var id: String { rawValue }

        var glyphName: String {
            switch self {
            case .general: return "settings"
            case .display: return "display"
            case .touch: return "touch"
            case .audio: return "audio"
            case .permissions: return "permissions"
            case .updates: return "update"
            case .diagnostics: return "diagnostics"
            }
        }
    }

    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @ObservedObject var model: HostWindowModel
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
    let setTouchInputMode: (TouchInputMode) -> Void
    let setMultiFingerGestureMode: (MultiFingerGestureMode) -> Void
    let openTrackpadSettings: () -> Void
    let openPermission: (Bool) -> Void
    let requestAccessibility: (Bool) -> Void
    let setLaunchAtLogin: (Bool) -> Void
    let openLoginItemsSettings: () -> Void
    let setAutoStartService: (Bool) -> Void
    let setAutoConnectOnPlug: (Bool) -> Void
    let setLanEnabled: (Bool) -> Void
    let refreshLanPairing: () -> Void
    let clearLanTrustedDevices: () -> Void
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
    let setAutoCheckUpdates: (Bool) -> Void
    let setUpdateMirrorPrefix: (String) -> Void
    let openReleasesPage: () -> Void
    let retry: () -> Void
    let copy: () -> Void

    var state: HostWindowState { model.state }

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
            StudioPalette.shellSurface
                .ignoresSafeArea()

            HStack(spacing: 0) {
                leftSidebar
                    .frame(width: 288)
                    .background(StudioPalette.shellSurface)

                rightMainPane
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                    .background(StudioPalette.shellSurface)
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)

            if let toastMessage = model.clipboardToastMessage, !toastMessage.isEmpty {
                clipboardToastPill(text: toastMessage, isWarning: model.clipboardToastIsWarning)
                    .padding(.leading, 288)
                    .padding(.bottom, model.rootMode == .home ? 66 : 24)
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
        .animation(
            reduceMotion ? .easeOut(duration: 0.14) : .spring(duration: 0.28, bounce: 0),
            value: model.clipboardToastMessage
        )
        .frame(minWidth: 900, minHeight: 560)
    }

    private func clipboardToastPill(text: String, isWarning: Bool) -> some View {
        HStack(spacing: 8) {
            Circle()
                .fill(isWarning ? StudioPalette.warning : StudioPalette.positive)
                .frame(width: 6, height: 6)

            Text(text)
                .font(.system(size: 12, weight: .medium))
                .foregroundStyle(StudioPalette.ink)
                .lineLimit(1)
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 7.5)
        .background(
            Capsule()
                .fill(isWarning ? StudioPalette.warningWash : StudioPalette.cardSurface.opacity(0.96))
                .shadow(color: Color.black.opacity(0.08), radius: 8, x: 0, y: 3)
        )
        .overlay(
            Capsule()
                .stroke(isWarning ? StudioPalette.warningBorder : StudioPalette.hairline, lineWidth: 1.0)
        )
    }

    private var leftSidebar: some View {
        VStack(spacing: 0) {
            // Leave breathing room for macOS window traffic lights.
            Color.clear
                .frame(height: 36)

            Group {
                switch model.rootMode {
                case .home:
                    homeSidebarContent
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
            switch model.rootMode {
            case .home:
                homeCanvasPane
            case .settings:
                settingsDetailPane
            }
        }
    }

    private var sidebarFooter: some View {
        let inSettings = (model.rootMode == .settings)
        let hoverRefresh = (model.hoveredSidebarItemID == "footer:refresh")
        let hoverSettings = (model.hoveredSidebarItemID == "footer:settings")
        let hoverPower = (model.hoveredSidebarItemID == "footer:power")
        return HStack(spacing: 6) {
            Button {
                refreshDevices()
                refreshDisplays()
            } label: {
                StudioGlyph(name: "refresh", size: 16)
                    .foregroundStyle(hoverRefresh ? StudioPalette.ink : StudioPalette.inkSecondary)
                    .frame(width: 28, height: 28)
                    .background(
                        RoundedRectangle(cornerRadius: 8, style: .continuous)
                            .fill(hoverRefresh ? StudioPalette.rowHover : Color.clear)
                    )
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .onHover { hovering in
                model.hoveredSidebarItemID = hovering ? "footer:refresh" : (model.hoveredSidebarItemID == "footer:refresh" ? nil : model.hoveredSidebarItemID)
            }
            .help("刷新设备与显示器拓扑")
            .accessibilityLabel("刷新设备与显示器拓扑")

            Button {
                model.rootMode = inSettings ? .home : .settings
            } label: {
                StudioGlyph(name: "settings", size: 17)
                    .foregroundStyle(inSettings ? StudioPalette.accent : (hoverSettings ? StudioPalette.ink : StudioPalette.inkSecondary))
                    .frame(width: 28, height: 28)
                    .background(
                        RoundedRectangle(cornerRadius: 8, style: .continuous)
                            .fill(inSettings ? StudioPalette.accentSoft : (hoverSettings ? StudioPalette.rowHover : Color.clear))
                    )
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .onHover { hovering in
                model.hoveredSidebarItemID = hovering ? "footer:settings" : (model.hoveredSidebarItemID == "footer:settings" ? nil : model.hoveredSidebarItemID)
            }
            .help(inSettings ? "返回首页" : "打开设置")
            .accessibilityLabel(inSettings ? "返回首页" : "打开设置")

            Button {
                setServiceRunning(!state.serviceRunning)
            } label: {
                StudioGlyph(name: "power", size: 17)
                    .foregroundStyle(state.serviceRunning ? StudioPalette.positive : (hoverPower ? StudioPalette.inkSecondary : StudioPalette.inkMuted))
                    .frame(width: 28, height: 28)
                    .background(
                        RoundedRectangle(cornerRadius: 8, style: .continuous)
                            .fill(state.serviceRunning ? StudioPalette.positiveWash : (hoverPower ? StudioPalette.rowHover : Color.clear))
                    )
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .onHover { hovering in
                model.hoveredSidebarItemID = hovering ? "footer:power" : (model.hoveredSidebarItemID == "footer:power" ? nil : model.hoveredSidebarItemID)
            }
            .help(state.serviceRunning ? "停止串流服务" : "启动串流服务")
            .accessibilityLabel(state.serviceRunning ? "停止串流服务" : "启动串流服务")

            Spacer(minLength: 4)

            Text("v\(state.update.currentVersion)")
                .font(.system(size: 11, design: .monospaced))
                .monospacedDigit()
                .foregroundStyle(StudioPalette.inkMuted)
                .lineLimit(1)
        }
        .padding(.horizontal, 12)
        .frame(height: 44)
        .background(StudioPalette.shellSurface)
    }

    func controlToggleRow(title: String, subtitle: String, isOn: Bool, action: @escaping () -> Void) -> some View {
        HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 2) {
                Text(title)
                    .font(.system(size: 13, weight: .medium))
                    .foregroundStyle(StudioPalette.ink)
                Text(subtitle)
                    .font(.system(size: 11.5))
                    .foregroundStyle(StudioPalette.inkMuted)
                    .fixedSize(horizontal: false, vertical: true)
            }

            Spacer(minLength: 10)

            StudioHairlineToggle(isOn: isOn, action: action)
        }
        .padding(.horizontal, 18)
        .padding(.vertical, 12.5)
    }
}
