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
        expect(!policy.isClipboardBlocked, "initial state does not block clipboard")
        expect(!policy.shouldSuppressExternalLayoutChanges, "initial state allows external layout changes")

        // 1. User locks screen (display still awake): live lock-screen capture & input stay active
        let lockT = policy.apply(.screenIsLocked)
        expect(lockT.enteredLockOrSessionInactive, "locking screen enters lock/session-inactive state")
        expect(!lockT.enteredCaptureSuspension, "locking screen with awake display does not suspend capture")
        expect(!lockT.enteredInputBlock, "locking screen with awake display does not block continuous input")
        expect(!policy.isCaptureSuspended, "locked screen with awake display keeps capture running")
        expect(!policy.isInputBlocked, "locked screen with awake display keeps input unblocked for single-screen unlock")
        expect(policy.isClipboardBlocked, "locked screen blocks clipboard sync")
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

        // 1b. Session resigns active while locked (display still awake)
        let resignT = policy.apply(.sessionDidResignActive)
        expect(!resignT.enteredLockOrSessionInactive, "already locked before sessionDidResignActive")
        expect(!policy.isCaptureSuspended, "lock + session resign with awake display keeps capture running")
        expect(!policy.isInputBlocked, "lock + session resign with awake display keeps input unblocked")
        expect(policy.isClipboardBlocked, "lock + session resign keeps clipboard blocked")
        expect(policy.shouldSuppressExternalLayoutChanges, "lock + session resign suppresses layout changes")

        // 2. Display turns off while locked
        let sleepDispT = policy.apply(.screensDidSleep)
        expect(sleepDispT.enteredCaptureSuspension, "display sleep enters capture suspension")
        expect(sleepDispT.enteredInputBlock, "display sleep enters input block")
        expect(policy.displaysSleeping, "displaysSleeping becomes true")
        expect(policy.isCaptureSuspended, "display sleep suspends capture")
        expect(policy.isInputBlocked, "display sleep blocks input")
        expect(policy.isClipboardBlocked, "display sleep keeps clipboard blocked")
        expect(policy.shouldSuppressExternalLayoutChanges, "display sleep suppresses layout changes")

        // 3. Display wakes while still locked (user taps tablet / presses key / notification)
        let wakeDispT = policy.apply(.screensDidWake)
        expect(!wakeDispT.wasSystemSleeping, "no system sleep occurred")
        expect(wakeDispT.exitedCaptureSuspension, "screensDidWake exits capture suspension even while locked")
        expect(!policy.displaysSleeping, "displaysSleeping clears on screensDidWake")
        expect(policy.screenLocked, "screen remains locked")
        expect(!policy.isCaptureSuspended, "screensDidWake resumes live lock-screen capture immediately")
        expect(!policy.isInputBlocked, "screensDidWake unblocks input so user can type password")
        expect(policy.isClipboardBlocked, "screensDidWake while locked keeps clipboard blocked")
        expect(policy.shouldSuppressExternalLayoutChanges, "screensDidWake while locked still suppresses layout changes")
        expect(
            !MacSystemPowerPolicy.shouldInvokeBridgeSystemWake(
                source: .screensDidWake,
                wasSystemSleeping: false,
                hasActiveStreamingLinks: true,
                hadPassiveDisconnect: false
            ),
            "display wake with healthy streaming link must not invoke bridge system wake"
        )
        expect(
            abs(MacSystemPowerPolicy.wakeRecoveryDebounceSeconds(
                wasSystemSleeping: false,
                source: .screensDidWake
            ) - 0.35) < 0.0001,
            "display wake onto lock screen uses fast 0.35s recovery debounce"
        )

        // 4. User unlocks screen
        let unlockT = policy.apply(.screenIsUnlocked)
        expect(!unlockT.wasSystemSleeping, "unlock after lock-only did not sleep")
        expect(unlockT.exitedLockOrSessionInactive, "unlock exits lock/session-inactive state")
        expect(!policy.screenLocked, "unlock clears screenLocked")
        expect(!policy.sessionInactive, "unlock clears sessionInactive")
        expect(!policy.isCaptureSuspended, "unlock keeps capture running")
        expect(!policy.isInputBlocked, "unlock keeps input unblocked")
        expect(!policy.isClipboardBlocked, "unlock restores clipboard sync")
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
        let sleepT = policy.apply(.willSleep)
        expect(sleepT.enteredCaptureSuspension, "willSleep enters capture suspension")
        expect(sleepT.enteredInputBlock, "willSleep enters input block")
        expect(policy.systemSleeping, "willSleep sets systemSleeping")
        expect(policy.isCaptureSuspended, "willSleep suspends capture")
        expect(policy.isInputBlocked, "willSleep blocks input")
        expect(policy.isClipboardBlocked, "willSleep blocks clipboard")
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
        expect(wakeT.exitedCaptureSuspension, "didWake exits capture suspension onto lock screen")
        expect(!policy.systemSleeping, "didWake clears systemSleeping")
        expect(!policy.displaysSleeping, "didWake clears displaysSleeping")
        expect(policy.screenLocked, "didWake preserves screenLocked until unlock")
        expect(!policy.isCaptureSuspended, "didWake resumes live lock-screen capture immediately")
        expect(!policy.isInputBlocked, "didWake unblocks input on lock screen")
        expect(policy.isClipboardBlocked, "didWake onto lock screen keeps clipboard blocked")
        expect(policy.shouldSuppressExternalLayoutChanges, "didWake onto lock screen suppresses layout changes")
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
        expect(unlockT.exitedLockOrSessionInactive, "unlocking after didWake exits lock state")
        expect(!policy.isCaptureSuspended, "capture allowed after unlock")
        expect(!policy.isInputBlocked, "input allowed after unlock")
        expect(!policy.isClipboardBlocked, "clipboard allowed after unlock")
        expect(!policy.shouldSuppressExternalLayoutChanges, "layout changes allowed after unlock")
    }

    private static func testRapidLockUnlockAndPassiveDisconnectRecovery() {
        var policy = MacSystemPowerPolicy()
        // Rapid lock -> unlock -> lock -> unlock jitter (without display sleep)
        _ = policy.apply(.screenIsLocked)
        _ = policy.apply(.screenIsUnlocked)
        _ = policy.apply(.screenIsLocked)
        expect(!policy.isCaptureSuspended && !policy.isInputBlocked, "re-locked with awake display keeps capture/input live")
        expect(policy.isClipboardBlocked && policy.shouldSuppressExternalLayoutChanges, "re-locked protects clipboard and layout")
        let finalUnlock = policy.apply(.screenIsUnlocked)
        expect(finalUnlock.exitedLockOrSessionInactive, "final unlock clears lock state")
        expect(!policy.isCaptureSuspended && !policy.isInputBlocked && !policy.isClipboardBlocked, "final unlock restores normal state")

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
        expect(sleepT.enteredInputBlock, "display sleep blocks continuous input")
        expect(policy.isCaptureSuspended, "display sleep suspends capture")
        expect(policy.isInputBlocked, "display sleep blocks continuous input")
        expect(policy.isClipboardBlocked, "display sleep blocks clipboard")
        expect(policy.shouldSuppressExternalLayoutChanges, "display sleep suppresses external layout changes")

        let wakeT = policy.apply(.screensDidWake)
        expect(wakeT.exitedCaptureSuspension, "screensDidWake resumes capture")
        expect(!policy.isCaptureSuspended, "capture resumed")
        expect(!policy.isInputBlocked, "input resumed")
        expect(!policy.isClipboardBlocked, "clipboard resumed")
        expect(!policy.shouldSuppressExternalLayoutChanges, "layout changes allowed again")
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
        expect(!policy.isCaptureSuspended, "session resign with awake display keeps capture live")
        expect(!policy.isInputBlocked, "session resign with awake display keeps input unblocked")
        expect(policy.isClipboardBlocked, "session resign blocks clipboard")
        expect(policy.shouldSuppressExternalLayoutChanges, "session resign suppresses layout changes")

        // Unlock recovers even if sessionDidBecomeActive was missed during fast switching
        _ = policy.apply(.screenIsUnlocked)
        expect(!policy.sessionInactive, "screenIsUnlocked clears stuck sessionInactive")
        expect(!policy.isClipboardBlocked && !policy.shouldSuppressExternalLayoutChanges, "state fully restored")

        // Normal resign -> becomeActive cycle
        _ = policy.apply(.sessionDidResignActive)
        _ = policy.apply(.sessionDidBecomeActive)
        expect(!policy.isClipboardBlocked && !policy.shouldSuppressExternalLayoutChanges, "sessionDidBecomeActive restores state")

        // Lock + resign followed by sessionDidBecomeActive alone (missed screenIsUnlocked)
        _ = policy.apply(.screenIsLocked)
        _ = policy.apply(.sessionDidResignActive)
        expect(policy.screenLocked && policy.sessionInactive, "lock + session resign sets both flags")
        expect(policy.isClipboardBlocked && policy.shouldSuppressExternalLayoutChanges, "lock + session resign protects clipboard and layout")
        _ = policy.apply(.sessionDidBecomeActive)
        expect(!policy.screenLocked, "sessionDidBecomeActive clears screenLocked when screenIsUnlocked is missed")
        expect(!policy.sessionInactive, "sessionDidBecomeActive clears sessionInactive")
        expect(!policy.isCaptureSuspended, "sessionDidBecomeActive keeps capture live")
        expect(!policy.isInputBlocked, "sessionDidBecomeActive keeps input unblocked")
        expect(!policy.isClipboardBlocked, "sessionDidBecomeActive restores clipboard sync")
        expect(!policy.shouldSuppressExternalLayoutChanges, "sessionDidBecomeActive allows layout changes")
    }

    private static func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
        guard condition() else { fail(message) }
    }

    private static func fail(_ message: String) -> Never {
        FileHandle.standardError.write(Data("FAIL: \(message)\n".utf8))
        exit(1)
    }
}
