package android.app;

import android.content.Context;
import android.content.Intent;
import android.content.IntentSender;

public final class PendingIntent {
    public static final int FLAG_UPDATE_CURRENT = 134217728;
    public static final int FLAG_MUTABLE = 33554432;

    public static volatile Intent lastBroadcastIntent;
    public static volatile int lastRequestCode;

    public static PendingIntent getBroadcast(Context ctx, int reqCode, Intent intent, int flags) {
        lastRequestCode = reqCode;
        lastBroadcastIntent = intent;
        return new PendingIntent();
    }

    public IntentSender getIntentSender() {
        return new IntentSender();
    }
}
