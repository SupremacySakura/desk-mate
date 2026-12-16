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
            if preferences.prefersFourFingerSystemGestures {
                return ResolvedMultiFingerPolicy(
                    systemGestureFingers: [4],
                    threeFingerDragEnabled: true
                )
            }
            return ResolvedMultiFingerPolicy(
                systemGestureFingers: [3, 4],
                threeFingerDragEnabled: false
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

    private var tracking = false
    private var cooldownUntilZero = false
    private var threeFingerDragActive = false
    private var stabilizationStart: TimeInterval = 0
    private var peakFingerCount = 0
    private var startX: Double = 0
    private var startY: Double = 0
    private var lastX: Double = 0
    private var lastY: Double = 0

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
    }

    public var isThreeFingerDragActive: Bool { threeFingerDragActive }
    public var isInCooldown: Bool { cooldownUntilZero }
    public var isActive: Bool { tracking || threeFingerDragActive }

    public func resolvedPolicy() -> ResolvedMultiFingerPolicy {
        ResolvedMultiFingerPolicy.resolve(
            mode: mode,
            preferences: preferencesProvider.currentPreferences()
        )
    }

    /// Resets internal gesture state. Returns true if a 3-finger drag was active
    /// and the caller should emit a leftMouseUp to avoid a stuck button.
    @discardableResult
    public func reset() -> Bool {
        let wasDragging = threeFingerDragActive
        tracking = false
        cooldownUntilZero = false
        threeFingerDragActive = false
        stabilizationStart = 0
        peakFingerCount = 0
        startX = 0
        startY = 0
        lastX = 0
        lastY = 0
        return wasDragging
    }

    public func processFrame(
        contactCount: Int,
        centroidX: Double,
        centroidY: Double,
        timestamp: TimeInterval,
        allowThreeFingerDrag: Bool,
        onBeforeSystemGesture: (() -> Void)? = nil
    ) -> MultiFingerGestureStepResult {
        if contactCount <= 0 {
            let wasDragging = reset()
            return wasDragging ? .threeFingerDragEnd : .ignored
        }

        if cooldownUntilZero {
            return .cooldown
        }

        if contactCount < 3 {
            if threeFingerDragActive {
                threeFingerDragActive = false
                tracking = false
                cooldownUntilZero = true
                return .threeFingerDragEnd
            }
            if tracking {
                tracking = false
                peakFingerCount = 0
                stabilizationStart = 0
            }
            return .ignored
        }

        let policy = resolvedPolicy()

        if threeFingerDragActive {
            if contactCount == 3 {
                let dx = centroidX - lastX
                let dy = centroidY - lastY
                lastX = centroidX
                lastY = centroidY
                return .threeFingerDragMove(dx: dx, dy: dy)
            }
            // A 4th finger landed after 3-finger drag was already committed:
            // cleanly release the mouse button and enter cooldown to prevent stuck keys/buttons.
            threeFingerDragActive = false
            tracking = false
            cooldownUntilZero = true
            return .threeFingerDragEnd
        }

        if !tracking {
            if contactCount >= 4 && !policy.allowsFourFingerGesture {
                cooldownUntilZero = true
                tracking = false
                return .cooldown
            }
            tracking = true
            stabilizationStart = timestamp
            peakFingerCount = contactCount
            startX = centroidX
            startY = centroidY
            lastX = centroidX
            lastY = centroidY
            if contactCount == 3 && policy.allowsFourFingerGesture {
                return .pendingStabilization
            }
        } else if contactCount > peakFingerCount {
            // Smoothly upgrade 3 -> 4 (or 5) fingers during stabilization without
            // triggering 3-finger drag or 3-finger swipe prematurely.
            peakFingerCount = contactCount
            startX = centroidX
            startY = centroidY
            lastX = centroidX
            lastY = centroidY
            if contactCount >= 4 && !policy.allowsFourFingerGesture {
                cooldownUntilZero = true
                tracking = false
                return .cooldown
            }
        }

        if peakFingerCount == 3 && policy.allowsFourFingerGesture
            && (timestamp - stabilizationStart) < stabilizationWindowSeconds {
            lastX = centroidX
            lastY = centroidY
            return .pendingStabilization
        }

        let effectiveCount = peakFingerCount >= 4 ? 4 : 3

        if effectiveCount == 3 && policy.threeFingerDragEnabled && allowThreeFingerDrag {
            let dist = hypot(centroidX - startX, centroidY - startY)
            if dist >= dragDeadzone {
                threeFingerDragActive = true
                lastX = centroidX
                lastY = centroidY
                return .threeFingerDragBegin
            }
            lastX = centroidX
            lastY = centroidY
            return .pendingStabilization
        }

        if policy.systemGestureFingers.contains(effectiveCount) {
            let dx = centroidX - startX
            let dy = centroidY - startY
            lastX = centroidX
            lastY = centroidY
            if max(abs(dx), abs(dy)) >= swipeThreshold {
                let action: MacSystemGestureAction
                if abs(dy) >= abs(dx) {
                    action = dy < 0 ? .missionControl : .appExpose
                } else {
                    action = dx > 0 ? .spaceLeft : .spaceRight
                }
                onBeforeSystemGesture?()
                executor.execute(action)
                cooldownUntilZero = true
                tracking = false
                return .triggered(action)
            }
            return .pendingStabilization
        }

        return .ignored
    }
}
