import Foundation

/// Desired macOS activation policy for DeskMate's Dock icon visibility.
enum DockActivationPolicy: Equatable {
    case regular
    case accessory
}

/// Pure, testable decision policy controlling whether DeskMate appears in the Dock
/// (`.regular`) or stays menu-bar-only (`.accessory`).
struct DockVisibilityPolicy: Equatable {
    var mainWindowVisible: Bool = true
    var activeModalCount: Int = 0
    var terminationPending: Bool = false

    var targetPolicy: DockActivationPolicy {
        if mainWindowVisible || activeModalCount > 0 || terminationPending {
            return .regular
        }
        return .accessory
    }

    static func desiredPolicy(
        mainWindowVisible: Bool,
        activeModalCount: Int,
        terminationPending: Bool
    ) -> DockActivationPolicy {
        DockVisibilityPolicy(
            mainWindowVisible: mainWindowVisible,
            activeModalCount: activeModalCount,
            terminationPending: terminationPending
        ).targetPolicy
    }
}
