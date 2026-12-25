package dev.deskmate.client;

final class AppUpdatePolicyTest {
    private static int checks;

    private static void check(boolean cond, String msg) {
        checks++;
        if (!cond) {
            throw new AssertionError("FAIL: " + msg);
        }
    }

    private static void checkEq(Object expected, Object actual, String msg) {
        checks++;
        if (expected == null ? actual != null : !expected.equals(actual)) {
            throw new AssertionError("FAIL: " + msg + " (expected=" + expected + ", actual=" + actual + ")");
        }
    }

    public static void main(String[] args) {
        testMirrorValidationAndPrefix();
        testArtifactUrlAllowlist();
        testRedirectValidationAndDowngradeBlocking();
        testReleaseUrlSanitization();
        testArchiveCheckAndCertMismatch();
        testPackageInstallerStatusMessages();
        testSnapshotStateAndProgressFormatting();
        testDefaultAutoCheckDisabled();
        System.out.println("AppUpdatePolicyTest passed (" + checks + " checks)");
    }

    private static void testMirrorValidationAndPrefix() {
        check(UpdatePolicy.isValidMirrorPrefix(""), "empty mirror allowed");
        check(UpdatePolicy.isValidMirrorPrefix(null), "null mirror allowed");
        check(UpdatePolicy.isValidMirrorPrefix("https://ghfast.top/"), "ghfast allowed");
        check(UpdatePolicy.isValidMirrorPrefix("https://gh-proxy.com"), "gh-proxy without slash allowed");
        check(UpdatePolicy.isValidMirrorPrefix("https://mirror.example.com:8443/proxy/"), "custom port and path allowed");

        check(!UpdatePolicy.isValidMirrorPrefix("http://ghfast.top/"), "HTTP mirror rejected");
        check(!UpdatePolicy.isValidMirrorPrefix("https://ghfast.top/?foo=bar"), "query rejected");
        check(!UpdatePolicy.isValidMirrorPrefix("https://ghfast.top/#frag"), "fragment rejected");
        check(!UpdatePolicy.isValidMirrorPrefix("https://user@ghfast.top/"), "userinfo rejected");
        check(!UpdatePolicy.isValidMirrorPrefix("https://ghfast.top/../evil"), "path traversal rejected");
        check(!UpdatePolicy.isValidMirrorPrefix("https://ghfast.top/\r\nX: y"), "control chars rejected");
        check(!UpdatePolicy.isValidMirrorPrefix("https://ghfast.top/ with space"), "whitespace rejected");

        checkEq("https://gh-proxy.com/", UpdatePolicy.normalizeMirrorPrefix(" https://gh-proxy.com "), "normalize adds slash");
        checkEq("", UpdatePolicy.normalizeMirrorPrefix("http://insecure.example.com"), "invalid normalizes to empty");

        checkEq("github", UpdatePolicy.mirrorPresetId(""), "preset direct");
        checkEq("ghfast", UpdatePolicy.mirrorPresetId("https://ghfast.top"), "preset ghfast");
        checkEq("ghproxy", UpdatePolicy.mirrorPresetId("https://gh-proxy.com/"), "preset ghproxy");
        checkEq("custom", UpdatePolicy.mirrorPresetId("https://custom.mirror.example/"), "preset custom");

        final String ghUrl = "https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/DeskMate-v2.3.0-android.apk";
        checkEq(
            "https://ghfast.top/" + ghUrl,
            UpdatePolicy.applyMirrorPrefix(ghUrl, "https://ghfast.top"),
            "mirror applied to github release asset");
        checkEq(
            "https://ghfast.top/" + ghUrl,
            UpdatePolicy.applyMirrorPrefix("https://ghfast.top/" + ghUrl, "https://ghfast.top/"),
            "mirror not double-applied");
        checkEq(
            "https://evil.example.com/a.apk",
            UpdatePolicy.applyMirrorPrefix("https://evil.example.com/a.apk", "https://ghfast.top/"),
            "mirror not applied to non-github host");
    }

    private static void testArtifactUrlAllowlist() {
        check(UpdatePolicy.isAllowedArtifactUrl(
            "https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/app.apk"),
            "official github release asset allowed");
        check(UpdatePolicy.isAllowedArtifactUrl(
            "https://objects.githubusercontent.com/github-production-release-asset/1234"),
            "objects.githubusercontent.com allowed");
        check(UpdatePolicy.isAllowedArtifactUrl(
            "https://release-assets.githubusercontent.com/1234/app.apk"),
            "release-assets.githubusercontent.com allowed");

        check(!UpdatePolicy.isAllowedArtifactUrl(
            "http://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/app.apk"),
            "http rejected");
        check(!UpdatePolicy.isAllowedArtifactUrl(
            "https://github.com/other/repo/releases/download/v1.0.0/app.apk"),
            "other github repo rejected");
        check(!UpdatePolicy.isAllowedArtifactUrl(
            "https://evil.example.com/github.com/SupremacySakura/desk-mate/releases/a.apk"),
            "spoofed host rejected");
        check(!UpdatePolicy.isAllowedArtifactUrl(
            "https://github.com@evil.example.com/x.apk"),
            "userinfo trick rejected");
        check(!UpdatePolicy.isAllowedArtifactUrl(
            "https://github.com/SupremacySakura/desk-mate/releases/../../other/repo/evil.apk"),
            "github path traversal rejected");
        check(!UpdatePolicy.isAllowedArtifactUrl(
            "https://github.com/SupremacySakura/desk-mate/releases/%2e%2e/evil.apk"),
            "encoded path traversal rejected");
    }

    private static void testRedirectValidationAndDowngradeBlocking() {
        final String src = "https://github.com/SupremacySakura/desk-mate/releases/latest/download/update-manifest.json";
        check(UpdatePolicy.isAllowedRedirectUrl(
            src,
            "https://objects.githubusercontent.com/abc/manifest.json",
            ""),
            "redirect to objects.githubusercontent.com allowed");
        check(UpdatePolicy.isAllowedRedirectUrl(
            src,
            "https://release-assets.githubusercontent.com/xyz/app.apk",
            ""),
            "redirect to release-assets.githubusercontent.com allowed");
        check(UpdatePolicy.isAllowedRedirectUrl(
            src,
            "https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/update-manifest.json",
            ""),
            "redirect to tag release allowed");

        // HTTPS -> HTTP downgrade must always fail
        check(!UpdatePolicy.isAllowedRedirectUrl(
            src,
            "http://objects.githubusercontent.com/abc/manifest.json",
            ""),
            "HTTPS->HTTP downgrade blocked");
        check(!UpdatePolicy.isAllowedRedirectUrl(
            "https://ghfast.top/" + src,
            "http://ghfast.top/abc",
            "https://ghfast.top/"),
            "mirror HTTPS->HTTP downgrade blocked");
        check(!UpdatePolicy.isAllowedRedirectUrl(
            src,
            "javascript:alert(1)",
            ""),
            "non-HTTPS scheme blocked");
        check(!UpdatePolicy.isAllowedRedirectUrl(
            src,
            "https://evil.example.com/file.apk",
            ""),
            "unconfigured third-party host blocked");
        check(UpdatePolicy.isAllowedRedirectUrl(
            "https://ghfast.top/" + src,
            "https://ghfast.top/redirected/file.apk",
            "https://ghfast.top/"),
            "same configured mirror host allowed");
        check(!UpdatePolicy.isAllowedRedirectUrl(
            "https://ghfast.top/" + src,
            "https://sub.ghfast.top/file.apk",
            "https://ghfast.top/"),
            "mirror subdomain mismatch blocked");
        check(!UpdatePolicy.isAllowedRedirectUrl(
            src,
            "https://github.com/SupremacySakura/desk-mate/releases/a\nb",
            ""),
            "redirect CRLF blocked");
        check(!UpdatePolicy.isAllowedRedirectUrl(
            src,
            "https://github.com/SupremacySakura/desk-mate/releases/../../other/repo/a.apk",
            ""),
            "redirect path traversal blocked");
        checkEq(
            "https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/a.apk",
            UpdatePolicy.resolveRedirectUrl(
                "https://github.com/SupremacySakura/desk-mate/releases/latest/download/a.apk",
                "/SupremacySakura/desk-mate/releases/download/v2.3.0/a.apk"),
            "relative redirect resolved");
    }

    private static void testReleaseUrlSanitization() {
        checkEq(
            "https://github.com/SupremacySakura/desk-mate/releases/tag/v2.3.0",
            UpdatePolicy.sanitizeReleaseUrl("https://github.com/SupremacySakura/desk-mate/releases/tag/v2.3.0"),
            "valid release url preserved");
        checkEq(
            UpdatePolicy.DEFAULT_RELEASES_URL,
            UpdatePolicy.sanitizeReleaseUrl("https://evil.example.com/releases/tag/v2.3.0"),
            "external release url sanitized");
        checkEq(
            UpdatePolicy.DEFAULT_RELEASES_URL,
            UpdatePolicy.sanitizeReleaseUrl("http://github.com/SupremacySakura/desk-mate/releases/latest"),
            "http release url sanitized");
        checkEq(
            UpdatePolicy.DEFAULT_RELEASES_URL,
            UpdatePolicy.sanitizeReleaseUrl("https://github.com/SupremacySakura/desk-mate/releases/../../other/repo"),
            "path traversal release url sanitized");
    }

    private static void testArchiveCheckAndCertMismatch() {
        final String certA = "f88d1735dc601271c538c36a7c0ba98dcedbe9f9ab0dd44dc4039e08eb356ef2";
        final String certAColons = "F8:8D:17:35:DC:60:12:71:C5:38:C3:6A:7C:0B:A9:8D:CE:DB:E9:F9:AB:0D:D4:4D:C4:03:9E:08:EB:35:6E:F2";
        final String certB = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";

        checkEq(certA, UpdatePolicy.normalizeHexFingerprint(certAColons), "cert fingerprint normalized");
        checkEq("", UpdatePolicy.normalizeHexFingerprint("not-hex!"), "invalid fingerprint rejected");

        checkEq("", UpdatePolicy.evaluateArchiveCheck(
            UpdatePolicy.PACKAGE_NAME, UpdatePolicy.PACKAGE_NAME, 27, 28, certA, certAColons),
            "matching pkg, higher versionCode, matching cert passes");

        final String wrongPkg = UpdatePolicy.evaluateArchiveCheck(
            UpdatePolicy.PACKAGE_NAME, "com.other.app", 27, 28, certA, certA);
        check(!wrongPkg.isEmpty() && wrongPkg.contains("包名"), "wrong package rejected");

        final String sameVer = UpdatePolicy.evaluateArchiveCheck(
            UpdatePolicy.PACKAGE_NAME, UpdatePolicy.PACKAGE_NAME, 27, 27, certA, certA);
        check(!sameVer.isEmpty() && sameVer.contains("版本号"), "same versionCode rejected");

        final String downgrade = UpdatePolicy.evaluateArchiveCheck(
            UpdatePolicy.PACKAGE_NAME, UpdatePolicy.PACKAGE_NAME, 28, 27, certA, certA);
        check(!downgrade.isEmpty() && downgrade.contains("版本号"), "downgrade rejected");

        final String mismatch = UpdatePolicy.evaluateArchiveCheck(
            UpdatePolicy.PACKAGE_NAME, UpdatePolicy.PACKAGE_NAME, 27, 28, certB, certA);
        check(!mismatch.isEmpty() && mismatch.contains("卸载"), "cert mismatch guides uninstall");
        check(UpdatePolicy.isSignatureMismatchError(mismatch), "sig mismatch classifier true");
        check(!UpdatePolicy.isSignatureMismatchError(wrongPkg), "sig mismatch classifier false for wrong pkg");
    }

    private static void testPackageInstallerStatusMessages() {
        checkEq("更新安装成功",
            UpdatePolicy.mapPackageInstallerStatusMessage(UpdatePolicy.STATUS_SUCCESS, null),
            "success msg");
        check(UpdatePolicy.mapPackageInstallerStatusMessage(UpdatePolicy.STATUS_FAILURE_BLOCKED, null).contains("未知应用"),
            "blocked msg");
        check(UpdatePolicy.mapPackageInstallerStatusMessage(UpdatePolicy.STATUS_FAILURE_ABORTED, null).contains("取消"),
            "aborted msg");
        check(UpdatePolicy.mapPackageInstallerStatusMessage(UpdatePolicy.STATUS_FAILURE_INVALID, null).contains("损坏"),
            "invalid msg");
        final String conflict = UpdatePolicy.mapPackageInstallerStatusMessage(UpdatePolicy.STATUS_FAILURE_CONFLICT, null);
        check(conflict.contains("签名") && conflict.contains("卸载"), "conflict msg guides uninstall");
        check(UpdatePolicy.isSignatureMismatchError(conflict), "conflict classified as sig mismatch");
        check(UpdatePolicy.mapPackageInstallerStatusMessage(UpdatePolicy.STATUS_FAILURE_STORAGE, null).contains("空间"),
            "storage msg");
        check(UpdatePolicy.mapPackageInstallerStatusMessage(UpdatePolicy.STATUS_FAILURE_INCOMPATIBLE, null).contains("不兼容"),
            "incompatible msg");
        check(UpdatePolicy.mapPackageInstallerStatusMessage(UpdatePolicy.STATUS_FAILURE_TIMEOUT, null).contains("超时"),
            "timeout msg");
        check(UpdatePolicy.mapPackageInstallerStatusMessage(UpdatePolicy.STATUS_FAILURE, "custom err").contains("custom err"),
            "generic failure includes system message");
    }

    private static void testSnapshotStateAndProgressFormatting() {
        final UpdatePolicy.Snapshot idle = UpdatePolicy.Snapshot.idle();
        checkEq(UpdatePolicy.State.IDLE, idle.state, "idle state");
        check(!idle.isBusy(), "idle not busy");
        check(!idle.hasActionableUpdate(), "idle no update");
        checkEq(UpdatePolicy.DEFAULT_RELEASES_URL, idle.bestReleaseUrl(), "idle release url fallback");

        final UpdatePolicy.ManifestInfo manifest = new UpdatePolicy.ManifestInfo(
            "2.3.0", "v2.3.0", "2026-12-26T00:00:00Z",
            "https://github.com/SupremacySakura/desk-mate/releases/tag/v2.3.0",
            "修复若干问题",
            "https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/DeskMate-v2.3.0-android.apk",
            "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
            10L * 1024L * 1024L,
            "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
            true, true);

        final UpdatePolicy.Snapshot downloading = new UpdatePolicy.Snapshot(
            UpdatePolicy.State.DOWNLOADING, manifest,
            5L * 1024L * 1024L, 10L * 1024L * 1024L,
            "", "", false, false, "");
        check(downloading.isBusy(), "downloading is busy");
        check(downloading.hasActionableUpdate(), "downloading has update");
        checkEq(50, downloading.progressPercent(), "progress percent 50");
        checkEq("5.0 MB / 10.0 MB (50%)",
            UpdatePolicy.formatProgressText(5L * 1024L * 1024L, 10L * 1024L * 1024L),
            "progress text");
        checkEq("10.0 MB / 10.0 MB (100%)",
            UpdatePolicy.formatProgressText(15L * 1024L * 1024L, 10L * 1024L * 1024L),
            "progress clamped to 100%");
        checkEq("512 B", UpdatePolicy.formatBytes(512L), "bytes format");
        checkEq("2.0 KB", UpdatePolicy.formatBytes(2048L), "kb format");
        checkEq(
            "https://ghfast.top/" + manifest.artifactUrl,
            downloading.bestDownloadUrl("https://ghfast.top/"),
            "bestDownloadUrl applies mirror");
    }

    private static void testDefaultAutoCheckDisabled() {
        check(!UpdatePolicy.DEFAULT_AUTO_CHECK, "auto update check defaults to false");
        checkEq(1024 * 1024, UpdatePolicy.MAX_MANIFEST_BYTES, "manifest cap is 1 MiB");
        checkEq(256L * 1024L * 1024L, UpdatePolicy.MAX_APK_BYTES, "apk cap is 256 MiB");
        checkEq(5, UpdatePolicy.MAX_REDIRECTS, "max redirects is 5");
    }
}
