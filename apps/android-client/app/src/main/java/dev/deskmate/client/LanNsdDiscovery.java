package dev.deskmate.client;

import android.content.Context;
import android.net.nsd.NsdManager;
import android.net.nsd.NsdServiceInfo;
import android.net.wifi.WifiManager;

import java.net.InetAddress;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Deque;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * Pure Android SDK NSD (_deskmate._tcp.) + WifiManager.MulticastLock discovery
 * helper. Zero third-party dependencies; strictly enforces private-LAN IPv4
 * validation on every resolved address.
 */
final class LanNsdDiscovery {
    private static final String SERVICE_TYPE = "_deskmate._tcp.";

    interface Listener {
        void onHostsUpdated(List<LanClientPolicy.LanHostEntry> hosts);
    }

    private final Context appContext;
    private final Listener listener;
    private final Map<String, LanClientPolicy.LanHostEntry> discovered = new LinkedHashMap<>();
    private final Deque<NsdServiceInfo> pendingResolves = new ArrayDeque<>();
    private boolean resolving;
    private NsdManager nsdManager;
    private NsdManager.DiscoveryListener discoveryListener;
    private WifiManager.MulticastLock multicastLock;
    private volatile boolean active;

    LanNsdDiscovery(Context context, Listener listener) {
        this.appContext = context.getApplicationContext();
        this.listener = listener;
    }

    synchronized void start() {
        if (active) {
            return;
        }
        active = true;
        discovered.clear();
        pendingResolves.clear();
        resolving = false;
        acquireMulticastLock();
        try {
            nsdManager = (NsdManager) appContext.getSystemService(Context.NSD_SERVICE);
            if (nsdManager == null) {
                return;
            }
            discoveryListener = new NsdManager.DiscoveryListener() {
                @Override
                public void onStartDiscoveryFailed(String serviceType, int errorCode) {
                    stop();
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
                    if (!active || serviceInfo == null) {
                        return;
                    }
                    enqueueResolve(serviceInfo);
                }

                @Override
                public void onServiceLost(NsdServiceInfo serviceInfo) {
                    if (serviceInfo == null) {
                        return;
                    }
                    final List<LanClientPolicy.LanHostEntry> snapshot;
                    synchronized (LanNsdDiscovery.this) {
                        discovered.remove(serviceInfo.getServiceName());
                        snapshot = new ArrayList<>(discovered.values());
                    }
                    if (listener != null) {
                        listener.onHostsUpdated(snapshot);
                    }
                }
            };
            nsdManager.discoverServices(
                SERVICE_TYPE, NsdManager.PROTOCOL_DNS_SD, discoveryListener);
        } catch (Throwable ignored) {
            stop();
        }
    }

    private void enqueueResolve(NsdServiceInfo serviceInfo) {
        final NsdServiceInfo next;
        final NsdManager manager;
        synchronized (this) {
            if (!active || nsdManager == null || serviceInfo == null) {
                return;
            }
            if (resolving) {
                pendingResolves.addLast(serviceInfo);
                return;
            }
            resolving = true;
            next = serviceInfo;
            manager = nsdManager;
        }
        resolveNext(manager, next);
    }

    private void onResolveFinished() {
        final NsdServiceInfo next;
        final NsdManager manager;
        synchronized (this) {
            if (!active || nsdManager == null || pendingResolves.isEmpty()) {
                resolving = false;
                return;
            }
            next = pendingResolves.removeFirst();
            manager = nsdManager;
        }
        resolveNext(manager, next);
    }

    @SuppressWarnings("deprecation")
    private void resolveNext(NsdManager manager, NsdServiceInfo serviceInfo) {
        try {
            manager.resolveService(serviceInfo, new NsdManager.ResolveListener() {
                @Override
                public void onResolveFailed(NsdServiceInfo info, int errorCode) {
                    onResolveFinished();
                }

                @Override
                public void onServiceResolved(NsdServiceInfo resolved) {
                    try {
                        if (!active || resolved == null) {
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
                        final List<LanClientPolicy.LanHostEntry> snapshot;
                        synchronized (LanNsdDiscovery.this) {
                            discovered.put(name, entry);
                            snapshot = new ArrayList<>(discovered.values());
                        }
                        if (listener != null) {
                            listener.onHostsUpdated(snapshot);
                        }
                    } finally {
                        onResolveFinished();
                    }
                }
            });
        } catch (Throwable ignored) {
            onResolveFinished();
        }
    }

    synchronized List<LanClientPolicy.LanHostEntry> currentHosts() {
        return new ArrayList<>(discovered.values());
    }

    synchronized void stop() {
        if (!active) {
            releaseMulticastLock();
            return;
        }
        active = false;
        pendingResolves.clear();
        resolving = false;
        if (nsdManager != null && discoveryListener != null) {
            try {
                nsdManager.stopServiceDiscovery(discoveryListener);
            } catch (Throwable ignored) {
            }
        }
        discoveryListener = null;
        releaseMulticastLock();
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
