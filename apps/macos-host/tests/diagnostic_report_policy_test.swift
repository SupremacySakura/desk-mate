import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    if !condition() {
        fputs("FAIL: \(message)\n", stderr)
        exit(1)
    }
}

private func makeSignature(
    serviceRunning: Bool = true,
    bridgeState: String = "idle",
    captureError: String? = nil,
    displayWidth: Int = 1920
) -> DiagnosticReportSignature {
    DiagnosticReportSignature(
        serviceRunning: serviceRunning,
        screenPermission: true,
        inputPermission: true,
        axPermission: true,
        postEventPermission: true,
        autoVirtualDisplay: true,
        autoConnectOnPlug: true,
        clipboardSyncEnabled: true,
        windowSnapbackEnabled: true,
        touchInputModeRaw: "compatibleGestures",
        multiFingerGestureModeRaw: "auto",
        idleFrameRateDescription: "auto",
        fatalError: nil,
        snapshotDecodeError: nil,
        faultKind: "none",
        faultSummary: "",
        source: "auto",
        lanEnabled: true,
        lanRunning: true,
        lanLocalIp: "192.168.1.10",
        lanTcpPort: 19999,
        lanTrustedCount: 0,
        lanError: "",
        usbTetherDetected: false,
        usbTetherRndisDetected: false,
        usbNetInstalled: false,
        usbNetRunning: false,
        usbNetEnabled: false,
        usbNetModeRaw: "direct_only",
        usbNetConflict: false,
        usbNetInterfaceNames: [],
        pairedDeviceIDs: ["dev-1"],
        pendingDeviceIDs: [],
        onlineDeviceIDs: [],
        manuallyDisconnectedIDs: [],
        passivelyDisconnectedIDs: [],
        stoppingChannelCount: 0,
        channels: [
            .init(
                linkID: 1,
                deviceID: "dev-1",
                bridgeState: bridgeState,
                workMode: 1,
                negotiated: "hevc",
                transport: "USB",
                displayID: 42,
                captureActive: true,
                captureError: captureError,
                bridgeError: "",
                isSilenced: false
            )
        ],
        topologyDisplays: [
            .init(
                id: 42,
                isPrimary: false,
                isVirtual: true,
                isDeskMateVirtual: true,
                x: 1920,
                y: 0,
                width: displayWidth,
                height: 1080,
                pixelWidth: displayWidth * 2,
                pixelHeight: 2160,
                streaming: true
            )
        ]
    )
}

@main
enum DiagnosticReportPolicyTest {
    static func main() {
        // Initial startup builds once even when the diagnostics panel is closed.
        expect(
            DiagnosticReportCachePolicy.shouldRebuild(
                livePanelOpen: false,
                forceRefresh: false,
                hasCachedReport: false,
                signatureChanged: false
            ),
            "must build initial diagnostic report when cache is empty"
        )

        // Idle ticks reuse cached report without rebuilding.
        expect(
            !DiagnosticReportCachePolicy.shouldRebuild(
                livePanelOpen: false,
                forceRefresh: false,
                hasCachedReport: true,
                signatureChanged: false
            ),
            "must skip rebuild on idle tick when signature is unchanged"
        )

        // Explicit refresh forces rebuild.
        expect(
            DiagnosticReportCachePolicy.shouldRebuild(
                livePanelOpen: false,
                forceRefresh: true,
                hasCachedReport: true,
                signatureChanged: false
            ),
            "must rebuild on explicit refresh request"
        )

        // Live diagnostics panel always rebuilds.
        expect(
            DiagnosticReportCachePolicy.shouldRebuild(
                livePanelOpen: true,
                forceRefresh: false,
                hasCachedReport: true,
                signatureChanged: false
            ),
            "must rebuild while live diagnostics panel is open"
        )

        // Meaningful state transition triggers rebuild.
        expect(
            DiagnosticReportCachePolicy.shouldRebuild(
                livePanelOpen: false,
                forceRefresh: false,
                hasCachedReport: true,
                signatureChanged: true
            ),
            "must rebuild when signature changes"
        )

        // Signature equality check for non-volatile transitions.
        let base = makeSignature()
        expect(base == makeSignature(), "identical non-volatile state must produce equal signatures")
        expect(base != makeSignature(serviceRunning: false), "serviceRunning change must invalidate signature")
        expect(base != makeSignature(bridgeState: "streaming"), "bridgeState change must invalidate signature")
        expect(base != makeSignature(captureError: "timeout"), "captureError change must invalidate signature")
        expect(base != makeSignature(displayWidth: 2560), "display geometry change must invalidate signature")

        print("diagnostic_report_policy_test: ok")
    }
}
