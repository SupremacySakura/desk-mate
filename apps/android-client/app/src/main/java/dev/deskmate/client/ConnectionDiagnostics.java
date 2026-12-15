package dev.deskmate.client;

import java.util.Locale;

/**
 * Pure Java connection fault attribution and structured diagnostic summary
 * builder aligned across DeskMate host & mobile clients. Keep zero Android SDK
 * imports so it compiles and tests on host JDK 17.
 */
final class ConnectionDiagnostics {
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
        sb.append("Error: ").append(s.engineError.isEmpty() ? "none" : s.engineError);
        return sb.toString();
    }
}
