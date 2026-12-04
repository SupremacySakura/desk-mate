import Foundation

/// Defines how DeskMate translates incoming tablet touch contacts into macOS input.
enum TouchInputMode: String, CaseIterable, Identifiable {
    case nativeTouch = "native_touch"
    case virtualTrackpad = "virtual_trackpad"
    case compatibleGestures = "compatible_gestures"
    case singleTouchOnly = "single_touch_only"

    var id: String { rawValue }

    var displayName: String {
        switch self {
        case .nativeTouch: return "原生屏幕触控 (实验性)"
        case .virtualTrackpad: return "虚拟妙控板"
        case .compatibleGestures: return "兼容手势映射"
        case .singleTouchOnly: return "仅单点触控"
        }
    }

    var shortLabel: String {
        switch self {
        case .nativeTouch: return "原生触控"
        case .virtualTrackpad: return "虚拟妙控板"
        case .compatibleGestures: return "兼容手势"
        case .singleTouchOnly: return "仅单点触控"
        }
    }

    var summaryText: String {
        switch self {
        case .nativeTouch:
            return "将客户端触点直接传给 Mac 应用，支持最多 10 个独立触点。不可用时采用兼容手势映射。"
        case .virtualTrackpad:
            return "与键鼠模式同款物理触控板引擎：支持单指精准移动/轻拍拖拽、双指 120 Hz 惯性滚动/右键/捏合与三指系统手势。"
        case .compatibleGestures:
            return "将客户端触控映射为鼠标操作和系统快捷键。"
        case .singleTouchOnly:
            return "保留单指点击和拖动，关闭多指手势。"
        }
    }

    var compatibleGestureRows: [(fingers: String, description: String)] {
        guard self == .compatibleGestures else { return [] }
        return [
            ("单指", "点击、拖动与指针移动"),
            ("双指", "滚动、右键与前台应用缩放"),
            ("三指 / 四指", "空间切换、调度中心与 App Exposé")
        ]
    }

    var trackpadGuidanceLines: [String] {
        guard self == .virtualTrackpad else { return [] }
        return [
            "单指相对移动/轻点左键/双击轻拍拖拽，双指轻点右键、惯性滚动与捏合缩放，三指滑动触发空间/调度中心手势。",
            "可在平板端「系统设置 → 触控板指针/滚动速度」中实时调校灵敏度。"
        ]
    }

    var usesVirtualHIDWhenAvailable: Bool {
        self == .nativeTouch || self == .virtualTrackpad
    }
}

struct TouchCapabilityStatus: Equatable {
    var virtualHIDAvailable: Bool
    var fallbackActive: Bool
    var activeBackendLabel: String
    var statusDetail: String
}
