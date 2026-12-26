package dev.deskmate.client;

import android.content.Context;
import android.net.nsd.NsdManager;
import android.net.nsd.NsdServiceInfo;
import android.net.wifi.WifiManager;

import java.net.InetAddress;
import java.util.ArrayDeque;
import java.util.Deque;
import java.util.Iterator;
import java.util.List;
import java.util.Map;

/**
 * Pure Android SDK NSD (_deskmate._tcp.) + WifiManager.MulticastLock discovery
 * helper. Zero third-party dependencies; strictly enforces private-LAN IPv4
 * validation on every resolved address and epoch/instance-gen guarding against
 * stale resolve callbacks.
 */
final class LanNsdDiscovery {
    private static final String SERVICE_TYPE = "_deskmate._tcp.";

    interface Listener {
        void onHostsUpdated(List<LanClientPolicy.LanHostEntry> hosts);

        default void onHostLost(LanClientPolicy.LanHostEntry lostHost) {}
    }

    private static final class PendingResolve {
        final LanClientPolicy.NsdDiscoveryTracker.ResolveTicket ticket;
        final NsdServiceInfo serviceInfo;

        PendingResolve(LanClientPolicy.NsdDiscoveryTracker.ResolveTicket ticket,
                       NsdServiceInfo serviceInfo) {
            this.ticket = ticket;
            this.serviceInfo = serviceInfo;
        }
    }

    private final Context appContext;
    private final Listener listener;
    private final LanClientPolicy.NsdDiscoveryTracker tracker =
        new LanClientPolicy.NsdDiscoveryTracker();
    private final Deque<PendingResolve> pendingResolves = new ArrayDeque<>();
    private boolean resolving;
    private NsdManager nsdManager;
    private NsdManager.DiscoveryListener discoveryListener;
    private WifiManager.MulticastLock multicastLock;

    LanNsdDiscovery(Context context, Listener listener) {
        this.appContext = context.getApplicationContext();
        this.listener = listener;
    }

    void start() {
        final List<LanClientPolicy.LanHostEntry> emptySnapshot;
        final long startEpoch;
        final NsdManager.DiscoveryListener createdListener;
        final NsdManager manager;
        synchronized (this) {
            if (tracker.isActive()) {
                return;
            }
            emptySnapshot = tracker.beginStart();
            startEpoch = tracker.currentEpoch();
            pendingResolves.clear();
            resolving = false;
            acquireMulticastLock();
            try {
                nsdManager = (NsdManager) appContext.getSystemService(Context.NSD_SERVICE);
                if (nsdManager == null) {
                    tracker.beginStop();
                    releaseMulticastLock();
                    return;
                }
                createdListener = new NsdManager.DiscoveryListener() {
                    @Override
                    public void onStartDiscoveryFailed(String serviceType, int errorCode) {
                        if (tracker.currentEpoch() == startEpoch) {
                            stop();
                        }
                    }

                    @Override
                    public void onStopDiscoveryFailed(String serviceType, int errorCode) {
                    }

                    @Override
                    public void onDiscoveryStarted(String serviceType) {
                    }

                    @Override
                    public void onDiscoveryStopped(String serviceType) {
                    }

                    @Override
                    public void onServiceFound(NsdServiceInfo serviceInfo) {
                        if (serviceInfo == null) {
                            return;
                        }
                        if (tracker.currentEpoch() != startEpoch) {
                            return;
                        }
                        enqueueResolve(startEpoch, serviceInfo);
                    }

                    @Override
                    public void onServiceLost(NsdServiceInfo serviceInfo) {
                        if (serviceInfo == null) {
                            return;
                        }
                        final LanClientPolicy.NsdDiscoveryTracker.LostResult lost;
                        synchronized (LanNsdDiscovery.this) {
                            if (tracker.currentEpoch() != startEpoch) {
                                return;
                            }
                            final String rawName = serviceInfo.getServiceName();
                            final String key = rawName != null ? rawName.trim() : "";
                            final Iterator<PendingResolve> it = pendingResolves.iterator();
                            while (it.hasNext()) {
                                if (it.next().ticket.serviceKey.equals(key)) {
                                    it.remove();
                                }
                            }
                            lost = tracker.onServiceLost(rawName);
                        }
                        if (lost != null && listener != null) {
                            if (lost.removed != null) {
                                listener.onHostLost(lost.removed);
                            }
                            listener.onHostsUpdated(lost.snapshot);
                        }
                    }
                };
                discoveryListener = createdListener;
                manager = nsdManager;
            } catch (Throwable ignored) {
                stop();
                return;
            }
        }
        if (listener != null) {
            listener.onHostsUpdated(emptySnapshot);
        }
        try {
            manager.discoverServices(
                SERVICE_TYPE, NsdManager.PROTOCOL_DNS_SD, createdListener);
        } catch (Throwable ignored) {
            stop();
        }
    }

    private void enqueueResolve(long expectedEpoch, NsdServiceInfo serviceInfo) {
        final PendingResolve next;
        final NsdManager manager;
        synchronized (this) {
            if (!tracker.isActive() || tracker.currentEpoch() != expectedEpoch
                    || nsdManager == null || serviceInfo == null) {
                return;
            }
            final LanClientPolicy.NsdDiscoveryTracker.ResolveTicket ticket =
                tracker.onServiceFound(serviceInfo.getServiceName());
            if (ticket == null) {
                return;
            }
            final PendingResolve item = new PendingResolve(ticket, serviceInfo);
            if (resolving) {
                pendingResolves.addLast(item);
                return;
            }
            resolving = true;
            next = item;
            manager = nsdManager;
        }
        resolveNext(manager, next);
    }

    private void onResolveFinished(long finishedEpoch) {
        PendingResolve next = null;
        final NsdManager manager;
        synchronized (this) {
            if (!tracker.isActive() || tracker.currentEpoch() != finishedEpoch
                    || nsdManager == null) {
                resolving = false;
                return;
            }
            while (!pendingResolves.isEmpty()) {
                final PendingResolve candidate = pendingResolves.removeFirst();
                if (tracker.isTicketCurrent(candidate.ticket)) {
                    next = candidate;
                    break;
                }
            }
            if (next == null) {
                resolving = false;
                return;
            }
            manager = nsdManager;
        }
        resolveNext(manager, next);
    }

    @SuppressWarnings("deprecation")
    private void resolveNext(NsdManager manager, PendingResolve item) {
        final LanClientPolicy.NsdDiscoveryTracker.ResolveTicket ticket = item.ticket;
        try {
            manager.resolveService(item.serviceInfo, new NsdManager.ResolveListener() {
                @Override
                public void onResolveFailed(NsdServiceInfo info, int errorCode) {
                    onResolveFinished(ticket.epoch);
                }

                @Override
                public void onServiceResolved(NsdServiceInfo resolved) {
                    List<LanClientPolicy.LanHostEntry> snapshot = null;
                    try {
                        if (resolved == null || !tracker.isTicketCurrent(ticket)) {
                            return;
                        }
                        final InetAddress addr = resolved.getHost();
                        if (addr == null) {
                            return;
                        }
                        final String ip = addr.getHostAddress();
                        if (!LanClientPolicy.isPrivateLanAddress(ip, false)) {
                            return;
                        }
                        final int port = resolved.getPort() > 0
                            ? resolved.getPort() : LanClientPolicy.DEFAULT_TCP_PORT;
                        final String name = resolved.getServiceName() != null
                            ? resolved.getServiceName() : ip;
                        String osTag = "desktop";
                        String fp = "";
                        final Map<String, byte[]> attrs = resolved.getAttributes();
                        if (attrs != null) {
                            final byte[] osBytes = attrs.get("os");
                            if (osBytes != null && osBytes.length > 0) {
                                osTag = new String(osBytes);
                            }
                            final byte[] fpBytes = attrs.get("fp");
                            if (fpBytes != null && fpBytes.length > 0) {
                                fp = new String(fpBytes);
                            }
                        }
                        final LanClientPolicy.LanHostEntry entry = new LanClientPolicy.LanHostEntry(
                            ip, port, name, osTag, fp, true, false, System.currentTimeMillis());
                        snapshot = tracker.onServiceResolved(ticket, entry);
                    } finally {
                        if (snapshot != null && listener != null) {
                            listener.onHostsUpdated(snapshot);
                        }
                        onResolveFinished(ticket.epoch);
                    }
                }
            });
        } catch (Throwable ignored) {
            onResolveFinished(ticket.epoch);
        }
    }

    List<LanClientPolicy.LanHostEntry> currentHosts() {
        return tracker.currentHosts();
    }

    void stop() {
        final List<LanClientPolicy.LanHostEntry> emptySnapshot;
        final NsdManager manager;
        final NsdManager.DiscoveryListener prevListener;
        synchronized (this) {
            final boolean wasActive = tracker.isActive();
            emptySnapshot = tracker.beginStop();
            pendingResolves.clear();
            resolving = false;
            manager = nsdManager;
            prevListener = discoveryListener;
            discoveryListener = null;
            releaseMulticastLock();
            if (!wasActive) {
                return;
            }
        }
        if (manager != null && prevListener != null) {
            try {
                manager.stopServiceDiscovery(prevListener);
            } catch (Throwable ignored) {
            }
        }
        if (listener != null) {
            listener.onHostsUpdated(emptySnapshot);
        }
    }

    private void acquireMulticastLock() {
        try {
            if (multicastLock == null) {
                final WifiManager wm = (WifiManager) appContext.getSystemService(Context.WIFI_SERVICE);
                if (wm != null) {
                    multicastLock = wm.createMulticastLock("deskmate_lan_nsd");
                    multicastLock.setReferenceCounted(false);
                }
            }
            if (multicastLock != null && !multicastLock.isHeld()) {
                multicastLock.acquire();
            }
        } catch (Throwable ignored) {
        }
    }

    private void releaseMulticastLock() {
        try {
            if (multicastLock != null && multicastLock.isHeld()) {
                multicastLock.release();
            }
        } catch (Throwable ignored) {
        }
    }
}
