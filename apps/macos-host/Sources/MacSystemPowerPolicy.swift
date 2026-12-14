import Foundation

/// System lock, session, display, and sleep events observed by the macOS host.
enum MacPowerEventSource: String, Equatable {
    case screenIsLocked
    case screenIsUnlocked
    case sessionDidResignActive
    case sessionDidBecomeActive
    case screensDidSleep
    case screensDidWake
    case willSleep
    case didWake
}

/// Pure, testable state machine for macOS lock-screen, display-sleep, and system-sleep handling.
///
/// Design goal: during lock screen / display sleep (without actual system sleep), keep USB links
/// and virtual displays alive while gracefully suspending ScreenCaptureKit capture and blocking
/// reverse input injection; resume smoothly on unlock without resetting healthy USB links.
struct MacSystemPowerPolicy: Equatable {
    struct Transition: Equatable {
        let source: MacPowerEventSource
        let wasSystemSleeping: Bool
        let wasCaptureSuspended: Bool
        let wasInputBlocked: Bool
        let isCaptureSuspended: Bool
        let isInputBlocked: Bool

        var enteredCaptureSuspension: Bool { !wasCaptureSuspended && isCaptureSuspended }
        var exitedCaptureSuspension: Bool { wasCaptureSuspended && !isCaptureSuspended }
        var enteredInputBlock: Bool { !wasInputBlocked && isInputBlocked }
    }

    var screenLocked: Bool = false
    var sessionInactive: Bool = false
    var displaysSleeping: Bool = false
    var systemSleeping: Bool = false

    /// Capture (SCStream) and clipboard sync must pause while the screen is locked,
    /// the user session is inactive, displays are asleep, or the system is sleeping.
    var isCaptureSuspended: Bool {
        screenLocked || sessionInactive || displaysSleeping || systemSleeping
    }

    /// Reverse touch/pen/keyboard injection must be blocked while locked, inactive, or sleeping.
    var isInputBlocked: Bool {
        screenLocked || sessionInactive || systemSleeping
    }

    /// Ignore external CoreGraphics display-parameter churn while displays are asleep or locked.
    var shouldSuppressExternalLayoutChanges: Bool {
        screenLocked || sessionInactive || displaysSleeping || systemSleeping
    }

    @discardableResult
    mutating func apply(_ source: MacPowerEventSource) -> Transition {
        let wasSystemSleeping = systemSleeping
        let wasCaptureSuspended = isCaptureSuspended
        let wasInputBlocked = isInputBlocked

        switch source {
        case .screenIsLocked:
            screenLocked = true
        case .screenIsUnlocked:
            screenLocked = false
            sessionInactive = false
        case .sessionDidResignActive:
            sessionInactive = true
        case .sessionDidBecomeActive:
            sessionInactive = false
            screenLocked = false
        case .screensDidSleep:
            displaysSleeping = true
        case .screensDidWake:
            displaysSleeping = false
        case .willSleep:
            systemSleeping = true
        case .didWake:
            systemSleeping = false
            displaysSleeping = false
        }

        return Transition(
            source: source,
            wasSystemSleeping: wasSystemSleeping,
            wasCaptureSuspended: wasCaptureSuspended,
            wasInputBlocked: wasInputBlocked,
            isCaptureSuspended: isCaptureSuspended,
            isInputBlocked: isInputBlocked
        )
    }

    /// Decide whether to invoke `dm_bridge_handle_system_wake(bridge)`.
    ///
    /// Only reset/re-enumerate USB discovery when a real system sleep occurred, or when
    /// no active streaming links remain / a passive disconnect needs recovery. Never invoke
    /// bridge wake on pure lock/display-wake transitions while USB links stayed healthy.
    static func shouldInvokeBridgeSystemWake(
        source: MacPowerEventSource,
        wasSystemSleeping: Bool,
        hasActiveStreamingLinks: Bool,
        hadPassiveDisconnect: Bool
    ) -> Bool {
        switch source {
        case .didWake:
            return true
        case .screenIsUnlocked, .screensDidWake, .sessionDidBecomeActive:
            if wasSystemSleeping {
                return true
            }
            return !hasActiveStreamingLinks || hadPassiveDisconnect
        case .screenIsLocked, .sessionDidResignActive, .screensDidSleep, .willSleep:
            return false
        }
    }

    /// Debounce window before resuming capture / bridge recovery.
    static func wakeRecoveryDebounceSeconds(
        wasSystemSleeping: Bool,
        source: MacPowerEventSource
    ) -> Double {
        if wasSystemSleeping || source == .didWake {
            return 1.5
        }
        return 0.35
    }

    /// Hold `kIOPMAssertionTypePreventUserIdleSystemSleep` only while streaming/active links
    /// exist (or dry-run capture is active), and release immediately on sleep, stop, or quit.
    static func shouldPreventIdleSystemSleep(
        serviceRunning: Bool,
        hasActiveLinks: Bool,
        isDryRunActive: Bool,
        systemSleeping: Bool,
        terminationPending: Bool
    ) -> Bool {
        guard !systemSleeping, !terminationPending else { return false }
        return (serviceRunning && hasActiveLinks) || isDryRunActive
    }
}
