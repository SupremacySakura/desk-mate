package dev.deskmate.client;

public final class ConnectionDiagnosticsTest {
    private static int failures = 0;

    private static void check(boolean cond, String label) {
        if (!cond) {
            System.err.println("FAIL: " + label);
            failures += 1;
        }
    }

    public static void main(String[] args) {
        // 1. Streaming / frameReady suppresses fault attribution.
        {
            ConnectionDiagnostics.Signals s = new ConnectionDiagnostics.Signals();
            s.linkState = "error";
            s.linkMessage = "usb interface busy";
            s.frameReady = true;
            ConnectionDiagnostics.Attribution a = ConnectionDiagnostics.classify(s);
            check(a.kind == ConnectionDiagnostics.FaultKind.NONE,
                "frameReady must suppress fault");
        }

        // 2. Host sleep recovery hint on system_sleep failure.
        {
            ConnectionDiagnostics.Signals s = new ConnectionDiagnostics.Signals();
            s.linkState = "connected";
            s.disconnected = true;
            s.engineFailure = "system_sleep";
            ConnectionDiagnostics.Attribution a = ConnectionDiagnostics.classify(s);
            check(a.kind == ConnectionDiagnostics.FaultKind.HOST_SLEEP_RECOVERY,
                "system_sleep should map to HOST_SLEEP_RECOVERY");
            check(!a.isWarning, "system_sleep hint should be gentle, not warning");
        }

        // 3. Authorizing >= 8s escalates to urgent auth warning.
        {
            ConnectionDiagnostics.Signals s = new ConnectionDiagnostics.Signals();
            s.linkState = "authorizing";
            s.authorizingElapsedMs = 4000L;
            ConnectionDiagnostics.Attribution early = ConnectionDiagnostics.classify(s);
            check(!early.isWarning, "early authorizing should not warn yet");

            s.authorizingElapsedMs = 8500L;
            ConnectionDiagnostics.Attribution late = ConnectionDiagnostics.classify(s);
            check(late.kind == ConnectionDiagnostics.FaultKind.DEVICE_AUTH_PENDING,
                "authorizing >= 8s should attribute DEVICE_AUTH_PENDING");
            check(late.isWarning, "authorizing >= 8s should warn user");
            check(late.detail.contains("8 秒"), "detail should include waited seconds");
        }

        // 4. Busy error maps to PORT_OCCUPIED_OR_BUSY.
        {
            ConnectionDiagnostics.Signals s = new ConnectionDiagnostics.Signals();
            s.linkState = "error";
            s.linkMessage = "libusb_claim_interface failed: BUSY";
            ConnectionDiagnostics.Attribution a = ConnectionDiagnostics.classify(s);
            check(a.kind == ConnectionDiagnostics.FaultKind.PORT_OCCUPIED_OR_BUSY,
                "busy error maps to PORT_OCCUPIED_OR_BUSY");
            check(a.isWarning, "busy error is warning");
        }

        // 5. Searching >= 6s maps to gentle CABLE_OR_HOST_UNREADY hint; < 6s is NONE.
        {
            ConnectionDiagnostics.Signals s = new ConnectionDiagnostics.Signals();
            s.linkState = "searching";
            s.waitingElapsedMs = 5999L;
            check(ConnectionDiagnostics.classify(s).kind == ConnectionDiagnostics.FaultKind.NONE,
                "searching < 6s should stay quiet");

            s.waitingElapsedMs = 6000L;
            ConnectionDiagnostics.Attribution a = ConnectionDiagnostics.classify(s);
            check(a.kind == ConnectionDiagnostics.FaultKind.CABLE_OR_HOST_UNREADY,
                "searching >= 6s should attribute CABLE_OR_HOST_UNREADY");
            check(!a.isWarning, "cable/host unready hint should remain calm");
        }

        // 6. Hello timeout maps to DEVICE_AUTH_PENDING warning.
        {
            ConnectionDiagnostics.Signals s = new ConnectionDiagnostics.Signals();
            s.linkState = "connected";
            s.disconnected = true;
            s.engineFailure = "hello_timeout";
            ConnectionDiagnostics.Attribution a = ConnectionDiagnostics.classify(s);
            check(a.kind == ConnectionDiagnostics.FaultKind.DEVICE_AUTH_PENDING,
                "hello_timeout maps to DEVICE_AUTH_PENDING");
            check(a.isWarning, "hello_timeout is warning");

            final String summary = ConnectionDiagnostics.buildDiagnosticSummary(s, a);
            check(summary.contains("FaultKind: device_auth_pending"),
                "summary contains FaultKind id");
            check(summary.contains("Failure: hello_timeout"),
                "summary contains Failure field");
        }

        // 7. Diagnostic summary keeps target cap and measured bitrate separate.
        {
            ConnectionDiagnostics.Signals s = new ConnectionDiagnostics.Signals();
            s.linkState = "connected";
            s.sessionStage = "streaming";
            s.frameReady = true;
            s.measuredBitrateKbps = 18450.0;
            s.targetBitrateKbps = 25000L;
            s.clientReceiveWindowFps = 59.5;
            s.clientSubmitWindowFps = 58.0;
            s.clientRenderWindowFps = 57.5;
            s.udpBytesReceived = 123456L;
            s.udpDataBytesReceived = 120000L;
            s.udpFecBytesReceived = 3456L;
            s.tcpBytesReceived = 4000L;
            s.tcpBytesSent = 900L;
            s.tcpFallbackFrames = 2L;
            s.keyframeCount = 7L;
            s.keyframeWindow = 2L;
            s.idrReject = 1L;
            s.idrRejectWindow = 1L;
            s.unrecoverable = 3L;
            s.unrecoverableWindow = 1L;
            s.recoveryRequests = 4L;
            s.recoveryPeerRequests = 1L;
            s.recoveryCongestionRequests = 2L;
            s.recoveryClientRequests = 1L;
            s.recoveryCompleted = 3L;
            s.recoveryPending = 1L;
            s.recoveryLastWaitNs = 42000000L;
            s.recoveryMaxWaitNs = 88000000L;
            s.recoveryLastSource = "congestion";
            s.lastDisconnectValid = true;
            s.lastDisconnectReason = "io_error";
            s.lastDisconnectGeneration = 2L;
            s.reconnectAttempts = 3L;
            s.reconnectCompleted = 2L;
            s.reconnectLastDurationMs = 740L;
            s.reconnectMaxDurationMs = 910L;
            s.reconnectLastSource = "usb_user";
            s.activeTransport = "lan_usb_ip_udp_fec";
            s.lanIsUsbIp = true;
            s.clientSupportsHevc444 = true;
            ConnectionDiagnostics.Attribution a =
                ConnectionDiagnostics.classify(s);
            check(a.kind == ConnectionDiagnostics.FaultKind.NONE,
                "streaming diagnostic sample should have no fault");
            final String summary = ConnectionDiagnostics.buildDiagnosticSummary(s, a);
            check(summary.contains("Transport: USB 共享网络 (UDP+FEC) (lan_usb_ip_udp_fec, usbIp=true)"),
                "summary includes USB-IP transport label");
            check(summary.contains("Capabilities: hevc444=supported"),
                "summary includes HEVC 4:4:4 probe capability");
            check(summary.contains("measured=18450.0kbps, targetCap=25000kbps"),
                "summary separates measured bitrate from client target cap");
            check(summary.contains("receive=59.5fps, submit=58.0fps, render=57.5fps"),
                "summary includes three client stages");
            check(summary.contains("udp=123456 (data=120000, fec=3456)"),
                "summary includes real UDP/FEC bytes");
            check(summary.contains("mftCong=0(win=0, n/a on Android)"),
                "summary marks MFT congestion as not applicable");
            check(summary.contains("Recovery: requests=4 peer=1 congestion=2 client=1"),
                "summary includes recovery request sources");
            check(summary.contains("Disconnect: valid=true reason=io_error"),
                "summary includes recent disconnect");
            check(summary.contains("Reconnect: attempts=3 completed=2 lastMs=740 maxMs=910"),
                "summary includes reconnect timing");
        }

        if (failures != 0) {
            System.exit(1);
        }
        System.out.println("all Android ConnectionDiagnostics tests passed");
    }
}
