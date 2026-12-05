import AppKit

@main
struct HoldToQuitTests {
    static func main() {
        var quits = 0
        var active = true
        var holdChanges: [Bool] = []
        var releases: UInt32 = 0
        var modifierChanges: UInt32 = 0
        let shortcut = HoldToQuitShortcut(
            holdDuration: 0.05,
            isActive: { active },
            releaseCounts: { (releases, modifierChanges) },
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
        releases += 1
        waitForHold()
        expect(quits == 0, "a queued Q release and re-press must not finish the previous hold")

        _ = shortcut.handle(key(.keyDown))
        modifierChanges += 2
        waitForHold()
        expect(quits == 0, "a queued Command release and re-press must not finish the previous hold")

        _ = shortcut.handle(key(.keyDown))
        waitForHold()
        expect(quits == 1, "holding Command-Q quits once without relying on keyboard repeat")
        _ = shortcut.handle(key(.keyDown, repeatEvent: true))
        waitForHold()
        expect(quits == 1, "autorepeat must not trigger another quit")
        print("PASS hold Command-Q")
    }

    private static func key(
        _ type: NSEvent.EventType,
        modifiers: NSEvent.ModifierFlags = .command,
        repeatEvent: Bool = false
    ) -> NSEvent {
        NSEvent.keyEvent(
            with: type, location: .zero, modifierFlags: modifiers,
            timestamp: 0, windowNumber: 0, context: nil,
            characters: "й", charactersIgnoringModifiers: "q", isARepeat: repeatEvent, keyCode: 12
        )!
    }

    private static func flagsChanged(_ modifiers: NSEvent.ModifierFlags) -> NSEvent {
        NSEvent.keyEvent(
            with: .flagsChanged, location: .zero, modifierFlags: modifiers,
            timestamp: 0, windowNumber: 0, context: nil,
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
