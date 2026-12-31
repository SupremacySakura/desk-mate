package dev.deskmate.client;

import java.util.Arrays;
import java.util.Collections;
import java.util.List;

/**
 * Pure-Java unit tests for LanClientPolicy (private IPv4 guard, pairing URI
 * parser, host discovery merge/dedup, error & transport labels).
 */
public final class LanClientPolicyTest {
    private static void check(boolean cond, String msg) {
        if (!cond) {
            throw new AssertionError("Assertion failed: " + msg);
        }
    }

    public static void main(String[] args) {
        testPrivateLanIpv4Guard();
        testPrivateLanIpv6Guard();
        testPairingUriParser();
        testHostMergeAndDedup();
        testUsbIpDedupAndSorting();
        testDiscoveryCacheTtlAndEviction();
        testUsbAoaArbitration();
        testLabelsAndErrors();
        testFecModes();
        testManualProbeStateMachine();
        testHomeCardDedupAndUsbLanCoexistence();
        System.out.println("LanClientPolicyTest passed");
    }

    private static void testPrivateLanIpv4Guard() {
        check(LanClientPolicy.isPrivateLanIpv4("10.0.0.1", false), "10/8 allowed");
        check(LanClientPolicy.isPrivateLanIpv4("172.16.0.1", false), "172.16/12 lower allowed");
        check(LanClientPolicy.isPrivateLanIpv4("172.31.255.254", false), "172.16/12 upper allowed");
        check(LanClientPolicy.isPrivateLanIpv4("192.168.1.100", false), "192.168/16 allowed");
        check(LanClientPolicy.isPrivateLanIpv4("169.254.10.20", false), "169.254/16 link-local allowed");
        check(LanClientPolicy.isPrivateLanIpv4("100.64.0.1", false), "100.64/10 CGNAT lower allowed");
        check(LanClientPolicy.isPrivateLanIpv4("100.127.255.254", false), "100.64/10 CGNAT upper allowed");
        check(!LanClientPolicy.isPrivateLanIpv4("100.63.255.255", false), "100.63 rejected");
        check(!LanClientPolicy.isPrivateLanIpv4("100.128.0.1", false), "100.128 rejected");

        check(!LanClientPolicy.isPrivateLanIpv4("8.8.8.8", false), "public DNS rejected");
        check(!LanClientPolicy.isPrivateLanIpv4("1.1.1.1", false), "public IP rejected");
        check(!LanClientPolicy.isPrivateLanIpv4("172.15.255.255", false), "172.15 rejected");
        check(!LanClientPolicy.isPrivateLanIpv4("172.32.0.1", false), "172.32 rejected");
        check(!LanClientPolicy.isPrivateLanIpv4("127.0.0.1", false), "loopback rejected when allowLoopback=false");
        check(LanClientPolicy.isPrivateLanIpv4("127.0.0.1", true), "loopback allowed when allowLoopback=true");
        check(!LanClientPolicy.isPrivateLanIpv4("0.0.0.0", false), "0.0.0.0 rejected");
        check(!LanClientPolicy.isPrivateLanIpv4("255.255.255.255", false), "broadcast rejected");
        check(!LanClientPolicy.isPrivateLanIpv4("host.local", false), "hostname rejected");
        check(!LanClientPolicy.isPrivateLanIpv4("192.168.01.1", false), "leading zero rejected");
        check(!LanClientPolicy.isPrivateLanIpv4("192.168.1.256", false), "octet > 255 rejected");
        check(!LanClientPolicy.isPrivateLanIpv4("", false), "empty rejected");
        check(!LanClientPolicy.isPrivateLanIpv4(null, false), "null rejected");

        check(LanClientPolicy.isValidPin("123456"), "6-digit PIN valid");
        check(!LanClientPolicy.isValidPin("12345"), "5-digit PIN invalid");
        check(!LanClientPolicy.isValidPin("12345a"), "alpha PIN invalid");
    }

    private static void testPrivateLanIpv6Guard() {
        check(LanClientPolicy.isPrivateLanIpv6("fc00::1", false), "ULA fc00::/7 allowed");
        check(LanClientPolicy.isPrivateLanIpv6("fd12:3456:789a::1", false), "ULA fd00::/8 allowed");
        check(LanClientPolicy.isPrivateLanIpv6("[fd00::1]", false), "bracketed ULA allowed");
        check(LanClientPolicy.isPrivateLanIpv6("fe80::1", false), "link-local fe80::/10 allowed");
        check(LanClientPolicy.isPrivateLanIpv6("fe80::1%wlan0", false), "link-local with zone allowed");
        check(!LanClientPolicy.isPrivateLanIpv6("fe80::1%", false), "empty zone rejected");
        check(!LanClientPolicy.isPrivateLanIpv6("::1", false), "IPv6 loopback rejected when allowLoopback=false");
        check(LanClientPolicy.isPrivateLanIpv6("::1", true), "IPv6 loopback allowed when allowLoopback=true");
        check(!LanClientPolicy.isPrivateLanIpv6("2001:4860:4860::8888", false), "public IPv6 rejected");
        check(!LanClientPolicy.isPrivateLanIpv6("::", false), "unspecified IPv6 rejected");
        check(!LanClientPolicy.isPrivateLanIpv6("::ffff:8.8.8.8", false), "IPv4-mapped public rejected");
        check(!LanClientPolicy.isPrivateLanIpv6("host.local", false), "hostname rejected");
        check(LanClientPolicy.isPrivateLanAddress("fd00::42", false), "isPrivateLanAddress accepts IPv6 ULA");
        check(LanClientPolicy.isPrivateLanAddress("100.64.1.2", false), "isPrivateLanAddress accepts CGNAT");
    }

    private static void testPairingUriParser() {
        final LanClientPolicy.ParsedPairingUri ok = LanClientPolicy.parsePairingUri(
            "deskmate://pair?v=2&ip=192.168.50.12&port=19820&fp=abcdef123456&tok=998877&name=MacBook%20Pro",
            false);
        check(ok.valid, "valid LAN pairing URI should parse");
        check("192.168.50.12".equals(ok.ip), "parsed ip");
        check(ok.port == 19820, "parsed port");
        check("abcdef123456".equals(ok.fingerprint), "parsed fp");
        check("998877".equals(ok.token), "parsed tok");
        check("MacBook Pro".equals(ok.hostName), "percent-decoded name");

        final LanClientPolicy.ParsedPairingUri pub = LanClientPolicy.parsePairingUri(
            "deskmate://pair?v=2&ip=8.8.8.8&port=19820&fp=abc&tok=123", false);
        check(!pub.valid, "public IP in QR URI must be rejected");

        final LanClientPolicy.ParsedPairingUri wrongScheme = LanClientPolicy.parsePairingUri(
            "other://pair?v=2&ip=192.168.1.2&fp=abc&tok=123", false);
        check(!wrongScheme.valid, "non-deskmate scheme must be rejected");

        final LanClientPolicy.ParsedPairingUri badVer = LanClientPolicy.parsePairingUri(
            "deskmate://pair?v=1&ip=192.168.1.2&fp=abc&tok=123", false);
        check(!badVer.valid, "unsupported version must be rejected");

        final LanClientPolicy.ParsedPairingUri missingTok = LanClientPolicy.parsePairingUri(
            "deskmate://pair?v=2&ip=192.168.1.2&fp=abc", false);
        check(!missingTok.valid, "missing token must be rejected");
    }

    private static void testHostMergeAndDedup() {
        final LanClientPolicy.LanHostEntry udp = new LanClientPolicy.LanHostEntry(
            "192.168.1.10", 19820, "Studio Mac", "macos", "fp-aaa", true, false, 2000L);
        final LanClientPolicy.LanHostEntry nsd = new LanClientPolicy.LanHostEntry(
            "192.168.1.10", 19820, "Studio Mac", "macos", "fp-aaa", true, false, 1500L);
        final LanClientPolicy.LanHostEntry pubSneak = new LanClientPolicy.LanHostEntry(
            "1.2.3.4", 19820, "Evil Public", "windows", "fp-evil", true, false, 3000L);
        final LanClientPolicy.LanHostEntry trustedOnline = new LanClientPolicy.LanHostEntry(
            "192.168.1.10", 19820, "Studio Mac", "macos", "fp-aaa", false, true, 1000L);
        final LanClientPolicy.LanHostEntry trustedOffline = new LanClientPolicy.LanHostEntry(
            "", 19820, "Office PC", "windows", "fp-bbb", false, true, 900L);

        final List<LanClientPolicy.LanHostEntry> merged = LanClientPolicy.mergeHosts(
            Arrays.asList(nsd, pubSneak),
            Collections.singletonList(udp),
            Arrays.asList(trustedOnline, trustedOffline));

        check(merged.size() == 2, "public host dropped and duplicates merged to 2");
        check("fp-aaa".equals(merged.get(0).fingerprint), "online trusted host first");
        check(merged.get(0).online && merged.get(0).trusted, "merged online + trusted flags");
        check("fp-bbb".equals(merged.get(1).fingerprint), "offline trusted host second");
        check(!merged.get(1).online && merged.get(1).trusted, "offline trusted flags");
    }

    private static void testUsbIpDedupAndSorting() {
        // Wi-Fi entry arrives before USB-IP entry for the same fingerprint -> USB-IP wins
        final LanClientPolicy.LanHostEntry wifiSameHost = new LanClientPolicy.LanHostEntry(
            "192.168.1.20", 19820, "Workstation", "windows", "fp-shared", true, true, 5000L, false);
        final LanClientPolicy.LanHostEntry usbIpSameHost = new LanClientPolicy.LanHostEntry(
            "192.168.42.10", 19820, "Workstation", "windows", "fp-shared", true, false, 4500L, true);
        final LanClientPolicy.LanHostEntry wifiOtherHost = new LanClientPolicy.LanHostEntry(
            "192.168.1.30", 19820, "Alpha Mac", "macos", "fp-wifi-only", true, true, 6000L, false);

        final List<LanClientPolicy.LanHostEntry> merged = LanClientPolicy.mergeHosts(
            Collections.singletonList(wifiSameHost),
            Arrays.asList(wifiOtherHost, usbIpSameHost),
            Collections.emptyList());

        check(merged.size() == 2, "same fingerprint merged across Wi-Fi and USB-IP");
        check("fp-shared".equals(merged.get(0).fingerprint), "USB-IP host sorts ahead of alphabetically earlier Wi-Fi host");
        check(merged.get(0).isUsbIp, "USB-IP flag preserved");
        check("192.168.42.10".equals(merged.get(0).ip), "USB-IP address wins over Wi-Fi");
        check(merged.get(0).trusted, "trusted flag merged from Wi-Fi/trusted source");

        // Slower Wi-Fi reply after USB-IP must never overwrite USB-IP
        final List<LanClientPolicy.LanHostEntry> reversed = LanClientPolicy.mergeHosts(
            Collections.singletonList(wifiSameHost),
            Collections.singletonList(usbIpSameHost),
            Collections.emptyList());
        check(reversed.size() == 1, "single deduplicated host");
        check(reversed.get(0).isUsbIp && "192.168.42.10".equals(reversed.get(0).ip),
            "slower Wi-Fi NSD reply cannot clobber USB-IP entry");
    }

    private static void testDiscoveryCacheTtlAndEviction() {
        final LanClientPolicy.LanDiscoveryCache cache = new LanClientPolicy.LanDiscoveryCache();
        final LanClientPolicy.LanHostEntry usbHost = new LanClientPolicy.LanHostEntry(
            "172.20.10.2", 19820, "Dev Mac", "macos", "fp-usb-1", true, true, 1000L, true);
        final LanClientPolicy.LanHostEntry wifiHost = new LanClientPolicy.LanHostEntry(
            "192.168.1.50", 19820, "Office Win", "windows", "fp-wifi-1", true, false, 1000L, false);

        final List<LanClientPolicy.LanHostEntry> t0 = cache.update(Arrays.asList(wifiHost, usbHost), 10_000L);
        check(t0.size() == 2, "both hosts cached at t0");
        check(t0.get(0).isUsbIp, "USB-IP sorted first in cache snapshot");

        // Weak scan returns empty at t0 + 11.9s -> both preserved within 12s TTL
        final List<LanClientPolicy.LanHostEntry> tWithinTtl = cache.update(Collections.emptyList(), 21_999L);
        check(tWithinTtl.size() == 2, "hosts preserved within 12s TTL anti-flicker window");

        // Wi-Fi reply for same fingerprint within 12s TTL must NOT downgrade USB-IP host
        final LanClientPolicy.LanHostEntry wifiReplySame = new LanClientPolicy.LanHostEntry(
            "192.168.1.99", 19820, "Dev Mac", "macos", "fp-usb-1", true, true, 15_000L, false);
        final List<LanClientPolicy.LanHostEntry> tNoDowngrade =
            cache.update(Collections.singletonList(wifiReplySame), 15_000L);
        check(tNoDowngrade.size() == 2, "cache keeps both hosts");
        check(tNoDowngrade.get(0).isUsbIp && "172.20.10.2".equals(tNoDowngrade.get(0).ip),
            "USB-IP entry protected from Wi-Fi downgrade within TTL");

        // Immediate stale IP eviction on connect_failed
        check(cache.evictIp("172.20.10.2"), "evictIp returns true for present IP");
        check(!cache.evictIp("172.20.10.2"), "evictIp returns false on second call");
        final List<LanClientPolicy.LanHostEntry> afterEvict = cache.snapshot(15_500L);
        check(afterEvict.size() == 1 && "192.168.1.50".equals(afterEvict.get(0).ip),
            "evicted USB-IP removed immediately while other host stays");

        // Expiry after 12s TTL (t0=10_000 -> at 22_001ms elapsed > 12_000ms)
        final List<LanClientPolicy.LanHostEntry> tExpired = cache.update(Collections.emptyList(), 22_001L);
        check(tExpired.isEmpty(), "host expires after 12s TTL");

        // Error eviction classifier (structured, colon-joined legacy, and non-evictable cases)
        check(LanClientPolicy.shouldEvictOnLanError("connect_failed", ""), "evict on connect_failed");
        check(LanClientPolicy.shouldEvictOnLanError("handshake_timeout", ""), "evict on handshake_timeout");
        check(LanClientPolicy.shouldEvictOnLanError("connect_failed", "connect_refused"), "evict on connect_refused");
        check(LanClientPolicy.shouldEvictOnLanError("connect_failed", "connect_timeout"), "evict on structured connect_timeout");
        check(LanClientPolicy.shouldEvictOnLanError("", "connect_timeout"), "evict on connect_timeout");
        check(LanClientPolicy.shouldEvictOnLanError("connect_failed: connect_timeout", ""), "evict on colon-joined connect_timeout");
        check(LanClientPolicy.shouldEvictOnLanError("connect_failed: connect_refused", ""), "evict on colon-joined connect_refused");
        check(LanClientPolicy.shouldEvictOnLanError("", "connect_failed: connect_timeout"), "evict on colon-joined detail");
        check(LanClientPolicy.shouldEvictOnLanError("handshake_timeout: timed out", ""), "evict on colon-joined handshake_timeout");
        check(LanClientPolicy.shouldEvictOnLanError("  CONNECT_FAILED : CONNECT_REFUSED  ", ""), "evict case/whitespace normalized");
        check(!LanClientPolicy.shouldEvictOnLanError("pairing_required", ""), "do not evict on pairing_required");
        check(!LanClientPolicy.shouldEvictOnLanError("auth_failed", ""), "do not evict on auth_failed");
        check(!LanClientPolicy.shouldEvictOnLanError("pin_required", ""), "do not evict on pin_required");
        check(!LanClientPolicy.shouldEvictOnLanError("pin_invalid", ""), "do not evict on pin_invalid");
        check(!LanClientPolicy.shouldEvictOnLanError("fingerprint_mismatch", ""), "do not evict on fingerprint_mismatch");
        check(!LanClientPolicy.shouldEvictOnLanError("host_busy", ""), "do not evict on host_busy");
        check(!LanClientPolicy.shouldEvictOnLanError("connect_failed", "pin_required"), "do not evict when detail is pin_required");
        check(!LanClientPolicy.shouldEvictOnLanError("connect_failed: pin_invalid", ""), "do not evict on colon-joined pin_invalid");
        check(!LanClientPolicy.shouldEvictOnLanError("connect_failed", "fingerprint_mismatch"), "do not evict when detail is fingerprint_mismatch");
        check(!LanClientPolicy.shouldEvictOnLanError("connect_failed: host_busy", ""), "do not evict on colon-joined host_busy");
        check(!LanClientPolicy.shouldEvictOnLanError("connect_failed", "pairing_required"), "do not evict when detail is pairing_required");
        check(!LanClientPolicy.shouldEvictOnLanError(null, null), "do not evict on null");
        check(!LanClientPolicy.shouldEvictOnLanError("", ""), "do not evict on empty");
        check(!LanClientPolicy.shouldEvictOnLanError("unknown_error", "something"), "do not evict on unknown error");
    }

    private static void testUsbAoaArbitration() {
        // No LAN active -> USB AOA may always start
        check(LanClientPolicy.shouldPreemptLanForUsbAoa(true, false, false, false), "no LAN active -> allow AOA");
        check(LanClientPolicy.shouldPreemptLanForUsbAoa(false, false, false, false), "no LAN active even wiredFirst=false -> allow AOA");

        // Tier 1: IP-over-USB > USB AOA (never preempt USB-IP even with wiredFirst=true)
        check(!LanClientPolicy.shouldPreemptLanForUsbAoa(true, true, true, false), "USB-IP never preempted by AOA");
        check(!LanClientPolicy.shouldPreemptLanForUsbAoa(true, true, true, true), "user USB-IP never preempted by AOA");

        // User-initiated LAN session must never be clobbered by unsolicited AOA
        check(!LanClientPolicy.shouldPreemptLanForUsbAoa(true, true, false, true), "user-initiated LAN protected from AOA");

        // Background/auto Wi-Fi LAN: preempt only when wiredFirst is enabled
        check(LanClientPolicy.shouldPreemptLanForUsbAoa(true, true, false, false), "wiredFirst preempts background Wi-Fi LAN");
        check(!LanClientPolicy.shouldPreemptLanForUsbAoa(false, true, false, false), "wiredFirst=false protects Wi-Fi LAN");

        // USB interface name & prefix mask helpers
        check(LanClientPolicy.isUsbInterfaceName("rndis0"), "rndis0 is USB iface");
        check(LanClientPolicy.isUsbInterfaceName("usb0"), "usb0 is USB iface");
        check(LanClientPolicy.isUsbInterfaceName("ncm0"), "ncm0 is USB iface");
        check(LanClientPolicy.isUsbInterfaceName("ecm0"), "ecm0 is USB iface");
        check(LanClientPolicy.isUsbInterfaceName("tether0"), "tether0 is USB iface");
        check(LanClientPolicy.isUsbInterfaceName("feth1"), "feth1 is USB iface");
        check(LanClientPolicy.isUsbInterfaceName("hisi_rndis0"), "hisi is USB iface");
        check(!LanClientPolicy.isUsbInterfaceName("wlan0"), "wlan0 is not USB iface");
        check(!LanClientPolicy.isUsbInterfaceName("eth0"), "eth0 is not USB iface");
        check("255.255.255.0".equals(LanClientPolicy.prefixLengthToNetmask(24)), "/24 netmask");
        check("255.255.0.0".equals(LanClientPolicy.prefixLengthToNetmask(16)), "/16 netmask");
        check("255.255.255.255".equals(LanClientPolicy.prefixLengthToNetmask(32)), "/32 netmask");
        check("".equals(LanClientPolicy.prefixLengthToNetmask(0)), "/0 invalid");
    }

    private static void testLabelsAndErrors() {
        check(LanClientPolicy.isLanTransport("lan_udp"), "lan_udp is LAN");
        check(LanClientPolicy.isLanTransport("lan_udp_fec"), "lan_udp_fec is LAN");
        check(LanClientPolicy.isLanTransport("lan_tcp"), "lan_tcp is LAN");
        check(LanClientPolicy.isLanTransport("lan_usb_ip_udp_fec"), "lan_usb_ip_udp_fec is LAN");
        check(LanClientPolicy.isLanTransport("lan_usb_ip_tcp"), "lan_usb_ip_tcp is LAN");
        check(LanClientPolicy.isUsbTransport("lan_usb_ip_udp_fec"), "lan_usb_ip_udp_fec is USB-IP");
        check(LanClientPolicy.isUsbTransport("lan_usb_ip_tcp"), "lan_usb_ip_tcp is USB-IP");
        check(LanClientPolicy.isUsbTransport("usb_ip_udp_fec"), "usb_ip_udp_fec is USB-IP");
        check(LanClientPolicy.isUsbTransport("usb_ip_tcp"), "usb_ip_tcp is USB-IP");
        check(!LanClientPolicy.isUsbTransport("lan_udp_fec"), "lan_udp_fec is not USB-IP");
        check(!LanClientPolicy.isLanTransport("lan_connecting"), "lan_connecting is not connected LAN");
        check(!LanClientPolicy.isLanTransport("usb"), "usb is not LAN");
        check("局域网 UDP+FEC".equals(LanClientPolicy.formatTransportLabel("lan_udp")), "udp label");
        check("局域网 UDP+FEC".equals(LanClientPolicy.formatTransportLabel("lan_udp_fec")), "udp_fec label");
        check("局域网 TCP".equals(LanClientPolicy.formatTransportLabel("lan_tcp")), "tcp label");
        check("USB 共享网络 (UDP+FEC)".equals(LanClientPolicy.formatTransportLabel("lan_usb_ip_udp_fec")), "usb-ip udp label");
        check("USB 共享网络 (TCP)".equals(LanClientPolicy.formatTransportLabel("lan_usb_ip_tcp")), "usb-ip tcp label");
        check("USB-IP UDP".equals(LanClientPolicy.formatHudTransportLabel("lan_usb_ip_udp_fec")), "HUD usb-ip udp");
        check("USB-IP TCP".equals(LanClientPolicy.formatHudTransportLabel("lan_usb_ip_tcp")), "HUD usb-ip tcp");
        check("Wi-Fi UDP".equals(LanClientPolicy.formatHudTransportLabel("lan_udp_fec")), "HUD wifi udp");
        check("Wi-Fi TCP".equals(LanClientPolicy.formatHudTransportLabel("lan_tcp")), "HUD wifi tcp");
        check(LanClientPolicy.formatLanError("pairing_required").contains("配对"), "pairing error msg");
        check(LanClientPolicy.formatLanError("invalid_lan_address").contains("私网"), "private IP error msg");
        check(LanClientPolicy.formatLanError("non_private_address").contains("100.64-127.x"), "non_private Tailscale hint");
        check(LanClientPolicy.formatLanError("fingerprint_mismatch").contains("指纹"), "MITM error msg");
        check(LanClientPolicy.isCgnatTailscaleIpv4("100.64.0.1"), "100.64.0.1 is CGNAT");
        check(LanClientPolicy.isCgnatTailscaleIpv4("100.127.255.255"), "100.127.255.255 is CGNAT");
        check(!LanClientPolicy.isCgnatTailscaleIpv4("100.63.255.255"), "100.63.255.255 is not CGNAT");
        check(!LanClientPolicy.isCgnatTailscaleIpv4("100.128.0.1"), "100.128.0.1 is not CGNAT");
        check(!LanClientPolicy.isCgnatTailscaleIpv4("100.064.0.1"), "leading zero rejected");
        check(!LanClientPolicy.isCgnatTailscaleIpv4("192.168.1.10"), "RFC1918 is not CGNAT");
        check(LanClientPolicy.formatLanError("connect_failed", "connect_unreachable", "100.88.1.2").contains("Tailscale"), "ts unreachable hint");
        check(LanClientPolicy.formatLanError("connect_failed", "connect_unreachable", "192.168.1.2").contains("路由不可达"), "lan unreachable hint");
        check(LanClientPolicy.formatLanError("connect_failed", "connect_timeout", "100.88.1.2").contains("19820"), "ts timeout hint");
        check(LanClientPolicy.formatLanError("connect_failed", "connect_refused", "192.168.1.2").contains("拒绝连接"), "refused hint");
        check(LanClientPolicy.formatLanError("connect_failed", "connect_permission_denied", "192.168.1.2").contains("受限"), "perm denied hint");
        check(LanClientPolicy.formatLanError("connect_failed: connect_timeout", "", "192.168.1.2").contains("连接超时"), "legacy colon-joined timeout hint");
        check(LanClientPolicy.formatLanError("connect_failed: connect_refused", "", "192.168.1.2").contains("拒绝连接"), "legacy colon-joined refused hint");
    }

    private static void testFecModes() {
        check(LanClientPolicy.FEC_AUTO == 0, "FEC_AUTO == 0");
        check(LanClientPolicy.FEC_OFF == 1, "FEC_OFF == 1");
        check(LanClientPolicy.FEC_HIGH == 2, "FEC_HIGH == 2");
        check(LanClientPolicy.normalizeFecMode(0) == LanClientPolicy.FEC_AUTO, "normalize 0");
        check(LanClientPolicy.normalizeFecMode(1) == LanClientPolicy.FEC_OFF, "normalize 1");
        check(LanClientPolicy.normalizeFecMode(2) == LanClientPolicy.FEC_HIGH, "normalize 2");
        check(LanClientPolicy.normalizeFecMode(3) == LanClientPolicy.FEC_AUTO, "normalize out-of-range -> Auto");
        check(LanClientPolicy.normalizeFecMode(-1) == LanClientPolicy.FEC_AUTO, "normalize negative -> Auto");
        check("自动 (Auto)".equals(LanClientPolicy.fecModeLabel(LanClientPolicy.FEC_AUTO)), "Auto label");
        check("关闭 (Off)".equals(LanClientPolicy.fecModeLabel(LanClientPolicy.FEC_OFF)), "Off label");
        check("强抗丢包 (High)".equals(LanClientPolicy.fecModeLabel(LanClientPolicy.FEC_HIGH)), "High label");
    }

    private static void testManualProbeStateMachine() {
        final LanClientPolicy.LanHostEntry hostA = new LanClientPolicy.LanHostEntry(
            "100.88.1.1", 19821, "HostA", "macos", "fp-aaaa", true, false, 1000L);
        final LanClientPolicy.LanHostEntry hostB = new LanClientPolicy.LanHostEntry(
            "100.88.1.2", 19822, "HostB", "windows", "fp-bbbb", true, false, 2000L);

        // 1. Delay A probe result, edit IP to B, release A result, submit B -> no A metadata.
        final LanClientPolicy.ManualLanProbeState s1 = new LanClientPolicy.ManualLanProbeState();
        s1.onDialogOpened("", LanClientPolicy.DEFAULT_TCP_PORT, "");
        final long tokA1 = s1.beginProbe("100.88.1.1");
        check(tokA1 > 0L && s1.isProbing(), "probe A started");
        check(s1.onIpChanged("100.88.1.2"), "editing IP to B invalidates in-flight probe A");
        check(!s1.isProbing(), "probing cleared on IP edit");
        check(!s1.canApplyProbeResult(tokA1, "100.88.1.2"), "late probe A rejected for B");
        check(!s1.applyProbeResult(tokA1, "100.88.1.1", hostA), "late probe A rejected even with old IP arg");
        check(s1.getBoundFingerprintFor("100.88.1.2").isEmpty(), "B submit has empty fingerprint");
        check(s1.getBoundHostNameFor("100.88.1.2").isEmpty(), "B submit has empty hostName");

        // 2. Probe A succeeds, then edit IP to B -> old fingerprint & hostName cleared.
        final LanClientPolicy.ManualLanProbeState s2 = new LanClientPolicy.ManualLanProbeState();
        s2.onDialogOpened("", LanClientPolicy.DEFAULT_TCP_PORT, "");
        final long tokA2 = s2.beginProbe("100.88.1.1");
        check(s2.applyProbeResult(tokA2, "100.88.1.1", hostA), "probe A applied");
        check("fp-aaaa".equals(s2.getBoundFingerprintFor("100.88.1.1")), "A fingerprint bound");
        check("HostA".equals(s2.getBoundHostNameFor("100.88.1.1")), "A hostName bound");
        check(s2.onIpChanged("100.88.1.2"), "editing IP to B clears bound A metadata");
        check(s2.getBoundIp().isEmpty(), "boundIp cleared");
        check(s2.getBoundFingerprintFor("100.88.1.1").isEmpty(), "old A fingerprint cleared after edit");
        check(s2.getBoundFingerprintFor("100.88.1.2").isEmpty(), "B has no fingerprint");
        check(s2.getBoundHostNameFor("100.88.1.2").isEmpty(), "B has no hostName");

        // 3. Close dialog after starting probe A, reopen with same IP, old A returns -> ignored.
        final LanClientPolicy.ManualLanProbeState s3 = new LanClientPolicy.ManualLanProbeState();
        s3.onDialogOpened("", LanClientPolicy.DEFAULT_TCP_PORT, "");
        final long oldTok = s3.beginProbe("100.88.1.1");
        s3.onDialogClosed();
        check(!s3.canApplyProbeResult(oldTok, "100.88.1.1"), "closed dialog rejects old probe");
        check(!s3.applyProbeResult(oldTok, "100.88.1.1", hostA), "closed dialog discards old probe write");
        check(s3.getBoundIp().isEmpty(), "closed dialog keeps empty boundIp");
        s3.onDialogOpened("", LanClientPolicy.DEFAULT_TCP_PORT, "");
        final long newTok = s3.beginProbe("100.88.1.1");
        check(newTok > oldTok, "reopen assigns new monotonic token");
        check(!s3.applyProbeResult(oldTok, "100.88.1.1", hostA), "old token cannot overwrite reopened dialog");
        check(s3.isProbing(), "old token rejection preserves new probing flag");
        final LanClientPolicy.LanHostEntry hostANew = new LanClientPolicy.LanHostEntry(
            "100.88.1.1", 19901, "HostANew", "macos", "fp-new", true, false, 3000L);
        check(s3.applyProbeResult(newTok, "100.88.1.1", hostANew), "new token applies cleanly");
        check("fp-new".equals(s3.getBoundFingerprintFor("100.88.1.1")), "new metadata preserved");
        check(s3.getBoundFingerprintFor("100.88.1.2").isEmpty(), "new metadata not leaked to B");

        // 4. Re-closing dialog (e.g. Activity destroy/finish) discards any pending result.
        final LanClientPolicy.ManualLanProbeState s4 = new LanClientPolicy.ManualLanProbeState();
        s4.onDialogOpened("100.88.1.1", 19820, "PrefillA");
        final long tokDestroy = s4.beginProbe("100.88.1.1");
        s4.onDialogClosed();
        check(!s4.applyProbeResult(tokDestroy, "100.88.1.1", hostA), "destroyed/closed state discards result");
        check(s4.getBoundFingerprintFor("100.88.1.1").isEmpty(), "no fingerprint leaked after close");
        check(s4.getBoundHostNameFor("100.88.1.1").isEmpty(), "no hostName leaked after close");
    }

    private static void testHomeCardDedupAndUsbLanCoexistence() {
        // 1. USB active for PC-20261122RWRQ must NOT hide its LAN entry (192.168.101.76:19820).
        final LanClientPolicy.HomeCardDedup usbActive = new LanClientPolicy.HomeCardDedup();
        usbActive.record("usb", "usb:windows:abc", "", "", "PC-20261122RWRQ");
        check(!usbActive.shouldSkipLanHost("192.168.101.76", "fp-win-1"),
            "LAN card stays visible when same host is active on USB");
        usbActive.record("lan", "lan:fp-win-1", "192.168.101.76", "fp-win-1", "PC-20261122RWRQ");
        check(usbActive.shouldSkipLanHost("192.168.101.76", "fp-win-1"),
            "duplicate LAN discovery card is still deduped by IP/fp");
        check(usbActive.shouldSkipLanHost("192.168.101.99", "fp-win-1"),
            "duplicate LAN discovery card is still deduped by fingerprint");
        check(usbActive.shouldSkipLanHost("192.168.101.76", "other-fp"),
            "duplicate LAN discovery card is still deduped by IP");
        check(!usbActive.shouldSkipLanHost("192.168.101.88", "fp-mac-1"),
            "other host LAN card stays visible");

        // 2. USB disconnected/standby for PC-20261122RWRQ must NOT hide its LAN entry.
        final LanClientPolicy.HomeCardDedup usbDisconnected = new LanClientPolicy.HomeCardDedup();
        usbDisconnected.record("usb", "usb-host-primary", "", "", "PC-20261122RWRQ");
        check(!usbDisconnected.shouldSkipLanHost("192.168.101.76", "fp-win-1"),
            "LAN card stays visible when same host USB card is disconnected");
        check(usbDisconnected.shouldSkipUsbStandby("usb-host-primary", "PC-20261122RWRQ"),
            "duplicate USB standby card skipped when USB disconnected card already shown");
        check(usbDisconnected.shouldSkipRecentHost("usb", "usb:windows:old", "pc-20261122rwrq"),
            "recent USB record with same name skipped");
        check(!usbDisconnected.shouldSkipRecentHost("lan", "lan:fp-win-1", "PC-20261122RWRQ"),
            "recent LAN record stays visible despite USB card with same name");

        // 3. LAN active for PC-20261122RWRQ must NOT hide its attached USB AOA card.
        final LanClientPolicy.HomeCardDedup lanActive = new LanClientPolicy.HomeCardDedup();
        lanActive.record("lan", "lan:192.168.101.76", "192.168.101.76", "fp-win-1", "PC-20261122RWRQ");
        check(!lanActive.shouldSkipUsbStandby("usb:windows:abc", "PC-20261122RWRQ"),
            "attached USB AOA card stays visible while same host is active on LAN");
        check(lanActive.shouldSkipLanHost("192.168.101.76", ""),
            "active LAN host not duplicated from discovery");
        check(!lanActive.shouldSkipRecentHost("usb", "usb:windows:abc", "PC-20261122RWRQ"),
            "recent USB record not hidden by active LAN host");
        check(lanActive.shouldSkipRecentHost("lan", "lan:fp-win-old", "PC-20261122RWRQ"),
            "recent LAN record with same name skipped when LAN card already shown");

        // 4. Companion alternate-channel pinning for same host.
        check(LanClientPolicy.shouldPinAlternateChannelVisible(
            "usb", "PC-20261122RWRQ", "lan", "pc-20261122rwrq"),
            "LAN card pinned alongside active USB card for same host");
        check(LanClientPolicy.shouldPinAlternateChannelVisible(
            "lan", "PC-20261122RWRQ", "usb", " PC-20261122RWRQ "),
            "USB card pinned alongside active LAN card for same host");
        check(!LanClientPolicy.shouldPinAlternateChannelVisible(
            "usb", "PC-20261122RWRQ", "usb", "PC-20261122RWRQ"),
            "same channel is not an alternate channel");
        check(!LanClientPolicy.shouldPinAlternateChannelVisible(
            "usb", "PC-20261122RWRQ", "lan", "shi-root的Mac Mini"),
            "different host is not pinned as companion");
        check(!LanClientPolicy.shouldPinAlternateChannelVisible(
            "usb", "", "lan", ""),
            "empty host names never match");

        // 4b. Companion visibility rules for USB attached during LAN (even name mismatch)
        //     and stuck/non-streaming USB hero keeping online LAN hosts visible.
        check(LanClientPolicy.shouldPinCompanionHostVisible(
            "lan", "Mac Studio", true, "usb", "Windows-USB-Host", true, false),
            "attached USB standby card stays pinned during active LAN even on name mismatch");
        check(!LanClientPolicy.shouldPinCompanionHostVisible(
            "lan", "Mac Studio", true, "usb", "Old-USB-Host", false, true),
            "offline recent USB record is not pinned during active LAN");
        check(LanClientPolicy.shouldPinCompanionHostVisible(
            "usb", "PC-USB", false, "lan", "Other-Mac-Mini", true, false),
            "online LAN host stays visible when USB hero is stuck/non-streaming");
        check(!LanClientPolicy.shouldPinCompanionHostVisible(
            "usb", "PC-USB", false, "lan", "Offline-Mac", false, false),
            "offline LAN host is not pinned when USB hero is non-streaming");
        check(!LanClientPolicy.shouldPinCompanionHostVisible(
            "usb", "PC-USB", true, "lan", "Other-Mac-Mini", true, false),
            "different-host LAN card collapses behind switcher when USB is streaming");
        check(LanClientPolicy.shouldPinCompanionHostVisible(
            "usb", "PC-USB", true, "lan", "pc-usb", true, false),
            "same-host LAN card stays pinned even when USB is streaming");

        // 4c. Hero disconnect action visibility for stuck USB cards.
        check(LanClientPolicy.shouldShowHeroDisconnectAction("usb", true, false, "CONNECTED"),
            "stuck preparing USB hero shows disconnect button");
        check(LanClientPolicy.shouldShowHeroDisconnectAction("usb", false, false, "AUTHORIZING"),
            "authorizing USB hero shows stop button");
        check(LanClientPolicy.shouldShowHeroDisconnectAction("usb", false, false, "ERROR"),
            "error USB hero shows disconnect button");
        check(!LanClientPolicy.shouldShowHeroDisconnectAction("usb", true, true, "CONNECTED"),
            "streaming USB hero keeps clean action row without extra disconnect button");
        check(!LanClientPolicy.shouldShowHeroDisconnectAction("usb", false, false, "DISCONNECTED"),
            "already-disconnected standby USB card hides disconnect button");
        check(!LanClientPolicy.shouldShowHeroDisconnectAction("lan", true, false, "CONNECTED"),
            "LAN hero does not show USB disconnect shortcut");

        // 5. In-place USB reconnect guard.
        check(LanClientPolicy.shouldUseInPlaceUsbReconnect(false, true, true, "streaming"),
            "active streaming USB uses in-place reconnect");
        check(LanClientPolicy.shouldUseInPlaceUsbReconnect(false, true, true, "awaiting_first_idr"),
            "active negotiating USB uses in-place reconnect");
        check(!LanClientPolicy.shouldUseInPlaceUsbReconnect(true, true, true, "streaming"),
            "active LAN must not use in-place USB reconnect");
        check(!LanClientPolicy.shouldUseInPlaceUsbReconnect(false, true, true, "disconnected"),
            "disconnected USB must reopen accessory instead of in-place reconnect");
        check(!LanClientPolicy.shouldUseInPlaceUsbReconnect(false, true, true, "stopped"),
            "stopped USB must reopen accessory instead of in-place reconnect");
        check(!LanClientPolicy.shouldUseInPlaceUsbReconnect(false, true, true, "failed"),
            "failed USB must reopen accessory instead of in-place reconnect");
        check(!LanClientPolicy.shouldUseInPlaceUsbReconnect(false, true, true, "idle"),
            "idle USB must reopen accessory instead of in-place reconnect");
        check(!LanClientPolicy.shouldUseInPlaceUsbReconnect(false, true, true, ""),
            "empty stage must reopen accessory instead of in-place reconnect");
        check(!LanClientPolicy.shouldUseInPlaceUsbReconnect(false, false, true, "streaming"),
            "disconnected link must not use in-place reconnect");
        check(!LanClientPolicy.shouldUseInPlaceUsbReconnect(false, true, false, "streaming"),
            "unstarted engine must not use in-place reconnect");

        // 6. Forget LAN host persistence failure gating & user messages (P0 #05).
        check(!LanClientPolicy.shouldFinalizeForgetLanHost(false),
            "forgetLanHost must not finalize UI removal when disk persistence fails");
        check(LanClientPolicy.shouldFinalizeForgetLanHost(true),
            "forgetLanHost finalizes UI removal only when disk persistence succeeds");
        final String failMsg = LanClientPolicy.forgetLanHostResultMessage("Office-Mac", false);
        check(failMsg.contains("移除失败") && failMsg.contains("重试") && !failMsg.contains("已遗忘"),
            "forgetLanHost failure message reports failure and retry hint");
        final String okMsg = LanClientPolicy.forgetLanHostResultMessage("Office-Mac", true);
        check("已遗忘「Office-Mac」".equals(okMsg),
            "forgetLanHost success message confirms removal");
        final String fallbackOkMsg = LanClientPolicy.forgetLanHostResultMessage("  ", true);
        check("已遗忘「该设备」".equals(fallbackOkMsg),
            "forgetLanHost success message falls back cleanly for blank host name");
    }
}
