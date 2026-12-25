import Foundation

@main
struct UpdateManagerSecurityTests {
    static func check(_ condition: @autoclosure () -> Bool, _ message: String, line: Int = #line) {
        if !condition() {
            fputs("FAIL update_manager_test.swift:\(line): \(message)\n", stderr)
            exit(1)
        }
    }

    static func main() {
        let gh = "https://github.com/SupremacySakura/desk-mate/releases/latest/download/update-manifest.json"
        check(UpdateManager.applyMirrorPrefix(gh, mirrorPrefix: "") == gh, "empty mirror keeps URL")
        check(UpdateManager.applyMirrorPrefix(gh, mirrorPrefix: "https://ghfast.top") == "https://ghfast.top/\(gh)", "https mirror accepted")
        check(UpdateManager.applyMirrorPrefix(gh, mirrorPrefix: "http://ghfast.top") == gh, "http mirror rejected")
        check(UpdateManager.applyMirrorPrefix(gh, mirrorPrefix: "https://ghfast.top/\nX-Evil: 1") == gh, "control char mirror rejected")
        check(UpdateManager.applyMirrorPrefix(gh, mirrorPrefix: "javascript:alert(1)") == gh, "non-https scheme rejected")

        let validRelease = "https://github.com/SupremacySakura/desk-mate/releases/tag/v2.2.0"
        check(UpdateManager.sanitizeReleaseURL(validRelease) == validRelease, "valid release URL preserved")
        check(UpdateManager.sanitizeReleaseURL("https://evil.example/releases/tag/v2.2.0") == UpdateConfig.defaultReleasesURLString, "non-GitHub release URL rejected")
        check(UpdateManager.sanitizeReleaseURL("https://github.com/other/repo/releases/tag/v1.0.0") == UpdateConfig.defaultReleasesURLString, "other repo release URL rejected")
        check(UpdateManager.sanitizeReleaseURL("http://github.com/SupremacySakura/desk-mate/releases/tag/v2.2.0") == UpdateConfig.defaultReleasesURLString, "http release URL rejected")
        check(UpdateManager.sanitizeReleaseURL("https://github.com/SupremacySakura/desk-mate/releases/tag/v2.2.0\r\n") == UpdateConfig.defaultReleasesURLString, "control char release URL rejected")
        check(UpdateManager.sanitizeReleaseURL(nil) == UpdateConfig.defaultReleasesURLString, "nil release URL falls back")

        check(UpdateManager.isAllowedArtifactURL("https://github.com/SupremacySakura/desk-mate/releases/download/v2.2.0/app.zip"), "github.com allowed")
        check(UpdateManager.isAllowedArtifactURL("https://objects.githubusercontent.com/some/path"), "objects.githubusercontent.com allowed")
        check(UpdateManager.isAllowedArtifactURL("https://release-assets.githubusercontent.com/some/path"), "release-assets.githubusercontent.com allowed")
        check(!UpdateManager.isAllowedArtifactURL("http://github.com/SupremacySakura/desk-mate/app.zip"), "http artifact rejected")
        check(!UpdateManager.isAllowedArtifactURL("https://evil.example/app.zip"), "evil host rejected")
        check(!UpdateManager.isAllowedArtifactURL("https://github.com/a b.zip"), "whitespace artifact rejected")

        let mgr = UpdateManager()
        mgr.setMirrorPrefix("http://insecure.example")
        check(mgr.snapshot().mirrorPrefix.isEmpty, "setMirrorPrefix rejects http://")
        mgr.setMirrorPrefix("https://mirror.example")
        check(mgr.snapshot().mirrorPrefix == "https://mirror.example", "setMirrorPrefix accepts https://")
        mgr.setMirrorPrefix("")
        check(mgr.snapshot().mirrorPrefix.isEmpty, "setMirrorPrefix allows clearing")

        print("all macOS UpdateManager security tests passed")
    }
}
