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

/// Pure-Swift router for Touch Bar actions (0x16), kept free of AppKit/CGEvent
/// side effects so protocol mapping can be exhaustively unit tested.
enum TouchBarActionRouter {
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
