import CoreGraphics
import Foundation

struct BridgeTransportOption: Decodable, Equatable {
    let kind: String
    let label: String
    let linkId: UInt64
    let active: Bool
}

struct BridgeLinkSnapshot: Decodable {
    let linkId: UInt64
    let state: String
    let running: Bool
    let negotiated: String
    let negotiatedRefreshRaw: Int32?
    let negotiatedPixelFormat: Int32?
    let dynamicRangeMode: Int32?
    let inputEnabled: Bool
    let framesSubmitted: UInt64
    let framesSent: UInt64
    let framesRejected: UInt64
    let framesDroppedBacklog: UInt64
    let idrWaitRejects: UInt64?
    let idrRejectWindow: UInt64?
    let idrRejectWindowEpoch: UInt64?
    let idrRejectWindowRollbackCount: UInt64?
    let idrRejectWindowRollbackDetected: Bool?
    let invalidRejects: UInt64?
    let otherRejects: UInt64?
    let writeTimeouts: UInt64?
    let writeTimeoutBytes: UInt64?
    let pendingVideoBytes: UInt64?
    let pendingVideoFrames: UInt32?
    let readinessStage: UInt8?
    let surfaceGeneration: UInt32?
    let peerProtocolCaps: UInt16?
    let peerIsLegacy: Bool?
    let inputEvents: UInt64
    let reconnects: UInt64
    let rxBytes: UInt64
    let txBytes: UInt64
    let bulkErrors: UInt64
    let deviceId: String
    let deviceName: String
    let deviceManufacturer: String
    let deviceSerial: String
    let clientPlatform: String?
    let workMode: Int32?
    let micEnabled: Bool?
    let micMuted: Bool?
    let qualityPreset: Int32?
    let maxBitrateMbps: Int32?
    let clipboardSyncNegotiated: Bool?
    let isLan: Bool?
    let transport: String?
    let transportKind: String?
    let availableTransports: [BridgeTransportOption]?
    let lanSilenced: Bool?
    let arbiterGeneration: UInt64?
    let lanUdpNeedsFirstIdr: Bool?
    let lanTcpNeedsFirstIdr: Bool?
    let lanUdpBytesTotalMonotonic: UInt64?
    let lanTcpBytesSent: UInt64?
    let lanUdpOpen: Bool?
    let lanUdpState: String?
    let lanFirstFallbackReason: String?
    let lanActiveFallbackReason: String?
    let lanLatestFallbackReason: String?
    let lanHasDiagOriginNs: Bool?
    let lanDiagOriginNs: UInt64?
    let lanDiagVideoStreamId: UInt32?
    let lanDiagKeyEpoch: UInt8?
    let lanWriteBackpressureWaits: UInt64?
    let idrRequiredRecoveryRequests: UInt64?
    let transportSwitchKeyframeRequests: UInt64?
    let backlogDropKeyframeRequests: UInt64?
    let lanRttUs: UInt32?
    let lanJitterUs: UInt32?
    let lanLossPpm: UInt32?
    let lanFecRecovered: UInt32?
    let lanUnrecoverable: UInt32?
    let lanTargetBitrateKbps: UInt32?
    let sessionGeneration: UInt64?
    let sendWindowFrames: UInt64?
    let sendWindowElapsedNs: UInt64?
    let sendWindowEpoch: UInt64?
    let sendWindowLastCompleted: UInt64?
    let sendWindowRollbackCount: UInt64?
    let sendWindowRollbackDetected: Bool?
    let lanUdpBytesSent: UInt64?
    let lanUdpFramesSent: UInt64?
    let udpFramesCompleted: UInt64?
    let udpFramesCompletedWindow: UInt64?
    let udpFramesCompletedWindowLast: UInt64?
    let lanTcpFallbackFrames: UInt64?
    let lanFallbackAttempts: UInt64?
    let lanFallbackTcpQueuedFrames: UInt64?
    let lanFallbackTcpRejectedFrames: UInt64?
    let lanFallbackResolvedAttempts: UInt64?
    let tcpFramesWritten: UInt64?
    let tcpFramesWrittenWindow: UInt64?
    let tcpFramesWrittenWindowLast: UInt64?
    let usbFramesSubmitAccepted: UInt64?
    let usbFramesSubmitAcceptedWindow: UInt64?
    let usbFramesSubmitAcceptedWindowLast: UInt64?
    let tcpBytesWritten: UInt64?
    let usbBytesSubmitAccepted: UInt64?
    let usbCompletionAvailable: Bool?
    let schedulerFramesEnqueued: UInt64?
    let schedulerFramesEnqueuedWindow: UInt64?
    let schedulerFramesEnqueuedWindowLast: UInt64?
    let schedulerFramesSubmitted: UInt64?
    let schedulerFramesFailed: UInt64?
    let schedulerFramesDropped: UInt64?
    let schedulerBytesEnqueued: UInt64?
    let schedulerBytesSubmitted: UInt64?
    let schedulerBytesCompleted: UInt64?
    let schedulerBytesPartial: UInt64?
    let lanUdpDataBytesSent: UInt64?
    let lanUdpFecBytesSent: UInt64?
    let lanUdpDatagramsSent: UInt64?
    let lanUdpFramesFailed: UInt64?
    let lanUdpPartialBytesSent: UInt64?
    let lanFallbackNoBindFrames: UInt64?
    let lanFallbackConfigFrames: UInt64?
    let lanFallbackTooLargeFrames: UInt64?
    let lanFallbackSessionGateFrames: UInt64?
    let lanFallbackStreamMismatchFrames: UInt64?
    let lanFallbackSendErrorFrames: UInt64?
    let lanUdpWindowBytes: UInt64?
    let lanTcpWindowBytes: UInt64?
    let lanFecWindow: UInt64?
    let lanUnrecoverableWindow: UInt64?
    let lanUdpWindowLastCompleted: UInt64?
    let lanTcpWindowLastCompleted: UInt64?
    let lanFecWindowLastCompleted: UInt64?
    let lanUnrecoverableWindowLastCompleted: UInt64?
    let lanUdpWindowRollbackCount: UInt64?
    let lanTcpWindowRollbackCount: UInt64?
    let lanFecWindowRollbackCount: UInt64?
    let lanUnrecoverableWindowRollbackCount: UInt64?
    let lanUdpWindowRollbackDetected: Bool?
    let lanTcpWindowRollbackDetected: Bool?
    let lanFecWindowRollbackDetected: Bool?
    let lanUnrecoverableWindowRollbackDetected: Bool?
    let idrRecoveryGeneration: UInt64?
    let idrRecoveryRequests: UInt64?
    let idrRecoveryPeerRequests: UInt64?
    let idrRecoveryCongestionRequests: UInt64?
    let idrRecoveryLocalModeRequests: UInt64?
    let idrRecoveryFirstWrites: UInt64?
    let idrRecoveryCompleted: UInt64?
    let idrRecoveryActiveRecords: UInt64?
    let idrRecoveryHasLastWait: Bool?
    let idrRecoveryLastWaitNs: UInt64?
    let idrRecoveryMaxWaitNs: UInt64?
    let idrRecoveryLastSource: String?
    let idrRecoveryLastWaitSource: String?
    let idrRecoveryLastCompletedSource: String?
    let idrRecoveryLastRequestSource: String?
    let idrRecoveryFirstWriteSemantics: String?
    let configFirstFrameRequests: UInt64?
    let lastReconnectDurationMs: UInt64?
    let error: String
}

struct BridgeSnapshot: Decodable {
    let activeLinkCount: Int
    let activeMicLinkId: UInt64?
    let links: [BridgeLinkSnapshot]
    let blockedDevices: [String]
    let pendingConnectDevices: [ScannedUsbDevice]?
    let manuallyDisconnectedIds: [String]?
    let manuallyDisconnectedNames: [String]?
    let passivelyDisconnectedIds: [String]?
    let passivelyDisconnectedNames: [String]?
    let lastPassiveDisconnectError: String?
    let lastDisconnectValid: Bool?
    let lastDisconnectReason: String?
    let lastDisconnectGeneration: UInt64?
    let lastDisconnectLinkId: UInt64?
    let lastDisconnectAtUnixMs: UInt64?
    let lastReconnectAttempts: UInt64?
    let state: String
    let running: Bool
    let negotiated: String
    let inputEnabled: Bool
    let inputEvents: UInt64
    let txBytes: UInt64
    let deviceId: String
    let deviceName: String
    let deviceManufacturer: String
    let deviceSerial: String
    let deviceBlocked: Bool
    let blockedDeviceName: String
    let error: String
    let faultKind: String?
    let faultTitle: String?
    let faultMessage: String?
    let faultAction: String?
    let faultActionLabel: String?
    let faultStopCommand: String?
    let faultIsWarning: Bool?
    let faultSummary: String?
}

/// Independent runtime session state for one connected USB client device.
final class DeviceChannel {
    let linkID: UInt64
    var deviceID: String = ""
    var deviceName: String = ""
    var deviceManufacturer: String = ""
    var deviceSerial: String = ""
    var clientPlatform: ClientPlatformKind = .unknown

    var bridgeState: String = "idle"
    var negotiated: String = "none"
    var clipboardSyncNegotiated: Bool = false
    var bridgeError: String = ""
    var captureError: String? = nil

    var captureWanted: Bool = false
    var capturePausedForSystemState: Bool = false
    var inputWanted: Bool = false
    /// Per-device independent video/input toggles (never mutate global host switches).
    var videoEnabled: Bool = true
    var inputEnabled: Bool = true
    private var startFinishedContinuations: [CheckedContinuation<Void, Never>] = []
    var captureStarting: Bool = false {
        didSet {
            if !captureStarting && !startFinishedContinuations.isEmpty {
                let continuations = startFinishedContinuations
                startFinishedContinuations.removeAll()
                for continuation in continuations {
                    continuation.resume()
                }
            }
        }
    }

    @MainActor
    func waitForCaptureStartToFinish() async {
        while captureStarting {
            await withCheckedContinuation { continuation in
                startFinishedContinuations.append(continuation)
            }
        }
    }
    var removedFromBridge: Bool = false

    var position: DisplayPosition
    var savedPlacement: SavedDisplayPlacement? = nil
    var lastAppliedOrigin: CGPoint? = nil
    var scalePreset: DisplayScalePreset = .standard
    var workMode: Int32 = 1 // 1=ExtendedDisplay, 2=KeyboardTrackpad, 3=MirrorDisplay
    var mirrorSourceDisplayID: UInt32? = nil
    var extendedNativeWidth: Int = 0
    var extendedNativeHeight: Int = 0
    var extendedNativeRefreshRaw: Int32 = 0
    var qualityPreset: StreamQualityPreset = .standard
    var maxBitrateMbps: Int = 0
    var lastQualityRevision: UInt64 = 0
    var negotiatedPixelFormat: StreamPixelFormat = .nv12
    var colorProfileMode: ColorProfileMode = .auto
    var requestedDynamicRangeMode: DynamicRangeMode = .sdr8Bit
    var requestedDynamicRangeRaw: Int32 = DynamicRangeMode.sdr8Bit.rawValue
    var runtimeMain10FallbackLatched: Bool = false
    var unknownDynamicRangeFallback: Bool = false
    var pendingColorProfileSync: Bool = false
    var pendingColorProfileDynamicRangeRaw: Int32 = 0
    var pendingColorProfileAck: (config: ResolvedStreamColorConfig, revision: UInt64)? = nil
    var effectiveColorSpace: EffectiveColorSpace = .bt709
    var resolvedColorConfig: ResolvedStreamColorConfig = ResolvedStreamColorConfig.resolve(
        codec: "hevc",
        negotiatedPixelFormat: .nv12,
        requestedColorMode: .auto,
        requestedDynamicRange: .sdr8Bit,
        sourceIsWideGamut: false,
        sourceSupportsEDR: false
    )
    var lastColorProfileRevision: UInt64 = 0
    var micEnabled: Bool = false
    var micMuted: Bool = false
    var micPermissionDenied: Bool = false
    var micRmsLevel: Float = 0.0
    var virtualSerial: UInt32 = 0
    var manualDisplayID: UInt32? = nil
    var displaySession: DisplaySession? = nil
    var windowSnapbackCapturedForDisplayID: UInt32? = nil
    var capture: CapturePipeline? = nil
    var inFlightCapture: CapturePipeline? = nil
    var captureGeneration: UInt64 = 0
    var activeCaptureFrameRate: Double = 0
    var activeCapturePixelFormat: StreamPixelFormat = .nv12
    var lastBridgeLinkSnapshot: BridgeLinkSnapshot? = nil
    var destroyDisplayTask: Task<Void, Never>? = nil
    var captureStopTask: Task<Void, Never>? = nil
    var captureRecoveryTask: Task<Void, Never>? = nil
    var captureRetryCount: Int = 0

    let inputEngine: TouchInputEngine
    var inputEvents: UInt64 = 0
    var txBytes: UInt64 = 0
    var lastMetricTime: Double = ProcessInfo.processInfo.systemUptime
    var lastMetricFrames: Int = 0
    var lastMetricTxBytes: UInt64 = 0
    var lastMetricStreamKey: String = ""
    var lastArbiterGeneration: UInt64 = 0
    var lastObservedBacklogDrops: UInt64 = 0
    var lastObservedBackpressureWaits: UInt64 = 0
    var lastPerfSampleUptime: TimeInterval = 0
    var lastPerfReceivedFrames: Int = 0
    var lastPerfEncodedFrames: Int = 0
    var lastPerfIdleFrames: Int = 0
    var lastPerfStreamKey: String = ""
    var lastPerfCaptureFps: Double = 0
    var lastPerfEncodeFps: Double = 0
    var lastPerfIdleFps: Double = 0
    var lastAppliedAllocatedBitrateKbps: Int = 0
    var lastAppliedPresetQuality: StreamQualityPreset? = nil
    var liveFps: Int = 0
    var liveBitrateMbps: Double = 0.0
    var nextKeyframeRetry: Double = 0.0
    var lastReportedEncoded: Int = -1
    var lastDeviceTouchTime: Double = 0.0
    var loggedFirstInputBatch: Bool = false
    var lastBlockedInputLogTime: Double = 0.0

    func cancelCaptureRecoveryTask(resetRetry: Bool = false) {
        captureRecoveryTask?.cancel()
        captureRecoveryTask = nil
        guard resetRetry else { return }
        captureRetryCount = 0
        captureError = nil
    }

    func cancelDestroyDisplayTask() {
        destroyDisplayTask?.cancel()
        destroyDisplayTask = nil
    }

    init(linkID: UInt64, position: DisplayPosition, inputEngine: TouchInputEngine) {
        self.linkID = linkID
        self.position = position
        self.inputEngine = inputEngine
    }
}
