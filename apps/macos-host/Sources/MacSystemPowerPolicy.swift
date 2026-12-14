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
/// Design goal:
/// - While the screen is locked (or session inactive) with displays still awake, keep SCStream
///   capture and reverse input active so single-display tablet users can see the macOS lock screen
///   and enter their password, while pausing clipboard sync and suppressing layout churn.
/// - Only suspend SCStream capture and block continuous input when displays or the system actually
///   sleep (`displaysSleeping || systemSleeping`), and immediately resume live lock-screen capture
///   as soon as displays wake (`screensDidWake` / `didWake`) even while still locked.
struct MacSystemPowerPolicy: Equatable {
    struct Transition: Equatable {
        let source: MacPowerEventSource
        let wasSystemSleeping: Bool
        let wasCaptureSuspended: Bool
        let wasInputBlocked: Bool
        let wasClipboardBlocked: Bool
        let wasLockedOrSessionInactive: Bool
        let isCaptureSuspended: Bool
        let isInputBlocked: Bool
        let isClipboardBlocked: Bool
        let isLockedOrSessionInactive: Bool

        var enteredCaptureSuspension: Bool { !wasCaptureSuspended && isCaptureSuspended }
        var exitedCaptureSuspension: Bool { wasCaptureSuspended && !isCaptureSuspended }
        var enteredInputBlock: Bool { !wasInputBlocked && isInputBlocked }
        var enteredLockOrSessionInactive: Bool { !wasLockedOrSessionInactive && isLockedOrSessionInactive }
        var exitedLockOrSessionInactive: Bool { wasLockedOrSessionInactive && !isLockedOrSessionInactive }
    }

    var screenLocked: Bool = false
    var sessionInactive: Bool = false
    var displaysSleeping: Bool = false
    var systemSleeping: Bool = false

    /// Capture (SCStream) pauses only while displays are asleep or the system is sleeping,
    /// so lock-screen UI remains live while displays are awake (critical for single-display setups).
    var isCaptureSuspended: Bool {
        displaysSleeping || systemSleeping
    }

    /// Continuous reverse input injection is blocked only while displays or the system are sleeping.
    /// (A one-shot input reset still runs when locking to prevent stuck keys.)
    var isInputBlocked: Bool {
        displaysSleeping || systemSleeping
    }

    /// Clipboard sync pauses during lock screen, inactive session, display sleep, or system sleep
    /// to protect clipboard privacy.
    var isClipboardBlocked: Bool {
        screenLocked || sessionInactive || displaysSleeping || systemSleeping
    }

    /// Ignore external CoreGraphics display-parameter churn while displays are asleep or locked.
    var shouldSuppressExternalLayoutChanges: Bool {
        screenLocked || sessionInactive || displaysSleeping || systemSleeping
    }

    private var isLockedOrSessionInactive: Bool {
        screenLocked || sessionInactive
    }

    @discardableResult
    mutating func apply(_ source: MacPowerEventSource) -> Transition {
        let wasSystemSleeping = systemSleeping
        let wasCaptureSuspended = isCaptureSuspended
        let wasInputBlocked = isInputBlocked
        let wasClipboardBlocked = isClipboardBlocked
        let wasLockedOrSessionInactive = isLockedOrSessionInactive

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
            wasClipboardBlocked: wasClipboardBlocked,
            wasLockedOrSessionInactive: wasLockedOrSessionInactive,
            isCaptureSuspended: isCaptureSuspended,
            isInputBlocked: isInputBlocked,
            isClipboardBlocked: isClipboardBlocked,
            isLockedOrSessionInactive: isLockedOrSessionInactive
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
