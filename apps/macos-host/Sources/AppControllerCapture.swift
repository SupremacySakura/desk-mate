import CoreGraphics
import CoreMedia
import Foundation

extension AppController {
    static func decodeRefreshHz(_ raw: Int32) -> Double {
        guard raw > 0 else { return 0.0 }
        return raw >= 1000 ? Double(raw) / 100.0 : Double(raw)
    }

    static func formatRefreshHz(_ hz: Double) -> String {
        guard hz > 0 else { return "" }
        let rounded = hz.rounded()
        if abs(hz - rounded) < 0.005 {
            return "\(Int(rounded)) Hz"
        }
        return String(format: "%.2f Hz", hz)
    }

    static func effectiveFrameRate(
        negotiatedRawHz: Int32,
        explicitFrameRate: Double?,
        fallbackHz: Double
    ) -> Double {
        let negotiatedHz = decodeRefreshHz(negotiatedRawHz)
        if negotiatedHz > 0 {
            return negotiatedHz
        }
        if let explicitFrameRate {
            return explicitFrameRate
        }
        return fallbackHz
    }

    func attachManualDisplay(excluding excludedIDs: Set<UInt32>) throws -> DisplaySession {
        if options.createDisplay {
            let scale = 2
            return try DisplaySession.create(
                logicalWidth: options.width / scale,
                logicalHeight: options.height / scale,
                scale: scale,
                refreshRate: options.frameRate,
                position: displayPosition
            )
        }
        let choices = displayChoices()
        let unusedChoices = choices.filter { !excludedIDs.contains($0.id) }
        if let explicitID = options.displayID {
            return try DisplaySession.attach(displayID: explicitID)
        }
        if let saved = selectedSource,
           choices.contains(where: { $0.id == saved }),
           (!excludedIDs.contains(saved) || unusedChoices.isEmpty) {
            return try DisplaySession.attach(displayID: saved)
        }
        if let firstUnused = unusedChoices.first {
            if selectedSource == nil {
                selectedSource = firstUnused.id
            }
            return try DisplaySession.attach(displayID: firstUnused.id)
        }
        if let sole = choices.first {
            selectedSource = sole.id
            return try DisplaySession.attach(displayID: sole.id)
        }
        throw DisplaySessionError.unavailable("no extended display selected")
    }

    func targetFrameRate(for channel: DeviceChannel) -> Double {
        if options.frameRateExplicit {
            return options.frameRate
        }
        guard let refresh = channel.displaySession?.info.refreshRate, refresh >= 60.0 else {
            return options.frameRate
        }
        if refresh >= 115.0 { return 120.0 }
        if refresh >= 85.0 { return 90.0 }
        return 60.0
    }

    func resolveMirrorPhysicalDisplay(for channel: DeviceChannel) -> PhysicalDisplayChoice? {
        let physical = DisplayInventory.physicalDisplays()
        if let preferredID = channel.mirrorSourceDisplayID,
           let match = physical.first(where: { $0.id == preferredID }) {
            return match
        }
        return physical.first
    }

    @MainActor
    private func waitForTargetResolution(_ bridge: OpaquePointer, linkID: UInt64, width: Int, height: Int) async {
        for _ in 0..<60 {
            let w = Int(dm_bridge_negotiated_width_for_link(bridge, linkID))
            let h = Int(dm_bridge_negotiated_height_for_link(bridge, linkID))
            if w == width && h == height {
                return
            }
            try? await Task.sleep(nanoseconds: 25_000_000)
        }
    }

    func sendTabletTargetInfo(for channel: DeviceChannel) {
        guard let bridge, channel.linkID > 0 else { return }
        if let target = resolveMirrorPhysicalDisplay(for: channel),
           target.pixelWidth > 0, target.pixelHeight > 0 {
            _ = dm_bridge_send_tablet_target_info_for_link(
                bridge,
                channel.linkID,
                UInt32(target.pixelWidth),
                UInt32(target.pixelHeight)
            )
        } else {
            let mainID = CGMainDisplayID()
            let w = UInt32(max(1, CGDisplayPixelsWide(mainID)))
            let h = UInt32(max(1, CGDisplayPixelsHigh(mainID)))
            _ = dm_bridge_send_tablet_target_info_for_link(bridge, channel.linkID, w, h)
        }
    }

    @MainActor
    func handleWorkModeChanged(for channel: DeviceChannel, previousMode: Int32, newMode: Int32) async {
        channel.workMode = newMode
        channel.inputEngine.isDrawingTabletMode = (newMode == 4)
        if previousMode != newMode {
            channel.inputEngine.reset(displayBounds: nil)
        }
        if newMode == 2 {
            return
        }
        for _ in 0..<60 where channel.captureStarting {
            try? await Task.sleep(nanoseconds: 25_000_000)
        }
        if newMode == 4 {
            let oldPipeline = channel.capture
            channel.capture = nil
            channel.activeCaptureFrameRate = 0
            if let oldPipeline {
                await oldPipeline.stop()
            }
            if let oldSession = channel.displaySession {
                channel.displaySession = nil
                if oldSession.info.createdByUs {
                    await DisplayConfigCoordinator.shared.run { oldSession.destroy() }
                    await rearrangeAllVirtualDisplays()
                }
            }
            sendTabletTargetInfo(for: channel)
        } else if newMode == 3 {
            let oldPipeline = channel.capture
            channel.capture = nil
            channel.activeCaptureFrameRate = 0
            if let oldPipeline {
                await oldPipeline.stop()
            }
            if let oldSession = channel.displaySession {
                channel.displaySession = nil
                if oldSession.info.createdByUs {
                    await DisplayConfigCoordinator.shared.run { oldSession.destroy() }
                    await rearrangeAllVirtualDisplays()
                }
            }
            if let mirrorTarget = resolveMirrorPhysicalDisplay(for: channel),
               let bridge, channel.linkID > 0 {
                let maxW = channel.extendedNativeWidth > 0 ? channel.extendedNativeWidth : Int(dm_bridge_negotiated_width_for_link(bridge, channel.linkID))
                let maxH = channel.extendedNativeHeight > 0 ? channel.extendedNativeHeight : Int(dm_bridge_negotiated_height_for_link(bridge, channel.linkID))
                if maxW > 0 && maxH > 0 {
                    let mirrorSize = DisplaySession.mirrorOutputSize(
                        sourceWidth: mirrorTarget.pixelWidth,
                        sourceHeight: mirrorTarget.pixelHeight,
                        maxWidth: maxW,
                        maxHeight: maxH
                    )
                    let startedReconfig = dm_bridge_request_resolution_for_link(
                        bridge, channel.linkID,
                        Int32(mirrorSize.width), Int32(mirrorSize.height), 0
                    )
                    if startedReconfig != 0 {
                        await waitForTargetResolution(bridge, linkID: channel.linkID, width: mirrorSize.width, height: mirrorSize.height)
                    }
                }
            }
            await startCaptureIfNeeded(for: channel)
        } else if newMode == 1 && (previousMode == 3 || previousMode == 4 || (autoVirtualDisplay && channel.displaySession?.info.createdByUs == false)) {
            let oldPipeline = channel.capture
            channel.capture = nil
            channel.activeCaptureFrameRate = 0
            if let oldPipeline {
                await oldPipeline.stop()
            }
            channel.displaySession = nil
            if let bridge, channel.linkID > 0,
               channel.extendedNativeWidth > 0 && channel.extendedNativeHeight > 0 {
                let startedReconfig = dm_bridge_request_resolution_for_link(
                    bridge, channel.linkID,
                    Int32(channel.extendedNativeWidth),
                    Int32(channel.extendedNativeHeight),
                    channel.extendedNativeRefreshRaw
                )
                if startedReconfig != 0 {
                    await waitForTargetResolution(
                        bridge,
                        linkID: channel.linkID,
                        width: channel.extendedNativeWidth,
                        height: channel.extendedNativeHeight
                    )
                }
            }
            await startCaptureIfNeeded(for: channel)
        }
        syncWindow()
    }

    @MainActor
    func setScalePreset(_ preset: DisplayScalePreset, for linkID: UInt64) {
        guard let channel = channels[linkID] else { return }
        channel.scalePreset = preset
        if !channel.deviceID.isEmpty {
            pairedStore.setPreferredScalePreset(id: channel.deviceID, preset: preset)
        }
        guard channel.workMode == 1, let session = channel.displaySession, session.isHiDPICapable else {
            syncWindow()
            return
        }
        Task { @MainActor in
            let ok = (try? await DisplayConfigCoordinator.shared.run {
                session.applyScalePreset(preset)
            }) ?? false
            if ok {
                await self.rearrangeAllVirtualDisplays()
            }
            self.syncWindow()
        }
    }

    @MainActor
    func setWorkMode(_ mode: Int32, for linkID: UInt64) {
        guard let bridge, let channel = channels[linkID] else { return }
        let rc = dm_bridge_set_link_work_mode(bridge, linkID, mode)
        if rc == 0 {
            let prevMode = channel.workMode
            channel.workMode = mode
            Task { @MainActor in
                await self.handleWorkModeChanged(for: channel, previousMode: prevMode, newMode: mode)
            }
        } else if rc == -2 {
            channel.captureError = mode == 4 ? "当前电脑无可用物理显示器，无法切入数位板模式" : "当前电脑无可用物理显示器，无法切入镜像主屏"
            syncWindow()
        }
    }

    @MainActor
    func setMirrorSourceDisplay(_ displayID: UInt32?, for linkID: UInt64) {
        guard let channel = channels[linkID] else { return }
        channel.mirrorSourceDisplayID = displayID
        if !channel.deviceID.isEmpty {
            pairedStore.setMirrorSourceDisplayID(id: channel.deviceID, displayID: displayID)
        }
        if channel.workMode == 3 && channel.captureWanted {
            Task { @MainActor in
                await self.handleWorkModeChanged(for: channel, previousMode: 3, newMode: 3)
            }
        } else if channel.workMode == 4 {
            sendTabletTargetInfo(for: channel)
            syncWindow()
        } else {
            syncWindow()
        }
    }

    @MainActor
    func restartCapture(for channel: DeviceChannel) async {
        guard !channel.captureStarting else { return }
        channel.captureStarting = true
        let oldPipeline = channel.capture
        channel.capture = nil
        channel.activeCaptureFrameRate = 0
        if let oldPipeline {
            await oldPipeline.stop()
        }
        channel.captureStarting = false
        await startCaptureIfNeeded(for: channel)
    }

    @MainActor
    func rearrangeAllVirtualDisplays() async {
        let entries: [(session: DisplaySession, position: DisplayPosition)] = allActiveChannelsSorted().compactMap { channel in
            guard let session = channel.displaySession, session.info.createdByUs else { return nil }
            return (session: session, position: channel.position)
        }
        guard !entries.isEmpty else { return }
        await DisplayConfigCoordinator.shared.run {
            DisplaySession.arrangeDisplays(entries)
        }
    }

    func applyDisplayLayout(_ origins: [(displayID: UInt32, origin: CGPoint)]) {
        guard !origins.isEmpty else { return }
        Task { @MainActor in
            let ok = (try? await DisplayConfigCoordinator.shared.run {
                DisplayInventory.applyDisplayLayout(origins)
            }) ?? false
            guard ok else {
                self.syncWindow()
                return
            }
            let updated = DisplayInventory.snapshotTopologyDisplays(sessions: self.windowModel.state.activeSessions)
            if let primary = updated.first(where: \.isPrimary) ?? updated.first {
                for channel in self.channels.values {
                    if let did = channel.displaySession?.info.displayID,
                       let match = updated.first(where: { $0.id == did }) {
                        let inferred = DisplayTopologySolver.inferCardinalPosition(primary: primary, target: match)
                        channel.position = inferred
                        if !channel.deviceID.isEmpty {
                            self.pairedStore.setPreferredPosition(id: channel.deviceID, position: inferred)
                        }
                    }
                }
            }
            self.syncWindow()
        }
    }

    func virtualDisplayName(for channel: DeviceChannel) -> String {
        let base = pairedStore.displayName(for: channel.deviceID) ?? channel.deviceName
        let trimmed = base.trimmingCharacters(in: .whitespacesAndNewlines)
        if trimmed.isEmpty {
            return "桌伴副屏 \(channel.linkID)"
        }
        return "桌伴副屏 · \(trimmed)"
    }

    @MainActor
    func startCaptureIfNeeded(for channel: DeviceChannel) async {
        channel.destroyDisplayTask?.cancel()
        channel.destroyDisplayTask = nil
        refreshPermissions()
        guard channel.captureWanted, videoEnabled, channel.capture == nil,
              !channel.captureStarting, !channel.removedFromBridge,
              cachedScreenPermission else { return }

        channel.captureStarting = true
        defer {
            channel.captureStarting = false
            if !channel.removedFromBridge && channel.captureWanted && videoEnabled &&
               channel.capture == nil && channel.captureRecoveryTask == nil &&
               channel.captureError == nil && fatalError == nil &&
               (autoVirtualDisplay || channel.displaySession != nil || !displayChoices().isEmpty) {
                Task { await self.startCaptureIfNeeded(for: channel) }
            }
        }

        if let pendingStop = channel.captureStopTask {
            await pendingStop.value
            if channel.captureStopTask == pendingStop {
                channel.captureStopTask = nil
            }
        }
        guard channel.captureWanted, videoEnabled, channel.capture == nil,
              !channel.removedFromBridge, cachedScreenPermission else { return }

        let isDryRun = (channel.linkID == 0)
        let negotiatedW = (!isDryRun ? bridge.map { Int(dm_bridge_negotiated_width_for_link($0, channel.linkID)) } : nil) ?? 0
        let negotiatedH = (!isDryRun ? bridge.map { Int(dm_bridge_negotiated_height_for_link($0, channel.linkID)) } : nil) ?? 0
        let negotiatedRawHz = (!isDryRun ? bridge.map { dm_bridge_negotiated_refresh_hz_for_link($0, channel.linkID) } : nil) ?? 0
        let negotiatedCodecRaw = (!isDryRun ? bridge.map { Int(dm_bridge_negotiated_codec_for_link($0, channel.linkID)) } : nil) ?? 0

        let captureWidth = negotiatedW > 0 ? negotiatedW : options.width
        let captureHeight = negotiatedH > 0 ? negotiatedH : options.height
        let captureFrameRate = Self.effectiveFrameRate(
            negotiatedRawHz: negotiatedRawHz,
            explicitFrameRate: options.frameRateExplicit ? options.frameRate : nil,
            fallbackHz: targetFrameRate(for: channel)
        )
        let captureCodec: String
        switch negotiatedCodecRaw {
        case 1: captureCodec = "h264"
        case 2: captureCodec = "hevc"
        default: captureCodec = options.codec
        }

        let isMirrorMode = (channel.workMode == 3)
        if !isMirrorMode && negotiatedW > 0 && negotiatedH > 0 {
            channel.extendedNativeWidth = negotiatedW
            channel.extendedNativeHeight = negotiatedH
            if negotiatedRawHz > 0 {
                channel.extendedNativeRefreshRaw = negotiatedRawHz
            }
        }

        if isMirrorMode {
            if let old = channel.displaySession, old.info.createdByUs {
                channel.displaySession = nil
                await DisplayConfigCoordinator.shared.run { old.destroy() }
                await rearrangeAllVirtualDisplays()
            }
            guard let mirrorTarget = resolveMirrorPhysicalDisplay(for: channel) else {
                channel.captureError = "当前电脑无可用物理显示器，无法镜像"
                syncWindow()
                return
            }
            if channel.displaySession?.info.displayID != mirrorTarget.id {
                do {
                    channel.displaySession = try DisplaySession.attachMirror(displayID: mirrorTarget.id)
                } catch {
                    channel.captureError = "\(error)"
                    syncWindow()
                    return
                }
            }
        } else if autoVirtualDisplay {
            let needsCreate: Bool
            if let existing = channel.displaySession {
                needsCreate = !existing.info.createdByUs ||
                    existing.targetPixelWidth != captureWidth ||
                    existing.targetPixelHeight != captureHeight ||
                    abs(existing.info.refreshRate - captureFrameRate) > 0.02
            } else {
                needsCreate = true
            }
            if needsCreate {
                if let old = channel.displaySession {
                    channel.displaySession = nil
                    if old.info.createdByUs {
                        await DisplayConfigCoordinator.shared.run {
                            old.destroy()
                        }
                        await rearrangeAllVirtualDisplays()
                    }
                }
                guard channel.captureWanted, videoEnabled, autoVirtualDisplay, !channel.removedFromBridge else { return }

                if let preview = manualPreviewSession, preview.info.createdByUs {
                    manualPreviewSession = nil
                    await DisplayConfigCoordinator.shared.run {
                        preview.destroy()
                    }
                }

                let usedSerials = Set(
                    allActiveChannelsSorted()
                        .filter { $0.linkID != channel.linkID && $0.virtualSerial != 0 }
                        .map(\.virtualSerial)
                )
                let seed = channel.deviceID.isEmpty ? "link:\(channel.linkID)" : channel.deviceID
                let serialNum = DisplaySession.stableSerialNumber(for: seed, avoiding: usedSerials)
                let displayName = virtualDisplayName(for: channel)
                let positionSnapshot = channel.position
                let scalePresetSnapshot = channel.scalePreset

                do {
                    let created = try await DisplayConfigCoordinator.shared.run {
                        try DisplaySession.createMatchingDevice(
                            pixelWidth: captureWidth,
                            pixelHeight: captureHeight,
                            refreshRate: captureFrameRate,
                            position: positionSnapshot,
                            scalePreset: scalePresetSnapshot,
                            displayName: displayName,
                            serialNum: serialNum
                        )
                    }
                    guard channel.captureWanted, videoEnabled, autoVirtualDisplay, !channel.removedFromBridge else {
                        await DisplayConfigCoordinator.shared.run {
                            created.destroy()
                        }
                        return
                    }
                    channel.virtualSerial = serialNum
                    channel.displaySession = created
                    await rearrangeAllVirtualDisplays()
                    NSLog("DeskMate: [link %llu] created virtual display %u (%@ serial=0x%08X) at %@ scale=%@",
                          channel.linkID, created.info.displayID, created.info.summary, serialNum, positionSnapshot.rawValue, scalePresetSnapshot.rawValue)
                } catch {
                    let maxVirtualDisplayRetries = 3
                    let reason = "DISPLAY_CREATE_FAILED: 虚拟显示器创建失败：\(error)"
                    if channel.captureWanted && videoEnabled && !channel.removedFromBridge &&
                       cachedScreenPermission && channel.captureRetryCount < maxVirtualDisplayRetries {
                        scheduleCaptureRecovery(for: channel, reason: reason)
                    } else {
                        channel.captureError = reason
                        syncWindow()
                    }
                    return
                }
            }
        } else if channel.displaySession == nil {
            let usedDisplayIDs = Set(
                allActiveChannelsSorted()
                    .filter { $0.linkID != channel.linkID }
                    .compactMap { $0.displaySession?.info.displayID }
            )
            do {
                let attached = try attachManualDisplay(excluding: usedDisplayIDs)
                channel.displaySession = attached
                channel.manualDisplayID = attached.info.displayID
            } catch {
                channel.captureError = "\(error)"
                syncWindow()
                return
            }
        }

        guard let displaySession = channel.displaySession else { return }
        weak var weakPipeline: CapturePipeline?
        let pipeline = CapturePipeline(
            displayID: displaySession.info.displayID,
            width: captureWidth,
            height: captureHeight,
            frameRate: captureFrameRate,
            codec: captureCodec,
            qualityPreset: channel.qualityPreset,
            maxBitrateMbps: channel.maxBitrateMbps,
            keyframeRequestIDProvider: isDryRun ? nil : { [weak self] in
                guard let bridge = self?.bridge else { return 0 }
                return dm_bridge_keyframe_request_id_for_link(bridge, channel.linkID)
            },
            onFrame: { [weak self] frame in
                guard !isDryRun else { return }
                self?.submit(frame, for: channel)
            },
            onFailure: { [weak self, weak channel] message, recoverable in
                Task { @MainActor [weak self, weak channel] in
                    guard let self, let channel else { return }
                    guard let expected = weakPipeline, channel.capture === expected else {
                        NSLog("DeskMate: [link %llu] ignoring late capture failure from detached pipeline: %@",
                              channel.linkID, message)
                        return
                    }
                    if recoverable {
                        self.scheduleCaptureRecovery(for: channel, reason: message)
                    } else {
                        channel.captureError = message
                        self.fail(message)
                    }
                }
            }
        )
        weakPipeline = pipeline
        do {
            try await pipeline.start()
            guard channel.captureWanted, videoEnabled, !channel.removedFromBridge else {
                await pipeline.stop()
                if !channel.captureWanted, let existing = channel.displaySession, existing.info.createdByUs {
                    scheduleDestroyDisplay(for: channel)
                }
                return
            }
            if let earlyFailure = pipeline.currentFailure() {
                await pipeline.stop()
                scheduleCaptureRecovery(for: channel, reason: earlyFailure)
                return
            }
            channel.captureRecoveryTask?.cancel()
            channel.captureRecoveryTask = nil
            channel.captureRetryCount = 0
            channel.capture = pipeline
            channel.activeCaptureFrameRate = captureFrameRate
            channel.captureError = nil
            pipeline.requestKeyframe()
            NSLog("DeskMate: [link %llu] capture started on display %u (%@) at %dx%d@%.2f %@",
                  channel.linkID, displaySession.info.displayID, displaySession.info.summary,
                  captureWidth, captureHeight, captureFrameRate, captureCodec)
            syncWindow()
        } catch {
            let reason = "capture start failed: \(error)"
            if channel.captureWanted && videoEnabled && !channel.removedFromBridge && cachedScreenPermission {
                scheduleCaptureRecovery(for: channel, reason: reason)
            } else {
                channel.captureError = reason
                fail(reason)
            }
        }
    }

    @MainActor
    func scheduleCaptureRecovery(for channel: DeviceChannel, reason: String) {
        guard channel.captureWanted, videoEnabled, !channel.removedFromBridge else { return }
        if channel.captureRecoveryTask != nil { return }

        let oldPipeline = channel.capture
        channel.capture = nil
        channel.activeCaptureFrameRate = 0
        channel.liveFps = 0
        channel.captureRetryCount += 1
        let attempt = channel.captureRetryCount
        let delaySeconds: Double
        switch attempt {
        case 1: delaySeconds = 0.5
        case 2: delaySeconds = 1.0
        case 3: delaySeconds = 2.0
        default: delaySeconds = 3.0
        }

        NSLog("DeskMate: [link %llu] capture interrupted (%@); scheduling reinit #%d in %.1fs",
              channel.linkID, reason, attempt, delaySeconds)

        channel.captureRecoveryTask = Task { @MainActor [weak self, weak channel] in
            if let oldPipeline {
                await oldPipeline.stop()
            }
            try? await Task.sleep(nanoseconds: UInt64(delaySeconds * 1_000_000_000))
            guard let self, let channel, !Task.isCancelled else { return }
            channel.captureRecoveryTask = nil
            guard channel.captureWanted, videoEnabled, !channel.removedFromBridge,
                  self.cachedScreenPermission else { return }
            await self.startCaptureIfNeeded(for: channel)
        }
        syncWindow()
    }

    @MainActor
    func scheduleDestroyDisplay(for channel: DeviceChannel) {
        channel.destroyDisplayTask?.cancel()
        channel.destroyDisplayTask = Task { @MainActor [weak self, channel] in
            try? await Task.sleep(nanoseconds: 2_000_000_000)
            guard !Task.isCancelled, !channel.captureWanted,
                  let existing = channel.displaySession, existing.info.createdByUs else { return }
            channel.displaySession = nil
            NSLog("DeskMate: [link %llu] destroying auto-created virtual display %u",
                  channel.linkID, existing.info.displayID)
            await DisplayConfigCoordinator.shared.run {
                existing.destroy()
            }
            await self?.rearrangeAllVirtualDisplays()
            self?.syncWindow()
        }
    }

    func stopCapture(for channel: DeviceChannel, destroyAutoDisplay: Bool, immediate: Bool = false) {
        let pipeline = channel.capture
        channel.capture = nil
        channel.activeCaptureFrameRate = 0
        channel.liveFps = 0
        channel.destroyDisplayTask?.cancel()
        channel.destroyDisplayTask = nil
        channel.captureRecoveryTask?.cancel()
        channel.captureRecoveryTask = nil
        channel.captureRetryCount = 0
        let destroyNow = destroyAutoDisplay && immediate
        let previousStopTask = channel.captureStopTask
        channel.captureStopTask = Task { @MainActor [weak self, weak channel] in
            if let previousStopTask {
                await previousStopTask.value
            }
            if let pipeline {
                await pipeline.stop()
            }
            guard let self, let channel else { return }
            if destroyNow, let existing = channel.displaySession, existing.info.createdByUs {
                channel.displaySession = nil
                NSLog("DeskMate: [link %llu] immediately destroying auto-created virtual display %u",
                      channel.linkID, existing.info.displayID)
                await DisplayConfigCoordinator.shared.run {
                    existing.destroy()
                }
                await self.rearrangeAllVirtualDisplays()
            } else if destroyAutoDisplay && !immediate && !channel.captureWanted,
                      let existing = channel.displaySession, existing.info.createdByUs {
                self.scheduleDestroyDisplay(for: channel)
            }
            self.syncWindow()
        }
    }

    func submit(_ frame: EncodedFrame, for channel: DeviceChannel) {
        guard let bridge, channel.capture != nil else { return }
        let seconds = CMTimeGetSeconds(frame.presentationTime)
        let ptsUs = seconds.isFinite && seconds >= 0
            ? UInt64(seconds * 1_000_000)
            : DispatchTime.now().uptimeNanoseconds / 1_000
        _ = frame.annexB.withUnsafeBytes { raw -> Int32 in
            guard let base = raw.bindMemory(to: UInt8.self).baseAddress else { return -1 }
            return dm_bridge_submit_video_for_link(
                bridge,
                channel.linkID,
                base,
                frame.annexB.count,
                ptsUs,
                frame.keyframe ? 1 : 0
            )
        }
    }
}
