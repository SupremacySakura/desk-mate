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

            // 1Hz real performance telemetry push (only emits when an active session is linked).
            self.perfTimer = Timer.scheduledTimer(withTimeInterval: 1.0, repeats: true) { [weak self] _ in
                self?.emitRealPerfSampleIfActive()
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

    private func storeSnapshot(_ state: HostWindowState, notifyDirty: Bool) {
        let rev: UInt64
        lock.lock()
        revision &+= 1
        rev = revision
        lock.unlock()

        let bytes = RealBackendJson.serialize(state: state, revision: rev)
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
            ctrl.syncWindow()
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
            DispatchQueue.main.async { [weak self] in
                guard let ctrl = self?.controller else { return }
                ctrl.setServiceRunning(enabled)
                ctrl.syncWindow()
            }
            return DmHostStatus(DM_HOST_OK)

        case "service.retry":
            DispatchQueue.main.async { [weak self] in self?.controller?.retry() }
            return DmHostStatus(DM_HOST_OK)

        case "service.set_auto_start":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setAutoStartService(enabled) }
            return DmHostStatus(DM_HOST_OK)

        case "service.set_auto_connect_on_plug":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setAutoConnectOnPlug(enabled) }
            return DmHostStatus(DM_HOST_OK)

        case "service.set_launch_at_login":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setLaunchAtLogin(enabled) }
            return DmHostStatus(DM_HOST_OK)

        case "display.refresh", "displays.refresh":
            return requestRefresh()

        case "display.set_auto_virtual":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setAutoVirtual(enabled) }
            return DmHostStatus(DM_HOST_OK)

        case "display.set_window_snapback":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setWindowSnapbackEnabled(enabled) }
            return DmHostStatus(DM_HOST_OK)

        case "display.set_default_position":
            guard let pos = parsePosition(parsed["position"] as? String) else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setDefaultPosition(pos) }
            return DmHostStatus(DM_HOST_OK)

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
            DispatchQueue.main.async { [weak self] in self?.controller?.setIdleFrameRatePolicy(policy) }
            return DmHostStatus(DM_HOST_OK)

        case "perf.set_preset":
            guard let raw = parsed["preset"] as? String,
                  let preset = PerformancePreferencePreset(rawValue: raw.trimmingCharacters(in: .whitespacesAndNewlines).lowercased())
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setGlobalPerformancePreset(preset) }
            return DmHostStatus(DM_HOST_OK)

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
            DispatchQueue.main.async { [weak self] in
                self?.controller?.setDevicePerformancePreset(deviceID: deviceID, linkID: linkID, preset: preset)
            }
            return DmHostStatus(DM_HOST_OK)

        case "session.set_priority_tier":
            let deviceID = (parsed["device_id"] as? String) ?? ""
            let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value
            guard let raw = parsed["priority"] as? String,
                  let tier = DevicePriorityTier(rawValue: raw.trimmingCharacters(in: .whitespacesAndNewlines).lowercased())
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in
                self?.controller?.setDevicePriorityTier(deviceID: deviceID, linkID: linkID, tier: tier)
            }
            return DmHostStatus(DM_HOST_OK)

        case "capture.set_video_enabled":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setVideo(enabled) }
            return DmHostStatus(DM_HOST_OK)

        case "capture.set_input_enabled":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setInput(enabled) }
            return DmHostStatus(DM_HOST_OK)

        case "clipboard.set_sync_enabled":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setClipboardSyncEnabled(enabled) }
            return DmHostStatus(DM_HOST_OK)

        case "session.select_link":
            guard let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.selectLink(linkID) }
            return DmHostStatus(DM_HOST_OK)

        case "session.disconnect_link", "session.disconnect":
            guard let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.disconnectLink(linkID) }
            return DmHostStatus(DM_HOST_OK)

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
            DispatchQueue.main.async { [weak self] in self?.controller?.setPosition(pos, for: linkID) }
            return DmHostStatus(DM_HOST_OK)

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
            DispatchQueue.main.async { [weak self] in self?.controller?.toggleLinkMic(linkID) }
            return DmHostStatus(DM_HOST_OK)

        case "session.set_video_enabled":
            guard let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value,
                  let enabled = parsed["enabled"] as? Bool
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setLinkVideoEnabled(linkID, enabled) }
            return DmHostStatus(DM_HOST_OK)

        case "session.set_input_enabled":
            guard let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value,
                  let enabled = parsed["enabled"] as? Bool
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setLinkInputEnabled(linkID, enabled) }
            return DmHostStatus(DM_HOST_OK)

        case "session.switch_transport":
            guard let linkID = (parsed["link_id"] as? NSNumber)?.uint64Value,
                  let target = parsed["target_transport"] as? String
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.switchLinkTransport(linkID, to: target) }
            return DmHostStatus(DM_HOST_OK)

        case "device.connect_pending":
            guard let devId = parsed["device_id"] as? String else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.connectPendingDevice(devId) }
            return DmHostStatus(DM_HOST_OK)

        case "device.reconnect":
            let devId = parsed["device_id"] as? String
            DispatchQueue.main.async { [weak self] in self?.controller?.reconnectDevice(devId) }
            return DmHostStatus(DM_HOST_OK)

        case "device.set_allowed":
            guard let devId = parsed["device_id"] as? String,
                  let allowed = parsed["allowed"] as? Bool
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setDeviceAllowed(id: devId, allowed: allowed) }
            return DmHostStatus(DM_HOST_OK)

        case "device.set_manual_only":
            guard let devId = parsed["device_id"] as? String,
                  let manualOnly = parsed["manual_only"] as? Bool
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in
                self?.controller?.setDeviceManualConnectOnly(id: devId, manualOnly: manualOnly)
            }
            return DmHostStatus(DM_HOST_OK)

        case "device.set_preferred_position":
            guard let devId = parsed["device_id"] as? String else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            let pos = parsePosition(parsed["position"] as? String)
            DispatchQueue.main.async { [weak self] in
                self?.controller?.setDevicePreferredPosition(id: devId, position: pos)
            }
            return DmHostStatus(DM_HOST_OK)

        case "device.rename":
            guard let devId = parsed["device_id"] as? String,
                  let name = parsed["name"] as? String
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.renameDevice(id: devId, name: name) }
            return DmHostStatus(DM_HOST_OK)

        case "device.remove":
            guard let devId = parsed["device_id"] as? String else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.removeDevice(id: devId) }
            return DmHostStatus(DM_HOST_OK)

        case "device.refresh":
            DispatchQueue.main.async { [weak self] in self?.controller?.refreshPairedDevices() }
            return DmHostStatus(DM_HOST_OK)

        case "lan.set_enabled":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setLanEnabled(enabled) }
            return DmHostStatus(DM_HOST_OK)

        case "lan.select_ip":
            guard let ip = parsed["ip"] as? String else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.selectLanIp(ip) }
            return DmHostStatus(DM_HOST_OK)

        case "lan.refresh_pairing":
            DispatchQueue.main.async { [weak self] in
                guard let ctrl = self?.controller else { return }
                ctrl.refreshLanPairing()
                ctrl.syncWindow()
            }
            return DmHostStatus(DM_HOST_OK)

        case "lan.clear_trusted":
            DispatchQueue.main.async { [weak self] in self?.controller?.clearLanTrustedDevices() }
            return DmHostStatus(DM_HOST_OK)

        case "usb_net.set_enabled":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setUsbNetEnabled(enabled) }
            return DmHostStatus(DM_HOST_OK)

        case "usb_net.set_routing_mode":
            guard let raw = parsed["mode"] as? String,
                  let mode = UsbNetRoutingMode(rawValue: raw)
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setUsbNetRoutingMode(mode) }
            return DmHostStatus(DM_HOST_OK)

        case "usb_net.install":
            DispatchQueue.main.async { [weak self] in self?.controller?.installUsbNetHelper() }
            return DmHostStatus(DM_HOST_OK)

        case "usb_net.uninstall":
            DispatchQueue.main.async { [weak self] in self?.controller?.uninstallUsbNetHelper() }
            return DmHostStatus(DM_HOST_OK)

        case "usb_net.reconnect":
            DispatchQueue.main.async { [weak self] in self?.controller?.reconnectUsbNetHelper() }
            return DmHostStatus(DM_HOST_OK)

        case "audio.set_device_enabled":
            guard let devId = parsed["device_id"] as? String,
                  let enabled = parsed["enabled"] as? Bool
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setAudioDeviceEnabled(devId, enabled) }
            return DmHostStatus(DM_HOST_OK)

        case "audio.set_mute_host":
            guard let muted = parsed["muted"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setAudioMuteHost(muted) }
            return DmHostStatus(DM_HOST_OK)

        case "audio.set_auto_switch_mic":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in
                self?.controller?.setAutoSwitchDefaultInputForVirtualMic(enabled)
            }
            return DmHostStatus(DM_HOST_OK)

        case "audio.install_virtual_mic", "mic.install_driver":
            let linkID = (parsed["auto_enable_link_id"] as? NSNumber)?.uint64Value
            DispatchQueue.main.async { [weak self] in
                self?.controller?.installVirtualMicDriver(autoEnableLinkID: linkID)
            }
            return DmHostStatus(DM_HOST_OK)

        case "audio.uninstall_virtual_mic", "mic.uninstall_driver":
            DispatchQueue.main.async { [weak self] in self?.controller?.uninstallVirtualMicDriver() }
            return DmHostStatus(DM_HOST_OK)

        case "touch.set_mode":
            guard let raw = parsed["mode"] as? String,
                  let mode = TouchInputMode(rawValue: raw)
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setTouchInputMode(mode) }
            return DmHostStatus(DM_HOST_OK)

        case "touch.set_gesture_mode":
            guard let raw = parsed["mode"] as? String,
                  let mode = MultiFingerGestureMode(rawValue: raw)
            else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setMultiFingerGestureMode(mode) }
            return DmHostStatus(DM_HOST_OK)

        case "touch.set_pointer_speed_gain":
            guard let gain = (parsed["gain"] as? NSNumber)?.doubleValue else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.setPointerSpeedGain(gain) }
            return DmHostStatus(DM_HOST_OK)

        case "permission.open":
            let screen = (parsed["screen"] as? Bool) ?? true
            DispatchQueue.main.async { [weak self] in self?.controller?.openPermission(screen: screen) }
            return DmHostStatus(DM_HOST_OK)

        case "permission.request_accessibility":
            let reset = (parsed["reset_stale"] as? Bool) ?? false
            DispatchQueue.main.async { [weak self] in self?.controller?.requestAccessibilityPermission(resetStale: reset) }
            return DmHostStatus(DM_HOST_OK)

        case "update.check":
            let manual = (parsed["manual"] as? Bool) ?? true
            DispatchQueue.main.async { [weak self] in self?.controller?.updateManager.checkForUpdates(manual: manual) }
            return DmHostStatus(DM_HOST_OK)

        case "update.check_on_reopen":
            DispatchQueue.main.async { [weak self] in
                self?.controller?.updateManager.checkForUpdatesIfThrottled(reason: "window_reopen")
            }
            return DmHostStatus(DM_HOST_OK)

        case "update.skip":
            DispatchQueue.main.async { [weak self] in self?.controller?.updateManager.skipAvailableVersion() }
            return DmHostStatus(DM_HOST_OK)

        case "update.clear_skip":
            DispatchQueue.main.async { [weak self] in self?.controller?.updateManager.clearSkippedVersion() }
            return DmHostStatus(DM_HOST_OK)

        case "update.install":
            DispatchQueue.main.async { [weak self] in
                self?.controller?.updateManager.downloadAndInstall()
            }
            return DmHostStatus(DM_HOST_OK)

        case "update.set_auto_check":
            guard let enabled = parsed["enabled"] as? Bool else { return DmHostStatus(DM_HOST_ERR_INVALID_ARG) }
            DispatchQueue.main.async { [weak self] in self?.controller?.updateManager.setAutoCheckEnabled(enabled) }
            return DmHostStatus(DM_HOST_OK)

        case "update.set_mirror_prefix":
            let prefix = (parsed["prefix"] as? String) ?? ""
            DispatchQueue.main.async { [weak self] in self?.controller?.updateManager.setMirrorPrefix(prefix) }
            return DmHostStatus(DM_HOST_OK)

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
    let instance = Unmanaged<EmbeddedMacBackend>.fromOpaque(UnsafeMutableRawPointer(handle)).takeUnretainedValue()
    return instance.setEventCallback(callback, userData: userData)
}

@_cdecl("dm_host_request_refresh")
public func dm_host_request_refresh(_ handle: OpaquePointer?) -> DmHostStatus {
    guard let handle else {
        return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
    }
    let instance = Unmanaged<EmbeddedMacBackend>.fromOpaque(UnsafeMutableRawPointer(handle)).takeUnretainedValue()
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
    let instance = Unmanaged<EmbeddedMacBackend>.fromOpaque(UnsafeMutableRawPointer(handle)).takeUnretainedValue()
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
    let instance = Unmanaged<EmbeddedMacBackend>.fromOpaque(UnsafeMutableRawPointer(handle)).takeUnretainedValue()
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
    let instance = Unmanaged<EmbeddedMacBackend>.fromOpaque(UnsafeMutableRawPointer(handle)).takeUnretainedValue()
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
    let instance = Unmanaged<EmbeddedMacBackend>.fromOpaque(UnsafeMutableRawPointer(handle)).takeUnretainedValue()
    return instance.execCommand(id: id, argsJson: args)
}
