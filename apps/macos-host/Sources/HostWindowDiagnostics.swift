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

                Button(model.copiedDiagnostics ? "已复制到剪贴板" : "复制诊断信息") {
                    copy()
                    model.copiedDiagnostics = true
                    DispatchQueue.main.asyncAfter(deadline: .now() + 1.8) {
                        model.copiedDiagnostics = false
                    }
                }
                .buttonStyle(StudioPrimaryButtonStyle())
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
        position: \(state.position.shortLabel)
        video: \(state.video) (enabled=\(state.videoEnabled))
        input: \(state.input) (enabled=\(state.inputEnabled), mode=\(state.touchInputMode.displayName), backend=\(state.touchCapability.activeBackendLabel), events=\(state.inputEventCount))
        permissions: screen=\(state.screenPermission), accessibility=\(state.inputPermission)
        stream: \(state.streamSummary.isEmpty ? "none" : state.streamSummary)
        """
    }
}
