import CoreAudio
import Foundation

struct DefaultInputAutoSwitchGuard: Equatable {
    private(set) var savedPreviousInputDeviceID: UInt32?
    private(set) var switchedToVirtualMic: Bool = false

    mutating func sync(
        virtualMicActive: Bool,
        autoSwitchEnabled: Bool,
        currentDefaultInputID: UInt32,
        virtualMicDeviceID: UInt32?
    ) -> UInt32? {
        if virtualMicActive && autoSwitchEnabled {
            guard !switchedToVirtualMic,
                  let virtualMicDeviceID,
                  virtualMicDeviceID != 0 else {
                return nil
            }
            if currentDefaultInputID == virtualMicDeviceID {
                return nil
            }
            savedPreviousInputDeviceID = currentDefaultInputID != 0 ? currentDefaultInputID : nil
            switchedToVirtualMic = true
            return virtualMicDeviceID
        }

        guard switchedToVirtualMic else { return nil }
        let saved = savedPreviousInputDeviceID
        switchedToVirtualMic = false
        savedPreviousInputDeviceID = nil
        guard let saved, saved != 0,
              let virtualMicDeviceID,
              currentDefaultInputID == virtualMicDeviceID else {
            return nil
        }
        return saved
    }

    mutating func forceRestoreIfSwitched(
        currentDefaultInputID: UInt32,
        virtualMicDeviceID: UInt32?
    ) -> UInt32? {
        guard switchedToVirtualMic else { return nil }
        let saved = savedPreviousInputDeviceID
        switchedToVirtualMic = false
        savedPreviousInputDeviceID = nil
        guard let saved, saved != 0 else { return nil }
        if let virtualMicDeviceID, currentDefaultInputID != virtualMicDeviceID {
            return nil
        }
        if currentDefaultInputID == saved {
            return nil
        }
        return saved
    }
}

enum VirtualMicError: LocalizedError {
    case bundledDriverMissing
    case cancelled
    case scriptFailed(String)

    var errorDescription: String? {
        switch self {
        case .bundledDriverMissing:
            return "应用包内未找到 DeskMateVirtualMic.driver，请重新编译或重装桌伴副屏。"
        case .cancelled:
            return "已取消管理员授权。"
        case .scriptFailed(let detail):
            return detail.isEmpty ? "执行虚拟麦克风安装命令失败。" : detail
        }
    }
}

enum VirtualMicManager {
    static let driverName = "DeskMateVirtualMic.driver"
    static let driverDeviceUID = "dev.deskmate.virtualmic.device"
    static let driverDeviceName = "桌伴副屏麦克风 (DeskMate Mic)"
    static let fallbackDriverDeviceNames: Set<String> = [
        driverDeviceName,
        "DeskMate Mic",
        "DeskMateVirtualMic",
    ]
    static let installedDriverPath = "/Library/Audio/Plug-Ins/HAL/DeskMateVirtualMic.driver"
    static let shmParentDir = "/Library/Preferences/Audio"
    static let shmDir = "/Library/Preferences/Audio/DeskMateVirtualMic"
    static let shmPath = "/Library/Preferences/Audio/DeskMateVirtualMic/mic_ring_v2.shm"
    static let legacyAppSupportShmDir = "/Library/Application Support/DeskMate/VirtualMic"
    static let legacyAppSupportShmPath = "/Library/Application Support/DeskMate/VirtualMic/mic_ring_v2.shm"
    static let legacyShmPath = "/tmp/deskmate_virtual_mic_v1.shm"

    static func isAudioTapDevice(uid: String?, name: String?) -> Bool {
        if let uid, uid.localizedCaseInsensitiveContains("dev.deskmate.audiotap") {
            return true
        }
        if let name, name.localizedCaseInsensitiveContains("Audio Tap") {
            return true
        }
        return false
    }

    static func isDeskMateVirtualMicDevice(uid: String?, name: String?) -> Bool {
        if isAudioTapDevice(uid: uid, name: name) {
            return false
        }
        if let uid, uid == driverDeviceUID {
            return true
        }
        if let name, fallbackDriverDeviceNames.contains(name.trimmingCharacters(in: .whitespacesAndNewlines)) {
            return true
        }
        return false
    }

    static func selectDeskMateVirtualMicDeviceID(
        from devices: [(id: AudioDeviceID, uid: String?, name: String?)]
    ) -> AudioDeviceID? {
        // First pass: prefer exact driver UID match across all devices.
        for device in devices where device.id != kAudioObjectUnknown {
            if isAudioTapDevice(uid: device.uid, name: device.name) {
                continue
            }
            if device.uid == driverDeviceUID {
                return device.id
            }
        }
        // Second pass: fall back only to exact virtual mic names (never generic "DeskMate").
        for device in devices where device.id != kAudioObjectUnknown {
            if isDeskMateVirtualMicDevice(uid: device.uid, name: device.name) {
                return device.id
            }
        }
        return nil
    }

    static func currentDefaultInputDeviceID() -> AudioDeviceID? {
        var address = AudioObjectPropertyAddress(
            mSelector: kAudioHardwarePropertyDefaultInputDevice,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        var deviceID: AudioDeviceID = kAudioObjectUnknown
        var dataSize = UInt32(MemoryLayout<AudioDeviceID>.size)
        let status = AudioObjectGetPropertyData(
            AudioObjectID(kAudioObjectSystemObject),
            &address,
            0,
            nil,
            &dataSize,
            &deviceID
        )
        guard status == noErr, deviceID != kAudioObjectUnknown else {
            return nil
        }
        return deviceID
    }

    static func findDeskMateVirtualMicDeviceID() -> AudioDeviceID? {
        var devicesAddress = AudioObjectPropertyAddress(
            mSelector: kAudioHardwarePropertyDevices,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        var dataSize: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(
            AudioObjectID(kAudioObjectSystemObject),
            &devicesAddress,
            0,
            nil,
            &dataSize
        ) == noErr, dataSize >= UInt32(MemoryLayout<AudioDeviceID>.size) else {
            return nil
        }
        let count = Int(dataSize) / MemoryLayout<AudioDeviceID>.size
        var deviceIDs = [AudioDeviceID](repeating: kAudioObjectUnknown, count: count)
        guard AudioObjectGetPropertyData(
            AudioObjectID(kAudioObjectSystemObject),
            &devicesAddress,
            0,
            nil,
            &dataSize,
            &deviceIDs
        ) == noErr else {
            return nil
        }

        var candidates: [(id: AudioDeviceID, uid: String?, name: String?)] = []
        candidates.reserveCapacity(deviceIDs.count)
        for deviceID in deviceIDs where deviceID != kAudioObjectUnknown {
            guard hasInputStreams(deviceID) else { continue }
            let uid = copyStringProperty(deviceID, selector: kAudioDevicePropertyDeviceUID)
            let name = copyStringProperty(deviceID, selector: kAudioObjectPropertyName)
            candidates.append((id: deviceID, uid: uid, name: name))
        }
        return selectDeskMateVirtualMicDeviceID(from: candidates)
    }

    @discardableResult
    static func setDefaultInputDevice(_ deviceID: AudioDeviceID) -> Bool {
        guard deviceID != kAudioObjectUnknown else { return false }
        var address = AudioObjectPropertyAddress(
            mSelector: kAudioHardwarePropertyDefaultInputDevice,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        var target = deviceID
        let dataSize = UInt32(MemoryLayout<AudioDeviceID>.size)
        let status = AudioObjectSetPropertyData(
            AudioObjectID(kAudioObjectSystemObject),
            &address,
            0,
            nil,
            dataSize,
            &target
        )
        return status == noErr
    }

    private static func hasInputStreams(_ deviceID: AudioDeviceID) -> Bool {
        var address = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyStreams,
            mScope: kAudioObjectPropertyScopeInput,
            mElement: kAudioObjectPropertyElementMain
        )
        var size: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(deviceID, &address, 0, nil, &size) == noErr else {
            return false
        }
        return size >= UInt32(MemoryLayout<AudioStreamID>.size)
    }

    private static func copyStringProperty(
        _ objectID: AudioObjectID,
        selector: AudioObjectPropertySelector
    ) -> String? {
        var address = AudioObjectPropertyAddress(
            mSelector: selector,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        var value: Unmanaged<CFString>?
        var size = UInt32(MemoryLayout<Unmanaged<CFString>?>.size)
        let status = AudioObjectGetPropertyData(objectID, &address, 0, nil, &size, &value)
        guard status == noErr, let cfString = value?.takeRetainedValue() else {
            return nil
        }
        return cfString as String
    }

    static func isDriverInstalled() -> Bool {
        FileManager.default.fileExists(atPath: installedDriverPath)
    }

    static func bundledDriverPath() -> String? {
        let candidate = URL(fileURLWithPath: Bundle.main.bundlePath)
            .appendingPathComponent("Contents/Library/Audio/Plug-Ins/HAL/\(driverName)")
            .path
        if FileManager.default.fileExists(atPath: candidate) {
            return candidate
        }
        return nil
    }

    static func buildInstallShellCommand(
        sourcePath: String,
        ownerUid: uid_t,
        halDir: String = "/Library/Audio/Plug-Ins/HAL",
        installedDriverPath: String = installedDriverPath,
        parentDir: String = shmParentDir,
        shmDir: String = shmDir,
        shmPath: String = shmPath,
        legacyShmPath: String = legacyShmPath,
        legacyAppSupportShmDir: String = legacyAppSupportShmDir,
        legacyAppSupportShmPath: String = legacyAppSupportShmPath
    ) -> String {
        let escapedHalDir = shellEscape(halDir)
        let escapedSrc = shellEscape(sourcePath)
        let escapedDst = shellEscape(installedDriverPath)
        let escapedDstPlist = shellEscape(installedDriverPath + "/Contents/Info.plist")
        let escapedParentDir = shellEscape(parentDir)
        let escapedShmDir = shellEscape(shmDir)
        let escapedShm = shellEscape(shmPath)
        let escapedLegacyShm = shellEscape(legacyShmPath)
        let escapedLegacyAppSupportDir = shellEscape(legacyAppSupportShmDir)
        let escapedLegacyAppSupportShm = shellEscape(legacyAppSupportShmPath)
        let ipcTightSubshell = [
            "umask 007",
            "if [ ! -d \(escapedShmDir) ]; then install -d -m 0700 -o root -g wheel \(escapedShmDir); else chown root:wheel \(escapedShmDir) && chmod 0700 \(escapedShmDir); fi",
            "if [ -L \(escapedShm) ]; then rm -f \(escapedShm); elif [ -e \(escapedShm) ] && [ ! -f \(escapedShm) ]; then echo 'Refusing non-regular SHM path' >&2; exit 1; elif [ -f \(escapedShm) ]; then rm -f \(escapedShm); fi",
            "install -m 0660 -o \(ownerUid) -g _coreaudiod /dev/null \(escapedShm)",
            "test ! -L \(escapedShm) && test -f \(escapedShm) && test \"$(stat -f '%l %u %Sg %Mp%Lp' \(escapedShm))\" = \"1 \(ownerUid) _coreaudiod 0660\"",
            "chown \(ownerUid):_coreaudiod \(escapedShmDir)",
            "chmod 0550 \(escapedShmDir)"
        ].joined(separator: " && ")

        // Run system HAL directory, driver bundle copy, and codesign under `umask 022`
        // so `_coreaudiod` can traverse and load the plugin, and only tighten umask
        // inside a subshell for the dedicated `<installing_uid>:_coreaudiod` IPC
        // directory under `/Library/Preferences/Audio` (which `com.apple.audio.coreaudiod.sb`
        // permits for both read and write; never mutate Apple's parent directory mode).
        return [
            "umask 022",
            "if [ ! -d \(escapedHalDir) ]; then install -d -m 0755 -o root -g wheel \(escapedHalDir); fi",
            "rm -rf \(escapedDst)",
            "cp -R \(escapedSrc) \(escapedDst)",
            "{ xattr -dr com.apple.quarantine \(escapedDst) 2>/dev/null || true; }",
            "chown -R root:wheel \(escapedDst)",
            "chmod -R a+rX,go-w \(escapedDst)",
            "codesign --force --sign - \(escapedDst)",
            "if [ -L \(escapedParentDir) ] || ( [ -e \(escapedParentDir) ] && [ ! -d \(escapedParentDir) ] ); then echo 'Refusing invalid IPC parent directory' >&2; exit 1; fi",
            "if [ ! -d \(escapedParentDir) ]; then install -d -m 0775 -o root -g _coreaudiod \(escapedParentDir); fi",
            "if [ -L \(escapedShmDir) ] || ( [ -e \(escapedShmDir) ] && [ ! -d \(escapedShmDir) ] ); then echo 'Refusing symlink IPC directory' >&2; exit 1; fi",
            "(\(ipcTightSubshell))",
            "test ! -L \(escapedParentDir) && test -d \(escapedParentDir) && test $(( 0$(stat -f '%Lp' \(escapedParentDir)) & 05 )) -eq 5",
            "test ! -L \(escapedShmDir) && test -d \(escapedShmDir) && test \"$(stat -f '%u %Sg %Mp%Lp' \(escapedShmDir))\" = \"\(ownerUid) _coreaudiod 0550\"",
            "test ! -L \(escapedShm) && test -f \(escapedShm) && test \"$(stat -f '%l %u %Sg %Mp%Lp' \(escapedShm))\" = \"1 \(ownerUid) _coreaudiod 0660\"",
            "test -d \(escapedDst) && test $(( 0$(stat -f '%Lp' \(escapedDst)) & 05 )) -eq 5",
            "test -f \(escapedDstPlist) && test $(( 0$(stat -f '%Lp' \(escapedDstPlist)) & 04 )) -eq 4",
            "if [ ! -L \(escapedLegacyAppSupportShm) ] && [ -f \(escapedLegacyAppSupportShm) ]; then rm -f \(escapedLegacyAppSupportShm); fi",
            "if [ ! -L \(escapedLegacyAppSupportDir) ] && [ -d \(escapedLegacyAppSupportDir) ]; then rmdir \(escapedLegacyAppSupportDir) 2>/dev/null || true; fi",
            "if [ ! -L \(escapedLegacyShm) ] && [ -f \(escapedLegacyShm) ]; then rm -f \(escapedLegacyShm); fi",
            "{ launchctl kickstart -kp system/com.apple.audio.coreaudiod >/dev/null 2>&1 || killall coreaudiod >/dev/null 2>&1 || true; }"
        ].joined(separator: " && ")
    }

    static func buildUninstallShellCommand(
        installedDriverPath: String = installedDriverPath,
        shmDir: String = shmDir,
        shmPath: String = shmPath,
        legacyShmPath: String = legacyShmPath,
        legacyAppSupportShmDir: String = legacyAppSupportShmDir,
        legacyAppSupportShmPath: String = legacyAppSupportShmPath
    ) -> String {
        let escapedDst = shellEscape(installedDriverPath)
        let escapedShmDir = shellEscape(shmDir)
        let escapedShm = shellEscape(shmPath)
        let escapedLegacyShm = shellEscape(legacyShmPath)
        let escapedLegacyAppSupportDir = shellEscape(legacyAppSupportShmDir)
        let escapedLegacyAppSupportShm = shellEscape(legacyAppSupportShmPath)
        return [
            "rm -rf \(escapedDst)",
            "if [ ! -L \(escapedShm) ] && [ -f \(escapedShm) ]; then rm -f \(escapedShm); fi",
            "if [ ! -L \(escapedShmDir) ] && [ -d \(escapedShmDir) ]; then rmdir \(escapedShmDir) 2>/dev/null || true; fi",
            "if [ ! -L \(escapedLegacyAppSupportShm) ] && [ -f \(escapedLegacyAppSupportShm) ]; then rm -f \(escapedLegacyAppSupportShm); fi",
            "if [ ! -L \(escapedLegacyAppSupportDir) ] && [ -d \(escapedLegacyAppSupportDir) ]; then rmdir \(escapedLegacyAppSupportDir) 2>/dev/null || true; fi",
            "if [ ! -L \(escapedLegacyShm) ] && [ -f \(escapedLegacyShm) ]; then rm -f \(escapedLegacyShm); fi",
            "{ launchctl kickstart -kp system/com.apple.audio.coreaudiod >/dev/null 2>&1 || killall coreaudiod >/dev/null 2>&1 || true; }"
        ].joined(separator: " && ")
    }

    static func installDriver(completion: @escaping (Result<Void, Error>) -> Void) {
        guard let sourcePath = bundledDriverPath() else {
            DispatchQueue.main.async {
                completion(.failure(VirtualMicError.bundledDriverMissing))
            }
            return
        }
        let shellCommand = buildInstallShellCommand(sourcePath: sourcePath, ownerUid: getuid())
        runPrivilegedShell(shellCommand, prompt: "安装「桌伴副屏麦克风 (DeskMate Mic)」音频插件", completion: completion)
    }

    static func uninstallDriver(completion: @escaping (Result<Void, Error>) -> Void) {
        let shellCommand = buildUninstallShellCommand()
        runPrivilegedShell(shellCommand, prompt: "卸载「桌伴副屏麦克风 (DeskMate Mic)」音频插件", completion: completion)
    }

    private static func shellEscape(_ value: String) -> String {
        "'" + value.replacingOccurrences(of: "'", with: "'\\''") + "'"
    }

    private static func appleScriptEscape(_ value: String) -> String {
        value
            .replacingOccurrences(of: "\\", with: "\\\\")
            .replacingOccurrences(of: "\"", with: "\\\"")
    }

    private static func runPrivilegedShell(
        _ command: String,
        prompt: String,
        completion: @escaping (Result<Void, Error>) -> Void
    ) {
        DispatchQueue.global(qos: .userInitiated).async {
            let script = "do shell script \"\(appleScriptEscape(command))\" with administrator privileges with prompt \"\(appleScriptEscape(prompt))\""
            let process = Process()
            process.executableURL = URL(fileURLWithPath: "/usr/bin/osascript")
            process.arguments = ["-e", script]
            let stderrPipe = Pipe()
            process.standardError = stderrPipe
            process.standardOutput = Pipe()

            do {
                try process.run()
                process.waitUntilExit()
                let errData = stderrPipe.fileHandleForReading.readDataToEndOfFile()
                let errText = String(data: errData, encoding: .utf8)?
                    .trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
                DispatchQueue.main.async {
                    if process.terminationStatus == 0 {
                        completion(.success(()))
                    } else if errText.contains("-128") || errText.localizedCaseInsensitiveContains("cancel") {
                        completion(.failure(VirtualMicError.cancelled))
                    } else {
                        completion(.failure(VirtualMicError.scriptFailed(errText)))
                    }
                }
            } catch {
                DispatchQueue.main.async {
                    completion(.failure(error))
                }
            }
        }
    }
}
