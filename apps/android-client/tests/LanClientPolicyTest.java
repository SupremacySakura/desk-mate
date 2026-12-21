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
        testLabelsAndErrors();
        testFecModes();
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

    private static void testLabelsAndErrors() {
        check(LanClientPolicy.isLanTransport("lan_udp"), "lan_udp is LAN");
        check(LanClientPolicy.isLanTransport("lan_tcp"), "lan_tcp is LAN");
        check(!LanClientPolicy.isLanTransport("lan_connecting"), "lan_connecting is not connected LAN");
        check(!LanClientPolicy.isLanTransport("usb"), "usb is not LAN");
        check("局域网 UDP+FEC".equals(LanClientPolicy.formatTransportLabel("lan_udp")), "udp label");
        check("局域网 TCP".equals(LanClientPolicy.formatTransportLabel("lan_tcp")), "tcp label");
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
}
