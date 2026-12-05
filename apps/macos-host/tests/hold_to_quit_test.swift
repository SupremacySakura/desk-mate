import AppKit

@main
struct HoldToQuitTests {
    static func main() {
        var quits = 0
        var active = true
        var keyDown = true
        var holdChanges: [Bool] = []
        var commandDown = true
        let shortcut = HoldToQuitShortcut(
            holdDuration: 0.05,
            isActive: { active },
            isKeyDown: { _ in keyDown },
            commandIsHeld: { commandDown },
            onHoldChanged: { holdChanges.append($0) }
        ) {
            quits += 1
        }

        guard let application = DeskMateApplication.shared as? DeskMateApplication else {
            expect(false, "the running application must use the custom event dispatcher")
            return
        }
        application.holdToQuitShortcut = shortcut
        application.sendEvent(key(.keyDown))
        expect(holdChanges == [true], "show the hint immediately when the chord starts")
        application.sendEvent(key(.keyUp))
        expect(holdChanges == [true, false], "end the hold feedback when Q is released")
        waitForHold()
        expect(quits == 0, "tapping the shortcut must keep DeskMate running")

        _ = shortcut.handle(key(.keyDown))
        _ = shortcut.handle(flagsChanged([]))
        _ = shortcut.handle(key(.keyDown, repeatEvent: true))
        waitForHold()
        expect(quits == 0, "releasing Command cancels the hold and autorepeat cannot rearm it")

        _ = shortcut.handle(key(.keyDown))
        _ = shortcut.handle(flagsChanged([.command, .shift]))
        waitForHold()
        expect(quits == 0, "adding another shortcut modifier cancels the hold")
        let otherShortcut = key(.keyDown, modifiers: [.command, .option])
        expect(shortcut.handle(otherShortcut) === otherShortcut, "leave modified shortcuts alone")

        _ = shortcut.handle(key(.keyDown))
        shortcut.cancel()
        waitForHold()
        expect(quits == 0, "losing activation cancels the hold")

        _ = shortcut.handle(key(.keyDown))
        active = false
        waitForHold()
        expect(quits == 0, "avoid quitting if the app is no longer active at the deadline")
        active = true

        _ = shortcut.handle(key(.keyDown))
        // Both events arrived before the deadline while the main thread was busy.
        let release = key(.keyUp)
        let repress = key(.keyDown)
        application.postEvent(release, atStart: false)
        application.postEvent(repress, atStart: false)
        waitForHold()
        expect(quits == 0, "queued releases must be dispatched before the timer decides")
        for _ in 0..<2 {
            guard let event = application.nextEvent(matching: [.keyUp, .keyDown], until: .distantPast,
                                                    inMode: .default, dequeue: true) else {
                expect(false, "expected a queued keyboard event")
                return
            }
            application.sendEvent(event)
        }
        shortcut.cancel()
        _ = shortcut.handle(key(.keyDown))
        commandDown = false
        waitForHold()
        expect(quits == 0, "an undelivered Command release cancels the hold")
        commandDown = true

        _ = shortcut.handle(key(.keyDown))
        keyDown = false
        waitForHold()
        expect(quits == 0, "a key that is already up must not quit")
        keyDown = true

        _ = shortcut.handle(key(.keyDown))
        waitForHold()
        expect(quits == 1, "holding Command-Q quits once without relying on keyboard repeat")
        _ = shortcut.handle(key(.keyDown, repeatEvent: true))
        waitForHold()
        expect(quits == 1, "autorepeat must not trigger another quit")
        _ = shortcut.handle(key(.keyDown))
        Thread.sleep(forTimeInterval: 0.08)
        _ = shortcut.handle(key(.keyUp))
        waitForHold()
        expect(quits == 2, "a release after the deadline counts even when the timer was delayed")

        print("PASS hold Command-Q")
    }

    private static func key(
        _ type: NSEvent.EventType,
        modifiers: NSEvent.ModifierFlags = .command,
        repeatEvent: Bool = false
    ) -> NSEvent {
        NSEvent.keyEvent(
            with: type, location: .zero, modifierFlags: modifiers,
            timestamp: ProcessInfo.processInfo.systemUptime, windowNumber: 0, context: nil,
            // Command and dead-key events report an empty `characters` string.
            characters: "", charactersIgnoringModifiers: "q", isARepeat: repeatEvent, keyCode: 12
        )!
    }

    private static func flagsChanged(_ modifiers: NSEvent.ModifierFlags) -> NSEvent {
        NSEvent.keyEvent(
            with: .flagsChanged, location: .zero, modifierFlags: modifiers,
            timestamp: ProcessInfo.processInfo.systemUptime, windowNumber: 0, context: nil,
            characters: "", charactersIgnoringModifiers: "", isARepeat: false, keyCode: 55
        )!
    }

    private static func waitForHold() {
        RunLoop.main.run(until: Date().addingTimeInterval(0.10))
    }

    private static func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
        guard condition() else {
            FileHandle.standardError.write(Data("FAIL: \(message)\n".utf8))
            exit(1)
        }
    }
}
