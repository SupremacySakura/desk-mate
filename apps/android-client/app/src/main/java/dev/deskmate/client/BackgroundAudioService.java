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
 * Android Foreground Service (mediaPlayback) + MediaSession for compliant
 * background and screen-off USB audio keep-alive.
 *
 * Strictly bound to active USB audio streaming from the host: started only when
 * host PCM audio packets are actively playing, and stopped immediately when
 * audio routing idles out or the USB session disconnects.
 */
public final class BackgroundAudioService extends Service {
    private static final String TAG = "DeskMateBgAudio";
    private static final String CHANNEL_ID = "deskmate_bg_audio";
    private static final int NOTIFICATION_ID = 0x3210;

    static final String ACTION_START_OR_UPDATE = "dev.deskmate.client.action.BG_AUDIO_START";
    static final String ACTION_STOP = "dev.deskmate.client.action.BG_AUDIO_STOP";
    static final String EXTRA_TITLE = "title";

    private MediaSession mediaSession;
    private PowerManager.WakeLock wakeLock;
    private boolean foregroundStarted;

    static boolean startOrUpdate(Context context, String title) {
        if (context == null) {
            return false;
        }
        final Intent intent = new Intent(context, BackgroundAudioService.class);
        intent.setAction(ACTION_START_OR_UPDATE);
        intent.putExtra(EXTRA_TITLE, title);
        try {
            context.startForegroundService(intent);
            return true;
        } catch (IllegalStateException | SecurityException e) {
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
        final String action = intent != null ? intent.getAction() : null;
        if (ACTION_STOP.equals(action)) {
            stopForegroundAndSelf();
            return START_NOT_STICKY;
        }

        final String rawTitle = intent != null ? intent.getStringExtra(EXTRA_TITLE) : null;
        final String title = (rawTitle != null && !rawTitle.trim().isEmpty())
            ? rawTitle.trim()
            : "桌伴副屏 · 音频输出";

        ensureNotificationChannel();
        ensureMediaSession(title);
        acquireWakeLock();

        final Notification notification = buildNotification(title);
        try {
            if (Build.VERSION.SDK_INT >= 29) {
                startForeground(
                    NOTIFICATION_ID,
                    notification,
                    ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
            } else {
                startForeground(NOTIFICATION_ID, notification);
            }
            if (!foregroundStarted) {
                foregroundStarted = true;
                Log.i(TAG, "mediaPlayback foreground service started");
            }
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
        if (foregroundStarted) {
            foregroundStarted = false;
            Log.i(TAG, "mediaPlayback foreground service stopped");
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
            "后台音频输出",
            NotificationManager.IMPORTANCE_LOW);
        channel.setDescription("通过 USB 播放电脑音频时保持后台运行");
        channel.setShowBadge(false);
        channel.setSound(null, null);
        nm.createNotificationChannel(channel);
    }

    private void ensureMediaSession(String title) {
        if (mediaSession == null) {
            try {
                mediaSession = new MediaSession(this, "DeskMateUsbAudio");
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
                        stopForegroundAndSelf();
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
                .putString(MediaMetadata.METADATA_KEY_MEDIA_ID, "deskmate_usb_audio")
                .putString(MediaMetadata.METADATA_KEY_TITLE, title)
                .putString(MediaMetadata.METADATA_KEY_ARTIST, "桌伴副屏 · USB 有线音频")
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

    private Notification buildNotification(String title) {
        final Intent launchIntent = new Intent(this, MainActivity.class);
        launchIntent.addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        final PendingIntent contentIntent = PendingIntent.getActivity(
            this,
            0,
            launchIntent,
            PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);

        final Notification.Builder builder = new Notification.Builder(this, CHANNEL_ID)
            .setSmallIcon(R.drawable.ic_quiet_audio)
            .setContentTitle(title)
            .setContentText("正在通过 USB 播放电脑音频")
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .setCategory(Notification.CATEGORY_TRANSPORT)
            .setVisibility(Notification.VISIBILITY_PUBLIC)
            .setContentIntent(contentIntent);

        if (mediaSession != null) {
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
                        "DeskMate:BackgroundAudio");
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
}
