package dev.deskmate.client;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInstaller;
import android.os.Build;
import android.util.Log;

/**
 * Receives explicit PackageInstaller.Session commit callbacks (required to be
 * non-exported with explicit component + FLAG_MUTABLE on Android 12–15).
 */
public final class UpdateInstallReceiver extends BroadcastReceiver {
    static final String ACTION_INSTALL_RESULT = "dev.deskmate.client.action.INSTALL_UPDATE_RESULT";
    static final String EXTRA_INSTALL_INSTANCE_ID = "dev.deskmate.client.extra.INSTALL_INSTANCE_ID";
    static final String EXTRA_INSTALL_TASK_GEN = "dev.deskmate.client.extra.INSTALL_TASK_GEN";
    static final String EXTRA_INSTALL_SESSION_ID = "dev.deskmate.client.extra.INSTALL_SESSION_ID";
    private static final String TAG = "DeskMateUpdater";

    @Override
    public void onReceive(Context context, Intent intent) {
        if (context == null || intent == null) {
            return;
        }
        if (!ACTION_INSTALL_RESULT.equals(intent.getAction())) {
            return;
        }
        final int sessionId = intent.getIntExtra(
            PackageInstaller.EXTRA_SESSION_ID,
            intent.getIntExtra(EXTRA_INSTALL_SESSION_ID, -1));
        final long instanceId = intent.getLongExtra(EXTRA_INSTALL_INSTANCE_ID, 0L);
        final long taskGen = intent.getLongExtra(EXTRA_INSTALL_TASK_GEN, 0L);
        final int status = intent.getIntExtra(
            PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
        final String systemMessage = intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE);

        if (status == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            if (!AppUpdater.shouldLaunchInstallConfirm(context, sessionId, instanceId, taskGen)) {
                Log.i(TAG, "Ignoring stale STATUS_PENDING_USER_ACTION for sessionId=" + sessionId);
                return;
            }
            final Intent confirmIntent = extractConfirmIntent(intent);
            if (confirmIntent == null) {
                Log.w(TAG, "Missing EXTRA_INTENT for STATUS_PENDING_USER_ACTION");
                AppUpdater.notifyInstallCallback(
                    context, sessionId, instanceId, taskGen,
                    PackageInstaller.STATUS_FAILURE, "系统未返回安装确认页面");
                return;
            }
            try {
                confirmIntent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                context.startActivity(confirmIntent);
                AppUpdater.notifyPendingUserAction(sessionId, instanceId, taskGen);
            } catch (Throwable err) {
                Log.w(TAG, "Failed to launch install confirm UI", err);
                AppUpdater.notifyInstallCallback(
                    context, sessionId, instanceId, taskGen,
                    PackageInstaller.STATUS_FAILURE, "无法拉起系统安装确认页");
            }
            return;
        }

        AppUpdater.notifyInstallCallback(
            context, sessionId, instanceId, taskGen, status, systemMessage);
    }

    @SuppressWarnings("deprecation")
    private static Intent extractConfirmIntent(Intent intent) {
        if (Build.VERSION.SDK_INT >= 33) {
            return intent.getParcelableExtra(Intent.EXTRA_INTENT, Intent.class);
        }
        return intent.getParcelableExtra(Intent.EXTRA_INTENT);
    }
}
