package dev.deskmate.client;

import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.hardware.usb.UsbAccessory;
import android.hardware.usb.UsbManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.util.Log;

import java.io.IOException;

/**
 * Owns the UsbManager accessory handle. Native code only borrows accessoryFd.
 * Mirrors HarmonyOS AccessoryLink states: searching, authorizing, connected,
 * disconnected, error.
 */
final class AccessoryLink {
    private static final String TAG = "DeskMateLink";
    private static final String ACTION_USB_PERMISSION =
        "dev.deskmate.client.USB_PERMISSION";
    private static final String ACTION_USB_STATE =
        "android.hardware.usb.action.USB_STATE";
    private static final String DESKMATE_MANUFACTURER = "DeskMate";
    private static final String DESKMATE_MODEL = "DeskMate Extended Display";

    enum State {
        SEARCHING,
        AUTHORIZING,
        CONNECTED,
        DISCONNECTED,
        ERROR
    }

    static final class Snapshot {
        final State state;
        final String message;
        final int accessoryFd;
        final String hostSerial;
        final String hostDescription;

        Snapshot(State state, String message, int accessoryFd) {
            this(state, message, accessoryFd, "", "");
        }

        Snapshot(State state, String message, int accessoryFd,
                 String hostSerial, String hostDescription) {
            this.state = state;
            this.message = message;
            this.accessoryFd = accessoryFd;
            this.hostSerial = hostSerial != null ? hostSerial : "";
            this.hostDescription = hostDescription != null ? hostDescription : "";
        }
    }

    interface Listener {
        void onStateChanged(Snapshot snapshot);
        void onAccessory(ParcelFileDescriptor descriptor, UsbAccessory accessory);
        void onDetached();
        default void onAttachedChanged() {}
    }

    private final Context context;
    private final UsbManager manager;
    private final Listener listener;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final BroadcastReceiver receiver;

    private ParcelFileDescriptor descriptor;
    private boolean started;
    private boolean receiverRegistered;
    private boolean permissionPending;
    private long permissionRequestedAtMs;
    private boolean retryRequired;
    private boolean manualHold;
    private boolean autoStartSuspended;
    private boolean accessoryAttached;
    private String attachedHostSerial = "";
    private String attachedHostDescription = "";
    private String hostSerial = "";
    private String hostDescription = "";
    private Snapshot currentSnapshot = new Snapshot(State.SEARCHING, "waiting for USB host", -1);

    private final Runnable openAccessoryTask = this::openAccessory;

    private final Runnable pollScan = new Runnable() {
        @Override
        public void run() {
            if (!started) {
                return;
            }
            if (descriptor != null && !isUsbPhysicallyConnected()) {
                handlePhysicalDetach("USB cable disconnected");
            } else if (autoStartSuspended && manager != null) {
                final boolean changed = refreshAttachedState();
                if (changed) {
                    listener.onAttachedChanged();
                }
            } else if (descriptor == null && permissionPending
                && UsbPermissionTimeoutPolicy.isExpired(
                    permissionRequestedAtMs,
                    SystemClock.elapsedRealtime(),
                    UsbPermissionTimeoutPolicy.DEFAULT_TIMEOUT_MS)) {
                Log.w(TAG, "USB permission request timed out during poll; retrying");
                permissionPending = false;
                permissionRequestedAtMs = 0L;
                if (!retryRequired && !manualHold && !autoStartSuspended) {
                    openAccessory();
                }
            } else if (descriptor == null && !permissionPending && !retryRequired && !manualHold &&
                currentSnapshot.state != State.ERROR &&
                currentSnapshot.state != State.DISCONNECTED) {
                openAccessory();
            } else if (manager != null) {
                final boolean changed = refreshAttachedState();
                if (retryRequired && !accessoryAttached) {
                    retryRequired = false;
                    if (!autoStartSuspended) {
                        manualHold = false;
                    }
                    hostSerial = "";
                    hostDescription = "";
                    emit(State.SEARCHING, "waiting for USB accessory", -1);
                } else if (changed) {
                    listener.onAttachedChanged();
                }
            }
            handler.postDelayed(this, 1000L);
        }
    };

    AccessoryLink(Context context, Listener listener) {
        this.context = context.getApplicationContext();
        this.manager = (UsbManager) this.context.getSystemService(Context.USB_SERVICE);
        this.listener = listener;
        this.receiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context ctx, Intent intent) {
                final String action = intent.getAction();
                if (ACTION_USB_PERMISSION.equals(action)) {
                    permissionPending = false;
                    permissionRequestedAtMs = 0L;
                    if (manualHold || autoStartSuspended) {
                        if (refreshAttachedState()) {
                            listener.onAttachedChanged();
                        }
                        return;
                    }
                    final boolean granted = intent.getBooleanExtra(
                        UsbManager.EXTRA_PERMISSION_GRANTED, false);
                    if (granted) {
                        retryRequired = false;
                        emit(State.SEARCHING, "permission granted, opening accessory", -1);
                        openAccessory();
                    } else {
                        retryRequired = true;
                        emit(State.ERROR, "USB accessory permission denied", -1);
                    }
                } else if (UsbManager.ACTION_USB_ACCESSORY_DETACHED.equals(action)) {
                    handlePhysicalDetach("accessory detached, waiting for USB");
                } else if (ACTION_USB_STATE.equals(action)) {
                    if (isUsbStateExplicitlyDisconnected(intent)) {
                        handlePhysicalDetach("USB disconnected, waiting for USB");
                    } else {
                        final boolean attachedChanged = refreshAttachedState();
                        if (attachedChanged) {
                            listener.onAttachedChanged();
                        }
                        if (!autoStartSuspended && !manualHold && !retryRequired
                            && descriptor == null && accessoryAttached) {
                            openAccessory();
                        }
                    }
                } else if (UsbManager.ACTION_USB_ACCESSORY_ATTACHED.equals(action)) {
                    final boolean attachedChanged = refreshAttachedState();
                    if (attachedChanged) {
                        listener.onAttachedChanged();
                    }
                    final UsbAccessory attached = readAttachedAccessory(intent);
                    final boolean hasPermission = manager != null && attached != null
                        && manager.hasPermission(attached);
                    if (UsbPermissionTimeoutPolicy.shouldResetOnAttach(
                            hasPermission, autoStartSuspended)) {
                        permissionPending = false;
                        permissionRequestedAtMs = 0L;
                    }
                    if (!autoStartSuspended) {
                        retryRequired = false;
                        manualHold = false;
                        openAccessory();
                    }
                }
            }
        };
    }

    Snapshot snapshot() {
        return currentSnapshot;
    }

    boolean isManualHold() {
        return manualHold;
    }

    boolean hasAttachedAccessory() {
        return accessoryAttached;
    }

    String attachedHostSerial() {
        return attachedHostSerial;
    }

    String attachedHostDescription() {
        return attachedHostDescription;
    }

    private void handlePhysicalDetach(String message) {
        final boolean hadActive = descriptor != null
            || permissionPending
            || accessoryAttached
            || currentSnapshot.state != State.SEARCHING;
        permissionPending = false;
        permissionRequestedAtMs = 0L;
        if (!autoStartSuspended) {
            retryRequired = false;
            manualHold = false;
        }
        handler.removeCallbacks(openAccessoryTask);
        final boolean attachedChanged = updateAttachedState(null);
        hostSerial = "";
        hostDescription = "";
        if (hadActive) {
            emit(State.SEARCHING, message, -1);
            try {
                listener.onDetached();
            } finally {
                close();
            }
        }
        if (attachedChanged) {
            listener.onAttachedChanged();
        }
    }

    @SuppressWarnings("deprecation")
    private static UsbAccessory readAttachedAccessory(Intent intent) {
        if (intent == null) {
            return null;
        }
        if (Build.VERSION.SDK_INT >= 33) {
            return intent.getParcelableExtra(UsbManager.EXTRA_ACCESSORY, UsbAccessory.class);
        }
        return intent.getParcelableExtra(UsbManager.EXTRA_ACCESSORY);
    }

    private static boolean isUsbStateExplicitlyDisconnected(Intent usbState) {
        if (usbState == null) {
            return false;
        }
        final boolean hasConnected = usbState.hasExtra("connected");
        final boolean hasConfigured = usbState.hasExtra("configured");
        final boolean hasAccessory = usbState.hasExtra("accessory");
        if (!hasConnected && !hasConfigured && !hasAccessory) {
            return false;
        }
        final boolean connected = usbState.getBooleanExtra("connected", false);
        final boolean configured = usbState.getBooleanExtra("configured", false);
        final boolean accessory = usbState.getBooleanExtra("accessory", false);
        return !connected && !configured && !accessory;
    }

    private boolean isUsbPhysicallyConnected() {
        try {
            final Intent usbState = context.registerReceiver(null, new IntentFilter(ACTION_USB_STATE));
            if (isUsbStateExplicitlyDisconnected(usbState)) {
                return false;
            }
        } catch (RuntimeException error) {
            Log.w(TAG, "query USB_STATE failed", error);
        }
        return true;
    }

    private static boolean isDeskMateAccessory(UsbAccessory accessory) {
        if (accessory == null) {
            return false;
        }
        final String manufacturer = accessory.getManufacturer() != null
            ? accessory.getManufacturer().trim() : "";
        final String model = accessory.getModel() != null
            ? accessory.getModel().trim() : "";
        return DESKMATE_MANUFACTURER.equalsIgnoreCase(manufacturer)
            || DESKMATE_MODEL.equalsIgnoreCase(model);
    }

    private UsbAccessory findLiveDeskMateAccessory() {
        if (manager == null || !isUsbPhysicallyConnected()) {
            return null;
        }
        final UsbAccessory[] accessories = manager.getAccessoryList();
        if (accessories == null || accessories.length == 0) {
            return null;
        }
        for (UsbAccessory candidate : accessories) {
            if (isDeskMateAccessory(candidate)) {
                return candidate;
            }
        }
        return null;
    }

    private boolean refreshAttachedState() {
        if (manager == null) {
            return updateAttachedState(null);
        }
        try {
            final UsbAccessory live = findLiveDeskMateAccessory();
            return updateAttachedState(live != null ? new UsbAccessory[] { live } : null);
        } catch (RuntimeException error) {
            Log.w(TAG, "getAccessoryList failed", error);
            return updateAttachedState(null);
        }
    }

    private boolean updateAttachedState(UsbAccessory[] accessories) {
        final boolean prevAttached = accessoryAttached;
        final String prevSerial = attachedHostSerial;
        final String prevDesc = attachedHostDescription;
        if (accessories == null || accessories.length == 0 || accessories[0] == null) {
            accessoryAttached = false;
            attachedHostSerial = "";
            attachedHostDescription = "";
        } else {
            final UsbAccessory accessory = accessories[0];
            final String desc = accessory.getDescription() != null
                ? accessory.getDescription().trim() : "";
            String serial = "";
            if (manager != null && manager.hasPermission(accessory)) {
                try {
                    final String raw = accessory.getSerial();
                    serial = raw != null ? raw.trim() : "";
                } catch (SecurityException ignored) {
                }
            } else if (prevAttached && prevDesc.equals(desc)) {
                serial = prevSerial;
            }
            accessoryAttached = true;
            attachedHostDescription = desc;
            attachedHostSerial = serial;
        }
        return prevAttached != accessoryAttached
            || !prevSerial.equals(attachedHostSerial)
            || !prevDesc.equals(attachedHostDescription);
    }

    void start() {
        if (started) {
            if (!retryRequired && !manualHold) {
                openAccessory();
            }
            return;
        }
        started = true;
        retryRequired = false;
        manualHold = false;
        if (!receiverRegistered) {
            final IntentFilter filter = new IntentFilter();
            filter.addAction(ACTION_USB_PERMISSION);
            filter.addAction(ACTION_USB_STATE);
            filter.addAction(UsbManager.ACTION_USB_ACCESSORY_ATTACHED);
            filter.addAction(UsbManager.ACTION_USB_ACCESSORY_DETACHED);
            if (Build.VERSION.SDK_INT >= 33) {
                context.registerReceiver(receiver, filter,
                    Context.RECEIVER_NOT_EXPORTED);
            } else {
                context.registerReceiver(receiver, filter);
            }
            receiverRegistered = true;
        }
        emit(State.SEARCHING, "scanning USB accessories", -1);
        openAccessory();
        handler.removeCallbacks(pollScan);
        handler.postDelayed(pollScan, 1000L);
    }

    void retry() {
        permissionPending = false;
        permissionRequestedAtMs = 0L;
        retryRequired = false;
        manualHold = false;
        autoStartSuspended = false;
        handler.removeCallbacks(openAccessoryTask);
        close();
        emit(State.SEARCHING, "retrying USB accessory connection", -1);
        openAccessory();
    }

    void disconnectSession() {
        permissionPending = false;
        permissionRequestedAtMs = 0L;
        retryRequired = true;
        manualHold = true;
        handler.removeCallbacks(openAccessoryTask);
        close();
        emit(State.DISCONNECTED, "user_disconnected", -1);
    }

    void reconnect() {
        permissionPending = false;
        permissionRequestedAtMs = 0L;
        retryRequired = false;
        manualHold = false;
        autoStartSuspended = false;
        handler.removeCallbacks(openAccessoryTask);
        emit(State.SEARCHING, "reconnecting USB accessory", -1);
        try {
            listener.onDetached();
        } finally {
            close();
        }
        handler.postDelayed(openAccessoryTask, 250L);
    }

    void setAutoStartSuspended(boolean suspended) {
        autoStartSuspended = suspended;
    }

    void openAccessory() {
        if (!started || descriptor != null || manager == null) {
            return;
        }
        final UsbAccessory accessory;
        try {
            accessory = findLiveDeskMateAccessory();
        } catch (RuntimeException error) {
            Log.w(TAG, "getAccessoryList failed", error);
            if (updateAttachedState(null)) {
                listener.onAttachedChanged();
            }
            return;
        }
        final boolean attachedChanged = updateAttachedState(
            accessory != null ? new UsbAccessory[] { accessory } : null);
        if (attachedChanged) {
            listener.onAttachedChanged();
        }
        if (autoStartSuspended) {
            return;
        }
        if (accessory == null) {
            retryRequired = false;
            hostSerial = "";
            hostDescription = "";
            if (currentSnapshot.state != State.SEARCHING &&
                currentSnapshot.state != State.ERROR) {
                emit(State.SEARCHING, "waiting for USB accessory", -1);
            }
            return;
        }
        if (retryRequired || manualHold) {
            return;
        }
        hostSerial = "";
        hostDescription = accessory.getDescription() != null ? accessory.getDescription().trim() : "";
        if (!manager.hasPermission(accessory)) {
            if (permissionPending) {
                final long nowMs = SystemClock.elapsedRealtime();
                if (!UsbPermissionTimeoutPolicy.isExpired(
                        permissionRequestedAtMs,
                        nowMs,
                        UsbPermissionTimeoutPolicy.DEFAULT_TIMEOUT_MS)) {
                    return;
                }
                Log.w(TAG, "USB permission request timed out; re-requesting");
                permissionPending = false;
                permissionRequestedAtMs = 0L;
            }
            permissionPending = true;
            permissionRequestedAtMs = SystemClock.elapsedRealtime();
            emit(State.AUTHORIZING, "awaiting USB accessory permission", -1);
            final Intent permIntent = new Intent(ACTION_USB_PERMISSION);
            permIntent.setPackage(context.getPackageName());
            final PendingIntent permission = PendingIntent.getBroadcast(
                context, 0, permIntent,
                PendingIntent.FLAG_MUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
            try {
                manager.requestPermission(accessory, permission);
            } catch (RuntimeException error) {
                permissionPending = false;
                permissionRequestedAtMs = 0L;
                retryRequired = true;
                Log.w(TAG, "requestPermission failed", error);
                emit(State.ERROR, "requestPermission failed: " + error.getMessage(), -1);
            }
            return;
        }
        try {
            final String serial = accessory.getSerial();
            hostSerial = serial != null ? serial.trim() : "";
            attachedHostSerial = hostSerial;
            descriptor = manager.openAccessory(accessory);
        } catch (SecurityException error) {
            retryRequired = true;
            emit(State.ERROR, "openAccessory permission failed: " + error.getMessage(), -1);
            return;
        } catch (RuntimeException error) {
            Log.w(TAG, "openAccessory failed", error);
            close();
            retryRequired = true;
            hostSerial = "";
            hostDescription = "";
            emit(State.ERROR, "openAccessory failed: " + error.getMessage(), -1);
            return;
        }
        if (descriptor == null || descriptor.getFd() <= 0) {
            close();
            retryRequired = true;
            emit(State.ERROR, "accessory descriptor is invalid", -1);
            return;
        }
        final int fd = descriptor.getFd();
        Log.i(TAG, "accessory opened fd=" + fd);
        emit(State.CONNECTED, "USB accessory opened (fd=" + fd + ")", fd);
        listener.onAccessory(descriptor, accessory);
    }

    void close() {
        handler.removeCallbacks(openAccessoryTask);
        if (descriptor != null) {
            try {
                descriptor.close();
            } catch (IOException error) {
                Log.w(TAG, "closeAccessory failed", error);
            }
            descriptor = null;
        }
    }

    void stop() {
        started = false;
        permissionPending = false;
        permissionRequestedAtMs = 0L;
        handler.removeCallbacks(pollScan);
        handler.removeCallbacksAndMessages(null);
        close();
        if (receiverRegistered) {
            try {
                context.unregisterReceiver(receiver);
            } catch (IllegalArgumentException ignored) {
            }
            receiverRegistered = false;
        }
    }

    private void emit(State state, String message, int fd) {
        currentSnapshot = new Snapshot(state, message, fd, hostSerial, hostDescription);
        listener.onStateChanged(currentSnapshot);
    }
}
