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
            for channel in allActiveChannelsSorted() where channel.captureWanted {
                Task { await self.startCaptureIfNeeded(for: channel) }
            }
        } else {
            for channel in allActiveChannelsSorted() {
                stopCapture(for: channel, destroyAutoDisplay: false)
            }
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
            bridge != nil && clipboardSyncEnabled &&
            channels.values.contains(where: {
                $0.bridgeState == "streaming" && !$0.removedFromBridge && $0.clipboardSyncNegotiated
            })
        ClipboardSyncCoordinator.shared.updateMonitoring(
            enabled: clipboardSyncEnabled,
            hasEligibleLink: hasEligibleLink,
            bridge: bridge
        )
    }

    func handleRemoteClipboardText(_ text: String) {
        guard serviceRunning, !options.dryRun, clipboardSyncEnabled, !powerPolicy.isClipboardBlocked else { return }
        ClipboardSyncCoordinator.shared.writeRemoteTextToPasteboard(text, notifyToast: true)
    }

    func showClipboardToast(_ message: String, isWarning: Bool) {
        clipboardToastDismissWorkItem?.cancel()
        clipboardToastDismissWorkItem = nil
        // When the main window is closed or miniaturized, avoid stealing focus or flashing hidden UI.
        guard let window, window.isVisible, !window.isMiniaturized else {
            if windowModel.clipboardToastMessage != nil {
                windowModel.clipboardToastMessage = nil
            }
            return
        }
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

    func toggleLinkMic(_ linkID: UInt64) {
        guard let bridge, let channel = channels[linkID] else { return }
        if channel.micEnabled {
            _ = dm_bridge_send_mic_control_for_link(bridge, linkID, 2, 0, 48000, 1) // Stop
            channel.micEnabled = false
            channel.micMuted = false
            channel.micRmsLevel = 0.0
            syncWindow()
            return
        }
        if !VirtualMicManager.isDriverInstalled() {
            promptInstallVirtualMicDriver(autoEnableLinkID: linkID)
            return
        }
        // Clear any previously active mic channel's UI state immediately;
        // dm_bridge_send_mic_control_for_link(Start) sends Stop to the old link
        // and zeroes the HAL shared ring before activating linkID.
        for other in channels.values where other.linkID != linkID {
            if other.micEnabled || other.micMuted || other.micRmsLevel > 0.0 {
                other.micEnabled = false
                other.micMuted = false
                other.micRmsLevel = 0.0
            }
        }
        let status = dm_bridge_send_mic_control_for_link(bridge, linkID, 1, 0, 48000, 1) // Start
        if status == 0 {
            channel.micEnabled = true
            channel.micMuted = false
            channel.micPermissionDenied = false
            showClipboardToast("已开启「桌伴副屏麦克风 (DeskMate Mic)」", isWarning: false)
        } else if status == -2 {
            channel.micEnabled = false
            channel.micMuted = false
            channel.micRmsLevel = 0.0
            let detail = takeBridgeMicError(bridge)
            let msg = detail.isEmpty
                ? "虚拟麦克风共享内存权限或初始化异常，请重新安装或修复虚拟麦克风插件"
                : "虚拟麦克风共享内存异常（\(detail)），请重新安装或修复虚拟麦克风插件"
            virtualMicStatusMessage = msg
            showClipboardToast(msg, isWarning: true)
        } else {
            channel.micEnabled = false
            channel.micMuted = false
            channel.micRmsLevel = 0.0
            showClipboardToast("当前设备暂不支持纯 USB 麦克风上行", isWarning: true)
        }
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
                if let bridge = self.bridge {
                    dm_bridge_close_virtual_mic(bridge)
                }
                self.virtualMicStatusMessage = "已安装「桌伴副屏麦克风 (DeskMate Mic)」，可在系统声音输入或会议软件中选择。"
                self.showClipboardToast("虚拟麦克风插件已安装", isWarning: false)
                if let linkID = autoEnableLinkID, let bridge = self.bridge, let channel = self.channels[linkID] {
                    for other in self.channels.values where other.linkID != linkID {
                        other.micEnabled = false
                        other.micMuted = false
                        other.micRmsLevel = 0.0
                    }
                    let startStatus = dm_bridge_send_mic_control_for_link(bridge, linkID, 1, 0, 48000, 1)
                    if startStatus == 0 {
                        channel.micEnabled = true
                        channel.micMuted = false
                        channel.micPermissionDenied = false
                    } else {
                        channel.micEnabled = false
                        channel.micMuted = false
                        channel.micRmsLevel = 0.0
                        if startStatus == -2 {
                            let detail = self.takeBridgeMicError(bridge)
                            let msg = detail.isEmpty
                                ? "虚拟麦克风共享内存初始化失败，请重新安装或修复虚拟麦克风插件"
                                : "虚拟麦克风共享内存异常（\(detail)），请重新安装或修复虚拟麦克风插件"
                            self.virtualMicStatusMessage = msg
                            self.showClipboardToast(msg, isWarning: true)
                        }
                    }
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
        if let bridge {
            for channel in channels.values where channel.micEnabled {
                _ = dm_bridge_send_mic_control_for_link(bridge, channel.linkID, 2, 0, 48000, 1)
                channel.micEnabled = false
                channel.micMuted = false
                channel.micRmsLevel = 0.0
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
        guard serviceRunning, !options.dryRun, bridge != nil else {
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
                onPacket: { [weak self] pcm, sampleRate, channels, ptsUs in
                    guard let self, let bridge = self.bridge else { return }
                    TouchBarCoordinator.shared.ingestAudioPCM(
                        pcm,
                        sampleRate: sampleRate,
                        channels: channels,
                        bridge: bridge
                    )
                    self.audioRoutingLock.lock()
                    let links = self.activeAudioLinkIDs
                    self.audioRoutingLock.unlock()
                    guard !links.isEmpty else { return }
                    pcm.withUnsafeBytes { raw in
                        guard let base = raw.bindMemory(to: UInt8.self).baseAddress else { return }
                        for linkID in links {
                            _ = dm_bridge_submit_audio_for_link(bridge, linkID, base, pcm.count, sampleRate, channels, ptsUs)
                        }
                    }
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
        let clamped = max(0.5, min(2.0, (gain * 20.0).rounded() / 20.0))
        guard abs(pointerSpeedGain - clamped) > 0.001 else { return }
        pointerSpeedGain = clamped
        UserDefaults.standard.set(clamped, forKey: Self.pointerSpeedGainPreference)
        syncWindow()
    }

    func togglePerformanceMonitor() {
        performanceMonitorController?.toggle()
        syncWindow()
    }

    func currentPerformanceSample() -> (PerformanceSample, String) {
        let sorted = channels.values.sorted { $0.linkID < $1.linkID }
        let target = (selectedLinkID.flatMap { channels[$0] }) ?? sorted.first ?? dryRunChannel
        guard let target else {
            return (
                PerformanceSample(
                    timestamp: ProcessInfo.processInfo.systemUptime,
                    fps: 0,
                    rttMs: 0,
                    bitrateMbps: 0,
                    lossPercent: 0,
                    fecRecovered: 0,
                    transportLabel: "离线",
                    connected: false
                ),
                "未连接设备"
            )
        }
        let nowUptime = ProcessInfo.processInfo.systemUptime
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
        let currentIdlePaced = capStats?.idlePacedFrames ?? 0
        if currentIdlePaced > target.lastObservedIdlePacedFrames {
            target.lastObservedIdlePacedFrames = currentIdlePaced
            target.lastIdleAdvanceUptime = nowUptime
        } else if currentIdlePaced < target.lastObservedIdlePacedFrames {
            target.lastObservedIdlePacedFrames = currentIdlePaced
            target.lastIdleAdvanceUptime = 0
        }
        let backlogDrops = snap?.framesDroppedBacklog ?? 0
        let backlogIncreased = backlogDrops > target.lastObservedBacklogDrops
        target.lastObservedBacklogDrops = backlogDrops
        let backpressureWaits = snap?.lanWriteBackpressureWaits ?? 0
        let backpressureIncreased = backpressureWaits > target.lastObservedBackpressureWaits
        target.lastObservedBackpressureWaits = backpressureWaits

        let idlePacingEnabled = (idleFrameRatePolicy != .off)
        let hasRecentIdleFrame = target.lastIdleAdvanceUptime > 0 &&
            (nowUptime - target.lastIdleAdvanceUptime) <= 2.5
        let hasActiveAnomaly =
            backlogIncreased ||
            backpressureIncreased ||
            ((snap?.idrRejectWindow ?? 0) > 0) ||
            ((snap?.lanUnrecoverableWindow ?? 0) > 0) ||
            ((snap?.pendingVideoBytes ?? 0) > 0) ||
            (lossPct > 2.5) ||
            (rttMs > 30.0)
        let isIdleStatic = PerformanceSampleRingBuffer.isNormalStaticZeroFps(
            streaming: streaming,
            hasEncodedAnyFrame: (capStats?.encodedFrames ?? 0) > 0,
            idlePacingEnabled: idlePacingEnabled,
            hasRecentIdleFrame: hasRecentIdleFrame,
            hasActiveAnomaly: hasActiveAnomaly
        )
        let streamKey = "\(target.linkID):\(snap?.sessionGeneration ?? 0):\(snap?.lanDiagVideoStreamId ?? 0):\(snap?.lanDiagKeyEpoch ?? 0):\(isLan ? "lan" : "usb")"
        let name = target.deviceName.isEmpty ? "桌伴副屏设备" : target.deviceName
        return (
            PerformanceSample(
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
                hasActiveAnomaly: hasActiveAnomaly
            ),
            name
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
        if let bridge {
            dm_bridge_set_auto_match_resolution(bridge, (enabled && !options.sizeExplicit) ? 1 : 0)
        }

        let allChannels = allActiveChannelsSorted()
        for channel in allChannels {
            channel.destroyDisplayTask?.cancel()
            channel.destroyDisplayTask = nil
            channel.captureRecoveryTask?.cancel()
            channel.captureRecoveryTask = nil
            channel.captureRetryCount = 0
            channel.liveFps = 0
        }

        let preview = manualPreviewSession
        manualPreviewSession = nil
        preview?.destroy()

        Task { @MainActor in
            for channel in allChannels {
                if let pipeline = channel.capture {
                    channel.capture = nil
                    await pipeline.stop()
                }
            }
            var sessionsToDestroy: [DisplaySession] = []
            for channel in allChannels {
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
            if !enabled && allChannels.isEmpty {
                self.manualPreviewSession = try? self.attachManualDisplay(excluding: [])
            }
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
        guard let bridge else { return }
        dm_bridge_disconnect_link(bridge, linkID)
    }

    func reconnectDevice(_ deviceID: String?) {
        refreshPermissions(force: true)
        fatalError = nil
        audioRetryAfterUptime = 0
        for channel in channels.values {
            channel.captureError = nil
            channel.captureRecoveryTask?.cancel()
            channel.captureRecoveryTask = nil
            channel.captureRetryCount = 0
        }
        if !serviceRunning {
            setServiceRunning(true)
            return
        }
        if let bridge {
            if let deviceID, !deviceID.isEmpty {
                deviceID.withCString { cStr in
                    dm_bridge_reconnect_device(bridge, cStr)
                }
            } else {
                dm_bridge_reconnect_device(bridge, nil)
            }
        } else if !options.dryRun || dryRunChannel == nil {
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
            channel.capture?.updateIdleFrameRatePolicy(normalized)
        }
        syncWindow()
    }

    func setDeviceManualConnectOnly(id: String, manualOnly: Bool) {
        pairedStore.setManualConnectOnly(id: id, manualOnly: manualOnly)
        syncAutoConnectPolicyToBridge()
        syncWindow()
    }

    func connectPendingDevice(_ deviceID: String) {
        guard serviceRunning, let bridge else { return }
        if deviceID.isEmpty {
            dm_bridge_connect_pending_device(bridge, nil)
        } else {
            deviceID.withCString { cStr in
                dm_bridge_connect_pending_device(bridge, cStr)
            }
        }
        syncWindow()
    }

    func syncAutoConnectPolicyToBridge() {
        guard let bridge else { return }
        dm_bridge_set_auto_connect_on_plug(bridge, autoConnectOnPlug ? 1 : 0)
        let manualIDs = pairedStore.manualConnectDeviceIDs()
        if manualIDs.isEmpty {
            dm_bridge_set_manual_connect_devices(bridge, nil, 0)
            return
        }
        let cStrings: [UnsafeMutablePointer<CChar>?] = manualIDs.map { strdup($0) }
        defer {
            for ptr in cStrings {
                free(ptr)
            }
        }
        let constPointers: [UnsafePointer<CChar>?] = cStrings.map { UnsafePointer($0) }
        constPointers.withUnsafeBufferPointer { buffer in
            dm_bridge_set_manual_connect_devices(bridge, buffer.baseAddress, Int32(buffer.count))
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
            ClipboardSyncCoordinator.shared.stop()
            let activeChannels = allActiveChannelsSorted()
            channels.removeAll()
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
            for channel in activeChannels {
                channel.removedFromBridge = true
                channel.captureWanted = false
                channel.inputWanted = false
                channel.liveFps = 0
                channel.liveBitrateMbps = 0.0
                channel.inputEngine.reset(displayBounds: channel.displaySession?.bounds())
                channel.destroyDisplayTask?.cancel()
                channel.destroyDisplayTask = nil
                channel.captureRecoveryTask?.cancel()
                channel.captureRecoveryTask = nil
            }

            let bridgeRaw = bridge.map { UInt(bitPattern: $0) }
            bridge = nil
            lastRawSnapshot = "{\"activeLinkCount\":0,\"links\":[],\"state\":\"stopped\"}"
            latestSnapshot = nil
            syncWindow()

            let snapback = windowSnapback
            Task.detached(priority: .userInitiated) { [weak self, bridgeRaw, activeChannels, snapbackTargets, snapback] in
                for target in snapbackTargets {
                    await snapback.captureFinalSnapshotAsync(deviceId: target.deviceId, displayID: target.displayID)
                }
                // Notify clients before ScreenCaptureKit and display teardown can delay exit.
                if let bridgeRaw, let ptr = OpaquePointer(bitPattern: bridgeRaw) {
                    dm_bridge_stop(ptr)
                }
                for channel in activeChannels {
                    await channel.capture?.stop()
                    channel.capture = nil
                }
                let createdSessions = activeChannels.compactMap { $0.displaySession }.filter { $0.info.createdByUs }
                if !createdSessions.isEmpty {
                    await DisplayConfigCoordinator.shared.run {
                        for session in createdSessions {
                            session.destroy()
                        }
                    }
                }
                for channel in activeChannels {
                    channel.displaySession = nil
                }
                if let bridgeRaw, let ptr = OpaquePointer(bitPattern: bridgeRaw) {
                    dm_bridge_destroy(ptr)
                }
                await MainActor.run {
                    guard let self else { return }
                    self.serviceTransitioning = false
                    self.syncWindow()
                }
            }
        }
    }

    func syncBlockedDevicesToBridge() {
        guard let bridge else { return }
        let blocked = pairedStore.blockedDeviceIDs()
        if blocked.isEmpty {
            dm_bridge_set_blocked_devices(bridge, nil, 0)
            return
        }
        let cStrings: [UnsafeMutablePointer<CChar>?] = blocked.map { strdup($0) }
        defer {
            for ptr in cStrings {
                free(ptr)
            }
        }
        let constPointers: [UnsafePointer<CChar>?] = cStrings.map { UnsafePointer($0) }
        constPointers.withUnsafeBufferPointer { buffer in
            dm_bridge_set_blocked_devices(bridge, buffer.baseAddress, Int32(buffer.count))
        }
    }

    func refreshPairedDevices() {
        guard let raw = dm_bridge_scan_devices(bridge) else { return }
        defer { free(raw) }
        let jsonString = String(cString: raw)
        guard let data = jsonString.data(using: .utf8),
              let scanned = try? JSONDecoder().decode([ScannedUsbDevice].self, from: data) else {
            return
        }
        onlineDeviceIDs = Set(scanned.map(\.id))
        for item in scanned {
            pairedStore.recordSeenDevice(
                id: item.id,
                name: item.name,
                manufacturer: item.manufacturer,
                serial: item.serial,
                markConnected: false
            )
        }
        syncBlockedDevicesToBridge()
        syncWindow()
    }

    func setDeviceAllowed(id: String, allowed: Bool) {
        pairedStore.setAllowed(id: id, allowed: allowed)
        syncBlockedDevicesToBridge()
        syncWindow()
    }

    func renameDevice(id: String, name: String) {
        pairedStore.rename(id: id, customName: name)
        syncWindow()
    }

    func removeDevice(id: String) {
        if let bridge {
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
        if let bridge {
            _ = dm_bridge_set_lan_enabled(bridge, enabled ? 1 : 0)
            refreshLanStatusFromBridge()
        } else {
            lanDiscoveryPublisher.stop()
            latestLanState.enabled = enabled
            latestLanState.running = false
        }
        syncWindow()
    }

    func refreshLanPairing() {
        guard let bridge else { return }
        _ = dm_bridge_lan_refresh_pairing(bridge)
        refreshLanStatusFromBridge()
        syncWindow()
    }

    func clearLanTrustedDevices() {
        guard let bridge else { return }
        _ = dm_bridge_lan_clear_trusted_devices(bridge)
        refreshLanStatusFromBridge()
        showClipboardToast("已清除全部局域网信任设备", isWarning: false)
        syncWindow()
    }
}
