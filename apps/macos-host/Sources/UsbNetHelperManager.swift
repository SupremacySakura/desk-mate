import Darwin
import Foundation

enum UsbNetRoutingMode: String, CaseIterable, Identifiable, Codable, Equatable {
    case directOnly = "direct_only"
    case shareInternet = "share_internet"

    var id: String { rawValue }

    var label: String {
        switch self {
        case .directOnly: return "仅副屏直连"
        case .shareInternet: return "共享手机上网"
        }
    }

    var shortDescription: String {
        switch self {
        case .directOnly:
            return "仅配置子网直连 IP，不修改默认网关或 DNS，避免影响 Mac Wi-Fi。"
        case .shareInternet:
            return "由系统 DHCP 接管 feth 网卡，可同时共享手机蜂窝网络。"
        }
    }
}

struct UsbNetInterfaceStatus: Identifiable, Codable, Equatable {
    var interfaceName: String
    var peerName: String
    var ip: String
    var netmask: String
    var gateway: String
    var mac: String
    var deviceLabel: String
    var state: String
    var routingMode: String
    var rxBytes: UInt64
    var txBytes: UInt64

    var id: String { interfaceName }
}

struct UsbNetHelperState: Equatable {
    var installed = false
    var running = false
    var needsUpgrade = false
    var busy = false
    var enabled = true
    var routingMode: UsbNetRoutingMode = .directOnly
    var configPersisted = true
    var configPersistError: String = ""
    var installedVersion: String = ""
    var installedBuild: Int = 0
    var activeInterfaces: [UsbNetInterfaceStatus] = []
    var tetherKitConflict = false
    var conflictProcess: String = ""
    var statusMessage: String = ""
    var lastError: String? = nil
    var rxBytes: UInt64 = 0
    var txBytes: UInt64 = 0

    var activeIps: [String] {
        activeInterfaces.map(\.ip).filter { !$0.isEmpty }
    }
}

enum UsbNetHelperError: LocalizedError {
    case bundledHelperMissing
    case cancelled
    case scriptFailed(String)
    case ipcUnavailable(String)
    case configPersistFailed(message: String, state: UsbNetHelperState)

    var errorDescription: String? {
        switch self {
        case .bundledHelperMissing:
            return "应用包内未找到 DeskMateUsbNetHelper，请重新编译或重装桌伴副屏。"
        case .cancelled:
            return "已取消管理员授权。"
        case .scriptFailed(let detail):
            return detail.isEmpty ? "执行内置 USB 网络共享组件安装命令失败。" : detail
        case .ipcUnavailable(let detail):
            return detail.isEmpty ? "无法连接内置 USB 网络共享后台服务。" : detail
        case .configPersistFailed(let message, _):
            if message.contains("写入磁盘失败") {
                return message
            }
            return message.isEmpty
                ? "配置已在当前会话生效，但写入磁盘失败（重启后台服务后将恢复旧配置），请重试。"
                : "配置已在当前会话生效，但写入磁盘失败（重启后台服务后将恢复旧配置）：\(message)"
        }
    }
}

private struct UsbNetIpcResponse: Decodable {
    let ok: Bool
    let version: String?
    let build: Int?
    let running: Bool?
    let enabled: Bool?
    let routingMode: String?
    let configPersisted: Bool?
    let configPersistError: String?
    let tetherKitConflict: Bool?
    let conflictProcess: String?
    let statusMessage: String?
    let lastError: String?
    let rxBytes: UInt64?
    let txBytes: UInt64?
    let activeInterfaces: [UsbNetInterfaceStatus]?
    let error: String?
}

enum UsbNetHelperManager {
    static let expectedVersion = "1.0.2"
    static let expectedBuild = 3

    static let helperName = "DeskMateUsbNetHelper"
    static let libusbDylibName = "libusb-1.0.0.dylib"
    static let launchDaemonLabel = "dev.deskmate.usbnet"
    static let launchDaemonPlistPath = "/Library/LaunchDaemons/dev.deskmate.usbnet.plist"
    static let parentDir = "/Library/Application Support/DeskMate"
    static let supportDir = "/Library/Application Support/DeskMate/UsbNet"
    static let installedHelperPath = "/Library/Application Support/DeskMate/UsbNet/DeskMateUsbNetHelper"
    static let installedLibusbPath = "/Library/Application Support/DeskMate/UsbNet/libusb-1.0.0.dylib"
    static let configPath = "/Library/Application Support/DeskMate/UsbNet/config.json"
    static let socketPath = "/Library/Application Support/DeskMate/UsbNet/control.sock"
    static let managedInterfacesPath = "/Library/Application Support/DeskMate/UsbNet/managed_interfaces.txt"

    static func isHelperInstalled(
        installedHelperPath: String = installedHelperPath,
        launchDaemonPlistPath: String = launchDaemonPlistPath
    ) -> Bool {
        let fm = FileManager.default
        return fm.fileExists(atPath: installedHelperPath) &&
            fm.fileExists(atPath: launchDaemonPlistPath)
    }

    static func bundledHelperPath() -> String? {
        let candidate = URL(fileURLWithPath: Bundle.main.bundlePath)
            .appendingPathComponent("Contents/Library/Helpers/\(helperName)")
            .path
        if FileManager.default.fileExists(atPath: candidate) {
            return candidate
        }
        return nil
    }

    static func bundledLibusbPath() -> String? {
        let candidate = URL(fileURLWithPath: Bundle.main.bundlePath)
            .appendingPathComponent("Contents/Frameworks/\(libusbDylibName)")
            .path
        if FileManager.default.fileExists(atPath: candidate) {
            return candidate
        }
        return nil
    }

    static func buildLaunchDaemonPlist(
        installedHelperPath: String = installedHelperPath,
        supportDir: String = supportDir,
        socketPath: String = socketPath,
        ownerUid: uid_t,
        label: String = launchDaemonLabel
    ) -> String {
        func xmlEscape(_ s: String) -> String {
            s.replacingOccurrences(of: "&", with: "&amp;")
                .replacingOccurrences(of: "<", with: "&lt;")
                .replacingOccurrences(of: ">", with: "&gt;")
        }
        return """
        <?xml version="1.0" encoding="UTF-8"?>
        <!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
        <plist version="1.0">
        <dict>
            <key>Label</key>
            <string>\(xmlEscape(label))</string>
            <key>ProgramArguments</key>
            <array>
                <string>\(xmlEscape(installedHelperPath))</string>
                <string>--config-dir</string>
                <string>\(xmlEscape(supportDir))</string>
                <string>--socket</string>
                <string>\(xmlEscape(socketPath))</string>
                <string>--owner-uid</string>
                <string>\(ownerUid)</string>
            </array>
            <key>RunAtLoad</key>
            <true/>
            <key>KeepAlive</key>
            <true/>
            <key>ProcessType</key>
            <string>Interactive</string>
            <key>StandardOutPath</key>
            <string>/dev/null</string>
            <key>StandardErrorPath</key>
            <string>/var/log/deskmate-usbnet.log</string>
        </dict>
        </plist>
        """
    }

    static func buildInstallShellCommand(
        sourceHelperPath: String,
        sourceLibusbPath: String? = nil,
        ownerUid: uid_t,
        parentDir: String = parentDir,
        supportDir: String = supportDir,
        installedHelperPath: String = installedHelperPath,
        installedLibusbPath: String = installedLibusbPath,
        configPath: String = configPath,
        socketPath: String = socketPath,
        launchDaemonPlistPath: String = launchDaemonPlistPath,
        launchDaemonLabel: String = launchDaemonLabel,
        initialRoutingMode: UsbNetRoutingMode = .directOnly
    ) -> String {
        let eSrcHelper = shellEscape(sourceHelperPath)
        let eParentDir = shellEscape(parentDir)
        let eSupportDir = shellEscape(supportDir)
        let eDstHelper = shellEscape(installedHelperPath)
        let eDstLibusb = shellEscape(installedLibusbPath)
        let eConfig = shellEscape(configPath)
        let ePlist = shellEscape(launchDaemonPlistPath)
        let eServiceTarget = shellEscape("system/\(launchDaemonLabel)")
        let plistContents = buildLaunchDaemonPlist(
            installedHelperPath: installedHelperPath,
            supportDir: supportDir,
            socketPath: socketPath,
            ownerUid: ownerUid,
            label: launchDaemonLabel
        )
        let ePlistContents = shellEscape(plistContents)
        let initialConfigJson = "{\"enabled\":true,\"routingMode\":\"\(initialRoutingMode.rawValue)\"}\n"
        let eInitialConfig = shellEscape(initialConfigJson)

        var steps: [String] = [
            "umask 022",
            "test -f \(eSrcHelper)",
            "if [ -L \(eParentDir) ] || ( [ -e \(eParentDir) ] && [ ! -d \(eParentDir) ] ); then echo 'Refusing invalid parent directory' >&2; exit 1; fi",
            "if [ ! -d \(eParentDir) ]; then install -d -m 0755 -o root -g wheel \(eParentDir); else chown root:wheel \(eParentDir) && chmod 0755 \(eParentDir); fi",
            "if [ -L \(eSupportDir) ] || ( [ -e \(eSupportDir) ] && [ ! -d \(eSupportDir) ] ); then echo 'Refusing symlink UsbNet directory' >&2; exit 1; fi",
            "if [ ! -d \(eSupportDir) ]; then install -d -m 0755 -o root -g wheel \(eSupportDir); else chown root:wheel \(eSupportDir) && chmod 0755 \(eSupportDir); fi",
            "if [ -L \(eDstHelper) ]; then rm -f \(eDstHelper); fi",
            "cp -f \(eSrcHelper) \(eDstHelper)",
            "{ xattr -d com.apple.quarantine \(eDstHelper) 2>/dev/null || true; }",
            "chown root:wheel \(eDstHelper)",
            "chmod 0755 \(eDstHelper)",
            "codesign --force --sign - \(eDstHelper)"
        ]

        if let sourceLibusbPath, !sourceLibusbPath.isEmpty {
            let eSrcLibusb = shellEscape(sourceLibusbPath)
            steps.append(contentsOf: [
                "test -f \(eSrcLibusb)",
                "if [ -L \(eDstLibusb) ]; then rm -f \(eDstLibusb); fi",
                "cp -f \(eSrcLibusb) \(eDstLibusb)",
                "{ xattr -d com.apple.quarantine \(eDstLibusb) 2>/dev/null || true; }",
                "chown root:wheel \(eDstLibusb)",
                "chmod 0755 \(eDstLibusb)",
                "codesign --force --sign - \(eDstLibusb)"
            ])
        }

        steps.append(contentsOf: [
            "if [ -L \(eConfig) ]; then echo 'Refusing symlink config path' >&2; exit 1; fi",
            "if [ ! -e \(eConfig) ]; then printf '%s' \(eInitialConfig) > \(eConfig) && chown root:wheel \(eConfig) && chmod 0644 \(eConfig); fi",
            "if [ -L \(ePlist) ]; then echo 'Refusing symlink LaunchDaemon plist' >&2; exit 1; fi",
            "printf '%s\\n' \(ePlistContents) > \(ePlist)",
            "chown root:wheel \(ePlist)",
            "chmod 0644 \(ePlist)",
            "test ! -L \(eParentDir) && test -d \(eParentDir) && test \"$(stat -f '%Mp%Lp' \(eParentDir))\" = \"0755\"",
            "test ! -L \(eSupportDir) && test -d \(eSupportDir) && test \"$(stat -f '%Mp%Lp' \(eSupportDir))\" = \"0755\"",
            "test ! -L \(eDstHelper) && test -f \(eDstHelper) && test \"$(stat -f '%Mp%Lp' \(eDstHelper))\" = \"0755\"",
            "test ! -L \(ePlist) && test -f \(ePlist) && test \"$(stat -f '%Mp%Lp' \(ePlist))\" = \"0644\"",
            "{ launchctl bootout \(eServiceTarget) >/dev/null 2>&1 || true; }",
            "launchctl bootstrap system \(ePlist)",
            "{ launchctl kickstart -k \(eServiceTarget) >/dev/null 2>&1 || true; }"
        ])

        return steps.joined(separator: " && ")
    }

    static func buildUninstallShellCommand(
        supportDir: String = supportDir,
        installedHelperPath: String = installedHelperPath,
        installedLibusbPath: String = installedLibusbPath,
        configPath: String = configPath,
        socketPath: String = socketPath,
        managedInterfacesPath: String = managedInterfacesPath,
        launchDaemonPlistPath: String = launchDaemonPlistPath,
        launchDaemonLabel: String = launchDaemonLabel
    ) -> String {
        let eSupportDir = shellEscape(supportDir)
        let eDstHelper = shellEscape(installedHelperPath)
        let eDstLibusb = shellEscape(installedLibusbPath)
        let eConfig = shellEscape(configPath)
        let eSocket = shellEscape(socketPath)
        let eManaged = shellEscape(managedInterfacesPath)
        let ePlist = shellEscape(launchDaemonPlistPath)
        let eServiceTarget = shellEscape("system/\(launchDaemonLabel)")

        let cleanupManaged = "{ if [ ! -L \(eManaged) ] && [ -f \(eManaged) ]; then while IFS= read -r iface; do case \"$iface\" in feth[0-9]*) /usr/sbin/ipconfig set \"$iface\" NONE >/dev/null 2>&1 || true; /sbin/ifconfig \"$iface\" down >/dev/null 2>&1 || true; /sbin/ifconfig \"$iface\" destroy >/dev/null 2>&1 || true ;; esac; done < \(eManaged); rm -f \(eManaged); fi; }"

        return [
            "{ launchctl bootout \(eServiceTarget) >/dev/null 2>&1 || true; }",
            "if [ ! -L \(ePlist) ] && [ -f \(ePlist) ]; then rm -f \(ePlist); fi",
            cleanupManaged,
            "if [ ! -L \(eDstHelper) ] && [ -f \(eDstHelper) ]; then rm -f \(eDstHelper); fi",
            "if [ ! -L \(eDstLibusb) ] && [ -f \(eDstLibusb) ]; then rm -f \(eDstLibusb); fi",
            "if [ ! -L \(eSocket) ] && [ -S \(eSocket) ]; then rm -f \(eSocket); fi",
            "if [ ! -L \(eConfig) ] && [ -f \(eConfig) ]; then rm -f \(eConfig); fi",
            "if [ ! -L \(eSupportDir) ] && [ -d \(eSupportDir) ]; then rmdir \(eSupportDir) 2>/dev/null || true; fi"
        ].joined(separator: " && ")
    }

    static func installHelper(
        initialRoutingMode: UsbNetRoutingMode = .directOnly,
        completion: @escaping (Result<Void, Error>) -> Void
    ) {
        guard let sourceHelperPath = bundledHelperPath() else {
            DispatchQueue.main.async {
                completion(.failure(UsbNetHelperError.bundledHelperMissing))
            }
            return
        }
        let sourceLibusbPath = bundledLibusbPath()
        let cmd = buildInstallShellCommand(
            sourceHelperPath: sourceHelperPath,
            sourceLibusbPath: sourceLibusbPath,
            ownerUid: getuid(),
            initialRoutingMode: initialRoutingMode
        )
        runPrivilegedShell(cmd, prompt: "安装「桌伴副屏」内置 USB 网络共享（RNDIS）后台服务", completion: completion)
    }

    static func uninstallHelper(completion: @escaping (Result<Void, Error>) -> Void) {
        let cmd = buildUninstallShellCommand()
        runPrivilegedShell(cmd, prompt: "卸载「桌伴副屏」内置 USB 网络共享（RNDIS）后台服务", completion: completion)
    }

    static func shellEscape(_ value: String) -> String {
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
                        completion(.failure(UsbNetHelperError.cancelled))
                    } else {
                        completion(.failure(UsbNetHelperError.scriptFailed(errText)))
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

final class UsbNetHelperClient {
    private let socketPath: String
    private let queue = DispatchQueue(label: "dev.deskmate.usbnet.ipc", qos: .utility)

    init(socketPath: String = UsbNetHelperManager.socketPath) {
        self.socketPath = socketPath
    }

    func queryStatus(completion: @escaping (Result<UsbNetHelperState, Error>) -> Void) {
        sendCommand("{\"cmd\":\"status\"}\n", completion: completion)
    }

    func setConfig(
        enabled: Bool? = nil,
        routingMode: UsbNetRoutingMode? = nil,
        completion: @escaping (Result<UsbNetHelperState, Error>) -> Void
    ) {
        var fields = ["\"cmd\":\"set_config\""]
        if let enabled {
            fields.append("\"enabled\":\(enabled ? "true" : "false")")
        }
        if let routingMode {
            fields.append("\"routingMode\":\"\(routingMode.rawValue)\"")
        }
        sendCommand("{\(fields.joined(separator: ","))}\n", completion: completion)
    }

    func reconnect(completion: @escaping (Result<UsbNetHelperState, Error>) -> Void) {
        sendCommand("{\"cmd\":\"reconnect\"}\n", completion: completion)
    }

    private func sendCommand(
        _ jsonLine: String,
        completion: @escaping (Result<UsbNetHelperState, Error>) -> Void
    ) {
        let path = self.socketPath
        queue.async {
            let result = Self.exchangeSync(socketPath: path, payload: jsonLine)
            DispatchQueue.main.async {
                completion(result)
            }
        }
    }

    static func exchangeSync(socketPath: String, payload: String) -> Result<UsbNetHelperState, Error> {
        let fd = Darwin.socket(AF_UNIX, SOCK_STREAM, 0)
        guard fd >= 0 else {
            return .failure(UsbNetHelperError.ipcUnavailable("socket() failed"))
        }
        defer { Darwin.close(fd) }

        var tv = timeval(tv_sec: 0, tv_usec: 600_000)
        _ = withUnsafePointer(to: &tv) { ptr in
            Darwin.setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, ptr, socklen_t(MemoryLayout<timeval>.size))
        }
        _ = withUnsafePointer(to: &tv) { ptr in
            Darwin.setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, ptr, socklen_t(MemoryLayout<timeval>.size))
        }

        var addr = sockaddr_un()
        addr.sun_family = sa_family_t(AF_UNIX)
        let pathBytes = Array(socketPath.utf8)
        let maxLen = MemoryLayout.size(ofValue: addr.sun_path)
        guard pathBytes.count < maxLen else {
            return .failure(UsbNetHelperError.ipcUnavailable("socket path too long"))
        }
        withUnsafeMutablePointer(to: &addr.sun_path) { ptr in
            ptr.withMemoryRebound(to: CChar.self, capacity: maxLen) { dst in
                for (idx, b) in pathBytes.enumerated() {
                    dst[idx] = CChar(bitPattern: b)
                }
                dst[pathBytes.count] = 0
            }
        }

        let connectRC = withUnsafePointer(to: &addr) { ptr in
            ptr.withMemoryRebound(to: sockaddr.self, capacity: 1) { sa in
                Darwin.connect(fd, sa, socklen_t(MemoryLayout<sockaddr_un>.size))
            }
        }
        guard connectRC == 0 else {
            return .failure(UsbNetHelperError.ipcUnavailable("connect() failed (\(errno))"))
        }

        let reqData = Data(payload.utf8)
        let sent = reqData.withUnsafeBytes { raw -> Int in
            guard let base = raw.baseAddress else { return -1 }
            return Darwin.send(fd, base, reqData.count, 0)
        }
        guard sent == reqData.count else {
            return .failure(UsbNetHelperError.ipcUnavailable("send() failed"))
        }

        var respData = Data()
        var buf = [UInt8](repeating: 0, count: 1024)
        while respData.count < 65536 {
            let n = Darwin.recv(fd, &buf, buf.count, 0)
            if n > 0 {
                respData.append(contentsOf: buf[0..<n])
                if buf[0..<n].contains(0x0A) {
                    break
                }
            } else {
                break
            }
        }
        guard !respData.isEmpty else {
            return .failure(UsbNetHelperError.ipcUnavailable("empty IPC reply"))
        }
        return decodeIpcResponse(respData)
    }

    static func decodeIpcResponse(_ respData: Data) -> Result<UsbNetHelperState, Error> {
        guard let decoded = try? JSONDecoder().decode(UsbNetIpcResponse.self, from: respData) else {
            return .failure(UsbNetHelperError.ipcUnavailable("invalid JSON reply"))
        }
        let hasSnapshot = decoded.version != nil ||
            decoded.running != nil ||
            decoded.enabled != nil ||
            decoded.routingMode != nil ||
            decoded.configPersisted != nil
        if !decoded.ok {
            if hasSnapshot && decoded.configPersisted == false {
                let state = makeState(from: decoded)
                let detail = !state.configPersistError.isEmpty
                    ? state.configPersistError
                    : (decoded.error ?? state.lastError ?? "")
                return .failure(UsbNetHelperError.configPersistFailed(message: detail, state: state))
            }
            return .failure(UsbNetHelperError.ipcUnavailable(decoded.error ?? "helper rejected command"))
        }
        return .success(makeState(from: decoded))
    }

    private static func makeState(from decoded: UsbNetIpcResponse) -> UsbNetHelperState {
        var state = UsbNetHelperState()
        state.installed = true
        state.running = decoded.running ?? false
        state.installedVersion = decoded.version ?? ""
        state.installedBuild = decoded.build ?? 0
        state.needsUpgrade = (state.installedVersion != UsbNetHelperManager.expectedVersion) ||
            (state.installedBuild != UsbNetHelperManager.expectedBuild)
        state.enabled = decoded.enabled ?? true
        state.routingMode = UsbNetRoutingMode(rawValue: decoded.routingMode ?? "") ?? .directOnly
        state.configPersisted = decoded.configPersisted ?? true
        state.configPersistError = decoded.configPersistError ?? ""
        state.activeInterfaces = decoded.activeInterfaces ?? []
        state.tetherKitConflict = decoded.tetherKitConflict ?? false
        state.conflictProcess = decoded.conflictProcess ?? ""
        state.statusMessage = decoded.statusMessage ?? ""
        if let err = decoded.lastError, !err.isEmpty {
            state.lastError = err
        } else if !state.configPersisted {
            state.lastError = state.configPersistError.isEmpty
                ? "配置已在当前会话生效，但写入磁盘失败（重启后台服务后将恢复旧配置），请重试。"
                : "配置已在当前会话生效，但写入磁盘失败（重启后台服务后将恢复旧配置）：\(state.configPersistError)"
        }
        state.rxBytes = decoded.rxBytes ?? 0
        state.txBytes = decoded.txBytes ?? 0
        return state
    }
}
