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
    private let onHoldChanged: (Bool) -> Void
    private let releaseCounts: () -> (UInt32, UInt32)
    private let onQuit: () -> Void
    private var keyCode: UInt16?
    private var timer: Timer?

    init(
        holdDuration: TimeInterval = 1,
        isActive: @escaping () -> Bool = { NSApp.isActive },
        releaseCounts: @escaping () -> (UInt32, UInt32) = {
            (
                CGEventSource.counterForEventType(.combinedSessionState, eventType: .keyUp),
                CGEventSource.counterForEventType(.combinedSessionState, eventType: .flagsChanged)
            )
        },
        onHoldChanged: @escaping (Bool) -> Void = { _ in },
        onQuit: @escaping () -> Void
    ) {
        self.holdDuration = holdDuration
        self.isActive = isActive
        self.onHoldChanged = onHoldChanged
        self.releaseCounts = releaseCounts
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
        guard keyCode != nil else { return }
        timer?.invalidate()
        timer = nil
        keyCode = nil
        onHoldChanged(false)
    }

    private func start(keyCode: UInt16) {
        cancel()
        self.keyCode = keyCode
        let initialReleaseCounts = releaseCounts()
        onHoldChanged(true)
        timer = Timer.scheduledTimer(withTimeInterval: holdDuration, repeats: false) { [weak self] _ in
            guard let self else { return }
            self.cancel()
            // Quartz tracks releases even if AppKit hasn't delivered them yet.
            if self.releaseCounts() == initialReleaseCounts, self.isActive() {
                self.onQuit()
            }
        }
    }

    private static func hasOnlyCommand(_ modifiers: NSEvent.ModifierFlags) -> Bool {
        modifiers.intersection([.command, .shift, .control, .option, .function]) == .command
    }
}
