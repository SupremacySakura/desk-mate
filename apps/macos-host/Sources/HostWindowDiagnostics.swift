import AppKit
import SwiftUI

extension HostWindow {
    // MARK: - Diagnostics Section (inside Settings -> 诊断)

    var diagnosticsContent: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack(alignment: .center, spacing: 10) {
                Text("实时查看 USB AOA 链路、编码器协商与触控注入快照。")
                    .font(.system(size: 12))
                    .foregroundStyle(StudioPalette.inkSecondary)

                Spacer(minLength: 10)

                if state.canRetry {
                    Button("重新建立连接") { retry() }
                        .buttonStyle(StudioSecondaryButtonStyle())
                }

                Button(model.copiedFaultSummary ? "已复制摘要" : "复制诊断摘要") {
                    copyText(diagnosticSummaryText)
                    model.copiedFaultSummary = true
                    DispatchQueue.main.asyncAfter(deadline: .now() + 1.8) {
                        model.copiedFaultSummary = false
                    }
                }
                .buttonStyle(StudioSecondaryButtonStyle())

                Button(model.copiedDiagnostics ? "已复制到剪贴板" : "复制全部日志") {
                    copy()
                    model.copiedDiagnostics = true
                    DispatchQueue.main.asyncAfter(deadline: .now() + 1.8) {
                        model.copiedDiagnostics = false
                    }
                }
                .buttonStyle(StudioPrimaryButtonStyle())
            }

            if !state.activeSessions.isEmpty {
                HStack(spacing: 12) {
                    Text("生效色彩与动态范围")
                        .font(.system(size: 12, weight: .semibold))
                        .foregroundStyle(StudioPalette.ink)
                    Text(state.activeSessions.map { "\($0.deviceName)：\($0.effectiveColorSpaceLabel)" }.joined(separator: "  ·  "))
                        .font(.system(size: 12))
                        .foregroundStyle(StudioPalette.inkSecondary)
                        .lineLimit(1)
                        .truncationMode(.tail)
                    Spacer(minLength: 8)
                }
                .padding(.horizontal, 14)
                .padding(.vertical, 9)
                .background(
                    RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                        .fill(StudioPalette.cardSurface)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                        .stroke(StudioPalette.hairline, lineWidth: 1.0)
                )
            }

            if state.faultKind != "none" && !state.faultTitle.isEmpty {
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
                    Spacer(minLength: 8)
                    if state.faultAction == "copy_stop_command" && !state.faultStopCommand.isEmpty {
                        Button(model.copiedFaultStopCommand ? "已复制命令" : "复制停服命令") {
                            copyText(state.faultStopCommand)
                            model.copiedFaultStopCommand = true
                            DispatchQueue.main.asyncAfter(deadline: .now() + 1.8) {
                                model.copiedFaultStopCommand = false
                            }
                        }
                        .buttonStyle(StudioSecondaryButtonStyle())
                        .fixedSize()
                    }
                }
                .padding(.horizontal, 14)
                .padding(.vertical, 10)
                .background(
                    RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                        .fill(state.faultIsWarning ? StudioPalette.warningWash : StudioPalette.cardSurface)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                        .stroke(state.faultIsWarning ? Color.clear : StudioPalette.hairline, lineWidth: 1.0)
                )
            }

            ScrollView(.vertical, showsIndicators: true) {
                Text(diagnosticText)
                    .font(.system(size: 11.5, design: .monospaced))
                    .foregroundStyle(StudioPalette.inkSecondary)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(16)
                    .textSelection(.enabled)
            }
            .frame(minHeight: 300, maxHeight: 440)
            .background(StudioPalette.cardSurface)
            .clipShape(RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous))
            .overlay(
                RoundedRectangle(cornerRadius: StudioPalette.cardRadius, style: .continuous)
                    .stroke(StudioPalette.hairline, lineWidth: 1.0)
            )
        }
    }

    private var diagnosticSummaryText: String {
        let trimmed = state.faultSummary.trimmingCharacters(in: .whitespacesAndNewlines)
        if !trimmed.isEmpty {
            return trimmed
        }
        return diagnosticText
    }

    private var diagnosticText: String {
        if !state.diagnostic.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            return state.diagnostic
        }
        return """
        state: \(state.badge)
        service_running: \(state.serviceRunning) (auto_start=\(state.autoStartService), launch_at_login=\(state.launchAtLogin))
        linked: \(state.linked)
        device: \(state.connectedDeviceName ?? "none")
        paired_devices: \(state.pairedDevices.count)
        source: \(state.source)
        auto_virtual_display: \(state.autoVirtualDisplay)
        window_snapback: \(state.windowSnapbackEnabled)
        position: \(state.position.shortLabel)
        video: \(state.video) (enabled=\(state.videoEnabled))
        input: \(state.input) (enabled=\(state.inputEnabled), mode=\(state.touchInputMode.displayName), multiFinger=\(state.multiFingerGestureMode.rawValue), backend=\(state.touchCapability.activeBackendLabel), events=\(state.inputEventCount))
        permissions: screen=\(state.screenPermission), accessibility=\(state.inputPermission)
        stream: \(state.streamSummary.isEmpty ? "none" : state.streamSummary)
        """
    }
}
