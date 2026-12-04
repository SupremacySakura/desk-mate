import AppKit

/// Handles the foreground keyboard shortcut before AppKit dispatches it as a key equivalent.
final class HoldToQuitShortcut {
    private let holdDuration: TimeInterval
    private let isChordHeld: (UInt16) -> Bool
    private let releaseCounts: () -> (UInt32, UInt32)
    private let onQuit: () -> Void
    private var keyCode: UInt16?
    private var timer: Timer?

    init(
        holdDuration: TimeInterval = 1,
        isChordHeld: @escaping (UInt16) -> Bool = { keyCode in
            NSApp.isActive
                && HoldToQuitShortcut.hasOnlyCommand(NSEvent.modifierFlags)
                && CGEventSource.keyState(.combinedSessionState, key: keyCode)
        },
        releaseCounts: @escaping () -> (UInt32, UInt32) = {
            (
                CGEventSource.counterForEventType(.combinedSessionState, eventType: .keyUp),
                CGEventSource.counterForEventType(.combinedSessionState, eventType: .flagsChanged)
            )
        },
        onQuit: @escaping () -> Void
    ) {
        self.holdDuration = holdDuration
        self.isChordHeld = isChordHeld
        self.releaseCounts = releaseCounts
        self.onQuit = onQuit
    }

    func handle(_ event: NSEvent) -> NSEvent? {
        switch event.type {
        case .keyDown:
            guard Self.hasOnlyCommand(event.modifierFlags),
                  event.characters?.lowercased() == "q" else {
                if !event.isARepeat { cancel() }
                return event
            }
            if !event.isARepeat {
                start(keyCode: event.keyCode)
            }
            return nil
        case .keyUp where event.keyCode == keyCode:
            cancel()
            return nil
        case .flagsChanged where !Self.hasOnlyCommand(event.modifierFlags):
            cancel()
            return event
        default:
            return event
        }
    }

    func cancel() {
        timer?.invalidate()
        timer = nil
        keyCode = nil
    }

    private func start(keyCode: UInt16) {
        cancel()
        self.keyCode = keyCode
        let initialReleaseCounts = releaseCounts()
        timer = Timer.scheduledTimer(withTimeInterval: holdDuration, repeats: false) { [weak self] _ in
            guard let self else { return }
            self.cancel()
            // Quartz tracks releases even if AppKit hasn't delivered them yet.
            if self.releaseCounts() == initialReleaseCounts, self.isChordHeld(keyCode) {
                self.onQuit()
            }
        }
    }

    private static func hasOnlyCommand(_ modifiers: NSEvent.ModifierFlags) -> Bool {
        modifiers.intersection([.command, .shift, .control, .option, .function]) == .command
    }
}
