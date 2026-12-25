package dev.deskmate.client;

import java.net.URI;
import java.util.Locale;

/**
 * Pure-Java update policy, URL/redirect security validators, state machine
 * model, and PackageInstaller status mapping. Zero Android dependencies so
 * it can be compiled and unit-tested directly on JDK 17.
 */
final class UpdatePolicy {
    static final String MANIFEST_URL =
        "https://github.com/SupremacySakura/desk-mate/releases/latest/download/update-manifest.json";
    static final String DEFAULT_RELEASES_URL =
        "https://github.com/SupremacySakura/desk-mate/releases/latest";
    static final String ALLOWED_RELEASES_PREFIX =
        "https://github.com/SupremacySakura/desk-mate/releases/";
    static final String PLATFORM_KEY = "android";
    static final String PACKAGE_NAME = "dev.deskmate.client";

    static final int MAX_MANIFEST_BYTES = 1024 * 1024;
    static final long MAX_APK_BYTES = 256L * 1024L * 1024L;
    static final int MAX_REDIRECTS = 5;

    static final String PREF_AUTO_CHECK = "deskMateUpdateAutoCheck";
    static final boolean DEFAULT_AUTO_CHECK = false;
    static final String PREF_MIRROR_PREFIX = "deskMateUpdateMirrorPrefix";

    static final String MIRROR_DIRECT = "";
    static final String MIRROR_GHFAST = "https://ghfast.top/";
    static final String MIRROR_GHPROXY = "https://gh-proxy.com/";

    static final int STATUS_SUCCESS = 0;
    static final int STATUS_FAILURE = 1;
    static final int STATUS_FAILURE_BLOCKED = 2;
    static final int STATUS_FAILURE_ABORTED = 3;
    static final int STATUS_FAILURE_INVALID = 4;
    static final int STATUS_FAILURE_CONFLICT = 5;
    static final int STATUS_FAILURE_STORAGE = 6;
    static final int STATUS_FAILURE_INCOMPATIBLE = 7;
    static final int STATUS_FAILURE_TIMEOUT = 8;

    static final class MirrorPreset {
        final String id;
        final String label;
        final String prefix;

        MirrorPreset(String id, String label, String prefix) {
            this.id = id;
            this.label = label;
            this.prefix = prefix;
        }
    }

    static final MirrorPreset[] MIRROR_PRESETS = {
        new MirrorPreset("github", "GitHub 直连", MIRROR_DIRECT),
        new MirrorPreset("ghfast", "ghfast.top", MIRROR_GHFAST),
        new MirrorPreset("ghproxy", "gh-proxy.com", MIRROR_GHPROXY)
    };

    enum State {
        IDLE,
        CHECKING,
        UP_TO_DATE,
        AVAILABLE,
        DOWNLOADING,
        VERIFYING,
        AWAITING_PERMISSION,
        INSTALLING,
        FAILED
    }

    static final class ManifestInfo {
        final String version;
        final String tag;
        final String publishedAt;
        final String releaseUrl;
        final String notes;
        final String artifactUrl;
        final String sha256;
        final long size;
        final String signature;
        final boolean hasUpdate;
        final boolean hasArtifact;

        ManifestInfo(String version, String tag, String publishedAt,
                     String releaseUrl, String notes,
                     String artifactUrl, String sha256, long size, String signature,
                     boolean hasUpdate, boolean hasArtifact) {
            this.version = nonNull(version);
            this.tag = nonNull(tag);
            this.publishedAt = nonNull(publishedAt);
            this.releaseUrl = sanitizeReleaseUrl(releaseUrl);
            this.notes = nonNull(notes);
            this.artifactUrl = nonNull(artifactUrl);
            this.sha256 = nonNull(sha256).toLowerCase(Locale.US);
            this.size = Math.max(0L, size);
            this.signature = nonNull(signature).toLowerCase(Locale.US);
            this.hasUpdate = hasUpdate;
            this.hasArtifact = hasArtifact;
        }
    }

    static final class Snapshot {
        final State state;
        final ManifestInfo manifest;
        final long downloadedBytes;
        final long totalBytes;
        final String errorMessage;
        final String statusMessage;
        final boolean silentCheck;
        final boolean signatureMismatch;
        final String pendingApkPath;

        Snapshot(State state, ManifestInfo manifest,
                 long downloadedBytes, long totalBytes,
                 String errorMessage, String statusMessage,
                 boolean silentCheck, boolean signatureMismatch,
                 String pendingApkPath) {
            this.state = state != null ? state : State.IDLE;
            this.manifest = manifest;
            this.downloadedBytes = Math.max(0L, downloadedBytes);
            this.totalBytes = Math.max(0L, totalBytes);
            this.errorMessage = nonNull(errorMessage);
            this.statusMessage = nonNull(statusMessage);
            this.silentCheck = silentCheck;
            this.signatureMismatch = signatureMismatch;
            this.pendingApkPath = nonNull(pendingApkPath);
        }

        static Snapshot idle() {
            return new Snapshot(State.IDLE, null, 0L, 0L, "", "", false, false, "");
        }

        boolean isBusy() {
            return state == State.CHECKING
                || state == State.DOWNLOADING
                || state == State.VERIFYING
                || state == State.INSTALLING;
        }

        boolean hasActionableUpdate() {
            return manifest != null && manifest.hasUpdate;
        }

        int progressPercent() {
            if (totalBytes <= 0L) {
                return 0;
            }
            final long clamped = Math.min(downloadedBytes, totalBytes);
            return (int) Math.max(0L, Math.min(100L, (clamped * 100L) / totalBytes));
        }

        String bestDownloadUrl(String mirrorPrefix) {
            if (manifest == null || !manifest.hasArtifact || manifest.artifactUrl.isEmpty()) {
                return manifest != null ? sanitizeReleaseUrl(manifest.releaseUrl) : DEFAULT_RELEASES_URL;
            }
            return applyMirrorPrefix(manifest.artifactUrl, mirrorPrefix);
        }

        String bestReleaseUrl() {
            return manifest != null ? sanitizeReleaseUrl(manifest.releaseUrl) : DEFAULT_RELEASES_URL;
        }
    }

    private UpdatePolicy() {}

    static boolean hasControlOrWhitespace(String text) {
        if (text == null) {
            return true;
        }
        for (int i = 0; i < text.length(); i++) {
            final char ch = text.charAt(i);
            if (ch < 0x20 || ch == 0x7F || Character.isWhitespace(ch)) {
                return true;
            }
        }
        return false;
    }

    static String extractHttpsHost(String url) {
        if (url == null || !startsWithIgnoreCase(url, "https://") || hasControlOrWhitespace(url)) {
            return "";
        }
        final String rest = url.substring(8);
        int end = rest.length();
        for (int i = 0; i < rest.length(); i++) {
            final char ch = rest.charAt(i);
            if (ch == '/' || ch == '?' || ch == '#') {
                end = i;
                break;
            }
        }
        final String authority = rest.substring(0, end);
        if (authority.isEmpty() || authority.indexOf('@') >= 0 || authority.indexOf('\\') >= 0) {
            return "";
        }
        String host = authority;
        if (authority.startsWith("[")) {
            final int close = authority.indexOf(']');
            if (close <= 1) {
                return "";
            }
            host = authority.substring(0, close + 1);
            if (close + 1 < authority.length()) {
                final String portPart = authority.substring(close + 1);
                if (!isValidPortSuffix(portPart)) {
                    return "";
                }
            }
        } else {
            final int colon = authority.lastIndexOf(':');
            if (colon >= 0) {
                host = authority.substring(0, colon);
                final String portPart = authority.substring(colon);
                if (!isValidPortSuffix(portPart)) {
                    return "";
                }
            }
        }
        if (host.isEmpty() || host.indexOf(':') >= 0 && !host.startsWith("[")) {
            return "";
        }
        if (!host.startsWith("[")) {
            for (int i = 0; i < host.length(); i++) {
                final char ch = host.charAt(i);
                final boolean valid = (ch >= 'a' && ch <= 'z')
                    || (ch >= 'A' && ch <= 'Z')
                    || (ch >= '0' && ch <= '9')
                    || ch == '.' || ch == '-';
                if (!valid) {
                    return "";
                }
            }
            if (host.startsWith(".") || host.endsWith(".") || host.contains("..")) {
                return "";
            }
        }
        return host.toLowerCase(Locale.US);
    }

    private static boolean isValidPortSuffix(String portSuffix) {
        if (portSuffix == null || portSuffix.length() < 2 || portSuffix.charAt(0) != ':') {
            return false;
        }
        int port = 0;
        for (int i = 1; i < portSuffix.length(); i++) {
            final char ch = portSuffix.charAt(i);
            if (ch < '0' || ch > '9') {
                return false;
            }
            port = port * 10 + (ch - '0');
            if (port > 65535) {
                return false;
            }
        }
        return port >= 1;
    }

    static boolean isValidMirrorPrefix(String prefix) {
        if (prefix == null) {
            return true;
        }
        final String trimmed = prefix.trim();
        if (trimmed.isEmpty()) {
            return true;
        }
        if (!trimmed.startsWith("https://") || hasControlOrWhitespace(trimmed)) {
            return false;
        }
        if (trimmed.indexOf('?') >= 0 || trimmed.indexOf('#') >= 0 || trimmed.indexOf('\\') >= 0) {
            return false;
        }
        final String host = extractHttpsHost(trimmed);
        if (host.isEmpty()) {
            return false;
        }
        final String rest = trimmed.substring(8);
        final int slash = rest.indexOf('/');
        if (slash >= 0) {
            final String path = rest.substring(slash);
            if (path.contains("..")) {
                return false;
            }
        }
        return true;
    }

    static String normalizeMirrorPrefix(String prefix) {
        if (prefix == null) {
            return "";
        }
        final String trimmed = prefix.trim();
        if (trimmed.isEmpty() || !isValidMirrorPrefix(trimmed)) {
            return "";
        }
        return trimmed.endsWith("/") ? trimmed : (trimmed + "/");
    }

    static String mirrorPresetId(String prefix) {
        final String norm = normalizeMirrorPrefix(prefix);
        for (int i = 0; i < MIRROR_PRESETS.length; i++) {
            if (MIRROR_PRESETS[i].prefix.equals(norm)) {
                return MIRROR_PRESETS[i].id;
            }
        }
        return "custom";
    }

    static String applyMirrorPrefix(String url, String mirrorPrefix) {
        if (url == null || url.isEmpty()) {
            return "";
        }
        final String prefix = normalizeMirrorPrefix(mirrorPrefix);
        if (prefix.isEmpty()) {
            return url;
        }
        if (url.startsWith(prefix)) {
            return url;
        }
        if (!url.startsWith("https://github.com/")
                && !url.startsWith("https://objects.githubusercontent.com/")
                && !url.startsWith("https://release-assets.githubusercontent.com/")) {
            return url;
        }
        return prefix + url;
    }

    static boolean isOfficialGithubDownloadHost(String host) {
        return "objects.githubusercontent.com".equals(host)
            || "release-assets.githubusercontent.com".equals(host);
    }

    private static boolean hasUnsafePathSegment(String url) {
        if (url == null || url.indexOf('\\') >= 0) {
            return true;
        }
        final int pathStart = url.indexOf('/', 8);
        if (pathStart < 0) {
            return false;
        }
        int pathEnd = url.length();
        final int q = url.indexOf('?', pathStart);
        if (q >= 0 && q < pathEnd) {
            pathEnd = q;
        }
        final int h = url.indexOf('#', pathStart);
        if (h >= 0 && h < pathEnd) {
            pathEnd = h;
        }
        final String path = url.substring(pathStart, pathEnd);
        return path.contains("/../")
            || path.endsWith("/..")
            || path.contains("%2e%2e")
            || path.contains("%2E%2E")
            || path.contains("%2e%2E")
            || path.contains("%2E%2e");
    }

    static boolean isAllowedArtifactUrl(String url) {
        final String host = extractHttpsHost(url);
        if (host.isEmpty() || hasUnsafePathSegment(url)) {
            return false;
        }
        if ("github.com".equals(host)) {
            return url.startsWith(ALLOWED_RELEASES_PREFIX);
        }
        return isOfficialGithubDownloadHost(host);
    }

    static boolean isAllowedRedirectUrl(String fromUrl, String toUrl, String configuredMirrorPrefix) {
        if (toUrl == null || toUrl.isEmpty() || hasControlOrWhitespace(toUrl)) {
            return false;
        }
        // Strictly reject HTTPS -> HTTP or any non-HTTPS redirect.
        if (!toUrl.startsWith("https://") || hasUnsafePathSegment(toUrl)) {
            return false;
        }
        final String targetHost = extractHttpsHost(toUrl);
        if (targetHost.isEmpty()) {
            return false;
        }
        // Keep check symmetric if caller passes a source URL using HTTP.
        if (fromUrl != null && !fromUrl.isEmpty() && !startsWithIgnoreCase(fromUrl, "https://")) {
            return false;
        }
        if ("github.com".equals(targetHost)) {
            return toUrl.startsWith(ALLOWED_RELEASES_PREFIX);
        }
        if (isOfficialGithubDownloadHost(targetHost)) {
            return true;
        }
        final String normMirror = normalizeMirrorPrefix(configuredMirrorPrefix);
        if (!normMirror.isEmpty()) {
            final String mirrorHost = extractHttpsHost(normMirror);
            return !mirrorHost.isEmpty() && mirrorHost.equals(targetHost);
        }
        return false;
    }

    static String resolveRedirectUrl(String baseUrl, String locationHeader) {
        if (locationHeader == null) {
            return "";
        }
        final String trimmed = locationHeader.trim();
        if (trimmed.isEmpty() || hasControlOrWhitespace(trimmed)) {
            return "";
        }
        try {
            final URI base = new URI(baseUrl);
            final URI resolved = base.resolve(trimmed);
            return resolved.toString();
        } catch (Exception ignored) {
            return "";
        }
    }

    static String sanitizeReleaseUrl(String candidate) {
        if (candidate != null
                && candidate.startsWith(ALLOWED_RELEASES_PREFIX)
                && !hasControlOrWhitespace(candidate)
                && !hasUnsafePathSegment(candidate)) {
            return candidate;
        }
        return DEFAULT_RELEASES_URL;
    }

    static String normalizeHexFingerprint(String raw) {
        if (raw == null) {
            return "";
        }
        final StringBuilder sb = new StringBuilder(64);
        for (int i = 0; i < raw.length(); i++) {
            final char ch = raw.charAt(i);
            if (ch == ':' || Character.isWhitespace(ch)) {
                continue;
            }
            if ((ch >= '0' && ch <= '9')
                    || (ch >= 'a' && ch <= 'f')
                    || (ch >= 'A' && ch <= 'F')) {
                sb.append(Character.toLowerCase(ch));
            } else {
                return "";
            }
        }
        return sb.toString();
    }

    /**
     * Validates a downloaded APK archive metadata against the currently
     * installed app. Returns an empty string when valid, or a clear Chinese
     * message otherwise.
     */
    static String evaluateArchiveCheck(String expectedPackage,
                                       String archivePackage,
                                       long currentVersionCode,
                                       long archiveVersionCode,
                                       String installedCertSha256,
                                       String archiveCertSha256) {
        if (archivePackage == null || archivePackage.isEmpty()
                || !archivePackage.equals(expectedPackage)) {
            return "安装包与应用包名不匹配，已中止安装";
        }
        if (archiveVersionCode <= currentVersionCode) {
            return "安装包版本号（" + archiveVersionCode + "）不高于当前版本（"
                + currentVersionCode + "），无需重复安装";
        }
        final String curCert = normalizeHexFingerprint(installedCertSha256);
        final String newCert = normalizeHexFingerprint(archiveCertSha256);
        if (!curCert.isEmpty() && !newCert.isEmpty() && !curCert.equals(newCert)) {
            return "新版本签名与当前已安装版本不一致（若此前安装的是旧版调试包，请先卸载当前应用，再点击下方链接下载并安装正式版）";
        }
        return "";
    }

    static boolean isSignatureMismatchError(String message) {
        return message != null && (message.contains("签名与当前已安装版本不一致")
            || message.contains("签名或版本与已安装应用冲突"));
    }

    static String mapPackageInstallerStatusMessage(int status, String systemMessage) {
        switch (status) {
            case STATUS_SUCCESS:
                return "更新安装成功";
            case STATUS_FAILURE_BLOCKED:
                return "安装被系统拦截，请确认已允许「桌伴副屏」安装未知应用";
            case STATUS_FAILURE_ABORTED:
                return "已取消安装";
            case STATUS_FAILURE_INVALID:
                return "安装包无效或已损坏，请重新下载";
            case STATUS_FAILURE_CONFLICT:
                return "签名或版本与已安装应用冲突。若此前安装的是旧版调试包，请先卸载后再安装正式版";
            case STATUS_FAILURE_STORAGE:
                return "设备存储空间不足，请清理后重试";
            case STATUS_FAILURE_INCOMPATIBLE:
                return "安装包与当前设备架构或系统版本不兼容";
            case STATUS_FAILURE_TIMEOUT:
                return "安装操作超时，请重试";
            case STATUS_FAILURE:
            default:
                if (systemMessage != null && !systemMessage.trim().isEmpty()) {
                    return "安装失败：" + systemMessage.trim();
                }
                return "系统安装器未能完成安装，请重试或前往 Releases 手动安装";
        }
    }

    static String formatBytes(long bytes) {
        final long safe = Math.max(0L, bytes);
        if (safe < 1024L) {
            return safe + " B";
        }
        if (safe < 1024L * 1024L) {
            return String.format(Locale.US, "%.1f KB", safe / 1024.0);
        }
        return String.format(Locale.US, "%.1f MB", safe / (1024.0 * 1024.0));
    }

    static String formatProgressText(long downloaded, long total) {
        if (total <= 0L) {
            return formatBytes(downloaded);
        }
        final long clamped = Math.min(Math.max(0L, downloaded), total);
        final int pct = (int) Math.max(0L, Math.min(100L, (clamped * 100L) / total));
        return formatBytes(clamped) + " / " + formatBytes(total) + " (" + pct + "%)";
    }

    private static boolean startsWithIgnoreCase(String text, String prefix) {
        if (text == null || text.length() < prefix.length()) {
            return false;
        }
        return text.regionMatches(true, 0, prefix, 0, prefix.length());
    }

    private static String nonNull(String s) {
        return s != null ? s : "";
    }
}
