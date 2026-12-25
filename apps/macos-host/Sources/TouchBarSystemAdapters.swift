import AppKit
import AudioToolbox
import Carbon
import CoreAudio
import CoreGraphics
import Foundation
import IOKit.ps

/// Dynamic runtime bridge to DisplayServices.framework for built-in/Apple display brightness.
final class DisplayBrightnessAdapter {
    typealias GetBrightnessFn = @convention(c) (CGDirectDisplayID, UnsafeMutablePointer<Float>) -> Int32
    typealias SetBrightnessFn = @convention(c) (CGDirectDisplayID, Float) -> Int32

    private let handle: UnsafeMutableRawPointer?
    private let getFn: GetBrightnessFn?
    private let setFn: SetBrightnessFn?

    init() {
        let path = "/System/Library/PrivateFrameworks/DisplayServices.framework/DisplayServices"
        let h = dlopen(path, RTLD_LAZY)
        self.handle = h
        if let h {
            self.getFn = dlsym(h, "DisplayServicesGetBrightness").map { unsafeBitCast($0, to: GetBrightnessFn.self) }
            self.setFn = dlsym(h, "DisplayServicesSetBrightness").map { unsafeBitCast($0, to: SetBrightnessFn.self) }
        } else {
            self.getFn = nil
            self.setFn = nil
        }
    }

    deinit {
        if let handle {
            dlclose(handle)
        }
    }

    private func targetDisplayID() -> CGDirectDisplayID {
        let main = CGMainDisplayID()
        if CGDisplayIsBuiltin(main) != 0 {
            return main
        }
        var count: UInt32 = 0
        var ids = [CGDirectDisplayID](repeating: 0, count: 8)
        if CGGetOnlineDisplayList(8, &ids, &count) == .success {
            for i in 0..<Int(count) where CGDisplayIsBuiltin(ids[i]) != 0 {
                return ids[i]
            }
        }
        return main
    }

    func getBrightnessPct() -> (UInt8, Bool) {
        guard let getFn else { return (0xFF, false) }
        var val: Float = 0
        let status = getFn(targetDisplayID(), &val)
        guard status == 0, val.isFinite else { return (0xFF, false) }
        return (UInt8(max(0, min(100, Int((val * 100.0).rounded())))), true)
    }

    func setBrightness(percent: Int32) -> Bool {
        guard let setFn else { return false }
        let clamped = max(0.0, min(1.0, Float(percent) / 100.0))
        return setFn(targetDisplayID(), clamped) == 0
    }
}

/// Dynamic runtime bridge to login.framework for immediate macOS screen lock.
final class ScreenLockAdapter {
    typealias LockScreenFn = @convention(c) () -> Void

    private let handle: UnsafeMutableRawPointer?
    private let lockFn: LockScreenFn?

    init() {
        let path = "/System/Library/PrivateFrameworks/login.framework/Versions/Current/login"
        let h = dlopen(path, RTLD_LAZY)
        self.handle = h
        if let h {
            self.lockFn = dlsym(h, "SACLockScreenImmediate").map { unsafeBitCast($0, to: LockScreenFn.self) }
        } else {
            self.lockFn = nil
        }
    }

    deinit {
        if let handle {
            dlclose(handle)
        }
    }

    func lockImmediate() -> Bool {
        guard let lockFn else { return false }
        lockFn()
        return true
    }
}

/// Stateless macOS system telemetry readers and Touch Bar action dispatch helpers.
enum TouchBarSystemControls {
    static func classifyApp(bundleId: String) -> UInt8 {
        let lower = bundleId.lowercased()
        if lower.contains("vscode") || lower.contains("cursor") || lower.contains("xcode") ||
           lower.contains("jetbrains") || lower.contains("zed") || lower.contains("windsurf") {
            return 1
        }
        if lower.contains("safari") || lower.contains("chrome") || lower.contains("firefox") ||
           lower.contains("edge") || lower.contains("arc") || lower.contains("brave") {
            return 2
        }
        if lower.contains("terminal") || lower.contains("iterm") || lower.contains("warp") ||
           lower.contains("kitty") || lower.contains("alacritty") {
            return 3
        }
        if lower.contains("music") || lower.contains("spotify") || lower.contains("netease") ||
           lower.contains("qqmusic") || lower.contains("kugou") || lower.contains("luna") ||
           lower.contains("soda") || lower.contains("vlc") || lower.contains("iina") {
            return 4
        }
        if lower.contains("figma") || lower.contains("photoshop") || lower.contains("finalcut") ||
           lower.contains("sketch") || lower.contains("pixelmator") {
            return 5
        }
        if lower.contains("wechat") || lower.contains("xinwechat") || lower.contains("slack") ||
           lower.contains("discord") || lower.contains("telegram") || lower.contains("lark") {
            return 7
        }
        return 0
    }

    static func currentImeInfo() -> (UInt8, String) {
        guard let source = TISCopyCurrentKeyboardInputSource()?.takeRetainedValue(),
              let rawPtr = TISGetInputSourceProperty(source, kTISPropertyInputSourceID) else {
            return (0, "EN")
        }
        let sourceId = Unmanaged<CFString>.fromOpaque(rawPtr).takeUnretainedValue() as String
        let lower = sourceId.lowercased()
        if lower.contains("pinyin") || lower.contains("wubi") || lower.contains("shuangpin") ||
           lower.contains("sogou") || lower.contains("rime") || lower.contains("scim") ||
           lower.contains("chinese") || lower.contains("tcim") {
            return (2, "中")
        }
        if lower.contains("japanese") || lower.contains("kotoeri") {
            return (3, "あ")
        }
        if lower.contains("korean") {
            return (4, "한")
        }
        return (1, "EN")
    }

    static func defaultOutputAudioDevice() -> AudioDeviceID {
        var deviceId = AudioDeviceID(0)
        var size = UInt32(MemoryLayout<AudioDeviceID>.size)
        var address = AudioObjectPropertyAddress(
            mSelector: kAudioHardwarePropertyDefaultOutputDevice,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        let status = AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &address, 0, nil, &size, &deviceId)
        return status == noErr ? deviceId : AudioDeviceID(0)
    }

    static func readSystemVolume() -> (UInt8, Bool, Bool) {
        let deviceId = defaultOutputAudioDevice()
        guard deviceId != 0 else { return (0xFF, false, false) }
        var volume: Float32 = 0
        var volSize = UInt32(MemoryLayout<Float32>.size)
        var volAddr = AudioObjectPropertyAddress(
            mSelector: kAudioHardwareServiceDeviceProperty_VirtualMainVolume,
            mScope: kAudioDevicePropertyScopeOutput,
            mElement: kAudioObjectPropertyElementMain
        )
        let volOk = AudioObjectGetPropertyData(deviceId, &volAddr, 0, nil, &volSize, &volume) == noErr
        var muted: UInt32 = 0
        var muteSize = UInt32(MemoryLayout<UInt32>.size)
        var muteAddr = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyMute,
            mScope: kAudioDevicePropertyScopeOutput,
            mElement: kAudioObjectPropertyElementMain
        )
        _ = AudioObjectGetPropertyData(deviceId, &muteAddr, 0, nil, &muteSize, &muted)
        let pct = volOk ? UInt8(max(0, min(100, Int((volume * 100.0).rounded())))) : 0xFF
        return (pct, muted != 0, volOk)
    }

    static func setSystemVolume(percent: Int32) {
        let clamped = max(0, min(100, Int(percent)))
        let deviceId = defaultOutputAudioDevice()
        guard deviceId != 0 else { return }
        var vol = Float32(clamped) / 100.0
        var addr = AudioObjectPropertyAddress(
            mSelector: kAudioHardwareServiceDeviceProperty_VirtualMainVolume,
            mScope: kAudioDevicePropertyScopeOutput,
            mElement: kAudioObjectPropertyElementMain
        )
        _ = AudioObjectSetPropertyData(deviceId, &addr, 0, nil, UInt32(MemoryLayout<Float32>.size), &vol)
    }

    static func toggleSystemMute() {
        let (_, currentlyMuted, _) = readSystemVolume()
        let deviceId = defaultOutputAudioDevice()
        guard deviceId != 0 else { return }
        var next: UInt32 = currentlyMuted ? 0 : 1
        var addr = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyMute,
            mScope: kAudioDevicePropertyScopeOutput,
            mElement: kAudioObjectPropertyElementMain
        )
        _ = AudioObjectSetPropertyData(deviceId, &addr, 0, nil, UInt32(MemoryLayout<UInt32>.size), &next)
    }

    static func readBatteryInfo() -> (UInt8, Bool, Bool) {
        guard let info = IOPSCopyPowerSourcesInfo()?.takeRetainedValue(),
              let list = IOPSCopyPowerSourcesList(info)?.takeRetainedValue() as? [CFTypeRef],
              let first = list.first,
              let desc = IOPSGetPowerSourceDescription(info, first)?.takeUnretainedValue() as? [String: Any],
              let capacity = desc[kIOPSCurrentCapacityKey as String] as? Int else {
            return (0xFF, false, false)
        }
        let charging = (desc[kIOPSIsChargingKey as String] as? Bool) ?? false
        return (UInt8(max(0, min(100, capacity))), charging, true)
    }

    static func readCpuMemUsage() -> (UInt8, UInt8) {
        var vmStats = vm_statistics64()
        var count = mach_msg_type_number_t(MemoryLayout<vm_statistics64>.size / MemoryLayout<integer_t>.size)
        let hostPort = mach_host_self()
        defer { mach_port_deallocate(mach_task_self_, hostPort) }
        var memPct: UInt8 = 0
        let kr = withUnsafeMutablePointer(to: &vmStats) {
            $0.withMemoryRebound(to: integer_t.self, capacity: Int(count)) {
                host_statistics64(hostPort, HOST_VM_INFO64, $0, &count)
            }
        }
        if kr == KERN_SUCCESS {
            let pageSize = UInt64(vm_kernel_page_size)
            let used = (UInt64(vmStats.active_count) + UInt64(vmStats.wire_count) + UInt64(vmStats.compressor_page_count)) * pageSize
            let total = ProcessInfo.processInfo.physicalMemory
            if total > 0 {
                memPct = UInt8(min(100, Int((Double(used) / Double(total)) * 100.0)))
            }
        }
        var loadAvg = [Double](repeating: 0, count: 3)
        var cpuPct: UInt8 = 0
        if getloadavg(&loadAvg, 1) > 0 {
            let cores = max(1, ProcessInfo.processInfo.activeProcessorCount)
            cpuPct = UInt8(min(100, Int((loadAvg[0] / Double(cores)) * 100.0)))
        }
        return (cpuPct, memPct)
    }

    static func postLockScreenShortcut() {
        let source = CGEventSource(stateID: .hidSystemState)
        if let down = CGEvent(keyboardEventSource: source, virtualKey: 12, keyDown: true),
           let up = CGEvent(keyboardEventSource: source, virtualKey: 12, keyDown: false) {
            let flags: CGEventFlags = [.maskControl, .maskCommand]
            down.flags = flags
            up.flags = flags
            down.post(tap: .cghidEventTap)
            up.post(tap: .cghidEventTap)
        }
    }

    static func postSystemMediaKey(_ keyType: Int32) {
        let downData1 = Int((Int32(keyType) << 16) | (0x0A << 8))
        let upData1 = Int((Int32(keyType) << 16) | (0x0B << 8))
        if let down = NSEvent.otherEvent(
            with: .systemDefined,
            location: .zero,
            modifierFlags: NSEvent.ModifierFlags(rawValue: 0xA00),
            timestamp: 0,
            windowNumber: 0,
            context: nil,
            subtype: 8,
            data1: downData1,
            data2: -1
        )?.cgEvent {
            down.post(tap: .cghidEventTap)
        }
        if let up = NSEvent.otherEvent(
            with: .systemDefined,
            location: .zero,
            modifierFlags: NSEvent.ModifierFlags(rawValue: 0xB00),
            timestamp: 0,
            windowNumber: 0,
            context: nil,
            subtype: 8,
            data1: upData1,
            data2: -1
        )?.cgEvent {
            up.post(tap: .cghidEventTap)
        }
    }

    static func postScreenshotShortcut() {
        let source = CGEventSource(stateID: .hidSystemState)
        if let down = CGEvent(keyboardEventSource: source, virtualKey: 21, keyDown: true),
           let up = CGEvent(keyboardEventSource: source, virtualKey: 21, keyDown: false) {
            let flags: CGEventFlags = [.maskCommand, .maskShift]
            down.flags = flags
            up.flags = flags
            down.post(tap: .cghidEventTap)
            up.post(tap: .cghidEventTap)
        }
    }

    static func cycleInputMethod() {
        let filter = [kTISPropertyInputSourceCategory as String: kTISCategoryKeyboardInputSource as Any,
                      kTISPropertyInputSourceIsSelectCapable as String: true] as CFDictionary
        guard let list = TISCreateInputSourceList(filter, false)?.takeRetainedValue() as? [TISInputSource],
              list.count > 1,
              let current = TISCopyCurrentKeyboardInputSource()?.takeRetainedValue(),
              let curPtr = TISGetInputSourceProperty(current, kTISPropertyInputSourceID) else {
            return
        }
        let curId = Unmanaged<CFString>.fromOpaque(curPtr).takeUnretainedValue() as String
        if let idx = list.firstIndex(where: { src in
            guard let ptr = TISGetInputSourceProperty(src, kTISPropertyInputSourceID) else { return false }
            return (Unmanaged<CFString>.fromOpaque(ptr).takeUnretainedValue() as String) == curId
        }) {
            let next = list[(idx + 1) % list.count]
            TISSelectInputSource(next)
        }
    }
}
