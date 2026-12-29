package dev.deskmate.client;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;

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

        // 8. B7A-04: Stability headlines carry clean semantic copy without raw Unicode '●' icons.
        {
            final String dot = "\u25CF";

            // Waiting (null and disconnected)
            final ConnectionDiagnostics.HealthResult waitingNull =
                ConnectionDiagnostics.evaluateConnectionHealth(null);
            check("等待连接".equals(waitingNull.title) && !waitingNull.title.contains(dot),
                "null input waiting headline must be clean: " + waitingNull.title);

            final ConnectionDiagnostics.HealthInput disconn = new ConnectionDiagnostics.HealthInput();
            disconn.connected = false;
            final ConnectionDiagnostics.HealthResult waiting =
                ConnectionDiagnostics.evaluateConnectionHealth(disconn);
            check("等待连接".equals(waiting.title) && !waiting.title.contains(dot),
                "disconnected waiting headline must be clean: " + waiting.title);

            // Excellent
            final ConnectionDiagnostics.HealthInput excIn = new ConnectionDiagnostics.HealthInput();
            excIn.connected = true;
            excIn.frameReady = true;
            excIn.fps = 60;
            excIn.rttMs = 3.0;
            excIn.lossPct = 0.0;
            final ConnectionDiagnostics.HealthResult excellent =
                ConnectionDiagnostics.evaluateConnectionHealth(excIn);
            check("连接非常稳定".equals(excellent.title) && !excellent.title.contains(dot),
                "excellent headline must be clean: " + excellent.title);

            // Good (moderate RTT / moderate jitter)
            final ConnectionDiagnostics.HealthInput goodIn = new ConnectionDiagnostics.HealthInput();
            goodIn.connected = true;
            goodIn.frameReady = true;
            goodIn.fps = 60;
            goodIn.rttMs = 22.0;
            goodIn.lossPct = 1.0;
            final ConnectionDiagnostics.HealthResult good =
                ConnectionDiagnostics.evaluateConnectionHealth(goodIn);
            check("连接良好".equals(good.title) && !good.title.contains(dot),
                "good headline must be clean: " + good.title);

            // Fluctuating (recovering, waitingForKeyframe, severe jitter, high loss)
            final ConnectionDiagnostics.HealthInput recIn = new ConnectionDiagnostics.HealthInput();
            recIn.connected = true;
            recIn.frameReady = true;
            recIn.recovering = true;
            final ConnectionDiagnostics.HealthResult recovering =
                ConnectionDiagnostics.evaluateConnectionHealth(recIn);
            check("存在波动".equals(recovering.title) && !recovering.title.contains(dot),
                "recovering headline must be clean: " + recovering.title);

            final ConnectionDiagnostics.HealthInput kfIn = new ConnectionDiagnostics.HealthInput();
            kfIn.connected = true;
            kfIn.frameReady = true;
            kfIn.waitingForKeyframe = true;
            final ConnectionDiagnostics.HealthResult waitingKf =
                ConnectionDiagnostics.evaluateConnectionHealth(kfIn);
            check("存在波动".equals(waitingKf.title) && !waitingKf.title.contains(dot),
                "waitingForKeyframe headline must be clean: " + waitingKf.title);

            final ConnectionDiagnostics.HealthInput sevIn = new ConnectionDiagnostics.HealthInput();
            sevIn.connected = true;
            sevIn.frameReady = true;
            sevIn.fps = 60;
            sevIn.targetRefreshHz = 60.0;
            sevIn.decoderOutMaxGapMs = 65.0;
            sevIn.decoderOutJitter3x = 3;
            final ConnectionDiagnostics.HealthResult severe =
                ConnectionDiagnostics.evaluateConnectionHealth(sevIn);
            check("存在波动".equals(severe.title) && !severe.title.contains(dot),
                "severe jitter headline must be clean: " + severe.title);

            final ConnectionDiagnostics.HealthInput lossIn = new ConnectionDiagnostics.HealthInput();
            lossIn.connected = true;
            lossIn.frameReady = true;
            lossIn.fps = 60;
            lossIn.rttMs = 60.0;
            lossIn.lossPct = 20.0;
            final ConnectionDiagnostics.HealthResult fallbackFluct =
                ConnectionDiagnostics.evaluateConnectionHealth(lossIn);
            check("存在波动".equals(fallbackFluct.title) && !fallbackFluct.title.contains(dot),
                "fluctuating fallback headline must be clean: " + fallbackFluct.title);

            // Rust invoker bridge normalization strips legacy leading dot prefix too.
            BridgeJson.setRustInvoker((op, req) ->
                "{\"ok\":true,\"data\":{\"stabilityPct\":99,\"title\":\"" + dot + " 连接非常稳定\",\"subtitle\":\"USB\"}}");
            try {
                final ConnectionDiagnostics.HealthResult rustNorm =
                    ConnectionDiagnostics.evaluateConnectionHealth(excIn);
                check("连接非常稳定".equals(rustNorm.title) && !rustNorm.title.contains(dot),
                    "rust health response must strip leading raw dot: " + rustNorm.title);
            } finally {
                BridgeJson.setRustInvoker(null);
            }
            check("连接良好".equals(ConnectionDiagnostics.stripLeadingStatusDot(dot + "连接良好")),
                "stripLeadingStatusDot handles dot without trailing space");

            // ThemeTokens StabilityLevel enum titles must also stay clean.
            for (ThemeTokens.StabilityLevel lv : ThemeTokens.StabilityLevel.values()) {
                check(!lv.title.isEmpty() && !lv.title.contains(dot),
                    "StabilityLevel title must be non-empty and dot-free: " + lv.name());
            }

            // Source contract: zero raw Unicode '●' in Android UI/diagnostics sources and native dots wired.
            final String base = "apps/android-client/app/src/main/java/dev/deskmate/client/";
            final String[] uiFiles = {
                "ConnectionDiagnostics.java",
                "SettingsSection.java",
                "DiagnosticsSection.java",
                "MainActivity.java"
            };
            for (String f : uiFiles) {
                try {
                    final String src = new String(
                        Files.readAllBytes(Paths.get(base + f)), StandardCharsets.UTF_8);
                    check(!src.contains(dot), f + " must not contain raw Unicode status dot");
                } catch (IOException ex) {
                    check(false, "failed to read " + f + ": " + ex.getMessage());
                }
            }
            try {
                final String settingsSrc = new String(
                    Files.readAllBytes(Paths.get(base + "SettingsSection.java")), StandardCharsets.UTF_8);
                check(settingsSrc.contains("TAG_DIAG_DOT")
                        && settingsSrc.contains("StudioDrawables.stabilityDotColor(")
                        && settingsSrc.contains("IMPORTANT_FOR_ACCESSIBILITY_NO"),
                    "SettingsSection renders decorative native stability dot view");
                check(!settingsSrc.contains("查看 ›"),
                    "SettingsSection replaces raw chevron glyph with vector icon");

                final String diagSrc = new String(
                    Files.readAllBytes(Paths.get(base + "DiagnosticsSection.java")), StandardCharsets.UTF_8);
                check(diagSrc.contains("heroDotView")
                        && diagSrc.contains("StudioDrawables.stabilityDotColor(")
                        && diagSrc.contains("IMPORTANT_FOR_ACCESSIBILITY_NO"),
                    "DiagnosticsSection renders decorative native stability dot view");

                final String resBase = "apps/android-client/app/src/main/res/";
                final String colorsXml = new String(
                    Files.readAllBytes(Paths.get(resBase + "values/colors.xml")), StandardCharsets.UTF_8);
                final String lightTheme = new String(
                    Files.readAllBytes(Paths.get(resBase + "values/themes.xml")), StandardCharsets.UTF_8);
                final String darkTheme = new String(
                    Files.readAllBytes(Paths.get(resBase + "values-night/themes.xml")), StandardCharsets.UTF_8);
                check(colorsXml.contains("#F4F4F6") && colorsXml.contains("#151413")
                        && colorsXml.contains("#2E7BFF") && colorsXml.contains("#3D82FF"),
                    "colors.xml declares aligned Quiet Squircle palette tokens");
                check(lightTheme.contains("@color/dm_canvas")
                        && lightTheme.contains("@color/dm_accent_primary"),
                    "light themes.xml references shared dm_* tokens");
                check(darkTheme.contains("@color/dm_canvas_dark")
                        && darkTheme.contains("@color/dm_accent_primary_dark"),
                    "dark themes.xml references shared dm_* tokens");
            } catch (IOException ex) {
                check(false, "failed to read source contract files: " + ex.getMessage());
            }
        }

        if (failures != 0) {
            System.exit(1);
        }
        System.out.println("all Android ConnectionDiagnostics tests passed");
    }
}
