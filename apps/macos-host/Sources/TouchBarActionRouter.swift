import Foundation

/// Parsed semantic action for Touch Bar `ControlOpcode::TouchBarAction` (0x16).
enum TouchBarAction: Equatable {
    case setVolume(Int32)
    case setBrightness(Int32)
    case toggleMute
    case playPause
    case nextTrack
    case prevTrack
    case seekMs(UInt32)
    case writeClipboard(String)
    case cycleInputMethod
    case lockScreen
    case screenshot
}

/// Per-link security policy governing inbound Touch Bar `0x16` actions.
struct TouchBarLinkPolicy: Equatable {
    let allowInput: Bool
    let allowClipboardWrite: Bool
    let isLocked: Bool
    let isLanSilenced: Bool

    static let denyAll = TouchBarLinkPolicy(
        allowInput: false,
        allowClipboardWrite: false,
        isLocked: true,
        isLanSilenced: true
    )
}

/// Pure-Swift router for Touch Bar actions (0x16), kept free of AppKit/CGEvent
/// side effects so protocol mapping can be exhaustively unit tested.
enum TouchBarActionRouter {
    /// Returns whether `action` is permitted under `policy`.
    static func isAllowed(_ action: TouchBarAction, policy: TouchBarLinkPolicy) -> Bool {
        guard !policy.isLocked, !policy.isLanSilenced else {
            return false
        }
        switch action {
        case .writeClipboard:
            return policy.allowClipboardWrite
        case .setVolume, .setBrightness, .toggleMute, .playPause, .nextTrack,
             .prevTrack, .seekMs, .cycleInputMethod, .lockScreen, .screenshot:
            return policy.allowInput
        }
    }

    /// Safely converts seconds to clamped milliseconds (`0...UInt32.max`), never trapping on
    /// non-finite, negative, or huge values.
    static func clampedMillis(_ seconds: Double) -> UInt32 {
        guard seconds.isFinite, seconds > 0 else { return 0 }
        let ms = seconds * 1000.0
        guard ms.isFinite, ms > 0 else { return 0 }
        return UInt32(min(Double(UInt32.max), ms))
    }

    /// Maps raw wire `TouchBarActionKind` (1..11) to a strongly typed action.
    static func parse(kind: UInt8, param: Int32, payload: String) -> TouchBarAction? {
        switch kind {
        case 1:
            return .setVolume(param)
        case 2:
            return .setBrightness(param)
        case 3:
            return .toggleMute
        case 4:
            return .playPause
        case 5:
            return .nextTrack
        case 6:
            return .prevTrack
        case 7:
            return .seekMs(UInt32(max(0, param)))
        case 8:
            return .writeClipboard(payload)
        case 9:
            return .cycleInputMethod
        case 10:
            return .lockScreen
        case 11:
            return .screenshot
        default:
            return nil
        }
    }
}
