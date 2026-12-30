import AppKit
import Combine
import CoreGraphics
import Foundation

// Phase 1B real macOS backend ABI v2 shim wrapping `apps/macos-host` `AppController`
// in headless embedded mode (no legacy SwiftUI window, no duplicate NSStatusItem,
// never takes over `NSApplication.run()`).

private func writeCStringReal<T>(_ text: String, into tuple: inout T) {
    withUnsafeMutableBytes(of: &tuple) { raw in
        raw.initializeMemory(as: UInt8.self, repeating: 0)
        guard raw.count > 0 else { return }
        let bytes = Array(text.utf8)
        let copyLen = min(bytes.count, raw.count - 1)
        for i in 0..<copyLen {
            raw[i] = bytes[i]
        }
    }
}

private func nowMillisReal() -> UInt64 {
    UInt64(max(0.0, Date().timeIntervalSince1970 * 1000.0))
}

private func runOnMainSync<T>(_ body: () -> T) -> T {
    if Thread.isMainThread {
        return body()
    }
    return DispatchQueue.main.sync(execute: body)
}

private func parsePosition(_ raw: String?) -> DisplayPosition? {
    guard let raw = raw?.trimmingCharacters(in: .whitespacesAndNewlines).lowercased() else {
        return nil
    }
    return DisplayPosition(rawValue: raw)
}

private func parseScalePreset(_ raw: String?) -> DisplayScalePreset? {
    guard let raw else { return nil }
    switch raw {
    case "largerText", "large": return .largerText
    case "standard", "default": return .standard
    case "moreSpace", "sharp": return .moreSpace
    default: return DisplayScalePreset(rawValue: raw)
    }
}

private final class EmbeddedMacBackend {
    private let lock = NSLock()
    private let updateNotifier = SystemUpdateNotifier()
    private var controller: AppController?
    private var cancellables = Set<AnyCancellable>()
    private var eventCallback: DmHostEventCallback?
    private var eventUserData: UnsafeMutableRawPointer?
    private var perfTimer: Timer?
    private var thermalObserver: NSObjectProtocol?
    private var inFlightCallbacks: Int = 0
    private var revision: UInt64 = 1
    private var lastSentLogRevision: UInt64 = 0
    private var cachedJsonBytes: [UInt8] = Array("{\"schema_version\":2,\"revision\":1}".utf8) + [0]
    private var cachedDisplays: [TopologyDisplayItem] = []

    init() {
        runOnMainSync {
            let ctrl = AppController(options: HostOptions())
            self.controller = ctrl
            updateNotifier.onOpenUpdate = { [weak self] in
                self?.emitEvent(kind: DmHostEventKind(DM_HOST_EVENT_OPEN_UPDATE), code: 0, message: "")
            }
            updateNotifier.configureIfAvailable()
            ctrl.updateManager.onNewVersionToNotify = { [weak self] version, notes, completion in
                guard let self else {
                    completion(false)
                    return
                }
                self.updateNotifier.postNewVersionNotification(version: version, notes: notes, completion: completion)
            }
            ctrl.startEmbedded()

            // Capture initial snapshot synchronously.
            let initial = ctrl.windowModel.state
            self.storeSnapshot(initial, notifyDirty: false)

            // Observe real `HostWindowModel.$state` updates from Bridge, Display, Capture, LAN, Update.
            ctrl.windowModel.$state
                .sink { [weak self] next in
                    self?.storeSnapshot(next, notifyDirty: true)
                }
                .store(in: &self.cancellables)

            // Observe clipboard toast events.
            ctrl.windowModel.$clipboardToastMessage
                .compactMap { $0 }
                .sink { [weak self] msg in
                    guard let self, let c = self.controller else { return }
                    self.emitEvent(
                        kind: DmHostEventKind(DM_HOST_EVENT_CLIPBOARD_TOAST),
                        code: c.windowModel.clipboardToastIsWarning ? 1 : 0,
                        message: msg
                    )
                }
                .store(in: &self.cancellables)

            // 1Hz real performance telemetry push (also flushes new diagnostic logs even when state is idle).
            self.perfTimer = Timer.scheduledTimer(withTimeInterval: 1.0, repeats: true) { [weak self] _ in
                self?.emitRealPerfSampleIfActive()
                self?.flushDiagnosticLogsIfChanged()
            }
            // Refresh snapshot immediately on thermal state changes.
            self.thermalObserver = NotificationCenter.default.addObserver(
                forName: ProcessInfo.thermalStateDidChangeNotification,
                object: nil,
                queue: .main
            ) { [weak self] _ in
                guard let self, let ctrl = self.controller else { return }
                self.storeSnapshot(ctrl.windowModel.state, notifyDirty: true)
            }
        }
    }

    private func emitRealPerfSampleIfActive() {
        guard let ctrl = self.controller else { return }
        let payload = ctrl.currentPerformanceSamplePayload(preferredLinkID: nil)
        guard payload.sample.connected else { return }

        lock.lock()
        guard let cb = eventCallback else {
            lock.unlock()
            return
        }
        let ud = eventUserData
        inFlightCallbacks += 1
        lock.unlock()

        var event = DmHostEvent()
        event.kind = DmHostEventKind(DM_HOST_EVENT_PERF_SAMPLE)
        event.code = UInt32(truncatingIfNeeded: payload.activeLinkID ?? 0)
        event.timestamp_ms = nowMillisReal()
        event.perf.timestamp_ms = event.timestamp_ms
        event.perf.fps = Float(payload.sample.fps)
        event.perf.bitrate_mbps = Float(payload.sample.bitrateMbps)
        event.perf.encode_ms = Float(payload.sample.encodeAvgMs)
        event.perf.rtt_ms = Float(payload.sample.rttMs)
        event.perf.loss_pct = Float(payload.sample.lossPercent)
        withUnsafePointer(to: &event) { ptr in
            cb(ptr, ud)
        }

        lock.lock()
        inFlightCallbacks -= 1
        lock.unlock()
    }

    deinit {
        shutdown()
    }

    func shutdown() {
        clearEventCallback()
        runOnMainSync {
            self.perfTimer?.invalidate()
            self.perfTimer = nil
            if let obs = self.thermalObserver {
                NotificationCenter.default.removeObserver(obs)
                self.thermalObserver = nil
            }
            self.cancellables.removeAll()
            if let ctrl = self.controller {
                self.controller = nil
                ctrl.updateManager.onNewVersionToNotify = nil
                ctrl.stopEmbedded()
            }
        }
    }

    private func flushDiagnosticLogsIfChanged() {
        guard let ctrl = self.controller else { return }
        let logRev = ctrl.diagnosticLogRevision()
        lock.lock()
        let changed = (logRev != lastSentLogRevision)
        lock.unlock()
        if changed {
            storeSnapshot(ctrl.windowModel.state, notifyDirty: true)
        }
    }

    private func storeSnapshot(_ state: HostWindowState, notifyDirty: Bool) {
        let logSnap = self.controller?.diagnosticLogBuffer.snapshotWithRevision() ?? (revision: 0, lines: [])
        let rev: UInt64
        lock.lock()
        revision &+= 1
        rev = revision
        lastSentLogRevision = logSnap.revision
        lock.unlock()

        let bytes = RealBackendJson.serialize(state: state, revision: rev, recentLogs: logSnap.lines)
        lock.lock()
        cachedJsonBytes = bytes
        cachedDisplays = state.topologyDisplays
        lock.unlock()

        if notifyDirty {
            emitEvent(
                kind: DmHostEventKind(DM_HOST_EVENT_STATE_DIRTY),
                code: UInt32(truncatingIfNeeded: rev),
                message: "revision=\(rev)"
            )
        }
    }

    func setEventCallback(
        _ callback: DmHostEventCallback?,
        userData: UnsafeMutableRawPointer?
    ) -> DmHostStatus {
        lock.lock()
        eventCallback = callback
        eventUserData = userData
        let cleared = (callback == nil)
        lock.unlock()

        if cleared {
            waitForInFlightCallbacks()
        }
        return DmHostStatus(DM_HOST_OK)
    }

    func clearEventCallback() {
        lock.lock()
        eventCallback = nil
        eventUserData = nil
        lock.unlock()
        waitForInFlightCallbacks()
    }

    private func waitForInFlightCallbacks() {
        while true {
            lock.lock()
            let pending = inFlightCallbacks
            lock.unlock()
            if pending == 0 {
                break
            }
            Thread.sleep(forTimeInterval: 0.001)
        }
    }

    func getStateJson() -> (rev: UInt64, bytes: [UInt8]) {
        lock.lock()
        let out = (revision, cachedJsonBytes)
        lock.unlock()
        return out
    }

    func enumerateDisplays() -> [TopologyDisplayItem] {
        lock.lock()
        let cached = cachedDisplays
        lock.unlock()
        if !cached.isEmpty {
            return cached
        }
        return runOnMainSync {
            let items = DisplayInventory.snapshotTopologyDisplays(
                sessions: self.controller?.windowModel.state.activeSessions ?? []
            )
            self.lock.lock()
            self.cachedDisplays = items
            self.lock.unlock()
            return items
        }
    }

    func requestRefresh() -> DmHostStatus {
        DispatchQueue.main.async { [weak self] in
            guard let ctrl = self?.controller else { return }
            ctrl.refreshSnapshotFromBridge()
            ctrl.refreshPermissions(force: true)
            ctrl.invalidateDiagnosticReport()
            ctrl.syncWindow()
            let logRev = ctrl.diagnosticLogRevision()
            let needFlushLogs: Bool
            if let self {
                self.lock.lock()
                needFlushLogs = (logRev != self.lastSentLogRevision)
                self.lock.unlock()
                if needFlushLogs {
                    self.storeSnapshot(ctrl.windowModel.state, notifyDirty: false)
                }
            }
            let rev: UInt64
            if let self {
                self.lock.lock()
                rev = self.revision
                self.lock.unlock()
                self.emitEvent(
                    kind: DmHostEventKind(DM_HOST_EVENT_DISPLAYS_CHANGED),
                    code: 0,
                    message: "macOS real backend refreshed"
                )
                self.emitEvent(
                    kind: DmHostEventKind(DM_HOST_EVENT_STATE_DIRTY),
                    code: UInt32(truncatingIfNeeded: rev),
                    message: "revision=\(rev)"
                )
            }
        }
        return DmHostStatus(DM_HOST_OK)
    }

    func applyDisplayLayout(_ placements: [(displayID: UInt32, origin: CGPoint)]) -> DmHostStatus {
        DispatchQueue.main.async { [weak self] in
            guard let ctrl = self?.controller else { return }
            ctrl.applyDisplayLayout(placements)
            ctrl.syncWindow()
            self?.emitEvent(
                kind: DmHostEventKind(DM_HOST_EVENT_DISPLAYS_CHANGED),
                code: UInt32(truncatingIfNeeded: placements.count),
                message: "apply_display_layout count=\(placements.count)"
            )
        }
        return DmHostStatus(DM_HOST_OK)
    }

    private func execOnMain(_ work: @escaping (AppController) -> Void) -> DmHostStatus {
        DispatchQueue.main.async { [weak self] in
            if let ctrl = self?.controller {
                work(ctrl)
            }
        }
        return DmHostStatus(DM_HOST_OK)
    }

    func execCommand(id: String, argsJson: String) -> DmHostStatus {
        let parsed: [String: Any]
        if argsJson.isEmpty {
            parsed = [:]
        } else if let data = argsJson.data(using: .utf8),
                  let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any]
        {
            parsed = obj
        } else {
            return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
        }

        switch id {
        case "host.shutdown":
            shutdown()
            return DmHostStatus(DM_HOST_OK)

        // Other controller commands schedule work on the main queue.
        case "service.set_running":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { ctrl in
                ctrl.setServiceRunning(enabled)
                ctrl.syncWindow()
            }

        case "service.retry":
            return execOnMain { $0.retry() }

        case "service.set_auto_start":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setAutoStartService(enabled) }

        case "service.set_auto_connect_on_plug":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setAutoConnectOnPlug(enabled) }

        case "service.set_launch_at_login":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setLaunchAtLogin(enabled) }

        case "display.refresh", "displays.refresh":
            return requestRefresh()

        case "diagnostics.refresh":
            DispatchQueue.main.async { [weak self] in
                guard let self, let ctrl = self.controller else { return }
                self.lock.lock()
                let prevRev = self.revision
                self.lock.unlock()
                ctrl.refreshSnapshotFromBridge()
                ctrl.refreshPermissions(force: true)
                ctrl.invalidateDiagnosticReport()
                ctrl.syncWindow()
                self.lock.lock()
                let revUnchanged = (self.revision == prevRev)
                self.lock.unlock()
                if revUnchanged {
                    self.storeSnapshot(ctrl.windowModel.state, notifyDirty: true)
                }
            }
            return DmHostStatus(DM_HOST_OK)

        case "display.set_auto_virtual":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setAutoVirtual(enabled) }

        case "display.set_window_snapback":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setWindowSnapbackEnabled(enabled) }

        case "display.set_default_position":
            guard let pos = parsePosition(parsed["position"] as? String) else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setDefaultPosition(pos) }

        case "display.set_idle_fps_policy", "capture.set_idle_fps_policy":
            let mode = (parsed["mode"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
            let enabled = (parsed["enabled"] as? Bool) ?? true
            let idleFps = (parsed["idle_fps"] as? NSNumber)?.intValue ?? 60
            let policy: IdleFrameRatePolicy
            if mode == "auto" || idleFps == -2 {
                policy = .auto
            } else if !enabled || mode == "off" || idleFps == 0 {
                policy = .off
            } else if mode == "match_target" || idleFps == -1 {
                policy = .matchTarget
            } else {
                policy = .fixedClamped(idleFps)
            }
            return execOnMain { $0.setIdleFrameRatePolicy(policy) }

        case "perf.set_preset":
            guard let raw = parsed["preset"] as? String,
                  let preset = PerformancePreferencePreset(rawValue: raw.trimmingCharacters(in: .whitespacesAndNewlines).lowercased())
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setGlobalPerformancePreset(preset) }

        case "perf.set_device_preset":
            let deviceID = (parsed["device_id"] as? String) ?? ""
            let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value
            let preset: PerformancePreferencePreset?
            if let raw = parsed["preset"] as? String {
                let normalized = raw.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
                if normalized.isEmpty || normalized == "global" {
                    preset = nil
                } else {
                    guard let parsedPreset = PerformancePreferencePreset(rawValue: normalized) else {
                        return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
                    }
                    preset = parsedPreset
                }
            } else if parsed["preset"] is NSNull || parsed["preset"] == nil {
                preset = nil
            } else {
                return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
            }
            return execOnMain { $0.setDevicePerformancePreset(deviceID: deviceID, linkID: linkID, preset: preset) }

        case "session.set_priority_tier":
            let deviceID = (parsed["device_id"] as? String) ?? ""
            let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value
            guard let raw = parsed["priority"] as? String,
                  let tier = DevicePriorityTier(rawValue: raw.trimmingCharacters(in: .whitespacesAndNewlines).lowercased())
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setDevicePriorityTier(deviceID: deviceID, linkID: linkID, tier: tier) }

        case "capture.set_video_enabled":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setVideo(enabled) }

        case "capture.set_input_enabled":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setInput(enabled) }

        case "clipboard.set_sync_enabled":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setClipboardSyncEnabled(enabled) }

        case "session.select_link":
            guard let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.selectLink(linkID) }

        case "session.disconnect_link", "session.disconnect":
            guard let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.disconnectLink(linkID) }

        case "session.set_mirror_source":
            guard let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            let dispId = (parsed["display_id"] as? NSNumber)?.uint32Value
            DispatchQueue.main.async { [weak self] in
                Task { @MainActor in self?.controller?.setMirrorSourceDisplay(dispId, for: linkID) }
            }
            return DmHostStatus(DM_HOST_OK)

        case "session.set_position":
            guard let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value,
                  let pos = parsePosition(parsed["position"] as? String)
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setPosition(pos, for: linkID) }

        case "session.set_work_mode":
            guard let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value,
                  let mode = (parsed["mode"] as? NSNumber)?.int32Value
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in
                Task { @MainActor in self?.controller?.setWorkMode(mode, for: linkID) }
            }
            return DmHostStatus(DM_HOST_OK)

        case "session.set_scale_preset":
            guard let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value,
                  let preset = parseScalePreset(parsed["preset"] as? String)
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in
                Task { @MainActor in self?.controller?.setScalePreset(preset, for: linkID) }
            }
            return DmHostStatus(DM_HOST_OK)

        case "session.toggle_mic":
            guard let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.toggleLinkMic(linkID) }

        case "session.set_video_enabled":
            guard let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value,
                  let enabled = parsed["enabled"] as? Bool
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setLinkVideoEnabled(linkID, enabled) }

        case "session.set_input_enabled":
            guard let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value,
                  let enabled = parsed["enabled"] as? Bool
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setLinkInputEnabled(linkID, enabled) }

        case "session.switch_transport":
            guard let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value,
                  let target = parsed["target_transport"] as? String
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.switchLinkTransport(linkID, to: target) }

        case "device.connect_pending":
            guard let devId = parsed["device_id"] as? String else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.connectPendingDevice(devId) }

        case "device.reconnect":
            let devId = parsed["device_id"] as? String
            return execOnMain { $0.reconnectDevice(devId) }

        case "device.set_allowed":
            guard let devId = parsed["device_id"] as? String,
                  let allowed = parsed["allowed"] as? Bool
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setDeviceAllowed(id: devId, allowed: allowed) }

        case "device.set_manual_only":
            guard let devId = parsed["device_id"] as? String,
                  let manualOnly = parsed["manual_only"] as? Bool
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setDeviceManualConnectOnly(id: devId, manualOnly: manualOnly) }

        case "device.set_preferred_position":
            guard let devId = parsed["device_id"] as? String else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            let pos = parsePosition(parsed["position"] as? String)
            return execOnMain { $0.setDevicePreferredPosition(id: devId, position: pos) }

        case "device.rename":
            guard let devId = parsed["device_id"] as? String,
                  let name = parsed["name"] as? String
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.renameDevice(id: devId, name: name) }

        case "device.remove":
            guard let devId = parsed["device_id"] as? String else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.removeDevice(id: devId) }

        case "device.refresh":
            return execOnMain { $0.refreshPairedDevices() }

        case "lan.set_enabled":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setLanEnabled(enabled) }

        case "lan.select_ip":
            guard let ip = parsed["ip"] as? String else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.selectLanIp(ip) }

        case "lan.refresh_pairing":
            return execOnMain { ctrl in
                ctrl.refreshLanPairing()
                ctrl.syncWindow()
            }

        case "lan.clear_trusted":
            let ok = runOnMainSync { [weak self] () -> Bool in
                guard let ctrl = self?.controller else { return false }
                return ctrl.clearLanTrustedDevices()
            }
            return ok ? DmHostStatus(DM_HOST_OK) : DmHostStatus(DM_HOST_ERR_INTERNAL)

        case "usb_net.set_enabled":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setUsbNetEnabled(enabled) }

        case "usb_net.set_routing_mode":
            guard let raw = parsed["mode"] as? String,
                  let mode = UsbNetRoutingMode(rawValue: raw)
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setUsbNetRoutingMode(mode) }

        case "usb_net.install":
            return execOnMain { $0.installUsbNetHelper() }

        case "usb_net.uninstall":
            return execOnMain { $0.uninstallUsbNetHelper() }

        case "usb_net.reconnect":
            return execOnMain { $0.reconnectUsbNetHelper() }

        case "usb_net.retry_persist":
            return execOnMain { $0.retryUsbNetConfigPersistence() }

        case "audio.set_device_enabled":
            guard let devId = parsed["device_id"] as? String,
                  let enabled = parsed["enabled"] as? Bool
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setAudioDeviceEnabled(devId, enabled) }

        case "audio.set_mute_host":
            guard let muted = parsed["muted"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setAudioMuteHost(muted) }

        case "audio.set_auto_switch_mic":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setAutoSwitchDefaultInputForVirtualMic(enabled) }

        case "audio.install_virtual_mic", "mic.install_driver":
            let linkID = (parsed["auto_enable_link_id"] as? NSNumber)?.uint64Value
            return execOnMain { $0.installVirtualMicDriver(autoEnableLinkID: linkID) }

        case "audio.uninstall_virtual_mic", "mic.uninstall_driver":
            return execOnMain { $0.uninstallVirtualMicDriver() }

        case "touch.set_mode":
            guard let raw = parsed["mode"] as? String,
                  let mode = TouchInputMode(rawValue: raw)
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setTouchInputMode(mode) }

        case "touch.set_gesture_mode":
            guard let raw = parsed["mode"] as? String,
                  let mode = MultiFingerGestureMode(rawValue: raw)
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setMultiFingerGestureMode(mode) }

        case "touch.set_pointer_speed_gain":
            guard let gain = (parsed["gain"] as? NSNumber)?.doubleValue else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.setPointerSpeedGain(gain) }

        case "permission.open":
            let screen = (parsed["screen"] as? Bool) ?? true
            return execOnMain { $0.openPermission(screen: screen) }

        case "permission.request_accessibility":
            let reset = (parsed["reset_stale"] as? Bool) ?? false
            return execOnMain { $0.requestAccessibilityPermission(resetStale: reset) }

        case "update.check":
            let manual = (parsed["manual"] as? Bool) ?? true
            return execOnMain { $0.updateManager.checkForUpdates(manual: manual) }

        case "update.check_on_reopen":
            return execOnMain { $0.updateManager.checkForUpdatesIfThrottled(reason: "window_reopen") }

        case "update.skip":
            return execOnMain { $0.updateManager.skipAvailableVersion() }

        case "update.clear_skip":
            return execOnMain { $0.updateManager.clearSkippedVersion() }

        case "update.install":
            return execOnMain { $0.updateManager.downloadAndInstall() }

        case "update.set_auto_check":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            return execOnMain { $0.updateManager.setAutoCheckEnabled(enabled) }

        case "update.set_mirror_prefix":
            let prefix = (parsed["prefix"] as? String) ?? ""
            return execOnMain { $0.updateManager.setMirrorPrefix(prefix) }

        default:
            return DmHostStatus(DM_HOST_ERR_NOT_SUPPORTED)
        }
    }

    func emitEvent(kind: DmHostEventKind, code: UInt32, message: String) {
        lock.lock()
        guard let cb = eventCallback else {
            lock.unlock()
            return
        }
        let ud = eventUserData
        inFlightCallbacks += 1
        lock.unlock()

        var event = DmHostEvent()
        event.kind = kind
        event.code = code
        event.timestamp_ms = nowMillisReal()
        writeCStringReal(message, into: &event.message)
        withUnsafePointer(to: &event) { ptr in
            cb(ptr, ud)
        }

        lock.lock()
        inFlightCallbacks -= 1
        lock.unlock()
    }
}

@_cdecl("dm_host_abi_version")
public func dm_host_abi_version() -> UInt32 {
    UInt32(DM_HOST_FFI_ABI_VERSION)
}

@_cdecl("dm_host_create")
public func dm_host_create(
    _ outHandle: UnsafeMutablePointer<OpaquePointer?>?
) -> DmHostStatus {
    guard let outHandle else {
        return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
    }
    let instance = EmbeddedMacBackend()
    let raw = Unmanaged.passRetained(instance).toOpaque()
    outHandle.pointee = OpaquePointer(raw)
    return DmHostStatus(DM_HOST_OK)
}

private func unretainedInstance(_ handle: OpaquePointer) -> EmbeddedMacBackend {
    Unmanaged<EmbeddedMacBackend>.fromOpaque(UnsafeMutableRawPointer(handle)).takeUnretainedValue()
}

@_cdecl("dm_host_destroy")
public func dm_host_destroy(_ handle: OpaquePointer?) {
    guard let handle else { return }
    let instance = Unmanaged<EmbeddedMacBackend>.fromOpaque(UnsafeMutableRawPointer(handle)).takeRetainedValue()
    instance.shutdown()
}

@_cdecl("dm_host_set_event_callback")
public func dm_host_set_event_callback(
    _ handle: OpaquePointer?,
    _ callback: DmHostEventCallback?,
    _ userData: UnsafeMutableRawPointer?
) -> DmHostStatus {
    guard let handle else {
        return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
    }
    let instance = unretainedInstance(handle)
    return instance.setEventCallback(callback, userData: userData)
}

@_cdecl("dm_host_request_refresh")
public func dm_host_request_refresh(_ handle: OpaquePointer?) -> DmHostStatus {
    guard let handle else {
        return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
    }
    let instance = unretainedInstance(handle)
    return instance.requestRefresh()
}

@_cdecl("dm_host_enumerate_displays")
public func dm_host_enumerate_displays(
    _ handle: OpaquePointer?,
    _ outItems: UnsafeMutablePointer<DmDisplayInfo>?,
    _ outCap: Int,
    _ outLen: UnsafeMutablePointer<Int>?
) -> DmHostStatus {
    guard let handle else {
        return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
    }
    let instance = unretainedInstance(handle)
    let displays = instance.enumerateDisplays()
    let total = displays.count
    outLen?.pointee = total

    guard let outItems else {
        return DmHostStatus(DM_HOST_OK)
    }

    let writeCount = max(0, min(total, outCap))
    for i in 0..<writeCount {
        let d = displays[i]
        var entry = DmDisplayInfo()
        entry.id = d.id
        entry.is_primary = d.isPrimary ? 1 : 0
        entry.is_virtual = d.isVirtual ? 1 : 0
        entry.is_deskmate_virtual = d.isDeskMateVirtual ? 1 : 0
        entry.x = d.x
        entry.y = d.y
        entry.width = d.width
        entry.height = d.height
        let scale: Double = (d.width > 0 && d.pixelWidth > 0) ? Double(d.pixelWidth) / d.width : 1.0
        entry.scale = scale.isFinite && scale > 0.1 ? scale : 1.0
        writeCStringReal(d.name, into: &entry.name)
        outItems[i] = entry
    }

    return outCap < total ? DmHostStatus(DM_HOST_ERR_BUFFER_TOO_SMALL) : DmHostStatus(DM_HOST_OK)
}

@_cdecl("dm_host_apply_display_layout")
public func dm_host_apply_display_layout(
    _ handle: OpaquePointer?,
    _ items: UnsafePointer<DmDisplayPlacement>?,
    _ count: Int
) -> DmHostStatus {
    guard let handle else {
        return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
    }
    if count < 0 || (count > 0 && items == nil) {
        return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
    }
    var placements: [(displayID: UInt32, origin: CGPoint)] = []
    if let items, count > 0 {
        placements.reserveCapacity(count)
        for i in 0..<count {
            let p = items[i]
            placements.append((displayID: p.display_id, origin: CGPoint(x: Double(p.origin_x), y: Double(p.origin_y))))
        }
    }
    let instance = unretainedInstance(handle)
    return instance.applyDisplayLayout(placements)
}

@_cdecl("dm_host_get_state_json")
public func dm_host_get_state_json(
    _ handle: OpaquePointer?,
    _ outBuf: UnsafeMutablePointer<CChar>?,
    _ outCap: Int,
    _ outLen: UnsafeMutablePointer<Int>?,
    _ outRevision: UnsafeMutablePointer<UInt64>?
) -> DmHostStatus {
    guard let handle else {
        return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
    }
    let instance = unretainedInstance(handle)
    let (rev, bytes) = instance.getStateJson()
    outLen?.pointee = bytes.count
    outRevision?.pointee = rev

    guard let outBuf, outCap > 0 else {
        return DmHostStatus(DM_HOST_OK)
    }
    if outCap < bytes.count {
        return DmHostStatus(DM_HOST_ERR_BUFFER_TOO_SMALL)
    }
    outBuf.withMemoryRebound(to: UInt8.self, capacity: bytes.count) { dst in
        for i in 0..<bytes.count {
            dst[i] = bytes[i]
        }
    }
    return DmHostStatus(DM_HOST_OK)
}

@_cdecl("dm_host_exec_command")
public func dm_host_exec_command(
    _ handle: OpaquePointer?,
    _ commandId: UnsafePointer<CChar>?,
    _ argsJson: UnsafePointer<CChar>?
) -> DmHostStatus {
    guard let handle, let commandId else {
        return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
    }
    let id = String(cString: commandId)
    let args = argsJson.map { String(cString: $0) } ?? ""
    let instance = unretainedInstance(handle)
    return instance.execCommand(id: id, argsJson: args)
}
