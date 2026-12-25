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
    private static final String TAG = "DeskMateUpdater";

    @Override
    public void onReceive(Context context, Intent intent) {
        if (context == null || intent == null) {
            return;
        }
        if (!ACTION_INSTALL_RESULT.equals(intent.getAction())) {
            return;
        }
        final int status = intent.getIntExtra(
            PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
        final String systemMessage = intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE);

        if (status == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            final Intent confirmIntent = extractConfirmIntent(intent);
            if (confirmIntent == null) {
                Log.w(TAG, "Missing EXTRA_INTENT for STATUS_PENDING_USER_ACTION");
                AppUpdater.notifyInstallCallback(
                    PackageInstaller.STATUS_FAILURE, "系统未返回安装确认页面");
                return;
            }
            try {
                confirmIntent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                context.startActivity(confirmIntent);
                AppUpdater.notifyPendingUserAction();
            } catch (Throwable err) {
                Log.w(TAG, "Failed to launch install confirm UI", err);
                AppUpdater.notifyInstallCallback(
                    PackageInstaller.STATUS_FAILURE, "无法拉起系统安装确认页");
            }
            return;
        }

        AppUpdater.notifyInstallCallback(status, systemMessage);
    }

    @SuppressWarnings("deprecation")
    private static Intent extractConfirmIntent(Intent intent) {
        if (Build.VERSION.SDK_INT >= 33) {
            return intent.getParcelableExtra(Intent.EXTRA_INTENT, Intent.class);
        }
        return intent.getParcelableExtra(Intent.EXTRA_INTENT);
    }
}
