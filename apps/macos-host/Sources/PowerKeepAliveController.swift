import Foundation
import IOKit.pwr_mgt

/// Holds an explicit IOKit `PreventUserIdleSystemSleep` assertion while DeskMate has active
/// USB links (or dry-run capture), preventing `powerd` from entering idle system sleep after
/// the display turns off on lock screen—while still allowing displays to sleep normally.
final class PowerKeepAliveController {
    private var assertionID: IOPMAssertionID = 0
    private(set) var isHoldingAssertion = false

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

    func release() {
        guard isHoldingAssertion else { return }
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

    deinit {
        release()
    }
}
