package dev.deskmate.client;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.media.MediaMetadata;
import android.media.session.MediaSession;
import android.media.session.PlaybackState;
import android.os.Build;
import android.os.IBinder;
import android.os.PowerManager;
import android.util.Log;

/**
 * Android Foreground Service ({@code connectedDevice|mediaPlayback}) for
 * compliant background keep-alive across all 4 DeskMate work modes.
 *
 * - Always runs with {@code FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE} while
 *   connected in a work mode.
 * - Dynamically adds {@code FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK} and
 *   {@link MediaSession} strictly while real host audio is playing and audio
 *   output is enabled; drops {@code mediaPlayback} and releases
 *   {@link MediaSession} immediately when audio stops or is disabled.
 * - Zero background audio recording and zero fake/silent audio playback.
 */
public final class BackgroundAudioService extends Service {
    private static final String TAG = "DeskMateBgAudio";
    private static final String CHANNEL_ID = "deskmate_bg_audio";
    private static final int NOTIFICATION_ID = 0x3210;

    static final String ACTION_START_OR_UPDATE = "dev.deskmate.client.action.BG_AUDIO_START";
    static final String ACTION_STOP = "dev.deskmate.client.action.BG_AUDIO_STOP";
    static final String EXTRA_TITLE = "title";
    static final String EXTRA_TEXT = "text";
    static final String EXTRA_CHANNEL_LABEL = "channel_label";
    static final String EXTRA_SERVICE_TYPE = "service_type";
    static final String EXTRA_MEDIA_SESSION_WANTED = "media_session_wanted";

    private static volatile boolean startPending;
    private static volatile boolean serviceActive;
    private static volatile boolean mediaSessionActive;
    private static volatile int activeServiceType;

    private MediaSession mediaSession;
    private PowerManager.WakeLock wakeLock;
    private boolean foregroundStarted;
    private int activeServiceTypeMask;
    private boolean activeMediaSessionWanted;
    private String activeChannelLabel = "USB";

    static boolean isStartPending() {
        return startPending;
    }

    static boolean isServiceActive() {
        return serviceActive;
    }

    static boolean isMediaSessionActive() {
        return mediaSessionActive;
    }

    static int getActiveServiceType() {
        return activeServiceType;
    }

    static boolean startOrUpdate(Context context, String title, String text,
                                 String channelLabel, int serviceTypeMask,
                                 boolean mediaSessionWanted) {
        if (context == null) {
            return false;
        }
        final Intent intent = new Intent(context, BackgroundAudioService.class);
        intent.setAction(ACTION_START_OR_UPDATE);
        intent.putExtra(EXTRA_TITLE, title);
        intent.putExtra(EXTRA_TEXT, text);
        intent.putExtra(EXTRA_CHANNEL_LABEL, channelLabel);
        intent.putExtra(EXTRA_SERVICE_TYPE, serviceTypeMask);
        intent.putExtra(EXTRA_MEDIA_SESSION_WANTED, mediaSessionWanted);
        startPending = true;
        try {
            context.startForegroundService(intent);
            return true;
        } catch (IllegalStateException | SecurityException e) {
            startPending = false;
            Log.w(TAG, "startForegroundService rejected: " + e.getMessage());
            return false;
        }
    }

    static void stop(Context context) {
        if (context == null) {
            return;
        }
        try {
            context.stopService(new Intent(context, BackgroundAudioService.class));
        } catch (Exception e) {
            Log.w(TAG, "stopService failed: " + e.getMessage());
        }
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        startPending = false;
        final String action = intent != null ? intent.getAction() : null;
        if (ACTION_STOP.equals(action)) {
            stopForegroundAndSelf();
            return START_NOT_STICKY;
        }

        final String rawChannel = intent != null ? intent.getStringExtra(EXTRA_CHANNEL_LABEL) : null;
        final String channelLabel = (rawChannel != null && !rawChannel.trim().isEmpty())
            ? rawChannel.trim()
            : "USB";
        final boolean mediaWanted = intent != null
            && intent.getBooleanExtra(EXTRA_MEDIA_SESSION_WANTED, false);
        final int rawType = intent != null
            ? intent.getIntExtra(EXTRA_SERVICE_TYPE, BackgroundKeepAlivePolicy.FGS_TYPE_CONNECTED_DEVICE)
            : BackgroundKeepAlivePolicy.FGS_TYPE_CONNECTED_DEVICE;
        int resolvedType = BackgroundKeepAlivePolicy.FGS_TYPE_CONNECTED_DEVICE;
        if (mediaWanted && (rawType & BackgroundKeepAlivePolicy.FGS_TYPE_MEDIA_PLAYBACK) != 0) {
            resolvedType |= BackgroundKeepAlivePolicy.FGS_TYPE_MEDIA_PLAYBACK;
        }

        final String rawTitle = intent != null ? intent.getStringExtra(EXTRA_TITLE) : null;
        final String title = (rawTitle != null && !rawTitle.trim().isEmpty())
            ? rawTitle.trim()
            : (mediaWanted ? "桌伴副屏 · 音频输出" : "桌伴副屏 · 后台连接中");
        final String rawText = intent != null ? intent.getStringExtra(EXTRA_TEXT) : null;
        final String text = (rawText != null && !rawText.trim().isEmpty())
            ? rawText.trim()
            : (mediaWanted
                ? ("正在通过 " + channelLabel + " 播放电脑音频")
                : ("正在通过 " + channelLabel + " 维持副屏连接"));

        activeChannelLabel = channelLabel;
        activeMediaSessionWanted = mediaWanted;
        activeServiceTypeMask = resolvedType;

        ensureNotificationChannel();
        if (mediaWanted) {
            ensureMediaSession(title, channelLabel);
        } else {
            releaseMediaSession();
        }
        acquireWakeLock();

        final Notification notification = buildNotification(title, text, mediaWanted);
        try {
            if (Build.VERSION.SDK_INT >= 34) {
                int fgsType = ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE;
                if (mediaWanted) {
                    fgsType |= ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK;
                }
                startForeground(NOTIFICATION_ID, notification, fgsType);
            } else if (Build.VERSION.SDK_INT >= 29) {
                int fgsType = ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE;
                if (mediaWanted) {
                    fgsType |= ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK;
                }
                startForeground(NOTIFICATION_ID, notification, fgsType);
            } else {
                startForeground(NOTIFICATION_ID, notification);
            }
            if (!foregroundStarted) {
                foregroundStarted = true;
                Log.i(TAG, "foreground keep-alive started type=" + resolvedType
                    + " channel=" + channelLabel + " media=" + mediaWanted);
            }
            serviceActive = true;
            mediaSessionActive = mediaWanted && mediaSession != null;
            activeServiceType = resolvedType;
        } catch (IllegalStateException | SecurityException e) {
            Log.w(TAG, "startForeground failed: " + e.getMessage());
            stopForegroundAndSelf();
        }
        return START_NOT_STICKY;
    }

    @Override
    public void onTaskRemoved(Intent rootIntent) {
        stopForegroundAndSelf();
        super.onTaskRemoved(rootIntent);
    }

    @Override
    public void onDestroy() {
        releaseResources();
        startPending = false;
        serviceActive = false;
        mediaSessionActive = false;
        activeServiceType = 0;
        if (foregroundStarted) {
            foregroundStarted = false;
            Log.i(TAG, "foreground keep-alive stopped");
        }
        super.onDestroy();
    }

    private void stopForegroundAndSelf() {
        releaseResources();
        try {
            stopForeground(STOP_FOREGROUND_REMOVE);
        } catch (Exception ignored) {
        }
        foregroundStarted = false;
        activeServiceTypeMask = 0;
        activeMediaSessionWanted = false;
        startPending = false;
        serviceActive = false;
        mediaSessionActive = false;
        activeServiceType = 0;
        stopSelf();
    }

    private void ensureNotificationChannel() {
        final NotificationManager nm = getSystemService(NotificationManager.class);
        if (nm == null) {
            return;
        }
        if (nm.getNotificationChannel(CHANNEL_ID) != null) {
            return;
        }
        final NotificationChannel channel = new NotificationChannel(
            CHANNEL_ID,
            "后台连接与音频输出",
            NotificationManager.IMPORTANCE_LOW);
        channel.setDescription("保持电脑连接与音频输出在后台稳定运行");
        channel.setShowBadge(false);
        channel.setSound(null, null);
        nm.createNotificationChannel(channel);
    }

    private void ensureMediaSession(String title, String channelLabel) {
        if (mediaSession == null) {
            try {
                mediaSession = new MediaSession(this, "DeskMateAudio");
                mediaSession.setCallback(new MediaSession.Callback() {
                    @Override
                    public void onPlay() {
                        updatePlaybackState(PlaybackState.STATE_PLAYING);
                    }

                    @Override
                    public void onPause() {
                        updatePlaybackState(PlaybackState.STATE_PAUSED);
                    }

                    @Override
                    public void onStop() {
                        // Drop mediaPlayback + MediaSession while keeping connectedDevice
                        // alive if the service is still maintaining a work-mode link.
                        releaseMediaSession();
                        activeMediaSessionWanted = false;
                        mediaSessionActive = false;
                        activeServiceTypeMask = BackgroundKeepAlivePolicy.FGS_TYPE_CONNECTED_DEVICE;
                        activeServiceType = BackgroundKeepAlivePolicy.FGS_TYPE_CONNECTED_DEVICE;
                        if (foregroundStarted) {
                            final String fallbackTitle = "桌伴副屏 · 后台连接中";
                            final String fallbackText = "正在通过 " + activeChannelLabel + " 维持副屏连接";
                            final Notification n = buildNotification(fallbackTitle, fallbackText, false);
                            try {
                                if (Build.VERSION.SDK_INT >= 29) {
                                    startForeground(
                                        NOTIFICATION_ID,
                                        n,
                                        ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE);
                                } else {
                                    startForeground(NOTIFICATION_ID, n);
                                }
                            } catch (IllegalStateException | SecurityException e) {
                                stopForegroundAndSelf();
                            }
                        } else {
                            stopForegroundAndSelf();
                        }
                    }
                });
            } catch (Exception e) {
                Log.w(TAG, "create MediaSession failed: " + e.getMessage());
                mediaSession = null;
                return;
            }
        }
        try {
            final MediaMetadata metadata = new MediaMetadata.Builder()
                .putString(MediaMetadata.METADATA_KEY_MEDIA_ID, "deskmate_audio_output")
                .putString(MediaMetadata.METADATA_KEY_TITLE, title)
                .putString(MediaMetadata.METADATA_KEY_ARTIST, "桌伴副屏 · " + channelLabel + " 音频")
                .build();
            mediaSession.setMetadata(metadata);
            updatePlaybackState(PlaybackState.STATE_PLAYING);
            mediaSession.setActive(true);
        } catch (Exception e) {
            Log.w(TAG, "update MediaSession failed: " + e.getMessage());
        }
    }

    private void updatePlaybackState(int state) {
        if (mediaSession == null) {
            return;
        }
        try {
            final PlaybackState playbackState = new PlaybackState.Builder()
                .setActions(
                    PlaybackState.ACTION_PLAY
                        | PlaybackState.ACTION_PAUSE
                        | PlaybackState.ACTION_STOP)
                .setState(state, PlaybackState.PLAYBACK_POSITION_UNKNOWN,
                    state == PlaybackState.STATE_PLAYING ? 1.0f : 0.0f)
                .build();
            mediaSession.setPlaybackState(playbackState);
        } catch (Exception ignored) {
        }
    }

    private Notification buildNotification(String title, String text, boolean mediaWanted) {
        final Intent launchIntent = new Intent(this, MainActivity.class);
        launchIntent.addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        final PendingIntent contentIntent = PendingIntent.getActivity(
            this,
            0,
            launchIntent,
            PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);

        final Notification.Builder builder = new Notification.Builder(this, CHANNEL_ID)
            .setSmallIcon(mediaWanted ? R.drawable.ic_quiet_audio : R.drawable.ic_quiet_display)
            .setContentTitle(title)
            .setContentText(text)
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .setCategory(mediaWanted ? Notification.CATEGORY_TRANSPORT : Notification.CATEGORY_SERVICE)
            .setVisibility(Notification.VISIBILITY_PUBLIC)
            .setContentIntent(contentIntent);

        if (mediaWanted && mediaSession != null) {
            builder.setStyle(new Notification.MediaStyle()
                .setMediaSession(mediaSession.getSessionToken()));
        }
        return builder.build();
    }

    private void acquireWakeLock() {
        try {
            if (wakeLock == null) {
                final PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
                if (pm != null) {
                    wakeLock = pm.newWakeLock(
                        PowerManager.PARTIAL_WAKE_LOCK,
                        "DeskMate:BackgroundKeepAlive");
                    wakeLock.setReferenceCounted(false);
                }
            }
            if (wakeLock != null && !wakeLock.isHeld()) {
                wakeLock.acquire();
            }
        } catch (Exception e) {
            Log.w(TAG, "acquireWakeLock failed: " + e.getMessage());
        }
    }

    private void releaseMediaSession() {
        mediaSessionActive = false;
        if (mediaSession != null) {
            final MediaSession active = mediaSession;
            mediaSession = null;
            try {
                active.setCallback(null);
            } catch (Exception ignored) {
            }
            try {
                final PlaybackState stopped = new PlaybackState.Builder()
                    .setState(PlaybackState.STATE_STOPPED,
                        PlaybackState.PLAYBACK_POSITION_UNKNOWN, 0.0f)
                    .build();
                active.setPlaybackState(stopped);
            } catch (Exception ignored) {
            }
            try {
                active.setActive(false);
            } catch (Exception ignored) {
            }
            try {
                active.release();
            } catch (Exception ignored) {
            }
        }
    }

    private void releaseResources() {
        if (wakeLock != null) {
            try {
                if (wakeLock.isHeld()) {
                    wakeLock.release();
                }
            } catch (Exception ignored) {
            }
            wakeLock = null;
        }
        releaseMediaSession();
    }
}
