import AppKit
import SwiftUI

struct HostWindow: View {
    enum Page: String, CaseIterable {
        case display = "概览"
        case devices = "设备"
        case settings = "设置"
        case diagnostics = "诊断"
    }

    @ObservedObject var model: HostWindowModel
    let chooseSource: (UInt32) -> Void
    let setAutoVirtual: (Bool) -> Void
    let setPosition: (DisplayPosition) -> Void
    let setDefaultPosition: (DisplayPosition) -> Void
    let selectLink: (UInt64) -> Void
    let setLinkPosition: (UInt64, DisplayPosition) -> Void
    let disconnectLink: (UInt64) -> Void
    let reconnectDevice: (String?) -> Void
    let applyDisplayLayout: ([(displayID: UInt32, origin: CGPoint)]) -> Void
    let refreshDisplays: () -> Void
    let setVideo: (Bool) -> Void
    let setInput: (Bool) -> Void
    let setAudioDeviceEnabled: (String, Bool) -> Void
    let setAudioMuteHost: (Bool) -> Void
    let setTouchInputMode: (TouchInputMode) -> Void
    let openTrackpadSettings: () -> Void
    let openPermission: (Bool) -> Void
    let requestAccessibility: (Bool) -> Void
    let setLaunchAtLogin: (Bool) -> Void
    let openLoginItemsSettings: () -> Void
    let setAutoStartService: (Bool) -> Void
    let setServiceRunning: (Bool) -> Void
    let refreshDevices: () -> Void
    let setDeviceAllowed: (String, Bool) -> Void
    let setDevicePreferredPosition: (String, DisplayPosition?) -> Void
    let renameDevice: (String, String) -> Void
    let removeDevice: (String) -> Void
    let copyDeviceID: (String) -> Void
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
        ZStack {
            StudioBackground()

            VStack(spacing: 0) {
                topBar

                Rectangle()
                    .fill(StudioPalette.hairline)
                    .frame(height: 1.0)

                ScrollView(.vertical, showsIndicators: false) {
                    VStack(alignment: .leading, spacing: 16) {
                        switch model.page {
                        case .display:
                            displayOverviewContent
                        case .devices:
                            devicesContent
                        case .settings:
                            settingsContent
                        case .diagnostics:
                            diagnosticsContent
                        }
                    }
                    .frame(maxWidth: model.page == .display ? 940 : 800, alignment: .leading)
                    .padding(.horizontal, 24)
                    .padding(.vertical, 18)
                    .frame(maxWidth: .infinity)
                }

                Rectangle()
                    .fill(StudioPalette.hairline)
                    .frame(height: 1.0)

                whisperBar
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .frame(minWidth: 820, minHeight: 540)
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
        .padding(.horizontal, 16)
        .padding(.vertical, 11)
    }
}
