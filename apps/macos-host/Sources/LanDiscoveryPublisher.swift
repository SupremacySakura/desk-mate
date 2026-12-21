import Foundation

/// Publishes the DeskMate host on the local private network via Bonjour (`_deskmate._tcp.`)
/// with v2 TXT metadata (`v`, `id`, `os`, `name`, `fp`, `port`).
final class LanDiscoveryPublisher: NSObject, NetServiceDelegate {
    enum PublishState: Equatable {
        case idle
        case publishing
        case published
        case failed(String)

        var summaryText: String {
            switch self {
            case .idle:
                return "未广播"
            case .publishing:
                return "正在广播 _deskmate._tcp"
            case .published:
                return "Bonjour 已广播 (_deskmate._tcp)"
            case .failed(let reason):
                return "Bonjour 异常：\(reason)"
            }
        }
    }

    private(set) var state: PublishState = .idle
    var onStateChange: ((PublishState) -> Void)?

    private var service: NetService?
    private var publishedPort: Int = 0
    private var publishedName: String = ""
    private var publishedFingerprint: String = ""

    internal var currentService: NetService? { service }

    func update(enabled: Bool, tcpPort: Int, hostName: String, fingerprint: String) {
        let trimmedName = hostName.trimmingCharacters(in: .whitespacesAndNewlines)
        let effectiveName = trimmedName.isEmpty ? (Host.current().localizedName ?? "Mac") : trimmedName
        let fp16 = String(fingerprint.prefix(16))

        guard enabled, tcpPort > 0, !fp16.isEmpty else {
            stop()
            return
        }

        if service != nil,
           (state == .publishing || state == .published),
           publishedPort == tcpPort,
           publishedName == effectiveName,
           publishedFingerprint == fp16 {
            return
        }

        stop()

        let svc = NetService(
            domain: "local.",
            type: "_deskmate._tcp.",
            name: effectiveName,
            port: Int32(tcpPort)
        )
        svc.delegate = self

        let txtDict: [String: Data] = [
            "v": Data("2".utf8),
            "id": Data(fp16.utf8),
            "os": Data("mac".utf8),
            "name": Data(effectiveName.utf8),
            "fp": Data(fp16.utf8),
            "port": Data(String(tcpPort).utf8),
        ]
        svc.setTXTRecord(NetService.data(fromTXTRecord: txtDict))

        self.service = svc
        self.publishedPort = tcpPort
        self.publishedName = effectiveName
        self.publishedFingerprint = fp16
        setState(.publishing)
        svc.publish()
    }

    func stop() {
        clearService(stopIfNeeded: true)
        setState(.idle)
    }

    private func clearService(stopIfNeeded: Bool) {
        if let svc = service {
            svc.delegate = nil
            if stopIfNeeded {
                svc.stop()
            }
        }
        service = nil
        publishedPort = 0
        publishedName = ""
        publishedFingerprint = ""
    }

    func netServiceDidPublish(_ sender: NetService) {
        guard sender === service else { return }
        setState(.published)
    }

    func netService(_ sender: NetService, didNotPublish errorDict: [String: NSNumber]) {
        guard sender === service else { return }
        clearService(stopIfNeeded: true)
        let code = errorDict[NetService.errorCode]?.intValue ?? 0
        if code == -72008 || code == -65570 {
            setState(.failed("本地网络权限被拒绝，请在「系统设置 → 隐私与安全性 → 本地网络」中允许桌伴副屏"))
        } else {
            setState(.failed("广播失败 (code \(code))，客户端仍可通过手动输入 IP 或二维码连接"))
        }
    }

    func netServiceDidStop(_ sender: NetService) {
        guard sender === service else { return }
        clearService(stopIfNeeded: false)
        if case .failed = state {
            return
        }
        setState(.idle)
    }

    private func setState(_ next: PublishState) {
        guard state != next else { return }
        state = next
        onStateChange?(next)
    }
}
