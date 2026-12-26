import AppKit
import SwiftUI

struct DisplayChoice: Identifiable, Equatable {
    let id: UInt32
    let title: String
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
    @Published var settingsSearchQuery: String = ""
    @Published var scrollTargetSection: OinkSettingsSection? = nil
    @Published var customHexDraft: String = OinkThemeStore.shared.customAccentHex
    @Published var showDiagnostics = false
    @Published var copiedDiagnostics = false
    @Published var copiedFaultStopCommand = false
    @Published var copiedFaultSummary = false
    @Published var copiedPairingPin = false
    @Published var copiedPairingUri = false
    @Published var renamingDeviceID: String? = nil
    @Published var renameDraft: String = ""
    @Published var mirrorDraft: String = ""
    @Published var customIdleFpsDraft: String = "60"
    @Published var openDeviceMenuKey: String? = nil
    @Published var hoveredDeviceMenuKey: String? = nil
    @Published var hoveredDropdownRowID: String? = nil
    @Published var hoveredSidebarItemID: String? = nil
    @Published var clipboardToastMessage: String? = nil
    @Published var clipboardToastIsWarning = false
    let topologyInteraction = TopologyInteractionModel()
}
