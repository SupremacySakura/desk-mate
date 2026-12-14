import Foundation

@main
struct DockPowerPolicyTests {
    static func main() {
        testDockVisibilityPolicyMatrix()
        testLockDisplaySleepNotificationWakeUnlockFlow()
        testPowerKeepAliveAssertionPolicy()
        testSystemSleepWakeOntoLockScreenFlow()
        testRapidLockUnlockAndPassiveDisconnectRecovery()
        testDisplayOnlySleepWithoutLock()
        testFastUserSwitchSessionRecovery()
        print("PASS dock and power policy")
    }

    private static func testDockVisibilityPolicyMatrix() {
        // Default launch: main window visible -> .regular
        let launch = DockVisibilityPolicy()
        expect(launch.targetPolicy == .regular, "launch default keeps Dock icon (.regular)")

        // Closing main window with no modals and not quitting -> .accessory
        expect(
            DockVisibilityPolicy.desiredPolicy(
                mainWindowVisible: false,
                activeModalCount: 0,
                terminationPending: false
            ) == .accessory,
            "closing main window hides Dock icon (.accessory)"
        )

        // Modal dialog open while main window closed -> .regular
        expect(
            DockVisibilityPolicy.desiredPolicy(
                mainWindowVisible: false,
                activeModalCount: 1,
                terminationPending: false
            ) == .regular,
            "active modal keeps Dock icon visible (.regular)"
        )
        expect(
            DockVisibilityPolicy.desiredPolicy(
                mainWindowVisible: false,
                activeModalCount: 2,
                terminationPending: false
            ) == .regular,
            "nested modals keep Dock icon visible (.regular)"
        )

        // Modal dismissed while main window still closed -> back to .accessory
        expect(
            DockVisibilityPolicy.desiredPolicy(
                mainWindowVisible: false,
                activeModalCount: 0,
                terminationPending: false
            ) == .accessory,
            "dismissing modal restores .accessory when main window is closed"
        )

        // Reopening main window (or settings / check for updates) -> .regular
        expect(
            DockVisibilityPolicy.desiredPolicy(
                mainWindowVisible: true,
                activeModalCount: 0,
                terminationPending: false
            ) == .regular,
            "reopening main window restores Dock icon (.regular)"
        )

        // Terminating while main window closed -> stays .regular (never switches to .accessory)
        expect(
            DockVisibilityPolicy.desiredPolicy(
                mainWindowVisible: false,
                activeModalCount: 0,
                terminationPending: true
            ) == .regular,
            "termination pending prevents switching to .accessory"
        )
    }

    private static func testLockDisplaySleepNotificationWakeUnlockFlow() {
        var policy = MacSystemPowerPolicy()
        expect(!policy.isCaptureSuspended, "initial state does not suspend capture")
        expect(!policy.isInputBlocked, "initial state does not block input")
        expect(!policy.shouldSuppressExternalLayoutChanges, "initial state allows external layout changes")

        // 1. User locks screen
        let lockT = policy.apply(.screenIsLocked)
        expect(lockT.enteredCaptureSuspension, "locking screen enters capture suspension")
        expect(lockT.enteredInputBlock, "locking screen enters input block")
        expect(policy.isCaptureSuspended, "locked screen suspends capture")
        expect(policy.isInputBlocked, "locked screen blocks input")
        expect(policy.shouldSuppressExternalLayoutChanges, "locked screen suppresses external layout changes")
        expect(
            !MacSystemPowerPolicy.shouldInvokeBridgeSystemWake(
                source: .screenIsLocked,
                wasSystemSleeping: lockT.wasSystemSleeping,
                hasActiveStreamingLinks: true,
                hadPassiveDisconnect: false
            ),
            "lock event must not invoke bridge system wake"
        )

        // 2. Display turns off while locked
        let sleepDispT = policy.apply(.screensDidSleep)
        expect(!sleepDispT.enteredCaptureSuspension, "already suspended before display sleep")
        expect(policy.displaysSleeping, "displaysSleeping becomes true")
        expect(policy.isCaptureSuspended, "display sleep keeps capture suspended")
        expect(policy.isInputBlocked, "display sleep while locked keeps input blocked")
        expect(policy.shouldSuppressExternalLayoutChanges, "display sleep suppresses layout changes")

        // 3. Notification wakes display briefly while still locked
        let wakeDispT = policy.apply(.screensDidWake)
        expect(!wakeDispT.wasSystemSleeping, "no system sleep occurred")
        expect(!policy.displaysSleeping, "displaysSleeping clears on screensDidWake")
        expect(policy.screenLocked, "screen remains locked")
        expect(policy.isCaptureSuspended, "notification wake while locked keeps capture suspended")
        expect(policy.isInputBlocked, "notification wake while locked keeps input blocked")
        expect(policy.shouldSuppressExternalLayoutChanges, "notification wake while locked still suppresses layout changes")
        expect(
            !MacSystemPowerPolicy.shouldInvokeBridgeSystemWake(
                source: .screensDidWake,
                wasSystemSleeping: false,
                hasActiveStreamingLinks: true,
                hadPassiveDisconnect: false
            ),
            "notification wake with healthy streaming link must not invoke bridge system wake"
        )

        // 4. User unlocks screen
        let unlockT = policy.apply(.screenIsUnlocked)
        expect(!unlockT.wasSystemSleeping, "unlock after lock-only did not sleep")
        expect(unlockT.exitedCaptureSuspension, "unlock exits capture suspension")
        expect(!policy.isCaptureSuspended, "unlock resumes capture")
        expect(!policy.isInputBlocked, "unlock unblocks input")
        expect(!policy.shouldSuppressExternalLayoutChanges, "unlock allows layout changes")
        expect(
            !MacSystemPowerPolicy.shouldInvokeBridgeSystemWake(
                source: .screenIsUnlocked,
                wasSystemSleeping: false,
                hasActiveStreamingLinks: true,
                hadPassiveDisconnect: false
            ),
            "unlock without system sleep and healthy USB link must not invoke bridge system wake"
        )
        expect(
            abs(MacSystemPowerPolicy.wakeRecoveryDebounceSeconds(
                wasSystemSleeping: false,
                source: .screenIsUnlocked
            ) - 0.35) < 0.0001,
            "pure unlock uses fast 0.35s recovery debounce"
        )
    }

    private static func testPowerKeepAliveAssertionPolicy() {
        // Active USB link while service running (including during lock/display sleep) -> prevent idle system sleep
        expect(
            MacSystemPowerPolicy.shouldPreventIdleSystemSleep(
                serviceRunning: true,
                hasActiveLinks: true,
                isDryRunActive: false,
                systemSleeping: false,
                terminationPending: false
            ),
            "active USB links hold idle-system-sleep assertion"
        )

        // Dry-run capture active -> prevent idle system sleep
        expect(
            MacSystemPowerPolicy.shouldPreventIdleSystemSleep(
                serviceRunning: false,
                hasActiveLinks: false,
                isDryRunActive: true,
                systemSleeping: false,
                terminationPending: false
            ),
            "active dry-run holds idle-system-sleep assertion"
        )

        // No active links -> release assertion so idle Mac can sleep
        expect(
            !MacSystemPowerPolicy.shouldPreventIdleSystemSleep(
                serviceRunning: true,
                hasActiveLinks: false,
                isDryRunActive: false,
                systemSleeping: false,
                terminationPending: false
            ),
            "no active links releases assertion"
        )

        // Service stopped -> release assertion
        expect(
            !MacSystemPowerPolicy.shouldPreventIdleSystemSleep(
                serviceRunning: false,
                hasActiveLinks: true,
                isDryRunActive: false,
                systemSleeping: false,
                terminationPending: false
            ),
            "stopped service releases assertion"
        )

        // System entering real sleep -> release assertion immediately
        expect(
            !MacSystemPowerPolicy.shouldPreventIdleSystemSleep(
                serviceRunning: true,
                hasActiveLinks: true,
                isDryRunActive: false,
                systemSleeping: true,
                terminationPending: false
            ),
            "willSleep releases assertion"
        )

        // App terminating -> release assertion immediately
        expect(
            !MacSystemPowerPolicy.shouldPreventIdleSystemSleep(
                serviceRunning: true,
                hasActiveLinks: true,
                isDryRunActive: true,
                systemSleeping: false,
                terminationPending: true
            ),
            "termination pending releases assertion"
        )
    }

    private static func testSystemSleepWakeOntoLockScreenFlow() {
        var policy = MacSystemPowerPolicy()
        _ = policy.apply(.screenIsLocked)
        _ = policy.apply(.willSleep)
        expect(policy.systemSleeping, "willSleep sets systemSleeping")
        expect(policy.isCaptureSuspended, "willSleep suspends capture")
        expect(policy.isInputBlocked, "willSleep blocks input")
        expect(
            !MacSystemPowerPolicy.shouldPreventIdleSystemSleep(
                serviceRunning: true,
                hasActiveLinks: true,
                isDryRunActive: false,
                systemSleeping: policy.systemSleeping,
                terminationPending: false
            ),
            "willSleep releases idle sleep assertion"
        )

        // Lid opens onto lock screen: didWake fires while still locked
        let wakeT = policy.apply(.didWake)
        expect(wakeT.wasSystemSleeping, "didWake reports wasSystemSleeping == true")
        expect(!policy.systemSleeping, "didWake clears systemSleeping")
        expect(!policy.displaysSleeping, "didWake clears displaysSleeping")
        expect(policy.screenLocked, "didWake preserves screenLocked until unlock")
        expect(policy.isCaptureSuspended, "still suspended on lock screen after didWake")
        expect(policy.isInputBlocked, "still blocks input on lock screen after didWake")
        expect(
            MacSystemPowerPolicy.shouldInvokeBridgeSystemWake(
                source: .didWake,
                wasSystemSleeping: wakeT.wasSystemSleeping,
                hasActiveStreamingLinks: true,
                hadPassiveDisconnect: false
            ),
            "real didWake invokes bridge system wake even when locked"
        )
        expect(
            abs(MacSystemPowerPolicy.wakeRecoveryDebounceSeconds(
                wasSystemSleeping: wakeT.wasSystemSleeping,
                source: .didWake
            ) - 1.5) < 0.0001,
            "real didWake uses 1.5s recovery debounce"
        )

        // User unlocks after lid-open wake
        let unlockT = policy.apply(.screenIsUnlocked)
        expect(unlockT.exitedCaptureSuspension, "unlocking after didWake exits capture suspension")
        expect(!policy.isCaptureSuspended, "capture allowed after unlock")
        expect(!policy.isInputBlocked, "input allowed after unlock")
    }

    private static func testRapidLockUnlockAndPassiveDisconnectRecovery() {
        var policy = MacSystemPowerPolicy()
        // Rapid lock -> unlock -> lock -> unlock jitter
        _ = policy.apply(.screenIsLocked)
        _ = policy.apply(.screenIsUnlocked)
        _ = policy.apply(.screenIsLocked)
        expect(policy.isCaptureSuspended, "re-locked during jitter stays suspended")
        let finalUnlock = policy.apply(.screenIsUnlocked)
        expect(finalUnlock.exitedCaptureSuspension, "final unlock clears suspension")
        expect(!policy.isCaptureSuspended && !policy.isInputBlocked, "final unlock restores normal state")

        // When no active streaming links exist on wake/unlock, allow bridge system wake
        expect(
            MacSystemPowerPolicy.shouldInvokeBridgeSystemWake(
                source: .screensDidWake,
                wasSystemSleeping: false,
                hasActiveStreamingLinks: false,
                hadPassiveDisconnect: false
            ),
            "screensDidWake with no active streaming links invokes bridge system wake"
        )
        // When a passive disconnect was recorded, allow bridge system wake to recover it
        expect(
            MacSystemPowerPolicy.shouldInvokeBridgeSystemWake(
                source: .screenIsUnlocked,
                wasSystemSleeping: false,
                hasActiveStreamingLinks: true,
                hadPassiveDisconnect: true
            ),
            "unlock with passive disconnect invokes bridge system wake"
        )
    }

    private static func testDisplayOnlySleepWithoutLock() {
        var policy = MacSystemPowerPolicy()
        let sleepT = policy.apply(.screensDidSleep)
        expect(sleepT.enteredCaptureSuspension, "display sleep suspends capture")
        expect(policy.isCaptureSuspended, "display sleep suspends capture")
        expect(!policy.isInputBlocked, "display-only sleep without lock does not set input lock flag")
        expect(policy.shouldSuppressExternalLayoutChanges, "display sleep suppresses external layout changes")

        let wakeT = policy.apply(.screensDidWake)
        expect(wakeT.exitedCaptureSuspension, "screensDidWake resumes capture")
        expect(!policy.isCaptureSuspended, "capture resumed")
        expect(
            abs(MacSystemPowerPolicy.wakeRecoveryDebounceSeconds(
                wasSystemSleeping: false,
                source: .screensDidWake
            ) - 0.35) < 0.0001,
            "display-only wake uses 0.35s debounce"
        )
    }

    private static func testFastUserSwitchSessionRecovery() {
        var policy = MacSystemPowerPolicy()
        _ = policy.apply(.sessionDidResignActive)
        expect(policy.isCaptureSuspended, "session resign suspends capture")
        expect(policy.isInputBlocked, "session resign blocks input")

        // Unlock recovers even if sessionDidBecomeActive was missed during fast switching
        _ = policy.apply(.screenIsUnlocked)
        expect(!policy.sessionInactive, "screenIsUnlocked clears stuck sessionInactive")
        expect(!policy.isCaptureSuspended && !policy.isInputBlocked, "state fully restored")

        // Normal resign -> becomeActive cycle
        _ = policy.apply(.sessionDidResignActive)
        _ = policy.apply(.sessionDidBecomeActive)
        expect(!policy.isCaptureSuspended && !policy.isInputBlocked, "sessionDidBecomeActive restores state")

        // Lock + resign followed by sessionDidBecomeActive alone (missed screenIsUnlocked)
        _ = policy.apply(.screenIsLocked)
        _ = policy.apply(.sessionDidResignActive)
        expect(policy.screenLocked && policy.sessionInactive, "lock + session resign sets both flags")
        expect(policy.isCaptureSuspended && policy.isInputBlocked, "lock + session resign suspends capture and blocks input")
        _ = policy.apply(.sessionDidBecomeActive)
        expect(!policy.screenLocked, "sessionDidBecomeActive clears screenLocked when screenIsUnlocked is missed")
        expect(!policy.sessionInactive, "sessionDidBecomeActive clears sessionInactive")
        expect(!policy.isCaptureSuspended, "sessionDidBecomeActive exits capture suspension")
        expect(!policy.isInputBlocked, "sessionDidBecomeActive unblocks input")
    }

    private static func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
        guard condition() else { fail(message) }
    }

    private static func fail(_ message: String) -> Never {
        FileHandle.standardError.write(Data("FAIL: \(message)\n".utf8))
        exit(1)
    }
}
