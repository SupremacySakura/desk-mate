import AppKit
import CoreGraphics
import Foundation

private struct BridgeLanStatusSnapshot: Decodable {
    let enabled: Bool
    let running: Bool
    let tcpPort: Int
    let discoveryPort: Int?
    let localIp: String
    let localIps: [String]?
    let usbIps: [String]?
    let localInterfaces: [LocalLanInterfaceState]?
    let usbTetherDeviceDetected: Bool?
    let usbTetherRndisDetected: Bool?
    let hostName: String?
    let hostFingerprint: String
    let pin: String
    let pinLocked: Bool
    let qrRemainingSeconds: Int
    let qrUri: String
    let trustedCount: Int
    let error: String
}

extension AppController {
    func displayChoices() -> [DisplayChoice] {
        DisplayInventory.onlineDisplayIDs().compactMap { id in
            guard CGDisplayIsMain(id) == 0, CGDisplayIsActive(id) != 0,
                  CGDisplayIsInMirrorSet(id) == 0,
                  CGDisplayMirrorsDisplay(id) == kCGNullDirectDisplay,
                  let mode = CGDisplayCopyDisplayMode(id) else { return nil }
            let screen = NSScreen.screens.first {
                ($0.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber)?.uint32Value == id
            }
            return DisplayChoice(id: id, title: "\(screen?.localizedName ?? "扩展显示器") · \(mode.pixelWidth)×\(mode.pixelHeight)（\(id)）")
        }
    }

    func allActiveChannelsSorted() -> [DeviceChannel] {
        var list = channels.values.sorted { $0.linkID < $1.linkID }
        if let dryRunChannel {
            list.append(dryRunChannel)
        }
        return list
    }

    func defaultPositionForNewChannel(deviceID: String?, serial: String = "") -> DisplayPosition {
        if let deviceID, !deviceID.isEmpty,
           let preferred = pairedStore.preferredPosition(for: deviceID, serial: serial) {
            return preferred
        }
        let occupied = Set(channels.values.map(\.position))
        let candidates: [DisplayPosition] = [displayPosition, .right, .left, .bottom, .top]
        for candidate in candidates where !occupied.contains(candidate) {
            return candidate
        }
        return displayPosition
    }

    func getOrCreateChannel(linkID: UInt64, hint: BridgeLinkSnapshot? = nil) -> DeviceChannel {
        if let existing = channels[linkID] {
            return existing
        }
        let pos = defaultPositionForNewChannel(deviceID: hint?.deviceId, serial: hint?.deviceSerial ?? "")
        let channel = DeviceChannel(
            linkID: linkID,
            position: pos,
            inputEngine: InputInjector.makeEngine(
                mode: touchInputMode,
                multiFingerGestureMode: multiFingerGestureMode,
                hostPointerSpeedGain: pointerSpeedGain
            )
        )
        if let devID = hint?.deviceId, !devID.isEmpty {
            channel.savedPlacement = pairedStore.preferredPlacement(for: devID, serial: hint?.deviceSerial ?? "")
        }
        if let hint {
            applySnapshot(hint, to: channel)
        }
        channels[linkID] = channel
        if selectedLinkID == nil {
            selectedLinkID = linkID
        }
        return channel
    }

    func applySnapshot(_ snap: BridgeLinkSnapshot, to channel: DeviceChannel) {
        channel.lastBridgeLinkSnapshot = snap
        channel.bridgeState = snap.state
        channel.negotiated = snap.negotiated
        channel.clipboardSyncNegotiated = snap.clipboardSyncNegotiated ?? false
        channel.bridgeError = snap.error
        channel.inputEvents = snap.inputEvents
        channel.txBytes = snap.txBytes

        let parsedPlatform = ClientPlatformKind(rawPlatform: snap.clientPlatform)
        if parsedPlatform != .unknown {
            channel.clientPlatform = parsedPlatform
        }

        if !snap.deviceId.isEmpty {
            let now = ProcessInfo.processInfo.systemUptime
            let isNewDevice = (channel.deviceID != snap.deviceId)
            channel.deviceID = snap.deviceId
            channel.deviceManufacturer = snap.deviceManufacturer
            channel.deviceSerial = snap.deviceSerial
            if channel.clientPlatform == .unknown {
                let savedPlatform = pairedStore.platform(for: snap.deviceId)
                if savedPlatform != .unknown {
                    channel.clientPlatform = savedPlatform
                }
            }

            let activeResolution = snap.negotiated != "none" ? snap.negotiated.uppercased() : nil
            let shouldRecordPlatform = (parsedPlatform != .unknown && pairedStore.platform(for: snap.deviceId) != parsedPlatform)
            if snap.state != "idle" && snap.state != "stopped" {
                if isNewDevice || shouldRecordPlatform || (now - channel.lastDeviceTouchTime) >= 15.0 || activeResolution != nil {
                    pairedStore.recordSeenDevice(
                        id: snap.deviceId,
                        name: snap.deviceName,
                        manufacturer: snap.deviceManufacturer,
                        serial: snap.deviceSerial,
                        resolution: activeResolution,
                        platform: parsedPlatform != .unknown ? parsedPlatform : nil,
                        markConnected: isNewDevice || (now - channel.lastDeviceTouchTime) >= 30.0
                    )
                    channel.lastDeviceTouchTime = now
                }
                onlineDeviceIDs.insert(snap.deviceId)
            }
            channel.deviceName = pairedStore.displayName(for: snap.deviceId, serial: snap.deviceSerial) ??
                (snap.deviceName.isEmpty ? "桌伴副屏设备" : snap.deviceName)
            if isNewDevice {
                channel.scalePreset = pairedStore.preferredScalePreset(for: snap.deviceId, serial: snap.deviceSerial)
                channel.mirrorSourceDisplayID = pairedStore.mirrorSourceDisplayID(for: snap.deviceId, serial: snap.deviceSerial)
                if channel.displaySession != nil, channel.scalePreset != .standard {
                    let linkID = channel.linkID
                    let preset = channel.scalePreset
                    Task { @MainActor in self.setScalePreset(preset, for: linkID) }
                }
                let savedPlacement = pairedStore.preferredPlacement(for: snap.deviceId, serial: snap.deviceSerial)
                let preferred = pairedStore.preferredPosition(for: snap.deviceId, serial: snap.deviceSerial)
                var layoutChanged = false
                if channel.savedPlacement != savedPlacement {
                    channel.savedPlacement = savedPlacement
                    layoutChanged = true
                }
                if let preferred, channel.position != preferred {
                    channel.position = preferred
                    layoutChanged = true
                }
                if layoutChanged && channel.displaySession?.info.createdByUs == true {
                    Task { @MainActor in await self.rearrangeAllVirtualDisplays() }
                }
            }
        }

        if channel.linkID > 0 {
            _ = withBridge { bridge in
                var presetRaw: Int32 = 0
                var maxMbpsRaw: Int32 = 0
                var revision: UInt64 = 0
                if dm_bridge_quality_state_for_link(bridge, channel.linkID, &presetRaw, &maxMbpsRaw, &revision) != 0,
                   (revision != channel.lastQualityRevision || (channel.capture?.hasPendingQualityMismatch ?? false)) {
                    channel.lastQualityRevision = revision
                    channel.qualityPreset = StreamQualityPreset(rawValue: presetRaw) ?? .standard
                    channel.maxBitrateMbps = Int(max(0, maxMbpsRaw))
                    channel.capture?.updateStreamQuality(preset: channel.qualityPreset, maxBitrateMbps: channel.maxBitrateMbps)
                }
                var colorModeRaw: Int32 = 0
                var dynamicRangeRaw: Int32 = 0
                var colorRev: UInt64 = 0
                if dm_bridge_color_profile_state_for_link(bridge, channel.linkID, &colorModeRaw, &dynamicRangeRaw, &colorRev) != 0,
                   colorRev != channel.lastColorProfileRevision {
                    channel.lastColorProfileRevision = colorRev
                    if let pendingAck = channel.pendingColorProfileAck,
                       !ColorProfileAckRetryPolicy.shouldRetry(
                           pendingRevision: pendingAck.revision,
                           currentRevision: colorRev
                       ) {
                        channel.pendingColorProfileAck = nil
                    }
                    channel.runtimeMain10FallbackLatched = false
                    if ResolvedStreamColorConfig.decodeDynamicRangeMode(dynamicRangeRaw).mode == .hdr10Pq {
                        hostP010VirtualDisplayFallbackLatched = false
                    }
                    channel.colorProfileMode = ColorProfileMode(rawValue: colorModeRaw) ?? .auto
                    channel.requestedDynamicRangeRaw = dynamicRangeRaw
                    applyPendingOrIncomingColorProfile(
                        for: channel,
                        bridge: bridge,
                        dynamicRangeRaw: dynamicRangeRaw
                    )
                }
                var micEnabledRaw: Int32 = 0
                var micMutedRaw: Int32 = 0
                var micDeniedRaw: Int32 = 0
                var micRmsRaw: Float = 0.0
                if dm_bridge_link_mic_state(bridge, channel.linkID, &micEnabledRaw, &micMutedRaw, &micDeniedRaw, &micRmsRaw) != 0 {
                    channel.micEnabled = micEnabledRaw != 0
                    channel.micMuted = micMutedRaw != 0
                    channel.micRmsLevel = micRmsRaw
                    if micDeniedRaw != 0 {
                        if !channel.micPermissionDenied {
                            channel.micPermissionDenied = true
                            showClipboardToast("设备端未授予麦克风权限，已自动关闭", isWarning: true)
                        }
                    } else {
                        channel.micPermissionDenied = false
                    }
                }
                let runtimeMicErr = takeBridgeMicError(bridge)
                if !runtimeMicErr.isEmpty {
                    let msg = "虚拟麦克风共享内存异常（\(runtimeMicErr)），已自动关闭，请重新安装或修复虚拟麦克风插件"
                    virtualMicStatusMessage = msg
                    showClipboardToast(msg, isWarning: true)
                }
                let liveMode = snap.workMode ?? dm_bridge_link_work_mode(bridge, channel.linkID)
                if liveMode != channel.workMode {
                    let prevMode = channel.workMode
                    channel.workMode = liveMode
                    let needsModeTransition = (liveMode == 3) || (liveMode == 4) ||
                        ((prevMode == 3 || prevMode == 4) && liveMode == 1) ||
                        (liveMode == 1 && autoVirtualDisplay && channel.displaySession?.info.createdByUs == false)
                    if needsModeTransition {
                        Task { @MainActor in
                            await self.handleWorkModeChanged(for: channel, previousMode: prevMode, newMode: liveMode)
                        }
                    }
                }
            }
        }
        syncDefaultInputForVirtualMic()
    }

    func refreshSnapshotFromBridge() {
        let rawOpt: UnsafeMutablePointer<CChar>? = withBridge { dm_bridge_snapshot($0) } ?? nil
        guard let raw = rawOpt else { return }
        lastRawSnapshot = String(cString: raw)
        free(raw)
        guard let data = lastRawSnapshot.data(using: .utf8) else {
            let errText = "UTF-8 encoding failed for bridge snapshot (len=\(lastRawSnapshot.count))"
            lastBridgeSnapshotDecodeError = errText
            if lastLoggedSnapshotDecodeError != errText {
                lastLoggedSnapshotDecodeError = errText
                appendDiagnosticLog("BridgeSnapshot 解码失败：\(errText)", source: "snapshot")
                NSLog("DeskMate: BridgeSnapshot UTF-8 conversion failed: %@", errText)
            }
            return
        }
        do {
            let decoded = try JSONDecoder().decode(BridgeSnapshot.self, from: data)
            lastBridgeSnapshotDecodeError = nil
            lastLoggedSnapshotDecodeError = nil
            latestSnapshot = decoded
            reconcileChannels(with: decoded)
        } catch {
            let errText = String(describing: error)
            lastBridgeSnapshotDecodeError = errText
            if lastLoggedSnapshotDecodeError != errText {
                lastLoggedSnapshotDecodeError = errText
                appendDiagnosticLog("BridgeSnapshot 解码失败：\(errText)", source: "snapshot")
                NSLog("DeskMate: BridgeSnapshot decode failed: %@", errText)
            }
        }
    }

    func refreshLanStatusFromBridge() {
        guard serviceRunning, !options.dryRun,
              let rawOpt = withBridge({ dm_bridge_lan_status_json($0) }) else {
            lanDiscoveryPublisher.stop()
            latestLanState.enabled = lanEnabled
            latestLanState.running = false
            latestLanState.bonjourStatus = lanDiscoveryPublisher.state.summaryText
            return
        }
        guard let raw = rawOpt else { return }
        let jsonText = String(cString: raw)
        free(raw)
        guard let data = jsonText.data(using: .utf8),
              let decoded = try? JSONDecoder().decode(BridgeLanStatusSnapshot.self, from: data) else {
            return
        }
        var state = LanServiceState()
        state.enabled = decoded.enabled
        state.running = decoded.running
        state.tcpPort = decoded.tcpPort
        state.localIp = decoded.localIp
        let candidateIps = decoded.localIps ?? []
        state.localIps = candidateIps.isEmpty ? (decoded.localIp.isEmpty ? [] : [decoded.localIp]) : candidateIps
        state.usbIps = decoded.usbIps ?? []
        state.localInterfaces = decoded.localInterfaces ?? []
        state.usbTetherDeviceDetected = decoded.usbTetherDeviceDetected ?? false
        state.usbTetherRndisDetected = decoded.usbTetherRndisDetected ?? false
        state.hostFingerprint = decoded.hostFingerprint
        state.pin = decoded.pin
        state.pinLocked = decoded.pinLocked
        state.qrRemainingSeconds = decoded.qrRemainingSeconds
        state.qrUri = decoded.qrUri
        state.trustedCount = decoded.trustedCount
        state.error = decoded.error
        lanDiscoveryPublisher.update(
            enabled: decoded.enabled && decoded.running,
            tcpPort: decoded.tcpPort,
            hostName: decoded.hostName ?? windowModel.state.hostName,
            fingerprint: decoded.hostFingerprint
        )
        state.bonjourStatus = lanDiscoveryPublisher.state.summaryText
        latestLanState = state
    }

    func sendColorProfileAck(
        _ config: ResolvedStreamColorConfig,
        revision: UInt64,
        for channel: DeviceChannel,
        bridge: OpaquePointer
    ) {
        if revision < channel.lastColorProfileRevision {
            if let pending = channel.pendingColorProfileAck,
               !ColorProfileAckRetryPolicy.shouldRetry(
                   pendingRevision: pending.revision,
                   currentRevision: channel.lastColorProfileRevision
               ) {
                channel.pendingColorProfileAck = nil
            }
            return
        }
        let rc = dm_bridge_send_color_profile_ack_ex_for_link(
            bridge,
            channel.linkID,
            config.effectiveColorSpace.rawValue,
            config.effectiveDynamicRange.rawValue,
            config.fallback8Bit ? 1 : 0
        )
        channel.pendingColorProfileAck = (rc == 0) ? nil : (config: config, revision: revision)
    }

    func applyPendingOrIncomingColorProfile(
        for channel: DeviceChannel,
        bridge: OpaquePointer,
        dynamicRangeRaw: Int32
    ) {
        let isReconfiguring = dm_bridge_is_reconfiguring_for_link(bridge, channel.linkID) != 0
        let negotiatedPixelRaw = dm_bridge_negotiated_pixel_format_for_link(bridge, channel.linkID)
        let currentPixelFormat = StreamPixelFormat(rawValue: negotiatedPixelRaw) ?? channel.negotiatedPixelFormat
        let plan = PixelFormatTransitionPlanner.planColorProfileUpdate(
            requestedDynamicRangeRaw: dynamicRangeRaw,
            currentPixelFormat: currentPixelFormat,
            isReconfiguring: isReconfiguring,
            requestPixelFormatReconfigure: { desired in
                dm_bridge_request_pixel_format_for_link(bridge, channel.linkID, desired.rawValue) != 0
            }
        )
        channel.requestedDynamicRangeRaw = dynamicRangeRaw
        channel.requestedDynamicRangeMode = plan.requestedRange
        channel.unknownDynamicRangeFallback = plan.unknownFallback8Bit

        switch plan.action {
        case .deferUntilReconfigureCompletes:
            channel.pendingColorProfileSync = true
            channel.pendingColorProfileDynamicRangeRaw = dynamicRangeRaw
        case .waitForPixelFormatReconfigure:
            // Keep existing encoder & stream ID intact until StreamCommitted updates
            // negotiated_pixel_format; tick() will trigger one clean restartCapture
            // and send the Ack once the new encoder is active.
            channel.pendingColorProfileSync = false
        case .applyImmediately(let pixelFormat, let forceFallback8Bit):
            channel.pendingColorProfileSync = false
            let requestedMode = channel.colorProfileMode
            if let capture = channel.capture {
                let resolvedConfig = capture.updateColorProfile(
                    mode: requestedMode,
                    dynamicRangeMode: plan.requestedRange,
                    negotiatedPixelFormat: pixelFormat,
                    forceFallback8Bit: forceFallback8Bit,
                    revision: channel.lastColorProfileRevision
                )
                channel.resolvedColorConfig = resolvedConfig
                channel.effectiveColorSpace = resolvedConfig.effectiveColorSpace
                if capture.activeColorConfig == resolvedConfig {
                    sendColorProfileAck(resolvedConfig, revision: channel.lastColorProfileRevision, for: channel, bridge: bridge)
                }
            } else {
                let displayID = channel.displaySession?.info.displayID ?? CGMainDisplayID()
                let negotiatedCodecRaw = dm_bridge_negotiated_codec_for_link(bridge, channel.linkID)
                let activeCodec = negotiatedCodecRaw == 1 ? "h264" : (negotiatedCodecRaw == 2 ? "hevc" : options.codec)
                let resolvedConfig = ResolvedStreamColorConfig.resolve(
                    codec: activeCodec,
                    negotiatedPixelFormat: pixelFormat,
                    requestedColorMode: requestedMode,
                    requestedDynamicRange: plan.requestedRange,
                    sourceIsWideGamut: CapturePipeline.displayIsWideGamut(displayID),
                    sourceSupportsEDR: CapturePipeline.displaySupportsEDR(displayID),
                    forceFallback8Bit: forceFallback8Bit
                )
                channel.resolvedColorConfig = resolvedConfig
                channel.effectiveColorSpace = resolvedConfig.effectiveColorSpace
                sendColorProfileAck(resolvedConfig, revision: channel.lastColorProfileRevision, for: channel, bridge: bridge)
            }
        }
    }

    func reconcileChannels(with snapshot: BridgeSnapshot) {
        let activeIDs = Set(snapshot.links.map(\.linkId))

        // Clean up any channel whose USB link terminated without a final intent callback.
        let removedIDs = channels.keys.filter { !activeIDs.contains($0) }
        for linkID in removedIDs {
            if let removed = channels.removeValue(forKey: linkID) {
                appendDiagnosticLog(
                    "[link \(linkID)] removed channel device=\(removed.deviceID.isEmpty ? "none" : removed.deviceID) state=\(removed.bridgeState)",
                    source: "reconcile"
                )
                if !removed.deviceID.isEmpty {
                    windowSnapback.cancelPendingRestore(for: removed.deviceID)
                }
                removed.removedFromBridge = true
                removed.captureWanted = false
                removed.inputWanted = false
                removed.pendingColorProfileSync = false
                removed.pendingColorProfileAck = nil
                removed.inputEngine.reset(displayBounds: removed.displaySession?.bounds())
                if !stoppingChannels.contains(where: { $0 === removed }) {
                    stoppingChannels.append(removed)
                }
                stopCapture(for: removed, destroyAutoDisplay: true, immediate: false)
            }
        }

        for linkSnap in snapshot.links {
            let isNewChannel = (channels[linkSnap.linkId] == nil)
            let channel = getOrCreateChannel(linkID: linkSnap.linkId, hint: linkSnap)
            if isNewChannel {
                appendDiagnosticLog(
                    "[link \(linkSnap.linkId)] added channel device=\(linkSnap.deviceId.isEmpty ? "none" : linkSnap.deviceId) state=\(linkSnap.state) transport=\(linkSnap.transport ?? "usb")",
                    source: "reconcile"
                )
            }
            applySnapshot(linkSnap, to: channel)
        }

        if selectedLinkID.flatMap({ channels[$0] }) == nil {
            selectedLinkID = channels.keys.sorted().first
        }
        syncClipboardSyncCoordinator()
    }

    func channelStatusSummary(for channel: DeviceChannel) -> (title: String, guidance: String, badge: String, linked: Bool, streaming: Bool) {
        let streaming = (channel.bridgeState == "streaming" && videoEnabled && channel.videoEnabled && channel.capture != nil)
        let name = channel.deviceName.isEmpty ? "设备 #\(channel.linkID)" : channel.deviceName
        let isLan = channel.lastBridgeLinkSnapshot?.isLan ?? false
        let linkBadge = isLan ? "局域网已连接" : "USB 已连接"
        if let captureError = channel.captureError {
            return ("暂时无法发送画面", captureError, "出错", channel.bridgeState != "idle", false)
        }
        if channel.bridgeState == "awaiting_client_hello" {
            let guidance = isLan
                ? "请在设备上打开桌伴副屏，等待局域网会话确认。"
                : "请在设备上打开桌伴副屏，并在系统提示中允许 USB 配件连接。"
            return ("等待「\(name)」确认", guidance, linkBadge, true, false)
        }
        if channel.bridgeState == "streaming" && channel.workMode == 2 {
            return ("「\(name)」处于键盘与触控板模式", "已暂停视频流，正在接收键鼠、触控板与语音输入。", "键盘与触控板", true, false)
        }
        if channel.bridgeState == "streaming" && channel.workMode == 4 {
            return ("「\(name)」处于数位板模式", "已暂停视频流并释放虚拟屏，直接将压感笔坐标映射到选定物理显示器。", "数位板", true, false)
        }
        if streaming {
            if channel.workMode == 3 {
                return ("正在向「\(name)」镜像主屏", "正在将主屏画面等比镜像传输至「\(name)」并支持反向触控。", "镜像中", true, true)
            }
            return ("正在向「\(name)」发送画面", "正在向「\(name)」传输扩展桌面画面与反向触控。", "会话已建立", true, true)
        }
        if channel.bridgeState.hasPrefix("awaiting_") || channel.bridgeState == "streaming" || channel.bridgeState == "paused" {
            let title = (channel.bridgeState == "paused" || !videoEnabled) ? "画面发送已停止" : "正在准备画面"
            let guidance = !videoEnabled
                ? "需要继续时，开启画面发送。"
                : (isLan ? "保持局域网连接畅通，并确认 Mac 未锁屏。" : "保持 USB 数据线连接，并确认 Mac 未锁屏。")
            return (title, guidance, linkBadge, true, false)
        }
        return (isLan ? "正在握手局域网通道" : "正在握手 USB 通道", channel.bridgeError.isEmpty ? "等待会话建立。" : channel.bridgeError, linkBadge, true, false)
    }

    func syncWindow() {
        syncDefaultInputForVirtualMic()
        refreshTrackpadPreferences()
        let snapshot = latestSnapshot
        let sortedChannels = channels.values.sorted { $0.linkID < $1.linkID }
        let targetChannel = (selectedLinkID.flatMap { channels[$0] }) ?? sortedChannels.first ?? dryRunChannel

        let activeSessions: [ActiveDisplaySessionState] = sortedChannels.compactMap { channel in
            let linkSnap = channel.lastBridgeLinkSnapshot
            let availableTransports: [AvailableTransportOption] = (linkSnap?.availableTransports ?? []).map {
                AvailableTransportOption(kind: $0.kind, label: $0.label, linkID: $0.linkId, active: $0.active)
            }
            // Hide silenced duplicate links when an active sibling link exists for the same device.
            if (linkSnap?.lanSilenced ?? false) &&
                availableTransports.contains(where: { $0.active && $0.linkID != channel.linkID }) {
                return nil
            }
            let summary = channelStatusSummary(for: channel)
            let streamText = channel.negotiated != "none" ? channel.negotiated.uppercased() : ""
            let resolvedPlatform: ClientPlatformKind = {
                if channel.clientPlatform != .unknown {
                    return channel.clientPlatform
                }
                if !channel.deviceID.isEmpty {
                    let stored = pairedStore.platform(for: channel.deviceID)
                    if stored != .unknown {
                        return stored
                    }
                }
                return ClientPlatformKind.fallback(
                    manufacturer: channel.deviceManufacturer,
                    deviceName: channel.deviceName
                )
            }()
            let isLan = linkSnap?.isLan ?? false
            let transportKind = linkSnap?.transportKind ?? (isLan ? "lan" : "usb_aoa")
            let transportLabel = isLan ? (linkSnap?.transport ?? "LAN UDP+FEC") : "USB"
            let lanRttMs = isLan ? (Double(linkSnap?.lanRttUs ?? 0) / 1000.0) : 0.0
            let lanLossPercent = isLan ? (Double(linkSnap?.lanLossPpm ?? 0) / 10000.0) : 0.0
            let lanFecRecovered = UInt64(linkSnap?.lanFecRecovered ?? 0)
            let lanSilenced = linkSnap?.lanSilenced ?? false
            let lanActiveFallbackReason = linkSnap?.lanActiveFallbackReason ?? "none"
            let lanTargetBitrateKbps = linkSnap?.lanTargetBitrateKbps ?? 0
            let lanDiagVideoStreamId = linkSnap?.lanDiagVideoStreamId ?? 0
            let lanDiagKeyEpoch = linkSnap?.lanDiagKeyEpoch ?? 0
            let nowUptime = ProcessInfo.processInfo.systemUptime
            let capStats = channel.capture?.statsSnapshot()
            updateChannelStageMetrics(
                for: channel,
                snap: linkSnap,
                capStats: capStats,
                nowUptime: nowUptime
            )
            let idlePacingEnabled = (idleFrameRatePolicy != .off)
            let hasRecentIdleFrame = PerformanceSampleRingBuffer.hasRecentIdleOutput(
                lastEncodedOutputUptime: capStats?.lastEncodedOutputUptime ?? 0,
                lastIdleSubmittedUptime: capStats?.lastIdleSubmittedUptime ?? 0,
                nowUptime: nowUptime
            )
            let hasActiveAnomaly =
                ((linkSnap?.idrRejectWindow ?? 0) > 0) ||
                ((linkSnap?.lanUnrecoverableWindow ?? 0) > 0) ||
                ((linkSnap?.pendingVideoBytes ?? 0) > 0) ||
                (lanLossPercent > 2.5) ||
                (lanRttMs > 30.0)
            let isIdleStatic = PerformanceSampleRingBuffer.isNormalStaticZeroFps(
                streaming: summary.streaming,
                hasEncodedAnyFrame: (capStats?.encodedFrames ?? 0) > 0,
                idlePacingEnabled: idlePacingEnabled,
                hasRecentIdleFrame: hasRecentIdleFrame,
                hasActiveAnomaly: hasActiveAnomaly
            )
            let hasMeasuredCapture = (channel.capture != nil && channel.lastPerfSampleUptime > 0)
            let measuredSendFps: Double? = {
                guard let elapsedNs = linkSnap?.sendWindowElapsedNs, elapsedNs > 0 else {
                    return nil
                }
                return Double(linkSnap?.sendWindowFrames ?? 0) * 1_000_000_000.0 / Double(elapsedNs)
            }()
            let measuredEncodeMs: Double? = {
                guard let avg = capStats?.encodeAvgMs, avg > 0 else { return nil }
                return avg
            }()
            return ActiveDisplaySessionState(
                linkID: channel.linkID,
                deviceID: channel.deviceID,
                deviceName: channel.deviceName.isEmpty ? "桌伴副屏设备 #\(channel.linkID)" : channel.deviceName,
                platform: resolvedPlatform,
                state: channel.bridgeState,
                badge: summary.badge,
                linked: summary.linked,
                streaming: summary.streaming,
                streamSummary: streamText,
                position: channel.position,
                workMode: channel.workMode,
                scalePreset: channel.scalePreset,
                hiDPICapable: channel.displaySession?.isHiDPICapable ?? false,
                mirrorSourceDisplayID: channel.mirrorSourceDisplayID,
                qualityPreset: channel.qualityPreset,
                maxBitrateMbps: channel.maxBitrateMbps,
                effectiveColorSpaceLabel: channel.capture?.activeColorConfig.diagnosticLabel ?? channel.resolvedColorConfig.diagnosticLabel,
                micEnabled: channel.micEnabled,
                micMuted: channel.micMuted,
                micRmsLevel: channel.micRmsLevel,
                liveFps: channel.liveFps,
                liveBitrateMbps: channel.liveBitrateMbps,
                inputEventCount: Int(channel.inputEvents),
                displayID: channel.displaySession?.info.displayID,
                isLan: isLan,
                transportLabel: transportLabel,
                transportKind: transportKind,
                availableTransports: availableTransports,
                videoEnabled: channel.videoEnabled,
                inputEnabled: channel.inputEnabled,
                lanRttMs: lanRttMs,
                lanLossPercent: lanLossPercent,
                lanFecRecovered: lanFecRecovered,
                lanSilenced: lanSilenced,
                lanActiveFallbackReason: lanActiveFallbackReason,
                lanTargetBitrateKbps: lanTargetBitrateKbps,
                lanDiagVideoStreamId: lanDiagVideoStreamId,
                lanDiagKeyEpoch: lanDiagKeyEpoch,
                isIdleStatic: isIdleStatic,
                hasActiveAnomaly: hasActiveAnomaly,
                error: channel.captureError ?? (channel.bridgeError.isEmpty ? nil : channel.bridgeError),
                performancePreset: effectivePerformancePreset(for: channel.deviceID).rawValue,
                priorityTier: priorityTier(for: channel.deviceID).rawValue,
                captureNewFps: hasMeasuredCapture ? channel.lastPerfCaptureFps : nil,
                captureIdleRepeatFps: hasMeasuredCapture ? channel.lastPerfIdleFps : nil,
                encodeFps: hasMeasuredCapture ? channel.lastPerfEncodeFps : nil,
                sendFps: measuredSendFps,
                encodeMs: measuredEncodeMs,
                sendQueueDepth: linkSnap?.pendingVideoFrames,
                isIdlePaced: capStats?.isIdlePaced ?? false,
                peerProtocolCaps: linkSnap?.peerProtocolCaps ?? 0,
                peerIsLegacy: linkSnap?.peerIsLegacy ?? false,
                readinessStage: linkSnap?.readinessStage ?? 0,
                surfaceGeneration: linkSnap?.surfaceGeneration ?? 0
            )
        }

        let totalFps = activeSessions.reduce(0) { $0 + $1.liveFps } + (dryRunChannel?.liveFps ?? 0)
        let totalBitrate = activeSessions.reduce(0.0) { $0 + $1.liveBitrateMbps } + (dryRunChannel?.liveBitrateMbps ?? 0.0)
        let totalInputs = activeSessions.reduce(0) { $0 + $1.inputEventCount }

        var view = HostWindowState()
        view.screenPermission = cachedScreenPermission
        view.inputPermission = cachedInputPermission
        view.videoEnabled = videoEnabled
        view.inputEnabled = allowInput && view.inputPermission
        view.clipboardSyncEnabled = clipboardSyncEnabled
        view.audioTargetDeviceIDs = audioTargetDeviceIDs
        view.audioMuteHost = audioMuteHost
        view.audioActive = audioPipeline?.isRunning ?? false
        view.audioError = audioError
        view.virtualMicDriverInstalled = VirtualMicManager.isDriverInstalled()
        view.virtualMicBusy = virtualMicBusy
        view.virtualMicStatusMessage = virtualMicStatusMessage
        view.autoSwitchDefaultInputForVirtualMic = autoSwitchDefaultInputForVirtualMic
        view.touchInputMode = touchInputMode
        view.multiFingerGestureMode = multiFingerGestureMode
        view.resolvedMultiFingerPolicySummary = ResolvedMultiFingerPolicy.resolve(
            mode: multiFingerGestureMode,
            preferences: cachedTrackpadPreferences
        ).summary
        view.touchCapability = touchCapability
        view.pointerSpeedGain = pointerSpeedGain
        view.hardwareHdr10Supported = VideoEncoderCore.supportsHardwareMain10()
        view.performanceMonitorVisible = performanceMonitorController?.isVisible ?? false
        view.autoVirtualDisplay = autoVirtualDisplay
        view.windowSnapbackEnabled = windowSnapbackEnabled
        view.position = targetChannel?.position ?? displayPosition
        if let targetChannel, targetChannel.linkID > 0,
           let rawHz = withBridge({ dm_bridge_negotiated_refresh_hz_for_link($0, targetChannel.linkID) }) {
            view.negotiatedRefreshLabel = Self.formatRefreshHz(Self.decodeRefreshHz(rawHz))
        } else {
            view.negotiatedRefreshLabel = ""
        }
        view.liveFps = totalFps
        view.liveBitrateMbps = totalBitrate
        view.inputEventCount = totalInputs
        view.serviceRunning = serviceRunning
        view.autoStartService = autoStartService
        view.autoConnectOnPlug = autoConnectOnPlug
        view.idleFrameRatePolicy = idleFrameRatePolicy
        view.launchAtLogin = startupStatus.launchAtLoginEnabled
        view.loginItemNeedsApproval = startupStatus.needsApproval
        view.loginItemSummary = startupStatus.statusDescription
        view.loginItemError = startupStatus.errorMessage
        var lanView = latestLanState
        lanView.enabled = lanEnabled
        lanView.bonjourStatus = lanDiscoveryPublisher.state.summaryText
        view.lan = lanView
        var usbNetView = usbNetState
        usbNetView.busy = usbNetBusy
        usbNetView.installed = UsbNetHelperManager.isHelperInstalled() || usbNetState.installed
        view.usbNet = usbNetView
        view.update = updateManager.snapshot()
        var hiddenSilencedDeviceIDs: Set<String> = []
        for channel in sortedChannels {
            guard let linkSnap = channel.lastBridgeLinkSnapshot,
                  (linkSnap.lanSilenced ?? false),
                  (linkSnap.availableTransports ?? []).contains(where: { $0.active && $0.linkId != channel.linkID }),
                  !channel.deviceID.isEmpty else {
                continue
            }
            hiddenSilencedDeviceIDs.insert(channel.deviceID)
        }
        if let sel = selectedLinkID, !activeSessions.contains(where: { $0.linkID == sel }) {
            if let activeSibling = channels[sel]?.lastBridgeLinkSnapshot?.availableTransports?.first(where: { $0.active })?.linkId,
               activeSessions.contains(where: { $0.linkID == activeSibling }) {
                selectedLinkID = activeSibling
            } else {
                selectedLinkID = activeSessions.first?.linkID
            }
        }
        view.pairedDevices = pairedStore.devices.filter { !hiddenSilencedDeviceIDs.contains($0.id) }
        view.activeSessions = activeSessions
        let pendingRaw = snapshot?.pendingConnectDevices ?? []
        view.pendingConnectDevices = pendingRaw.map { item in
            let displayName = pairedStore.displayName(for: item.id, serial: item.serial) ??
                (item.name.isEmpty ? "USB 设备" : item.name)
            let storedPlatform = pairedStore.platform(for: item.id, serial: item.serial)
            let resolvedPlatform = storedPlatform != .unknown
                ? storedPlatform
                : ClientPlatformKind.fallback(manufacturer: item.manufacturer, deviceName: item.name)
            return PendingConnectDeviceState(
                id: item.id,
                name: displayName,
                manufacturer: item.manufacturer,
                serial: item.serial,
                platform: resolvedPlatform,
                inAccessoryMode: item.inAccessoryMode
            )
        }
        view.topologyDisplays = DisplayInventory.snapshotTopologyDisplays(sessions: activeSessions)
        view.selectedLinkID = selectedLinkID ?? activeSessions.first?.linkID
        view.connectedDeviceIDs = Set(activeSessions.map(\.deviceID).filter { !$0.isEmpty })
        view.connectedDeviceID = targetChannel?.deviceID.isEmpty == false ? targetChannel?.deviceID : nil
        let manualIDs = Set(snapshot?.manuallyDisconnectedIds ?? [])
        let passiveIDs = Set(snapshot?.passivelyDisconnectedIds ?? [])
        view.manuallyDisconnectedDeviceIDs = manualIDs
        view.manuallyDisconnectedDeviceNames = snapshot?.manuallyDisconnectedNames ?? []
        view.passivelyDisconnectedDeviceIDs = passiveIDs
        view.passivelyDisconnectedDeviceNames = snapshot?.passivelyDisconnectedNames ?? []
        view.lastPassiveDisconnectError = (snapshot?.lastPassiveDisconnectError?.isEmpty == false) ? snapshot?.lastPassiveDisconnectError : nil
        view.faultKind = snapshot?.faultKind ?? "none"
        view.faultTitle = snapshot?.faultTitle ?? ""
        view.faultMessage = snapshot?.faultMessage ?? ""
        view.faultAction = snapshot?.faultAction ?? "none"
        view.faultActionLabel = snapshot?.faultActionLabel ?? ""
        view.faultStopCommand = snapshot?.faultStopCommand ?? ""
        view.faultIsWarning = snapshot?.faultIsWarning ?? false
        view.faultSummary = snapshot?.faultSummary ?? ""
        view.onlineDeviceIDs = onlineDeviceIDs.union(manualIDs).union(passiveIDs)
        view.connectedDeviceName = targetChannel?.deviceName.isEmpty == false ? targetChannel?.deviceName : nil
        view.blockedDeviceNames = snapshot?.blockedDevices ?? []
        view.blockedDeviceName = view.blockedDeviceNames.first ?? (snapshot?.deviceBlocked == true ? (snapshot?.blockedDeviceName.isEmpty == false ? snapshot?.blockedDeviceName : "未允许的 USB 设备") : nil)

        let activeStreamTexts = activeSessions.map(\.streamSummary).filter { !$0.isEmpty }
        if activeStreamTexts.count == 1 {
            view.streamSummary = activeStreamTexts[0]
        } else if activeStreamTexts.count > 1 {
            view.streamSummary = "\(activeStreamTexts.count) 路并发 · \(activeStreamTexts[0])"
        } else if let targetChannel, targetChannel.negotiated != "none" {
            view.streamSummary = targetChannel.negotiated.uppercased()
        }

        let anyInputWanted = sortedChannels.contains(where: \.inputWanted)
        if !view.inputPermission {
            view.input = "需授权辅助功能"
        } else {
            view.input = view.inputEnabled ? (anyInputWanted ? "\(touchInputMode.shortLabel) · 已启用" : "\(touchInputMode.shortLabel) · 待会话") : "未开启"
        }

        view.choices = displayChoices()
        view.physicalDisplays = DisplayInventory.physicalDisplays()
        view.fixedSource = options.createDisplay || options.displayID != nil
        view.selected = view.choices.contains(where: { $0.id == selectedSource }) ? selectedSource : nil

        let displayReference = targetChannel?.displaySession ?? manualPreviewSession
        if let info = displayReference?.info {
            if targetChannel?.workMode == 3 {
                let physName = view.physicalDisplays.first(where: { $0.id == info.displayID })?.name ?? "Mac 主屏"
                view.source = "镜像 \(physName) · \(info.pixelWidth)×\(info.pixelHeight)"
            } else if info.createdByUs {
                if activeSessions.count > 1 {
                    let createdCount = sortedChannels.filter { $0.displaySession != nil && $0.workMode != 3 }.count
                    view.source = "\(createdCount) 块独立虚拟显示器"
                } else {
                    view.source = "虚拟显示器 · \(info.pixelWidth)×\(info.pixelHeight)（\(view.position.shortLabel)）"
                }
            } else {
                view.source = view.choices.first(where: { $0.id == info.displayID })?.title ?? "扩展显示器（\(info.displayID)）"
                view.needsRestart = !view.fixedSource && !autoVirtualDisplay && selectedSource != nil && selectedSource != info.displayID
            }
        } else if autoVirtualDisplay {
            view.source = "连接时按设备分辨率自动创建（默认\(displayPosition.shortLabel)）"
        }

        let anyStreaming = activeSessions.contains(where: \.streaming) || (dryRunChannel?.capture != nil)
        let streamingCount = activeSessions.filter(\.streaming).count
        let anyError = fatalError ?? sortedChannels.compactMap(\.captureError).first
        let bridgeErr = snapshot?.error ?? ""
        let manualReady = autoVirtualDisplay || displayReference != nil || !view.choices.isEmpty

        if !serviceRunning {
            view.title = "串流服务已停止"
            view.guidance = "当前未开启自动服务或已手动暂停；点击「启动服务」即可恢复监听 USB 设备连接。"
            view.badge = "已停止"
            view.canRetry = true
        } else if !view.screenPermission {
            (view.title, view.guidance, view.badge) = ("需要屏幕录制权限", "在系统设置中允许桌伴副屏录制屏幕，再返回重试。", "待授权")
            view.canRetry = true
        } else if !manualReady {
            view.title = "需要扩展显示器"
            view.guidance = view.choices.isEmpty ? "先在 Mac 上准备一块扩展显示器，或开启「自动创建虚拟显示器」。" : "请在设置中选择要发送的扩展显示器。"
            view.badge = "未就绪"
            view.canRetry = true
        } else if anyError != nil {
            (view.title, view.guidance, view.badge) = ("暂时无法发送画面", anyError ?? "重试或打开诊断查看原因。", "出错")
            view.canRetry = true
        } else if options.dryRun {
            (view.title, view.guidance, view.badge) = ("本机采集测试", "仅在本机采集，不建立 USB 会话。", "测试模式")
        } else if activeSessions.isEmpty && !view.blockedDeviceNames.isEmpty {
            let blockedLabel = view.blockedDeviceName ?? "此设备"
            view.title = "已拦截未允许的设备"
            view.guidance = "检测到 \(blockedLabel) 接入，但该设备在「已配对设备」列表中已禁止连接。"
            view.badge = "已拦截"
        } else if activeSessions.isEmpty && !view.manuallyDisconnectedDeviceNames.isEmpty {
            let names = view.manuallyDisconnectedDeviceNames.joined(separator: "、")
            view.title = "已手动断开连接"
            view.guidance = "已断开 \(names)，点击「重新连接」即可恢复投屏，无需拔插数据线。"
            view.badge = "已手动断开"
            view.canRetry = true
        } else if activeSessions.isEmpty && !view.passivelyDisconnectedDeviceNames.isEmpty {
            let names = view.passivelyDisconnectedDeviceNames.joined(separator: "、")
            view.title = "连接已断开"
            view.guidance = "与 \(names) 的连接已意外中断，点击「重新连接」重新建立连接。"
            view.badge = "连接已断开"
            view.canRetry = true
        } else if activeSessions.isEmpty && !bridgeErr.isEmpty {
            view.title = "连接已断开"
            view.guidance = "USB 通信异常（\(bridgeErr)），点击「重新连接」重试。"
            view.badge = "连接已断开"
            view.canRetry = true
        } else if activeSessions.count >= 2 {
            view.linked = true
            let names = activeSessions.map(\.deviceName).joined(separator: "、")
            if streamingCount == activeSessions.count {
                view.title = "正在向 \(activeSessions.count) 台设备输出副屏"
                view.guidance = "当前同时连接：\(names)，每台设备拥有独立虚拟显示器与触控通道。"
                view.badge = "\(streamingCount) 台副屏运行中"
                view.video = "并发发送 (\(streamingCount) 路)"
            } else if streamingCount > 0 {
                view.title = "\(streamingCount)/\(activeSessions.count) 台副屏推流中"
                view.guidance = "当前连接：\(names)，其余设备正在等待画面或确认授权。"
                view.badge = "\(activeSessions.count) 台已连接"
                view.video = "并发发送 (\(streamingCount)/\(activeSessions.count))"
            } else {
                view.title = "已接入 \(activeSessions.count) 台设备"
                view.guidance = "当前连接：\(names)，请在设备上打开桌伴副屏并允许 USB 配件连接。"
                view.badge = "\(activeSessions.count) 台已连接"
            }
        } else if !activeSessions.isEmpty, let firstChannel = sortedChannels.first {
            let summary = channelStatusSummary(for: firstChannel)
            view.title = summary.title
            view.guidance = summary.guidance
            view.badge = summary.badge
            view.linked = summary.linked
            if summary.streaming {
                view.video = "正在发送"
            }
        }

        if !videoEnabled { view.video = "已关闭" }
        if anyStreaming && view.video == "等待连接" { view.video = "正在发送" }

        let liveDiagnosticsOpen =
            (windowModel.navMode == .settings && windowModel.settingsSection == .diagnostics) ||
            windowModel.showDiagnostics
        if liveDiagnosticsOpen {
            let report = buildDiagnosticReport(
                for: view,
                sortedChannels: sortedChannels,
                activeSessions: activeSessions,
                totalInputs: totalInputs
            )
            cachedDiagnosticReport = report
            diagnosticReportDirty = false
            lastDiagnosticSignature = makeDiagnosticSignature(
                for: view,
                sortedChannels: sortedChannels
            )
            view.diagnostic = report
        } else if embeddedMode {
            let signature = makeDiagnosticSignature(
                for: view,
                sortedChannels: sortedChannels
            )
            if DiagnosticReportCachePolicy.shouldRebuild(
                livePanelOpen: false,
                forceRefresh: diagnosticReportDirty,
                hasCachedReport: !cachedDiagnosticReport.isEmpty,
                signatureChanged: signature != lastDiagnosticSignature
            ) {
                let report = buildDiagnosticReport(
                    for: view,
                    sortedChannels: sortedChannels,
                    activeSessions: activeSessions,
                    totalInputs: totalInputs
                )
                cachedDiagnosticReport = report
                diagnosticReportDirty = false
                lastDiagnosticSignature = signature
            }
            view.diagnostic = cachedDiagnosticReport
        } else {
            view.diagnostic = ""
        }

        if windowModel.state != view {
            windowModel.state = view
        }
    }

    func makeDiagnosticSignature(
        for view: HostWindowState,
        sortedChannels: [DeviceChannel]
    ) -> DiagnosticReportSignature {
        let channelSigs = sortedChannels.map { channel in
            let linkSnap = channel.lastBridgeLinkSnapshot
            return DiagnosticReportSignature.ChannelSignature(
                linkID: channel.linkID,
                deviceID: channel.deviceID,
                bridgeState: channel.bridgeState,
                workMode: channel.workMode,
                negotiated: channel.negotiated,
                transport: linkSnap?.transport ?? "USB",
                displayID: channel.displaySession?.info.displayID,
                captureActive: channel.capture != nil,
                captureError: channel.captureError,
                bridgeError: channel.bridgeError,
                isSilenced: linkSnap?.lanSilenced ?? false
            )
        }
        let displaySigs = view.topologyDisplays.map { d in
            DiagnosticReportSignature.DisplaySignature(
                id: d.id,
                isPrimary: d.isPrimary,
                isVirtual: d.isVirtual,
                isDeskMateVirtual: d.isDeskMateVirtual,
                x: Int(d.x.rounded()),
                y: Int(d.y.rounded()),
                width: Int(d.width.rounded()),
                height: Int(d.height.rounded()),
                pixelWidth: d.pixelWidth,
                pixelHeight: d.pixelHeight,
                streaming: d.streaming
            )
        }
        return DiagnosticReportSignature(
            serviceRunning: serviceRunning,
            screenPermission: view.screenPermission,
            inputPermission: view.inputPermission,
            axPermission: cachedAXPermission,
            postEventPermission: cachedPostEventPermission,
            autoVirtualDisplay: autoVirtualDisplay,
            autoConnectOnPlug: autoConnectOnPlug,
            clipboardSyncEnabled: clipboardSyncEnabled,
            windowSnapbackEnabled: windowSnapbackEnabled,
            touchInputModeRaw: touchInputMode.rawValue,
            multiFingerGestureModeRaw: multiFingerGestureMode.rawValue,
            idleFrameRateDescription: idleFrameRatePolicy.diagnosticDescription,
            fatalError: fatalError,
            snapshotDecodeError: lastBridgeSnapshotDecodeError,
            faultKind: view.faultKind,
            faultSummary: view.faultSummary,
            source: view.source,
            lanEnabled: view.lan.enabled,
            lanRunning: view.lan.running,
            lanLocalIp: view.lan.localIp,
            lanTcpPort: view.lan.tcpPort,
            lanTrustedCount: view.lan.trustedCount,
            lanError: view.lan.error,
            usbTetherDetected: view.lan.usbTetherDeviceDetected,
            usbTetherRndisDetected: view.lan.usbTetherRndisDetected,
            usbNetInstalled: view.usbNet.installed,
            usbNetRunning: view.usbNet.running,
            usbNetEnabled: view.usbNet.enabled,
            usbNetModeRaw: view.usbNet.routingMode.rawValue,
            usbNetConflict: view.usbNet.tetherKitConflict,
            usbNetInterfaceNames: view.usbNet.activeInterfaces.map { "\($0.interfaceName)=\($0.ip.isEmpty ? $0.state : $0.ip)" },
            pairedDeviceIDs: view.pairedDevices.map(\.id),
            pendingDeviceIDs: view.pendingConnectDevices.map(\.id),
            onlineDeviceIDs: view.onlineDeviceIDs.sorted(),
            manuallyDisconnectedIDs: view.manuallyDisconnectedDeviceIDs.sorted(),
            passivelyDisconnectedIDs: view.passivelyDisconnectedDeviceIDs.sorted(),
            stoppingChannelCount: stoppingChannels.count,
            channels: channelSigs,
            topologyDisplays: displaySigs
        )
    }

    func buildDiagnosticReport(
        for view: HostWindowState,
        sortedChannels overrideChannels: [DeviceChannel]? = nil,
        activeSessions overrideSessions: [ActiveDisplaySessionState]? = nil,
        totalInputs overrideTotalInputs: Int? = nil
    ) -> String {
        let sortedChannels = overrideChannels ?? channels.values.sorted { $0.linkID < $1.linkID }
        let activeSessions = overrideSessions ?? view.activeSessions
        let totalInputs = overrideTotalInputs ?? activeSessions.reduce(0) { $0 + $1.inputEventCount }
        let snapshot = latestSnapshot
        var channelDiagnostics = ""
        for channel in sortedChannels {
            let boundsText = channel.displaySession.map { NSStringFromRect($0.bounds()) } ?? "none"
            let displayIDText = channel.displaySession.map { String($0.info.displayID) } ?? "none"
            let modeSummary = channel.displaySession?.info.summary ?? "none"
            let capStats = channel.capture?.statsSnapshot()
            let capDetail = capStats.map {
                String(
                    format: "capTarget=%.2fHz recv=%d idle=%d enc=%d kf=%d(win=%d,last=%d) encDrop=%d skip=%d winFps=%.1f encMs=%.1f(sub=%.1f,max=%.1f) gapMs=%.1f/%.1f/%.1f targetMbps=%.1f color=%@",
                    $0.targetFrameRate, $0.receivedFrames, $0.idlePacedFrames, $0.encodedFrames, $0.keyframeCount, $0.windowKeyframes, $0.lastCompletedWindowKeyframes,
                    $0.encoderDroppedFrames, $0.skippedStatusFrames, $0.windowFps,
                    $0.encodeAvgMs, $0.encodeSubmitAvgMs, $0.encodeMaxMs,
                    $0.windowMinGapMs, $0.windowAvgGapMs, $0.windowMaxGapMs, $0.targetBitrateMbps,
                    $0.effectiveColorSpaceLabel
                )
            } ?? "capture=inactive color=\(channel.resolvedColorConfig.diagnosticLabel)"
            let linkSnap = channel.lastBridgeLinkSnapshot
            let isLan = linkSnap?.isLan ?? false
            let transportDetail: String = linkSnap.map { snap in
                let prefix = isLan ? "lanAccepted" : "usbAccepted"
                let schedEnq = snap.schedulerFramesEnqueued ?? 0
                let schedEnqWin = snap.schedulerFramesEnqueuedWindow ?? 0
                let schedFail = snap.schedulerFramesFailed ?? 0
                let schedDrop = snap.schedulerFramesDropped ?? 0
                let schedPartialB = snap.schedulerBytesPartial ?? 0
                if isLan {
                    let udpDone = snap.udpFramesCompleted ?? snap.lanUdpFramesSent ?? 0
                    let udpDoneWin = snap.udpFramesCompletedWindow ?? 0
                    let tcpWritten = snap.tcpFramesWritten ?? 0
                    let tcpWrittenWin = snap.tcpFramesWrittenWindow ?? 0
                    let tcpWrittenB = snap.tcpBytesWritten ?? snap.schedulerBytesCompleted ?? 0
                    return "\(prefix)=\(snap.framesSent)/\(snap.framesSubmitted)(compat) udpCompleted=\(udpDone)(win=\(udpDoneWin)) tcpWritten=\(tcpWritten)(win=\(tcpWrittenWin) writtenB=\(tcpWrittenB)) tcpSched(enq=\(schedEnq),win=\(schedEnqWin),fail=\(schedFail),drop=\(schedDrop),partialB=\(schedPartialB)) rej=\(snap.framesRejected)(idr=\(snap.idrWaitRejects ?? 0) inv=\(snap.invalidRejects ?? 0) oth=\(snap.otherRejects ?? 0)) backlog=\(snap.framesDroppedBacklog) timeout=\(snap.writeTimeouts ?? 0) pending=\(snap.pendingVideoBytes ?? 0)B"
                }
                let usbAccept = snap.usbFramesSubmitAccepted ?? 0
                let usbAcceptWin = snap.usbFramesSubmitAcceptedWindow ?? 0
                let usbAcceptB = snap.usbBytesSubmitAccepted ?? 0
                let usbCompStr = (snap.usbCompletionAvailable ?? false) ? "available" : "unavailable"
                return "\(prefix)=\(snap.framesSent)/\(snap.framesSubmitted)(compat) usbSubmitAccepted=\(usbAccept)(win=\(usbAcceptWin) submitAcceptedB=\(usbAcceptB)) usbCompletion=\(usbCompStr) usbSched(enq=\(schedEnq),win=\(schedEnqWin),fail=\(schedFail),drop=\(schedDrop),partialB=\(schedPartialB)) rej=\(snap.framesRejected)(idr=\(snap.idrWaitRejects ?? 0) inv=\(snap.invalidRejects ?? 0) oth=\(snap.otherRejects ?? 0)) backlog=\(snap.framesDroppedBacklog) timeout=\(snap.writeTimeouts ?? 0) pending=\(snap.pendingVideoBytes ?? 0)B"
            } ?? "transport=none"
            let transportLabel = linkSnap?.transport ?? "USB"
            let perfDetail: String = linkSnap.map { snap in
                let windowSec = Double(snap.sendWindowElapsedNs ?? 0) / 1_000_000_000.0
                let sendFps = (snap.sendWindowElapsedNs ?? 0) > 0
                    ? Double(snap.sendWindowFrames ?? 0) * 1_000_000_000.0 /
                        Double(snap.sendWindowElapsedNs ?? 1)
                    : 0.0
                let stageSummary: String
                if isLan {
                    stageSummary = String(
                        format: "udp_completed=%llu(win=%llu) tcp_written=%llu(win=%llu) sched_enq=%llu(win=%llu) compat_accepted=%llu(win=%llu/%.1fs fps=%.1f epoch=%llu rollback=%llu)",
                        snap.udpFramesCompleted ?? snap.lanUdpFramesSent ?? 0,
                        snap.udpFramesCompletedWindow ?? 0,
                        snap.tcpFramesWritten ?? 0,
                        snap.tcpFramesWrittenWindow ?? 0,
                        snap.schedulerFramesEnqueued ?? 0,
                        snap.schedulerFramesEnqueuedWindow ?? 0,
                        snap.framesSent,
                        snap.sendWindowFrames ?? 0,
                        windowSec,
                        sendFps,
                        snap.sendWindowEpoch ?? 0,
                        snap.sendWindowRollbackCount ?? 0
                    )
                } else {
                    stageSummary = String(
                        format: "usb_submit_accepted=%llu(win=%llu) usb_completion=%@ sched_enq=%llu(win=%llu) compat_accepted=%llu(win=%llu/%.1fs fps=%.1f epoch=%llu rollback=%llu)",
                        snap.usbFramesSubmitAccepted ?? 0,
                        snap.usbFramesSubmitAcceptedWindow ?? 0,
                        (snap.usbCompletionAvailable ?? false) ? "available" : "unavailable",
                        snap.schedulerFramesEnqueued ?? 0,
                        snap.schedulerFramesEnqueuedWindow ?? 0,
                        snap.framesSent,
                        snap.sendWindowFrames ?? 0,
                        windowSec,
                        sendFps,
                        snap.sendWindowEpoch ?? 0,
                        snap.sendWindowRollbackCount ?? 0
                    )
                }
                let waitSemantics = snap.idrRecoveryFirstWriteSemantics ?? (isLan ? "record_written" : "submit_accepted")
                return String(
                    format: "\n  perf gen=%llu stages %@; capture recv=%d winFps=%.1f; encode enc=%d kf=%d winKf=%d\n  counters idrReject=%llu(win=%llu epoch=%llu rollback=%llu) unrec=%u(win=%llu)\n  recovery gen=%llu requests=%llu(peer=%llu cong=%llu localMode=%llu) firstWrite=%llu(%@) completed=%llu active=%llu lastWaitMs=%.2f(valid=%@ src=%@) maxWaitMs=%.2f lastCompletedSrc=%@ configFirstFrames=%llu reconnectLastMs=%llu reconnectAttempts=%llu disconnect=%@ gen=%llu",
                    snap.sessionGeneration ?? 0,
                    stageSummary,
                    capStats?.receivedFrames ?? 0,
                    capStats?.windowFps ?? 0.0,
                    capStats?.encodedFrames ?? 0,
                    capStats?.keyframeCount ?? 0,
                    capStats?.windowKeyframes ?? 0,
                    snap.idrWaitRejects ?? 0,
                    snap.idrRejectWindow ?? 0,
                    snap.idrRejectWindowEpoch ?? 0,
                    snap.idrRejectWindowRollbackCount ?? 0,
                    snap.lanUnrecoverable ?? 0,
                    snap.lanUnrecoverableWindow ?? 0,
                    snap.idrRecoveryGeneration ?? 0,
                    snap.idrRecoveryRequests ?? 0,
                    snap.idrRecoveryPeerRequests ?? 0,
                    snap.idrRecoveryCongestionRequests ?? 0,
                    snap.idrRecoveryLocalModeRequests ?? 0,
                    snap.idrRecoveryFirstWrites ?? 0,
                    waitSemantics,
                    snap.idrRecoveryCompleted ?? 0,
                    snap.idrRecoveryActiveRecords ?? 0,
                    Double(snap.idrRecoveryLastWaitNs ?? 0) / 1_000_000.0,
                    (snap.idrRecoveryHasLastWait ?? false) ? "true" : "false",
                    snap.idrRecoveryLastWaitSource ?? snap.idrRecoveryLastSource ?? "none",
                    Double(snap.idrRecoveryMaxWaitNs ?? 0) / 1_000_000.0,
                    snap.idrRecoveryLastCompletedSource ?? "none",
                    snap.configFirstFrameRequests ?? 0,
                    snap.lastReconnectDurationMs ?? 0,
                    snapshot?.lastReconnectAttempts ?? 0,
                    snapshot?.lastDisconnectReason ?? "none",
                    snapshot?.lastDisconnectGeneration ?? 0
                )
            } ?? ""
            let lanDetail: String = {
                guard linkSnap?.isLan == true else { return "" }
                let rttMs = Double(linkSnap?.lanRttUs ?? 0) / 1000.0
                let jitterMs = Double(linkSnap?.lanJitterUs ?? 0) / 1000.0
                let lossPct = Double(linkSnap?.lanLossPpm ?? 0) / 10000.0
                let udpBytes = linkSnap?.lanUdpBytesSent ?? 0
                let udpDataBytes = linkSnap?.lanUdpDataBytesSent ?? 0
                let udpFecBytes = linkSnap?.lanUdpFecBytesSent ?? 0
                let tcpBytes = linkSnap?.lanTcpBytesSent ?? linkSnap?.tcpBytesWritten ?? linkSnap?.txBytes ?? 0
                let activeFb = linkSnap?.lanActiveFallbackReason ?? "none"
                let firstFb = linkSnap?.lanFirstFallbackReason ?? "none"
                let latestFb = linkSnap?.lanLatestFallbackReason ?? "none"
                let udpState = linkSnap?.lanUdpState ?? "unknown"
                let streamId = linkSnap?.lanDiagVideoStreamId ?? 0
                let keyEpoch = linkSnap?.lanDiagKeyEpoch ?? 0
                let originNs = linkSnap?.lanDiagOriginNs ?? 0
                let backpressureWaits = linkSnap?.lanWriteBackpressureWaits ?? 0
                let idrReqRecover = linkSnap?.idrRequiredRecoveryRequests ?? 0
                let switchKf = linkSnap?.transportSwitchKeyframeRequests ?? 0
                let backlogKf = linkSnap?.backlogDropKeyframeRequests ?? 0
                return String(
                    format: "\n  lan transport=%@ silenced=%d udpState=%@ streamId=%u epoch=%u originNs=%llu rtt=%.1fms jitter=%.1fms loss=%.2f%% fecRec=%llu abrTarget=%ukbps\n  lan-bytes total=%llu udp=%llu(data=%llu fec=%llu) tcp=%llu udpCompleted=%llu(win=%llu) tcpFallback(attempts=%llu queued=%llu rejected=%llu resolved=%llu) failed=%llu partial=%llu udpWin=%llu tcpWin=%llu fecWin=%llu\n  fallback-state active=%@ first=%@ latest=%@ backpressureWaits=%llu kfRecover(idrReq=%llu switch=%llu backlog=%llu)\n  fallback-reasons noBind=%llu config=%llu tooLarge=%llu sessionGate=%llu streamMismatch=%llu sendError=%llu",
                    transportLabel,
                    (linkSnap?.lanSilenced ?? false) ? 1 : 0,
                    udpState,
                    streamId,
                    UInt32(keyEpoch),
                    originNs,
                    rttMs,
                    jitterMs,
                    lossPct,
                    linkSnap?.lanFecRecovered ?? 0,
                    linkSnap?.lanTargetBitrateKbps ?? 0,
                    linkSnap?.txBytes ?? 0,
                    udpBytes,
                    udpDataBytes,
                    udpFecBytes,
                    tcpBytes,
                    linkSnap?.udpFramesCompleted ?? linkSnap?.lanUdpFramesSent ?? 0,
                    linkSnap?.udpFramesCompletedWindow ?? 0,
                    linkSnap?.lanFallbackAttempts ?? 0,
                    linkSnap?.lanFallbackTcpQueuedFrames ?? linkSnap?.lanTcpFallbackFrames ?? 0,
                    linkSnap?.lanFallbackTcpRejectedFrames ?? 0,
                    linkSnap?.lanFallbackResolvedAttempts ?? 0,
                    linkSnap?.lanUdpFramesFailed ?? 0,
                    linkSnap?.lanUdpPartialBytesSent ?? 0,
                    linkSnap?.lanUdpWindowBytes ?? 0,
                    linkSnap?.lanTcpWindowBytes ?? 0,
                    linkSnap?.lanFecWindow ?? 0,
                    activeFb,
                    firstFb,
                    latestFb,
                    backpressureWaits,
                    idrReqRecover,
                    switchKf,
                    backlogKf,
                    linkSnap?.lanFallbackNoBindFrames ?? 0,
                    linkSnap?.lanFallbackConfigFrames ?? 0,
                    linkSnap?.lanFallbackTooLargeFrames ?? 0,
                    linkSnap?.lanFallbackSessionGateFrames ?? 0,
                    linkSnap?.lanFallbackStreamMismatchFrames ?? 0,
                    linkSnap?.lanFallbackSendErrorFrames ?? 0
                )
            }()
            channelDiagnostics += "\n- link=\(channel.linkID) transport=\(transportLabel) device=\(channel.deviceName) (\(channel.deviceID)) state=\(channel.bridgeState) pos=\(channel.position.shortLabel) display=\(displayIDText) mode=[\(modeSummary)] bounds=\(boundsText) stream=\(channel.negotiated) px=\(channel.activeCapturePixelFormat.shortLabel) fps=\(channel.liveFps) bitrate=\(String(format: "%.1f", channel.liveBitrateMbps))Mbps inputs=\(channel.inputEvents)\n  \(capDetail)\n  \(transportDetail)\(perfDetail)\(lanDetail)"
            if let capErr = channel.captureError {
                channelDiagnostics += " captureError=\(capErr)"
            }
        }
        let ifacesText = view.lan.localInterfaces.map { iface in
            "\(iface.name)=\(iface.ip)\(iface.isUsb ? "(USB网卡)" : "")"
        }.joined(separator: ", ")
        var usbTetherDiag = ""
        if view.lan.usbTetherDeviceDetected && view.lan.usbIps.isEmpty {
            usbTetherDiag = "\nUSB共享网络：已检测到设备开启USB网络共享，但macOS尚未分配USB网卡IP"
            if view.lan.usbTetherRndisDetected {
                if view.usbNet.tetherKitConflict {
                    usbTetherDiag += "（检测到第三方 \(view.usbNet.conflictProcess.isEmpty ? "TetherKit" : view.usbNet.conflictProcess) 正在运行，内置服务已自动避让）"
                } else if !view.usbNet.installed {
                    usbTetherDiag += "（检测到RNDIS接口，请在连接设置中一键启用内置USB网络共享）"
                } else if view.usbNet.needsUpgrade {
                    usbTetherDiag += "（内置USB网络共享组件待更新）"
                } else {
                    usbTetherDiag += "（内置USB网络共享 running=\(view.usbNet.running) enabled=\(view.usbNet.enabled) mode=\(view.usbNet.routingMode.rawValue)）"
                }
            }
        }
        let usbNetIfaces = view.usbNet.activeInterfaces.map {
            "\($0.interfaceName)=\($0.ip.isEmpty ? $0.state : $0.ip)"
        }.joined(separator: ", ")
        let usbNetDiag = view.usbNet.installed
            ? "\n内置RNDIS共享：installed=true running=\(view.usbNet.running) enabled=\(view.usbNet.enabled) mode=\(view.usbNet.routingMode.rawValue) ver=\(view.usbNet.installedVersion) conflict=\(view.usbNet.tetherKitConflict) rx=\(view.usbNet.rxBytes)B tx=\(view.usbNet.txBytes)B" + (usbNetIfaces.isEmpty ? "" : " ifaces=[\(usbNetIfaces)]")
            : ""
        let lanDiag = "局域网：enabled=\(view.lan.enabled) running=\(view.lan.running) addr=\(view.lan.localIp.isEmpty ? "none" : "\(view.lan.localIp):\(view.lan.tcpPort)") trusted=\(view.lan.trustedCount) bonjour=\(view.lan.bonjourStatus)" + (view.lan.error.isEmpty ? "" : " error=\(view.lan.error)") + (ifacesText.isEmpty ? "" : "\n本机网卡：\(ifacesText)") + usbTetherDiag + usbNetDiag
        let permDiag = "权限与策略：screenPermission=\(view.screenPermission) inputPermission=\(view.inputPermission) ax=\(cachedAXPermission) postEvent=\(cachedPostEventPermission) autoVirtualDisplay=\(autoVirtualDisplay) autoConnectOnPlug=\(autoConnectOnPlug)"
        let decodeDiag = "Bridge快照解码：\(lastBridgeSnapshotDecodeError.map { "failed(\($0))" } ?? "ok")"
        let systemDisplayLines = DisplayInventory.describeAll()
        let systemDisplaysDiag = "系统显示器 (\(systemDisplayLines.count))：" + (systemDisplayLines.isEmpty ? " none" : "\n" + systemDisplayLines.joined(separator: "\n"))
        let topologyLines = view.topologyDisplays.map { d -> String in
            let linkText = d.linkID.map { String($0) } ?? "none"
            return "- id=\(d.id) name=\(d.name) primary=\(d.isPrimary) virtual=\(d.isVirtual) deskMateVirtual=\(d.isDeskMateVirtual) linkID=\(linkText) pos=(\(Int(d.x.rounded())),\(Int(d.y.rounded()))) size=\(Int(d.width.rounded()))x\(Int(d.height.rounded())) px=\(d.pixelWidth)x\(d.pixelHeight)@\(Int(d.refreshHz.rounded()))Hz streaming=\(d.streaming)"
        }
        let topologyDiag = "拓扑显示器 (\(topologyLines.count))：" + (topologyLines.isEmpty ? " none" : "\n" + topologyLines.joined(separator: "\n"))
        let pairedLines = view.pairedDevices.map { d in
            "- \(d.displayName) (id=\(d.id) platform=\(d.resolvedPlatform.rawValue) allowed=\(d.allowed) manualConnectOnly=\(d.manualConnectOnly ?? false) online=\(view.onlineDeviceIDs.contains(d.id)) connected=\(view.connectedDeviceIDs.contains(d.id)) manualDisc=\(view.manuallyDisconnectedDeviceIDs.contains(d.id)) passiveDisc=\(view.passivelyDisconnectedDeviceIDs.contains(d.id)))"
        }
        let pendingLines = view.pendingConnectDevices.map { d in
            "- \(d.name) (id=\(d.id) platform=\(d.platform.rawValue) accessory=\(d.inAccessoryMode))"
        }
        let manualDiscList = view.manuallyDisconnectedDeviceIDs.sorted().joined(separator: ", ")
        let passiveDiscList = view.passivelyDisconnectedDeviceIDs.sorted().joined(separator: ", ")
        let deviceStateDiag = "设备状态汇总：paired=\(view.pairedDevices.count) pending=\(view.pendingConnectDevices.count) online=\(view.onlineDeviceIDs.count) connected=\(view.connectedDeviceIDs.count) manualDisc=[\(manualDiscList)] passiveDisc=[\(passiveDiscList)] stoppingChannels=\(stoppingChannels.count)" +
            (pairedLines.isEmpty ? "" : "\n已配对设备明细：\n" + pairedLines.joined(separator: "\n")) +
            (pendingLines.isEmpty ? "" : "\n待连接设备明细：\n" + pendingLines.joined(separator: "\n"))
        let summaryBlock = view.faultSummary.trimmingCharacters(in: .whitespacesAndNewlines)
        return (summaryBlock.isEmpty ? "" : "\(summaryBlock)\n\n") +
            "服务：\(serviceRunning ? "运行中" : "已停止")（登录启动=\(view.launchAtLogin)，自动启动=\(autoStartService)，剪贴板同步=\(clipboardSyncEnabled)，窗口归位=\(windowSnapbackEnabled)，HEVC Main10 硬件编码=\(VideoEncoderCore.supportsHardwareMain10())，HEVC 4:4:4 硬件编码=\(VideoEncoderCore.supportsHardwareHevc444())，帧率=由客户端控制，不活跃帧率=\(idleFrameRatePolicy.diagnosticDescription)）\n\(permDiag)\n\(decodeDiag)\n\(lanDiag)\n在线连接数：\(activeSessions.count)（已记录 \(view.pairedDevices.count) 台）\n\(deviceStateDiag)\n显示来源：\(view.source)\n\(systemDisplaysDiag)\n\(topologyDiag)\(channelDiagnostics)\n触控：mode=\(touchInputMode.rawValue) multiFinger=\(multiFingerGestureMode.rawValue)(\(view.resolvedMultiFingerPolicySummary)) backend=\(touchCapability.activeBackendLabel) allow=\(allowInput) ax=\(cachedAXPermission) postEvent=\(cachedPostEventPermission) totalEvents=\(totalInputs)\n\(fatalError ?? "")\n\(lastRawSnapshot)"
    }

    func createBridge() {
        var config = DMBridgeConfig()
        config.device_selector = nil
        config.width = Int32(options.width)
        config.height = Int32(options.height)
        if options.frameRateExplicit {
            config.refresh_hz = Int32(options.frameRate.rounded())
        } else {
            config.refresh_hz = 144
        }
        config.prefer_hevc = options.codec == "hevc" ? 1 : 0
        config.auto_match_device_resolution = (autoVirtualDisplay && !options.sizeExplicit) ? 1 : 0
        let supportsMain10 = VideoEncoderCore.supportsHardwareMain10()
        config.supports_hdr10_p010 = (config.prefer_hevc != 0 && supportsMain10) ? 1 : 0

        let bridge = dm_bridge_create(&config)
        guard let bridge else {
            fail("failed to create USB bridge")
            return
        }
        let logBox = DiagnosticLogCallbackBox(buffer: diagnosticLogBuffer)
        let logContext = Unmanaged.passRetained(logBox).toOpaque()
        self.bridgeHandle = BridgeHandle(bridge, destroy: { ptr in
            dm_bridge_stop(ptr)
            dm_bridge_set_log(ptr, nil, nil)
            dm_bridge_destroy(ptr)
            Unmanaged<DiagnosticLogCallbackBox>.fromOpaque(logContext).release()
        })
        windowModel.state.hostName.withCString { dm_bridge_set_host_name(bridge, $0) }
        let hidTrackpadAvailable = InputInjector.hasVirtualTrackpadHID
        let trackpadBackend: UInt8 = hidTrackpadAvailable ? 1 : 2
        // 0x00FF (Keyboard..ClipboardSync) | 0x0100 (CanvasNativeTouch) | 0x0200 (ColorProfile) | 0x0400 (MicUplink)
        // | 0x0800 (Hdr10, gated on prefer_hevc && hardware Main10 support) | 0x1000 (LanUdpFec) | 0x2000 (TextInput)
        // | 0x4000 (ReadinessFeedback)
        let hostInputCapabilities: UInt16 = 0x07FF | (config.supports_hdr10_p010 != 0 ? 0x0800 : 0) | 0x1000 | 0x2000 | 0x4000
        dm_bridge_set_host_capabilities(bridge, 1, trackpadBackend, hostInputCapabilities)
        _ = dm_bridge_set_lan_enabled(bridge, lanEnabled ? 1 : 0)
        dm_bridge_set_mirror_available(bridge, DisplayInventory.physicalDisplays().isEmpty ? 0 : 1)
        dm_bridge_set_log(bridge, { message, context in
            guard let message else { return }
            let text = String(cString: message)
            if let context {
                let box = Unmanaged<DiagnosticLogCallbackBox>.fromOpaque(context).takeUnretainedValue()
                box.buffer?.append(text, source: "bridge")
            }
            NSLog("DeskMate bridge: %@", text)
        }, logContext)
        appendDiagnosticLog("bridge created (codec=\(options.codec) autoMatch=\(config.auto_match_device_resolution) hdr10=\(config.supports_hdr10_p010) lan=\(lanEnabled))", source: "app")
        dm_bridge_set_link_intent_callback(bridge, { linkID, capture, input, context in
            guard let context else { return }
            let controller = Unmanaged<AppController>.fromOpaque(context).takeUnretainedValue()
            controller.applyIntent(linkID: linkID, capture: capture, input: input)
        }, Unmanaged.passUnretained(self).toOpaque())
        dm_bridge_set_link_input_callback(bridge, { linkID, context in
            guard let context else { return }
            let controller = Unmanaged<AppController>.fromOpaque(context).takeUnretainedValue()
            controller.scheduleInputDrain(linkID: linkID)
        }, Unmanaged.passUnretained(self).toOpaque())
        dm_bridge_set_link_clipboard_callback(bridge, { _, utf8Ptr, utf8Len, context in
            guard let context, let utf8Ptr, utf8Len > 0 else { return }
            let data = Data(bytes: utf8Ptr, count: utf8Len)
            guard let text = String(data: data, encoding: .utf8), !text.isEmpty else { return }
            let controller = Unmanaged<AppController>.fromOpaque(context).takeUnretainedValue()
            DispatchQueue.main.async {
                controller.handleRemoteClipboardText(text)
            }
        }, Unmanaged.passUnretained(self).toOpaque())
        dm_bridge_set_link_text_input_callback(bridge, { linkID, utf8Ptr, utf8Len, arbiterGen, context in
            guard let context, let utf8Ptr, utf8Len > 0 else { return }
            let data = Data(bytes: utf8Ptr, count: utf8Len)
            guard let text = String(data: data, encoding: .utf8), !text.isEmpty else { return }
            let controller = Unmanaged<AppController>.fromOpaque(context).takeUnretainedValue()
            DispatchQueue.main.async {
                let valid = controller.withBridge { liveBridge in
                    dm_bridge_is_lan_input_generation_valid(liveBridge, linkID, arbiterGen) != 0
                } ?? false
                guard valid,
                      let channel = controller.channels[linkID],
                      channel.inputWanted,
                      channel.inputEnabled,
                      controller.allowInput,
                      controller.cachedInputPermission,
                      !controller.powerPolicy.isInputBlocked else {
                    return
                }
                channel.inputEngine.injectText(text)
            }
        }, Unmanaged.passUnretained(self).toOpaque())

        syncBlockedDevicesToBridge()
        syncDeviceAliasesToBridge()
        syncAutoConnectPolicyToBridge()

        if dm_bridge_start(bridge) != 0 {
            fail("failed to start USB bridge")
            let handle = self.bridgeHandle
            self.bridgeHandle = nil
            handle?.invalidateAndDestroy()
        } else {
            appendDiagnosticLog("bridge started", source: "app")
        }
    }

    func applyIntent(linkID: UInt64, capture: Int32, input: Int32) {
        DispatchQueue.main.async { [weak self] in
            guard let self, self.bridgeHandle?.isValid == true else { return }
            self.refreshSnapshotFromBridge()
            let linkSnap = self.latestSnapshot?.links.first(where: { $0.linkId == linkID })
            guard let channel = self.channels[linkID] ?? linkSnap.map({ self.getOrCreateChannel(linkID: linkID, hint: $0) }) else {
                self.syncWindow()
                return
            }
            var liveCap: Int32 = capture
            var liveInp: Int32 = input
            var liveIntentGen: UInt64 = 0
            let intentState = self.withBridge { bridge -> (Bool, UInt64, Bool, Int32) in
                let hasAuth = dm_bridge_current_link_intent_for_link(
                    bridge, linkID, &liveCap, &liveInp, &liveIntentGen
                ) != 0
                let arbiterGen = dm_bridge_arbiter_generation_for_link(bridge, linkID)
                let silenced = dm_bridge_is_lan_silenced_for_link(bridge, linkID) != 0
                let mode = dm_bridge_link_work_mode(bridge, linkID)
                return (hasAuth, arbiterGen, silenced, mode)
            }
            guard let (hasAuthoritativeIntent, liveArbiterGen, bridgeSilenced, liveWorkMode) = intentState else {
                return
            }
            // If an arbiter switch occurred after this authoritative intent was
            // published, this callback is stale; wait for the newer generation.
            if hasAuthoritativeIntent && liveArbiterGen > liveIntentGen {
                return
            }
            let gen = hasAuthoritativeIntent ? liveIntentGen : max(liveArbiterGen, linkSnap?.arbiterGeneration ?? 0)
            if gen < channel.lastArbiterGeneration {
                return
            }
            channel.lastArbiterGeneration = gen
            // When authoritative intent is available, never OR with a stale
            // linkSnap.lanSilenced snapshot value.
            let isLanSilenced = hasAuthoritativeIntent
                ? bridgeSilenced
                : (bridgeSilenced || (linkSnap?.lanSilenced ?? false))
            let baseCap: Int32 = hasAuthoritativeIntent ? liveCap : capture
            let baseInp: Int32 = hasAuthoritativeIntent ? liveInp : input
            let effectiveInput: Int32 = isLanSilenced ? 0 : baseInp
            let effectiveCapture: Int32 = isLanSilenced ? 0 : baseCap
            appendDiagnosticLog(
                "[link \(linkID)] applyIntent raw=(\(capture),\(input)) auth=\(hasAuthoritativeIntent) gen=\(gen) silenced=\(isLanSilenced) mode=\(liveWorkMode) eff=(\(effectiveCapture),\(effectiveInput))",
                source: "app"
            )
            if effectiveInput >= 0 {
                channel.inputWanted = effectiveInput != 0
                if !channel.inputWanted {
                    channel.inputEngine.reset(displayBounds: channel.displaySession?.bounds())
                    self.syncMomentumTimer()
                }
            }
            if effectiveCapture >= 0 {
                channel.captureWanted = effectiveCapture != 0
                if channel.captureWanted {
                    channel.cancelDestroyDisplayTask()
                    channel.cancelCaptureRecoveryTask(resetRetry: true)
                    self.fatalError = nil
                    if self.powerPolicy.isCaptureSuspended || self.wakeDebounceWorkItem != nil {
                        channel.capturePausedForSystemState = true
                    } else if self.videoEnabled && channel.videoEnabled {
                        channel.capturePausedForSystemState = false
                        Task { await self.startCaptureIfNeeded(for: channel) }
                    }
                } else {
                    channel.capturePausedForSystemState = false
                    let activeMode = liveWorkMode
                    let isDrawingTabletMode = (activeMode == 4)
                    let isKeyboardTrackpadMode = !isDrawingTabletMode && ((activeMode == 2) || channel.inputWanted)
                    // Preserve the virtual display during Keyboard & Trackpad mode (<300ms return),
                    // but destroy it immediately in DrawingTablet mode so windows return to the physical screen.
                    self.stopCapture(for: channel, destroyAutoDisplay: !isKeyboardTrackpadMode, immediate: isDrawingTabletMode)
                }
            }
            self.syncPowerKeepAlive()
            self.syncWindow()
        }
    }

    func startTimer() {
        timer = Timer.scheduledTimer(withTimeInterval: 0.25, repeats: true) { [weak self] _ in
            self?.tick()
        }
        let keyframeTimer = Timer(timeInterval: 1.0 / 30.0, repeats: true) { [weak self] _ in
            self?.pollKeyframeRequest()
        }
        RunLoop.main.add(keyframeTimer, forMode: .common)
        self.keyframeTimer = keyframeTimer
    }

    func pollKeyframeRequest() {
        let now = ProcessInfo.processInfo.systemUptime
        let inputAllowed = allowInput && cachedInputPermission && !powerPolicy.isInputBlocked
        for channel in channels.values {
            if channel.inputWanted && channel.inputEnabled && inputAllowed {
                let bounds = targetBoundsForPen(channel: channel, isDrawingTabletSurface: channel.workMode == 4)
                channel.inputEngine.tick(displayBounds: bounds)
            }
            guard let needsKF = withBridge({ bridge -> Bool in
                if channel.linkID > 0 {
                    TouchBarCoordinator.shared.tickLyricsIfDue(bridge: bridge, linkID: channel.linkID)
                    TouchBarCoordinator.shared.tickSpectrumFallbackIfDue(bridge: bridge, linkID: channel.linkID)
                }
                return dm_bridge_needs_keyframe_for_link(bridge, channel.linkID) != 0
            }) else {
                channel.nextKeyframeRetry = 0
                continue
            }
            guard let capture = channel.capture, needsKF else {
                channel.nextKeyframeRetry = 0
                continue
            }
            guard now >= channel.nextKeyframeRetry else { continue }
            channel.nextKeyframeRetry = now + 0.1
            capture.requestKeyframe()
        }
        syncMomentumTimer()
    }

    func syncMomentumTimer() {
        let anyMomentum = !powerPolicy.isInputBlocked && channels.values.contains {
            $0.inputWanted && $0.inputEnabled && allowInput && cachedInputPermission && $0.inputEngine.hasActiveMomentum
        }
        if anyMomentum {
            if momentumTimer == nil {
                let timer = DispatchSource.makeTimerSource(queue: .main)
                timer.schedule(deadline: .now() + .milliseconds(8), repeating: .milliseconds(8), leeway: .milliseconds(1))
                timer.setEventHandler { [weak self] in
                    guard let self else { return }
                    if !self.powerPolicy.isInputBlocked {
                        for channel in self.channels.values where channel.inputWanted && channel.inputEnabled && self.allowInput && self.cachedInputPermission {
                            let bounds = self.targetBoundsForPen(channel: channel, isDrawingTabletSurface: channel.workMode == 4)
                            channel.inputEngine.tick(displayBounds: bounds)
                        }
                    }
                    self.syncMomentumTimer()
                }
                timer.resume()
                momentumTimer = timer
            }
        } else if let timer = momentumTimer {
            timer.cancel()
            momentumTimer = nil
        }
    }

    func tick() {
        refreshPermissions()
        if bridgeHandle?.isValid == true {
            _ = withBridge { dm_bridge_set_mirror_available($0, DisplayInventory.physicalDisplays().isEmpty ? 0 : 1) }
            refreshSnapshotFromBridge()
            refreshLanStatusFromBridge()
            pollUsbNetHelperStatus(force: false)
            let activeLinks = allActiveChannelsSorted().filter { $0.linkID > 0 }
            let isLocked = powerPolicy.screenLocked || powerPolicy.sessionInactive
            _ = withBridge { bridge in
                var policies: [UInt64: TouchBarLinkPolicy] = [:]
                for channel in activeLinks {
                    drainInput(bridge, for: channel)
                    if let snap = channel.lastBridgeLinkSnapshot,
                       snap.isLan == true,
                       !(snap.lanSilenced ?? false),
                       let targetKbps = snap.lanTargetBitrateKbps,
                       targetKbps > 0 {
                        // Converges with userCap and multiDeviceBudget inside CapturePipeline.
                        channel.capture?.updateLanAbrBitrate(kbps: Int(targetKbps))
                    } else {
                        channel.capture?.updateLanAbrBitrate(kbps: nil)
                    }
                    let isLanSilenced = (dm_bridge_is_lan_silenced_for_link(bridge, channel.linkID) != 0) ||
                        (channel.lastBridgeLinkSnapshot?.lanSilenced ?? false)
                    policies[channel.linkID] = TouchBarLinkPolicy(
                        allowInput: allowInput && cachedInputPermission && !powerPolicy.isInputBlocked,
                        allowClipboardWrite: clipboardSyncEnabled && !powerPolicy.isClipboardBlocked,
                        isLocked: isLocked,
                        isLanSilenced: isLanSilenced
                    )
                }
                TouchBarCoordinator.shared.tick(
                    bridge: bridge,
                    linkIDs: activeLinks.map(\.linkID),
                    policies: policies,
                    onWriteClipboard: { [weak self] text in
                        self?.handleRemoteClipboardText(text)
                    }
                )
            }
        }
        for channel in allActiveChannelsSorted() {
            if channel.linkID > 0, channel.pendingColorProfileSync, !channel.captureStarting {
                _ = withBridge { bridge in
                    if dm_bridge_is_reconfiguring_for_link(bridge, channel.linkID) == 0 {
                        applyPendingOrIncomingColorProfile(
                            for: channel,
                            bridge: bridge,
                            dynamicRangeRaw: channel.pendingColorProfileDynamicRangeRaw
                        )
                    }
                }
            }
            if channel.linkID > 0,
               channel.bridgeState == "streaming",
               let pendingAck = channel.pendingColorProfileAck {
                if ColorProfileAckRetryPolicy.shouldRetry(
                    pendingRevision: pendingAck.revision,
                    currentRevision: channel.lastColorProfileRevision
                ) {
                    _ = withBridge { bridge in
                        sendColorProfileAck(pendingAck.config, revision: pendingAck.revision, for: channel, bridge: bridge)
                    }
                } else {
                    channel.pendingColorProfileAck = nil
                }
            }
            if channel.captureWanted && videoEnabled && channel.videoEnabled && !powerPolicy.isCaptureSuspended && wakeDebounceWorkItem == nil && channel.capture == nil &&
               !channel.captureStarting && channel.captureRecoveryTask == nil &&
               channel.captureError == nil && fatalError == nil && cachedScreenPermission &&
               (autoVirtualDisplay || channel.workMode == 3 || channel.displaySession != nil || !displayChoices().isEmpty) {
                Task { await self.startCaptureIfNeeded(for: channel) }
            } else if let capture = channel.capture, !channel.captureStarting &&
                      channel.captureWanted && videoEnabled && channel.videoEnabled && channel.linkID > 0 {
                let tickState = withBridge { bridge -> (Int, Int, Int32, Int32, Bool) in
                    (
                        Int(dm_bridge_negotiated_width_for_link(bridge, channel.linkID)),
                        Int(dm_bridge_negotiated_height_for_link(bridge, channel.linkID)),
                        dm_bridge_negotiated_refresh_hz_for_link(bridge, channel.linkID),
                        dm_bridge_negotiated_pixel_format_for_link(bridge, channel.linkID),
                        dm_bridge_is_reconfiguring_for_link(bridge, channel.linkID) != 0
                    )
                }
                if let (negotiatedW, negotiatedH, negotiatedRawHz, negotiatedPixelRaw, isReconfiguring) = tickState {
                    let desiredRate = Self.effectiveFrameRate(
                        negotiatedRawHz: negotiatedRawHz,
                        explicitFrameRate: options.frameRateExplicit ? options.frameRate : nil,
                        fallbackHz: targetFrameRate(for: channel),
                        sourceDisplayRefreshHz: channel.displaySession?.info.refreshRate
                    )
                    let sizeChanged = (negotiatedW > 0 && negotiatedH > 0) &&
                        (capture.width != negotiatedW || capture.height != negotiatedH)
                    let rateChanged = desiredRate > 0 && channel.activeCaptureFrameRate > 0 &&
                        abs(desiredRate - channel.activeCaptureFrameRate) > 0.02
                    let useHostP010Fallback = Self.shouldApplyHostP010FallbackLatch(
                        hostLatchActive: hostP010VirtualDisplayFallbackLatched,
                        isDeskMateVirtualDisplay: channel.workMode != 3 && (channel.displaySession?.info.createdByUs == true),
                        isMirrorMode: channel.workMode == 3,
                        requestedDynamicRangeMode: channel.requestedDynamicRangeMode
                    )
                    let tickPixelAction = PixelFormatTransitionPlanner.planTick(
                        negotiatedPixelFormat: negotiatedPixelRaw > 0 ? StreamPixelFormat(rawValue: negotiatedPixelRaw) : nil,
                        activeCapturePixelFormat: channel.activeCapturePixelFormat,
                        requestedDynamicRange: channel.requestedDynamicRangeMode,
                        isReconfiguring: isReconfiguring,
                        runtimeMain10FallbackLatched: channel.runtimeMain10FallbackLatched || useHostP010Fallback,
                        colorProfileReceived: channel.lastColorProfileRevision > 0
                    )
                    if tickPixelAction == .requestLinkDowngradeToNv12 {
                        _ = withBridge { bridge in
                            dm_bridge_request_pixel_format_for_link(
                                bridge,
                                channel.linkID,
                                StreamPixelFormat.nv12.rawValue
                            )
                        }
                    }
                    if sizeChanged || rateChanged || tickPixelAction == .restartCapture {
                        Task { @MainActor in
                            await self.restartCapture(for: channel)
                        }
                    }
                }
            }
            updateLiveMetrics(for: channel)
        }
        if windowSnapbackEnabled && serviceRunning && !powerPolicy.isCaptureSuspended {
            let now = ProcessInfo.processInfo.systemUptime
            if now - lastSnapbackSampleUptime >= 4.0 {
                lastSnapbackSampleUptime = now
                for channel in channels.values where channel.workMode == 1 && !channel.removedFromBridge && !channel.deviceID.isEmpty {
                    if let session = channel.displaySession, session.info.createdByUs {
                        windowSnapback.capturePeriodicSnapshot(deviceId: channel.deviceID, displayID: session.info.displayID)
                    }
                }
            }
        }
        syncAudioCapture()
        syncPowerKeepAlive()
        syncWindow()
        reportProgress()
    }

    func updateLiveMetrics(for channel: DeviceChannel) {
        let now = ProcessInfo.processInfo.systemUptime
        let snap = channel.lastBridgeLinkSnapshot
        let streamKey = perfStreamKey(for: channel.linkID, snap: snap)
        let encoded = channel.capture?.encodedFrameCount ?? 0
        if !channel.lastMetricStreamKey.isEmpty && channel.lastMetricStreamKey != streamKey {
            channel.liveFps = 0
            channel.liveBitrateMbps = 0.0
            channel.lastMetricTime = now
            channel.lastMetricFrames = encoded
            channel.lastMetricTxBytes = channel.txBytes
            channel.lastMetricStreamKey = streamKey
            return
        }
        channel.lastMetricStreamKey = streamKey
        let dt = now - channel.lastMetricTime
        guard dt >= 0.45 else { return }
        if channel.capture != nil && encoded >= channel.lastMetricFrames {
            channel.liveFps = Int((Double(encoded - channel.lastMetricFrames) / dt).rounded())
        } else {
            channel.liveFps = 0
        }
        if channel.txBytes >= channel.lastMetricTxBytes {
            channel.liveBitrateMbps = Double(channel.txBytes - channel.lastMetricTxBytes) * 8.0 / (dt * 1_000_000.0)
        } else {
            channel.liveBitrateMbps = 0.0
        }
        channel.lastMetricTime = now
        channel.lastMetricFrames = encoded
        channel.lastMetricTxBytes = channel.txBytes
    }

    func reportProgress() {
        let now = Date()
        guard now.timeIntervalSince(lastReportTick) >= 2 else { return }
        lastReportTick = now
        for channel in allActiveChannelsSorted() {
            guard let capture = channel.capture else { continue }
            let encoded = capture.encodedFrameCount
            guard encoded != channel.lastReportedEncoded else {
                NSLog("DeskMate: [link %llu] capture stalled at %d encoded frames (received %d)",
                      channel.linkID, encoded, capture.receivedFrameCount)
                continue
            }
            channel.lastReportedEncoded = encoded
            let stats = capture.statsSnapshot()
            NSLog(
                "DeskMate: [link %llu] target=%.2fHz captured=%d idle=%d encoded=%d kf=%d encDrop=%d skip=%d fps=%d (win=%.1f) encMs=%.1f(sub=%.1f,max=%.1f) gapMs=%.1f/%.1f/%.1f bitrate=%.1fMbps",
                channel.linkID,
                stats.targetFrameRate,
                stats.receivedFrames,
                stats.idlePacedFrames,
                stats.encodedFrames,
                stats.keyframeCount,
                stats.encoderDroppedFrames,
                stats.skippedStatusFrames,
                channel.liveFps,
                stats.windowFps,
                stats.encodeAvgMs,
                stats.encodeSubmitAvgMs,
                stats.encodeMaxMs,
                stats.windowMinGapMs,
                stats.windowAvgGapMs,
                stats.windowMaxGapMs,
                channel.liveBitrateMbps
            )
        }
    }

    func scheduleInputDrain(linkID: UInt64) {
        inputDrainLock.lock()
        pendingInputDrainLinks.insert(linkID)
        if inputDrainScheduled {
            inputDrainLock.unlock()
            return
        }
        inputDrainScheduled = true
        inputDrainLock.unlock()
        DispatchQueue.main.async { [weak self] in
            guard let self else { return }
            self.inputDrainLock.lock()
            let linkIDs = self.pendingInputDrainLinks
            self.pendingInputDrainLinks.removeAll()
            self.inputDrainScheduled = false
            self.inputDrainLock.unlock()
            _ = self.withBridge { bridge in
                for id in linkIDs {
                    if let channel = self.channels[id] {
                        self.drainInput(bridge, for: channel)
                    }
                }
            }
        }
    }

    func targetBoundsForPen(channel: DeviceChannel, isDrawingTabletSurface: Bool) -> CGRect {
        resolvePenTargetBounds(
            workMode: channel.workMode,
            isDrawingTabletSurface: isDrawingTabletSurface,
            mirrorPhysicalBounds: {
                resolveMirrorPhysicalDisplay(for: channel).map { CGDisplayBounds($0.id) }
            },
            virtualDisplayBounds: channel.displaySession?.bounds(),
            mainDisplayBounds: CGDisplayBounds(CGMainDisplayID())
        )
    }

    func drainInput(_ bridge: OpaquePointer, for channel: DeviceChannel) {
        channel.inputEngine.isDrawingTabletMode = (channel.workMode == 4)
        let isLanSilenced = (dm_bridge_is_lan_silenced_for_link(bridge, channel.linkID) != 0) ||
            (channel.lastBridgeLinkSnapshot?.lanSilenced ?? false)
        if isLanSilenced {
            channel.inputWanted = false
            channel.inputEngine.reset(displayBounds: channel.displaySession?.bounds())
        }
        let canInject = !isLanSilenced && channel.inputWanted && channel.inputEnabled && allowInput && cachedInputPermission && !powerPolicy.isInputBlocked
        let shouldWakeDisplayOnInput = !canInject && channel.inputWanted && allowInput &&
            powerPolicy.displaysSleeping && !powerPolicy.systemSleeping
        var wokeDisplay = false
        var event = DMInputEvent()
        var textBuffer = [CChar](repeating: 0, count: 4096)
        var droppedCount: Int32 = 0
        while true {
            var isText: Int32 = 0
            var textLen: Int = 0
            var batchGen: UInt64 = 0
            let result = textBuffer.withUnsafeMutableBufferPointer { textPtr -> Int32 in
                guard let base = textPtr.baseAddress else { return 0 }
                return dm_bridge_take_ordered_input_or_text_for_link(
                    bridge, channel.linkID, &event, &isText, base, textPtr.count, &textLen, &batchGen
                )
            }
            if result <= 0 { break }
            if dm_bridge_is_lan_input_generation_valid(bridge, channel.linkID, batchGen) == 0 {
                channel.inputWanted = false
                channel.inputEngine.reset(displayBounds: channel.displaySession?.bounds())
                syncMomentumTimer()
                break
            }
            if canInject {
                if isText != 0 {
                    if textLen > 0 {
                        let data = textBuffer.withUnsafeBytes { raw -> Data in
                            guard let base = raw.baseAddress else { return Data() }
                            return Data(bytes: base, count: min(textLen, raw.count))
                        }
                        if let text = String(data: data, encoding: .utf8), !text.isEmpty {
                            channel.inputEngine.injectText(text)
                        }
                    }
                } else {
                    let dmEvent = DMInputEventValue(event)
                    let bounds: CGRect
                    if dmEvent.kind == .mouse {
                        if dmEvent.isMousePrimaryScreen || channel.displaySession == nil {
                            bounds = CGDisplayBounds(CGMainDisplayID())
                        } else if channel.workMode == 4 || channel.workMode == 3 {
                            bounds = targetBoundsForPen(channel: channel, isDrawingTabletSurface: channel.workMode == 4)
                        } else {
                            bounds = channel.displaySession?.bounds() ?? CGDisplayBounds(CGMainDisplayID())
                        }
                    } else if channel.workMode == 4 || channel.workMode == 3 {
                        bounds = targetBoundsForPen(channel: channel, isDrawingTabletSurface: channel.workMode == 4)
                    } else {
                        bounds = channel.displaySession?.bounds() ?? CGDisplayBounds(CGMainDisplayID())
                    }
                    if !channel.loggedFirstInputBatch {
                        channel.loggedFirstInputBatch = true
                        NSLog("DeskMate: [link %llu] injecting ordered input mode=%@ bounds=(%.0f,%.0f %.0fx%.0f)",
                              channel.linkID, touchInputMode.rawValue,
                              bounds.origin.x, bounds.origin.y, bounds.width, bounds.height)
                    }
                    _ = channel.inputEngine.process(dmEvent, displayBounds: bounds)
                    channel.capture?.notifyActivity()
                    syncMomentumTimer()
                }
            } else {
                droppedCount += 1
                if shouldWakeDisplayOnInput && !wokeDisplay {
                    wokeDisplay = true
                    powerKeepAlive.declareUserActivityToWakeDisplay()
                }
            }
        }
        if droppedCount > 0 && !shouldWakeDisplayOnInput {
            let now = ProcessInfo.processInfo.systemUptime
            if (now - channel.lastBlockedInputLogTime) >= 2.0 {
                channel.lastBlockedInputLogTime = now
                NSLog("DeskMate: [link %llu] dropped %d ordered input/text events (inputWanted=%d allowInput=%d ax=%d postEvent=%d hasDisplay=%d)",
                      channel.linkID, droppedCount, channel.inputWanted ? 1 : 0, allowInput ? 1 : 0,
                      cachedAXPermission ? 1 : 0, cachedPostEventPermission ? 1 : 0,
                      channel.displaySession != nil ? 1 : 0)
            }
        }

        var penBuffer = [DMPenInputEvent](repeating: DMPenInputEvent(), count: 64)
        while true {
            var batchGen: UInt64 = 0
            let penCount = penBuffer.withUnsafeMutableBufferPointer { pointer -> Int32 in
                guard let base = pointer.baseAddress else { return 0 }
                return dm_bridge_take_pen_input_with_gen_for_link(
                    bridge, channel.linkID, base, Int32(pointer.count), &batchGen
                )
            }
            if penCount <= 0 { break }
            if dm_bridge_is_lan_input_generation_valid(bridge, channel.linkID, batchGen) == 0 {
                channel.inputWanted = false
                channel.inputEngine.reset(displayBounds: channel.displaySession?.bounds())
                break
            }
            if canInject {
                var abortedForTakeover = false
                for index in 0..<Int(penCount) {
                    if dm_bridge_is_lan_input_generation_valid(bridge, channel.linkID, batchGen) == 0 {
                        channel.inputWanted = false
                        channel.inputEngine.reset(displayBounds: channel.displaySession?.bounds())
                        abortedForTakeover = true
                        break
                    }
                    let event = DMPenInputEventValue(penBuffer[index])
                    let bounds = targetBoundsForPen(channel: channel, isDrawingTabletSurface: event.isDrawingTabletSurface)
                    _ = channel.inputEngine.processPen(event, displayBounds: bounds)
                }
                if abortedForTakeover { break }
            } else if shouldWakeDisplayOnInput && !wokeDisplay {
                wokeDisplay = true
                powerKeepAlive.declareUserActivityToWakeDisplay()
            }
            if penCount < Int32(penBuffer.count) { break }
        }
    }

    func perfStreamKey(for linkID: UInt64, snap: BridgeLinkSnapshot?) -> String {
        let isLan = (snap?.isLan ?? false) ? "lan" : "usb"
        return "\(linkID):\(snap?.sessionGeneration ?? 0):\(snap?.lanDiagVideoStreamId ?? 0):" +
            "\(snap?.lanDiagKeyEpoch ?? 0):\(isLan)"
    }
}
