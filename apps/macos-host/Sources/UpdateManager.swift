import AppKit
import CryptoKit
import Foundation

enum UpdateConfig {
    static let manifestURLString =
        "https://github.com/SupremacySakura/desk-mate/releases/latest/download/update-manifest.json"
    static let defaultReleasesURLString =
        "https://github.com/SupremacySakura/desk-mate/releases/latest"
    static let allowedReleasesURLPrefix =
        "https://github.com/SupremacySakura/desk-mate/releases/"
    static let allowedArtifactHosts: Set<String> = [
        "github.com",
        "objects.githubusercontent.com",
        "release-assets.githubusercontent.com",
    ]
    static let publicKeyHex =
        "4a4128a91fed00f0bb0f5f157e56f8fae6749b4575dff2d21bdc8546e0d98391"
    static let maxArtifactBytes: UInt64 = 256 * 1024 * 1024

    static var platformKey: String {
        #if arch(arm64)
        return "macos-arm64"
        #else
        return "macos-x86_64"
        #endif
    }
}

enum UpdatePhase: Equatable {
    case idle
    case checking
    case upToDate
    case available
    case downloading
    case verifying
    case installing
    case failed
}

struct UpdateStateSnapshot: Equatable {
    var currentVersion: String = "2.6.0"
    var phase: UpdatePhase = .idle
    var availableVersion: String? = nil
    var releaseNotes: String = ""
    var releaseURL: String = UpdateConfig.defaultReleasesURLString
    var progress: Double = 0.0
    var downloadedBytes: UInt64 = 0
    var totalBytes: UInt64 = 0
    var statusText: String = "点击检查更新以获取最新版本"
    var errorMessage: String? = nil
    var lastCheckedText: String = ""
    var autoCheckEnabled: Bool = true
    var mirrorPrefix: String = ""
    var skippedVersion: String? = nil
    var isUpdateSkipped: Bool = false
    var retryAttempt: Int = 0
    var nextRetryText: String = ""

    var hasVisibleUpdate: Bool {
        hasActionableAvailableUpdate ||
            phase == .downloading ||
            phase == .verifying ||
            phase == .installing
    }

    var hasActionableAvailableUpdate: Bool {
        phase == .available && !isUpdateSkipped && availableVersion?.isEmpty == false
    }
}

struct UpdateCheckScheduler: Equatable {
    static let startupDelaySeconds: TimeInterval = 4.0
    static let periodicIntervalSeconds: TimeInterval = 7200.0
    static let eventThrottleSeconds: TimeInterval = 1800.0
    static let retryBackoffSeconds: [TimeInterval] = [30.0, 120.0, 600.0]

    private(set) var lastAttemptAt: TimeInterval? = nil
    private(set) var lastSuccessAt: TimeInterval? = nil
    private(set) var consecutiveAutoFailures: Int = 0
    private(set) var nextRetryAt: TimeInterval? = nil

    mutating func markCheckStarted(at now: TimeInterval, manual: Bool) {
        lastAttemptAt = now
        if manual {
            consecutiveAutoFailures = 0
            nextRetryAt = nil
        }
    }

    mutating func markCheckSucceeded(at now: TimeInterval) {
        lastSuccessAt = now
        consecutiveAutoFailures = 0
        nextRetryAt = nil
    }

    @discardableResult
    mutating func markAutoCheckFailed(at now: TimeInterval) -> TimeInterval? {
        guard consecutiveAutoFailures < Self.retryBackoffSeconds.count else {
            nextRetryAt = nil
            return nil
        }
        let delay = Self.retryBackoffSeconds[consecutiveAutoFailures]
        consecutiveAutoFailures += 1
        nextRetryAt = now + delay
        return delay
    }

    mutating func clearRetry() {
        consecutiveAutoFailures = 0
        nextRetryAt = nil
    }

    func shouldRunEventTriggeredCheck(now: TimeInterval, autoCheckEnabled: Bool) -> Bool {
        guard autoCheckEnabled else { return false }
        guard let last = lastAttemptAt ?? lastSuccessAt else { return true }
        return (now - last) >= Self.eventThrottleSeconds
    }

    func shouldRunPeriodicCheck(now: TimeInterval, autoCheckEnabled: Bool) -> Bool {
        guard autoCheckEnabled else { return false }
        guard let last = lastAttemptAt ?? lastSuccessAt else { return true }
        return (now - last) >= Self.periodicIntervalSeconds
    }

    func nextPeriodicCheckDelay(now: TimeInterval) -> TimeInterval {
        guard let last = lastAttemptAt ?? lastSuccessAt else {
            return Self.periodicIntervalSeconds
        }
        let elapsed = max(0, now - last)
        return max(0, Self.periodicIntervalSeconds - elapsed)
    }

    func isRetryDue(now: TimeInterval, autoCheckEnabled: Bool) -> Bool {
        guard autoCheckEnabled, let retryAt = nextRetryAt else { return false }
        return now >= retryAt
    }
}

enum UpdateVersionPolicy {
    static func shouldClearSkippedVersion(
        candidateVersion: String,
        skippedVersion: String?
    ) -> Bool {
        guard let skipped = skippedVersion?.trimmingCharacters(in: .whitespacesAndNewlines),
              !skipped.isEmpty else {
            return false
        }
        if let cand = ParsedSemVer(candidateVersion), let skip = ParsedSemVer(skipped) {
            return cand > skip
        }
        return false
    }

    static func shouldSurfaceUpdate(
        candidateVersion: String,
        skippedVersion: String?,
        manual: Bool
    ) -> Bool {
        if manual { return true }
        guard let skipped = skippedVersion?.trimmingCharacters(in: .whitespacesAndNewlines),
              !skipped.isEmpty else {
            return true
        }
        if let cand = ParsedSemVer(candidateVersion), let skip = ParsedSemVer(skipped) {
            return cand > skip
        }
        return candidateVersion.trimmingCharacters(in: .whitespacesAndNewlines) != skipped
    }

    static func shouldSendOneShotNotification(
        version: String,
        lastNotifiedVersion: String?
    ) -> Bool {
        let trimmed = version.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return false }
        return lastNotifiedVersion?.trimmingCharacters(in: .whitespacesAndNewlines) != trimmed
    }

    static func formatRetryDelay(_ seconds: TimeInterval) -> String {
        let rounded = Int(seconds.rounded())
        if rounded >= 60 && rounded % 60 == 0 {
            return "\(rounded / 60) 分钟后重试"
        }
        return "\(max(1, rounded)) 秒后重试"
    }
}

struct ParsedSemVer: Comparable {
    let major: Int
    let minor: Int
    let patch: Int
    let prerelease: String

    init?(_ raw: String) {
        var text = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        if text.hasPrefix("v") || text.hasPrefix("V") {
            text.removeFirst()
        }
        if let plusIdx = text.firstIndex(of: "+") {
            text = String(text[..<plusIdx])
        }
        var pre = ""
        var core = text
        if let dashIdx = text.firstIndex(of: "-") {
            core = String(text[..<dashIdx])
            pre = String(text[text.index(after: dashIdx)...])
            if pre.isEmpty { return nil }
        }
        let parts = core.split(separator: ".", omittingEmptySubsequences: false)
        guard parts.count == 3 else { return nil }
        for part in parts {
            if part.isEmpty || (part.count > 1 && part.first == "0") {
                return nil
            }
        }
        guard let maj = Int(parts[0]), let min = Int(parts[1]), let pat = Int(parts[2]),
              maj >= 0, min >= 0, pat >= 0 else {
            return nil
        }
        self.major = maj
        self.minor = min
        self.patch = pat
        self.prerelease = pre
    }

    private static func isAsciiDigits(_ text: Substring) -> Bool {
        guard !text.isEmpty else { return false }
        return text.utf8.allSatisfy { $0 >= 48 && $0 <= 57 }
    }

    private static func compareNumericIdentifiers(_ lhs: Substring, _ rhs: Substring) -> ComparisonResult {
        // Strip leading zeros so arbitrarily long numeric identifiers compare without overflow.
        let lTrim = lhs.drop(while: { $0 == "0" })
        let rTrim = rhs.drop(while: { $0 == "0" })
        if lTrim.count != rTrim.count {
            return lTrim.count < rTrim.count ? .orderedAscending : .orderedDescending
        }
        for (lb, rb) in zip(lTrim.utf8, rTrim.utf8) {
            if lb != rb {
                return lb < rb ? .orderedAscending : .orderedDescending
            }
        }
        return .orderedSame
    }

    private static func compareAsciiLexical(_ lhs: Substring, _ rhs: Substring) -> ComparisonResult {
        for (lb, rb) in zip(lhs.utf8, rhs.utf8) {
            if lb != rb {
                return lb < rb ? .orderedAscending : .orderedDescending
            }
        }
        if lhs.utf8.count != rhs.utf8.count {
            return lhs.utf8.count < rhs.utf8.count ? .orderedAscending : .orderedDescending
        }
        return .orderedSame
    }

    static func comparePrerelease(_ lhs: String, _ rhs: String) -> ComparisonResult {
        let lParts = lhs.split(separator: ".", omittingEmptySubsequences: false)
        let rParts = rhs.split(separator: ".", omittingEmptySubsequences: false)
        let shared = min(lParts.count, rParts.count)
        for idx in 0..<shared {
            let lId = lParts[idx]
            let rId = rParts[idx]
            let lNum = isAsciiDigits(lId)
            let rNum = isAsciiDigits(rId)
            let cmp: ComparisonResult
            if lNum && rNum {
                cmp = compareNumericIdentifiers(lId, rId)
            } else if lNum != rNum {
                // SemVer 2.0.0: numeric identifiers have lower precedence than non-numeric.
                return lNum ? .orderedAscending : .orderedDescending
            } else {
                cmp = compareAsciiLexical(lId, rId)
            }
            if cmp != .orderedSame {
                return cmp
            }
        }
        if lParts.count != rParts.count {
            return lParts.count < rParts.count ? .orderedAscending : .orderedDescending
        }
        return .orderedSame
    }

    static func < (lhs: ParsedSemVer, rhs: ParsedSemVer) -> Bool {
        if lhs.major != rhs.major { return lhs.major < rhs.major }
        if lhs.minor != rhs.minor { return lhs.minor < rhs.minor }
        if lhs.patch != rhs.patch { return lhs.patch < rhs.patch }
        if lhs.prerelease.isEmpty && rhs.prerelease.isEmpty { return false }
        if lhs.prerelease.isEmpty { return false }
        if rhs.prerelease.isEmpty { return true }
        return comparePrerelease(lhs.prerelease, rhs.prerelease) == .orderedAscending
    }
}

private struct DecodedManifest: Decodable {
    struct Artifact: Decodable {
        let url: String
        let sha256: String
        let size: UInt64
        let signature: String
    }

    let schema: Int
    let version: String
    let tag: String?
    let published_at: String?
    let release_url: String?
    let notes: String?
    let artifacts: [String: Artifact]
}

private final class RedirectGuardDelegate: NSObject, URLSessionTaskDelegate {
    private let configuredMirrorPrefix: String?

    init(configuredMirrorPrefix: String?) {
        self.configuredMirrorPrefix = configuredMirrorPrefix
    }

    func urlSession(
        _ session: URLSession,
        task: URLSessionTask,
        willPerformHTTPRedirection response: HTTPURLResponse,
        newRequest request: URLRequest,
        completionHandler: @escaping (URLRequest?) -> Void
    ) {
        guard let nextURL = request.url,
              UpdateManager.isAllowedRedirectURL(nextURL, configuredMirrorPrefix: configuredMirrorPrefix) else {
            NSLog("DeskMate: blocked disallowed update redirect to %@", request.url?.absoluteString ?? "<nil>")
            completionHandler(nil)
            return
        }
        completionHandler(request)
    }
}

final class UpdateManager: NSObject, URLSessionDownloadDelegate {
    static let autoCheckPref = "autoCheckUpdates"
    static let mirrorPrefixPref = "updateMirrorPrefix"
    static let skippedVersionPref = "updateSkippedVersion"
    static let lastNotifiedVersionPref = "updateLastNotifiedVersion"

    var onChange: ((UpdateStateSnapshot) -> Void)?
    var onNewVersionToNotify: ((String, String, @escaping (Bool) -> Void) -> Void)?

    private let defaults: UserDefaults
    private let injectedURLSession: URLSession?
    private let manifestURLStringOverride: String?
    private let manifestPublicKeyHex: String
    private let nowProvider: () -> TimeInterval
    private let delayedScheduler: (TimeInterval, DispatchWorkItem) -> Void
    private let lock = NSLock()
    private var state = UpdateStateSnapshot()
    private var scheduler = UpdateCheckScheduler()
    private var latestArtifact: DecodedManifest.Artifact?
    private var downloadSession: URLSession?
    private var activeTask: URLSessionDownloadTask?
    private var downloadContinuation: CheckedContinuation<URL, Error>?
    private var expectedDownloadLimit: UInt64 = UpdateConfig.maxArtifactBytes
    private var downloadCancelledForSize = false
    private var lastProgressPublish = Date.distantPast
    private var startupWorkItem: DispatchWorkItem?
    private var periodicWorkItem: DispatchWorkItem?
    private var backgroundSchedulingActive = false
    private var retryWorkItem: DispatchWorkItem?
    private var lastNotifiedVersion: String?
    private var pendingNotificationVersion: String?

    init(
        defaults: UserDefaults = .standard,
        urlSession: URLSession? = nil,
        manifestURLStringOverride: String? = nil,
        currentVersionOverride: String? = nil,
        manifestPublicKeyHex: String = UpdateConfig.publicKeyHex,
        nowProvider: @escaping () -> TimeInterval = { Date().timeIntervalSinceReferenceDate },
        delayedScheduler: @escaping (TimeInterval, DispatchWorkItem) -> Void = { delay, work in
            DispatchQueue.main.asyncAfter(deadline: .now() + delay, execute: work)
        }
    ) {
        self.defaults = defaults
        self.injectedURLSession = urlSession
        self.manifestURLStringOverride = manifestURLStringOverride
        self.manifestPublicKeyHex = manifestPublicKeyHex
        self.nowProvider = nowProvider
        self.delayedScheduler = delayedScheduler
        super.init()
        let ver = currentVersionOverride
            ?? (Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String)
            ?? "2.6.0"
        state.currentVersion = ver
        if defaults.object(forKey: Self.autoCheckPref) != nil {
            state.autoCheckEnabled = defaults.bool(forKey: Self.autoCheckPref)
        } else {
            state.autoCheckEnabled = true
        }
        let savedMirror = defaults.string(forKey: Self.mirrorPrefixPref) ?? ""
        state.mirrorPrefix = Self.isValidMirrorPrefix(savedMirror) ? savedMirror.trimmingCharacters(in: .whitespacesAndNewlines) : ""
        let savedSkipped = defaults.string(forKey: Self.skippedVersionPref)?.trimmingCharacters(in: .whitespacesAndNewlines)
        state.skippedVersion = (savedSkipped?.isEmpty == false) ? savedSkipped : nil
        let savedNotified = defaults.string(forKey: Self.lastNotifiedVersionPref)?.trimmingCharacters(in: .whitespacesAndNewlines)
        self.lastNotifiedVersion = (savedNotified?.isEmpty == false) ? savedNotified : nil
    }

    deinit {
        stopBackgroundScheduling()
    }

    func snapshot() -> UpdateStateSnapshot {
        lock.lock()
        defer { lock.unlock() }
        return state
    }

    var autoCheckEnabled: Bool {
        lock.lock()
        defer { lock.unlock() }
        return state.autoCheckEnabled
    }

    func setAutoCheckEnabled(_ enabled: Bool) {
        defaults.set(enabled, forKey: Self.autoCheckPref)
        if !enabled {
            cancelPendingRetry()
            lock.lock()
            scheduler.clearRetry()
            lock.unlock()
        }
        mutateState {
            $0.autoCheckEnabled = enabled
            if !enabled {
                $0.retryAttempt = 0
                $0.nextRetryText = ""
            }
        }
    }

    func setMirrorPrefix(_ raw: String) {
        let trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        let sanitized = (trimmed.isEmpty || Self.isValidMirrorPrefix(trimmed)) ? trimmed : ""
        defaults.set(sanitized, forKey: Self.mirrorPrefixPref)
        mutateState { $0.mirrorPrefix = sanitized }
    }

    func skipAvailableVersion() {
        var skipped: String?
        mutateState {
            guard $0.phase == .available,
                  let version = $0.availableVersion,
                  !version.isEmpty else {
                return
            }
            skipped = version
            $0.skippedVersion = version
            $0.isUpdateSkipped = true
            $0.statusText = "已跳过版本 v\(version)"
        }
        if let skipped {
            defaults.set(skipped, forKey: Self.skippedVersionPref)
        }
    }

    func clearSkippedVersion() {
        defaults.removeObject(forKey: Self.skippedVersionPref)
        mutateState {
            $0.skippedVersion = nil
            if $0.isUpdateSkipped {
                $0.isUpdateSkipped = false
                if $0.phase == .available, let version = $0.availableVersion {
                    $0.statusText = "发现新版本 v\(version)"
                }
            }
        }
    }

    func startBackgroundScheduling() {
        stopBackgroundScheduling()
        let now = nowProvider()
        let startup = DispatchWorkItem { [weak self] in
            guard let self, self.autoCheckEnabled else { return }
            self.checkForUpdates(manual: false)
        }
        lock.lock()
        backgroundSchedulingActive = true
        startupWorkItem = startup
        let initialPeriodicDelay = scheduler.nextPeriodicCheckDelay(now: now)
        lock.unlock()

        delayedScheduler(UpdateCheckScheduler.startupDelaySeconds, startup)
        schedulePeriodicCheck(after: max(UpdateCheckScheduler.startupDelaySeconds + 1.0, initialPeriodicDelay))
    }

    private func schedulePeriodicCheck(after delay: TimeInterval) {
        let work = DispatchWorkItem { [weak self] in
            guard let self else { return }
            let now = self.nowProvider()
            self.lock.lock()
            let active = self.backgroundSchedulingActive
            let enabled = self.state.autoCheckEnabled
            if active {
                self.periodicWorkItem = nil
            }
            let due = self.scheduler.shouldRunPeriodicCheck(now: now, autoCheckEnabled: enabled)
            let remaining = self.scheduler.nextPeriodicCheckDelay(now: now)
            self.lock.unlock()

            guard active else { return }
            if due {
                self.checkForUpdates(manual: false)
            } else if enabled {
                self.schedulePeriodicCheck(after: max(0.05, remaining))
            } else {
                self.schedulePeriodicCheck(after: UpdateCheckScheduler.periodicIntervalSeconds)
            }
        }
        lock.lock()
        guard backgroundSchedulingActive else {
            lock.unlock()
            return
        }
        let previous = periodicWorkItem
        periodicWorkItem = work
        lock.unlock()
        previous?.cancel()
        delayedScheduler(delay, work)
    }

    private func reschedulePeriodicCheckFromScheduler(at now: TimeInterval) {
        lock.lock()
        let active = backgroundSchedulingActive
        let nextDelay = scheduler.nextPeriodicCheckDelay(now: now)
        lock.unlock()
        guard active else { return }
        schedulePeriodicCheck(after: max(0.05, nextDelay))
    }

    func stopBackgroundScheduling() {
        lock.lock()
        backgroundSchedulingActive = false
        let startup = startupWorkItem
        startupWorkItem = nil
        let periodic = periodicWorkItem
        periodicWorkItem = nil
        let retry = retryWorkItem
        retryWorkItem = nil
        lock.unlock()

        startup?.cancel()
        periodic?.cancel()
        retry?.cancel()
    }

    func checkForUpdatesIfThrottled(reason: String, now: TimeInterval? = nil) {
        let effectiveNow = now ?? nowProvider()
        lock.lock()
        let enabled = state.autoCheckEnabled
        let shouldRun = scheduler.shouldRunEventTriggeredCheck(now: effectiveNow, autoCheckEnabled: enabled)
        lock.unlock()
        guard shouldRun else { return }
        NSLog("DeskMate: running throttled auto update check (%@)", reason)
        checkForUpdates(manual: false)
    }

    private func cancelPendingRetry() {
        lock.lock()
        let retry = retryWorkItem
        retryWorkItem = nil
        lock.unlock()
        retry?.cancel()
    }

    private func scheduleRetry(after delay: TimeInterval) {
        let work = DispatchWorkItem { [weak self] in
            guard let self, self.autoCheckEnabled else { return }
            self.clearRetryWorkItemReference()
            self.checkForUpdates(manual: false)
        }
        lock.lock()
        let previous = retryWorkItem
        retryWorkItem = work
        lock.unlock()
        previous?.cancel()
        delayedScheduler(delay, work)
    }

    private func clearRetryWorkItemReference() {
        lock.lock()
        retryWorkItem = nil
        lock.unlock()
    }

    private func recordCheckSucceeded(at timestamp: TimeInterval) {
        lock.lock()
        scheduler.markCheckSucceeded(at: timestamp)
        lock.unlock()
    }

    private func evaluateVersionPresentation(
        version: String,
        manual: Bool
    ) -> (effectiveSkipped: String?, shouldClearSkipped: Bool, shouldSurface: Bool) {
        lock.lock()
        defer { lock.unlock() }
        var effectiveSkipped = state.skippedVersion
        let shouldClearSkipped = UpdateVersionPolicy.shouldClearSkippedVersion(
            candidateVersion: version,
            skippedVersion: effectiveSkipped
        )
        if shouldClearSkipped {
            effectiveSkipped = nil
        }
        let shouldSurface = UpdateVersionPolicy.shouldSurfaceUpdate(
            candidateVersion: version,
            skippedVersion: effectiveSkipped,
            manual: manual
        )
        return (effectiveSkipped, shouldClearSkipped, shouldSurface)
    }

    private func notifyAboutAvailableUpdate(version: String, notes: String) {
        // Read the handler on the main queue, where the embedded backend owns it.
        guard let post = onNewVersionToNotify else { return }
        lock.lock()
        guard state.hasActionableAvailableUpdate, state.availableVersion == version,
              pendingNotificationVersion == nil,
              UpdateVersionPolicy.shouldSendOneShotNotification(
                  version: version, lastNotifiedVersion: lastNotifiedVersion
              ) else {
            lock.unlock()
            return
        }
        pendingNotificationVersion = version
        lock.unlock()

        post(version, notes) { [weak self] accepted in
            guard let self else { return }
            self.lock.lock()
            defer { self.lock.unlock() }
            self.pendingNotificationVersion = nil
            if accepted {
                self.lastNotifiedVersion = version
                self.defaults.set(version, forKey: Self.lastNotifiedVersionPref)
            }
        }
    }

    private func recordAutoCheckFailed(at timestamp: TimeInterval) -> (delay: TimeInterval?, attempt: Int) {
        lock.lock()
        defer { lock.unlock() }
        let retryDelay = scheduler.markAutoCheckFailed(at: timestamp)
        return (retryDelay, scheduler.consecutiveAutoFailures)
    }

    private func setLatestArtifact(_ artifact: DecodedManifest.Artifact?) {
        lock.lock()
        latestArtifact = artifact
        lock.unlock()
    }

    private func beginDownloadSession(_ session: URLSession) {
        lock.lock()
        downloadSession = session
        lock.unlock()
    }

    private func startTask(
        _ session: URLSession,
        url: URL,
        userAgent: String,
        maxBytes: UInt64,
        continuation: CheckedContinuation<URL, Error>
    ) {
        lock.lock()
        downloadContinuation = continuation
        expectedDownloadLimit = maxBytes
        downloadCancelledForSize = false
        var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 30)
        request.setValue(userAgent, forHTTPHeaderField: "User-Agent")
        let task = session.downloadTask(with: request)
        activeTask = task
        lock.unlock()
        task.resume()
    }

    private func currentVersionString() -> String {
        lock.lock()
        defer { lock.unlock() }
        return state.currentVersion
    }

    private func currentMirrorPrefix() -> String {
        lock.lock()
        defer { lock.unlock() }
        return state.mirrorPrefix
    }

    func openReleasesPage() {
        let target = snapshot().releaseURL
        guard let url = URL(string: target) else { return }
        NSWorkspace.shared.open(url)
    }

    func checkForUpdates(manual: Bool) {
        let snap = snapshot()
        if !manual && !snap.autoCheckEnabled {
            return
        }
        if snap.phase == .checking || snap.phase == .downloading ||
           snap.phase == .verifying || snap.phase == .installing {
            return
        }

        let startedAt = nowProvider()
        lock.lock()
        scheduler.markCheckStarted(at: startedAt, manual: manual)
        lock.unlock()
        reschedulePeriodicCheckFromScheduler(at: startedAt)
        if manual {
            cancelPendingRetry()
        }

        mutateState {
            $0.phase = .checking
            $0.errorMessage = nil
            $0.retryAttempt = manual ? 0 : $0.retryAttempt
            $0.nextRetryText = manual ? "" : $0.nextRetryText
            $0.statusText = "正在从 GitHub 检查最新版本..."
        }

        let baseManifestURL = manifestURLStringOverride ?? UpdateConfig.manifestURLString
        let manifestURLString = Self.applyMirrorPrefix(
            baseManifestURL,
            mirrorPrefix: snap.mirrorPrefix
        )
        guard let url = URL(string: manifestURLString) else {
            mutateState {
                $0.phase = .failed
                $0.statusText = "更新地址无效"
                $0.errorMessage = "加速前缀或更新地址格式无效"
            }
            return
        }

        Task.detached(priority: .utility) { [weak self] in
            guard let self else { return }
            do {
                var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 20)
                request.setValue("no-cache", forHTTPHeaderField: "Cache-Control")
                request.setValue("DeskMate-macOS-Host/\(snap.currentVersion)", forHTTPHeaderField: "User-Agent")
                let session: URLSession
                let ownsSession: Bool
                if let injected = self.injectedURLSession {
                    session = injected
                    ownsSession = false
                } else {
                    let config = URLSessionConfiguration.ephemeral
                    config.timeoutIntervalForRequest = 20
                    config.timeoutIntervalForResource = 60
                    let delegate = RedirectGuardDelegate(configuredMirrorPrefix: snap.mirrorPrefix)
                    session = URLSession(configuration: config, delegate: delegate, delegateQueue: nil)
                    ownsSession = true
                }
                defer {
                    if ownsSession {
                        session.finishTasksAndInvalidate()
                    }
                }
                let (data, response) = try await session.data(for: request)
                guard let http = response as? HTTPURLResponse, (200...299).contains(http.statusCode) else {
                    let code = (response as? HTTPURLResponse)?.statusCode ?? -1
                    throw NSError(domain: "DeskMateUpdate", code: code, userInfo: [
                        NSLocalizedDescriptionKey: "GitHub 返回状态码 HTTP \(code)"
                    ])
                }

                let decoded = try JSONDecoder().decode(DecodedManifest.self, from: data)
                guard decoded.schema == 1 else {
                    throw NSError(domain: "DeskMateUpdate", code: 2, userInfo: [
                        NSLocalizedDescriptionKey: "不支持的更新清单版本 schema=\(decoded.schema)"
                    ])
                }
                guard let candidateSemVer = ParsedSemVer(decoded.version),
                      let currentSemVer = ParsedSemVer(snap.currentVersion) else {
                    throw NSError(domain: "DeskMateUpdate", code: 3, userInfo: [
                        NSLocalizedDescriptionKey: "清单版本号格式无效: \(decoded.version)"
                    ])
                }

                let checkedAt = Self.formatCurrentTime()
                guard candidateSemVer > currentSemVer else {
                    let succeededAt = self.nowProvider()
                    self.recordCheckSucceeded(at: succeededAt)
                    self.reschedulePeriodicCheckFromScheduler(at: succeededAt)
                    self.cancelPendingRetry()
                    self.setLatestArtifact(nil)
                    self.mutateState {
                        $0.phase = .upToDate
                        $0.availableVersion = nil
                        $0.releaseNotes = ""
                        $0.isUpdateSkipped = false
                        $0.retryAttempt = 0
                        $0.nextRetryText = ""
                        $0.lastCheckedText = checkedAt
                        $0.statusText = "已是最新版本 (v\($0.currentVersion))"
                        $0.errorMessage = nil
                    }
                    return
                }

                guard let artifact = decoded.artifacts[UpdateConfig.platformKey] else {
                    let succeededAt = self.nowProvider()
                    self.recordCheckSucceeded(at: succeededAt)
                    self.reschedulePeriodicCheckFromScheduler(at: succeededAt)
                    self.cancelPendingRetry()
                    self.setLatestArtifact(nil)
                    self.mutateState {
                        $0.phase = .upToDate
                        $0.availableVersion = decoded.version
                        $0.isUpdateSkipped = false
                        $0.retryAttempt = 0
                        $0.nextRetryText = ""
                        $0.lastCheckedText = checkedAt
                        $0.statusText = "发现 v\(decoded.version)，但暂未包含 \(UpdateConfig.platformKey) 更新包"
                        $0.errorMessage = nil
                    }
                    return
                }

                guard Self.isAllowedArtifactURL(artifact.url),
                      artifact.size > 0,
                      artifact.size <= UpdateConfig.maxArtifactBytes,
                      Self.verifyEd25519Signature(
                          version: decoded.version,
                          platform: UpdateConfig.platformKey,
                          sha256: artifact.sha256,
                          size: artifact.size,
                          signature: artifact.signature,
                          publicKeyHex: self.manifestPublicKeyHex
                      ) else {
                    throw NSError(domain: "DeskMateUpdate", code: 4, userInfo: [
                        NSLocalizedDescriptionKey: "更新清单签名或下载地址校验失败，已拒绝安装来源不明的更新"
                    ])
                }

                let succeededAt = self.nowProvider()
                self.recordCheckSucceeded(at: succeededAt)
                self.reschedulePeriodicCheckFromScheduler(at: succeededAt)
                self.cancelPendingRetry()

                let relURL = Self.sanitizeReleaseURL(decoded.release_url)
                self.setLatestArtifact(artifact)

                let notesText = decoded.notes ?? ""
                let decision = self.evaluateVersionPresentation(version: decoded.version, manual: manual)
                let effectiveSkipped = decision.effectiveSkipped
                let shouldClearSkipped = decision.shouldClearSkipped
                let shouldSurface = decision.shouldSurface

                if shouldClearSkipped {
                    self.defaults.removeObject(forKey: Self.skippedVersionPref)
                }

                self.mutateState {
                    $0.phase = .available
                    $0.availableVersion = decoded.version
                    $0.releaseNotes = notesText
                    $0.releaseURL = relURL
                    $0.totalBytes = artifact.size
                    $0.downloadedBytes = 0
                    $0.progress = 0.0
                    $0.lastCheckedText = checkedAt
                    $0.skippedVersion = effectiveSkipped
                    $0.isUpdateSkipped = !shouldSurface
                    $0.retryAttempt = 0
                    $0.nextRetryText = ""
                    $0.statusText = shouldSurface
                        ? "发现新版本 v\(decoded.version)"
                        : "已跳过版本 v\(decoded.version)"
                    $0.errorMessage = nil
                }

                if !manual && shouldSurface {
                    DispatchQueue.main.async { [weak self] in
                        self?.notifyAboutAvailableUpdate(version: decoded.version, notes: notesText)
                    }
                }
            } catch {
                if !manual {
                    let failedAt = self.nowProvider()
                    let outcome = self.recordAutoCheckFailed(at: failedAt)
                    let retryDelay = outcome.delay
                    let attempt = outcome.attempt

                    if let retryDelay {
                        let retryText = UpdateVersionPolicy.formatRetryDelay(retryDelay)
                        self.scheduleRetry(after: retryDelay)
                        self.mutateState {
                            if $0.phase == .checking {
                                $0.phase = .idle
                                $0.retryAttempt = attempt
                                $0.nextRetryText = retryText
                                $0.statusText = "自动检查失败，\(retryText)"
                                $0.errorMessage = nil
                            }
                        }
                    } else {
                        self.mutateState {
                            if $0.phase == .checking {
                                $0.phase = .idle
                                $0.retryAttempt = 0
                                $0.nextRetryText = ""
                                $0.statusText = "自动检查失败，将在下次周期自动重试"
                                $0.errorMessage = nil
                            }
                        }
                    }
                } else {
                    self.mutateState {
                        $0.phase = .failed
                        $0.retryAttempt = 0
                        $0.nextRetryText = ""
                        $0.statusText = "检查更新失败"
                        $0.errorMessage = error.localizedDescription
                    }
                }
            }
        }
    }

    func downloadAndInstall() {
        lock.lock()
        let snap = state
        let artifact = latestArtifact
        lock.unlock()

        guard snap.hasActionableAvailableUpdate,
              let targetVersion = snap.availableVersion,
              let artifact else {
            return
        }

        let currentAppURL = Bundle.main.bundleURL
        guard currentAppURL.pathExtension == "app" else {
            mutateState {
                $0.phase = .failed
                $0.statusText = "当前运行环境不支持原地自更新"
                $0.errorMessage = "未检测到 .app 包路径，请从 Releases 手动下载更新。"
            }
            return
        }
        let parentDir = currentAppURL.deletingLastPathComponent()
        if !FileManager.default.isWritableFile(atPath: parentDir.path) {
            mutateState {
                $0.phase = .failed
                $0.statusText = "安装目录无写入权限"
                $0.errorMessage = "当前所在目录 (\(parentDir.path)) 不可写，请将 桌伴副屏.app 移至 /Applications 或手动下载。"
            }
            return
        }

        let downloadURLString = Self.applyMirrorPrefix(artifact.url, mirrorPrefix: snap.mirrorPrefix)
        guard let downloadURL = URL(string: downloadURLString) else {
            mutateState {
                $0.phase = .failed
                $0.statusText = "下载地址无效"
                $0.errorMessage = "无法解析下载地址: \(downloadURLString)"
            }
            return
        }

        mutateState {
            $0.phase = .downloading
            $0.progress = 0.0
            $0.downloadedBytes = 0
            $0.totalBytes = artifact.size
            $0.statusText = "正在下载 v\(targetVersion)..."
            $0.errorMessage = nil
        }

        Task.detached(priority: .userInitiated) { [weak self] in
            guard let self else { return }
            let workDir = FileManager.default.temporaryDirectory
                .appendingPathComponent("DeskMateUpdate-\(UUID().uuidString)", isDirectory: true)
            do {
                try FileManager.default.createDirectory(at: workDir, withIntermediateDirectories: true)
                let tempZip = try await self.downloadFile(
                    from: downloadURL,
                    maxBytes: min(artifact.size, UpdateConfig.maxArtifactBytes)
                )
                let localZip = workDir.appendingPathComponent("update.zip")
                if FileManager.default.fileExists(atPath: localZip.path) {
                    try FileManager.default.removeItem(at: localZip)
                }
                try FileManager.default.moveItem(at: tempZip, to: localZip)

                self.mutateState {
                    $0.phase = .verifying
                    $0.progress = 1.0
                    $0.statusText = "正在校验 SHA-256 与 Ed25519 签名..."
                }

                let (actualSha, actualSize) = try Self.sha256AndSize(of: localZip)
                guard actualSize == artifact.size,
                      actualSha == artifact.sha256.lowercased(),
                      Self.verifyEd25519Signature(
                          version: targetVersion,
                          platform: UpdateConfig.platformKey,
                          sha256: artifact.sha256,
                          size: artifact.size,
                          signature: artifact.signature
                      ) else {
                    throw NSError(domain: "DeskMateUpdate", code: 5, userInfo: [
                        NSLocalizedDescriptionKey: "下载文件哈希或 Ed25519 签名校验不通过，已中止安装"
                    ])
                }

                self.mutateState {
                    $0.phase = .installing
                    $0.statusText = "正在解压并替换应用..."
                }

                let extractDir = workDir.appendingPathComponent("extracted", isDirectory: true)
                try FileManager.default.createDirectory(at: extractDir, withIntermediateDirectories: true)
                try Self.runProcess("/usr/bin/ditto", ["-xk", localZip.path, extractDir.path])

                let extractedApp = try Self.findAppBundle(in: extractDir)
                try Self.runProcess("/usr/bin/codesign", ["--verify", "--deep", "--strict", extractedApp.path])

                let swapScript = workDir.appendingPathComponent("swap-and-relaunch.sh")
                let pid = ProcessInfo.processInfo.processIdentifier
                let backupAppPath = parentDir.appendingPathComponent(".DeskMate.app.bak-\(pid)").path
                let scriptBody = Self.buildSwapAndRelaunchScript(
                    oldPID: pid,
                    targetPath: currentAppURL.path,
                    newAppPath: extractedApp.path,
                    backupPath: backupAppPath,
                    workDirPath: workDir.path
                )
                try scriptBody.write(to: swapScript, atomically: true, encoding: .utf8)
                try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: swapScript.path)

                let runner = Process()
                runner.executableURL = URL(fileURLWithPath: "/bin/sh")
                runner.arguments = [swapScript.path]
                try runner.run()

                await MainActor.run {
                    // The application delegate performs the same cleanup as a
                    // regular quit, after all throwing preparation has finished.
                    NSApp.terminate(nil)
                }
            } catch {
                try? FileManager.default.removeItem(at: workDir)
                self.mutateState {
                    $0.phase = .failed
                    $0.statusText = "安装更新失败"
                    $0.errorMessage = error.localizedDescription
                }
            }
        }
    }

    private func downloadFile(from url: URL, maxBytes: UInt64) async throws -> URL {
        let config = URLSessionConfiguration.ephemeral
        config.timeoutIntervalForRequest = 30
        config.timeoutIntervalForResource = 600
        let session = URLSession(configuration: config, delegate: self, delegateQueue: nil)
        beginDownloadSession(session)
        let ua = "DeskMate-macOS-Host/\(currentVersionString())"

        return try await withCheckedThrowingContinuation { continuation in
            startTask(session, url: url, userAgent: ua, maxBytes: maxBytes, continuation: continuation)
        }
    }

    func urlSession(_ session: URLSession, downloadTask: URLSessionDownloadTask,
                    didWriteData bytesWritten: Int64, totalBytesWritten: Int64,
                    totalBytesExpectedToWrite: Int64) {
        let now = Date()
        var exceededLimit = false
        var shouldEmit = false
        lock.lock()
        let limit = expectedDownloadLimit
        if (totalBytesExpectedToWrite > 0 && UInt64(totalBytesExpectedToWrite) > limit) ||
           (totalBytesWritten > 0 && UInt64(totalBytesWritten) > limit) {
            exceededLimit = !downloadCancelledForSize
            downloadCancelledForSize = true
        } else {
            shouldEmit = now.timeIntervalSince(lastProgressPublish) >= 0.1
            if shouldEmit {
                lastProgressPublish = now
                state.downloadedBytes = UInt64(max(0, totalBytesWritten))
                if totalBytesExpectedToWrite > 0 {
                    state.totalBytes = UInt64(totalBytesExpectedToWrite)
                }
                if state.totalBytes > 0 {
                    state.progress = min(1.0, Double(state.downloadedBytes) / Double(state.totalBytes))
                }
                let pct = Int((state.progress * 100.0).rounded())
                state.statusText = "正在下载更新 (\(pct)%)..."
            }
        }
        let snapshotCopy = state
        lock.unlock()

        if exceededLimit {
            downloadTask.cancel()
            let err = NSError(domain: "DeskMateUpdate", code: 7, userInfo: [
                NSLocalizedDescriptionKey: "下载文件大小超出清单声明或安全上限，已中止下载"
            ])
            finishDownload(.failure(err), session: session)
            return
        }

        if shouldEmit {
            notify(snapshotCopy)
        }
    }

    func urlSession(_ session: URLSession, downloadTask: URLSessionDownloadTask,
                    didFinishDownloadingTo location: URL) {
        if let http = downloadTask.response as? HTTPURLResponse,
           !(200...299).contains(http.statusCode) {
            let err = NSError(domain: "DeskMateUpdate", code: http.statusCode, userInfo: [
                NSLocalizedDescriptionKey: "下载更新失败: HTTP \(http.statusCode)"
            ])
            finishDownload(.failure(err), session: session)
            return
        }
        let persistent = FileManager.default.temporaryDirectory
            .appendingPathComponent("dm-dl-\(UUID().uuidString).zip")
        do {
            try FileManager.default.copyItem(at: location, to: persistent)
            finishDownload(.success(persistent), session: session)
        } catch {
            finishDownload(.failure(error), session: session)
        }
    }

    func urlSession(_ session: URLSession, task: URLSessionTask,
                    willPerformHTTPRedirection response: HTTPURLResponse,
                    newRequest request: URLRequest,
                    completionHandler: @escaping (URLRequest?) -> Void) {
        guard let nextURL = request.url,
              Self.isAllowedRedirectURL(nextURL, configuredMirrorPrefix: currentMirrorPrefix()) else {
            NSLog("DeskMate: blocked disallowed update redirect to %@", request.url?.absoluteString ?? "<nil>")
            completionHandler(nil)
            return
        }
        completionHandler(request)
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
        if let error {
            finishDownload(.failure(error), session: session)
        }
    }

    private func finishDownload(_ result: Result<URL, Error>, session: URLSession) {
        lock.lock()
        let cont = downloadContinuation
        downloadContinuation = nil
        activeTask = nil
        downloadSession = nil
        lock.unlock()

        session.finishTasksAndInvalidate()
        cont?.resume(with: result)
    }

    private func mutateState(_ block: (inout UpdateStateSnapshot) -> Void) {
        lock.lock()
        block(&state)
        let copy = state
        lock.unlock()
        notify(copy)
    }

    private func notify(_ snapshot: UpdateStateSnapshot) {
        DispatchQueue.main.async { [weak self] in
            self?.onChange?(snapshot)
        }
    }

    // MARK: - Verification & Utility Helpers

    static func hasControlOrWhitespace(_ text: String) -> Bool {
        for scalar in text.unicodeScalars {
            if scalar.value < 0x20 || scalar.value == 0x7F || CharacterSet.whitespacesAndNewlines.contains(scalar) {
                return true
            }
        }
        return false
    }

    static func isValidMirrorPrefix(_ raw: String) -> Bool {
        let prefix = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !prefix.isEmpty,
              prefix.hasPrefix("https://"),
              !hasControlOrWhitespace(prefix),
              let url = URL(string: prefix),
              let host = url.host,
              !host.isEmpty else {
            return false
        }
        return true
    }

    static func sanitizeReleaseURL(_ raw: String?) -> String {
        guard let raw,
              raw.hasPrefix(UpdateConfig.allowedReleasesURLPrefix),
              !hasControlOrWhitespace(raw),
              let url = URL(string: raw),
              url.scheme == "https",
              url.host == "github.com" else {
            return UpdateConfig.defaultReleasesURLString
        }
        return raw
    }

    private static func hasUnsafePathSegment(_ raw: String) -> Bool {
        if raw.contains("\\") {
            return true
        }
        guard let schemeRange = raw.range(of: "://") else {
            return true
        }
        let rest = raw[schemeRange.upperBound...]
        guard let pathStart = rest.firstIndex(of: "/") else {
            return false
        }
        var path = rest[pathStart...]
        if let end = path.firstIndex(where: { $0 == "?" || $0 == "#" }) {
            path = path[..<end]
        }
        let lower = path.lowercased()
        return lower.contains("/../") || lower.hasSuffix("/..") || lower.contains("%2e%2e")
    }

    private static func hasAllowedGitHubReleasesPrefix(_ raw: String) -> Bool {
        let hostPrefix = "https://github.com"
        guard raw.lowercased().hasPrefix(hostPrefix),
              let prefixEnd = raw.index(raw.startIndex, offsetBy: hostPrefix.count, limitedBy: raw.endIndex) else {
            return false
        }
        let normalized = hostPrefix + raw[prefixEnd...]
        return normalized.hasPrefix(UpdateConfig.allowedReleasesURLPrefix)
    }

    static func isAllowedArtifactURL(_ raw: String) -> Bool {
        guard raw.lowercased().hasPrefix("https://"),
              !hasControlOrWhitespace(raw),
              !hasUnsafePathSegment(raw),
              let url = URL(string: raw),
              url.scheme?.lowercased() == "https",
              url.user == nil,
              url.password == nil,
              url.port == nil,
              let host = url.host?.lowercased(),
              UpdateConfig.allowedArtifactHosts.contains(host) else {
            return false
        }
        if host == "github.com" {
            return hasAllowedGitHubReleasesPrefix(raw)
        }
        return true
    }

    static func isAllowedRedirectURL(_ url: URL, configuredMirrorPrefix: String?) -> Bool {
        let raw = url.absoluteString
        guard url.scheme?.lowercased() == "https",
              raw.lowercased().hasPrefix("https://"),
              !hasControlOrWhitespace(raw),
              !hasUnsafePathSegment(raw),
              url.user == nil,
              url.password == nil,
              let host = url.host?.lowercased(),
              !host.isEmpty else {
            return false
        }
        if host == "github.com" {
            return url.port == nil && hasAllowedGitHubReleasesPrefix(raw)
        }
        if host == "objects.githubusercontent.com" || host == "release-assets.githubusercontent.com" {
            return true
        }
        if let configuredMirrorPrefix,
           isValidMirrorPrefix(configuredMirrorPrefix) {
            let trimmed = configuredMirrorPrefix.trimmingCharacters(in: .whitespacesAndNewlines)
            if let mirrorHost = URL(string: trimmed)?.host?.lowercased(),
               !mirrorHost.isEmpty,
               mirrorHost == host {
                return true
            }
        }
        return false
    }

    static func applyMirrorPrefix(_ url: String, mirrorPrefix: String) -> String {
        var prefix = mirrorPrefix.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !prefix.isEmpty, isValidMirrorPrefix(prefix) else { return url }
        if !prefix.hasSuffix("/") { prefix += "/" }
        if url.hasPrefix(prefix) { return url }
        if url.hasPrefix("https://github.com/") ||
           url.hasPrefix("https://objects.githubusercontent.com/") ||
           url.hasPrefix("https://release-assets.githubusercontent.com/") {
            return prefix + url
        }
        return url
    }

    static func verifyEd25519Signature(
        version: String,
        platform: String,
        sha256: String,
        size: UInt64,
        signature: String,
        publicKeyHex: String = UpdateConfig.publicKeyHex
    ) -> Bool {
        guard let pkData = decodeHex(publicKeyHex), pkData.count == 32,
              let sigData = decodeHex(signature), sigData.count == 64,
              let pubKey = try? Curve25519.Signing.PublicKey(rawRepresentation: pkData) else {
            return false
        }
        let payload = "deskmate-update-v1\n\(version)\n\(platform)\n\(sha256.lowercased())\n\(size)"
        guard let msgData = payload.data(using: .ascii) else { return false }
        return pubKey.isValidSignature(sigData, for: msgData)
    }

    private static func sha256AndSize(of fileURL: URL) throws -> (String, UInt64) {
        let handle = try FileHandle(forReadingFrom: fileURL)
        defer { try? handle.close() }
        var hasher = SHA256()
        var total: UInt64 = 0
        while true {
            let chunk = try handle.read(upToCount: 65536) ?? Data()
            if chunk.isEmpty { break }
            total += UInt64(chunk.count)
            hasher.update(data: chunk)
        }
        let digest = hasher.finalize()
        let hex = digest.map { String(format: "%02x", $0) }.joined()
        return (hex, total)
    }

    private static func findAppBundle(in dir: URL) throws -> URL {
        for name in ["桌伴副屏.app", "DeskMate.app"] {
            let direct = dir.appendingPathComponent(name, isDirectory: true)
            if FileManager.default.fileExists(atPath: direct.path) {
                return direct
            }
        }
        let items = try FileManager.default.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil)
        if let app = items.first(where: { $0.pathExtension == "app" }) {
            return app
        }
        throw NSError(domain: "DeskMateUpdate", code: 6, userInfo: [
            NSLocalizedDescriptionKey: "解压后的更新包中未找到 桌伴副屏.app"
        ])
    }

    private static func runProcess(_ launchPath: String, _ arguments: [String]) throws {
        let proc = Process()
        proc.executableURL = URL(fileURLWithPath: launchPath)
        proc.arguments = arguments
        let pipe = Pipe()
        proc.standardError = pipe
        try proc.run()
        proc.waitUntilExit()
        if proc.terminationStatus != 0 {
            let errData = pipe.fileHandleForReading.readDataToEndOfFile()
            let errText = String(data: errData, encoding: .utf8)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
            throw NSError(domain: "DeskMateUpdate", code: Int(proc.terminationStatus), userInfo: [
                NSLocalizedDescriptionKey: "\(URL(fileURLWithPath: launchPath).lastPathComponent) 失败: \(errText)"
            ])
        }
    }

    private static func decodeHex(_ hex: String) -> Data? {
        let chars = Array(hex.utf8)
        guard chars.count % 2 == 0 else { return nil }
        var bytes = [UInt8]()
        bytes.reserveCapacity(chars.count / 2)
        for i in stride(from: 0, to: chars.count, by: 2) {
            guard let hi = nibble(chars[i]), let lo = nibble(chars[i + 1]) else {
                return nil
            }
            bytes.append((hi << 4) | lo)
        }
        return Data(bytes)
    }

    private static func nibble(_ ch: UInt8) -> UInt8? {
        switch ch {
        case 48...57: return ch - 48
        case 97...102: return ch - 87
        case 65...70: return ch - 55
        default: return nil
        }
    }

    internal static func buildSwapAndRelaunchScript(
        oldPID: Int32,
        targetPath: String,
        newAppPath: String,
        backupPath: String,
        workDirPath: String,
        maxWaitIterations: Int = 150,
        sleepIntervalSeconds: String = "0.1",
        relaunchExecutable: String = "/usr/bin/open"
    ) -> String {
        let maxWait = max(0, maxWaitIterations)
        return """
        #!/bin/sh
        OLD_PID="\(oldPID)"
        TARGET="\(shEscape(targetPath))"
        NEW_APP="\(shEscape(newAppPath))"
        BACKUP="\(shEscape(backupPath))"
        WORKDIR="\(shEscape(workDirPath))"
        MAX_WAIT="\(maxWait)"
        SLEEP_INTERVAL="\(shEscape(sleepIntervalSeconds))"
        RELAUNCH_BIN="\(shEscape(relaunchExecutable))"

        i=0
        while kill -0 "$OLD_PID" 2>/dev/null && [ "$i" -lt "$MAX_WAIT" ]; do
          sleep "$SLEEP_INTERVAL"
          i=$((i + 1))
        done

        if kill -0 "$OLD_PID" 2>/dev/null; then
          echo "DeskMate update aborted: process $OLD_PID is still running after waiting; leaving $TARGET untouched." >&2
          exit 1
        fi

        rm -rf "$BACKUP"
        if [ -e "$TARGET" ]; then
          mv "$TARGET" "$BACKUP" || exit 1
        fi
        if ! mv "$NEW_APP" "$TARGET"; then
          if [ -e "$BACKUP" ] && [ ! -e "$TARGET" ]; then
            mv "$BACKUP" "$TARGET"
          fi
          exit 1
        fi
        rm -rf "$BACKUP"
        rm -rf "$WORKDIR"
        "$RELAUNCH_BIN" -n "$TARGET"
        """
    }

    private static func shEscape(_ text: String) -> String {
        return text.replacingOccurrences(of: "\\", with: "\\\\")
            .replacingOccurrences(of: "\"", with: "\\\"")
            .replacingOccurrences(of: "$", with: "\\$")
            .replacingOccurrences(of: "`", with: "\\`")
    }

    private static func formatCurrentTime() -> String {
        let fmt = DateFormatter()
        fmt.dateFormat = "HH:mm:ss"
        return fmt.string(from: Date())
    }
}
