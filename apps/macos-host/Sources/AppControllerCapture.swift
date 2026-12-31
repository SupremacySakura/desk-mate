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
        fallbackHz: Double,
        sourceDisplayRefreshHz: Double? = nil
    ) -> Double {
        IdleFramePacer.effectiveFrameRate(
            negotiatedRawHz: negotiatedRawHz,
            explicitFrameRate: explicitFrameRate,
            fallbackHz: fallbackHz,
            sourceDisplayRefreshHz: sourceDisplayRefreshHz
        )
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
    private func waitForTargetResolution(_ handle: BridgeHandle, linkID: UInt64, width: Int, height: Int) async {
        for _ in 0..<60 {
            let dims = handle.withBridge { ptr in
                (Int(dm_bridge_negotiated_width_for_link(ptr, linkID)),
                 Int(dm_bridge_negotiated_height_for_link(ptr, linkID)))
            }
            guard let (w, h) = dims else { return }
            if w == width && h == height {
                return
            }
            try? await Task.sleep(nanoseconds: 25_000_000)
        }
    }

    func sendTabletTargetInfo(for channel: DeviceChannel) {
        guard channel.linkID > 0 else { return }
        _ = withBridge { bridge in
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
        channel.cancelCaptureRecoveryTask()
        channel.cancelDestroyDisplayTask()
        await channel.waitForCaptureStartToFinish()
        channel.cancelCaptureRecoveryTask()
        channel.cancelDestroyDisplayTask()
        channel.captureStarting = true
        var needsRestart = false
        defer {
            channel.captureStarting = false
            if needsRestart && !channel.removedFromBridge && channel.captureWanted && videoEnabled && channel.videoEnabled &&
               !powerPolicy.isCaptureSuspended && channel.capture == nil {
                Task { @MainActor in
                    await self.startCaptureIfNeeded(for: channel)
                }
            }
        }
        if newMode == 4 {
            await stopAndClearCapturePipeline(for: channel)
            await destroyAutoVirtualDisplayIfOwned(
                for: channel,
                previousMode: previousMode
            )
            sendTabletTargetInfo(for: channel)
        } else if newMode == 3 {
            await stopAndClearCapturePipeline(for: channel)
            await destroyAutoVirtualDisplayIfOwned(
                for: channel,
                previousMode: previousMode
            )
            if let mirrorTarget = resolveMirrorPhysicalDisplay(for: channel),
               let handle = bridgeHandle, channel.linkID > 0 {
                let dims = handle.withBridge { ptr -> (Int, Int) in
                    let maxW = channel.extendedNativeWidth > 0 ? channel.extendedNativeWidth : Int(dm_bridge_negotiated_width_for_link(ptr, channel.linkID))
                    let maxH = channel.extendedNativeHeight > 0 ? channel.extendedNativeHeight : Int(dm_bridge_negotiated_height_for_link(ptr, channel.linkID))
                    return (maxW, maxH)
                }
                if let (maxW, maxH) = dims, maxW > 0 && maxH > 0 {
                    let mirrorSize = DisplaySession.mirrorOutputSize(
                        sourceWidth: mirrorTarget.pixelWidth,
                        sourceHeight: mirrorTarget.pixelHeight,
                        maxWidth: maxW,
                        maxHeight: maxH
                    )
                    let startedReconfig = handle.withBridge { ptr in
                        dm_bridge_request_resolution_for_link(
                            ptr, channel.linkID,
                            Int32(mirrorSize.width), Int32(mirrorSize.height), 0
                        )
                    } ?? 0
                    if startedReconfig != 0 {
                        await waitForTargetResolution(handle, linkID: channel.linkID, width: mirrorSize.width, height: mirrorSize.height)
                    }
                }
            }
            needsRestart = true
        } else if newMode == 1 && (previousMode == 3 || previousMode == 4 || (autoVirtualDisplay && channel.displaySession?.info.createdByUs == false)) {
            await stopAndClearCapturePipeline(for: channel)
            channel.displaySession = nil
            if let handle = bridgeHandle, channel.linkID > 0,
               channel.extendedNativeWidth > 0 && channel.extendedNativeHeight > 0 {
                let startedReconfig = handle.withBridge { ptr in
                    dm_bridge_request_resolution_for_link(
                        ptr, channel.linkID,
                        Int32(channel.extendedNativeWidth),
                        Int32(channel.extendedNativeHeight),
                        channel.extendedNativeRefreshRaw
                    )
                } ?? 0
                if startedReconfig != 0 {
                    await waitForTargetResolution(
                        handle,
                        linkID: channel.linkID,
                        width: channel.extendedNativeWidth,
                        height: channel.extendedNativeHeight
                    )
                }
            }
            needsRestart = true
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
        guard let channel = channels[linkID],
              let rc = withBridge({ dm_bridge_set_link_work_mode($0, linkID, mode) }) else { return }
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
        await stopAndClearCapturePipeline(for: channel)
        channel.captureStarting = false
        await startCaptureIfNeeded(for: channel)
    }

    @MainActor
    func rearrangeAllVirtualDisplays(scheduleVerify: Bool = true) async {
        let active = allActiveChannelsSorted()
        let entries: [(session: DisplaySession, position: DisplayPosition, savedPlacement: SavedDisplayPlacement?)] = active.compactMap { channel in
            guard let session = channel.displaySession, session.info.createdByUs else { return nil }
            return (session: session, position: channel.position, savedPlacement: channel.savedPlacement)
        }
        guard !entries.isEmpty else { return }
        suppressExternalLayoutCaptureUntil = ProcessInfo.processInfo.systemUptime + 1.5
        let applied: [UInt32: CGPoint] = (try? await DisplayConfigCoordinator.shared.run {
            DisplaySession.arrangeDisplays(entries)
        }) ?? [:]
        for channel in active {
            if let did = channel.displaySession?.info.displayID, let origin = applied[did] {
                channel.lastAppliedOrigin = origin
            }
        }
        if scheduleVerify {
            layoutVerifyWorkItem?.cancel()
            let work = DispatchWorkItem { [weak self] in
                guard let self else { return }
                Task { @MainActor in
                    await self.verifyAndReapplyVirtualDisplayLayoutIfNeeded()
                }
            }
            layoutVerifyWorkItem = work
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.65, execute: work)
        }
    }

    @MainActor
    private func verifyAndReapplyVirtualDisplayLayoutIfNeeded() async {
        layoutVerifyWorkItem = nil
        guard !powerPolicy.shouldSuppressExternalLayoutChanges else { return }
        var drifted = false
        for channel in allActiveChannelsSorted() {
            guard let session = channel.displaySession, session.info.createdByUs,
                  let expected = channel.lastAppliedOrigin else { continue }
            let current = CGDisplayBounds(session.info.displayID).origin
            if abs(current.x - expected.x) > 4.0 || abs(current.y - expected.y) > 4.0 {
                drifted = true
                break
            }
        }
        if drifted {
            NSLog("DeskMate: detected post-configuration virtual display drift; re-applying saved topology")
            await rearrangeAllVirtualDisplays(scheduleVerify: false)
            syncWindow()
        }
    }

    @MainActor
    func handleExternalDisplayParametersChanged() {
        let now = ProcessInfo.processInfo.systemUptime
        if powerPolicy.shouldSuppressExternalLayoutChanges || now < suppressExternalLayoutCaptureUntil {
            syncWindow()
            return
        }
        let managedChannels = allActiveChannelsSorted().filter {
            $0.workMode != 3 && ($0.displaySession?.info.createdByUs == true)
        }
        guard !managedChannels.isEmpty else {
            syncWindow()
            return
        }
        let snapshot = DisplayInventory.snapshotTopologyDisplays(sessions: windowModel.state.activeSessions)
        let primary = snapshot.first(where: \.isPrimary) ?? snapshot.first
        for channel in managedChannels {
            guard let did = channel.displaySession?.info.displayID,
                  let match = snapshot.first(where: { $0.id == did }) else { continue }
            let currentOrigin = CGPoint(x: match.x.rounded(), y: match.y.rounded())
            if let last = channel.lastAppliedOrigin,
               abs(currentOrigin.x - last.x) <= 2.0 && abs(currentOrigin.y - last.y) <= 2.0 {
                continue
            }
            channel.lastAppliedOrigin = currentOrigin
            if let primary {
                let inferred = DisplayTopologySolver.inferCardinalPosition(primary: primary, target: match)
                channel.position = inferred
                if !channel.deviceID.isEmpty {
                    pairedStore.setPreferredPosition(id: channel.deviceID, serial: channel.deviceSerial, position: inferred)
                }
            }
            if let placement = DisplayTopologySolver.capturePlacement(displays: snapshot, targetID: did) {
                channel.savedPlacement = placement
                if !channel.deviceID.isEmpty {
                    pairedStore.setPreferredPlacement(id: channel.deviceID, serial: channel.deviceSerial, placement: placement)
                }
            }
        }
        syncWindow()
    }

    func applyDisplayLayout(_ origins: [(displayID: UInt32, origin: CGPoint)]) {
        guard !origins.isEmpty else { return }
        Task { @MainActor in
            self.suppressExternalLayoutCaptureUntil = ProcessInfo.processInfo.systemUptime + 1.5
            let ok = (try? await DisplayConfigCoordinator.shared.run {
                DisplayInventory.applyDisplayLayout(origins)
            }) ?? false
            guard ok else {
                self.syncWindow()
                return
            }
            let updated = DisplayInventory.snapshotTopologyDisplays(sessions: self.windowModel.state.activeSessions)
            let primary = updated.first(where: \.isPrimary) ?? updated.first
            for channel in self.channels.values {
                guard let did = channel.displaySession?.info.displayID,
                      let match = updated.first(where: { $0.id == did }) else { continue }
                channel.lastAppliedOrigin = CGPoint(x: match.x.rounded(), y: match.y.rounded())
                if let primary {
                    let inferred = DisplayTopologySolver.inferCardinalPosition(primary: primary, target: match)
                    channel.position = inferred
                    if !channel.deviceID.isEmpty {
                        self.pairedStore.setPreferredPosition(id: channel.deviceID, serial: channel.deviceSerial, position: inferred)
                    }
                }
                if let placement = DisplayTopologySolver.capturePlacement(displays: updated, targetID: did) {
                    channel.savedPlacement = placement
                    if !channel.deviceID.isEmpty {
                        self.pairedStore.setPreferredPlacement(id: channel.deviceID, serial: channel.deviceSerial, placement: placement)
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
    private func markCapturePausedIfSuspended(_ channel: DeviceChannel) -> Bool {
        guard powerPolicy.isCaptureSuspended else { return false }
        if channel.captureWanted && videoEnabled && !channel.removedFromBridge {
            channel.capturePausedForSystemState = true
        }
        return true
    }

    static func shouldApplyHostP010FallbackLatch(
        hostLatchActive: Bool,
        isDeskMateVirtualDisplay: Bool,
        isMirrorMode: Bool,
        requestedDynamicRangeMode: DynamicRangeMode
    ) -> Bool {
        hostLatchActive && isDeskMateVirtualDisplay && !isMirrorMode && requestedDynamicRangeMode != .hdr10Pq
    }

    private func latchMain10FallbackIfNeeded(
        channel: DeviceChannel,
        pixelFormat: StreamPixelFormat,
        triggered: Bool,
        startDynamicRange: DynamicRangeMode
    ) {
        if triggered && pixelFormat == .nv12 &&
            (channel.requestedDynamicRangeMode != .sdr8Bit || startDynamicRange != .sdr8Bit) &&
            !channel.unknownDynamicRangeFallback {
            channel.runtimeMain10FallbackLatched = true
        }
    }

    private func virtualDisplayReclaimCandidate(
        for channel: DeviceChannel,
        isStoppingChannel: Bool
    ) -> VirtualDisplayReclaimCandidate {
        let siblingIDs = Set((channel.lastBridgeLinkSnapshot?.availableTransports ?? []).map(\.linkId))
        return VirtualDisplayReclaimCandidate(
            linkID: channel.linkID,
            deviceID: channel.deviceID,
            deviceSerial: channel.deviceSerial,
            siblingLinkIDs: siblingIDs,
            hasCreatedVirtualDisplay: channel.displaySession?.info.createdByUs == true,
            isStoppingChannel: isStoppingChannel,
            isLanSilenced: channel.lastBridgeLinkSnapshot?.lanSilenced ?? false,
            captureWanted: channel.captureWanted,
            hasActiveCapture: channel.capture != nil || channel.inFlightCapture != nil
        )
    }

    @MainActor
    private func reclaimStaleSameDeviceVirtualDisplays(for channel: DeviceChannel) async {
        let target = virtualDisplayReclaimCandidate(for: channel, isStoppingChannel: false)
        var seen = Set<ObjectIdentifier>()
        var candidates: [(DeviceChannel, Bool)] = []
        for stale in stoppingChannels where stale !== channel {
            if seen.insert(ObjectIdentifier(stale)).inserted {
                candidates.append((stale, true))
            }
        }
        for sibling in channels.values where sibling !== channel {
            if seen.insert(ObjectIdentifier(sibling)).inserted {
                candidates.append((sibling, false))
            }
        }
        let toReclaim = candidates.compactMap { entry -> DeviceChannel? in
            let candidate = virtualDisplayReclaimCandidate(
                for: entry.0,
                isStoppingChannel: entry.1
            )
            return VirtualDisplayReclaimPolicy.shouldReclaimDisplay(for: target, from: candidate)
                ? entry.0
                : nil
        }
        for stale in toReclaim {
            stale.cancelDestroyDisplayTask()
            guard let oldSession = stale.displaySession, oldSession.info.createdByUs else {
                continue
            }
            // Atomically detach the display session on @MainActor before any await
            // so concurrent stopTask/reconnect paths cannot double-destroy it or
            // reserve its serial number in `usedSerials`.
            stale.displaySession = nil
            stale.virtualSerial = 0
            if stale.captureStopTask == nil {
                stoppingChannels.removeAll { $0 === stale }
            }
            await captureWindowSnapbackBeforeDestroy(
                for: stale,
                session: oldSession,
                wasExtended: stale.workMode == 1
            )
            appendDiagnosticLog(
                "[link \(stale.linkID)] immediately destroying stale virtual display \(oldSession.info.displayID) before link \(channel.linkID) reconnect",
                source: "display"
            )
            NSLog("DeskMate: [link %llu] immediately destroying stale virtual display %u before link %llu reconnect",
                  stale.linkID, oldSession.info.displayID, channel.linkID)
            await DisplayConfigCoordinator.shared.run {
                oldSession.destroy()
            }
        }
    }

    @MainActor
    func startCaptureIfNeeded(for channel: DeviceChannel) async {
        channel.cancelDestroyDisplayTask()
        refreshPermissions()
        if markCapturePausedIfSuspended(channel) {
            return
        }
        guard channel.captureWanted, videoEnabled, channel.videoEnabled, channel.capture == nil,
              !channel.captureStarting, !channel.removedFromBridge,
              cachedScreenPermission else { return }

        channel.captureStarting = true
        defer {
            channel.captureStarting = false
            if !channel.removedFromBridge && channel.captureWanted && videoEnabled && channel.videoEnabled &&
               !powerPolicy.isCaptureSuspended &&
               channel.capture == nil && channel.inFlightCapture == nil && channel.captureRecoveryTask == nil &&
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
        if markCapturePausedIfSuspended(channel) {
            return
        }
        guard channel.captureWanted, videoEnabled, channel.videoEnabled, channel.capture == nil,
              channel.inFlightCapture == nil,
              !channel.removedFromBridge, cachedScreenPermission else { return }
        let startGen = channel.captureGeneration

        let isDryRun = (channel.linkID == 0)
        let negotiated = (!isDryRun ? withBridge { bridge in
            (
                Int(dm_bridge_negotiated_width_for_link(bridge, channel.linkID)),
                Int(dm_bridge_negotiated_height_for_link(bridge, channel.linkID)),
                dm_bridge_negotiated_refresh_hz_for_link(bridge, channel.linkID),
                Int(dm_bridge_negotiated_codec_for_link(bridge, channel.linkID)),
                dm_bridge_negotiated_pixel_format_for_link(bridge, channel.linkID)
            )
        } : nil) ?? (0, 0, 0, 0, 0)
        let negotiatedW = negotiated.0
        let negotiatedH = negotiated.1
        let negotiatedRawHz = negotiated.2
        let negotiatedCodecRaw = negotiated.3
        let negotiatedPixelFormatRaw = negotiated.4

        let captureWidth = negotiatedW > 0 ? negotiatedW : options.width
        let captureHeight = negotiatedH > 0 ? negotiatedH : options.height
        let requestedFrameRate = Self.effectiveFrameRate(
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
        let capturePixelFormat = StreamPixelFormat(rawValue: negotiatedPixelFormatRaw) ?? .nv12
        channel.negotiatedPixelFormat = capturePixelFormat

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
                await captureWindowSnapbackBeforeDestroy(for: channel, session: old, wasExtended: true)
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
                needsCreate = !existing.matches(
                    pixelWidth: captureWidth,
                    pixelHeight: captureHeight,
                    refreshRate: requestedFrameRate
                )
            } else {
                needsCreate = true
            }
            if needsCreate {
                if let old = channel.displaySession {
                    if old.info.createdByUs {
                        await captureWindowSnapbackBeforeDestroy(for: channel, session: old, wasExtended: true)
                    }
                    channel.displaySession = nil
                    if old.info.createdByUs {
                        await DisplayConfigCoordinator.shared.run {
                            old.destroy()
                        }
                        await rearrangeAllVirtualDisplays()
                    }
                }
                guard channel.captureWanted, videoEnabled, channel.videoEnabled, autoVirtualDisplay, !channel.removedFromBridge else { return }

                if let preview = manualPreviewSession, preview.info.createdByUs {
                    manualPreviewSession = nil
                    await DisplayConfigCoordinator.shared.run {
                        preview.destroy()
                    }
                }

                await reclaimStaleSameDeviceVirtualDisplays(for: channel)
                guard channel.captureGeneration == startGen,
                      channel.captureWanted, videoEnabled, channel.videoEnabled, autoVirtualDisplay, !channel.removedFromBridge else { return }

                var usedSerials = Set(
                    allActiveChannelsSorted()
                        .filter { $0.linkID != channel.linkID && $0.virtualSerial != 0 && $0.displaySession != nil }
                        .map(\.virtualSerial)
                )
                for stopping in stoppingChannels where stopping !== channel && stopping.virtualSerial != 0 && stopping.displaySession != nil {
                    usedSerials.insert(stopping.virtualSerial)
                }
                let seed = channel.deviceID.isEmpty ? "link:\(channel.linkID)" : channel.deviceID
                let serialNum = DisplaySession.stableSerialNumber(for: seed, avoiding: usedSerials)
                let displayName = virtualDisplayName(for: channel)
                let positionSnapshot = channel.position
                let placementSnapshot = channel.savedPlacement
                let scalePresetSnapshot = channel.scalePreset
                suppressExternalLayoutCaptureUntil = ProcessInfo.processInfo.systemUptime + 2.0

                do {
                    let created = try await DisplayConfigCoordinator.shared.run {
                        try DisplaySession.createMatchingDevice(
                            pixelWidth: captureWidth,
                            pixelHeight: captureHeight,
                            refreshRate: requestedFrameRate,
                            position: positionSnapshot,
                            savedPlacement: placementSnapshot,
                            scalePreset: scalePresetSnapshot,
                            displayName: displayName,
                            serialNum: serialNum,
                            arrange: false
                        )
                    }
                    guard channel.captureGeneration == startGen,
                          channel.captureWanted, videoEnabled, channel.videoEnabled, autoVirtualDisplay, !channel.removedFromBridge else {
                        await DisplayConfigCoordinator.shared.run {
                            created.destroy()
                        }
                        return
                    }
                    channel.virtualSerial = serialNum
                    channel.displaySession = created
                    channel.windowSnapbackCapturedForDisplayID = nil
                    await rearrangeAllVirtualDisplays()
                    scheduleWindowSnapbackRestore(for: channel, displayID: created.info.displayID)
                    appendDiagnosticLog(
                        "[link \(channel.linkID)] created virtual display \(created.info.displayID) (\(created.info.summary)) pos=\(positionSnapshot.rawValue) scale=\(scalePresetSnapshot.rawValue)",
                        source: "display"
                    )
                    NSLog("DeskMate: [link %llu] created virtual display %u (%@ serial=0x%08X) at %@ scale=%@",
                          channel.linkID, created.info.displayID, created.info.summary, serialNum, positionSnapshot.rawValue, scalePresetSnapshot.rawValue)
                } catch {
                    if powerPolicy.isCaptureSuspended {
                        channel.capturePausedForSystemState = true
                        channel.captureRetryCount = 0
                        channel.captureError = nil
                        return
                    }
                    let maxVirtualDisplayRetries = 3
                    let reason = "DISPLAY_CREATE_FAILED: 虚拟显示器创建失败：\(error)"
                    appendDiagnosticLog("[link \(channel.linkID)] \(reason)", source: "display")
                    if channel.captureWanted && videoEnabled && channel.videoEnabled && !channel.removedFromBridge &&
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
        if powerPolicy.isCaptureSuspended {
            if channel.captureWanted && videoEnabled && !channel.removedFromBridge {
                channel.capturePausedForSystemState = true
            }
            channel.captureError = nil
            return
        }
        let captureFrameRate = Self.effectiveFrameRate(
            negotiatedRawHz: negotiatedRawHz,
            explicitFrameRate: options.frameRateExplicit ? options.frameRate : nil,
            fallbackHz: targetFrameRate(for: channel),
            sourceDisplayRefreshHz: displaySession.info.refreshRate
        )
        let startQualityRevision = channel.lastQualityRevision
        let startQualityPreset = channel.qualityPreset
        let startMaxBitrateMbps = channel.maxBitrateMbps
        let startColorProfileRevision = channel.lastColorProfileRevision
        let startColorProfileMode = channel.colorProfileMode
        let startDynamicRangeRaw = channel.requestedDynamicRangeRaw
        let startDynamicRangeMode = channel.requestedDynamicRangeMode
        let startForceFallback8Bit = channel.unknownDynamicRangeFallback
        let isDeskMateVirtualDisplay = !isMirrorMode && displaySession.info.createdByUs
        let useHostP010FallbackLatch = Self.shouldApplyHostP010FallbackLatch(
            hostLatchActive: hostP010VirtualDisplayFallbackLatched,
            isDeskMateVirtualDisplay: isDeskMateVirtualDisplay,
            isMirrorMode: isMirrorMode,
            requestedDynamicRangeMode: startDynamicRangeMode
        )
        let effectiveFallbackLatch = channel.runtimeMain10FallbackLatched || useHostP010FallbackLatch
        // Before the client sends its first SetColorProfile (revision == 0), honor
        // negotiated P010 with SDR 10-bit (matching Windows Host) so we avoid a
        // spurious P010 -> NV12 -> P010 double-reconfigure race — unless this host
        // already latched a P010 virtual-display stall fallback.
        let initialCaptureDynamicRangeMode: DynamicRangeMode = (
            startColorProfileRevision == 0 &&
            capturePixelFormat == .p010 &&
            captureCodec == "hevc" &&
            !effectiveFallbackLatch &&
            !startForceFallback8Bit
        ) ? .sdr10Bit : startDynamicRangeMode
        let boundLinkID = channel.linkID
        let boundBridgeHandle = self.bridgeHandle
        weak var weakPipeline: CapturePipeline?
        let effectiveForceFallback8Bit = startForceFallback8Bit || effectiveFallbackLatch
        let pipeline = CapturePipeline(
            displayID: displaySession.info.displayID,
            width: captureWidth,
            height: captureHeight,
            frameRate: captureFrameRate,
            codec: captureCodec,
            qualityPreset: startQualityPreset,
            maxBitrateMbps: startMaxBitrateMbps,
            negotiatedPixelFormat: capturePixelFormat,
            colorProfileMode: startColorProfileMode,
            dynamicRangeMode: initialCaptureDynamicRangeMode,
            forceFallback8Bit: effectiveForceFallback8Bit,
            idleFrameRatePolicy: idleFrameRatePolicy,
            keyframeRequestIDProvider: isDryRun ? nil : { [weak self, weak boundBridgeHandle] in
                let handle = boundBridgeHandle ?? self?.bridgeHandle
                return handle?.withBridge { ptr in
                    dm_bridge_keyframe_request_id_for_link(ptr, boundLinkID)
                } ?? 0
            },
            onColorConfigChanged: { [weak self, weak channel] appliedConfig, runtimeMain10Fallback, appliedRevision in
                Task { @MainActor [weak self, weak channel] in
                    guard let self, let channel else { return }
                    guard let expected = weakPipeline, channel.capture === expected else { return }
                    guard ColorProfileAckRetryPolicy.shouldAcceptCallback(
                        appliedRevision: appliedRevision,
                        currentRevision: channel.lastColorProfileRevision
                    ) else {
                        return
                    }
                    channel.resolvedColorConfig = appliedConfig
                    channel.effectiveColorSpace = appliedConfig.effectiveColorSpace
                    channel.activeCapturePixelFormat = appliedConfig.pixelFormat
                    latchMain10FallbackIfNeeded(
                        channel: channel,
                        pixelFormat: appliedConfig.pixelFormat,
                        triggered: runtimeMain10Fallback,
                        startDynamicRange: initialCaptureDynamicRangeMode
                    )
                    if channel.linkID > 0 {
                        _ = self.withBridge { bridge in
                            let ackRevision = appliedRevision > 0 ? appliedRevision : channel.lastColorProfileRevision
                            self.sendColorProfileAck(appliedConfig, revision: ackRevision, for: channel, bridge: bridge)
                            self.requestNv12DowngradeIfNeeded(for: channel, bridge: bridge, appliedConfig: appliedConfig)
                        }
                    }
                    self.syncWindow()
                }
            },
            onFrame: { [weak self, weak boundBridgeHandle] frame, capturedToken in
                guard !isDryRun else { return }
                self?.submit(
                    frame,
                    linkID: boundLinkID,
                    bridgeHandle: boundBridgeHandle,
                    sourcePipeline: weakPipeline,
                    expectedEncoderToken: capturedToken
                )
            },
            onFailure: { [weak self, weak channel] message, recoverable in
                Task { @MainActor [weak self, weak channel] in
                    guard let self, let channel else { return }
                    guard let expected = weakPipeline, channel.capture === expected else {
                        NSLog("DeskMate: [link %llu] ignoring late capture failure from detached pipeline: %@",
                              channel.linkID, message)
                        return
                    }
                    if self.powerPolicy.isCaptureSuspended {
                        NSLog("DeskMate: [link %llu] suppressing capture failure while system capture is suspended: %@",
                              channel.linkID, message)
                        channel.capturePausedForSystemState = true
                        channel.cancelCaptureRecoveryTask(resetRetry: true)
                        self.stopCapture(for: channel, destroyAutoDisplay: false)
                        return
                    }
                    if recoverable {
                        if message.hasPrefix(FirstFrameWatchdogPolicy.p010StallPrefix) {
                            channel.runtimeMain10FallbackLatched = true
                            if channel.displaySession?.info.createdByUs == true && channel.workMode != 3 {
                                self.hostP010VirtualDisplayFallbackLatched = true
                                NSLog("DeskMate: latched host-wide P010->NV12 fallback for DeskMate virtual displays")
                            }
                        }
                        self.scheduleCaptureRecovery(for: channel, reason: message)
                    } else {
                        channel.captureError = message
                        self.fail(message)
                    }
                }
            }
        )
        guard channel.captureGeneration == startGen,
              channel.captureWanted, videoEnabled, channel.videoEnabled, !channel.removedFromBridge else {
            return
        }
        weakPipeline = pipeline
        let startTicket = CaptureLifecyclePolicy.beginStart(
            generation: startGen,
            inFlight: &channel.inFlightCapture,
            pipeline: pipeline
        )
        defer {
            if channel.inFlightCapture === pipeline {
                channel.inFlightCapture = nil
            }
        }
        do {
            try await pipeline.start()
            if powerPolicy.isCaptureSuspended {
                if channel.inFlightCapture === pipeline {
                    channel.inFlightCapture = nil
                }
                await pipeline.stop()
                if channel.captureGeneration == startGen &&
                   channel.captureWanted && videoEnabled && channel.videoEnabled && !channel.removedFromBridge {
                    channel.capturePausedForSystemState = true
                }
                channel.cancelCaptureRecoveryTask(resetRetry: true)
                return
            }
            guard channel.captureGeneration == startGen,
                  channel.captureWanted, videoEnabled, channel.videoEnabled, !channel.removedFromBridge else {
                if channel.inFlightCapture === pipeline {
                    channel.inFlightCapture = nil
                }
                await pipeline.stop()
                if !channel.captureWanted, let existing = channel.displaySession, existing.info.createdByUs {
                    scheduleDestroyDisplay(for: channel)
                }
                return
            }
            if let earlyFailure = pipeline.currentFailure() {
                if channel.inFlightCapture === pipeline {
                    channel.inFlightCapture = nil
                }
                await pipeline.stop()
                guard channel.captureGeneration == startGen else { return }
                if powerPolicy.isCaptureSuspended {
                    channel.capturePausedForSystemState = true
                    channel.captureRetryCount = 0
                    channel.captureError = nil
                } else {
                    scheduleCaptureRecovery(for: channel, reason: earlyFailure)
                }
                return
            }
            let commitAction = CaptureLifecyclePolicy.finishStart(
                ticket: startTicket,
                currentGeneration: channel.captureGeneration,
                isAllowed: !powerPolicy.isCaptureSuspended &&
                    channel.captureWanted && videoEnabled && channel.videoEnabled && !channel.removedFromBridge,
                active: &channel.capture,
                inFlight: &channel.inFlightCapture,
                pipeline: pipeline
            )
            guard case .commit(let previousPipeline) = commitAction else {
                await pipeline.stop()
                return
            }
            if let previousPipeline {
                previousPipeline.requestStop()
                Task { await previousPipeline.stop() }
            }
            let appliedConfig = pipeline.activeColorConfig
            channel.cancelCaptureRecoveryTask()
            channel.captureRetryCount = 0
            channel.capturePausedForSystemState = false
            channel.resolvedColorConfig = appliedConfig
            channel.effectiveColorSpace = appliedConfig.effectiveColorSpace
            channel.activeCaptureFrameRate = captureFrameRate
            channel.activeCapturePixelFormat = appliedConfig.pixelFormat
            channel.captureError = nil
            latchMain10FallbackIfNeeded(
                channel: channel,
                pixelFormat: appliedConfig.pixelFormat,
                triggered: pipeline.didTriggerRuntimeMain10Fallback(),
                startDynamicRange: initialCaptureDynamicRangeMode
            )
            if channel.linkID > 0 {
                _ = withBridge { bridge in
                    var livePresetRaw: Int32 = 0
                    var liveMaxMbpsRaw: Int32 = 0
                    var liveQualityRev: UInt64 = 0
                    if dm_bridge_quality_state_for_link(bridge, channel.linkID, &livePresetRaw, &liveMaxMbpsRaw, &liveQualityRev) != 0,
                       liveQualityRev != channel.lastQualityRevision {
                        channel.lastQualityRevision = liveQualityRev
                        channel.qualityPreset = StreamQualityPreset(rawValue: livePresetRaw) ?? .standard
                        channel.maxBitrateMbps = Int(max(0, liveMaxMbpsRaw))
                    }
                    var liveColorModeRaw: Int32 = 0
                    var liveDynamicRangeRaw: Int32 = 0
                    var liveColorRev: UInt64 = 0
                    if dm_bridge_color_profile_state_for_link(bridge, channel.linkID, &liveColorModeRaw, &liveDynamicRangeRaw, &liveColorRev) != 0,
                       liveColorRev != channel.lastColorProfileRevision {
                        channel.lastColorProfileRevision = liveColorRev
                        if let pendingAck = channel.pendingColorProfileAck, pendingAck.revision < liveColorRev {
                            channel.pendingColorProfileAck = nil
                        }
                        channel.runtimeMain10FallbackLatched = false
                        channel.colorProfileMode = ColorProfileMode(rawValue: liveColorModeRaw) ?? .auto
                        channel.requestedDynamicRangeRaw = liveDynamicRangeRaw
                        let decoded = ResolvedStreamColorConfig.decodeDynamicRangeMode(liveDynamicRangeRaw)
                        channel.requestedDynamicRangeMode = decoded.mode
                        channel.unknownDynamicRangeFallback = decoded.unknownFallback8Bit
                    }
                }
            }
            let syncPlan = StartupConfigSyncPlan.evaluate(
                startQualityRevision: startQualityRevision,
                currentQualityRevision: channel.lastQualityRevision,
                startQualityPreset: startQualityPreset,
                currentQualityPreset: channel.qualityPreset,
                startMaxBitrateMbps: startMaxBitrateMbps,
                currentMaxBitrateMbps: channel.maxBitrateMbps,
                startColorProfileRevision: startColorProfileRevision,
                currentColorProfileRevision: channel.lastColorProfileRevision,
                startColorProfileMode: startColorProfileMode,
                currentColorProfileMode: channel.colorProfileMode,
                startDynamicRangeRaw: startDynamicRangeRaw,
                currentDynamicRangeRaw: channel.requestedDynamicRangeRaw,
                startDynamicRangeMode: startDynamicRangeMode,
                currentDynamicRangeMode: channel.requestedDynamicRangeMode,
                startForceFallback8Bit: startForceFallback8Bit,
                currentForceFallback8Bit: channel.unknownDynamicRangeFallback
            )
            if channel.linkID > 0 {
                _ = withBridge { bridge in
                    if syncPlan.shouldSendInitialAck {
                        sendColorProfileAck(appliedConfig, revision: channel.lastColorProfileRevision, for: channel, bridge: bridge)
                    }
                    requestNv12DowngradeIfNeeded(for: channel, bridge: bridge, appliedConfig: appliedConfig)
                }
            }
            if syncPlan.qualityChanged {
                pipeline.updateStreamQuality(
                    preset: channel.qualityPreset,
                    maxBitrateMbps: channel.maxBitrateMbps
                )
            }
            if syncPlan.colorChanged {
                let replayedOnBridge = channel.linkID > 0 && withBridge { bridge in
                    applyPendingOrIncomingColorProfile(
                        for: channel,
                        bridge: bridge,
                        dynamicRangeRaw: syncPlan.dynamicRangeRawToReplay
                    )
                } != nil
                if !replayedOnBridge {
                    let syncedConfig = pipeline.updateColorProfile(
                        mode: channel.colorProfileMode,
                        dynamicRangeMode: channel.requestedDynamicRangeMode,
                        forceFallback8Bit: channel.unknownDynamicRangeFallback
                    )
                    channel.resolvedColorConfig = syncedConfig
                    channel.effectiveColorSpace = syncedConfig.effectiveColorSpace
                    channel.activeCapturePixelFormat = syncedConfig.pixelFormat
                }
            }
            pipeline.requestKeyframe()
            channel.lastAppliedAllocatedBitrateKbps = 0
            channel.lastAppliedPresetQuality = nil
            applyPerformanceAndPriorityAllocations()
            appendDiagnosticLog(
                "[link \(channel.linkID)] capture started display=\(displaySession.info.displayID) \(captureWidth)x\(captureHeight)@\(String(format: "%.2f", captureFrameRate)) \(captureCodec) \(appliedConfig.diagnosticLabel)",
                source: "capture"
            )
            NSLog("DeskMate: [link %llu] capture started on display %u (%@) at %dx%d@%.2f %@ %@",
                  channel.linkID, displaySession.info.displayID, displaySession.info.summary,
                  captureWidth, captureHeight, captureFrameRate, captureCodec,
                  appliedConfig.diagnosticLabel)
            syncWindow()
        } catch is CancellationError {
            await pipeline.stop()
            return
        } catch {
            if channel.captureGeneration != startGen {
                await pipeline.stop()
                return
            }
            if powerPolicy.isCaptureSuspended {
                channel.capturePausedForSystemState = true
                channel.cancelCaptureRecoveryTask(resetRetry: true)
                return
            }
            let reason = "capture start failed: \(error)"
            appendDiagnosticLog("[link \(channel.linkID)] \(reason)", source: "capture")
            if channel.captureWanted && videoEnabled && channel.videoEnabled && !channel.removedFromBridge && cachedScreenPermission {
                scheduleCaptureRecovery(for: channel, reason: reason)
            } else {
                channel.captureError = reason
                fail(reason)
            }
        }
    }

    @MainActor
    func scheduleCaptureRecovery(for channel: DeviceChannel, reason: String) {
        guard channel.captureWanted, videoEnabled, channel.videoEnabled, !channel.removedFromBridge else { return }
        if powerPolicy.isCaptureSuspended {
            NSLog("DeskMate: [link %llu] capture paused for system lock/display sleep (%@); skipping retry storm",
                  channel.linkID, reason)
            let (oldPipeline, inFlightPipeline) = CaptureLifecyclePolicy.cancelAndBumpGeneration(
                generation: &channel.captureGeneration,
                active: &channel.capture,
                inFlight: &channel.inFlightCapture
            )
            oldPipeline?.requestStop()
            inFlightPipeline?.requestStop()
            channel.activeCaptureFrameRate = 0
            channel.liveFps = 0
            channel.capturePausedForSystemState = true
            channel.captureRetryCount = 0
            channel.captureError = nil
            if oldPipeline != nil || inFlightPipeline != nil {
                Task {
                    if let oldPipeline {
                        await oldPipeline.stop()
                    }
                    if let inFlightPipeline, inFlightPipeline !== oldPipeline {
                        await inFlightPipeline.stop()
                    }
                }
            }
            return
        }
        if channel.captureRecoveryTask != nil { return }

        let (oldPipeline, inFlightPipeline) = CaptureLifecyclePolicy.cancelAndBumpGeneration(
            generation: &channel.captureGeneration,
            active: &channel.capture,
            inFlight: &channel.inFlightCapture
        )
        oldPipeline?.requestStop()
        inFlightPipeline?.requestStop()
        channel.activeCaptureFrameRate = 0
        channel.liveFps = 0
        channel.captureRetryCount += 1
        let attempt = channel.captureRetryCount
        let delaySeconds = FirstFrameWatchdogPolicy.recoveryDelaySeconds(reason: reason, attempt: attempt)

        appendDiagnosticLog(
            "[link \(channel.linkID)] capture interrupted (\(reason)); scheduling reinit #\(attempt) in \(String(format: "%.2f", delaySeconds))s",
            source: "capture"
        )
        NSLog("DeskMate: [link %llu] capture interrupted (%@); scheduling reinit #%d in %.2fs",
              channel.linkID, reason, attempt, delaySeconds)

        channel.captureRecoveryTask = Task { @MainActor [weak self, weak channel] in
            if let oldPipeline {
                await oldPipeline.stop()
            }
            if let inFlightPipeline, inFlightPipeline !== oldPipeline {
                await inFlightPipeline.stop()
            }
            try? await Task.sleep(nanoseconds: UInt64(delaySeconds * 1_000_000_000))
            guard let self, let channel, !Task.isCancelled else { return }
            channel.captureRecoveryTask = nil
            if self.powerPolicy.isCaptureSuspended {
                channel.capturePausedForSystemState = true
                return
            }
            guard channel.captureWanted, videoEnabled, channel.videoEnabled, !channel.removedFromBridge,
                  self.cachedScreenPermission else { return }
            await self.startCaptureIfNeeded(for: channel)
        }
        syncWindow()
    }

    @MainActor
    func captureWindowSnapbackBeforeDestroy(
        for channel: DeviceChannel,
        session: DisplaySession,
        wasExtended: Bool? = nil
    ) async {
        if !channel.deviceID.isEmpty {
            windowSnapback.cancelPendingRestore(for: channel.deviceID)
        }
        let isExtended = wasExtended ?? (channel.workMode == 1)
        guard windowSnapbackEnabled, isExtended, !channel.deviceID.isEmpty, session.info.createdByUs else {
            return
        }
        guard channel.windowSnapbackCapturedForDisplayID != session.info.displayID else {
            return
        }
        channel.windowSnapbackCapturedForDisplayID = session.info.displayID
        await windowSnapback.captureFinalSnapshotAsync(deviceId: channel.deviceID, displayID: session.info.displayID)
    }

    @MainActor
    func scheduleWindowSnapbackRestore(for channel: DeviceChannel, displayID: CGDirectDisplayID) {
        guard windowSnapbackEnabled, channel.workMode == 1, !channel.deviceID.isEmpty,
              !channel.removedFromBridge, !powerPolicy.isCaptureSuspended else {
            return
        }
        let targetDeviceID = channel.deviceID
        let targetLinkID = channel.linkID
        windowSnapback.scheduleRestore(deviceId: targetDeviceID, displayID: displayID, delaySeconds: 0.60) { [weak self] in
            guard let self else { return false }
            return DispatchQueue.main.sync { [weak self] in
                guard let self, self.serviceRunning, self.windowSnapbackEnabled,
                      !self.powerPolicy.isCaptureSuspended else { return false }
                guard let liveChannel = self.channels[targetLinkID],
                      !liveChannel.removedFromBridge,
                      liveChannel.workMode == 1,
                      liveChannel.deviceID == targetDeviceID,
                      liveChannel.displaySession?.info.displayID == displayID else {
                    return false
                }
                return true
            }
        }
    }

    @MainActor
    func scheduleDestroyDisplay(for channel: DeviceChannel) {
        channel.destroyDisplayTask?.cancel()
        channel.destroyDisplayTask = Task { @MainActor [weak self, channel] in
            defer {
                if !Task.isCancelled {
                    self?.stoppingChannels.removeAll { $0 === channel }
                }
            }
            try? await Task.sleep(nanoseconds: 2_000_000_000)
            guard !Task.isCancelled, !channel.captureWanted,
                  let existing = channel.displaySession, existing.info.createdByUs else { return }
            await self?.captureWindowSnapbackBeforeDestroy(for: channel, session: existing)
            guard !Task.isCancelled, !channel.captureWanted,
                  channel.displaySession?.info.displayID == existing.info.displayID else { return }
            channel.displaySession = nil
            channel.virtualSerial = 0
            self?.appendDiagnosticLog(
                "[link \(channel.linkID)] destroying auto-created virtual display \(existing.info.displayID)",
                source: "display"
            )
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
        if destroyAutoDisplay && !channel.deviceID.isEmpty {
            windowSnapback.cancelPendingRestore(for: channel.deviceID)
        }
        let (pipeline, inFlightPipeline) = CaptureLifecyclePolicy.cancelAndBumpGeneration(
            generation: &channel.captureGeneration,
            active: &channel.capture,
            inFlight: &channel.inFlightCapture
        )
        pipeline?.requestStop()
        inFlightPipeline?.requestStop()
        channel.activeCaptureFrameRate = 0
        channel.liveFps = 0
        channel.cancelDestroyDisplayTask()
        channel.cancelCaptureRecoveryTask()
        channel.captureRetryCount = 0
        let destroyNow = destroyAutoDisplay && immediate
        let previousStopTask = channel.captureStopTask
        let retainedChannel: DeviceChannel? = destroyAutoDisplay ? channel : nil
        let stopTask = Task { @MainActor [weak self, weak channel] in
            var keepChannelAlive = retainedChannel
            var scheduledDelayedDestroy = false
            defer {
                if !scheduledDelayedDestroy, let ch = keepChannelAlive ?? channel {
                    self?.stoppingChannels.removeAll { $0 === ch }
                }
                keepChannelAlive = nil
            }
            if let previousStopTask {
                await previousStopTask.value
            }
            if let pipeline {
                await pipeline.stop()
            }
            if let inFlightPipeline, inFlightPipeline !== pipeline {
                await inFlightPipeline.stop()
            }
            guard let self, let channel = keepChannelAlive ?? channel else { return }
            if destroyNow, let existing = channel.displaySession, existing.info.createdByUs {
                await self.captureWindowSnapbackBeforeDestroy(for: channel, session: existing)
                if channel.displaySession?.info.displayID == existing.info.displayID {
                    channel.displaySession = nil
                    channel.virtualSerial = 0
                    appendDiagnosticLog(
                        "[link \(channel.linkID)] immediately destroying auto-created virtual display \(existing.info.displayID)",
                        source: "display"
                    )
                    NSLog("DeskMate: [link %llu] immediately destroying auto-created virtual display %u",
                          channel.linkID, existing.info.displayID)
                    await DisplayConfigCoordinator.shared.run {
                        existing.destroy()
                    }
                    await self.rearrangeAllVirtualDisplays()
                }
            } else if destroyAutoDisplay && !immediate && !channel.captureWanted,
                      let existing = channel.displaySession, existing.info.createdByUs {
                await self.captureWindowSnapbackBeforeDestroy(for: channel, session: existing)
                if !channel.captureWanted && channel.displaySession?.info.displayID == existing.info.displayID {
                    self.scheduleDestroyDisplay(for: channel)
                    scheduledDelayedDestroy = true
                }
            }
            self.syncWindow()
        }
        channel.captureStopTask = stopTask
    }

    func submit(
        _ frame: EncodedFrame,
        linkID: UInt64,
        bridgeHandle boundBridgeHandle: BridgeHandle?,
        sourcePipeline: CapturePipeline?,
        expectedEncoderToken: UInt64
    ) {
        guard let handle = boundBridgeHandle ?? self.bridgeHandle, linkID > 0, let sourcePipeline else { return }
        let seconds = CMTimeGetSeconds(frame.presentationTime)
        let ptsUs = seconds.isFinite && seconds >= 0
            ? UInt64(seconds * 1_000_000)
            : DispatchTime.now().uptimeNanoseconds / 1_000
        let submitRc = handle.withBridge { bridge -> Int32 in
            frame.annexB.withUnsafeBytes { raw -> Int32 in
                guard let base = raw.bindMemory(to: UInt8.self).baseAddress else { return -1 }
                return dm_bridge_submit_video_for_link(
                    bridge,
                    linkID,
                    base,
                    frame.annexB.count,
                    ptsUs,
                    frame.keyframe ? 1 : 0
                )
            }
        } ?? -1
        if submitRc == -2, !frame.keyframe {
            sourcePipeline.requestKeyframeForBacklog(expectedEncoderToken: expectedEncoderToken)
        }
    }

    private func stopAndClearCapturePipeline(for channel: DeviceChannel) async {
        let (oldPipeline, inFlightPipeline) = CaptureLifecyclePolicy.cancelAndBumpGeneration(
            generation: &channel.captureGeneration,
            active: &channel.capture,
            inFlight: &channel.inFlightCapture
        )
        oldPipeline?.requestStop()
        inFlightPipeline?.requestStop()
        channel.activeCaptureFrameRate = 0
        if let oldPipeline {
            await oldPipeline.stop()
        }
        if let inFlightPipeline, inFlightPipeline !== oldPipeline {
            await inFlightPipeline.stop()
        }
    }

    private func destroyAutoVirtualDisplayIfOwned(
        for channel: DeviceChannel,
        previousMode: Int32
    ) async {
        guard let oldSession = channel.displaySession else { return }
        if oldSession.info.createdByUs {
            await captureWindowSnapbackBeforeDestroy(
                for: channel,
                session: oldSession,
                wasExtended: previousMode == 1
            )
        }
        channel.displaySession = nil
        if oldSession.info.createdByUs {
            await DisplayConfigCoordinator.shared.run { oldSession.destroy() }
            await rearrangeAllVirtualDisplays()
        }
    }

    private func requestNv12DowngradeIfNeeded(
        for channel: DeviceChannel,
        bridge: OpaquePointer,
        appliedConfig: ResolvedStreamColorConfig
    ) {
        let useHostP010Fallback = Self.shouldApplyHostP010FallbackLatch(
            hostLatchActive: hostP010VirtualDisplayFallbackLatched,
            isDeskMateVirtualDisplay: channel.workMode != 3 && (channel.displaySession?.info.createdByUs == true),
            isMirrorMode: channel.workMode == 3,
            requestedDynamicRangeMode: channel.requestedDynamicRangeMode
        )
        guard appliedConfig.pixelFormat == .nv12,
              channel.lastColorProfileRevision > 0 || channel.runtimeMain10FallbackLatched || useHostP010Fallback,
              dm_bridge_negotiated_pixel_format_for_link(bridge, channel.linkID) == StreamPixelFormat.p010.rawValue,
              dm_bridge_is_reconfiguring_for_link(bridge, channel.linkID) == 0 else { return }
        _ = dm_bridge_request_pixel_format_for_link(
            bridge,
            channel.linkID,
            StreamPixelFormat.nv12.rawValue
        )
    }
}
