package dev.deskmate.client;

import android.content.Context;
import android.os.Build;

/**
 * Coordinates Android compliant background keep-alive across all 4 work modes
 * via {@link BackgroundAudioService}.
 *
 * Mirrors HarmonyOS {@code BackgroundAudioKeeper}:
 * - Maintains {@code connectedDevice} foreground service whenever connected in
 *   any active work mode (extend display, mirror display, keyboard/trackpad,
 *   drawing tablet).
 * - Dynamically adds {@code mediaPlayback} + {@code MediaSession} strictly when
 *   {@code audioActive && audioPlaybackEnabled}; drops {@code mediaPlayback} and
 *   releases {@code MediaSession} immediately when audio stops or is disabled.
 * - Stops service and removes notification immediately on disconnect, returning
 *   to home, or activity destroy.
 * - Defers initial {@code startForegroundService()} from background on Android
 *   12+ (API 31+) until the activity returns to the foreground.
 */
final class BackgroundAudioKeeper {
    private boolean desiredActive;
    private int desiredServiceTypeMask;
    private boolean desiredMediaSessionWanted;
    private boolean serviceStarted;
    private String lastTitle = "";
    private String lastText = "";
    private String lastChannelLabel = "";

    void syncKeepAlive(Context context, BackgroundKeepAlivePolicy.Plan plan,
                       boolean canStartForeground) {
        if (context == null) {
            return;
        }
        if (plan == null || !plan.active) {
            if (!desiredActive && !serviceStarted && !BackgroundAudioService.isServiceActive()) {
                return;
            }
            desiredActive = false;
            desiredServiceTypeMask = 0;
            desiredMediaSessionWanted = false;
            lastTitle = "";
            lastText = "";
            lastChannelLabel = "";
            if (serviceStarted || BackgroundAudioService.isServiceActive()) {
                BackgroundAudioService.stop(context);
                serviceStarted = false;
            }
            return;
        }

        final int nextMask = plan.foregroundServiceTypeMask();
        final boolean nextMedia = plan.mediaSessionWanted;
        final String nextTitle = plan.title != null ? plan.title : "";
        final String nextText = plan.text != null ? plan.text : "";
        final String nextChannel = plan.channelLabel != null ? plan.channelLabel : "USB";

        final boolean serviceRunningOrPending =
            BackgroundAudioService.isServiceActive() || BackgroundAudioService.isStartPending();
        final boolean mediaActualOrPending =
            BackgroundAudioService.isMediaSessionActive() || BackgroundAudioService.isStartPending();
        final boolean typeMatches =
            BackgroundAudioService.isStartPending()
                || BackgroundAudioService.getActiveServiceType() == nextMask;

        if (desiredActive
                && serviceStarted
                && serviceRunningOrPending
                && (!nextMedia || mediaActualOrPending)
                && typeMatches
                && desiredServiceTypeMask == nextMask
                && desiredMediaSessionWanted == nextMedia
                && nextTitle.equals(lastTitle)
                && nextText.equals(lastText)
                && nextChannel.equals(lastChannelLabel)) {
            return;
        }

        if (!serviceRunningOrPending) {
            serviceStarted = false;
        }

        desiredActive = true;
        desiredServiceTypeMask = nextMask;
        desiredMediaSessionWanted = nextMedia;
        lastTitle = nextTitle;
        lastText = nextText;
        lastChannelLabel = nextChannel;

        if (!serviceStarted && Build.VERSION.SDK_INT >= 31 && !canStartForeground) {
            // Android 12+ forbids starting a foreground service from the background;
            // retry automatically once the activity returns to the foreground.
            return;
        }
        serviceStarted = BackgroundAudioService.startOrUpdate(
            context, nextTitle, nextText, nextChannel, nextMask, nextMedia);
    }

    void sync(Context context, boolean active, String hostName, boolean canStartForeground) {
        final BackgroundKeepAlivePolicy.Input input = new BackgroundKeepAlivePolicy.Input();
        input.linkConnected = active;
        input.sessionStage = active ? "streaming" : "idle";
        input.page = active ? "display" : "home";
        input.workMode = active ? 1 : 0;
        input.audioActive = active;
        input.audioPlaybackEnabled = active;
        input.transport = "usb";
        input.hostName = hostName != null ? hostName : "";
        syncKeepAlive(context, BackgroundKeepAlivePolicy.evaluate(input), canStartForeground);
    }

    void dispose(Context context) {
        desiredActive = false;
        desiredServiceTypeMask = 0;
        desiredMediaSessionWanted = false;
        lastTitle = "";
        lastText = "";
        lastChannelLabel = "";
        serviceStarted = false;
        if (context != null) {
            BackgroundAudioService.stop(context);
        }
    }
}
