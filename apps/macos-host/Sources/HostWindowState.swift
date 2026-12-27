import AppKit
import Combine

struct DisplayChoice: Identifiable, Equatable {
    let id: UInt32
    let title: String
}

enum PerformancePreferencePreset: String, CaseIterable, Equatable, Sendable {
    case smartBalanced = "smart_balanced"
    case textOffice = "text_office"
    case lowLatency = "low_latency"
    case highQuality = "high_quality"
    case powerSaver = "power_saver"
    case custom = "custom"

    static let userDefaultsKey = "performancePreferencePreset"
    static let deviceOverridesKey = "devicePerformancePresetOverrides"

    var totalBitrateBudgetMbps: Double {
        switch self {
        case .powerSaver: return 30.0
        case .lowLatency: return 60.0
        case .textOffice: return 65.0
        case .highQuality: return 120.0
        case .smartBalanced, .custom: return 80.0
        }
    }

    var defaultQualityPreset: StreamQualityPreset {
        switch self {
        case .textOffice, .highQuality: return .textSharp
        case .smartBalanced, .lowLatency, .powerSaver, .custom: return .standard
        }
    }

    var defaultMaxBitrateMbps: Int {
        switch self {
        case .powerSaver: return 15
        case .lowLatency: return 25
        case .smartBalanced, .textOffice, .highQuality, .custom: return 0
        }
    }

    var defaultIdlePolicy: IdleFrameRatePolicy {
        switch self {
        case .smartBalanced, .textOffice, .powerSaver: return .auto
        case .lowLatency: return .fixed(60)
        case .highQuality: return .matchTarget
        case .custom: return .defaultPolicy
        }
    }

    var bitrateWeightMultiplier: Double {
        switch self {
        case .highQuality: return 1.25
        case .textOffice: return 1.05
        case .smartBalanced, .custom: return 1.0
        case .lowLatency: return 0.9
        case .powerSaver: return 0.6
        }
    }
}

enum DevicePriorityTier: String, CaseIterable, Equatable, Sendable {
    case auto = "auto"
    case prioritized = "prioritized"
    case background = "background"

    static let userDefaultsKey = "devicePriorityTiers"

    var bitrateWeight: Double {
        switch self {
        case .prioritized: return 1.8
        case .auto: return 1.0
        case .background: return 0.55
        }
    }
}

struct AvailableTransportOption: Equatable {
    let kind: String
    let label: String
    let linkID: UInt64
    let active: Bool
}

struct ActiveDisplaySessionState: Identifiable, Equatable {
    let linkID: UInt64
    let deviceID: String
    let deviceName: String
    let platform: ClientPlatformKind
    let state: String
    let badge: String
    let linked: Bool
    let streaming: Bool
    let streamSummary: String
    let position: DisplayPosition
    let workMode: Int32
    let scalePreset: DisplayScalePreset
    let hiDPICapable: Bool
    let mirrorSourceDisplayID: UInt32?
    let qualityPreset: StreamQualityPreset
    let maxBitrateMbps: Int
    let effectiveColorSpaceLabel: String
    let micEnabled: Bool
    let micMuted: Bool
    let micRmsLevel: Float
    let liveFps: Int
    let liveBitrateMbps: Double
    let inputEventCount: Int
    let displayID: UInt32?
    let isLan: Bool
    let transportLabel: String
    var transportKind: String = "usb_aoa"
    var availableTransports: [AvailableTransportOption] = []
    var videoEnabled: Bool = true
    var inputEnabled: Bool = true
    let lanRttMs: Double
    let lanLossPercent: Double
    let lanFecRecovered: UInt64
    let lanSilenced: Bool
    let lanActiveFallbackReason: String
    let lanTargetBitrateKbps: UInt32
    let lanDiagVideoStreamId: UInt32
    let lanDiagKeyEpoch: UInt8
    let isIdleStatic: Bool
    let hasActiveAnomaly: Bool
    let error: String?
    var performancePreset: String = PerformancePreferencePreset.smartBalanced.rawValue
    var priorityTier: String = DevicePriorityTier.auto.rawValue
    var captureNewFps: Double? = nil
    var captureIdleRepeatFps: Double? = nil
    var encodeFps: Double? = nil
    var sendFps: Double? = nil
    var encodeMs: Double? = nil
    var sendQueueDepth: UInt32? = nil
    var isIdlePaced: Bool = false
    var peerProtocolCaps: UInt16 = 0
    var peerIsLegacy: Bool = false
    var readinessStage: UInt8 = 0
    var surfaceGeneration: UInt32 = 0

    var id: UInt64 { linkID }

    var latencyPillLabel: String {
        if isLan {
            if lanRttMs > 0.05 {
                return "\(Int(lanRttMs.rounded())) ms"
            }
            return "LAN"
        }
        return "USB"
    }

    var signalBars: Int {
        if !linked { return 0 }
        if !isLan { return 3 }
        if lanLossPercent > 2.5 || lanRttMs > 30.0 { return 1 }
        if lanLossPercent > 0.5 || lanRttMs > 12.0 { return 2 }
        return 3
    }
}

struct PendingConnectDeviceState: Identifiable, Equatable {
    let id: String
    let name: String
    let manufacturer: String
    let serial: String
    let platform: ClientPlatformKind
    let inAccessoryMode: Bool
}

struct LocalLanInterfaceState: Equatable, Decodable {
    var name: String
    var ip: String
    var isUsb: Bool
}

struct LanServiceState: Equatable {
    var enabled = true
    var running = false
    var tcpPort: Int = 19820
    var localIp = ""
    var localIps: [String] = []
    var usbIps: [String] = []
    var localInterfaces: [LocalLanInterfaceState] = []
    var usbTetherDeviceDetected = false
    var usbTetherRndisDetected = false
    var hostFingerprint = ""
    var pin = ""
    var pinLocked = false
    var qrRemainingSeconds: Int = 0
    var qrUri = ""
    var trustedCount = 0
    var bonjourStatus = "未发布"
    var error = ""
}

struct HostWindowState: Equatable {
    var hostName: String = Host.current().localizedName ?? "Mac"
    var title = "等待设备连接"
    var guidance = "打开设备上的桌伴副屏，再接上 USB 数据线。"
    var badge = "未连接"
    var linked = false
    var serviceRunning = true
    var autoStartService = true
    var autoConnectOnPlug = true
    var launchAtLogin = false
    var loginItemNeedsApproval = false
    var loginItemSummary = ""
    var loginItemError: String? = nil
    var pairedDevices: [PairedDevice] = []
    var activeSessions: [ActiveDisplaySessionState] = []
    var pendingConnectDevices: [PendingConnectDeviceState] = []
    var topologyDisplays: [TopologyDisplayItem] = []
    var selectedLinkID: UInt64? = nil
    var connectedDeviceIDs: Set<String> = []
    var connectedDeviceID: String? = nil
    var onlineDeviceIDs: Set<String> = []
    var connectedDeviceName: String? = nil
    var blockedDeviceNames: [String] = []
    var blockedDeviceName: String? = nil
    var manuallyDisconnectedDeviceIDs: Set<String> = []
    var manuallyDisconnectedDeviceNames: [String] = []
    var passivelyDisconnectedDeviceIDs: Set<String> = []
    var passivelyDisconnectedDeviceNames: [String] = []
    var lastPassiveDisconnectError: String? = nil
    var source = "自动创建虚拟显示器"
    var streamSummary = ""
    var video = "等待连接"
    var input = "未开启"
    var screenPermission = false
    var inputPermission = false
    var videoEnabled = true
    var inputEnabled = false
    var clipboardSyncEnabled = true
    var audioTargetDeviceIDs: Set<String> = []
    var audioMuteHost = false
    var audioActive = false
    var audioError: String? = nil
    var virtualMicDriverInstalled = false
    var virtualMicBusy = false
    var virtualMicStatusMessage: String? = nil
    var autoSwitchDefaultInputForVirtualMic = true
    var touchInputMode: TouchInputMode = .compatibleGestures
    var multiFingerGestureMode: MultiFingerGestureMode = .auto
    var resolvedMultiFingerPolicySummary = ""
    var pointerSpeedGain: Double = 1.0
    var hardwareHdr10Supported = false
    var touchCapability = TouchCapabilityStatus(
        virtualHIDAvailable: false,
        fallbackActive: false,
        activeBackendLabel: "兼容手势映射",
        statusDetail: ""
    )
    var autoVirtualDisplay = true
    var windowSnapbackEnabled = true
    var position: DisplayPosition = .right
    var negotiatedRefreshLabel = ""
    var idleFrameRatePolicy: IdleFrameRatePolicy = .defaultPolicy
    var liveFps = 0
    var liveBitrateMbps = 0.0
    var inputEventCount = 0
    var performanceMonitorVisible = false
    var choices: [DisplayChoice] = []
    var physicalDisplays: [PhysicalDisplayChoice] = []
    var selected: UInt32?
    var fixedSource = false
    var needsRestart = false
    var canRetry = false
    var faultKind = "none"
    var faultTitle = ""
    var faultMessage = ""
    var faultAction = "none"
    var faultActionLabel = ""
    var faultStopCommand = ""
    var faultIsWarning = false
    var faultSummary = ""
    var lan = LanServiceState()
    var usbNet = UsbNetHelperState()
    var update = UpdateStateSnapshot()
    var diagnostic = ""
}

final class HostWindowModel: ObservableObject {
    @Published var state = HostWindowState()
    @Published var navMode: HostWindow.NavMode = .devices
    @Published var settingsSection: OinkSettingsSection = .general
    var showDiagnostics = false
    @Published var clipboardToastMessage: String? = nil
    @Published var clipboardToastIsWarning = false
}
