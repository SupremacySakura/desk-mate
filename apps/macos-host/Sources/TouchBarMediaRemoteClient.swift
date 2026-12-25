import Foundation

/// Event-driven MediaRemote adapter client via macOS system `/usr/bin/perl` +
/// bundled `libDMMediaRemoteAdapter.dylib`. Works on macOS 15.4+ without disabling SIP,
/// runs with zero polling, and tracks Now Playing metadata, artwork, and exact progress
/// even when the player window is minimized or in the background.
final class MediaRemoteStreamClient {
    struct Event {
        let empty: Bool
        let playing: Bool
        let title: String
        let artist: String
        let album: String
        let bundleId: String
        let appName: String
        let durationSec: Double
        let elapsedSec: Double
        let playbackRate: Double
        let timestampEpoch: Double
        let artworkHash: UInt64
        let artworkData: Data?
    }

    var onEvent: ((Event) -> Void)?

    private let lock = NSLock()
    private var process: Process?
    private var stdinPipe: Pipe?
    private var stdoutPipe: Pipe?
    private var readBuffer = Data()
    private var desiredRunning = false
    private var isStarting = false
    private var nextRestartUptime: TimeInterval = 0

    deinit {
        stop()
    }

    func setRunning(_ shouldRun: Bool) {
        lock.lock()
        desiredRunning = shouldRun
        let currentlyRunning = (process?.isRunning == true)
        let now = ProcessInfo.processInfo.systemUptime
        let shouldStart = shouldRun && !currentlyRunning && !isStarting && now >= nextRestartUptime
        if shouldStart {
            isStarting = true
        }
        lock.unlock()

        if !shouldRun && currentlyRunning {
            stop()
        } else if shouldStart {
            start()
        }
    }

    func sendCommand(_ line: String) -> Bool {
        lock.lock()
        let proc = process
        let pipe = stdinPipe
        lock.unlock()
        guard let proc, proc.isRunning, let pipe,
              let data = (line + "\n").data(using: .utf8) else {
            return false
        }
        do {
            try pipe.fileHandleForWriting.write(contentsOf: data)
            return true
        } catch {
            return false
        }
    }

    private func locateAdapterPaths() -> (script: String, dylib: String)? {
        let fm = FileManager.default
        if let resDir = Bundle.main.resourcePath,
           let fwDir = Bundle.main.privateFrameworksPath {
            let s = (resDir as NSString).appendingPathComponent("dm-mediaremote-adapter.pl")
            let d = (fwDir as NSString).appendingPathComponent("libDMMediaRemoteAdapter.dylib")
            if fm.fileExists(atPath: s) && fm.fileExists(atPath: d) {
                return (s, d)
            }
        }
        // Dev fallback relative to executable (e.g. Contents/MacOS/DeskMate)
        let exeDir = (Bundle.main.executablePath as NSString?)?.deletingLastPathComponent ?? ""
        if !exeDir.isEmpty {
            let contents = (exeDir as NSString).deletingLastPathComponent
            let s = (contents as NSString).appendingPathComponent("Resources/dm-mediaremote-adapter.pl")
            let d = (contents as NSString).appendingPathComponent("Frameworks/libDMMediaRemoteAdapter.dylib")
            if fm.fileExists(atPath: s) && fm.fileExists(atPath: d) {
                return (s, d)
            }
        }
        return nil
    }

    private func start() {
        guard let paths = locateAdapterPaths() else {
            lock.lock()
            isStarting = false
            nextRestartUptime = ProcessInfo.processInfo.systemUptime + 10.0
            lock.unlock()
            return
        }

        let proc = Process()
        proc.executableURL = URL(fileURLWithPath: "/usr/bin/perl")
        proc.arguments = [paths.script, paths.dylib]

        let inPipe = Pipe()
        let outPipe = Pipe()
        let errPipe = Pipe()
        proc.standardInput = inPipe
        proc.standardOutput = outPipe
        proc.standardError = errPipe

        outPipe.fileHandleForReading.readabilityHandler = { [weak self] handle in
            let chunk = handle.availableData
            guard !chunk.isEmpty else {
                handle.readabilityHandler = nil
                return
            }
            self?.consumeStdoutChunk(chunk)
        }

        errPipe.fileHandleForReading.readabilityHandler = { handle in
            let chunk = handle.availableData
            if chunk.isEmpty {
                handle.readabilityHandler = nil
            }
        }

        proc.terminationHandler = { [weak self] terminated in
            outPipe.fileHandleForReading.readabilityHandler = nil
            errPipe.fileHandleForReading.readabilityHandler = nil
            guard let self else { return }
            self.lock.lock()
            if self.process === terminated {
                self.process = nil
                self.stdinPipe = nil
                self.stdoutPipe = nil
                self.readBuffer.removeAll(keepingCapacity: false)
                self.nextRestartUptime = ProcessInfo.processInfo.systemUptime + 2.0
            }
            self.lock.unlock()
        }

        do {
            try proc.run()
            var shouldStopImmediately = false
            lock.lock()
            isStarting = false
            if desiredRunning {
                process = proc
                stdinPipe = inPipe
                stdoutPipe = outPipe
                readBuffer.removeAll(keepingCapacity: true)
            } else {
                shouldStopImmediately = true
            }
            lock.unlock()
            if shouldStopImmediately {
                outPipe.fileHandleForReading.readabilityHandler = nil
                errPipe.fileHandleForReading.readabilityHandler = nil
                try? inPipe.fileHandleForWriting.write(contentsOf: Data("CMD:QUIT\n".utf8))
                try? inPipe.fileHandleForWriting.close()
                if proc.isRunning {
                    proc.terminate()
                }
            }
        } catch {
            lock.lock()
            isStarting = false
            nextRestartUptime = ProcessInfo.processInfo.systemUptime + 5.0
            lock.unlock()
        }
    }

    func stop() {
        lock.lock()
        let proc = process
        let inPipe = stdinPipe
        let outPipe = stdoutPipe
        process = nil
        stdinPipe = nil
        stdoutPipe = nil
        readBuffer.removeAll(keepingCapacity: false)
        lock.unlock()

        outPipe?.fileHandleForReading.readabilityHandler = nil
        if let inPipe {
            try? inPipe.fileHandleForWriting.write(contentsOf: Data("CMD:QUIT\n".utf8))
            try? inPipe.fileHandleForWriting.close()
        }
        if let proc, proc.isRunning {
            proc.terminate()
        }
    }

    private func consumeStdoutChunk(_ chunk: Data) {
        var lines: [Data] = []
        lock.lock()
        readBuffer.append(chunk)
        while let nl = readBuffer.firstIndex(of: 0x0A) {
            let lineData = readBuffer.subdata(in: readBuffer.startIndex..<nl)
            readBuffer.removeSubrange(readBuffer.startIndex...nl)
            if !lineData.isEmpty {
                lines.append(lineData)
            }
        }
        // Guard against unbounded buffer growth if malformed output arrives.
        if readBuffer.count > 2 * 1024 * 1024 {
            readBuffer.removeAll(keepingCapacity: false)
        }
        lock.unlock()

        for line in lines {
            guard let json = try? JSONSerialization.jsonObject(with: line) as? [String: Any] else {
                continue
            }
            if json["error"] != nil {
                continue
            }
            let empty = (json["empty"] as? Bool) ?? false
            let playing = (json["playing"] as? Bool) ?? false
            let title = (json["title"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            let artist = (json["artist"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            let album = (json["album"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            let bundleId = (json["bundleId"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            let appName = (json["appName"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            let durationSec = (json["duration"] as? NSNumber)?.doubleValue ?? 0.0
            let elapsedSec = (json["elapsedTime"] as? NSNumber)?.doubleValue ?? 0.0
            let playbackRate = (json["playbackRate"] as? NSNumber)?.doubleValue ?? (playing ? 1.0 : 0.0)
            let timestampEpoch = (json["timestamp"] as? NSNumber)?.doubleValue ?? Date().timeIntervalSince1970
            let artworkHash = (json["artworkHash"] as? NSNumber)?.uint64Value ?? 0
            var artworkData: Data? = nil
            if let b64 = json["artworkBase64"] as? String, !b64.isEmpty {
                artworkData = Data(base64Encoded: b64)
            }

            let ev = Event(
                empty: empty || title.isEmpty,
                playing: playing,
                title: title,
                artist: artist,
                album: album,
                bundleId: bundleId,
                appName: appName,
                durationSec: max(0.0, durationSec),
                elapsedSec: max(0.0, elapsedSec),
                playbackRate: max(0.0, playbackRate),
                timestampEpoch: timestampEpoch,
                artworkHash: artworkHash,
                artworkData: artworkData
            )
            DispatchQueue.main.async { [weak self] in
                self?.onEvent?(ev)
            }
        }
    }
}
