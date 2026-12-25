import Foundation
import IOKit.pwr_mgt

/// Holds an explicit IOKit `PreventUserIdleSystemSleep` assertion while DeskMate has active
/// USB links (or dry-run capture), preventing `powerd` from entering idle system sleep after
/// the display turns off on lock screen—while still allowing displays to sleep normally.
final class PowerKeepAliveController {
    private var assertionID: IOPMAssertionID = 0
    private(set) var isHoldingAssertion = false
    private var userActivityAssertionID: IOPMAssertionID = IOPMAssertionID(kIOPMNullAssertionID)
    private var lastUserActivityWakeUptime: TimeInterval?

    var currentUserActivityAssertionID: IOPMAssertionID {
        userActivityAssertionID
    }

    func update(shouldPreventSleep: Bool) {
        guard shouldPreventSleep != isHoldingAssertion else { return }
        if shouldPreventSleep {
            var id: IOPMAssertionID = 0
            let reason = "DeskMate active USB extended display session" as CFString
            let status = IOPMAssertionCreateWithName(
                kIOPMAssertionTypePreventUserIdleSystemSleep as CFString,
                IOPMAssertionLevel(kIOPMAssertionLevelOn),
                reason,
                &id
            )
            if status == kIOReturnSuccess {
                assertionID = id
                isHoldingAssertion = true
                NSLog("DeskMate: acquired PreventUserIdleSystemSleep assertion (id=%u)", id)
            } else {
                NSLog("DeskMate: failed to acquire PreventUserIdleSystemSleep assertion (status=%d)", status)
            }
        } else {
            release()
        }
    }

    /// Declares transient local user activity to wake sleeping Mac displays when the user touches
    /// or writes on the connected tablet. Throttled to at most once every 2.0s; the system
    /// automatically expires this assertion according to normal display-sleep energy settings.
    func declareUserActivityToWakeDisplay(now: TimeInterval = ProcessInfo.processInfo.systemUptime) {
        if let last = lastUserActivityWakeUptime, (now - last) < 2.0 {
            return
        }
        lastUserActivityWakeUptime = now
        let status = IOPMAssertionDeclareUserActivity(
            "DeskMate user input wake display" as CFString,
            kIOPMUserActiveLocal,
            &userActivityAssertionID
        )
        if status == kIOReturnSuccess {
            NSLog("DeskMate: declared user activity to wake sleeping display (id=%u)", userActivityAssertionID)
        } else {
            NSLog("DeskMate: failed to declare user activity to wake display (status=%d)", status)
        }
    }

    func release() {
        if isHoldingAssertion {
            let id = assertionID
            let status = IOPMAssertionRelease(id)
            assertionID = 0
            isHoldingAssertion = false
            if status == kIOReturnSuccess {
                NSLog("DeskMate: released PreventUserIdleSystemSleep assertion (id=%u)", id)
            } else {
                NSLog("DeskMate: failed to release PreventUserIdleSystemSleep assertion (id=%u status=%d)", id, status)
            }
        }
        let nullID = IOPMAssertionID(kIOPMNullAssertionID)
        if userActivityAssertionID != nullID {
            let uid = userActivityAssertionID
            let status = IOPMAssertionRelease(uid)
            userActivityAssertionID = nullID
            if status == kIOReturnSuccess {
                NSLog("DeskMate: released user activity assertion (id=%u)", uid)
            } else {
                NSLog("DeskMate: failed to release user activity assertion (id=%u status=%d)", uid, status)
            }
        }
    }

    deinit {
        release()
    }
}
