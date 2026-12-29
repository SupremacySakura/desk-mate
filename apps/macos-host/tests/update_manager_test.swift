import CryptoKit
import Foundation

@main
struct UpdateManagerSecurityTests {
    static func check(_ condition: @autoclosure () -> Bool, _ message: String, line: Int = #line) {
        if !condition() {
            fputs("FAIL update_manager_test.swift:\(line): \(message)\n", stderr)
            exit(1)
        }
    }

    static func main() throws {
        testSecurityValidation()
        testSchedulerTimelinessAndBackoff()
        testSemVerPrereleaseOrdering()
        testInvalidManifestAdvancesRetryBackoff()
        testPeriodicCheckSchedulesTwoHoursAfterStartupCheck()
        testSkipVersionAndOneShotNotificationPolicy()
        testSnapshotVisibilityAndPersistence()
        try testNotificationRecordedAfterAcceptance()
        try testSwapAndRelaunchScriptGuardsLiveProcess()
        try testSwapAndRelaunchScriptSwapsAfterExit()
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
        check(UpdateManager.isAllowedArtifactURL("https://GITHUB.COM/SupremacySakura/desk-mate/releases/download/v2.2.0/app.zip"), "case-insensitive github.com allowed")
        check(UpdateManager.isAllowedArtifactURL("https://objects.githubusercontent.com/some/path"), "objects.githubusercontent.com allowed")
        check(UpdateManager.isAllowedArtifactURL("https://release-assets.githubusercontent.com/some/path"), "release-assets.githubusercontent.com allowed")
        check(!UpdateManager.isAllowedArtifactURL("http://github.com/SupremacySakura/desk-mate/releases/download/v2.2.0/app.zip"), "http artifact rejected")
        check(!UpdateManager.isAllowedArtifactURL("https://github.com/other/repo/releases/download/v2.2.0/app.zip"), "other repo github.com artifact rejected")
        check(!UpdateManager.isAllowedArtifactURL("https://github.com/SupremacySakura/desk-mate/archive/refs/tags/v2.2.0.zip"), "non-releases github.com path rejected")
        check(!UpdateManager.isAllowedArtifactURL("https://github.com/SupremacySakura/desk-mate/releases/../other/app.zip"), "path traversal artifact rejected")
        check(!UpdateManager.isAllowedArtifactURL("https://user:pass@github.com/SupremacySakura/desk-mate/releases/download/v2.2.0/app.zip"), "userinfo artifact rejected")
        check(!UpdateManager.isAllowedArtifactURL("https://evil.example/app.zip"), "evil host rejected")
        check(!UpdateManager.isAllowedArtifactURL("https://github.com/a b.zip"), "whitespace artifact rejected")

        // Redirect validation parity tests (B7B-03)
        let allowedReleaseRedirect = URL(string: "https://github.com/SupremacySakura/desk-mate/releases/download/v2.5.2/app.zip")!
        let allowedUpperHostRedirect = URL(string: "https://GITHUB.COM/SupremacySakura/desk-mate/releases/download/v2.5.2/app.zip")!
        let allowedObjectsRedirect = URL(string: "https://objects.githubusercontent.com/github-production-release-asset/app.zip")!
        let allowedAssetsRedirect = URL(string: "https://release-assets.githubusercontent.com/github-production-release-asset/app.zip")!
        let allowedMirrorRedirect = URL(string: "https://ghfast.top/https://github.com/SupremacySakura/desk-mate/releases/download/v2.5.2/app.zip")!
        let httpDowngradeGitHub = URL(string: "http://github.com/SupremacySakura/desk-mate/releases/download/v2.5.2/app.zip")!
        let httpDowngradeObjects = URL(string: "http://objects.githubusercontent.com/app.zip")!
        let httpDowngradeMirror = URL(string: "http://ghfast.top/app.zip")!
        let evilHostRedirect = URL(string: "https://evil.example/app.zip")!
        let otherRepoRedirect = URL(string: "https://github.com/other/repo/releases/download/v1.0.0/app.zip")!
        let traversalRedirect = URL(string: "https://github.com/SupremacySakura/desk-mate/releases/%2e%2e/other/app.zip")!

        check(UpdateManager.isAllowedRedirectURL(allowedReleaseRedirect, configuredMirrorPrefix: nil), "valid github.com releases redirect accepted")
        check(UpdateManager.isAllowedRedirectURL(allowedUpperHostRedirect, configuredMirrorPrefix: nil), "case-insensitive github.com releases redirect accepted")
        check(UpdateManager.isAllowedRedirectURL(allowedObjectsRedirect, configuredMirrorPrefix: nil), "objects.githubusercontent.com redirect accepted")
        check(UpdateManager.isAllowedRedirectURL(allowedAssetsRedirect, configuredMirrorPrefix: nil), "release-assets.githubusercontent.com redirect accepted")
        check(UpdateManager.isAllowedRedirectURL(allowedMirrorRedirect, configuredMirrorPrefix: "https://ghfast.top"), "configured https mirror redirect accepted")
        check(!UpdateManager.isAllowedRedirectURL(allowedMirrorRedirect, configuredMirrorPrefix: nil), "unconfigured mirror redirect rejected")
        check(!UpdateManager.isAllowedRedirectURL(allowedMirrorRedirect, configuredMirrorPrefix: "http://ghfast.top"), "http mirror config does not allow redirect")
        check(!UpdateManager.isAllowedRedirectURL(httpDowngradeGitHub, configuredMirrorPrefix: nil), "HTTPS->HTTP github downgrade rejected")
        check(!UpdateManager.isAllowedRedirectURL(httpDowngradeObjects, configuredMirrorPrefix: nil), "HTTPS->HTTP objects downgrade rejected")
        check(!UpdateManager.isAllowedRedirectURL(httpDowngradeMirror, configuredMirrorPrefix: "https://ghfast.top"), "HTTPS->HTTP mirror downgrade rejected")
        check(!UpdateManager.isAllowedRedirectURL(evilHostRedirect, configuredMirrorPrefix: "https://ghfast.top"), "arbitrary third-party redirect rejected")
        check(!UpdateManager.isAllowedRedirectURL(otherRepoRedirect, configuredMirrorPrefix: nil), "other repo github redirect rejected")
        check(!UpdateManager.isAllowedRedirectURL(traversalRedirect, configuredMirrorPrefix: nil), "encoded path traversal redirect rejected")

        // Verify URLSessionDownloadDelegate redirect callback enforces the policy
        let suiteName = "dev.deskmate.update_manager_redirect.\(UUID().uuidString)"
        if let defaults = UserDefaults(suiteName: suiteName) {
            defer { defaults.removePersistentDomain(forName: suiteName) }
            let mgr = UpdateManager(defaults: defaults)
            mgr.setMirrorPrefix("https://ghfast.top")
            let dummySession = URLSession(configuration: .ephemeral)
            defer { dummySession.invalidateAndCancel() }
            let dummyTask = dummySession.dataTask(with: allowedReleaseRedirect)
            let resp302 = HTTPURLResponse(url: allowedReleaseRedirect, statusCode: 302, httpVersion: "HTTP/1.1", headerFields: nil)!

            var blockedResult: URLRequest? = URLRequest(url: allowedReleaseRedirect)
            mgr.urlSession(dummySession, task: dummyTask, willPerformHTTPRedirection: resp302, newRequest: URLRequest(url: evilHostRedirect)) { req in
                blockedResult = req
            }
            check(blockedResult == nil, "delegate refuses third-party redirect")

            var downgradeResult: URLRequest? = URLRequest(url: allowedReleaseRedirect)
            mgr.urlSession(dummySession, task: dummyTask, willPerformHTTPRedirection: resp302, newRequest: URLRequest(url: httpDowngradeGitHub)) { req in
                downgradeResult = req
            }
            check(downgradeResult == nil, "delegate refuses HTTPS->HTTP downgrade")

            var mirrorResult: URLRequest? = nil
            mgr.urlSession(dummySession, task: dummyTask, willPerformHTTPRedirection: resp302, newRequest: URLRequest(url: allowedMirrorRedirect)) { req in
                mirrorResult = req
            }
            check(mirrorResult?.url == allowedMirrorRedirect, "delegate allows configured HTTPS mirror redirect")
        } else {
            check(false, "failed to create isolated UserDefaults suite for redirect delegate test")
        }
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

    static func testSemVerPrereleaseOrdering() {
        let orderedChain = [
            "1.0.0-alpha",
            "1.0.0-alpha.1",
            "1.0.0-alpha.beta",
            "1.0.0-beta",
            "1.0.0-beta.2",
            "1.0.0-beta.11",
            "1.0.0-rc.1",
            "1.0.0",
        ]
        for i in 0..<orderedChain.count {
            for j in (i + 1)..<orderedChain.count {
                guard let lhs = ParsedSemVer(orderedChain[i]),
                      let rhs = ParsedSemVer(orderedChain[j]) else {
                    check(false, "failed to parse \(orderedChain[i]) or \(orderedChain[j])")
                    return
                }
                check(lhs < rhs, "\(orderedChain[i]) must be < \(orderedChain[j])")
                check(!(rhs < lhs), "\(orderedChain[j]) must not be < \(orderedChain[i])")
            }
        }

        guard let beta2 = ParsedSemVer("2.4.0-beta.2"),
              let beta10 = ParsedSemVer("2.4.0-beta.10"),
              let alpha2 = ParsedSemVer("2.4.0-alpha.2"),
              let alpha10 = ParsedSemVer("2.4.0-alpha.10"),
              let huge1 = ParsedSemVer("2.4.0-beta.99999999999999999999999999"),
              let huge2 = ParsedSemVer("2.4.0-beta.100000000000000000000000000") else {
            check(false, "failed to parse beta/alpha/huge prerelease versions")
            return
        }
        check(beta2 < beta10, "2.4.0-beta.2 < 2.4.0-beta.10")
        check(!(beta10 < beta2), "2.4.0-beta.10 not < 2.4.0-beta.2")
        check(alpha2 < alpha10, "2.4.0-alpha.2 < 2.4.0-alpha.10")
        check(huge1 < huge2, "arbitrary-length numeric prerelease identifiers compare without overflow")
        check(
            UpdateVersionPolicy.shouldSurfaceUpdate(
                candidateVersion: "2.4.0-beta.10",
                skippedVersion: "2.4.0-beta.2",
                manual: false
            ),
            "2.4.0-beta.10 must surface when 2.4.0-beta.2 is skipped"
        )
    }

    final class StubManifestURLProtocol: URLProtocol {
        static let lock = NSLock()
        static var handler: ((URLRequest) -> (Int, Data))?

        override class func canInit(with request: URLRequest) -> Bool { true }
        override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }

        override func startLoading() {
            Self.lock.lock()
            let currentHandler = Self.handler
            Self.lock.unlock()
            guard let currentHandler else {
                client?.urlProtocol(self, didFailWithError: URLError(.badServerResponse))
                return
            }
            let (status, data) = currentHandler(request)
            let response = HTTPURLResponse(
                url: request.url!,
                statusCode: status,
                httpVersion: "HTTP/1.1",
                headerFields: ["Content-Type": "application/json"]
            )!
            client?.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
            client?.urlProtocol(self, didLoad: data)
            client?.urlProtocolDidFinishLoading(self)
        }

        override func stopLoading() {}
    }

    static func makeStubSession() -> URLSession {
        let config = URLSessionConfiguration.ephemeral
        config.protocolClasses = [StubManifestURLProtocol.self]
        return URLSession(configuration: config)
    }

    static func waitForCondition(timeout: TimeInterval = 5.0, _ condition: () -> Bool) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while Date() < deadline {
            if condition() { return true }
            Thread.sleep(forTimeInterval: 0.01)
        }
        return condition()
    }

    static func testInvalidManifestAdvancesRetryBackoff() {
        let suiteName = "dev.deskmate.update_manager_backoff.\(UUID().uuidString)"
        guard let defaults = UserDefaults(suiteName: suiteName) else {
            check(false, "failed to create isolated UserDefaults suite")
            return
        }
        defer { defaults.removePersistentDomain(forName: suiteName) }

        let badManifestJSON = """
        {
          "schema": 1,
          "version": "9.9.9",
          "artifacts": {
            "\(UpdateConfig.platformKey)": {
              "url": "https://github.com/SupremacySakura/desk-mate/releases/download/v9.9.9/DeskMate.zip",
              "sha256": "\(String(repeating: "a", count: 64))",
              "size": 1024,
              "signature": "\(String(repeating: "0", count: 128))"
            }
          }
        }
        """.data(using: .utf8)!

        StubManifestURLProtocol.lock.lock()
        StubManifestURLProtocol.handler = { _ in (200, badManifestJSON) }
        StubManifestURLProtocol.lock.unlock()
        defer {
            StubManifestURLProtocol.lock.lock()
            StubManifestURLProtocol.handler = nil
            StubManifestURLProtocol.lock.unlock()
        }

        let schedLock = NSLock()
        var currentTime: TimeInterval = 1000.0
        var scheduledDelays: [TimeInterval] = []
        var scheduledWork: [DispatchWorkItem] = []

        let mgr = UpdateManager(
            defaults: defaults,
            urlSession: makeStubSession(),
            manifestURLStringOverride: "https://example.invalid/update-manifest.json",
            currentVersionOverride: "2.3.0",
            nowProvider: {
                schedLock.lock()
                defer { schedLock.unlock() }
                return currentTime
            },
            delayedScheduler: { delay, work in
                schedLock.lock()
                scheduledDelays.append(delay)
                scheduledWork.append(work)
                schedLock.unlock()
            }
        )

        // Check 1 -> fail -> 30s retry
        mgr.checkForUpdates(manual: false)
        check(waitForCondition { mgr.snapshot().phase == .idle && mgr.snapshot().retryAttempt == 1 }, "1st invalid manifest sets retryAttempt=1")
        schedLock.lock()
        check(scheduledDelays == [30.0], "1st invalid manifest schedules 30s retry (got \(scheduledDelays))")
        let retry1 = scheduledWork.last
        currentTime += 30.0
        schedLock.unlock()

        // Check 2 -> fail -> 120s retry
        retry1?.perform()
        check(waitForCondition { mgr.snapshot().phase == .idle && mgr.snapshot().retryAttempt == 2 }, "2nd invalid manifest sets retryAttempt=2")
        schedLock.lock()
        check(scheduledDelays == [30.0, 120.0], "2nd invalid manifest schedules 120s retry (got \(scheduledDelays))")
        let retry2 = scheduledWork.last
        currentTime += 120.0
        schedLock.unlock()

        // Check 3 -> fail -> 600s retry
        retry2?.perform()
        check(waitForCondition { mgr.snapshot().phase == .idle && mgr.snapshot().retryAttempt == 3 }, "3rd invalid manifest sets retryAttempt=3")
        schedLock.lock()
        check(scheduledDelays == [30.0, 120.0, 600.0], "3rd invalid manifest schedules 600s retry (got \(scheduledDelays))")
        let retry3 = scheduledWork.last
        currentTime += 600.0
        schedLock.unlock()

        // Check 4 -> fail -> stop short retry (no new delay scheduled!)
        retry3?.perform()
        check(waitForCondition { mgr.snapshot().phase == .idle && mgr.snapshot().retryAttempt == 0 && mgr.snapshot().statusText.contains("下次周期") }, "4th invalid manifest stops short retries")
        schedLock.lock()
        check(scheduledDelays == [30.0, 120.0, 600.0], "4th invalid manifest schedules no further short retry (got \(scheduledDelays))")
        currentTime += 7200.0
        schedLock.unlock()

        // Check 5 -> fail -> still stopped (never reset back to 30s!)
        mgr.checkForUpdates(manual: false)
        check(waitForCondition { mgr.snapshot().phase == .idle && mgr.snapshot().retryAttempt == 0 && mgr.snapshot().statusText.contains("下次周期") }, "5th invalid manifest stays stopped without resetting to 30s")
        schedLock.lock()
        check(scheduledDelays == [30.0, 120.0, 600.0], "5th invalid manifest must never reset backoff to 30s (got \(scheduledDelays))")
        schedLock.unlock()
    }

    static func testPeriodicCheckSchedulesTwoHoursAfterStartupCheck() {
        let suiteName = "dev.deskmate.update_manager_periodic.\(UUID().uuidString)"
        guard let defaults = UserDefaults(suiteName: suiteName) else {
            check(false, "failed to create isolated UserDefaults suite")
            return
        }
        defer { defaults.removePersistentDomain(forName: suiteName) }

        let upToDateJSON = """
        {
          "schema": 1,
          "version": "2.3.0",
          "artifacts": {}
        }
        """.data(using: .utf8)!

        let reqLock = NSLock()
        var requestCount = 0
        StubManifestURLProtocol.lock.lock()
        StubManifestURLProtocol.handler = { _ in
            reqLock.lock()
            requestCount += 1
            reqLock.unlock()
            return (200, upToDateJSON)
        }
        StubManifestURLProtocol.lock.unlock()
        defer {
            StubManifestURLProtocol.lock.lock()
            StubManifestURLProtocol.handler = nil
            StubManifestURLProtocol.lock.unlock()
        }

        struct ScheduledEntry {
            let fireAt: TimeInterval
            let delay: TimeInterval
            let work: DispatchWorkItem
        }
        let schedLock = NSLock()
        var currentTime: TimeInterval = 0.0
        var entries: [ScheduledEntry] = []

        let mgr = UpdateManager(
            defaults: defaults,
            urlSession: makeStubSession(),
            manifestURLStringOverride: "https://example.invalid/update-manifest.json",
            currentVersionOverride: "2.3.0",
            nowProvider: {
                schedLock.lock()
                defer { schedLock.unlock() }
                return currentTime
            },
            delayedScheduler: { delay, work in
                schedLock.lock()
                entries.append(ScheduledEntry(fireAt: currentTime + delay, delay: delay, work: work))
                schedLock.unlock()
            }
        )

        // Start scheduling at t = 0
        mgr.startBackgroundScheduling()
        schedLock.lock()
        let startupEntry = entries.first(where: { !$0.work.isCancelled && $0.delay == 4.0 })
        schedLock.unlock()
        check(startupEntry != nil, "startup check scheduled at t=4s")

        // Advance clock to t = 4s and fire startup check
        schedLock.lock()
        currentTime = 4.0
        schedLock.unlock()
        startupEntry?.work.perform()
        check(waitForCondition {
            reqLock.lock(); defer { reqLock.unlock() }
            return requestCount == 1 && mgr.snapshot().phase == .upToDate
        }, "startup check completed at t=4s")

        // Assert the active periodic check is scheduled for t = 7204s (2h after startup check, NOT 14400s!)
        schedLock.lock()
        let activePeriodic = entries.filter { !$0.work.isCancelled && $0.work !== startupEntry?.work }
        schedLock.unlock()
        check(activePeriodic.count == 1, "exactly one active periodic check must be scheduled (got \(activePeriodic.count))")
        guard let nextPeriodic = activePeriodic.first else { return }
        check(abs(nextPeriodic.fireAt - 7204.0) < 0.001, "periodic check must fire at t=7204s (got \(nextPeriodic.fireAt))")

        // Advance clock to t = 7204s and verify the periodic check ACTUALLY runs (not skipped to 14400s!)
        schedLock.lock()
        currentTime = nextPeriodic.fireAt
        schedLock.unlock()
        nextPeriodic.work.perform()
        check(waitForCondition {
            reqLock.lock(); defer { reqLock.unlock() }
            return requestCount == 2 && mgr.snapshot().phase == .upToDate
        }, "periodic check must execute at t=7204s without being throttled to 4h")

        // Assert the subsequent periodic check is scheduled for t = 14404s
        schedLock.lock()
        let afterSecond = entries.filter {
            !$0.work.isCancelled && $0.work !== startupEntry?.work && $0.work !== nextPeriodic.work
        }
        schedLock.unlock()
        check(afterSecond.count == 1, "exactly one follow-up periodic check must be scheduled")
        if let followUp = afterSecond.first {
            check(abs(followUp.fireAt - 14404.0) < 0.001, "follow-up periodic check must fire at t=14404s (got \(followUp.fireAt))")
        }
        mgr.stopBackgroundScheduling()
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

    static func testNotificationRecordedAfterAcceptance() throws {
        let suiteName = "dev.deskmate.update_manager_notification.\(UUID().uuidString)"
        let defaults = UserDefaults(suiteName: suiteName)!
        defer { defaults.removePersistentDomain(forName: suiteName) }
        let version = "2.4.0"
        let key = Curve25519.Signing.PrivateKey()
        let sha256 = String(repeating: "0", count: 64)
        let payload = "deskmate-update-v1\n\(version)\n\(UpdateConfig.platformKey)\n\(sha256)\n1"
        let hex: (Data) -> String = { $0.map { String(format: "%02x", $0) }.joined() }
        let signature = hex(try key.signature(for: Data(payload.utf8)))
        let manifest = try JSONSerialization.data(withJSONObject: [
            "schema": 1,
            "version": version,
            "artifacts": [UpdateConfig.platformKey: [
                "url": "https://github.com/SupremacySakura/desk-mate/releases/download/v2.4.0/app.zip",
                "sha256": sha256, "size": 1, "signature": signature,
            ]],
        ])
        StubManifestURLProtocol.lock.lock()
        StubManifestURLProtocol.handler = { _ in (200, manifest) }
        StubManifestURLProtocol.lock.unlock()
        defer {
            StubManifestURLProtocol.lock.lock()
            StubManifestURLProtocol.handler = nil
            StubManifestURLProtocol.lock.unlock()
        }

        let manager = UpdateManager(
            defaults: defaults,
            urlSession: makeStubSession(),
            manifestURLStringOverride: "https://example.invalid/update-manifest.json",
            currentVersionOverride: "2.3.0",
            manifestPublicKeyHex: hex(key.publicKey.rawRepresentation)
        )
        let drain = {
            let deadline = Date().addingTimeInterval(5)
            while manager.snapshot().phase == .checking && Date() < deadline {
                RunLoop.main.run(until: Date().addingTimeInterval(0.01))
            }
            RunLoop.main.run(until: Date().addingTimeInterval(0.02))
            let state = manager.snapshot()
            check(state.phase == .available, "signed test manifest yields an update (\(state.statusText))")
        }
        let pref = UpdateManager.lastNotifiedVersionPref
        manager.checkForUpdates(manual: false)
        drain()
        check(defaults.string(forKey: pref) == nil, "missing notification handler leaves marker unset")

        var pending: ((Bool) -> Void)?
        var deliveries = 0
        manager.onNewVersionToNotify = { candidate, _, complete in
            check(candidate == version, "notification refers to available version")
            deliveries += 1
            pending = complete
        }
        manager.checkForUpdates(manual: true)
        drain()
        check(deliveries == 0, "manual check uses the in-app result")
        manager.checkForUpdates(manual: false)
        drain()
        check(deliveries == 1 && defaults.string(forKey: pref) == nil, "submission remains unrecorded until accepted")
        manager.checkForUpdates(manual: false)
        drain()
        check(deliveries == 1, "an in-flight submission is not duplicated")
        pending?(false)
        check(defaults.string(forKey: pref) == nil, "failed submission does not mark version notified")
        manager.skipAvailableVersion()
        manager.checkForUpdates(manual: false)
        drain()
        check(manager.snapshot().isUpdateSkipped && deliveries == 1, "background check keeps skipped update quiet")
        manager.checkForUpdates(manual: true)
        drain()
        check(manager.snapshot().hasActionableAvailableUpdate && deliveries == 1, "manual check can inspect a skipped update without notifying")
        manager.clearSkippedVersion()
        manager.checkForUpdates(manual: false)
        drain()
        check(deliveries == 2, "a later check retries the notification")
        pending?(true)
        check(defaults.string(forKey: pref) == version, "accepted submission persists version")
        manager.checkForUpdates(manual: false)
        drain()
        check(deliveries == 2, "accepted update only notifies once")

        let missingPackage = try JSONSerialization.data(withJSONObject: [
            "schema": 1, "version": "2.4.1", "artifacts": [:],
        ])
        StubManifestURLProtocol.lock.lock()
        StubManifestURLProtocol.handler = { _ in (200, missingPackage) }
        StubManifestURLProtocol.lock.unlock()
        manager.checkForUpdates(manual: false)
        check(waitForCondition { manager.snapshot().phase == .upToDate }, "missing package check completes")
        let unavailable = manager.snapshot()
        check(unavailable.availableVersion == "2.4.1" && !unavailable.hasActionableAvailableUpdate,
              "missing platform package is informational")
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

    static func testSwapAndRelaunchScriptGuardsLiveProcess() throws {
        let defaultScript = UpdateManager.buildSwapAndRelaunchScript(
            oldPID: 12345,
            targetPath: "/Applications/桌伴副屏.app",
            newAppPath: "/tmp/work/extracted/桌伴副屏.app",
            backupPath: "/Applications/.DeskMate.app.bak-12345",
            workDirPath: "/tmp/work"
        )
        check(defaultScript.contains("MAX_WAIT=\"150\""), "default swap wait is 150 iterations (15s)")
        check(defaultScript.contains("SLEEP_INTERVAL=\"0.1\""), "default swap sleep interval is 0.1s")
        check(defaultScript.contains("RELAUNCH_BIN=\"/usr/bin/open\""), "default relaunch binary is /usr/bin/open")
        check(defaultScript.contains("if kill -0 \"$OLD_PID\" 2>/dev/null; then"), "swap script checks live PID after wait loop")

        let fm = FileManager.default
        let root = fm.temporaryDirectory.appendingPathComponent("dm-swap-live-\(UUID().uuidString) space", isDirectory: true)
        try fm.createDirectory(at: root, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: root) }

        let workDir = root.appendingPathComponent("work", isDirectory: true)
        let targetApp = root.appendingPathComponent("Target.app", isDirectory: true)
        let newApp = workDir.appendingPathComponent("New.app", isDirectory: true)
        let backupApp = root.appendingPathComponent(".Target.app.bak", isDirectory: true)
        let relaunchLog = root.appendingPathComponent("relaunch.log")
        let stubOpen = root.appendingPathComponent("stub-open.sh")
        let swapScript = workDir.appendingPathComponent("swap-and-relaunch.sh")

        try fm.createDirectory(at: targetApp, withIntermediateDirectories: true)
        try fm.createDirectory(at: newApp, withIntermediateDirectories: true)
        try "old-version".write(to: targetApp.appendingPathComponent("marker.txt"), atomically: true, encoding: .utf8)
        try "new-version".write(to: newApp.appendingPathComponent("marker.txt"), atomically: true, encoding: .utf8)
        try "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"\(relaunchLog.path)\"\n".write(to: stubOpen, atomically: true, encoding: .utf8)
        try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: stubOpen.path)

        let sleeper = Process()
        sleeper.executableURL = URL(fileURLWithPath: "/bin/sleep")
        sleeper.arguments = ["30"]
        try sleeper.run()
        defer {
            if sleeper.isRunning {
                sleeper.terminate()
            }
            sleeper.waitUntilExit()
        }

        let scriptBody = UpdateManager.buildSwapAndRelaunchScript(
            oldPID: sleeper.processIdentifier,
            targetPath: targetApp.path,
            newAppPath: newApp.path,
            backupPath: backupApp.path,
            workDirPath: workDir.path,
            maxWaitIterations: 3,
            sleepIntervalSeconds: "0.05",
            relaunchExecutable: stubOpen.path
        )
        try scriptBody.write(to: swapScript, atomically: true, encoding: .utf8)
        try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: swapScript.path)

        let proc = Process()
        proc.executableURL = URL(fileURLWithPath: "/bin/sh")
        proc.arguments = [swapScript.path]
        let errPipe = Pipe()
        proc.standardError = errPipe
        try proc.run()
        proc.waitUntilExit()

        let stderrText = String(data: errPipe.fileHandleForReading.readDataToEndOfFile(), encoding: .utf8) ?? ""
        check(proc.terminationStatus != 0, "swap script exits non-zero when OLD_PID is still alive")
        check(stderrText.contains("still running") && stderrText.contains("\(sleeper.processIdentifier)"), "swap script logs abort reason and PID")
        let marker = try String(contentsOf: targetApp.appendingPathComponent("marker.txt"), encoding: .utf8)
        check(marker == "old-version", "target app remains untouched when OLD_PID is alive")
        check(fm.fileExists(atPath: newApp.path), "new app remains intact after abort")
        check(fm.fileExists(atPath: workDir.path), "workDir remains intact after abort")
        check(!fm.fileExists(atPath: backupApp.path), "backup path is not created after abort")
        check(!fm.fileExists(atPath: relaunchLog.path), "relaunch is not invoked after abort")
    }

    static func testSwapAndRelaunchScriptSwapsAfterExit() throws {
        let fm = FileManager.default
        let root = fm.temporaryDirectory.appendingPathComponent("dm-swap-exit-\(UUID().uuidString) space", isDirectory: true)
        try fm.createDirectory(at: root, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: root) }

        let workDir = root.appendingPathComponent("work", isDirectory: true)
        let targetApp = root.appendingPathComponent("Target.app", isDirectory: true)
        let newApp = workDir.appendingPathComponent("New.app", isDirectory: true)
        let backupApp = root.appendingPathComponent(".Target.app.bak", isDirectory: true)
        let relaunchLog = root.appendingPathComponent("relaunch.log")
        let stubOpen = root.appendingPathComponent("stub-open.sh")
        let swapScript = workDir.appendingPathComponent("swap-and-relaunch.sh")

        try fm.createDirectory(at: targetApp, withIntermediateDirectories: true)
        try fm.createDirectory(at: newApp, withIntermediateDirectories: true)
        try "old-version".write(to: targetApp.appendingPathComponent("marker.txt"), atomically: true, encoding: .utf8)
        try "new-version".write(to: newApp.appendingPathComponent("marker.txt"), atomically: true, encoding: .utf8)
        try "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"\(relaunchLog.path)\"\n".write(to: stubOpen, atomically: true, encoding: .utf8)
        try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: stubOpen.path)

        let shortLived = Process()
        shortLived.executableURL = URL(fileURLWithPath: "/usr/bin/true")
        try shortLived.run()
        shortLived.waitUntilExit()

        let scriptBody = UpdateManager.buildSwapAndRelaunchScript(
            oldPID: shortLived.processIdentifier,
            targetPath: targetApp.path,
            newAppPath: newApp.path,
            backupPath: backupApp.path,
            workDirPath: workDir.path,
            maxWaitIterations: 5,
            sleepIntervalSeconds: "0.05",
            relaunchExecutable: stubOpen.path
        )
        try scriptBody.write(to: swapScript, atomically: true, encoding: .utf8)
        try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: swapScript.path)

        let proc = Process()
        proc.executableURL = URL(fileURLWithPath: "/bin/sh")
        proc.arguments = [swapScript.path]
        try proc.run()
        proc.waitUntilExit()

        check(proc.terminationStatus == 0, "swap script succeeds once OLD_PID has exited")
        let marker = try String(contentsOf: targetApp.appendingPathComponent("marker.txt"), encoding: .utf8)
        check(marker == "new-version", "target app is replaced with new version after OLD_PID exits")
        check(!fm.fileExists(atPath: backupApp.path), "backup bundle is removed after successful swap")
        check(!fm.fileExists(atPath: workDir.path), "workDir is removed after successful swap")
        let relaunchArgs = try String(contentsOf: relaunchLog, encoding: .utf8)
        check(relaunchArgs == "-n\n\(targetApp.path)\n", "relaunch invoked with -n and target path")
    }
}
