import AppKit
import SwiftUI

extension HostWindow {
    // MARK: - Top Bar (Quiet Squircle Centered Pill Nav)

    var topBar: some View {
        ZStack {
            HStack(spacing: 12) {
                HStack(spacing: 10) {
                    DualDisplayGlyph(linked: state.linked, streaming: streaming, size: 32)

                    Text("DeskMate")
                        .font(.system(size: 14, weight: .semibold))
                        .foregroundStyle(StudioPalette.ink)

                    StudioStatusBadge(text: state.badge, tone: badgeTone)
                }

                Spacer(minLength: 16)

                Text(usbChannelText)
                    .font(.system(size: 11.5))
                    .foregroundStyle(StudioPalette.inkMuted)
                    .lineLimit(1)
            }

            // Centered pill navigation
            HStack(spacing: 2) {
                ForEach(Page.allCases, id: \.self) { tab in
                    topTabButton(tab)
                }
            }
            .padding(3)
            .background(Capsule().fill(StudioPalette.subtleSurface))
            .overlay(Capsule().stroke(StudioPalette.softHairline, lineWidth: 1.0))
        }
        .padding(.leading, 78)
        .padding(.trailing, 20)
        .padding(.vertical, 10)
        .background(StudioPalette.cardSurface)
    }

    private func topTabButton(_ tab: Page) -> some View {
        let active = (model.page == tab)
        return Button {
            model.page = tab
        } label: {
            Text(tab.rawValue)
                .font(.system(size: 12, weight: .medium))
                .foregroundStyle(active ? StudioPalette.ink : StudioPalette.inkSecondary)
                .padding(.horizontal, 14)
                .padding(.vertical, 5.5)
                .background(
                    Capsule()
                        .fill(active ? StudioPalette.cardSurface : Color.clear)
                        .shadow(color: active ? Color.black.opacity(0.06) : Color.clear, radius: 2, x: 0, y: 1)
                )
                .contentShape(Capsule())
        }
        .buttonStyle(.plain)
    }

    private var usbChannelText: String {
        if !state.serviceRunning {
            return "服务已停止"
        }
        if let blocked = state.blockedDeviceName, !blocked.isEmpty, state.activeSessions.isEmpty {
            return "\(blocked) · 已拦截"
        }
        if state.activeSessions.isEmpty, let manual = state.manuallyDisconnectedDeviceNames.first {
            return "\(manual) · 已手动断开"
        }
        if state.activeSessions.isEmpty, let passive = state.passivelyDisconnectedDeviceNames.first {
            return "\(passive) · 连接已断开"
        }
        if state.activeSessions.count > 1 {
            return "已接入 \(state.activeSessions.count) 台设备"
        }
        if state.linked {
            if let name = state.connectedDeviceName, !name.isEmpty {
                return "\(name) · USB-C 直连"
            }
            return "USB-C 直连就绪"
        }
        return "等待 USB 接入"
    }

    // MARK: - Diagnostics Page

    var diagnosticsContent: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack(alignment: .center, spacing: 10) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("运行诊断日志")
                        .font(.system(size: 17, weight: .semibold))
                        .foregroundStyle(StudioPalette.ink)
                    Text("实时查看 USB AOA 链路、编码器协商与触控注入快照。")
                        .font(.system(size: 12))
                        .foregroundStyle(StudioPalette.inkSecondary)
                }

                Spacer()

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
            .frame(minHeight: 280, maxHeight: 380)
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

    // MARK: - Bottom Whisper Bar

    var whisperBar: some View {
        HStack(spacing: 12) {
            Text("USB-C AOA 硬件直连 · \(state.autoVirtualDisplay ? "自动 HiDPI 虚拟屏" : state.source)")
                .font(.system(size: 11))
                .foregroundStyle(StudioPalette.inkMuted)
                .lineLimit(1)

            Spacer(minLength: 10)

            if !state.streamSummary.isEmpty {
                Text(state.streamSummary)
                    .font(.system(size: 11, design: .monospaced))
                    .monospacedDigit()
                    .foregroundStyle(StudioPalette.inkSecondary)
                    .lineLimit(1)
            }

            Button {
                copy()
                model.copiedDiagnostics = true
                DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) {
                    model.copiedDiagnostics = false
                }
            } label: {
                Text(model.copiedDiagnostics ? "已复制" : "复制摘要")
                    .font(.system(size: 11, weight: .medium))
                    .foregroundStyle(model.copiedDiagnostics ? StudioPalette.accent : StudioPalette.inkSecondary)
            }
            .buttonStyle(StudioFlatActionStyle())
        }
        .padding(.horizontal, 20)
        .frame(height: 32)
        .background(StudioPalette.cardSurface)
    }
}
