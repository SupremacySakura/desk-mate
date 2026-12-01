import AppKit
import SwiftUI

/// Bundled Quiet Glyph image. SVGs are copied into `Contents/Resources/icons`
/// by the macOS build so every surface shares the same geometry source.
struct StudioGlyph: View {
    let name: String
    var size: CGFloat = 16

    var body: some View {
        Group {
            if let image = StudioGlyph.image(named: name) {
                Image(nsImage: image)
                    .resizable()
                    .renderingMode(.template)
                    .interpolation(.high)
                    .frame(width: size, height: size)
            } else {
                Image(systemName: fallbackSystemName)
                    .font(.system(size: size * 0.78, weight: .medium))
                    .frame(width: size, height: size)
            }
        }
        .accessibilityHidden(true)
    }

    private var fallbackSystemName: String {
        switch name {
        case "back": return "arrow.left"
        case "chevron-down": return "chevron.down"
        case "chevron-up": return "chevron.up"
        case "chevron-right": return "chevron.right"
        case "close": return "xmark"
        case "more": return "ellipsis"
        case "check": return "checkmark"
        case "settings": return "gearshape"
        case "display": return "display"
        case "touch": return "hand.tap"
        case "audio": return "speaker.wave.2"
        case "audio-off": return "speaker.slash"
        case "permissions": return "lock"
        case "update": return "arrow.down.circle"
        case "diagnostics": return "waveform.path.ecg"
        case "performance": return "gauge.with.dots.needle.50percent"
        case "video": return "video"
        case "refresh": return "arrow.clockwise"
        case "reconnect": return "arrow.triangle.2.circlepath"
        case "power": return "power"
        case "copy": return "doc.on.doc"
        case "edit": return "pencil"
        case "trash": return "trash"
        case "drag": return "arrow.up.and.down.and.arrow.left.and.right"
        case "link": return "link"
        case "usb": return "cable.connector"
        case "warning": return "exclamationmark.triangle"
        case "info": return "info.circle"
        default: return "questionmark"
        }
    }

    private static let cacheLock = NSLock()
    private static var imageCache: [String: NSImage] = [:]

    static func image(named name: String) -> NSImage? {
        cacheLock.lock()
        defer { cacheLock.unlock() }

        if let cached = imageCache[name] {
            return cached
        }
        guard let url = Bundle.main.url(
            forResource: name,
            withExtension: "svg",
            subdirectory: "icons"
        ), let image = NSImage(contentsOf: url) else {
            return nil
        }
        image.isTemplate = true
        image.size = NSSize(width: 24, height: 24)
        imageCache[name] = image
        return image
    }
}
