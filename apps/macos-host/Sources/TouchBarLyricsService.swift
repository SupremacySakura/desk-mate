import Foundation

struct TouchBarLyricLine {
    let startMs: UInt32
    let text: String
    let subText: String
}

struct TouchBarTrackQuery {
    let trackId: UInt32
    let durationMs: UInt32
    let title: String
    let artist: String
    let album: String
    let sourceApp: String
}

/// Async multi-source synced LRC lyrics fetcher, scorer, parser, and local disk cache.
final class TouchBarLyricsService {
    private struct CachedLyricsPayload: Codable {
        let syncedLrc: String
        let transLrc: String
        let fallbackArtUrl: String?
    }

    private struct LyricsResolution {
        let lines: [TouchBarLyricLine]
        let fallbackArtUrl: String?
    }

    private enum LyricSource {
        case lrclib
        case netEase
        case qqMusic
        case kuGou
    }

    private struct ScoredLyricCandidate {
        let source: LyricSource
        let score: Int
        let mainLrc: String
        let transLrc: String
        let artUrl: String?
    }

    private static let prefersSimplifiedChinese: Bool = {
        for lang in Locale.preferredLanguages {
            let lower = lang.lowercased()
            if lower.hasPrefix("zh-hant") || lower.hasPrefix("zh-tw") || lower.hasPrefix("zh-hk") || lower.hasPrefix("zh-mo") {
                return false
            }
            if lower.hasPrefix("zh") {
                return true
            }
        }
        return true
    }()

    static let maxCoverArtBytes = 2 * 1024 * 1024
    static let maxJsonResponseBytes = 1 * 1024 * 1024
    static let maxMemoryCacheEntries = 200
    static let maxDiskCacheEntries = 500

    static func isAllowedCoverArtHost(_ host: String) -> Bool {
        let lower = host.lowercased()
        return lower == "music.126.net" || lower.hasSuffix(".music.126.net") || lower == "y.gtimg.cn"
    }

    static func validateCoverArtURL(_ raw: String) -> URL? {
        let trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, var components = URLComponents(string: trimmed) else {
            return nil
        }
        guard components.user == nil, components.password == nil,
              let host = components.host?.lowercased(), !host.isEmpty,
              isAllowedCoverArtHost(host) else {
            return nil
        }
        let scheme = components.scheme?.lowercased() ?? ""
        if scheme == "http" && (host == "music.126.net" || host.hasSuffix(".music.126.net")) {
            components.scheme = "https"
        }
        guard components.scheme?.lowercased() == "https" else {
            return nil
        }
        return components.url
    }

    static func sanitizeQQAlbumMid(_ raw: String) -> String? {
        let trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, trimmed.utf8.count <= 64 else { return nil }
        for byte in trimmed.utf8 {
            let isUpper = (byte >= 0x41 && byte <= 0x5A)
            let isLower = (byte >= 0x61 && byte <= 0x7A)
            let isDigit = (byte >= 0x30 && byte <= 0x39)
            let isSym = (byte == 0x5F || byte == 0x2D) // '_' or '-'
            if !(isUpper || isLower || isDigit || isSym) {
                return nil
            }
        }
        return trimmed
    }

    private final class BoundedFetchDelegate: NSObject, URLSessionDataDelegate {
        private struct TransferState {
            let maxBytes: Int
            let requireCoverHostAllowlist: Bool
            var data = Data()
            var rejected = false
            let semaphore = DispatchSemaphore(value: 0)
        }

        private let lock = NSLock()
        private var transfers: [Int: TransferState] = [:]

        func fetch(url: URL, headers: [String: String], timeout: TimeInterval, maxBytes: Int, requireCoverHostAllowlist: Bool, using session: URLSession) -> Data? {
            var req = URLRequest(url: url, timeoutInterval: timeout)
            for (k, v) in headers {
                req.setValue(v, forHTTPHeaderField: k)
            }
            let task = session.dataTask(with: req)
            let state = TransferState(maxBytes: maxBytes, requireCoverHostAllowlist: requireCoverHostAllowlist)
            lock.lock()
            transfers[task.taskIdentifier] = state
            lock.unlock()
            task.resume()
            let waitResult = state.semaphore.wait(timeout: .now() + timeout + 0.5)
            lock.lock()
            let finalState = transfers.removeValue(forKey: task.taskIdentifier)
            lock.unlock()
            if waitResult == .timedOut {
                task.cancel()
                return nil
            }
            guard let finalState, !finalState.rejected, !finalState.data.isEmpty else {
                return nil
            }
            return finalState.data
        }

        func urlSession(
            _ session: URLSession,
            task: URLSessionTask,
            willPerformHTTPRedirection response: HTTPURLResponse,
            newRequest request: URLRequest,
            completionHandler: @escaping (URLRequest?) -> Void
        ) {
            lock.lock()
            let requireAllowlist = transfers[task.taskIdentifier]?.requireCoverHostAllowlist ?? true
            lock.unlock()
            guard let targetURL = request.url,
                  let scheme = targetURL.scheme?.lowercased(), scheme == "https",
                  let host = targetURL.host?.lowercased(), !host.isEmpty else {
                completionHandler(nil)
                return
            }
            if requireAllowlist && !TouchBarLyricsService.isAllowedCoverArtHost(host) {
                completionHandler(nil)
                return
            }
            completionHandler(request)
        }

        func urlSession(
            _ session: URLSession,
            dataTask: URLSessionDataTask,
            didReceive response: URLResponse,
            completionHandler: @escaping (URLSession.ResponseDisposition) -> Void
        ) {
            guard let http = response as? HTTPURLResponse, http.statusCode == 200 else {
                lock.lock()
                transfers[dataTask.taskIdentifier]?.rejected = true
                lock.unlock()
                completionHandler(.cancel)
                return
            }
            lock.lock()
            let limit = transfers[dataTask.taskIdentifier]?.maxBytes ?? 0
            let tooLarge = response.expectedContentLength > 0 && response.expectedContentLength > Int64(limit)
            if tooLarge {
                transfers[dataTask.taskIdentifier]?.rejected = true
            }
            lock.unlock()
            completionHandler(tooLarge ? .cancel : .allow)
        }

        func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive data: Data) {
            var shouldCancel = false
            lock.lock()
            if var state = transfers[dataTask.taskIdentifier] {
                if state.rejected || state.data.count + data.count > state.maxBytes {
                    state.rejected = true
                    state.data.removeAll(keepingCapacity: false)
                    shouldCancel = true
                } else {
                    state.data.append(data)
                }
                transfers[dataTask.taskIdentifier] = state
            }
            lock.unlock()
            if shouldCancel {
                dataTask.cancel()
            }
        }

        func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
            lock.lock()
            let sem = transfers[task.taskIdentifier]?.semaphore
            if error != nil {
                transfers[task.taskIdentifier]?.rejected = true
            }
            lock.unlock()
            sem?.signal()
        }
    }

    private var lyricLinesByTrack: [UInt32: [TouchBarLyricLine]] = [:]
    private var lyricCacheOrder: [UInt32] = []
    private var lyricFetchInFlight: Set<UInt32> = []
    private let lyricQueue = DispatchQueue(label: "com.deskmate.touchbar.lyrics", qos: .utility)
    private let stateLock = NSLock()
    private let fetchDelegate = BoundedFetchDelegate()
    private lazy var boundedSession: URLSession = {
        let cfg = URLSessionConfiguration.ephemeral
        cfg.requestCachePolicy = .reloadIgnoringLocalCacheData
        cfg.urlCache = nil
        return URLSession(configuration: cfg, delegate: fetchDelegate, delegateQueue: nil)
    }()

    func cachedLines(for trackId: UInt32) -> [TouchBarLyricLine]? {
        stateLock.lock()
        defer { stateLock.unlock() }
        return lyricLinesByTrack[trackId]
    }

    private func storeMemoryCacheLocked(trackId: UInt32, lines: [TouchBarLyricLine]) {
        if let existingIdx = lyricCacheOrder.firstIndex(of: trackId) {
            lyricCacheOrder.remove(at: existingIdx)
        }
        lyricLinesByTrack[trackId] = lines
        lyricCacheOrder.append(trackId)
        while lyricLinesByTrack.count > Self.maxMemoryCacheEntries, let oldest = lyricCacheOrder.first {
            lyricCacheOrder.removeFirst()
            lyricLinesByTrack.removeValue(forKey: oldest)
        }
    }

    func ensureLyricsFetched(
        for query: TouchBarTrackQuery,
        onComplete: @escaping (_ lines: [TouchBarLyricLine], _ fallbackArt: Data?) -> Void
    ) {
        stateLock.lock()
        if lyricLinesByTrack[query.trackId] != nil || lyricFetchInFlight.contains(query.trackId) {
            stateLock.unlock()
            return
        }
        lyricFetchInFlight.insert(query.trackId)
        stateLock.unlock()

        lyricQueue.async { [weak self] in
            guard let self else { return }
            let res = self.loadOrFetchLyrics(for: query)
            var fallbackArt: Data? = nil
            if let artUrlStr = res.fallbackArtUrl,
               let artUrl = Self.validateCoverArtURL(artUrlStr) {
                fallbackArt = self.fetchImageBytesSync(url: artUrl)
            }
            self.stateLock.lock()
            self.lyricFetchInFlight.remove(query.trackId)
            self.storeMemoryCacheLocked(trackId: query.trackId, lines: res.lines)
            self.stateLock.unlock()

            DispatchQueue.main.async {
                onComplete(res.lines, fallbackArt)
            }
        }
    }

    func findActiveLyricIndex(lines: [TouchBarLyricLine], positionMs: UInt32) -> Int? {
        var lo = 0
        var hi = lines.count - 1
        var best = -1
        while lo <= hi {
            let mid = (lo + hi) / 2
            if lines[mid].startMs <= positionMs {
                best = mid
                lo = mid + 1
            } else {
                hi = mid - 1
            }
        }
        return best >= 0 ? best : nil
    }

    private func normalizeLyricsScript(_ text: String) -> String {
        guard !text.isEmpty, Self.prefersSimplifiedChinese else { return text }
        return text.applyingTransform(StringTransform("Traditional-Simplified"), reverse: false) ?? text
    }

    private func containsCJK(_ text: String) -> Bool {
        for scalar in text.unicodeScalars {
            let v = scalar.value
            if (v >= 0x4E00 && v <= 0x9FFF) || (v >= 0x3400 && v <= 0x4DBF) || (v >= 0x3040 && v <= 0x30FF) || (v >= 0xAC00 && v <= 0xD7AF) {
                return true
            }
        }
        return false
    }

    private func normalizeForMatch(_ text: String) -> String {
        let simplified = text.applyingTransform(StringTransform("Traditional-Simplified"), reverse: false) ?? text
        var out = ""
        out.reserveCapacity(simplified.count)
        var prevSpace = true
        for scalar in simplified.lowercased().unicodeScalars {
            if CharacterSet.alphanumerics.contains(scalar) {
                out.unicodeScalars.append(scalar)
                prevSpace = false
            } else if !prevSpace {
                out.append(" ")
                prevSpace = true
            }
        }
        return out.trimmingCharacters(in: .whitespaces)
    }

    private func splitArtists(_ artist: String) -> [String] {
        let replaced = artist
            .replacingOccurrences(of: " feat. ", with: " / ", options: .caseInsensitive)
            .replacingOccurrences(of: " ft. ", with: " / ", options: .caseInsensitive)
            .replacingOccurrences(of: "、", with: "/")
            .replacingOccurrences(of: ",", with: "/")
            .replacingOccurrences(of: "&", with: "/")
            .replacingOccurrences(of: "×", with: "/")
        let parts = replaced.split(separator: "/").map { normalizeForMatch(String($0)) }.filter { !$0.isEmpty }
        return parts.isEmpty ? [normalizeForMatch(artist)].filter { !$0.isEmpty } : parts
    }

    private func extractVersionTags(_ rawTitle: String) -> Set<String> {
        let norm = (rawTitle.applyingTransform(StringTransform("Traditional-Simplified"), reverse: false) ?? rawTitle).lowercased()
        var tags = Set<String>()
        let rules: [(String, [String])] = [
            ("live", ["(live", "（live", "[live", "- live", " live", "现场"]),
            ("remix", ["remix", "混音"]),
            ("dj", ["dj版", "(dj", "（dj", " dj", "dj "]),
            ("cover", ["cover", "翻唱"]),
            ("acoustic", ["acoustic", "木吉他", "不插电", "unplugged"]),
            ("instrumental", ["instrumental", "伴奏", "纯音乐", "off vocal", "karaoke"]),
            ("spedup", ["sped up", "speed up", "nightcore", "加速版"]),
            ("slowed", ["slowed", "降速版"]),
            ("demo", ["(demo", "（demo", " demo", "- demo"]),
            ("cantonese", ["粤语", "(粤)", "（粤）", "cantonese"]),
            ("mandarin", ["国语", "(国)", "（国）", "mandarin"])
        ]
        for (tag, needles) in rules {
            if needles.contains(where: { norm.contains($0) }) {
                tags.insert(tag)
            }
        }
        return tags
    }

    private func stringSimilarity(_ aRaw: String, _ bRaw: String) -> Double {
        let a = normalizeForMatch(aRaw)
        let b = normalizeForMatch(bRaw)
        if a.isEmpty || b.isEmpty { return 0.0 }
        if a == b { return 1.0 }

        let aCompact = a.replacingOccurrences(of: " ", with: "")
        let bCompact = b.replacingOccurrences(of: " ", with: "")
        if aCompact == bCompact { return 0.98 }

        if aCompact.contains(bCompact) || bCompact.contains(aCompact) {
            let minLen = min(aCompact.count, bCompact.count)
            let maxLen = max(aCompact.count, bCompact.count)
            let ratio = Double(minLen) / Double(max(1, maxLen))
            if ratio < 0.35 {
                return min(0.35, ratio * 0.9)
            }
            return 0.55 + 0.40 * ratio
        }

        let aChars = Array(aCompact)
        let bChars = Array(bCompact)
        guard aChars.count >= 2 && bChars.count >= 2 else { return 0.0 }
        var aBigrams: [String: Int] = [:]
        for i in 0..<(aChars.count - 1) {
            let bg = String([aChars[i], aChars[i + 1]])
            aBigrams[bg, default: 0] += 1
        }
        var inter = 0
        for i in 0..<(bChars.count - 1) {
            let bg = String([bChars[i], bChars[i + 1]])
            if let c = aBigrams[bg], c > 0 {
                inter += 1
                aBigrams[bg] = c - 1
            }
        }
        return (2.0 * Double(inter)) / Double((aChars.count - 1) + (bChars.count - 1))
    }

    private func sourceAffinityBonus(source: LyricSource, sourceApp: String, preferChinese: Bool) -> Int {
        switch sourceApp {
        case "网易云音乐":
            return source == .netEase ? 15 : 0
        case "QQ音乐":
            return source == .qqMusic ? 15 : 0
        case "酷狗音乐":
            return source == .kuGou ? 15 : 0
        case "Apple Music", "Spotify", "Cider", "Chrome", "Safari", "Edge", "Arc":
            if !preferChinese { return source == .lrclib ? 12 : 0 }
            return source == .lrclib ? 4 : 5
        default:
            if preferChinese {
                return source == .lrclib ? 0 : 5
            } else {
                return source == .lrclib ? 6 : 0
            }
        }
    }

    private func sanitizeTrackTitle(_ title: String) -> String {
        var s = title
        let patterns = [
            "\\s*[\\(（][^\\)）]*(Live|Remaster|Remix|DJ|Cover|feat\\.|ft\\.|Explicit|Radio Edit|Acoustic|Version|Ver\\.|伴奏|纯音乐|完整版|原唱|翻唱|影视|主题曲|片尾曲|插曲|抖音|国|粤|台|国语|粤语)[^\\)）]*[\\)）]",
            "\\s*[\\[【][^\\]】]*(Live|Remaster|Remix|DJ|Cover|feat\\.|ft\\.|伴奏|纯音乐|完整版|国|粤|国语|粤语)[^\\]】]*[\\]】]",
            "\\s*-\\s*(Live|Remastered.*|Single Version|Radio Edit).*$"
        ]
        for pat in patterns {
            if let regex = try? NSRegularExpression(pattern: pat, options: [.caseInsensitive]) {
                s = regex.stringByReplacingMatches(in: s, range: NSRange(s.startIndex..., in: s), withTemplate: "")
            }
        }
        let trimmed = s.trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? title.trimmingCharacters(in: .whitespacesAndNewlines) : trimmed
    }

    private func primaryArtist(_ artist: String) -> String {
        let seps = ["/", "、", ",", "&", "×"]
        var best = artist.trimmingCharacters(in: .whitespacesAndNewlines)
        for sep in seps {
            if let r = best.range(of: sep) {
                let candidate = String(best[..<r.lowerBound]).trimmingCharacters(in: .whitespacesAndNewlines)
                if !candidate.isEmpty {
                    best = candidate
                }
            }
        }
        return best
    }

    private func lyricCacheURL(for trackId: UInt32) -> URL? {
        guard let caches = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask).first else { return nil }
        let dir = caches.appendingPathComponent("DeskMate/lyrics", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir.appendingPathComponent("v4_\(trackId).json")
    }

    private func fetchBestCandidateParallel(
        queryTitle: String,
        queryArtist: String,
        media: TouchBarTrackQuery,
        preferChinese: Bool
    ) -> ScoredLyricCandidate? {
        let group = DispatchGroup()
        let resultsLock = NSLock()
        var results: [ScoredLyricCandidate] = []
        let concurrentQueue = DispatchQueue.global(qos: .utility)
        let durSec = Int(media.durationMs / 1000)

        let record: (ScoredLyricCandidate?) -> Void = { cand in
            guard let cand else { return }
            resultsLock.lock()
            results.append(cand)
            resultsLock.unlock()
        }

        group.enter()
        concurrentQueue.async {
            defer { group.leave() }
            record(self.fetchFromLrclib(
                queryTitle: queryTitle,
                queryArtist: queryArtist,
                targetMedia: media,
                durationSec: durSec,
                preferChinese: preferChinese
            ))
        }

        group.enter()
        concurrentQueue.async {
            defer { group.leave() }
            record(self.fetchFromNetEase(
                queryTitle: queryTitle,
                queryArtist: queryArtist,
                targetMedia: media,
                preferChinese: preferChinese
            ))
        }

        group.enter()
        concurrentQueue.async {
            defer { group.leave() }
            record(self.fetchFromQQMusic(
                queryTitle: queryTitle,
                queryArtist: queryArtist,
                targetMedia: media,
                preferChinese: preferChinese
            ))
        }

        group.enter()
        concurrentQueue.async {
            defer { group.leave() }
            record(self.fetchFromKuGou(
                queryTitle: queryTitle,
                queryArtist: queryArtist,
                targetMedia: media,
                preferChinese: preferChinese
            ))
        }

        _ = group.wait(timeout: .now() + 4.5)
        resultsLock.lock()
        let best = results.max(by: { $0.score < $1.score })
        resultsLock.unlock()
        return best
    }

    private func loadOrFetchLyrics(for media: TouchBarTrackQuery) -> LyricsResolution {
        if let cacheURL = lyricCacheURL(for: media.trackId),
           let data = try? Data(contentsOf: cacheURL),
           let cached = try? JSONDecoder().decode(CachedLyricsPayload.self, from: data),
           !cached.syncedLrc.isEmpty {
            let lines = parseLrcWithTranslation(mainLrc: cached.syncedLrc, transLrc: cached.transLrc)
            if lines.count >= 2 {
                return LyricsResolution(lines: lines, fallbackArtUrl: cached.fallbackArtUrl)
            }
        }

        let rawTitle = media.title.trimmingCharacters(in: .whitespacesAndNewlines)
        let cleanTitle = sanitizeTrackTitle(rawTitle)
        let mainArtist = primaryArtist(media.artist)
        let preferChinese = containsCJK(rawTitle) || containsCJK(mainArtist)

        // Stage 1: preserve original title qualifiers (Live/Remix/Cover/etc.) + album for exact version match.
        var winner = fetchBestCandidateParallel(
            queryTitle: rawTitle,
            queryArtist: mainArtist,
            media: media,
            preferChinese: preferChinese
        )

        // Stage 2: if no high-confidence hit and sanitized title differs, retry with sanitized title.
        if winner == nil && cleanTitle.lowercased() != rawTitle.lowercased() {
            winner = fetchBestCandidateParallel(
                queryTitle: cleanTitle,
                queryArtist: mainArtist,
                media: media,
                preferChinese: preferChinese
            )
        }

        if let winner {
            let lines = parseLrcWithTranslation(mainLrc: winner.mainLrc, transLrc: winner.transLrc)
            if lines.count >= 2 {
                saveLyricCache(trackId: media.trackId, mainLrc: winner.mainLrc, transLrc: winner.transLrc, fallbackArtUrl: winner.artUrl)
                return LyricsResolution(lines: lines, fallbackArtUrl: winner.artUrl)
            }
        }

        return LyricsResolution(lines: [], fallbackArtUrl: nil)
    }

    private func saveLyricCache(trackId: UInt32, mainLrc: String, transLrc: String, fallbackArtUrl: String?) {
        guard let cacheURL = lyricCacheURL(for: trackId),
              let data = try? JSONEncoder().encode(
                  CachedLyricsPayload(syncedLrc: mainLrc, transLrc: transLrc, fallbackArtUrl: fallbackArtUrl)
              ) else {
            return
        }
        try? data.write(to: cacheURL, options: .atomic)
        pruneDiskCacheIfNeeded(in: cacheURL.deletingLastPathComponent())
    }

    private func pruneDiskCacheIfNeeded(in dir: URL) {
        let fm = FileManager.default
        guard let files = try? fm.contentsOfDirectory(
            at: dir,
            includingPropertiesForKeys: [.contentModificationDateKey],
            options: [.skipsHiddenFiles]
        ), files.count > Self.maxDiskCacheEntries else {
            return
        }
        let sorted = files.sorted { a, b in
            let da = (try? a.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate) ?? .distantPast
            let db = (try? b.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate) ?? .distantPast
            return da < db
        }
        let toRemove = sorted.prefix(sorted.count - Self.maxDiskCacheEntries)
        for url in toRemove {
            try? fm.removeItem(at: url)
        }
    }

    private func fetchImageBytesSync(url: URL) -> Data? {
        guard let safeURL = Self.validateCoverArtURL(url.absoluteString) else { return nil }
        return fetchDelegate.fetch(
            url: safeURL,
            headers: [:],
            timeout: 3.5,
            maxBytes: Self.maxCoverArtBytes,
            requireCoverHostAllowlist: true,
            using: boundedSession
        )
    }

    private func httpGetJson(url: URL, headers: [String: String] = [:]) -> Any? {
        guard url.scheme?.lowercased() == "https" else { return nil }
        guard let data = fetchDelegate.fetch(
            url: url,
            headers: headers,
            timeout: 3.2,
            maxBytes: Self.maxJsonResponseBytes,
            requireCoverHostAllowlist: false,
            using: boundedSession
        ) else {
            return nil
        }
        return try? JSONSerialization.jsonObject(with: data)
    }

    private func scoreTrackCandidate(
        candTitle: String,
        candArtist: String,
        candAlbum: String,
        candDurationMs: Int,
        targetMedia: TouchBarTrackQuery,
        source: LyricSource,
        preferChinese: Bool
    ) -> Int? {
        let targetRawTitle = targetMedia.title
        let targetCleanTitle = sanitizeTrackTitle(targetRawTitle)
        let candCleanTitle = sanitizeTrackTitle(candTitle)

        let titleSim = max(
            stringSimilarity(candTitle, targetRawTitle),
            stringSimilarity(candCleanTitle, targetCleanTitle)
        )
        guard titleSim >= 0.55 else { return nil }

        var artistSim = 0.0
        let targetArtists = splitArtists(targetMedia.artist)
        let candArtists = splitArtists(candArtist)
        if !targetArtists.isEmpty && !candArtists.isEmpty {
            artistSim = stringSimilarity(candArtist, targetMedia.artist)
            for ta in targetArtists {
                for ca in candArtists {
                    artistSim = max(artistSim, stringSimilarity(ca, ta))
                }
            }
            guard artistSim >= 0.45 else { return nil }
        }

        var durBonus = 0
        let targetDurationMs = targetMedia.durationMs
        if targetDurationMs > 0 && candDurationMs > 0 {
            let diffSec = abs(Double(candDurationMs) - Double(targetDurationMs)) / 1000.0
            if diffSec > 10.0 {
                return nil
            } else if diffSec <= 1.5 {
                durBonus = 45
            } else if diffSec <= 3.0 {
                durBonus = 30
            } else if diffSec <= 5.0 {
                durBonus = 10
            } else if diffSec <= 8.0 {
                durBonus = -10
            } else {
                durBonus = -25
            }
        }

        var score = Int((titleSim * 55.0).rounded())
        if titleSim >= 0.98 { score += 5 }
        if !targetArtists.isEmpty {
            score += Int((artistSim * 45.0).rounded())
            if artistSim >= 0.98 { score += 5 }
        }
        score += durBonus

        if !targetMedia.album.isEmpty && !candAlbum.isEmpty {
            let albumSim = stringSimilarity(candAlbum, targetMedia.album)
            if albumSim >= 0.95 { score += 20 }
            else if albumSim >= 0.65 { score += 10 }
        }

        let targetTags = extractVersionTags(targetRawTitle)
        let candTags = extractVersionTags(candTitle)
        let variantTags: Set<String> = ["live", "remix", "dj", "cover", "acoustic", "instrumental", "spedup", "slowed", "demo"]
        let extraCandVariants = candTags.intersection(variantTags).subtracting(targetTags)
        let missingTargetVariants = targetTags.intersection(variantTags).subtracting(candTags)
        if !extraCandVariants.isEmpty { score -= 35 }
        if !missingTargetVariants.isEmpty { score -= 20 }
        if (targetTags.contains("cantonese") && candTags.contains("mandarin")) ||
           (targetTags.contains("mandarin") && candTags.contains("cantonese")) {
            score -= 35
        }

        score += sourceAffinityBonus(source: source, sourceApp: targetMedia.sourceApp, preferChinese: preferChinese)

        let minScore = (targetDurationMs > 0) ? 78 : 68
        return score >= minScore ? score : nil
    }

    private func fetchFromLrclib(
        queryTitle: String,
        queryArtist: String,
        targetMedia: TouchBarTrackQuery,
        durationSec: Int,
        preferChinese: Bool
    ) -> ScoredLyricCandidate? {
        let headers = ["User-Agent": "DeskMate/1.14 (https://github.com/SupremacySakura/desk-mate)"]
        var components = URLComponents(string: "https://lrclib.net/api/get")
        var items = [URLQueryItem(name: "track_name", value: queryTitle)]
        if !queryArtist.isEmpty { items.append(URLQueryItem(name: "artist_name", value: queryArtist)) }
        if !targetMedia.album.isEmpty { items.append(URLQueryItem(name: "album_name", value: targetMedia.album)) }
        if durationSec > 0 { items.append(URLQueryItem(name: "duration", value: String(durationSec))) }
        components?.queryItems = items
        if let url = components?.url,
           let json = httpGetJson(url: url, headers: headers) as? [String: Any],
           let lrc = json["syncedLyrics"] as? String, !lrc.isEmpty,
           parseRawLrc(lrc).count >= 2 {
            let cTitle = json["trackName"] as? String ?? queryTitle
            let cArtist = json["artistName"] as? String ?? queryArtist
            let cAlbum = json["albumName"] as? String ?? targetMedia.album
            let cDurMs = Int(((json["duration"] as? NSNumber)?.doubleValue ?? Double(durationSec)) * 1000.0)
            if let score = scoreTrackCandidate(
                candTitle: cTitle,
                candArtist: cArtist,
                candAlbum: cAlbum,
                candDurationMs: cDurMs,
                targetMedia: targetMedia,
                source: .lrclib,
                preferChinese: preferChinese
            ) {
                return ScoredLyricCandidate(source: .lrclib, score: score + 10, mainLrc: lrc, transLrc: "", artUrl: nil)
            }
        }

        var searchQueries: [[URLQueryItem]] = []
        var q1 = [URLQueryItem(name: "track_name", value: queryTitle)]
        if !queryArtist.isEmpty { q1.append(URLQueryItem(name: "artist_name", value: queryArtist)) }
        if !targetMedia.album.isEmpty { q1.append(URLQueryItem(name: "album_name", value: targetMedia.album)) }
        searchQueries.append(q1)
        if !targetMedia.album.isEmpty {
            var q2 = [URLQueryItem(name: "track_name", value: queryTitle)]
            if !queryArtist.isEmpty { q2.append(URLQueryItem(name: "artist_name", value: queryArtist)) }
            searchQueries.append(q2)
        }
        if !queryArtist.isEmpty {
            searchQueries.append([URLQueryItem(name: "q", value: "\(queryTitle) \(queryArtist)")])
        }

        var bestCand: ScoredLyricCandidate? = nil
        for queryItems in searchQueries {
            var sc = URLComponents(string: "https://lrclib.net/api/search")
            sc?.queryItems = queryItems
            guard let sUrl = sc?.url,
                  let list = httpGetJson(url: sUrl, headers: headers) as? [[String: Any]] else {
                continue
            }
            for entry in list.prefix(10) {
                guard let synced = entry["syncedLyrics"] as? String, !synced.isEmpty else { continue }
                let cTitle = entry["trackName"] as? String ?? (entry["name"] as? String ?? "")
                let cArtist = entry["artistName"] as? String ?? ""
                let cAlbum = entry["albumName"] as? String ?? ""
                let cDurMs = Int(((entry["duration"] as? NSNumber)?.doubleValue ?? 0) * 1000.0)
                guard let score = scoreTrackCandidate(
                    candTitle: cTitle,
                    candArtist: cArtist,
                    candAlbum: cAlbum,
                    candDurationMs: cDurMs,
                    targetMedia: targetMedia,
                    source: .lrclib,
                    preferChinese: preferChinese
                ) else {
                    continue
                }
                if bestCand == nil || score > bestCand!.score {
                    if parseRawLrc(synced).count >= 2 {
                        bestCand = ScoredLyricCandidate(source: .lrclib, score: score, mainLrc: synced, transLrc: "", artUrl: nil)
                    }
                }
            }
            if bestCand != nil { break }
        }
        return bestCand
    }

    private func fetchFromNetEase(
        queryTitle: String,
        queryArtist: String,
        targetMedia: TouchBarTrackQuery,
        preferChinese: Bool
    ) -> ScoredLyricCandidate? {
        let query = queryArtist.isEmpty ? queryTitle : "\(queryTitle) \(queryArtist)"
        let headers = ["User-Agent": "Mozilla/5.0", "Referer": "https://music.163.com"]

        var candidates: [(id: Int64, score: Int, artUrl: String?)] = []
        for endpoint in ["https://music.163.com/api/cloudsearch/pc", "https://music.163.com/api/search/get"] {
            var sc = URLComponents(string: endpoint)
            sc?.queryItems = [
                URLQueryItem(name: "s", value: query),
                URLQueryItem(name: "type", value: "1"),
                URLQueryItem(name: "limit", value: "10")
            ]
            guard let url = sc?.url,
                  let root = httpGetJson(url: url, headers: headers) as? [String: Any],
                  let result = root["result"] as? [String: Any],
                  let songs = result["songs"] as? [[String: Any]],
                  !songs.isEmpty else {
                continue
            }
            for song in songs {
                guard let idNum = song["id"] as? NSNumber else { continue }
                let cTitle = song["name"] as? String ?? ""
                let durVal = (song["dt"] as? NSNumber)?.intValue ?? ((song["duration"] as? NSNumber)?.intValue ?? 0)
                let artistsArr = (song["ar"] as? [[String: Any]]) ?? (song["artists"] as? [[String: Any]]) ?? []
                let cArtist = artistsArr.compactMap { $0["name"] as? String }.joined(separator: " / ")
                let alObj = (song["al"] as? [String: Any]) ?? (song["album"] as? [String: Any])
                let cAlbum = alObj?["name"] as? String ?? ""
                var artUrl = alObj?["picUrl"] as? String
                if let u = artUrl, !u.isEmpty, !u.contains("param=") {
                    artUrl = "\(u)?param=128y128"
                }
                guard let score = scoreTrackCandidate(
                    candTitle: cTitle,
                    candArtist: cArtist,
                    candAlbum: cAlbum,
                    candDurationMs: durVal,
                    targetMedia: targetMedia,
                    source: .netEase,
                    preferChinese: preferChinese
                ) else {
                    continue
                }
                candidates.append((idNum.int64Value, score, artUrl))
            }
            if !candidates.isEmpty { break }
        }

        candidates.sort { $0.score > $1.score }
        for cand in candidates.prefix(3) {
            var lrcComp = URLComponents(string: "https://music.163.com/api/song/lyric")
            lrcComp?.queryItems = [
                URLQueryItem(name: "id", value: String(cand.id)),
                URLQueryItem(name: "lv", value: "1"),
                URLQueryItem(name: "tv", value: "1")
            ]
            guard let lrcURL = lrcComp?.url,
                  let root = httpGetJson(url: lrcURL, headers: headers) as? [String: Any] else {
                continue
            }
            let mainLrc = (root["lrc"] as? [String: Any])?["lyric"] as? String ?? ""
            let transLrc = (root["tlyric"] as? [String: Any])?["lyric"] as? String ?? ""
            if !mainLrc.isEmpty && parseRawLrc(mainLrc).count >= 2 {
                return ScoredLyricCandidate(source: .netEase, score: cand.score, mainLrc: mainLrc, transLrc: transLrc, artUrl: cand.artUrl)
            }
        }
        return nil
    }

    private func fetchFromQQMusic(
        queryTitle: String,
        queryArtist: String,
        targetMedia: TouchBarTrackQuery,
        preferChinese: Bool
    ) -> ScoredLyricCandidate? {
        let query = queryArtist.isEmpty ? queryTitle : "\(queryTitle) \(queryArtist)"
        let headers = ["User-Agent": "Mozilla/5.0", "Referer": "https://y.qq.com/"]
        var sc = URLComponents(string: "https://c.y.qq.com/soso/fcgi-bin/client_search_cp")
        sc?.queryItems = [
            URLQueryItem(name: "w", value: query),
            URLQueryItem(name: "format", value: "json"),
            URLQueryItem(name: "n", value: "8")
        ]
        guard let url = sc?.url,
              let root = httpGetJson(url: url, headers: headers) as? [String: Any],
              let data = root["data"] as? [String: Any],
              let songObj = data["song"] as? [String: Any],
              let list = songObj["list"] as? [[String: Any]],
              !list.isEmpty else {
            return nil
        }

        var candidates: [(songmid: String, score: Int, artUrl: String?)] = []
        for item in list {
            guard let mid = item["songmid"] as? String, !mid.isEmpty else { continue }
            let cTitle = item["songname"] as? String ?? ""
            let singers = item["singer"] as? [[String: Any]] ?? []
            let cArtist = singers.compactMap { $0["name"] as? String }.joined(separator: " / ")
            let cAlbum = item["albumname"] as? String ?? ""
            let intervalSec = (item["interval"] as? NSNumber)?.intValue ?? 0
            let albummidRaw = item["albummid"] as? String ?? ""
            let artUrl = Self.sanitizeQQAlbumMid(albummidRaw).map {
                "https://y.gtimg.cn/music/photo_new/T002R150x150M000\($0).jpg"
            }
            let durMsVal = max(0, intervalSec * 1000)
            guard let score = scoreTrackCandidate(
                candTitle: cTitle,
                candArtist: cArtist,
                candAlbum: cAlbum,
                candDurationMs: durMsVal,
                targetMedia: targetMedia,
                source: .qqMusic,
                preferChinese: preferChinese
            ) else {
                continue
            }
            candidates.append((mid, score, artUrl))
        }
        candidates.sort { $0.score > $1.score }

        for cand in candidates.prefix(3) {
            var lc = URLComponents(string: "https://c.y.qq.com/lyric/fcgi-bin/fcg_query_lyric_new.fcg")
            lc?.queryItems = [
                URLQueryItem(name: "songmid", value: cand.songmid),
                URLQueryItem(name: "format", value: "json"),
                URLQueryItem(name: "nobase64", value: "1")
            ]
            guard let lrcUrl = lc?.url,
                  let root = httpGetJson(url: lrcUrl, headers: headers) as? [String: Any] else {
                continue
            }
            let rawMain = unescapeHtmlEntities(root["lyric"] as? String ?? "")
            let rawTrans = unescapeHtmlEntities(root["trans"] as? String ?? "")
            if !rawMain.isEmpty && parseRawLrc(rawMain).count >= 2 {
                return ScoredLyricCandidate(source: .qqMusic, score: cand.score, mainLrc: rawMain, transLrc: rawTrans, artUrl: cand.artUrl)
            }
        }
        return nil
    }

    private func fetchFromKuGou(
        queryTitle: String,
        queryArtist: String,
        targetMedia: TouchBarTrackQuery,
        preferChinese: Bool
    ) -> ScoredLyricCandidate? {
        let query = queryArtist.isEmpty ? queryTitle : "\(queryTitle) \(queryArtist)"
        var sc = URLComponents(string: "https://lyrics.kugou.com/search")
        var qItems = [
            URLQueryItem(name: "ver", value: "1"),
            URLQueryItem(name: "man", value: "yes"),
            URLQueryItem(name: "client", value: "pc"),
            URLQueryItem(name: "keyword", value: query)
        ]
        if targetMedia.durationMs > 0 {
            qItems.append(URLQueryItem(name: "duration", value: String(targetMedia.durationMs)))
        }
        sc?.queryItems = qItems
        guard let url = sc?.url,
              let root = httpGetJson(url: url, headers: ["User-Agent": "Mozilla/5.0"]) as? [String: Any],
              let candidates = root["candidates"] as? [[String: Any]],
              !candidates.isEmpty else {
            return nil
        }

        var scored: [(id: String, key: String, score: Int)] = []
        for c in candidates.prefix(8) {
            guard let id = c["id"] as? String,
                  let key = c["accesskey"] as? String else { continue }
            let cTitle = c["song"] as? String ?? ""
            let cArtist = c["singer"] as? String ?? ""
            let cDur = (c["duration"] as? NSNumber)?.intValue ?? 0
            guard let score = scoreTrackCandidate(
                candTitle: cTitle,
                candArtist: cArtist,
                candAlbum: "",
                candDurationMs: cDur,
                targetMedia: targetMedia,
                source: .kuGou,
                preferChinese: preferChinese
            ) else {
                continue
            }
            scored.append((id, key, score))
        }
        scored.sort { $0.score > $1.score }

        for cand in scored.prefix(2) {
            var dc = URLComponents(string: "https://lyrics.kugou.com/download")
            dc?.queryItems = [
                URLQueryItem(name: "ver", value: "1"),
                URLQueryItem(name: "client", value: "pc"),
                URLQueryItem(name: "id", value: cand.id),
                URLQueryItem(name: "accesskey", value: cand.key),
                URLQueryItem(name: "fmt", value: "lrc"),
                URLQueryItem(name: "charset", value: "utf8")
            ]
            guard let dUrl = dc?.url,
                  let root = httpGetJson(url: dUrl, headers: ["User-Agent": "Mozilla/5.0"]) as? [String: Any],
                  let b64 = root["content"] as? String,
                  let decodedData = Data(base64Encoded: b64),
                  let lrc = String(data: decodedData, encoding: .utf8),
                  parseRawLrc(lrc).count >= 2 else {
                continue
            }
            return ScoredLyricCandidate(source: .kuGou, score: cand.score, mainLrc: lrc, transLrc: "", artUrl: nil)
        }
        return nil
    }

    private func unescapeHtmlEntities(_ input: String) -> String {
        guard input.contains("&") else { return input }
        return input
            .replacingOccurrences(of: "&apos;", with: "'")
            .replacingOccurrences(of: "&#39;", with: "'")
            .replacingOccurrences(of: "&quot;", with: "\"")
            .replacingOccurrences(of: "&amp;", with: "&")
            .replacingOccurrences(of: "&lt;", with: "<")
            .replacingOccurrences(of: "&gt;", with: ">")
    }

    func parseRawLrc(_ lrc: String) -> [(UInt32, String)] {
        guard let regex = try? NSRegularExpression(pattern: "\\[(\\d{1,2}):(\\d{2})(?:\\.(\\d{1,3}))?\\]") else {
            return []
        }
        var offsetMs: Int64 = 0
        if let offRegex = try? NSRegularExpression(pattern: "\\[offset\\s*:\\s*([+-]?\\d+)\\]", options: [.caseInsensitive]) {
            let nsAll = lrc as NSString
            if let m = offRegex.firstMatch(in: lrc, range: NSRange(location: 0, length: nsAll.length)) {
                let rawOffset = Int64(nsAll.substring(with: m.range(at: 1))) ?? 0
                offsetMs = max(-3_600_000, min(3_600_000, rawOffset))
            }
        }

        var out: [(UInt32, String)] = []
        for rawLine in lrc.components(separatedBy: .newlines) {
            let nsLine = rawLine as NSString
            let matches = regex.matches(in: rawLine, range: NSRange(location: 0, length: nsLine.length))
            guard !matches.isEmpty else { continue }
            let lastEnd = matches.last!.range.location + matches.last!.range.length
            let text = nsLine.substring(from: lastEnd).trimmingCharacters(in: .whitespacesAndNewlines)
            guard !text.isEmpty else { continue }
            for match in matches {
                let minVal = UInt32(nsLine.substring(with: match.range(at: 1))) ?? 0
                let secVal = UInt32(nsLine.substring(with: match.range(at: 2))) ?? 0
                var msVal: UInt32 = 0
                if match.range(at: 3).location != NSNotFound {
                    let fracStr = nsLine.substring(with: match.range(at: 3))
                    if fracStr.count == 2 {
                        msVal = (UInt32(fracStr) ?? 0) * 10
                    } else if fracStr.count == 1 {
                        msVal = (UInt32(fracStr) ?? 0) * 100
                    } else {
                        msVal = UInt32(fracStr.prefix(3)) ?? 0
                    }
                }
                let rawMs = Int64(minVal) * 60_000 + Int64(secVal) * 1000 + Int64(msVal)
                let adjustedMs = UInt32(clamping: max(0, rawMs - offsetMs))
                out.append((adjustedMs, text))
            }
        }
        out.sort { $0.0 < $1.0 }
        return out
    }

    private func parseLrcWithTranslation(mainLrc: String, transLrc: String) -> [TouchBarLyricLine] {
        let mainLines = parseRawLrc(mainLrc)
        let transLines = transLrc.isEmpty ? [] : parseRawLrc(transLrc)
        return mainLines.map { (startMs, text) in
            var matchedSub = ""
            if !transLines.isEmpty {
                var bestDiff: Int64 = 1500
                for (tMs, tText) in transLines {
                    let diff = abs(Int64(tMs) - Int64(startMs))
                    if diff < bestDiff {
                        bestDiff = diff
                        matchedSub = tText
                    }
                }
            }
            return TouchBarLyricLine(
                startMs: startMs,
                text: normalizeLyricsScript(text),
                subText: normalizeLyricsScript(matchedSub)
            )
        }
    }
}
