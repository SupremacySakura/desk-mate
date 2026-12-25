import Foundation

/// Thread-safe lifetime guard for the C `DMBridge*` pointer.
/// Cross-thread callers (VideoToolbox callbacks, CoreAudio IO, SCStream captureQueue,
/// clipboard polling, and main thread) access the bridge strictly inside `withBridge(_:)`.
/// Teardown invokes `invalidateAndDestroy()`, which waits until every in-flight reader
/// completes before invoking the destroy closure once.
final class BridgeHandle {
    private let condition = NSCondition()
    private var pointer: OpaquePointer?
    private var inFlightReaders = 0
    private var invalidated = false
    private let destroy: (OpaquePointer) -> Void

    init(
        _ pointer: OpaquePointer,
        destroy: @escaping (OpaquePointer) -> Void = { dm_bridge_destroy($0) }
    ) {
        self.pointer = pointer
        self.destroy = destroy
    }

    var isValid: Bool {
        condition.lock()
        defer { condition.unlock() }
        return !invalidated && pointer != nil
    }

    @discardableResult
    func withBridge<T>(_ body: (OpaquePointer) -> T) -> T? {
        condition.lock()
        guard !invalidated, let ptr = pointer else {
            condition.unlock()
            return nil
        }
        inFlightReaders += 1
        condition.unlock()

        defer {
            condition.lock()
            inFlightReaders -= 1
            if inFlightReaders == 0 && invalidated {
                condition.broadcast()
            }
            condition.unlock()
        }
        return body(ptr)
    }

    func invalidateAndDestroy() {
        condition.lock()
        invalidated = true
        while inFlightReaders > 0 {
            condition.wait()
        }
        guard let ptr = pointer else {
            condition.unlock()
            return
        }
        pointer = nil
        condition.unlock()
        destroy(ptr)
    }

    deinit {
        invalidateAndDestroy()
    }
}
