import AppKit
import CoreGraphics
import Foundation

// Imports official ABI v2 contract from `desktop/ffi/include/deskmate_host_ffi.h`
// via `-import-objc-header`.

private enum PowerEventCode: UInt32 {
    case willSleep = 0
    case didWake = 1
    case screensDidSleep = 2
    case screensDidWake = 3
    case sessionDidResignActive = 4
    case sessionDidBecomeActive = 5

    var label: String {
        switch self {
        case .willSleep: return "willSleep"
        case .didWake: return "didWake"
        case .screensDidSleep: return "screensDidSleep"
        case .screensDidWake: return "screensDidWake"
        case .sessionDidResignActive: return "sessionDidResignActive"
        case .sessionDidBecomeActive: return "sessionDidBecomeActive"
        }
    }
}

private func writeCString<T>(_ text: String, into tuple: inout T) {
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

private func nowMillis() -> UInt64 {
    return UInt64(max(0.0, Date().timeIntervalSince1970 * 1000.0))
}

private func displayName(for displayID: CGDirectDisplayID, isBuiltin: Bool, isPrimary: Bool) -> String {
    if Thread.isMainThread {
        for screen in NSScreen.screens {
            if let num = screen.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber,
               num.uint32Value == displayID
            {
                let localized = screen.localizedName.trimmingCharacters(in: .whitespacesAndNewlines)
                if !localized.isEmpty {
                    return localized
                }
            }
        }
    }
    if isBuiltin {
        return "内建显示器"
    }
    if isPrimary {
        return "主显示器 #\(displayID)"
    }
    return "显示器 #\(displayID)"
}

private struct RawDisplaySnapshot {
    let id: UInt32
    let name: String
    let isPrimary: Bool
    let isVirtual: Bool
    let x: Double
    let y: Double
    let width: Double
    let height: Double
    let scale: Double
    let refreshHz: Int
}

private func queryOnlineDisplays() -> [RawDisplaySnapshot] {
    var count: UInt32 = 0
    guard CGGetOnlineDisplayList(0, nil, &count) == .success, count > 0 else {
        return []
    }
    var ids = [CGDirectDisplayID](repeating: 0, count: Int(count))
    var actualCount: UInt32 = 0
    guard CGGetOnlineDisplayList(count, &ids, &actualCount) == .success else {
        return []
    }

    var result: [RawDisplaySnapshot] = []
    result.reserveCapacity(Int(actualCount))
    for i in 0..<Int(actualCount) {
        let displayID = ids[i]
        let bounds = CGDisplayBounds(displayID)
        let isPrimary = CGDisplayIsMain(displayID) != 0
        let isBuiltin = CGDisplayIsBuiltin(displayID) != 0

        var scale: Double = 1.0
        var refreshHz: Int = 60
        if let mode = CGDisplayCopyDisplayMode(displayID) {
            if bounds.size.width > 0 {
                let computed = Double(mode.pixelWidth) / Double(bounds.size.width)
                if computed.isFinite && computed > 0.1 {
                    scale = computed
                }
            }
            if mode.refreshRate > 0 {
                refreshHz = Int(mode.refreshRate.rounded())
            }
        }

        result.append(RawDisplaySnapshot(
            id: displayID,
            name: displayName(for: displayID, isBuiltin: isBuiltin, isPrimary: isPrimary),
            isPrimary: isPrimary,
            isVirtual: false,
            x: Double(bounds.origin.x),
            y: Double(bounds.origin.y),
            width: Double(bounds.size.width),
            height: Double(bounds.size.height),
            scale: scale,
            refreshHz: refreshHz
        ))
    }
    return result
}

private final class MacHostBackend {
    private let lock = NSLock()
    private var eventCallback: DmHostEventCallback?
    private var eventUserData: UnsafeMutableRawPointer?
    private var powerObservers: [NSObjectProtocol] = []
    private var inFlightCallbacks: Int = 0
    private var revision: UInt64 = 1
    private var serviceRunning: Bool = true
    private var lanEnabled: Bool = true
    private var lanPin: String = "482 910"
    private var qrRemainingSeconds: Int = 120
    private var lastAppliedPlacementCount: Int = 0
    private let hostName: String = {
        let name = ProcessInfo.processInfo.hostName.trimmingCharacters(in: .whitespacesAndNewlines)
        return name.isEmpty ? "Mac" : name
    }()

    deinit {
        clearEventCallback()
    }

    func setEventCallback(
        _ callback: DmHostEventCallback?,
        userData: UnsafeMutableRawPointer?
    ) -> DmHostStatus {
        lock.lock()
        removeObserversLocked()
        eventCallback = callback
        eventUserData = userData
        let needsObservers = (callback != nil)
        if needsObservers {
            let center = NSWorkspace.shared.notificationCenter
            let bindings: [(NSNotification.Name, PowerEventCode)] = [
                (NSWorkspace.willSleepNotification, .willSleep),
                (NSWorkspace.didWakeNotification, .didWake),
                (NSWorkspace.screensDidSleepNotification, .screensDidSleep),
                (NSWorkspace.screensDidWakeNotification, .screensDidWake),
                (NSWorkspace.sessionDidResignActiveNotification, .sessionDidResignActive),
                (NSWorkspace.sessionDidBecomeActiveNotification, .sessionDidBecomeActive),
            ]
            powerObservers = bindings.map { name, code in
                center.addObserver(forName: name, object: nil, queue: nil) { [weak self] _ in
                    self?.emitEvent(
                        kind: DmHostEventKind(DM_HOST_EVENT_POWER_STATE_CHANGED),
                        code: code.rawValue,
                        message: "NSWorkspace.\(code.label)"
                    )
                }
            }
        }
        lock.unlock()

        if !needsObservers {
            waitForInFlightCallbacks()
        }
        return DmHostStatus(DM_HOST_OK)
    }

    func clearEventCallback() {
        lock.lock()
        removeObserversLocked()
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

    func requestRefresh() -> DmHostStatus {
        let rev = bumpRevision()
        emitEvent(
            kind: DmHostEventKind(DM_HOST_EVENT_DISPLAYS_CHANGED),
            code: 0,
            message: "macOS Swift backend refresh requested"
        )
        emitEvent(
            kind: DmHostEventKind(DM_HOST_EVENT_STATE_DIRTY),
            code: UInt32(truncatingIfNeeded: rev),
            message: "revision=\(rev)"
        )
        return DmHostStatus(DM_HOST_OK)
    }

    func buildStateJson() -> (rev: UInt64, bytes: [UInt8]) {
        let displays = queryOnlineDisplays()
        lock.lock()
        let rev = revision
        let running = serviceRunning
        let lanOn = lanEnabled
        let pin = lanPin
        let qrRem = qrRemainingSeconds
        let appliedCount = lastAppliedPlacementCount
        let hName = hostName
        lock.unlock()

        let topologyJson: [[String: Any]] = displays.map { d in
            [
                "id": d.id,
                "name": d.name,
                "is_primary": d.isPrimary,
                "is_virtual": d.isVirtual,
                "is_deskmate_virtual": false,
                "x": d.x,
                "y": d.y,
                "width": d.width,
                "height": d.height,
                "scale": d.scale,
                "refresh_hz": d.refreshHz,
                "linked_link_id": NSNull(),
            ]
        }

        let root: [String: Any] = [
            "schema_version": 2,
            "revision": rev,
            "platform": "macos",
            "host_name": hName,
            "status": [
                "title": running ? "等待设备连接" : "串流服务已停止",
                "badge": running ? "未连接" : "已停止",
                "linked": false,
                "service_running": running,
                "auto_start_service": true,
                "auto_connect_on_plug": true,
                "launch_at_login": false,
                "startup_summary": "macOS Swift ABI v2 shim ready (applied_placements=\(appliedCount))",
            ],
            "active_sessions": [],
            "pending_devices": [],
            "paired_devices": [],
            "topology_displays": topologyJson,
            "capture_and_input": [
                "video_enabled": true,
                "input_enabled": true,
                "clipboard_sync_enabled": true,
                "auto_virtual_display": true,
                "window_snapback_enabled": true,
                "default_position": "right",
                "pointer_speed_gain": 1.0,
                "hardware_hdr10_supported": true,
            ],
            "permissions_and_drivers": [
                "screen_permission": true,
                "input_permission": true,
            ],
            "lan": [
                "enabled": lanOn,
                "running": lanOn && running,
                "tcp_port": 19820,
                "pin": pin,
                "qr_remaining_seconds": qrRem,
                "mdns_status": lanOn && running ? "Bonjour 广播中" : "未发布",
            ],
            "update": [
                "current_version": "2.3.0",
                "phase": "upToDate",
                "status_text": "已是最新版本",
                "auto_check_updates": true,
            ],
        ]

        let data = (try? JSONSerialization.data(withJSONObject: root, options: [])) ?? Data("{}".utf8)
        var bytes = Array(data)
        bytes.append(0)
        return (rev, bytes)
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
            clearEventCallback()
            return DmHostStatus(DM_HOST_OK)

        case "service.set_running":
            guard let enabled = parsed["enabled"] as? Bool else {
                return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
            }
            lock.lock()
            serviceRunning = enabled
            revision &+= 1
            let rev = revision
            lock.unlock()
            emitEvent(
                kind: DmHostEventKind(DM_HOST_EVENT_STATE_DIRTY),
                code: UInt32(truncatingIfNeeded: rev),
                message: "service.set_running=\(enabled)"
            )
            return DmHostStatus(DM_HOST_OK)

        case "displays.refresh", "display.refresh":
            return requestRefresh()

        case "lan.set_enabled":
            guard let enabled = parsed["enabled"] as? Bool else {
                return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
            }
            lock.lock()
            lanEnabled = enabled
            revision &+= 1
            let rev = revision
            lock.unlock()
            emitEvent(
                kind: DmHostEventKind(DM_HOST_EVENT_STATE_DIRTY),
                code: UInt32(truncatingIfNeeded: rev),
                message: "lan.set_enabled=\(enabled)"
            )
            return DmHostStatus(DM_HOST_OK)

        case "lan.refresh_pairing":
            lock.lock()
            let code = Int.random(in: 100_000...999_999)
            let digits = String(format: "%06d", code)
            let idx = digits.index(digits.startIndex, offsetBy: 3)
            lanPin = "\(digits[..<idx]) \(digits[idx...])"
            qrRemainingSeconds = 120
            revision &+= 1
            let rev = revision
            let pin = lanPin
            lock.unlock()
            emitEvent(
                kind: DmHostEventKind(DM_HOST_EVENT_STATE_DIRTY),
                code: UInt32(truncatingIfNeeded: rev),
                message: "lan.refresh_pairing=\(pin)"
            )
            return DmHostStatus(DM_HOST_OK)

        default:
            return DmHostStatus(DM_HOST_ERR_NOT_SUPPORTED)
        }
    }

    func applyDisplayLayout(count: Int) -> DmHostStatus {
        lock.lock()
        lastAppliedPlacementCount = count
        revision &+= 1
        let rev = revision
        lock.unlock()

        emitEvent(
            kind: DmHostEventKind(DM_HOST_EVENT_DISPLAYS_CHANGED),
            code: UInt32(truncatingIfNeeded: count),
            message: "apply_display_layout count=\(count)"
        )
        emitEvent(
            kind: DmHostEventKind(DM_HOST_EVENT_STATE_DIRTY),
            code: UInt32(truncatingIfNeeded: rev),
            message: "revision=\(rev)"
        )
        return DmHostStatus(DM_HOST_OK)
    }

    private func bumpRevision() -> UInt64 {
        lock.lock()
        revision &+= 1
        let rev = revision
        lock.unlock()
        return rev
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
        event.timestamp_ms = nowMillis()
        writeCString(message, into: &event.message)
        withUnsafePointer(to: &event) { ptr in
            cb(ptr, ud)
        }

        lock.lock()
        inFlightCallbacks -= 1
        lock.unlock()
    }

    private func removeObserversLocked() {
        guard !powerObservers.isEmpty else { return }
        let center = NSWorkspace.shared.notificationCenter
        for token in powerObservers {
            center.removeObserver(token)
        }
        powerObservers.removeAll()
    }
}

@_cdecl("dm_host_abi_version")
public func dm_host_abi_version() -> UInt32 {
    return UInt32(DM_HOST_FFI_ABI_VERSION)
}

@_cdecl("dm_host_create")
public func dm_host_create(
    _ outHandle: UnsafeMutablePointer<OpaquePointer?>?
) -> DmHostStatus {
    guard let outHandle else {
        return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
    }
    let instance = MacHostBackend()
    let raw = Unmanaged.passRetained(instance).toOpaque()
    outHandle.pointee = OpaquePointer(raw)
    return DmHostStatus(DM_HOST_OK)
}

@_cdecl("dm_host_destroy")
public func dm_host_destroy(_ handle: OpaquePointer?) {
    guard let handle else { return }
    let raw = UnsafeMutableRawPointer(handle)
    let instance = Unmanaged<MacHostBackend>.fromOpaque(raw).takeRetainedValue()
    instance.clearEventCallback()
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
    let instance = Unmanaged<MacHostBackend>.fromOpaque(UnsafeMutableRawPointer(handle)).takeUnretainedValue()
    return instance.setEventCallback(callback, userData: userData)
}

@_cdecl("dm_host_request_refresh")
public func dm_host_request_refresh(_ handle: OpaquePointer?) -> DmHostStatus {
    guard let handle else {
        return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
    }
    let instance = Unmanaged<MacHostBackend>.fromOpaque(UnsafeMutableRawPointer(handle)).takeUnretainedValue()
    return instance.requestRefresh()
}

@_cdecl("dm_host_enumerate_displays")
public func dm_host_enumerate_displays(
    _ handle: OpaquePointer?,
    _ outItems: UnsafeMutablePointer<DmDisplayInfo>?,
    _ outCap: Int,
    _ outLen: UnsafeMutablePointer<Int>?
) -> DmHostStatus {
    guard handle != nil else {
        return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
    }

    let displays = queryOnlineDisplays()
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
        entry.is_deskmate_virtual = 0
        entry.x = d.x
        entry.y = d.y
        entry.width = d.width
        entry.height = d.height
        entry.scale = d.scale
        writeCString(d.name, into: &entry.name)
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
    if count > 0 && items == nil {
        return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
    }
    if count < 0 {
        return DmHostStatus(DM_HOST_ERR_INVALID_ARG)
    }
    let instance = Unmanaged<MacHostBackend>.fromOpaque(UnsafeMutableRawPointer(handle)).takeUnretainedValue()
    return instance.applyDisplayLayout(count: count)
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
    let instance = Unmanaged<MacHostBackend>.fromOpaque(UnsafeMutableRawPointer(handle)).takeUnretainedValue()
    let (rev, bytes) = instance.buildStateJson()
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
    let instance = Unmanaged<MacHostBackend>.fromOpaque(UnsafeMutableRawPointer(handle)).takeUnretainedValue()
    return instance.execCommand(id: id, argsJson: args)
}
