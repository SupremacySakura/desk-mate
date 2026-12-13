import Foundation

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
    static let installedDriverPath = "/Library/Audio/Plug-Ins/HAL/DeskMateVirtualMic.driver"
    static let shmDir = "/Library/Application Support/DeskMate/VirtualMic"
    static let shmPath = "/Library/Application Support/DeskMate/VirtualMic/mic_ring_v2.shm"
    static let legacyShmPath = "/tmp/deskmate_virtual_mic_v1.shm"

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

    static func installDriver(completion: @escaping (Result<Void, Error>) -> Void) {
        guard let sourcePath = bundledDriverPath() else {
            DispatchQueue.main.async {
                completion(.failure(VirtualMicError.bundledDriverMissing))
            }
            return
        }
        let escapedSrc = shellEscape(sourcePath)
        let escapedDst = shellEscape(installedDriverPath)
        let escapedParentDir = shellEscape("/Library/Application Support/DeskMate")
        let escapedShmDir = shellEscape(shmDir)
        let escapedShm = shellEscape(shmPath)
        let escapedLegacyShm = shellEscape(legacyShmPath)
        let ownerUid = getuid()
        // Pre-create and verify the dedicated IPC directory (`<installing_uid>:_coreaudiod`,
        // mode 2770) and shared ring file (`mic_ring_v2.shm`, mode 0660, regular file,
        // non-symlink, st_nlink==1) under `umask 007` so neither App nor coreaudiod needs
        // to create files at runtime and neither is affected by user umask.
        let shellCommand = [
            "umask 007",
            "mkdir -p /Library/Audio/Plug-Ins/HAL",
            "rm -rf \(escapedDst)",
            "cp -R \(escapedSrc) \(escapedDst)",
            "xattr -dr com.apple.quarantine \(escapedDst) 2>/dev/null || true",
            "chown -R root:wheel \(escapedDst)",
            "codesign --force --sign - \(escapedDst)",
            "if [ -L \(escapedParentDir) ] || [ -L \(escapedShmDir) ]; then echo 'Refusing symlink IPC directory' >&2; exit 1; fi",
            "mkdir -p \(escapedShmDir)",
            "chown \(ownerUid):_coreaudiod \(escapedShmDir)",
            "chmod 2770 \(escapedShmDir)",
            "if [ -L \(escapedShm) ]; then rm -f \(escapedShm); elif [ -e \(escapedShm) ] && [ ! -f \(escapedShm) ]; then echo 'Refusing non-regular SHM path' >&2; exit 1; fi",
            "if [ -f \(escapedShm) ] && [ \"$(stat -f '%l' \(escapedShm))\" != \"1\" ]; then rm -f \(escapedShm); fi",
            "if [ ! -e \(escapedShm) ]; then install -m 0660 -o \(ownerUid) -g _coreaudiod /dev/null \(escapedShm); fi",
            "chown \(ownerUid):_coreaudiod \(escapedShm)",
            "chmod 0660 \(escapedShm)",
            "test ! -L \(escapedShm) && test -f \(escapedShm) && test \"$(stat -f '%l %u %Lp' \(escapedShm))\" = \"1 \(ownerUid) 660\"",
            "if [ ! -L \(escapedLegacyShm) ] && [ -f \(escapedLegacyShm) ]; then rm -f \(escapedLegacyShm); fi",
            "launchctl kickstart -kp system/com.apple.audio.coreaudiod >/dev/null 2>&1 || killall coreaudiod >/dev/null 2>&1 || true"
        ].joined(separator: " && ")

        runPrivilegedShell(shellCommand, prompt: "安装「桌伴副屏麦克风 (DeskMate Mic)」音频插件", completion: completion)
    }

    static func uninstallDriver(completion: @escaping (Result<Void, Error>) -> Void) {
        let escapedDst = shellEscape(installedDriverPath)
        let escapedShmDir = shellEscape(shmDir)
        let escapedShm = shellEscape(shmPath)
        let escapedLegacyShm = shellEscape(legacyShmPath)
        let shellCommand = [
            "rm -rf \(escapedDst)",
            "if [ ! -L \(escapedShm) ] && [ -f \(escapedShm) ]; then rm -f \(escapedShm); fi",
            "if [ ! -L \(escapedShmDir) ] && [ -d \(escapedShmDir) ]; then rmdir \(escapedShmDir) 2>/dev/null || true; fi",
            "if [ ! -L \(escapedLegacyShm) ] && [ -f \(escapedLegacyShm) ]; then rm -f \(escapedLegacyShm); fi",
            "launchctl kickstart -kp system/com.apple.audio.coreaudiod >/dev/null 2>&1 || killall coreaudiod >/dev/null 2>&1 || true"
        ].joined(separator: " && ")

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
