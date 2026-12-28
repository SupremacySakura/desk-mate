package dev.deskmate.client;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Pure-Java LAN client policy (zero android.* / org.json.* dependencies so it
 * compiles and runs on host JDK 17 in run_android_logic_test.sh):
 * - RFC1918 + RFC3927 private IPv4 guard (rejects public IPs, hostnames, 0.0.0.0)
 * - Offline deskmate://pair?v=2&... URI parser
 * - NSD + UDP + trusted host merge & dedup
 * - Friendly Chinese transport/error/FEC labels
 */
final class LanClientPolicy {
    static final int DEFAULT_TCP_PORT = 19820;
    static final int FEC_AUTO = 0;
    static final int FEC_OFF = 1;
    static final int FEC_HIGH = 2;
    static final long HOST_TTL_MS = 12_000L;

    static final class ParsedPairingUri {
        final boolean valid;
        final String ip;
        final int port;
        final String fingerprint;
        final String token;
        final String hostName;
        final String error;

        ParsedPairingUri(boolean valid, String ip, int port, String fingerprint,
                         String token, String hostName, String error) {
            this.valid = valid;
            this.ip = ip != null ? ip : "";
            this.port = port;
            this.fingerprint = fingerprint != null ? fingerprint : "";
            this.token = token != null ? token : "";
            this.hostName = hostName != null ? hostName : "";
            this.error = error != null ? error : "";
        }

        static ParsedPairingUri fail(String error) {
            return new ParsedPairingUri(false, "", 0, "", "", "", error);
        }
    }

    static final class LanHostEntry {
        final String ip;
        final int port;
        final String hostName;
        final String osTag;
        final String fingerprint;
        final boolean online;
        final boolean trusted;
        final long lastSeenMs;
        final boolean isUsbIp;

        LanHostEntry(String ip, int port, String hostName, String osTag,
                     String fingerprint, boolean online, boolean trusted,
                     long lastSeenMs) {
            this(ip, port, hostName, osTag, fingerprint, online, trusted, lastSeenMs, false);
        }

        LanHostEntry(String ip, int port, String hostName, String osTag,
                     String fingerprint, boolean online, boolean trusted,
                     long lastSeenMs, boolean isUsbIp) {
            this.ip = ip != null ? ip.trim() : "";
            this.port = port > 0 && port <= 65535 ? port : DEFAULT_TCP_PORT;
            this.hostName = (hostName != null && !hostName.trim().isEmpty())
                ? hostName.trim() : this.ip;
            this.osTag = normalizeOsTag(osTag);
            this.fingerprint = fingerprint != null ? fingerprint.trim() : "";
            this.online = online;
            this.trusted = trusted;
            this.lastSeenMs = lastSeenMs;
            this.isUsbIp = isUsbIp;
        }
    }

    /**
     * Pure-Java 12-second TTL anti-flicker discovery cache with USB-IP priority
     * and immediate stale IP eviction on connection failure.
     */
    static final class LanDiscoveryCache {
        private static final class CachedEntry {
            LanHostEntry host;
            long seenAtMs;

            CachedEntry(LanHostEntry host, long seenAtMs) {
                this.host = host;
                this.seenAtMs = seenAtMs;
            }
        }

        private final Map<String, CachedEntry> entries = new LinkedHashMap<>();

        synchronized List<LanHostEntry> update(List<LanHostEntry> freshHosts, long nowMs) {
            final Map<String, LanHostEntry> batch = new LinkedHashMap<>();
            if (freshHosts != null) {
                for (final LanHostEntry entry : freshHosts) {
                    if (entry == null || !entry.online) {
                        continue;
                    }
                    if (!entry.ip.isEmpty() && !isPrivateLanAddress(entry.ip, false)) {
                        continue;
                    }
                    final String key = hostKey(entry);
                    if (key.isEmpty()) {
                        continue;
                    }
                    final LanHostEntry prev = batch.get(key);
                    if (prev == null) {
                        batch.put(key, entry);
                    } else {
                        batch.put(key, mergePair(prev, entry));
                    }
                }
            }

            for (final Map.Entry<String, LanHostEntry> item : batch.entrySet()) {
                final String key = item.getKey();
                final LanHostEntry incoming = item.getValue();
                final CachedEntry existing = entries.get(key);
                if (existing != null
                        && existing.host.isUsbIp
                        && !incoming.isUsbIp
                        && (nowMs - existing.seenAtMs) <= HOST_TTL_MS) {
                    // Never downgrade an active USB-IP host to Wi-Fi while within TTL.
                    final String name = (!existing.host.hostName.isEmpty()
                        && !existing.host.hostName.equals(existing.host.ip))
                        ? existing.host.hostName : incoming.hostName;
                    final String os = !"desktop".equals(existing.host.osTag)
                        ? existing.host.osTag : incoming.osTag;
                    final String fp = !existing.host.fingerprint.isEmpty()
                        ? existing.host.fingerprint : incoming.fingerprint;
                    existing.host = new LanHostEntry(
                        existing.host.ip,
                        existing.host.port,
                        name,
                        os,
                        fp,
                        true,
                        existing.host.trusted || incoming.trusted,
                        Math.max(existing.host.lastSeenMs, incoming.lastSeenMs),
                        true);
                    continue;
                }
                entries.put(key, new CachedEntry(incoming, nowMs));
            }

            final List<String> expiredKeys = new ArrayList<>();
            for (final Map.Entry<String, CachedEntry> item : entries.entrySet()) {
                if (batch.containsKey(item.getKey())) {
                    continue;
                }
                if ((nowMs - item.getValue().seenAtMs) > HOST_TTL_MS) {
                    expiredKeys.add(item.getKey());
                }
            }
            for (final String k : expiredKeys) {
                entries.remove(k);
            }
            return sortedSnapshotLocked();
        }

        synchronized List<LanHostEntry> upsert(LanHostEntry host, long nowMs) {
            if (host != null && host.online
                    && (host.ip.isEmpty() || isPrivateLanAddress(host.ip, false))) {
                final String key = hostKey(host);
                if (!key.isEmpty()) {
                    final CachedEntry existing = entries.get(key);
                    if (existing != null && existing.host.isUsbIp && !host.isUsbIp
                            && (nowMs - existing.seenAtMs) <= HOST_TTL_MS) {
                        existing.host = mergePair(existing.host, host);
                    } else {
                        entries.put(key, new CachedEntry(host, nowMs));
                    }
                }
            }
            return sortedSnapshotLocked();
        }

        synchronized boolean evictIp(String rawIp) {
            return evictHost(rawIp, "");
        }

        synchronized boolean evictHost(String rawIp, String rawFingerprint) {
            final String ip = rawIp != null ? rawIp.trim() : "";
            final String fp = rawFingerprint != null ? rawFingerprint.trim() : "";
            if (ip.isEmpty() && fp.isEmpty()) {
                return false;
            }
            final List<String> toRemove = new ArrayList<>();
            for (final Map.Entry<String, CachedEntry> item : entries.entrySet()) {
                final LanHostEntry h = item.getValue().host;
                final boolean ipMatch = !ip.isEmpty() && h.ip.equalsIgnoreCase(ip);
                final boolean fpMatch = !fp.isEmpty() && !h.fingerprint.isEmpty()
                    && h.fingerprint.equalsIgnoreCase(fp);
                if (ipMatch || fpMatch) {
                    toRemove.add(item.getKey());
                }
            }
            for (final String k : toRemove) {
                entries.remove(k);
            }
            return !toRemove.isEmpty();
        }

        synchronized List<LanHostEntry> snapshot(long nowMs) {
            final List<String> expiredKeys = new ArrayList<>();
            for (final Map.Entry<String, CachedEntry> item : entries.entrySet()) {
                if ((nowMs - item.getValue().seenAtMs) > HOST_TTL_MS) {
                    expiredKeys.add(item.getKey());
                }
            }
            for (final String k : expiredKeys) {
                entries.remove(k);
            }
            return sortedSnapshotLocked();
        }

        synchronized void clear() {
            entries.clear();
        }

        private List<LanHostEntry> sortedSnapshotLocked() {
            final List<LanHostEntry> out = new ArrayList<>(entries.size());
            for (final CachedEntry item : entries.values()) {
                out.add(item.host);
            }
            sortHosts(out);
            return out;
        }
    }

    /**
     * Pure-Java state machine guarding manual LAN unicast probes against stale
     * callbacks, dialog close/reopen races, Activity teardown, and IP edits.
     */
    static final class ManualLanProbeState {
        private long requestGen;
        private boolean dialogOpen;
        private boolean probing;
        private long activeProbeGen;
        private String activeProbeIp = "";
        private String boundIp = "";
        private int boundPort = DEFAULT_TCP_PORT;
        private String boundFingerprint = "";
        private String boundHostName = "";

        private static String norm(String raw) {
            return raw != null ? raw.trim() : "";
        }

        void onDialogOpened(String prefillIp, int prefillPort, String prefillTitle) {
            requestGen++;
            dialogOpen = true;
            probing = false;
            activeProbeGen = 0L;
            activeProbeIp = "";
            final String ip = norm(prefillIp);
            final String title = norm(prefillTitle);
            if (!ip.isEmpty() && !title.isEmpty()) {
                boundIp = ip;
                boundPort = prefillPort > 0 && prefillPort <= 65535 ? prefillPort : DEFAULT_TCP_PORT;
                boundFingerprint = "";
                boundHostName = title;
            } else {
                clearBoundMetadata();
            }
        }

        void onDialogClosed() {
            dialogOpen = false;
            probing = false;
            requestGen++;
            activeProbeGen = 0L;
            activeProbeIp = "";
            clearBoundMetadata();
        }

        boolean onIpChanged(String newRawIp) {
            final String nextIp = norm(newRawIp);
            final boolean changedFromBound = !boundIp.isEmpty() && !boundIp.equals(nextIp);
            final boolean changedFromActive = probing && !activeProbeIp.equals(nextIp);
            if (changedFromBound || changedFromActive) {
                clearBoundMetadata();
                probing = false;
                requestGen++;
                activeProbeGen = 0L;
                activeProbeIp = "";
                return true;
            }
            return false;
        }

        long beginProbe(String rawIp) {
            final String ip = norm(rawIp);
            if (!dialogOpen || ip.isEmpty()) {
                return 0L;
            }
            requestGen++;
            probing = true;
            activeProbeGen = requestGen;
            activeProbeIp = ip;
            return activeProbeGen;
        }

        boolean canApplyProbeResult(long token, String currentRawIp) {
            if (!dialogOpen || token <= 0L || token != requestGen || token != activeProbeGen) {
                return false;
            }
            return activeProbeIp.equals(norm(currentRawIp));
        }

        boolean applyProbeResult(long token, String currentRawIp, LanHostEntry hit) {
            if (!canApplyProbeResult(token, currentRawIp)) {
                return false;
            }
            probing = false;
            activeProbeGen = 0L;
            activeProbeIp = "";
            if (hit != null) {
                boundIp = norm(hit.ip);
                boundPort = hit.port > 0 && hit.port <= 65535 ? hit.port : DEFAULT_TCP_PORT;
                boundFingerprint = norm(hit.fingerprint);
                boundHostName = norm(hit.hostName);
            } else {
                clearBoundMetadata();
            }
            return true;
        }

        boolean isProbing() {
            return probing;
        }

        String getBoundIp() {
            return boundIp;
        }

        int getBoundPort() {
            return boundPort;
        }

        String getBoundFingerprintFor(String submittedRawIp) {
            final String ip = norm(submittedRawIp);
            return (!boundIp.isEmpty() && boundIp.equals(ip)) ? boundFingerprint : "";
        }

        String getBoundHostNameFor(String submittedRawIp) {
            final String ip = norm(submittedRawIp);
            return (!boundIp.isEmpty() && boundIp.equals(ip)) ? boundHostName : "";
        }

        private void clearBoundMetadata() {
            boundIp = "";
            boundPort = DEFAULT_TCP_PORT;
            boundFingerprint = "";
            boundHostName = "";
        }
    }

    /**
     * Pure-Java NSD discovery state machine tracking a monotonic discovery epoch
     * and per-service instance generation/tombstone so late resolve callbacks
     * never resurrect offline hosts or leak across stop/start boundaries.
     */
    static final class NsdDiscoveryTracker {
        static final class ResolveTicket {
            final long epoch;
            final String serviceKey;
            final long instanceGen;

            ResolveTicket(long epoch, String serviceKey, long instanceGen) {
                this.epoch = epoch;
                this.serviceKey = serviceKey;
                this.instanceGen = instanceGen;
            }
        }

        static final class LostResult {
            final LanHostEntry removed;
            final List<LanHostEntry> snapshot;

            LostResult(LanHostEntry removed, List<LanHostEntry> snapshot) {
                this.removed = removed;
                this.snapshot = snapshot;
            }
        }

        private static final class ServiceState {
            final long gen;
            final boolean lost;

            ServiceState(long gen, boolean lost) {
                this.gen = gen;
                this.lost = lost;
            }
        }

        private final Map<String, LanHostEntry> discovered = new LinkedHashMap<>();
        private final Map<String, ServiceState> serviceStates = new LinkedHashMap<>();
        private long discoveryEpoch;
        private long nextInstanceGen;
        private boolean active;

        synchronized boolean isActive() {
            return active;
        }

        synchronized long currentEpoch() {
            return discoveryEpoch;
        }

        synchronized List<LanHostEntry> beginStart() {
            active = true;
            discoveryEpoch++;
            discovered.clear();
            serviceStates.clear();
            return Collections.emptyList();
        }

        synchronized List<LanHostEntry> beginStop() {
            active = false;
            discoveryEpoch++;
            discovered.clear();
            serviceStates.clear();
            return Collections.emptyList();
        }

        synchronized ResolveTicket onServiceFound(String rawServiceName) {
            if (!active) {
                return null;
            }
            final String key = normalizeServiceKey(rawServiceName);
            if (key.isEmpty()) {
                return null;
            }
            final long gen = ++nextInstanceGen;
            serviceStates.put(key, new ServiceState(gen, false));
            return new ResolveTicket(discoveryEpoch, key, gen);
        }

        synchronized boolean isTicketCurrent(ResolveTicket ticket) {
            if (!active || ticket == null || ticket.epoch != discoveryEpoch) {
                return false;
            }
            final ServiceState state = serviceStates.get(ticket.serviceKey);
            return state != null && !state.lost && state.gen == ticket.instanceGen;
        }

        synchronized LostResult onServiceLost(String rawServiceName) {
            if (!active) {
                return null;
            }
            final String key = normalizeServiceKey(rawServiceName);
            if (key.isEmpty()) {
                return null;
            }
            final long gen = ++nextInstanceGen;
            serviceStates.put(key, new ServiceState(gen, true));
            final LanHostEntry removed = discovered.remove(key);
            return new LostResult(removed, new ArrayList<>(discovered.values()));
        }

        synchronized List<LanHostEntry> onServiceResolved(ResolveTicket ticket, LanHostEntry entry) {
            if (entry == null || !isTicketCurrent(ticket)) {
                return null;
            }
            discovered.put(ticket.serviceKey, entry);
            return new ArrayList<>(discovered.values());
        }

        synchronized List<LanHostEntry> currentHosts() {
            return new ArrayList<>(discovered.values());
        }

        private static String normalizeServiceKey(String raw) {
            return raw != null ? raw.trim() : "";
        }
    }

    private LanClientPolicy() {}

    static String normalizeOsTag(String raw) {
        if (raw == null) {
            return "desktop";
        }
        final String lower = raw.trim().toLowerCase(Locale.US);
        if (lower.contains("mac") || lower.contains("darwin")) {
            return "macos";
        }
        if (lower.contains("win")) {
            return "windows";
        }
        return "desktop";
    }

    /**
     * Strict numeric IPv4 private-LAN validation mirroring C++
     * deskmate::lan::validate_lan_address(ip, allow_loopback).
     * Rejects hostnames, public IPv4, 0.0.0.0, broadcast, multicast, and IPv6.
     */
    static boolean isPrivateLanIpv4(String rawIp, boolean allowLoopback) {
        if (rawIp == null) {
            return false;
        }
        final String ip = rawIp.trim();
        if (ip.isEmpty() || ip.length() > 15) {
            return false;
        }
        final int[] octets = new int[4];
        int part = 0;
        int idx = 0;
        final int len = ip.length();
        while (idx < len && part < 4) {
            int digits = 0;
            int val = 0;
            final int start = idx;
            while (idx < len && ip.charAt(idx) != '.') {
                final char c = ip.charAt(idx);
                if (c < '0' || c > '9') {
                    return false;
                }
                val = val * 10 + (c - '0');
                digits++;
                if (digits > 3 || val > 255) {
                    return false;
                }
                idx++;
            }
            if (digits == 0) {
                return false;
            }
            if (digits > 1 && ip.charAt(start) == '0') {
                return false;
            }
            octets[part++] = val;
            if (idx < len) {
                if (ip.charAt(idx) != '.' || part >= 4) {
                    return false;
                }
                idx++;
                if (idx == len) {
                    return false;
                }
            }
        }
        if (part != 4 || idx != len) {
            return false;
        }
        final int a = octets[0];
        final int b = octets[1];
        if (a == 10) {
            return true;
        }
        if (a == 172 && b >= 16 && b <= 31) {
            return true;
        }
        if (a == 192 && b == 168) {
            return true;
        }
        if (a == 169 && b == 254) {
            return true;
        }
        if (a == 100 && b >= 64 && b <= 127) {
            return true;
        }
        if (allowLoopback && a == 127) {
            return true;
        }
        return false;
    }

    /**
     * Strict numeric IPv6 private-LAN validation allowing ULA (fc00::/7),
     * link-local (fe80::/10, optional %zone), and loopback (::1 when allowed).
     */
    static boolean isPrivateLanIpv6(String rawIp, boolean allowLoopback) {
        if (rawIp == null) {
            return false;
        }
        String ip = rawIp.trim();
        if (ip.isEmpty()) {
            return false;
        }
        if (ip.startsWith("[")) {
            if (!ip.endsWith("]") || ip.length() < 3) {
                return false;
            }
            ip = ip.substring(1, ip.length() - 1).trim();
        }
        final int pct = ip.indexOf('%');
        if (pct >= 0) {
            final String zone = ip.substring(pct + 1);
            if (zone.isEmpty() || zone.indexOf('%') >= 0 || zone.indexOf('/') >= 0) {
                return false;
            }
            for (int i = 0; i < zone.length(); i++) {
                if (Character.isWhitespace(zone.charAt(i))) {
                    return false;
                }
            }
            ip = ip.substring(0, pct);
        }
        if (ip.indexOf(':') < 0 || ip.indexOf('.') >= 0) {
            return false;
        }
        final int doubleColon = ip.indexOf("::");
        if (doubleColon >= 0 && ip.indexOf("::", doubleColon + 2) >= 0) {
            return false;
        }
        final int[] words = new int[8];
        if (doubleColon >= 0) {
            final String leftStr = ip.substring(0, doubleColon);
            final String rightStr = ip.substring(doubleColon + 2);
            final int[] left = parseIpv6Groups(leftStr);
            final int[] right = parseIpv6Groups(rightStr);
            if (left == null || right == null || left.length + right.length >= 8) {
                return false;
            }
            for (int i = 0; i < left.length; i++) {
                words[i] = left[i];
            }
            final int rightOffset = 8 - right.length;
            for (int i = 0; i < right.length; i++) {
                words[rightOffset + i] = right[i];
            }
        } else {
            final int[] all = parseIpv6Groups(ip);
            if (all == null || all.length != 8) {
                return false;
            }
            System.arraycopy(all, 0, words, 0, 8);
        }
        if ((words[0] & 0xFE00) == 0xFC00) {
            return true;
        }
        if ((words[0] & 0xFFC0) == 0xFE80) {
            return true;
        }
        if (allowLoopback
                && words[0] == 0 && words[1] == 0 && words[2] == 0 && words[3] == 0
                && words[4] == 0 && words[5] == 0 && words[6] == 0 && words[7] == 1) {
            return true;
        }
        return false;
    }

    private static int[] parseIpv6Groups(String segment) {
        if (segment.isEmpty()) {
            return new int[0];
        }
        if (segment.startsWith(":") || segment.endsWith(":")) {
            return null;
        }
        final String[] parts = segment.split(":", -1);
        if (parts.length > 8) {
            return null;
        }
        final int[] out = new int[parts.length];
        for (int i = 0; i < parts.length; i++) {
            final String p = parts[i];
            if (p.isEmpty() || p.length() > 4) {
                return null;
            }
            int val = 0;
            for (int j = 0; j < p.length(); j++) {
                final int hv = hexVal((byte) p.charAt(j));
                if (hv < 0) {
                    return null;
                }
                val = (val << 4) | hv;
            }
            out[i] = val;
        }
        return out;
    }

    /**
     * Strict numeric IPv4 check for RFC 6598 CGNAT / Tailscale range (100.64.0.0/10).
     */
    static boolean isCgnatTailscaleIpv4(String rawIp) {
        if (rawIp == null) {
            return false;
        }
        final String ip = rawIp.trim();
        if (ip.isEmpty() || ip.length() > 15) {
            return false;
        }
        final int[] octets = new int[4];
        int part = 0;
        int idx = 0;
        final int len = ip.length();
        while (idx < len && part < 4) {
            int digits = 0;
            int val = 0;
            final int start = idx;
            while (idx < len && ip.charAt(idx) != '.') {
                final char c = ip.charAt(idx);
                if (c < '0' || c > '9') {
                    return false;
                }
                val = val * 10 + (c - '0');
                digits++;
                if (digits > 3 || val > 255) {
                    return false;
                }
                idx++;
            }
            if (digits == 0) {
                return false;
            }
            if (digits > 1 && ip.charAt(start) == '0') {
                return false;
            }
            octets[part++] = val;
            if (idx < len) {
                if (ip.charAt(idx) != '.' || part >= 4) {
                    return false;
                }
                idx++;
                if (idx == len) {
                    return false;
                }
            }
        }
        if (part != 4 || idx != len) {
            return false;
        }
        return octets[0] == 100 && octets[1] >= 64 && octets[1] <= 127;
    }

    static boolean isPrivateLanAddress(String rawIp, boolean allowLoopback) {
        return isPrivateLanIpv4(rawIp, allowLoopback) || isPrivateLanIpv6(rawIp, allowLoopback);
    }

    static boolean isValidPin(String rawPin) {
        if (rawPin == null) {
            return false;
        }
        final String pin = rawPin.trim();
        if (pin.length() != 6) {
            return false;
        }
        for (int i = 0; i < 6; i++) {
            final char c = pin.charAt(i);
            if (c < '0' || c > '9') {
                return false;
            }
        }
        return true;
    }

    static ParsedPairingUri parsePairingUri(String rawUri, boolean allowLoopback) {
        if (rawUri == null) {
            return ParsedPairingUri.fail("配对链接为空");
        }
        final String uri = rawUri.trim();
        final String prefix = "deskmate://pair?";
        if (!uri.startsWith(prefix)) {
            return ParsedPairingUri.fail("仅支持 deskmate://pair 配对链接");
        }
        final String query = uri.substring(prefix.length());
        String version = "";
        String ip = "";
        String portStr = "";
        String fp = "";
        String tok = "";
        String name = "";
        final String[] pairs = query.split("&");
        for (final String pair : pairs) {
            if (pair.isEmpty()) {
                continue;
            }
            final int eq = pair.indexOf('=');
            if (eq <= 0) {
                continue;
            }
            final String key = pair.substring(0, eq);
            final String val = percentDecode(pair.substring(eq + 1));
            if ("v".equals(key)) {
                version = val;
            } else if ("ip".equals(key)) {
                ip = val;
            } else if ("port".equals(key)) {
                portStr = val;
            } else if ("fp".equals(key)) {
                fp = val;
            } else if ("tok".equals(key)) {
                tok = val;
            } else if ("name".equals(key)) {
                name = val;
            }
        }
        if (!"2".equals(version)) {
            return ParsedPairingUri.fail("不支持的配对协议版本");
        }
        if (!isPrivateLanAddress(ip, allowLoopback)) {
            return ParsedPairingUri.fail("仅允许连接局域网私网 IP 地址");
        }
        int port = DEFAULT_TCP_PORT;
        if (!portStr.isEmpty()) {
            try {
                port = Integer.parseInt(portStr);
            } catch (NumberFormatException ignored) {
                return ParsedPairingUri.fail("无效的局域网端口");
            }
        }
        if (port <= 0 || port > 65535) {
            return ParsedPairingUri.fail("无效的局域网端口");
        }
        if (fp.trim().isEmpty() || tok.trim().isEmpty()) {
            return ParsedPairingUri.fail("配对二维码缺少指纹或令牌");
        }
        return new ParsedPairingUri(
            true, ip.trim(), port, fp.trim(), tok.trim(), name.trim(), "");
    }

    private static String percentDecode(String input) {
        if (input == null || input.indexOf('%') < 0 && input.indexOf('+') < 0) {
            return input != null ? input : "";
        }
        final byte[] raw = input.getBytes(StandardCharsets.UTF_8);
        final byte[] out = new byte[raw.length];
        int o = 0;
        for (int i = 0; i < raw.length; i++) {
            final byte b = raw[i];
            if (b == '+') {
                out[o++] = ' ';
            } else if (b == '%' && i + 2 < raw.length) {
                final int hi = hexVal(raw[i + 1]);
                final int lo = hexVal(raw[i + 2]);
                if (hi >= 0 && lo >= 0) {
                    out[o++] = (byte) ((hi << 4) | lo);
                    i += 2;
                } else {
                    out[o++] = b;
                }
            } else {
                out[o++] = b;
            }
        }
        return new String(out, 0, o, StandardCharsets.UTF_8);
    }

    private static int hexVal(byte b) {
        if (b >= '0' && b <= '9') return b - '0';
        if (b >= 'a' && b <= 'f') return b - 'a' + 10;
        if (b >= 'A' && b <= 'F') return b - 'A' + 10;
        return -1;
    }

    static List<LanHostEntry> mergeHosts(List<LanHostEntry> nsdHosts,
                                         List<LanHostEntry> udpHosts,
                                         List<LanHostEntry> trustedHosts) {
        final Map<String, LanHostEntry> byKey = new LinkedHashMap<>();
        mergeInto(byKey, udpHosts);
        mergeInto(byKey, nsdHosts);
        mergeInto(byKey, trustedHosts);

        final List<LanHostEntry> out = new ArrayList<>(byKey.values());
        sortHosts(out);
        return out;
    }

    private static void sortHosts(List<LanHostEntry> out) {
        Collections.sort(out, new Comparator<LanHostEntry>() {
            @Override
            public int compare(LanHostEntry a, LanHostEntry b) {
                if (a.online != b.online) {
                    return a.online ? -1 : 1;
                }
                if (a.isUsbIp != b.isUsbIp) {
                    return a.isUsbIp ? -1 : 1;
                }
                if (a.trusted != b.trusted) {
                    return a.trusted ? -1 : 1;
                }
                final int nameCmp = a.hostName.compareToIgnoreCase(b.hostName);
                if (nameCmp != 0) {
                    return nameCmp;
                }
                return a.ip.compareTo(b.ip);
            }
        });
    }

    private static LanHostEntry mergePair(LanHostEntry existing, LanHostEntry entry) {
        final boolean existingOnlineUsb = existing.online && existing.isUsbIp;
        final boolean entryOnlineUsb = entry.online && entry.isUsbIp;
        final String ip;
        final int port;
        final boolean isUsbIp;
        if (entryOnlineUsb && !existingOnlineUsb) {
            ip = !entry.ip.isEmpty() ? entry.ip : existing.ip;
            port = entry.port;
            isUsbIp = true;
        } else if (existingOnlineUsb && !entryOnlineUsb) {
            ip = !existing.ip.isEmpty() ? existing.ip : entry.ip;
            port = existing.port;
            isUsbIp = true;
        } else {
            ip = !existing.ip.isEmpty() ? existing.ip : entry.ip;
            port = existing.online ? existing.port
                : (entry.online ? entry.port : existing.port);
            isUsbIp = existing.isUsbIp || entry.isUsbIp;
        }
        final String name = (!existing.hostName.isEmpty()
            && !existing.hostName.equals(existing.ip))
            ? existing.hostName : entry.hostName;
        final String os = !"desktop".equals(existing.osTag)
            ? existing.osTag : entry.osTag;
        final String fp = !existing.fingerprint.isEmpty()
            ? existing.fingerprint : entry.fingerprint;
        return new LanHostEntry(
            ip, port, name, os, fp,
            existing.online || entry.online,
            existing.trusted || entry.trusted,
            Math.max(existing.lastSeenMs, entry.lastSeenMs),
            isUsbIp);
    }

    private static void mergeInto(Map<String, LanHostEntry> byKey,
                                  List<LanHostEntry> source) {
        if (source == null) {
            return;
        }
        for (final LanHostEntry entry : source) {
            if (entry == null) {
                continue;
            }
            if (!entry.ip.isEmpty() && !isPrivateLanAddress(entry.ip, false)) {
                continue;
            }
            final String key = hostKey(entry);
            if (key.isEmpty()) {
                continue;
            }
            final LanHostEntry existing = byKey.get(key);
            if (existing == null) {
                byKey.put(key, entry);
            } else {
                byKey.put(key, mergePair(existing, entry));
            }
        }
    }

    private static String hostKey(LanHostEntry entry) {
        if (!entry.fingerprint.isEmpty()) {
            return "fp:" + entry.fingerprint.toLowerCase(Locale.US);
        }
        if (!entry.ip.isEmpty()) {
            return "addr:" + entry.ip + ":" + entry.port;
        }
        return "";
    }

    static boolean isUsbInterfaceName(String name) {
        if (name == null) {
            return false;
        }
        final String lower = name.trim().toLowerCase(Locale.US);
        if (lower.isEmpty()) {
            return false;
        }
        return lower.contains("rndis")
            || lower.contains("usb")
            || lower.contains("ncm")
            || lower.contains("ecm")
            || lower.contains("tether")
            || lower.contains("feth")
            || lower.contains("hisi");
    }

    static String prefixLengthToNetmask(int prefixLength) {
        if (prefixLength < 1 || prefixLength > 32) {
            return "";
        }
        final int mask = prefixLength == 32 ? 0xFFFFFFFF : (0xFFFFFFFF << (32 - prefixLength));
        return ((mask >>> 24) & 0xFF) + "."
            + ((mask >>> 16) & 0xFF) + "."
            + ((mask >>> 8) & 0xFF) + "."
            + (mask & 0xFF);
    }

    static boolean isUsbTransport(String transport) {
        return "lan_usb_ip_udp_fec".equals(transport)
            || "lan_usb_ip_tcp".equals(transport)
            || "lan_usb_ip".equals(transport)
            || "usb_ip_udp_fec".equals(transport)
            || "usb_ip_tcp".equals(transport)
            || "usb_ip".equals(transport);
    }

    static boolean isLanTransport(String transport) {
        return "lan".equals(transport)
            || "lan_udp".equals(transport)
            || "lan_udp_fec".equals(transport)
            || "lan_tcp".equals(transport)
            || isUsbTransport(transport);
    }

    /**
     * 3-tier arbitration: IP-over-USB > USB AOA > Wi-Fi LAN, and never let
     * unsolicited USB AOA clobber an active user-initiated LAN or USB-IP session.
     */
    static boolean shouldPreemptLanForUsbAoa(boolean wiredFirst,
                                             boolean lanActive,
                                             boolean lanIsUsbIp,
                                             boolean lanUserInitiated) {
        if (!lanActive) {
            return true;
        }
        if (lanIsUsbIp || lanUserInitiated) {
            return false;
        }
        return wiredFirst;
    }

    /**
     * Channel-scoped Home card deduplication so USB AOA and LAN entries for the
     * same host never hide each other while duplicate records within a single
     * channel (e.g., active LAN endpoint vs discovery list) are still merged.
     */
    static final class HomeCardDedup {
        private final Set<String> usbIds = new HashSet<>();
        private final Set<String> usbNames = new HashSet<>();
        private final Set<String> lanIds = new HashSet<>();
        private final Set<String> lanIps = new HashSet<>();
        private final Set<String> lanFingerprints = new HashSet<>();
        private final Set<String> lanNames = new HashSet<>();

        private static String norm(String raw) {
            return raw != null ? raw.trim().toLowerCase(Locale.US) : "";
        }

        void record(String channel, String id, String ip, String fingerprint, String hostName) {
            final String ch = norm(channel);
            final String nId = norm(id);
            final String nIp = norm(ip);
            final String nFp = norm(fingerprint);
            final String nName = norm(hostName);
            if ("usb".equals(ch)) {
                if (!nId.isEmpty()) usbIds.add(nId);
                if (!nName.isEmpty()) usbNames.add(nName);
            } else {
                if (!nId.isEmpty()) lanIds.add(nId);
                if (!nIp.isEmpty()) lanIps.add(nIp);
                if (!nFp.isEmpty()) lanFingerprints.add(nFp);
                if (!nName.isEmpty()) lanNames.add(nName);
            }
        }

        boolean shouldSkipLanHost(String ip, String fingerprint) {
            final String nIp = norm(ip);
            final String nFp = norm(fingerprint);
            return (!nIp.isEmpty() && lanIps.contains(nIp))
                || (!nFp.isEmpty() && lanFingerprints.contains(nFp));
        }

        boolean shouldSkipUsbStandby(String id, String hostName) {
            final String nId = norm(id);
            final String nName = norm(hostName);
            return (!nId.isEmpty() && usbIds.contains(nId))
                || (!nName.isEmpty() && usbNames.contains(nName));
        }

        boolean shouldSkipRecentHost(String channel, String id, String hostName) {
            final String ch = norm(channel);
            final String nId = norm(id);
            final String nName = norm(hostName);
            if ("usb".equals(ch)) {
                return (!nId.isEmpty() && usbIds.contains(nId))
                    || (!nName.isEmpty() && usbNames.contains(nName));
            }
            return (!nId.isEmpty() && lanIds.contains(nId))
                || (!nName.isEmpty() && lanNames.contains(nName));
        }
    }

    static boolean shouldPinAlternateChannelVisible(String pinnedChannel,
                                                    String pinnedName,
                                                    String candidateChannel,
                                                    String candidateName) {
        final String pCh = pinnedChannel != null ? pinnedChannel.trim().toLowerCase(Locale.US) : "";
        final String cCh = candidateChannel != null ? candidateChannel.trim().toLowerCase(Locale.US) : "";
        if (pCh.isEmpty() || cCh.isEmpty() || pCh.equals(cCh)) {
            return false;
        }
        final String pName = pinnedName != null ? pinnedName.trim().toLowerCase(Locale.US) : "";
        final String cName = candidateName != null ? candidateName.trim().toLowerCase(Locale.US) : "";
        return !pName.isEmpty() && pName.equals(cName);
    }

    /**
     * Keeps alternate-channel switch cards visibly rendered right below the
     * Home hero card (even when hostSwitcherExpanded is false):
     * - same-host alternate transport (USB AOA <-> LAN)
     * - any physically attached USB standby card while LAN is pinned
     * - any online LAN host while a USB hero card is not actively streaming
     */
    static boolean shouldPinCompanionHostVisible(String pinnedChannel,
                                                 String pinnedName,
                                                 boolean pinnedStreaming,
                                                 String candidateChannel,
                                                 String candidateName,
                                                 boolean candidateOnline,
                                                 boolean candidateRecentRecord) {
        if (shouldPinAlternateChannelVisible(
                pinnedChannel, pinnedName, candidateChannel, candidateName)) {
            return true;
        }
        final String pCh = pinnedChannel != null ? pinnedChannel.trim().toLowerCase(Locale.US) : "";
        final String cCh = candidateChannel != null ? candidateChannel.trim().toLowerCase(Locale.US) : "";
        if ("lan".equals(pCh) && "usb".equals(cCh) && candidateOnline && !candidateRecentRecord) {
            return true;
        }
        if ("usb".equals(pCh) && !pinnedStreaming
                && "lan".equals(cCh) && candidateOnline && !candidateRecentRecord) {
            return true;
        }
        return false;
    }

    /**
     * Shows an explicit disconnect/stop button on a pinned USB hero card when
     * it is not actively streaming (preparing / authorizing / error / stalled).
     */
    static boolean shouldShowHeroDisconnectAction(String pinnedChannel,
                                                  boolean pinnedActiveSession,
                                                  boolean pinnedFrameReady,
                                                  String linkStateName) {
        final String pCh = pinnedChannel != null ? pinnedChannel.trim().toLowerCase(Locale.US) : "";
        if (!"usb".equals(pCh) || pinnedFrameReady) {
            return false;
        }
        if (pinnedActiveSession) {
            return true;
        }
        final String state = linkStateName != null ? linkStateName.trim().toUpperCase(Locale.US) : "";
        return "CONNECTED".equals(state)
            || "AUTHORIZING".equals(state)
            || "ERROR".equals(state);
    }

    static boolean shouldUseInPlaceUsbReconnect(boolean lanSessionActive,
                                                boolean usbConnected,
                                                boolean started,
                                                String sessionStage) {
        if (lanSessionActive || !usbConnected || !started) {
            return false;
        }
        final String stage = sessionStage != null ? sessionStage.trim().toLowerCase(Locale.US) : "";
        if (stage.isEmpty()) {
            return false;
        }
        return !"disconnected".equals(stage)
            && !"stopped".equals(stage)
            && !"failed".equals(stage)
            && !"idle".equals(stage);
    }

    static boolean shouldEvictOnLanError(String code, String detail) {
        final String c = code != null ? code.trim().toLowerCase(Locale.US) : "";
        final String d = detail != null ? detail.trim().toLowerCase(Locale.US) : "";
        return "connect_failed".equals(c)
            || "handshake_timeout".equals(c)
            || "connect_refused".equals(c)
            || "connect_timeout".equals(c)
            || "connect_failed".equals(d)
            || "handshake_timeout".equals(d)
            || "connect_refused".equals(d)
            || "connect_timeout".equals(d);
    }

    static String formatTransportLabel(String transport) {
        if ("lan_usb_ip_udp_fec".equals(transport) || "usb_ip_udp_fec".equals(transport)) {
            return "USB 共享网络 (UDP+FEC)";
        }
        if ("lan_usb_ip_tcp".equals(transport) || "usb_ip_tcp".equals(transport)) {
            return "USB 共享网络 (TCP)";
        }
        if ("lan_usb_ip".equals(transport) || "usb_ip".equals(transport)) {
            return "USB 共享网络";
        }
        if ("lan_udp".equals(transport) || "lan_udp_fec".equals(transport)) {
            return "局域网 UDP+FEC";
        }
        if ("lan_tcp".equals(transport)) {
            return "局域网 TCP";
        }
        if ("lan".equals(transport)) {
            return "局域网";
        }
        if ("lan_connecting".equals(transport)) {
            return "局域网连接中";
        }
        if ("usb".equals(transport)) {
            return "USB 直连";
        }
        return "未连接";
    }

    static String formatHudTransportLabel(String transport) {
        if ("lan_usb_ip_udp_fec".equals(transport) || "usb_ip_udp_fec".equals(transport)) {
            return "USB-IP UDP";
        }
        if ("lan_usb_ip_tcp".equals(transport) || "usb_ip_tcp".equals(transport)) {
            return "USB-IP TCP";
        }
        if ("lan_usb_ip".equals(transport) || "usb_ip".equals(transport)) {
            return "USB-IP";
        }
        if ("lan_udp".equals(transport) || "lan_udp_fec".equals(transport)) {
            return "Wi-Fi UDP";
        }
        if ("lan_tcp".equals(transport)) {
            return "Wi-Fi TCP";
        }
        if ("lan".equals(transport)) {
            return "Wi-Fi";
        }
        if ("lan_connecting".equals(transport)) {
            return "Wi-Fi 连接中";
        }
        return "";
    }

    static int normalizeFecMode(int mode) {
        if (mode == FEC_OFF || mode == FEC_HIGH) {
            return mode;
        }
        return FEC_AUTO;
    }

    static String fecModeLabel(int mode) {
        if (mode == FEC_OFF) return "关闭 (Off)";
        if (mode == FEC_HIGH) return "强抗丢包 (High)";
        return "自动 (Auto)";
    }

    static String formatLanError(String rawError) {
        return formatLanError(rawError, "", "");
    }

    static String formatLanError(String code, String detail, String targetIp) {
        final String c = code != null ? code.trim() : "";
        final String d = detail != null ? detail.trim() : "";
        if (c.isEmpty() && d.isEmpty()) {
            return "";
        }
        final String codeLower = c.toLowerCase(Locale.US);
        final String detailLower = d.toLowerCase(Locale.US);
        final String combined = codeLower + " " + detailLower;
        final boolean isTailscale = targetIp != null && isCgnatTailscaleIpv4(targetIp);
        if (combined.contains("pairing_required") || combined.contains("untrusted")) {
            return "该电脑尚未配对，请输入 6 位配对码或粘贴配对链接";
        }
        if (combined.contains("non_private_address") || combined.contains("public_address")
                || combined.contains("invalid_lan_address") || combined.contains("non-private")
                || combined.contains("private")) {
            return "仅支持私有局域网与 Tailscale 私网地址（10.x / 172.16-31.x / 192.168.x / 100.64-127.x）";
        }
        if (combined.contains("fingerprint_mismatch")) {
            return "主机指纹不匹配，已中止连接以防局域网劫持";
        }
        if (combined.contains("auth") || combined.contains("pin") || combined.contains("token")) {
            return "配对校验失败，请确认 6 位配对码或二维码是否已过期";
        }
        if (detailLower.equals("connect_unreachable") || combined.contains("connect_unreachable")) {
            return isTailscale
                ? "目标 Tailscale 地址路由不可达，请确认系统 VPN / Tailscale 已对本应用生效且目标设备在线"
                : "目标地址路由不可达，请确认与电脑处于同一私有网络且目标设备在线";
        }
        if (detailLower.equals("connect_timeout") || combined.contains("connect_timeout")) {
            return isTailscale
                ? "连接 Tailscale 节点超时，请检查节点延迟或确认 Windows 防火墙公用网络（Public）已放行入站 TCP 19820 / UDP 19821–19822"
                : "连接超时，请检查网络连通性，并确认 Windows 防火墙「公用网络（Public）」已放行入站 TCP 19820 / UDP 19821–19822（USB 共享网络通常被识别为公用网络）";
        }
        if (detailLower.equals("connect_refused") || combined.contains("connect_refused")) {
            return "目标电脑拒绝连接，请确认电脑端已开启桌伴副屏局域网服务";
        }
        if (detailLower.equals("connect_permission_denied") || combined.contains("connect_permission_denied")) {
            return "系统网络访问受限，请检查应用网络权限或 VPN 配置";
        }
        if (combined.contains("timeout") || combined.contains("refused") || combined.contains("connect")) {
            return isTailscale
                ? "无法连接该 Tailscale 节点，请确认 VPN / Tailscale 已生效且电脑端已开启局域网服务"
                : "无法连接到电脑，请确认与电脑处于同一局域网并开启了无线连接";
        }
        return !c.isEmpty() ? c : d;
    }
}
