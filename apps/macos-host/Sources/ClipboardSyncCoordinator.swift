import AppKit
import Foundation

final class ClipboardSyncCoordinator {
    static let shared = ClipboardSyncCoordinator()

    var onToast: ((String, Bool) -> Void)?

    private var guardPtr: OpaquePointer?
    private var pollTimer: Timer?
    private var bridgeHandle: BridgeHandle?
    private var isMonitoring = false
    private var lastObservedChangeCount: Int

    private init() {
        self.guardPtr = dm_clipboard_guard_create(1500)
        self.lastObservedChangeCount = NSPasteboard.general.changeCount
    }

    deinit {
        pollTimer?.invalidate()
        pollTimer = nil
        if let guardPtr {
            dm_clipboard_guard_destroy(guardPtr)
            self.guardPtr = nil
        }
    }

    func updateMonitoring(enabled: Bool, hasEligibleLink: Bool, bridgeHandle: BridgeHandle?) {
        let shouldMonitor = enabled && hasEligibleLink && (bridgeHandle?.isValid == true)
        self.bridgeHandle = shouldMonitor ? bridgeHandle : nil
        guard shouldMonitor != isMonitoring else { return }
        isMonitoring = shouldMonitor

        if shouldMonitor {
            lastObservedChangeCount = NSPasteboard.general.changeCount
            let timer = Timer(timeInterval: 0.4, repeats: true) { [weak self] _ in
                self?.pollPasteboard()
            }
            timer.tolerance = 0.04
            RunLoop.main.add(timer, forMode: .common)
            pollTimer = timer
        } else {
            pollTimer?.invalidate()
            pollTimer = nil
        }
    }

    func stop() {
        updateMonitoring(enabled: false, hasEligibleLink: false, bridgeHandle: nil)
        dm_clipboard_guard_reset(guardPtr)
    }

    func writeRemoteTextToPasteboard(_ text: String, notifyToast: Bool) {
        guard !text.isEmpty else { return }
        let utf8 = Array(text.utf8)
        if let guardPtr {
            utf8.withUnsafeBytes { raw in
                guard let base = raw.bindMemory(to: CChar.self).baseAddress else { return }
                dm_clipboard_guard_record_remote(guardPtr, base, utf8.count)
            }
        }
        let pasteboard = NSPasteboard.general
        pasteboard.clearContents()
        pasteboard.setString(text, forType: .string)
        lastObservedChangeCount = pasteboard.changeCount
        if notifyToast {
            onToast?("已同步移动设备剪贴板", false)
        }
    }

    private func pollPasteboard() {
        guard isMonitoring, let bridgeHandle, let guardPtr else { return }
        let pasteboard = NSPasteboard.general
        let currentCount = pasteboard.changeCount
        guard currentCount != lastObservedChangeCount else { return }
        lastObservedChangeCount = currentCount

        guard let text = pasteboard.string(forType: .string), !text.isEmpty else {
            return
        }
        let utf8 = Array(text.utf8)
        let decision = utf8.withUnsafeBytes { raw -> Int32 in
            guard let base = raw.bindMemory(to: CChar.self).baseAddress else {
                return Int32(DM_CLIPBOARD_IGNORE_EMPTY)
            }
            return dm_clipboard_guard_evaluate_outgoing(guardPtr, base, utf8.count)
        }

        if decision == Int32(DM_CLIPBOARD_TOO_LARGE) {
            onToast?("剪贴板文本超过 64 KB，已跳过同步", true)
            return
        }
        guard decision == Int32(DM_CLIPBOARD_SEND) else {
            return
        }

        utf8.withUnsafeBytes { raw in
            guard let base = raw.bindMemory(to: CChar.self).baseAddress else { return }
            _ = bridgeHandle.withBridge { ptr in
                dm_bridge_broadcast_clipboard(ptr, base, utf8.count)
            }
        }
    }
}
