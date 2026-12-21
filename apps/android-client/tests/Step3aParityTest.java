package dev.deskmate.client;

public final class Step3aParityTest {
    private static int failures = 0;

    private static void check(boolean cond, String label) {
        if (!cond) {
            System.err.println("FAIL: " + label);
            failures += 1;
        }
    }

    private static DisplayRecoveryWatchdog.Sample wdSample(
        long nowMs, boolean isLan, boolean streaming, int workMode, int fps,
        long rx, long sub, long dropWait, long unrec, long rendered, long recoveries) {
        final DisplayRecoveryWatchdog.Sample s = new DisplayRecoveryWatchdog.Sample();
        s.nowMs = nowMs;
        s.isLanTransport = isLan;
        s.isStreaming = streaming;
        s.inForegroundWithSurface = true;
        s.workMode = workMode;
        s.fps = fps;
        s.framesReceived = rx;
        s.framesSubmitted = sub;
        s.framesDroppedWaitingKeyframe = dropWait;
        s.lanUnrecoverable = unrec;
        s.framesRendered = rendered;
        s.decoderRecoveries = recoveries;
        return s;
    }

    private static DisplayAutoReconnectPolicy.Sample arSample(
        long nowMs, boolean streaming, boolean renderActive, boolean renderDead,
        long rendered, long recoveries) {
        final DisplayAutoReconnectPolicy.Sample s = new DisplayAutoReconnectPolicy.Sample();
        s.nowMs = nowMs;
        s.isStreaming = streaming;
        s.inForegroundWithSurface = true;
        s.reconnectPending = false;
        s.renderActive = renderActive;
        s.renderDead = renderDead;
        s.framesRendered = rendered;
        s.decoderRecoveries = recoveries;
        return s;
    }

    private static void testDisplayRecoveryWatchdog() {
        final DisplayRecoveryWatchdog wd = new DisplayRecoveryWatchdog();
        wd.reset(1000L);

        // Static desktop (no delta activity) never triggers render dead.
        check(!wd.evaluateRenderDead(wdSample(1000L, false, true, 1, 0, 10, 10, 0, 0, 10, 0)),
            "usb initial static sample safe");
        check(!wd.evaluateRenderDead(wdSample(8000L, false, true, 1, 0, 10, 10, 0, 0, 10, 0)),
            "usb static desktop must not trigger render dead");

        // USB single 2500ms local recovery grace suppresses render dead until grace expires.
        check(!wd.evaluateRenderDead(wdSample(8100L, false, true, 1, 0, 11, 10, 0, 0, 10, 0)),
            "usb activity starts stall timer");
        check(!wd.evaluateRenderDead(wdSample(12200L, false, true, 1, 0, 15, 10, 0, 0, 10, 1)),
            "usb decoder recovery grants 2500ms grace");
        check(wd.isInLocalRecoveryGrace(14699L), "usb grace active at +2499ms");
        check(!wd.isInLocalRecoveryGrace(14700L), "usb grace ends at +2500ms");
        check(!wd.evaluateRenderDead(wdSample(14600L, false, true, 1, 0, 16, 10, 0, 0, 10, 2)),
            "second recovery does not re-extend grace");
        check(wd.evaluateRenderDead(wdSample(14700L, false, true, 1, 0, 17, 10, 0, 0, 10, 2)),
            "usb render dead fires after grace expires");

        // LAN also gets single 2500ms local recovery grace and detects unrecoverable deltas.
        wd.reset(2000L);
        check(!wd.evaluateRenderDead(wdSample(2000L, true, true, 1, 0, 10, 10, 0, 0, 10, 0)),
            "lan baseline sample");
        check(!wd.evaluateRenderDead(wdSample(2500L, true, true, 1, 0, 10, 10, 0, 1, 10, 0)),
            "lan unrecoverable delta counts as activity");
        check(!wd.evaluateRenderDead(wdSample(6500L, true, true, 1, 0, 10, 10, 0, 5, 10, 1)),
            "lan recovery grace suppresses render dead");
        check(wd.evaluateRenderDead(wdSample(9000L, true, true, 1, 0, 10, 10, 0, 9, 10, 1)),
            "lan render dead fires after 2500ms grace expires");

        // Stale rx beyond 1500ms recent activity window resets stall timer.
        wd.reset(3000L);
        check(!wd.evaluateRenderDead(wdSample(3100L, false, true, 1, 0, 2, 1, 0, 0, 1, 0)),
            "recent rx recorded");
        check(!wd.evaluateRenderDead(wdSample(4700L, false, true, 1, 0, 2, 1, 0, 0, 1, 0)),
            "stale rx beyond 1500ms must not fire");

        // Counter rollback/reset handled safely.
        check(!wd.evaluateRenderDead(wdSample(5000L, false, true, 1, 0, 0, 0, 0, 0, 1, 0)),
            "counter rollback handled without throwing or firing");

        // Non-video mode (keyboard=2, tablet=4) never triggers render dead.
        wd.reset(6000L);
        check(!wd.evaluateRenderDead(wdSample(6100L, false, true, 2, 0, 10, 0, 0, 0, 0, 0)),
            "keyboard mode safe");
        check(!wd.evaluateRenderDead(wdSample(12000L, false, true, 4, 0, 20, 0, 0, 0, 0, 0)),
            "drawing tablet mode safe");
    }

    private static void testDisplayAutoReconnectPolicy() {
        final DisplayAutoReconnectPolicy policy = new DisplayAutoReconnectPolicy();
        check(policy.canAutoReconnect(true), "initial auto reconnect allowed");
        check(!policy.canAutoReconnect(false), "disabled auto reconnect blocked");
        check(policy.consumeAutoReconnectAttempt(true), "first auto reconnect consumed");
        check(policy.getAttempts() == 1, "attempts incremented to 1");
        check(!policy.consumeAutoReconnectAttempt(true), "second auto reconnect capped");

        // Single frame render must NOT reset attempts.
        check(!policy.observeRenderSample(arSample(1000L, true, true, false, 100, 0)),
            "healthy window started");
        check(!policy.observeRenderSample(arSample(6500L, true, true, false, 101, 0)),
            "1 frame over 5.5s must not reset attempts");
        check(policy.getAttempts() == 1, "attempts still 1 after single frame");

        // 30 frames in under 5000ms must NOT reset attempts.
        policy.resetForNewLinkOrManualReconnect();
        check(policy.consumeAutoReconnectAttempt(true), "re-consumed after manual reset");
        check(!policy.observeRenderSample(arSample(20000L, true, true, false, 200, 0)),
            "start clean healthy window");
        check(!policy.observeRenderSample(arSample(24999L, true, true, false, 230, 0)),
            "4999ms not yet enough");
        check(policy.getAttempts() == 1, "attempts still 1 at 4999ms");

        // 30 frames AND >= 5000ms resets quota cleanly.
        check(policy.observeRenderSample(arSample(25000L, true, true, false, 230, 0)),
            "30 frames and 5000ms resets quota");
        check(policy.getAttempts() == 0, "attempts reset to 0");

        // Decoder recovery increment restarts healthy window.
        check(policy.consumeAutoReconnectAttempt(true), "consume again");
        check(!policy.observeRenderSample(arSample(30000L, true, true, false, 300, 1)),
            "window starts at recovery=1");
        check(!policy.observeRenderSample(arSample(35000L, true, true, false, 340, 2)),
            "recovery increment resets healthy window");
        check(policy.getAttempts() == 1, "attempts stays 1 after recovery bump");
    }

    private static void testBackgroundKeepAlivePolicy() {
        final String[] modePages = { "display", "keyboard", "drawing_tablet", "modes" };
        for (String page : modePages) {
            final BackgroundKeepAlivePolicy.Input in = new BackgroundKeepAlivePolicy.Input();
            in.linkConnected = true;
            in.sessionStage = "streaming";
            in.page = page;
            in.workMode = "modes".equals(page) ? 3 : 1;
            in.audioActive = false;
            in.audioPlaybackEnabled = true;
            in.transport = "lan_udp";
            in.hostName = "Studio Mac";
            final BackgroundKeepAlivePolicy.Plan plan = BackgroundKeepAlivePolicy.evaluate(in);
            check(plan.active, page + " stays active when connected without audio");
            check(plan.connectedDeviceType, page + " uses connectedDevice");
            check(!plan.mediaPlaybackType, page + " omits mediaPlayback when silent");
            check(!plan.mediaSessionWanted, page + " releases MediaSession when silent");
            check(plan.foregroundServiceTypeMask() == BackgroundKeepAlivePolicy.FGS_TYPE_CONNECTED_DEVICE,
                page + " exact FGS mask is connectedDevice only");
            check(plan.text.contains("Wi-Fi") && !plan.text.contains("USB"),
                page + " Wi-Fi text must never say USB");
        }

        // Audio active + enabled adds mediaPlayback + MediaSession on USB.
        {
            final BackgroundKeepAlivePolicy.Input in = new BackgroundKeepAlivePolicy.Input();
            in.linkConnected = true;
            in.sessionStage = "streaming";
            in.page = "display";
            in.workMode = 1;
            in.audioActive = true;
            in.audioPlaybackEnabled = true;
            in.transport = "usb";
            in.hostName = "MacBook";
            final BackgroundKeepAlivePolicy.Plan plan = BackgroundKeepAlivePolicy.evaluate(in);
            check(plan.active && plan.connectedDeviceType && plan.mediaPlaybackType && plan.mediaSessionWanted,
                "usb audio adds mediaPlayback and MediaSession");
            check(plan.foregroundServiceTypeMask()
                == (BackgroundKeepAlivePolicy.FGS_TYPE_CONNECTED_DEVICE
                    | BackgroundKeepAlivePolicy.FGS_TYPE_MEDIA_PLAYBACK),
                "usb audio exact combined FGS mask");
            check(plan.text.contains("USB") && plan.title.contains("音频输出"),
                "usb audio copy truthful");
        }

        // Audio active but output disabled drops mediaPlayback immediately.
        {
            final BackgroundKeepAlivePolicy.Input in = new BackgroundKeepAlivePolicy.Input();
            in.linkConnected = true;
            in.sessionStage = "streaming";
            in.page = "keyboard";
            in.workMode = 2;
            in.audioActive = true;
            in.audioPlaybackEnabled = false;
            in.transport = "lan_tcp";
            final BackgroundKeepAlivePolicy.Plan plan = BackgroundKeepAlivePolicy.evaluate(in);
            check(plan.active && plan.connectedDeviceType && !plan.mediaPlaybackType,
                "disabled audio output drops mediaPlayback while keeping connectedDevice");
        }

        // Home, disconnected, stopped, or user-cancelled stops keep-alive.
        {
            final BackgroundKeepAlivePolicy.Input home = new BackgroundKeepAlivePolicy.Input();
            home.linkConnected = true;
            home.sessionStage = "streaming";
            home.page = "home";
            home.workMode = 1;
            check(!BackgroundKeepAlivePolicy.evaluate(home).active, "home stops keep-alive");

            final BackgroundKeepAlivePolicy.Input disc = new BackgroundKeepAlivePolicy.Input();
            disc.linkConnected = false;
            disc.sessionStage = "disconnected";
            disc.page = "display";
            check(!BackgroundKeepAlivePolicy.evaluate(disc).active, "disconnected stops keep-alive");

            final BackgroundKeepAlivePolicy.Input stopped = new BackgroundKeepAlivePolicy.Input();
            stopped.linkConnected = true;
            stopped.sessionStage = "stopped";
            stopped.page = "display";
            check(!BackgroundKeepAlivePolicy.evaluate(stopped).active, "stopped stops keep-alive");

            final BackgroundKeepAlivePolicy.Input cancelled = new BackgroundKeepAlivePolicy.Input();
            cancelled.linkConnected = true;
            cancelled.sessionStage = "streaming";
            cancelled.page = "display";
            cancelled.suppressedByUserCancel = true;
            check(!BackgroundKeepAlivePolicy.evaluate(cancelled).active, "user cancel stops keep-alive");
        }
    }

    private static void testConnectionHealthJitterRules() {
        // Static desktop (fps < 15) must NOT falsely report jitter.
        {
            final ConnectionDiagnostics.HealthInput in = new ConnectionDiagnostics.HealthInput();
            in.connected = true;
            in.frameReady = true;
            in.fps = 5;
            in.targetRefreshHz = 60.0;
            in.decoderOutMaxGapMs = 120.0;
            in.decoderOutJitter3x = 4;
            final ConnectionDiagnostics.HealthResult r =
                ConnectionDiagnostics.evaluateConnectionHealth(in);
            check(!r.hasSevereJitter && !r.hasModerateJitter && !r.isUnstable,
                "static desktop fps < 15 must not trigger jitter warning");
            check(r.stabilityPct == 100, "static desktop stability stays 100");
        }

        // Single idle wake spike (>=500ms, loss < 0.5, maxJitter3x <= 1) must NOT trigger jitter.
        {
            final ConnectionDiagnostics.HealthInput in = new ConnectionDiagnostics.HealthInput();
            in.connected = true;
            in.frameReady = true;
            in.fps = 60;
            in.lossPct = 0.1;
            in.targetRefreshHz = 60.0;
            in.decoderOutMaxGapMs = 650.0;
            in.decoderOutJitter3x = 1;
            in.decoderPushJitter3x = 0;
            final ConnectionDiagnostics.HealthResult r =
                ConnectionDiagnostics.evaluateConnectionHealth(in);
            check(!r.hasSevereJitter && !r.hasModerateJitter && !r.isUnstable,
                "single idle wake spike must not trigger jitter warning");
        }

        // Repeated 3x jitter on active stream flags severe jitter.
        {
            final ConnectionDiagnostics.HealthInput in = new ConnectionDiagnostics.HealthInput();
            in.connected = true;
            in.frameReady = true;
            in.fps = 60;
            in.lossPct = 0.0;
            in.targetRefreshHz = 60.0;
            in.decoderOutMaxGapMs = 65.0;
            in.decoderOutJitter3x = 3;
            final ConnectionDiagnostics.HealthResult r =
                ConnectionDiagnostics.evaluateConnectionHealth(in);
            check(r.hasSevereJitter && r.isUnstable,
                "active stream 3x jitter flags severe instability");
            check(r.stabilityPct < 90, "severe jitter penalizes stabilityPct");
        }

        // Moderate jitter (2.2x..3.0x) reports moderate without marking unstable.
        {
            final ConnectionDiagnostics.HealthInput in = new ConnectionDiagnostics.HealthInput();
            in.connected = true;
            in.frameReady = true;
            in.fps = 60;
            in.rttMs = 8.0;
            in.targetRefreshHz = 60.0;
            in.decoderOutMaxGapMs = 40.0;
            final ConnectionDiagnostics.HealthResult r =
                ConnectionDiagnostics.evaluateConnectionHealth(in);
            check(!r.hasSevereJitter && r.hasModerateJitter && !r.isUnstable,
                "moderate jitter stays good without severe warning");
            check(r.stabilityPct == 91, "moderate jitter caps stability at 91");
        }
    }

    public static void main(String[] args) {
        testDisplayRecoveryWatchdog();
        testDisplayAutoReconnectPolicy();
        testBackgroundKeepAlivePolicy();
        testConnectionHealthJitterRules();
        if (failures != 0) {
            System.exit(1);
        }
        System.out.println("all Android Step 3A parity tests passed");
    }
}
