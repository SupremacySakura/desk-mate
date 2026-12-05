import AppKit

final class DeskMateApplication: NSApplication {
    var holdToQuitShortcut: HoldToQuitShortcut?

    override func sendEvent(_ event: NSEvent) {
        if let holdToQuitShortcut, holdToQuitShortcut.handle(event) == nil {
            return
        }
        super.sendEvent(event)
    }
}

/// Handles the foreground keyboard shortcut before AppKit dispatches it as a key equivalent.
final class HoldToQuitShortcut {
    private let holdDuration: TimeInterval
    private let isActive: () -> Bool
    private let isKeyDown: (UInt16) -> Bool
    private let onHoldChanged: (Bool) -> Void
    private let commandIsHeld: () -> Bool
    private let onQuit: () -> Void
    private var keyCode: UInt16?
    private var timer: Timer?
    private var deadline: TimeInterval = 0

    init(
        holdDuration: TimeInterval = 1,
        isActive: @escaping () -> Bool = { NSApp.isActive },
        isKeyDown: @escaping (UInt16) -> Bool = { keyCode in
            CGEventSource.keyState(.combinedSessionState, key: keyCode)
        },
        commandIsHeld: @escaping () -> Bool = {
            HoldToQuitShortcut.hasOnlyCommand(NSEvent.modifierFlags)
        },
        onHoldChanged: @escaping (Bool) -> Void = { _ in },
        onQuit: @escaping () -> Void
    ) {
        self.holdDuration = holdDuration
        self.isActive = isActive
        self.isKeyDown = isKeyDown
        self.onHoldChanged = onHoldChanged
        self.commandIsHeld = commandIsHeld
        self.onQuit = onQuit
    }

    func handle(_ event: NSEvent) -> NSEvent? {
        switch event.type {
        case .keyDown:
            guard Self.hasOnlyCommand(event.modifierFlags),
                  event.charactersIgnoringModifiers?.lowercased() == "q" else {
                if !event.isARepeat { cancel() }
                return event
            }
            if !event.isARepeat, isActive() {
                start(keyCode: event.keyCode, timestamp: event.timestamp)
            }
            return nil
        case .keyUp where event.keyCode == keyCode:
            endHold(at: event.timestamp)
            return nil
        case .flagsChanged where !Self.hasOnlyCommand(event.modifierFlags):
            if event.modifierFlags.intersection([.command, .shift, .control, .option, .function]).isEmpty {
                endHold(at: event.timestamp)
            } else {
                cancel()
            }
            return event
        default:
            return event
        }
    }

    func cancel() {
        guard keyCode != nil else { return }
        timer?.invalidate()
        timer = nil
        keyCode = nil
        onHoldChanged(false)
    }

    private func endHold(at timestamp: TimeInterval) {
        guard keyCode != nil else { return }
        let completed = timestamp >= deadline
        cancel()
        if completed && isActive() { onQuit() }
    }

    private func start(keyCode: UInt16, timestamp: TimeInterval) {
        cancel()
        self.keyCode = keyCode
        deadline = timestamp + holdDuration
        let delay = max(0, deadline - ProcessInfo.processInfo.systemUptime)
        let timer = Timer(fire: Date(timeIntervalSinceNow: delay), interval: 0.01, repeats: true) { [weak self] _ in
            guard let self else { return }
            // Let queued releases and re-presses reach sendEvent before deciding.
            let keyboard: NSEvent.EventTypeMask = [.keyDown, .keyUp, .flagsChanged]
            if NSApp.nextEvent(matching: keyboard, until: .distantPast,
                               inMode: .default, dequeue: false) != nil {
                return
            }
            let completed = self.isActive() && self.commandIsHeld() && self.isKeyDown(keyCode)
            self.cancel()
            if completed { self.onQuit() }
        }
        self.timer = timer
        RunLoop.main.add(timer, forMode: .common)
        onHoldChanged(true)
    }

    private static func hasOnlyCommand(_ modifiers: NSEvent.ModifierFlags) -> Bool {
        modifiers.intersection([.command, .shift, .control, .option, .function]) == .command
    }
}
