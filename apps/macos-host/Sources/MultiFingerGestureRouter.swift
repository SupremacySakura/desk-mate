import AppKit
import CoreGraphics
import Foundation

public enum MultiFingerGestureMode: String, CaseIterable, Identifiable {
    case auto = "auto"
    case threeFingers = "three_fingers"
    case fourFingers = "four_fingers"
    case threeOrFourFingers = "three_or_four_fingers"

    public static let defaultsKey = "deskMateMultiFingerGestureMode"

    public var id: String { rawValue }

    public var displayName: String {
        switch self {
        case .auto:
            return "跟随系统"
        case .threeFingers:
            return "三指"
        case .fourFingers:
            return "四指"
        case .threeOrFourFingers:
            return "三/四指"
        }
    }

    public var detailDescription: String {
        switch self {
        case .auto:
            return "自动读取 macOS 触控板偏好：若系统启用三指拖移或四指调度中心，则三指拖移、四指调度中心/切空间；否则三指与四指均可触发"
        case .threeFingers:
            return "仅三指滑动触发调度中心、应用窗口与切换空间"
        case .fourFingers:
            return "四指滑动触发调度中心、应用窗口与切换空间；触控板与兼容模式下三指执行平滑拖移"
        case .threeOrFourFingers:
            return "三指与四指滑动均可触发调度中心、应用窗口与切换空间"
        }
    }

    public static func load(from defaults: UserDefaults = .standard) -> MultiFingerGestureMode {
        guard let raw = defaults.string(forKey: defaultsKey),
              let parsed = MultiFingerGestureMode(rawValue: raw) else {
            return .auto
        }
        return parsed
    }

    public func save(to defaults: UserDefaults = .standard) {
        defaults.set(rawValue, forKey: Self.defaultsKey)
    }
}

public enum MacSystemGestureAction: String, Equatable {
    case missionControl
    case appExpose
    case showDesktop
    case spaceLeft
    case spaceRight
}

public struct MacTrackpadPreferences: Equatable {
    public let threeFingerDrag: Bool
    public let threeFingerVertSwipe: Int
    public let fourFingerVertSwipe: Int
    public let threeFingerHorizSwipe: Int
    public let fourFingerHorizSwipe: Int

    public init(
        threeFingerDrag: Bool = false,
        threeFingerVertSwipe: Int = 2,
        fourFingerVertSwipe: Int = 2,
        threeFingerHorizSwipe: Int = 2,
        fourFingerHorizSwipe: Int = 2
    ) {
        self.threeFingerDrag = threeFingerDrag
        self.threeFingerVertSwipe = threeFingerVertSwipe
        self.fourFingerVertSwipe = fourFingerVertSwipe
        self.threeFingerHorizSwipe = threeFingerHorizSwipe
        self.fourFingerHorizSwipe = fourFingerHorizSwipe
    }

    /// Returns true when macOS system preferences indicate the user uses 3-finger drag
    /// or explicitly moved Mission Control / Space switching to 4 fingers.
    public var prefersFourFingerSystemGestures: Bool {
        if threeFingerDrag {
            return true
        }
        let vertFourOnly = (threeFingerVertSwipe == 0 && fourFingerVertSwipe > 0)
        let horizFourOnly = (threeFingerHorizSwipe == 0 && fourFingerHorizSwipe > 0)
        return vertFourOnly || horizFourOnly
    }
}

public protocol MacTrackpadPreferencesProvider {
    func currentPreferences() -> MacTrackpadPreferences
}

public struct SystemMacTrackpadPreferencesProvider: MacTrackpadPreferencesProvider {
    public init() {}

    public func currentPreferences() -> MacTrackpadPreferences {
        let builtIn = UserDefaults(suiteName: "com.apple.AppleMultitouchTrackpad")
        let bluetooth = UserDefaults(suiteName: "com.apple.driver.AppleBluetoothMultitouch.trackpad")

        func readBool(_ key: String) -> Bool {
            if let b = builtIn?.object(forKey: key) as? Bool, b { return true }
            if let b = bluetooth?.object(forKey: key) as? Bool, b { return true }
            if let n = builtIn?.object(forKey: key) as? NSNumber, n.intValue != 0 { return true }
            if let n = bluetooth?.object(forKey: key) as? NSNumber, n.intValue != 0 { return true }
            return false
        }

        func readInt(_ key: String, defaultValue: Int) -> Int {
            if let n = builtIn?.object(forKey: key) as? NSNumber { return n.intValue }
            if let n = bluetooth?.object(forKey: key) as? NSNumber { return n.intValue }
            return defaultValue
        }

        return MacTrackpadPreferences(
            threeFingerDrag: readBool("TrackpadThreeFingerDrag"),
            threeFingerVertSwipe: readInt("TrackpadThreeFingerVertSwipeGesture", defaultValue: 2),
            fourFingerVertSwipe: readInt("TrackpadFourFingerVertSwipeGesture", defaultValue: 2),
            threeFingerHorizSwipe: readInt("TrackpadThreeFingerHorizSwipeGesture", defaultValue: 2),
            fourFingerHorizSwipe: readInt("TrackpadFourFingerHorizSwipeGesture", defaultValue: 2)
        )
    }
}

public struct ResolvedMultiFingerPolicy: Equatable {
    public let systemGestureFingers: Set<Int>
    public let threeFingerDragEnabled: Bool

    public var allowsFourFingerGesture: Bool {
        systemGestureFingers.contains(4)
    }

    public var summary: String {
        if threeFingerDragEnabled && systemGestureFingers == [4] {
            return "三指拖移 · 四指调度中心/切空间"
        }
        if systemGestureFingers == [3] {
            return "三指调度中心/切空间"
        }
        if systemGestureFingers == [4] {
            return "四指调度中心/切空间"
        }
        return "三/四指调度中心/切空间"
    }

    public static func resolve(
        mode: MultiFingerGestureMode,
        preferences: MacTrackpadPreferences
    ) -> ResolvedMultiFingerPolicy {
        switch mode {
        case .auto:
            var outMode: Int32 = DM_GESTURE_MODE_THREE_OR_FOUR
            var outThreeFingerDrag: UInt8 = 0
            dm_gesture_resolve_mac_auto(
                preferences.threeFingerDrag ? 1 : 0,
                Int32(preferences.threeFingerVertSwipe),
                Int32(preferences.fourFingerVertSwipe),
                Int32(preferences.threeFingerHorizSwipe),
                Int32(preferences.fourFingerHorizSwipe),
                &outMode,
                &outThreeFingerDrag
            )
            let fingers: Set<Int>
            switch outMode {
            case DM_GESTURE_MODE_FOUR_ONLY:
                fingers = [4]
            case DM_GESTURE_MODE_THREE_ONLY:
                fingers = [3]
            default:
                fingers = [3, 4]
            }
            return ResolvedMultiFingerPolicy(
                systemGestureFingers: fingers,
                threeFingerDragEnabled: outThreeFingerDrag != 0
            )
        case .threeFingers:
            return ResolvedMultiFingerPolicy(
                systemGestureFingers: [3],
                threeFingerDragEnabled: false
            )
        case .fourFingers:
            return ResolvedMultiFingerPolicy(
                systemGestureFingers: [4],
                threeFingerDragEnabled: true
            )
        case .threeOrFourFingers:
            return ResolvedMultiFingerPolicy(
                systemGestureFingers: [3, 4],
                threeFingerDragEnabled: false
            )
        }
    }
}

public struct SymbolicHotKeyBinding: Equatable {
    public let keyCode: CGKeyCode
    public let modifiers: CGEventFlags

    public init(keyCode: CGKeyCode, modifiers: CGEventFlags) {
        self.keyCode = keyCode
        self.modifiers = modifiers
    }
}

public enum SymbolicHotKeysParser {
    public static let missionControlID = 32
    public static let appExposeID = 33
    public static let showDesktopID = 36
    public static let moveLeftSpaceID = 79
    public static let moveRightSpaceID = 81

    public static func cgEventFlags(fromNSEventModifierRawValue raw: UInt) -> CGEventFlags {
        let nsFlags = NSEvent.ModifierFlags(rawValue: raw)
        var out: CGEventFlags = []
        if nsFlags.contains(.command) { out.insert(.maskCommand) }
        if nsFlags.contains(.control) { out.insert(.maskControl) }
        if nsFlags.contains(.option) { out.insert(.maskAlternate) }
        if nsFlags.contains(.shift) { out.insert(.maskShift) }
        if nsFlags.contains(.function) { out.insert(.maskSecondaryFn) }
        return out
    }

    public enum Resolution: Equatable {
        case explicitlyDisabled
        case customBinding(SymbolicHotKeyBinding)
        case useSystemDefault
    }

    public static func resolve(
        dictionary: [String: Any]?,
        hotkeyID: Int
    ) -> Resolution {
        guard let root = dictionary,
              let entry = root[String(hotkeyID)] as? [String: Any] else {
            return .useSystemDefault
        }
        let enabled: Bool
        if let b = entry["enabled"] as? Bool {
            enabled = b
        } else if let n = entry["enabled"] as? NSNumber {
            enabled = n.intValue != 0
        } else {
            enabled = false
        }
        guard enabled else {
            return .explicitlyDisabled
        }
        guard let value = entry["value"] as? [String: Any],
              (value["type"] as? String) == "standard",
              let params = value["parameters"] as? [Any],
              params.count >= 3 else {
            return .useSystemDefault
        }
        let keyCodeInt: Int
        if let n = params[1] as? NSNumber {
            keyCodeInt = n.intValue
        } else if let i = params[1] as? Int {
            keyCodeInt = i
        } else {
            return .useSystemDefault
        }
        // 65535 (0xFFFF) denotes an unbound symbolic key in macOS preferences.
        guard keyCodeInt >= 0 && keyCodeInt < 0xFFFF else {
            return .useSystemDefault
        }
        let modRaw: UInt
        if let n = params[2] as? NSNumber {
            modRaw = n.uintValue
        } else if let u = params[2] as? UInt {
            modRaw = u
        } else if let i = params[2] as? Int, i >= 0 {
            modRaw = UInt(i)
        } else {
            modRaw = 0
        }
        return .customBinding(SymbolicHotKeyBinding(
            keyCode: CGKeyCode(keyCodeInt),
            modifiers: cgEventFlags(fromNSEventModifierRawValue: modRaw)
        ))
    }

    public static func parse(
        dictionary: [String: Any]?,
        hotkeyID: Int
    ) -> SymbolicHotKeyBinding? {
        if case .customBinding(let binding) = resolve(dictionary: dictionary, hotkeyID: hotkeyID) {
            return binding
        }
        return nil
    }
}

public protocol MacSystemGestureExecutor {
    func execute(_ action: MacSystemGestureAction)
}

public final class SystemMacGestureExecutor: MacSystemGestureExecutor {
    private let symbolicHotKeysProvider: () -> [String: Any]?
    private let keyPoster: (CGKeyCode, CGEventFlags) -> Void
    private let openMissionControlApp: ([String]) -> Bool

    public init(
        symbolicHotKeysProvider: (() -> [String: Any]?)? = nil,
        keyPoster: ((CGKeyCode, CGEventFlags) -> Void)? = nil,
        openMissionControlApp: (([String]) -> Bool)? = nil
    ) {
        self.symbolicHotKeysProvider = symbolicHotKeysProvider ?? {
            UserDefaults(suiteName: "com.apple.symbolichotkeys")?
                .dictionary(forKey: "AppleSymbolicHotKeys")
        }
        self.keyPoster = keyPoster ?? { keyCode, modifiers in
            let source = CGEventSource(stateID: .hidSystemState)
            if let down = CGEvent(keyboardEventSource: source, virtualKey: keyCode, keyDown: true) {
                down.flags = modifiers
                down.post(tap: .cghidEventTap)
            }
            if let up = CGEvent(keyboardEventSource: source, virtualKey: keyCode, keyDown: false) {
                up.flags = modifiers
                up.post(tap: .cghidEventTap)
            }
        }
        self.openMissionControlApp = openMissionControlApp ?? { args in
            let appURL = URL(fileURLWithPath: "/System/Applications/Mission Control.app")
            guard FileManager.default.fileExists(atPath: appURL.path) else {
                return false
            }
            let config = NSWorkspace.OpenConfiguration()
            config.arguments = args
            config.activates = true
            config.createsNewApplicationInstance = false
            NSWorkspace.shared.openApplication(at: appURL, configuration: config, completionHandler: nil)
            return true
        }
    }

    public func execute(_ action: MacSystemGestureAction) {
        let hotkeys = symbolicHotKeysProvider()
        switch action {
        case .missionControl:
            let res = SymbolicHotKeysParser.resolve(
                dictionary: hotkeys,
                hotkeyID: SymbolicHotKeysParser.missionControlID
            )
            switch res {
            case .customBinding(let binding):
                keyPoster(binding.keyCode, binding.modifiers)
            case .explicitlyDisabled:
                _ = openMissionControlApp([])
            case .useSystemDefault:
                if !openMissionControlApp([]) {
                    keyPoster(126, .maskControl)
                }
            }
        case .appExpose:
            let res = SymbolicHotKeysParser.resolve(
                dictionary: hotkeys,
                hotkeyID: SymbolicHotKeysParser.appExposeID
            )
            switch res {
            case .customBinding(let binding):
                keyPoster(binding.keyCode, binding.modifiers)
            case .explicitlyDisabled:
                _ = openMissionControlApp(["2"])
            case .useSystemDefault:
                if !openMissionControlApp(["2"]) {
                    keyPoster(125, .maskControl)
                }
            }
        case .showDesktop:
            switch SymbolicHotKeysParser.resolve(
                dictionary: hotkeys,
                hotkeyID: SymbolicHotKeysParser.showDesktopID
            ) {
            case .customBinding(let binding):
                keyPoster(binding.keyCode, binding.modifiers)
            case .explicitlyDisabled:
                return
            case .useSystemDefault:
                keyPoster(103, [])
            }
        case .spaceLeft:
            switch SymbolicHotKeysParser.resolve(
                dictionary: hotkeys,
                hotkeyID: SymbolicHotKeysParser.moveLeftSpaceID
            ) {
            case .customBinding(let binding):
                keyPoster(binding.keyCode, binding.modifiers)
            case .explicitlyDisabled:
                return
            case .useSystemDefault:
                keyPoster(123, .maskControl)
            }
        case .spaceRight:
            switch SymbolicHotKeysParser.resolve(
                dictionary: hotkeys,
                hotkeyID: SymbolicHotKeysParser.moveRightSpaceID
            ) {
            case .customBinding(let binding):
                keyPoster(binding.keyCode, binding.modifiers)
            case .explicitlyDisabled:
                return
            case .useSystemDefault:
                keyPoster(124, .maskControl)
            }
        }
    }
}

public enum MultiFingerGestureStepResult: Equatable {
    case ignored
    case pendingStabilization
    case threeFingerDragBegin
    case threeFingerDragMove(dx: Double, dy: Double)
    case threeFingerDragEnd
    case threeFingerTap
    case triggered(MacSystemGestureAction)
    case cooldown
}

public final class MultiFingerGestureRouter {
    public var mode: MultiFingerGestureMode
    public let stabilizationWindowSeconds: TimeInterval
    public let swipeThreshold: Double
    public let dragDeadzone: Double

    private let preferencesProvider: MacTrackpadPreferencesProvider
    private let executor: MacSystemGestureExecutor
    private var routerHandle: OpaquePointer?

    public init(
        mode: MultiFingerGestureMode = .auto,
        preferencesProvider: MacTrackpadPreferencesProvider = SystemMacTrackpadPreferencesProvider(),
        executor: MacSystemGestureExecutor = SystemMacGestureExecutor(),
        stabilizationWindowSeconds: TimeInterval = 0.045,
        swipeThreshold: Double = 0.06,
        dragDeadzone: Double = 0.004
    ) {
        self.mode = mode
        self.preferencesProvider = preferencesProvider
        self.executor = executor
        self.stabilizationWindowSeconds = stabilizationWindowSeconds
        self.swipeThreshold = swipeThreshold
        self.dragDeadzone = dragDeadzone
        var cfg = Self.makeGestureConfig(
            policy: ResolvedMultiFingerPolicy.resolve(
                mode: mode,
                preferences: preferencesProvider.currentPreferences()
            ),
            stabilizationWindowSeconds: stabilizationWindowSeconds,
            swipeThreshold: swipeThreshold,
            dragDeadzone: dragDeadzone
        )
        self.routerHandle = dm_gesture_router_create(&cfg)
    }

    deinit {
        if let routerHandle {
            dm_gesture_router_destroy(routerHandle)
        }
    }

    public var isThreeFingerDragActive: Bool {
        guard let routerHandle else { return false }
        return dm_gesture_router_is_dragging(routerHandle) != 0
    }

    public var isInCooldown: Bool {
        guard let routerHandle else { return false }
        return dm_gesture_router_is_cooldown(routerHandle) != 0
    }

    public var isActive: Bool {
        guard let routerHandle else { return false }
        return dm_gesture_router_is_active(routerHandle) != 0
    }

    public func resolvedPolicy() -> ResolvedMultiFingerPolicy {
        ResolvedMultiFingerPolicy.resolve(
            mode: mode,
            preferences: preferencesProvider.currentPreferences()
        )
    }

    func currentGestureConfig() -> DmGestureConfig {
        Self.makeGestureConfig(
            policy: resolvedPolicy(),
            stabilizationWindowSeconds: stabilizationWindowSeconds,
            swipeThreshold: swipeThreshold,
            dragDeadzone: dragDeadzone
        )
    }

    func executeShortcutCode(_ shortcut: Int32) -> MacSystemGestureAction? {
        guard let action = Self.macAction(forShortcut: shortcut) else { return nil }
        executor.execute(action)
        return action
    }

    static func macAction(forShortcut shortcut: Int32) -> MacSystemGestureAction? {
        switch shortcut {
        case DM_GESTURE_SHORTCUT_OVERVIEW:
            return .missionControl
        case DM_GESTURE_SHORTCUT_EXPOSE_OR_DESKTOP:
            return .appExpose
        case DM_GESTURE_SHORTCUT_PREV_WORKSPACE:
            return .spaceLeft
        case DM_GESTURE_SHORTCUT_NEXT_WORKSPACE:
            return .spaceRight
        default:
            return nil
        }
    }

    private static func makeGestureConfig(
        policy: ResolvedMultiFingerPolicy,
        stabilizationWindowSeconds: TimeInterval,
        swipeThreshold: Double,
        dragDeadzone: Double
    ) -> DmGestureConfig {
        var cfg = dm_gesture_config_default()
        if policy.systemGestureFingers == [3] {
            cfg.mode = DM_GESTURE_MODE_THREE_ONLY
        } else if policy.systemGestureFingers == [4] {
            cfg.mode = DM_GESTURE_MODE_FOUR_ONLY
        } else {
            cfg.mode = DM_GESTURE_MODE_THREE_OR_FOUR
        }
        cfg.enable_three_finger_drag = policy.threeFingerDragEnabled ? 1 : 0
        cfg.implicit_three_finger_drag_in_four_mode = 0
        cfg.three_finger_alt_tab = 0
        cfg.use_physical_mm = 0
        cfg.invert_horizontal_swipe = 1
        cfg.stabilize_three_finger_swipes = 1
        cfg.reject_four_finger_into_cooldown = 1
        cfg.stabilization_window_us = UInt64(max(0.0, stabilizationWindowSeconds * 1_000_000.0).rounded())
        cfg.norm_swipe_threshold = swipeThreshold
        cfg.norm_drag_start_threshold = dragDeadzone
        cfg.norm_axis_dominance_ratio = 1.0
        return cfg
    }

    /// Resets internal gesture state. Returns true if a 3-finger drag was active
    /// and the caller should emit a leftMouseUp to avoid a stuck button.
    @discardableResult
    public func reset() -> Bool {
        guard let routerHandle else { return false }
        return dm_gesture_router_reset(routerHandle) != 0
    }

    public func shouldInterceptNativeTouch(fingerCount: Int) -> Bool {
        guard let routerHandle else { return false }
        var cfg = currentGestureConfig()
        dm_gesture_router_set_config(routerHandle, &cfg)
        return dm_gesture_router_should_intercept(routerHandle, Int32(fingerCount)) != 0
    }

    public func processFrame(
        contactCount: Int,
        centroidX: Double,
        centroidY: Double,
        timestamp: TimeInterval,
        allowThreeFingerDrag: Bool,
        enableThreeFingerTap: Bool = false,
        onBeforeSystemGesture: (() -> Void)? = nil
    ) -> MultiFingerGestureStepResult {
        guard let routerHandle else { return .ignored }
        var cfg = currentGestureConfig()
        cfg.enable_three_finger_tap = enableThreeFingerTap ? 1 : 0
        dm_gesture_router_set_config(routerHandle, &cfg)

        let tsUs = UInt64(max(0.0, timestamp * 1_000_000.0).rounded())
        var ev = DmGestureTouchEvent(
            contact_count: Int32(contactCount),
            allow_three_finger_drag: allowThreeFingerDrag ? 1 : 0,
            suppressed: 0,
            _reserved: (0, 0),
            centroid_x: centroidX,
            centroid_y: centroidY,
            width_mm: 120.0,
            height_mm: 72.0,
            timestamp_us: tsUs
        )
        var action = DmGestureAction()
        let count = dm_gesture_router_process_event(routerHandle, &ev, &action, 1)
        guard count > 0 else { return .ignored }

        switch action.kind {
        case DM_GESTURE_ACTION_PENDING:
            return .pendingStabilization
        case DM_GESTURE_ACTION_COOLDOWN:
            return .cooldown
        case DM_GESTURE_ACTION_THREE_FINGER_DRAG_BEGIN:
            return .threeFingerDragBegin
        case DM_GESTURE_ACTION_THREE_FINGER_DRAG_MOVE:
            return .threeFingerDragMove(dx: action.drag_dx_norm, dy: action.drag_dy_norm)
        case DM_GESTURE_ACTION_THREE_FINGER_DRAG_END:
            return .threeFingerDragEnd
        case DM_GESTURE_ACTION_THREE_FINGER_TAP:
            return .threeFingerTap
        case DM_GESTURE_ACTION_SHORTCUT:
            guard let macAction = Self.macAction(forShortcut: action.shortcut) else {
                return .cooldown
            }
            onBeforeSystemGesture?()
            executor.execute(macAction)
            return .triggered(macAction)
        default:
            return .ignored
        }
    }
}
