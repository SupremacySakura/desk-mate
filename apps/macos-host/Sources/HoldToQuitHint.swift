import AppKit

final class HoldToQuitHint {
    private lazy var panel: NSPanel = {
        let panel = NSPanel(
            contentRect: NSRect(x: 0, y: 0, width: 240, height: 52),
            styleMask: [.titled, .fullSizeContentView, .nonactivatingPanel],
            backing: .buffered,
            defer: false
        )
        panel.titleVisibility = .hidden
        panel.titlebarAppearsTransparent = true
        panel.isFloatingPanel = true
        panel.ignoresMouseEvents = true
        panel.hidesOnDeactivate = true
        let label = NSTextField(labelWithString: "长按 ⌘Q 1秒退出")
        label.font = .systemFont(ofSize: NSFont.systemFontSize, weight: .medium)
        label.alignment = .center
        label.translatesAutoresizingMaskIntoConstraints = false
        let content = NSView()
        content.addSubview(label)
        NSLayoutConstraint.activate([
            label.centerXAnchor.constraint(equalTo: content.centerXAnchor),
            label.centerYAnchor.constraint(equalTo: content.centerYAnchor),
        ])
        panel.contentView = content
        return panel
    }()

    private var dismissal: DispatchWorkItem?

    func show(on screen: NSScreen?) {
        dismissal?.cancel()
        guard let screen = screen ?? NSScreen.main else { return }
        let bounds = screen.visibleFrame
        panel.setFrameOrigin(NSPoint(
            x: bounds.midX - panel.frame.width / 2,
            y: bounds.maxY - panel.frame.height - 24
        ))
        panel.orderFront(nil)
    }

    func dismissAfterRelease() {
        dismissal?.cancel()
        // Leave the instruction visible long enough to read after a quick tap.
        let dismissal = DispatchWorkItem { [weak self] in self?.hide() }
        self.dismissal = dismissal
        DispatchQueue.main.asyncAfter(deadline: .now() + 1, execute: dismissal)
    }

    func hide() {
        dismissal?.cancel()
        dismissal = nil
        panel.orderOut(nil)
    }
}
