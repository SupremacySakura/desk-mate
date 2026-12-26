import AppKit
import CoreGraphics
import Foundation
import ImageIO

/// Coordinates Touch Bar protocol (ControlOpcode 0x10..0x17) on macOS Host:
/// - Tracks per-link subscriptions (`0x10`) and sleeps collectors when idle
/// - Publishes system state (`0x11`: active app, IME, volume, brightness, CPU/RAM, battery)
/// - Event-driven Now Playing via `MediaRemoteStreamClient` (`0x12` + `0x14`, background-safe, zero polling)
/// - Optional async synced LRC lyrics via `TouchBarLyricsService` (`0x13`)
/// - Real-time 16-band logarithmic FFT audio spectrum via `AudioSpectrumAnalyzer` (`0x15`)
/// - Executes semantic client actions (`0x16`)
final class TouchBarCoordinator {
    static let shared = TouchBarCoordinator()

    private struct Subscription {
        var featureMask: UInt16 = 0
        var flags: UInt8 = 0
        var spectrumHz: UInt8 = 24
        var spectrumBands: UInt8 = 16
        var artMaxPx: UInt8 = 64
        var systemStatsHz: UInt8 = 1
    }

    static func clampedMillis(_ seconds: Double) -> UInt32 {
        TouchBarActionRouter.clampedMillis(seconds)
    }

    private struct MediaSnapshot: Equatable {
        var playbackState: UInt8 = 0 // 0=Stopped, 1=Playing, 2=Paused
        var trackId: UInt32 = 0
        var durationMs: UInt32 = 0
        var anchorPositionMs: UInt32 = 0
        var anchorUptimeSec: TimeInterval = 0
        var playbackRate: Double = 1.0
        var title: String = ""
        var artist: String = ""
        var album: String = ""
        var sourceApp: String = ""

        func estimatedPositionMs(now: TimeInterval) -> UInt32 {
            guard playbackState == 1 else { return anchorPositionMs }
            let rate = playbackRate.isFinite && playbackRate > 0 ? playbackRate : 0.0
            let elapsedSec = max(0.0, now - anchorUptimeSec)
            let estSec = (Double(anchorPositionMs) / 1000.0) + elapsedSec * rate
            let estMs = TouchBarCoordinator.clampedMillis(estSec)
            if durationMs > 0 {
                return min(durationMs, estMs)
            }
            return estMs
        }
    }

    private var subscriptions: [UInt64: Subscription] = [:]
    private let subLock = NSLock()

    private let mrStream = MediaRemoteStreamClient()
    private let displayBrightness = DisplayBrightnessAdapter()
    private let screenLock = ScreenLockAdapter()
    private let spectrumAnalyzer = AudioSpectrumAnalyzer()
    private let spectrumLock = NSLock()
    private let spectrumQueue = DispatchQueue(label: "dev.deskmate.host.touchbar.spectrum", qos: .utility)
    private let pendingSpectrumLock = NSLock()
    private var spectrumJobScheduled = false
    private var pendingSpectrumBytes: [UInt8] = []
    private var pendingSpectrumSampleRate: UInt32 = 48_000
    private var pendingSpectrumChannels: UInt8 = 2
    private weak var pendingSpectrumBridgeHandle: BridgeHandle?
    // Accessed exclusively on `spectrumQueue`.
    private var spectrumWorkPCM = Data()
    private let mediaLock = NSLock()
    private let lyricsService = TouchBarLyricsService()

    private var lastSystemPushTime: TimeInterval = 0
    private var lastMediaAnchorPushTime: TimeInterval = 0
    private var lastLyricTickTime: TimeInterval = 0
    private var lastRealSpectrumUptime: TimeInterval = 0
    private var lastAppId: String = ""
    private var currentMedia = MediaSnapshot()
    private var mediaDirty = false
    private var lastSentLyricTrackId: UInt32 = 0
    private var lastSentLyricLineIndex: UInt32 = UInt32.max
    private var lastSentArtTrackId: UInt32 = 0
    private var lastArtworkHash: UInt64 = 0
    private var lastArtBody: Data?

    var wantsAudioSpectrum: Bool {
        subLock.lock()
        defer { subLock.unlock() }
        return subscriptions.values.contains { ($0.featureMask & 0x0010) != 0 && $0.spectrumHz > 0 }
    }

    func reset() {
        subLock.lock()
        subscriptions.removeAll()
        subLock.unlock()

        mrStream.stop()

        spectrumLock.lock()
        lastRealSpectrumUptime = 0
        spectrumLock.unlock()

        pendingSpectrumLock.lock()
        pendingSpectrumBytes.removeAll(keepingCapacity: true)
        pendingSpectrumBridgeHandle = nil
        spectrumJobScheduled = false
        pendingSpectrumLock.unlock()

        mediaLock.lock()
        lastSystemPushTime = 0
        lastMediaAnchorPushTime = 0
        lastLyricTickTime = 0
        lastAppId = ""
        currentMedia = MediaSnapshot()
        mediaDirty = false
        lastSentLyricTrackId = 0
        lastSentLyricLineIndex = UInt32.max
        lastSentArtTrackId = 0
        lastArtworkHash = 0
        lastArtBody = nil
        mediaLock.unlock()
    }

    private init() {
        mrStream.onEvent = { [weak self] ev in
            self?.handleMediaRemoteEvent(ev)
        }
    }

    private func makeTrackId(title: String, artist: String, durationMs: UInt32) -> UInt32 {
        let t = title.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        guard !t.isEmpty else { return 0 }
        let a = artist.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        return fnv1a32("\(t)|\(a)|\(durationMs / 1000)")
    }

    private static let friendlyAppNames: [(match: String, name: String)] = [
        ("com.soda.music", "汽水音乐"),
        ("com.bytedance.luna", "汽水音乐"),
        ("com.luna.music", "汽水音乐"),
        ("com.netease.163music", "网易云音乐"),
        ("com.tencent.qqmusicmac", "QQ音乐"),
        ("com.kugou", "酷狗音乐"),
        ("com.kuwo", "酷我音乐"),
        ("cn.toside.music", "洛雪音乐"),
        ("com.qier222.yesplaymusic", "YesPlayMusic"),
        ("sh.cider", "Cider"),
        ("com.spotify.client", "Spotify"),
        ("com.apple.music", "Apple Music"),
        ("org.videolan.vlc", "VLC"),
        ("com.colliderli.iina", "IINA"),
        ("com.google.chrome", "Chrome"),
        ("com.apple.safari", "Safari"),
        ("com.microsoft.edgemac", "Edge"),
        ("company.thebrowser.browser", "Arc")
    ]

    private func resolveSourceAppName(bundleId: String, appName: String) -> String {
        let lower = bundleId.lowercased()
        for (match, friendly) in Self.friendlyAppNames where lower.hasPrefix(match) {
            return friendly
        }
        if !appName.isEmpty {
            return appName
        }
        return "正在播放"
    }

    private func handleMediaRemoteEvent(_ ev: MediaRemoteStreamClient.Event) {
        let nowUptime = ProcessInfo.processInfo.systemUptime
        if ev.empty {
            if currentMedia.trackId != 0 || currentMedia.playbackState != 0 {
                currentMedia = MediaSnapshot()
                lastSentLyricTrackId = 0
                lastSentLyricLineIndex = UInt32.max
                lastSentArtTrackId = 0
                lastArtworkHash = 0
                lastArtBody = nil
                mediaDirty = true
            }
            return
        }

        let durationMs = Self.clampedMillis(ev.durationSec)
        let trackId = makeTrackId(title: ev.title, artist: ev.artist, durationMs: durationMs)
        let rate = ev.playing ? ((ev.playbackRate.isFinite && ev.playbackRate > 0.01) ? ev.playbackRate : 1.0) : 0.0
        var liveElapsedSec = ev.elapsedSec.isFinite && ev.elapsedSec > 0 ? ev.elapsedSec : 0.0
        if ev.playing && ev.timestampEpoch.isFinite && ev.timestampEpoch > 0 {
            let delta = Date().timeIntervalSince1970 - ev.timestampEpoch
            if delta > 0 && delta < 3600 {
                liveElapsedSec += delta * rate
            }
        }
        let rawPosMs = Self.clampedMillis(liveElapsedSec)
        let posMs = durationMs > 0 ? min(durationMs, rawPosMs) : rawPosMs
        let sourceApp = resolveSourceAppName(bundleId: ev.bundleId, appName: ev.appName)

        let next = MediaSnapshot(
            playbackState: ev.playing ? 1 : 2,
            trackId: trackId,
            durationMs: durationMs,
            anchorPositionMs: posMs,
            anchorUptimeSec: nowUptime,
            playbackRate: rate,
            title: ev.title,
            artist: ev.artist,
            album: ev.album,
            sourceApp: sourceApp
        )

        let trackChanged = (next.trackId != currentMedia.trackId)
        let stateChanged = (next.playbackState != currentMedia.playbackState)
        let durationChanged = (next.durationMs != currentMedia.durationMs)
        let estBefore = currentMedia.estimatedPositionMs(now: nowUptime)
        let posDiff = abs(Int64(next.anchorPositionMs) - Int64(estBefore))

        currentMedia = next
        if trackChanged || stateChanged || durationChanged || posDiff > 450 {
            mediaDirty = true
        }

        if trackChanged {
            lastSentLyricTrackId = 0
            lastSentLyricLineIndex = UInt32.max
            lastSentArtTrackId = 0
            lastArtworkHash = 0
            lastArtBody = nil
            if next.trackId != 0 {
                requestLyricsIfNeeded(for: next)
            }
        }

        if next.trackId != 0 {
            if let artBytes = ev.artworkData, !artBytes.isEmpty,
               (ev.artworkHash != lastArtworkHash || lastArtBody == nil) {
                if let encoded = encodeMediaArt(trackId: next.trackId, rawImageData: artBytes, maxPx: 64) {
                    lastArtworkHash = ev.artworkHash
                    lastArtBody = encoded
                    lastSentArtTrackId = 0
                    mediaDirty = true
                }
            } else if ev.artworkHash == 0 && trackChanged {
                lastArtworkHash = 0
                lastArtBody = nil
            }
        }
    }

    /// Schedules Touch Bar spectrum ingestion asynchronously on a dedicated utility queue
    /// using a single latest-only pending slot so FFT work never blocks or piles up behind
    /// the Core Audio capture critical path.
    func enqueueAudioPCM(
        _ pcm: UnsafeBufferPointer<UInt8>,
        sampleRate: UInt32,
        channels: UInt8,
        bridgeHandle: BridgeHandle
    ) {
        guard !pcm.isEmpty, let base = pcm.baseAddress else { return }
        guard wantsAudioSpectrum else { return }

        let shouldSchedule: Bool
        pendingSpectrumLock.lock()
        if pendingSpectrumBytes.count == pcm.count {
            pendingSpectrumBytes.withUnsafeMutableBufferPointer { dst in
                if let dstBase = dst.baseAddress {
                    memcpy(dstBase, base, pcm.count)
                }
            }
        } else {
            pendingSpectrumBytes.removeAll(keepingCapacity: true)
            pendingSpectrumBytes.append(contentsOf: pcm)
        }
        pendingSpectrumSampleRate = sampleRate
        pendingSpectrumChannels = channels
        pendingSpectrumBridgeHandle = bridgeHandle
        if spectrumJobScheduled {
            shouldSchedule = false
        } else {
            spectrumJobScheduled = true
            shouldSchedule = true
        }
        pendingSpectrumLock.unlock()

        guard shouldSchedule else { return }
        spectrumQueue.async { [weak self] in
            self?.drainPendingSpectrumPCM()
        }
    }

    private func drainPendingSpectrumPCM() {
        pendingSpectrumLock.lock()
        let sampleRate = pendingSpectrumSampleRate
        let channels = pendingSpectrumChannels
        let handle = pendingSpectrumBridgeHandle
        let byteCount = pendingSpectrumBytes.count
        if byteCount > 0 {
            spectrumWorkPCM.removeAll(keepingCapacity: true)
            pendingSpectrumBytes.withUnsafeBufferPointer { buf in
                if let base = buf.baseAddress {
                    spectrumWorkPCM.append(base, count: byteCount)
                }
            }
            pendingSpectrumBytes.removeAll(keepingCapacity: true)
        }
        pendingSpectrumBridgeHandle = nil
        spectrumJobScheduled = false
        pendingSpectrumLock.unlock()

        guard byteCount > 0, let handle else { return }
        handle.withBridge { bridge in
            ingestAudioPCM(
                spectrumWorkPCM,
                sampleRate: sampleRate,
                channels: channels,
                bridge: bridge
            )
        }
    }

    func ingestAudioPCM(_ pcm: Data, sampleRate: UInt32, channels: UInt8, bridge: OpaquePointer) {
        let now = ProcessInfo.processInfo.systemUptime
        subLock.lock()
        let targets = subscriptions.compactMap { (linkID, sub) -> (UInt64, UInt8)? in
            guard (sub.featureMask & 0x0010) != 0 && sub.spectrumHz > 0 else { return nil }
            return (linkID, sub.spectrumHz)
        }
        subLock.unlock()

        let maxHz = targets.map(\.1).max() ?? 24
        let minInterval = 1.0 / Double(max(10, min(30, Int(maxHz))))

        spectrumLock.lock()
        lastRealSpectrumUptime = now
        let encoded: Data? = targets.isEmpty
            ? nil
            : spectrumAnalyzer.processPCM(pcm, sampleRate: sampleRate, channels: channels, minIntervalSec: minInterval)
        spectrumLock.unlock()

        guard let encoded else { return }
        for (linkID, _) in targets {
            send(bridge: bridge, linkID: linkID, opcode: 0x15, body: encoded)
        }
    }

    func tickSpectrumFallbackIfDue(bridge: OpaquePointer, linkID: UInt64) {
        let now = ProcessInfo.processInfo.systemUptime
        subLock.lock()
        let sub = subscriptions[linkID]
        subLock.unlock()
        guard let sub, (sub.featureMask & 0x0010) != 0, sub.spectrumHz > 0 else { return }
        let minInterval = 1.0 / Double(max(10, min(30, Int(sub.spectrumHz))))

        mediaLock.lock()
        let isPlaying = (currentMedia.playbackState == 1)
        let trackId = currentMedia.trackId
        mediaLock.unlock()

        spectrumLock.lock()
        let encoded: Data?
        if (now - lastRealSpectrumUptime) > 0.35 {
            encoded = spectrumAnalyzer.synthesizeFallback(
                now: now,
                trackId: trackId,
                isPlaying: isPlaying,
                minIntervalSec: minInterval
            )
        } else {
            encoded = nil
        }
        spectrumLock.unlock()

        if let encoded {
            send(bridge: bridge, linkID: linkID, opcode: 0x15, body: encoded)
        }
    }

    func tick(
        bridge: OpaquePointer,
        linkIDs: [UInt64],
        policies: [UInt64: TouchBarLinkPolicy] = [:],
        onWriteClipboard: ((String) -> Void)? = nil
    ) {
        let activeSet = Set(linkIDs)
        subLock.lock()
        subscriptions = subscriptions.filter { activeSet.contains($0.key) }
        subLock.unlock()

        var opcode: UInt8 = 0
        var bodyBuf = [UInt8](repeating: 0, count: 4096)
        var bodyLen: Int = 0
        for linkID in linkIDs {
            let policy = policies[linkID] ?? .denyAll
            while dm_bridge_take_touch_bar_for_link(bridge, linkID, &opcode, &bodyBuf, bodyBuf.count, &bodyLen) != 0 {
                let data = Data(bodyBuf.prefix(bodyLen))
                handleInbound(
                    bridge: bridge,
                    linkID: linkID,
                    opcode: opcode,
                    body: data,
                    policy: policy,
                    onWriteClipboard: onWriteClipboard
                )
            }
        }

        subLock.lock()
        let subscribedLinks = subscriptions.filter { $0.value.featureMask != 0 }
        subLock.unlock()

        let wantsMedia = subscribedLinks.values.contains { ($0.featureMask & 0x000E) != 0 }
        mrStream.setRunning(wantsMedia)

        guard !subscribedLinks.isEmpty else { return }

        let now = ProcessInfo.processInfo.systemUptime

        // 1. System state (0x11)
        let frontBundle = NSWorkspace.shared.frontmostApplication?.bundleIdentifier ?? ""
        if frontBundle != lastAppId || (now - lastSystemPushTime) >= 1.0 {
            lastAppId = frontBundle
            lastSystemPushTime = now
            let sysBody = encodeSystemState()
            for (linkID, sub) in subscribedLinks where (sub.featureMask & 0x0001) != 0 {
                send(bridge: bridge, linkID: linkID, opcode: 0x11, body: sysBody)
            }
        }

        // 2. Push MediaState (0x12), MediaArt (0x14), and optional Synced Lyrics (0x13)
        pushMediaAndLyrics(bridge: bridge, subscribedLinks: subscribedLinks, now: now)
    }

    func tickLyricsIfDue(bridge: OpaquePointer, linkID: UInt64) {
        let now = ProcessInfo.processInfo.systemUptime
        guard (now - lastLyricTickTime) >= 0.08 else { return }
        subLock.lock()
        let sub = subscriptions[linkID]
        subLock.unlock()
        guard let sub, (sub.featureMask & 0x0004) != 0, currentMedia.playbackState == 1 else { return }
        lastLyricTickTime = now
        pushSyncedLyrics(bridge: bridge, subscribedLinks: [linkID: sub], now: now)
    }

    private func requestLyricsIfNeeded(for media: MediaSnapshot) {
        let query = TouchBarTrackQuery(
            trackId: media.trackId,
            durationMs: media.durationMs,
            title: media.title,
            artist: media.artist,
            album: media.album,
            sourceApp: media.sourceApp
        )
        lyricsService.ensureLyricsFetched(for: query) { [weak self] lines, fallbackArt in
            guard let self, self.currentMedia.trackId == media.trackId else { return }
            if !lines.isEmpty {
                self.mediaDirty = true
            }
            if self.lastArtBody == nil, let fallbackArt,
               let encoded = self.encodeMediaArt(trackId: media.trackId, rawImageData: fallbackArt, maxPx: 64) {
                self.lastArtBody = encoded
                self.lastSentArtTrackId = 0
                self.mediaDirty = true
            }
        }
    }

    private func pushMediaAndLyrics(bridge: OpaquePointer, subscribedLinks: [UInt64: Subscription], now: TimeInterval) {
        let cachedLines = lyricsService.cachedLines(for: currentMedia.trackId)

        let estPosMs = currentMedia.estimatedPositionMs(now: now)
        if mediaDirty || (currentMedia.playbackState == 1 && (now - lastMediaAnchorPushTime) >= 3.0) {
            mediaDirty = false
            lastMediaAnchorPushTime = now
            let mediaBody = encodeMediaState(
                currentMedia,
                positionMs: estPosMs,
                hasLyrics: (cachedLines?.isEmpty == false),
                hasArt: (lastArtBody != nil)
            )
            for (linkID, sub) in subscribedLinks where (sub.featureMask & 0x0002) != 0 {
                send(bridge: bridge, linkID: linkID, opcode: 0x12, body: mediaBody)
            }
        }

        if currentMedia.trackId != 0, lastSentArtTrackId != currentMedia.trackId, let artBody = lastArtBody {
            lastSentArtTrackId = currentMedia.trackId
            for (linkID, sub) in subscribedLinks where (sub.featureMask & 0x0008) != 0 {
                send(bridge: bridge, linkID: linkID, opcode: 0x14, body: artBody)
            }
        }

        pushSyncedLyrics(bridge: bridge, subscribedLinks: subscribedLinks, now: now)
    }

    private func pushSyncedLyrics(bridge: OpaquePointer, subscribedLinks: [UInt64: Subscription], now: TimeInterval) {
        guard currentMedia.trackId != 0 else {
            if lastSentLyricTrackId != 0 {
                lastSentLyricTrackId = 0
                lastSentLyricLineIndex = UInt32.max
                let clearBody = encodeLyricState(trackId: 0, lineIndex: UInt32.max, startMs: 0, endMs: 0, text: "", subText: "", nextText: "")
                for (linkID, sub) in subscribedLinks where (sub.featureMask & 0x0004) != 0 {
                    send(bridge: bridge, linkID: linkID, opcode: 0x13, body: clearBody)
                }
            }
            return
        }

        let cachedLines = lyricsService.cachedLines(for: currentMedia.trackId)

        let estPosMs = currentMedia.estimatedPositionMs(now: now)
        let evalPosMs = currentMedia.playbackState == 1
            ? UInt32(min(UInt64(UInt32.max), UInt64(estPosMs) + 220))
            : estPosMs

        if let lines = cachedLines, !lines.isEmpty {
            if let idx = lyricsService.findActiveLyricIndex(lines: lines, positionMs: evalPosMs) {
                let lineIndexU32 = UInt32(idx)
                if lastSentLyricTrackId != currentMedia.trackId || lastSentLyricLineIndex != lineIndexU32 {
                    lastSentLyricTrackId = currentMedia.trackId
                    lastSentLyricLineIndex = lineIndexU32
                    let nextText = (idx + 1 < lines.count) ? lines[idx + 1].text : ""
                    let fallbackEndMs = UInt32(min(UInt64(UInt32.max), UInt64(lines[idx].startMs) + 4000))
                    let endMs = (idx + 1 < lines.count)
                        ? max(lines[idx].startMs, lines[idx + 1].startMs)
                        : max(fallbackEndMs, currentMedia.durationMs)
                    let lyricBody = encodeLyricState(
                        trackId: currentMedia.trackId,
                        lineIndex: lineIndexU32,
                        startMs: lines[idx].startMs,
                        endMs: endMs,
                        text: lines[idx].text,
                        subText: lines[idx].subText,
                        nextText: nextText
                    )
                    for (linkID, sub) in subscribedLinks where (sub.featureMask & 0x0004) != 0 {
                        send(bridge: bridge, linkID: linkID, opcode: 0x13, body: lyricBody)
                    }
                }
            } else {
                let introIdx = UInt32.max - 1
                if lastSentLyricTrackId != currentMedia.trackId || lastSentLyricLineIndex != introIdx {
                    lastSentLyricTrackId = currentMedia.trackId
                    lastSentLyricLineIndex = introIdx
                    let firstEnd = lines.first?.startMs ?? 0
                    let firstNext = lines.first?.text ?? ""
                    let lyricBody = encodeLyricState(
                        trackId: currentMedia.trackId,
                        lineIndex: UInt32.max,
                        startMs: 0,
                        endMs: firstEnd,
                        text: "",
                        subText: "",
                        nextText: firstNext
                    )
                    for (linkID, sub) in subscribedLinks where (sub.featureMask & 0x0004) != 0 {
                        send(bridge: bridge, linkID: linkID, opcode: 0x13, body: lyricBody)
                    }
                }
            }
            return
        }

        if lastSentLyricTrackId != currentMedia.trackId {
            lastSentLyricTrackId = currentMedia.trackId
            lastSentLyricLineIndex = UInt32.max
            let clearBody = encodeLyricState(trackId: currentMedia.trackId, lineIndex: UInt32.max, startMs: 0, endMs: 0, text: "", subText: "", nextText: "")
            for (linkID, sub) in subscribedLinks where (sub.featureMask & 0x0004) != 0 {
                send(bridge: bridge, linkID: linkID, opcode: 0x13, body: clearBody)
            }
        }
    }

    private func handleInbound(
        bridge: OpaquePointer,
        linkID: UInt64,
        opcode: UInt8,
        body: Data,
        policy: TouchBarLinkPolicy,
        onWriteClipboard: ((String) -> Void)?
    ) {
        if opcode == 0x10 {
            guard body.count == 12, body[0] == 1 else { return }
            let flags = body[1]
            let requestedMask = UInt16(body[2]) | (UInt16(body[3]) << 8)
            let supportedMask: UInt16 = 0x001F
            let grantedMask = requestedMask & supportedMask
            subLock.lock()
            if requestedMask == 0 {
                subscriptions.removeValue(forKey: linkID)
            } else {
                subscriptions[linkID] = Subscription(
                    featureMask: grantedMask,
                    flags: flags,
                    spectrumHz: body[4],
                    spectrumBands: body[5],
                    artMaxPx: body[6],
                    systemStatsHz: body[7]
                )
            }
            subLock.unlock()
            var ack = [UInt8](repeating: 0, count: 12)
            ack[0] = 1
            ack[1] = flags | 0x01
            ack[2] = UInt8(grantedMask & 0xFF)
            ack[3] = UInt8((grantedMask >> 8) & 0xFF)
            ack[4] = body[4]
            ack[5] = body[5]
            ack[6] = body[6]
            ack[7] = body[7]
            send(bridge: bridge, linkID: linkID, opcode: 0x10, body: Data(ack))
            if grantedMask != 0 {
                lastSystemPushTime = 0
                mediaDirty = true
                lastSentLyricLineIndex = UInt32.max
                lastSentArtTrackId = 0
                _ = mrStream.sendCommand("CMD:PING")
            }
        } else if opcode == 0x16 {
            guard body.count >= 12, body[0] == 1 else { return }
            let actionKind = body[1]
            let paramRaw = UInt32(body[4]) | (UInt32(body[5]) << 8) | (UInt32(body[6]) << 16) | (UInt32(body[7]) << 24)
            let paramI32 = Int32(bitPattern: paramRaw)
            let payloadLen = Int(UInt16(body[8]) | (UInt16(body[9]) << 8))
            let payload: String
            if payloadLen > 0 && 12 + payloadLen <= body.count {
                payload = String(data: body.subdata(in: 12..<(12 + payloadLen)), encoding: .utf8) ?? ""
            } else {
                payload = ""
            }
            executeAction(
                kind: actionKind,
                param: paramI32,
                payload: payload,
                policy: policy,
                onWriteClipboard: onWriteClipboard
            )
        }
    }

    private func send(bridge: OpaquePointer, linkID: UInt64, opcode: UInt8, body: Data) {
        body.withUnsafeBytes { raw in
            let ptr = raw.bindMemory(to: UInt8.self).baseAddress
            _ = dm_bridge_send_touch_bar_for_link(bridge, linkID, opcode, ptr, body.count)
        }
    }

    // MARK: - Album Art Compression & Dominant Color (0x14)

    private func encodeMediaArt(trackId: UInt32, rawImageData: Data, maxPx: Int) -> Data? {
        guard let src = CGImageSourceCreateWithData(rawImageData as CFData, nil) else { return nil }
        let thumbOpts: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceThumbnailMaxPixelSize: max(32, min(96, maxPx)),
            kCGImageSourceCreateThumbnailWithTransform: true
        ]
        guard let cgImg = CGImageSourceCreateThumbnailAtIndex(src, 0, thumbOpts as CFDictionary) else { return nil }
        let (r, g, b) = extractAccentRGB(from: cgImg)

        var jpegData: Data?
        for quality in [0.72, 0.55, 0.38] {
            let mutable = NSMutableData()
            guard let dest = CGImageDestinationCreateWithData(mutable, "public.jpeg" as CFString, 1, nil) else { continue }
            let props: [CFString: Any] = [kCGImageDestinationLossyCompressionQuality: quality]
            CGImageDestinationAddImage(dest, cgImg, props as CFDictionary)
            if CGImageDestinationFinalize(dest), mutable.length <= 3600 {
                jpegData = mutable as Data
                break
            }
        }
        guard let finalJpeg = jpegData else { return nil }

        var out = Data(capacity: 16 + finalJpeg.count)
        out.append(1) // encoding_version
        out.append(2) // TouchBarArtFormat::Jpeg
        appendU16(&out, UInt16(cgImg.width))
        appendU16(&out, UInt16(cgImg.height))
        out.append(r)
        out.append(g)
        out.append(b)
        out.append(0)
        appendU16(&out, UInt16(finalJpeg.count))
        appendU32(&out, trackId)
        out.append(finalJpeg)
        return out
    }

    private func extractAccentRGB(from image: CGImage) -> (UInt8, UInt8, UInt8) {
        let size = 8
        var rgba = [UInt8](repeating: 0, count: size * size * 4)
        let colorSpace = CGColorSpaceCreateDeviceRGB()
        guard let ctx = CGContext(
            data: &rgba,
            width: size,
            height: size,
            bitsPerComponent: 8,
            bytesPerRow: size * 4,
            space: colorSpace,
            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
        ) else {
            return (78, 162, 255)
        }
        ctx.draw(image, in: CGRect(x: 0, y: 0, width: size, height: size))
        var bestR: UInt8 = 78
        var bestG: UInt8 = 162
        var bestB: UInt8 = 255
        var bestScore: Int = -1
        for i in stride(from: 0, to: rgba.count, by: 4) {
            let r = Int(rgba[i])
            let g = Int(rgba[i + 1])
            let b = Int(rgba[i + 2])
            let maxC = max(r, max(g, b))
            let minC = min(r, min(g, b))
            let sat = maxC - minC
            let score = sat * 2 + maxC
            if maxC > 50 && score > bestScore {
                bestScore = score
                bestR = UInt8(r)
                bestG = UInt8(g)
                bestB = UInt8(b)
            }
        }
        return (bestR, bestG, bestB)
    }

    // MARK: - System State (0x11)

    private func encodeSystemState() -> Data {
        let app = NSWorkspace.shared.frontmostApplication
        let appId = String((app?.bundleIdentifier ?? "").prefix(120))
        let appName = String((app?.localizedName ?? "").prefix(60))
        let appCategory = TouchBarSystemControls.classifyApp(bundleId: appId)
        let (imeMode, imeLabel) = TouchBarSystemControls.currentImeInfo()
        let (volumePct, muted, volumeValid) = TouchBarSystemControls.readSystemVolume()
        let (brightnessPct, brightnessValid) = displayBrightness.getBrightnessPct()
        let (batteryPct, charging, batteryValid) = TouchBarSystemControls.readBatteryInfo()
        let (cpuPct, memPct) = TouchBarSystemControls.readCpuMemUsage()

        var stateFlags: UInt16 = 0
        if muted { stateFlags |= 0x0001 }
        if charging { stateFlags |= 0x0002 }
        if NSEvent.modifierFlags.contains(.capsLock) { stateFlags |= 0x0004 }
        if batteryValid { stateFlags |= 0x0008 }
        if brightnessValid { stateFlags |= 0x0010 }
        if volumeValid { stateFlags |= 0x0020 }

        var out = Data()
        out.append(1)
        out.append(appCategory)
        appendU16(&out, stateFlags)
        out.append(volumePct)
        out.append(brightnessPct)
        out.append(cpuPct)
        out.append(memPct)
        out.append(batteryPct)
        out.append(imeMode)
        appendU16(&out, 0)
        appendU64(&out, UInt64(Date().timeIntervalSince1970 * 1000.0))
        appendStrU8(&out, appId, maxLen: 128)
        appendStrU8(&out, appName, maxLen: 64)
        appendStrU8(&out, imeLabel, maxLen: 16)
        return out
    }

    private func encodeMediaState(_ m: MediaSnapshot, positionMs: UInt32, hasLyrics: Bool, hasArt: Bool) -> Data {
        var flags: UInt16 = 0x001C // canSeek | canNext | canPrev
        if hasLyrics { flags |= 0x0001 }
        if hasArt { flags |= 0x0002 }
        var out = Data()
        out.append(1)
        out.append(m.playbackState)
        appendU16(&out, flags)
        appendU32(&out, m.trackId)
        appendU32(&out, m.durationMs)
        appendU32(&out, positionMs)
        appendU16(&out, UInt16(max(0, min(4000, Int((m.playbackRate * 1000.0).rounded())))))
        appendU16(&out, 0)
        appendU64(&out, clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000)
        appendStrU16(&out, m.title, maxLen: 256)
        appendStrU16(&out, m.artist, maxLen: 256)
        appendStrU16(&out, m.album, maxLen: 256)
        appendStrU8(&out, m.sourceApp, maxLen: 64)
        return out
    }

    private func encodeLyricState(trackId: UInt32, lineIndex: UInt32, startMs: UInt32, endMs: UInt32, text: String, subText: String, nextText: String) -> Data {
        var out = Data()
        out.append(1)
        out.append(0)
        appendU16(&out, 0)
        appendU32(&out, trackId)
        appendU32(&out, lineIndex)
        appendU32(&out, startMs)
        appendU32(&out, max(startMs, endMs))
        appendStrU16(&out, text, maxLen: 512)
        appendStrU16(&out, subText, maxLen: 512)
        appendStrU16(&out, nextText, maxLen: 512)
        return out
    }

    // MARK: - Actions (0x16)

    private func executeAction(
        kind: UInt8,
        param: Int32,
        payload: String,
        policy: TouchBarLinkPolicy,
        onWriteClipboard: ((String) -> Void)?
    ) {
        guard let action = TouchBarActionRouter.parse(kind: kind, param: param, payload: payload),
              TouchBarActionRouter.isAllowed(action, policy: policy) else {
            return
        }
        switch action {
        case .setVolume(let volumePct):
            TouchBarSystemControls.setSystemVolume(percent: volumePct)
        case .setBrightness(let brightnessPct):
            if !displayBrightness.setBrightness(percent: brightnessPct) {
                let (cur, valid) = displayBrightness.getBrightnessPct()
                if valid {
                    let delta = Int(brightnessPct) - Int(cur)
                    if abs(delta) >= 4 {
                        TouchBarSystemControls.postSystemMediaKey(delta > 0 ? NX_KEYTYPE_BRIGHTNESS_UP : NX_KEYTYPE_BRIGHTNESS_DOWN)
                    }
                }
            }
        case .toggleMute:
            TouchBarSystemControls.toggleSystemMute()
        case .playPause:
            if !mrStream.sendCommand("CMD:PLAY_PAUSE") {
                TouchBarSystemControls.postSystemMediaKey(NX_KEYTYPE_PLAY)
            }
        case .nextTrack:
            if !mrStream.sendCommand("CMD:NEXT") {
                TouchBarSystemControls.postSystemMediaKey(NX_KEYTYPE_NEXT)
            }
        case .prevTrack:
            if !mrStream.sendCommand("CMD:PREV") {
                TouchBarSystemControls.postSystemMediaKey(NX_KEYTYPE_PREVIOUS)
            }
        case .seekMs(let targetMs):
            let sec = Double(targetMs) / 1000.0
            _ = mrStream.sendCommand(String(format: "CMD:SEEK:%.3f", sec))
            if currentMedia.trackId != 0 {
                currentMedia.anchorPositionMs = currentMedia.durationMs > 0 ? min(currentMedia.durationMs, targetMs) : targetMs
                currentMedia.anchorUptimeSec = ProcessInfo.processInfo.systemUptime
                mediaDirty = true
            }
        case .writeClipboard(let text):
            if !text.isEmpty {
                if let onWriteClipboard {
                    onWriteClipboard(text)
                } else {
                    ClipboardSyncCoordinator.shared.writeRemoteTextToPasteboard(text, notifyToast: false)
                }
            }
        case .cycleInputMethod:
            TouchBarSystemControls.cycleInputMethod()
        case .lockScreen:
            lockScreen()
        case .screenshot:
            TouchBarSystemControls.postScreenshotShortcut()
        }
    }

    private func lockScreen() {
        if screenLock.lockImmediate() {
            NSLog("[DeskMate][TouchBar] locked screen via SACLockScreenImmediate")
            return
        }
        NSLog("[DeskMate][TouchBar] SACLockScreenImmediate unavailable, falling back to Ctrl+Cmd+Q")
        TouchBarSystemControls.postLockScreenShortcut()
    }

    // MARK: - Little-Endian Helpers

    private func fnv1a32(_ text: String) -> UInt32 {
        var hash: UInt32 = 2166136261
        for byte in text.utf8 {
            hash ^= UInt32(byte)
            hash = hash &* 16777619
        }
        return hash == 0 ? 1 : hash
    }

    private func appendU16(_ out: inout Data, _ v: UInt16) {
        out.append(UInt8(v & 0xFF))
        out.append(UInt8((v >> 8) & 0xFF))
    }

    private func appendU32(_ out: inout Data, _ v: UInt32) {
        out.append(UInt8(v & 0xFF))
        out.append(UInt8((v >> 8) & 0xFF))
        out.append(UInt8((v >> 16) & 0xFF))
        out.append(UInt8((v >> 24) & 0xFF))
    }

    private func appendU64(_ out: inout Data, _ v: UInt64) {
        for shift in stride(from: 0, to: 64, by: 8) {
            out.append(UInt8((v >> shift) & 0xFF))
        }
    }

    private func appendStrU8(_ out: inout Data, _ s: String, maxLen: Int) {
        let bytes = Array(s.utf8.prefix(min(255, maxLen)))
        out.append(UInt8(bytes.count))
        out.append(contentsOf: bytes)
    }

    private func appendStrU16(_ out: inout Data, _ s: String, maxLen: Int) {
        let bytes = Array(s.utf8.prefix(min(65535, maxLen)))
        appendU16(&out, UInt16(bytes.count))
        out.append(contentsOf: bytes)
    }
}
