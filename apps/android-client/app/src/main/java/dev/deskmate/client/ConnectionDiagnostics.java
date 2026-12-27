package dev.deskmate.client;

import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;

/**
 * Pure Java connection fault attribution and structured diagnostic summary
 * builder aligned across DeskMate host & mobile clients. Keep zero Android SDK
 * imports so it compiles and tests on host JDK 17.
 */
final class ConnectionDiagnostics {
    @FunctionalInterface
    interface RustJsonInvoker {
        String invoke(String op, String reqJson);
    }

    private static volatile RustJsonInvoker rustJsonInvoker;

    static void setRustJsonInvoker(RustJsonInvoker invoker) {
        rustJsonInvoker = invoker;
    }
    enum FaultKind {
        NONE("none"),
        DEVICE_AUTH_PENDING("device_auth_pending"),
        CABLE_OR_HOST_UNREADY("cable_or_host_unready"),
        PORT_OCCUPIED_OR_BUSY("port_occupied_or_busy"),
        WINDOWS_WINUSB("windows_winusb"),
        SUSPECTED_NON_AOA("suspected_non_aoa"),
        HOST_SLEEP_RECOVERY("host_sleep_recovery");

        final String id;

        FaultKind(String id) {
            this.id = id;
        }
    }

    static final class Signals {
        String linkState = "searching";
        String linkMessage = "";
        boolean frameReady;
        boolean disconnected;
        boolean peerDisconnected;
        boolean userDisconnected;
        String sessionStage = "";
        String engineFailure = "";
        String engineError = "";
        long authorizingElapsedMs;
        long waitingElapsedMs;
        boolean isPhone;
        String hostLabel = "尚未连接";
        String activeTransport = "";
        boolean lanIsUsbIp;
        boolean clientSupportsHevc444;
        String activeCodec = "";
        String activeResolution = "";
        int fps;
        double bitrateMbps;
        double linkRttMs = -1.0;
        double decodeAvgMs = -1.0;
        String appVersionName = "";
        String deviceModel = "Android";
        String defaultConnectMode = DefaultConnectModePolicy.MODE_STAY_HOME;
        String lastWorkMode = "";
        double measuredBitrateKbps;
        long targetBitrateKbps;
        double clientReceiveWindowFps;
        double clientSubmitWindowFps;
        double clientRenderWindowFps;
        long keyframeCount;
        long keyframeWindow;
        long mftCongestion;
        long mftCongestionWindow;
        long idrReject;
        long idrRejectWindow;
        long unrecoverable;
        long unrecoverableWindow;
        long udpBytesReceived;
        long udpDataBytesReceived;
        long udpFecBytesReceived;
        long udpBytesWindow;
        long udpDataBytesWindow;
        long udpFecBytesWindow;
        long tcpBytesReceived;
        long tcpBytesSent;
        long tcpBytesWindow;
        long tcpFallbackFrames;
        long tcpVideoFrames;
        long recoveryRequests;
        long recoveryPeerRequests;
        long recoveryCongestionRequests;
        long recoveryClientRequests;
        long recoveryCompleted;
        long recoverySuperseded;
        long recoveryPending;
        long recoveryLastWaitNs;
        long recoveryMaxWaitNs;
        String recoveryLastSource = "none";
        boolean lastDisconnectValid;
        String lastDisconnectReason = "";
        long lastDisconnectGeneration;
        long lastDisconnectLinkId;
        long lastDisconnectAtUnixMs;
        long reconnectAttempts;
        long reconnectCompleted;
        long reconnectLastDurationMs;
        long reconnectMaxDurationMs;
        String reconnectLastSource = "";
        long decoderPushJitter3x;
        long decoderOutJitter3x;
        long decoderWinPushJitter3x;
        long decoderWinOutJitter3x;
    }

    static final class HealthInput {
        boolean connected;
        boolean frameReady;
        String channelLabel = "USB";
        double rttMs = -1.0;
        double lossPct;
        int fps;
        double targetRefreshHz = 60.0;
        double decoderOutMaxGapMs;
        double decoderPushMaxGapMs;
        long decoderOutJitter3x;
        long decoderPushJitter3x;
        boolean waitingForKeyframe;
        boolean recovering;
    }

    static final class HealthResult {
        final int stabilityPct;
        final String title;
        final String subtitle;
        final boolean isUnstable;
        final boolean hasSevereJitter;
        final boolean hasModerateJitter;
        final double worstGapMs;

        HealthResult(int stabilityPct, String title, String subtitle,
                     boolean isUnstable, boolean hasSevereJitter,
                     boolean hasModerateJitter, double worstGapMs) {
            this.stabilityPct = stabilityPct;
            this.title = title;
            this.subtitle = subtitle;
            this.isUnstable = isUnstable;
            this.hasSevereJitter = hasSevereJitter;
            this.hasModerateJitter = hasModerateJitter;
            this.worstGapMs = worstGapMs;
        }
    }

    static HealthResult evaluateConnectionHealth(HealthInput input) {
        final RustJsonInvoker invoker = rustJsonInvoker;
        if (invoker != null && input != null) {
            final String resp = invoker.invoke(
                "connection_diagnostics.evaluate_health",
                buildHealthInputJson(input));
            final HealthResult rustResult = parseHealthResultJson(resp);
            if (rustResult != null) {
                return rustResult;
            }
        }
        if (input == null || !input.connected) {
            return new HealthResult(
                -1,
                "● 等待连接",
                "请使用 USB 数据线直连，或在首页通过局域网配对电脑",
                false, false, false, 0.0);
        }

        final double rawHz = input.targetRefreshHz > 0.0 ? input.targetRefreshHz : 60.0;
        final double effectiveHz = Math.max(24.0, Math.min(240.0,
            rawHz >= 1000.0 ? rawHz / 100.0 : rawHz));
        final double idealIntervalMs = 1000.0 / effectiveHz;
        final double outMax = Math.max(0.0, input.decoderOutMaxGapMs);
        final double pushMax = Math.max(0.0, input.decoderPushMaxGapMs);
        final double worstGapMs = Math.max(outMax, pushMax);
        final long outJitter3x = Math.max(0L, input.decoderOutJitter3x);
        final long pushJitter3x = Math.max(0L, input.decoderPushJitter3x);
        final long maxJitter3x = Math.max(outJitter3x, pushJitter3x);
        final double loss = Math.max(0.0, input.lossPct);
        final boolean activeDynamicStream = input.frameReady && input.fps >= 15;
        final boolean singleIdleWakeSpike =
            worstGapMs >= 500.0 && loss < 0.5 && maxJitter3x <= 1L;
        final boolean severeJitter =
            activeDynamicStream
                && worstGapMs >= Math.max(35.0, idealIntervalMs * 3.0)
                && !singleIdleWakeSpike;
        final boolean moderateJitter =
            activeDynamicStream
                && !severeJitter
                && !singleIdleWakeSpike
                && worstGapMs >= Math.max(26.0, idealIntervalMs * 2.2);

        int stabilityPct = Math.max(0, Math.min(100, (int) Math.round(100.0 - loss)));
        if (input.recovering || input.waitingForKeyframe) {
            stabilityPct = Math.min(stabilityPct, 70);
        } else if (severeJitter) {
            final int excessPenalty = Math.min(25,
                (int) Math.round((worstGapMs / idealIntervalMs - 2.0) * 5.0));
            stabilityPct = Math.min(stabilityPct, Math.max(40, 85 - excessPenalty));
        } else if (moderateJitter) {
            stabilityPct = Math.min(stabilityPct, 91);
        }

        final String ch = (input.channelLabel != null && !input.channelLabel.isEmpty())
            ? input.channelLabel : "USB";
        if (input.waitingForKeyframe || input.recovering) {
            return new HealthResult(
                stabilityPct,
                "● 存在波动",
                input.waitingForKeyframe
                    ? (ch + " · 正在等待关键帧恢复画面")
                    : (ch + " · 正在恢复画面连接"),
                true, severeJitter, moderateJitter, worstGapMs);
        }

        if (severeJitter) {
            return new HealthResult(
                stabilityPct,
                "● 存在波动",
                String.format(Locale.US, "%s · 帧间隔波动较大（峰值 %.1f ms）", ch, worstGapMs),
                true, true, false, worstGapMs);
        }

        if (input.frameReady && !moderateJitter
                && (input.rttMs < 0.0 || input.rttMs <= 15.0)
                && stabilityPct >= 98) {
            return new HealthResult(
                stabilityPct,
                "● 连接非常稳定",
                input.fps > 0
                    ? (ch + " · " + input.fps + " FPS 流畅运行")
                    : (ch + " · 正在同步画面参数"),
                false, false, false, worstGapMs);
        }

        if (input.frameReady
                && (input.rttMs < 0.0 || input.rttMs <= 35.0)
                && stabilityPct >= 91) {
            final String subtitle;
            if (moderateJitter) {
                subtitle = String.format(Locale.US,
                    "%s · %s帧间隔偶有波动（峰值 %.1f ms）",
                    ch,
                    input.fps > 0 ? (input.fps + " FPS · ") : "",
                    worstGapMs);
            } else {
                subtitle = input.fps > 0
                    ? (ch + " · " + input.fps + " FPS 稳定运行")
                    : (ch + " · 正在同步画面参数");
            }
            return new HealthResult(
                stabilityPct,
                "● 连接良好",
                subtitle,
                false, false, moderateJitter, worstGapMs);
        }

        return new HealthResult(
            stabilityPct,
            "● 存在波动",
            input.frameReady && input.fps > 0
                ? (ch + " · " + input.fps + " FPS · 链路存在波动")
                : (ch + " · 正在同步画面参数"),
            true, false, moderateJitter, worstGapMs);
    }

    static final class Attribution {
        final FaultKind kind;
        final boolean isWarning;
        final String badgeText;
        final String title;
        final String detail;

        Attribution(FaultKind kind, boolean isWarning, String badgeText,
                    String title, String detail) {
            this.kind = kind;
            this.isWarning = isWarning;
            this.badgeText = badgeText;
            this.title = title;
            this.detail = detail;
        }
    }

    private ConnectionDiagnostics() {}

    static Attribution classify(Signals s) {
        if (s == null) {
            return new Attribution(FaultKind.NONE, false, "", "", "");
        }
        if (s.frameReady || "streaming".equals(s.sessionStage)) {
            return new Attribution(FaultKind.NONE, false, "", "", "");
        }

        final String msgLower = s.linkMessage == null
            ? "" : s.linkMessage.toLowerCase(Locale.ROOT);
        final String failLower = s.engineFailure == null
            ? "" : s.engineFailure.toLowerCase(Locale.ROOT);
        final String errLower = s.engineError == null
            ? "" : s.engineError.toLowerCase(Locale.ROOT);
        final String stateLower = s.linkState == null
            ? "searching" : s.linkState.toLowerCase(Locale.ROOT);

        if (s.disconnected && ("system_sleep".equals(failLower)
                || msgLower.contains("system_sleep")
                || errLower.contains("system_sleep"))) {
            return new Attribution(
                FaultKind.HOST_SLEEP_RECOVERY,
                false,
                "主机休眠",
                "电脑已进入休眠或锁屏",
                "电脑唤醒后将自动重连并恢复画面，无需拔插 USB 数据线。");
        }

        if ("error".equals(stateLower)) {
            if (msgLower.contains("permission") || msgLower.contains("授权")) {
                return new Attribution(
                    FaultKind.DEVICE_AUTH_PENDING,
                    true,
                    "待授权",
                    "需要 USB 配件授权",
                    "请点按「重试连接」，并在系统提示弹窗中勾选允许访问 USB 配件。");
            }
            if (msgLower.contains("busy") || msgLower.contains("claim")
                    || msgLower.contains("occupied")) {
                return new Attribution(
                    FaultKind.PORT_OCCUPIED_OR_BUSY,
                    true,
                    "端口占用",
                    "USB 配件接口暂时被占用",
                    "请检查电脑端是否有 adb、hdc 或手机助手占用 USB 通道，关闭冲突进程后重试；Windows 端请确认已绑定 WinUSB。");
            }
            return new Attribution(
                FaultKind.CABLE_OR_HOST_UNREADY,
                true,
                "连接异常",
                "暂未建立 USB 扩展连接",
                "请确认电脑端已启动「桌伴副屏」（Windows 若提示缺驱动请一键绑定 WinUSB），并使用支持数据传输的 USB 数据线重试。");
        }

        if ("authorizing".equals(stateLower)) {
            if (s.authorizingElapsedMs >= 8000L) {
                final long sec = s.authorizingElapsedMs / 1000L;
                return new Attribution(
                    FaultKind.DEVICE_AUTH_PENDING,
                    true,
                    "待授权",
                    "请在系统弹窗中点击「允许访问」",
                    "已等待 USB 配件权限确认 " + sec
                        + " 秒；请确认解锁设备并在系统授权框中点击「允许」。");
            }
            return new Attribution(
                FaultKind.DEVICE_AUTH_PENDING,
                false,
                "待授权",
                "正在等待 USB 配件授权",
                "请在系统提示弹窗中点击允许，建立高速 USB 配件通信通道。");
        }

        if (s.disconnected) {
            if (s.userDisconnected) {
                return new Attribution(
                    FaultKind.NONE,
                    false,
                    "已断开",
                    "连接已断开",
                    "已手动断开 USB 会话。无需拔插数据线，点击「重新连接」即可恢复。");
            }
            if (s.peerDisconnected) {
                return new Attribution(
                    FaultKind.NONE,
                    false,
                    "已断开",
                    "连接已断开",
                    "电脑端已主动断开连接。无需拔插数据线，点击「重新连接」即可直接恢复。");
            }
            if ("hello_timeout".equals(failLower) || errLower.contains("hello")) {
                return new Attribution(
                    FaultKind.DEVICE_AUTH_PENDING,
                    true,
                    "握手超时",
                    "桌面端握手响应超时",
                    "USB 配件已连接但尚未收到电脑端响应。请确认电脑端「桌伴副屏」处于监听状态；Windows 若持续卡住，请排查 adb/hdc 占用或绑定 WinUSB。");
            }
            return new Attribution(
                FaultKind.CABLE_OR_HOST_UNREADY,
                true,
                "连接中断",
                "有线投屏会话已中断",
                "与电脑端的 USB 会话意外中断（如电脑休眠、拔线或进程占用）。请检查线缆或点击「重新连接」恢复。");
        }

        if ("searching".equals(stateLower) && s.waitingElapsedMs >= 6000L) {
            final long sec = s.waitingElapsedMs / 1000L;
            return new Attribution(
                FaultKind.CABLE_OR_HOST_UNREADY,
                false,
                "待就绪",
                "暂未检测到电脑端数据通道",
                "已等待 " + sec
                    + " 秒仍未收到桌面端握手。请确认：① 电脑端「桌伴副屏」已启动；② 使用非仅充电的 USB 数据线；③ 未被 adb / hdc / 手机助手独占接口（Windows 需绑定 WinUSB）。");
        }

        return new Attribution(FaultKind.NONE, false, "", "", "");
    }

    static String buildDiagnosticSummary(Signals s, Attribution a) {
        final String appVer = (s.appVersionName != null && !s.appVersionName.isEmpty())
            ? ("v" + s.appVersionName) : "unknown";
        final String model = (s.deviceModel != null && !s.deviceModel.isEmpty())
            ? s.deviceModel : "Android";
        final String codec = (s.activeCodec != null && !s.activeCodec.isEmpty())
            ? s.activeCodec : "none";
        final String res = (s.activeResolution != null && !s.activeResolution.isEmpty())
            ? s.activeResolution : "none";
        final String rtt = s.linkRttMs >= 0.0
            ? String.format(Locale.US, "%.1fms", s.linkRttMs) : "--";
        final String dec = s.decodeAvgMs >= 0.0
            ? String.format(Locale.US, "%.2fms", s.decodeAvgMs) : "--";
        final StringBuilder sb = new StringBuilder();
        sb.append("[DeskMate Android Client Diagnostics]\n");
        sb.append("App: DeskMate ").append(appVer).append(" (").append(model).append(")\n");
        sb.append("FaultKind: ").append(a.kind.id);
        if (!a.title.isEmpty()) {
            sb.append(" · ").append(a.title);
        }
        sb.append("\n");
        sb.append("LinkState: ").append(s.linkState).append(" (").append(s.linkMessage).append(")\n");
        sb.append("SessionStage: ").append(s.sessionStage.isEmpty() ? "none" : s.sessionStage)
          .append(", FrameReady: ").append(s.frameReady).append("\n");
        sb.append("Host: ").append(s.hostLabel).append("\n");
        if (s.activeTransport != null && !s.activeTransport.isEmpty()) {
            sb.append("Transport: ").append(LanClientPolicy.formatTransportLabel(s.activeTransport))
              .append(" (").append(s.activeTransport);
            if (s.lanIsUsbIp) {
                sb.append(", usbIp=true");
            }
            sb.append(")\n");
        }
        sb.append("Capabilities: hevc444=")
          .append(s.clientSupportsHevc444 ? "supported" : "unsupported").append("\n");
        sb.append("Stream: codec=").append(codec).append(", res=").append(res)
          .append(", fps=").append(s.fps)
          .append(", bitrate=").append(String.format(Locale.US, "%.1f", s.bitrateMbps)).append("Mbps\n");
        sb.append("Latency: usbRtt=").append(rtt).append(", decode=").append(dec).append("\n");
        sb.append("AuthorizingElapsedMs: ").append(s.authorizingElapsedMs)
          .append(", WaitingElapsedMs: ").append(s.waitingElapsedMs).append("\n");
        sb.append("DefaultConnectMode: ")
          .append(DefaultConnectModePolicy.diagnosticPreferenceLabel(s.defaultConnectMode))
          .append(", LastWorkMode: ")
          .append(DefaultConnectModePolicy.diagnosticLastWorkModeLabel(s.lastWorkMode))
          .append("\n");
        sb.append("Failure: ").append(s.engineFailure.isEmpty() ? "none" : s.engineFailure).append("\n");
        sb.append("Error: ").append(s.engineError.isEmpty() ? "none" : s.engineError).append("\n");
        sb.append("Bitrate: measured=")
          .append(String.format(Locale.US, "%.1f", s.measuredBitrateKbps))
          .append("kbps, targetCap=").append(s.targetBitrateKbps)
          .append("kbps (client_max_cap; host ABR target unavailable)\n");
        sb.append("Stages: receive=")
          .append(String.format(Locale.US, "%.1f", s.clientReceiveWindowFps))
          .append("fps, submit=")
          .append(String.format(Locale.US, "%.1f", s.clientSubmitWindowFps))
          .append("fps, render=")
          .append(String.format(Locale.US, "%.1f", s.clientRenderWindowFps))
          .append("fps\n");
        sb.append("TransportBytes: udp=").append(s.udpBytesReceived)
          .append(" (data=").append(s.udpDataBytesReceived)
          .append(", fec=").append(s.udpFecBytesReceived)
          .append("), tcpRx=").append(s.tcpBytesReceived)
          .append(", tcpTx=").append(s.tcpBytesSent)
          .append(", tcpFallback=").append(s.tcpFallbackFrames)
          .append(", tcpVideo=").append(s.tcpVideoFrames)
          .append("\n");
        sb.append("Counters: kf=").append(s.keyframeCount)
          .append("(win=").append(s.keyframeWindow).append(")")
          .append(", mftCong=").append(s.mftCongestion)
          .append("(win=").append(s.mftCongestionWindow)
          .append(", n/a on Android)")
          .append(", idrReject=").append(s.idrReject)
          .append("(win=").append(s.idrRejectWindow).append(")")
          .append(", unrec=").append(s.unrecoverable)
          .append("(win=").append(s.unrecoverableWindow).append(")\n");
        sb.append("Recovery: requests=").append(s.recoveryRequests)
          .append(" peer=").append(s.recoveryPeerRequests)
          .append(" congestion=").append(s.recoveryCongestionRequests)
          .append(" client=").append(s.recoveryClientRequests)
          .append(" completed=").append(s.recoveryCompleted)
          .append(" superseded=").append(s.recoverySuperseded)
          .append(" pending=").append(s.recoveryPending)
          .append(" lastWaitNs=").append(s.recoveryLastWaitNs)
          .append(" maxWaitNs=").append(s.recoveryMaxWaitNs)
          .append(" lastSource=").append(s.recoveryLastSource).append("\n");
        sb.append("Disconnect: valid=").append(s.lastDisconnectValid)
          .append(" reason=").append(s.lastDisconnectReason.isEmpty() ? "none" : s.lastDisconnectReason)
          .append(" generation=").append(s.lastDisconnectGeneration)
          .append(" linkId=").append(s.lastDisconnectLinkId)
          .append(" atUnixMs=").append(s.lastDisconnectAtUnixMs).append("\n");
        sb.append("Reconnect: attempts=").append(s.reconnectAttempts)
          .append(" completed=").append(s.reconnectCompleted)
          .append(" lastMs=").append(s.reconnectLastDurationMs)
          .append(" maxMs=").append(s.reconnectMaxDurationMs)
          .append(" lastSource=").append(s.reconnectLastSource.isEmpty() ? "none" : s.reconnectLastSource)
          .append("\n");
        sb.append("Jitter3x: out=").append(s.decoderOutJitter3x)
          .append("(win=").append(s.decoderWinOutJitter3x).append(")")
          .append(" push=").append(s.decoderPushJitter3x)
          .append("(win=").append(s.decoderWinPushJitter3x).append(")");
        return sb.toString();
    }

    private static String buildHealthInputJson(HealthInput input) {
        final StringBuilder sb = new StringBuilder(256);
        sb.append("{\"connected\":").append(input.connected ? "true" : "false")
          .append(",\"frameReady\":").append(input.frameReady ? "true" : "false")
          .append(",\"channelLabel\":");
        appendJsonString(sb, input.channelLabel != null ? input.channelLabel : "USB");
        sb.append(",\"rttMs\":").append(finiteOrZero(input.rttMs))
          .append(",\"lossPct\":").append(finiteOrZero(input.lossPct))
          .append(",\"fps\":").append(input.fps)
          .append(",\"targetRefreshHz\":").append(finiteOrZero(input.targetRefreshHz))
          .append(",\"decoderOutMaxGapMs\":").append(finiteOrZero(input.decoderOutMaxGapMs))
          .append(",\"decoderPushMaxGapMs\":").append(finiteOrZero(input.decoderPushMaxGapMs))
          .append(",\"decoderOutJitter3x\":").append(input.decoderOutJitter3x)
          .append(",\"decoderPushJitter3x\":").append(input.decoderPushJitter3x)
          .append(",\"waitingForKeyframe\":").append(input.waitingForKeyframe ? "true" : "false")
          .append(",\"recovering\":").append(input.recovering ? "true" : "false")
          .append('}');
        return sb.toString();
    }

    private static double finiteOrZero(double value) {
        return Double.isFinite(value) ? value : 0.0;
    }

    private static void appendJsonString(StringBuilder sb, String value) {
        sb.append('"');
        for (int i = 0; i < value.length(); i++) {
            final char c = value.charAt(i);
            switch (c) {
                case '"': sb.append("\\\""); break;
                case '\\': sb.append("\\\\"); break;
                case '\b': sb.append("\\b"); break;
                case '\f': sb.append("\\f"); break;
                case '\n': sb.append("\\n"); break;
                case '\r': sb.append("\\r"); break;
                case '\t': sb.append("\\t"); break;
                default:
                    if (c < 0x20) {
                        sb.append(String.format(Locale.US, "\\u%04x", (int) c));
                    } else {
                        sb.append(c);
                    }
                    break;
            }
        }
        sb.append('"');
    }

    private static HealthResult parseHealthResultJson(String resp) {
        if (resp == null || resp.isEmpty()) {
            return null;
        }
        try {
            final Object rootObj = new FlatJsonParser(resp).parse();
            if (!(rootObj instanceof Map<?, ?> root) || !Boolean.TRUE.equals(root.get("ok"))) {
                return null;
            }
            final Object dataObj = root.get("data");
            if (!(dataObj instanceof Map<?, ?> data)) {
                return null;
            }
            final Object stabilityObj = data.get("stabilityPct");
            final Object titleObj = data.get("title");
            final Object subtitleObj = data.get("subtitle");
            if (!(stabilityObj instanceof Number stabilityNum)
                    || !(titleObj instanceof String title)
                    || !(subtitleObj instanceof String subtitle)) {
                return null;
            }
            final boolean isUnstable = Boolean.TRUE.equals(data.get("isUnstable"));
            final boolean hasSevere = Boolean.TRUE.equals(data.get("hasSevereJitter"));
            final boolean hasModerate = Boolean.TRUE.equals(data.get("hasModerateJitter"));
            final Object worstObj = data.get("worstGapMs");
            final double worstGapMs = worstObj instanceof Number n ? n.doubleValue() : 0.0;
            return new HealthResult(
                stabilityNum.intValue(), title, subtitle,
                isUnstable, hasSevere, hasModerate, worstGapMs);
        } catch (RuntimeException ignored) {
            return null;
        }
    }

    private static final class FlatJsonParser {
        private final String s;
        private int pos;

        FlatJsonParser(String s) {
            this.s = s;
        }

        Object parse() {
            skipWs();
            final Object v = parseValue();
            skipWs();
            if (pos != s.length()) {
                throw new IllegalArgumentException("trailing data at " + pos);
            }
            return v;
        }

        private Object parseValue() {
            skipWs();
            if (pos >= s.length()) {
                throw new IllegalArgumentException("unexpected EOF");
            }
            final char c = s.charAt(pos);
            if (c == '{') return parseObject();
            if (c == '"') return parseString();
            if (c == 't' && s.startsWith("true", pos)) { pos += 4; return Boolean.TRUE; }
            if (c == 'f' && s.startsWith("false", pos)) { pos += 5; return Boolean.FALSE; }
            if (c == 'n' && s.startsWith("null", pos)) { pos += 4; return null; }
            if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
            throw new IllegalArgumentException("unexpected char at " + pos);
        }

        private Map<String, Object> parseObject() {
            expect('{');
            final Map<String, Object> map = new LinkedHashMap<>();
            skipWs();
            if (peek('}')) { pos++; return map; }
            while (true) {
                skipWs();
                final String key = parseString();
                skipWs();
                expect(':');
                final Object val = parseValue();
                map.put(key, val);
                skipWs();
                if (peek('}')) { pos++; return map; }
                expect(',');
            }
        }

        private String parseString() {
            expect('"');
            final StringBuilder sb = new StringBuilder();
            while (pos < s.length()) {
                final char c = s.charAt(pos++);
                if (c == '"') return sb.toString();
                if (c == '\\') {
                    if (pos >= s.length()) throw new IllegalArgumentException("unterminated escape");
                    final char e = s.charAt(pos++);
                    switch (e) {
                        case '"': sb.append('"'); break;
                        case '\\': sb.append('\\'); break;
                        case '/': sb.append('/'); break;
                        case 'b': sb.append('\b'); break;
                        case 'f': sb.append('\f'); break;
                        case 'n': sb.append('\n'); break;
                        case 'r': sb.append('\r'); break;
                        case 't': sb.append('\t'); break;
                        case 'u':
                            if (pos + 4 > s.length()) throw new IllegalArgumentException("bad unicode escape");
                            sb.append((char) Integer.parseInt(s.substring(pos, pos + 4), 16));
                            pos += 4;
                            break;
                        default:
                            throw new IllegalArgumentException("unknown escape");
                    }
                } else {
                    sb.append(c);
                }
            }
            throw new IllegalArgumentException("unterminated string");
        }

        private Number parseNumber() {
            final int start = pos;
            if (peek('-')) pos++;
            while (pos < s.length() && Character.isDigit(s.charAt(pos))) pos++;
            boolean isFloat = false;
            if (peek('.')) {
                isFloat = true;
                pos++;
                while (pos < s.length() && Character.isDigit(s.charAt(pos))) pos++;
            }
            if (peek('e') || peek('E')) {
                isFloat = true;
                pos++;
                if (peek('+') || peek('-')) pos++;
                while (pos < s.length() && Character.isDigit(s.charAt(pos))) pos++;
            }
            final String raw = s.substring(start, pos);
            return isFloat ? (Number) Double.parseDouble(raw) : (Number) Long.parseLong(raw);
        }

        private void skipWs() {
            while (pos < s.length()) {
                final char c = s.charAt(pos);
                if (c == ' ' || c == '\t' || c == '\n' || c == '\r') pos++;
                else break;
            }
        }

        private boolean peek(char c) {
            return pos < s.length() && s.charAt(pos) == c;
        }

        private void expect(char c) {
            if (!peek(c)) {
                throw new IllegalArgumentException("expected '" + c + "' at " + pos);
            }
            pos++;
        }
    }
}
