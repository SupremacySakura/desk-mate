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

        if (failures != 0) {
            System.exit(1);
        }
        System.out.println("all Android ConnectionDiagnostics tests passed");
    }
}
