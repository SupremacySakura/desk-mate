import Foundation

/// Pure cache-decision policy for rebuilding the expensive backend diagnostic report
/// (CoreGraphics display enumeration, capability checks, multi-KB text assembly).
///
/// In embedded GPUI mode the Settings → SystemDiagnostics panel does not toggle
/// `HostWindowModel.showDiagnostics`, yet "复制完整诊断信息" still expects a complete
/// backend report in `state.diagnostic_text`. Rebuilding only on startup, explicit
/// refresh requests, and meaningful non-volatile state transitions preserves full
/// diagnostics while eliminating 4 Hz idle churn and `STATE_DIRTY` storms.
struct DiagnosticReportCachePolicy {
    static func shouldRebuild(
        livePanelOpen: Bool,
        forceRefresh: Bool,
        hasCachedReport: Bool,
        signatureChanged: Bool
    ) -> Bool {
        livePanelOpen || forceRefresh || !hasCachedReport || signatureChanged
    }
}

/// Non-volatile snapshot signature for deciding when the cached diagnostic report
/// should be refreshed. Intentionally excludes high-frequency counters (FPS, bitrate,
/// bytes, input counts, timestamps, and raw bridge JSON) so idle ticks stay quiet.
struct DiagnosticReportSignature: Equatable {
    struct ChannelSignature: Equatable {
        let linkID: UInt64
        let deviceID: String
        let bridgeState: String
        let workMode: Int32
        let negotiated: String
        let transport: String
        let displayID: UInt32?
        let captureActive: Bool
        let captureError: String?
        let bridgeError: String
        let isSilenced: Bool
    }

    struct DisplaySignature: Equatable {
        let id: UInt32
        let isPrimary: Bool
        let isVirtual: Bool
        let isDeskMateVirtual: Bool
        let x: Int
        let y: Int
        let width: Int
        let height: Int
        let pixelWidth: Int
        let pixelHeight: Int
        let streaming: Bool
    }

    let serviceRunning: Bool
    let screenPermission: Bool
    let inputPermission: Bool
    let axPermission: Bool
    let postEventPermission: Bool
    let autoVirtualDisplay: Bool
    let autoConnectOnPlug: Bool
    let clipboardSyncEnabled: Bool
    let windowSnapbackEnabled: Bool
    let touchInputModeRaw: String
    let multiFingerGestureModeRaw: String
    let idleFrameRateDescription: String
    let fatalError: String?
    let snapshotDecodeError: String?
    let faultKind: String
    let faultSummary: String
    let source: String
    let lanEnabled: Bool
    let lanRunning: Bool
    let lanLocalIp: String
    let lanTcpPort: Int
    let lanTrustedCount: Int
    let lanError: String
    let usbTetherDetected: Bool
    let usbTetherRndisDetected: Bool
    let usbNetInstalled: Bool
    let usbNetRunning: Bool
    let usbNetEnabled: Bool
    let usbNetModeRaw: String
    let usbNetConflict: Bool
    let usbNetInterfaceNames: [String]
    let pairedDeviceIDs: [String]
    let pendingDeviceIDs: [String]
    let onlineDeviceIDs: [String]
    let manuallyDisconnectedIDs: [String]
    let passivelyDisconnectedIDs: [String]
    let stoppingChannelCount: Int
    let channels: [ChannelSignature]
    let topologyDisplays: [DisplaySignature]
}
