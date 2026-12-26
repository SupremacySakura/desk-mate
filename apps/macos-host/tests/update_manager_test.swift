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
        testSecurityValidation()
        testSchedulerTimelinessAndBackoff()
        testSkipVersionAndOneShotNotificationPolicy()
        testSnapshotVisibilityAndPersistence()
        print("all macOS UpdateManager security & scheduler tests passed")
    }

    static func testSecurityValidation() {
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
    }

    static func testSchedulerTimelinessAndBackoff() {
        var scheduler = UpdateCheckScheduler()
        let t0: TimeInterval = 10_000

        check(UpdateCheckScheduler.startupDelaySeconds == 4.0, "startup delay must stay 4s")
        check(UpdateCheckScheduler.periodicIntervalSeconds == 7200.0, "periodic interval must be 2h (7200s)")
        check(UpdateCheckScheduler.eventThrottleSeconds == 1800.0, "event throttle must be 30m (1800s)")
        check(UpdateCheckScheduler.retryBackoffSeconds == [30.0, 120.0, 600.0], "backoff must be 30s -> 2m -> 10m")

        // Before any check, event & periodic checks are allowed only when enabled
        check(scheduler.shouldRunEventTriggeredCheck(now: t0, autoCheckEnabled: true), "initial event check allowed")
        check(!scheduler.shouldRunEventTriggeredCheck(now: t0, autoCheckEnabled: false), "disabled auto-check blocks event check")
        check(scheduler.shouldRunPeriodicCheck(now: t0, autoCheckEnabled: true), "initial periodic check allowed")
        check(!scheduler.shouldRunPeriodicCheck(now: t0, autoCheckEnabled: false), "disabled auto-check blocks periodic check")

        // Start & succeed at t0
        scheduler.markCheckStarted(at: t0, manual: false)
        scheduler.markCheckSucceeded(at: t0 + 1)

        // Event throttle: blocked before 30m, allowed at 30m
        check(!scheduler.shouldRunEventTriggeredCheck(now: t0 + 1799, autoCheckEnabled: true), "wake/reopen blocked before 30m")
        check(scheduler.shouldRunEventTriggeredCheck(now: t0 + 1800, autoCheckEnabled: true), "wake/reopen allowed at 30m")
        check(!scheduler.shouldRunEventTriggeredCheck(now: t0 + 3600, autoCheckEnabled: false), "wake/reopen blocked when autoCheck disabled")

        // Periodic interval: blocked before 2h, allowed at 2h
        check(!scheduler.shouldRunPeriodicCheck(now: t0 + 7199, autoCheckEnabled: true), "periodic check blocked before 2h")
        check(scheduler.shouldRunPeriodicCheck(now: t0 + 7200, autoCheckEnabled: true), "periodic check allowed at 2h")

        // Exponential backoff: 30s -> 120s -> 600s -> nil (max 3 retries)
        let d1 = scheduler.markAutoCheckFailed(at: t0)
        check(d1 == 30.0, "1st auto failure retries in 30s")
        check(scheduler.consecutiveAutoFailures == 1, "failure count should be 1")
        check(!scheduler.isRetryDue(now: t0 + 29, autoCheckEnabled: true), "retry not due at 29s")
        check(scheduler.isRetryDue(now: t0 + 30, autoCheckEnabled: true), "retry due at 30s")
        check(!scheduler.isRetryDue(now: t0 + 30, autoCheckEnabled: false), "retry suppressed when autoCheck disabled")

        let d2 = scheduler.markAutoCheckFailed(at: t0 + 30)
        check(d2 == 120.0, "2nd auto failure retries in 120s")
        check(scheduler.consecutiveAutoFailures == 2, "failure count should be 2")

        let d3 = scheduler.markAutoCheckFailed(at: t0 + 150)
        check(d3 == 600.0, "3rd auto failure retries in 600s")
        check(scheduler.consecutiveAutoFailures == 3, "failure count should be 3")

        let d4 = scheduler.markAutoCheckFailed(at: t0 + 750)
        check(d4 == nil, "4th auto failure stops retrying for this cycle")
        check(scheduler.nextRetryAt == nil, "nextRetryAt cleared after exhausting 3 retries")

        // Manual check resets failure counter & retry schedule
        scheduler.markCheckStarted(at: t0 + 800, manual: true)
        check(scheduler.consecutiveAutoFailures == 0, "manual check resets failure count")
        check(scheduler.nextRetryAt == nil, "manual check clears nextRetryAt")

        // Auto failure followed by success also resets failure counter
        check(scheduler.markAutoCheckFailed(at: t0 + 900) == 30.0, "backoff restarts at 30s after manual reset")
        scheduler.markCheckSucceeded(at: t0 + 935)
        check(scheduler.consecutiveAutoFailures == 0, "success resets failure count")
        check(scheduler.nextRetryAt == nil, "success clears nextRetryAt")
    }

    static func testSkipVersionAndOneShotNotificationPolicy() {
        // Auto check skips matching or older versions
        check(!UpdateVersionPolicy.shouldSurfaceUpdate(candidateVersion: "2.4.0", skippedVersion: "2.4.0", manual: false), "auto check hides skipped version")
        check(!UpdateVersionPolicy.shouldSurfaceUpdate(candidateVersion: "2.3.9", skippedVersion: "2.4.0", manual: false), "auto check hides version older than skipped")
        check(UpdateVersionPolicy.shouldSurfaceUpdate(candidateVersion: "2.4.1", skippedVersion: "2.4.0", manual: false), "auto check surfaces strictly newer version")
        check(UpdateVersionPolicy.shouldSurfaceUpdate(candidateVersion: "2.4.0", skippedVersion: nil, manual: false), "auto check surfaces when no skipped version")

        // Manual check always shows matching skipped version
        check(UpdateVersionPolicy.shouldSurfaceUpdate(candidateVersion: "2.4.0", skippedVersion: "2.4.0", manual: true), "manual check always surfaces skipped version")

        // Clearing skipped version only when strictly newer version arrives
        check(!UpdateVersionPolicy.shouldClearSkippedVersion(candidateVersion: "2.4.0", skippedVersion: "2.4.0"), "same version does not clear skip")
        check(!UpdateVersionPolicy.shouldClearSkippedVersion(candidateVersion: "2.3.9", skippedVersion: "2.4.0"), "older version does not clear skip")
        check(UpdateVersionPolicy.shouldClearSkippedVersion(candidateVersion: "2.4.1", skippedVersion: "2.4.0"), "newer version clears skip")
        check(!UpdateVersionPolicy.shouldClearSkippedVersion(candidateVersion: "2.4.1", skippedVersion: nil), "nil skip stays false")

        // One-shot OS notification dedup
        check(UpdateVersionPolicy.shouldSendOneShotNotification(version: "2.4.0", lastNotifiedVersion: nil), "first notification allowed")
        check(!UpdateVersionPolicy.shouldSendOneShotNotification(version: "2.4.0", lastNotifiedVersion: "2.4.0"), "same version must not re-notify")
        check(UpdateVersionPolicy.shouldSendOneShotNotification(version: "2.4.1", lastNotifiedVersion: "2.4.0"), "new version notifies once")
        check(!UpdateVersionPolicy.shouldSendOneShotNotification(version: "", lastNotifiedVersion: nil), "empty version never notifies")

        // Retry formatting
        check(UpdateVersionPolicy.formatRetryDelay(30) == "30 秒后重试", "30s formatting")
        check(UpdateVersionPolicy.formatRetryDelay(120) == "2 分钟后重试", "120s formatting")
        check(UpdateVersionPolicy.formatRetryDelay(600) == "10 分钟后重试", "600s formatting")
    }

    static func testSnapshotVisibilityAndPersistence() {
        var snap = UpdateStateSnapshot()
        check(!snap.hasVisibleUpdate, "idle snapshot has no visible update")
        check(!snap.hasActionableAvailableUpdate, "idle snapshot has no actionable update")

        snap.phase = .available
        snap.availableVersion = "2.4.0"
        snap.isUpdateSkipped = false
        check(snap.hasVisibleUpdate, "unskipped available update is visible")
        check(snap.hasActionableAvailableUpdate, "unskipped available update is actionable")

        snap.isUpdateSkipped = true
        check(!snap.hasVisibleUpdate, "skipped available update is quiet")
        check(!snap.hasActionableAvailableUpdate, "skipped available update is not actionable")

        for activePhase in [UpdatePhase.downloading, .verifying, .installing] {
            snap.phase = activePhase
            snap.isUpdateSkipped = true
            check(snap.hasVisibleUpdate, "\(activePhase) remains visible even if previously skipped")
            check(!snap.hasActionableAvailableUpdate, "\(activePhase) is not actionable available")
        }

        // Isolated UserDefaults tests
        let suiteName = "dev.deskmate.update_manager_test.\(UUID().uuidString)"
        guard let defaults = UserDefaults(suiteName: suiteName) else {
            check(false, "failed to create isolated UserDefaults suite")
            return
        }
        defer { defaults.removePersistentDomain(forName: suiteName) }

        let mgr = UpdateManager(defaults: defaults)
        mgr.setMirrorPrefix("http://insecure.example")
        check(mgr.snapshot().mirrorPrefix.isEmpty, "setMirrorPrefix rejects http://")
        mgr.setMirrorPrefix("https://mirror.example")
        check(mgr.snapshot().mirrorPrefix == "https://mirror.example", "setMirrorPrefix accepts https://")
        mgr.setMirrorPrefix("")
        check(mgr.snapshot().mirrorPrefix.isEmpty, "setMirrorPrefix allows clearing")

        // Persisted skipped version loads across instances and clears cleanly
        defaults.set("2.4.0", forKey: UpdateManager.skippedVersionPref)
        let mgrReloaded = UpdateManager(defaults: defaults)
        check(mgrReloaded.snapshot().skippedVersion == "2.4.0", "skippedVersion persisted across reload")
        mgrReloaded.clearSkippedVersion()
        check(mgrReloaded.snapshot().skippedVersion == nil, "clearSkippedVersion resets state")
        check(defaults.string(forKey: UpdateManager.skippedVersionPref) == nil, "clearSkippedVersion clears UserDefaults")

        // Disabling auto check persists and clears retry text
        mgrReloaded.setAutoCheckEnabled(false)
        check(!mgrReloaded.autoCheckEnabled, "setAutoCheckEnabled(false) updates state")
        let mgrDisabled = UpdateManager(defaults: defaults)
        check(!mgrDisabled.autoCheckEnabled, "autoCheckEnabled persisted across reload")
    }
}
