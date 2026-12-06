package dev.deskmate.client;

import android.content.Context;
import android.os.Build;

/**
 * Coordinates Android background audio keep-alive via {@link BackgroundAudioService}.
 *
 * Mirrors HarmonyOS {@code BackgroundAudioKeeper}: starts the mediaPlayback
 * foreground service only while host USB audio packets are actively playing,
 * updates notification metadata when the host name changes, and tears it down
 * immediately once audio routing stops or the USB session disconnects.
 */
final class BackgroundAudioKeeper {
    private boolean desiredActive;
    private boolean serviceStarted;
    private String lastTitle = "";

    void sync(Context context, boolean active, String hostName, boolean canStartForeground) {
        if (context == null) {
            return;
        }
        final String cleanHost = hostName != null ? hostName.trim() : "";
        final String title = !cleanHost.isEmpty()
            ? (cleanHost + " · 音频输出")
            : "桌伴副屏 · 音频输出";

        if (active) {
            if (desiredActive && serviceStarted && title.equals(lastTitle)) {
                return;
            }
            desiredActive = true;
            lastTitle = title;
            if (!serviceStarted && Build.VERSION.SDK_INT >= 31 && !canStartForeground) {
                // Android 12+ forbids starting a foreground service from the background;
                // retry automatically once the activity returns to the foreground.
                return;
            }
            serviceStarted = BackgroundAudioService.startOrUpdate(context, title);
        } else {
            if (!desiredActive && !serviceStarted) {
                return;
            }
            desiredActive = false;
            lastTitle = "";
            if (serviceStarted) {
                BackgroundAudioService.stop(context);
                serviceStarted = false;
            }
        }
    }

    void dispose(Context context) {
        desiredActive = false;
        lastTitle = "";
        serviceStarted = false;
        if (context != null) {
            BackgroundAudioService.stop(context);
        }
    }
}
