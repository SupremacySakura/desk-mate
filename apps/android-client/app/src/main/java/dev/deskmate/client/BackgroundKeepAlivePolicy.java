package dev.deskmate.client;

import java.util.Locale;

/**
 * Pure Java background keep-alive policy aligned 1:1 with HarmonyOS
 * {@code evaluateBackgroundKeepAlive} in {@code BackgroundAudioKeeper.ets}.
 * Zero Android SDK imports so it compiles and runs on host JDK 17.
 */
final class BackgroundKeepAlivePolicy {
    // Matches Android ServiceInfo constants without importing Android SDK.
    static final int FGS_TYPE_MEDIA_PLAYBACK = 0x00000002;
    static final int FGS_TYPE_CONNECTED_DEVICE = 0x00000010;

    static final class Input {
        boolean linkConnected;
        String sessionStage = "";
        String page = "home";
        int workMode;
        boolean audioActive;
        boolean audioPlaybackEnabled;
        String transport = "none";
        String hostName = "";
        boolean suppressedByUserCancel;
    }

    static final class Plan {
        final boolean active;
        final boolean connectedDeviceType;
        final boolean mediaPlaybackType;
        final boolean mediaSessionWanted;
        final String channelLabel;
        final String title;
        final String text;

        Plan(boolean active, boolean connectedDeviceType,
             boolean mediaPlaybackType, boolean mediaSessionWanted,
             String channelLabel, String title, String text) {
            this.active = active;
            this.connectedDeviceType = connectedDeviceType;
            this.mediaPlaybackType = mediaPlaybackType;
            this.mediaSessionWanted = mediaSessionWanted;
            this.channelLabel = channelLabel;
            this.title = title;
            this.text = text;
        }

        int foregroundServiceTypeMask() {
            if (!active) {
                return 0;
            }
            int mask = 0;
            if (connectedDeviceType) {
                mask |= FGS_TYPE_CONNECTED_DEVICE;
            }
            if (mediaPlaybackType) {
                mask |= FGS_TYPE_MEDIA_PLAYBACK;
            }
            return mask;
        }
    }

    private BackgroundKeepAlivePolicy() {}

    static String resolveChannelLabel(String transport) {
        if (transport == null) {
            return "USB";
        }
        final String lower = transport.trim().toLowerCase(Locale.ROOT);
        if (lower.startsWith("lan") || lower.contains("wifi")) {
            return "Wi-Fi";
        }
        return "USB";
    }

    static Plan evaluate(Input input) {
        if (input == null || input.suppressedByUserCancel || !input.linkConnected) {
            return inactive();
        }
        final String stage = input.sessionStage != null ? input.sessionStage : "";
        final boolean stageActive =
            "streaming".equals(stage)
                || "reconfiguring".equals(stage)
                || "awaiting_first_idr".equals(stage);
        if (!stageActive) {
            return inactive();
        }
        final String page = input.page != null ? input.page : "";
        final boolean inWorkModePage =
            "display".equals(page)
                || "keyboard".equals(page)
                || "drawing_tablet".equals(page)
                || ("modes".equals(page) && input.workMode >= 1 && input.workMode <= 4);
        if (!inWorkModePage) {
            return inactive();
        }
        final boolean mediaWanted = input.audioActive && input.audioPlaybackEnabled;
        final String channelLabel = resolveChannelLabel(input.transport);
        final String cleanHost = input.hostName != null ? input.hostName.trim() : "";
        final String hostPrefix = cleanHost.isEmpty() ? "桌伴副屏" : cleanHost;
        final String title = mediaWanted
            ? (hostPrefix + " · 音频输出")
            : (hostPrefix + " · 后台连接中");
        final String text = mediaWanted
            ? ("正在通过 " + channelLabel + " 播放电脑音频")
            : ("正在通过 " + channelLabel + " 维持副屏连接");
        return new Plan(true, true, mediaWanted, mediaWanted, channelLabel, title, text);
    }

    private static Plan inactive() {
        return new Plan(false, false, false, false, "", "", "");
    }
}
