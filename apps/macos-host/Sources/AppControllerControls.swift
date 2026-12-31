import AppKit
import CoreGraphics
import Foundation

extension AppController {
    func activeTargetLinkID() -> UInt64? {
        if let selectedLinkID, channels[selectedLinkID] != nil {
            return selectedLinkID
        }
        return channels.keys.sorted().first
    }

    func selectLink(_ linkID: UInt64) {
        guard channels[linkID] != nil else { return }
        selectedLinkID = linkID
        syncWindow()
    }

    func setVideo(_ enabled: Bool) {
        videoEnabled = enabled
        if enabled {
            for channel in allActiveChannelsSorted() where channel.captureWanted && channel.videoEnabled {
                Task { await self.startCaptureIfNeeded(for: channel) }
            }
        } else {
            for channel in allActiveChannelsSorted() {
                stopCapture(for: channel, destroyAutoDisplay: false)
            }
        }
        syncWindow()
    }

    /// Independent per-device video toggle; never mutates global `videoEnabled`.
    func setLinkVideoEnabled(_ linkID: UInt64, _ enabled: Bool) {
        guard let channel = channels[linkID] else { return }
        channel.videoEnabled = enabled
        if enabled {
            if videoEnabled && channel.captureWanted {
                Task { await self.startCaptureIfNeeded(for: channel) }
            }
        } else {
            stopCapture(for: channel, destroyAutoDisplay: false)
        }
        applyPerformanceAndPriorityAllocations()
        syncWindow()
    }

    /// Independent per-device input/touch toggle; never mutates global `allowInput`.
    func setLinkInputEnabled(_ linkID: UInt64, _ enabled: Bool) {
        guard let channel = channels[linkID] else { return }
        channel.inputEnabled = enabled
        if !enabled {
            channel.inputEngine.reset(displayBounds: channel.displaySession?.bounds())
            syncMomentumTimer()
        }
        syncWindow()
    }

    /// Manually switches the active transport for a dual-link device ("usb_aoa" | "usb_ip" | "lan" | "auto").
    func switchLinkTransport(_ linkID: UInt64, to targetKind: String) {
        guard bridgeHandle?.isValid == true else { return }
        let rc = withBridge { bridge in
            targetKind.withCString { cStr in
                dm_bridge_switch_link_transport(bridge, linkID, cStr)
            }
        } ?? -1
        if rc == 0 {
            refreshSnapshotFromBridge()
            if let switched = channels[linkID]?.lastBridgeLinkSnapshot?.availableTransports?.first(where: { $0.active }) {
                selectedLinkID = switched.linkId
            }
            let label: String
            switch targetKind {
            case "usb_ip", "usb_net": label = "USB 共享网络"
            case "lan", "wifi": label = "局域网"
            case "auto": label = "自动优先级"
            default: label = "USB 有线"
            }
            showClipboardToast("已切换连接方式为「\(label)」", isWarning: false)
        } else if rc == -2 {
            showClipboardToast("目标连接方式当前不可用", isWarning: true)
        }
        syncWindow()
    }

    func setInput(_ enabled: Bool) {
        allowInput = enabled
        UserDefaults.standard.set(enabled, forKey: Self.inputPreference)
        if !enabled {
            for channel in allActiveChannelsSorted() {
                channel.inputEngine.reset(displayBounds: channel.displaySession?.bounds())
            }
        } else if !cachedInputPermission {
            openPermission(screen: false)
        }
        syncWindow()
    }

    func setClipboardSyncEnabled(_ enabled: Bool) {
        clipboardSyncEnabled = enabled
        UserDefaults.standard.set(enabled, forKey: Self.clipboardSyncPreference)
        syncClipboardSyncCoordinator()
        syncWindow()
    }

    func syncClipboardSyncCoordinator() {
        let hasEligibleLink = serviceRunning && !options.dryRun && !powerPolicy.isClipboardBlocked &&
            (bridgeHandle?.isValid == true) && clipboardSyncEnabled &&
            channels.values.contains(where: {
                $0.bridgeState == "streaming" && !$0.removedFromBridge && $0.clipboardSyncNegotiated
            })
        ClipboardSyncCoordinator.shared.updateMonitoring(
            enabled: clipboardSyncEnabled,
            hasEligibleLink: hasEligibleLink,
            bridgeHandle: bridgeHandle
        )
    }

    func handleRemoteClipboardText(_ text: String) {
        guard serviceRunning, !options.dryRun, clipboardSyncEnabled, !powerPolicy.isClipboardBlocked else { return }
        ClipboardSyncCoordinator.shared.writeRemoteTextToPasteboard(text, notifyToast: true)
    }

    func showClipboardToast(_ message: String, isWarning: Bool) {
        clipboardToastDismissWorkItem?.cancel()
        clipboardToastDismissWorkItem = nil
        windowModel.clipboardToastIsWarning = isWarning
        windowModel.clipboardToastMessage = message
        let work = DispatchWorkItem { [weak self] in
            guard let self else { return }
            self.clipboardToastDismissWorkItem = nil
            self.windowModel.clipboardToastMessage = nil
        }
        clipboardToastDismissWorkItem = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.5, execute: work)
    }

    func setAudioDeviceEnabled(_ deviceID: String, _ enabled: Bool) {
        guard !deviceID.isEmpty else { return }
        if enabled {
            audioTargetDeviceIDs.insert(deviceID)
        } else {
            audioTargetDeviceIDs.remove(deviceID)
        }
        UserDefaults.standard.set(Array(audioTargetDeviceIDs).sorted(), forKey: Self.audioTargetsPreference)
        audioError = nil
        audioRetryAfterUptime = 0
        syncAudioCapture()
        syncWindow()
    }

    func setAudioMuteHost(_ muted: Bool) {
        audioMuteHost = muted
        UserDefaults.standard.set(muted, forKey: Self.audioMuteHostPreference)
        audioError = nil
        audioRetryAfterUptime = 0
        syncAudioCapture()
        syncWindow()
    }

    func setAutoSwitchDefaultInputForVirtualMic(_ enabled: Bool) {
        autoSwitchDefaultInputForVirtualMic = enabled
        UserDefaults.standard.set(enabled, forKey: Self.autoSwitchDefaultInputPreference)
        syncDefaultInputForVirtualMic()
        syncWindow()
    }

    func syncDefaultInputForVirtualMic() {
        let anyMicActive = serviceRunning && !options.dryRun && channels.values.contains {
            $0.micEnabled && !$0.removedFromBridge
        }
        // Fast-path: avoid querying CoreAudio HAL when already in steady state.
        if !anyMicActive && !defaultInputAutoSwitchGuard.switchedToVirtualMic {
            return
        }
        if anyMicActive && autoSwitchDefaultInputForVirtualMic && defaultInputAutoSwitchGuard.switchedToVirtualMic {
            return
        }
        let currentID = VirtualMicManager.currentDefaultInputDeviceID() ?? 0
        let virtualMicID = VirtualMicManager.findDeskMateVirtualMicDeviceID()
        guard let targetID = defaultInputAutoSwitchGuard.sync(
            virtualMicActive: anyMicActive,
            autoSwitchEnabled: autoSwitchDefaultInputForVirtualMic,
            currentDefaultInputID: currentID,
            virtualMicDeviceID: virtualMicID
        ) else {
            return
        }
        _ = VirtualMicManager.setDefaultInputDevice(targetID)
    }

    func forceRestoreDefaultInputForVirtualMic() {
        guard defaultInputAutoSwitchGuard.switchedToVirtualMic else { return }
        let currentID = VirtualMicManager.currentDefaultInputDeviceID() ?? 0
        let virtualMicID = VirtualMicManager.findDeskMateVirtualMicDeviceID()
        guard let restoreID = defaultInputAutoSwitchGuard.forceRestoreIfSwitched(
            currentDefaultInputID: currentID,
            virtualMicDeviceID: virtualMicID
        ) else {
            return
        }
        _ = VirtualMicManager.setDefaultInputDevice(restoreID)
    }

    func toggleLinkMic(_ linkID: UInt64) {
        guard let channel = channels[linkID], bridgeHandle?.isValid == true else { return }
        if channel.micEnabled {
            let status = withBridge { dm_bridge_send_mic_control_for_link($0, linkID, 2, 0, 48000, 1) } ?? -1 // Stop
            var micEnabledRaw: Int32 = 0
            var micMutedRaw: Int32 = 0
            var micDeniedRaw: Int32 = 0
            var micRmsRaw: Float = 0.0
            let synced = withBridge {
                dm_bridge_link_mic_state($0, linkID, &micEnabledRaw, &micMutedRaw, &micDeniedRaw, &micRmsRaw)
            } ?? 0
            if synced != 0 {
                channel.micEnabled = micEnabledRaw != 0
                channel.micMuted = micMutedRaw != 0
                channel.micPermissionDenied = micDeniedRaw != 0
                channel.micRmsLevel = micRmsRaw
            } else {
                clearMicUiState(channel)
            }
            if status == 1 {
                appendDiagnosticLog("Stop mic deferred for link \(linkID); local capture silenced and Stop will flush on Streaming", source: "mic")
                showClipboardToast("已停止本地麦克风采集，将在恢复传输后补发停止指令", isWarning: true)
            } else if status != 0 {
                appendDiagnosticLog("Stop mic failed to send for link \(linkID) (status=\(status)); local capture silenced", source: "mic")
                showClipboardToast("已停止本地麦克风采集（停止指令未能送达设备）", isWarning: true)
            }
            syncDefaultInputForVirtualMic()
            syncWindow()
            return
        }
        if !VirtualMicManager.isDriverInstalled() || !FileManager.default.fileExists(atPath: VirtualMicManager.shmPath) {
            promptInstallVirtualMicDriver(autoEnableLinkID: linkID)
            return
        }
        // Clear any previously active mic channel's UI state immediately;
        // dm_bridge_send_mic_control_for_link(Start) sends Stop to the old link
        // and zeroes the HAL shared ring before activating linkID.
        for other in channels.values where other.linkID != linkID {
            if other.micEnabled || other.micMuted || other.micRmsLevel > 0.0 {
                clearMicUiState(other)
            }
        }
        let status = withBridge { dm_bridge_send_mic_control_for_link($0, linkID, 1, 0, 48000, 1) } ?? -1 // Start
        if status == 0 {
            channel.micEnabled = true
            channel.micMuted = false
            channel.micPermissionDenied = false
            showClipboardToast("已开启「桌伴副屏麦克风 (DeskMate Mic)」", isWarning: false)
        } else if status == -2 {
            clearMicUiState(channel)
            let detail = withBridge { self.takeBridgeMicError($0) } ?? ""
            let msg = detail.isEmpty
                ? "虚拟麦克风共享内存权限或初始化异常，请重新安装或修复虚拟麦克风插件"
                : "虚拟麦克风共享内存异常（\(detail)），请重新安装或修复虚拟麦克风插件"
            virtualMicStatusMessage = msg
            showClipboardToast(msg, isWarning: true)
        } else {
            clearMicUiState(channel)
            showClipboardToast("当前设备暂不支持纯 USB 麦克风上行", isWarning: true)
        }
        syncDefaultInputForVirtualMic()
        syncWindow()
    }

    func takeBridgeMicError(_ bridge: OpaquePointer) -> String {
        var buf = [CChar](repeating: 0, count: 256)
        let n = dm_bridge_take_mic_error(bridge, &buf, buf.count)
        guard n > 0 else { return "" }
        return String(cString: buf)
    }

    func promptInstallVirtualMicDriver(autoEnableLinkID: UInt64?) {
        activeModalCount += 1
        let switchedToRegular = (NSApp.activationPolicy() != .regular)
        syncDockVisibility()
        if switchedToRegular {
            NSApp.activate(ignoringOtherApps: true)
        }
        defer {
            activeModalCount = max(0, activeModalCount - 1)
            syncDockVisibility()
        }
        let alert = NSAlert()
        alert.messageText = "安装「桌伴副屏麦克风」音频插件"
        alert.informativeText = "首次使用平板作为电脑麦克风时，需要将内置的开源音频插件 DeskMateVirtualMic.driver 安装到 /Library/Audio/Plug-Ins/HAL/ 并平滑重启系统音频服务（coreaudiod）。安装后可在「系统设置 → 声音 → 输入」或会议软件中选择「桌伴副屏麦克风 (DeskMate Mic)」。"
        alert.alertStyle = .informational
        alert.addButton(withTitle: "一键安装")
        alert.addButton(withTitle: "取消")
        let response = alert.runModal()
        if response == .alertFirstButtonReturn {
            installVirtualMicDriver(autoEnableLinkID: autoEnableLinkID)
        }
    }

    func installVirtualMicDriver(autoEnableLinkID: UInt64? = nil) {
        guard !virtualMicBusy else { return }
        virtualMicBusy = true
        virtualMicStatusMessage = "正在安装虚拟麦克风插件并刷新音频服务…"
        syncWindow()
        VirtualMicManager.installDriver { [weak self] result in
            guard let self else { return }
            self.virtualMicBusy = false
            switch result {
            case .success:
                _ = self.withBridge { dm_bridge_close_virtual_mic($0) }
                self.virtualMicStatusMessage = "已安装「桌伴副屏麦克风 (DeskMate Mic)」，可在系统声音输入或会议软件中选择。"
                self.showClipboardToast("虚拟麦克风插件已安装", isWarning: false)
                if let linkID = autoEnableLinkID, let channel = self.channels[linkID] {
                    for other in self.channels.values where other.linkID != linkID {
                        clearMicUiState(other)
                    }
                    let startStatus = self.withBridge { dm_bridge_send_mic_control_for_link($0, linkID, 1, 0, 48000, 1) } ?? -1
                    if startStatus == 0 {
                        channel.micEnabled = true
                        channel.micMuted = false
                        channel.micPermissionDenied = false
                    } else {
                        clearMicUiState(channel)
                        if startStatus == -2 {
                            let detail = self.withBridge { self.takeBridgeMicError($0) } ?? ""
                            let msg = detail.isEmpty
                                ? "虚拟麦克风共享内存初始化失败，请重新安装或修复虚拟麦克风插件"
                                : "虚拟麦克风共享内存异常（\(detail)），请重新安装或修复虚拟麦克风插件"
                            self.virtualMicStatusMessage = msg
                            self.showClipboardToast(msg, isWarning: true)
                        }
                    }
                    self.syncDefaultInputForVirtualMic()
                }
            case .failure(let error):
                self.virtualMicStatusMessage = error.localizedDescription
                self.showClipboardToast(error.localizedDescription, isWarning: true)
            }
            self.syncWindow()
        }
    }

    func uninstallVirtualMicDriver() {
        guard !virtualMicBusy else { return }
        forceRestoreDefaultInputForVirtualMic()
        _ = withBridge { bridge in
            for channel in channels.values where channel.micEnabled {
                _ = dm_bridge_send_mic_control_for_link(bridge, channel.linkID, 2, 0, 48000, 1)
                clearMicUiState(channel)
            }
            dm_bridge_close_virtual_mic(bridge)
        }
        virtualMicBusy = true
        virtualMicStatusMessage = "正在卸载虚拟麦克风插件…"
        syncWindow()
        VirtualMicManager.uninstallDriver { [weak self] result in
            guard let self else { return }
            self.virtualMicBusy = false
            switch result {
            case .success:
                self.virtualMicStatusMessage = "已卸载虚拟麦克风插件。"
                self.showClipboardToast("已卸载虚拟麦克风插件", isWarning: false)
            case .failure(let error):
                self.virtualMicStatusMessage = error.localizedDescription
                self.showClipboardToast(error.localizedDescription, isWarning: true)
            }
            self.syncWindow()
        }
    }

    func stopAudioCapture() {
        audioRoutingLock.lock()
        activeAudioLinkIDs.removeAll()
        audioRoutingLock.unlock()
        audioPipeline?.stop()
        audioPipeline = nil
    }

    func syncAudioCapture() {
        guard serviceRunning, !options.dryRun, let activeBridgeHandle = bridgeHandle, activeBridgeHandle.isValid else {
            stopAudioCapture()
            return
        }
        let targetLinks = channels.values
            .filter { $0.bridgeState == "streaming" && !$0.removedFromBridge && !$0.deviceID.isEmpty && audioTargetDeviceIDs.contains($0.deviceID) }
            .map(\.linkID)
            .sorted()
        let needsSpectrum = TouchBarCoordinator.shared.wantsAudioSpectrum
        audioRoutingLock.lock()
        activeAudioLinkIDs = targetLinks
        audioRoutingLock.unlock()

        guard !targetLinks.isEmpty || needsSpectrum else {
            stopAudioCapture()
            return
        }

        let now = ProcessInfo.processInfo.systemUptime
        if audioPipeline == nil && now < audioRetryAfterUptime {
            return
        }

        if audioPipeline == nil {
            audioPipeline = AudioCapturePipeline(
                onPacket: { [weak self, weak activeBridgeHandle] pcm, sampleRate, channels, ptsUs in
                    guard let self, let handle = activeBridgeHandle ?? self.bridgeHandle else { return }
                    // 1. Critical path: submit 5 ms PCM to active device links immediately,
                    //    before any Touch Bar locks or FFT spectrum processing.
                    handle.withBridge { bridge in
                        self.audioRoutingLock.lock()
                        let links = self.activeAudioLinkIDs
                        self.audioRoutingLock.unlock()
                        guard !links.isEmpty, let base = pcm.baseAddress else { return }
                        for linkID in links {
                            _ = dm_bridge_submit_audio_for_link(bridge, linkID, base, pcm.count, sampleRate, channels, ptsUs)
                        }
                    }
                    // 2. Non-critical path: latest-only async spectrum dispatch on utility queue.
                    TouchBarCoordinator.shared.enqueueAudioPCM(
                        pcm,
                        sampleRate: sampleRate,
                        channels: channels,
                        bridgeHandle: handle
                    )
                },
                onError: { [weak self] message in
                    DispatchQueue.main.async {
                        guard let self else { return }
                        // Only surface audio error banner when user explicitly enabled tablet audio forwarding;
                        // Touch Bar spectrum gracefully falls back without nagging.
                        if !self.activeAudioLinkIDs.isEmpty {
                            self.audioError = message
                        }
                        self.syncWindow()
                    }
                }
            )
        }
        let shouldMuteLocal = !targetLinks.isEmpty && audioMuteHost
        if let pipeline = audioPipeline, !pipeline.isRunning || pipeline.isMutingLocalSpeakers != shouldMuteLocal {
            pipeline.start(muteLocalSpeakers: shouldMuteLocal)
            if !pipeline.isRunning {
                audioPipeline = nil
                audioRetryAfterUptime = now + 15.0
            } else {
                audioRetryAfterUptime = 0
            }
        }
    }

    func setTouchInputMode(_ mode: TouchInputMode) {
        touchInputMode = mode
        UserDefaults.standard.set(mode.rawValue, forKey: Self.touchModePreference)
        InputInjector.mode = mode
        for channel in allActiveChannelsSorted() {
            channel.inputEngine.mode = mode
        }
        touchCapability = InputInjector.capabilityStatus()
        syncWindow()
    }

    func setMultiFingerGestureMode(_ mode: MultiFingerGestureMode) {
        multiFingerGestureMode = mode
        mode.save()
        InputInjector.multiFingerGestureMode = mode
        for channel in allActiveChannelsSorted() {
            channel.inputEngine.multiFingerGestureMode = mode
        }
        syncWindow()
    }

    func setPointerSpeedGain(_ gain: Double) {
        let clamped = gain.isFinite ? max(0.5, min(2.0, (gain * 20.0).rounded() / 20.0)) : 1.0
        guard abs(pointerSpeedGain - clamped) > 0.001 else { return }
        pointerSpeedGain = clamped
        UserDefaults.standard.set(clamped, forKey: Self.pointerSpeedGainPreference)
        InputInjector.hostPointerSpeedGain = clamped
        for channel in allActiveChannelsSorted() {
            channel.inputEngine.hostPointerSpeedGain = clamped
        }
        syncWindow()
    }

    func togglePerformanceMonitor() {
        performanceMonitorController?.toggle()
        syncWindow()
    }

    func currentPerformanceSample() -> (PerformanceSample, String) {
        let payload = currentPerformanceSamplePayload(preferredLinkID: nil)
        return (payload.sample, payload.deviceName)
    }

    func currentPerformanceSamplePayload(preferredLinkID: UInt64?) -> PerformanceMonitorSamplePayload {
        let sorted = channels.values.sorted { $0.linkID < $1.linkID }
        // Prioritize non-silenced actively streaming channels so switching transports never stalls on a 0-FPS idle link.
        let activeStreaming = sorted.filter { ch in
            let silenced = ch.lastBridgeLinkSnapshot?.lanSilenced ?? false
            return !silenced && (ch.liveFps > 0 || ch.capture != nil || ch.bridgeState == "streaming")
        }
        let nonSilenced = sorted.filter { !($0.lastBridgeLinkSnapshot?.lanSilenced ?? false) }
        let orderedCandidates = !activeStreaming.isEmpty ? activeStreaming : (!nonSilenced.isEmpty ? nonSilenced : sorted)
        let availableDevices: [(linkID: UInt64, name: String)] = orderedCandidates.map { channel in
            (linkID: channel.linkID, name: channel.deviceName.isEmpty ? "桌伴副屏设备 #\(channel.linkID)" : channel.deviceName)
        }
        let availableIDs = orderedCandidates.map(\.linkID)
        let resolvedID = PerformanceMonitorMetrics.resolveTargetLinkID(
            availableLinkIDs: availableIDs,
            preferredLinkID: preferredLinkID,
            fallbackLinkID: selectedLinkID
        )
        let target = resolvedID.flatMap { channels[$0] } ?? orderedCandidates.first ?? dryRunChannel
        let nowUptime = ProcessInfo.processInfo.systemUptime
        guard let target else {
            return PerformanceMonitorSamplePayload(
                sample: PerformanceSample(
                    timestamp: nowUptime,
                    fps: 0,
                    rttMs: 0,
                    bitrateMbps: 0,
                    lossPercent: 0,
                    fecRecovered: 0,
                    transportLabel: "离线",
                    connected: false
                ),
                deviceName: "未连接设备",
                activeLinkID: nil,
                availableDevices: []
            )
        }
        let snap = target.lastBridgeLinkSnapshot
        let isLan = snap?.isLan ?? false
        let transport = isLan ? (snap?.transport ?? "LAN TCP") : "USB"
        let rttMs = isLan ? (Double(snap?.lanRttUs ?? 0) / 1000.0) : 0.0
        let lossPct = isLan ? (Double(snap?.lanLossPpm ?? 0) / 10000.0) : 0.0
        let fecRec = UInt64(snap?.lanFecRecovered ?? 0)
        let targetBitrateKbps = isLan ? (snap?.lanTargetBitrateKbps ?? 0) : 0
        let fallbackReason = isLan ? (snap?.lanActiveFallbackReason ?? "none") : "none"
        let connected = (target.bridgeState != "idle" && target.bridgeState != "stopped") || (target.capture != nil)
        let streaming = (target.bridgeState == "streaming") || (target.capture != nil)
        let capStats = target.capture?.statsSnapshot()
        let streamKey = "\(target.linkID):\(snap?.sessionGeneration ?? 0):\(snap?.lanDiagVideoStreamId ?? 0):\(snap?.lanDiagKeyEpoch ?? 0):\(isLan ? "lan" : "usb")"

        // Monotonic differential calculation for capture / encode / idle FPS
        updateChannelStageMetrics(
            for: target,
            snap: snap,
            capStats: capStats,
            nowUptime: nowUptime
        )

        let backlogDrops = snap?.framesDroppedBacklog ?? 0
        let backlogDropDelta: UInt64 = backlogDrops >= target.lastObservedBacklogDrops
            ? (backlogDrops - target.lastObservedBacklogDrops)
            : 0
        target.lastObservedBacklogDrops = backlogDrops
        let backpressureWaits = snap?.lanWriteBackpressureWaits ?? 0
        let backpressureDelta: UInt64 = backpressureWaits >= target.lastObservedBackpressureWaits
            ? (backpressureWaits - target.lastObservedBackpressureWaits)
            : 0
        target.lastObservedBackpressureWaits = backpressureWaits
        let idrRejectWindow = UInt64(snap?.idrRejectWindow ?? 0)
        let unrecoverableWindow = UInt64(snap?.lanUnrecoverableWindow ?? 0)

        let rawNegHz: Double = {
            if target.linkID > 0, let raw = withBridge({ dm_bridge_negotiated_refresh_hz_for_link($0, target.linkID) }) {
                let decoded = Self.decodeRefreshHz(raw)
                if decoded > 0.5 { return decoded }
            }
            if let capTarget = capStats?.targetFrameRate, capTarget > 0.5 {
                return capTarget
            }
            return target.activeCaptureFrameRate
        }()
        let targetRefreshHz = rawNegHz > 0.5 ? Int(rawNegHz.rounded()) : 0

        let specSummary: String = {
            let colorCfg = target.capture?.activeColorConfig ?? target.resolvedColorConfig
            let is10Bit = (target.activeCapturePixelFormat == .p010)
            let codecLabel: String
            let negUpper = target.negotiated.uppercased()
            if negUpper.contains("H264") || negUpper.contains("H.264") {
                codecLabel = "H.264"
            } else {
                codecLabel = is10Bit ? "HEVC 10-bit" : "HEVC"
            }
            let detailPart: String
            if target.negotiated != "none" && !target.negotiated.isEmpty {
                let parts = target.negotiated.split(separator: " ", maxSplits: 1)
                detailPart = parts.count > 1 ? String(parts[1]).uppercased() : target.negotiated.uppercased()
            } else if targetRefreshHz > 0 {
                detailPart = "\(targetRefreshHz)Hz"
            } else {
                detailPart = ""
            }
            let pixTag = colorCfg.effectiveDynamicRange == .hdr10Pq ? "HDR10" : (is10Bit ? "P010" : "NV12")
            var items = [codecLabel]
            if !codecLabel.contains("10-bit") || pixTag == "HDR10" {
                items.append(pixTag)
            }
            if !detailPart.isEmpty {
                items.append(detailPart)
            }
            return items.joined(separator: " · ")
        }()

        let idlePacingEnabled = (idleFrameRatePolicy != .off)
        let hasRecentIdleOutput = PerformanceSampleRingBuffer.hasRecentIdleOutput(
            lastEncodedOutputUptime: capStats?.lastEncodedOutputUptime ?? 0,
            lastIdleSubmittedUptime: capStats?.lastIdleSubmittedUptime ?? 0,
            nowUptime: nowUptime
        )
        let hasActiveAnomaly =
            (backlogDropDelta > 0) ||
            (backpressureDelta > 0) ||
            (idrRejectWindow > 0) ||
            (unrecoverableWindow > 0) ||
            ((snap?.pendingVideoBytes ?? 0) > 0) ||
            (lossPct > 2.5) ||
            (rttMs > 30.0)
        let isIdleStatic = PerformanceSampleRingBuffer.isNormalStaticZeroFps(
            streaming: streaming,
            hasEncodedAnyFrame: (capStats?.encodedFrames ?? 0) > 0,
            idlePacingEnabled: idlePacingEnabled,
            hasRecentIdleFrame: hasRecentIdleOutput,
            hasActiveAnomaly: hasActiveAnomaly
        )
        let anomalySummary = PerformanceMonitorMetrics.formatAnomalySummary(
            backlogDropDelta: backlogDropDelta,
            backpressureDelta: backpressureDelta,
            idrRejectWindow: idrRejectWindow,
            unrecoverableWindow: unrecoverableWindow,
            fallbackReason: fallbackReason,
            rttMs: rttMs,
            lossPercent: lossPct
        )
        let name = target.deviceName.isEmpty ? "桌伴副屏设备" : target.deviceName
        let sample = PerformanceSample(
            timestamp: nowUptime,
            fps: Double(target.liveFps),
            rttMs: rttMs,
            bitrateMbps: target.liveBitrateMbps,
            lossPercent: lossPct,
            fecRecovered: fecRec,
            transportLabel: transport,
            connected: connected,
            streamKey: streamKey,
            targetBitrateKbps: targetBitrateKbps,
            fallbackReason: fallbackReason,
            isIdleStatic: isIdleStatic,
            streaming: streaming,
            hasActiveAnomaly: hasActiveAnomaly,
            captureFps: target.lastPerfCaptureFps,
            encodeFps: target.lastPerfEncodeFps,
            encodeAvgMs: capStats?.encodeAvgMs ?? 0,
            idleFps: target.lastPerfIdleFps,
            targetRefreshHz: targetRefreshHz,
            specSummary: specSummary,
            backlogDropDelta: backlogDropDelta,
            backpressureDelta: backpressureDelta,
            idrRejectWindow: idrRejectWindow,
            unrecoverableWindow: unrecoverableWindow,
            anomalySummary: anomalySummary
        )
        return PerformanceMonitorSamplePayload(
            sample: sample,
            deviceName: name,
            activeLinkID: target.linkID > 0 ? target.linkID : nil,
            availableDevices: availableDevices
        )
    }

    func openTrackpadSettings() {
        if let url = URL(string: "x-apple.systempreferences:com.apple.Trackpad-Settings.extension") {
            NSWorkspace.shared.open(url)
        }
    }

    func setWindowSnapbackEnabled(_ enabled: Bool) {
        windowSnapbackEnabled = enabled
        UserDefaults.standard.set(enabled, forKey: Self.windowSnapbackPreference)
        if !enabled {
            windowSnapback.cancelAllPendingRestores()
        }
        syncWindow()
    }

    func setAutoVirtual(_ enabled: Bool) {
        guard !options.createDisplay, options.displayID == nil else { return }
        autoVirtualDisplay = enabled
        UserDefaults.standard.set(enabled, forKey: Self.autoVirtualPreference)
        _ = withBridge { dm_bridge_set_auto_match_resolution($0, (enabled && !options.sizeExplicit) ? 1 : 0) }

        let allChannels = allActiveChannelsSorted()
        for channel in allChannels {
            channel.cancelDestroyDisplayTask()
            channel.cancelCaptureRecoveryTask()
            channel.captureRetryCount = 0
            channel.liveFps = 0
        }

        let preview = manualPreviewSession
        manualPreviewSession = nil
        preview?.destroy()

        Task { @MainActor in
            var transitioned: [DeviceChannel] = []
            for channel in allChannels {
                await channel.waitForCaptureStartToFinish()
                channel.cancelDestroyDisplayTask()
                channel.cancelCaptureRecoveryTask()
                channel.captureStarting = true
                transitioned.append(channel)
            }
            defer {
                for channel in transitioned {
                    channel.captureStarting = false
                }
            }
            for channel in transitioned {
                if let pipeline = channel.capture {
                    channel.capture = nil
                    await pipeline.stop()
                }
            }
            var sessionsToDestroy: [DisplaySession] = []
            for channel in transitioned {
                if enabled {
                    if let existing = channel.displaySession, !existing.info.createdByUs {
                        channel.displaySession = nil
                        channel.manualDisplayID = nil
                    }
                } else {
                    if let existing = channel.displaySession, existing.info.createdByUs {
                        await self.captureWindowSnapbackBeforeDestroy(for: channel, session: existing)
                        channel.displaySession = nil
                        sessionsToDestroy.append(existing)
                    }
                }
            }
            if !sessionsToDestroy.isEmpty {
                await DisplayConfigCoordinator.shared.run {
                    for session in sessionsToDestroy {
                        session.destroy()
                    }
                }
            }
            if !enabled && transitioned.isEmpty {
                self.manualPreviewSession = try? self.attachManualDisplay(excluding: [])
            }
            for channel in transitioned {
                channel.captureStarting = false
            }
            transitioned.removeAll()
            for channel in allChannels where channel.captureWanted {
                await self.startCaptureIfNeeded(for: channel)
            }
            await self.rearrangeAllVirtualDisplays()
            self.syncWindow()
        }
    }

    func setDefaultPosition(_ position: DisplayPosition) {
        displayPosition = position
        UserDefaults.standard.set(position.rawValue, forKey: Self.positionPreference)
        if channels.isEmpty, let dryRunChannel {
            dryRunChannel.position = position
            Task { @MainActor in await self.rearrangeAllVirtualDisplays() }
        }
        syncWindow()
    }

    func setPosition(_ position: DisplayPosition, for linkID: UInt64?) {
        if let linkID, let channel = channels[linkID] {
            channel.position = position
            channel.savedPlacement = nil
            if !channel.deviceID.isEmpty {
                pairedStore.setPreferredPlacement(id: channel.deviceID, serial: channel.deviceSerial, placement: nil)
                pairedStore.setPreferredPosition(id: channel.deviceID, serial: channel.deviceSerial, position: position)
            }
            selectedLinkID = linkID
            Task { @MainActor in
                await self.rearrangeAllVirtualDisplays()
                self.syncWindow()
            }
            syncWindow()
            return
        }
        setDefaultPosition(position)
    }

    func setDevicePreferredPosition(id: String, position: DisplayPosition?) {
        pairedStore.setPreferredPlacement(id: id, placement: nil)
        pairedStore.setPreferredPosition(id: id, position: position)
        if let position {
            var moved = false
            for channel in channels.values where channel.deviceID == id {
                channel.position = position
                channel.savedPlacement = nil
                moved = true
            }
            if moved {
                Task { @MainActor in
                    await self.rearrangeAllVirtualDisplays()
                    self.syncWindow()
                }
            }
        }
        syncWindow()
    }

    func disconnectLink(_ linkID: UInt64) {
        _ = withBridge { dm_bridge_disconnect_link($0, linkID) }
    }

    func reconnectDevice(_ deviceID: String?) {
        refreshPermissions(force: true)
        fatalError = nil
        audioRetryAfterUptime = 0
        for channel in channels.values {
            channel.captureError = nil
            channel.cancelCaptureRecoveryTask()
            channel.captureRetryCount = 0
        }
        if !serviceRunning {
            setServiceRunning(true)
            return
        }
        let calledBridge = withBridge { bridge in
            withOptionalCString(deviceID) { cStr in
                dm_bridge_reconnect_device(bridge, cStr)
            }
        } != nil
        if !calledBridge && (!options.dryRun || dryRunChannel == nil) {
            prepare()
        }
        for channel in allActiveChannelsSorted() where channel.captureWanted {
            Task { await self.startCaptureIfNeeded(for: channel) }
        }
        syncWindow()
    }

    func openPermission(screen: Bool) {
        if screen {
            _ = CGRequestScreenCaptureAccess()
        } else {
            _ = CGRequestPostEventAccess()
            let promptKey = kAXTrustedCheckOptionPrompt.takeUnretainedValue() as String
            _ = AXIsProcessTrustedWithOptions([promptKey: true] as CFDictionary)
            accessibilityWatchDeadline = ProcessInfo.processInfo.systemUptime + 30.0
        }
        refreshPermissions(force: true)
        syncWindow()
        let privacy = screen ? "Privacy_ScreenCapture" : "Privacy_Accessibility"
        if let url = URL(string: "x-apple.systempreferences:com.apple.preference.security?\(privacy)") {
            NSWorkspace.shared.open(url)
        }
    }

    func requestAccessibilityPermission(resetStale: Bool) {
        allowInput = true
        UserDefaults.standard.set(true, forKey: Self.inputPreference)
        accessibilityWatchDeadline = ProcessInfo.processInfo.systemUptime + 30.0

        if resetStale {
            let bundleID = Bundle.main.bundleIdentifier ?? "dev.deskmate.host"
            DispatchQueue.global(qos: .userInitiated).async { [weak self] in
                let process = Process()
                process.executableURL = URL(fileURLWithPath: "/usr/bin/tccutil")
                process.arguments = ["reset", "Accessibility", bundleID]
                try? process.run()
                process.waitUntilExit()
                DispatchQueue.main.async { [weak self] in
                    self?.openPermission(screen: false)
                }
            }
            return
        }

        openPermission(screen: false)
    }

    func chooseSource(_ id: UInt32?) {
        guard let id, displayChoices().contains(where: { $0.id == id }) else { return }
        selectedSource = id
        UserDefaults.standard.set(Int(id), forKey: Self.displayPreference)
        if !autoVirtualDisplay {
            manualPreviewSession = try? attachManualDisplay(excluding: [])
        }
        syncWindow()
    }

    func retry() {
        reconnectDevice(nil)
    }

    func setLaunchAtLogin(_ enabled: Bool) {
        startupStatus = startupManager.setLaunchAtLogin(enabled)
        syncWindow()
    }

    func setAutoStartService(_ enabled: Bool) {
        autoStartService = enabled
        UserDefaults.standard.set(enabled, forKey: Self.autoStartPreference)
        syncWindow()
    }

    func setAutoConnectOnPlug(_ enabled: Bool) {
        autoConnectOnPlug = enabled
        UserDefaults.standard.set(enabled, forKey: Self.autoConnectOnPlugPreference)
        syncAutoConnectPolicyToBridge()
        syncWindow()
    }

    func setIdleFrameRatePolicy(_ policy: IdleFrameRatePolicy) {
        let normalized = policy.normalized
        guard idleFrameRatePolicy != normalized else { return }
        idleFrameRatePolicy = normalized
        normalized.save(to: .standard, key: Self.idleFrameRatePolicyPreference)
        for channel in allActiveChannelsSorted() {
            let hasOverride = !channel.deviceID.isEmpty && devicePresetOverrides[channel.deviceID] != nil
            if !hasOverride {
                channel.capture?.updateIdleFrameRatePolicy(normalized)
            }
        }
        syncWindow()
    }

    func updateChannelStageMetrics(
        for channel: DeviceChannel,
        snap: BridgeLinkSnapshot?,
        capStats: CaptureStatsSnapshot?,
        nowUptime: TimeInterval
    ) {
        let streamKey = perfStreamKey(for: channel.linkID, snap: snap)
        let receivedFrames = capStats?.receivedFrames ?? 0
        let encodedFrames = capStats?.encodedFrames ?? 0
        let idleFrames = capStats?.idlePacedFrames ?? 0
        let resetDelta = channel.lastPerfStreamKey != streamKey ||
            channel.lastPerfSampleUptime <= 0 ||
            receivedFrames < channel.lastPerfReceivedFrames ||
            encodedFrames < channel.lastPerfEncodedFrames ||
            idleFrames < channel.lastPerfIdleFrames
        if resetDelta {
            channel.lastPerfStreamKey = streamKey
            channel.lastPerfSampleUptime = nowUptime
            channel.lastPerfReceivedFrames = receivedFrames
            channel.lastPerfEncodedFrames = encodedFrames
            channel.lastPerfIdleFrames = idleFrames
            channel.lastPerfCaptureFps = 0
            channel.lastPerfEncodeFps = 0
            channel.lastPerfIdleFps = 0
        } else {
            let dt = nowUptime - channel.lastPerfSampleUptime
            if dt >= 0.45 {
                channel.lastPerfCaptureFps = PerformanceMonitorMetrics.rateDelta(
                    current: receivedFrames,
                    previous: channel.lastPerfReceivedFrames,
                    elapsedSeconds: dt
                )
                channel.lastPerfEncodeFps = PerformanceMonitorMetrics.rateDelta(
                    current: encodedFrames,
                    previous: channel.lastPerfEncodedFrames,
                    elapsedSeconds: dt
                )
                channel.lastPerfIdleFps = PerformanceMonitorMetrics.rateDelta(
                    current: idleFrames,
                    previous: channel.lastPerfIdleFrames,
                    elapsedSeconds: dt
                )
                channel.lastPerfSampleUptime = nowUptime
                channel.lastPerfReceivedFrames = receivedFrames
                channel.lastPerfEncodedFrames = encodedFrames
                channel.lastPerfIdleFrames = idleFrames
            }
        }
    }

    func effectivePerformancePreset(for deviceID: String) -> PerformancePreferencePreset {
        if !deviceID.isEmpty, let override = devicePresetOverrides[deviceID] {
            return override
        }
        return performancePreset
    }

    func priorityTier(for deviceID: String) -> DevicePriorityTier {
        if !deviceID.isEmpty, let tier = devicePriorityTiers[deviceID] {
            return tier
        }
        return .auto
    }

    private func resolveDeviceID(deviceID: String, linkID: UInt64?) -> String {
        if !deviceID.isEmpty { return deviceID }
        if let linkID, let ch = channels[linkID], !ch.deviceID.isEmpty {
            return ch.deviceID
        }
        return ""
    }

    private func persistPerformancePreferences() {
        UserDefaults.standard.set(performancePreset.rawValue, forKey: PerformancePreferencePreset.userDefaultsKey)
        let overridesRaw = Dictionary(uniqueKeysWithValues: devicePresetOverrides.map { ($0.key, $0.value.rawValue) })
        UserDefaults.standard.set(overridesRaw, forKey: PerformancePreferencePreset.deviceOverridesKey)
        let prioritiesRaw = Dictionary(uniqueKeysWithValues: devicePriorityTiers.map { ($0.key, $0.value.rawValue) })
        UserDefaults.standard.set(prioritiesRaw, forKey: DevicePriorityTier.userDefaultsKey)
    }

    func setGlobalPerformancePreset(_ preset: PerformancePreferencePreset) {
        performancePreset = preset
        if preset != .custom {
            idleFrameRatePolicy = preset.defaultIdlePolicy.normalized
            idleFrameRatePolicy.save(to: .standard, key: Self.idleFrameRatePolicyPreference)
        }
        persistPerformancePreferences()
        applyPerformanceAndPriorityAllocations()
        syncWindow()
    }

    func setDevicePerformancePreset(
        deviceID: String,
        linkID: UInt64?,
        preset: PerformancePreferencePreset?
    ) {
        let resolvedID = resolveDeviceID(deviceID: deviceID, linkID: linkID)
        guard !resolvedID.isEmpty else { return }
        if let preset {
            devicePresetOverrides[resolvedID] = preset
        } else {
            devicePresetOverrides.removeValue(forKey: resolvedID)
        }
        persistPerformancePreferences()
        applyPerformanceAndPriorityAllocations()
        syncWindow()
    }

    func setDevicePriorityTier(
        deviceID: String,
        linkID: UInt64?,
        tier: DevicePriorityTier
    ) {
        let resolvedID = resolveDeviceID(deviceID: deviceID, linkID: linkID)
        guard !resolvedID.isEmpty else { return }
        devicePriorityTiers[resolvedID] = tier
        persistPerformancePreferences()
        applyPerformanceAndPriorityAllocations()
        syncWindow()
    }

    /// Distributes the global encoder bitrate envelope across active video sessions
    /// using per-device priority tiers and performance presets. Non-video sessions
    /// (e.g. KeyboardTrackpad mode or video disabled) consume 0 video quota.
    func applyPerformanceAndPriorityAllocations() {
        let activeVideoChannels = channels.values
            .sorted { $0.linkID < $1.linkID }
            .filter { ch in
                let silenced = ch.lastBridgeLinkSnapshot?.lanSilenced ?? false
                return !ch.removedFromBridge && !silenced && ch.videoEnabled && ch.workMode != 2 && ch.workMode != 4
            }

        guard !activeVideoChannels.isEmpty else { return }

        let totalBudgetMbps = performancePreset.totalBitrateBudgetMbps
        let entries: [(channel: DeviceChannel, preset: PerformancePreferencePreset, tier: DevicePriorityTier, weight: Double, maxCapMbps: Double)] = activeVideoChannels.map { ch in
            let preset = effectivePerformancePreset(for: ch.deviceID)
            let tier = priorityTier(for: ch.deviceID)
            let weight = max(0.1, tier.bitrateWeight * preset.bitrateWeightMultiplier)
            let transportKind = ch.lastBridgeLinkSnapshot?.transportKind ?? ((ch.lastBridgeLinkSnapshot?.isLan ?? false) ? "lan" : "usb_aoa")
            let transportCapMbps: Double
            switch transportKind {
            case "usb_ip", "usb_net": transportCapMbps = 80.0
            case "lan", "wifi": transportCapMbps = 35.0
            default: transportCapMbps = 45.0
            }
            let presetOrClientCap = ch.maxBitrateMbps > 0 ? Double(ch.maxBitrateMbps) : (preset.defaultMaxBitrateMbps > 0 ? Double(preset.defaultMaxBitrateMbps) : transportCapMbps)
            return (ch, preset, tier, weight, min(transportCapMbps, presetOrClientCap))
        }

        let totalWeight = entries.reduce(0.0) { $0 + $1.weight }
        let minFloorMbps = min(5.0, totalBudgetMbps / Double(entries.count))

        for entry in entries {
            let ch = entry.channel
            let share = totalWeight > 0 ? (totalBudgetMbps * entry.weight / totalWeight) : (totalBudgetMbps / Double(entries.count))
            let clampedMbps = min(entry.maxCapMbps, max(minFloorMbps, share))
            let targetKbps = max(1000, Int((clampedMbps * 1000.0).rounded()))

            let desiredIdle = (entry.preset == .custom) ? idleFrameRatePolicy : entry.preset.defaultIdlePolicy.normalized
            ch.capture?.updateIdleFrameRatePolicy(desiredIdle)

            if ch.lastQualityRevision == 0 && ch.lastAppliedPresetQuality != entry.preset.defaultQualityPreset {
                ch.lastAppliedPresetQuality = entry.preset.defaultQualityPreset
                ch.qualityPreset = entry.preset.defaultQualityPreset
                ch.capture?.updateStreamQuality(
                    preset: entry.preset.defaultQualityPreset,
                    maxBitrateMbps: Int(clampedMbps.rounded())
                )
            }

            if abs(ch.lastAppliedAllocatedBitrateKbps - targetKbps) >= 250 {
                ch.lastAppliedAllocatedBitrateKbps = targetKbps
                ch.capture?.updateMultiDeviceBudget(kbps: targetKbps)
            }
        }
    }

    func setDeviceManualConnectOnly(id: String, manualOnly: Bool) {
        pairedStore.setManualConnectOnly(id: id, manualOnly: manualOnly)
        syncAutoConnectPolicyToBridge()
        syncWindow()
    }

    func connectPendingDevice(_ deviceID: String) {
        guard serviceRunning else { return }
        _ = withBridge { bridge in
            withOptionalCString(deviceID) { cStr in
                dm_bridge_connect_pending_device(bridge, cStr)
            }
        }
        syncWindow()
    }

    func syncAutoConnectPolicyToBridge() {
        _ = withBridge { bridge in
            dm_bridge_set_auto_connect_on_plug(bridge, autoConnectOnPlug ? 1 : 0)
            withCStringArray(pairedStore.manualConnectDeviceIDs()) { ids, count in
                dm_bridge_set_manual_connect_devices(bridge, ids, count)
            }
        }
    }

    func setServiceRunning(_ enabled: Bool) {
        guard !serviceTransitioning else { return }
        if enabled {
            guard !serviceRunning else { return }
            serviceRunning = true
            fatalError = nil
            prepare()
            syncBlockedDevicesToBridge()
            refreshPairedDevices()
            syncPowerKeepAlive()
            syncWindow()
        } else {
            guard serviceRunning else { return }
            serviceTransitioning = true
            serviceRunning = false
            lanDiscoveryPublisher.stop()
            syncPowerKeepAlive()
            stopAudioCapture()
            forceRestoreDefaultInputForVirtualMic()
            TouchBarCoordinator.shared.reset()
            ClipboardSyncCoordinator.shared.stop()
            var seen = Set<ObjectIdentifier>()
            let activeChannels = (allActiveChannelsSorted() + stoppingChannels).filter {
                seen.insert(ObjectIdentifier($0)).inserted
            }
            channels.removeAll()
            stoppingChannels.removeAll()
            selectedLinkID = nil
            dryRunChannel = nil
            manualPreviewSession?.destroy()
            manualPreviewSession = nil

            windowSnapback.cancelAllPendingRestores()
            let snapbackTargets: [(deviceId: String, displayID: CGDirectDisplayID)] = windowSnapbackEnabled
                ? activeChannels.compactMap { channel in
                    guard channel.workMode == 1, !channel.deviceID.isEmpty,
                          let session = channel.displaySession, session.info.createdByUs else { return nil }
                    return (deviceId: channel.deviceID, displayID: session.info.displayID)
                }
                : []
            var stopTasks: [Task<Void, Never>] = []
            var pipelinesToStop: [CapturePipeline] = []
            var createdSessions: [DisplaySession] = []
            for channel in activeChannels {
                channel.removedFromBridge = true
                channel.captureWanted = false
                channel.inputWanted = false
                channel.liveFps = 0
                channel.liveBitrateMbps = 0.0
                channel.inputEngine.reset(displayBounds: channel.displaySession?.bounds())
                channel.cancelDestroyDisplayTask()
                channel.cancelCaptureRecoveryTask()
                if let stopTask = channel.captureStopTask {
                    stopTasks.append(stopTask)
                }
                if let pipeline = channel.capture {
                    channel.capture = nil
                    pipelinesToStop.append(pipeline)
                }
                if let session = channel.displaySession {
                    if session.info.createdByUs {
                        createdSessions.append(session)
                    }
                    channel.displaySession = nil
                }
            }

            let handle = bridgeHandle
            bridgeHandle = nil
            lastRawSnapshot = "{\"activeLinkCount\":0,\"links\":[],\"state\":\"stopped\"}"
            latestSnapshot = nil
            syncWindow()

            let snapback = windowSnapback
            Task { @MainActor [weak self] in
                for target in snapbackTargets {
                    await snapback.captureFinalSnapshotAsync(deviceId: target.deviceId, displayID: target.displayID)
                }
                // Notify clients off the main thread before ScreenCaptureKit and display teardown can delay exit.
                if let handle {
                    await Task.detached(priority: .userInitiated) {
                        _ = handle.withBridge { dm_bridge_stop($0) }
                    }.value
                }
                for channel in activeChannels {
                    await channel.waitForCaptureStartToFinish()
                    if let pipeline = channel.capture {
                        channel.capture = nil
                        pipelinesToStop.append(pipeline)
                    }
                    if let session = channel.displaySession {
                        if session.info.createdByUs {
                            createdSessions.append(session)
                        }
                        channel.displaySession = nil
                    }
                    if let stopTask = channel.captureStopTask {
                        stopTasks.append(stopTask)
                    }
                }
                for task in stopTasks {
                    await task.value
                }
                for pipeline in pipelinesToStop {
                    await pipeline.stop()
                }
                if !createdSessions.isEmpty {
                    await DisplayConfigCoordinator.shared.run {
                        for session in createdSessions {
                            session.destroy()
                        }
                    }
                }
                if let handle {
                    await Task.detached(priority: .userInitiated) {
                        handle.invalidateAndDestroy()
                    }.value
                }
                guard let self else { return }
                self.serviceTransitioning = false
                self.syncWindow()
            }
        }
    }

    func syncBlockedDevicesToBridge() {
        _ = withBridge { bridge in
            withCStringArray(pairedStore.blockedDeviceIDs()) { ids, count in
                dm_bridge_set_blocked_devices(bridge, ids, count)
            }
        }
    }

    func syncDeviceAliasesToBridge() {
        _ = withBridge { bridge in
            let entries: [(String, String)] = pairedStore.devices.compactMap { item in
                let name = item.displayName.trimmingCharacters(in: .whitespacesAndNewlines)
                guard !item.id.isEmpty, !name.isEmpty else { return nil }
                return (item.id, name)
            }
            withCStringArrays(
                entries.map(\.0),
                entries.map(\.1)
            ) { ids, names, count in
                dm_bridge_set_device_aliases(bridge, ids, names, count)
            }
        }
    }

    func refreshPairedDevices() {
        if !Thread.isMainThread {
            DispatchQueue.main.async { [weak self] in
                self?.refreshPairedDevices()
            }
            return
        }
        guard !terminationPending, !isEmbeddedStopping else { return }
        if pairedDeviceScanInFlight {
            pairedDeviceScanPending = true
            return
        }
        pairedDeviceScanInFlight = true
        pairedDeviceScanPending = false
        let expectedBridge = bridgeHandle
        pairedDeviceScanQueue.async { [weak self] in
            let scanned: [ScannedUsbDevice]? = {
                guard let raw = dm_bridge_scan_devices(nil) else { return nil }
                defer { free(raw) }
                let jsonString = String(cString: raw)
                guard let data = jsonString.data(using: .utf8) else { return nil }
                return try? JSONDecoder().decode([ScannedUsbDevice].self, from: data)
            }()
            DispatchQueue.main.async { [weak self] in
                guard let self else { return }
                self.pairedDeviceScanInFlight = false
                let shouldRescan = self.pairedDeviceScanPending
                self.pairedDeviceScanPending = false
                guard !self.terminationPending, !self.isEmbeddedStopping else { return }
                // Ignore stale completion if the bridge instance was torn down or replaced mid-scan.
                if let expectedBridge, !expectedBridge.isValid || self.bridgeHandle !== expectedBridge {
                    if shouldRescan {
                        self.refreshPairedDevices()
                    }
                    return
                }
                if let scanned {
                    self.onlineDeviceIDs = Set(scanned.map(\.id))
                    for item in scanned {
                        self.pairedStore.recordSeenDevice(
                            id: item.id,
                            name: item.name,
                            manufacturer: item.manufacturer,
                            serial: item.serial,
                            markConnected: false
                        )
                    }
                    self.syncBlockedDevicesToBridge()
                    self.syncWindow()
                }
                if shouldRescan {
                    self.refreshPairedDevices()
                }
            }
        }
    }

    func setDeviceAllowed(id: String, allowed: Bool) {
        pairedStore.setAllowed(id: id, allowed: allowed)
        syncBlockedDevicesToBridge()
        syncWindow()
    }

    func renameDevice(id: String, name: String) {
        pairedStore.rename(id: id, customName: name)
        syncDeviceAliasesToBridge()
        refreshSnapshotFromBridge()
        syncWindow()
    }

    func removeDevice(id: String) {
        _ = withBridge { bridge in
            id.withCString { cStr in
                dm_bridge_disconnect_device(bridge, cStr)
            }
        }
        pairedStore.remove(id: id)
        syncBlockedDevicesToBridge()
        syncAutoConnectPolicyToBridge()
        syncWindow()
    }

    func copyDeviceID(_ id: String) {
        copyText(id)
    }

    func copyText(_ text: String) {
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text, forType: .string)
    }

    func setLanEnabled(_ enabled: Bool) {
        lanEnabled = enabled
        UserDefaults.standard.set(enabled, forKey: Self.lanEnabledPreference)
        let handled = withBridge { bridge in
            _ = dm_bridge_set_lan_enabled(bridge, enabled ? 1 : 0)
        } != nil
        if handled {
            refreshLanStatusFromBridge()
        } else {
            lanDiscoveryPublisher.stop()
            latestLanState.enabled = enabled
            latestLanState.running = false
        }
        syncWindow()
    }

    func selectLanIp(_ ip: String) {
        guard withBridge({ _ = dm_bridge_select_lan_ip($0, ip) }) != nil else { return }
        refreshLanStatusFromBridge()
        syncWindow()
    }

    func refreshLanPairing() {
        guard withBridge({ _ = dm_bridge_lan_refresh_pairing($0) }) != nil else { return }
        refreshLanStatusFromBridge()
        syncWindow()
    }

    @discardableResult
    func clearLanTrustedDevices() -> Bool {
        guard let status = withBridge({ dm_bridge_lan_clear_trusted_devices($0) }) else {
            showClipboardToast("清除局域网信任设备失败：桥接尚未就绪，请重试", isWarning: true)
            syncWindow()
            return false
        }
        refreshLanStatusFromBridge()
        if status == 0 {
            showClipboardToast("已清除全部局域网信任设备", isWarning: false)
            syncWindow()
            return true
        }
        showClipboardToast("当前会话已断开信任，但写入磁盘失败，重启后可能恢复，请重试", isWarning: true)
        syncWindow()
        return false
    }

    func applyUsbNetState(_ next: UsbNetHelperState) {
        var merged = next
        merged.busy = usbNetBusy
        let newIps = Set(merged.activeIps)
        let ipsChanged = (newIps != lastKnownUsbNetActiveIps)
        lastKnownUsbNetActiveIps = newIps
        usbNetState = merged
        if ipsChanged && withBridge({ dm_bridge_refresh_local_network($0) }) != nil {
            refreshLanStatusFromBridge()
        }
        syncWindow()
    }

    func pollUsbNetHelperStatus(force: Bool = false) {
        let now = ProcessInfo.processInfo.systemUptime
        let installed = UsbNetHelperManager.isHelperInstalled()
        if !installed {
            if usbNetState.installed || usbNetState.running || !usbNetState.activeInterfaces.isEmpty {
                var empty = UsbNetHelperState()
                empty.routingMode = usbNetState.routingMode
                empty.busy = usbNetBusy
                empty.statusMessage = usbNetBusy ? usbNetState.statusMessage : ""
                usbNetState = empty
                lastKnownUsbNetActiveIps.removeAll()
                syncWindow()
            }
            return
        }
        let interval: TimeInterval = force ? 0.0 : 1.0
        guard force || (now - lastUsbNetPollUptime) >= interval else { return }
        lastUsbNetPollUptime = now

        usbNetHelperClient.queryStatus { [weak self] result in
            guard let self else { return }
            switch result {
            case .success(let state):
                self.applyUsbNetState(state)
            case .failure(let error):
                var fallback = self.usbNetState
                fallback.installed = UsbNetHelperManager.isHelperInstalled()
                fallback.running = false
                fallback.busy = self.usbNetBusy
                fallback.lastError = fallback.installed ? error.localizedDescription : nil
                fallback.statusMessage = fallback.installed ? "后台服务未响应" : ""
                self.usbNetState = fallback
                self.syncWindow()
            }
        }
    }

    func installUsbNetHelper() {
        guard !usbNetBusy else { return }
        usbNetBusy = true
        usbNetState.busy = true
        usbNetState.statusMessage = "正在安装内置 USB 网络共享后台服务…"
        usbNetState.lastError = nil
        syncWindow()
        let desiredMode = usbNetState.routingMode
        UsbNetHelperManager.installHelper(initialRoutingMode: desiredMode) { [weak self] result in
            guard let self else { return }
            self.usbNetBusy = false
            self.usbNetState.busy = false
            switch result {
            case .success:
                self.usbNetState.installed = true
                self.usbNetState.statusMessage = "已启用内置 USB 网络共享后台服务"
                self.usbNetState.lastError = nil
                self.showClipboardToast("内置 USB 网络共享已启用", isWarning: false)
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.5) { [weak self] in
                    self?.pollUsbNetHelperStatus(force: true)
                }
            case .failure(let error):
                self.usbNetState.lastError = error.localizedDescription
                self.showClipboardToast(error.localizedDescription, isWarning: true)
            }
            self.syncWindow()
        }
    }

    func uninstallUsbNetHelper() {
        guard !usbNetBusy else { return }
        usbNetBusy = true
        usbNetState.busy = true
        usbNetState.statusMessage = "正在卸载内置 USB 网络共享后台服务…"
        usbNetState.lastError = nil
        syncWindow()
        UsbNetHelperManager.uninstallHelper { [weak self] result in
            guard let self else { return }
            self.usbNetBusy = false
            self.usbNetState.busy = false
            switch result {
            case .success:
                var reset = UsbNetHelperState()
                reset.statusMessage = "已卸载内置 USB 网络共享后台服务"
                self.usbNetState = reset
                self.lastKnownUsbNetActiveIps.removeAll()
                if self.withBridge({ dm_bridge_refresh_local_network($0) }) != nil {
                    self.refreshLanStatusFromBridge()
                }
                self.showClipboardToast("已卸载内置 USB 网络共享", isWarning: false)
            case .failure(let error):
                self.usbNetState.lastError = error.localizedDescription
                self.showClipboardToast(error.localizedDescription, isWarning: true)
            }
            self.syncWindow()
        }
    }

    func setUsbNetEnabled(_ enabled: Bool) {
        guard usbNetState.installed else {
            usbNetState.enabled = enabled
            syncWindow()
            return
        }
        usbNetState.enabled = enabled
        syncWindow()
        usbNetHelperClient.setConfig(enabled: enabled) { [weak self] result in
            guard let self else { return }
            self.handleUsbNetConfigResult(result)
        }
    }

    func setUsbNetRoutingMode(_ mode: UsbNetRoutingMode) {
        guard usbNetState.installed || UsbNetHelperManager.isHelperInstalled() else {
            usbNetState.routingMode = mode
            syncWindow()
            return
        }
        usbNetHelperClient.setConfig(routingMode: mode) { [weak self] result in
            guard let self else { return }
            self.handleUsbNetConfigResult(result, onSuccessMessage: "已切换为「\(mode.label)」模式")
        }
    }

    func retryUsbNetConfigPersistence() {
        guard usbNetState.installed || UsbNetHelperManager.isHelperInstalled() else { return }
        let enabled = usbNetState.enabled
        let mode = usbNetState.routingMode
        usbNetHelperClient.setConfig(enabled: enabled, routingMode: mode) { [weak self] result in
            guard let self else { return }
            self.handleUsbNetConfigResult(result, onSuccessMessage: "已重新保存 USB 网络共享配置")
        }
    }

    private func handleUsbNetConfigResult(
        _ result: Result<UsbNetHelperState, Error>,
        onSuccessMessage: String? = nil
    ) {
        switch result {
        case .success(let state):
            applyUsbNetState(state)
            if !state.configPersisted {
                let detail = state.configPersistError.isEmpty ? (state.lastError ?? "") : state.configPersistError
                let warning = Self.usbNetPersistFailureMessage(from: detail)
                if usbNetState.configPersistError.isEmpty && !detail.isEmpty {
                    usbNetState.configPersistError = detail
                }
                usbNetState.lastError = warning
                showClipboardToast(warning, isWarning: true)
                syncWindow()
                return
            }
            if let onSuccessMessage {
                showClipboardToast(onSuccessMessage, isWarning: false)
            }
        case .failure(let error):
            if case UsbNetHelperError.configPersistFailed(let message, let state) = error {
                applyUsbNetState(state)
                let warning = Self.usbNetPersistFailureMessage(from: message)
                if usbNetState.configPersistError.isEmpty && !message.isEmpty {
                    usbNetState.configPersistError = message
                }
                usbNetState.lastError = warning
                showClipboardToast(warning, isWarning: true)
                syncWindow()
                return
            }
            usbNetState.lastError = error.localizedDescription
            showClipboardToast(error.localizedDescription, isWarning: true)
            syncWindow()
        }
    }

    private static func usbNetPersistFailureMessage(from detail: String) -> String {
        if detail.contains("写入磁盘失败") {
            return detail
        }
        return detail.isEmpty
            ? "配置已在当前会话生效，但写入磁盘失败（重启后台服务后将恢复旧配置），请重试"
            : "配置已在当前会话生效，但写入磁盘失败（重启后台服务后将恢复旧配置）：\(detail)"
    }

    func reconnectUsbNetHelper() {
        guard usbNetState.installed else { return }
        usbNetHelperClient.reconnect { [weak self] result in
            guard let self else { return }
            self.handleUsbNetConfigResult(result, onSuccessMessage: "已触发 RNDIS 重新桥接")
        }
    }

    private func clearMicUiState(_ channel: DeviceChannel) {
        channel.micEnabled = false
        channel.micMuted = false
        channel.micRmsLevel = 0.0
    }

    private func withOptionalCString<T>(
        _ value: String?,
        _ body: (UnsafePointer<CChar>?) -> T
    ) -> T {
        guard let value, !value.isEmpty else { return body(nil) }
        return value.withCString { body($0) }
    }

    private func withCStringArrays<T>(
        _ first: [String],
        _ second: [String],
        _ body: (UnsafePointer<UnsafePointer<CChar>?>?, UnsafePointer<UnsafePointer<CChar>?>?, Int32) -> T
    ) -> T {
        precondition(first.count == second.count)
        if first.isEmpty {
            return body(nil, nil, 0)
        }
        let cFirst: [UnsafeMutablePointer<CChar>?] = first.map { strdup($0) }
        let cSecond: [UnsafeMutablePointer<CChar>?] = second.map { strdup($0) }
        defer {
            for ptr in cFirst { free(ptr) }
            for ptr in cSecond { free(ptr) }
        }
        let pFirst: [UnsafePointer<CChar>?] = cFirst.map { UnsafePointer($0) }
        let pSecond: [UnsafePointer<CChar>?] = cSecond.map { UnsafePointer($0) }
        return pFirst.withUnsafeBufferPointer { b1 in
            pSecond.withUnsafeBufferPointer { b2 in
                body(b1.baseAddress, b2.baseAddress, Int32(b1.count))
            }
        }
    }

    private func withCStringArray<T>(
        _ strings: [String],
        _ body: (UnsafePointer<UnsafePointer<CChar>?>?, Int32) -> T
    ) -> T {
        guard !strings.isEmpty else { return body(nil, 0) }
        let cStrings: [UnsafeMutablePointer<CChar>?] = strings.map { strdup($0) }
        defer {
            for ptr in cStrings { free(ptr) }
        }
        let ptrs: [UnsafePointer<CChar>?] = cStrings.map { UnsafePointer($0) }
        return ptrs.withUnsafeBufferPointer { buffer in
            body(buffer.baseAddress, Int32(buffer.count))
        }
    }
}
