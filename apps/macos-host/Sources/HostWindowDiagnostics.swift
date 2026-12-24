import AppKit
import SwiftUI

extension HostWindow {
    // MARK: - 9. 诊断（大众视图 + 完整复制分层）

    private var primaryDiagnosticSession: ActiveDisplaySessionState? {
        if let lid = state.selectedLinkID, let match = state.activeSessions.first(where: { $0.linkID == lid }) {
            return match
        }
        return state.activeSessions.first
    }

    private var consumerStabilityLevel: PerformanceStabilityLevel {
        guard let session = primaryDiagnosticSession, session.linked else {
            return .offline
        }
        let sample = PerformanceSample(
            timestamp: 0,
            fps: Double(session.liveFps),
            rttMs: session.lanRttMs,
            bitrateMbps: session.liveBitrateMbps,
            lossPercent: session.lanLossPercent,
            fecRecovered: session.lanFecRecovered,
            transportLabel: session.transportLabel,
            connected: session.linked,
            streamKey: "\(session.linkID):\(session.lanDiagVideoStreamId):\(session.lanDiagKeyEpoch):\(session.isLan ? "lan" : "usb")",
            targetBitrateKbps: session.lanTargetBitrateKbps,
            fallbackReason: session.lanActiveFallbackReason,
            isIdleStatic: session.isIdleStatic,
            streaming: session.streaming,
            hasActiveAnomaly: session.hasActiveAnomaly
        )
        return PerformanceSampleRingBuffer.evaluateStability(samples: [sample])
    }

    var diagnosticsContent: some View {
        let session = primaryDiagnosticSession
        let level = consumerStabilityLevel
        let tone: StudioTone = {
            switch level {
            case .excellent: return .positive
            case .good: return .accent
            case .fluctuating: return .warning
            case .offline: return .neutral
            }
        }()

        let connectionTitle: String = {
            guard let session else { return "未连接" }
            if session.transportLabel.hasPrefix("USB IP") {
                return "有线 USB 高速直连"
            }
            return session.isLan ? "局域网无线" : "有线 USB 直连"
        }()
        let connectionSub: String = {
            guard let session else { return "插入数据线或扫码配对" }
            guard session.isLan else {
                return session.lanSilenced ? "已静默（USB IP 优先接管）" : "AOA 低延迟通道"
            }
            let isUsbIp = session.transportLabel.hasPrefix("USB IP")
            if session.lanSilenced {
                return "已静默（USB 优先接管）"
            }
            if session.transportLabel.contains("UDP+FEC") {
                return session.transportLabel
            }
            if session.transportLabel.contains("Fallback") || session.lanActiveFallbackReason != "none" {
                let prefix = isUsbIp ? "USB IP (TCP Fallback)" : "LAN TCP (Fallback)"
                return session.lanActiveFallbackReason == "none"
                    ? prefix
                    : "\(prefix) · \(session.lanActiveFallbackReason)"
            }
            return isUsbIp ? "USB IP (TCP)" : "LAN TCP"
        }()

        let smoothnessTitle: String = {
            guard let session, session.streaming else { return "--" }
            return "\(session.liveFps) FPS"
        }()
        let smoothnessSub: String = {
            guard let session, session.streaming else { return "等待推流" }
            if session.liveFps >= 55 { return "流畅稳定" }
            if session.liveFps >= 30 { return "基本流畅" }
            return "帧率偏低"
        }()

        let latencyTitle: String = {
            guard let session, session.linked else { return "--" }
            if !session.isLan { return "< 2 ms" }
            return session.lanRttMs > 0.05 ? String(format: "%.1f ms", session.lanRttMs) : "测量中"
        }()
        let latencySub: String = {
            guard let session, session.linked else { return "无活动链路" }
            if !session.isLan || session.lanRttMs <= 12.0 { return "跟手顺滑" }
            if session.lanRttMs <= 30.0 { return "响应正常" }
            return "略有延迟"
        }()

        let stabilityTitle: String = {
            guard let session, session.linked else { return "--" }
            if !session.isLan { return "100%" }
            let ok = max(0.0, 100.0 - session.lanLossPercent)
            return String(format: "%.1f%%", ok)
        }()
        let stabilitySub: String = {
            guard let session, session.linked else { return "待建立连接" }
            if !session.isLan { return "物理线路零丢包" }
            if session.lanFecRecovered > 0 { return "纠错恢复 \(session.lanFecRecovered) 次" }
            return session.lanLossPercent <= 0.5 ? "传输平稳" : "无线环境有干扰"
        }()

        return VStack(spacing: 0) {
            // Plain-language conclusion header
            HStack(spacing: 10) {
                Circle()
                    .fill(tone.dot)
                    .frame(width: 8, height: 8)

                VStack(alignment: .leading, spacing: 2) {
                    Text(level.consumerHeadline)
                        .font(.system(size: 13.5, weight: .semibold))
                        .foregroundStyle(StudioPalette.text)
                    Text(session.map { "\($0.deviceName) · \($0.effectiveColorSpaceLabel)" } ?? "连接设备后自动检测链路健康度")
                        .font(.system(size: 11.5))
                        .foregroundStyle(StudioPalette.text3)
                        .lineLimit(1)
                }

                Spacer(minLength: 8)

                StudioStatusBadge(text: level.rawValue, tone: tone)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12.5)

            Rectangle()
                .fill(StudioPalette.line)
                .frame(height: 1.0)
                .padding(.leading, 16)

            // 4 consumer metric cards (2x2 grid)
            LazyVGrid(columns: [GridItem(.flexible(), spacing: 10), GridItem(.flexible(), spacing: 10)], spacing: 10) {
                consumerMetricCard(title: "连接方式", value: connectionTitle, subtitle: connectionSub, icon: "cable.connector")
                consumerMetricCard(title: "画面流畅度", value: smoothnessTitle, subtitle: smoothnessSub, icon: "sparkles.tv")
                consumerMetricCard(title: "操作延迟", value: latencyTitle, subtitle: latencySub, icon: "bolt")
                consumerMetricCard(title: "传输稳定度", value: stabilityTitle, subtitle: stabilitySub, icon: "shield.checkered")
            }
            .padding(14)

            if !state.lan.localInterfaces.isEmpty || state.usbNet.installed || (state.lan.usbTetherDeviceDetected && state.lan.usbIps.isEmpty) {
                Rectangle()
                    .fill(StudioPalette.line)
                    .frame(height: 1.0)
                    .padding(.leading, 16)

                VStack(alignment: .leading, spacing: 6) {
                    if !state.lan.localInterfaces.isEmpty {
                        let summary = state.lan.localInterfaces.map { iface in
                            "\(iface.name)=\(iface.ip)\(iface.isUsb ? "(USB网卡)" : "")"
                        }.joined(separator: ", ")
                        Text("本机网卡：\(summary)")
                            .font(.system(size: 11.5, design: .monospaced))
                            .foregroundStyle(StudioPalette.text2)
                            .textSelection(.enabled)
                    }
                    if state.usbNet.installed || state.lan.usbTetherRndisDetected {
                        let helperStatus: String = {
                            if state.usbNet.tetherKitConflict {
                                return "冲突避让（\(state.usbNet.conflictProcess.isEmpty ? "TetherKit" : state.usbNet.conflictProcess)）"
                            }
                            if !state.usbNet.installed {
                                return "未安装"
                            }
                            if state.usbNet.needsUpgrade {
                                return "待更新（\(state.usbNet.installedVersion)）"
                            }
                            if !state.usbNet.running {
                                return "未运行"
                            }
                            return state.usbNet.enabled ? "运行中" : "已暂停"
                        }()
                        let ifaceSummary = state.usbNet.activeInterfaces.map {
                            "\($0.interfaceName)=\($0.ip.isEmpty ? $0.state : $0.ip)"
                        }.joined(separator: ", ")
                        let text = "内置 RNDIS 共享：\(helperStatus) · 模式=\(state.usbNet.routingMode.label)" +
                            (ifaceSummary.isEmpty ? "" : " · \(ifaceSummary)")
                        Text(text)
                            .font(.system(size: 11.5, design: .monospaced))
                            .foregroundStyle(StudioPalette.text2)
                            .textSelection(.enabled)
                    }
                    if state.lan.usbTetherDeviceDetected && state.lan.usbIps.isEmpty {
                        let detail: String = {
                            guard state.lan.usbTetherRndisDetected else { return "" }
                            if state.usbNet.tetherKitConflict {
                                return "（检测到第三方 \(state.usbNet.conflictProcess.isEmpty ? "TetherKit" : state.usbNet.conflictProcess) 正在运行，内置服务已自动避让）"
                            }
                            if !state.usbNet.installed {
                                return "（检测到 RNDIS 接口，请在连接设置中一键启用内置 USB 网络共享）"
                            }
                            if state.usbNet.needsUpgrade {
                                return "（内置 USB 网络共享组件需要更新）"
                            }
                            return "（内置 USB 网络共享正在准备 feth 网卡地址）"
                        }()
                        HStack(alignment: .center, spacing: 8) {
                            HStack(alignment: .top, spacing: 6) {
                                Circle()
                                    .fill(StudioTone.warning.dot)
                                    .frame(width: 6, height: 6)
                                    .padding(.top, 4.5)
                                Text("USB共享网络：已检测到设备开启USB网络共享，但macOS尚未分配USB网卡IP\(detail)")
                                    .font(.system(size: 11.5))
                                    .foregroundStyle(StudioPalette.text2)
                                    .fixedSize(horizontal: false, vertical: true)
                            }
                            if state.lan.usbTetherRndisDetected && !state.usbNet.tetherKitConflict {
                                Spacer(minLength: 4)
                                if !state.usbNet.installed {
                                    Button(state.usbNet.busy ? "启用中…" : "一键启用") {
                                        installUsbNetHelper()
                                    }
                                    .buttonStyle(StudioPrimaryButtonStyle())
                                    .disabled(state.usbNet.busy)
                                } else if state.usbNet.needsUpgrade {
                                    Button(state.usbNet.busy ? "更新中…" : "更新组件") {
                                        installUsbNetHelper()
                                    }
                                    .buttonStyle(StudioPrimaryButtonStyle())
                                    .disabled(state.usbNet.busy)
                                } else {
                                    Button("重新连接") {
                                        reconnectUsbNetHelper()
                                    }
                                    .buttonStyle(StudioSecondaryButtonStyle())
                                }
                            }
                        }
                    }
                }
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.horizontal, 16)
                .padding(.vertical, 10)
            }

            Rectangle()
                .fill(StudioPalette.line)
                .frame(height: 1.0)
                .padding(.leading, 16)

            // Action row: Copy full diagnostics + Pop out independent performance panel
            HStack(spacing: 10) {
                Button(model.copiedDiagnostics ? "已复制完整诊断信息" : "复制完整诊断信息") {
                    copy()
                    model.copiedDiagnostics = true
                    DispatchQueue.main.asyncAfter(deadline: .now() + 1.8) {
                        model.copiedDiagnostics = false
                    }
                }
                .buttonStyle(StudioSecondaryButtonStyle())

                Button(state.performanceMonitorVisible ? "隐藏独立性能窗" : "弹出独立性能窗") {
                    togglePerformanceMonitor()
                }
                .buttonStyle(StudioPrimaryButtonStyle())

                Spacer(minLength: 0)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12)
        }
        .background(StudioPalette.card)
        .clipShape(RoundedRectangle(cornerRadius: 16, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: 16, style: .continuous)
                .stroke(StudioPalette.line, lineWidth: 1.0)
        )
    }

    private func consumerMetricCard(title: String, value: String, subtitle: String, icon: String) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack(spacing: 5) {
                Image(systemName: icon)
                    .font(.system(size: 11, weight: .semibold))
                    .foregroundStyle(theme.accentDeepColor)
                Text(title)
                    .font(.system(size: 11.5, weight: .medium))
                    .foregroundStyle(StudioPalette.text3)
            }

            Text(value)
                .font(.system(size: 16, weight: .bold, design: .monospaced))
                .monospacedDigit()
                .foregroundStyle(StudioPalette.text)
                .lineLimit(1)
                .minimumScaleFactor(0.85)

            Text(subtitle)
                .font(.system(size: 11))
                .foregroundStyle(StudioPalette.text2)
                .lineLimit(1)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(.horizontal, 13)
        .padding(.vertical, 11)
        .background(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .fill(StudioPalette.well)
        )
    }
}
