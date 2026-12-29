package dev.deskmate.client;

final class NativeBridge {
    @FunctionalInterface
    interface ManifestVerifier {
        String verify(String rawJson, String currentVersion, String platformKey) throws Throwable;
    }

    @FunctionalInterface
    interface ArtifactVerifier {
        String verify(String apkPath, String version, String platformKey,
                      String sha256, long size, String signature) throws Throwable;
    }

    static volatile ManifestVerifier manifestVerifier = (rawJson, v, p) -> rawJson;
    static volatile ArtifactVerifier artifactVerifier = (path, v, p, sha, sz, sig) -> "";

    static void reset() {
        manifestVerifier = (rawJson, v, p) -> rawJson;
        artifactVerifier = (path, v, p, sha, sz, sig) -> "";
    }

    static String parseAndVerifyUpdateManifest(String rawJson, String currentVersion, String platformKey)
            throws Throwable {
        return manifestVerifier.verify(rawJson, currentVersion, platformKey);
    }

    static String verifyUpdateArtifactFile(String apkPath, String version, String platformKey,
                                           String sha256, long size, String signature)
            throws Throwable {
        return artifactVerifier.verify(apkPath, version, platformKey, sha256, size, signature);
    }

    static String applyUpdateMirrorPrefix(String url, String mirrorPrefix) {
        return UpdatePolicy.applyMirrorPrefix(url, mirrorPrefix);
    }
}
